// Scripted checks of the editor on a real project folder, headless:
//   VEDITOR_AUTOTEST=<name> VE_HEADLESS=1 veditor <project>
// tools/test_editor.py makes the projects and runs them in order.
//
//   edit     the new project's scene opens; add an object, play (the crate falls), stop (it's back), save
//   code     a component written in code/ is built, loaded, changed while the scene is open; errors are listed
//   faults   mistakes in the editor and in Play are caught; reloading while playing
//   play     the game in its own process: ends, crashes, aborts, corrupts the heap, hangs
//   project  any project with code, the way a user opens it: it builds, its scene has no unknown types, it plays
//   settings a scene's Environment and the project's settings: shown at once, saved, reset for the next scene
//   reopen   what "edit" saved is there again, unsaved-changes bookkeeping, a damaged scene is refused

#include "AutoTest.hpp"

#include "Session.hpp"

#include <ve/audio/Ambience.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/audio/Music.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Time.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/MissingType.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <vfx/SceneEnvironment.hpp>
#include <vfx/VolumetricFog.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace veditor {

namespace {

int g_result = 0;

class AutoTest : public ve::GameObject {
public:
    AutoTest(std::string name, Session& session) : GameObject("Autotest"), m_name(std::move(name)), m_session(session)
    {
        runInEditor = true;
        hideInHierarchy = true;
        g_result = 1; // (until it finishes)
    }

    void update(float) override
    {
        // Real seconds: the first run on a machine compiles every shader for its driver.
        if (time().realTime > ve::env::number("VEDITOR_AUTOTEST_LIMIT", 180.0f)) {
            check("finished in time", false, "stuck at step " + std::to_string(m_step) + (engine().loading() ? ", loading: " + engine().loadStatus() + ", " + std::to_string(renderer().compileStatus().pipelinesPending) + " pipelines pending" : ""));
            if (const std::string& log = m_session.game().log(); !log.empty()) std::fprintf(stderr, "the game printed last:\n%s\n", log.substr(log.size() - std::min<size_t>(log.size(), 2000)).c_str());
            finish();
            return;
        }
        if (engine().loading() || (m_step == 0 && (ed().scenePath().empty() || m_engineFrames++ < 5))) return;
        ++m_wait;
        if (m_name == "edit") edit();
        else if (m_name == "reopen") reopen();
        else if (m_name == "settings") settings();
        else if (m_name == "code") code();
        else if (m_name == "faults") faults();
        else if (m_name == "play") play();
        else if (m_name == "recover") recover();
        else if (m_name == "project") project();
        else {
            check("a known check", false, m_name);
            finish();
        }
    }

private:
    ve::Editor& ed() { return *ve::Editor::of(engine()); }
    void next()
    {
        ++m_step;
        m_wait = 0;
    }
    bool check(const std::string& what, bool ok, const std::string& detail = {})
    {
        std::fprintf(stderr, "[veditor]   %s %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.empty() ? "" : ": ", detail.c_str());
        m_failed |= !ok;
        if (!ok && !m_session.build().output().empty() && m_session.build().state() == CodeBuild::State::Failed) std::fprintf(stderr, "%s\n", m_session.build().output().c_str());
        return ok;
    }
    void finish()
    {
        std::fprintf(stderr, "[veditor] %s %s\n", m_failed ? "FAIL" : "PASS", m_name.c_str());
        g_result = m_failed ? 1 : 0;
        ed().exitProgram();
        m_name.clear();
    }
    void shot(const char* name)
    {
        if (const auto dir = ve::env::get("VEDITOR_SHOTS")) renderer().requestCapture(std::string(*dir) + "/" + name + ".png");
    }
    int lights()
    {
        int n = 0;
        scene().forEach<ve::DirectionalLight>([&](const ve::DirectionalLight& l) { n += l.isActive() && !l.gameObject().isDestroyed(); });
        return n;
    }
    float crateY()
    {
        ve::GameObject* crate = scene().find("Crate");
        return crate ? crate->transform().position().y : -1000.0f;
    }

    ve::AudioSource* sound()
    {
        ve::GameObject* calm = scene().find("Calm");
        return calm ? calm->getComponent<ve::AudioSource>() : nullptr;
    }

    ve::AmbiencePlayer* ambience()
    {
        ve::GameObject* calm = scene().find("Calm");
        return calm ? calm->getComponent<ve::AmbiencePlayer>() : nullptr;
    }

    void edit()
    {
        switch (m_step) {
        case 0:
            check("the editor is open, not behind a game", ed().standalone() && ed().mode() == ve::Editor::Mode::Edit);
            check("the start scene is open", ed().scenePath() == "scenes/main.json" && scene().find("Crate") && scene().find("Sun"), ed().scenePath());
            check("nothing to save yet", !ed().unsavedChanges());
            ed().createObject({{"type", "GameObject"}, {"name", "Lamp"}, {"position", {2.0f, 1.0f, 0.0f}},
                               {"components", ve::Json::array({{{"type", "PointLight"}, {"fields", {{"range", 7.5f}}}},
                                                               {{"type", "NoSuchType"}, {"fields", {{"answer", 42}}}}})}},
                              nullptr, "Create Lamp");
            check("an edit is an unsaved change", ed().unsavedChanges());
            check("a mood and a layer are files", ed().createAsset("music/Quiet.mood", {{"tracks", "audio/long.wav"}}) && ed().createAsset("ambience/Hum.ambience", {{"loop", "audio/short.wav"}, {"fadeTime", 0.05f}}));
            ed().createObject({{"type", "GameObject"}, {"name", "Calm"},
                               {"components", ve::Json::array({{{"type", "MusicPlayer"}, {"fields", {{"moods", "music/Quiet.mood"}, {"mood", "Quiet"}}}},
                                                               {{"type", "AmbiencePlayer"}, {"fields", {{"layers", "ambience/Hum.ambience"}}}},
                                                               {{"type", "AudioSource"}, {"fields", {{"clip", "audio/short.wav"}, {"spatial", false}, {"playOnStart", true}}}}})}},
                              nullptr, "Create Calm");
            m_heardSince = time().realTime;
            next();
            break;
        case 1:
            if (m_wait < 20 || time().realTime < m_heardSince + 1.0f) return; // (the sound is 0.3 s)
            shot("edit");
            if (audio().available()) {
                check("sounds and ambience play in Edit mode", sound() && !sound()->isPlaying() && ambience() && ambience()->playing("Hum")); // (the sound came to its end)
                check("but no music", audio().music().currentTrack().empty() && audio().music().audibleTracks().empty());
            }
            check("the crate waits in Edit mode", std::abs(crateY() - 2.0f) < 0.01f, std::to_string(crateY()));
            ed().setMode(ve::Editor::Mode::Off);
            check("there is no game to go back to", ed().mode() == ve::Editor::Mode::Edit);
            scene().spawn("Made while editing"); // (as a DayNightCycle makes its sun)
            m_taa = renderer().settings().temporalAA;
            ed().play();
            check("playing", ed().mode() == ve::Editor::Mode::Play);
            m_heardSince = time().realTime;
            {
                // What a game does: makes a player with a camera, and sets options of its own.
                ve::GameObject& player = scene().spawn("Made by the game");
                player.transform().setPosition({3.0f, 41.0f, 7.0f});
                player.addComponent<ve::Camera>().priority = 5;
                renderer().settings().temporalAA = !m_taa;
            }
            next();
            break;
        case 2:
            if (m_wait < 90 || time().realTime < m_heardSince + 1.0f) return;
            if (audio().available()) {
                check("Play has the ambience", ambience() && ambience()->playing("Hum"));
                check("and the scene's music", audio().music().currentMood() == "Quiet" && !audio().music().currentTrack().empty(), audio().music().currentTrack());
            }
            shot("play");
            check("the view is the game's camera", glm::distance(glm::vec3(renderer().frameData().camera.position), glm::vec3(3.0f, 41.0f, 7.0f)) < 0.1f);
            check("the crate fell", crateY() < 1.2f && crateY() > 0.3f, std::to_string(crateY()));
            // (A game's pause menu: its time stands still, and its Quit is pressed.)
            engine().time().timeScale = 0.0f;
            engine().quit();
            next();
            break;
        case 3:
            if (m_wait < 3) return;
            check("the game's Quit only stops playing", ed().mode() == ve::Editor::Mode::Edit);
            check("what the game made is gone", !scene().find("Made by the game"));
            check("what was made while editing is not", scene().find("Made while editing") != nullptr);
            check("the renderer's options are back", renderer().settings().temporalAA == m_taa);
            check("time goes on", engine().time().timeScale == 1.0f);
            if (audio().available()) {
                check("Stop ends the music", audio().music().currentTrack().empty() && audio().music().audibleTracks().empty());
                check("not the ambience", ambience() && ambience()->playing("Hum"));
            }
            check("Stop puts it back", std::abs(crateY() - 2.0f) < 0.01f, std::to_string(crateY()));
            check("saved", ed().saveScene(ed().scenePath()) && !ed().unsavedChanges());
            if (ambience()) ambience()->volume = 0.0f;
            next();
            break;
        case 4:
            if (m_wait < 60) return;
            check("ambience follows its settings after Stop", ambience() && !ambience()->playing("Hum"));
            finish();
            break;
        default: break;
        }
    }

    void settings()
    {
        auto* fog = renderer().graph().findPass<vfx::VolumetricFogPass>();
        auto* air = scene().findFirst<vfx::SceneEnvironment>();
        switch (m_step) {
        case 0:
            if (m_wait < 20) return;
            if (!check("a new scene has an environment", air != nullptr)) return finish();
            m_session.editEnvironment();
            check("the menu selects it", ed().selected() == air);
            shot("environment_clear");
            next();
            break;
        case 1:
            if (m_wait < 3) return;
            air->fogDensity = 0.08f;
            air->cloudCover = 0.9f;
            next();
            break;
        case 2:
            if (m_wait < 60) return;
            check("thick fog shows in the editor", fog && fog->density == 0.08f);
            shot("environment_fog");
            check("saved with the scene", ed().saveScene("scenes/foggy.json"));
            next();
            break;
        case 3:
            if (m_wait < 3) return;
            ed().newScene();
            next();
            break;
        case 4: {
            if (m_wait < 5) return;
            check("another scene has its own", fog->density == 0.004f, std::to_string(fog->density));
            if (air) air->destroy();
            next();
            break;
        }
        case 5: {
            if (m_wait < 5) return;
            check("without one the effects are as they were", fog->density == 0.004f, std::to_string(fog->density));
            ed().openScene("scenes/foggy.json");
            next();
            break;
        }
        case 6: {
            if (m_wait < 5) return;
            check("the foggy scene is foggy again", air && fog->density == 0.08f, std::to_string(fog->density));
            ve::GameProject& p = m_session.project();
            p.passes["Bloom"] = false;
            p.passes["Contact shadows"] = true;
            p.passes["Screen-space GI"] = true;
            p.renderer.temporalAA = true;
            p.renderer.directionalShadowResolution = 1024;
            p.windowMode = ve::WindowMode::Borderless;
            p.width = p.height = 0;
            check("the project's settings are saved", m_session.settings().apply(), m_session.settings().error());
            m_session.settings().open = true;
            next();
            break;
        }
        case 7: {
            if (m_wait < 30) return;
            const auto* bloom = renderer().graph().findPass("Bloom");
            const auto* contact = renderer().graph().findPass("Contact shadows");
            check("passes follow", bloom && !bloom->enabled && contact && contact->enabled);
            check("the renderer follows", renderer().settings().temporalAA && renderer().settings().directionalShadowResolution == 1024);
            shot("project_settings");
            next();
            break;
        }
        case 8:
            if (m_wait < 3) return;
            finish();
            break;
        default: break;
        }
    }

    void reopen()
    {
        switch (m_step) {
        case 0: {
            ve::GameObject* lamp = scene().find("Lamp");
            auto* light = lamp ? lamp->getComponent<ve::PointLight>() : nullptr;
            check("the saved object is there", light && std::abs(light->range - 7.5f) < 1e-3f);
            const std::string json = lamp ? ve::SceneSerializer::serializeObject(*lamp).dump() : std::string();
            check("a component of an unknown type kept its data", json.find("\"NoSuchType\"") != std::string::npos && json.find("\"answer\":42") != std::string::npos);
            bool asked = false;
            ed().confirmUnsaved([&] { asked = true; });
            check("no question without changes", asked);
            ed().openScene("scenes/damaged.json"); // (written by test_editor.py)
            next();
            break;
        }
        case 1:
            if (m_wait < 5) return;
            check("a damaged scene file leaves the open one alone", scene().find("Lamp") && ed().scenePath() == "scenes/main.json", ed().scenePath());
            ed().newScene();
            next();
            break;
        case 2:
            if (m_wait < 5) return;
            check("the view starts at the scene's camera", renderer().frameData().camera.position.y > 1.0f);
            check("a new scene starts lit, unsaved", scene().find("Sun") && !scene().find("Lamp") && ed().scenePath().empty());
            if (ve::GameObject* camera = scene().find("Camera")) camera->destroy();
            ed().play();
            next();
            break;
        case 3:
            if (m_wait < 5) return;
            check("without a Camera it plays from the editor's view", renderer().frameData().camera.position != glm::vec3(0.0f));
            shot("no_camera");
            ed().setMode(ve::Editor::Mode::Edit);
            finish();
            break;
        default: break;
        }
    }

    // --- Code (the sources come from veditor/testdata) ---
    using Build = CodeBuild::State;
    std::filesystem::path codeFile(const char* name) const { return std::filesystem::path(m_folder) / "code" / name; }
    static std::string read(const std::filesystem::path& p)
    {
        std::ifstream in(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
    static void replace(std::string& s, const std::string& from, const std::string& to)
    {
        if (const size_t at = s.find(from); at != std::string::npos) s.replace(at, from.size(), to);
    }
    void write(const char* name, const std::string& text)
    {
        std::ofstream(codeFile(name), std::ios::binary) << text;
        m_since = std::chrono::steady_clock::now();
        m_builds = m_session.build().builds();
        m_version = m_session.codeVersion();
    }
    float sinceWrite() const { return std::chrono::duration<float>(std::chrono::steady_clock::now() - m_since).count(); }
    bool loadedAgain() const { return m_session.codeVersion() > m_version; }
    bool builtAgain() const { return m_session.build().builds() > m_builds; }
    ve::Json field(const char* object, const char* type, const char* name)
    {
        ve::GameObject* o = scene().find(object);
        if (!o) return {};
        const ve::Json j = ve::SceneSerializer::serializeObject(*o);
        for (const ve::Json& c : j["components"])
            if (c.value("type", "") == type) return c.contains("fields") ? c["fields"].value(name, ve::Json()) : ve::Json();
        return {};
    }

    void code()
    {
        switch (m_step) {
        case 0:
            if (m_session.codeVersion() == 0 && m_session.build().state() != Build::Failed) return;
            if (!check("the project's code is built and loaded", m_session.codeVersion() == 1, m_session.codeError())) return finish();
            check("its component is known to the inspector", ve::TypeRegistry::get().find("Spin") && ve::TypeRegistry::get().find("Spin")->isComponent);
            ed().createObject({{"type", "GameObject"}, {"name", "Fan"}, {"components", ve::Json::array({{{"type", "Spin"}, {"fields", {{"speed", 3.0f}}}}})}}, nullptr, "Create Fan");
            m_id = scene().find("Fan")->id();
            {
                const ve::TypeInfo* potion = ve::TypeRegistry::get().ofAsset("x.potion");
                check("so is its kind of asset", potion && potion->asset.title == "Potion" && ed().createAsset("potions/Healing.potion"));
                ed().openAsset("potions/Healing.potion");
            }
            next();
            break;
        case 1: {
            if (m_wait < 5) return;
            shot("code");
            check("an object uses it", field("Fan", "Spin", "speed") == 3.0f && field("Fan", "Spin", "answer") == 1);
            std::string s = read(codeFile("Spin.cpp")); // another layout, one more field
            replace(s, "return 1;", "return 2;");
            replace(s, "//EXTRA_MEMBER", "std::string before = \"x\"; float height = 0.5f;");
            replace(s, "//EXTRA_FIELD", "t.field(\"height\", &Spin::height);");
            write("Spin.cpp", s);
            next();
            break;
        }
        case 2:
            if (!loadedAgain() && sinceWrite() < 20.0f && m_session.build().state() != Build::Failed) return;
            check("a change is in the running editor", field("Fan", "Spin", "answer") == 2, "after " + std::to_string(sinceWrite()) + " s");
            check("within 2 s", sinceWrite() < 2.0f, std::to_string(sinceWrite()) + " s");
            check("fields keep their values, new ones their default", field("Fan", "Spin", "speed") == 3.0f && field("Fan", "Spin", "height") == 0.5f);
            check("the object kept its id", scene().find("Fan")->id() == m_id);
            ed().asset().refresh();
            check("its asset is still open, as the new code has it", ed().asset().path() == "potions/Healing.potion" && ed().asset().type() && ed().asset().type() == ve::TypeRegistry::get().ofAsset("x.potion") &&
                  ed().asset().parts().size() == 1 && ed().asset().parts()[0].fields.size() == 1);
            write("Broken.cpp", "int fine;\nint broken = nonsense;\n");
            next();
            break;
        case 3: {
            if (!builtAgain() && sinceWrite() < 20.0f) return;
            const auto& messages = m_session.build().messages();
            check("a mistake is listed", m_session.build().state() == Build::Failed && !messages.empty() && messages[0].error, m_session.build().output());
            check("with its file and line", !messages.empty() && messages[0].file.filename() == "Broken.cpp" && messages[0].line == 2);
            check("the older code keeps running", !loadedAgain() && field("Fan", "Spin", "answer") == 2);
            next();
            break;
        }
        case 4:
            if (m_wait < 20) return;
            if (m_wait == 20) shot("error");
            if (m_wait < 24) return;
            std::filesystem::remove(codeFile("Broken.cpp"));
            otherEngine();
            write("Spin.cpp", read(codeFile("Spin.cpp")) + "\n");
            next();
            break;
        case 5: { // again and again, with the scene open
            if (!loadedAgain() && sinceWrite() < 20.0f) return;
            check("reloaded " + std::to_string(++m_rounds) + "x", loadedAgain() && field("Fan", "Spin", "speed") == 3.0f, "after " + std::to_string(sinceWrite()) + " s");
            if (m_rounds < 6) {
                write("Spin.cpp", read(codeFile("Spin.cpp")) + "// " + std::to_string(m_rounds) + "\n");
                return;
            }
            check("undo still knows the object", (ed().undo(), !scene().find("Fan") || scene().find("Fan")->isDestroyed()));
            check("nothing was caught", m_session.faults().empty());
            finish();
            break;
        }
        default: break;
        }
    }

    /// Leaves the build folder as the editor of another checkout would: CMake remembers that engine.
    void otherEngine()
    {
        const auto out = m_session.project().generated() / "build" / "out", other = out / "other-engine";
        std::filesystem::create_directories(other);
        std::ofstream(other / "VulkanEngineConfig.cmake") << "message(FATAL_ERROR \"the engine of another checkout\")\n";
        std::string cache = read(out / "CMakeCache.txt");
        const size_t at = cache.find("VulkanEngine_DIR:PATH=");
        check("CMake remembers an engine", at != std::string::npos);
        if (at == std::string::npos) return;
        cache.replace(at, cache.find('\n', at) - at, "VulkanEngine_DIR:PATH=" + other.generic_string());
        std::ofstream(out / "CMakeCache.txt", std::ios::binary) << cache;
    }

    void faults()
    {
        switch (m_step) {
        case 0:
            if (m_session.codeVersion() == 0 && m_session.build().state() != Build::Failed) return;
            if (!check("loaded", m_session.codeVersion() == 1, m_session.codeError())) return finish();
            for (const char* kind : {"null", "divide", "stack", "throw"}) {
                ed().createObject({{"type", "GameObject"}, {"name", kind}, {"components", ve::Json::array({{{"type", "Mistake"}, {"fields", {{"kind", kind}}}}})}}, nullptr, "Create");
                scene().find(kind)->runInEditor = true;
            }
            next();
            break;
        case 1: {
            if (m_wait < 30) return;
            shot("faults");
            const auto& f = m_session.faults();
            check("four mistakes caught, each once", f.size() == 4, std::to_string(f.size()));
            for (const auto& c : f) {
                check("  " + c.object + ": " + c.fault.summary(), c.count == 1 && !c.fault.stack.empty());
                if (c.object == "null") check("  its file and line", std::filesystem::path(c.fault.file).filename() == "Mistakes.cpp" && c.fault.line == lineOf("LINE null"), std::to_string(c.fault.line));
            }
            check("the other objects go on", scene().find("Crate") != nullptr);
            ed().play();
            next();
            break;
        }
        case 2:
            if (m_wait < 20) return;
            check("playing here: the GameModule spawned its player", scene().find("Player") != nullptr);
            write("Mistakes.cpp", read(codeFile("Mistakes.cpp")) + "\n");
            next();
            break;
        case 3:
            if (!loadedAgain() && sinceWrite() < 20.0f) return;
            if (m_wait < 5) return;
            check("the code changed while playing", loadedAgain() && ed().mode() == ve::Editor::Mode::Play && scene().find("Player") != nullptr);
            ed().setMode(ve::Editor::Mode::Edit);
            next();
            break;
        case 4:
            if (m_wait < 5) return;
            check("Stop takes what the game made", scene().find("Player") == nullptr);
            check("and puts the scene back", std::abs(crateY() - 2.0f) < 0.01f, std::to_string(crateY()));
            finish();
            break;
        default: break;
        }
    }

    int lineOf(const std::string& mark) const
    {
        std::istringstream in(read(codeFile("Mistakes.cpp")));
        std::string line;
        for (int n = 1; std::getline(in, line); ++n)
            if (line.find(mark) != std::string::npos) return n;
        return 0;
    }

    void play()
    {
        static const char* const kinds[] = {"quit", "null", "abort", "heap", "loop"};
        if (m_step == 0) {
            if (m_session.codeVersion() == 0 && m_session.build().state() != Build::Failed) return;
            if (!check("loaded", m_session.codeVersion() == 1, m_session.codeError())) return finish();
            next();
            return;
        }
        if (m_step > int(std::size(kinds))) {
            finish();
            return;
        }
        const std::string kind = kinds[m_step - 1];
        if (!m_session.game().running() && !m_waiting) {
#ifdef _WIN32
            _putenv_s("VE_TEST_GAME", kind.c_str()); // (the game inherits it)
#endif
            m_session.playStandalone();
            m_waiting = true;
            return;
        }
        const GameRun& game = m_session.game();
        if (kind == "loop") {
            // (It hangs once its scene is in place.)
            if (game.running() && game.log().find("the scene is in place") == std::string::npos) return;
            if (game.running() && m_wait < 100000) {
                if (m_hung++ < 60) return;
                check("a game that hangs is still there", game.running());
                shot("game_running");
                m_session.stopGame();
            }
            check("Stop ends it", !game.running());
        } else {
            if (game.running()) return;
            const auto& crash = game.crash();
            const std::string& r = game.result();
            if (kind == "quit") check("a game that ends normally says nothing", r.empty(), r + game.log());
            if (kind == "quit") check("it was given the scene's objects", game.log().find("in place, 0 roots") == std::string::npos && game.log().find(" roots") != std::string::npos, game.log());
            if (kind == "null") check("null pointer: file and line", crash && std::filesystem::path(crash->file).filename() == "Mistakes.cpp" && crash->line == lineOf("LINE player"), r);
            if (kind == "abort") check("abort(): reported, with its caller", crash && r.find("abort") != std::string::npos && crash->line > 0, r);
            if (kind == "heap") check("heap corruption: named", r.find("heap corruption") != std::string::npos, r);
            if (kind != "quit" && kind != "heap") check("  a dump to open", std::filesystem::exists(std::filesystem::path(m_folder) / ".ve/crashes/crash.dmp"));
            std::fprintf(stderr, "[veditor]        (%s after %.1f s)\n", r.c_str(), game.seconds());
        }
        check("  the editor goes on", ed().mode() == ve::Editor::Mode::Edit);
        m_waiting = false;
        next();
    }

    void project()
    {
        switch (m_step) {
        case 0:
            if (m_session.codeVersion() == 0 && m_session.build().state() != Build::Failed) return;
            if (!check("its code builds and loads", m_session.codeVersion() == 1, m_session.codeError())) return finish();
            if (const auto other = ve::env::get("VEDITOR_AUTOTEST_SCENE")) ed().openScene(std::string(*other));
            next();
            break;
        case 1: {
            if (m_wait < 90) return; // (its foliage and effects settle)
            std::string missing;
            size_t objects = 0;
            for (const auto& o : scene().objects()) {
                if (o->isDestroyed()) continue;
                ++objects;
                if (const auto* m = o->getComponent<ve::MissingType>()) missing += o->name() + " (" + m->typeName() + ") ";
            }
            check("every type in the scene is known", missing.empty(), missing);
            check("opening it changes nothing", !ed().unsavedChanges());
            std::fprintf(stderr, "[veditor]        (%zu objects)\n", objects);
            shot("project_edit");
            m_lights = lights();
            ed().play();
            next();
            break;
        }
        case 2:
            if (engine().loading() || m_wait < 120) return;
            check("it plays in the editor's view", ed().mode() == ve::Editor::Mode::Play && m_session.faults().empty() && !m_session.game().running());
            if (const ve::GameObject* player = scene().find("Player")) {
                const glm::vec3 eye(renderer().frameData().camera.position), feet = player->transform().position();
                check("the view is the player's", glm::distance(eye, feet) < 3.0f, std::to_string(glm::distance(eye, feet)) + " m away");
                if (const ve::GameObject* start = scene().find("PlayerStart")) {
                    const glm::vec3 at = start->transform().position();
                    check("the player is at the scene's start", glm::distance(glm::vec2(at.x, at.z), glm::vec2(feet.x, feet.z)) < 2.0f);
                }
            }
            shot("project_play_here");
            engine().quit(); // (as its menu's Quit does)
            next();
            break;
        case 3:
            if (m_wait < 90) return;
            shot("project_stopped");
            check("the scene is lit as before", lights() == m_lights, std::to_string(lights()) + " lights, not " + std::to_string(m_lights));
            check("its Quit stops it, and the scene is as it was", ed().mode() == ve::Editor::Mode::Edit && !ed().unsavedChanges());
#ifdef _WIN32
            _putenv_s("VE_BENCH", "4,62"); // (the game inherits it: some frames, then it quits)
            if (const auto dir = ve::env::get("VEDITOR_SHOTS")) {
                _putenv_s("VE_CAPTURE", (std::string(*dir) + "/project_play.png").c_str());
                _putenv_s("VE_CAPTURE_FRAME", "60");
            }
#endif
            next();
            break;
        case 4:
            if (m_wait < 5) return;
            m_session.playStandalone();
            next();
            break;
        default: {
            const GameRun& game = m_session.game();
            if (game.running()) return;
            check("it plays and ends normally", game.result().empty() && game.log().find("[bench]") != std::string::npos, game.result() + game.log());
            finish();
        }
        }
    }

    // With what an editor leaves that died with unsaved changes while loading code (test_editor.py).
    void recover()
    {
        switch (m_step) {
        case 0:
            check("code that was loading when the editor died waits", m_session.safeStart() && m_session.codeVersion() == 0);
            check("unsaved work is offered", m_session.canRecover());
            m_session.recover(true);
            next();
            break;
        case 1:
            if (m_wait < 5) return;
            check("and opened", scene().find("Unsaved") != nullptr && ed().unsavedChanges() && ed().scenePath() == "scenes/main.json", ed().scenePath());
            m_session.loadAnyway();
            next();
            break;
        case 2:
            if (m_session.codeVersion() == 0 && m_wait < 2000) return;
            check("the code loads when asked", m_session.codeVersion() == 1);
            finish();
            break;
        default: break;
        }
    }

    std::string m_folder = std::string(ve::env::get("VEDITOR_AUTOTEST_PROJECT").value_or(""));
    std::chrono::steady_clock::time_point m_since{};
    int m_builds = 0, m_version = 0, m_rounds = 0, m_hung = 0;
    uint64_t m_id = 0;
    bool m_waiting = false;
    std::string m_name;
    Session& m_session;
    int m_step = 0, m_wait = 0, m_engineFrames = 0;
    int m_lights = 0;          ///< suns and moons before Play
    bool m_taa = false;        ///< RendererSettings::temporalAA before Play
    float m_heardSince = 0.0f; ///< when a wait for sound began (real seconds)
    bool m_failed = false;
};

} // namespace

void startAutoTest(ve::Engine& engine, Session& session)
{
    if (const auto name = ve::env::get("VEDITOR_AUTOTEST"); name && !name->empty()) engine.scene().spawn<AutoTest>(std::string(*name), session);
}

int autoTestResult() { return g_result; }

} // namespace veditor
