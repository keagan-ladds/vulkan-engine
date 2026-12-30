// =============================================================================
// Savanna - the engine's test scene.
//
// Builds a small open world that exercises every engine feature:
//   terrain/grass/water with custom shaders, glTF import, textures from PNG,
//   sun + moon cascaded shadows, point light cube shadows (campfire, torches),
//   sky + volumetric clouds + fog + bloom (ve_effects), particles, weather,
//   3D audio, ImGui HUD, and a fixed-timestep player controller.
// =============================================================================

#include "EditorTest.hpp"
#include "LoadingScreen.hpp"
#include "World.hpp"
#include "Building.hpp"
#include "Backdrop.hpp"
#include "Player.hpp"
#include "Vehicles.hpp"
#include "AutoTest.hpp"
#include "Harvest.hpp"
#include "Hud.hpp"
#include "Inventory.hpp"
#include "MainMenu.hpp"
#include "Multiplayer.hpp"
#include "Pickups.hpp"
#include "Props.hpp"
#include "RiverLife.hpp"
#include "SavannaLayout.hpp"
#include "Stress.hpp"
#include "StreamTest.hpp"
#include "Vegetation.hpp"
#include "ai/Director.hpp"
#include "ai/Trace.hpp"

#include <ve/app/CookTool.hpp>
#include <ve/debug/Debug.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WaterSurface.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <random>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/SaveGame.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/core/Env.hpp>
#include <ve/render/Instancing.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/ve.hpp>
#ifdef VE_WORLD_BUILDER
#include <ve/worldbuilder/WorldBuilder.hpp>
#endif
#include <vfx/Atmosphere.hpp>
#include <vfx/Bloom.hpp>
#include <vfx/ColorGrading.hpp>
#include <vfx/ContactShadows.hpp>
#include <vfx/DepthOfField.hpp>
#include <vfx/PhotoMode.hpp>
#include <vfx/Particles.hpp>
#include <vfx/ScreenSpaceGI.hpp>
#include <vfx/ScreenSpaceReflections.hpp>
#include <vfx/Vfx.hpp>
#include <vfx/VolumetricFog.hpp>
#include <vfx/DayNight.hpp>
#include <vfx/Weather.hpp>

#include <glm/gtc/constants.hpp>

#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>

using namespace savanna;

namespace {
// Test hook: five grass benders placed in front of the camera once it exists.
class BenderRing : public ve::GameObject {
public:
    BenderRing(ve::Terrain* terrain, float ahead, float side) : m_terrain(terrain), m_ahead(ahead), m_side(side) {}
    void update(float) override
    {
        ve::Camera* cam = scene().mainCamera();
        if (m_placed || !cam) return;
        m_placed = true;
        const glm::vec3 eye = cam->transform().position();
        const glm::vec3 f = ve::math::flat(cam->transform().forward());
        const glm::vec3 r(-f.z, 0.0f, f.x);
        const glm::vec3 c = eye + f * m_ahead + r * m_side;
        for (int i = 0; i < 5; ++i) {
            const float a = float(i) * 1.2566f, x = c.x + std::cos(a) * 3.0f, z = c.z + std::sin(a) * 3.0f;
            auto& o = scene().spawn("TestBender");
            o.transform().setLocalPosition({x, m_terrain->height(x, z), z});
            o.addComponent<ve::GrassBender>().radius = 0.4f + 0.3f * float(i);
        }
    }

private:
    ve::Terrain* m_terrain;
    float m_ahead, m_side;
    bool m_placed = false;
};

// Test hook: brush a hill and a desert patch in front of the camera (terrain tools).
class SculptTest : public ve::GameObject {
public:
    explicit SculptTest(ve::Terrain* terrain) : m_terrain(terrain) {}
    void update(float) override
    {
        ve::Camera* cam = scene().mainCamera();
        if (m_done || !cam || m_terrain->version() == 0) return;
        m_done = true;
        const glm::vec3 f = ve::math::flat(cam->transform().forward());
        const glm::vec3 r(-f.z, 0.0f, f.x), eye = cam->transform().position();
        const glm::vec3 hill = eye + f * 28.0f + r * 6.0f, sand = eye + f * 14.0f - r * 6.0f;
        ve::Terrain::Brush raise;
        raise.radius = 9.0f;
        raise.strength = 1.0f;
        for (int i = 0; i < 25; ++i) m_terrain->applyBrush(raise, {hill.x, hill.z}, 0.05f); // +10 m
        ve::Terrain::Brush smooth = raise;
        smooth.mode = ve::Terrain::Brush::Mode::Smooth;
        for (int i = 0; i < 10; ++i) m_terrain->applyBrush(smooth, {hill.x, hill.z}, 0.05f);
        ve::Terrain::Brush paint;
        paint.mode = ve::Terrain::Brush::Mode::Paint;
        paint.radius = 7.0f;
        paint.strength = 1.0f;
        for (size_t b = 0; b < m_terrain->biomes.size(); ++b)
            if (m_terrain->biomes[b].name == "Desert") paint.biome = int(b);
        for (int i = 0; i < 10; ++i) m_terrain->applyBrush(paint, {sand.x, sand.z}, 0.05f);
    }

private:
    ve::Terrain* m_terrain;
    bool m_done = false;
};

// Test hook: a striped box sliding left/right in front of the camera (TAA motion vectors).
// SAVANNA_DRAW=shapes: one of each ve::debug shape in a row by the camp (screenshots).
class DebugShapes : public ve::GameObject {
public:
    DebugShapes() : GameObject("Debug shapes") {}
    void update(float) override
    {
        namespace dbg = ve::debug;
        const ve::Terrain* t = ve::Terrain::find(scene());
        auto at = [&](float x) {
            const glm::vec2 p = savanna::layout::kCamp + glm::vec2(14.0f + x * 2.2f, 9.0f);
            return glm::vec3(p.x, (t ? t->height(p.x, p.y) : 3.0f) + 1.0f, p.y);
        };
        const glm::quat turn = glm::angleAxis(0.5f, glm::vec3(0, 1, 0));
        dbg::box(at(0), glm::vec3(0.5f), turn, dbg::kOrange);
        dbg::sphere(at(1), 0.6f, dbg::kCyan);
        dbg::capsule(at(2) - glm::vec3(0, 0.5f, 0), at(2) + glm::vec3(0, 0.5f, 0), 0.35f, dbg::kYellow);
        dbg::cylinder(at(3) - glm::vec3(0, 0.7f, 0), at(3) + glm::vec3(0, 0.7f, 0), 0.45f, dbg::kGreen);
        dbg::arrow(at(4) - glm::vec3(0, 0.7f, 0), at(4) + glm::vec3(0.4f, 0.8f, 0), dbg::kRed, {.thickness = 3.0f});
        dbg::axes(at(5), turn, 0.8f);
        dbg::circle(at(6), {0, 1, 0}, 0.6f, dbg::kMagenta);
        dbg::cross(at(7), 0.8f, dbg::kWhite, {.depthTest = false});
        dbg::text(at(0) + glm::vec3(0, 1.0f, 0), "box", dbg::kWhite);
        dbg::text(at(7) + glm::vec3(0, 1.0f, 0), "on top", dbg::kWhite);
    }
};

// SAVANNA_POSE_PATH: flies the player along keyed poses (recorded camera
// moves, with VE_CAPTURE_COUNT and VE_FIXED_DT). Each key is
// "seconds,x,y,z,yawDeg,pitchDeg" (the pose as SAVANNA_POSE takes it; seconds
// since the world started), keys separated by ';'. The values run smoothly
// through the keys and stay at the last one.
class PosePath : public ve::GameObject {
public:
    PosePath(Player& player, const std::string& keys) : m_player(&player)
    {
        size_t at = 0;
        while (at < keys.size()) {
            const size_t end = std::min(keys.find(';', at), keys.size());
            Key k;
            if (std::sscanf(keys.substr(at, end - at).c_str(), "%f,%f,%f,%f,%f,%f", &k.t, &k.v[0], &k.v[1], &k.v[2], &k.v[3], &k.v[4]) == 6 &&
                (m_keys.empty() || k.t > m_keys.back().t))
                m_keys.push_back(k);
            at = end + 1;
        }
    }
    void update(float dt) override
    {
        if (m_keys.empty()) return;
        m_t += dt;
        size_t i = 0;
        while (i + 2 < m_keys.size() && m_t > m_keys[i + 1].t) ++i;
        const Key& a = m_keys[i];
        const Key& b = m_keys[std::min(i + 1, m_keys.size() - 1)];
        const float span = std::max(b.t - a.t, 1e-4f), u = std::clamp((m_t - a.t) / span, 0.0f, 1.0f);
        // (a cubic through the keys: the slope at a key is the one between its neighbours, 0 at the ends)
        auto slope = [&](size_t k, int c) {
            if (k == 0 || k + 1 >= m_keys.size()) return 0.0f;
            return (m_keys[k + 1].v[c] - m_keys[k - 1].v[c]) / (m_keys[k + 1].t - m_keys[k - 1].t);
        };
        float v[5];
        for (int c = 0; c < 5; ++c) {
            const float m0 = slope(i, c) * span, m1 = slope(i + 1, c) * span, u2 = u * u, u3 = u2 * u;
            v[c] = (2 * u3 - 3 * u2 + 1) * a.v[c] + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * b.v[c] + (u3 - u2) * m1;
        }
        m_player->setPose({v[0], v[1], v[2]}, v[3], v[4]);
    }

private:
    struct Key {
        float t = 0.0f, v[5] = {};
    };
    Player* m_player;
    std::vector<Key> m_keys;
    float m_t = 0.0f;
};

// SAVANNA_TONEMAPPERS: after the VE_CAPTURE frame of a headless run, stops time
// and saves the same picture once per tonemapper (numbers of
// ColorGradingSettings::Tonemapper, 7 = the scene's view LUT), next to that
// capture as <name>_tm<number>.png.
class TonemapperSheet : public ve::GameObject {
public:
    explicit TonemapperSheet(const std::string& list) : m_from(ve::env::integer("VE_CAPTURE_FRAME", 150))
    {
        for (size_t at = 0; at < list.size(); at = std::min(list.find(',', at), list.size() - 1) + 1) m_list.push_back(std::atoi(list.c_str() + at));
    }
    void lateUpdate(float) override
    {
        const int i = ++m_frame - m_from - 2; // (world frames count from 0, and the VE_CAPTURE frame itself comes first)
        auto* grade = renderer().graph().findPass<vfx::ColorGradingPass>();
        const auto path = ve::env::get("VE_CAPTURE");
        if (i < 0 || i >= int(m_list.size()) || !grade || !path) return;
        engine().time().timeScale = 0.0f;
        grade->enabled = true;
        grade->settings.tonemapper = static_cast<vfx::ColorGradingSettings::Tonemapper>(m_list[size_t(i)]);
        const std::filesystem::path p{std::string(*path)};
        renderer().requestCapture((p.parent_path() / (p.stem().string() + "_tm" + std::to_string(m_list[size_t(i)]) + ".png")).string());
    }

private:
    std::vector<int> m_list;
    int m_from, m_frame = 0;
};

// SAVANNA_TIME_TO: a time lapse for a headless recording. The clock stands at
// SAVANNA_TIME until the VE_CAPTURE_FRAME and reaches SAVANNA_TIME_TO evenly at
// the last of the VE_CAPTURE_COUNT frames, however long loading took.
class TimeLapse : public ve::GameObject {
public:
    TimeLapse(vfx::DayNightCycle& clock, float to)
        : m_clock(&clock), m_from(clock.timeOfDay), m_to(to), m_first(ve::env::integer("VE_CAPTURE_FRAME", 150)),
          m_count(std::max(ve::env::integer("VE_CAPTURE_COUNT", 1), 2))
    {
        clock.dayLengthMinutes = 1e6f; // (it stands still between two of these updates)
    }
    void update(float) override
    {
        const float u = std::clamp(float(m_frame++ - m_first) / float(m_count - 1), 0.0f, 1.0f);
        if (auto* clock = m_clock.get(scene())) clock->timeOfDay = m_from + (m_to - m_from) * u;
    }

private:
    ve::ObjectRef<vfx::DayNightCycle> m_clock;
    float m_from, m_to;
    int m_first, m_count, m_frame = 0;
};

class Mover : public ve::GameObject {
public:
    void update(float dt) override
    {
        ve::Camera* cam = scene().mainCamera();
        if (!cam) return;
        if (!m_started) {
            m_started = true;
            const glm::vec3 f = ve::math::flat(cam->transform().forward());
            m_right = glm::vec3(-f.z, 0.0f, f.x);
            m_centre = cam->transform().position() + f * 5.0f - glm::vec3(0.0f, 0.4f, 0.0f);
            auto& box = addComponent<ve::PrimitiveRenderer>();
            box.size = {1.0f, 1.0f, 1.0f};
            box.color = {0.9f, 0.9f, 0.9f, 1.0f};
            box.texture = "textures/reed_screen.png"; // high-contrast detail to judge sharpness
        }
        m_t += dt;
        transform().setLocalPosition(m_centre + m_right * (std::sin(m_t * 1.5f) * 2.0f));
    }

private:
    glm::vec3 m_centre{0.0f}, m_right{1.0f, 0.0f, 0.0f};
    float m_t = 0.0f;
    bool m_started = false;
};


// SAVANNA_PHOTO test hook: enters photo mode after the world settled, takes a
// 1-sample normal-quality reference shot and then the real one (same frozen
// view), then quits. The view is the camp's, or with SAVANNA_POSE the
// player's (and its SAVANNA_FOV lens).
class PhotoShot : public ve::GameObject {
public:
    PhotoShot(vfx::PhotoMode& pm, int samples, int resolution, float aperture)
        : GameObject("PhotoShot"), m_pm(pm), m_samples(samples), m_resolution(resolution), m_aperture(aperture)
    {
        runInEditor = true;
    }
    void update(float) override
    {
        m_t += time().unscaledDeltaTime;
        if (m_state == 0 && m_t > 4.0f) {
            m_pm.enter();
            if (!ve::env::get("SAVANNA_POSE")) {
                // A fixed view of the camp (the headless player's view isn't stable).
                const glm::vec3 eye(layout::kCamp.x - 8.0f, 4.8f, layout::kCamp.y + 12.0f);
                const glm::vec3 d = glm::vec3(layout::kCamp.x, 3.6f, layout::kCamp.y) - eye;
                m_pm.setView(eye, glm::degrees(ve::math::yawOf(d)), glm::degrees(ve::math::pitchOf(d)));
            }
            if (m_aperture > 0.0f)
                if (auto* dof = renderer().graph().findPass<vfx::DepthOfFieldPass>()) {
                    dof->enabled = true;
                    dof->aperture = m_aperture;
                }
            m_pm.samples = 1;
            m_pm.resolution = 0;
            m_pm.maxQuality = false;
            m_pm.takePhoto();
            m_state = 1;
        } else if (m_state == 1 && !m_pm.lastPhoto().empty()) {
            m_reference = m_pm.lastPhoto();
            m_pm.samples = m_samples;
            m_pm.resolution = m_resolution;
            m_pm.maxQuality = true;
            m_t = 0.0f;
            m_state = 2;
        } else if (m_state == 2 && m_t > 1.2f) { // file names have 1 s resolution
            m_pm.takePhoto();
            m_state = 3;
        } else if (m_state == 3 && m_pm.lastPhoto() != m_reference) {
            m_pm.exit();
            engine().quit();
            m_state = 4;
        }
    }

private:
    vfx::PhotoMode& m_pm;
    int m_samples, m_resolution;
    float m_aperture;
    std::string m_reference;
    float m_t = 0.0f;
    int m_state = 0;
};

// SAVANNA_TOUR=<folder> test hook (big worlds: SAVANNA_SCENE=scenes/bigworld.json):
// flies the photo camera to a few views spread over the terrain, waits at each
// until the terrain and foliage around it have streamed in, saves a screenshot
// and logs what streaming did (cooked vs generated, times), then quits.
// SAVANNA_HIDE_RIVERS=1 test hook: keeps the WaterSurface (rivers and lakes) inactive.
class HideRivers : public ve::GameObject {
public:
    HideRivers() : GameObject("HideRivers") { runInEditor = true; }
    void update(float) override
    {
        if (auto* ws = scene().findFirst<ve::WaterSurface>(); ws && ws->activeSelf()) ws->setActive(false);
    }
};

class WorldTour : public ve::GameObject {
public:
    WorldTour(vfx::PhotoMode& pm, std::string folder) : GameObject("WorldTour"), m_pm(pm), m_folder(std::move(folder))
    {
        runInEditor = true;
    }
    void update(float) override
    {
        m_t += time().unscaledDeltaTime;
        const ve::Terrain* terrain = ve::Terrain::find(scene());
        if (!terrain || engine().loading()) return;
        if (m_view < 0) {
            if (m_t < 2.0f) return;
            // SAVANNA_TOUR_HIDE=foliage,grass,water: remove those (what draws what?).
            const std::string hide(ve::env::get("SAVANNA_TOUR_HIDE").value_or(""));
            if (hide.find("foliage") != std::string::npos)
                scene().forEachActive<ve::Foliage>([](ve::Foliage& f) { f.destroy(); }); // (its system and instances go with it)
            if (hide.find("grass") != std::string::npos)
                scene().forEachActive<ve::GrassLayer>([](ve::GrassLayer& g) { g.destroy(); });
            if (hide.find("water") != std::string::npos) {
                if (ve::GameObject* w = scene().find("Water")) w->setActive(false);
                if (auto* ws = scene().findFirst<ve::WaterSurface>()) ws->setActive(false); // (rivers and lakes)
            }
            // SAVANNA_TOUR_WATER=near,far: the rivers' and lakes' level distances
            // (m; A/B shots of the switch: e.g. 0,100000 = all mid).
            if (const auto wl = ve::env::get("SAVANNA_TOUR_WATER"))
                if (auto* ws = scene().findFirst<ve::WaterSurface>()) {
                    std::sscanf(std::string(*wl).c_str(), "%f,%f", &ws->nearDistance, &ws->farDistance);
                    ws->markDirty();
                }
            logStats("after loading");
            // SAVANNA_TOUR_MAPS=1: pictures of the environmental maps over the whole terrain.
            if (ve::env::flag("SAVANNA_TOUR_MAPS")) {
                const auto t0 = std::chrono::steady_clock::now();
                const auto maps = terrain->maps();
                const auto d = terrain->data();
                for (int m = 0; m < int(ve::TerrainMap::Count); ++m) {
                    const auto map = ve::TerrainMap(m);
                    ve::savePng(m_folder + "/map_" + ve::terrainMapName(map) + ".png", maps->image(map, glm::vec4(d->origin, d->boundsMax()), 1024));
                }
                // Where two layers grow over the moisture map, 1.2 km around the
                // first view's target (SAVANNA_TOUR_AT moves it): fever trees
                // red, acacias yellow (their rules: wet ground / dry ground).
                if (auto* f = scene().findFirst<ve::Foliage>(); f && f->system()) {
                    const View& v = views().front();
                    const glm::vec2 c = v.target * (0.5f * terrain->size);
                    const glm::vec4 area(c.x - 600.0f, c.y - 600.0f, c.x + 600.0f, c.y + 600.0f);
                    ve::ImagePixels img = maps->image(ve::TerrainMap::Moisture, area, 800);
                    auto plot = [&](const char* layerName, glm::u8vec3 colour) {
                        const int layer = f->layerIndex(layerName);
                        if (layer < 0) return 0;
                        int count = 0;
                        for (const glm::vec3& p : f->system()->query(uint32_t(layer), c, 600.0f)) {
                            const int x = int((p.x - area.x) / (area.z - area.x) * float(img.width));
                            const int y = int((area.w - p.z) / (area.w - area.y) * float(img.height));
                            for (int dy = -1; dy <= 1; ++dy)
                                for (int dx = -1; dx <= 1; ++dx) {
                                    const int px = x + dx, py = y + dy;
                                    if (px < 0 || py < 0 || px >= img.width || py >= img.height) continue;
                                    uint8_t* q = &img.rgba[(size_t(py) * size_t(img.width) + size_t(px)) * 4];
                                    q[0] = colour.r;
                                    q[1] = colour.g;
                                    q[2] = colour.b;
                                }
                            ++count;
                        }
                        return count;
                    };
                    const int acacias = plot("Acacias", {240, 200, 40}), fever = plot("Fever trees", {230, 40, 40});
                    ve::savePng(m_folder + "/map_moisture_trees.png", img);
                    ve::log::info("[tour] moisture with trees: {} acacias, {} fever trees within 600 m", acacias, fever);
                }
                ve::log::info("[tour] environment maps written ({:.0f} ms, global pass {})",
                              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                              maps->globalCooked() ? "cooked" : "computed");
            }
            m_pm.enter();
            next();
            return;
        }
        if (ve::Camera* cam = scene().mainCamera()) cam->farPlane = 14000.0f; // (kilometres of view)
        auto* foliage = scene().findFirst<ve::Foliage>();
        const ve::FoliageSystem* sys = foliage ? foliage->system() : nullptr;
        const bool settled = terrain->loadProgress() >= 0.999f && (!sys || (sys->stats().pending == 0 && sys->stats().farPending == 0));
        if (m_state == 0 && ((settled && m_t > 2.5f) || m_t > 60.0f)) {
            if (!settled)
                ve::log::warn("[tour] {}: still streaming after 60 s (terrain {:.3f}, foliage cells pending {})", views()[size_t(m_view)].name,
                              terrain->loadProgress(), sys ? sys->stats().pending : 0u);
            m_settleSeconds = m_t;
            // A plain photo-mode capture: the view without the UI.
            m_previous = m_pm.lastPhoto();
            m_pm.outputDirectory = m_folder;
            m_pm.samples = 1;
            m_pm.resolution = 0;
            m_pm.maxQuality = false;
            m_pm.takePhoto();
            m_state = 1;
        } else if (m_state == 1 && m_pm.lastPhoto() != m_previous && std::filesystem::exists(m_pm.lastPhoto())) {
            std::error_code ec;
            std::filesystem::rename(m_pm.lastPhoto(), m_folder + "/" + std::to_string(m_view + 1) + "_" + views()[size_t(m_view)].name + ".png", ec);
            logStats(std::string(views()[size_t(m_view)].name) + " (settled in " + std::to_string(m_settleSeconds).substr(0, 4) + " s)");
            m_t = 0.0f;
            m_state = 2;
        } else if (m_state == 2 && m_t > 1.1f) { // (photo file names have 1 s resolution)
            next();
        }
    }

private:
    struct View {
        const char* name;
        glm::vec2 eye;    ///< x, z as fractions of the terrain's half size
        float above;      ///< metres above the ground there
        glm::vec2 target; ///< x, z as fractions
        float targetAbove;
    };
    static const std::vector<View>& views()
    {
        // SAVANNA_TOUR_AT=ex,ez,above,tx,tz: one view of your own instead (fractions of the half size, metres above ground).
        if (const auto at = ve::env::get("SAVANNA_TOUR_AT")) {
            static std::vector<View> custom;
            if (custom.empty()) {
                View c{"custom", {}, 0.0f, {}, 0.0f};
                std::sscanf(std::string(*at).c_str(), "%f,%f,%f,%f,%f", &c.eye.x, &c.eye.y, &c.above, &c.target.x, &c.target.y);
                custom.push_back(c);
            }
            return custom;
        }
        static const std::vector<View> v = {
            {"overview", {-0.62f, 0.62f}, 1500.0f, {0.05f, -0.05f}, 0.0f},
            {"mountains", {0.42f, 0.05f}, 80.0f, {0.95f, 0.25f}, 250.0f},
            {"river_valley", {-0.10f, 0.22f}, 120.0f, {0.25f, 0.62f}, 0.0f},
            {"jungle_edge", {-0.20f, 0.15f}, 6.0f, {-0.33f, 0.12f}, 4.0f},
            {"savanna_plain", {0.05f, 0.08f}, 2.2f, {0.25f, -0.05f}, 2.0f},
            {"desert_from_above", {0.22f, 0.05f}, 260.0f, {0.31f, -0.09f}, 0.0f},
        };
        return v;
    }
    void next()
    {
        ++m_view;
        // SAVANNA_TOUR_VIEWS=1,4: only those views (1-based).
        if (const auto only = ve::env::get("SAVANNA_TOUR_VIEWS"))
            while (m_view < int(views().size()) && ("," + std::string(*only) + ",").find("," + std::to_string(m_view + 1) + ",") == std::string::npos)
                ++m_view;
        m_state = 0;
        m_t = 0.0f;
        if (m_view >= int(views().size())) {
            m_pm.exit();
            engine().quit();
            return;
        }
        const ve::Terrain& t = *ve::Terrain::find(scene());
        const float half = 0.5f * t.size;
        const View& v = views()[size_t(m_view)];
        const glm::vec2 e = v.eye * half, g = v.target * half;
        const glm::vec3 eye(e.x, t.height(e.x, e.y) + v.above, e.y);
        const glm::vec3 target(g.x, t.height(g.x, g.y) + v.targetAbove, g.y);
        const glm::vec3 d = target - eye;
        m_pm.setView(eye, glm::degrees(ve::math::yawOf(d)), glm::degrees(ve::math::pitchOf(d)));
    }
    void logStats(const std::string& what)
    {
        const ve::Terrain* t = ve::Terrain::find(scene());
        const ve::Terrain::CookStatus c = t->cookStatus();
        std::string line = "[tour] " + what + ": terrain " + std::to_string(int(t->size)) + " m, sectors " + std::to_string(c.current) + "/" +
                           std::to_string(c.sectors) + " cooked, tiles read " + std::to_string(c.tilesFromCooked) + " / generated " +
                           std::to_string(c.tilesGenerated);
        if (auto* f = scene().findFirst<ve::Foliage>())
            if (const ve::FoliageSystem* sys = f->system()) {
                const ve::FoliageStats& st = sys->stats();
                line += "; foliage " + std::to_string(st.instances) + " instances in " + std::to_string(st.cells) + " cells, loaded " +
                        std::to_string(st.cellsFromCooked) + " cooked / " + std::to_string(st.cellsGenerated) + " placed live, " +
                        std::to_string(st.generateMs).substr(0, 5) + " ms per cell";
                if (st.farSectors) line += ", far lists " + std::to_string(st.farInstances) + " instances in " + std::to_string(st.farSectors) + " sectors";
            }
        if (const auto* w = ve::WorldStreamer::find(scene())) {
            const ve::WorldStreamerStats& st = w->stats();
            line += "; streamed objects " + std::to_string(st.loaded) + " loaded / " + std::to_string(st.unloaded) + " out";
        }
        if (t->mapsInUse()) {
            const auto maps = t->maps();
            line += "; maps: sectors " + std::to_string(maps->sectorsRead()) + " read / " + std::to_string(maps->sectorsComputed()) +
                    " computed, global " + (maps->globalCooked() ? "cooked" : "computed");
        }
        line += "; frame " + std::to_string(time().unscaledDeltaTime * 1000.0f).substr(0, 5) + " ms";
        // What the instanced props cost: camera draws per LOD level, and the
        // GPU time of the opaque and shadow passes (smoothed timestamps).
        const ve::InstanceStats& is = renderer().instances().stats();
        line += "; instances drawn per LOD " + std::to_string(is.visibleLod[0]) + " / " + std::to_string(is.visibleLod[1]) + " / " +
                std::to_string(is.visibleLod[2]) + " / " + std::to_string(is.visibleLod[3]) + ", in shadows " + std::to_string(is.visibleShadow);
        float gpuTotal = 0.0f;
        std::string gpuPasses;
        for (const auto& pass : renderer().graph().passes()) {
            if (!pass->enabled) continue;
            gpuTotal += pass->gpuTimeMs;
            const std::string& n = pass->name();
            if (n.find("Opaque") != std::string::npos || n.find("Shadow") != std::string::npos || n.find("Depth") != std::string::npos)
                gpuPasses += ", " + n + " " + std::to_string(pass->gpuTimeMs).substr(0, 5);
        }
        line += "; GPU ms: all " + std::to_string(gpuTotal).substr(0, 6) + gpuPasses;
        ve::log::info("{}", line);
    }
    vfx::PhotoMode& m_pm;
    std::string m_folder, m_previous;
    float m_t = 0.0f, m_settleSeconds = 0.0f;
    int m_view = -1, m_state = 0;
};

// The loading screen's label while the level builds (first load and reloads).
constexpr const char* kLevelStep = "Loading the savanna";

void buildEffects(ve::Engine& engine)
{
    ve::Renderer& r = engine.renderer();

    // --- Optional effects: sky, clouds, fog, particles, bloom ----------------------
    vfx::Effects fx = vfx::addDefaultEffects(r);
    fx.fog->density = 0.005f;
    fx.fog->heightFalloff = 0.06f;
    fx.bloom->intensity = 0.05f;
    // SAVANNA_TEMPORAL=0: clouds and fog without accumulation over frames (all their steps every frame; comparisons).
    if (!ve::env::flag("SAVANNA_TEMPORAL", true)) fx.atmosphere->temporalClouds = fx.fog->temporal = false;
    // Optional screen-space passes (toggle each in the F1 render-pass list).
    // SAVANNA_SSFX=0 starts with SSGI/SSR and the contact shadows off (SAVANNA_SSGI=0 / SAVANNA_SSR=0 /
    // SAVANNA_CONTACT_SHADOWS=0 for one); SAVANNA_DOF=1 starts with depth of field on.
    const bool ssfx = ve::env::flag("SAVANNA_SSFX", true);
    // On ray tracing GPUs both trace hardware rays; SAVANNA_RT_FX=0 keeps them screen space.
    const bool rtFx = ve::env::flag("SAVANNA_RT_FX", true);
    // The sun's small shadows from the depth buffer (also with ray tracing: grass isn't in its scene).
    r.graph().addPass<vfx::ContactShadowsPass>().enabled = ssfx && ve::env::flag("SAVANNA_CONTACT_SHADOWS", true);
    auto& ssgi = r.graph().addPass<vfx::ScreenSpaceGIPass>();
    ssgi.enabled = ssfx && ve::env::flag("SAVANNA_SSGI", true);
    ssgi.rayTracing = rtFx;
    auto& ssr = r.graph().addPass<vfx::ScreenSpaceReflectionsPass>();
    ssr.enabled = ssfx && ve::env::flag("SAVANNA_SSR", true);
    ssr.rayTracing = rtFx;
    r.graph().addPass<vfx::DepthOfFieldPass>().enabled = ve::env::flag("SAVANNA_DOF");
    // Colour grading + tonemapping: the Gran Turismo 7 curve, for scenes without a SceneLook of their own too.
    // Tune it in F1 > Render passes > Color grading; SAVANNA_GRADE=0 shows the composite's plain ACES instead.
    auto& grading = r.graph().addPass<vfx::ColorGradingPass>();
    grading.enabled = ve::env::flag("SAVANNA_GRADE", true);
}

// A lantern hanging on a short rope from a post by the fire (joints: thrown
// rocks and players set it swinging).
void spawnLantern(ve::Scene& scene, const ve::Terrain& terrain, glm::vec2 at)
{
    const float g = terrain.height(at.x, at.y);
    auto& post = scene.spawn("Lantern post");
    post.transform().setPosition({at.x, g + 1.1f, at.y});
    auto& pr = post.addComponent<ve::PrimitiveRenderer>();
    pr.size = {0.12f, 2.2f, 0.12f};
    pr.color = {0.35f, 0.25f, 0.16f, 1.0f};
    pr.isStatic = true; // (the post and its arm never move)
    post.addComponent<ve::Rigidbody>(ve::Collider::box({0.06f, 1.1f, 0.06f}), ve::BodyType::Static).surface = "Wood";
    auto& arm = scene.spawn("Lantern arm");
    arm.transform().setPosition({at.x + 0.35f, g + 2.15f, at.y});
    auto& ar = arm.addComponent<ve::PrimitiveRenderer>();
    ar.size = {0.7f, 0.08f, 0.08f};
    ar.color = pr.color;
    ar.isStatic = true;
    const glm::vec3 hook{at.x + 0.66f, g + 2.1f, at.y};
    ve::GameObject* prev = nullptr;
    for (int i = 0; i < 2; ++i) { // two rope links, then the lantern
        auto& link = scene.spawn("Lantern rope");
        link.transform().setPosition(hook - glm::vec3(0.0f, 0.18f * float(i + 1), 0.0f));
        auto& lr = link.addComponent<ve::PrimitiveRenderer>();
        lr.shape = ve::PrimitiveRenderer::Shape::Cylinder;
        lr.size = {0.02f, 0.18f, 0.02f};
        lr.color = {0.55f, 0.45f, 0.3f, 1.0f};
        lr.castShadows = false;
        auto& rb = link.addComponent<ve::Rigidbody>(ve::Collider::sphere(0.03f), ve::BodyType::Dynamic);
        rb.mass = 0.2f;
        rb.linearDamping = 0.3f;
        rb.layer = "Debris";
        auto& rope = link.addComponent<ve::DistanceJoint>();
        if (prev) rope.connect(prev);
        else rope.connectedAnchor = hook;
        rope.minDistance = 0.0f;
        rope.maxDistance = 0.18f;
        prev = &link;
    }
    auto& lantern = scene.spawn("Lantern");
    lantern.transform().setPosition(hook - glm::vec3(0.0f, 0.5f, 0.0f));
    auto& body = lantern.addComponent<ve::PrimitiveRenderer>();
    body.size = {0.16f, 0.22f, 0.16f};
    body.color = {1.0f, 0.75f, 0.35f, 1.0f};
    body.castShadows = false;
    auto& rb = lantern.addComponent<ve::Rigidbody>(ve::Collider::box({0.08f, 0.11f, 0.08f}), ve::BodyType::Dynamic);
    rb.mass = 1.5f;
    rb.angularDamping = 0.4f;
    rb.surface = "Metal";
    auto& rope = lantern.addComponent<ve::DistanceJoint>();
    rope.connect(prev);
    rope.anchor = {0.0f, 0.11f, 0.0f};
    rope.minDistance = 0.0f;
    rope.maxDistance = 0.18f;
    auto& light = lantern.addComponent<ve::PointLight>();
    light.color = {1.0f, 0.62f, 0.3f};
    light.intensity = 6.0f;
    light.range = 7.0f;
    light.castShadows = false;
}

// Whether the run starts on the title screen (MainMenu.hpp): when the game is
// played (not tests / tools), until its first game starts; SAVANNA_MENU=1 asks
// for it in a test or a screenshot.
bool titleWanted()
{
    // (set at all: these carry values, e.g. SAVANNA_AUTOTEST=23, SAVANNA_NET=host)
    const bool tools = ve::env::get("SAVANNA_AUTOTEST") || ve::env::flag("SAVANNA_EDITOR") || ve::env::get("SAVANNA_EDITORTEST") ||
                       ve::env::get("SAVANNA_PHOTO") || ve::env::get("SAVANNA_TOUR") || ve::env::get("SAVANNA_STREAMTEST") || ve::env::get("VE_BENCH") || ve::env::get("SAVANNA_POSE") ||
                       ve::env::get("SAVANNA_NET") || ve::env::get("SAVANNA_DRIVE");
    return !MainMenu::s_played && (ve::env::flag("SAVANNA_MENU") || !tools);
}

// The level's code side, run right after the scene file is in (before its
// objects start): what the file doesn't hold.
void setUpLevel(ve::Engine& engine, const std::vector<ve::GameObject*>& level)
{
    ve::Renderer& r = engine.renderer();
    ve::Scene& scene = engine.scene();

    // --- The level: scenes/savanna.json (edit it in the editor, F2) ------------------------
    // Terrain (shape, biomes, stamps), water, weather, day/night, the camp (huts +
    // audio zones, campfire, torches, crates, reed screens), sunstones, ambience
    // and the player start, plus the vegetation: a Foliage object with one
    // FoliageType per prop (meshes from the MeshLibrary, registered first),
    // GrassLayers for grass and reeds, FoliageExclusions around the camp and huts.
    ve::Terrain* terrainPtr = ve::Terrain::find(scene);
    for (ve::GameObject* o : level) {
        if (!terrainPtr) terrainPtr = dynamic_cast<ve::Terrain*>(o);
    }
    if (!terrainPtr) { // a scene without terrain: a default one, with the savanna's ground detail
        terrainPtr = &scene.spawn<ve::Terrain>();
        terrainPtr->detailTexture = "textures/ground_detail.png";
    }
    ve::Terrain& terrain = *terrainPtr;

    // --- Collision layers: loose debris (thrown rocks) doesn't block the Use ray --------------
    ve::PhysicsWorld& physics = engine.physics();
    const int debris = physics.addLayer("Debris");

    // --- Player: spawns at the PlayerStart marker ------------------------------------------
    auto& player = scene.spawn<Player>();
    if (auto* use = player.getComponent<ve::Interactor>()) use->layers = ~(1u << debris);
    loadControls(); // the player's saved bindings (F10) over its defaults
    if (auto rocks = ve::MeshLibrary::get(r, "rock")) // throwable stones look like the scattered rocks
        player.setThrowable(rocks->variants[0][0].mesh, propMaterial(), rocks->colliders[0]);
    const PlayerStart* marker = nullptr;
    for (ve::GameObject* o : level) {
        if (!marker) marker = dynamic_cast<PlayerStart*>(o);
    }
    if (marker) {
        player.teleport(marker->feet(&terrain), marker->yaw());
    } else {
        const glm::vec2 start = layout::kCamp + glm::vec2(9.0f, 5.0f);
        player.teleport({start.x, terrain.height(start.x, start.y), start.y}, glm::radians(78.0f));
    }
    scene.spawn<EditorStart>(); // back to the marker from the editor, which may have opened another scene

    // A scene's own look (SceneLook, Props.hpp): effect settings, and whether the game's furniture appears.
    const SceneLook* look = nullptr;
    for (ve::GameObject* o : level) {
        if (!look) look = dynamic_cast<SceneLook*>(o);
    }
    static std::function<void(ve::Renderer&)> plainLook; // the passes as they were before the last level's look (the title's)
    if (plainLook) plainLook(r);
    plainLook = look ? SceneLook::remember(r) : nullptr;
    if (look) look->apply(r);
    const bool gameProps = !look || look->gameProps;

    scene.spawn<Builder>(); // B: build mode (Building.hpp)
    // Art test (off by default): a ring of distant mountains around the map (Backdrop.hpp).
    if (ve::env::get("SAVANNA_BACKDROP")) scene.spawn<MountainBackdrop>();
    auto& hud = scene.spawn<Hud>(player);
    // SAVANNA_HUD=0: no HUD (clean captures with VE_CAPTURE).
    hud.suppressed = (look && !look->hud) || !ve::env::flag("SAVANNA_HUD", true);
    if (gameProps) spawnLantern(scene, terrain, layout::kCamp + glm::vec2(2.6f, -2.4f)); // (joints)
    scene.spawn<InventoryScreen>(); // Tab / I (Inventory.hpp)
    scene.spawn<Multiplayer>();     // avatars, the host's world for joiners (Multiplayer.hpp)
    if (const auto nt = ve::env::get("SAVANNA_NETTEST")) scene.spawn<NetTest>(*nt == "host");
    scene.spawn<Regrowth>(); // berry bushes grow back (Harvest.hpp)
    scene.spawn<DriftingBarrels>(); // barrels floating down the Swamp river (RiverLife.hpp)
    if (const auto wader = ve::env::get("SAVANNA_WADER")) { // x,z: a disturber walking circles there (RiverLife.hpp)
        glm::vec2 c(0.0f);
        if (std::sscanf(std::string(*wader).c_str(), "%f,%f", &c.x, &c.y) == 2) scene.spawn<WakeTest>(c);
    }
    if (const auto trace = ve::env::get("SAVANNA_AI_TRACE")) scene.spawn<AiTrace>(std::string(*trace)); // NPC trace (ai/Trace.hpp)
    if (!Director::find(scene)) scene.spawn<Director>(); // squads far from every player run off-screen (ai/Director.hpp; a scene may place its own)
    if (gameProps) spawnPickups(scene, terrain, player); // stones and sticks lying around (Pickups.hpp)
    auto& photoMode = scene.spawn<vfx::PhotoMode>(); // F12: free camera, DOF, max-quality screenshots

    // Environment objects from the scene file (Weather, DayNightCycle, Water).
    vfx::Weather* weather = nullptr;
    vfx::DayNightCycle* dayNight = nullptr;
    for (ve::GameObject* o : level) {
        if (!weather) weather = dynamic_cast<vfx::Weather*>(o);
        if (!dayNight) dayNight = dynamic_cast<vfx::DayNightCycle*>(o);
    }

    // Test hooks (handy for screenshots / automated checks):
    //   SAVANNA_TIME=21.5  SAVANNA_WEATHER=0..4 (4 = thunderstorm)  SAVANNA_DEBUG=1  SAVANNA_CONTROLS=1  SAVANNA_POSE=x,y,z,yawDeg,pitchDeg  SAVANNA_POSE_PATH="t,x,y,z,yaw,pitch;..." (a camera move through keyed poses)
    if (dayNight) dayNight->timeOfDay = ve::env::number("SAVANNA_TIME", dayNight->timeOfDay);
    // SAVANNA_TIME_TO=18.5: a time lapse over the captured frames (TimeLapse above).
    if (dayNight && ve::env::get("SAVANNA_TIME_TO")) scene.spawn<TimeLapse>(*dayNight, ve::env::number("SAVANNA_TIME_TO", dayNight->timeOfDay));
    if (weather && ve::env::get("SAVANNA_WEATHER")) {
        weather->setWeather(static_cast<vfx::Weather::Type>(ve::env::integer("SAVANNA_WEATHER", 0) % int(vfx::Weather::Type::Count)), 0.01f);
    }
    if (ve::env::flag("SAVANNA_DEBUG")) engine.ui().debugOverlay = true;
    // SAVANNA_DRAW=colliders,terrain,characters,navmesh,agents,villagers,shapes: debug-draw channels (F1 > Debug draw).
    if (const auto d = ve::env::get("SAVANNA_DRAW")) {
        const std::string on(*d);
        auto has = [&](const char* w) { return on.find(w) != std::string::npos; };
        if (has("colliders")) ve::debug::setChannel("Physics colliders", true);
        if (has("terrain")) ve::debug::setChannel("Physics terrain", true);
        if (has("characters")) ve::debug::setChannel("Character controllers", true);
        if (has("navmesh")) ve::debug::setChannel("Navmesh", true);
        if (has("agents")) ve::debug::setChannel("Nav agents", true);
        if (has("villagers")) ve::debug::setChannel("Villagers", true);
        if (has("shapes")) scene.spawn<DebugShapes>();
    }
    r.settings().lodBias = ve::env::number("SAVANNA_LODBIAS", r.settings().lodBias); // <1 = coarser
    r.settings().temporalAA = true;
    r.settings().occlusionCulling = ve::env::flag("SAVANNA_OCCLUSION", r.settings().occlusionCulling); // occlusion culling on/off
    // SAVANNA_STATIC=0: static renderers drawn one by one like the rest (A/B; F1 > Instance culling).
    r.settings().staticBatching = ve::env::flag("SAVANNA_STATIC", r.settings().staticBatching);
    // SAVANNA_STRESS=pieces:<n>: n static building pieces in a grid by the camp (Stress.hpp).
    if (const auto st = ve::env::get("SAVANNA_STRESS")) spawnStress(scene, terrain, *st);
    if (ve::env::flag("SAVANNA_PAINTTEST")) spawnPaintTest(scene, terrain); // standard_painted.frag (Stress.hpp)
    if (ve::env::flag("SAVANNA_BOUNCETEST")) spawnBounceTest(scene, terrain); // ambient ground bounce (Stress.hpp)
    if (ve::env::flag("SAVANNA_LEAFTEST")) spawnLeafTest(scene, terrain); // material translucency (Stress.hpp)
    // SAVANNA_SCULPT=1: brush a hill and a desert patch in front of the camera.
    if (ve::env::flag("SAVANNA_SCULPT")) scene.spawn<SculptTest>(terrainPtr);
    // SAVANNA_MOVER=1: a textured box sliding sideways 5 m in front of the camera.
    // SAVANNA_VELOCITY=0 turns the motion vector pass off (TAA uses camera motion only).
    if (ve::env::flag("SAVANNA_MOVER")) scene.spawn<Mover>();
    if (!ve::env::flag("SAVANNA_VELOCITY", true)) {
        if (auto* p = r.graph().findPass<ve::VelocityPass>()) p->enabled = false;
    }
    // SAVANNA_BENDERS=ahead,side: a ring of grass benders (radius 0.4..1.6 m) on the
    // ground `ahead` m in front of the camera and `side` m to its right (screenshots).
    if (const auto b = ve::env::get("SAVANNA_BENDERS")) {
        float ahead = 8.0f, side = 0.0f;
        std::sscanf(std::string(*b).c_str(), "%f,%f", &ahead, &side);
        scene.spawn<BenderRing>(terrainPtr, ahead, side);
    }
    r.settings().shadowDirectionStep = ve::env::number("SAVANNA_SUNSTEP", r.settings().shadowDirectionStep); // degrees, 0 = continuous
    // SAVANNA_LIGHTS=<n>[,0]: n small coloured point lights scattered around the camp
    // (clustered lighting test; ",0" turns the clusters off for comparison).
    if (const auto l = ve::env::get("SAVANNA_LIGHTS")) {
        int count = 0, clustered = 1;
        std::sscanf(std::string(*l).c_str(), "%d,%d", &count, &clustered);
        r.settings().clusteredLights = clustered != 0;
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> u(0.0f, 1.0f);
        for (int i = 0; i < count; ++i) {
            const float x = (u(rng) - 0.5f) * 120.0f, z = (u(rng) - 0.5f) * 120.0f;
            auto& o = scene.spawn("TestLight");
            o.transform().setLocalPosition({x, (terrainPtr ? terrainPtr->height(x, z) : 0.0f) + 1.0f, z});
            auto& pl = o.addComponent<ve::PointLight>();
            pl.color = glm::vec3(u(rng), u(rng), u(rng)) * 0.8f + 0.2f;
            pl.intensity = 6.0f;
            pl.range = 6.0f + u(rng) * 6.0f;
        }
    }
    r.settings().temporalAA = ve::env::flag("SAVANNA_TAA", r.settings().temporalAA); // SAVANNA_TAA=0 turns it off
    // Hardware ray tracing (GPUs that have it): SAVANNA_RT=0 = everything rasterised
    // (A/B comparisons without restarting the device: VE_RAY_TRACING=0 does that),
    // SAVANNA_RT_SHADOWS=0 = cascaded sun shadows, SAVANNA_RT_LOD_BIAS=<n>, SAVANNA_SUN_SIZE=<degrees>.
    r.settings().rayTracing = ve::env::flag("SAVANNA_RT", r.settings().rayTracing);
    r.settings().rayTracedShadows = ve::env::flag("SAVANNA_RT_SHADOWS", r.settings().rayTracedShadows);
    r.settings().rayTracingLodBias = static_cast<uint32_t>(ve::env::integer("SAVANNA_RT_LOD_BIAS", int(r.settings().rayTracingLodBias)));
    if (const auto v = ve::env::get("SAVANNA_SUN_SIZE")) r.settings().sunAngularDiameter = std::stof(std::string(*v));
    if (ve::env::get("SAVANNA_STREAMTEST")) scene.spawn<StreamTest>(); // world streaming (StreamTest.hpp)
    // SAVANNA_AUTOTEST=<suite> or <step> (AutoTest::configure, read in main before the engine starts).
    if (AutoTest::active()) scene.spawn<AutoTest>(terrain);
    // SAVANNA_PHOTO=<samples>[,<resolution 0..4>[,<dof aperture>]]: take a photo-mode shot of the camp (with SAVANNA_POSE: of that view) and quit.
    if (const auto p = ve::env::get("SAVANNA_PHOTO")) {
        int samples = 32, res = 0;
        float aperture = 0.0f;
        std::sscanf(std::string(*p).c_str(), "%d,%d,%f", &samples, &res, &aperture);
        scene.spawn<PhotoShot>(photoMode, samples, res, aperture);
    }
    if (const auto tour = ve::env::get("SAVANNA_TOUR")) {
        std::filesystem::create_directories(std::string(*tour));
        scene.spawn<WorldTour>(photoMode, std::string(*tour));
    }
    scene.spawn<MainMenu>(titleWanted());
    if (const auto f = ve::env::get("SAVANNA_POSE")) {
        float x, y, z, yaw, pitch;
        if (std::sscanf(std::string(*f).c_str(), "%f,%f,%f,%f,%f", &x, &y, &z, &yaw, &pitch) == 5) player.setPose({x, y, z}, yaw, pitch);
    }
    // SAVANNA_POSE_PATH="t,x,y,z,yaw,pitch;...": fly the player through these poses (PosePath above).
    if (const auto path = ve::env::get("SAVANNA_POSE_PATH")) scene.spawn<PosePath>(player, std::string(*path));
    // SAVANNA_DRIVE=<script> [SAVANNA_RECORD=<folder>]: drive the nearest vehicle along a script (Vehicles.hpp).
    if (const auto drive = ve::env::get("SAVANNA_DRIVE"))
        scene.spawn<DriveDemo>(std::string(*drive), std::string(ve::env::get("SAVANNA_RECORD").value_or("")));
    // SAVANNA_TONEMAPPERS=7,2,8: the captured picture again with each of these tonemappers (TonemapperSheet above).
    if (const auto list = ve::env::get("SAVANNA_TONEMAPPERS")) scene.spawn<TonemapperSheet>(std::string(*list));
    // SAVANNA_HIDE_RIVERS=1: the rivers' and lakes' surfaces aren't drawn (A/B timings).
    if (ve::env::flag("SAVANNA_HIDE_RIVERS")) scene.spawn<HideRivers>();
}


// Loads the level behind the loading screen: the scene file over a few frames
// (parsed on the job pool, objects created a slice per frame), then setUpLevel.
void queueLevel(ve::Engine& engine)
{
    registerPropMeshes(); // (before the file's Foliage starts: it asks the MeshLibrary)
    // The world, or the title's own scene. SAVANNA_SCENE=<file>: another scene for the world (tests).
    const std::string sceneFile(titleWanted() ? kTitleScene : ve::env::get("SAVANNA_SCENE").value_or("scenes/savanna.json"));
    engine.addSceneLoad(kLevelStep, sceneFile, [&engine](const std::vector<ve::GameObject*>& level) { setUpLevel(engine, level); });
}

// Behind the loading screen: leave the current level, build it again as the
// scene file has it (whatever changed, e.g. collected pickups, comes back),
// then `then` on top (the game state: new or from a save).
void reloadLevel(ve::Engine& engine, const char* thenLabel, std::function<void()> then)
{
    engine.beginLoading(makeLoadingScene(), 0.3f);
    engine.addLoadStep("Leaving", [&engine] {
        engine.scene().clear();
        engine.renderer().decals().clear(); // (bullet holes belong to the old level)
    });
    queueLevel(engine);
    engine.addLoadStep(thenLabel, std::move(then));
}

} // namespace

namespace savanna {

void reloadFresh(ve::Engine& engine)
{
    reloadLevel(engine, "Starting a new game", [] {
        GameState& gs = gameState();
        gs.collected = 0;
        gs.inventory.clear();
        gs.message.clear();
    });
}

void reloadAndJoin(ve::Engine& engine, const std::string& address, uint16_t port)
{
    reloadLevel(engine, "Joining", [&engine, address, port] { engine.net().join(address, port); });
}

void loadTitle(ve::Engine& engine)
{
    MainMenu::s_played = false;
    reloadLevel(engine, "Main menu", [] {});
}

bool reloadWithSave(ve::Engine& engine, const std::string& slot)
{
    auto save = ve::save::read(slot);
    if (!save) return false;
    reloadLevel(engine, "Restoring your game", [&engine, save = std::move(*save)] {
        ve::save::apply(engine.scene(), save);
        applyGameData(save.value("game", ve::Json::object()));
    });
    return true;
}

} // namespace savanna

int main(int argc, char** argv)
{
    // `savanna --cook [vecook options]`: cook / check / package with this
    // game's types registered (prefab icons of game objects need them).
    if (argc > 1 && std::string(argv[1]) == "--cook") {
        savanna::registerPropMeshes(); // (--world: the level's foliage layers use these meshes)
        vfx::registerGeneratedData();  // the clouds' noise volume and storm map are cooked too
        argv[1] = argv[0];
        return ve::cookToolMain(argc - 1, argv + 1);
    }
    // SAVANNA_AUTOTEST=<suite>: read before the engine starts (a suite that needs no GPU runs without one).
    if (!savanna::AutoTest::configure()) return 2;
    int exitCode = EXIT_SUCCESS;
    try {
        ve::EngineConfig config;
        config.title = "Savanna - vulkan-engine test scene";
        config.width = 1600;
        config.height = 900;
        config.renderer.maxShadowedDirectionalLights = 2; // sun + moon
        config.renderer.cascadeCount = 4;
        config.renderer.maxShadowedPointLights = 4;      // campfire + torches
        config.renderer.maxShadowDistance = 180.0f;
        // SAVANNA_SHADOW_RES=1024: pixels per sun shadow cascade side (default 2048). Foliage fills the near
        // cascades many layers deep, so a software renderer spends most of a forest frame here.
        config.renderer.directionalShadowResolution = uint32_t(std::clamp(
            ve::env::integer("SAVANNA_SHADOW_RES", int(config.renderer.directionalShadowResolution)), 256, 8192));
        // SAVANNA_SHADOW_CASCADES=2 SAVANNA_SHADOW_DISTANCE=60: fewer sun cascades over less ground (default 4 over
        // 180 m). Every cascade draws its foliage again, whatever its resolution: for quick software-rendered checks.
        config.renderer.cascadeCount = uint32_t(std::clamp(
            ve::env::integer("SAVANNA_SHADOW_CASCADES", int(config.renderer.cascadeCount)), 1, int(ve::kMaxCascades)));
        config.renderer.maxShadowDistance = float(std::clamp(
            ve::env::integer("SAVANNA_SHADOW_DISTANCE", int(config.renderer.maxShadowDistance)), 10, 1000));
        // ~150k foliage instances in the 4 km world, and the editor briefly
        // holds the old and the new set while it reopens a scene.
        config.renderer.maxInstances = 1u << 19;
        // Generated foliage models: variants x LOD levels x materials (bark + leaves) -> more instance groups.
        config.renderer.maxVisibleInstancesPerView = 1u << 22;
        config.validation = ve::env::flag("VE_VALIDATION", config.validation);

        ve::Engine engine(config);
#ifdef VE_WORLD_BUILDER
        ve::worldbuilder::install(engine); // (the editor's View > World Builder)
#endif
        // A loading screen (its own small scene, LoadingScreen.hpp) until the
        // world is ready; building it runs as load steps between its frames.
        // SAVANNA_EDITOR=1: start in the editor (same as pressing F2). Asked for
        // before loading, so the editor shows the progress instead of the
        // game's loading screen (the switch happens once the level is built).
        if (ve::env::flag("SAVANNA_EDITOR") && engine.editor()) engine.editor()->setMode(ve::Editor::Mode::Edit);
        // SAVANNA_EDITOR_WINDOW=<title>: with one of the windows added to it open ("World Builder").
        if (const auto title = ve::env::get("SAVANNA_EDITOR_WINDOW"); title && engine.editor()) engine.editor()->showWindow(std::string(*title), true);
        // SAVANNA_NET=host / join:<address>: a multiplayer session (Multiplayer.hpp).
        // Started before loading: a joining client's world waits for the load.
        savanna::Multiplayer::startFromEnvironment(engine);
        engine.beginLoading(savanna::makeLoadingScene(), 0.5f);
        engine.addLoadStep("Preparing the sky", [&] { buildEffects(engine); });
        queueLevel(engine);
        engine.addLoadStep("Waking up the camp", [&] {
            if (ve::env::get("SAVANNA_EDITORTEST")) engine.scene().spawn<savanna::EditorTest>();
        });
        engine.run();
        // The autotest's summary; its exit code is 1 if a check failed or the run stopped short.
        if (savanna::AutoTest::active()) exitCode = savanna::AutoTest::finish();
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
    return exitCode;
}
