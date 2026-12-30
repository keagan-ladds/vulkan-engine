#include "Session.hpp"

#include "FolderDialog.hpp"
#include "Settings.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Window.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/ShaderHotReload.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/SceneEnvironment.hpp>

#include <SDL.h>
#include <imgui.h>

#include <cctype>
#include <format>
#include <fstream>

namespace veditor {

namespace fs = std::filesystem;
using ve::Json;
using Mode = ve::Editor::Mode;

namespace {

std::optional<Json> readJson(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    Json j = Json::parse(in, nullptr, false);
    return j.is_discarded() ? std::nullopt : std::optional<Json>(std::move(j));
}

void writeFile(const fs::path& path, const std::string& text)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path temporary = path;
    temporary += ".tmp";
    std::ofstream(temporary, std::ios::binary) << text;
    fs::rename(temporary, path, ec);
}

void openFolderInCode(const fs::path& folder) { openSource(folder.generic_string() + "/", 0); }

const ImVec4 kRed(1.0f, 0.45f, 0.4f, 1.0f), kYellow(1.0f, 0.82f, 0.4f, 1.0f), kGreen(0.55f, 0.85f, 0.55f, 1.0f);

} // namespace

Session::Session(ve::GameProject project, ve::Engine& engine)
    : m_project(std::move(project)), m_engine(engine), m_editor(*engine.editor()), m_settings(m_project, engine), m_code(engine, true), m_build(m_project)
{
    ve::EditorHost host;
    host.title = m_project.name;
    host.newScene = ve::GameProject::starterScene();
    host.fileMenu = [this] { drawFileMenu(); };
    host.menus = [this] { drawMenus(); };
    host.panels = [this] {
        update();
        drawPanels();
    };
    host.play = [this] {
        if (m_game.running()) {
            m_game.stop();
            return true;
        }
        if (!playInWindow) return false;
        play();
        return true;
    };
    host.exit = [this] { m_engine.quit(); };
    m_editor.setHost(std::move(host));
    playInWindow = GameRun::available();

    m_code.onFault = [this](const ve::Fault& fault, const std::string& object) {
        if (!m_faults.empty() && m_faults.back().object == object && m_faults.back().fault.summary() == fault.summary()) {
            ++m_faults.back().count;
            return;
        }
        if (m_faults.size() < 200) m_faults.push_back({fault, object});
        m_panel = true;
        m_editor.showStatus("Game code: " + fault.summary(), 8.0f);
    };
    // Shaders are recompiled by the engine; their errors belong in the same list.
    m_shaderEvents = engine.renderer().compileEvents().subscribe([this](const ve::CompileEvent& e) {
        if (e.what != ve::CompileEvent::What::Shader || e.type == ve::CompileEvent::Type::Started) return;
        if (e.type == ve::CompileEvent::Type::Failed) {
            m_shaderErrors = parseBuildOutput(e.error, m_project.folder);
            m_shaderFile = e.name;
            m_panel = true;
        } else if (e.name == m_shaderFile) {
            m_shaderErrors.clear();
        }
    });

    // What the last session left behind when it didn't end normally.
    if (const auto mark = readJson(loadingMark()); mark && mark->is_object()) {
        m_blocked = mark->value("module", std::string());
        m_panel = true;
        ve::log::warn("Code: the editor stopped while loading {}: it waits until the code changes", m_blocked.string());
    }
    if (auto left = readJson(recoveryFile()); left && left->is_object() && left->contains("scene")) m_recovery = std::move(*left);
    std::error_code ec;
    fs::remove(loadingMark(), ec);
}

void Session::close()
{
    m_game.stop();
    std::error_code ec;
    fs::remove(recoveryFile(), ec);
    fs::remove(loadingMark(), ec);
}

void Session::openStartScene()
{
    std::error_code ec;
    if (fs::exists(m_project.assets() / m_project.startScene, ec)) m_editor.openScene(m_project.startScene);
    else m_editor.showStatus("The start scene " + m_project.startScene + " doesn't exist (File > Open)", 8.0f);
}

void Session::play()
{
    if (!GameRun::available()) {
        m_editor.setMode(Mode::Play);
        return;
    }
    // (The code in use, or the newest when loading it here was held back.)
    if (!m_game.start(m_project, m_editor.editedScene(), m_build.module())) m_editor.showStatus("Can't play: " + m_game.result(), 8.0f);
    else if (m_build.state() == CodeBuild::State::Building) m_editor.showStatus("Playing the code as last built: a build is still running", 5.0f);
    else if (m_build.state() == CodeBuild::State::Failed) m_editor.showStatus("Playing older code: the last build failed", 5.0f);
}

void Session::update()
{
    m_build.update();
    if (m_build.scanned() && !m_opened && !m_engine.loading()) {
        // First the code, if there is some that is up to date: the scene then opens with its types.
        if (m_build.state() == CodeBuild::State::Ready && m_loaded != m_build.module() && !safeStart()) {
            loadCode();
        } else {
            m_opened = true;
            openStartScene();
        }
        return;
    }
    if (!m_opened) return;

    if (m_seenBuilds != m_build.builds()) {
        m_seenBuilds = m_build.builds();
        if (m_build.state() == CodeBuild::State::Failed) {
            m_panel = true;
        } else if (auto* reload = m_engine.renderer().shaderHotReload()) {
            reload->watch(m_project.generated() / "shaders"); // (new ones)
        }
        writeEditorFiles();
    }
    if (m_build.module() != m_blocked) m_blocked.clear(); // changed since
    if (m_build.state() == CodeBuild::State::Ready && !m_build.module().empty() && m_build.module() != m_loaded && !safeStart() && !m_engine.loading())
        loadCode();
    if (m_markFrames > 0 && --m_markFrames == 0) {
        std::error_code ec;
        fs::remove(loadingMark(), ec);
    }

    if (m_mode != m_editor.mode()) {
        // Play here: pressed or stopped. Objects switched off get another chance.
        m_mode = m_editor.mode();
        m_code.clearFaults();
        if (m_mode == Mode::Play) m_code.sceneLoaded();
        else m_engine.betweenFrames([this] {
            // What the game made while playing goes with it.
            for (const auto& o : m_engine.scene().objects())
                if (!o->persistent && !o->hideInHierarchy && !o->transform().parent() && !o->isDestroyed()) o->destroy();
        });
    }
    if (m_game.update() && !m_game.result().empty()) {
        m_panel = true;
        m_editor.showStatus("The game stopped: " + m_game.result(), 10.0f);
    }
    if (m_package.update()) {
        m_editor.showStatus(m_package.status(), 10.0f);
        if (!m_package.ok()) m_panel = true;
    }
    if (m_editor.unsavedChanges() && std::chrono::steady_clock::now() >= m_nextRecovery) writeRecovery();
    if (!m_editor.unsavedChanges() && !canRecover() && m_nextRecovery.time_since_epoch().count() != 0) {
        std::error_code ec;
        fs::remove(recoveryFile(), ec); // (saved)
        m_nextRecovery = {};
    }
}

void Session::loadCode()
{
    if (!m_wanted.empty()) return;
    m_wanted = m_build.module();
    if (m_editor.unsavedChanges()) writeRecovery();
    writeFile(loadingMark(), Json{{"module", m_wanted.string()}}.dump());
    m_engine.betweenFrames([this] {
        const fs::path module = std::exchange(m_wanted, {});
        m_faults.clear();
        const bool ok = m_code.load(module, m_editor.mode() == Mode::Play);
        m_loaded = module; // (one that fails to load isn't tried again until it's built again)
        m_markFrames = 60; // (its objects run a while before it counts as harmless)
        if (ok) m_editor.showStatus(std::format("Code loaded (built in {:.1f} s)", m_build.seconds()));
        else {
            m_panel = true;
            m_editor.showStatus("The code can't be loaded: " + m_code.error(), 8.0f);
        }
    });
}

void Session::writeRecovery()
{
    m_nextRecovery = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    if (canRecover()) return; // (not over one that waits for an answer)
    writeFile(recoveryFile(), Json{{"path", m_editor.scenePath()}, {"scene", m_editor.editedScene()}}.dump());
}

void Session::recover(bool open)
{
    if (!canRecover()) return;
    const Json left = std::exchange(m_recovery, Json());
    std::error_code ec;
    fs::remove(recoveryFile(), ec);
    if (open) m_engine.betweenFrames([this, left] { m_editor.replaceScene(left["scene"], left.value("path", std::string())); });
}

bool Session::newComponent(const std::string& name)
{
    bool good = !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0]));
    for (char c : name) good &= std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    const fs::path file = m_project.code() / (name + ".cpp");
    std::error_code ec;
    if (!good || fs::exists(file, ec)) return false;
    writeFile(file, std::format(R"(#include <ve/ve.hpp>

class {0} : public ve::Component {{
public:
    float speed = 1.0f; // turns per second... whatever it needs

    void start() override {{}}

    // Every frame while the game runs (dt: seconds since the last one).
    void update(float dt) override
    {{
        transform().rotate(glm::vec3(0.0f, 1.0f, 0.0f), glm::two_pi<float>() * speed * dt);
    }}
}};

// Its name in scenes and in the editor, and the fields to save and show.
VE_REGISTER_TYPE({0}, "{0}")
{{
    t.category("Game");
    t.field("speed", &{0}::speed).range(-10.0f, 10.0f);
}}
)", name));
    writeEditorFiles();
    openSource(file, 0);
    return true;
}

// VS Code's files, for this computer: where to find headers, how to debug. Once; yours to change.
// (requireExactSource off: else a file changed since the debugger started gets no breakpoints in the new code.)
void Session::writeEditorFiles()
{
    const fs::path folder = m_project.folder / ".vscode";
    std::error_code ec;
    const std::string program = (programFolder() / "veplayer.exe").generic_string();
    if (!fs::exists(folder / "launch.json", ec)) {
        const Json play = {{"name", "Play"}, {"type", "cppvsdbg"}, {"request", "launch"}, {"program", program}, {"args", {"${workspaceFolder}"}},
                           {"cwd", programFolder().generic_string()}, {"console", "integratedTerminal"}, {"requireExactSource", false}};
        const Json attach = {{"name", "Attach to the editor"}, {"type", "cppvsdbg"}, {"request", "attach"}, {"processId", "${command:pickProcess}"}, {"requireExactSource", false}};
        writeFile(folder / "launch.json", Json{{"version", "0.2.0"}, {"configurations", {play, attach}}}.dump(4) + "\n");
    }
    if (!fs::exists(folder / "c_cpp_properties.json", ec)) {
        const Json config = {{"name", "Game"}, {"compileCommands", "${workspaceFolder}/.ve/build/out/compile_commands.json"},
                             {"cppStandard", "c++20"}, {"intelliSenseMode", "windows-msvc-x64"}};
        writeFile(folder / "c_cpp_properties.json", Json{{"version", 4}, {"configurations", Json::array({config})}}.dump(4) + "\n");
    }
}

void Session::editEnvironment()
{
    if (auto* there = m_engine.scene().findFirst<vfx::SceneEnvironment>()) m_editor.select(there);
    else m_editor.createObject({{"type", "SceneEnvironment"}, {"name", "Environment"}}, nullptr, "Create Environment");
}

void Session::switchTo(const fs::path& folder)
{
    std::string error;
    if (const auto p = ve::GameProject::open(folder, &error); !p) {
        m_editor.showStatus("Can't open the project: " + error, 8.0f);
        return;
    }
    m_editor.confirmUnsaved([this, folder] {
        next = folder;
        m_engine.quit();
    }, true);
}

// -----------------------------------------------------------------------------
// Menus and windows
// -----------------------------------------------------------------------------

void Session::drawFileMenu()
{
    const std::string& scene = m_editor.scenePath();
    const bool isStart = scene == m_project.startScene;
    if (ImGui::MenuItem("Start the game with this scene", nullptr, isStart, !scene.empty() && !isStart)) {
        const std::string before = std::exchange(m_project.startScene, scene);
        std::string error;
        if (m_project.save(&error)) {
            m_editor.showStatus("The game starts with " + scene);
        } else {
            m_project.startScene = before;
            m_editor.showStatus("Can't save the project: " + error, 8.0f);
        }
    }
    ImGui::Separator();
    if (ImGui::BeginMenu("Open project")) {
        for (const fs::path& p : recentProjects())
            if (p != m_project.folder && ImGui::MenuItem(p.string().c_str())) switchTo(p);
        if (hasFolderDialog() && ImGui::MenuItem("Browse..."))
            if (const auto folder = pickFolder(m_engine.window().handle(), m_project.folder.parent_path())) switchTo(*folder);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Show the project's folder")) SDL_OpenURL(("file:///" + m_project.folder.generic_string()).c_str());
}

void Session::drawMenus()
{
    if (ImGui::BeginMenu("Scene")) {
        if (ImGui::MenuItem("Environment: sky, clouds, fog")) editEnvironment();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("This scene's own, saved with it (added if it has none yet).\nChange it in the inspector.");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Code")) {
        const bool can = m_build.state() != CodeBuild::State::Unsupported;
        if (ImGui::MenuItem("New component...")) m_askName = true;
        if (ImGui::MenuItem("Open the project in VS Code")) openFolderInCode(m_project.folder);
        if (ImGui::MenuItem("Build again", nullptr, false, can)) m_build.rebuild();
        ImGui::Separator();
        ImGui::MenuItem("Code window", nullptr, &m_panel);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Game")) {
        if (m_game.running()) {
            if (ImGui::MenuItem("Stop", "F2")) m_game.stop();
        } else {
            if (ImGui::MenuItem("Play in its own window", nullptr, false, GameRun::available())) play();
            if (ImGui::MenuItem("Play here, in the editor")) m_editor.setMode(Mode::Play);
        }
        ImGui::Separator();
        ImGui::MenuItem("Project settings...", nullptr, &m_settings.open);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The whole game's window, renderer options and effects.");
        if (ImGui::MenuItem("Package the game", nullptr, false, !m_package.running() && m_build.state() != CodeBuild::State::Unsupported)) {
            // (What is saved is what is packaged.)
            m_editor.confirmUnsaved([this] { m_package.start(m_project); });
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One optimised program with its assets, in the project's builds folder.");
        if (m_package.ok() && ImGui::MenuItem("Show the package")) SDL_OpenURL(("file:///" + m_package.folder().generic_string()).c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("F2 plays in its own window", nullptr, playInWindow, GameRun::available())) playInWindow = !playInWindow;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its own window: nothing the game does can hurt the editor.\nHere: starts at once, and you can look at its objects.");
        ImGui::EndMenu();
    }
}

void Session::drawPanels()
{
    // The build at a glance, top right of the view.
    const char* text = nullptr;
    ImVec4 color = kYellow;
    std::string made;
    if (m_build.state() == CodeBuild::State::Building) {
        text = "Building the code...";
    } else if (m_build.state() == CodeBuild::State::Failed) {
        text = m_loaded.empty() ? "The code doesn't build" : "The code doesn't build: older code is running";
        color = kRed;
    }
    if (m_package.running()) {
        made = "Packaging: " + m_package.status() + "...";
        text = made.c_str();
        color = kYellow;
    }
    if (m_game.running()) {
        made = std::format("The game is running ({:.0f} s): F2 stops it", m_game.seconds());
        text = made.c_str();
        color = kGreen;
    }
    if (text) {
        ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * 0.5f, 34.0f}, ImGuiCond_Always, {0.5f, 0.0f});
        ImGui::SetNextWindowBgAlpha(0.85f);
        if (ImGui::Begin("##codestate", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove)) {
            ImGui::TextColored(color, "%s", text);
            if (m_game.running()) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Stop")) m_game.stop();
            }
        }
        ImGui::End();
    }
    // (F2 while the game's window has the keyboard goes to the game.)
    drawPopups();
    m_settings.draw();
    if (m_panel) drawProblems();
}

void Session::drawProblems()
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({290.0f, display.y - 280.0f}, ImGuiCond_FirstUseEver); // over the asset browser
    ImGui::SetNextWindowSize({std::max(400.0f, display.x - 660.0f), 280.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(1.0f); // (it lies over the asset browser)
    if (!ImGui::Begin("Code", &m_panel)) {
        ImGui::End();
        return;
    }
    switch (m_build.state()) {
    case CodeBuild::State::NoCode: ImGui::TextDisabled("No code yet: Code > New component."); break;
    case CodeBuild::State::Unsupported: ImGui::TextWrapped("%s", m_build.problem().c_str()); break;
    case CodeBuild::State::Building: ImGui::TextColored(kYellow, "Building..."); break;
    case CodeBuild::State::Failed: ImGui::TextColored(kRed, "The build failed after %.1f s.%s", m_build.seconds(), m_loaded.empty() ? "" : " The older code is still running."); break;
    case CodeBuild::State::Ready:
        if (m_build.builds() == 0) ImGui::TextColored(kGreen, "Up to date");
        else ImGui::TextColored(kGreen, "Built in %.1f s", m_build.seconds());
        break;
    }
    if (safeStart()) {
        ImGui::TextColored(kYellow, "The editor stopped while this code was loading, so it isn't loaded now. Change it, or");
        ImGui::SameLine();
        if (ImGui::SmallButton("load it anyway")) loadAnyway();
    }
    if (ImGui::BeginTabBar("##tabs")) {
        if (ImGui::BeginTabItem("Problems")) {
            ImGui::BeginChild("##list");
            int row = 0;
            auto place = [](const fs::path& file, int line) {
                return file.empty() ? std::string() : file.filename().string() + (line > 0 ? ":" + std::to_string(line) : "");
            };
            auto entry = [&](const ImVec4& tint, const std::string& where, const std::string& what, const fs::path& file, int line) {
                ImGui::PushID(row++);
                ImGui::PushStyleColor(ImGuiCol_Text, tint);
                const bool clicked = ImGui::Selectable((where + (where.empty() ? "" : "  ") + what).c_str());
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s%s", what.c_str(), file.empty() ? "" : "\n", file.empty() ? "" : (file.string() + "\nClick to open it.").c_str());
                if (clicked && !file.empty()) openSource(file, line);
                ImGui::PopID();
            };
            for (const std::vector<BuildMessage>* list : {&std::as_const(m_shaderErrors), &m_build.messages()})
                for (const BuildMessage& m : *list)
                    entry(m.error ? kRed : kYellow, place(m.file, m.line), (m.code.empty() ? "" : m.code + ": ") + m.text, m.file, m.line);
            if (!m_code.error().empty()) entry(kRed, "", m_code.error(), {}, 0);
            if (!m_game.result().empty()) {
                const auto& crash = m_game.crash();
                entry(kRed, "", "The game stopped: " + m_game.result(), crash ? fs::path(crash->file) : fs::path(), crash ? crash->line : 0);
                if (crash)
                    for (const std::string& call : crash->stack) ImGui::TextDisabled("        %s", call.c_str());
            }
            for (const CaughtFault& f : m_faults) {
                entry(kRed, f.object.empty() ? "" : "'" + f.object + "'", f.fault.summary() + (f.count > 1 ? std::format("  (x{})", f.count) : ""), f.fault.file, f.fault.line);
                if (f.fault.crash) ImGui::TextDisabled("        Its object is switched off. Save and restart the editor if it behaves oddly after this.");
            }
            if (row == 0) ImGui::TextDisabled("None");
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        auto log = [](const char* name, const std::string& all) {
            if (!ImGui::BeginTabItem(name)) return;
            ImGui::BeginChild("##text", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(all.data(), all.data() + all.size());
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 30.0f) ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
            ImGui::EndTabItem();
        };
        log("Build output", m_build.output());
        log("Game output", m_game.log());
        if (!m_package.output().empty()) log("Package output", m_package.output());
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void Session::drawPopups()
{
    const ImVec2 centre = {ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.4f};
    if (std::exchange(m_askName, false)) ImGui::OpenPopup("New component");
    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, {0.5f, 0.5f});
    if (ImGui::BeginPopupModal("New component", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The name of its class (letters, digits, _):");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##name", m_name, sizeof(m_name), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Create") || enter) {
            if (newComponent(m_name)) ImGui::CloseCurrentPopup();
            else m_editor.showStatus("That name can't be used, or code/ has such a file already", 5.0f);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    // (Once the start scene is open: recovering replaces it.)
    if (canRecover() && m_opened && !m_engine.loading() && !ImGui::IsPopupOpen("Unsaved work")) ImGui::OpenPopup("Unsaved work");
    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, {0.5f, 0.5f});
    if (ImGui::BeginPopupModal("Unsaved work", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string path = m_recovery.is_object() ? m_recovery.value("path", std::string()) : std::string();
        ImGui::Text("The editor didn't end normally last time. Changes to %s weren't saved.", path.empty() ? "a new scene" : path.c_str());
        if (ImGui::Button("Open them")) recover(true);
        ImGui::SameLine();
        if (ImGui::Button("Throw them away")) recover(false);
        if (!canRecover()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

} // namespace veditor
