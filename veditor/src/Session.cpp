#include "Session.hpp"

#include "Settings.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/ShaderHotReload.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/SceneEnvironment.hpp>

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

} // namespace

Session::Session(ve::GameProject project, ve::Engine& engine, ve::EditorHost host)
    : m_project(std::move(project)), m_engine(engine), m_editor(*ve::Editor::of(engine)), m_settings(m_project, engine), m_code(engine, true), m_build(m_project)
{
    host.title = m_project.name;
    host.newScene = ve::GameProject::starterScene();
    host.update = [this] { update(); };
    host.play = [this] {
        if (m_game.running()) {
            m_game.stop();
            return true;
        }
        showCodeState();
        return false;
    };
    host.exit = [this] { m_editor.exitProgram(); };
    m_editor.setHost(std::move(host));

    m_code.onFault = [this](const ve::Fault& fault, const std::string& object) {
        if (!m_faults.empty() && m_faults.back().object == object && m_faults.back().fault.summary() == fault.summary()) {
            ++m_faults.back().count;
            return;
        }
        if (m_faults.size() < 200) m_faults.push_back({fault, object});
        m_codeNotice = true;
        m_editor.showStatus("Error in the game's code: " + fault.summary(), 8.0f);
    };
    // Shaders are recompiled by the engine; their errors belong in the same list.
    m_shaderEvents = engine.renderer().compileEvents().subscribe([this](const ve::CompileEvent& e) {
        if (e.what != ve::CompileEvent::What::Shader || e.type == ve::CompileEvent::Type::Started) return;
        if (e.type == ve::CompileEvent::Type::Failed) {
            m_shaderErrors = parseBuildOutput(e.error, m_project.folder);
            m_shaderFile = e.name;
            m_codeNotice = true;
        } else if (e.name == m_shaderFile) {
            m_shaderErrors.clear();
        }
    });

    // What the last session left behind when it didn't end normally.
    if (const auto mark = readJson(loadingMark()); mark && mark->is_object()) {
        m_blocked = mark->value("module", std::string());
        m_codeNotice = true;
        ve::log::warn("Code: the editor stopped while loading {}: it waits until the code changes", m_blocked.string());
    }
    if (auto left = readJson(recoveryFile()); left && left->is_object() && left->contains("scene")) m_recovery = std::move(*left);
    std::error_code ec;
    fs::remove(loadingMark(), ec);
}

void Session::close()
{
    if (leftAlone) return;
    m_game.stop();
    std::error_code ec;
    fs::remove(recoveryFile(), ec);
    fs::remove(loadingMark(), ec);
}

void Session::closeUnsaved()
{
    m_game.stop();
    if (unsaved()) writeRecovery();
    std::error_code ec;
    fs::remove(loadingMark(), ec);
}

void Session::openStartScene()
{
    std::error_code ec;
    if (fs::exists(m_project.assets() / m_project.startScene, ec)) m_editor.openScene(m_project.startScene);
    else m_editor.showStatus("The start scene " + m_project.startScene + " doesn't exist. Choose another with File > Open scene.", 8.0f);
}

void Session::showCodeState()
{
    if (m_build.state() == CodeBuild::State::Building) m_editor.showStatus("Playing the code as last built. A new build is still running.", 5.0f);
    else if (m_build.state() == CodeBuild::State::Failed) m_editor.showStatus("Playing older code because the last build failed.", 5.0f);
}

void Session::playStandalone()
{
    // (The code in use, or the newest when loading it here was held back.)
    if (!m_game.start(m_project, m_editor.editedScene(), m_build.module())) m_editor.showStatus(ve::failureText("start the game", m_game.result()), 8.0f);
    else showCodeState();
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
            m_codeNotice = true;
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
        // Play in the editor's view: pressed or stopped. Objects switched off get another chance.
        m_mode = m_editor.mode();
        m_code.clearFaults();
        if (m_mode == Mode::Play) m_code.sceneLoaded();
        else m_settings.played();
    }
    if (m_game.update() && !m_game.result().empty()) {
        m_codeNotice = true;
        m_editor.showStatus("The game stopped: " + m_game.result(), 10.0f);
    }
    m_engine.audio().setPaused(m_game.running()); // (its sounds are heard from its own window)
    if (m_game.running()) {
        // The game needs the graphics card more: drawing the same big scene flat out here can hold up its frames for good.
        std::this_thread::sleep_until(m_lastFrame + std::chrono::milliseconds(33));
        m_lastFrame = std::chrono::steady_clock::now();
    }
    if (m_package.update()) {
        m_editor.showStatus(m_package.status(), 10.0f);
        if (!m_package.ok()) m_codeNotice = true;
    }
    if (unsaved() && std::chrono::steady_clock::now() >= m_nextRecovery) writeRecovery();
    if (!unsaved() && !canRecover() && m_nextRecovery.time_since_epoch().count() != 0) {
        std::error_code ec;
        fs::remove(recoveryFile(), ec); // (saved)
        m_nextRecovery = {};
    }
}

void Session::loadCode()
{
    if (!m_wanted.empty()) return;
    m_wanted = m_build.module();
    if (unsaved()) writeRecovery();
    writeFile(loadingMark(), Json{{"module", m_wanted.string()}}.dump());
    m_engine.betweenFrames([this] {
        const fs::path module = std::exchange(m_wanted, {});
        m_faults.clear();
        const bool ok = m_code.load(module, m_editor.mode() == Mode::Play);
        m_loaded = module; // (one that fails to load isn't tried again until it's built again)
        m_markFrames = 60; // (its objects run a while before it counts as harmless)
        if (ok) m_editor.showStatus(std::format("Loaded the game's code, built in {:.1f} s", m_build.seconds()));
        else {
            m_codeNotice = true;
            m_editor.showStatus(ve::failureText("load the game's code", m_code.error()), 8.0f);
        }
    });
}

bool Session::unsaved() const
{
    return m_editor.unsavedChanges() || !ve::Editor::unsavedAssets().empty();
}

void Session::writeRecovery()
{
    m_nextRecovery = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    if (canRecover()) return; // (not over one that waits for an answer)
    Json left{{"path", m_editor.scenePath()}, {"scene", m_editor.editedScene()}};
    for (const std::string& path : ve::Editor::unsavedAssets()) left["assets"][path] = *ve::DataAssets::get(path);
    writeFile(recoveryFile(), left.dump());
}

void Session::recover(bool open)
{
    if (!canRecover()) return;
    const Json left = std::exchange(m_recovery, Json());
    std::error_code ec;
    fs::remove(recoveryFile(), ec);
    if (!open) return;
    m_engine.betweenFrames([this, left] { m_editor.replaceScene(left["scene"], left.value("path", std::string())); });
    if (!left.contains("assets") || !left["assets"].is_object()) return;
    for (const auto& [path, content] : left["assets"].items())
        if (ve::DataAssets::exists(path)) ve::DataAssets::set(path, content); // (unsaved, as they were)
}

bool Session::newComponent(const std::string& name)
{
    bool good = !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0]));
    for (char c : name) good &= std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    const fs::path file = m_project.code() / (name + ".cpp");
    std::error_code ec;
    if (!good || fs::exists(file, ec)) return false;
    writeFile(file, std::format(R"(#include <ve/ve.hpp>
#include <thread>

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
        m_editor.showStatus(ve::failureText("open the project", error), 8.0f);
        return;
    }
    m_editor.confirmUnsaved([this, folder] {
        next = folder;
        m_editor.exitProgram();
    }, true);
}

// -----------------------------------------------------------------------------
// What the menus do, what the panels show
// -----------------------------------------------------------------------------

void Session::startWithOpenScene()
{
    const std::string& scene = m_editor.scenePath();
    if (scene.empty() || scene == m_project.startScene) return;
    const std::string before = std::exchange(m_project.startScene, scene);
    std::string error;
    if (m_project.save(&error)) {
        m_editor.showStatus("The game now starts with " + scene);
    } else {
        m_project.startScene = before;
        m_editor.showStatus(ve::failureText("save the project", error), 8.0f);
    }
}

void Session::packageGame()
{
    if (m_package.running() || m_build.state() == CodeBuild::State::Unsupported) return;
    // (What is saved is what is packaged.)
    m_editor.confirmUnsaved([this] { m_package.start(m_project); });
}

bool Session::askRecovery() const { return canRecover() && m_opened && !m_engine.loading(); }

bool Session::codeSettled(uint32_t looks) const
{
    if (m_build.state() == CodeBuild::State::Unsupported) return true;
    if (m_build.unchangedLooks() < looks + 2) return false; // (one may have begun before)
    if (!m_build.scanned() || !m_opened || !m_wanted.empty() || m_build.state() == CodeBuild::State::Building) return false;
    return m_build.state() != CodeBuild::State::Ready || m_build.module().empty() || m_build.module() == m_loaded || safeStart() || m_engine.loading();
}

std::string Session::codeState() const
{
    switch (m_build.state()) {
    case CodeBuild::State::NoCode: return "This project has no code yet.";
    case CodeBuild::State::Unsupported: return m_build.problem();
    case CodeBuild::State::Building: return "Building...";
    case CodeBuild::State::Failed: return std::format("The build failed after {:.1f} s.{}", m_build.seconds(), m_loaded.empty() ? "" : " The older code is still running.");
    case CodeBuild::State::Ready: return m_build.builds() == 0 ? "The code is up to date" : std::format("Built in {:.1f} s", m_build.seconds());
    }
    return {};
}

Activity Session::activity() const
{
    using Kind = Activity::Kind;
    if (m_game.running()) return {Kind::Playing, std::format("The game is running ({:.0f} s). Press F2 to stop it.", m_game.seconds())};
    if (m_package.running()) return {Kind::Working, "Packaging: " + m_package.status() + "..."};
    if (m_build.state() == CodeBuild::State::Building) return {Kind::Working, "Building the code..."};
    if (m_build.state() == CodeBuild::State::Failed) return {Kind::Failed, m_loaded.empty() ? "The code doesn't build" : "The code doesn't build. Older code is running."};
    return {};
}

std::vector<Problem> Session::problems() const
{
    std::vector<Problem> out;
    for (const std::vector<BuildMessage>* list : {&m_shaderErrors, &m_build.messages()})
        for (const BuildMessage& m : *list)
            out.push_back({m.error, m.file.empty() ? std::string() : m.file.filename().string() + (m.line > 0 ? ":" + std::to_string(m.line) : ""), (m.code.empty() ? "" : m.code + ": ") + m.text, m.file, m.line, {}});
    if (!m_code.error().empty()) out.push_back({.text = ve::failureText("load the game's code", m_code.error())});
    if (!m_game.result().empty()) {
        Problem p{.text = "The game stopped: " + m_game.result()};
        if (const auto& crash = m_game.crash()) {
            p.file = crash->file;
            p.line = crash->line;
            p.details = crash->stack;
        }
        out.push_back(std::move(p));
    }
    for (const CaughtFault& f : m_faults) {
        Problem p{true, f.object.empty() ? "" : "'" + f.object + "'", f.fault.summary() + (f.count > 1 ? std::format("  (x{})", f.count) : ""), f.fault.file, f.fault.line, {}};
        if (f.fault.crash) p.details = {"The object was turned off. If the editor behaves oddly after this, save and restart it."};
        out.push_back(std::move(p));
    }
    return out;
}

} // namespace veditor
