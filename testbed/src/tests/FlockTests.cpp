// Flocks (ve::FlockSim, ve::Flock): a shoal in a made-up river and a flock of
// birds over a plain, simulated without a scene; the motion vectors of moving
// GPU instances; a fish and a bird, plain plates, drawn by a Flock.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/core/Time.hpp>
#include <ve/render/Instancing.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Flock.hpp>
#include <ve/world/FlockSim.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace tb;

constexpr float kStep = 1.0f / 60.0f;

/// How alike the animals head: 1 all the same way, 0 every way.
float polarity(const ve::FlockSim& sim)
{
    glm::vec3 sum(0.0f);
    for (const ve::Boid& b : sim.boids()) sum += glm::normalize(b.velocity);
    return glm::length(sum) / float(std::max<size_t>(sim.boids().size(), 1));
}

/// The mean distance to the nearest neighbour (m).
float nearest(const ve::FlockSim& sim)
{
    double sum = 0.0;
    for (const ve::Boid& a : sim.boids()) {
        float d = 1e9f;
        for (const ve::Boid& b : sim.boids())
            if (&a != &b) d = std::min(d, glm::length(a.position - b.position));
        sum += d;
    }
    return float(sum / double(std::max<size_t>(sim.boids().size(), 1)));
}

class FlockShoal : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        // A river 7 m wide winding along x, 1.4 m deep in the middle, its surface at 10 m, flowing at half a metre a second.
        const auto middle = [](float x) { return 4.0f * std::sin(x * 0.08f); };
        std::vector<ve::SplinePoint> points;
        for (int i = 0; i <= 20; ++i) points.push_back({glm::vec3(float(i) * 6.0f, 10.0f, middle(float(i) * 6.0f))});
        const auto route = std::make_shared<ve::SplinePath>(ve::SplinePath::build(points, false, glm::mat4(1.0f)));
        ve::FlockSim sim;
        sim.route = route;
        sim.surroundings = [&](float x, float z) {
            ve::FlockSurroundings s;
            const float across = (z - middle(x)) / 3.5f;
            s.open = std::abs(across) < 1.0f && x > -2.0f && x < 122.0f;
            s.high = 10.0f;
            s.low = 10.0f - 1.4f * std::max(1.0f - across * across, 0.0f);
            s.flow = {0.5f, 0.0f};
            return s;
        };
        sim.settings.routeSpeed = 0.4f;
        sim.reset(60, 7);
        ctx.check("they start in the water", outside(sim) == 0);

        // --- Along the river for a minute and a half ---
        int left = 0, broke = 0;
        float order = 0.0f, apart = 0.0f, furthest = 0.0f;
        int samples = 0;
        const auto begun = std::chrono::steady_clock::now();
        for (int i = 0; i < 90 * 60; ++i) {
            sim.step(kStep);
            left += outside(sim);
            broke += throughBedOrSurface(sim);
            if (i > 600 && i % 60 == 0) {
                order += polarity(sim);
                apart += nearest(sim);
                ++samples;
                for (const ve::Boid& b : sim.boids()) furthest = std::max(furthest, glm::length(b.position - sim.goal()));
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count() / (90.0 * 60.0);
        order /= float(samples);
        apart /= float(samples);
        ctx.check("no fish leaves the river", left == 0, std::to_string(left) + " times");
        ctx.check("or goes through the bed or the surface", broke == 0, std::to_string(broke) + " times");
        ctx.check("they follow the route together", furthest < 7.0f, "the furthest was " + fmt(furthest, 1) + " m from the point they follow");
        ctx.check("heading the same way", order > 0.7f, "polarity " + fmt(order));
        ctx.check("at arm's length", apart > 0.5f * sim.settings.spacing && apart < 2.0f * sim.settings.spacing,
                  "nearest neighbour " + fmt(apart) + " m away on average, spacing " + fmt(sim.settings.spacing) + " m");
        // (a debug build is slower; the figure is what matters)
        ctx.check("cheaply", ms < 2.0, fmt(float(ms) * 1000.0f, 0) + " microseconds a frame for 60 fish");

        // --- Staying put, they face the current ---
        sim.settings.routeSpeed = 0.0f;
        const float from = sim.centre().x;
        float upstream = 0.0f;
        for (int i = 0; i < 40 * 60; ++i) {
            sim.step(kStep);
            if (i < 20 * 60) continue;
            for (const ve::Boid& b : sim.boids()) upstream += glm::normalize(b.velocity).x < 0.0f ? 1.0f : 0.0f;
        }
        upstream /= float(20 * 60 * sim.boids().size());
        ctx.check("a shoal that stays faces the current", upstream > 0.85f, fmt(100.0f * upstream, 0) + " % of the time");
        ctx.check("and holds its place in it", std::abs(sim.centre().x - from) < 4.0f, "moved " + fmt(sim.centre().x - from, 1) + " m in 40 s (the current runs 20 m)");

        // --- A scare in the middle of them ---
        const ve::FlockAlarm alarm{sim.centre(), 1.0f};
        const float speedBefore = meanSpeed(sim);
        float fastest = 0.0f;
        for (int i = 0; i < 90; ++i) {
            sim.step(kStep, {&alarm, 1});
            fastest = std::max(fastest, meanSpeed(sim));
            left += outside(sim);
            broke += throughBedOrSurface(sim);
        }
        int close = 0;
        for (const ve::Boid& b : sim.boids()) close += glm::length(b.position - alarm.position) < 1.2f;
        ctx.check("they burst away from a threat", fastest > 2.5f * speedBefore && close <= 3,
                  fmt(speedBefore) + " -> " + fmt(fastest) + " m/s, " + std::to_string(close) + " still within 1.2 m after 1.5 s");
        ctx.check("still in the water", left == 0 && broke == 0);
        for (int i = 0; i < 25 * 60; ++i) sim.step(kStep);
        ctx.check("and calm down and gather again", meanSpeed(sim) < 2.0f * speedBefore + 0.1f && glm::length(sim.centre() - sim.goal()) < 3.0f,
                  fmt(meanSpeed(sim)) + " m/s, " + fmt(glm::length(sim.centre() - sim.goal())) + " m from their place");

        // --- The same seed and steps give the same shoal ---
        ve::FlockSim a, b;
        for (ve::FlockSim* s : {&a, &b}) {
            s->route = route;
            s->surroundings = sim.surroundings;
            s->reset(30, 3);
            for (int i = 0; i < 300; ++i) s->step(kStep);
        }
        ctx.check("the same seed gives the same shoal", a.centre() == b.centre() && a.boids()[7].position == b.boids()[7].position);
        ctx.pass();
    }

    static int outside(const ve::FlockSim& sim)
    {
        return int(std::count_if(sim.boids().begin(), sim.boids().end(), [&](const ve::Boid& b) { return !sim.surroundings(b.position.x, b.position.z).open; }));
    }
    static int throughBedOrSurface(const ve::FlockSim& sim)
    {
        return int(std::count_if(sim.boids().begin(), sim.boids().end(), [&](const ve::Boid& b) {
            const ve::FlockSurroundings s = sim.surroundings(b.position.x, b.position.z);
            return s.high - s.low > 0.1f && (b.position.y > s.high || b.position.y < s.low);
        }));
    }
    static float meanSpeed(const ve::FlockSim& sim)
    {
        float sum = 0.0f;
        for (const ve::Boid& b : sim.boids()) sum += glm::length(b.velocity + b.drift);
        return sum / float(sim.boids().size());
    }
};
TB_TEST(FlockShoal, "world.flock_shoal", "A shoal follows a winding river: in the water, together, facing the current, scattering from a threat");

class FlockBirds : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        // Round a 60 m circle over a plain with a 20 m hill on one side.
        std::vector<ve::SplinePoint> points;
        for (int i = 0; i < 12; ++i) {
            const float a = float(i) / 12.0f * 6.2831853f;
            points.push_back({glm::vec3(60.0f * std::cos(a), 0.0f, 60.0f * std::sin(a))});
        }
        ve::FlockSim sim;
        sim.route = std::make_shared<ve::SplinePath>(ve::SplinePath::build(points, true, glm::mat4(1.0f)));
        const auto ground = [](float x, float z) { return 20.0f * std::exp(-((x - 60.0f) * (x - 60.0f) + z * z) / 900.0f); };
        sim.surroundings = [&](float x, float z) {
            ve::FlockSurroundings s;
            s.low = ground(x, z);
            return s;
        };
        ve::FlockSettings& s = sim.settings;
        s.habitat = ve::FlockHabitat::Air;
        s.spacing = 1.6f;
        s.sight = 8.0f;
        s.routeSpeed = s.cruiseSpeed = 9.0f;
        s.burstSpeed = 14.0f;
        s.spread = 8.0f;
        s.height = {14.0f, 24.0f};
        s.turnRate = 60.0f;
        s.beatRate = 3.5f;
        s.fleeDistance = 15.0f;
        sim.reset(40, 5);
        float order = 0.0f, lowest = 1e9f, steepest = 0.0f, inward = 0.0f, banked = 0.0f, gliding = 0.0f, furthest = 0.0f, jump = 0.0f;
        int samples = 0;
        std::vector<ve::Boid> before = sim.boids();
        for (int i = 0; i < 100 * 60; ++i) {
            sim.step(kStep);
            for (size_t k = 0; k < before.size(); ++k) jump = std::max(jump, glm::length(sim.boids()[k].position - before[k].position) / kStep);
            before = sim.boids();
            if (i < 900) continue;
            order += polarity(sim);
            ++samples;
            for (const ve::Boid& b : sim.boids()) {
                lowest = std::min(lowest, b.position.y - ground(b.position.x, b.position.z));
                steepest = std::max(steepest, std::abs(b.bank));
                banked += b.bank;
                gliding += b.effort < 0.1f;
                furthest = std::max(furthest, glm::length((b.position - sim.goal()) * glm::vec3(1, 0, 1)));
            }
        }
        const float n = float(samples) * float(sim.boids().size());
        order /= float(samples);
        inward = banked / n;
        gliding /= n;
        ctx.check("the flock stays together on its round", furthest < 45.0f, "the furthest was " + fmt(furthest, 1) + " m from the point they follow");
        ctx.check("heading the same way", order > 0.85f, "polarity " + fmt(order));
        ctx.check("clear of the ground, the hill too", lowest > 5.0f, "lowest " + fmt(lowest, 1) + " m over it");
        // (the circle runs from +x to +z: seen from above, clockwise, so to the right)
        ctx.check("banked into the turn", inward > 0.03f && steepest < 1.0f,
                  fmt(glm::degrees(inward), 1) + " degrees to the right on average (a 60 m circle at 9 m/s: 7.8), at most " + fmt(glm::degrees(steepest), 0));
        ctx.check("flapping and gliding by turns", gliding > 0.08f && gliding < 0.6f, fmt(100.0f * gliding, 0) + " % of the time gliding");
        ctx.check("never faster than they can fly", jump < 15.0f, "fastest " + fmt(jump, 1) + " m/s");
        sim.startle(sim.centre(), 30.0f);
        const float height = sim.centre().y;
        for (int i = 0; i < 120; ++i) sim.step(kStep);
        ctx.check("a shot sends them up", sim.centre().y > height + 0.5f, fmt(height, 1) + " -> " + fmt(sim.centre().y, 1) + " m");
        ctx.pass();
    }
};
TB_TEST(FlockBirds, "world.flock_birds", "A flock circles over a hill: together, clear of the ground, banked, flapping and gliding");

/// A box carried sideways as a GPU instance of a moving group: its motion vectors are its real motion, and none
/// when it jumps (InstanceGroupDesc::moving).
class MovingInstances : public Test {
    std::shared_ptr<ve::InstanceGroup> m_group;
    ve::InstanceGroup::Handle m_box = 0;
    TextureProbe* m_probe = nullptr;
    bool m_taaBefore = false, m_armed = false;
    int m_phase = 0, m_wait = 0;
    float m_x = -1.0f, m_fov = 65.0f;
    static constexpr float kDistance = 10.0f, kPerFrame = 0.04f;

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_taaBefore = r.settings().temporalAA;
        r.settings().temporalAA = true;
        m_probe = &probe("Testbed instance velocity probe", ve::RenderStage::AfterOpaque, -998,
                         [](ve::Renderer& rr, ve::RenderGraph& g) {
                             const auto* v = g.findPass<ve::VelocityPass>();
                             return v && v->enabled && rr.temporalAAActive() ? v->velocity() : ve::kNoTexture;
                         },
                         4);
        ve::InstanceGroupDesc d;
        d.name = "moving box";
        d.lods.push_back({ve::Mesh::create(r, ve::primitives::cube(glm::vec3(1.0f))), {r.createStandardMaterial()}});
        d.moving = true;
        m_group = r.createInstanceGroup(d, 4);
        m_box = m_group->add(at(m_x));
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt({0.0f, 5.0f, kDistance}, {0.0f, 5.0f, 0.0f});
    }
    ~MovingInstances() override { ve::GameObject::renderer().settings().temporalAA = m_taaBefore; }

    static glm::mat4 at(float x) { return glm::translate(glm::mat4(1.0f), {x, 5.0f, 0.0f}); }

    void update(Context& ctx, float) override
    {
        if (m_armed && m_probe->ready()) {
            look(ctx);
            m_armed = false;
            m_wait = 0;
            if (++m_phase == 3) {
                ctx.pass();
                return;
            }
        }
        // 0: carried along; 1: thrown somewhere else at once; 2: left where it is.
        const bool now = ++m_wait > 4 && ctx.frame() > 10 && !ve::GameObject::renderer().compileStatus().busy() && !m_armed;
        if (m_phase == 0) {
            m_x = m_x > 1.0f ? -1.0f : m_x + kPerFrame;
            if (m_x == -1.0f) m_group->jump(m_box, at(m_x)); // (not a frame to look at)
            else m_group->set(m_box, at(m_x));
            if (now && m_x > -0.8f && m_x < 0.8f) arm();
        } else if (m_phase == 1 && now) {
            m_x = -m_x + 0.3f;
            m_group->jump(m_box, at(m_x));
            arm();
        } else if (m_phase == 2 && now) {
            arm();
        }
    }
    void arm()
    {
        m_probe->arm();
        m_armed = true;
    }
    void look(Context& ctx)
    {
        const uint32_t w = m_probe->width(), h = m_probe->height();
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        // The box's front face is a metre and a half from the picture's middle at most: its own middle row.
        glm::dvec2 sum(0.0);
        int n = 0;
        for (uint32_t x = 0; x < w; ++x) {
            const size_t i = (size_t(h / 2) * w + x) * 2;
            const glm::vec2 v(glm::unpackHalf1x16(px[i]), glm::unpackHalf1x16(px[i + 1]));
            if (std::abs(v.x) > 10.0f) continue;
            sum += glm::dvec2(v);
            ++n;
        }
        const float moved = n ? float(sum.x / n) * float(w) : 0.0f; // pixels
        const float halfHeight = (kDistance - 0.5f) * std::tan(glm::radians(m_fov) * 0.5f);
        const float expected = -kPerFrame * 0.5f * float(h) / halfHeight;
        if (m_phase == 0)
            ctx.check("a moving instance has its own motion vectors", n > 5 && std::abs(moved - expected) < 0.1f * std::abs(expected),
                      fmt(moved, 2) + " px a frame, expected " + fmt(expected, 2) + " (" + std::to_string(n) + " pixels)");
        else
            ctx.check(m_phase == 1 ? "none when it is put somewhere else at once" : "and none when it rests", n > 5 && std::abs(moved) < 0.02f, fmt(moved, 3) + " px");
    }
};
TB_TEST(MovingInstances, "render.moving_instances", "GPU instances of a moving group have motion vectors: carried along, thrown elsewhere, at rest");

/// Writes a level plate (metres, x by z, `cells` squares each way) as `<dir>/<name>.gltf`: enough of a body for
/// creature.vert to bend. @return the file.
std::string writePlate(const std::filesystem::path& dir, const std::string& name, glm::vec2 size, int cells)
{
    std::vector<glm::vec3> positions, normals;
    std::vector<uint32_t> indices;
    for (int z = 0; z <= cells; ++z)
        for (int x = 0; x <= cells; ++x) {
            positions.emplace_back((float(x) / float(cells) - 0.5f) * size.x, 0.0f, (float(z) / float(cells) - 0.5f) * size.y);
            normals.emplace_back(0.0f, 1.0f, 0.0f);
        }
    for (int z = 0; z < cells; ++z)
        for (int x = 0; x < cells; ++x) {
            const uint32_t a = uint32_t(z * (cells + 1) + x), b = a + uint32_t(cells) + 1;
            indices.insert(indices.end(), {a, b, a + 1, a + 1, b, b + 1});
        }
    const size_t points = positions.size() * sizeof(glm::vec3), faces = indices.size() * sizeof(uint32_t);
    std::filesystem::create_directories(dir);
    std::ofstream bin(dir / (name + ".bin"), std::ios::binary);
    bin.write(reinterpret_cast<const char*>(positions.data()), std::streamsize(points));
    bin.write(reinterpret_cast<const char*>(normals.data()), std::streamsize(points));
    bin.write(reinterpret_cast<const char*>(indices.data()), std::streamsize(faces));
    using json = nlohmann::json;
    const glm::vec2 h = size * 0.5f;
    const json gltf = {
        {"asset", {{"version", "2.0"}}},
        {"scene", 0},
        {"scenes", json::array({{{"nodes", {0}}}})},
        {"nodes", json::array({{{"name", name}, {"mesh", 0}}})},
        {"materials", json::array({{{"name", name}, {"doubleSided", true}}})},
        {"meshes", json::array({{{"primitives", json::array({{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}}}, {"indices", 2}, {"material", 0}}})}}})},
        {"buffers", json::array({{{"uri", name + ".bin"}, {"byteLength", 2 * points + faces}}})},
        {"bufferViews", json::array({{{"buffer", 0}, {"byteOffset", 0}, {"byteLength", points}},
                                     {{"buffer", 0}, {"byteOffset", points}, {"byteLength", points}},
                                     {{"buffer", 0}, {"byteOffset", 2 * points}, {"byteLength", faces}}})},
        {"accessors", json::array({{{"bufferView", 0}, {"componentType", 5126}, {"count", positions.size()}, {"type", "VEC3"},
                                    {"min", {-h.x, 0.0f, -h.y}}, {"max", {h.x, 0.0f, h.y}}},
                                   {{"bufferView", 1}, {"componentType", 5126}, {"count", normals.size()}, {"type", "VEC3"}},
                                   {{"bufferView", 2}, {"componentType", 5125}, {"count", indices.size()}, {"type", "SCALAR"}}})}};
    std::ofstream(dir / (name + ".gltf")) << gltf.dump(1);
    return (dir / (name + ".gltf")).string();
}

/// A fish and a bird, each a plain plate that the creature shader moves. A Flock of one swims (and one flies) in front of the camera and its motion vectors show tail and wings beating.
class Creatures : public Test {
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_creatures";
    std::string m_models[2];
    ve::Flock* m_flock = nullptr;
    TextureProbe* m_probe = nullptr;
    bool m_taaBefore = false, m_armed = false;
    int m_kind = 0, m_wait = 0, m_looks = 0;
    float m_most = 0.0f;

    void setup(Context& ctx) override
    {
        m_models[0] = writePlate(m_dir, "fish", {0.12f, 0.45f}, 16);
        m_models[1] = writePlate(m_dir, "bird", {0.9f, 0.3f}, 16);
        ve::Renderer& r = ve::GameObject::renderer();
        m_taaBefore = r.settings().temporalAA;
        r.settings().temporalAA = true;
        m_probe = &probe("Testbed instance velocity probe", ve::RenderStage::AfterOpaque, -998,
                         [](ve::Renderer& rr, ve::RenderGraph& g) {
                             const auto* v = g.findPass<ve::VelocityPass>();
                             return v && v->enabled && rr.temporalAAActive() ? v->velocity() : ve::kNoTexture;
                         },
                         4);
        show(ctx);
    }
    ~Creatures() override
    {
        ve::GameObject::renderer().settings().temporalAA = m_taaBefore;
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }

    void show(Context& ctx)
    {
        if (m_flock) m_flock->destroy();
        m_flock = &ctx.spawn<ve::Flock>();
        m_flock->transform().setPosition({0.0f, 6.0f, 0.0f});
        m_flock->model = m_models[m_kind];
        m_flock->habitat = m_kind == 0 ? ve::FlockHabitat::Water : ve::FlockHabitat::Air;
        m_flock->count = 1;
        m_flock->radius = 1.0f;
        m_flock->routeSpeed = m_flock->cruiseSpeed = 0.5f;
        m_flock->height = m_kind == 0 ? glm::vec2(0.1f) : glm::vec2(0.0f, 1.0f);
        m_flock->glide = 0.0f;
        m_flock->beatSize = m_kind == 0 ? 0.12f : 0.6f;
        m_flock->fleeDistance = 0.0f;
        m_wait = m_looks = 0;
        m_most = 0.0f;
    }

    void update(Context& ctx, float) override
    {
        const auto& boids = m_flock->simulation().boids();
        if (boids.size() != 1) return;
        if (m_armed && m_probe->ready()) {
            m_armed = false;
            look(ctx);
            return;
        }
        if (m_armed) return;
        // From above and beside; still for the frames it looks at.
        if (++m_wait < 12 || ve::GameObject::renderer().compileStatus().busy()) {
            const glm::vec3 at = boids[0].position;
            ctx.lookAt(at + glm::vec3(0.4f, 1.0f, 0.4f) * (m_kind == 0 ? 0.6f : 1.3f), at);
        } else if (m_wait > 14) {
            m_probe->arm();
            m_armed = true;
        }
    }
    void look(Context& ctx)
    {
        const uint32_t w = m_probe->width(), h = m_probe->height();
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        std::vector<float> moves;
        for (size_t i = 0; i < size_t(w) * h; ++i) {
            const glm::vec2 v(glm::unpackHalf1x16(px[i * 2]), glm::unpackHalf1x16(px[i * 2 + 1]));
            const float pixels = glm::length(v * glm::vec2(float(w), float(h)));
            if (std::abs(v.x) < 10.0f && pixels > 0.02f) moves.push_back(pixels);
        }
        const char* name = m_kind == 0 ? "the fish" : "the bird";
        if (moves.size() > 500) {
            std::sort(moves.begin(), moves.end());
            // (what the whole animal does, and what its ends do on top)
            m_most = std::max(m_most, moves[moves.size() * 98 / 100] - moves[moves.size() / 10]);
        }
        m_wait = 0;
        if (++m_looks < 4) return;
        ctx.check(std::string(name) + " is drawn, with motion vectors", moves.size() > 500, std::to_string(moves.size()) + " pixels move");
        ctx.check(std::string(name) + (m_kind == 0 ? "'s tail swings" : "'s wings beat"), m_most > 0.2f, "ends move " + fmt(m_most, 2) + " px a frame more than the rest");
        if (++m_kind == 2) ctx.pass();
        else show(ctx);
    }
};
TB_TEST(Creatures, "render.creatures", "A fish swims and a bird flaps: drawn as moving instances, motion vectors of tail and wings");

} // namespace
