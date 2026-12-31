// =============================================================================
// CookTool - vecook's code (ve/app/CookTool.hpp): cooks a game's assets ahead of time (the same cookers the engine
// runs on demand while you develop; see ve/assets/Cookers.hpp), and packages
// a release.
//
//   vecook                      cook everything new or changed into the game's cache
//   vecook --check              report what's stale or missing (exit code 1 if anything is)
//   vecook --force              cook everything again
//   vecook --clean              also delete cooked files whose source is gone
//   vecook --package <dir>      cook, then write a release: the game's executable
//                               (+ runtime libraries) and data.vepak (assets, cooked
//                               files and shaders; ve/core/Pack.hpp)
//       --loose                 ...as plain folders (assets/, cooked/, shaders/) instead
//       --game <name>           which executable (default: the only one next to vecook)
//       --level <n>             zstd level for the archive (default 9; 0 = store)
//   vecook --world <scene>      also cook that scene's world: terrain sectors, the
//                               foliage on them, environment maps, grass masks,
//                               the cubes of its reflection probes
//                               (repeatable; cooked/world/; --force: all; navmesh tiles
//                               are kept as the game builds them), and the impostors
//                               its foliage bakes (cooked/generated/impostors/)
//       --world-only            ...and nothing else: no asset is cooked ahead (those
//                               the scene uses are, if they are out of date)
//   vecook --out <dir> <assets folder>...
//
// Every cook also writes the generated data the program registered
// (ve/assets/GeneratedData.hpp: the clouds' noise volume and storm map, ...) to
// cooked/generated/, so the game doesn't compute it when it starts.
//
// The same from the game's own executable (`<game> --cook [options]`, calling
// ve::cookToolMain): it also knows the game's registered types, so prefab
// icons of game-defined objects can be rendered. vecook skips those (they're
// rendered and cached by the game when first shown).
//
// Defaults (vecook is built next to the game, in build/bin): the game's source
// assets folder (build/bin/ve-source-assets.txt, written by ve_setup_game),
// else build/bin/assets; the cache is build/bin/cooked, where the game looks.
//
// Most cooks are pure CPU work, spread over the worker threads. Cooks that
// need the renderer (models whose <model>.model asks for LODs / an impostor:
// impostors are rendered) run afterwards on the main thread, on a headless
// ve::Engine that vecook starts only when one is needed.
//
// Packaging: every file under the asset folders ships, except
//   - files a cooker takes (images, WAV / FLAC sounds, glTF models): their
//     cooked copies ship instead (cooked/<asset path>.<ext>); prefabs with an
//     "icon" section ship as they are, plus their cooked icon;
//   - files those are made from (a glTF's .bin buffers: in the .vemodel);
//   - cooker settings files (.texture, .audio, .model);
//   - hidden files / folders, Blender files and temporaries (*.blend, *.blend1,
//     *.tmp, *~), and anything matched by <assets>/.vepackignore: one glob per
//     line, '#' comments; '*' and '?' within a path segment, '**' across
//     segments; no '/' = matched against the file name; a trailing '/' = a folder.
// plus the compiled shaders (build/bin/shaders/*.spv), the generated data
// (cooked/generated/: e.g. the cloud noise and storm map, cooked above, and
// impostors the game baked) and cooked terrain sectors (cooked/world/).
// =============================================================================

#include "ve/world/TerrainMaps.hpp"
#include "ve/assets/DataAsset.hpp"
#include "ve/app/CookTool.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/Cookers.hpp>
#include <ve/assets/GeneratedData.hpp>
#include <ve/core/Engine.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/render/ReflectionProbes.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/ui/UiLayer.hpp>
#include <ve/world/ProbeCook.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/core/Jobs.hpp>
#include <ve/core/Pack.hpp>
#include <ve/core/Window.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

void usage()
{
    std::puts("usage: vecook [--out <cache dir>] [--force] [--check] [--clean] [--quiet] [assets folder...]\n"
              "       vecook --package <release dir> [--loose] [--game <executable>] [--level <0-19>] [...]\n"
              "       vecook --world <scene> [...]   also cook that scene's terrain, foliage, maps, grass and reflection probes (cooked/world/)\n"
              "       vecook --world-only --world <scene>   that, without cooking every asset first\n"
              "Cooks every cookable file under the asset folders into the cook cache (images -> BC4 / BC5 / BC7 KTX2,\n"
              "WAV / FLAC -> Ogg Vorbis, glTF -> .vemodel with LODs / impostors; settings: <file>.texture / .audio / .model). --package then writes a release folder:\n"
              "the game's executable and data.vepak (or, with --loose, assets/ cooked/ shaders/). See the header of\n"
              "engine/tools/vecook.cpp for what ships.");
}

struct Asset {
    fs::path source;
    std::string name; // asset path, relative to its folder ("textures/a.png"): the cache key and archive name
    const ve::Cooker* cooker = nullptr;
    fs::path cooked;  // cooker's output (if a cooker takes it)
};

// --- Globs (.vepackignore) ---------------------------------------------------------

bool globMatch(std::string_view p, std::string_view s)
{
    if (p.empty()) return s.empty();
    if (p.starts_with("**")) {
        p.remove_prefix(2);
        if (p.starts_with('/')) p.remove_prefix(1);
        for (size_t i = 0; i <= s.size(); ++i)
            if (globMatch(p, s.substr(i))) return true;
        return false;
    }
    if (p[0] == '*') {
        for (size_t i = 0; i <= s.size(); ++i) {
            if (globMatch(p.substr(1), s.substr(i))) return true;
            if (i < s.size() && s[i] == '/') break;
        }
        return false;
    }
    if (s.empty()) return false;
    if (p[0] == '?' ? s[0] != '/' : p[0] == s[0]) return globMatch(p.substr(1), s.substr(1));
    return false;
}

struct Ignore {
    std::vector<std::string> patterns{"*.blend", "*.blend1", "*.tmp", "*~", "Thumbs.db", "desktop.ini"};

    void load(const fs::path& file)
    {
        std::ifstream in(file);
        for (std::string line; std::getline(in, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty() && line[0] != '#') patterns.push_back(line);
        }
    }

    bool matches(const std::string& rel) const // rel: '/'-separated, relative to the assets folder
    {
        const std::string fileName = rel.substr(rel.find_last_of('/') + 1);
        for (std::string p : patterns) {
            if (p.ends_with('/')) { // a folder: any parent of the file
                p.pop_back();
                for (size_t i = rel.find('/'); i != std::string::npos; i = rel.find('/', i + 1)) {
                    const std::string dir = rel.substr(0, i);
                    const std::string last = dir.substr(dir.find_last_of('/') + 1);
                    if (p.find('/') == std::string::npos ? globMatch(p, last) : globMatch(p, dir)) return true;
                }
            } else if (p.find('/') == std::string::npos ? globMatch(p, fileName) : globMatch(p, rel)) {
                return true;
            }
        }
        return false;
    }
};

// --- The game's executable -------------------------------------------------------

bool isExecutable(const fs::path& p)
{
#ifdef _WIN32
    return p.extension() == ".exe";
#else
    std::error_code ec;
    const auto perms = fs::status(p, ec).permissions();
    const std::string ext = p.extension().string();
    return !ec && (perms & fs::perms::owner_exec) != fs::perms::none && ext != ".so" && ext != ".sh" && ext != ".py";
#endif
}

bool isRuntimeLibrary(const fs::path& p)
{
#ifdef _WIN32
    return p.extension() == ".dll";
#else
    return p.filename().string().find(".so") != std::string::npos;
#endif
}

std::string human(uint64_t bytes)
{
    char b[32];
    if (bytes >= 1048576) std::snprintf(b, sizeof(b), "%.1f MB", double(bytes) / 1048576.0);
    else std::snprintf(b, sizeof(b), "%.0f KB", double(bytes) / 1024.0);
    return b;
}

/// Writes the cubes of a scene's reflection probes to the cook cache
/// (ve/world/ProbeCook.hpp): the camera visits each probe while frames are
/// drawn, as in the game, until its cube is captured and kept.
/// @param camera an object with the scene's highest-priority Camera
/// @return cubes captured, or -1 if a probe didn't finish
int cookProbes(ve::Engine& engine, ve::Scene& scene, ve::GameObject& camera, bool force, size_t& probes)
{
    auto* pass = engine.renderer().graph().findPass<ve::ReflectionProbePass>();
    if (!pass) return -1;
    pass->setStore(ve::probe_cook::store(engine.assets().cooking()));
    if (force) pass->invalidate();
    ve::ReflectionProbeSettings& settings = engine.renderer().settings().reflectionProbes;
    settings.enabled = true;
    settings.cameraProbe = false;
    settings.relightFaces = 0;
    std::vector<ve::ReflectionProbe*> todo;
    scene.forEachActive<ve::ReflectionProbe>([&](ve::ReflectionProbe& p) { todo.push_back(&p); });
    probes = todo.size();
    const uint32_t before = pass->saves();
    ve::Time time;
    time.deltaTime = time.unscaledDeltaTime = 1.0f / 30.0f;
    bool finished = true;
    for (ve::ReflectionProbe* probe : todo) {
        const glm::mat4& m = probe->transform().worldMatrix();
        camera.transform().setPosition(glm::vec3(m * glm::vec4(probe->offset + probe->captureOffset, 1.0f)));
        // (Terrain, foliage and pipelines around it arrive over a few frames; the cube waits for them.)
        const auto start = std::chrono::steady_clock::now();
        for (int frame = 0; frame < 30 || !pass->ready(probe) || pass->busy(); ++frame) {
            if (std::chrono::steady_clock::now() - start > std::chrono::minutes(10)) {
                finished = false;
                break;
            }
            engine.ui().beginFrame();
            scene.startPending();
            scene.update(time.deltaTime, true); // (paused: things that shape the place run, the game doesn't)
            scene.lateUpdate(time.deltaTime, true);
            engine.assets().updateMaterials();
            engine.assets().updateCooking();
            engine.renderer().render(scene, time);
            engine.ui().endFrameIfNotRendered();
            scene.flushDestroyed();
        }
    }
    return finished ? int(pass->saves() - before) : -1;
}

/// The images a scene's or prefab's Terrain and TerrainStamps read (Terrain::heightmap and biomeMap,
/// TerrainStamp::image), wherever they are in `json`.
void findLandImages(const ve::Json& json, std::set<std::string>& out)
{
    if (json.is_object())
        for (const char* field : {"heightmap", "biomeMap", "image"})
            if (const auto it = json.find(field); it != json.end() && it->is_string()) out.insert(it->get<std::string>());
    if (json.is_structured())
        for (const ve::Json& part : json) findLandImages(part, out);
}

} // namespace

namespace ve {

int cookToolMain(int argc, char** argv, const RendererSettings* renderer)
{
    // Prefab data names engine types (icons check them before any Engine exists).
    ve::Engine::registerTypes();
    fs::path out, packageDir;
    std::vector<fs::path> roots;
    std::vector<std::string> worlds; // scenes whose terrain sectors to cook (--world)
    std::string game;
    bool force = false, check = false, clean = false, quiet = false, loose = false, worldOnly = false;
    int level = 9;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--package" && i + 1 < argc) packageDir = argv[++i];
        else if (a == "--game" && i + 1 < argc) game = argv[++i];
        else if (a == "--level" && i + 1 < argc) level = std::clamp(std::atoi(argv[++i]), 0, 19);
        else if (a == "--world" && i + 1 < argc) worlds.emplace_back(argv[++i]);
        else if (a == "--world-only") worldOnly = true;
        else if (a == "--loose") loose = true;
        else if (a == "--force") force = true;
        else if (a == "--check") check = true;
        else if (a == "--clean") clean = true;
        else if (a == "--quiet") quiet = true;
        else if (a == "-h" || a == "--help") {
            usage();
            return 0;
        } else if (!a.empty() && a[0] == '-') {
            std::fprintf(stderr, "vecook: unknown option %s\n", a.c_str());
            usage();
            return 2;
        } else {
            roots.emplace_back(a);
        }
    }
    if (worldOnly && (worlds.empty() || check || clean || !packageDir.empty())) {
        std::fprintf(stderr, "vecook: --world-only goes with --world <scene>, not with --check, --clean or --package\n");
        return 2;
    }
    const fs::path exeDir = ve::executableDirectory();
    if (roots.empty()) {
        if (std::ifstream src(exeDir / "ve-source-assets.txt"); src) {
            std::string dir;
            std::getline(src, dir);
            if (!dir.empty() && fs::is_directory(dir)) roots.emplace_back(dir);
        }
        if (roots.empty()) roots.push_back(exeDir / "assets");
    }
    if (out.empty()) out = exeDir / "cooked";

    // Every file under the asset folders (hidden folders skipped): cookable
    // ones with their cooker, the rest ship as they are (when packaging).
    std::vector<Asset> assets;
    std::vector<Ignore> ignores;
    for (const fs::path& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            std::fprintf(stderr, "vecook: %s is not a folder\n", root.string().c_str());
            return 2;
        }
        Ignore ignore;
        ignore.load(root / ".vepackignore");
        for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (it->path().filename().string().starts_with(".")) {
                if (it->is_directory()) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file()) continue;
            Asset a;
            a.source = it->path();
            a.name = fs::relative(it->path(), root).generic_string();
            if (ignore.matches(a.name) || ve::isCookerSettingsFile(a.source)) continue;
            a.cooker = ve::cookerFor(a.source);
            if (a.cooker) a.cooked = a.cooker->cookedPath(out, a.name);
            assets.push_back(std::move(a));
        }
    }
    std::sort(assets.begin(), assets.end(), [](const Asset& a, const Asset& b) { return a.name < b.name; });
    std::map<std::string, size_t> perCooker;
    for (const Asset& a : assets)
        if (a.cooker) ++perCooker[a.cooker->name];
    std::string kinds;
    for (const auto& [name, n] : perCooker) kinds += (kinds.empty() ? "" : ", ") + std::to_string(n) + " " + name;
    std::printf("vecook: %zu assets (%s cookable) in %zu folder(s) -> %s\n", assets.size(), kinds.empty() ? "none" : kinds.c_str(),
                roots.size(), out.string().c_str());

    // Which need cooking.
    std::vector<size_t> todo;
    std::set<fs::path> expected;
    size_t unsupported = 0;
    for (size_t i = 0; i < assets.size(); ++i) {
        const Asset& a = assets[i];
        if (!a.cooker) continue;
        if (a.cooker->unsupportedHere) {
            if (const std::string why = a.cooker->unsupportedHere(a.source); !why.empty()) {
                // (Not this program's to cook: the game does. Keep any copy it made.)
                expected.insert(a.cooked.lexically_normal());
                ++unsupported;
                if (!quiet || check) std::printf("  needs the game: %s %s\n", a.name.c_str(), why.c_str());
                continue;
            }
        }
        expected.insert(a.cooked.lexically_normal());
        const bool current = !force && a.cooker->check(a.cooked, a.source) == ve::CookedState::Current;
        if (!current) todo.push_back(i);
        if (check && !current) std::printf("  stale: %s\n", a.name.c_str());
    }

    // Cooked files whose source is gone (anything in the cache no asset expects).
    std::vector<fs::path> orphans;
    if (clean || check) {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(out, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        {
            if (it->is_directory() && (it->path() == out / "generated" || it->path() == out / "world")) { // engine-made data, not cooked from an asset
                it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file() && !it->path().filename().string().ends_with(".tmp") && !expected.count(it->path().lexically_normal()))
                orphans.push_back(it->path());
        }
    }
    // Generated data (ve/assets/GeneratedData.hpp): the registered blocks the cache doesn't hold yet.
    std::vector<const ve::GeneratedData*> generatedTodo;
    for (const ve::GeneratedData& g : ve::generatedData()) {
        if (!force && ve::generatedDataCooked(out, g)) continue;
        generatedTodo.push_back(&g);
        if (check) std::printf("  stale: generated/%s.bin\n", g.name.c_str());
    }
    const size_t generatedCurrent = ve::generatedData().size() - generatedTodo.size();
    if (check) {
        for (const fs::path& o : orphans) std::printf("  orphan: %s\n", o.string().c_str());
        const size_t cookable = expected.size();
        std::printf("vecook: %zu to cook, %zu current, %zu orphaned, %zu left to the game\n", todo.size() + generatedTodo.size(),
                    cookable - todo.size() - unsupported + generatedCurrent, orphans.size(), unsupported);
        return todo.empty() && generatedTodo.empty() && orphans.empty() ? 0 : 1;
    }

    if (worldOnly) {
        std::printf("  (%zu assets left as they are: --world-only)\n", todo.size() + generatedTodo.size());
        for (size_t i : todo) expected.erase(assets[i].cooked.lexically_normal()); // (not counted as current)
        todo.clear();
        generatedTodo.clear();
    }

    // Cook, spread over the worker threads.
    const auto t0 = std::chrono::steady_clock::now();
    std::mutex printLock;
    std::map<std::string, std::pair<uint64_t, uint64_t>> sizes; // per cooker: source bytes, cooked bytes
    std::atomic<int> failed{0};
    // CPU cooks on the worker threads; cooks that need the renderer after them, on this thread.
    std::vector<size_t> cpuTodo, gpuTodo;
    for (size_t i : todo) {
        const Asset& a = assets[i];
        (a.cooker->needsRenderer && a.cooker->needsRenderer(a.source) ? gpuTodo : cpuTodo).push_back(i);
    }
    auto cookOne = [&](const Asset& a) {
        const auto c0 = std::chrono::steady_clock::now();
        const ve::Cooker::Result r = a.cooker->cook(a.source, a.cooked, nullptr);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        std::error_code ec;
        const uint64_t before = fs::file_size(a.source, ec);
        std::lock_guard lock(printLock);
        if (!r.ok) {
            ++failed;
            std::fprintf(stderr, "  FAILED %s: %s\n", a.name.c_str(), r.error.c_str());
            return;
        }
        sizes[a.cooker->name].first += before;
        sizes[a.cooker->name].second += r.bytes;
        if (!quiet) std::printf("  %-48s %s %8s %6.0f ms\n", a.name.c_str(), r.summary.c_str(), human(r.bytes).c_str(), ms);
    };
    ve::jobs::parallelFor(cpuTodo.size(), [&](size_t k) { cookOne(assets[cpuTodo[k]]); });
    // Generated data, one block at a time (a generator spreads over the cores itself).
    for (const ve::GeneratedData* g : generatedTodo) {
        const auto c0 = std::chrono::steady_clock::now();
        const std::vector<uint8_t> bytes = ve::cookGeneratedData(out, *g);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        const std::string name = "generated/" + g->name + ".bin";
        if (!ve::generatedDataCooked(out, *g)) {
            ++failed;
            std::fprintf(stderr, "  FAILED %s\n", name.c_str());
            continue;
        }
        if (!quiet) std::printf("  %-48s generated %8s %6.0f ms\n", name.c_str(), human(bytes.size()).c_str(), ms);
    }
    std::unique_ptr<ve::Engine> engine;
    auto startEngine = [&](const char* forWhat) {
        // A headless engine for the renderer, reading the same asset folders and
        // cook cache (textures and materials the models use resolve as in the game).
        if (engine) return true;
        ve::EngineConfig config;
        if (renderer) config.renderer = *renderer;
        config.title = "vecook";
        config.width = 64;
        config.height = 64;
        config.renderer.headless = true;
        config.enableAudio = false;
        config.mountArchives = false;
        config.cookOnDemand = false; // textures were cooked above; nothing else to cook in the background
        config.cookCache = out;
        config.assetPaths = roots;
        try {
            engine = std::make_unique<ve::Engine>(config);
        } catch (const std::exception& e) {
            std::fprintf(stderr,
                         "vecook: can't start the engine for %s: %s\n"
                         "  (it needs a Vulkan device and a display, like the game: on a Linux server run vecook under xvfb-run -a)\n",
                         forWhat, e.what());
            return false;
        }
        return true;
    };
    if (!gpuTodo.empty()) {
        const std::string what = std::to_string(gpuTodo.size()) + " model(s) with LODs / impostors";
        if (startEngine(what.c_str())) {
            for (size_t i : gpuTodo) cookOne(assets[i]);
        } else {
            failed += int(gpuTodo.size());
        }
    }
    // Terrain sectors of the --world scenes (ve/world/TerrainCook.hpp): the
    // scene is loaded on the headless engine and each terrain cooks its stale sectors.
    const auto cookWorld = [&](const std::string& world) {
        if (!startEngine(("the world " + world).c_str())) {
            ++failed;
            return false;
        }
        // Impostors the world's foliage bakes go to the impostor cache now
        // (compressed; bakeImpostorCached), so the game loads them.
        ve::AssetManager::CookOptions cooking = engine->assets().cooking();
        cooking.cookOnDemand = true;
        cooking.synchronous = true;
        engine->assets().setCooking(cooking);
        ve::Scene& scene = engine->scene();
        scene.clear();
        ve::SceneSerializer::load(scene, world);
        int terrains = 0;
        scene.forEachActive<ve::Terrain>([&](ve::Terrain& t) {
            ++terrains;
            const auto c0 = std::chrono::steady_clock::now();
            std::string error;
            const int cooked = t.cookSectors(force, &error);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            if (cooked < 0) {
                std::fprintf(stderr, "  FAILED %s terrain '%s': %s\n", world.c_str(), t.name().c_str(), error.c_str());
                ++failed;
                return;
            }
            const ve::Terrain::CookStatus st = t.cookStatus();
            std::printf("  %s terrain '%s': cooked %d of %d sectors (%d current) %6.0f ms -> %s\n", world.c_str(), t.name().c_str(), cooked,
                        st.sectors, st.current, ms, st.folder.string().c_str());
        });
        if (terrains == 0) std::printf("  %s: no terrain\n", world.c_str());
        // The terrain's baked maps (moisture...), when it has a folder for them and they are missing or old: plants read them.
        scene.forEachActive<ve::Terrain>([&](ve::Terrain& t) {
            if (t.mapsFolder.empty()) return;
            const auto c0 = std::chrono::steady_clock::now();
            const fs::path folder = ve::DataAssets::writablePath(ve::TerrainMaps::indexFile(t.mapsFolder).generic_string()).parent_path();
            const auto settings = ve::TerrainMapSettings::load(folder);
            const auto data = t.data();
            const auto old = t.maps();
            const char* what = "current";
            if (force || !old || !old->current(*data, settings, t.waterLevel)) {
                const ve::TerrainMapBake done = ve::bakeTerrainMaps(*data, settings, t.waterLevel, folder);
                if (!done.error.empty()) {
                    std::fprintf(stderr, "  FAILED %s terrain '%s' maps: %s\n", world.c_str(), t.name().c_str(), done.error.c_str());
                    ++failed;
                    return;
                }
                what = "baked";
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            std::printf("  %s terrain '%s': maps %s %6.0f ms\n", world.c_str(), t.name().c_str(), what, ms);
        });
        // Foliage over the (now cooked) terrain: its systems are built when the
        // scene starts (BiomeVegetation spawns its own a frame later), so run a few updates.
        for (int i = 0; i < 8; ++i) {
            scene.startPending();
            scene.update(1.0f / 30.0f);
        }
        scene.forEachActive<ve::Foliage>([&](ve::Foliage& f) {
            ve::FoliageSystem* sys = f.system();
            if (!sys) {
                std::printf("  %s foliage '%s': no layers built (nothing to cook)\n", world.c_str(), f.name().c_str());
                return;
            }
            const auto c0 = std::chrono::steady_clock::now();
            std::string error;
            const int cooked = sys->cookSectors(force, &error);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            const glm::ivec4 r = sys->sectorRange();
            if (cooked < 0) {
                std::fprintf(stderr, "  FAILED %s foliage '%s': %s\n", world.c_str(), f.name().c_str(), error.c_str());
                ++failed;
                return;
            }
            std::printf("  %s foliage '%s': cooked %d of %d sectors, %u layers %6.0f ms\n", world.c_str(), f.name().c_str(), cooked,
                        (r.z - r.x + 1) * (r.w - r.y + 1), sys->layerCount(), ms);
        });
        // Grass masks: they read the maps (if their rules do), baked above.
        scene.forEachActive<ve::GrassLayer>([&](ve::GrassLayer& g) {
            const auto c0 = std::chrono::steady_clock::now();
            std::string error;
            const int cooked = g.cookSectors(force, &error);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            if (cooked < 0) {
                std::printf("  %s grass '%s': not cooked (%s)\n", world.c_str(), g.name().c_str(), error.c_str());
                return;
            }
            std::printf("  %s grass '%s': cooked %d mask sectors %6.0f ms\n", world.c_str(), g.name().c_str(), cooked, ms);
        });
        // Reflection probes last: their cubes are of the finished place.
        {
            const auto c0 = std::chrono::steady_clock::now();
            ve::GameObject& eye = scene.spawn("vecook camera");
            eye.addComponent<ve::Camera>().priority = 1000000;
            size_t probes = 0;
            const int cooked = cookProbes(*engine, scene, eye, force, probes);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            if (cooked < 0) {
                std::fprintf(stderr, "  FAILED %s reflection probes: one did not finish\n", world.c_str());
                ++failed;
            } else if (probes > 0) {
                std::printf("  %s reflection probes: captured %d of %zu %6.0f ms\n", world.c_str(), cooked, probes, ms);
            }
        }
        return true;
    };
    for (const std::string& world : worlds) {
        try {
            if (!cookWorld(world)) break; // (no engine)
        } catch (const std::exception& e) { // (a file that can't be read, an object that can't start)
            std::fprintf(stderr, "  FAILED %s: %s\n", world.c_str(), e.what());
            ++failed;
        }
    }
    if (clean) {
        for (const fs::path& o : orphans) {
            std::error_code ec;
            fs::remove(o, ec);
            if (!quiet) std::printf("  removed orphan %s\n", o.string().c_str());
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("vecook: cooked %zu (%d failed), %zu already current, %zu left to the game%s in %.1f s\n",
                todo.size() + generatedTodo.size() - size_t(failed.load()), failed.load(),
                expected.size() - todo.size() - unsupported + generatedCurrent, unsupported,
                clean ? (", " + std::to_string(orphans.size()) + " orphans removed").c_str() : "", seconds);
    for (const auto& [name, s] : sizes) std::printf("  %s: %s -> %s\n", name.c_str(), human(s.first).c_str(), human(s.second).c_str());
    if (failed > 0) {
        ve::jobs::shutdown();
        return 1;
    }
    if (packageDir.empty()) {
        ve::jobs::shutdown();
        return 0;
    }

    // --- Package -------------------------------------------------------------------
    // What ships, by its path relative to the release folder.
    struct Ship {
        std::string name;
        fs::path from;
    };
    std::vector<Ship> ship;
    std::set<fs::path> madeInto; // files a cooked asset is made from (a glTF's .bin buffers): inside the cooked copy
    for (const Asset& a : assets)
        if (a.cooker && a.cooker->dependencies)
            for (const fs::path& d : a.cooker->dependencies(a.source)) madeInto.insert(d.lexically_normal());
    // Images that shape land are read as numbers, not as textures: their own file ships too.
    std::set<std::string> landImages;
    for (const Asset& a : assets) {
        if (a.source.extension() != ".json" && a.source.extension() != ".prefab") continue;
        std::ifstream in(a.source, std::ios::binary);
        findLandImages(ve::Json::parse(in, nullptr, false), landImages);
    }
    for (const Asset& a : assets) {
        if (a.cooker) {
            // (A copy left to the game may not exist yet: then only the source ships.)
            std::error_code fe;
            if (!a.cooker->shipSource || fs::exists(a.cooked, fe))
                ship.push_back({"cooked/" + fs::relative(a.cooked, out).generic_string(), a.cooked});
            if (a.cooker->shipSource || landImages.count(a.name)) ship.push_back({"assets/" + a.name, a.source}); // (a prefab: loaded as one too)
        } else if (!madeInto.count(a.source.lexically_normal())) ship.push_back({"assets/" + a.name, a.source});
    }
    std::error_code ec;
    for (const char* made : {"generated", "world"}) { // engine-made data: generated assets, cooked terrain sectors
        for (auto it = fs::recursive_directory_iterator(out / made, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file() && !it->path().filename().string().ends_with(".tmp"))
                ship.push_back({"cooked/" + fs::relative(it->path(), out).generic_string(), it->path()});
        ec.clear(); // (no such folder is fine)
    }
    for (const auto& e : fs::directory_iterator(exeDir / "shaders", ec))
        if (e.is_regular_file() && e.path().extension() == ".spv" && !e.path().filename().string().starts_with("editor_")) // (the editor's own, editor/shaders)
            ship.push_back({"shaders/" + e.path().filename().string(), e.path()});
    std::sort(ship.begin(), ship.end(), [](const Ship& a, const Ship& b) { return a.name < b.name; });

    // The game's executable and its runtime libraries.
    std::vector<fs::path> executables;
    for (const auto& e : fs::directory_iterator(exeDir, ec)) {
        if (!e.is_regular_file()) continue;
        const std::string stem = e.path().stem().string();
        if (stem == "vecook" || !isExecutable(e.path())) continue;
        if (!game.empty() && stem != game && e.path().filename().string() != game) continue;
        executables.push_back(e.path());
    }
    if (executables.size() != 1) {
        std::fprintf(stderr, "vecook: %s; name the game with --game <name>:\n", executables.empty() ? "no game executable found" : "several executables");
        for (const fs::path& p : executables) std::fprintf(stderr, "  %s\n", p.filename().string().c_str());
        ve::jobs::shutdown();
        return 2;
    }

    // A clean release folder: what an earlier package wrote goes first.
    fs::create_directories(packageDir, ec);
    for (const char* stale : {"data.vepak", "assets", "cooked", "shaders"}) fs::remove_all(packageDir / stale, ec);
    std::vector<fs::path> binaries = executables;
    for (const auto& e : fs::directory_iterator(exeDir, ec))
        if (e.is_regular_file() && isRuntimeLibrary(e.path())) binaries.push_back(e.path());
    for (const fs::path& b : binaries) {
        fs::copy_file(b, packageDir / b.filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) {
            std::fprintf(stderr, "vecook: can't copy %s: %s\n", b.string().c_str(), ec.message().c_str());
            ve::jobs::shutdown();
            return 1;
        }
    }

    uint64_t raw = 0, stored = 0;
    if (loose) {
        for (const Ship& s : ship) {
            const fs::path to = packageDir / fs::path(s.name);
            fs::create_directories(to.parent_path(), ec);
            fs::copy_file(s.from, to, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                std::fprintf(stderr, "vecook: can't copy %s: %s\n", s.from.string().c_str(), ec.message().c_str());
                ve::jobs::shutdown();
                return 1;
            }
            raw += fs::file_size(to, ec);
        }
        stored = raw;
    } else {
        ve::PackWriter pack;
        std::string error;
        if (!pack.begin(packageDir / "data.vepak", level, &error)) {
            std::fprintf(stderr, "vecook: %s\n", error.c_str());
            ve::jobs::shutdown();
            return 1;
        }
        for (const Ship& s : ship) {
            std::ifstream in(s.from, std::ios::binary | std::ios::ate);
            std::vector<char> bytes(in ? size_t(in.tellg()) : 0);
            in.seekg(0);
            if (!in || !in.read(bytes.data(), std::streamsize(bytes.size())) || !pack.add(s.name, bytes.data(), bytes.size())) {
                std::fprintf(stderr, "vecook: can't add %s\n", s.from.string().c_str());
                ve::jobs::shutdown();
                return 1;
            }
        }
        if (!pack.finish(&error)) {
            std::fprintf(stderr, "vecook: %s\n", error.c_str());
            ve::jobs::shutdown();
            return 1;
        }
        raw = pack.rawBytes();
        stored = pack.storedBytes();
    }
    size_t shaders = 0, cooked = 0;
    for (const Ship& s : ship) {
        if (s.name.starts_with("shaders/")) ++shaders;
        else if (s.name.starts_with("cooked/")) ++cooked;
    }
    std::printf("vecook: packaged %s -> %s\n  %s + %zu runtime libraries\n  %zu files (%zu assets, %zu cooked, %zu shaders): %s%s\n",
                executables[0].filename().string().c_str(), packageDir.string().c_str(), executables[0].filename().string().c_str(),
                binaries.size() - 1, ship.size(), ship.size() - cooked - shaders, cooked, shaders, human(raw).c_str(),
                loose ? " (loose files)" : (" -> data.vepak " + human(stored)).c_str());
    ve::jobs::shutdown();
    return 0;
}

} // namespace ve
