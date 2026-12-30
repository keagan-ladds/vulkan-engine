// Game projects (docs/29-game-projects.md), the parts that need no second
// program: the project file, scenes with types no code registers, and child
// processes. tools/test_editor.py checks the editor itself.

#include "TestUtil.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Process.hpp>
#include <ve/scene/MissingType.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/SceneSerializer.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace {

using namespace tb;
namespace fs = std::filesystem;

class ProjectFile : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        const fs::path folder = fs::temp_directory_path() / "ve_testbed_project";
        fs::remove_all(folder);
        std::string error;
        auto p = ve::GameProject::create(folder, "Test Game", &error);
        if (!ctx.check("made in a new folder", p.has_value(), error)) return ctx.fail("no project");
        ctx.check("start scene exists", fs::exists(p->assets() / p->startScene));
        ctx.check("a second one in the same folder is refused", !ve::GameProject::create(folder, "Other", &error) && error.find("empty") != std::string::npos, error);

        // Settings from a newer version survive a save.
        ve::Json j = ve::Json::parse(std::ifstream(p->file()));
        j["later"] = {{"a", 1}};
        j["window"]["mode"] = "wide";
        j["window"]["width"] = "not a number";
        std::ofstream(p->file()) << j.dump();
        p = ve::GameProject::open(p->file(), &error); // (the file works as well as the folder)
        ctx.check("opened by its file", p && p->name == "Test Game", error);
        ctx.check("a value of the wrong type is ignored", p && p->width == 1600);
        if (p) {
            p->startScene = "scenes/other.json";
            p->rayTracing = false;
            ctx.check("saved", p->save(&error), error);
        }
        j = ve::Json::parse(std::ifstream(folder / ve::GameProject::kFileName));
        ctx.check("unknown settings kept", j["later"]["a"] == 1 && j["window"]["mode"] == "wide");
        p = ve::GameProject::open(folder, &error);
        ctx.check("changes read back", p && p->startScene == "scenes/other.json" && !p->rayTracing);

        j["version"] = 1000;
        std::ofstream(folder / ve::GameProject::kFileName) << j.dump();
        ctx.check("a newer project is refused", !ve::GameProject::open(folder, &error) && error.find("newer") != std::string::npos, error);
        std::ofstream(folder / ve::GameProject::kFileName) << "{ oops";
        ctx.check("a damaged file is explained", !ve::GameProject::open(folder, &error) && error.find("damaged") != std::string::npos, error);
        ctx.check("a folder without a project is refused", !ve::GameProject::open(folder / "assets", &error));
        fs::remove_all(folder);
        ctx.pass();
    }
};

// A scene using types that aren't registered loads, shows what is missing and
// saves back exactly what it read.
class MissingTypes : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        const ve::Json scene = {{"version", 1},
            {"objects", {{{"id", "00000000000000a1"}, {"type", "test.Door"}, {"name", "Door"}, {"position", {1.0, 2.0, 3.0}},
                          {"fields", {{"open", 0.5}, {"key", "brass"}}},
                          {"components", {{{"type", "test.Hinge"}, {"enabled", false}, {"fields", {{"angle", 30}}}},
                                          {{"type", "PointLight"}, {"fields", {{"range", 4.0}}}}}}}}}};
        const auto made = ve::SceneSerializer::loadJson(ctx.root().scene(), scene);
        if (!ctx.check("the object loads", made.size() == 1)) return ctx.fail("nothing loaded");
        ve::GameObject& door = *made.front();
        door.setParent(&ctx.root(), false);
        const ve::MissingType* missing = ve::MissingType::ofObject(door);
        ctx.check("its class is known to be missing", missing && missing->typeName() == "test.Door");
        ctx.check("known components work", door.getComponent<ve::PointLight>() != nullptr);
        door.transform().setPosition({5.0f, 2.0f, 3.0f}); // (an edit)

        const ve::Json saved = ve::SceneSerializer::serializeObject(door);
        const ve::Json& before = scene["objects"][0];
        ctx.check("class and its fields saved back", saved["type"] == before["type"] && saved["fields"] == before["fields"], saved.dump());
        bool hinge = false;
        for (const ve::Json& c : saved["components"]) hinge |= c == before["components"][0];
        ctx.check("the unknown component is saved back as it was", hinge, saved["components"].dump());
        ctx.check("edits to the rest are saved", std::abs(saved["position"][0].get<float>() - 5.0f) < 1e-4f);
        ctx.pass();
    }
};

class ChildProcess : public Test {
    static bool wait(ve::Process& p, std::string* text, int seconds)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        while (p.running() && std::chrono::steady_clock::now() < end) {
            if (text) *text += p.takeOutput();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (text) *text += p.takeOutput();
        return !p.running();
    }
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
#ifdef _WIN32
        const fs::path shell = "cmd.exe";
        const std::vector<std::string> talk = {"/c", "echo %VE_TEST_WORD%& echo to-stderr 1>&2& exit 7"}, sleep = {"-n", "30", "127.0.0.1"};
        const fs::path sleeper = "ping.exe";
#else
        const fs::path shell = "sh";
        const std::vector<std::string> talk = {"-c", "echo $VE_TEST_WORD; echo to-stderr 1>&2; exit 7"}, sleep = {"30"};
        const fs::path sleeper = "sleep";
#endif
        ve::Process p;
        std::string text;
        ctx.check("starts", p.start(shell, talk, {.workingDirectory = {}, .environment = {{"VE_TEST_WORD", "hello there"}}, .captureOutput = true, .showWindow = false}), p.error());
        ctx.check("ends", wait(p, &text, 10));
        ctx.check("its return value", p.exitCode() == 7, std::to_string(p.exitCode()));
        ctx.check("environment and both outputs", text.find("hello there") != std::string::npos && text.find("to-stderr") != std::string::npos, text);

        ctx.check("a long one runs", p.start(sleeper, sleep, {.workingDirectory = {}, .captureOutput = true, .showWindow = false}) && p.running(), p.error());
        p.kill();
        ctx.check("and can be ended", !p.running() && p.exitCode() != -1);
        ctx.check("a missing program is an error", !p.start("no-such-program-anywhere", {}, {}) && !p.error().empty());
        ctx.pass();
    }
};

// What GameCode does with a project's code, without a DLL: the same type
// registered again by a newer module, and hooks that fail behind a guard.
class ModuleTypes : public Test {
    struct First : ve::Component {
        int answer = 1;
    };
    struct Second : ve::Component {
        int answer = 2;
        void update(float) override { throw std::runtime_error("on purpose"); }
    };
    struct Guard : ve::HookGuard {
        int failed = 0;
        std::string hook;
        bool run(ve::GameObject*, const char* name, void (*fn)(void*), void* argument) override
        {
            try {
                fn(argument);
                return true;
            } catch (const std::exception&) {
                ++failed;
                hook = name;
                return false;
            }
        }
    };

    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        ve::TypeRegistry& types = ve::TypeRegistry::get();
        const auto listed = [&] {
            int n = 0;
            for (const ve::TypeInfo* t : types.all(true)) n += t->name == "TestModuleType";
            return n;
        };
        const int first = types.beginModule();
        types.add<First>("TestModuleType", [](ve::TypeBuilder<First>& t) { t.field("answer", &First::answer); });
        types.endModule();
        const int second = types.beginModule();
        types.add<Second>("TestModuleType", [](ve::TypeBuilder<Second>& t) { t.field("answer", &Second::answer); });
        types.endModule();
        ctx.check("the newer module's type is the one in use", types.find("TestModuleType") && types.find("TestModuleType")->module == second && listed() == 1);
        types.removeModule(first);
        ctx.check("removing the old one leaves it", types.find("TestModuleType") && types.find("TestModuleType")->module == second);

        ve::Scene scene;
        Guard guard;
        scene.setHookGuard(&guard);
        ve::GameObject& bad = scene.spawn("Bad");
        bad.addComponent<Second>();
        ve::GameObject& good = scene.spawn("Good");
        scene.startPending();
        for (int i = 0; i < 3; ++i) scene.update(0.016f);
        ctx.check("a failing hook switches its object off, once", guard.failed == 1 && guard.hook == "update" && bad.faulted() && !good.faulted(),
                  std::to_string(guard.failed) + " " + guard.hook);
        bad.setFaulted(false);
        scene.update(0.016f);
        ctx.check("and on again when asked", guard.failed == 2);
        scene.setHookGuard(nullptr);

        types.removeModule(second);
        ctx.check("a removed module's types are gone", !types.find("TestModuleType") && listed() == 0);
        ctx.pass();
    }
};

TB_TEST(ModuleTypes, "project.module_types", "Types of loaded game code replace each other; a hook that fails switches its object off");
TB_TEST(ProjectFile, "project.file", "game.veproject: made, opened, saved; newer, damaged and occupied folders are refused");
TB_TEST(MissingTypes, "project.missing_types", "Scene objects of unregistered types keep their data through load and save");
TB_TEST(ChildProcess, "core.process", "Starting another program: output, environment, return value, ending it");

} // namespace
