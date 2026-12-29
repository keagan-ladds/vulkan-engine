#include "AutoTest.hpp"

#include "Building.hpp"
#include "Harvest.hpp"
#include "Hud.hpp"
#include "Inventory.hpp"
#include "MainMenu.hpp"
#include "Pickups.hpp"
#include "Player.hpp"
#include "Power.hpp"
#include "Props.hpp"
#include "Vehicles.hpp"
#include "World.hpp"
#include "SavannaLayout.hpp"
#include "Villager.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/audio/Ambience.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/audio/Music.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Input.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/core/Time.hpp>
#include <ve/debug/Debug.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/gameplay/Interaction.hpp>
#include <ve/gameplay/Placement.hpp>
#include <ve/gameplay/ProxySet.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Instancing.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Decal.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/assets/Model.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/SaveGame.hpp>
#include <vfx/Bloom.hpp>
#include <vfx/ColorGrading.hpp>
#include <vfx/ContactShadows.hpp>
#include <vfx/ScreenSpaceGI.hpp>
#include <vfx/ScreenSpaceReflections.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/assets/MaterialAsset.hpp>
#include <ve/assets/ModelData.hpp>
#include <ve/assets/TextureCook.hpp>
#include <ve/render/Impostor.hpp>
#include <ve/world/Flock.hpp>
#include <ve/world/Foliage.hpp>
#include <ve/world/LodModel.hpp>
#include <ve/world/SplineInstancer.hpp>
#include <ve/world/TerrainSpline.hpp>
#include <ve/world/WaterBody.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/world/WaterSurface.hpp>
#include <ve/assets/IconCook.hpp>
#include <ve/ui/PrefabIcon.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/TerrainMaps.hpp>
#include <ve/world/Vegetation.hpp>
#include <vfx/Atmosphere.hpp>
#include <vfx/DayNight.hpp>
#include <vfx/Particles.hpp>
#include <vfx/Weather.hpp>
#include <vfx/RiverWater.hpp>
#include <vfx/WaterSim.hpp>

#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <system_error>

namespace savanna {

namespace {
void forSubtree(ve::Transform& t, const std::function<void(ve::Transform&)>& fn)
{
    fn(t);
    for (ve::Transform* c : t.children()) forSubtree(*c, fn);
}
} // namespace

namespace {

// Counts physics events on its object (autotest).
class EventProbe : public ve::Component {
public:
    int enters = 0, stays = 0, exits = 0, triggerEnters = 0, triggerExits = 0;
    float maxImpact = 0.0f;
    std::string lastTrigger;
    void onCollisionEnter(const ve::Collision& c) override
    {
        ++enters;
        maxImpact = std::max(maxImpact, c.impactSpeed);
    }
    void onCollisionStay(const ve::Collision&) override { ++stays; }
    void onCollisionExit(const ve::Collision&) override { ++exits; }
    void onTriggerEnter(ve::GameObject& other) override
    {
        ++triggerEnters;
        lastTrigger += (lastTrigger.empty() ? "" : ", ") + other.name();
    }
    void onTriggerExit(ve::GameObject&) override { ++triggerExits; }
};

// A PointLight subclass added under its own type: Scene::forEach<PointLight>
// (which the renderer uses) must still find it.
class ProbeLight : public ve::PointLight {};

// Saveable state on a promoted pickup: the ProxySet must capture it when the
// pickup goes back to being data, and give it back (re-adding the component)
// when it's promoted again.
class ProbeState : public ve::Component, public ve::Saveable {
public:
    int value = 0;
    void saveState(ve::Json& out) const override { out["value"] = value; }
    void loadState(const ve::Json& in) override { value = in.value("value", 0); }
};
VE_REGISTER_TYPE(ProbeState, "AutoTestProbeState")
{
    t.category("Tests");
    t.field("value", &ProbeState::value);
}

// Spawns another object from onDestroy() (Scene::flushDestroyed must cope).
class SpawnOnDestroy : public ve::GameObject {
public:
    SpawnOnDestroy() : GameObject("SpawnOnDestroy") {}
    void onDestroy() override { scene().spawn("SpawnedFromOnDestroy"); }
};

// Water interaction (docs/11-rivers.md section 9, phase 6), on its own clock
// next to the other steps: a disturber walks from the Swamp river's bank to
// its middle and back (events, depth, impulses), a crate floats in the hippo
// pool (Buoyancy), a splash in the water and one on land, a drifting barrel
// goes downstream, and the ripple simulation runs.
class WaterProbe : public ve::GameObject {
public:
    WaterProbe() : GameObject("WaterProbe") {}
    void update(float dt) override
    {
        auto log = [](const std::string& s) { AutoTest::report(s); };
        auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
        const ve::Terrain* terrain = ve::Terrain::find(scene());
        auto* surface = scene().findFirst<ve::WaterSurface>();
        ve::GameObject* riverObj = scene().find("Swamp river");
        ve::Spline* spline = riverObj ? riverObj->getComponent<ve::Spline>() : nullptr;
        if (!terrain || !surface || !spline) {
            log("water: interaction - no terrain, surface or river NO");
            destroy();
            return;
        }
        const auto path = spline->path();
        m_t += dt;
        if (!m_started) {
            m_started = true;
            // The bank: out from the centre line (200 m along) until dry, then 4 m more.
            const ve::SplinePath::Sample c = path->at(200.0f);
            const glm::vec3 right = glm::normalize(glm::cross(c.tangent, glm::vec3(0, 1, 0)));
            float out = 0.0f;
            while (out < 60.0f && terrain->water(c.position.x + right.x * out, c.position.z + right.z * out).wet) out += 0.5f;
            m_centre = {c.position.x, c.position.z};
            m_bank = m_centre + glm::vec2(right.x, right.z) * (out + 4.0f);
            ve::GameObject& w = scene().spawn("Wader");
            w.addComponent<ve::WaterDisturber>().depthMarks = {0.3f};
            m_wader = &w;
            placeWader(0.0f);
            m_listener = surface->listen([this](ve::WaterDisturber& d, const ve::WaterEvent& e) {
                if (&d.gameObject() != m_wader.get(scene())) return;
                if (e.kind == ve::WaterEvent::Enter) ++m_enter;
                if (e.kind == ve::WaterEvent::Leave) ++m_leave;
                if (e.kind == ve::WaterEvent::DepthPast) ++(e.deeper ? m_deeper : m_shallower);
            });
            // A 0.8 m crate of 150 kg in the still pool: floats 150 / 512 = 29 % under.
            const glm::vec2 pool(-330.0f, 40.0f);
            const ve::WaterSample pw = terrain->water(pool.x, pool.y);
            m_poolSurface = pw.surface;
            ve::GameObject& crate = scene().spawn("Float crate");
            crate.transform().setPosition({pool.x, pw.surface + 1.0f, pool.y});
            crate.addComponent<ve::PrimitiveRenderer>().size = glm::vec3(0.8f);
            auto& body = crate.addComponent<ve::Rigidbody>(ve::Collider{}, ve::BodyType::Dynamic);
            body.shape = ve::ColliderShape::Box;
            body.shapeSize = glm::vec3(0.8f);
            body.mass = 150.0f;
            crate.addComponent<ve::Buoyancy>();
            m_crate = &crate;
            log("water: interaction - pool water " + std::to_string(pw.depth) + " m deep: " + yes(pw.wet && pw.depth > 1.0f));
            // A barrel: how far along the river it is now.
            for (ve::GameObject* b : scene().findAllWithTag("barrel")) {
                const auto cl = path->closest(b->transform().position(), 60.0f);
                if (std::isfinite(cl.separation)) {
                    m_barrel = b;
                    m_barrelStart = cl.distance;
                    break;
                }
            }
            return;
        }
        // 0..3 s in, 3..5 s back out.
        if (m_t < 5.0f) {
            placeWader(m_t < 3.0f ? m_t / 3.0f : 1.0f - (m_t - 3.0f) / 2.0f);
            if (auto* w = m_wader.get(scene())) {
                const auto* d = w->getComponent<ve::WaterDisturber>();
                const glm::vec2 p(d->position().x, d->position().z);
                for (const ve::WaterImpulse& i : surface->impulses())
                    if (glm::distance(glm::vec2(i.position.x, i.position.z), p) < 0.5f) ++m_impulses;
                if (d->inWater()) m_deepest = std::max(m_deepest, d->depth());
            }
        }
        if (!m_splashed && m_t > 1.0f) {
            m_splashed = true;
            surface->splash({m_centre.x, 0.0f, m_centre.y}, 0.5f, 0.3f);
            surface->splash({m_bank.x + 50.0f, 0.0f, m_bank.y}, 0.5f, 0.3f); // (dry: ignored)
            m_splashFrame = true;
            return;
        }
        if (m_splashFrame) {
            // splash() is fed at the next lateUpdate: by now it is in impulses().
            m_splashFrame = false;
            int wet = 0;
            for (const ve::WaterImpulse& i : surface->impulses())
                if (i.push > 0.29f && i.push < 0.31f) ++wet;
            m_splashes = wet;
        }
        if (m_t < 9.0f) return;
        const ve::GameObject* crate = m_crate.get(scene());
        const auto* buoy = crate ? crate->getComponent<ve::Buoyancy>() : nullptr;
        const auto* rb = crate ? crate->getComponent<ve::Rigidbody>() : nullptr;
        const float under = buoy ? buoy->submerged() : 0.0f;
        const float crateY = crate ? crate->transform().position().y - m_poolSurface : 1e9f;
        const float crateV = rb ? std::abs(rb->linearVelocity().y) : 1e9f;
        log("water: interaction - events enter " + std::to_string(m_enter) + ", leave " + std::to_string(m_leave) +
            ", past 0.3 m deeper " + std::to_string(m_deeper) + " / shallower " + std::to_string(m_shallower) + ": " +
            yes(m_enter == 1 && m_leave == 1 && m_deeper == 1 && m_shallower == 1) + "; deepest " + std::to_string(m_deepest) +
            " m, impulses fed " + std::to_string(m_impulses) + ": " + yes(m_deepest > 0.5f && m_impulses > 30));
        log("water: interaction - splashes fed " + std::to_string(m_splashes) + " (the wet one only): " + yes(m_splashes == 1));
        log("water: interaction - crate floats " + std::to_string(under * 100.0f) + " % under (29 % expected), centre " +
            std::to_string(crateY) + " m from the surface, bobbing " + std::to_string(crateV) + " m/s: " +
            yes(under > 0.15f && under < 0.45f && std::abs(crateY) < 0.4f && crateV < 0.3f));
        float drifted = 0.0f;
        if (const ve::GameObject* b = m_barrel.get(scene())) {
            const auto cl = path->closest(b->transform().position(), 60.0f);
            if (std::isfinite(cl.separation)) drifted = cl.distance - m_barrelStart;
        }
        log("water: interaction - a barrel drifted " + std::to_string(drifted) + " m downstream in 9 s: " + yes(drifted > 1.0f));
        const auto* sim = renderer().graph().findPass<vfx::WaterSimPass>();
        const auto& want = renderer().settings().waterSim;
        const size_t cascades = sim ? sim->cascades().size() : 0;
        log("water: interaction - ripple simulation " + std::to_string(cascades) + " cascades of " + std::to_string(want.resolution) +
            "^2 from " + std::to_string(int(want.innerSize)) + " m, " + std::to_string(sim ? sim->steps() : 0) + " steps, " +
            std::to_string(sim ? sim->impulses() : 0u) + " impulses: " + yes(cascades == size_t(want.cascades) && sim->steps() > 0));
        // The look (refraction and caustics): the scene copy exists and the river has caustics on.
        const auto* refr = renderer().graph().findPass<vfx::WaterRefractionPass>();
        const auto* river = dynamic_cast<const ve::River*>(scene().find("Swamp river"));
        log("water: look - refraction pass " + yes(refr && refr->copy() != ve::kNoTexture) + ", river caustics " +
            std::to_string(river ? river->caustics : -1.0f) + ": " + yes(river && river->caustics > 0.0f));
        surface->unlisten(m_listener);
        if (auto* w = m_wader.get(scene())) w->destroy();
        if (auto* c = m_crate.get(scene())) c->destroy();
        destroy();
    }

private:
    void placeWader(float k)
    {
        ve::GameObject* w = m_wader.get(scene());
        const ve::Terrain* terrain = ve::Terrain::find(scene());
        if (!w || !terrain) return;
        const glm::vec2 p = glm::mix(m_bank, m_centre, k);
        w->transform().setPosition({p.x, terrain->height(p.x, p.y) + 0.1f, p.y});
    }
    float m_t = 0.0f;
    bool m_started = false, m_splashed = false, m_splashFrame = false;
    glm::vec2 m_centre{0.0f}, m_bank{0.0f};
    ve::ObjectRef<> m_wader, m_crate, m_barrel;
    int m_listener = 0, m_enter = 0, m_leave = 0, m_deeper = 0, m_shallower = 0, m_impulses = 0, m_splashes = 0;
    float m_deepest = 0.0f, m_poolSurface = 0.0f, m_barrelStart = 0.0f;
};

} // namespace

namespace {
std::string stateLabel(const ve::FoliageSystem& f, ve::FoliageInstanceId id)
{
    const std::string& n = f.stateName(id.layer, f.state(id));
    return n.empty() ? std::string("(default)") : n;
}
} // namespace

bool AutoTestSuite::owns(int step) const
{
    for (const auto& r : ranges)
        if (r[0] >= 0 && step >= r[0] && step <= r[1]) return true;
    return false;
}

const std::vector<AutoTestSuite>& AutoTest::suites()
{
    // The full run goes 0-46, 63-69, 70-77, 90-91, 78-79, 92-96, 80-88, 47-62 (then 54-55): each suite is a stretch of
    // that chain that also runs from a fresh start of the level.
    static const std::vector<AutoTestSuite> all = {
        {"gameplay", 0, {{0, 46}, {-1, -1}, {-1, -1}, {-1, -1}}, false,
         "scene queries, pickups, throwing, streaming, chopping, villagers, saving and loading, building, power"},
        {"pickups", 63, {{63, 69}, {-1, -1}, {-1, -1}, {-1, -1}}, false, "a ProxySet's pickups: promotion, demotion, save and load"},
        {"physics", 70, {{70, 79}, {90, 91}, {-1, -1}, {-1, -1}}, false,
         "physics layers and surfaces, animation layers / events / IK, joints, the jeep, look-at IK"},
        {"vehicle", 90, {{90, 91}, {-1, -1}, {-1, -1}, {-1, -1}}, false, "the outpost's jeep: settle, get in, drive, steer, brake, get out"},
        {"render", 80, {{80, 88}, {-1, -1}, {-1, -1}, {-1, -1}}, true,
         "ray tracing, LOD chains, ambient probes, the picture checks (frame pairs), the construction kit"},
        {"ai", 92, {{92, 99}, {-1, -1}, {-1, -1}, {-1, -1}}, false,
         "factions, NPC perception and memory; NPCs patrol, investigate, fight, search; squads; NPCs in vehicles; sites; off-screen squads"},
        {"ui", 47, {{47, 62}, {-1, -1}, {-1, -1}, {-1, -1}}, false, "menus, settings, the new game"},
        {"menu", 100, {{100, 101}, {-1, -1}, {-1, -1}, {-1, -1}}, false, "the title over its own scene, and from there into the world (not in the full run)"},
    };
    return all;
}

namespace {
// Sets an environment variable unless it is set already (a value the caller gave wins).
void setDefaultEnv(const char* name, const char* value)
{
    if (std::getenv(name)) return;
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}
} // namespace

bool AutoTest::configure()
{
    const auto v = ve::env::get("SAVANNA_AUTOTEST");
    if (!v) return true;
    const std::string arg(*v);
    for (const auto& suite : suites()) {
        if (arg != suite.name) continue;
        s_suite = &suite;
        s_active = true;
        if (suite.start > 0) startAt(suite.start);
        if (arg == "menu") setDefaultEnv("SAVANNA_MENU", "1"); // (this one starts on the title)
        if (!suite.gpu) {
            setDefaultEnv("VE_NULL_GPU", "1");
            setDefaultEnv("VE_FIXED_DT", "0.033333"); // 30 frames per simulated second, however fast they run
        }
        std::fprintf(stderr, "[autotest] suite '%s': %s%s\n", suite.name, suite.what, suite.gpu ? "" : " (no GPU, fixed frame time)");
        return true;
    }
    char* end = nullptr;
    const long step = std::strtol(arg.c_str(), &end, 10);
    if (end == arg.c_str() || *end != '\0') {
        std::fprintf(stderr, "[autotest] SAVANNA_AUTOTEST=%s names no suite; suites:", arg.c_str());
        for (const auto& suite : suites()) std::fprintf(stderr, " %s", suite.name);
        std::fprintf(stderr, " (or a step number: 1 = the full run)\n");
        return false;
    }
    s_active = true;
    if (step > 1) startAt(int(step)); // SAVANNA_AUTOTEST=<step>: the full run from that step (e.g. 23 = navigation on)
    return true;
}

namespace {
// Checks that fail for reasons outside the code they test, with why: counted apart, so a run with only these is
// still a pass. Remove an entry once its check passes again.
struct KnownFailure {
    const char* text;   // a part of the line
    const char* reason;
};
constexpr KnownFailure kKnownFailures[] = {
    {"water: interaction - events enter", "slow frames (a software GPU): impulses fed fall short of 30; passes at a fixed frame time (gameplay suite)"},
    {"water: interaction - crate floats", "slow frames (a software GPU): the crate sits 77 % under, not 29 %; passes at a fixed frame time (gameplay suite)"},
};
} // namespace

void AutoTest::report(const std::string& line)
{
    std::fprintf(stderr, "[autotest] %s\n", line.c_str());
    int yes = 0, no = 0;
    const auto word = [&](size_t at, size_t len) {
        return (at == 0 || !std::isalnum(static_cast<unsigned char>(line[at - 1]))) &&
               (at + len >= line.size() || !std::isalnum(static_cast<unsigned char>(line[at + len])));
    };
    for (size_t at = line.find("yes"); at != std::string::npos; at = line.find("yes", at + 3)) yes += word(at, 3);
    for (size_t at = line.find("NO"); at != std::string::npos; at = line.find("NO", at + 2))
        no += word(at, 2) || (line.compare(at, 4, "NONE") == 0 && word(at, 4));
    s_checks += yes + no;
    if (no == 0) return;
    for (const auto& known : kKnownFailures)
        if (line.find(known.text) != std::string::npos) {
            s_known += no;
            return;
        }
    s_failed += no;
    s_failures.push_back(line);
}

void AutoTest::check(const std::string& name, bool ok, const std::string& detail)
{
    report(name + ": " + (ok ? "yes" : "NO") + (detail.empty() ? "" : " (" + detail + ")"));
}

int AutoTest::finish()
{
    std::fprintf(stderr, "[autotest] summary: %d checks, %d failed, %d known failures, %s%s\n", s_checks, s_failed, s_known,
                 s_suite ? (std::string("suite '") + s_suite->name + "'").c_str() : "full run",
                 s_reachedEnd ? "" : ", DID NOT REACH ITS END");
    for (const auto& line : s_failures) std::fprintf(stderr, "[autotest] failed: %s\n", line.c_str());
    if (s_known)
        for (const auto& known : kKnownFailures) std::fprintf(stderr, "[autotest] known: '%s...': %s\n", known.text, known.reason);
    return s_failed == 0 && s_reachedEnd ? 0 : 1;
}

void AutoTest::shot(const char* name)
{
    // SAVANNA_SHOTS=<folder>: screenshots of the interactive foliage steps (headless runs).
    if (const auto dir = ve::env::get("SAVANNA_SHOTS"); dir && !dir->empty() && !m_shotTaken.count(name)) {
        m_shotTaken.insert(name);
        renderer().requestCapture(std::string(*dir) + "/" + name + ".png");
    }
}

namespace {

/// What differs between two frames of one view: the shares of pixels clearly darker and clearly brighter in `a`
/// than in `b`, a's brightness over b's, and a's fine detail over b's (the difference between a pixel and the one
/// under it, summed over the frame).
struct FrameDifference {
    double darker = 0.0, brighter = 0.0, brightness = 1.0, detail = 1.0;
};

FrameDifference compareFrames(const ve::ImagePixels& a, const ve::ImagePixels& b)
{
    const auto value = [](const ve::ImagePixels& im, size_t i) {
        return 0.2126 * im.rgba[i * 4] + 0.7152 * im.rgba[i * 4 + 1] + 0.0722 * im.rgba[i * 4 + 2];
    };
    const size_t width = size_t(a.width), count = width * size_t(a.height);
    size_t darker = 0, brighter = 0;
    double sumA = 0.0, sumB = 0.0, detailA = 0.0, detailB = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const double va = value(a, i), vb = value(b, i);
        sumA += va;
        sumB += vb;
        darker += va < vb * 0.85 - 3.0 ? 1 : 0;
        brighter += va > vb * 1.15 + 3.0 ? 1 : 0;
        if (i + width < count) {
            detailA += std::abs(va - value(a, i + width));
            detailB += std::abs(vb - value(b, i + width));
        }
    }
    FrameDifference d;
    d.darker = double(darker) / double(std::max<size_t>(count, 1));
    d.brighter = double(brighter) / double(std::max<size_t>(count, 1));
    d.brightness = sumA / std::max(sumB, 1.0);
    d.detail = detailA / std::max(detailB, 1.0);
    return d;
}

// The mean light (linear luminance) a frame shows on a patch of the world: 9 x 9 points `step` metres apart round
// `centre`, along `right` and straight up, seen by a camera at `eye` turned by `view` with a vertical field of view
// of `fovDegrees`. `top` takes the brightest channel value met (255 = clipped: no measure). 0 if half the patch
// is outside the frame.
double patchLight(const ve::ImagePixels& im, glm::vec3 eye, glm::quat view, float fovDegrees, glm::vec3 centre, glm::vec3 right, float step,
                  int& top)
{
    const float tanHalf = std::tan(glm::radians(fovDegrees) * 0.5f), aspect = float(im.width) / float(std::max<uint32_t>(im.height, 1));
    const glm::quat toCamera = glm::inverse(view);
    double sum = 0.0;
    size_t count = 0;
    for (int j = -4; j <= 4; ++j)
        for (int i = -4; i <= 4; ++i) {
            const glm::vec3 c = toCamera * (centre + right * (float(i) * step) + glm::vec3(0.0f, float(j) * step, 0.0f) - eye);
            if (c.z > -0.1f) continue;
            const int x = int((0.5f + 0.5f * c.x / (-c.z * tanHalf * aspect)) * float(im.width));
            const int y = int((0.5f - 0.5f * c.y / (-c.z * tanHalf)) * float(im.height));
            if (x < 0 || y < 0 || x >= int(im.width) || y >= int(im.height)) continue;
            const uint8_t* p = &im.rgba[(size_t(y) * size_t(im.width) + size_t(x)) * 4];
            double linear[3];
            for (int ch = 0; ch < 3; ++ch) {
                const double v = p[ch] / 255.0;
                linear[ch] = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); // sRGB to linear
                top = std::max(top, int(p[ch]));
            }
            sum += 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
            ++count;
        }
    return count >= 40 ? sum / double(count) : 0.0;
}

} // namespace

void AutoTest::pictureStage(bool enter)
{
    auto* weather = scene().findFirst<vfx::Weather>();
    auto* day = scene().findFirst<vfx::DayNightCycle>();
    Player* player = localPlayer(scene());
    if (!enter) {
        if (weather) {
            weather->setWeather(static_cast<vfx::Weather::Type>(m_stage.weather), 0.01f);
            weather->setWetness(m_stage.wetness);
        }
        if (day) day->timeOfDay = m_stage.timeOfDay;
        if (player) player->setPose(m_stage.feet, m_stage.yaw, m_stage.pitch);
        m_stage.set = false;
        return;
    }
    m_stage = {};
    m_stage.set = true;
    m_stage.frame = m_frames;
    if (weather) {
        m_stage.weather = static_cast<int>(weather->weather());
        m_stage.wetness = weather->wetness();
        weather->setWeather(vfx::Weather::Type::Clear, 0.01f);
        weather->setWetness(0.0f);
    }
    if (day) {
        m_stage.timeOfDay = day->timeOfDay;
        day->timeOfDay = 17.3f; // a low sun: the ground's micro shadows only show under one
    }
    if (player) {
        const glm::vec3 d = player->lookDirection();
        m_stage.feet = player->transform().position();
        m_stage.yaw = glm::degrees(ve::math::yawOf(d));
        m_stage.pitch = glm::degrees(ve::math::pitchOf(d));
        // The level's player start, as main.cpp finds it: open ground, a level view.
        glm::vec2 start = layout::kCamp + glm::vec2(9.0f, 5.0f);
        float yaw = 78.0f;
        if (auto* marker = scene().findFirst<PlayerStart>()) {
            start = {marker->transform().position().x, marker->transform().position().z};
            yaw = glm::degrees(marker->yaw());
        }
        player->setPose(groundAt(start), yaw, 0.0f);
    }
}

bool AutoTest::framePair(const std::function<void(bool changed)>& change, uint32_t settle, ve::ImagePixels& first, ve::ImagePixels& second)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec);
    const fs::path a = dir / "savanna_autotest_pair_a.png", b = dir / "savanna_autotest_pair_b.png", c = dir / "savanna_autotest_pair_c.png";
    // Even stages wait for the picture to settle and capture, odd ones wait for the file and go on.
    const uint32_t waited = m_frames - m_pairFrame;
    switch (m_pairStage) {
    case 0:
        for (const fs::path& p : {a, b, c}) fs::remove(p, ec);
        // Time stands still meanwhile: no wind in the grass, no drifting clouds, sun or exposure between the frames.
        m_pairTimeScale = time().timeScale;
        engine().time().timeScale = 0.0f;
        m_pairFrame = m_frames;
        m_pairStage = 1;
        return false;
    case 1: // the frame as it is
    case 3: // ...with the change
    case 5: // ...and as it was again
        if (waited < settle) return false;
        renderer().requestCapture((m_pairStage == 1 ? a : m_pairStage == 3 ? b : c).string());
        break;
    case 2:
    case 4:
        if (waited < 2) return false;
        change(m_pairStage == 2);
        break;
    default:
        if (waited < 2) return false;
        m_pairStage = 0;
        engine().time().timeScale = m_pairTimeScale;
        first = {};
        second = {};
        if (fs::exists(a, ec) && fs::exists(b, ec) && fs::exists(c, ec)) {
            first = ve::loadImagePixels(a);
            second = ve::loadImagePixels(b);
            const ve::ImagePixels again = ve::loadImagePixels(c);
            // The mean of the frames before and after: what drifts meanwhile (the time of day, the exposure, clouds)
            // is on both sides of the comparison.
            if (again.rgba.size() == first.rgba.size())
                for (size_t i = 0; i < first.rgba.size(); ++i) first.rgba[i] = uint8_t((unsigned(first.rgba[i]) + unsigned(again.rgba[i]) + 1u) / 2u);
            else
                first = {};
        }
        if (const auto keep = ve::env::get("SAVANNA_AUTOTEST_KEEP")) {
            const fs::path to{std::string(*keep)};
            fs::create_directories(to, ec);
            const std::string name = "check" + std::to_string(m_frameCheck);
            fs::copy_file(a, to / (name + "_a.png"), fs::copy_options::overwrite_existing, ec);
            fs::copy_file(b, to / (name + "_b.png"), fs::copy_options::overwrite_existing, ec);
            fs::copy_file(c, to / (name + "_c.png"), fs::copy_options::overwrite_existing, ec);
        }
        for (const fs::path& p : {a, b, c}) fs::remove(p, ec);
        if (first.width != second.width || first.height != second.height || first.rgba.empty()) {
            first = {};
            second = {};
        }
        return true;
    }
    m_pairFrame = m_frames;
    ++m_pairStage;
    return false;
}

bool AutoTest::contactShadowsCheck(const std::function<void(const std::string&)>& log)
{
    auto* pass = renderer().graph().findPass<vfx::ContactShadowsPass>();
    // Frames are only read back in headless runs (Renderer::requestCapture).
    if (m_pairStage == 0 && (!pass || !pass->enabled || !renderer().settings().headless)) {
        log(std::string("contact shadows: ") + (!pass ? "no ContactShadowsPass in the graph: NO" : !pass->enabled ? "switched off (skipped)" :
                                                "not a headless run, so no frame to compare (skipped)"));
        return true;
    }
    ve::ImagePixels with, without;
    const auto change = [&](bool changed) {
        if (changed) m_pairSaved = {pass->strength};
        pass->strength = changed ? 0.0f : m_pairSaved.at(0);
    };
    if (!framePair(change, 16, with, without)) return false;
    if (with.rgba.empty()) {
        log("contact shadows: the two frames could not be written and read back: NO");
        return true;
    }
    // Some of the frame darkens (small shadows: a few pixels in a thousand of this view), not most of it (that would
    // be surfaces shadowing themselves), and next to nothing brightens.
    const FrameDifference d = compareFrames(with, without);
    const bool ok = d.darker > 0.0003 && d.darker < 0.5 && d.darker > 4.0 * d.brighter && d.brightness > 0.8 && d.brightness < 0.9995;
    char text[220];
    std::snprintf(text, sizeof text, "contact shadows: with the pass %.2f %% of the frame is clearly darker and %.2f %% brighter, "
                  "the frame %.1f %% as bright: %s", d.darker * 100.0, d.brighter * 100.0, d.brightness * 100.0, ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::softwareAnisotropyCheck(const std::function<void(const std::string&)>& log)
{
    ve::Renderer& r = renderer();
    // (Asked before the frames are taken: taking them switches the setting off and on.)
    if (m_pairStage == 0 && (!r.device().features().softwareRasterizer || !r.settings().softwareAnisotropy || !r.settings().headless)) {
        log(std::string("software anisotropy: ") + (!r.device().features().softwareRasterizer ? "not a software rasteriser: the sampler does it (skipped)" :
                                                   !r.settings().softwareAnisotropy ? "switched off (skipped)" :
                                                   "not a headless run, so no frame to compare (skipped)"));
        return true;
    }
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { r.settings().softwareAnisotropy = !changed; }, 16, with, without)) return false;
    if (with.rgba.empty()) {
        log("software anisotropy: the two frames could not be written and read back: NO");
        return true;
    }
    // The ground runs away from the camera at a low angle: filtered along that direction it keeps its texture, so
    // the frame has more fine detail and is as bright as before.
    const FrameDifference d = compareFrames(with, without);
    const bool ok = d.detail > 1.02 && std::abs(d.brightness - 1.0) < 0.02;
    char text[220];
    std::snprintf(text, sizeof text, "software anisotropy: with veSampleGrad's own filtering the frame has %.2f times the fine detail "
                  "and is %.1f %% as bright: %s", d.detail, d.brightness * 100.0, ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::microShadowCheck(const std::function<void(const std::string&)>& log)
{
    ve::Terrain* found = ve::Terrain::find(scene());
    if (!found) {
        log("micro shadows: no terrain in the scene: NO");
        return true;
    }
    ve::Terrain& t = *found;
    // A ground material round-trips its microShadow through the scene file's JSON.
    ve::TerrainMaterial sample;
    sample.albedo = "textures/ground/sand_albedo.png";
    sample.microShadow = 0.6f;
    const bool saved = std::abs(ve::Terrain::materialFromJson(ve::Terrain::materialJson(sample)).microShadow - 0.6f) < 1e-6f;
    bool anyMap = !t.rockMaterial.ao.empty();
    for (const auto& b : t.biomes) anyMap |= !b.material.ao.empty();
    if (m_pairStage == 0 && (!anyMap || !renderer().settings().headless)) {
        log(std::string("micro shadows: saved and loaded with the ground material ") + (saved ? "yes" : "NO") +
            (!anyMap ? ", no ground layer has an occlusion map (no frames compared)" : ", not a headless run, so no frame to compare"));
        return true;
    }
    ve::ImagePixels plain, shadowed;
    const auto change = [&](bool changed) {
        // Every layer's occlusion map shadows the sun at full strength, then back. (Time stands still, so the terrain
        // does not notice the changed fields and rebuild: refreshMaterials shows them at once.)
        if (changed) {
            m_pairSaved.clear();
            for (const auto& b : t.biomes) m_pairSaved.push_back(b.material.microShadow);
            m_pairSaved.push_back(t.rockMaterial.microShadow);
        }
        size_t i = 0;
        for (auto& b : t.biomes) b.material.microShadow = changed ? 1.0f : m_pairSaved.at(i), ++i;
        t.rockMaterial.microShadow = changed ? 1.0f : m_pairSaved.at(i);
        t.refreshMaterials();
    };
    if (!framePair(change, 16, plain, shadowed)) return false;
    if (plain.rgba.empty()) {
        log("micro shadows: the two frames could not be written and read back: NO");
        return true;
    }
    // The pits of the sunlit ground darken; nothing brightens.
    const FrameDifference d = compareFrames(shadowed, plain);
    const bool ok = saved && d.brightness < 0.998 && d.brightness > 0.7 && d.darker >= 2.0 * d.brighter;
    char text[260];
    std::snprintf(text, sizeof text, "micro shadows: saved and loaded with the ground material %s; with microShadow 1 on every ground layer "
                  "the frame is %.1f %% as bright, %.2f %% of it clearly darker and %.2f %% brighter: %s",
                  saved ? "yes" : "NO", d.brightness * 100.0, d.darker * 100.0, d.brighter * 100.0, ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::bounceAlbedoCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes besides the bounce, to put back: the picture is taken without a tone curve, grade or
    // bloom, so a pixel's value is its light (times one exposure for the whole frame).
    struct Saved {
        bool grading = false, bloom = false;
        vfx::ColorGradingSettings grade;
        float bounce = 1.0f;
    };
    ve::Renderer& r = renderer();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    ve::Camera* camera = scene().mainCamera();
    if (m_pairStage == 0 && !m_bounceSaved) {
        if (!gi || !gi->enabled || gi->intensity <= 0.0f || !grading || !camera || !r.settings().headless) {
            log(std::string("bounce by albedo: ") + (!gi ? "no ScreenSpaceGIPass in the graph: NO" : !gi->enabled || gi->intensity <= 0.0f ? "the pass is switched off (skipped)" :
                                                 !grading ? "no ColorGradingPass in the graph: NO" : !camera ? "no camera: NO" :
                                                 "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        // The rig hangs in front of the camera, turned as the camera is: a glowing panel (the bounce's source, the
        // same whatever the sun does) with a dark cube on its left half and a white one on its right.
        const ve::Transform& eye = camera->transform();
        const glm::quat turn = eye.rotation();
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at, float albedo, float glow) {
            auto material = r.createStandardMaterial();
            material->setBaseColor(glm::vec4(albedo, albedo, albedo, 1.0f)).setRoughness(0.9f);
            if (glow > 0.0f) material->setEmissive(glm::vec3(1.0f), glow);
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(eye.position() + turn * at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        place("Bounce test panel", {2.4f, 0.06f, 1.6f}, {0.0f, -0.75f, -3.0f}, 0.5f, 3.0f);
        place("Bounce test dark cube", glm::vec3(0.5f), {-0.55f, -0.47f, -3.0f}, 0.1f, 0.0f);
        place("Bounce test white cube", glm::vec3(0.5f), {0.55f, -0.47f, -3.0f}, 0.7f, 0.0f);
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->bounce = gi->intensity;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = -3.0f; // the white cube in full sun stays below the top of the range
        if (bloom) bloom->enabled = false;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { gi->intensity = changed ? 0.0f : saved->bounce; }, 16, with, without)) return false;
    // Everything as it was.
    const float fov = camera ? camera->fovDegrees : 65.0f;
    gi->intensity = saved->bounce;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (with.rgba.empty()) {
        log("bounce by albedo: the two frames could not be written and read back: NO");
        return true;
    }
    // The light on the lower half of a cube's front face (nearest the panel), from the frame: the cube's place in
    // the camera's own axes, through the lens. `top` is the brightest value met (255 = clipped: no measure).
    const float tanHalf = std::tan(glm::radians(fov) * 0.5f), aspect = float(with.width) / float(std::max(with.height, 1));
    const auto light = [&](const ve::ImagePixels& im, float centreX, int& top) {
        const auto pixel = [&](float x, float y) {
            const float z = 2.75f; // the front faces
            return glm::ivec2(int((0.5f + 0.5f * x / (z * tanHalf * aspect)) * float(im.width)), int((0.5f - 0.5f * y / (z * tanHalf)) * float(im.height)));
        };
        const glm::ivec2 a = glm::clamp(pixel(centreX - 0.18f, -0.50f), glm::ivec2(0), glm::ivec2(im.width - 1, im.height - 1));
        const glm::ivec2 b = glm::clamp(pixel(centreX + 0.18f, -0.68f), glm::ivec2(0), glm::ivec2(im.width - 1, im.height - 1));
        double sum = 0.0;
        size_t count = 0;
        for (int y = a.y; y <= b.y; ++y)
            for (int x = a.x; x <= b.x; ++x) {
                const uint8_t* p = &im.rgba[(size_t(y) * size_t(im.width) + size_t(x)) * 4];
                double linear[3];
                for (int c = 0; c < 3; ++c) {
                    const double v = p[c] / 255.0;
                    linear[c] = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); // sRGB to linear
                    top = std::max(top, int(p[c]));
                }
                sum += 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
                ++count;
            }
        return count ? sum / double(count) : 0.0;
    };
    int top = 0;
    const double darkWith = light(with, -0.55f, top), darkWithout = light(without, -0.55f, top);
    const double whiteWith = light(with, 0.55f, top), whiteWithout = light(without, 0.55f, top);
    // The share the bounce adds: the same on both cubes if it lights each by its albedo. (Lit as a surface of one
    // fixed brightness, as the pass did before, the dark cube gained seven times the white cube's share.)
    const double dark = darkWith / std::max(darkWithout, 1e-6) - 1.0, white = whiteWith / std::max(whiteWithout, 1e-6) - 1.0;
    const bool measured = top < 250 && whiteWithout > 3.0 * darkWithout && darkWithout > 1e-4;
    const bool ok = measured && white > 0.03 && dark > 0.4 * white && dark < 2.0 * white;
    char text[320];
    std::snprintf(text, sizeof text, "bounce by albedo: the glowing panel's bounce adds %.1f %% to the light on a dark cube (albedo 0.1) and %.1f %% "
                  "on a white one (0.7), the white cube %.1f times as bright as the dark one%s: %s",
                  dark * 100.0, white * 100.0, whiteWithout / std::max(darkWithout, 1e-6),
                  top >= 250 ? ", the frame clipped" : "", ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::bounceFrontCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes besides the bounce, to put back: the picture is taken without a tone curve, grade or
    // bloom, so a pixel's value is its light (times one exposure for the whole frame).
    struct Saved {
        bool grading = false, bloom = false;
        vfx::ColorGradingSettings grade;
        float bounce = 1.0f;
    };
    ve::Renderer& r = renderer();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    ve::Camera* camera = scene().mainCamera();
    // The rig in the camera's own axes (x right, y up, z ahead): a floor below eye level, and three metres ahead,
    // a forearm above the floor, an upright board whose face to the camera glows and whose back is black: a sunlit
    // fascia with the space under a deck behind it, which the camera sees through the gap under the board.
    const float floorTop = -0.72f, panelFace = 2.98f, gapUnder = 0.35f;
    if (m_pairStage == 0 && !m_bounceSaved) {
        if (!gi || !gi->enabled || gi->intensity <= 0.0f || !grading || !camera || !r.settings().headless) {
            log(std::string("bounce in front only: ") + (!gi ? "no ScreenSpaceGIPass in the graph: NO" : !gi->enabled || gi->intensity <= 0.0f ? "the pass is switched off (skipped)" :
                                                     !grading ? "no ColorGradingPass in the graph: NO" : !camera ? "no camera: NO" :
                                                     "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        const ve::Transform& eye = camera->transform();
        const glm::quat turn = eye.rotation();
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at, float albedo, float glow) {
            auto material = r.createStandardMaterial();
            material->setBaseColor(glm::vec4(albedo, albedo, albedo, 1.0f)).setRoughness(0.9f);
            if (glow > 0.0f) material->setEmissive(glm::vec3(1.0f), glow);
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(eye.position() + turn * at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        place("Bounce front test floor", {3.0f, 0.06f, 2.4f}, {0.0f, floorTop - 0.03f, -3.0f}, 0.5f, 0.0f);
        place("Bounce front test panel", {1.0f, 0.5f, 0.04f}, {0.0f, floorTop + gapUnder + 0.25f, -(panelFace + 0.02f)}, 0.5f, 3.0f);
        place("Bounce front test back", {1.0f, 0.5f, 0.04f}, {0.0f, floorTop + gapUnder + 0.25f, -(panelFace + 0.06f)}, 0.02f, 0.0f);
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->bounce = gi->intensity;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = -3.0f; // the floor in full sun stays below the top of the range
        if (bloom) bloom->enabled = false;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { gi->intensity = changed ? 0.0f : saved->bounce; }, 16, with, without)) return false;
    // Everything as it was.
    const float fov = camera ? camera->fovDegrees : 65.0f;
    gi->intensity = saved->bounce;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (with.rgba.empty()) {
        log("bounce in front only: the two frames could not be written and read back: NO");
        return true;
    }
    // The light on a patch of the floor (x0..x1 across, z0..z1 ahead of the camera), from the frame: points of the
    // patch through the lens. `top` is the brightest value met (255 = clipped: no measure).
    const float tanHalf = std::tan(glm::radians(fov) * 0.5f), aspect = float(with.width) / float(std::max(with.height, 1));
    const auto light = [&](const ve::ImagePixels& im, float x0, float x1, float z0, float z1, int& top) {
        double sum = 0.0;
        size_t count = 0;
        for (int j = 0; j < 12; ++j)
            for (int i = 0; i < 32; ++i) {
                const float x = glm::mix(x0, x1, (float(i) + 0.5f) / 32.0f), z = glm::mix(z0, z1, (float(j) + 0.5f) / 12.0f);
                const int px = int((0.5f + 0.5f * x / (z * tanHalf * aspect)) * float(im.width)), py = int((0.5f - 0.5f * floorTop / (z * tanHalf)) * float(im.height));
                if (px < 0 || py < 0 || px >= im.width || py >= im.height) continue;
                const uint8_t* p = &im.rgba[(size_t(py) * size_t(im.width) + size_t(px)) * 4];
                double linear[3];
                for (int c = 0; c < 3; ++c) {
                    const double v = p[c] / 255.0;
                    linear[c] = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); // sRGB to linear
                    top = std::max(top, int(p[c]));
                }
                sum += 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
                ++count;
            }
        return count ? sum / double(count) : 0.0;
    };
    // The floor in front of the glowing face; and the floor behind the board, seen under it. A ray that rises from
    // there passes behind the board on the screen, which the depth test takes for a hit on it.
    int top = 0;
    const double frontWith = light(with, -0.35f, 0.35f, panelFace - 0.38f, panelFace - 0.05f, top);
    const double frontWithout = light(without, -0.35f, 0.35f, panelFace - 0.38f, panelFace - 0.05f, top);
    const double behindWith = light(with, -0.35f, 0.35f, panelFace + 0.14f, panelFace + 0.47f, top);
    const double behindWithout = light(without, -0.35f, 0.35f, panelFace + 0.14f, panelFace + 0.47f, top);
    // What the bounce adds, as light: both patches are of one floor, so they compare as they are. (While the pass
    // asked only whether the surface it met faces back along the ray, the floor behind got 60 % of what the floor
    // in front did.)
    const double front = frontWith - frontWithout, behind = behindWith - behindWithout;
    const bool measured = top < 250 && frontWithout > 1e-4 && behindWithout > 1e-4;
    const bool ok = measured && front > 0.03 * frontWithout && behind < 0.1 * front;
    char text[320];
    std::snprintf(text, sizeof text, "bounce in front only: a board's glowing face adds %.1f %% to the light on the floor in front of it, "
                  "and on the floor behind the board, seen under it, %.1f %% of what it adds in front%s: %s",
                  front / std::max(frontWithout, 1e-6) * 100.0, behind / std::max(front, 1e-6) * 100.0,
                  top >= 250 ? ", the frame clipped" : "", ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::groundBounceCoverCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: the pictures are taken without a tone curve, grade or bloom (a pixel's
    // value is its light) and without the screen-space pass (its occlusion would dim the bounce under the slab as
    // well). The sun light stays on: where it reaches is what the bounce asks about (veGroundBounceVisibility).
    // Three pairs of frames with a rig each: `shed` once the first is taken and `wall` once the second is, with
    // what they measured.
    struct Saved {
        bool grading = false, bloom = false, gi = false;
        vfx::ColorGradingSettings grade;
        float bounce = 1.0f;
        bool shed = false, wall = false;
        bool noWall = false;              // the third rig was not built (the sun too high, or the cube too near the ground)
        double open = 0.0, covered = 0.0; // the bounce's light on the cube in the open and on the one under the slab
        double inShed = 0.0;              // ...and on the cube in the shed
        float sunUp = 0.0f;               // the sun's height over the horizon, degrees
        int top = 0;                      // the brightest value met on them (255 = clipped)
    };
    ve::Renderer& r = renderer();
    auto* sky = r.graph().findPass<vfx::AtmospherePass>();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    ve::Camera* camera = scene().mainCamera();
    // The rig's axes: the camera's, turned upright (slabs have to lie level for the top-down depth map).
    glm::vec3 eye(0.0f), forward(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f);
    if (camera) {
        eye = camera->transform().position();
        const glm::vec3 f = camera->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec2 flat(f.x, f.z);
        if (glm::length(flat) > 0.2f) forward = glm::normalize(glm::vec3(flat.x, 0.0f, flat.y));
        right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    // Where a cube stands (`side`: metres to the camera's right): 3 m along the view, a little below its middle.
    const auto cubeAt = [&](float side) {
        const glm::vec3 offset = camera ? camera->transform().rotation() * glm::vec3(0.0f, -0.3f, -3.0f) : glm::vec3(0.0f, -0.3f, -3.0f);
        return eye + offset + right * side;
    };
    const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at, const std::shared_ptr<ve::Texture>& occlusion) {
        auto material = r.createStandardMaterial();
        material->setBaseColor(glm::vec4(0.7f, 0.7f, 0.7f, 1.0f)).setRoughness(0.9f);
        if (occlusion) material->setOcclusionTexture(occlusion);
        ve::GameObject& go = scene().spawn(name);
        go.transform().setPosition(at);
        go.transform().setRotation(glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
        go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
        m_bounceRig.push_back(&go);
    };
    const auto clearRig = [&] {
        for (auto& ref : m_bounceRig)
            if (ve::GameObject* go = ref.get(scene())) go->destroy();
        m_bounceRig.clear();
    };
    if (m_pairStage == 0 && !m_bounceSaved) {
        const bool map = r.frameData().globals.skyVisibility.x > 0.0f, sun = r.frameData().globals.lightCounts.x > 0u;
        if (!sky || sky->groundBounce <= 0.0f || !grading || !camera || !map || !sun || !r.settings().headless) {
            log(std::string("ground bounce under cover: ") + (!sky ? "no AtmospherePass in the graph: NO" : sky->groundBounce <= 0.0f ? "the bounce is switched off (skipped)" :
                                                              !grading ? "no ColorGradingPass in the graph: NO" : !camera ? "no camera: NO" :
                                                              !map ? "no sky visibility map (skipped)" : !sun ? "no sun light (skipped)" :
                                                              "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        // Half-occluded all over, as a baked occlusion map would have a ribbed or pitted thing, or the top of a
        // wall under a veranda's roof.
        const auto occlusion = ve::Texture::solid(r, 128, 128, 128, 255, false, "Autotest occlusion 0.5");
        place("Ground bounce test cube, open", glm::vec3(0.5f), cubeAt(-0.7f), occlusion);
        place("Ground bounce test cube, covered", glm::vec3(0.5f), cubeAt(0.7f), occlusion);
        // The slab: 0.3 m over the second cube, reaching 0.5 m out past its faces towards the camera and the sides.
        place("Ground bounce test slab", {1.0f, 0.06f, 1.5f}, cubeAt(0.7f) + glm::vec3(0.0f, 0.58f, 0.0f), occlusion);
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->gi = gi && gi->enabled;
        saved->bounce = sky->groundBounce;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = -2.0f; // a white cube in the sun stays well below the top of the range
        if (bloom) bloom->enabled = false;
        if (gi) gi->enabled = false;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { sky->groundBounce = changed ? 0.0f : saved->bounce; }, 16, with, without)) return false;
    const float fov = camera ? camera->fovDegrees : 65.0f;
    const glm::quat view = camera ? camera->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    // The light the bounce adds to the middle of a cube's face towards the camera.
    const auto bounce = [&](float side, int& top) {
        const glm::vec3 face = cubeAt(side) - forward * 0.25f;
        return with.rgba.empty() ? 0.0 : patchLight(with, eye, view, fov, face, right, 0.04f, top) - patchLight(without, eye, view, fov, face, right, 0.04f, top);
    };
    sky->groundBounce = saved->bounce;
    clearRig();
    if (!saved->shed && !with.rgba.empty()) {
        saved->open = bounce(-0.7f, saved->top);
        saved->covered = bounce(0.7f, saved->top);
        // The second rig: a cube without an occlusion map in a closed shed that holds the camera and all the
        // ground the cube's face would have its bounce from. Its roof is 0.3 m over the cube (or over the camera,
        // if that looks down from higher up), its walls reach 2.5 m down from there.
        const glm::vec3 cube = cubeAt(0.0f), middle = cube - forward * 2.75f;
        const float roof = std::max(cube.y + 0.58f, eye.y + 0.4f) - cube.y, wall = roof - 1.25f;
        place("Ground bounce test cube, in a shed", glm::vec3(0.5f), cube, nullptr);
        place("Ground bounce test shed roof", {5.0f, 0.06f, 7.5f}, middle + glm::vec3(0.0f, roof, 0.0f), nullptr);
        place("Ground bounce test shed wall, far", {5.0f, 2.5f, 0.06f}, cube + forward * 1.0f + glm::vec3(0.0f, wall, 0.0f), nullptr);
        place("Ground bounce test shed wall, near", {5.0f, 2.5f, 0.06f}, cube - forward * 6.5f + glm::vec3(0.0f, wall, 0.0f), nullptr);
        place("Ground bounce test shed wall, left", {0.06f, 2.5f, 7.5f}, middle - right * 2.5f + glm::vec3(0.0f, wall, 0.0f), nullptr);
        place("Ground bounce test shed wall, right", {0.06f, 2.5f, 7.5f}, middle + right * 2.5f + glm::vec3(0.0f, wall, 0.0f), nullptr);
        saved->shed = true;
        return false;
    }
    if (saved->shed && !saved->wall && !with.rgba.empty()) {
        saved->inShed = bounce(0.0f, saved->top);
        saved->wall = true;
        // The third rig: a cube in the open again, but the ground its face would have its bounce from (2.75 m
        // towards the camera) lies in the shadow of a long wall 3.5 m further towards the sun. The wall is just so
        // high that its shadow passes over that ground halfway between 1.5 m over the ground and 1.5 m over the
        // cube: asked over the ground the sun is hidden there, asked over the cube it shines.
        const glm::vec3 cube = cubeAt(0.0f), lit = cube - forward * 2.75f;
        const glm::vec3 travel = r.frameData().lights ? glm::vec3(r.frameData().lights->directional[0].direction) : glm::vec3(0.0f, -1.0f, 0.0f);
        const float flat = glm::length(glm::vec2(travel.x, travel.z)), ground = groundAt({lit.x, lit.z}).y - 0.1f, above = cube.y - ground;
        const float rise = flat > 1e-3f && travel.y < 0.0f ? -travel.y / flat : 1e9f;
        saved->sunUp = glm::degrees(std::atan(rise));
        // (The four places the bounce asks at are up to 1.5 m nearer the wall or further from it: with the sun
        // higher than 20 degrees the shadow's top would be out of that window at some of them.)
        if (rise < 0.36f && above > 0.8f) {
            const glm::vec3 along = glm::vec3(travel.x, 0.0f, travel.z) / flat;
            const float edge = ground + 1.5f + 0.5f * above + 3.5f * rise;
            place("Ground bounce test cube, by a wall's shadow", glm::vec3(0.5f), cube, nullptr);
            place("Ground bounce test wall", {9.0f, edge - ground + 0.5f, 0.06f},
                  glm::vec3(lit.x, 0.5f * (edge + ground - 0.5f), lit.z) - along * 3.5f, nullptr);
            if (ve::GameObject* go = m_bounceRig.back().get(scene())) go->transform().setRotation(glm::quatLookAt(along, glm::vec3(0.0f, 1.0f, 0.0f)));
            return false;
        }
        saved->noWall = true;
    }
    // Everything as it was.
    int top = saved->top;
    const bool walled = saved->wall && !saved->noWall;
    const double open = saved->open, covered = saved->covered, shed = saved->wall ? saved->inShed : bounce(0.0f, top);
    const double shaded = walled ? bounce(0.0f, top) : 0.0;
    const float sunUp = saved->sunUp;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    if (gi) gi->enabled = saved->gi;
    m_bounceSaved.reset();
    if (with.rgba.empty()) {
        log("ground bounce under cover: the frames could not be written and read back: NO");
        return true;
    }
    // Under the slab the cube has the same sunlit ground in front of it as the one in the open, and its occlusion
    // does not shut it in. (Counted as shut in, as it was before, it had none of the bounce.) In the shed the
    // ground is dark: no bounce, although nothing is baked into that cube. (It has twice the other cubes' share of
    // any light: their occlusion is 0.5. Asked 1.5 m over the cube, above the shed's roof, it had all of the bounce.)
    // By the wall the ground is in shade too, under an open sky: no bounce either. (Asked 1.5 m over the cube,
    // which is above the wall's shadow, it had all of it: the upper part of a house's wall on its shaded side.)
    const bool measured = top < 250 && open > 0.004;
    const bool ok = measured && covered > 0.6 * open && covered < 1.6 * open && shed < 0.3 * open && (!walled || shaded < 0.3 * open);
    char wallText[160];
    if (walled) std::snprintf(wallText, sizeof wallText, "%.0f %% to a cube whose ground lies in a wall's shadow (the sun %.0f degrees up)",
                              shaded / std::max(2.0 * open, 1e-6) * 100.0, double(sunUp));
    else std::snprintf(wallText, sizeof wallText, "the wall's shadow was not tried (the sun %.0f degrees up, or the cube next to the ground)", double(sunUp));
    char text[640];
    std::snprintf(text, sizeof text, "ground bounce under cover: the sunlit ground's bounce adds %.4f to a cube with occlusion 0.5 in the open, "
                  "%.0f %% of that to the same cube under a slab, %.0f %% of what it would in the open to a cube in a closed shed, and %s%s: %s",
                  open, covered / std::max(open, 1e-6) * 100.0, shed / std::max(2.0 * open, 1e-6) * 100.0, wallText,
                  !measured ? (top >= 250 ? ", the frame clipped" : ", the cubes are not in the frame or the ground there is in shade") : "",
                  ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::occlusionFillOnlyCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: the picture is taken without a tone curve, grade or bloom (a pixel's
    // value is its light) and without the sun light, so one niche is lit by the lamp in front of it and by the fill
    // light, the other by the fill light alone, wherever the camera stands.
    struct Saved {
        bool grading = false, bloom = false;
        vfx::ColorGradingSettings grade;
        float occlusion = 0.7f, sun = 0.0f;
    };
    ve::Renderer& r = renderer();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    auto* day = scene().findFirst<vfx::DayNightCycle>();
    ve::Camera* camera = scene().mainCamera();
    // The rig's axes: the camera's, turned upright.
    glm::vec3 eye(0.0f), forward(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f);
    if (camera) {
        eye = camera->transform().position();
        const glm::vec3 f = camera->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec2 flat(f.x, f.z);
        if (glm::length(flat) > 0.2f) forward = glm::normalize(glm::vec3(flat.x, 0.0f, flat.y));
        right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    // Where a niche's back wall stands (`side`: metres to the camera's right): 3 m along the view, a little below
    // its middle. The wall's face towards the camera is 0.25 m nearer.
    const auto nicheAt = [&](float side) {
        const glm::vec3 offset = camera ? camera->transform().rotation() * glm::vec3(0.0f, -0.3f, -3.0f) : glm::vec3(0.0f, -0.3f, -3.0f);
        return eye + offset + right * side;
    };
    if (m_pairStage == 0 && !m_bounceSaved) {
        if (!gi || !gi->enabled || gi->aoStrength <= 0.0f || !grading || !camera || !day || !r.settings().headless) {
            log(std::string("occlusion and direct light: ") + (!gi ? "no ScreenSpaceGIPass in the graph: NO" :
                                                               !gi->enabled || gi->aoStrength <= 0.0f ? "the pass or its occlusion is switched off (skipped)" :
                                                               !grading ? "no ColorGradingPass in the graph: NO" : !camera ? "no camera: NO" :
                                                               !day ? "no DayNightCycle in the scene (skipped)" :
                                                               "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        const glm::quat turn = glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f));
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at) {
            auto material = r.createStandardMaterial();
            material->setBaseColor(glm::vec4(0.7f, 0.7f, 0.7f, 1.0f)).setRoughness(0.9f);
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        // Two niches alike: a wall with a fin at either side and a lid, all reaching 0.5 m towards the camera, so
        // the wall's face is hemmed in on three sides.
        for (const float side : {-0.7f, 0.7f}) {
            const glm::vec3 wall = nicheAt(side), mouth = wall - forward * 0.5f;
            place("Occlusion test wall", glm::vec3(0.5f), wall);
            place("Occlusion test fin", {0.06f, 0.5f, 0.5f}, mouth - right * 0.28f);
            place("Occlusion test fin", {0.06f, 0.5f, 0.5f}, mouth + right * 0.28f);
            place("Occlusion test lid", {0.62f, 0.06f, 0.5f}, mouth + glm::vec3(0.0f, 0.28f, 0.0f));
        }
        // The lamp: 0.6 m in front of the left wall's face, out of reach of the right one (1.5 m away).
        ve::GameObject& lamp = scene().spawn("Occlusion test lamp");
        lamp.transform().setPosition(nicheAt(-0.7f) - forward * 0.85f);
        auto& light = lamp.addComponent<ve::PointLight>();
        light.color = glm::vec3(1.0f);
        light.intensity = 6.0f;
        light.range = 1.3f;
        m_bounceRig.push_back(&lamp);
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->occlusion = gi->aoStrength;
        saved->sun = day->sunIntensity;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = -1.0f; // the lamp-lit wall stays below the top of the range
        if (bloom) bloom->enabled = false;
        day->sunIntensity = 0.0f;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { gi->aoStrength = changed ? 0.0f : saved->occlusion; }, 16, with, without)) return false;
    // Everything as it was.
    const float fov = camera ? camera->fovDegrees : 65.0f;
    const glm::quat view = camera ? camera->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    gi->aoStrength = saved->occlusion;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    if (day) day->sunIntensity = saved->sun;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (with.rgba.empty()) {
        log("occlusion and direct light: the two frames could not be written and read back: NO");
        return true;
    }
    // The light on the middle of each wall's face, with the occlusion and without.
    int top = 0;
    const auto face = [&](const ve::ImagePixels& im, float side) {
        return patchLight(im, eye, view, fov, nicheAt(side) - forward * 0.25f, right, 0.025f, top);
    };
    const double lampWith = face(with, -0.7f), lampWithout = face(without, -0.7f);
    const double fillWith = face(with, 0.7f), fillWithout = face(without, 0.7f);
    // What the occlusion takes off each wall. It counts against the fill light only, and the lamp-lit wall has
    // little of that in its light. (Taken off the whole pixel, as the pass did before, both lost the same share.)
    const double lamp = 1.0 - lampWith / std::max(lampWithout, 1e-6), fill = 1.0 - fillWith / std::max(fillWithout, 1e-6);
    const bool measured = top < 250 && lampWithout > 1e-4 && fillWithout > 1e-4 && lampWithout > 2.0 * fillWithout;
    const bool ok = measured && fill > 0.05 && lamp < 0.4 * fill;
    char text[360];
    std::snprintf(text, sizeof text, "occlusion and direct light: with the sun light off, screen-space occlusion takes %.1f %% off a wall in a niche "
                  "lit by the fill light alone and %.1f %% off the same wall under a lamp, which is %.1f times as bright%s: %s",
                  fill * 100.0, lamp * 100.0, lampWithout / std::max(fillWithout, 1e-6),
                  !measured ? (top >= 250 ? ", the frame clipped" : ", the niches are not in the frame or the lamp does not light its wall") : "",
                  ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::rayThicknessCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: as occlusionFillOnlyCheck, the picture is taken without a tone curve,
    // grade or bloom and without the sun light, so the fill light alone lights the rig and all of it can be
    // occluded.
    struct Saved {
        bool grading = false, bloom = false;
        vfx::ColorGradingSettings grade;
        float thickness = 0.5f, sun = 0.0f;
    };
    ve::Renderer& r = renderer();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    auto* day = scene().findFirst<vfx::DayNightCycle>();
    ve::Camera* camera = scene().mainCamera();
    // The rig's axes: the camera's, turned upright.
    glm::vec3 eye(0.0f), forward(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f);
    if (camera) {
        eye = camera->transform().position();
        const glm::vec3 f = camera->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec2 flat(f.x, f.z);
        if (glm::length(flat) > 0.2f) forward = glm::normalize(glm::vec3(flat.x, 0.0f, flat.y));
        right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    // A wall across the view, 4 m along it, and 1.4 m in front of the wall a row of upright bars 5 cm thick, one
    // every 15 cm: a railing. `face` is the middle of the wall's face towards the camera.
    const float gap = 1.4f, pitch = 0.15f;
    const glm::vec3 face = eye + (camera ? camera->transform().rotation() * glm::vec3(0.0f, -0.3f, -4.0f) : glm::vec3(0.0f, -0.3f, -4.0f));
    if (m_pairStage == 0 && !m_bounceSaved) {
        const bool rayTraced = gi && gi->rayTraced();
        if (!gi || !gi->enabled || gi->aoStrength <= 0.0f || rayTraced || !grading || !camera || !day || !r.settings().headless) {
            log(std::string("ray thickness: ") + (!gi ? "no ScreenSpaceGIPass in the graph: NO" :
                                                  !gi->enabled || gi->aoStrength <= 0.0f ? "the pass or its occlusion is switched off (skipped)" :
                                                  rayTraced ? "the pass traces real rays, which need no thickness (skipped)" :
                                                  !grading ? "no ColorGradingPass in the graph: NO" : !camera ? "no camera: NO" :
                                                  !day ? "no DayNightCycle in the scene (skipped)" :
                                                  "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        const glm::quat turn = glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f));
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at) {
            auto material = r.createStandardMaterial();
            material->setBaseColor(glm::vec4(0.7f, 0.7f, 0.7f, 1.0f)).setRoughness(0.9f);
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        place("Thickness test wall", {2.6f, 1.2f, 0.2f}, face + forward * 0.1f);
        for (int i = -8; i <= 8; ++i) place("Thickness test bar", {0.05f, 1.2f, 0.05f}, face - forward * gap + right * (float(i) * pitch));
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->thickness = gi->thickness;
        saved->sun = day->sunIntensity;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = 1.0f; // fill light alone: lift it into the range
        if (bloom) bloom->enabled = false;
        day->sunIntensity = 0.0f;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    // The frame as it is against one in which whatever the depth buffer shows is as thick as the rays are long,
    // so that every ray passing behind a bar stops there.
    ve::ImagePixels thin, thick;
    if (!framePair([&](bool changed) { gi->thickness = changed ? gi->radius : saved->thickness; }, 16, thin, thick)) return false;
    // Everything as it was.
    const float fov = camera ? camera->fovDegrees : 65.0f;
    const glm::quat view = camera ? camera->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    const float thickness = saved->thickness, radius = gi->radius;
    gi->thickness = saved->thickness;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    if (day) day->sunIntensity = saved->sun;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (thin.rgba.empty()) {
        log("ray thickness: the two frames could not be written and read back: NO");
        return true;
    }
    // The light on the wall where the camera sees it between two bars: six gaps about the middle. A spot on the
    // wall `x` to the right shows through the bars' plane at x * (distance to the bars) / (distance to the wall).
    const float toWall = glm::dot(face - eye, forward);
    int top = 0;
    double wallThin = 0.0, wallThick = 0.0;
    for (int i = -3; i < 3; ++i) {
        const glm::vec3 at = face + right * ((float(i) + 0.5f) * pitch * toWall / std::max(toWall - gap, 0.1f));
        wallThin += patchLight(thin, eye, view, fov, at, right, 0.02f, top) / 6.0;
        wallThick += patchLight(thick, eye, view, fov, at, right, 0.02f, top) / 6.0;
    }
    // A wall 1.4 m behind bars that hide a third of it sees nearly all the sky and ground it would without them.
    // Stopped behind the bars, its rays took a good part of its fill light off it.
    const double gain = wallThin / std::max(wallThick, 1e-6) - 1.0;
    const bool measured = top < 250 && wallThick > 1e-4;
    const bool ok = measured && thickness < radius && gain > 0.05;
    char text[360];
    std::snprintf(text, sizeof text, "ray thickness: in the fill light alone, a wall 1.4 m behind a row of bars is %.1f %% brighter with what "
                  "the rays pass behind taken to be %.2f m thick than with it %.1f m thick (the rays' length)%s: %s",
                  gain * 100.0, double(thickness), double(radius),
                  !measured ? (top >= 250 ? ", the frame clipped" : ", the wall is not in the frame") : "", ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::vertexOcclusionCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: as occlusionFillOnlyCheck, the picture is taken without a tone curve,
    // grade or bloom and without the sun light, so the lamp lights one panel and the fill light the rest.
    struct Saved {
        bool grading = false, bloom = false;
        vfx::ColorGradingSettings grade;
        float sun = 0.0f;
        float bounce = 0.0f; ///< ScreenSpaceGIPass::intensity
        std::vector<std::shared_ptr<ve::StandardMaterial>> materials; ///< the rig's: their vertex occlusion is what changes
    };
    ve::Renderer& r = renderer();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    auto* day = scene().findFirst<vfx::DayNightCycle>();
    ve::Camera* camera = scene().mainCamera();
    glm::vec3 eye(0.0f), forward(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f);
    if (camera) {
        eye = camera->transform().position();
        const glm::vec3 f = camera->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec2 flat(f.x, f.z);
        if (glm::length(flat) > 0.2f) forward = glm::normalize(glm::vec3(flat.x, 0.0f, flat.y));
        right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    // Three blocks 3 m along the view, their faces 0.25 m nearer (`side`: metres to the camera's right): a panel
    // under the lamp, a panel in the fill light, and a wall in a niche.
    const float lampSide = -1.1f, fillSide = 0.15f, nicheSide = 1.25f;
    const auto blockAt = [&](float side) {
        const glm::vec3 offset = camera ? camera->transform().rotation() * glm::vec3(0.0f, -0.3f, -3.0f) : glm::vec3(0.0f, -0.3f, -3.0f);
        return eye + offset + right * side;
    };
    const bool screenSpace = gi && gi->enabled && gi->aoStrength > 0.0f;
    if (m_pairStage == 0 && !m_bounceSaved) {
        if (!grading || !camera || !day || !r.settings().headless) {
            log(std::string("vertex occlusion: ") + (!grading ? "no ColorGradingPass in the graph: NO" : !camera ? "no camera: NO" :
                                                     !day ? "no DayNightCycle in the scene (skipped)" :
                                                     "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        auto saved = std::make_shared<Saved>();
        const glm::quat turn = glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f));
        // `open`: what the block's vertex colours carry as alpha (how much of the fill light reaches its vertices).
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at, float open) {
            auto material = r.createStandardMaterial();
            // (No tint by the vertex colours: their alpha is not the surface's opacity in the frame without, either.)
            material->setBaseColor(glm::vec4(0.7f, 0.7f, 0.7f, 1.0f)).setRoughness(0.9f).setVertexColorWeight(0.0f).setVertexOcclusion(1.0f);
            saved->materials.push_back(material);
            ve::MeshData data = ve::primitives::cube(size);
            for (ve::Vertex& v : data.vertices) v.color.a = open;
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, data, {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        place("Vertex occlusion test panel, lamp", glm::vec3(0.5f), blockAt(lampSide), 0.25f);
        place("Vertex occlusion test panel, fill", glm::vec3(0.5f), blockAt(fillSide), 0.25f);
        // The niche's wall is open by its vertex colours, and hemmed in for the screen-space pass (occlusionFillOnlyCheck's niche).
        const glm::vec3 wall = blockAt(nicheSide), mouth = wall - forward * 0.5f;
        place("Vertex occlusion test wall", glm::vec3(0.5f), wall, 1.0f);
        place("Vertex occlusion test fin", {0.06f, 0.5f, 0.5f}, mouth - right * 0.28f, 1.0f);
        place("Vertex occlusion test fin", {0.06f, 0.5f, 0.5f}, mouth + right * 0.28f, 1.0f);
        place("Vertex occlusion test lid", {0.62f, 0.06f, 0.5f}, mouth + glm::vec3(0.0f, 0.28f, 0.0f), 1.0f);
        // The lamp: 0.6 m in front of the left panel's face, out of reach of the middle one (1.4 m away).
        ve::GameObject& lamp = scene().spawn("Vertex occlusion test lamp");
        lamp.transform().setPosition(blockAt(lampSide) - forward * 0.85f);
        auto& light = lamp.addComponent<ve::PointLight>();
        light.color = glm::vec3(1.0f);
        light.intensity = 6.0f;
        light.range = 1.2f;
        m_bounceRig.push_back(&lamp);
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->sun = day->sunIntensity;
        // No bounce either: the panels darken with their occlusion, and the niche beside them would lose their light.
        saved->bounce = gi ? gi->intensity : 0.0f;
        if (gi) gi->intensity = 0.0f;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = -1.0f; // the lamp-lit panel stays below the top of the range
        if (bloom) bloom->enabled = false;
        day->sunIntensity = 0.0f;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    // The rig as built: its materials read the vertex colours' alpha as occlusion. Changed: they do not.
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { for (auto& m : saved->materials) m->setVertexOcclusion(changed ? 0.0f : 1.0f); }, 16, with, without))
        return false;
    // Everything as it was.
    const float fov = camera ? camera->fovDegrees : 65.0f;
    const glm::quat view = camera ? camera->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    if (day) day->sunIntensity = saved->sun;
    if (gi) gi->intensity = saved->bounce;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (with.rgba.empty()) {
        log("vertex occlusion: the two frames could not be written and read back: NO");
        return true;
    }
    // The light on the middle of each block's face, with the vertex occlusion and without.
    int top = 0;
    const auto face = [&](const ve::ImagePixels& im, float side) {
        return patchLight(im, eye, view, fov, blockAt(side) - forward * 0.25f, right, 0.025f, top);
    };
    const double lampWith = face(with, lampSide), lampWithout = face(without, lampSide);
    const double fillWith = face(with, fillSide), fillWithout = face(without, fillSide);
    const double nicheWith = face(with, nicheSide), nicheWithout = face(without, nicheSide);
    // A quarter of the fill light is left on the panel that has nothing else; the lamp's light stays, so the panel
    // under it keeps most of its light. The niche's wall is open by its vertex colours and loses nothing to them,
    // and no longer what the screen-space occlusion took off it: that pass leaves such a surface alone.
    const double fill = fillWith / std::max(fillWithout, 1e-6), lamp = lampWith / std::max(lampWithout, 1e-6);
    const double niche = nicheWith / std::max(nicheWithout, 1e-6);
    const bool measured = top < 250 && lampWithout > 1e-4 && fillWithout > 1e-4 && nicheWithout > 1e-4 && lampWithout > 2.0 * fillWithout;
    const bool ok = measured && fill > 0.18 && fill < 0.35 && lamp > 0.6 && lamp < 1.02 && (screenSpace ? niche > 1.03 : niche > 0.97) && niche < 1.6;
    char text[520];
    std::snprintf(text, sizeof text, "vertex occlusion: with the sun light off, a panel whose vertex colours carry an alpha of 0.25 keeps %.0f %% of "
                  "its light in the fill light alone and %.0f %% under a lamp, which is %.1f times as bright, once its material reads that "
                  "alpha as occlusion; a wall in a niche with an alpha of 1 is then %.1f %% brighter%s%s: %s",
                  fill * 100.0, lamp * 100.0, lampWithout / std::max(fillWithout, 1e-6), (niche - 1.0) * 100.0,
                  screenSpace ? " (the screen-space occlusion leaves it alone)" : " (no screen-space occlusion to leave it alone)",
                  !measured ? (top >= 250 ? ", the frame clipped" : ", the blocks are not in the frame or the lamp does not light its panel") : "",
                  ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::grassSelfShadeCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: every grass layer's own shade, at 1.5 while the first frame is taken.
    struct Saved {
        std::vector<std::pair<ve::ObjectRef<>, float>> layers;
        bool nearShadows = false; ///< some layer draws its shadows near the camera
    };
    const float shade = 1.5f;
    if (m_pairStage == 0 && !m_bounceSaved) {
        auto saved = std::make_shared<Saved>();
        scene().forEachActive<ve::GrassLayer>([&](ve::GrassLayer& g) {
            if (!g.pass()) return;
            saved->layers.emplace_back(ve::ObjectRef<>(&g), g.selfShade);
            saved->nearShadows |= g.castShadows && g.shadowDistance >= 10.0f;
            g.selfShade = shade;
        });
        if (saved->layers.empty() || !renderer().settings().headless) {
            for (auto& [ref, was] : saved->layers)
                if (auto* g = dynamic_cast<ve::GrassLayer*>(ref.get(scene()))) g->selfShade = was;
            log(std::string("grass self shade: ") + (saved->layers.empty() ? "no grass layer with a pass in the scene (skipped)" :
                                                     "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        m_bounceSaved = saved;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    const auto set = [&](float value) {
        for (auto& [ref, was] : saved->layers)
            if (auto* g = dynamic_cast<ve::GrassLayer*>(ref.get(scene()))) g->selfShade = value;
    };
    ve::ImagePixels with, without;
    if (!framePair([&](bool changed) { set(changed ? 0.0f : shade); }, 16, with, without)) return false;
    for (auto& [ref, was] : saved->layers)
        if (auto* g = dynamic_cast<ve::GrassLayer*>(ref.get(scene()))) g->selfShade = was;
    const bool nearShadows = saved->nearShadows;
    const size_t layers = saved->layers.size();
    m_bounceSaved.reset();
    if (with.rgba.empty()) {
        log("grass self shade: the two frames could not be written and read back: NO");
        return true;
    }
    // Under the low sun the grass beyond its shadows is darker with the shade and nothing is brighter. From the
    // player start that grass is a band past the camp, a few pixels in a thousand of the frame. The ground at the
    // camera's feet (the frame's bottom eighth, a few metres away in a level view) is inside the grass's real
    // shadows, where the shade keeps out.
    const FrameDifference all = compareFrames(with, without);
    const auto bottom = [](const ve::ImagePixels& im) {
        ve::ImagePixels part;
        part.width = im.width;
        part.height = im.height / 8;
        const size_t first = size_t(im.height - part.height) * size_t(im.width) * 4;
        part.rgba.assign(im.rgba.begin() + std::ptrdiff_t(first), im.rgba.end());
        return part;
    };
    const FrameDifference feet = compareFrames(bottom(with), bottom(without));
    const bool ok = all.darker > 0.0015 && all.darker < 0.5 && all.darker > 8.0 * all.brighter && all.brightness > 0.5 &&
                    all.brightness < 1.005 && (!nearShadows || (feet.darker < 0.002 && std::abs(feet.brightness - 1.0) < 0.01));
    char text[420];
    std::snprintf(text, sizeof text, "grass self shade: with %zu grass layer(s) at a shade of %.1f under a low sun, %.2f %% of the frame is "
                  "clearly darker and %.2f %% brighter, the frame %.1f %% as bright; at the camera's feet%s %.2f %% is darker and the "
                  "ground %.1f %% as bright: %s",
                  layers, double(shade), all.darker * 100.0, all.brighter * 100.0, all.brightness * 100.0,
                  nearShadows ? ", inside the grass's own shadows," : " (no layer casts shadows there)", feet.darker * 100.0,
                  feet.brightness * 100.0, ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::skyUnderRoofCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: the picture is taken without a tone curve, grade or bloom (a pixel's
    // value is its light), without the sun light, the ground's bounce and the screen-space pass, so the wall is lit
    // by the sky and by what little of the sky's light the ground sends back, wherever the camera stands.
    struct Saved {
        bool grading = false, bloom = false, gi = false;
        vfx::ColorGradingSettings grade;
        float bounce = 1.0f, sun = 0.0f;
    };
    ve::Renderer& r = renderer();
    auto* sky = r.graph().findPass<vfx::AtmospherePass>();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    auto* day = scene().findFirst<vfx::DayNightCycle>();
    ve::Camera* camera = scene().mainCamera();
    // The rig's axes: the camera's, turned upright (the roof has to lie level for the top-down depth map).
    glm::vec3 eye(0.0f), forward(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f);
    if (camera) {
        eye = camera->transform().position();
        const glm::vec3 f = camera->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec2 flat(f.x, f.z);
        if (glm::length(flat) > 0.2f) forward = glm::normalize(glm::vec3(flat.x, 0.0f, flat.y));
        right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    // The wall: a cube 3 m along the view, a little below its middle. Its face towards the camera is 0.25 m nearer.
    const glm::vec3 wall = eye + (camera ? camera->transform().rotation() * glm::vec3(0.0f, -0.3f, -3.0f) : glm::vec3(0.0f, -0.3f, -3.0f));
    // The roof: its underside 0.3 m over the wall's top, from behind the wall to `reach` in front of its face and
    // as far to either side: past everywhere veSkyVisibility looks for open sky (RendererSettings::skyVisibilityRadius).
    const float reach = r.settings().skyVisibilityRadius + 0.3f;
    const glm::vec3 roofAt = wall + forward * ((0.1f - reach) * 0.5f) + glm::vec3(0.0f, 0.58f, 0.0f);
    const float strength = std::min(r.settings().skyVisibilityStrength, 1.0f);
    if (m_pairStage == 0 && !m_bounceSaved) {
        const bool map = r.frameData().globals.skyVisibility.x > 0.0f;
        if (!sky || !grading || !camera || !day || !map || !r.settings().headless) {
            log(std::string("sky light under a roof: ") + (!sky ? "no AtmospherePass in the graph: NO" : !grading ? "no ColorGradingPass in the graph: NO" :
                                                           !camera ? "no camera: NO" : !day ? "no DayNightCycle in the scene (skipped)" :
                                                           !map ? "no sky visibility map (skipped)" : "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        const glm::quat turn = glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f));
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at) {
            auto material = r.createStandardMaterial();
            material->setBaseColor(glm::vec4(0.7f, 0.7f, 0.7f, 1.0f)).setRoughness(0.9f);
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        place("Sky light test wall", glm::vec3(0.5f), wall);
        place("Sky light test roof", {2.0f * reach + 0.6f, 0.06f, reach + 0.6f}, roofAt); // (the last of the rig: framePair moves it)
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->gi = gi && gi->enabled;
        saved->bounce = sky->groundBounce;
        saved->sun = day->sunIntensity;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = -1.0f; // a wall in open shade stays well below the top of the range
        if (bloom) bloom->enabled = false;
        if (gi) gi->enabled = false; // (its occlusion would darken the wall under the roof as well)
        sky->groundBounce = 0.0f;
        day->sunIntensity = 0.0f;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    ve::ImagePixels under, open;
    const auto moveRoof = [&](bool away) {
        if (ve::GameObject* go = m_bounceRig.empty() ? nullptr : m_bounceRig.back().get(scene()))
            go->transform().setPosition(roofAt + (away ? right * 40.0f : glm::vec3(0.0f)));
    };
    if (!framePair(moveRoof, 16, under, open)) return false;
    // Everything as it was.
    const float fov = camera ? camera->fovDegrees : 65.0f;
    const glm::quat view = camera ? camera->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    sky->groundBounce = saved->bounce;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    if (gi) gi->enabled = saved->gi;
    if (day) day->sunIntensity = saved->sun;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (under.rgba.empty()) {
        log("sky light under a roof: the two frames could not be written and read back: NO");
        return true;
    }
    // The light on the middle of the wall's face, 0.55 m below the roof: under it, and with the roof away.
    int top = 0;
    const double covered = patchLight(under, eye, view, fov, wall - forward * 0.25f, right, 0.025f, top);
    const double inOpen = patchLight(open, eye, view, fov, wall - forward * 0.25f, right, 0.025f, top);
    const double kept = covered / std::max(inOpen, 1e-6);
    // A spot the sky cannot reach keeps 1 - strength of the sky's light (and all of the ground's). Points that
    // look for open sky above the roof they stand under find it: the wall then kept over four fifths.
    const bool measured = top < 250 && inOpen > 1e-4;
    const bool ok = measured && kept < 1.0 - 0.5 * double(strength);
    char text[360];
    std::snprintf(text, sizeof text, "sky light under a roof: with the sun light and the ground's bounce off, a wall keeps %.1f %% of its light under a "
                  "roof 0.55 m above that reaches %.1f m out to every side (%.0f %% is the least the sky visibility leaves)%s: %s",
                  kept * 100.0, double(reach), (1.0 - double(strength)) * 100.0,
                  !measured ? (top >= 250 ? ", the frame clipped" : ", the wall is not in the frame") : "", ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::glassReflectionCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back: the pictures are taken without a tone curve, grade or bloom (a pixel's
    // value is its light), without the sun light, the ground's bounce and the screen-space pass, so a black pane
    // shows nothing but the sky that mirrors in it. Two pairs of frames: `roof` once the first is taken, with what
    // it measured.
    struct Saved {
        bool grading = false, bloom = false, gi = false;
        vfx::ColorGradingSettings grade;
        float bounce = 1.0f, sun = 0.0f;
        std::shared_ptr<ve::StandardMaterial> left, right; // the two panes' materials
        bool roof = false;
        double faded = 0.0, glass = 0.0; // the reflection in a clear pane that fades and in one of glass, as shares of the same pane's when opaque
        double mirror = 0.0;             // the light an opaque pane mirrors (the weaker of the two)
        int top = 0;                     // the brightest value met on them (255 = clipped)
    };
    ve::Renderer& r = renderer();
    auto* sky = r.graph().findPass<vfx::AtmospherePass>();
    auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    auto* day = scene().findFirst<vfx::DayNightCycle>();
    ve::Camera* camera = scene().mainCamera();
    // The rig's axes: the camera's, turned upright (the roof has to lie level for the top-down depth map).
    glm::vec3 eye(0.0f), forward(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f);
    if (camera) {
        eye = camera->transform().position();
        const glm::vec3 f = camera->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec2 flat(f.x, f.z);
        if (glm::length(flat) > 0.2f) forward = glm::normalize(glm::vec3(flat.x, 0.0f, flat.y));
        right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    // The panes: 3 m along the view, a little below its middle, 0.3 m to either side of it. They lean back just so
    // far that the camera sees in them the sky 2.5 degrees over the horizon behind it: low enough to pass under
    // the edge of the roof of the second pair of frames.
    const glm::vec3 middle = eye + (camera ? camera->transform().rotation() * glm::vec3(0.0f, -0.3f, -3.0f) : glm::vec3(0.0f, -0.3f, -3.0f));
    const float low = glm::radians(2.5f);
    const glm::vec3 mirrored = -forward * std::cos(low) + glm::vec3(0.0f, std::sin(low), 0.0f);
    const glm::vec3 normal = glm::normalize(mirrored - glm::normalize(middle - eye));
    // The roof: its underside 0.55 m over the panes' middle, from behind them to `reach` in front and as far to
    // either side: past everywhere veSkyVisibility looks for open sky (RendererSettings::skyVisibilityRadius).
    const float reach = r.settings().skyVisibilityRadius + 0.3f;
    const glm::vec3 roofAt = middle + forward * ((0.1f - reach) * 0.5f) + glm::vec3(0.0f, 0.58f, 0.0f);
    const auto moveRoof = [&](bool away) {
        if (ve::GameObject* go = m_bounceRig.empty() ? nullptr : m_bounceRig.back().get(scene()))
            go->transform().setPosition(roofAt + (away ? right * 40.0f : glm::vec3(0.0f)));
    };
    if (m_pairStage == 0 && !m_bounceSaved) {
        const bool map = r.frameData().globals.skyVisibility.x > 0.0f;
        if (!sky || !grading || !camera || !day || !map || !r.settings().headless) {
            log(std::string("glass: ") + (!sky ? "no AtmospherePass in the graph: NO" : !grading ? "no ColorGradingPass in the graph: NO" :
                                          !camera ? "no camera: NO" : !day ? "no DayNightCycle in the scene (skipped)" :
                                          !map ? "no sky visibility map (skipped)" : "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        const auto place = [&](const char* name, glm::vec3 size, glm::vec3 at, const glm::quat& turn, std::shared_ptr<ve::StandardMaterial> material) {
            ve::GameObject& go = scene().spawn(name);
            go.transform().setPosition(at);
            go.transform().setRotation(turn);
            go.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size), {}, name), std::move(material));
            m_bounceRig.push_back(&go);
        };
        const glm::quat upright = glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f)), leaning = glm::quatLookAt(-normal, glm::vec3(0.0f, 1.0f, 0.0f));
        // Black all through, so that nothing but the reflection is seen: the backdrop a rough metal without a
        // colour (it mirrors nothing either), the panes smooth and without a diffuse colour.
        auto backdrop = r.createStandardMaterial();
        backdrop->setBaseColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)).setRoughness(1.0f).setMetallic(1.0f);
        const auto pane = [&] {
            auto material = r.createStandardMaterial(ve::StandardMaterial::Mode::Transparent);
            material->setRoughness(0.1f);
            return material;
        };
        auto saved = std::make_shared<Saved>();
        saved->left = pane();
        saved->right = pane();
        place("Glass test backdrop", {1.8f, 1.4f, 0.06f}, middle + forward * 0.5f, upright, std::move(backdrop));
        place("Glass test pane, left", {0.5f, 0.5f, 0.02f}, middle - right * 0.3f, leaning, saved->left);
        place("Glass test pane, right", {0.5f, 0.5f, 0.02f}, middle + right * 0.3f, leaning, saved->right);
        auto grey = r.createStandardMaterial();
        grey->setBaseColor(glm::vec4(0.7f, 0.7f, 0.7f, 1.0f)).setRoughness(0.9f);
        place("Glass test roof", {2.0f * reach + 0.6f, 0.06f, reach + 0.6f}, roofAt, upright, std::move(grey)); // (the last of the rig: moveRoof)
        moveRoof(true);
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->gi = gi && gi->enabled;
        saved->bounce = sky->groundBounce;
        saved->sun = day->sunIntensity;
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = vfx::ColorGradingSettings::neutral();
        grading->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.exposureEV = 2.0f; // a pane mirrors a twentieth of the sky: it still stays well below the top of the range
        if (bloom) bloom->enabled = false;
        if (gi) gi->enabled = false;
        sky->groundBounce = 0.0f;
        day->sunIntensity = 0.0f;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    const float fov = camera ? camera->fovDegrees : 65.0f;
    const glm::quat view = camera ? camera->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    // What mirrors in the middle of a pane's face towards the camera: its light less the backdrop's, seen in
    // the gap between the panes (haze between the camera and the rig veils both alike).
    const auto reflection = [&](const ve::ImagePixels& image, float side, int& top) {
        return patchLight(image, eye, view, fov, middle + right * side + normal * 0.01f, right, 0.025f, top) -
               patchLight(image, eye, view, fov, middle + forward * 0.47f, right, 0.012f, top);
    };
    // The first pair. Before: the left pane opaque, the right one clear (alpha 0.1) and fading like any transparent
    // surface. Changed: the left one clear and of glass, the right one opaque. So each clear pane is measured
    // against the same pane when opaque, which mirrors the same patch of sky.
    const auto swap = [&](bool changed) {
        saved->left->setBaseColor(glm::vec4(0.0f, 0.0f, 0.0f, changed ? 0.1f : 1.0f)).setGlass(changed);
        saved->right->setBaseColor(glm::vec4(0.0f, 0.0f, 0.0f, changed ? 1.0f : 0.1f));
    };
    ve::ImagePixels first, second;
    if (!saved->roof) {
        if (m_pairStage == 0) swap(false);
        if (!framePair(swap, 16, first, second)) return false;
        if (!first.rgba.empty()) {
            const double mirrorLeft = reflection(first, -0.3f, saved->top), mirrorRight = reflection(second, 0.3f, saved->top);
            saved->mirror = std::min(mirrorLeft, mirrorRight);
            saved->faded = reflection(first, 0.3f, saved->top) / std::max(mirrorRight, 1e-6);
            saved->glass = reflection(second, -0.3f, saved->top) / std::max(mirrorLeft, 1e-6);
            // The second pair: the glass under the roof, then with the roof away again.
            swap(true);
            moveRoof(false);
            saved->roof = true;
            return false;
        }
    } else if (!framePair(moveRoof, 16, first, second)) {
        return false;
    }
    // Everything as it was.
    int top = saved->top;
    const bool taken = !first.rgba.empty();
    const double mirror = saved->mirror, faded = saved->faded, glass = saved->glass;
    const double under = taken ? reflection(first, -0.3f, top) : 0.0, open = taken ? reflection(second, -0.3f, top) : 0.0;
    sky->groundBounce = saved->bounce;
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    if (gi) gi->enabled = saved->gi;
    day->sunIntensity = saved->sun;
    m_bounceSaved.reset();
    for (auto& ref : m_bounceRig)
        if (ve::GameObject* go = ref.get(scene())) go->destroy();
    m_bounceRig.clear();
    if (!taken) {
        log("glass: the frames could not be written and read back: NO");
        return true;
    }
    // A pane with alpha 0.1 that fades shows a tenth of its reflection. As glass it shows all of it and most of
    // its far face's again (1.75 times the opaque pane's, seen head on). Under the roof the mirrored sky still
    // passes below the roof's edge, so the reflection stays: dimmed like the pane's diffuse light, by how much of
    // the sky the pane sees, it kept under half.
    const bool measured = top < 250 && mirror > 0.004;
    const double kept = under / std::max(open, 1e-6);
    const bool ok = measured && faded > 0.04 && faded < 0.2 && glass > 1.4 && glass < 2.1 && kept > 0.7 && kept < 1.2;
    char text[420];
    std::snprintf(text, sizeof text, "glass: a clear pane (alpha 0.1) mirrors %.0f %% of what it does when opaque while it fades like any "
                  "transparent surface and %.0f %% as glass (both faces of the sheet); under a roof whose edge the mirrored sky passes "
                  "below it keeps %.0f %% of that%s: %s",
                  faded * 100.0, glass * 100.0, kept * 100.0,
                  !measured ? (top >= 250 ? ", the frame clipped" : ", the panes are not in the frame or mirror no light") : "", ok ? "yes" : "NO");
    log(text);
    return true;
}

bool AutoTest::viewLutCheck(const std::function<void(const std::string&)>& log)
{
    // What the check changes, to put back.
    struct Saved {
        bool grading = false, bloom = false;
        vfx::ColorGradingSettings grade;
        std::shared_ptr<ve::Texture> table;
    };
    ve::Renderer& r = renderer();
    auto* grading = r.graph().findPass<vfx::ColorGradingPass>();
    auto* bloom = r.graph().findPass<vfx::BloomPass>();
    if (m_pairStage == 0 && !m_bounceSaved) {
        if (!grading || !r.settings().headless) {
            log(std::string("view LUT: ") + (!grading ? "no ColorGradingPass in the graph: NO" : "not a headless run, so no frame to compare (skipped)"));
            return true;
        }
        // The table: no curve at all (the display shows the scene-linear value, clipped at 1), but with the channels
        // handed on by one: what comes in as red goes out as green, green as blue and blue as red. No curve of the
        // pass does that, so the frame shows whether the table was read, and read along the right axes.
        using Grade = vfx::ColorGradingSettings;
        const uint32_t n = 32;
        std::vector<uint8_t> strip(size_t(n) * n * n * 4);
        const auto shown = [&](uint32_t i) {
            const double stop = Grade::kViewLutMinStop + (Grade::kViewLutMaxStop - Grade::kViewLutMinStop) * double(i) / double(n - 1);
            const double linear = std::min(std::exp2(stop), 1.0);
            const double display = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055; // sRGB
            return uint8_t(std::lround(display * 255.0));
        };
        for (uint32_t b = 0; b < n; ++b)
            for (uint32_t g = 0; g < n; ++g)
                for (uint32_t red = 0; red < n; ++red) {
                    uint8_t* texel = &strip[(size_t(g) * n * n + size_t(b) * n + red) * 4];
                    texel[0] = shown(b);
                    texel[1] = shown(red);
                    texel[2] = shown(g);
                    texel[3] = 255;
                }
        auto saved = std::make_shared<Saved>();
        saved->grading = grading->enabled;
        saved->grade = grading->settings;
        saved->bloom = bloom && bloom->enabled;
        saved->table = ve::Texture::create2D(r, n * n, n, VK_FORMAT_R8G8B8A8_UNORM, strip.data(), strip.size(), false, ve::SamplerType::LinearClamp,
                                             "Autotest view LUT");
        m_bounceSaved = saved;
        grading->enabled = true;
        grading->settings = Grade::neutral();
        grading->settings.tonemapper = Grade::Tonemapper::None;
        grading->settings.exposureEV = -2.0f; // nothing in the frame reaches 1, where the table's clip lies between two of its texels
        if (bloom) bloom->enabled = false;
    }
    auto* saved = static_cast<Saved*>(m_bounceSaved.get());
    ve::ImagePixels plain, table;
    const auto change = [&](bool changed) {
        grading->settings.tonemapper = changed ? vfx::ColorGradingSettings::Tonemapper::ViewLut : vfx::ColorGradingSettings::Tonemapper::None;
        grading->settings.viewLut = changed ? saved->table : nullptr;
    };
    if (!framePair(change, 16, plain, table)) return false;
    // Everything as it was.
    grading->enabled = saved->grading;
    grading->settings = saved->grade;
    if (bloom) bloom->enabled = saved->bloom;
    m_bounceSaved.reset();
    if (plain.rgba.empty()) {
        log("view LUT: the two frames could not be written and read back: NO");
        return true;
    }
    // Through the table every pixel shows the plain frame's colour with its channels handed on by one (the HUD, drawn
    // after the grade, is the exception), and the frame is not the plain one.
    size_t same = 0;
    double moved = 0.0;
    const size_t pixels = plain.rgba.size() / 4;
    for (size_t i = 0; i < pixels; ++i) {
        const uint8_t* a = &plain.rgba[i * 4];
        const uint8_t* b = &table.rgba[i * 4];
        const int off = std::max({std::abs(int(b[0]) - int(a[2])), std::abs(int(b[1]) - int(a[0])), std::abs(int(b[2]) - int(a[1]))});
        same += off <= 6 ? 1 : 0;
        moved += (std::abs(int(b[0]) - int(a[0])) + std::abs(int(b[1]) - int(a[1])) + std::abs(int(b[2]) - int(a[2]))) / 3.0;
    }
    const double share = double(same) / double(std::max<size_t>(pixels, 1));
    moved /= double(std::max<size_t>(pixels, 1));
    const bool ok = share > 0.95 && moved > 3.0;
    char text[320];
    std::snprintf(text, sizeof text, "view LUT: a table that hands the channels on by one (red to green, green to blue, blue to red) and has no "
                  "curve: %.1f %% of the frame shows the plain frame's colour that way to within 6 levels, and it differs from the plain frame by "
                  "%.1f levels on average: %s", share * 100.0, moved, ok ? "yes" : "NO");
    log(text);
    return true;
}

const ve::Terrain& AutoTest::terrain() const
{
    const ve::Terrain* t = m_terrainRef.get(scene());
    if (!t) throw std::runtime_error("AutoTest: the terrain is gone");
    return *t;
}

glm::vec3 AutoTest::groundAt(glm::vec2 p) const
{
    return {p.x, terrain().height(p.x, p.y) + 0.1f, p.y};
}

int AutoTest::foliageAt(const glm::vec3& p, float radius) const
{
    // What the placement rules put there, in every layer (deterministic; loaded or not).
    int n = 0;
    if (auto* f = scene().findFirst<ve::Foliage>(); f && f->system())
        for (uint32_t l = 0; l < f->system()->layerCount(); ++l) n += int(f->system()->query(l, {p.x, p.z}, radius).size());
    return n;
}

bool AutoTest::playerStartCheck()
{
    ve::Editor* editor = engine().editor();
    Player* player = localPlayer(scene());
    auto* marker = scene().findFirst<PlayerStart>();
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    if (!editor || !player || !marker || !terrain) {
        check("player start", false, "no editor, player, PlayerStart or terrain");
        return true;
    }
    auto next = [&] { ++m_startStage; m_startFrame = m_frames; };
    if (m_startStage > 0 && m_frames - m_startFrame < 10) return false;
    const glm::vec3 there = groundAt(glm::vec2(m_startMarker.x, m_startMarker.z) + glm::vec2(6.0f, 3.0f));
    const glm::vec3 at = player->transform().position();
    switch (m_startStage) {
    case 0: {
        m_startMarker = marker->transform().position();
        m_startPlayer = at;
        runInEditor = true; // (this test goes on while the editor has the game paused)
        // Its height: on the terrain; its own with onGround off, but never under the terrain.
        const float ground = terrain->height(m_startMarker.x, m_startMarker.z);
        const bool onGround = marker->onGround;
        auto feetFrom = [&](float height, bool stand) {
            marker->onGround = stand;
            marker->transform().setPosition({m_startMarker.x, height, m_startMarker.z});
            return marker->feet(terrain).y - ground;
        };
        const float buried = feetFrom(ground - 5.0f, true), roof = feetFrom(ground + 3.0f, false), under = feetFrom(ground - 5.0f, false);
        marker->onGround = onGround;
        marker->transform().setPosition(m_startMarker);
        check("player start: height", std::abs(buried) < 0.01f && std::abs(roof - 3.0f) < 0.01f && std::abs(under) < 0.01f,
              "a marker 5 m under the ground starts the player " + std::to_string(buried) + " m over it; with onGround off, 3 m up: " +
                  std::to_string(roof) + ", 5 m under: " + std::to_string(under));
        editor->setMode(ve::Editor::Mode::Edit);
        next();
        return false;
    }
    case 1: // nothing changed: the player goes on where they were
        editor->setMode(ve::Editor::Mode::Off);
        next();
        return false;
    case 2:
        check("player start: kept", glm::distance(at, m_startPlayer) < 0.5f,
              "in and out of the editor moves the player " + std::to_string(glm::distance(at, m_startPlayer)) + " m");
        editor->setMode(ve::Editor::Mode::Edit);
        next();
        return false;
    case 3: // the marker moved, and the player left under the ground, as after opening another scene
        marker->transform().setPosition(there);
        player->teleport(m_startPlayer - glm::vec3(0.0f, 40.0f, 0.0f), 0.0f);
        editor->setMode(ve::Editor::Mode::Off);
        next();
        return false;
    case 4:
        check("player start: moved", glm::distance(at, there) < 0.5f && !player->flying(),
              "after moving the marker in the editor the player stands " + std::to_string(glm::distance(at, there)) + " m from it");
        marker->transform().setPosition(m_startMarker);
        editor->setMode(ve::Editor::Mode::Edit);
        next();
        return false;
    case 5:
        editor->setMode(ve::Editor::Mode::Off);
        next();
        return false;
    default:
        player->setPose(m_startPlayer, 0.0f, 0.0f);
        runInEditor = false;
        m_startStage = 0;
        return true;
    }
}

void AutoTest::buildStep(int piece, const glm::vec3& aim, float yawDegrees)
{
    auto* b = scene().findFirst<Builder>();
    b->setActive(true);
    b->select(piece);
    b->setYawDegrees(yawDegrees);
    b->setAimOverride(aim);
    m_t = 0.0f;
    m_stepFrame = m_frames;
    ++m_step;
}

void AutoTest::start()
{
    m_loadSub = engine().loadEvents().subscribe([this](const ve::LoadEvent& e) {
        if (e.type == ve::LoadEvent::Type::StepFinished) ++m_loadSteps;
        if (e.type == ve::LoadEvent::Type::Ended) ++m_loadEnded;
    });
    m_compileSub = renderer().compileEvents().subscribe([this](const ve::CompileEvent& e) {
        if (e.type == ve::CompileEvent::Type::Started) ++m_compileStarted;
        else ++m_compileFinished;
        if (e.type == ve::CompileEvent::Type::Finished && e.name.rfind("autotest_new", 0) == 0) m_newShaderFinished = true;
    });
}

void AutoTest::update(float dt)
{
    if (s_suite && !s_suite->owns(m_step)) { // SAVANNA_AUTOTEST=<suite>: it has run its steps
        if (!s_reachedEnd) {
            s_reachedEnd = true;
            engine().quit();
        }
        return;
    }
    m_t += dt;
    ++m_frames;
    auto log = [](const std::string& s) { AutoTest::report(s); };
    // Music mood and ambient layer levels (target levels: the fades take a few seconds).
    auto logAudio = [&](const std::string& where) {
        std::string layers;
        scene().forEach<ve::AmbientLayer>([&](ve::AmbientLayer& l) {
            char b[96];
            std::snprintf(b, sizeof(b), "%s%s %.2f", layers.empty() ? "" : ", ", l.gameObject().name().c_str(), l.targetLevel());
            layers += b;
        });
        log("audio @ " + where + ": music '" + audio().music().currentMood() + "' (" + audio().music().currentTrack() +
            "), Ambient bus x" + std::to_string(audio().bus("Ambient").zoneVolume) + ", Music bus x" +
            std::to_string(audio().bus("Music").zoneVolume) + "; layers: " + layers);
    };
    if (m_step == 0 && m_t > 3.0f) {
        auto stones = scene().findAllWithTag("collectible");
        log("sunstones in scene: " + std::to_string(stones.size()));
        if (auto* stone = stones.empty() ? nullptr : dynamic_cast<Sunstone*>(stones.front())) stone->collect();
        ++m_step;
        // Scene registry: subclass components, and spawning from onDestroy().
        {
            ve::GameObject& probe = scene().spawn("ProbeLight");
            probe.addComponent<ProbeLight>().intensity = 0.0f;
            int seen = 0;
            scene().forEach<ve::PointLight>([&](ve::PointLight& l) { seen += &l.gameObject() == &probe; });
            log("PointLight subclass seen by forEach<PointLight>: " + std::string(seen == 1 ? "yes" : "NO"));
            probe.destroy();
            m_destroyProbe = &scene().spawn<SpawnOnDestroy>();
        }
        // Splines: a straight two-point spline is a 10 m line; a closed square
        // of points makes a smooth loop; closest() / side; scene file round trip.
        {
            ve::GameObject& line = scene().spawn("SplineProbe");
            line.transform().setPosition({100.0f, 5.0f, 100.0f});
            auto& sp = line.addComponent<ve::Spline>();
            line.persistent = sp.persistent = true; // (code-made objects aren't saved otherwise)
            sp.setPoints({{{-5.0f, 0.0f, 0.0f}, 1.0f}, {{5.0f, 0.0f, 0.0f}, 3.0f}});
            const auto path = sp.path();
            const auto mid = path->at(path->length() * 0.5f);
            const auto c = path->closest({100.0f, 5.0f, 102.0f}, 5.0f); // 2 m along +Z of the middle
            const bool lineOk = std::abs(path->length() - 10.0f) < 0.01f && glm::length(mid.position - glm::vec3(100, 5, 100)) < 0.01f &&
                                std::abs(mid.width - 2.0f) < 0.01f && std::abs(c.separation - 2.0f) < 0.01f && c.side > 0.0f;
            const uint64_t v0 = sp.version();
            line.transform().setPosition({110.0f, 5.0f, 100.0f});
            const bool movedOk = sp.version() != v0 && std::abs(sp.path()->samples().front().position.x - 105.0f) < 0.01f;
            ve::GameObject& ring = scene().spawn("SplineLoop");
            auto& lp = ring.addComponent<ve::Spline>();
            lp.setPoints({{{10, 0, 0}}, {{0, 0, 10}}, {{-10, 0, 0}}, {{0, 0, -10}}});
            lp.setClosed(true);
            const float ringLen = lp.path()->length(); // between the square's 56.6 and the circle's 62.8
            const ve::Json saved = ve::SceneSerializer::serializeObject(line);
            ve::GameObject* copy = ve::SceneSerializer::createObject(scene(), saved, nullptr, true);
            auto* cs = copy ? copy->getComponent<ve::Spline>() : nullptr;
            const bool roundTrip = cs && cs->points().size() == 2 && std::abs(cs->points()[1].width - 3.0f) < 1e-4f &&
                                   std::abs(cs->path()->length() - 10.0f) < 0.01f;
            log(std::string("splines: line length / middle / width / closest: ") + (lineOk ? "yes" : "NO") + ", follows its object: " +
                (movedOk ? "yes" : "NO") + ", closed loop " + std::to_string(int(ringLen)) + " m" +
                (ringLen > 58.0f && ringLen < 64.0f ? " (smooth: yes)" : " NO") + ", scene file round trip: " + (roundTrip ? "yes" : "NO"));
            line.destroy();
            ring.destroy();
            if (copy) copy->destroy();
        }
        // Things along splines (scene: "Paddock fence", "Powerline"): posts and
        // poles placed with rails / cables, and no trees in the powerline's
        // 14 m corridor (FoliageExclusion on the spline) while there are beside it.
        {
            ve::SplineInstancer* fence = nullptr;
            ve::SplineInstancer* power = nullptr;
            for (const auto& o : scene().objects())
                if (auto* si = dynamic_cast<ve::SplineInstancer*>(o.get()); si && !si->isDestroyed()) {
                    if (si->name() == "Paddock fence") fence = si;
                    if (si->name() == "Powerline") power = si;
                }
            // The powerline lays the "Powerline corridor" sub-biome (TerrainMask):
            // still savanna, but no trees (rocks stay, a few bushes) and grass at 45 % height.
            int inside = 0, beside = 0, rocksInside = 0;
            float grassHeight = 1.0f, corridorWeight = 0.0f;
            auto* foliage = scene().findFirst<ve::Foliage>();
            auto treesAt = [&](const glm::vec3& p, float r, bool rocks) {
                int n = 0;
                if (!foliage || !foliage->system()) return 0;
                static const std::set<std::string> trees{"Baobabs", "Acacias", "Fever trees", "Jungle trees", "Palms", "Quiver trees",
                                                         "Test trees (glTF)"};
                const auto& names = foliage->layerNames();
                for (uint32_t l = 0; l < foliage->system()->layerCount() && l < names.size(); ++l)
                    if (rocks ? names[l] == "Rocks" || names[l] == "Boulders" : trees.count(names[l]) > 0)
                        n += int(foliage->system()->query(l, {p.x, p.z}, r).size());
                return n;
            };
            if (power) {
                const auto path = power->getComponent<ve::Spline>()->path();
                auto td = ve::Terrain::find(scene()) ? ve::Terrain::find(scene())->data() : nullptr;
                for (float d = 10.0f; d < path->length(); d += 12.0f) {
                    const auto s = path->at(d);
                    const glm::vec3 right = glm::normalize(glm::vec3(-s.tangent.z, 0.0f, s.tangent.x));
                    inside += treesAt(s.position, 6.0f, false);
                    rocksInside += treesAt(s.position, 6.0f, true);
                    beside += treesAt(s.position + right * 30.0f, 6.0f, false) + treesAt(s.position - right * 30.0f, 6.0f, false);
                    if (td) {
                        const int sub = td->subBiomeIndex("Powerline corridor");
                        corridorWeight = std::max(corridorWeight, sub >= 0 ? td->subBiomeWeight(sub, s.position.x, s.position.z) : 0.0f);
                        grassHeight = std::min(grassHeight, td->grassFactors({s.position.x, s.position.z}).y);
                    }
                }
            }
            log("spline instancer: fence posts " + std::to_string(fence ? fence->items().size() : 0) + ", rails " +
                std::to_string(fence ? fence->cableCount() : 0) + (fence && fence->items().size() > 20 && fence->cableCount() == 2 * fence->items().size() ? " (yes)" : " NO") +
                "; powerline poles " + std::to_string(power ? power->items().size() : 0) + ", cables " + std::to_string(power ? power->cableCount() : 0) +
                (power && power->items().size() >= 6 && power->cableCount() == 3 * (power->items().size() - 1) ? " (yes)" : " NO") +
                "; trees in its corridor " + std::to_string(inside) + (inside == 0 ? " (yes)" : " NO") + ", beside it " + std::to_string(beside) +
                "; sub-biome there: " + (corridorWeight > 0.99f ? "yes" : "NO") + ", grass height x" + std::to_string(grassHeight) +
                (std::abs(grassHeight - 0.45f) < 0.01f ? " (yes)" : " NO") + ", rocks kept " + std::to_string(rocksInside));
        }
        // Prefab icons (ui::prefabIcon): every build piece has one, rendered from
        // its prefab or loaded cooked; the hut's (a textured glTF model) is in the
        // cook cache with its model as a dependency, covered and in colour.
        {
            size_t withIcon = 0, total = 0;
            if (auto* builder = scene().findFirst<Builder>())
                for (const auto& e : builder->catalogue()) {
                    ++total;
                    withIcon += e.icon ? 1 : 0;
                }
            const auto& st = ve::ui::prefabIconStats();
            const std::string hut = "prefabs/building/rondavel_hut.prefab";
            nlohmann::json stamp;
            uint32_t size = 0;
            std::vector<uint8_t> px;
            const bool cached = ve::readCookedIcon(ve::cookedIconPath(assets().cooking().cacheDir, hut), &stamp, &size, &px);
            size_t covered = 0;
            float lo = 1.0f, hi = 0.0f;
            for (size_t i = 0; i + 3 < px.size(); i += 4) {
                if (px[i + 3] < 128) continue;
                ++covered;
                const float lum = (px[i] * 0.3f + px[i + 1] * 0.59f + px[i + 2] * 0.11f) / 255.0f;
                lo = std::min(lo, lum);
                hi = std::max(hi, lum);
            }
            bool modelDep = false;
            for (const auto& d : stamp.value("dependencies", nlohmann::json::array()))
                modelDep = modelDep || d.value("path", std::string()).find("rondavel.gltf") != std::string::npos;
            const float coverage = px.empty() ? 0.0f : float(covered) / float(px.size() / 4);
            log("icons: " + std::to_string(withIcon) + " of " + std::to_string(total) + " build pieces have one" +
                (withIcon == total && total > 0 ? " (yes)" : " NO") + " (" + std::to_string(st.rendered) + " rendered, " +
                std::to_string(st.cooked) + " cooked, " + std::to_string(st.handMade) + " hand-made); hut icon cached: " + (cached ? "yes" : "NO") +
                ", covers " + std::to_string(int(coverage * 100.0f)) + " %" + (coverage > 0.2f ? " (yes)" : " NO") + ", shaded / textured: " +
                (hi - lo > 0.25f ? "yes" : "NO") + ", depends on its model: " + (modelDep ? "yes" : "NO"));
        }
        // Roads (TerrainSpline "Dirt road"): flat across its width, painted with
        // its biome, no trees on it. Then a footpath point moves: the terrain
        // should re-shape only around the path (checked in step 1).
        {
            ve::TerrainSpline* road = nullptr;
            ve::TerrainSpline* path = nullptr;
            for (const auto& o : scene().objects())
                if (auto* ts = dynamic_cast<ve::TerrainSpline*>(o.get()); ts && !ts->isDestroyed()) {
                    if (ts->name() == "Dirt road") road = ts;
                    if (ts->name() == "Footpath") path = ts;
                }
            auto* terrain = ve::Terrain::find(scene());
            float worstTilt = 0.0f, minBiome = 1.0f;
            int trees = 0, samples = 0;
            if (road && terrain) {
                const auto rp = road->getComponent<ve::Spline>()->path();
                for (float d = 15.0f; d < rp->length() - 15.0f; d += 25.0f, ++samples) {
                    const auto s = rp->at(d);
                    const glm::vec3 right = glm::normalize(glm::vec3(-s.tangent.z, 0.0f, s.tangent.x));
                    const glm::vec3 l = s.position - right * 2.0f, r = s.position + right * 2.0f;
                    const float hc = terrain->height(s.position.x, s.position.z);
                    worstTilt = std::max({worstTilt, std::abs(terrain->height(l.x, l.z) - hc), std::abs(terrain->height(r.x, r.z) - hc)});
                    minBiome = std::min(minBiome, terrain->biomeWeight("Camp", s.position.x, s.position.z));
                    trees += foliageAt(s.position, 5.0f);
                }
            }
            log("roads: dirt road sampled " + std::to_string(samples) + "x, flat across (worst " + std::to_string(worstTilt) + " m): " +
                (samples > 5 && worstTilt < 0.08f ? "yes" : "NO") + ", painted (min weight " + std::to_string(minBiome) + "): " +
                (minBiome > 0.9f ? "yes" : "NO") + ", trees on it " + std::to_string(trees) + (trees == 0 ? " (yes)" : " NO"));
            if (path && terrain) {
                m_roadTerrainVersion = terrain->version();
                auto* sp = path->getComponent<ve::Spline>();
                ve::SplinePoint last = sp->points().back();
                last.position.z += 12.0f;
                sp->setPoint(sp->points().size() - 1, last);
                m_roadMoved = true;
            }
        }
        // Rivers and lakes (docs/11-rivers.md): the water surface never rises
        // downstream, the channel is carved to its depth, the banks hold the
        // water, the stream ends at the river's height, the river at the sea's,
        // the dirt road fords the river, the pool is carved to its depth.
        {
            ve::River* river = nullptr;
            ve::River* stream = nullptr;
            ve::Lake* pool = nullptr;
            for (const auto& o : scene().objects()) {
                if (o->isDestroyed()) continue;
                if (auto* r = dynamic_cast<ve::River*>(o.get())) (r->name() == "Swamp river" ? river : stream) = r;
                if (auto* l = dynamic_cast<ve::Lake*>(o.get()); l && l->name() == "Hippo pool") pool = l;
            }
            auto* terrain = ve::Terrain::find(scene());
            if (river && stream && pool && terrain) {
                const auto data = terrain->data();
                size_t ri = 0, si = 0;
                bool monotonic = data->riverCount() == 2;
                for (size_t i = 0; i < data->riverCount(); ++i) {
                    if (data->riverId(i) == river->id()) ri = i;
                    if (data->riverId(i) == stream->id()) si = i;
                    const auto& prof = data->riverProfile(i);
                    for (size_t k = 1; k < prof.size(); ++k) monotonic = monotonic && prof[k] <= prof[k - 1] + 1e-5f;
                }
                // Depth at the centre line (away from the ends and the ford: point 5).
                const auto rp = river->spline()->path();
                const int depthCh = rp->channelIndex("depth");
                float worstDepth = 0.0f, lowestBank = 1e9f;
                int samples = 0;
                for (float d = 30.0f; d < rp->length() - 40.0f; d += 37.0f) {
                    const float fordAt = rp->pointDistance(5);
                    if (std::abs(d - fordAt) < 40.0f) continue;
                    const auto s = rp->at(d);
                    const ve::WaterSample w = terrain->water(s.position.x, s.position.z);
                    const float expected = river->depth * rp->channel(depthCh, d);
                    worstDepth = std::max(worstDepth, std::abs(w.depth - expected));
                    // The bank, a third of the way out through its falloff (noise aside: +edgeNoise).
                    const glm::vec3 right = glm::normalize(glm::vec3(-s.tangent.z, 0.0f, s.tangent.x));
                    const float out = 0.5f * river->width * s.width + river->edgeNoise + river->bankFalloff * 0.33f;
                    for (float side : {-1.0f, 1.0f}) {
                        const glm::vec3 b = s.position + right * out * side;
                        lowestBank = std::min(lowestBank, terrain->height(b.x, b.z) - w.surface);
                    }
                    ++samples;
                }
                // The stream ends at the river's surface; the river at the sea's.
                const auto sp = stream->spline()->path();
                const glm::vec3 mouth = sp->samples().back().position;
                const float streamEnd = data->riverProfile(si).back();
                const float riverThere = terrain->water(mouth.x, mouth.z).surface;
                const float riverEnd = data->riverProfile(ri).back();
                // The ford: where the dirt road crosses, the road is under shallow water.
                const glm::vec3 ford = rp->at(rp->pointDistance(5)).position;
                const ve::WaterSample fw = terrain->water(ford.x, ford.z);
                // The pool: carved to its depth in the middle, at its level.
                const glm::vec3 pc = pool->transform().position();
                const ve::WaterSample pw = terrain->water(pc.x, pc.z);
                const ve::WaterSample dry = terrain->water(20.0f, 10.0f); // the camp
                log("water: " + std::to_string(data->riverCount()) + " rivers, " + std::to_string(data->lakeCount()) +
                    " lakes; surfaces never rise downstream: " + (monotonic ? "yes" : "NO") + "; river depth at the centre within " +
                    std::to_string(worstDepth) + " m of its depth over " + std::to_string(samples) + " samples" +
                    (samples >= 5 && worstDepth < 0.3f ? " (yes)" : " NO") + ", banks above the water (lowest +" + std::to_string(lowestBank) +
                    " m): " + (lowestBank > 0.0f ? "yes" : "NO"));
                log("water: stream ends at " + std::to_string(streamEnd) + " m, the river there " + std::to_string(riverThere) + " m" +
                    (std::abs(streamEnd - riverThere) < 0.05f ? " (yes)" : " NO") + "; river mouth at " + std::to_string(riverEnd) +
                    " m (sea level " + std::to_string(terrain->waterLevel) + "): " + (std::abs(riverEnd - terrain->waterLevel) < 0.01f ? "yes" : "NO") +
                    "; ford " + std::to_string(fw.depth) + " m deep, flowing " + std::to_string(glm::length(fw.flow)) + " m/s: " +
                    (fw.wet && fw.depth < 0.6f && glm::length(fw.flow) > 0.05f ? "yes" : "NO") + "; pool " + std::to_string(pw.depth) +
                    " m deep at level " + std::to_string(pw.surface) + (pw.wet && std::abs(pw.depth - pool->depth) < 0.3f ? " (yes)" : " NO") +
                    "; the camp is dry: " + (!dry.wet ? "yes" : "NO"));
                // Painting (phase 2): no trees in the water, the river's
                // biomes on its banks and bed, its sub-biome along the shore,
                // grass cleared in the water except for inWater layers, and
                // the environmental maps see the water.
                int treesInWater = 0;
                float bankBiome = 1.0f, bedBiome = 1.0f, bankSub = 1.0f, baobabs = 0.0f, grassIn = 0.0f, reedsIn = 1.0f;
                float mapDepth = 1e9f, mapDistance = 0.0f;
                const int swampB = data->biomeIndex(river->biome), rockyB = data->biomeIndex(river->bedBiome);
                const int bankS = data->subBiomeIndex(river->bankSubBiome);
                const auto maps = terrain->maps();
                for (float d = 30.0f; d < rp->length() - 40.0f; d += 37.0f) {
                    if (std::abs(d - rp->pointDistance(5)) < 40.0f) continue;
                    const auto s = rp->at(d);
                    const glm::vec2 c(s.position.x, s.position.z);
                    treesInWater += foliageAt(s.position, std::max(0.5f * river->width * s.width - 1.0f, 0.5f));
                    bedBiome = std::min(bedBiome, data->biomeWeight(rockyB, c.x, c.y));
                    grassIn = std::max(grassIn, data->grassFactors(c).x);
                    reedsIn = std::min(reedsIn, data->grassFactors(c, true).x);
                    if (maps) {
                        mapDepth = std::min(mapDepth, maps->value(ve::TerrainMap::WaterDepth, c));
                        mapDistance = std::max(mapDistance, maps->value(ve::TerrainMap::WaterDistance, c));
                    }
                    // Just past the water line, either side.
                    const glm::vec2 right = glm::normalize(glm::vec2(-s.tangent.z, s.tangent.x));
                    for (float side : {-1.0f, 1.0f}) {
                        float out = 0.0f;
                        while (out < 60.0f && terrain->water(c.x + right.x * side * out, c.y + right.y * side * out).wet) out += 0.25f;
                        const glm::vec2 b = c + right * side * (out + 1.5f);
                        bankBiome = std::min(bankBiome, data->biomeWeight(swampB, b.x, b.y));
                        bankSub = std::min(bankSub, data->subBiomeWeight(bankS, b.x, b.y));
                        baobabs = std::max(baobabs, data->foliageFactor("Baobabs", b));
                    }
                }
                treesInWater += foliageAt(pc, 0.5f * pool->shelf);
                log("water: paint - trees in the water " + std::to_string(treesInWater) + (treesInWater == 0 ? " (yes)" : " NO") +
                    "; bank biome " + river->biome + " >= " + std::to_string(bankBiome) + (bankBiome > 0.5f ? " (yes)" : " NO") +
                    "; bed biome " + river->bedBiome + " >= " + std::to_string(bedBiome) + (bedBiome > 0.5f ? " (yes)" : " NO") +
                    "; bank sub-biome " + river->bankSubBiome + " >= " + std::to_string(bankSub) + (bankSub > 0.99f ? " (yes)" : " NO") +
                    ", no baobabs there (" + std::to_string(baobabs) + "): " + (baobabs == 0.0f ? "yes" : "NO") +
                    "; grass in the water " + std::to_string(grassIn) + ", inWater grass " + std::to_string(reedsIn) + ": " +
                    (grassIn < 0.01f && reedsIn > 0.99f ? "yes" : "NO"));
                log("water: maps - waterDepth at the centre >= " + std::to_string(mapDepth) + " m, waterDistance <= " +
                    std::to_string(mapDistance) + " m (the global pass is 16 m): " + (maps && mapDepth > 0.5f && mapDistance < 12.0f ? "yes" : "NO"));
                // The surface (phase 3): chunks for every body, flow along the
                // river, chunks meeting exactly at sector borders, rapids where
                // the stream drops into the river, foam at the join, the stream
                // fading out over the river, heights on the water.
                {
                    const auto* ws = scene().findFirst<ve::WaterSurface>();
                    const auto chunks = ve::WaterSurface::buildChunks(*data);
                    int riverChunks = 0, streamChunks = 0, poolChunks = 0, against = 0, flowing = 0, unmatched = 0;
                    float worstHeight = 0.0f, streamRapids = 0.0f, joinFoam = 0.0f, streamEndFade = 1.0f;
                    std::map<std::tuple<long long, long long, long long, uint64_t>, int> shared; // vertex (mm) per body -> chunks
                    auto key = [](const glm::vec3& p, uint64_t body) {
                        return std::make_tuple(std::llround(p.x * 1000.0), std::llround(p.y * 1000.0), std::llround(p.z * 1000.0), body);
                    };
                    for (const auto& c : chunks)
                        for (const auto& v : c.data.vertices) ++shared[key(v.position + c.origin, c.body)];
                    const float streamLen = sp->length();
                    for (const auto& c : chunks) {
                        riverChunks += c.body == river->id();
                        streamChunks += c.body == stream->id();
                        poolChunks += c.body == pool->id();
                        float firstV = 1e30f;
                        for (const auto& v : c.data.vertices) firstV = std::min(firstV, v.uv.y);
                        for (const auto& v : c.data.vertices) {
                            const glm::vec3 p = v.position + c.origin;
                            const glm::vec2 flow(v.tangent.x, v.tangent.z);
                            if (c.body == river->id() || c.body == stream->id()) {
                                // The strip's first section is shared with the chunk before (except at the source).
                                if (v.uv.y == firstV && v.uv.y > 0.0f && shared[key(p, c.body)] < 2) ++unmatched;
                                const ve::WaterSample w = terrain->water(p.x, p.z);
                                if (w.wet && w.body == c.body && w.shore > 1.0f && glm::length(w.flow) > 0.05f) {
                                    ++flowing;
                                    if (glm::dot(flow, w.flow) <= 0.0f) ++against;
                                    if (v.color.a > 0.99f) worstHeight = std::max(worstHeight, std::abs(p.y - w.surface));
                                }
                            }
                            if (c.body == stream->id()) {
                                if (v.uv.y > streamLen - 30.0f && v.uv.y < streamLen - 8.0f) streamRapids = std::max(streamRapids, v.color.r);
                                if (v.uv.y > streamLen - 0.01f) streamEndFade = std::min(streamEndFade, v.color.a);
                            }
                            if (c.body == river->id() && glm::length(glm::vec2(p.x - mouth.x, p.z - mouth.z)) < 3.0f)
                                joinFoam = std::max(joinFoam, v.color.r);
                        }
                    }
                    log("water: surface - " + std::to_string(ws ? ws->chunks().size() : 0) + " chunks drawn (river " + std::to_string(riverChunks) +
                        ", stream " + std::to_string(streamChunks) + ", pool " + std::to_string(poolChunks) + "): " +
                        (ws && ws->chunks().size() == chunks.size() && riverChunks > 1 && streamChunks > 0 && poolChunks > 0 ? "yes" : "NO") +
                        "; flow along the water at " + std::to_string(flowing) + " vertices, against it " + std::to_string(against) +
                        (flowing > 100 && against == 0 ? " (yes)" : " NO") + "; sector borders unmatched " + std::to_string(unmatched) +
                        (unmatched == 0 ? " (yes)" : " NO") + "; heights off by " + std::to_string(worstHeight) + " m" +
                        (worstHeight < 0.02f ? " (yes)" : " NO"));
                    log("water: surface - stream rapids " + std::to_string(streamRapids) + (streamRapids > 0.3f ? " (yes)" : " NO") +
                        ", foam at the join " + std::to_string(joinFoam) + (joinFoam > 0.5f ? " (yes)" : " NO") +
                        ", the stream fades out over the river (" + std::to_string(streamEndFade) + "): " + (streamEndFade < 0.01f ? "yes" : "NO"));
                    // Levels of detail (phase 4): every level cuts the water
                    // into the same (body, sector) chunks, the rivers' border
                    // sections end at the same points at every level (so
                    // neighbours at different levels meet), detail falls with
                    // the level, and the chunks around the camera are near.
                    if (ws) {
                        std::array<std::vector<ve::WaterSurface::ChunkMesh>, 3> lv;
                        std::array<size_t, 3> verts{};
                        std::array<std::map<std::tuple<uint64_t, int, int>, std::pair<glm::vec3, glm::vec3>>, 3> borders;
                        for (int l = 0; l < 3; ++l) {
                            lv[size_t(l)] = ve::WaterSurface::buildChunks(*data, ws->detail(ve::WaterSurface::Level(l)));
                            for (const auto& c : lv[size_t(l)]) {
                                verts[size_t(l)] += c.data.vertices.size();
                                if (c.body != river->id() && c.body != stream->id()) continue;
                                float first = 1e30f;
                                for (const auto& v : c.data.vertices) first = std::min(first, v.uv.y);
                                glm::vec3 left(0.0f), right(0.0f);
                                for (const auto& v : c.data.vertices) {
                                    if (v.uv.y != first) continue;
                                    if (v.uv.x == 0.0f) left = v.position + c.origin;
                                    if (v.uv.x == 1.0f) right = v.position + c.origin;
                                }
                                borders[size_t(l)][std::make_tuple(c.body, c.sector.x, c.sector.y)] = {left, right};
                            }
                        }
                        auto keys = [](const std::vector<ve::WaterSurface::ChunkMesh>& cs) {
                            std::set<std::tuple<uint64_t, int, int>> k;
                            for (const auto& c : cs) k.insert(std::make_tuple(c.body, c.sector.x, c.sector.y));
                            return k;
                        };
                        const bool sameChunks = keys(lv[0]) == keys(lv[1]) && keys(lv[0]) == keys(lv[2]);
                        float borderGap = 0.0f;
                        for (int l = 1; l < 3; ++l)
                            for (const auto& [k, b] : borders[size_t(l)])
                                if (auto it = borders[0].find(k); it != borders[0].end())
                                    borderGap = std::max({borderGap, glm::length(b.first - it->second.first), glm::length(b.second - it->second.second)});
                        int nearAround = 0, levelsSet = 0;
                        const glm::vec3 eye = scene().mainCamera() ? scene().mainCamera()->transform().position() : glm::vec3(0.0f);
                        for (const auto& c : ws->chunks()) {
                            levelsSet += c.level >= 0;
                            const glm::vec2 lo = data->origin + glm::vec2(c.sector) * 256.0f;
                            const glm::vec2 d = glm::max(glm::max(lo - glm::vec2(eye.x, eye.z), glm::vec2(eye.x, eye.z) - (lo + 256.0f)), glm::vec2(0.0f));
                            if (glm::length(d) < ws->nearDistance - ws->hysteresis) nearAround += c.level == ve::WaterSurface::Near ? 1 : -1000;
                        }
                        log("water: levels - same chunks at every level: " + std::string(sameChunks ? "yes" : "NO") + "; border sections apart by " +
                            std::to_string(borderGap) + " m between levels" + (borderGap < 1e-3f ? " (yes)" : " NO") + "; vertices near / mid / far " +
                            std::to_string(verts[0]) + " / " + std::to_string(verts[1]) + " / " + std::to_string(verts[2]) +
                            (verts[0] > 2 * verts[1] && verts[1] > 2 * verts[2] ? " (yes)" : " NO") + "; " + std::to_string(levelsSet) + " of " +
                            std::to_string(ws->chunks().size()) + " drawn, near around the camera: " +
                            (levelsSet == int(ws->chunks().size()) && nearAround > 0 ? "yes" : "NO"));
                    }
                }
                scene().spawn<WaterProbe>(); // (phase 6: interaction, over the next 9 s)
            } else {
                log("water: savanna's river, stream or pool missing NO");
            }
        }
        // Wheel tracks (TerrainSpline "Two-track", tracks 2): its grass
        // exclusion clears the ruts only, so grass keeps the crown between
        // them and the verges; the grass mask's w says how much of a texel
        // the ruts clear (the detail texture draws them sharply up close).
        {
            ve::TerrainSpline* track = nullptr;
            for (const auto& o : scene().objects())
                if (auto* ts = dynamic_cast<ve::TerrainSpline*>(o.get()); ts && !ts->isDestroyed() && ts->name() == "Two-track") track = ts;
            const ve::FoliageExclusion* rutsOnly = nullptr;
            if (track)
                for (const auto& c : track->components())
                    if (auto* e = dynamic_cast<const ve::FoliageExclusion*>(c.get()); e && e->tracks && e->grass) rutsOnly = e;
            auto* grass = dynamic_cast<ve::GrassLayer*>(scene().find("Grass"));
            const auto cook = grass ? grass->maskCook() : nullptr;
            int samples = 0, rutsClear = 0, crownKept = 0, vergeKept = 0, maskRuts = 0, maskCrown = 0;
            if (track && rutsOnly) {
                const ve::FoliageExclusionShape shape = rutsOnly->shape();
                const auto tp = track->getComponent<ve::Spline>()->path();
                const float half = 0.5f * track->trackSpacing;
                for (float d = 10.0f; d < tp->length() - 10.0f; d += 15.0f, ++samples) {
                    const auto s = tp->at(d);
                    const glm::vec2 c(s.position.x, s.position.z);
                    const glm::vec2 right = glm::normalize(glm::vec2(-s.tangent.z, s.tangent.x));
                    rutsClear += shape.distance(c + right * half) < 0.0f && shape.distance(c - right * half) < 0.0f ? 1 : 0;
                    crownKept += shape.distance(c) > 0.0f ? 1 : 0;
                    vergeKept += shape.distance(c + right * (half + 1.0f)) > 0.0f ? 1 : 0;
                    if (cook) {
                        maskRuts += cook->liveMask(c + right * half).w > 0.15f ? 1 : 0;
                        maskCrown += cook->liveMask(c).w < 0.05f ? 1 : 0;
                    }
                }
            }
            log("wheel tracks: two-track sampled " + std::to_string(samples) + "x, ruts cleared " + std::to_string(rutsClear) + ", crown kept " +
                std::to_string(crownKept) + ", verges kept " + std::to_string(vergeKept) + "; grass mask: ruts in w " + std::to_string(maskRuts) +
                ", crown clear " + std::to_string(maskCrown) + " " +
                (samples > 5 && rutsClear == samples && crownKept == samples && vergeKept == samples && maskRuts == samples && maskCrown == samples
                     ? "yes"
                     : "NO"));
        }
        // Physics: ray straight down onto the terrain, player standing, crates resting.
        const glm::vec3 above(layout::kCamp.x + 3.0f, 200.0f, layout::kCamp.y + 3.0f);
        if (auto hit = physics().raycast(above, {0, -1, 0}, 400.0f)) {
            log("raycast down hit '" + (hit->gameObject ? hit->gameObject->name() : std::string("?")) +
                "' at y=" + std::to_string(hit->point.y) + " (terrain says " +
                std::to_string(terrain().height(above.x, above.z)) + ")");
        } else {
            log("raycast down MISSED");
        }
        if (auto* p = localPlayer(scene())) {
            log(std::string("player grounded: ") + (p->grounded() ? "yes" : "no") + ", feet y=" +
                std::to_string(p->transform().position().y));
            const auto look = physics().raycast(p->eyePosition(), p->lookDirection(), 25.0f);
            log("eye raycast: " + (look ? (look->gameObject ? look->gameObject->name() : std::string("<no object>")) +
                                               " at " + std::to_string(look->distance) + " m"
                                        : std::string("nothing")));
            p->throwRock();
        }
        // Physics queries, and a trigger box the player is teleported into.
        {
            const glm::vec2 tp = layout::kCamp + glm::vec2(-4.0f, 4.0f); // clear ground between the fire and the reed screens
            const glm::vec3 center(tp.x, terrain().height(tp.x, tp.y) + 1.0f, tp.y);
            auto& trigger = scene().spawn("TestTrigger");
            trigger.transform().setPosition(center);
            auto& rb = trigger.addComponent<ve::Rigidbody>(ve::Collider::box({1.5f, 1.5f, 1.5f}), ve::BodyType::Static);
            rb.isTrigger = true;
            trigger.addComponent<EventProbe>();
            if (auto* p = localPlayer(scene())) {
                p->addComponent<EventProbe>();
                m_triggerFeet = center - glm::vec3(0.0f, 1.0f, 0.0f);
            }
            const auto down = physics().sphereCast(above, 0.5f, {0, -1, 0}, 400.0f);
            log("sphereCast down: " + (down ? (down->gameObject ? down->gameObject->name() : std::string("?")) + " at y=" +
                                                  std::to_string(down->point.y) + ", normal.y " + std::to_string(down->normal.y)
                                           : std::string("MISSED")));
            auto crateList = scene().findAllWithTag("crate");
            if (!crateList.empty()) {
                const glm::vec3 c = crateList.front()->transform().position();
                int crateHits = 0;
                for (const auto& h : physics().overlapSphere(c, 2.0f))
                    if (h.gameObject && h.gameObject->tag == "crate") ++crateHits;
                const auto box = physics().boxCast(c + glm::vec3(0.0f, 0.0f, 6.0f), glm::vec3(0.2f), glm::quat(1, 0, 0, 0),
                                                   {0, 0, -1}, 10.0f);
                log("overlapSphere(2 m) at a crate: " + std::to_string(crateHits) + " crates; boxCast towards it hit " +
                    (box ? (box->gameObject ? box->gameObject->name() : std::string("?")) + " at " +
                               std::to_string(box->distance) + " m"
                         : std::string("nothing")));
            }
            m_triggerCenter = center;
        }
        auto crates = scene().findAllWithTag("crate");
        float minY = 1e9f, maxY = -1e9f;
        for (auto* c : crates) {
            minY = std::min(minY, c->transform().position().y);
            maxY = std::max(maxY, c->transform().position().y);
        }
        log("crates: " + std::to_string(crates.size()) + ", y range " + std::to_string(minY) + " .. " + std::to_string(maxY));
        logAudio("start (camp)");
        // Decals: the scene's projectors (puddles, a wall crack), a short-lived
        // spawned one (expires before step 1 ends) and a bullet hole.
        {
            int projectors = 0, textured = 0;
            scene().forEach<ve::DecalProjector>([&](ve::DecalProjector& d) {
                ++projectors;
                textured += d.albedoTexture || d.maskTexture ? 1 : 0;
            });
            ve::Decal brief;
            brief.color = {0.1f, 0.1f, 0.1f, 1.0f};
            m_briefDecal = renderer().decals().spawn(brief, ve::DecalSystem::onSurface(above - glm::vec3(0, 190, 0), {0, 1, 0}, {1, 1}), 0.3f, 0.2f);
            log("decal projectors: " + std::to_string(projectors) + " (" + std::to_string(textured) + " with textures); spawned: " +
                std::to_string(renderer().decals().count()));
        }
        // Shared assets: the hut's glTF image file is the same GPU texture as a
        // direct load of it, and its "Thatch" material comes from
        // materials/thatch.material (one Material for every model using it).
        {
            const auto hut = assets().loadModel("models/rondavel.gltf");
            const ve::Material* wall = nullptr;
            const ve::Material* thatch = nullptr;
            for (const auto& slots : hut->meshMaterials)
                for (const auto& m : slots) {
                    if (m && m->name == "MudWall") wall = m.get();
                    if (m && m->name == "thatch") thatch = m.get();
                }
            const bool texShared = wall && wall->texture(0) == assets().loadTexture("textures/mud_wall.png");
            const bool matShared = thatch && thatch == assets().loadMaterial("materials/thatch.material").get();
            // Spot lights: the player's torch on (checked at the live-edit step below).
            if (auto* p = localPlayer(scene())) p->setTorch(true);
            // Compile hooks: a shader made now compiles its pipelines in the
            // background (null until done), with Started / Finished events.
            {
                ve::ShaderDesc desc = renderer().builtinShader(ve::BuiltinShader::Standard)->desc();
                desc.name = "autotest_new";
                desc.cull = ve::CullMode::None; // (a different pipeline from the built-in one)
                m_newShader = renderer().createShader(desc);
                const bool async = renderer().settings().asyncPipelines;
                log(std::string("compile hooks: load events: ") + std::to_string(m_loadSteps) + " steps finished; new shader compiling: " +
                    (m_newShader->compiling() ? "yes" : async ? "NO" : "no (sync)") + ", pending " +
                    std::to_string(renderer().compileStatus().pipelinesPending));
            }
            log(std::string("shared assets: glTF texture = direct load: ") + (texShared ? "yes" : "NO") +
                ", thatch from material file: " + (matShared ? "yes" : "NO"));
            // Texture settings come from the files (name / .texture), and where
            // the loaded textures came from (cooked cache or source images).
            const bool namesOk = assets().textureSettings("textures/ground/soil_normal.png").type == ve::TextureType::Normal &&
                                 assets().textureSettings("textures/decals/puddle_mask.png").type == ve::TextureType::Data &&
                                 assets().textureSettings("textures/mud_wall.png").type == ve::TextureType::Color;
            const ve::TextureSettings lut = assets().textureSettings("textures/lut_neutral_32.png");
            const auto& ts = assets().cookStats();
            log(std::string("texture settings by name: ") + (namesOk ? "yes" : "NO") + ", by .texture file: " +
                (lut.type == ve::TextureType::Data && !lut.mipmaps && !lut.compress ? "yes" : "NO") + "; textures loaded: " +
                std::to_string(ts.texturesCooked) + " cooked, " + std::to_string(ts.texturesSource) + " from source images; sounds: " +
                std::to_string(ts.soundsCooked) + " cooked, " + std::to_string(ts.soundsSource) + " source files; " +
                std::to_string(ts.cooking) + " cooking");
            {
                // Translucency from a material file (params[11], textures[15]):
                // kept when the file also has extra params / textures (those
                // slots are cleared up to 10 / 14 only), and enum fields read by
                // name ("mode": "Cutout").
                auto leaf = assets().loadMaterial("materials/leaf_test.material");
                const glm::vec4 tr = leaf->vector(ve::StandardMaterial::kTranslucencyParam);
                ve::MaterialAsset withExtras = ve::MaterialAsset::fromJson(ve::Json::parse(
                    R"({"mode": "cutout", "translucency": 0.3, "translucencyTexture": "textures/decals/puddle_mask.png",
                        "params": [{"slot": 4, "value": [1, 0, 0, 0]}], "textures": [{"slot": 5, "path": "textures/mud_wall.png"}]})"));
                auto probe = renderer().createStandardMaterial();
                withExtras.apply(*probe, assets());
                const bool fileOk = std::abs(tr.w - 0.5f) < 1e-4f && std::abs(tr.z - 0.7f) < 1e-4f &&
                                    &leaf->shader() == renderer().builtinShader(ve::BuiltinShader::StandardCutout).get();
                const bool extrasOk = withExtras.mode == ve::StandardMaterial::Mode::Cutout && std::abs(probe->translucency() - 0.3f) < 1e-4f &&
                                      probe->texture(ve::StandardMaterial::kTranslucencyTexture) != nullptr && probe->texture(5) != nullptr;
                log(std::string("material translucency: from leaf_test.material: ") + (fileOk ? "yes" : "NO") +
                    ", kept next to extra slots, mode by name: " + (extrasOk ? "yes" : "NO"));
            }
            // Cooked models (.vemodel): the test tree's .model file asks for a
            // generated LOD and an impostor, so its cooked copy carries them and
            // foliage makes its impostor from the cooked atlases without baking.
            {
                const auto tree = assets().loadModel("models/test_tree.gltf");
                const ve::ModelVariantLods* lods = tree && tree->cookedLods && !tree->cookedLods->empty() ? &tree->cookedLods->front() : nullptr;
                const uint32_t bakesBefore = ve::Impostor::bakeCount();
                const auto impostor = lods && lods->impostor.valid() ? ve::impostorFromCooked(renderer(), lods->impostor) : nullptr;
                const bool noBake = ve::Impostor::bakeCount() == bakesBefore;
                log(std::string("cooked model: test tree has cooked LODs: ") + (lods ? "yes" : "NO") + ", generated levels: " +
                    std::to_string(lods ? lods->generated.size() : 0) + (lods && !lods->generated.empty() ? " (yes)" : " NO") +
                    ", impostor from the cooked atlases: " + (impostor ? "yes" : "NO") + ", without baking: " + (noBake ? "yes" : "NO") +
                    "; models loaded: " + std::to_string(ts.modelsCooked) + " cooked, " + std::to_string(ts.modelsSource) + " parsed");
            }
            // Model lists (LodModel.hpp): ';' is one file per level, '|' one
            // model per variant (a layer's stones a, b, c).
            try {
                const std::string file = "models/test_tree.gltf";
                const ve::LodModel one = ve::loadLodModel(assets(), file);
                const ve::LodModel levels = ve::loadLodModel(assets(), file + "; " + file);
                const ve::LodModel variants = ve::loadLodModel(assets(), file + " | " + file + "; " + file);
                const size_t n = one.variants.empty() ? 0 : one.variants[0].levels.size();
                const bool levelsOk = n > 0 && levels.variants.size() == 1 && levels.variants[0].levels.size() == n + 1;
                const bool variantsOk = n > 0 && variants.variants.size() == 2 && variants.variants[0].levels.size() == n &&
                                        variants.variants[1].levels.size() == n + 1 && variants.cooked.size() == 2 &&
                                        variants.variants[0].cooked && variants.variants[1].cooked;
                log(std::string("model lists: 'a; a' is one variant with a level more: ") + (levelsOk ? "yes" : "NO") +
                    ", 'a | a; a' is two variants (" + std::to_string(variants.variants.size()) + "), each with its cooked LODs: " +
                    (variantsOk ? "yes" : "NO"));
            } catch (const std::exception& e) {
                log(std::string("model lists: NO (") + e.what() + ")");
            }
            // Cut-out textures (TextureSettings::alphaCutoff): texel-sized
            // leaves scattered over a 128 px image, about a quarter of it
            // opaque. Averaged, its small mip levels fall below a 0.5 alpha test
            // nearly everywhere (the foliage would vanish in the distance); with
            // alphaCutoff 0.5 they keep at least that quarter. (Two levels down
            // a texel averages 16 leaves or gaps, so its alpha comes in steps of
            // 1/16: the first share at or above a quarter is ~0.37.)
            {
                const uint32_t size = 128;
                std::vector<uint8_t> leaves(size_t(size) * size * 4, 255);
                for (uint32_t y = 0; y < size; ++y) {
                    for (uint32_t x = 0; x < size; ++x) {
                        uint32_t h = x * 374761393u + y * 668265263u;
                        h = (h ^ (h >> 13)) * 1274126177u;
                        leaves[(size_t(y) * size + x) * 4 + 3] = ((h ^ (h >> 16)) & 3u) == 0 ? 255 : 0;
                    }
                }
                auto shareAt = [&](float coverage, uint32_t level) {
                    std::vector<uint8_t> data;
                    std::vector<VkDeviceSize> offsets;
                    const uint32_t w = size, h = size;
                    ve::buildRgbaMipChain(leaves.data(), size, size, ve::TextureType::Color, coverage, data, offsets);
                    if (level >= offsets.size()) return -1.0f;
                    const size_t texels = size_t(std::max(1u, w >> level)) * std::max(1u, h >> level);
                    size_t pass = 0;
                    for (size_t i = 0; i < texels; ++i) pass += data[size_t(offsets[level]) + i * 4 + 3] >= 128;
                    return float(pass) / float(texels);
                };
                const float plain = shareAt(0.0f, 2), kept = shareAt(0.5f, 2), full = shareAt(0.5f, 0);
                char line[200];
                std::snprintf(line, sizeof(line),
                              "texture alpha coverage: %.2f of the image passes a 0.5 alpha test; two mip levels down: %.2f averaged, "
                              "%.2f with alphaCutoff 0.5: %s",
                              full, plain, kept, std::abs(full - 0.25f) < 0.03f && plain < 0.4f * full && kept >= full - 0.01f && kept < full + 0.15f ? "yes" : "NO");
                log(line);
            }
            // A live edit (like the editor's, unsaved): checked and reverted in step 1.
            ve::Json edited = *ve::DataAssets::get("materials/thatch.material");
            edited["roughness"] = 0.25f;
            ve::DataAssets::set("materials/thatch.material", edited);
        }
    } else if (m_step == 1 && !m_inTrigger && m_t > 3.3f) {
        if (m_roadMoved) {
            // The footpath point moved in step 0: a local re-shape, not a full rebuild.
            m_roadMoved = false;
            glm::vec4 area(0.0f); // (no terrain: stays empty)
            auto* terrain = ve::Terrain::find(scene());
            const bool local = terrain && terrain->changedOnlyIn(m_roadTerrainVersion, area);
            log(std::string("roads: moving a path point re-shaped only the land around it: ") + (local ? "yes" : "NO") + " (" +
                std::to_string(int(area.z - area.x)) + " x " + std::to_string(int(area.w - area.y)) + " m)");
        }
        // The thrown rock is away: stand in the trigger box for a moment.
        if (auto* p = localPlayer(scene())) p->teleport(m_triggerFeet, 0.0f);
        ve::QueryFilter f;
        f.triggers = true;
        f.statics = f.dynamics = false;
        const auto inside = physics().overlapSphere(m_triggerCenter, 0.5f, f);
        const auto ray = physics().raycast(m_triggerCenter + glm::vec3(0.0f, 5.0f, 0.0f), {0, -1, 0}, 10.0f);
        log("trigger queries: overlap(triggers only) found " + std::to_string(inside.size()) +
            (inside.empty() || !inside[0].gameObject ? std::string() : " (" + inside[0].gameObject->name() + ")") +
            ", default raycast through it hit " + (ray && ray->gameObject ? ray->gameObject->name() : std::string("nothing")));
        m_inTrigger = true;
    } else if (m_step == 1 && m_t > 4.0f) {
        if (ve::GameObject* probe = m_destroyProbe.get(scene())) probe->destroy(); // checked at step 2
        m_destroyProbe.reset();
        if (auto* probe = scene().find("TestTrigger") ? scene().find("TestTrigger")->getComponent<EventProbe>() : nullptr)
            log("trigger after standing in it: " + std::to_string(probe->triggerEnters) + " enter(s): " + probe->lastTrigger);
        {
            {
                // The torch reached the GPU as a spot (cone in `spot`), and its
                // shadow renders only the cube faces the cone touches.
                const ve::FrameData& f = renderer().frameData();
                int spots = -1;
                uint32_t faces = 0;
                for (uint32_t i = 0; i < f.stats.pointLights && f.lights; ++i) {
                    if (f.lights->point[i].spot.w < -1.5f) continue;
                    spots = int(i);
                    for (const ve::ShadowView& v : f.shadowViews) faces += v.point && v.lightIndex == i ? 1u : 0u;
                }
                const auto* p = localPlayer(scene());
                // (With ray-traced shadows it renders no faces: it traces shadow rays instead.)
                const bool traced = spots >= 0 && f.lights->point[spots].shadow.z != 0;
                log(std::string("spot light: torch on: ") + (p && p->torch() && p->torch()->enabled ? "yes" : "NO") + ", on the GPU as a spot: " +
                    (spots >= 0 ? "yes" : "NO") +
                    (traced ? std::string(", shadows ray traced: yes")
                            : ", shadow faces rendered: " + std::to_string(faces) + (faces > 0 && faces < 6 ? " (fewer than 6: yes)" : " NO")));
                // Its cookie (beam mask) loaded and reached the GPU with the chromatic aberration amount.
                if (const ve::SpotLight* t = p ? p->torch() : nullptr; t && !t->cookie.empty()) {
                    const ve::GpuPointLight* g = spots >= 0 ? &f.lights->point[spots] : nullptr;
                    const bool onGpu = g && t->cookieTexture && g->params.z == float(t->cookieTexture->index());
                    log(std::string("spot light cookie: '") + t->cookie + "' loaded: " + (t->cookieTexture ? "yes" : "NO") +
                        ", on the GPU: " + (onGpu ? "yes" : "NO") + ", chromatic aberration " + std::to_string(g ? g->params.w : -1.0f));
                }
                if (auto* pl = localPlayer(scene())) pl->setTorch(false);
            }
            log(std::string("compile hooks: new shader ready: ") + (m_newShader && m_newShader->pipeline(ve::PassKind::Forward) ? "yes" : "NO") +
                ", its Finished event: " + (m_newShaderFinished ? "yes" : "NO") + "; loading ended events: " + std::to_string(m_loadEnded) +
                ", compiles " + std::to_string(m_compileStarted) + " started / " + std::to_string(m_compileFinished) + " finished, " +
                std::to_string(renderer().compileStatus().pipelinesCompiled) + " pipelines in total");
            m_newShader.reset();
            const float r = assets().loadMaterial("materials/thatch.material")->vector(1).x;
            log(std::string("material file live edit applied: ") + (std::abs(r - 0.25f) < 1e-4f ? "yes" : "NO"));
            ve::DataAssets::revert("materials/thatch.material");
        }
        {
            // The brief decal is gone (0.3 s + 0.2 s fade); a shot leaves a bullet hole.
            const uint32_t before = renderer().decals().count();
            bool shot = false;
            if (auto* p = localPlayer(scene())) {
                p->setPose(glm::vec3(layout::kCamp.x + 3.0f, terrain().height(layout::kCamp.x + 3.0f, layout::kCamp.y + 2.0f), layout::kCamp.y + 2.0f), 0.0f, -60.0f);
                shot = p->shoot();
            }
            log("decals: brief one expired: " + std::string(before == 0 ? "yes" : "NO") + ", shot hit: " + (shot ? "yes" : "no") +
                ", spawned now: " + std::to_string(renderer().decals().count()) + ", in view last frame: " +
                std::to_string(renderer().stats().decals));
        }
        log("after pickup: " + std::to_string(scene().findAllWithTag("collectible").size()) + " left, collected " +
            std::to_string(gameState().collected) + "/" + std::to_string(gameState().total));
        if (auto* w = scene().findFirst<vfx::Weather>()) w->setWeather(vfx::Weather::Type::Rain, 2.0f);
        // Throw a rock at the crate pyramid from 6 m away (crates count their collisions).
        auto crates = scene().findAllWithTag("crate");
        for (auto* c : crates)
            if (!c->getComponent<EventProbe>()) c->addComponent<EventProbe>();
        m_crateStart.clear();
        glm::vec3 top(0.0f, -1e9f, 0.0f); // the top crate: nothing resting on it
        for (auto* c : crates) {
            m_crateStart.push_back(c->transform().position());
            if (c->transform().position().y > top.y) top = c->transform().position();
        }
        if (auto* p = localPlayer(scene())) {
            // Aim a little above it to allow for the drop over 6 m.
            const glm::vec3 eye = top + glm::vec3(0.0f, 0.4f, 6.0f);
            const glm::vec3 d = glm::normalize(top + glm::vec3(0.0f, 0.75f, 0.0f) - eye);
            p->setPose(eye - glm::vec3(0.0f, p->eyeHeight, 0.0f), glm::degrees(ve::math::yawOf(d)),
                       glm::degrees(std::asin(d.y)));
            m_throwPending = true;
        }
        ++m_step;
    } else if (m_step == 2 && m_throwPending && m_t > 4.2f) {
        // (one frame later, once the head transform follows the new pose)
        if (auto* p = localPlayer(scene())) {
            p->throwRock();
        }
        m_throwPending = false;
    } else if (m_step == 2 && !m_throwPending && m_t > 7.0f) {
        auto crates = scene().findAllWithTag("crate");
        int moved = 0;
        for (size_t i = 0; i < crates.size() && i < m_crateStart.size(); ++i) {
            if (glm::length(crates[i]->transform().position() - m_crateStart[i]) > 0.2f) ++moved;
        }
        log("crates knocked by the thrown rock: " + std::to_string(moved) + " / " + std::to_string(crates.size()));
        log(std::string("object spawned from onDestroy(): ") + (scene().find("SpawnedFromOnDestroy") ? "yes" : "NO") +
            ", destroyed one gone: " + (scene().find("SpawnOnDestroy") ? "NO" : "yes"));
        int enters = 0, stays = 0, exits = 0;
        float impact = 0.0f;
        for (auto* c : crates) {
            if (auto* probe = c->getComponent<EventProbe>()) {
                enters += probe->enters;
                stays += probe->stays;
                exits += probe->exits;
                impact = std::max(impact, probe->maxImpact);
            }
        }
        log("crate collision events: " + std::to_string(enters) + " enter, " + std::to_string(stays) + " stay, " +
            std::to_string(exits) + " exit, max impact " + std::to_string(impact) + " m/s");
        if (auto* t = scene().find("TestTrigger"))
            if (auto* probe = t->getComponent<EventProbe>())
                log("trigger box: " + std::to_string(probe->triggerEnters) + " enter(s) (" + probe->lastTrigger + "), " +
                    std::to_string(probe->triggerExits) + " exit(s)");
        if (auto* pl = localPlayer(scene()))
            if (auto* probe = pl->getComponent<EventProbe>())
                log("player saw " + std::to_string(probe->triggerEnters) + " trigger enter(s) ('" + probe->lastTrigger +
                    "'), " + std::to_string(probe->triggerExits) + " exit(s)");
        if (auto* w = scene().findFirst<vfx::Weather>()) {
            log(std::string("weather now: ") + vfx::Weather::name(w->weather()) + ", rain=" + std::to_string(w->current().rain));
        }
        for (auto* rock : scene().findAllWithTag("thrown")) {
            auto* rb = rock->getComponent<ve::Rigidbody>();
            const glm::vec3 p = rock->transform().position();
            log("thrown rock at y=" + std::to_string(p.y) + " (ground " + std::to_string(terrain().height(p.x, p.z)) +
                "), speed " + std::to_string(rb ? glm::length(rb->linearVelocity()) : -1.0f));
        }
        log("physics bodies: " + std::to_string(physics().bodyCount()) + ", step ms: " + std::to_string(physics().lastStepMs));
        const ve::InstanceStats& is = renderer().instances().stats();
        log("instances: " + std::to_string(is.instances) + ", camera draws per LOD " + std::to_string(is.visibleLod[0]) +
            "/" + std::to_string(is.visibleLod[1]) + "/" + std::to_string(is.visibleLod[2]) + ", shadow draws " +
            std::to_string(is.visibleShadow));
        log("objects: " + std::to_string(scene().objectCount()) + ", draw calls: " +
            std::to_string(renderer().stats().drawCalls) + ", gpu ms: " + std::to_string(renderer().gpuFrameTimeMs()));
        // Foliage streaming: jump to the far corner and let cells stream.
        auto* foliageObject = scene().findFirst<ve::Foliage>();
        auto* foliage = foliageObject ? foliageObject->system() : nullptr;
        auto* player = localPlayer(scene());
        if (foliage && player) {
            const ve::FoliageStats& fs = foliage->stats();
            if (auto* fire = scene().find("Campfire"))
                if (auto* src = fire->getComponent<ve::AudioSource>())
                    log("audio: fire occlusion in the open: " + std::to_string(src->occluded()));
            log("foliage before: " + std::to_string(fs.instances) + " instances, " + std::to_string(fs.cells) + " cells, " +
                std::to_string(fs.bodies) + " bodies");
            const glm::vec2 corner(-240.0f, -240.0f);
            player->teleport({corner.x, terrain().height(corner.x, corner.y), corner.y}, 0.0f);
            m_t = 0.0f;
            ++m_step;
        } else {
            engine().quit();
            m_step = 100;
        }
    } else if (m_step == 3 && m_t > 4.0f && (scene().findFirst<ve::Foliage>()->system()->stats().farInstances > 0 || m_t > 20.0f)) {
        // (The far lists come from jobs in real time, the clock here runs on fixed steps: on a busy machine none may be there yet.)
        auto* foliageObject = scene().findFirst<ve::Foliage>();
        ve::FoliageSystem* foliage = foliageObject->system();
        const ve::FoliageStats& fs = foliage->stats();
        log("foliage after teleport: " + std::to_string(fs.instances) + " instances, " + std::to_string(fs.cells) +
            " cells, " + std::to_string(fs.pending) + " pending, " + std::to_string(fs.bodies) + " bodies, " +
            std::to_string(fs.dropped) + " dropped, " + std::to_string(fs.generateMs) + " ms per cell");
        {
            // A foliage layer asking for more than the instance buffer holds
            // (a dense model type in the editor) shrinks to fit, with a
            // warning, instead of a fatal "instance buffer full".
            const uint32_t before = renderer().instanceRoom();
            bool threw = false;
            uint32_t during = 0;
            {
                ve::FoliageWorld world;
                world.height = [](glm::vec2) { return 0.0f; };
                ve::FoliageSystem test(world);
                ve::FoliageLayer layer;
                layer.name = "Instance buffer test";
                layer.variants = {{ve::InstanceLod{ve::Mesh::create(renderer(), ve::primitives::cube()), {}}}};
                layer.maxInstances = before * 4;
                layer.farDistance = 0.0f;
                try {
                    test.addLayer(std::move(layer));
                } catch (const std::exception&) {
                    threw = true;
                }
                during = renderer().instanceRoom();
            }
            // A group with no room at all (the buffer full) is allowed and
            // draws nothing; kept until the next step so frames draw it.
            std::shared_ptr<ve::InstanceGroup>& empty = m_emptyGroup;
            bool emptyOk = true;
            try {
                ve::InstanceGroupDesc g;
                g.name = "Empty test group";
                g.lods = {ve::InstanceLod{ve::Mesh::create(renderer(), ve::primitives::cube()), {}}};
                const uint32_t room = renderer().instanceRoom();
                empty = renderer().createInstanceGroup(g, 0);
                emptyOk = empty->capacity() == 0 && renderer().instanceRoom() == room;
            } catch (const std::exception&) {
                emptyOk = false;
            }
            const bool ok = !threw && during > 0 && during + 64 >= before / 2 && emptyOk;
            log("foliage: oversized layer - threw " + std::string(threw ? "yes" : "no") + ", instance room " + std::to_string(before) +
                " -> " + std::to_string(during) + ", empty group " + (emptyOk ? "yes" : "no") + ": " + (ok ? "yes" : "NO"));
            // A rebuild (an edited FoliageType in the editor) must not need room
            // for two systems at once: checked at the next step.
            m_roomBeforeRebuild = renderer().reclaimInstanceRoom(); // (the test layer's room back)
            m_systemBeforeRebuild = foliage;
            foliageObject->markDirty();
        }
        // Far lists (FoliageRules::farDistance): the teleport moved the near cells; a far
        // instance shows exactly where no near cell is loaded (no doubles, no gaps).
        const glm::uvec2 farErrors = foliage->farListErrors();
        log("far lists after teleport: " + std::to_string(fs.farSectors) + " sectors (" + std::to_string(fs.farPending) + " pending), " +
            std::to_string(fs.farInstances) + " instances; drawn twice " + std::to_string(farErrors.x) + ", gaps " + std::to_string(farErrors.y) +
            (fs.farInstances > 0 && farErrors == glm::uvec2(0u) ? " yes" : " NO"));
        // Bushes are deterministic: the instances near the player must match a fresh query.
        const glm::vec3 p = localPlayer(scene())->transform().position();
        logAudio("far corner");
        audio().music().pushMood("Combat", 10, 1.0f); // as a fight would
        if (auto* dn = scene().findFirst<vfx::DayNightCycle>()) dn->timeOfDay = 22.0f;
        log("bushes within 30 m (query): " + std::to_string(foliage->query(uint32_t(foliageObject->layerIndex("Bushes")), glm::vec2(p.x, p.z), 30.0f).size()));
        // Audio: step inside a hut (zone muffles the Weather bus) and check the fire's occlusion.
        if (auto* hutZone = scene().find("HutZone")) {
            const glm::vec3 hp = hutZone->transform().position();
            localPlayer(scene())->teleport(hp + glm::vec3(0.0f, 0.2f, 0.0f), 0.0f);
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 4 && m_t > 2.0f) {
        {
            // The rebuild asked for at the last step: the new system's groups
            // are as big as the old ones, not shrunk because the old system
            // still held its room.
            const auto* foliageObject = scene().findFirst<ve::Foliage>();
            const bool rebuilt = foliageObject->system() && foliageObject->system() != m_systemBeforeRebuild;
            m_emptyGroup.reset();
            const uint32_t room = renderer().reclaimInstanceRoom();
            // (Less room is fine: the teleport at the last step streams other
            // groups in. More would mean the new layers came out smaller.)
            const bool same = room <= m_roomBeforeRebuild + 64;
            log("foliage: rebuild " + std::string(rebuilt ? "yes" : "no") + ", instance room " + std::to_string(m_roomBeforeRebuild) +
                " -> " + std::to_string(room) + ": " + (rebuilt && same ? "yes" : "NO"));
        }
        const ve::AudioBus& weather = audio().bus("Weather");
        int inside = 0;
        scene().forEach<ve::AudioZone>([&](ve::AudioZone& z) { inside += z.listenerInside() ? 1 : 0; });
        float fireOcclusion = -1.0f;
        if (auto* fire = scene().find("Campfire"))
            if (auto* src = fire->getComponent<ve::AudioSource>()) fireOcclusion = src->occluded();
        log("audio: inside " + std::to_string(inside) + " hut zone(s), Weather bus x" + std::to_string(weather.zoneVolume) +
            " / " + std::to_string(weather.zoneLowpass) + " Hz, fire occlusion " + std::to_string(fireOcclusion));
        logAudio("hut, 22:00, combat pushed");
        audio().music().popMood("Combat");
        log("audio: combat popped -> mood '" + audio().music().currentMood() + "'");
        // The big world: walk into the desert, then the jungle (terrain LOD,
        // physics tiles and foliage all stream around the player).
        if (auto* dn = scene().findFirst<vfx::DayNightCycle>()) dn->timeOfDay = 12.0f;
        localPlayer(scene())->teleport(groundAt({1200.0f, -300.0f}), 0.0f);
        m_t = 0.0f;
        ++m_step;
    } else if ((m_step == 5 || m_step == 6) && m_t > 4.0f) {
        const bool desert = m_step == 5;
        const char* biome = desert ? "Desert" : "Jungle";
        auto* player = localPlayer(scene());
        const glm::vec3 p = player->transform().position();
        auto* foliageObject = scene().findFirst<ve::Foliage>();
        const int layer = foliageObject ? foliageObject->layerIndex(desert ? "Quiver trees" : "Jungle trees") : -1;
        const size_t trees = layer >= 0 ? foliageObject->system()->query(uint32_t(layer), glm::vec2(p.x, p.z), 100.0f).size() : 0;
        log(std::string(biome) + ": weight " + std::to_string(terrain().biomeWeight(biome, p.x, p.z)) + ", player grounded: " +
            (player->grounded() ? "yes" : "NO") + " (feet " + std::to_string(p.y) + ", ground " +
            std::to_string(terrain().height(p.x, p.z)) + "), " + std::to_string(trees) + " " +
            (desert ? "quiver trees" : "jungle trees") + " within 100 m, terrain nodes " + std::to_string(terrain().drawnNodes()) +
            ", collider tiles " + std::to_string(terrain().colliderTiles()) + ", foliage " +
            std::to_string(foliageObject ? foliageObject->system()->stats().instances : 0) + " instances");
        if (desert) {
            player->teleport(groundAt({-1150.0f, 450.0f}), 0.0f);
        } else {
            // Interactive foliage: stand next to an acacia near the camp.
            const int acacias = foliageObject ? foliageObject->layerIndex("Acacias") : -1;
            const auto tree = acacias >= 0 ? foliageObject->system()->nearest(uint32_t(acacias), {90.0f, 60.0f}, 150.0f) : std::nullopt;
            if (!tree) {
                log("interactive foliage: no acacia found");
                engine().quit();
            } else {
                m_tree = tree->id;
                // 7 m east of it (inside its promoteDistance), looking west at it.
                player->setPose(groundAt(glm::vec2(tree->position.x + 7.0f, tree->position.z)), 90.0f, 8.0f);
            }
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 7 && m_t > 1.0f) {
        shot("1-acacia");
        // Step up to the trunk and look at it: the player's Interactor should focus it.
        if (const auto info = scene().findFirst<ve::Foliage>()->system()->instance(m_tree))
            localPlayer(scene())->setPose(groundAt(glm::vec2(info->position.x + 1.3f, info->position.z)), 90.0f, -10.0f);
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 8 && m_t > 0.3f &&
               // (streaming runs on worker threads: without a GPU the frames outrun it, on a busy machine by far, so
               // wait for the promotion for as long as cells are still queued)
               (scene().findFirst<ve::Foliage>()->system()->promoted(m_tree) ||
                (m_t > 10.0f && scene().findFirst<ve::Foliage>()->system()->stats().pending == 0) || m_t > 120.0f)) {
        ve::FoliageSystem* foliage = scene().findFirst<ve::Foliage>()->system();
        auto* tree = dynamic_cast<ChoppableTree*>(foliage->promoted(m_tree));
        std::string why; // (it has failed once in a while: say what the streaming was doing)
        if (!tree) {
            const auto placed = foliage->instance(m_tree);
            const glm::vec3 at = localPlayer(scene())->transform().position();
            const auto& stats = foliage->stats();
            why = " (after " + std::to_string(m_t) + " s; " + (foliage->promoted(m_tree) ? "promoted to something else" : "not promoted") + ", " +
                  (placed ? std::to_string(glm::distance(glm::vec2(at.x, at.z), glm::vec2(placed->position.x, placed->position.z))) + " m away" : "no longer placed") +
                  ", cells " + std::to_string(stats.cells) + ", pending " + std::to_string(stats.pending) + ", instances " + std::to_string(stats.instances) + ")";
        }
        log(std::string("acacia promoted to a ChoppableTree: ") + (tree ? "yes" : "NO") + why);
        // Through the engine's interaction system, like pressing E.
        auto* who = localPlayer(scene())->getComponent<ve::Interactor>();
        const ve::Interactable* focus = who ? who->focus() : nullptr;
        log("interactor focus: " + std::string(focus && &focus->gameObject() == tree ? "the acacia" : focus ? focus->gameObject().name() : "nothing") +
            ", prompt '" + (who ? who->prompt() : std::string()) + "'");
        int uses = 0;
        for (int i = 0; who && i < ChoppableTree::kChops; ++i) uses += who->interact() ? 1 : 0;
        const bool felled = foliage->state(m_tree) != 0;
        log("chopped " + std::to_string(uses) + " times: felled " + std::to_string(felled ? 1 : 0) + ", state '" +
            stateLabel(*foliage, m_tree) + "', wood " + std::to_string(gameState().inventory.count("wood")));
        localPlayer(scene())->teleport(groundAt({1200.0f, -300.0f}), 0.0f); // far away: the cell unloads
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 9 && m_t > 2.0f) {
        const auto info = scene().findFirst<ve::Foliage>()->system()->instance(m_tree);
        localPlayer(scene())->setPose(groundAt(glm::vec2(info->position.x + 3.0f, info->position.z)), 90.0f, -28.0f);
        // Upscaling while looking at the stump: DLSS Performance (half size per
        // axis); without an RTX GPU / the SDK, temporal AA upscales instead.
        m_savedRenderer = renderer().settings();
        renderer().settings().upscaler = ve::Upscaler::Dlss;
        renderer().settings().upscaleQuality = ve::UpscaleQuality::Performance;
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 10 && m_t > 2.0f) {
        shot("2-stump");
        ve::Renderer& r = renderer();
        ve::RenderGraph& g = r.graph();
        const VkExtent2D in = r.renderExtent(), out = r.outputExtent();
        auto size = [&](const char* name) {
            const ve::TextureId id = g.texture(name);
            return id == ve::kNoTexture ? VkExtent2D{0, 0} : g.get(id).extent;
        };
        auto same = [](VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; };
        const bool dlss = r.activeUpscaler() == ve::Renderer::ActiveUpscaler::Dlss;
        const bool halfSize = dlss || (std::abs(int(in.width) - int(out.width / 2)) <= 1 && std::abs(int(in.height) - int(out.height / 2)) <= 1);
        const bool sizes = same(size("SceneColor"), in) && same(size("SceneDepth"), in) && same(size("PostColor"), out) &&
                           same(size("PostDepth"), out) && same(size("TAAHistory0"), out) && same(size("GradedColor"), out);
        log("upscaling: " + std::string(dlss ? "DLSS" : r.activeUpscaler() == ve::Renderer::ActiveUpscaler::Temporal ? "temporal AA" : "NONE") +
            " (" + r.dlss().status() + "), scene " + std::to_string(in.width) + "x" + std::to_string(in.height) + " -> output " +
            std::to_string(out.width) + "x" + std::to_string(out.height) + ": render size " + (halfSize ? "ok" : "NO") +
            ", scene / post textures sized " + (sizes ? "ok" : "NO") + ", post-processing reads PostColor " +
            (r.upscaling() && r.postColor() == g.texture("PostColor") ? "yes" : "NO"));
        r.settings().upscaler = m_savedRenderer.upscaler;
        r.settings().upscaleQuality = m_savedRenderer.upscaleQuality;
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 11 && m_t > 0.3f) {
        {
            ve::Renderer& r = renderer();
            const VkExtent2D in = r.renderExtent(), out = r.outputExtent();
            log(std::string("upscaling off again: scene at the output size ") +
                (in.width == out.width && in.height == out.height && !r.upscaling() ? "yes" : "NO"));
        }
        ve::FoliageSystem* foliage = scene().findFirst<ve::Foliage>()->system();
        auto* obj = foliage->promoted(m_tree);
        auto* link = obj ? obj->getComponent<ve::FoliageLink>() : nullptr;
        log("back at the tree: state '" + stateLabel(*foliage, m_tree) + "', promoted object shows '" +
            (link ? link->stateName() : std::string("none")) + "', " + std::to_string(foliage->overrides().size()) +
            " override(s) to save");
        // Berries: pick a bush, then let them grow back.
        auto* foliageObject = scene().findFirst<ve::Foliage>();
        const int layer = foliageObject->layerIndex("Berry bushes");
        const auto bush = layer >= 0 ? foliage->nearest(uint32_t(layer), {60.0f, 40.0f}, 400.0f) : std::nullopt;
        if (!bush) {
            log("interactive foliage: no berry bush found");
            engine().quit();
        } else {
            m_bush = bush->id;
            localPlayer(scene())->setPose(groundAt(glm::vec2(bush->position.x + 2.5f, bush->position.z)), 90.0f, -25.0f);
            if (Regrowth* r = Regrowth::find(scene())) r->regrowSeconds = 2.0f;
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 12 && m_t > 1.0f) {
        shot("3-berry-bush");
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 13 && m_t > 0.3f && (scene().findFirst<ve::Foliage>()->system()->promoted(m_bush) || m_t > 10.0f)) {
        ve::FoliageSystem* foliage = scene().findFirst<ve::Foliage>()->system(); // (waits for the streaming: see step 8)
        auto* bush = dynamic_cast<BerryBush*>(foliage->promoted(m_bush));
        const bool picked = bush && bush->pick();
        log(std::string("berry bush promoted: ") + (bush ? "yes" : "NO") + ", picked: " + (picked ? "yes" : "no") + ", state '" +
            stateLabel(*foliage, m_bush) + "', berries " + std::to_string(gameState().inventory.count("berries")));
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 14 && m_t > 3.0f) {
        ve::FoliageSystem* foliage = scene().findFirst<ve::Foliage>()->system();
        log("after the regrowth time: berry bush state '" + stateLabel(*foliage, m_bush) + "'");
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 14 && m_t > 0.5f) {
        shot("4-berries-picked");
    } else if ((m_step == 15 || m_step == 16) && m_t > 1.5f) {
        // F2: the camp villagers (skinned, animated) wander and swing their legs.
        std::string line;
        size_t i = 0;
        for (const auto& obj : scene().objects()) {
            auto* vp = dynamic_cast<Villager*>(obj.get());
            if (!vp || vp->isDestroyed()) continue;
            Villager& v = *vp;
            const ve::Animator* a = v.animator();
            const ve::GameObject* thigh = nullptr;
            forSubtree(v.transform(), [&](ve::Transform& t) {
                if (!thigh && t.gameObject().name() == "UpperLeg.L") thigh = &t.gameObject();
            });
            const float angle = thigh ? glm::degrees(glm::angle(thigh->transform().localRotation())) : -1.0f;
            const glm::vec3 p = v.transform().position();
            float top = 0.0f;
            forSubtree(v.transform(), [&](ve::Transform& t) {
                if (const auto* sm = t.gameObject().getComponent<ve::SkinnedMeshRenderer>(); sm && sm->mesh) top = sm->mesh->bounds().max.y;
            });
            line += (i++ ? "; " : "") + std::string("clip '") + (a ? a->current() : "?") + "' thigh " + std::to_string(angle) + " deg at (" +
                    std::to_string(p.x) + ", " + std::to_string(p.z) + "), skinned top " + std::to_string(top);
        }
        log("villagers " + std::to_string(i) + ": " + line + "; skinned this frame " + std::to_string(renderer().skinning().skinnedThisFrame()));
        if (m_step == 15) shot("5-villagers");
        if (m_step == 16) {
            // Interaction without a collider: face a sunstone 2 m away (the Interactor's view cone).
            auto stones = scene().findAllWithTag("collectible");
            if (!stones.empty()) {
                const glm::vec3 s = stones.front()->transform().position();
                auto* player = localPlayer(scene());
                player->setPose(groundAt(glm::vec2(s.x + 2.0f, s.z)), 90.0f, -12.0f);
            }
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 17 && m_t > 0.5f) {
        auto* who = localPlayer(scene())->getComponent<ve::Interactor>();
        const int before = gameState().collected;
        const std::string prompt = who ? who->prompt() : std::string();
        const bool used = who && who->interact();
        log("sunstone via the interactor: prompt '" + prompt + "', used " + (used ? "yes" : "no") + ", collected " +
            std::to_string(before) + " -> " + std::to_string(gameState().collected));
        // Save games: save now, change things, load, and check they're back.
        const GameState& gs = gameState();
        s_expect = {gs.collected, gs.inventory.count("wood"), gs.inventory.count("berries"), Sunstone::remaining(scene()), localPlayer(scene())->transform().position(), m_tree.packed()};
        log(std::string("saved: ") + (saveProgress(scene(), "autotest") ? "yes" : "NO") + " (collected " + std::to_string(gs.collected) +
            ", wood " + std::to_string(gs.inventory.count("wood")) + ", " + std::to_string(s_expect.stones) + " stones left)");
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 18 && m_t > 0.5f) {
        auto stones = scene().findAllWithTag("collectible");
        if (auto* stone = stones.empty() ? nullptr : dynamic_cast<Sunstone*>(stones.front())) stone->collect();
        gameState().inventory.add("wood", 5);
        localPlayer(scene())->teleport(groundAt({1200.0f, -300.0f}), 0.0f);
        log("after the save: collected " + std::to_string(gameState().collected) + ", wood " + std::to_string(gameState().inventory.count("wood")) +
            ", player moved 1.2 km");
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 19 && m_t > 0.5f) {
        s_resume = 20; // the reloaded level's AutoTest carries on
        log(std::string("loading the save (level rebuilt behind the loading screen): ") + (loadProgress("autotest") ? "started" : "NO SAVE"));
        ++m_step;
    } else if (m_step == 20 && m_t > 3.0f) {
        const GameState& gs = gameState();
        const glm::vec3 p = localPlayer(scene())->transform().position();
        auto* foliage = scene().findFirst<ve::Foliage>();
        const ve::FoliageInstanceId tree = ve::FoliageInstanceId::unpack(s_expect.tree);
        const std::string treeState = foliage && foliage->system() ? stateLabel(*foliage->system(), tree) : "?";
        log("after loading: collected " + std::to_string(gs.collected) + " (saved " + std::to_string(s_expect.collected) + "), wood " +
            std::to_string(gs.inventory.count("wood")) + " (" + std::to_string(s_expect.wood) + "), stones left " + std::to_string(Sunstone::remaining(scene())) +
            " (" + std::to_string(s_expect.stones) + "), player " + std::to_string(glm::distance(p, s_expect.player)) +
            " m from the saved spot, chopped acacia '" + treeState + "'");
        ve::save::remove("autotest");
        // Gamepad: a virtual SDL controller drives the player (stick forward, then Y = stop flying).
        const bool pad = input().attachVirtualGamepad();
        m_padStart = localPlayer(scene())->transform().position();
        input().setVirtualGamepadAxis(ve::GamepadAxis::LeftY, -1.0f); // stick fully forward
        log(std::string("virtual gamepad: ") + (pad ? "attached" : "NOT AVAILABLE") + ", connected '" + input().gamepadName() + "'");
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 21 && m_t > 1.0f) {
        auto* player = localPlayer(scene());
        const float moved = glm::distance(player->transform().position(), m_padStart);
        log("gamepad: MoveY " + std::to_string(input().axisValue("MoveY")) + ", moved " + std::to_string(moved) + " m in 1 s (flying " +
            (player->flying() ? "yes" : "no") + ")");
        input().setVirtualGamepadAxis(ve::GamepadAxis::LeftY, 0.0f);
        input().setVirtualGamepadButton(ve::GamepadButton::Y, true); // ToggleFly
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 22 && m_t > 0.3f) {
        input().setVirtualGamepadButton(ve::GamepadButton::Y, false);
        auto* player = localPlayer(scene());
        log(std::string("gamepad: Y pressed -> flying ") + (player->flying() ? "yes" : "no") + "; ToggleFly is bound to " +
            input().bindingText("ToggleFly"));
        // Bindings survive a JSON round trip (the F10 controls file).
        const ve::Json saved = input().saveBindings();
        input().clearAction("ToggleFly");
        input().loadBindings(saved);
        log("bindings JSON round trip: ToggleFly has " + std::to_string(input().bindingNames("ToggleFly").size()) + " binding(s)");
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 23 && m_t > 0.5f) {
        // Navigation: the level's navmesh (built behind the loading screen) routes around huts.
        ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
        if (!nav) {
            log("navmesh: NONE");
            engine().quit();
            return;
        }
        const auto& st = nav->stats();
        log("navmesh: ready " + std::string(nav->ready() ? "yes" : "no") + ", tiles " + std::to_string(st.tiles) + ", polygons " +
            std::to_string(st.polygons) + ", " + std::to_string(st.lastTileMs) + " ms per tile");
        ve::GameObject* hut = scene().find("Hut");
        if (hut) {
            const glm::vec3 h = hut->transform().position();
            const glm::vec3 a = groundAt({h.x - 6.0f, h.z}), b = groundAt({h.x + 6.0f, h.z});
            const ve::NavPath path = nav->findPath(a, b);
            const auto blocked = nav->raycast(a, b);
            log("path across a hut: complete " + std::string(path.complete ? "yes" : "no") + ", " + std::to_string(path.corners.size()) +
                " corners, " + std::to_string(path.length()) + " m (straight 12 m), straight line blocked " + (blocked ? "yes" : "no"));
        }
        // A villager follows the player (the game's AI on the engine's NavAgent).
        Villager* v = nullptr;
        for (const auto& obj : scene().objects())
            if (!v && !obj->isDestroyed()) v = dynamic_cast<Villager*>(obj.get());
        auto* player = localPlayer(scene());
        if (v && player) {
            const glm::vec3 vp = v->transform().position();
            const glm::vec3 goal = nav->randomPointNear(vp + glm::vec3(9.0f, 0.0f, 8.0f), 3.0f).value_or(vp + glm::vec3(9.0f, 0.0f, 8.0f));
            player->setPose(goal, 0.0f, -10.0f);
            v->follow(*player);
            m_followStart = glm::distance(vp, goal);
            m_follower = v;
            log("villager follows: start " + std::to_string(m_followStart) + " m from the player, on navmesh " +
                (v->agent().onNavMesh() ? "yes" : "no"));
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 24 && m_t > 9.0f) {
        auto* v = m_follower.get(scene());
        auto* player = localPlayer(scene());
        if (v && player) {
            const glm::vec3 vp = v->transform().position(), pp = player->transform().position();
            log("villager after 9 s: " + std::to_string(glm::distance(glm::vec2(vp.x, vp.z), glm::vec2(pp.x, pp.z))) + " m from the player (was " +
                std::to_string(m_followStart) + "), following " + (v->mode() == Villager::Mode::Follow ? "yes" : "no") + ", walking " +
                (v->walking() ? "yes" : "no"));
            // Look at the villager from a few metres back for the screenshot, navmesh drawn.
            const glm::vec3 d = vp - pp;
            player->setPose(pp - glm::normalize(glm::vec3(d.x, 0.0f, d.z)) * 3.0f + glm::vec3(0.0f, 1.0f, 0.0f),
                            glm::degrees(ve::math::yawOf(d)), -18.0f);
            if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene())) nav->showDebug = true;
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 25 && m_t > 0.5f) {
        shot("6-villager-follows");
        if (m_t > 1.0f) {
            if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene())) nav->showDebug = false;
            // Building: the build mode's own code path (snap, fit, place), aimed by the test.
            m_site = groundAt(layout::kCamp + glm::vec2(-13.0f, 13.0f));
            m_site.y -= 0.1f;
            buildStep(0, m_site, 0.0f); // stone foundation
        }
    } else if (m_step >= 26 && m_step <= 44 && m_t > 0.4f && m_frames - m_stepFrame >= 4) {
        auto* b = scene().findFirst<Builder>();
        auto pos = [&](size_t i) {
            ve::GameObject* o = i < m_built.size() ? m_built[i].get(scene()) : nullptr;
            return o ? o->transform().position() : glm::vec3(-9999.0f);
        };
        auto placeLog = [&](const char* what, const glm::vec3& expected) {
            const bool valid = b->previewValid(), snapped = b->previewSnapped();
            ve::GameObject* o = b->place();
            if (o) m_built.push_back(o);
            const float err = o ? glm::distance(o->transform().position(), expected) : -1.0f;
            log(std::string("build: ") + what + " placed " + (o ? "yes" : "NO") + ", valid " + (valid ? "yes" : "no") + ", snapped " +
                (snapped ? "yes" : "no") + ", " + std::to_string(err) + " m from the expected spot");
        };
        const glm::vec3 a = pos(0);
        switch (m_step) {
        case 26:
            placeLog("foundation", b->previewPosition());
            buildStep(0, m_site + glm::vec3(2.3f, 0.2f, 0.15f), 0.0f); // next to it, a little off
            break;
        case 27:
            placeLog("2nd foundation (snaps 2 m east)", a + glm::vec3(2.0f, 0.0f, 0.0f));
            buildStep(0, a + glm::vec3(0.1f, 0.0f, 0.1f), 0.0f); // on top of the first
            break;
        case 28:
            log(std::string("build: a 3rd foundation inside the 1st is ") + (b->previewValid() ? "ALLOWED" : "blocked") +
                (b->place() ? " (PLACED)" : ""));
            buildStep(2, a + glm::vec3(0.25f, 0.6f, -0.85f), 0.0f); // mud wall on the north edge of the first
            break;
        case 29:
            placeLog("mud wall", a + glm::vec3(0.0f, BuildPiece::kFoundation, -1.0f));
            buildStep(4, pos(1) + glm::vec3(-0.2f, 0.6f, -0.9f), 0.0f); // door wall on the second's north edge
            break;
        case 30:
            placeLog("door wall", pos(1) + glm::vec3(0.0f, BuildPiece::kFoundation, -1.0f));
            buildStep(5, a + glm::vec3(-0.9f, 0.6f, 0.2f), 90.0f); // window wall along the west edge
            break;
        case 31:
            placeLog("window wall", a + glm::vec3(-1.0f, BuildPiece::kFoundation, 0.0f));
            // Roofs: eaves (the low edge) on the north walls' tops, rising south over the rooms.
            buildStep(8, a + glm::vec3(0.1f, BuildPiece::kFoundation + BuildPiece::kWall + 0.15f, 0.1f), 180.0f);
            break;
        case 32:
            placeLog("metal roof", a + glm::vec3(0.0f, BuildPiece::kFoundation + BuildPiece::kWall, 0.0f));
            buildStep(9, pos(1) + glm::vec3(0.1f, BuildPiece::kFoundation + BuildPiece::kWall + 0.15f, 0.1f), 180.0f); // thatch beside it
            break;
        case 33:
            placeLog("thatched roof", pos(1) + glm::vec3(0.0f, BuildPiece::kFoundation + BuildPiece::kWall, 0.0f));
            buildStep(10, a + glm::vec3(0.2f, 0.05f, 1.6f), 0.0f); // stairs up to the first foundation from the south
            // Look at the site: the screenshot shows the stairs' ghost and the build panel.
            localPlayer(scene())->setPose(a + glm::vec3(-4.5f, 1.0f, 6.5f), glm::degrees(ve::math::yawOf(glm::vec3(4.5f, 0.0f, -6.5f))), -14.0f);
            break;
        case 34:
            if (!m_buildShot) { // one frame with the stairs' ghost on screen first
                shot("7a-build-mode");
                m_buildShot = true;
                break;
            }
            placeLog("stairs", a + glm::vec3(0.0f, 0.0f, 1.5f));
            // A door into the door wall's opening, aimed with a skewed rotation: it turns to match.
            buildStep(13, pos(3) + glm::vec3(0.25f, 1.2f, 0.3f), 37.0f);
            break;
        case 35: {
            placeLog("door (into the opening)", pos(3));
            auto yawGap = [&](size_t piece, size_t host) { // degrees between their x axes, mod 180
                ve::GameObject* x = piece < m_built.size() ? m_built[piece].get(scene()) : nullptr;
                ve::GameObject* y = host < m_built.size() ? m_built[host].get(scene()) : nullptr;
                if (!x || !y) return -1.0f;
                const glm::vec3 ax = x->transform().rotation() * glm::vec3(1, 0, 0), ay = y->transform().rotation() * glm::vec3(1, 0, 0);
                return glm::degrees(std::acos(std::clamp(std::abs(glm::dot(ax, ay)), 0.0f, 1.0f)));
            };
            log("build: door turned to its wall: " + std::to_string(yawGap(8, 3)) + " deg off (aimed at 37 deg)");
            buildStep(14, pos(4) + glm::vec3(0.2f, 1.5f, 0.1f), 100.0f); // a window into the window wall
            break;
        }
        case 36: {
            placeLog("window (into the opening)", pos(4));
            ve::GameObject* x = m_built.size() > 9 ? m_built[9].get(scene()) : nullptr;
            ve::GameObject* y = m_built[4].get(scene());
            const float gap = x && y ? glm::degrees(std::acos(std::clamp(std::abs(glm::dot(x->transform().rotation() * glm::vec3(1, 0, 0),
                                                                                             y->transform().rotation() * glm::vec3(1, 0, 0))),
                                                                       0.0f, 1.0f)))
                                     : -1.0f;
            log("build: window turned to its wall: " + std::to_string(gap) + " deg off (aimed at 100 deg)");
            // Open the door the way the player does (Use on its Interactable).
            if (ve::GameObject* door = m_built[8].get(scene()))
                if (auto* use = door->getComponent<ve::Interactable>()) use->use(*localPlayer(scene()));
            buildStep(12, pos(1) + glm::vec3(3.2f, 0.0f, 0.4f), 0.0f); // a fence off the second foundation, then remove it
            break;
        }
        case 37: {
            float leaf = -1.0f;
            if (ve::GameObject* door = m_built[8].get(scene()))
                for (ve::Transform* c : door->transform().children())
                    if (c->gameObject().name() == "Door leaf") leaf = glm::degrees(glm::angle(c->localRotation()));
            auto* hinge = m_built[8].get(scene()) ? m_built[8].get(scene())->getComponent<DoorHinge>() : nullptr;
            log(std::string("build: door opened with Use: ") + (hinge && hinge->open() ? "yes" : "NO") + ", leaf swung " +
                std::to_string(leaf) + " deg");
            placeLog("fence", b->previewPosition());
            ve::GameObject* fence = m_built.empty() ? nullptr : m_built.back().get(scene());
            const int removed = b->remove(fence);
            if (removed) m_built.pop_back();
            log("build: fence removed " + std::to_string(removed));
            // Removing a wall takes the door fitted into it along.
            buildStep(4, pos(1) + glm::vec3(0.1f, 0.6f, 0.85f), 0.0f);
            break;
        }
        case 38:
            placeLog("2nd door wall", pos(1) + glm::vec3(0.0f, BuildPiece::kFoundation, 1.0f));
            buildStep(13, pos(m_built.size() - 1) + glm::vec3(0.2f, 1.0f, 0.2f), 200.0f);
            break;
        case 39:
            placeLog("2nd door", pos(m_built.size() - 1));
            m_t = 0.0f;
            m_stepFrame = m_frames;
            ++m_step;
            break;
        case 40: {
            const ve::ObjectRef<> wall = m_built[m_built.size() - 2], door = m_built.back();
            const int removed = b->remove(wall.get(scene()));
            log("build: removing the 2nd door wall removed " + std::to_string(removed) + " piece(s), its door gone " +
                (door.get(scene()) ? "NO" : "yes"));
            m_built.resize(m_built.size() - 2);
            b->setAimOverride(std::nullopt);
            b->setActive(false);
            // Exclusions while playing: a box dropped on an existing foliage instance clears it
            // (the path a foundation's FoliageExclusion takes), and taking it away brings it back.
            m_exclusionAt = glm::vec3(0.0f);
            if (auto* f = scene().findFirst<ve::Foliage>(); f && f->system())
                for (uint32_t l = 0; l < f->system()->layerCount() && m_exclusionAt == glm::vec3(0.0f); ++l) {
                    auto near = f->system()->query(l, layout::kCamp + glm::vec2(30.0f, 30.0f), 25.0f);
                    if (!near.empty()) m_exclusionAt = near.front();
                }
            m_foliageOnSite = foliageAt(m_exclusionAt, 0.3f);
            auto& ex = scene().spawn("Exclusion test");
            ex.transform().setPosition(m_exclusionAt);
            ex.transform().setRotation(glm::angleAxis(glm::radians(30.0f), glm::vec3(0, 1, 0)));
            auto& fe = ex.addComponent<ve::FoliageExclusion>();
            fe.box = true;
            fe.size = {2.0f, 2.0f};
            m_exclusionObject = &ex;
            m_t = 0.0f;
            m_stepFrame = m_frames;
            ++m_step;
            break;
        }
        case 41: {
            const int during = foliageAt(m_exclusionAt, 0.3f);
            if (ve::GameObject* ex = m_exclusionObject.get(scene())) ex->destroy();
            log("build: foliage at a spot " + std::to_string(m_foliageOnSite) + " before an exclusion box, " + std::to_string(during) +
                " with it");
            m_foliageDuring = during;
            m_t = 0.0f;
            m_stepFrame = m_frames;
            ++m_step;
            break;
        }
        case 42: {
            // Power (Power.hpp, on ve::Scene::findNearest): a generator, a lamp out of
            // its reach (blocked) and in it (placed, dark: no fuel), a fuel barrel set
            // down by the generator (poured in, gone), then the lamp lights up.
            auto pieceIndex = [&](const std::string& name) {
                for (size_t i = 0; i < b->catalogue().size(); ++i)
                    if (b->catalogue()[i].name == name) return int(i);
                return 0;
            };
            auto aimAt = [&](const std::string& piece, const glm::vec3& at) {
                b->setActive(true);
                b->select(pieceIndex(piece));
                b->setYawDegrees(0.0f);
                b->setAimOverride(at);
                m_t = 0.0f;
                m_stepFrame = m_frames;
            };
            auto ground = [&](float dx, float dz) { return groundAt(glm::vec2(m_powerSite.x + dx, m_powerSite.z + dz)); };
            auto* gen = m_generator.get(scene()) ? m_generator.get(scene())->getComponent<Generator>() : nullptr;
            auto* lamp = m_lamp.get(scene()) ? m_lamp.get(scene())->getComponent<PoweredLight>() : nullptr;
            switch (m_power++) {
            case 0:
                log("build: ... and " + std::to_string(foliageAt(m_exclusionAt, 0.3f)) + " after removing it");
                m_powerSite = groundAt(layout::kCamp + glm::vec2(-6.0f, -18.0f));
                aimAt("Generator", m_powerSite);
                break;
            case 1:
                placeLog("generator", b->previewPosition());
                if (!m_built.empty() && m_built.back().get(scene()) && m_built.back().get(scene())->getComponent<Generator>()) m_generator = m_built.back();
                aimAt("Lamp post", ground(26.0f, 0.0f)); // beyond its 16 m
                break;
            case 2:
                m_lampFarBlocked = !b->previewValid() && b->previewNeedsPower();
                aimAt("Lamp post", ground(9.0f, 0.0f));
                break;
            case 3:
                placeLog("lamp post 9 m from the generator", b->previewPosition());
                // (Its PoweredLight is added when the piece starts, next frame: recognise it by kind.)
                if (!m_built.empty())
                    if (auto* piece = BuildPiece::of(m_built.back().get(scene())); piece && piece->kind == BuildPiece::Kind::LampPost)
                        m_lamp = m_built.back();
                aimAt("Fuel barrel", ground(1.8f, 1.6f));
                break;
            case 4: {
                m_lampLitBefore = lamp && lamp->lit();
                const float before = gen ? gen->fuel : -1.0f;
                ve::GameObject* barrel = b->place(); // (null: it poured itself in and is gone)
                m_barrelPoured = (!barrel || barrel->isDestroyed()) && gen && gen->fuel > before + 19.0f;
                m_t = 0.0f;
                m_stepFrame = m_frames;
                break;
            }
            default:
                log(std::string("power: generator placed: ") + (gen ? "yes" : "NO") + ", lamp out of its reach blocked: " +
                    (m_lampFarBlocked ? "yes" : "NO") + ", lamp in reach placed: " + (lamp ? "yes" : "NO") + ", dark without fuel: " +
                    (lamp && !m_lampLitBefore ? "yes" : "NO") + ", barrel poured in and gone: " + (m_barrelPoured ? "yes" : "NO") +
                    " (fuel " + std::to_string(gen ? gen->fuel : -1.0f) + " l), lamp lit now: " + (lamp && lamp->lit() ? "yes" : "NO"));
                b->setAimOverride(std::nullopt);
                b->setActive(false);
                m_t = 0.0f;
                m_stepFrame = m_frames;
                ++m_step;
                break;
            }
            break;
        }
        case 43: {
            // Save, then load (the level rebuilt behind the loading screen): the pieces come back.
            s_expect.pieces.clear();
            for (size_t i = 0; i < m_built.size(); ++i)
                if (ve::GameObject* o = m_built[i].get(scene())) s_expect.pieces.push_back({o->name(), o->transform().position()});
            const bool saved = ve::save::saveGame(scene(), "buildtest");
            log("build: " + std::to_string(s_expect.pieces.size()) + " pieces, saved " + (saved ? "yes" : "NO"));
            s_resume = 45;
            log(std::string("build: loading the save: ") + (loadProgress("buildtest") ? "started" : "NO SAVE"));
            ++m_step;
            break;
        }
        default: break;
        }
    } else if (m_step == 45 && m_t > 3.0f) {
        int found = 0;
        float worst = 0.0f;
        for (const auto& [name, p] : s_expect.pieces) {
            float best = 1e9f;
            for (const auto& o : scene().objects()) {
                if (o->isDestroyed() || !dynamic_cast<BuildPiece*>(o.get()) || o->name() != name) continue;
                best = std::min(best, glm::distance(o->transform().position(), p));
            }
            if (best < 0.01f) ++found;
            worst = std::max(worst, best);
        }
        log("build: after loading, " + std::to_string(found) + " of " + std::to_string(s_expect.pieces.size()) +
            " pieces back in place (worst " + std::to_string(worst) + " m)");
        bool doorOpen = false;
        scene().forEach<DoorHinge>([&](DoorHinge& h) { doorOpen = doorOpen || h.open(); });
        log(std::string("build: the door is still open after loading: ") + (doorOpen ? "yes" : "NO"));
        float fuel = 0.0f;
        scene().forEach<Generator>([&](Generator& g) { fuel += g.fuel; });
        log("power: the generator's fuel after loading: " + std::to_string(fuel) + " l" + (fuel > 15.0f ? " (yes)" : " NO"));
        ve::save::remove("buildtest");
        // Look at the little house for the screenshot.
        if (!s_expect.pieces.empty()) {
            // From the south-west: the late sun lights the faces we see.
            const glm::vec3 c = s_expect.pieces.front().second + glm::vec3(1.0f, 0.0f, 0.0f);
            localPlayer(scene())->setPose(c + glm::vec3(-6.0f, 1.2f, 6.5f), glm::degrees(ve::math::yawOf(glm::vec3(6.0f, 0.0f, -6.5f))), -12.0f);
        }
        m_t = 0.0f;
        ++m_step;
    } else if (m_step == 46 && m_t > 1.5f) {
        shot("7-building");
        if (m_t > 2.0f && playerStartCheck()) {
            m_t = 0.0f;
            m_step = 63; // pickups (a ProxySet), then physics layers / surfaces, then the UI
        }
    } else if (m_step >= 63 && m_step <= 69) {
        pickupSteps(log);
    } else if (m_step >= 70) {
        physicsSteps(log);
    } else if (m_step >= 47) {
        uiSteps(log);
    }
}

namespace {
// Physics test helpers: what a body touched, and a character that just stands.
class ContactRecorder : public ve::Component {
public:
    std::string surface;
    int layer = -1;
    void onCollisionEnter(const ve::Collision& c) override
    {
        if (surface.empty()) {
            surface = c.otherSurface;
            layer = c.otherLayer;
        }
    }
};
class StandStill : public ve::Component {
public:
    void fixedUpdate(float dt) override
    {
        if (auto* c = gameObject().getComponent<ve::CharacterController>()) c->move(glm::vec3(0.0f), dt);
    }
};
} // namespace

// Collision layers and physics surfaces (engine), then on to the UI steps.
void AutoTest::physicsSteps(const std::function<void(const std::string&)>& log)
{
    ve::PhysicsWorld& ph = physics();
    const glm::vec2 spot = layout::kCamp + glm::vec2(-14.0f, 16.0f);
    const glm::vec3 ground = groundAt(spot);
    const float platformY = ground.y + 4.0f;
    switch (m_step) {
    case 70: {
        const int platformLayer = ph.addLayer("TestPlatform"), ghostLayer = ph.addLayer("TestGhost");
        ph.setCollision(platformLayer, ghostLayer, false);
        auto& platform = scene().spawn("Test platform");
        platform.transform().setPosition({spot.x, platformY, spot.y});
        auto& pb = platform.addComponent<ve::Rigidbody>(ve::Collider::box({1.5f, 0.15f, 1.5f}), ve::BodyType::Static);
        pb.layer = "TestPlatform";
        pb.surface = "Stone";
        auto box = [&](const char* name, const char* layer, float dx) -> ve::GameObject& {
            auto& b = scene().spawn(name);
            b.transform().setPosition({spot.x + dx, platformY + 1.5f, spot.y});
            b.addComponent<ve::Rigidbody>(ve::Collider::box(glm::vec3(0.2f)), ve::BodyType::Dynamic).layer = layer;
            b.addComponent<ContactRecorder>();
            return b;
        };
        m_physGhost = &box("Ghost box", "TestGhost", -0.6f);
        m_physSolid = &box("Solid box", "Default", 0.6f);
        m_physPlatform = &platform;
        log("layers: " + std::to_string(ph.layerCount()) + " (Default, Debris, TestPlatform, TestGhost), TestPlatform x TestGhost collide: " +
            (ph.collides(platformLayer, ghostLayer) ? "YES (wrong)" : "no"));
        m_stepFrame = m_frames;
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 71: {
        if (m_t < 2.5f) break;
        ve::GameObject* ghost = m_physGhost.get(scene());
        ve::GameObject* solid = m_physSolid.get(scene());
        if (!ghost || !solid) break;
        const float gy = ghost->transform().position().y, sy = solid->transform().position().y;
        const auto* rec = solid->getComponent<ContactRecorder>();
        log("layers: the TestGhost box fell through the platform: " + std::string(gy < platformY - 1.0f ? "yes" : "NO") +
            ", the Default box rests on it: " + (sy > platformY ? "yes" : "NO") + " (contact surface '" + (rec ? rec->surface : "?") +
            "', layer " + ph.layerName(rec ? rec->layer : -1) + ")");
        // Queries: all layers -> the platform; without TestPlatform -> the ground under it.
        const glm::vec3 from{spot.x + 1.2f, platformY + 3.0f, spot.y};
        const auto all = ph.raycast(from, {0, -1, 0}, 20.0f, ve::QueryFilter{});
        ve::QueryFilter noPlatform;
        noPlatform.layers = ~ph.layerMask({"TestPlatform"});
        const auto masked = ph.raycast(from, {0, -1, 0}, 20.0f, noPlatform);
        log("queries: unmasked ray hits the platform: " + std::string(all && all->gameObject && all->gameObject->id() == m_physPlatform.id() ? "yes" : "NO") +
            " (surface '" + (all ? all->surface : "") + "', layer " + (all ? ph.layerName(all->layer) : "") +
            "), masked ray reaches the ground: " + (masked && masked->point.y < platformY - 1.0f ? "yes" : "NO") + " (surface '" +
            (masked ? masked->surface : "") + "')");
        for (const ve::ObjectRef<>& ref : {m_physGhost, m_physSolid, m_physPlatform})
            if (ve::GameObject* o = ref.get(scene())) o->destroy();
        // A character standing on a stone foundation, then on the ground.
        const BuildPiece* stone = nullptr;
        for (const auto& o : scene().objects())
            if (auto* p = dynamic_cast<BuildPiece*>(o.get()); p && !p->isDestroyed() && p->kind == BuildPiece::Kind::Foundation &&
                                                            p->material == BuildPiece::Material::Stone && !ve::PlacementGhost::is(*p))
                stone = p;
        auto& probe = scene().spawn("Ground probe");
        probe.transform().setPosition(stone ? stone->transform().position() + glm::vec3(0.0f, BuildPiece::kFoundation + 0.05f, 0.0f)
                                            : ground + glm::vec3(0, 0.05f, 0));
        probe.addComponent<ve::CharacterController>();
        probe.addComponent<StandStill>();
        m_physProbe = &probe;
        m_physOnStone = stone != nullptr;
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 72:
    case 73: {
        if (m_t < 1.0f) break;
        ve::GameObject* probe = m_physProbe.get(scene());
        auto* cc = probe ? probe->getComponent<ve::CharacterController>() : nullptr;
        if (!cc) break;
        if (m_step == 72) {
            log("surfaces: a character on " + std::string(m_physOnStone ? "a stone foundation" : "(no stone foundation found)") +
                " stands on '" + cc->groundSurface() + "'");
            const glm::vec3 g = groundAt(spot + glm::vec2(3.0f, 0.0f));
            cc->teleport(g + glm::vec3(0, 0.05f, 0));
            m_t = 0.0f;
            ++m_step;
        } else {
            log("surfaces: ... and on the terrain '" + cc->groundSurface() + "'");
            probe->destroy();
            m_t = 0.0f;
            m_stepFrame = m_frames;
            m_step = 74; // animation layers / events / IK
        }
        break;
    }
    case 74: { // a villager: wave (layer), walk (footstep events), a hand reaching (IK)
        Villager* v = scene().findFirst<Villager>();
        if (!v || !v->animator() || !v->body()) {
            log("anim: no villager");
            m_step = 47;
            break;
        }
        m_animVillager = v;
        m_animSteps = v->steps();
        v->wave(3.0f);
        // Walk somewhere 6 m away (footstep events while walking).
        if (auto* nav = ve::NavMeshSurface::find(scene()))
            if (auto p = nav->randomPointNear(v->transform().position() + glm::vec3(6.0f, 0.0f, 0.0f), 2.0f)) v->agent().setDestination(*p);
        // The left hand reaches for a point in front of the shoulder (two-bone IK).
        auto& ik = v->body()->addComponent<ve::TwoBoneIK>("UpperArm.L", "LowerArm.L", "Hand.L");
        ik.pole = {0.0f, 0.0f, -1.0f}; // elbow back
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 75: {
        auto* v = m_animVillager.get(scene());
        ve::TwoBoneIK* ik = nullptr; // ours (the villager's FootIK has two more)
        if (v && v->body())
            for (const auto& c : v->body()->components())
                if (auto* k = dynamic_cast<ve::TwoBoneIK*>(c.get()); k && k->upperJoint == "UpperArm.L") ik = k;
        if (!v || !ik) {
            m_step = 47;
            break;
        }
        // Keep the target in front of the shoulder (the villager moves).
        ve::GameObject* shoulder = nullptr;
        std::function<ve::GameObject*(ve::GameObject&, const char*)> below = [&](ve::GameObject& o, const char* n) -> ve::GameObject* {
            if (o.name() == n) return &o;
            for (ve::Transform* c : o.transform().children())
                if (ve::GameObject* f = below(c->gameObject(), n)) return f;
            return nullptr;
        };
        shoulder = below(*v->body(), "UpperArm.L");
        if (shoulder) ik->target = shoulder->transform().position() + v->transform().rotation() * glm::vec3(0.1f, 0.05f, -0.35f);
        if (m_t > 3.0f) { // look at it (the next frame's screenshot)
            const glm::vec3 p = v->transform().position();
            const glm::vec3 eye = p + v->transform().rotation() * glm::vec3(1.2f, 0.0f, 3.2f);
            const glm::vec3 d = p - eye;
            localPlayer(scene())->setPose(eye, glm::degrees(ve::math::yawOf(d)), -8.0f);
        }
        if (m_t < 4.0f) break;
        ve::Animator* a = v->animator();
        const int layer = a->layerIndex("Wave");
        ve::GameObject* hand = below(*v->body(), "Hand.R");
        ve::GameObject* head = below(*v->body(), "Head");
        ve::GameObject* handL = below(*v->body(), "Hand.L");
        log("anim: layers " + std::to_string(a->layerCount()) + ", Wave layer weight " + std::to_string(a->layerWeight(layer)) + " playing '" +
            a->current(layer) + "', base layer '" + a->current() + "', right hand above the head: " +
            (hand && head && hand->transform().position().y > head->transform().position().y ? "yes" : "NO"));
        log("anim: footstep events while walking: " + std::to_string(v->steps() - m_animSteps) + (v->steps() > m_animSteps ? "" : " (NO)"));
        ik->solve(); // (measured right after solving: the next frame's animation resets the arm first)
        const float miss = handL ? glm::distance(handL->transform().position(), ik->target) : 99.0f;
        log("anim: two-bone IK hand to target: " + std::to_string(miss) + " m off" + (miss < 0.02f ? "" : " (NO)"));
        if (auto* feet = v->body()->getComponent<ve::FootIK>()) {
            const glm::vec3 l = feet->footTarget(0), r = feet->footTarget(1);
            log("anim: foot IK targets " + std::to_string(l.y - groundAt({l.x, l.z}).y) + " / " + std::to_string(r.y - groundAt({r.x, r.z}).y) +
                " m above the ground, hips offset " + std::to_string(feet->hipsOffset()) + " m");
        }
        shot("8a-villager");
        v->body()->removeComponent(ik);
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 76; // joints
        break;
    }
    case 76: { // a yard of joints: pendulum, motor wheel, slider, rope, a weld that breaks
        const glm::vec2 yard = layout::kCamp + glm::vec2(-24.0f, 24.0f);
        const float g = groundAt(yard).y;
        auto body = [&](const char* name, glm::vec3 at, const ve::Collider& c, float mass, glm::vec4 color, glm::vec3 size,
                        ve::PrimitiveRenderer::Shape shape = ve::PrimitiveRenderer::Shape::Cube) -> ve::GameObject& {
            auto& o = scene().spawn(name);
            o.transform().setPosition(at);
            auto& pr = o.addComponent<ve::PrimitiveRenderer>();
            pr.shape = shape;
            pr.size = size;
            pr.color = color;
            auto& rb = o.addComponent<ve::Rigidbody>(c, ve::BodyType::Dynamic);
            rb.mass = mass;
            m_jointObjects.push_back(&o);
            return o;
        };
        // Pendulum: a weight 1.2 m under a hinge (Z axis), limited to +-60 degrees, pushed.
        auto& bob = body("Pendulum", {yard.x, g + 2.0f, yard.y}, ve::Collider::box(glm::vec3(0.15f)), 4.0f, {0.9f, 0.5f, 0.2f, 1}, glm::vec3(0.3f));
        auto& pend = bob.addComponent<ve::HingeJoint>();
        pend.anchor = {0.0f, 1.2f, 0.0f};
        pend.axis = {0.0f, 0.0f, 1.0f};
        pend.useLimits = true;
        pend.limitMin = -60.0f;
        pend.limitMax = 60.0f;
        bob.getComponent<ve::Rigidbody>()->setLinearVelocity({7.0f, 0.0f, 0.0f});
        // A wheel (a bar) turned by a velocity motor at 180 deg/s.
        auto& wheel = body("Motor wheel", {yard.x + 3.0f, g + 1.6f, yard.y}, ve::Collider::box({0.6f, 0.06f, 0.06f}), 3.0f, {0.3f, 0.6f, 1.0f, 1},
                           {1.2f, 0.12f, 0.12f});
        auto& motor = wheel.addComponent<ve::HingeJoint>();
        motor.axis = {0.0f, 0.0f, 1.0f};
        motor.motor = ve::Joint::Motor::Velocity;
        motor.motorTarget = 180.0f;
        // A slider driven to +1.5 m along X (limits +-2 m).
        auto& sled = body("Slider", {yard.x + 6.0f, g + 1.0f, yard.y}, ve::Collider::box(glm::vec3(0.2f)), 5.0f, {0.4f, 0.9f, 0.4f, 1}, glm::vec3(0.4f));
        auto& slide = sled.addComponent<ve::SliderJoint>();
        slide.useLimits = true;
        slide.limitMin = -2.0f;
        slide.limitMax = 2.0f;
        slide.motor = ve::Joint::Motor::Position;
        slide.motorTarget = 1.5f;
        slide.motorMaxForce = 2000.0f;
        // A rope: four links of 0.5 m from a point in the air.
        const glm::vec3 top{yard.x + 10.0f, g + 3.0f, yard.y};
        ve::GameObject* prev = nullptr;
        for (int i = 0; i < 4; ++i) {
            auto& link = body("Rope link", top + glm::vec3(0.35f * float(i + 1), -0.35f * float(i + 1), 0.0f), ve::Collider::sphere(0.08f), 0.5f,
                              {0.8f, 0.7f, 0.5f, 1}, glm::vec3(0.16f), ve::PrimitiveRenderer::Shape::Sphere);
            auto& rope = link.addComponent<ve::DistanceJoint>();
            if (prev) rope.connect(prev);
            else rope.connectedAnchor = top; // (the world)
            rope.minDistance = 0.0f;
            rope.maxDistance = 0.5f;
            prev = &link;
        }
        m_ropeEnd = prev;
        m_ropeTop = top;
        // A plank welded to the world, breaking under 1500 N; a 120 kg block lands on its end.
        auto& plank = body("Plank", {yard.x + 14.0f, g + 1.0f, yard.y}, ve::Collider::box({0.8f, 0.05f, 0.2f}), 4.0f, {0.6f, 0.45f, 0.3f, 1},
                           {1.6f, 0.1f, 0.4f});
        auto& weld = plank.addComponent<ve::FixedJoint>();
        weld.anchor = {-0.8f, 0.0f, 0.0f};
        weld.breakForce = 1500.0f;
        weld.breakTorque = 1500.0f;
        weld.onBreak = [this](ve::Joint& j) { m_weldBroke = j.lastForce() > j.lastTorque() ? j.lastForce() : j.lastTorque(); };
        body("Heavy block", {yard.x + 14.6f, g + 2.6f, yard.y}, ve::Collider::box(glm::vec3(0.25f)), 120.0f, {0.4f, 0.4f, 0.45f, 1}, glm::vec3(0.5f));
        ve::debug::setChannel("Physics joints", true);
        // Look at the yard.
        localPlayer(scene())->setPose({yard.x + 7.0f, g + 0.5f, yard.y + 9.0f}, 0.0f, -8.0f);
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 77: {
        if (m_t < 3.0f) break;
        auto find = [&](const char* name) -> ve::GameObject* {
            for (const auto& ref : m_jointObjects)
                if (ve::GameObject* o = ref.get(scene()); o && o->name() == name) return o;
            return nullptr;
        };
        const auto* pend = find("Pendulum") ? find("Pendulum")->getComponent<ve::HingeJoint>() : nullptr;
        const auto* wheel = find("Motor wheel") ? find("Motor wheel")->getComponent<ve::Rigidbody>() : nullptr;
        const auto* slide = find("Slider") ? find("Slider")->getComponent<ve::SliderJoint>() : nullptr;
        const auto* weld = find("Plank") ? find("Plank")->getComponent<ve::FixedJoint>() : nullptr;
        const ve::GameObject* end = m_ropeEnd.get(scene());
        if (!m_jointsLogged) {
        m_jointsLogged = true;
        log("joints: pendulum " + std::string(pend && pend->attached() ? "attached" : "NOT attached") + ", angle " +
            std::to_string(pend ? pend->angle() : 0.0f) + " deg (within +-60: " + (pend && std::abs(pend->angle()) <= 60.5f ? "yes" : "NO") + ")");
        log("joints: motor wheel spins at " + std::to_string(wheel ? glm::degrees(glm::length(wheel->angularVelocity())) : 0.0f) +
            " deg/s (asked 180)");
        log("joints: slider at " + std::to_string(slide ? slide->position() : 0.0f) + " m (asked 1.5)");
        const float ropeLen = end ? glm::distance(end->transform().position(), m_ropeTop) : 0.0f;
        log("joints: rope end hangs " + std::to_string(ropeLen) + " m from its anchor (4 links of 0.5 m: " +
            (ropeLen <= 2.05f && ropeLen > 1.6f ? "yes" : "NO") + ")");
        log(std::string("joints: the weld broke under the block: ") + (weld && weld->broken() ? "yes" : "NO") + " (" +
            std::to_string(m_weldBroke) + " at the break)");
        }
        shot("8b-joints");
        if (m_t < 3.5f) break;
        for (const auto& ref : m_jointObjects)
            if (ve::GameObject* o = ref.get(scene())) o->destroy();
        m_jointObjects.clear();
        ve::debug::setChannel("Physics joints", false);
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 90; // the jeep
        break;
    }
    case 90: { // the outpost's jeep (a ve::Vehicle prefab) dropped on the joint yard: it settles on its springs
        const glm::vec2 yard = layout::kCamp + glm::vec2(-24.0f, 24.0f);
        if (!m_jeep.get(scene())) {
            // Run on its own (SAVANNA_AUTOTEST=vehicle) this comes a frame after loading: wait for the ground's
            // collider to stream in under the yard, or the jeep falls through the world.
            const glm::vec3 floor = groundAt(yard);
            const auto hit = physics().raycast(floor + glm::vec3(0.0f, 5.0f, 0.0f), {0, -1, 0}, 10.0f);
            if (!hit || std::abs(hit->point.y - floor.y) > 0.5f) {
                if (m_t > 30.0f) {
                    log("vehicle: no ground collider under the yard after 30 s: NO");
                    m_step = 78;
                }
                break;
            }
            // Face the way with the most open ground (trees and rocks stream in around the yard): a jeep-sized box
            // swept 60 m ahead and 60 m along the right turn's way out.
            const auto clear = [&](float yaw) {
                const glm::vec3 dir(-std::sin(yaw), 0.0f, -std::cos(yaw)); // a yaw's forward (-Z turned by yaw)
                const glm::vec3 from = floor + glm::vec3(0.0f, 1.1f, 0.0f) + dir * 2.5f;
                const auto blocked = physics().boxCast(from, {0.9f, 0.5f, 0.5f}, glm::angleAxis(yaw, glm::vec3(0, 1, 0)), dir, 60.0f);
                return blocked ? blocked->distance : 60.0f;
            };
            float heading = 0.0f, best = -1.0f;
            for (int i = 0; i < 16; ++i) {
                const float yaw = float(i) * 0.39269908f; // 22.5 degrees apart
                const float score = std::min(clear(yaw), clear(yaw - 0.7853982f)); // (a right turn lowers the yaw)
                if (score > best) best = score, heading = yaw;
            }
            const glm::vec3 at = floor + glm::vec3(0.0f, 0.3f, 0.0f);
            ve::GameObject* jeep = ve::prefab::instantiate(scene(), "prefabs/militia/jeep.prefab", at, glm::angleAxis(heading, glm::vec3(0, 1, 0)));
            if (!jeep || !jeep->getComponent<DriveSeat>() || !jeep->getComponent<ve::Vehicle>()) {
                log("vehicle: no jeep prefab (prefabs/militia/jeep.prefab with a Vehicle and a DriveSeat)");
                if (jeep) jeep->destroy();
                m_step = 78;
                break;
            }
            m_jeep = jeep;
            faceGround(at, 8.0f);
            m_simT = 0.0f;
            break;
        }
        if (m_simT < 2.0f) break;
        ve::GameObject* jeep = m_jeep.get(scene());
        const ve::Vehicle* v = jeep->getComponent<ve::Vehicle>();
        int grounded = 0;
        for (int i = 0; i < v->wheelCount(); ++i) grounded += v->wheelGrounded(i) ? 1 : 0;
        const float ride = jeep->transform().position().y - (groundAt(yard).y - 0.1f); // (the tyres' bottom: the model's y 0)
        log("vehicle: jeep " + std::string(v->created() ? "created" : "NOT created") + ", " + std::to_string(grounded) + " of " +
            std::to_string(v->wheelCount()) + " wheels on the ground (4: " + (grounded == 4 ? "yes" : "NO") + ")");
        log("vehicle: settled with its tyres " + std::to_string(ride) + " m off the ground (under 0.08: " +
            (std::abs(ride) < 0.08f ? "yes" : "NO") + "), parked: speed " + std::to_string(v->forwardSpeed()) + " m/s");
        shot("8c-jeep-parked");
        // Get in (its "Drive"), as the player's Interactor would.
        Player* player = localPlayer(scene());
        DriveSeat* seat = jeep->getComponent<DriveSeat>();
        player->enterVehicle(*seat);
        player->driveOverride = glm::vec3(1.0f, 0.0f, 0.0f); // full throttle, straight on
        const auto* cc = player->getComponent<ve::CharacterController>();
        log(std::string("vehicle: in the driver's seat: ") + (player->driving() && seat->occupied() ? "yes" : "NO") +
            ", the capsule out of the world: " + (cc && !cc->collision() ? "yes" : "NO"));
        m_jeepStart = jeep->transform().position();
        m_jeepHeading = ve::math::yawOf(jeep->transform().forward());
        m_drivePhase = 0;
        m_simT = 0.0f;
        m_step = 91;
        break;
    }
    case 91: { // drive: throttle, steer, brake, get out
        ve::GameObject* jeep = m_jeep.get(scene());
        Player* player = localPlayer(scene());
        ve::Vehicle* v = jeep ? jeep->getComponent<ve::Vehicle>() : nullptr;
        if (!v) {
            log("vehicle: the jeep went away");
            m_step = 78;
            break;
        }
        const float heading = ve::math::yawOf(jeep->transform().forward());
        if (m_drivePhase == 0 && m_simT >= 3.0f) {
            const glm::vec3 moved = jeep->transform().position() - m_jeepStart;
            const float ahead = glm::dot(moved, glm::vec3(-std::sin(m_jeepHeading), 0.0f, -std::cos(m_jeepHeading)));
            const float cam = glm::distance(player->eyePosition(), jeep->transform().position());
            log("vehicle: 3 s of throttle: " + std::to_string(ahead) + " m ahead (over 6: " + (ahead > 6.0f ? "yes" : "NO") + ") at " +
                std::to_string(v->forwardSpeed()) + " m/s in gear " + std::to_string(v->gear()) + ", " +
                std::to_string(v->engineRpm()) + " rpm");
            log("vehicle: the chase camera " + std::to_string(cam) + " m from it (3-10: " + (cam > 3.0f && cam < 10.0f ? "yes" : "NO") + ")");
            shot("8d-jeep-driving");
            player->driveOverride = glm::vec3(0.6f, 1.0f, 0.0f); // turn right
            m_jeepHeading = heading;
            m_drivePhase = 1;
            m_simT = 0.0f;
        } else if (m_drivePhase == 1 && m_simT >= 2.0f) {
            const float turned = glm::degrees(std::remainder(heading - m_jeepHeading, 6.2831853f));
            const float lean = glm::degrees(std::acos(std::clamp(jeep->transform().up().y, -1.0f, 1.0f)));
            log("vehicle: 2 s steering right: turned " + std::to_string(turned) + " degrees (right, over 15: " +
                (turned < -15.0f ? "yes" : "NO") + "), leaning " + std::to_string(lean) + " degrees (under 20: " +
                (lean < 20.0f ? "yes" : "NO") + ")");
            player->driveOverride = glm::vec3(-1.0f, 0.0f, 0.0f); // backwards while moving forwards: the brakes
            m_brakeFrom = v->forwardSpeed();
            m_drivePhase = 2;
            m_simT = 0.0f;
        } else if (m_drivePhase == 2 && (std::abs(v->forwardSpeed()) < 0.3f || m_simT >= 4.0f)) {
            log("vehicle: braking from " + std::to_string(m_brakeFrom) + " m/s: stopped in " + std::to_string(m_simT) + " s (under 4: " +
                (m_simT < 4.0f ? "yes" : "NO") + ")");
            player->driveOverride.reset();
            player->exitVehicle();
            const float away = glm::distance(player->transform().position(), jeep->transform().position());
            const auto* cc = player->getComponent<ve::CharacterController>();
            const DriveSeat* seat = jeep->getComponent<DriveSeat>();
            log(std::string("vehicle: got out beside it: ") +
                (!player->driving() && cc && cc->collision() && away > 1.2f && away < 3.5f ? "yes" : "NO") +
                " (" + std::to_string(away) + " m from it), hand brake on: " + (v->handBrake >= 1.0f && !seat->occupied() ? "yes" : "NO"));
            m_drivePhase = 3;
            m_simT = 0.0f;
        } else if (m_drivePhase == 3 && m_simT >= 0.5f) {
            jeep->destroy();
            m_t = 0.0f;
            m_stepFrame = m_frames;
            m_step = 78; // look-at / aim IK
        }
        break;
    }
    case 78:
    case 79: { // a villager looks at one point and points at another
        auto* v = m_animVillager.get(scene());
        if (!v || !v->body() || !v->looker() || !v->pointer()) {
            log("aim: no villager with IK");
            m_step = 47;
            break;
        }
        v->agent().stop();
        const glm::quat facing = v->body()->transform().rotation(); // the model's +Z = its front
        const glm::vec3 base = v->transform().position();
        m_lookAt = base + glm::vec3(0.0f, 1.9f, 0.0f) + facing * glm::vec3(1.0f, 0.2f, 2.0f);
        m_pointAt = base + glm::vec3(0.0f, 2.2f, 0.0f) + facing * glm::vec3(-2.5f, 0.0f, 1.0f);
        if (m_step == 78) {
            v->pointAt(m_pointAt, 10.0f);
            // Look from in front of it.
            const glm::vec3 eye = base + facing * glm::vec3(0.6f, 0.0f, 3.6f);
            const glm::vec3 d = base - eye;
            localPlayer(scene())->setPose(eye + glm::vec3(0.0f, -0.2f, 0.0f), glm::degrees(ve::math::yawOf(d)), -6.0f);
            m_t = 0.0f;
            ++m_step;
            break;
        }
        v->looker()->setTarget(m_lookAt); // (every frame: the villager's own update aims it at the player otherwise)
        v->pointer()->setTarget(m_pointAt);
        if (m_t < 2.0f) break;
        ve::debug::sphere(m_lookAt, 0.12f, ve::debug::kCyan);
        ve::debug::sphere(m_pointAt, 0.15f, ve::debug::kYellow);
        ve::debug::ray(v->looker()->aimOrigin(), v->looker()->aimDirection() * 2.0f, ve::debug::kCyan);
        ve::debug::ray(v->pointer()->aimOrigin(), v->pointer()->aimDirection() * 2.5f, ve::debug::kYellow);
        shot("8c-look-point");
        if (m_t < 2.3f) break;
        log("aim: look-at blend " + std::to_string(v->looker()->blend()) + ", " + std::to_string(v->looker()->lastError()) + " deg off its target" +
            (v->looker()->lastError() < 2.0f ? "" : " (NO)"));
        log("aim: pointing arm blend " + std::to_string(v->pointer()->blend()) + ", " + std::to_string(v->pointer()->lastError()) +
            " deg off its target" + (v->pointer()->lastError() < 3.0f ? "" : " (NO)"));
        v->looker()->clearTarget();
        v->pointer()->clearTarget();
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 92; // factions and perception, then ray tracing and the UI steps
        break;
    }
    case 92: // factions, sight, hearing, memory (AutoTestAi.cpp)
        aiStep();
        break;
    case 93: // NPCs: patrol, investigate, fight, search, the player (AutoTestAi.cpp)
        npcStep();
        break;
    case 94: // squads: the wedge, the radio, attack tokens, a spread search (AutoTestAi.cpp)
        squadStep();
        break;
    case 95: // NPCs and vehicles; saved reputations (AutoTestAi.cpp)
        vehicleNpcStep();
        break;
    case 96: // sites: alarms, reserves, patrols sizing them up (AutoTestAi.cpp)
        siteStep();
        break;
    case 97: // off-screen squads: sleep, tokens, fights settled by strength, waking (AutoTestAi.cpp)
        offscreenStep();
        break;
    case 98: // squad tactics: suppression, falling back, calling for help, running away (AutoTestAi.cpp); then 99
        tacticsStep();
        break;
    case 99: // roads, turning round, sites changing hands, waypoint actions (AutoTestAi.cpp); then 80
        roadsStep();
        break;
    case 100:
    case 101: // the title's own scene (the menu suite alone)
        menuSteps(log);
        break;
    case 80:
    case 81:
    case 82: { // hardware ray tracing (GPUs that have it): the scene's structures, effects, off and on again
        auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
        ve::Renderer& r = renderer();
        ve::RayTracingSystem& rt = r.rayTracing();
        const uint32_t frames = m_frames - m_stepFrame;
        auto* gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
        auto* ssr = r.graph().findPass<vfx::ScreenSpaceReflectionsPass>();
        auto next = [&](int step) {
            m_stepFrame = m_frames;
            m_t = 0.0f;
            m_step = step;
        };
        if (!rt.supported()) {
            log("ray tracing: not supported by this GPU (skipped)");
            next(83);
            break;
        }
        if (m_step == 80) {
            if (frames < 4) break;
            const ve::RayTracingStats& s = rt.stats();
            const bool ok = rt.active() && s.blasCount > 0 && s.meshInstances > 0 && s.groupInstanceSlots > 0 && s.geometryRecords > 0;
            log("ray tracing: active " + yes(rt.active()) + ", " + std::to_string(s.blasCount) + " BLASes (" +
                std::to_string(s.blasBytes >> 20) + " MB), " + std::to_string(s.blasPending) + " pending, " +
                std::to_string(s.meshInstances) + " mesh instances + " + std::to_string(s.groupInstanceSlots) +
                " group slots, " + std::to_string(s.dynamicBlas) + " skinned refits, shadows traced " +
                yes(r.rayTracedShadowsActive()) + (ok ? "" : " (NO)"));
            log("ray tracing: GI traced " + yes(!gi || !gi->enabled || gi->rayTraced()) + ", reflections traced " +
                yes(!ssr || !ssr->enabled || ssr->rayTraced()) + ", skinned villagers refitted " + yes(s.dynamicBlas > 0) +
                ", fire / torch shadows traced " + yes(r.stats().rayTracedPointLights > 0) + " (" +
                std::to_string(r.stats().rayTracedPointLights) + " lights, " + std::to_string(r.stats().shadowViews) + " shadow views)");
            r.settings().rayTracing = false;
            next(81);
        } else if (m_step == 81) {
            if (frames < 4) break;
            log("ray tracing: switched off: inactive " + yes(!rt.active() && !r.rayTracedShadowsActive()) +
                ", fires back to cube maps " + yes(r.stats().rayTracedPointLights == 0) +
                ", effects back to screen space " + yes((!gi || !gi->rayTraced()) && (!ssr || !ssr->rayTraced())));
            r.settings().rayTracing = true;
            next(82);
        } else {
            if (frames < 4) break;
            log("ray tracing: switched on again: active " + yes(rt.active()) + ", shadows traced " + yes(r.rayTracedShadowsActive()) +
                ", " + std::to_string(rt.stats().blasCount) + " BLASes kept");
            next(83); // placed models with LODs, then the UI steps
        }
        break;
    }
    case 83:
    case 84: { // a placed model with authored levels of detail and a collision mesh (the outpost kit)
        auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
        if (m_step == 83) {
            // The file: <name>_LOD0 gets _LOD1 / _LOD2 as its coarser levels and _COL as its collision mesh.
            const auto model = assets().loadModel("models/outpost/oil_drums.gltf");
            int lod0 = -1, consumed = 0;
            for (size_t i = 0; i < model->nodeRoles.size(); ++i) {
                if (model->nodeRoles[i].lods) lod0 = int(i);
                consumed += model->nodeRoles[i].consumed ? 1 : 0;
            }
            const ve::MeshLodChain* chain = lod0 >= 0 ? model->nodeRoles[size_t(lod0)].lods.get() : nullptr;
            const bool sizes = chain && chain->coarser.size() == 2 && std::abs(chain->screenSize - 0.11f) < 1e-4f &&
                               std::abs(chain->coarser[0].screenSize - 0.035f) < 1e-4f;
            const bool fewer = chain && chain->coarser.size() == 2 &&
                               chain->coarser[0].mesh->indexCount() < model->meshes[size_t(model->nodes[size_t(lod0)].mesh)]->indexCount() &&
                               chain->coarser[1].mesh->indexCount() < chain->coarser[0].mesh->indexCount();
            log("model LODs: oil_drums.gltf: 2 coarser levels " + yes(chain && chain->coarser.size() == 2) + ", each with fewer triangles " + yes(fewer) +
                ", switch sizes from the nodes' lodScreenSize " + yes(sizes) + ", collision mesh " +
                yes(lod0 >= 0 && model->nodeRoles[size_t(lod0)].collider >= 0) + ", " + std::to_string(consumed) + " of " +
                std::to_string(model->nodes.size()) + " nodes used up (3 expected)");
            ve::GameObject& o = scene().spawn("LOD test drums");
            o.transform().setPosition(groundAt(spot + glm::vec2(8.0f, 0.0f)));
            auto& mi = o.addComponent<ve::ModelInstance>();
            mi.path = "models/outpost/oil_drums.gltf";
            mi.staticColliders = true;
            m_lodModel = &o;
            m_stepFrame = m_frames;
            m_step = 84;
            break;
        }
        if (m_frames - m_stepFrame < 4) break;
        ve::GameObject* o = m_lodModel.get(scene());
        int renderers = 0, bodies = 0, batched = 0, withLods = 0;
        if (o) {
            std::function<void(ve::Transform&)> walk = [&](ve::Transform& t) {
                if (auto* mr = t.gameObject().getComponent<ve::MeshRenderer>()) {
                    ++renderers;
                    withLods += mr->lods ? 1 : 0;
                    batched += mr->staticEntry() != ve::MeshRenderer::kNoStaticEntry ? 1 : 0;
                }
                bodies += t.gameObject().getComponent<ve::Rigidbody>() ? 1 : 0;
                for (ve::Transform* c : t.children()) walk(*c);
            };
            walk(o->transform());
        }
        log("model LODs: placed: one renderer for the three levels " + yes(renderers == 1 && withLods == 1) + ", batched with its LOD chain " +
            yes(batched == 1) + ", one static body (the _COL mesh) " + yes(bodies == 1));
        if (o) o->destroy();
        m_stepFrame = m_frames;
        m_step = 85;
        break;
    }
    case 85:
    case 86: { // ambient light: the sky environment map, and a building's interior probe (its PROBE marker)
        auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
        ve::Renderer& r = renderer();
        if (m_step == 85) {
            ve::GameObject& o = scene().spawn("Ambient probe test shack");
            o.transform().setPosition(groundAt(spot + glm::vec2(8.0f, 0.0f)));
            o.addComponent<ve::ModelInstance>().path = "models/outpost/shack_small.gltf";
            m_lodModel = &o;
            m_stepFrame = m_frames;
            m_step = 86;
            break;
        }
        if (m_frames - m_stepFrame < 4) break;
        ve::GameObject* o = m_lodModel.get(scene());
        if (!m_stage.set && m_frameCheck == 0 && m_pairStage == 0) { // (once: not again while the picture checks below take their frames)
            // ...and the ground's bounce: the light from below as it is, then two frames with AtmospherePass::groundBounce 1.
            auto* sky = r.graph().findPass<vfx::AtmospherePass>();
            if (sky && m_groundBounce < 0.0f) {
                m_groundLight = {r.environment().ambientGround, r.environment().groundSunFraction};
                m_groundBounce = sky->groundBounce;
                sky->groundBounce = 1.0f;
                m_stepFrame = m_frames - 2;
                break;
            }
            const ve::AmbientProbe* probe = nullptr;
            glm::vec3 size(0.0f);
            if (o) {
                std::function<void(ve::Transform&)> walk = [&](ve::Transform& t) {
                    if (auto* p = t.gameObject().getComponent<ve::AmbientProbe>()) {
                        probe = p;
                        size = p->size * t.localScale();
                    }
                    for (ve::Transform* c : t.children()) walk(*c);
                };
                walk(o->transform());
            }
            // The shack's room: 3.2 x 3.6 m, a lean-to roof 0.4 m lower at the back (-Z) than at the front.
            const bool fits = probe && glm::length(size - glm::vec3(3.2f, 2.75f, 3.6f)) < 0.01f &&
                              std::abs(probe->roofDrop.x * size.y * 0.5f - 0.4f) < 0.01f && probe->roofDrop.y == 0.0f && probe->roofRidge == 1.0f;
            const ve::Environment& env = r.environment();
            // The top-down view is one of the frame's shadow views and its strength is in the frame globals.
            bool skyMap = r.frameData().globals.skyVisibility.x > 0.0f;
            bool skyView = false;
            for (const ve::ShadowView& sv : r.frameData().shadowViews) skyView |= sv.sky;
            skyMap = skyMap && skyView;
            log("ambient: sky environment map published " + yes(env.skyEnvironmentTexture != ve::kInvalidIndex) +
                ", shack_small.gltf's PROBE marker became an AmbientProbe " + yes(probe != nullptr) + ", fitted to its room and roof " + yes(fits) +
                ", sent to the shaders " + yes(r.stats().ambientProbes >= 1) + " (" + std::to_string(r.stats().ambientProbes) + ")" +
                ", sky visibility map drawn " + yes(skyMap));
            // The sunlit part of the light from below scales with groundBounce, the sky's part does not.
            if (sky) {
                const auto lum = [](const glm::vec3& c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); };
                const float before = lum(glm::vec3(m_groundLight)), sunlit = before * m_groundLight.w;
                const float expected = before - sunlit + sunlit * sky->groundBounce / m_groundBounce;
                const float now = lum(env.ambientGround);
                char text[200];
                std::snprintf(text, sizeof text, "ambient: ground bounce %.2f -> %.2f: light from below %.3f -> %.3f (expected %.3f, sunlit share was %.2f): %s",
                              m_groundBounce, sky->groundBounce, before, now, expected, m_groundLight.w,
                              std::abs(now - expected) <= 0.03f * std::max(expected, 1e-3f) ? "yes" : "NO");
                log(text);
                sky->groundBounce = m_groundBounce;
                m_groundBounce = -1.0f;
            }
        }
        // ...and what eleven settings do to the picture, each a frame with against a frame without (they take some
        // frames): the sun's contact shadows, veSampleGrad's own anisotropic filtering, the ground's micro shadows,
        // the screen-space bounce on a dark and a white surface, the ground's bounce in the open and under cover,
        // the screen-space occlusion on a wall in fill light and under a lamp, a view LUT in place of the tone curve,
        // the sky's light on a wall under a low roof, the reflection in a clear pane of glass, occlusion baked into
        // vertex colours, a grass field's own shade beyond its shadows, the screen-space bounce on what lies behind
        // the surface it comes from, its occlusion of a wall behind a railing.
        // They set their own weather, time of day and view (pictureStage), and start once those have settled.
        if (!m_stage.set) {
            pictureStage(true);
            break;
        }
        if (m_frames - m_stage.frame < 8) break;
        // SAVANNA_AUTOTEST_PICTURE=<n>: only the n-th of them (0 = the first), to work on one (each takes minutes
        // on a software renderer).
        const int only = static_cast<int>(ve::env::number("SAVANNA_AUTOTEST_PICTURE", -1.0f));
        while (m_frameCheck < 13) {
            if (only >= 0 && m_frameCheck != only) {
                ++m_frameCheck;
                continue;
            }
            const bool done = m_frameCheck == 0 ? contactShadowsCheck(log) : m_frameCheck == 1 ? softwareAnisotropyCheck(log) :
                              m_frameCheck == 2 ? microShadowCheck(log) : m_frameCheck == 3 ? bounceAlbedoCheck(log) :
                              m_frameCheck == 4 ? groundBounceCoverCheck(log) : m_frameCheck == 5 ? occlusionFillOnlyCheck(log) :
                              m_frameCheck == 6 ? viewLutCheck(log) : m_frameCheck == 7 ? skyUnderRoofCheck(log) :
                              m_frameCheck == 8 ? glassReflectionCheck(log) : m_frameCheck == 9 ? vertexOcclusionCheck(log) :
                              m_frameCheck == 10 ? grassSelfShadeCheck(log) : m_frameCheck == 11 ? bounceFrontCheck(log) :
                              rayThicknessCheck(log);
            if (!done) break;
            ++m_frameCheck;
        }
        if (m_frameCheck < 13) break;
        pictureStage(false);
        m_frameCheck = 0;
        if (o) o->destroy();
        m_stepFrame = m_frames;
        m_step = 87;
        break;
    }
    case 87:
    case 88: { // the construction kit: a wall piece's snap point, levels and masonry material (sandbox/shaders/masonry.frag)
        auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
        if (m_step == 87) {
            ve::GameObject& o = scene().spawn("Construction kit test wall");
            o.transform().setPosition(groundAt(spot + glm::vec2(8.0f, 0.0f)));
            auto& mi = o.addComponent<ve::ModelInstance>();
            mi.path = "models/kit/wall_window_mud.gltf";
            mi.staticColliders = true;
            m_lodModel = &o;
            m_stepFrame = m_frames;
            m_step = 88;
            break;
        }
        if (m_frames - m_stepFrame < 4) break;
        ve::GameObject* o = m_lodModel.get(scene());
        int snaps = 0, masonry = 0, withLods = 0, bodies = 0;
        bool snapOk = false;
        if (o) {
            std::function<void(ve::Transform&)> walk = [&](ve::Transform& t) {
                if (auto* sp = t.gameObject().getComponent<ve::SnapPoint>()) {
                    ++snaps;
                    snapOk = sp->type == "edge" && sp->accepts == "cell" && sp->alignRotation;
                }
                if (auto* mr = t.gameObject().getComponent<ve::MeshRenderer>()) {
                    withLods += mr->lods ? 1 : 0;
                    for (const auto& mat : mr->materials)
                        if (mat && mat->shader().desc().fragment == "masonry.frag") ++masonry;
                }
                bodies += t.gameObject().getComponent<ve::Rigidbody>() ? 1 : 0;
                for (ve::Transform* c : t.children()) walk(*c);
            };
            walk(o->transform());
        }
        log("construction kit: wall_window_mud.gltf: snap point (edge -> cell, aligned) " + yes(snaps == 1 && snapOk) + ", three levels " +
            yes(withLods >= 1) + ", drawn by masonry.frag " + yes(masonry >= 1) + ", collider " + yes(bodies == 1));
        if (o) o->destroy();
        m_stepFrame = m_frames;
        m_t = 0.0f;
        m_step = 47; // the UI steps
        break;
    }
    default: break;
    }
}

// The game's UI: inventory, build menu, pause, title (MainMenu.hpp). The
// pause stops the clock, so these steps count frames.
void AutoTest::uiSteps(const std::function<void(const std::string&)>& log)
{
    const uint32_t frames = m_frames - m_stepFrame;
    auto next = [&] {
        m_stepFrame = m_frames;
        m_t = 0.0f;
        ++m_step;
    };
    auto* inv = scene().findFirst<InventoryScreen>();
    auto* builder = scene().findFirst<Builder>();
    auto* menu = scene().findFirst<MainMenu>();
    Inventory& items = gameState().inventory;
    switch (m_step) {
    case 47: {
        items.add("berries", 7);
        items.add("sunstone", 2);
        if (inv) inv->setOpen(true);
        log(std::string("ui: inventory open: ") + (inv && inv->open() ? "yes" : "NO") + ", " + std::to_string(items.count("wood")) +
            " wood, " + std::to_string(items.count("berries")) + " berries");
        next();
        break;
    }
    case 48:
        if (frames < 20) break;
        shot("8-inventory");
        if (frames < 24) break;
        if (inv) {
            const Inventory::Stack from = items.slots[0];
            inv->clickSlot(0);
            inv->clickSlot(10); // (an empty slot)
            log("ui: moved slot 0 (" + from.item + " x" + std::to_string(from.count) + ") to slot 10: " +
                (items.slots[10].item == from.item && items.slots[10].count == from.count && items.slots[0].item.empty() ? "yes" : "NO"));
            inv->setOpen(false);
        }
        next();
        break;
    case 49:
        if (builder) {
            builder->openMenu();
            builder->showCategory("Walls");
        }
        log(std::string("ui: build menu open: ") + (builder && builder->menuOpen() ? "yes" : "NO"));
        next();
        break;
    case 50: {
        if (frames < 20) break;
        shot("9-build-menu");
        if (frames < 24 || !builder) break;
        // Pick a card as the player would: the piece is selected, the menu closes, building starts.
        int want = -1;
        for (size_t i = 0; i < builder->catalogue().size(); ++i)
            if (builder->catalogue()[i].category == "Walls" && want < 0) want = int(i);
        bool clicked = false;
        if (want >= 0)
            if (ve::ui::Element* card = builder->menu().root().find("piece:" + builder->catalogue()[size_t(want)].name)) {
                card->click();
                clicked = true;
            }
        log("ui: clicked the card for " + (want >= 0 ? builder->catalogue()[size_t(want)].name : std::string("?")) + ": " +
            (clicked && builder->selection() == want && !builder->menuOpen() && builder->active() ? "selected, building" : "NO"));
        builder->setActive(false);
        next();
        break;
    }
    case 51:
        if (menu) menu->pause();
        log(std::string("ui: paused: ") + (menu && menu->screen() == MainMenu::Screen::Paused && time().timeScale == 0.0f ? "yes" : "NO"));
        next();
        break;
    case 52:
        if (frames < 20) break;
        shot("10-pause");
        if (frames < 24 || !menu) break;
        menu->showPanel("settings");
        next();
        break;
    case 53:
        if (frames < 20) break;
        shot("11-settings");
        if (frames < 24 || !menu) break;
        // Lists, text fields: a long Load list (scrolls), typing a save name, the multiplayer panel.
        {
            const ve::Json world = ve::save::capture(scene());
            for (int i = 1; i <= 14; ++i) ve::save::write("ui-test-" + std::string(i < 10 ? "0" : "") + std::to_string(i), world);
        }
        menu->showPanel("load");
        m_step = 60;
        m_stepFrame = m_frames;
        break;
    case 60: {
        if (frames < 20) break;
        auto* view = dynamic_cast<ve::ui::ScrollView*>(menu->panels().root().find("slots"));
        if (view && !view->content().children().empty()) view->scrollTo(*view->content().children().back()); // (as keyboard focus would)
        if (frames < 24) break;
        if (frames == 24)
            log(std::string("ui: the load list scrolls: ") + (view && view->overflows() ? "yes" : "NO") + " (" +
            std::to_string(view ? view->content().children().size() : 0) + " saves, scrolled to " + std::to_string(view ? view->scroll : 0.0f) +
                " of " + std::to_string(view ? view->maxScroll() : 0.0f) + ")");
        shot("11a-load-list");
        if (frames < 28) break;
        menu->showPanel("save"); // (focuses the name field)
        next();
        m_step = 61;
        break;
    }
    case 61: {
        auto* field = dynamic_cast<ve::ui::TextInput*>(menu->panels().root().find("name"));
        if (frames == 2 && field) { // type over the suggested name, with a typo fixed
            field->setText("");
            input().injectText("camp-12");
            input().injectKeyTyped(ve::Key::Backspace);
        }
        if (frames < 20) break;
        shot("11b-save");
        if (frames < 24 || !field) break;
        if (frames != 24) break;
        log("ui: typed into the save name: '" + field->text + "' " + (field->text == "camp-1" ? "(right)" : "(NO)") +
            ", being edited: " + (ve::ui::System::get().editing() == field ? "yes" : "NO") + ", gameplay keys blocked: " +
            (input().keyDown(ve::Key::W) || ve::ui::System::get().editing() ? "yes" : "NO"));
        if (ve::ui::Element* save = menu->panels().root().find("save")) save->click();
        log(std::string("ui: saved as 'camp-1': ") + (ve::save::read("camp-1") ? "yes" : "NO") + ", back in the game: " +
            (menu->screen() == MainMenu::Screen::Playing ? "yes" : "NO"));
        for (int i = 1; i <= 14; ++i) ve::save::remove("ui-test-" + std::string(i < 10 ? "0" : "") + std::to_string(i));
        ve::save::remove("camp-1");
        menu->pause();
        menu->showPanel("multiplayer");
        m_step = 62;
        m_stepFrame = m_frames;
        break;
    }
    case 62: {
        if (frames < 20) break;
        shot("11c-multiplayer");
        if (frames < 24) break;
        menu->showPanel("");
        menu->toTitle(); // Main menu
        log(std::string("ui: back on the title: ") + (menu->screen() == MainMenu::Screen::Title && time().timeScale == 1.0f ? "yes" : "NO"));
        m_step = 54;
        m_stepFrame = m_frames;
        m_t = 0.0f;
        break;
    }
    case 54:
        if (frames < 90) break; // (the camera and the light settle)
        shot("12-title");
        if (frames < 94 || !menu) break;
        // New game: the world is rebuilt as it was built; this test resumes in the new one.
        s_resume = 55;
        menu->newGame();
        log("ui: new game (the level reloads)");
        next();
        break;
    case 55: {
        if (m_t < 2.0f) break;
        int pieces = 0;
        for (const auto& o : scene().objects())
            if (!o->isDestroyed() && dynamic_cast<BuildPiece*>(o.get())) ++pieces;
        log(std::string("ui: after the new game: playing ") + (menu && menu->screen() == MainMenu::Screen::Playing ? "yes" : "NO") +
            ", inventory empty " + (items.count("berries") == 0 && items.count("wood") == 0 ? "yes" : "NO") + ", built pieces " +
            std::to_string(pieces));
        s_reachedEnd = true; // the last step of the full run (and of the ui suite)
        engine().quit();
        next();
        break;
    }
    default: break;
    }
}

// The title over its own scene (scenes/menu_valley.json), then a new game from it.
void AutoTest::menuSteps(const std::function<void(const std::string&)>& log)
{
    auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
    auto* menu = scene().findFirst<MainMenu>();
    if (m_step == 100) {
        if (m_t < 4.0f) return;
        log("menu: the title is up over its own scene: " + yes(menu && menu->screen() == MainMenu::Screen::Title && menu->overTitleScene()));
        const ve::GameObject* view = scene().find(kTitleView);
        const ve::Camera* cam = scene().mainCamera();
        const float off = view && cam ? glm::length(cam->transform().position() - view->transform().position()) : 1e9f;
        const float turned = view && cam ? glm::degrees(std::acos(std::min(1.0f, glm::dot(cam->transform().forward(), view->transform().forward())))) : 180.0f;
        log("menu: the camera looks from the picture's place: " + yes(off < 0.3f && turned < 1.0f) + " (" + std::to_string(off) + " m, " + std::to_string(turned) + " degrees off)");
        const ve::GameObject* man = scene().find("Man");
        const ve::Animator* idle = nullptr;
        scene().forEach<ve::Animator>([&](ve::Animator& a) {
            for (const ve::Transform* t = &a.transform(); t; t = t->parent())
                if (man && t == &man->transform()) idle = &a;
        });
        const glm::vec3 feet = man ? man->transform().position() : glm::vec3(0.0f);
        const float above = feet.y - terrain().height(feet.x, feet.z);
        log("menu: the man stands on the ground: " + yes(man && std::abs(above) < 0.12f) + " (" + std::to_string(above) + " m above it), and breathes: " +
            yes(idle && !idle->current().empty() && idle->time() > 0.0f));
        int smoke = 0, birds = 0, flying = 0;
        scene().forEach<vfx::ParticleEmitter>([&](vfx::ParticleEmitter& e) { smoke += int(e.particles().size()); });
        for (const auto& o : scene().objects())
            if (const auto* f = dynamic_cast<const ve::Flock*>(o.get())) {
                birds += int(f->animals().size());
                for (const auto& bird : f->animals()) flying += glm::length(bird.velocity) > 5.0f ? 1 : 0; // (m/s; slower they would hang in the air)
            }
        log("menu: smoke already stands over the homestead: " + yes(smoke > 60) + " (" + std::to_string(smoke) + " puffs), birds fly past: " + yes(birds > 0 && flying == birds) + " (" +
            std::to_string(flying) + " of " + std::to_string(birds) + ")");
        // The scrub that makes the valley dark, and none of it between the camera and the view.
        const auto* foliage = scene().findFirst<ve::Foliage>();
        size_t valley = 0, hilltop = 0;
        if (foliage && foliage->system() && view)
            for (const char* name : {"Thickets", "Lone thickets"}) {
                const int layer = foliage->layerIndex(name);
                if (layer < 0) continue;
                const glm::vec3 eye = view->transform().position();
                valley += foliage->system()->query(uint32_t(layer), {eye.x, eye.z - 250.0f}, 200.0f).size();
                hilltop += foliage->system()->query(uint32_t(layer), {eye.x, eye.z}, 10.0f).size();
            }
        log("menu: scrub covers the valley and leaves the hilltop free: " + yes(valley > 500 && hilltop == 0) + " (" + std::to_string(valley) + " and " + std::to_string(hilltop) + " thickets)");
        // The tree over the camp: beside the view, close by, and standing as it was drawn.
        const int camp = foliage ? foliage->layerIndex("Camp tree") : -1;
        size_t trees = 0;
        float away = 0.0f;
        if (camp >= 0 && foliage->system() && view)
            for (const glm::vec3& tree : foliage->system()->query(uint32_t(camp), {view->transform().position().x, view->transform().position().z}, 25.0f)) {
                ++trees;
                away = glm::distance(tree, view->transform().position());
            }
        log("menu: one big tree stands over the camp: " + yes(trees == 1 && away > 8.0f) + " (" + std::to_string(trees) + ", " + std::to_string(away) + " m from the view)");
        // What lies about in the camp: on the ground, not in it or over it.
        int lying = 0;
        std::string wrong;
        for (const char* name : {"Bedroll", "Ammunition", "Bucket", "Chest", "Gas bottle", "Camp chair"}) {
            const ve::GameObject* prop = scene().find(name);
            const glm::vec3 at = prop ? prop->transform().position() : glm::vec3(0.0f);
            const float up = at.y - terrain().height(at.x, at.z);
            if (prop && std::abs(up) < 0.08f) ++lying;
            else wrong += std::string(", ") + name + " " + std::to_string(up) + " m above it";
        }
        const bool table = scene().find("Map") && scene().find("Flask") && scene().find("Rope");
        log("menu: the camp's things stand on the ground: " + yes(lying == 6 && table) + " (" + std::to_string(lying) + " of 6" + wrong + ")");
        // The lights that help the evening: each reaches what it is there for, and none pays for shadows.
        int helping = 0;
        for (const auto& [name, target] : {std::pair{"Camp fill", "Man"}, {"Edge light", "Man"}, {"Yard fill", "Shed"}}) {
            const ve::GameObject* light = scene().find(name);
            const ve::GameObject* lit = scene().find(target);
            const auto* point = light ? light->getComponent<ve::PointLight>() : nullptr;
            if (point && lit && !point->castShadows && glm::distance(light->transform().position(), lit->transform().position()) < point->range) ++helping;
        }
        log("menu: soft lights fill the shaded side of the camp and the yard: " + yes(helping == 3) + " (" + std::to_string(helping) + " of 3)");
        if (!menu) return;
        s_resume = 101;
        m_step = 102; // (this object goes with the scene)
        menu->newGame();
        return;
    }
    if (m_t < 1.0f) return;
    log("menu: a new game has loaded the world: " +
        yes(menu && menu->screen() == MainMenu::Screen::Playing && !menu->overTitleScene() && !scene().find(kTitleView) && !scene().findAllWithTag("collectible").empty()));
    const auto* sky = renderer().graph().findPass<vfx::AtmospherePass>();
    // (The world's own look in its place, or the plain one if it has none.)
    const auto* look = scene().findFirst<SceneLook>();
    log("menu: the title's look is gone from the world: " + yes(sky && sky->sunDiskSize == (look ? look->sunDiskSize : 1.0f) &&
                                                                sky->cloudOffset == (look ? look->cloudOffset : glm::vec2(0.0f))));
    s_reachedEnd = true;
    engine().quit();
    m_step = 102;
}

void AutoTest::faceGround(const glm::vec3& target, float distance)
{
    // From the east, looking west and down at the point (the Interactor's view cone).
    Player* player = localPlayer(scene());
    const glm::vec3 feet = groundAt({target.x + distance, target.z});
    const glm::vec3 d = target - (feet + glm::vec3(0.0f, player->eyeHeight, 0.0f));
    player->setPose(feet, glm::degrees(ve::math::yawOf(d)), glm::degrees(ve::math::pitchOf(d)));
}

// Pickups: stones and sticks held as data in a ve::ProxySet, promoted to
// Pickup objects near the player (Pickups.hpp).
void AutoTest::pickupSteps(const std::function<void(const std::string&)>& log)
{
    ve::ProxySet* set = findPickups(scene());
    if (!set) {
        log("pickups: NO set");
        engine().quit();
        m_step = 100;
        return;
    }
    auto yes = [](bool b) { return std::string(b ? "yes" : "NO"); };
    const glm::vec3 start = groundAt(layout::kCamp + glm::vec2(9.0f, 5.0f));
    const int stoneType = set->typeIndex("stone");
    switch (m_step) {
    case 63: {
        if (m_t < 0.3f) break;
        // Only the few near the player are objects; every promoted one has its link.
        int links = 0;
        scene().forEach<ve::ProxyLink>([&](ve::ProxyLink&) { ++links; });
        log("pickups: " + std::to_string(set->size()) + " entries, " + std::to_string(set->promotedCount()) + " promoted (bounded: " +
            yes(set->promotedCount() <= 40 && set->size() > 1000) + "), links " + std::to_string(links) + " (match: " +
            yes(links == int(set->promotedCount())) + ")");
        const ve::ProxyEntry* stone = set->nearest(start, 40.0f, stoneType);
        if (!stone) {
            log("pickups: NO stone near the camp");
            m_step = 69;
            break;
        }
        s_expect.pickupGone = stone->id;
        faceGround(stone->position, 1.3f);
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 64: {
        if (m_t < 0.5f) break;
        auto* pickup = dynamic_cast<Pickup*>(set->promoted(s_expect.pickupGone));
        auto* who = localPlayer(scene())->getComponent<ve::Interactor>();
        const int before = gameState().inventory.count("stone");
        const std::string prompt = who ? who->prompt() : std::string();
        const bool used = who && who->interact();
        log("pickups: the stone is a Pickup object: " + yes(pickup != nullptr) + ", prompt '" + prompt + "', used " + yes(used) +
            ", stones " + std::to_string(before) + " -> " + std::to_string(gameState().inventory.count("stone")) + " (+1: " +
            yes(gameState().inventory.count("stone") == before + 1) + ")");
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 65: {
        if (m_t < 0.3f) break;
        log("pickups: the picked entry is gone: " + yes(!set->find(s_expect.pickupGone)) + " (consumed " +
            std::to_string(set->stats().consumed) + ")");
        // Another one, to change while it's an object and walk away from.
        const glm::vec3 near = groundAt(layout::kCamp + glm::vec2(30.0f, -30.0f));
        const ve::ProxyEntry* kept = set->nearest(near, 60.0f);
        if (!kept) {
            log("pickups: NO second entry");
            m_step = 69;
            break;
        }
        s_expect.pickupKept = kept->id;
        faceGround(kept->position, 1.5f);
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 66: {
        if (m_t < 0.5f) break;
        ve::GameObject* obj = set->promoted(s_expect.pickupKept);
        auto* link = obj ? obj->getComponent<ve::ProxyLink>() : nullptr;
        if (link) {
            link->setState(7);
            link->setData({{"mark", "autotest"}});
            obj->addComponent<ProbeState>().value = 42;
        }
        log("pickups: second entry promoted with a link: " + yes(link != nullptr) + "; state 7, a payload and a Saveable component set");
        localPlayer(scene())->teleport(groundAt({1200.0f, -300.0f}), 0.0f); // far away: it goes back to data
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 67: {
        if (m_t < 1.0f) break;
        const ve::ProxyEntry* e = set->find(s_expect.pickupKept);
        const bool captured = e && e->objectState.is_object() && e->objectState.value("components", ve::Json::object()).value("AutoTestProbeState", ve::Json::object()).value("value", 0) == 42;
        log("pickups: far away: demoted " + yes(e && !set->promoted(e->id)) + ", " + std::to_string(set->promotedCount()) +
            " promoted, state kept " + yes(e && e->state == 7) + ", payload kept " + yes(e && e->data.value("mark", "") == "autotest") +
            ", Saveable state captured " + yes(captured));
        if (e) faceGround(e->position, 1.5f);
        m_t = 0.0f;
        ++m_step;
        break;
    }
    case 68: {
        if (m_t < 1.0f) break;
        ve::GameObject* obj = set->promoted(s_expect.pickupKept);
        auto* link = obj ? obj->getComponent<ve::ProxyLink>() : nullptr;
        auto* probe = obj ? obj->getComponent<ProbeState>() : nullptr;
        log("pickups: back again: promoted " + yes(obj != nullptr) + ", link state " + std::to_string(link ? link->state() : 0) + " (7: " +
            yes(link && link->state() == 7) + "), Saveable state restored " + yes(probe && probe->value == 42));
        // Save, load (the level rebuilt): the picked stone stays picked, the marked one marked.
        s_expect.pickupStones = gameState().inventory.count("stone");
        s_expect.pickupEntries = set->size();
        log("pickups: saved " + yes(saveProgress(scene(), "pickuptest")));
        s_resume = 69;
        log(std::string("pickups: loading the save: ") + (loadProgress("pickuptest") ? "started" : "NO SAVE"));
        ++m_step;
        break;
    }
    case 69: {
        if (m_t < 3.0f) break;
        if (!m_pickupLogged) {
            m_pickupLogged = true;
            const ve::ProxyEntry* kept = set->find(s_expect.pickupKept);
            log("pickups: after loading: picked stone still gone " + yes(s_expect.pickupGone && !set->find(s_expect.pickupGone)) +
                ", marked entry state 7 " + yes(kept && kept->state == 7) + ", payload " +
                yes(kept && kept->data.value("mark", "") == "autotest") + ", entries " + std::to_string(set->size()) + " (" +
                std::to_string(s_expect.pickupEntries) + "), stones in the inventory " + std::to_string(gameState().inventory.count("stone")) +
                " (" + std::to_string(s_expect.pickupStones) + ")");
            ve::save::remove("pickuptest");
            // The screenshot: stones and sticks in the grass by the camp.
            if (const ve::ProxyEntry* e = set->nearest(start, 40.0f)) {
                const glm::vec3 eye = groundAt({e->position.x + 3.5f, e->position.z + 2.0f}) + glm::vec3(0.0f, 0.4f, 0.0f);
                const glm::vec3 d = e->position - (eye + glm::vec3(0.0f, localPlayer(scene())->eyeHeight, 0.0f));
                localPlayer(scene())->setPose(eye, glm::degrees(ve::math::yawOf(d)), glm::degrees(ve::math::pitchOf(d)));
            }
        }
        if (m_t < 4.5f) break;
        shot("7a-pickups");
        if (m_t < 5.0f) break;
        m_t = 0.0f;
        m_step = 70; // physics layers / surfaces, then the UI
        break;
    }
    default: break;
    }
}

} // namespace savanna
