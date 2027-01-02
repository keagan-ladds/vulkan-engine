// Game projects (docs/29-game-projects.md), the parts that need no second
// program: the project file, scenes with types no code registers, and child
// processes. tools/test_editor.py checks the editor itself.

#include "TestUtil.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/app/VideoSettings.hpp>
#include <ve/assets/AssetData.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/audio/Music.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Process.hpp>
#include <ve/core/Window.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/MissingType.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/SaveGame.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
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
        j["window"]["icon"] = "wide";
        j["window"]["width"] = "not a number";
        std::ofstream(p->file()) << j.dump();
        p = ve::GameProject::open(p->file(), &error); // (the file works as well as the folder)
        ctx.check("opened by its file", p && p->name == "Test Game", error);
        ctx.check("a value of the wrong type is ignored", p && p->width == 1600);
        if (p) {
            p->startScene = "scenes/other.json";
            p->renderer.rayTracing = false;
            ctx.check("saved", p->save(&error), error);
        }
        j = ve::Json::parse(std::ifstream(folder / ve::GameProject::kFileName));
        ctx.check("unknown settings kept", j["later"]["a"] == 1 && j["window"]["icon"] == "wide");
        p = ve::GameProject::open(folder, &error);
        ctx.check("changes read back", p && p->startScene == "scenes/other.json" && !p->renderer.rayTracing);
        // Where its code is: a folder inside the project, never outside it.
        const auto codeIn = [&](const char* at) {
            j["code"] = at;
            std::ofstream(folder / ve::GameProject::kFileName) << j.dump();
            const auto q = ve::GameProject::open(folder, &error);
            return q ? q->codeFolder : std::string("not opened");
        };
        ctx.check("its code is in \"code\"", p && p->codeFolder == "code" && !j.contains("code"));
        ctx.check("or in the folder it names", codeIn("source/game") == "source/game");
        ctx.check("one outside the project is ignored", codeIn("../elsewhere") == "code" && codeIn("C:/Windows") == "code" && codeIn("/etc") == "code");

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

/// A struct of game code as a kind of asset file (TypeBuilder::asset).
class AssetTypes : public Test {
    struct Weapon {
        float damage = 10.0f;
        std::string model;
    };
    struct WeaponNow { // (the same type after the code was changed and loaded anew)
        std::string model;
        float damage = 20.0f;
        int ammo = 6;
    };
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        ve::TypeRegistry& types = ve::TypeRegistry::get();
        const auto kinds = [&] {
            std::string all;
            for (const ve::TypeInfo* t : types.assetTypes()) all += t->category + "/" + t->asset.title + " ";
            return all;
        };
        const int first = types.beginModule();
        types.add<Weapon>("TestWeapon", [](ve::TypeBuilder<Weapon>& t) {
            t.category("Testing").asset({.extension = ".testweapon", .title = "Weapon"});
            t.field("damage", &Weapon::damage);
            t.field("model", &Weapon::model).assets(".gltf");
        });
        types.endModule();
        const ve::TypeInfo* type = types.ofAsset("weapons/bow.testweapon");
        ctx.check("a file's type by its extension", type && type == types.find("TestWeapon") && !types.ofAsset("weapons.testweapon/bow") && !types.ofAsset("bow") && !types.ofAsset("bow.json"));
        if (!type) return ctx.fail("no type");
        ctx.check("with usual names", type->asset.folder == "testweapons" && type->asset.badge == "TES", type->asset.folder + " " + type->asset.badge);
        ctx.check("listed by category, with the engine's own", kinds().find("Testing/Weapon") != std::string::npos && kinds().find("Audio/Music mood") != std::string::npos && kinds().find("World/Biome") != std::string::npos, kinds());
        ctx.check("no object or component", !type->creatable && !type->spawn && !type->addTo);

        const std::string path = "testbed/bow.testweapon";
        ve::DataAssets::set(path, {{"damage", 35.0f}});
        const auto bow = ve::assetData<Weapon>(path);
        ctx.check("read: the file's values, defaults for the others", bow->damage == 35.0f && bow->model.empty());
        ctx.check("made once", ve::assetData<Weapon>(path) == bow);
        ve::DataAssets::set("testbed/other.testweapon", {{"damage", 1.0f}});
        ctx.check("another file's change leaves it", ve::assetData<Weapon>(path) == bow);
        ve::DataAssets::set(path, {{"damage", 50.0f}, {"model", "bow.gltf"}});
        ctx.check("its own makes it again", ve::assetData<Weapon>(path)->damage == 50.0f && ve::assetData<Weapon>(path)->model == "bow.gltf" && bow->damage == 35.0f);
        ctx.check("no file named: the defaults", ve::assetData<Weapon>("")->damage == 10.0f);
        ctx.check("written with a version", ve::assetToJson(*type, bow.get()) == ve::Json{{"damage", 35.0f}, {"model", ""}, {"version", 1}});

        const int second = types.beginModule();
        types.add<WeaponNow>("TestWeapon", [](ve::TypeBuilder<WeaponNow>& t) {
            t.category("Testing").asset({.extension = ".testweapon", .title = "Weapon"});
            t.field("damage", &WeaponNow::damage);
            t.field("ammo", &WeaponNow::ammo);
        });
        types.endModule();
        types.removeModule(first);
        ctx.check("code loaded anew reads the same file", types.ofAsset(path) != type && ve::assetData<WeaponNow>(path)->damage == 50.0f && ve::assetData<WeaponNow>(path)->ammo == 6);
        types.removeModule(second);
        ctx.check("without the code it is no type any more", !types.ofAsset(path) && kinds().find("Testing/") == std::string::npos);
        ctx.pass();
    }
};
TB_TEST(AssetTypes, "assets.data_types", "A struct registered with an extension is a kind of asset file: found, read, changed, reloaded with its code");

/// Strings that hold lists, and what the editor offers for them.
class FieldLists : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        using Items = std::vector<ve::FieldItem>;
        const auto field = [](const char* type, const char* name) -> const ve::FieldInfo* {
            for (const ve::FieldInfo& f : ve::TypeRegistry::get().find(type)->fields)
                if (f.name == name) return &f;
            return nullptr;
        };
        const ve::FieldInfo* tracks = field("MusicMood", "tracks");
        const ve::FieldInfo* biomes = field("AmbientLayer", "biomes");
        const ve::FieldInfo* mesh = field("FoliageType", "mesh");
        const ve::FieldInfo* states = field("FoliageType", "states");
        if (!ctx.check("the fields are there", tracks && biomes && mesh && states)) return ctx.fail("no field");
        ctx.check("files", ve::splitFieldItems(tracks->list, "a.ogg; b.ogg ;") == Items{{"a.ogg", ""}, {"b.ogg", ""}});
        ctx.check("written the way scenes have them", ve::joinFieldItems(tracks->list, {{"a.ogg", ""}, {"", ""}, {"b.ogg", ""}}) == "a.ogg; b.ogg");
        ctx.check("weights", ve::splitFieldItems(biomes->list, "Savannah:1, Swamp : -0.5") == Items{{"Savannah", "1"}, {"Swamp", "-0.5"}});
        ctx.check("written", ve::joinFieldItems(biomes->list, {{"Savannah", "1"}, {"Swamp", "-0.5"}}) == "Savannah:1, Swamp:-0.5");
        ctx.check("variants keep their separator", ve::joinFieldItems(mesh->list, ve::splitFieldItems(mesh->list, "a.glb | b.glb"), "a.glb | b.glb") == "a.glb | b.glb");
        ctx.check("levels theirs", ve::joinFieldItems(mesh->list, ve::splitFieldItems(mesh->list, "a.glb; b.glb"), "a.glb; b.glb") == "a.glb; b.glb");
        ctx.check("texts", ve::joinFieldItems(states->list, ve::splitFieldItems(states->list, "Stump = a.glb;Picked=b")) == "Stump = a.glb; Picked = b");
        ve::GameObject::engine().scene().spawn<ve::GameObject>("Music").addComponent<ve::MusicPlayer>().moods = "music/Tense.mood";
        const auto moods = field("MusicZone", "mood")->choices(nullptr);
        ctx.check("a mood is chosen from the scene's", moods.size() == 1 && moods[0].value == "Tense");
        size_t asked = 0;
        for (const ve::TypeInfo* t : ve::TypeRegistry::get().all(true))
            for (const ve::FieldInfo& f : t->fields)
                if (f.choices) f.choices(nullptr), ++asked;
        ctx.check("every list of names can be made without an object", asked > 20, std::to_string(asked));
        ctx.pass();
    }
};
/// Numbers the editor shows in another way than they are stored, and fields that depend on others.
class FieldsShown : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        using ve::FieldShown;
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        for (const FieldShown how : {FieldShown::AsStored, FieldShown::Degrees, FieldShown::Size, FieldShown::Slope})
            ctx.check("there and back", near(ve::toStored(how, ve::toShown(how, 0.25)), 0.25) && near(ve::toShown(how, 0.0), 0.0) && near(ve::toStored(how, 0.0), 0.0), std::to_string(int(how)));
        ctx.check("radians are shown in degrees", near(ve::toShown(FieldShown::Degrees, 3.14159265358979), 180.0));
        ctx.check("a frequency as a size", near(ve::toShown(FieldShown::Size, 0.05), 20.0));
        ctx.check("a slope as an angle", near(ve::toShown(FieldShown::Slope, 1.0), 90.0) && near(ve::toShown(FieldShown::Slope, 0.5), 60.0));
        ve::FoliageArea area;
        bool found = false;
        for (const ve::FieldInfo& f : ve::TypeRegistry::get().find("FoliageArea")->fields) {
            if (f.name != "width") continue;
            found = bool(f.usable);
            if (!found) break;
            area.spline = false;
            ctx.check("no effect without a spline", !f.usable(&area));
            area.spline = true;
            ctx.check("an effect with one", f.usable(&area));
        }
        ctx.check("a field can say when it has an effect", found);

        // A handier view of a stored value is not written to files, and can still be read and set.
        auto& ground = ve::GameObject::engine().scene().spawn<ve::Terrain>("Ground");
        ground.size = 32.0f;
        const ve::TypeInfo& type = *ve::TypeRegistry::get().find("Terrain");
        const ve::FieldInfo* length = type.field("waveLengthX");
        const ve::FieldInfo* rock = type.field("rockMaterial");
        if (!ctx.check("the terrain's are there", length && rock)) return ctx.fail("no field");
        length->set(&ground, 50.0f);
        ctx.check("it changes what is stored", std::abs(ground.waves.y * 50.0f - 6.2831853f) < 1e-4f, std::to_string(ground.waves.y));
        const ve::Json saved = ve::SceneSerializer::serializeFields(type, &ground);
        ctx.check("only that is saved", saved.contains("waves") && !saved.contains("waveLengthX"));
        // A struct kept as JSON names its type, whose fields are that JSON's.
        const ve::TypeInfo* part = ve::TypeRegistry::get().find(rock->structure);
        ground.rockMaterial.albedo = "textures/a.png";
        const ve::Json material = rock->get(&ground);
        ctx.check("a struct's type is known", part && part->make);
        for (const auto& [key, value] : material.items()) ctx.check("its JSON has the type's fields", part && part->field(key), key);
        ground.destroy();
        ctx.pass();
    }
};
TB_TEST(FieldsShown, "scene.fields_shown", "Numbers shown as degrees, sizes and slopes, and fields that have an effect only with others");

TB_TEST(FieldLists, "scene.field_lists", "Fields that hold lists: split into items and written back unchanged, names to choose from");

TB_TEST(ModuleTypes, "project.module_types", "Types of loaded game code replace each other; a hook that fails switches its object off");
TB_TEST(ProjectFile, "project.file", "game.veproject: made, opened, saved; newer, damaged and occupied folders are refused");
TB_TEST(MissingTypes, "project.missing_types", "Scene objects of unregistered types keep their data through load and save");
TB_TEST(ChildProcess, "core.process", "Starting another program: output, environment, return value, ending it");

// What an options menu needs: the renderer's options by name, another
// resolution while running, and both there again at the next start.
class VideoSettings : public Test {
    int m_frame = 0;
    int m_covering = 0;
    bool m_saved = false;
    ve::DisplaySettings m_before;
    ve::RendererSettings m_renderer;

    static ve::Engine& engine() { return ve::Engine::get(); }
    void setup(Context&) override
    {
        m_before = engine().window().display();
        m_renderer = engine().renderer().settings();
    }
    void restore()
    {
        ve::applyRendererSettings(engine().renderer(), m_renderer);
        engine().window().setDisplay(m_before);
        std::error_code ec;
        fs::remove(ve::save::folder() / "config/video.json", ec);
    }
    void update(Context& ctx, float) override
    {
        ve::Window& window = engine().window();
        if (m_saved) return covering(ctx);
        if (m_frame++ == 0) {
            // Every option goes to JSON and back, whatever its value.
            ve::RendererSettings a, b;
            for (const ve::VideoSetting& s : ve::videoSettings()) {
                using Kind = ve::VideoSetting::Kind;
                s.set(a, s.kind == Kind::Bool ? ve::Json(!s.get(a).get<bool>()) : s.kind == Kind::Choice ? ve::Json(s.choices.back()) : ve::Json(s.max));
                ctx.check(s.key + " can be changed", s.get(a) != s.get(b) || s.get(b) == ve::Json(int(s.max)) || (s.kind == Kind::Float && s.get(b).get<float>() == s.max));
            }
            ve::rendererFromJson(ve::rendererToJson(a), b);
            ctx.check("all of them survive a file", ve::rendererToJson(a) == ve::rendererToJson(b));
            const ve::Json good = ve::rendererToJson(b);
            ve::rendererFromJson({{"upscaler", "magic"}, {"vsync", 3}, {"sunShadowResolution", "77"}, {"lodBias", "far"}}, b);
            ctx.check("nonsense in a file changes nothing", ve::rendererToJson(b) == good);
            ve::rendererFromJson({{"maxShadowDistance", 1e9}}, b);
            ctx.check("numbers are kept in range", b.maxShadowDistance == 2000.0f);

            const glm::ivec2 desktop = window.desktopResolution();
            const auto sizes = window.resolutions();
            ctx.check("the display's resolutions are known", desktop.x > 0 && !sizes.empty() && !window.displayNames().empty(),
                      std::to_string(desktop.x) + " x " + std::to_string(desktop.y) + ", " + std::to_string(sizes.size()) + " modes");
            ctx.check("each once, smallest first", std::is_sorted(sizes.begin(), sizes.end(), [](auto p, auto q) { return p.x != q.x ? p.x < q.x : p.y < q.y; }) &&
                                                       std::adjacent_find(sizes.begin(), sizes.end()) == sizes.end());
            ctx.check("another size is accepted", window.setDisplay({ve::WindowMode::Windowed, 800, 450}));
            ve::RendererSettings s = engine().renderer().settings();
            s.lodBias = 2.0f;
            s.directionalShadowResolution = 1024;
            ve::applyRendererSettings(engine().renderer(), s);
            return;
        }
        if (m_frame < 5) return;
        const VkExtent2D shown = engine().renderer().swapchain().extent();
        ctx.check("the picture follows", shown.width == 800 && shown.height == 450, std::to_string(shown.width) + " x " + std::to_string(shown.height));
        ctx.check("so do the renderer's options", engine().renderer().settings().lodBias == 2.0f && engine().renderer().settings().directionalShadowResolution == 1024);

        ve::EngineConfig next = engine().config();
        next.windowMode = ve::WindowMode::Borderless;
        ctx.check("saved", ve::saveVideoSettings(engine()));
        ctx.check("the next start has them", ve::loadVideoSettings(next) && next.width == 800 && next.height == 450 && next.windowMode == ve::WindowMode::Windowed &&
                                                 next.renderer.lodBias == 2.0f && next.renderer.directionalShadowResolution == 1024);
        std::error_code ec;
        fs::remove(ve::save::folder() / "config/video.json", ec);
        next = engine().config();
        ctx.check("nothing saved: the game's own", !ve::loadVideoSettings(next) && next.width == engine().config().width);
        m_saved = true;
        if (engine().renderer().settings().headless) {
            restore();
            ctx.pass();
        } else {
            window.setDisplay({ve::WindowMode::Borderless});
        }
    }
    // With a visible window: the modes that cover the display (its resolution stays as it is).
    void covering(Context& ctx)
    {
        ve::Window& window = engine().window();
        const int wait = 40; // frames each
        const int at = ++m_covering;
        if (at % wait != 0) return;
        const ve::WindowMode mode = at == wait ? ve::WindowMode::Borderless : ve::WindowMode::Fullscreen;
        const char* name = at == wait ? "borderless" : "fullscreen";
        if (at <= 2 * wait) {
            const glm::ivec2 desktop = window.desktopResolution();
            const ve::DisplaySettings now = window.display();
            const VkExtent2D shown = engine().renderer().swapchain().extent();
            const std::string sizes = std::to_string(shown.width) + " x " + std::to_string(shown.height);
            ctx.check(std::string(name) + " covers the display", now.mode == mode && int(shown.width) == desktop.x && int(shown.height) == desktop.y, sizes);
            window.setDisplay({at == wait ? ve::WindowMode::Fullscreen : ve::WindowMode::Windowed, at == wait ? 0 : 800, at == wait ? 0 : 450});
            return;
        }
        const VkExtent2D shown = engine().renderer().swapchain().extent();
        ctx.check("and back to a window", window.display().mode == ve::WindowMode::Windowed && shown.width == 800 && shown.height == 450);
        restore();
        ctx.pass();
    }
};

} // namespace
TB_TEST(VideoSettings, "project.video_settings", "Renderer options by name, another resolution while running, both saved for the next start");
