#include "ve/core/EditorHook.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/assets/DataAsset.hpp"
#include "ve/assets/MaterialAsset.hpp"
#include "ve/render/ReflectionProbes.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/net/Network.hpp"
#include "ve/debug/Debug.hpp"

#include "ve/anim/Animation.hpp"
#include "ve/assets/AssetManager.hpp"
#include "ve/audio/Audio.hpp"
#include "ve/audio/Music.hpp"
#include "ve/audio/Ambience.hpp"
#include "ve/core/Env.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/ui/Gui.hpp"
#include "ve/core/Window.hpp"
#include "ve/core/WindowHost.hpp"
#include "ve/gameplay/Interaction.hpp"
#include "ve/gameplay/Placement.hpp"
#include "ve/gameplay/ProxySet.hpp"
#include "ve/nav/Navigation.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/ui/UiLayer.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/ui/PrefabIcon.hpp"
#include "ve/world/LodModel.hpp"
#include "ve/world/ProbeCook.hpp"
#include "ve/world/ProbePlacement.hpp"
#include "ve/world/Flock.hpp"
#include "ve/world/SplineInstancer.hpp"
#include "ve/world/TerrainSpline.hpp"
#include "ve/world/Vegetation.hpp"
#include "ve/world/WaterBody.hpp"
#include "ve/world/WaterInteraction.hpp"
#include "ve/world/WaterSurface.hpp"
#include "ve/world/WorldStreamer.hpp"

#include <SDL.h>
#include <imgui.h>

#include <algorithm>
#include <thread>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <fstream>

#ifdef _WIN32
#include <windows.h> // GetThreadTimes (NOMINMAX / WIN32_LEAN_AND_MEAN: set by CMake)
#endif

namespace ve {

namespace {
// Sets an environment variable for this process (read later by libraries,
// e.g. the Vulkan loader when the instance is created).
void setEnvironment(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}
} // namespace

namespace {
Engine* g_engine = nullptr;

// Reflection: every module's components (scene files, editor). Each module
// registers its own types, so the scene module doesn't include the modules
// above it; this is the one place that knows them all. Once per process (the
// registry is global and outlives an Engine).
void registerAllTypes()
{
    static bool done = false;
    if (done) return;
    done = true;
    registerBuiltinTypes(); // scene: GameObject, Camera, lights, ModelInstance, ...
    TypeRegistry& r = TypeRegistry::get();
    registerNetworkTypes(r);
    registerInteractionTypes(r);
    registerPlacementTypes(r);
    registerProxyTypes(r);
    registerNavigationTypes(r);
    registerAnimationTypes(r);
    registerPhysicsTypes(r);
    registerAudioTypes(r);
    registerTerrainTypes(r);
    registerVegetationTypes(r);
    registerSplineInstancerTypes(r);
    registerFlockTypes(r);
    registerTerrainSplineTypes(r);
    registerProbePlacementTypes(r);
    registerWaterBodyTypes(r);
    registerWaterSurfaceTypes(r);
    registerWaterInteractionTypes(r);
    registerStreamingTypes(r);
    registerModelLodGenerator(); // the model cooker's LOD / impostor step (world/LodModel.hpp)
    ui::registerPrefabIconBaker(); // the icon cooker's renderer (ui/PrefabIcon.hpp)
    registerAssetTypes(r); // MaterialAsset (.material files)
}
} // namespace

// Benchmark mode (VE_BENCH=<frames>[,<warmup>], usually with VE_HEADLESS=1):
// skips `warmup` frames (default 30: streaming, pipeline creation), then
// averages `frames` frames and logs one summary, then quits.
// - frame: wall time minus GPU fence waits and the driver's submit/present
// - main thread: CPU time the main thread actually consumed (the engine's
//   own cost, unaffected by other threads, e.g. a software GPU driver)
// - gpu: the per-pass timestamps.
// CPU time consumed by the calling thread (not wall time): on a software
// Vulkan driver the GPU work runs on the same cores and would otherwise be
// counted as engine time through preemption.
double threadCpuMs()
{
#if defined(__linux__) || defined(__APPLE__)
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) * 1e3 + double(ts.tv_nsec) * 1e-6;
#elif defined(_WIN32)
    FILETIME created, exited, kernel, user; // 100 ns units
    if (GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
        auto ticks = [](const FILETIME& f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
        return double(ticks(kernel) + ticks(user)) * 1e-4;
    }
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
#else
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

struct Engine::Benchmark {
    uint32_t warmup = 30, frames = 120, seen = 0;
    double cpuMs = 0, threadMs = 0, waitMs = 0, submitMs = 0, physicsMs = 0, gpuMs = 0, cpuMax = 0;
    double frameStart = 0; // main-thread CPU time at the start of the frame
    std::vector<std::pair<std::string, double>> passMs;
};

Engine& Engine::get()
{
    return *g_engine;
}

bool Engine::exists()
{
    return g_engine != nullptr;
}

// EngineAccess shortcuts used by GameObject / Component.
Engine& EngineAccess::engine() { return Engine::get(); }
Input& EngineAccess::input() { return Engine::get().input(); }
const Time& EngineAccess::time() { return Engine::get().time(); }
Renderer& EngineAccess::renderer() { return Engine::get().renderer(); }
AssetManager& EngineAccess::assets() { return Engine::get().assets(); }
AudioSystem& EngineAccess::audio() { return Engine::get().audio(); }
PhysicsWorld& EngineAccess::physics() { return Engine::get().physics(); }
net::Network& EngineAccess::net() { return Engine::get().net(); }

namespace {
// F1 > Network: the session, everyone in it, traffic.
void drawNetworkOverlay(net::Network& n)
{
    static const char* kRoles[] = {"offline", "host", "client"};
    ImGui::Text("Role: %s   peer %u   player id %s", kRoles[int(n.role())], n.localPeer(), n.localPlayerId().c_str());
    if (!n.online()) return;
    if (!n.sessionCode().empty())
        ImGui::Text("Session code: %s   (%s %s)", n.sessionCode().c_str(), n.advertised() ? "advertised on" : "waiting for", n.config.rendezvous.c_str());
    const net::Network::Bandwidth& b = n.bandwidth();
    ImGui::Text("Traffic: %.1f KB/s out, %.1f KB/s in   (%.1f / %.1f MB in all)", b.sentPerSecond / 1024.0f, b.receivedPerSecond / 1024.0f,
                double(b.sent) / (1024.0 * 1024.0), double(b.received) / (1024.0 * 1024.0));
    if (b.droppedRequests) ImGui::TextColored({1.0f, 0.6f, 0.3f, 1.0f}, "Requests dropped (over budget): %u", b.droppedRequests);
    const net::Transport::Simulation& sim = n.transport().simulation();
    if (sim.active()) ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, "Simulating %u ms (+0..%u) latency, %.0f%% loss", sim.latencyMs, sim.jitterMs, sim.loss * 100.0f);
    if (ImGui::BeginTable("##peers", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Peer");
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("ms");
        ImGui::TableSetupColumn("KB/s out");
        ImGui::TableSetupColumn("KB/s in");
        ImGui::TableHeadersRow();
        for (const net::Network::PeerInfo& p : n.peers()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%u%s", p.id, p.id == n.localPeer() ? " (us)" : "");
            ImGui::TableNextColumn();
            ImGui::Text("%s%s", p.name.c_str(), p.relayed ? " (relayed)" : "");
            ImGui::TableNextColumn();
            ImGui::Text("%u", p.roundTripMs);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", p.sentPerSecond / 1024.0f);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", p.receivedPerSecond / 1024.0f);
        }
        ImGui::EndTable();
    }
}
} // namespace

Engine::Engine(const EngineConfig& config) : m_config(config)
{
    if (g_engine) throw std::runtime_error("Only one ve::Engine may exist");
    g_engine = this;
    m_time.fixedDeltaTime = config.fixedTimestep;

    const auto exeDir = executableDirectory();
    // A packaged game (vecook --package): its .vepak archives overlay the
    // executable's folder, so assets/, cooked/ and shaders/ read from them
    // (core/FileSystem.hpp). Before anything loads.
    if (config.mountArchives) vfs::mountAll(exeDir);
    auto resolve = [&](const std::filesystem::path& p) { return p.is_absolute() ? p : exeDir / p; };
    std::vector<std::filesystem::path> shaderDirs;
    for (const auto& p : config.shaderPaths) shaderDirs.push_back(resolve(p));
    shaderDirs.push_back(exeDir / "shaders");
    std::vector<std::filesystem::path> assetDirs;
    for (const auto& p : config.assetPaths) assetDirs.push_back(resolve(p));
    // Development builds: the game's source assets folder first (written by
    // ve_setup_game), so the editor reads and saves the real files.
    if (std::ifstream src(exeDir / "ve-source-assets.txt"); src) {
        std::string dir;
        std::getline(src, dir);
        if (!dir.empty() && std::filesystem::is_directory(dir)) assetDirs.insert(assetDirs.begin(), dir);
    }
    assetDirs.push_back(exeDir / "assets");

    RendererSettings rs = config.renderer;
    if (const char* h = std::getenv("VE_HEADLESS"); h && h[0] == '1') rs.headless = true;
    if (const char* w = std::getenv("VE_WIREFRAME"); w && *w) rs.wireframe = w[0] != '0';
    m_server = config.server || (std::getenv("VE_SERVER") && std::getenv("VE_SERVER")[0] == '1');
    // VE_RESOLUTION=2560x1440: window / render size (benchmarks on a real GPU).
    if (const char* r = std::getenv("VE_RESOLUTION"); r && *r) {
        int w = 0, h = 0;
        if (std::sscanf(r, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) m_config.width = w, m_config.height = h, m_config.windowMode = WindowMode::Windowed;
    }
    if (m_server) {
        // A dedicated server: nothing to look at or listen to.
        rs.headless = true;
        m_config.enableAudio = false;
        m_config.width = std::min(m_config.width, 320);
        m_config.height = std::min(m_config.height, 180);
        log::info("Engine: dedicated server mode ({:.0f} ticks per second)", m_config.serverTickRate);
    }
    // The null GPU (EngineConfig::server, VE_NULL_GPU=1): the Vulkan loader
    // sees only the engine's driver with nothing behind it, so no GPU, GPU
    // driver or display is needed (see NullVulkanDriver.cpp).
    bool validation = config.validation;
    if (env::flag("VE_NULL_GPU") || (m_server && !m_config.serverGpu && !env::flag("VE_SERVER_GPU"))) {
        const std::filesystem::path manifest = exeDir / "ve_null_vulkan.json";
        if (std::filesystem::exists(manifest)) {
            const std::string path = manifest.string();
            // (Read by the loader when the instance is created; both names for old and new loaders.)
            setEnvironment("VK_DRIVER_FILES", path);
            setEnvironment("VK_ICD_FILENAMES", path);
            setEnvironment("VK_LOADER_LAYERS_DISABLE", "~implicit~"); // overlays and device pickers stay out
            setEnvironment("NODEVICE_SELECT", "1");
            m_nullGpu = true;
            validation = false;
            rs.rayTracing = false;
            rs.headless = true;
            log::info("Engine: null GPU (nothing is drawn; {})", manifest.filename().string());
        } else {
            log::warn("Engine: {} not found: using the system's Vulkan driver", manifest.string());
        }
    }
    if (const char* a = std::getenv("VE_ASYNC_PIPELINES"); a && *a) rs.asyncPipelines = a[0] != '0';
    if (const char* a = std::getenv("VE_TRANSLUCENCY"); a && *a) rs.translucency = a[0] != '0';
    if (const char* a = std::getenv("VE_DEPTH_PREPASS"); a && *a) rs.depthPrepass = a[0] != '0';
    if (const char* a = std::getenv("VE_SHADOW_VIEW_ONLY"); a && *a) rs.shadowViewOnly = a[0] != '0';
    if (const char* a = std::getenv("VE_SURFACE_PASS"); a && *a) rs.surfacePass = a[0] != '0';
    if (const char* a = std::getenv("VE_SOFTWARE_ANISOTROPY"); a && *a) rs.softwareAnisotropy = a[0] != '0';
    if (const char* t = std::getenv("VE_RAY_TRACING"); t && *t) rs.rayTracing = t[0] != '0';
    // Upscaling: VE_UPSCALER=none|temporal|dlss|fsr|xess|auto, VE_RENDER_SCALE=0.33..1 (Temporal),
    // VE_UPSCALE_QUALITY (or VE_DLSS_QUALITY)=native|dlaa|quality|balanced|performance|ultra.
    if (const char* u = std::getenv("VE_UPSCALER"); u && *u) {
        const std::string v = u;
        rs.upscaler = v == "temporal" ? Upscaler::Temporal
                      : v == "dlss"   ? Upscaler::Dlss
                      : v == "fsr"    ? Upscaler::Fsr
                      : v == "xess"   ? Upscaler::Xess
                      : v == "auto"   ? Upscaler::Auto
                                      : Upscaler::None;
    }
    if (const char* sc = std::getenv("VE_RENDER_SCALE"); sc && *sc) rs.renderScale = std::strtof(sc, nullptr);
    const char* q = std::getenv("VE_UPSCALE_QUALITY");
    if (!q || !*q) q = std::getenv("VE_DLSS_QUALITY");
    if (q && *q) {
        const std::string v = q;
        rs.upscaleQuality = v == "dlaa" || v == "native" ? UpscaleQuality::Native
                            : v == "balanced"            ? UpscaleQuality::Balanced
                            : v == "performance"         ? UpscaleQuality::Performance
                            : v == "ultra"               ? UpscaleQuality::UltraPerformance
                                                         : UpscaleQuality::Quality;
    }
    // VE_DLSS_RR=1: DLSS Ray Reconstruction (with VE_UPSCALER=dlss and ray tracing).
    if (const char* rr = std::getenv("VE_DLSS_RR"); rr && *rr) rs.dlssRayReconstruction = rr[0] == '1';
    if (const char* b = std::getenv("VE_UPSCALE_TEXTURE_BIAS"); b && *b) rs.upscaleTextureBias = std::strtof(b, nullptr);
    // VE_FRAME_GENERATION=0..5: frames DLSS makes up between rendered ones; VE_LOW_LATENCY=0|1|2 (LowLatency).
    if (const char* g = std::getenv("VE_FRAME_GENERATION"); g && *g) rs.frameGeneration = uint32_t(std::clamp(std::atoi(g), 0, 5));
    if (const char* e = std::getenv("VE_EFFECTS_QUALITY"); e && *e) rs.effectsQuality = EffectsQuality(std::clamp(std::atoi(e), 0, 3)); // (Low .. Ultra)
    if (const char* l = std::getenv("VE_LOW_LATENCY"); l && *l) rs.lowLatency = LowLatency(std::clamp(std::atoi(l), 0, 2));
    // VE_HDR=0 / 1: HDR output; VE_HDR_PEAK=<cd/m2>: the display's brightest.
    if (const char* h = std::getenv("VE_HDR"); h && *h) rs.hdrOutput = h[0] == '1';
    if (const char* p = std::getenv("VE_HDR_PEAK"); p && *p) rs.hdrPeak = std::strtof(p, nullptr);
    // VE_CAMERA_PROBE=0 / 1: the reflection probe that follows the camera (A/B frames).
    if (const char* cp = std::getenv("VE_CAMERA_PROBE"); cp && *cp) rs.reflectionProbes.cameraProbe = cp[0] == '1';
    // VE_PROBE_DIFFUSE=0: reflection probes don't light their rooms.
    if (const char* pd = std::getenv("VE_PROBE_DIFFUSE"); pd && *pd) rs.reflectionProbes.diffuse = std::atoi(pd) != 0;
    // VE_PROBE_RESOLUTION=32 / 64 / 128: texels across a reflection probe's cube faces.
    if (const char* pr = std::getenv("VE_PROBE_RESOLUTION"); pr && *pr) rs.reflectionProbes.resolution = std::atoi(pr);
    // VE_FIXED_DT=0.016667: every frame advances time by this much, however long it
    // took (headless tests on slow software rendering see real-time motion per frame).
    if (const char* f = std::getenv("VE_FIXED_DT"); f && *f) m_fixedFrameDt = std::strtof(f, nullptr);
    // Hidden until the first frame is drawn (run()).
    const bool sized = m_config.width > 0 && m_config.height > 0;
    if (!sized) m_config.width = 1600, m_config.height = 900;
    if (config.windowHost && !m_nullGpu) {
        m_window = std::make_unique<Window>(*config.windowHost);
        m_input.setCaptureHandler([host = config.windowHost](bool captured) { host->captureMouse(captured); });
    } else {
        m_window = std::make_unique<Window>(config.title, m_config.width, m_config.height, true, m_nullGpu);
    }
    if (!rs.headless && !m_window->host() && (!sized || m_config.windowMode != WindowMode::Windowed || m_config.display >= 0) &&
        !m_window->setDisplay({m_config.windowMode, sized ? m_config.width : 0, sized ? m_config.height : 0, m_config.display}))
        log::warn("Engine: the display can't be set up as asked: starting in a window");
    m_renderer = std::make_unique<Renderer>();
    m_renderer->init(*m_window, rs, validation, shaderDirs);
    registerSkinnedMeshes(m_renderer->skinning()); // the renderer's skinning pass finds anim's SkinnedMeshRenderers
    m_audio = std::make_unique<AudioSystem>();
    if (m_config.enableAudio) m_audio->init();
    m_physics = std::make_unique<PhysicsWorld>();
    m_net = std::make_unique<net::Network>(*this);
    m_physics->init();
    m_assets = std::make_unique<AssetManager>();
    m_assets->init(*m_renderer, assetDirs);
    {
        AssetManager::CookOptions cook;
        cook.cacheDir = config.cookCache.empty() ? exeDir / "cooked" : config.cookCache.is_absolute() ? config.cookCache : exeDir / config.cookCache;
        if (const char* d = std::getenv("VE_COOK_DIR"); d && *d) cook.cacheDir = d;
        cook.cookOnDemand = config.cookOnDemand;
        const std::string mode = std::getenv("VE_COOK") ? std::getenv("VE_COOK") : "";
        if (mode == "0" || mode == "off") cook.useCooked = cook.cookOnDemand = false;
        else if (mode == "read") cook.cookOnDemand = false;
        else if (mode == "sync") cook.synchronous = cook.cookOnDemand = true;
        m_assets->setCooking(cook);
        if (auto* probes = m_renderer->graph().findPass<ReflectionProbePass>(); probes && !m_nullGpu) probes->setStore(probe_cook::store(cook));
    }
    m_ui = std::make_unique<UiLayer>();
    // VE_UI_SCALE=1.25: the interface's size (0 = the display's scaling).
    if (const char* u = std::getenv("VE_UI_SCALE"); u && *u) m_config.uiScale = std::strtof(u, nullptr);
    m_ui->setScale(m_config.uiScale);
    m_ui->init(*this);
    m_ui->addOverlaySection("Network", [this] { drawNetworkOverlay(*m_net); });
    m_ui->addOverlaySection("World streaming", [this] {
        const WorldStreamer* w = m_scene ? WorldStreamer::find(*m_scene) : nullptr;
        if (!w) {
            ImGui::TextUnformatted("No WorldStreamer in the scene");
            return;
        }
        const WorldStreamerStats& s = w->stats();
        ImGui::Text("Streamed objects: %u loaded, %u unloaded (records), %u waiting", s.loaded, s.unloaded, s.pending);
        ImGui::Text("Loads %u, unloads %u so far; %u focus points; load distance %.0f m", s.loads, s.unloads, s.focuses, w->loadDistance);
        if (s.proxies) ImGui::Text("Far proxies drawn: %u", s.proxies);
        if (s.sectorFiles) ImGui::Text("Sector files: %u read of %u", s.sectorsRead, s.sectorFiles);
    });
    m_ui->addOverlaySection("Water", [this] {
        const WaterSurface* w = m_scene ? m_scene->findFirst<WaterSurface>() : nullptr;
        if (w) w->drawStats();
        else ImGui::TextUnformatted("No rivers or lakes in the scene");
    });
    m_scene = std::make_unique<Scene>();
    registerAllTypes(); // reflection: scene files + editor
    if (const char* b = std::getenv("VE_BENCH"); b && *b) {
        m_bench = std::make_unique<Benchmark>();
        unsigned frames = 120, warmup = 30;
        std::sscanf(b, "%u,%u", &frames, &warmup);
        m_bench->frames = std::max(1u, frames);
        m_bench->warmup = warmup;
    }
    log::info("Engine ready");
}

void Engine::benchFrame(float cpuMs)
{
    Benchmark& b = *m_bench;
    if (b.seen++ < b.warmup) return;
    const float wait = m_renderer->lastFenceWaitMs();
    const float submit = m_renderer->lastSubmitMs();
    const double cpu = std::max(0.0f, cpuMs - wait - submit);
    b.cpuMs += cpu;
    b.threadMs += threadCpuMs() - b.frameStart;
    b.cpuMax = std::max(b.cpuMax, cpu);
    b.waitMs += wait;
    b.submitMs += submit;
    b.physicsMs += m_physics->lastStepMs;
    b.gpuMs += m_renderer->lastGpuFrameTimeMs();
    for (const auto& p : m_renderer->graph().passes()) {
        if (!p->enabled) continue;
        auto it = std::find_if(b.passMs.begin(), b.passMs.end(), [&](auto& e) { return e.first == p->name(); });
        if (it == b.passMs.end()) it = b.passMs.insert(b.passMs.end(), {p->name(), 0.0});
        it->second += p->lastGpuTimeMs;
    }
    const uint32_t n = b.seen - b.warmup;
    if (n < b.frames) return;
    log::info("[bench] {} frames: main thread {:.3f} ms, frame {:.3f} ms (max {:.3f}), gpu wait {:.3f} ms, submit {:.3f} ms, "
              "physics step {:.3f} ms, gpu {:.3f} ms",
              n, b.threadMs / n, b.cpuMs / n, b.cpuMax, b.waitMs / n, b.submitMs / n, b.physicsMs / n, b.gpuMs / n);
    const InstanceStats& is = m_renderer->instances().stats();
    log::info("[bench] instances {} (camera draws {}, shadow draws {})", is.instances, is.visibleCamera, is.visibleShadow);
    log::info("[bench] instance triangles: camera {}k (per LOD {}k / {}k / {}k / {}k), shadows {}k",
              (is.trianglesLod[0] + is.trianglesLod[1] + is.trianglesLod[2] + is.trianglesLod[3]) / 1000, is.trianglesLod[0] / 1000,
              is.trianglesLod[1] / 1000, is.trianglesLod[2] / 1000, is.trianglesLod[3] / 1000, is.trianglesShadow / 1000);
    const RenderStats& rs = m_renderer->stats();
    log::info("[bench] draw calls {} (shadow {}, indirect {}), objects {} ({} batched static)", rs.drawCalls, rs.shadowDrawCalls,
              is.drawCalls, rs.totalObjects, rs.staticObjects);
    for (const auto& [name, ms] : b.passMs) log::info("[bench]   {:<28} {:8.3f} ms", name, ms / n);
    for (const Profiler::Zone& z : Profiler::get().zones())
        log::info("[bench] cpu {}{:<28} {:8.3f} ms", std::string(size_t(z.depth) * 2, ' '), z.name, z.avgMs);
    quit();
}

namespace {
double steadySeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

void Engine::setInteractiveEdit(bool dragging)
{
    if (m_interactiveEdit && !dragging) m_interactiveEditEnded = steadySeconds();
    m_interactiveEdit = dragging;
}

bool Engine::worldEditsHeld() const
{
    return m_interactiveEdit || steadySeconds() - m_interactiveEditEnded < double(editSettleSeconds);
}

void Engine::registerTypes()
{
    registerAllTypes();
}

Engine::~Engine()
{
    // Tear down in reverse dependency order. Scene objects hold meshes,
    // materials, textures and sounds, so they go first.
    if (m_renderer) m_renderer->device().waitIdle();
    if (m_editor) m_editor->shutdown();
    m_editor.reset();
    m_scene.reset();
    for (auto& fn : m_atShutdown) fn(); // modules' static GPU caches (e.g. world's MeshLibrary)
    m_atShutdown.clear();
    m_assets.reset();
    if (m_ui) m_ui->shutdown(); // no-op if run() already did it
    m_ui.reset();
    m_audio.reset();
    m_net.reset();     // (after the scene: components ask it whether they're online)
    m_physics.reset(); // after the scene: Rigidbodies remove themselves from the world
    m_renderer.reset();
    m_window.reset();
    // Last: everything that submits jobs (world systems, grass passes, shader
    // hot-reload) is gone. Queued jobs are dropped, running ones finish.
    jobs::shutdown();
    g_engine = nullptr;
}

void Engine::quit()
{
    if (onQuitRequested && !onQuitRequested()) return;
    m_running = false;
}

void Engine::pollEvents()
{
    m_input.beginFrame();
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        m_ui->processEvent(e);
        m_input.processEvent(e);
        m_window->processEvent(e);
    }
    if (m_window->consumeResized()) m_renderer->onResize();
    if (m_window->consumeRefocused()) m_renderer->onFocus();
    if (m_window->shouldClose()) {
        if (!onCloseRequested || onCloseRequested()) m_running = false;
        else m_window->cancelClose();
    }
}

void Engine::run()
{
    while (step()) {
    }
    finish();
}

bool Engine::step()
{
    using Clock = std::chrono::steady_clock;
    if (!m_looping) {
        m_looping = m_running = true;
        m_loopStart = m_lastFrame = Clock::now();
    }
    m_renderer->beginInput(); // (low latency: waits until the frame should start)
    pollEvents();
    if (!m_running) return false;
    if (m_window->isMinimized()) {
        if (!m_window->host()) m_window->waitForEvent(); // (a host has its own loop to wait in)
        m_lastFrame = Clock::now(); // don't count time spent minimized
        return true;
    }
    const auto now = Clock::now();
    float realDt = std::chrono::duration<float>(now - m_lastFrame).count();
    m_lastFrame = now;
    realDt = std::min(realDt, 0.25f); // clamp hitches (debugger breaks, loading)
    if (m_fixedFrameDt > 0.0f) realDt = m_fixedFrameDt; // VE_FIXED_DT: simulate a steady frame rate (tests)

    m_time.unscaledDeltaTime = realDt;
    m_time.deltaTime = realDt * m_time.timeScale;
    m_time.time += m_time.deltaTime;
    m_time.realTime = std::chrono::duration<float>(now - m_loopStart).count();
    m_time.fixedDeltaTime = m_config.fixedTimestep;
    const bool loadingFrame = loading();
    if (m_bench) m_bench->frameStart = threadCpuMs();
    Profiler::get().beginFrame();
    tickFrame();
    Profiler::get().endFrame();
    // The window appears with its first frame (a black, unresponsive
    // window while the engine starts up looks hung).
    if (!m_windowShown) {
        m_windowShown = true;
        if (!m_renderer->settings().headless) m_window->show();
    }
    if (m_bench && !loadingFrame) benchFrame(std::chrono::duration<float, std::milli>(Clock::now() - now).count());
    ++m_time.frameCount;
    if (m_server) { // (a server ticks at a steady rate instead of as fast as it can draw)
        const auto next = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / std::max(1.0f, m_config.serverTickRate)));
        std::this_thread::sleep_until(next);
    }
    return m_running;
}

void Engine::finish()
{
    m_looping = m_running = false;
    m_renderer->device().waitIdle();
    m_ui->shutdown();
}

void Engine::beginLoading(std::unique_ptr<Scene> loadingScene, float minSeconds, const glm::vec4& clearColor)
{
    m_loadingScene = loadingScene ? std::move(loadingScene) : std::make_unique<Scene>();
    m_loadMinSeconds = minSeconds;
    m_loadElapsed = 0.0f;
    m_loadStart = std::chrono::steady_clock::now();
    m_loadSteps.clear();
    m_loadTasks.clear();
    m_loadStepsTotal = m_loadStepsDone = 0;
    m_loadFrames = 0;
    m_loadStatus = "Loading";
    m_loadClearColor = clearColor;
    m_renderer->setLoadingFrames(!loadingInEditor(), clearColor);
    m_loadEvents.emit({LoadEvent::Type::Began, {}, 0.0f, 0.0f});
}

void Engine::addLoadStep(std::string name, std::function<void()> step)
{
    if (!loading()) {
        step(); // nothing to show progress on: just do it
        return;
    }
    m_loadSteps.push_back({std::move(name), std::move(step)});
    ++m_loadStepsTotal;
}

void Engine::addLoadStepOverFrames(std::string name, std::function<float()> step)
{
    if (!loading()) {
        while (step() < 1.0f) {
        }
        return;
    }
    LoadStep s;
    s.name = std::move(name);
    s.overFrames = std::move(step);
    m_loadSteps.push_back(std::move(s));
    ++m_loadStepsTotal;
}

void Engine::addSceneLoad(std::string name, std::filesystem::path scenePath, std::function<void(const std::vector<GameObject*>&)> then)
{
    // Parsing starts when the step does (the file may not exist yet when it's queued, e.g. written by an earlier step).
    std::shared_ptr<SceneLoad> load;
    addLoadStepOverFrames(std::move(name), [this, load, scenePath = std::move(scenePath), then = std::move(then)]() mutable -> float {
        if (!load) load = SceneSerializer::loadAsync(*m_scene, scenePath);
        // Outside loading: no frames to spread it over.
        const float p = load->step(loading() ? kLoadingStartBudgetMs : 0.0f);
        if (!load->done()) return std::min(p, 0.999f);
        if (then) then(load->roots());
        load.reset();
        return 1.0f;
    });
}

void Engine::addLoadTask(std::string name, std::function<float()> progress)
{
    if (loading()) m_loadTasks.push_back({std::move(name), std::move(progress), 0.0f});
}

float Engine::loadProgress() const
{
    // Steps and tasks weigh the same; each task counts with its own progress.
    const size_t parts = m_loadStepsTotal + m_loadTasks.size();
    if (parts == 0) return loading() ? 0.0f : 1.0f;
    float done = float(m_loadStepsDone);
    if (!m_loadSteps.empty() && m_loadSteps.front().overFrames) done += m_loadSteps.front().progress; // (one in progress)
    for (const LoadTask& t : m_loadTasks) done += t.last;
    return std::clamp(done / float(parts), 0.0f, 1.0f);
}

void Engine::endLoading()
{
    m_loadingScene.reset();
    m_loadTasks.clear();
    m_loadSteps.clear();
    m_renderer->setLoadingFrames(false);
    m_accumulator = 0.0; // no burst of fixed steps for the time spent loading
    Profiler::get().reset(); // loading frames have different zones and timings
    const float took = loadSeconds();
    log::info("Loading done in {:.1f} s", took);
    m_loadEvents.emit({LoadEvent::Type::Ended, {}, took, 1.0f});
}

float Engine::loadSeconds() const
{
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - m_loadStart).count();
}

void Engine::runLoadStep()
{
    // One main-thread step per frame (the screen is redrawn in between).
    if (m_loadSteps.empty()) return;
    LoadStep& front = m_loadSteps.front();
    m_loadStatus = front.name;
    if (!front.started) {
        front.started = true;
        m_loadEvents.emit({LoadEvent::Type::StepStarted, front.name, 0.0f, loadProgress()});
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (front.overFrames) {
        front.progress = std::clamp(front.overFrames(), 0.0f, 1.0f);
        front.seconds += std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
        if (front.progress < 1.0f) return; // (again next frame)
    } else {
        front.run();
        front.seconds += std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
    }
    LoadStep step = std::move(m_loadSteps.front());
    m_loadSteps.erase(m_loadSteps.begin());
    const float took = step.seconds; // (over frames: the time spent in it, not the frames in between)
    log::info("Loading: '{}' took {:.2f} s", step.name, took);
    ++m_loadStepsDone;
    m_loadEvents.emit({LoadEvent::Type::StepFinished, step.name, took, loadProgress()});
}

bool Engine::pollLoadTasks()
{
    bool tasksDone = true;
    for (LoadTask& t : m_loadTasks) {
        const float before = t.last;
        t.last = std::clamp(t.progress ? t.progress() : 1.0f, 0.0f, 1.0f);
        if (t.last >= 1.0f && before < 1.0f) {
            log::info("Loading: '{}' done at {:.1f} s", t.name, loadSeconds());
            m_loadEvents.emit({LoadEvent::Type::TaskFinished, t.name, loadSeconds(), loadProgress()});
        }
        if (t.last < 1.0f) {
            if (tasksDone && m_loadSteps.empty()) m_loadStatus = t.name;
            tasksDone = false;
        }
    }
    if (!m_loadSteps.empty()) m_loadStatus = m_loadSteps.front().name;
    return tasksDone && m_loadSteps.empty();
}

bool Engine::compilesBlockLoading()
{
    // Shaders created while loading compiled their pipelines in the
    // background: wait for them, so the world doesn't pop in after loading.
    const CompileStatus c = m_renderer->compileStatus();
    if (c.pipelinesPending == 0) return false;
    m_loadStatus = "Compiling shaders";
    return true;
}

void Engine::setEditor(std::unique_ptr<EditorHook> editor)
{
    if (m_editor) m_editor->shutdown();
    m_editor = std::move(editor);
}

bool Engine::editorPaused() const
{
    return m_editor && m_editor->paused();
}

bool Engine::loadingInEditor() const
{
    return m_loadingScene && m_editor && m_editor->editing();
}

void Engine::tickLoading()
{
    const auto frameStart = std::chrono::steady_clock::now();
    m_renderer->setLoadingFrames(true, m_loadClearColor);
    m_ui->beginFrame();
    m_input.setUiCapture(m_ui->wantsKeyboard(), m_ui->wantsMouse());
    m_loadElapsed += m_time.unscaledDeltaTime;

    // The first frame only draws the loading screen (nothing on screen yet).
    // Then one step per frame, and starting the new objects (their start():
    // meshes, grass, ...) gets a time budget so the screen keeps moving.
    const bool firstFrame = m_loadFrames++ == 0;
    if (!firstFrame) {
        runLoadStep();
        // (What the step left of the frame's budget; at least one object starts.)
        const float spent = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frameStart).count();
        m_scene->startPending(std::max(kLoadingStartBudgetMs - spent, 0.01f));
    }
    // The world streams (runInEditor objects only), gameplay waits.
    m_scene->update(m_time.deltaTime, true);
    m_scene->lateUpdate(m_time.deltaTime, true);
    const bool done = !firstFrame && pollLoadTasks() && !m_scene->startsDeferred() && !compilesBlockLoading();

    m_loadingScene->startPending();
    m_loadingScene->update(m_time.unscaledDeltaTime);
    m_loadingScene->lateUpdate(m_time.unscaledDeltaTime);
    m_loadingScene->onGui();
    if (wantsRender()) m_renderer->render(*m_loadingScene, m_time);
    m_ui->endFrameIfNotRendered();
    m_loadingScene->flushDestroyed();
    m_scene->flushDestroyed();

    if (done && m_loadElapsed >= m_loadMinSeconds) {
        endLoading();
        return;
    }
    // A loading screen needs no more than ~30 Hz: the cores are better spent
    // on the loading workers (software renderers and weak CPUs especially).
    const auto frameTime = std::chrono::steady_clock::now() - frameStart;
    if (frameTime < std::chrono::milliseconds(33)) std::this_thread::sleep_for(std::chrono::milliseconds(33) - frameTime);
}

bool Engine::wantsRender()
{
    if (!m_server) return true;
    // Server: a keep-alive frame about once a second (uploads, deferred deletes).
    if (m_time.realTime - m_lastServerRender < 1.0) return false;
    m_lastServerRender = m_time.realTime;
    return true;
}

void Engine::tickFrame()
{
    if (!m_betweenFrames.empty())
        for (auto& fn : std::exchange(m_betweenFrames, {})) fn();
    m_net->poll(); // (also while loading: keeps the connection alive; messages wait for the load)
    // Loading while the editor is open: no game loading screen. The editor
    // stays usable and shows progress while the world fills in around it.
    const bool editorLoading = loadingInEditor();
    if (m_loadingScene && !editorLoading) {
        tickLoading();
        return;
    }
    // (Like the loading screen: the first frame only draws, then a step per
    // frame and new objects started within a time budget.)
    const auto frameStart = std::chrono::steady_clock::now();
    const bool editorLoadWork = editorLoading && m_loadFrames++ > 0;
    if (editorLoading) {
        m_renderer->setLoadingFrames(false);
        m_loadElapsed += m_time.unscaledDeltaTime;
        if (editorLoadWork) runLoadStep();
    }
    m_ui->beginFrame();
    ui::System::get().route(*this); // game UI first: what it takes, gameplay doesn't see (+ ImGui's capture)

    if (m_editor) m_editor->beginFrame(m_time.unscaledDeltaTime);
    // Editor "Edit" mode: the game is paused; only runInEditor objects update.
    const bool paused = editorPaused() || gamePaused || editorLoading;

    m_audio->music().setHeld(editorPaused()); // (music is the game's; also for a mood that starts now)
    if (!editorLoading) {
        m_scene->startPending();
    } else if (editorLoadWork) {
        const float spent = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frameStart).count();
        m_scene->startPending(std::max(kLoadingStartBudgetMs - spent, 0.01f));
    }

    // Fixed timestep: run as many fixed steps as the elapsed time requires.
    if (!paused) m_accumulator += m_time.deltaTime;
    int steps = 0;
    // Each step: gameplay fixedUpdate() hooks (forces, character movement), then the physics world.
    {
        VE_PROFILE("Fixed update + physics");
        while (m_accumulator >= m_time.fixedDeltaTime && steps < m_config.maxFixedStepsPerFrame) {
            m_scene->fixedUpdate(m_time.fixedDeltaTime);
            const auto t0 = std::chrono::steady_clock::now();
            m_physics->step(*m_scene, m_time.fixedDeltaTime);
            m_physics->lastStepMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
            m_accumulator -= m_time.fixedDeltaTime;
            ++steps;
        }
        if (steps == m_config.maxFixedStepsPerFrame) m_accumulator = 0.0; // drop time we can't catch up on
        m_time.fixedAlpha = static_cast<float>(m_accumulator / m_time.fixedDeltaTime);
        // Smooth motion: place physics objects between their last two fixed-step poses.
        if (!paused) m_physics->interpolate(*m_scene, m_time.fixedAlpha);
    }

    DataAssets::poll(m_time.unscaledDeltaTime); // biome / foliage / grass / material files edited on disk
    m_assets->updateMaterials();                // (material files apply their changes in place)
    m_assets->updateCooking();                  // finished background texture cooks
    {
        VE_PROFILE("Update");
        m_scene->update(m_time.deltaTime, paused);
    }
    {
        VE_PROFILE("Late update");
        m_scene->lateUpdate(m_time.deltaTime, paused);
    }
    {
        VE_PROFILE("Network");
        m_net->flush(); // what we own moved / changed this frame
    }
    debug::drawEngineChannels(); // colliders, navmesh, agents (when their F1 channels are on)
    if (editorLoadWork && pollLoadTasks() && !m_scene->startsDeferred() && !compilesBlockLoading()) endLoading(); // (no minimum time: there's no screen to read)
    {
        VE_PROFILE("GUI");
        m_scene->onGui();
        debug::drawLabels();            // ve::debug::text, under everything else
        ui::System::get().draw(*this); // game UI canvases (under the tools' ImGui windows)
        if (m_editor) m_editor->onGui();
        m_ui->drawDebugOverlay();
    }

    if (Camera* cam = m_scene->mainCamera()) {
        const Transform& t = cam->transform();
        m_audio->setListener(t.position(), t.forward(), t.up());
    }
    {
        VE_PROFILE("Audio");
        // Ambience is heard in Edit mode too. Only its players: the other components of their objects wait.
        if (editorPaused() && !editorLoading && !m_audio->paused())
            m_scene->forEachActive<AmbiencePlayer>([&](AmbiencePlayer& a) { a.update(m_time.unscaledDeltaTime); });
        m_audio->update(m_time.unscaledDeltaTime);
    }
    if (wantsRender()) {
        VE_PROFILE("Render");
        if (auto* probes = m_renderer->graph().findPass<ReflectionProbePass>()) probes->watchSurroundings = editorPaused();
        m_renderer->render(*m_scene, m_time);
    }
    debug::endFrame(m_time.realTime); // one-frame lines are drawn: drop them
    m_ui->endFrameIfNotRendered();
    m_scene->flushDestroyed();
}

} // namespace ve
