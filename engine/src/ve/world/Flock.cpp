#include "ve/world/Flock.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/ModelData.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/world/LodModel.hpp"
#include "ve/world/Terrain.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace ve {

namespace {

constexpr uint32_t kCreatureParam = 10, kWingParam = 14; ///< material parameters of creature.vert (ve_creature.glsl)

/// A copy of a model's material that creature.vert poses.
std::shared_ptr<StandardMaterial> creatureMaterial(Renderer& r, AssetManager& assets, const Material* from)
{
    auto mode = StandardMaterial::Mode::Opaque;
    std::string fragment;
    if (from) {
        if (from->shader().desc().queue == RenderQueue::AlphaTest) mode = StandardMaterial::Mode::Cutout;
        fragment = from->shader().desc().fragment;
        if (fragment == "standard.frag") fragment.clear();
    }
    auto m = r.createStandardMaterial(mode);
    if (from) {
        m->name = from->name;
        for (uint32_t i = 0; i < kMaterialParamCount; ++i) m->setVector(i, from->vector(i));
        for (uint32_t i = 0; i < kMaterialTextureCount; ++i)
            if (from->texture(i)) m->setTexture(i, from->texture(i));
    }
    m->setShader(assets.materialShader(mode, "creature.vert", fragment));
    return m;
}

} // namespace

Flock::Flock() : GameObject("Flock")
{
    runInEditor = true;
}

Flock::~Flock() = default;

void Flock::onDestroy()
{
    m_groups.clear();
}

void Flock::startleAll(const Scene& scene, const glm::vec3& from, float radius)
{
    scene.forEachActive<Flock>([&](Flock& f) { f.startle(from, radius); });
}

void Flock::buildModel()
{
    m_modelDirty = false;
    m_groups.clear();
    m_handles.clear();
    if (model.empty()) return;
    try {
        LodModel lods = loadLodModel(assets(), model);
        Renderer& r = renderer();
        std::unordered_map<const Material*, std::shared_ptr<StandardMaterial>> materials;
        AABB all;
        const size_t variants = std::max<size_t>(lods.variants.size(), 1);
        for (LodVariant& v : lods.variants) {
            const AABB b = v.levels.front().data.bounds();
            all.expand(b.min);
            all.expand(b.max);
            for (LodGeometry& g : v.levels)
                for (auto& m : g.materials) {
                    auto& made = materials[m.get()];
                    if (!made) made = creatureMaterial(r, assets(), m.get());
                    if (habitat == FlockHabitat::Water) {
                        made->setVector(kCreatureParam, {1.0f, b.min.z, b.max.z, beatSize});
                    } else {
                        const float half = std::max(b.max.x, -b.min.x);
                        made->setVector(kCreatureParam, {2.0f, wing.x * half, wing.y * half, beatSize});
                        made->setVector(kWingParam, {wingRaise, 0.0f, 0.0f, 0.0f});
                    }
                    m = made;
                }
            const std::string variant = name() + "/" + v.name;
            LodChainDesc c = lodChainOf(r, std::move(v), variant);
            c.impostor = false; // (it would be still: wings and tails move in the vertex shader)
            c.cookedImpostor = nullptr;
            c.maxLevels = 4;
            InstanceGroupDesc d;
            d.name = name();
            d.lods = buildLodChain(r, std::move(c));
            d.castShadows = shadowDistance > 0.0f;
            d.cullDistance = viewDistance;
            d.shadowDistance = shadowDistance;
            d.moving = true;
            m_groups.push_back(r.createInstanceGroup(d, uint32_t((size_t(std::max(count, 0)) + variants - 1) / variants) + 1));
        }
        m_bodyLength = std::max(all.max.z - all.min.z, 0.01f);
        m_bodyRadius = glm::length(all.extents()) * 1.3f; // (a turned tail, a raised wing)
    } catch (const std::exception& e) {
        log::warn("{}: can't load '{}': {}", name(), model, e.what());
        m_groups.clear();
    }
}

bool Flock::findRoute(const Terrain* terrain)
{
    Spline* spline = getComponent<Spline>();
    if (!route.empty()) {
        const GameObject* o = scene().find(route);
        spline = o ? o->getComponent<Spline>() : nullptr;
        if (!spline) return false; // (not there yet: a streamed sector, another file)
    }
    const uint64_t terrainVersion = terrain ? terrain->version() : 0;
    if (terrainVersion != m_terrainVersion) {
        m_terrainVersion = terrainVersion;
        m_dirty = m_dirty || m_sim.boids().empty();
    }
    if (spline) {
        const uint64_t v = spline->version();
        if (v != m_routeVersion || !m_sim.route || m_circleRadius >= 0.0f) {
            m_sim.route = spline->path();
            m_routeVersion = v;
            m_circleRadius = -1.0f;
            m_dirty = true;
        }
    } else if (const glm::vec3 at = transform().position(); !m_sim.route || at != m_circleAt || radius != m_circleRadius) {
        m_circleAt = at;
        m_circleRadius = std::max(radius, 0.0f);
        std::vector<SplinePoint> points(12);
        for (size_t i = 0; i < points.size(); ++i) {
            const float a = float(i) / float(points.size()) * 6.2831853f;
            points[i].position = at + glm::vec3(std::cos(a), 0.0f, std::sin(a)) * std::max(radius, 0.05f);
        }
        m_sim.route = std::make_shared<SplinePath>(SplinePath::build(points, true, glm::mat4(1.0f), std::max(radius * 0.1f, 0.05f)));
        m_dirty = true;
    }
    return m_sim.route && !m_sim.route->empty();
}

void Flock::applySettings()
{
    FlockSettings& s = m_sim.settings;
    s.habitat = habitat;
    s.spacing = std::max(spacing, 0.01f);
    s.sight = std::max(sight, 0.05f);
    s.separation = separation;
    s.alignment = alignment;
    s.cohesion = cohesion;
    s.wander = wander;
    s.routeSpeed = std::max(routeSpeed, 0.0f);
    s.spread = std::max(spread, 0.05f);
    s.height = height;
    s.cruiseSpeed = std::max(cruiseSpeed, 0.01f);
    s.burstSpeed = std::max(burstSpeed, s.cruiseSpeed);
    s.turnRate = turnRate;
    s.fleeDistance = fleeDistance;
    s.calmTime = calmTime;
    s.bodyLength = m_bodyLength;
    s.beatRate = beatRate;
    s.glide = glide;
    m_sim.routeFrom = routeFrom;
    m_sim.routeTo = routeTo;
}

void Flock::update(float dt)
{
    VE_PROFILE("Flocks");
    const Terrain* terrain = Terrain::find(scene());
    if (m_modelDirty) buildModel();
    if (!findRoute(terrain)) return;
    applySettings();
    if (habitat == FlockHabitat::Water) {
        m_sim.surroundings = [terrain](float x, float z) {
            FlockSurroundings s;
            if (!terrain) return s;
            const WaterSample w = terrain->water(x, z);
            s.open = w.wet;
            s.high = w.surface;
            s.low = w.surface - w.depth;
            s.flow = w.flow;
            return s;
        };
        if (!terrain) m_sim.surroundings = nullptr;
    } else {
        m_sim.surroundings = [terrain](float x, float z) {
            FlockSurroundings s;
            if (terrain && terrain->inBounds(x, z)) s.low = terrain->height(x, z);
            return s;
        };
    }
    if (m_dirty) {
        // Fish wait for the river's water (the terrain's first snapshot).
        const glm::vec3 at = m_sim.route->at(m_sim.route->closed() ? 0.0f : routeFrom).position;
        if (habitat == FlockHabitat::Water && terrain && !terrain->water(at.x, at.z).wet) return;
        m_sim.reset(uint32_t(std::max(count, 0)), uint32_t(seed), scaleRange);
        for (int i = 0; i < 60; ++i) m_sim.step(0.1f); // (scattered at random: they fall into place before anyone sees them)
        m_dirty = false;
        m_wait = 0.0f;
        for (auto& g : m_groups) g->clear();
        m_handles.clear();
    }

    // How far it is decides how often it thinks: every frame near by, ten times
    // a second further out (drifting on in between), not at all out of sight.
    float distance = 0.0f;
    if (const Camera* cam = scene().mainCamera())
        distance = std::max(glm::length(cam->transform().position() - m_sim.centre()) - spread, 0.0f);
    m_awake = distance < viewDistance * 1.2f;
    for (auto& g : m_groups) g->setHidden(!m_awake);
    if (!m_awake) return;
    m_wait += dt;
    if (distance < viewDistance * 0.5f || m_wait >= 0.1f) {
        m_alarms.clear();
        if (fleeDistance > 0.0f)
            scene().forEachActive<FlockThreat>([&](FlockThreat& t) { m_alarms.push_back({t.transform().transformPoint(t.offset), t.size}); });
        m_sim.step(m_wait, m_alarms);
        m_wait = 0.0f;
    }
    draw(m_wait);
}

void Flock::draw(float ahead)
{
    if (m_groups.empty()) return;
    AABB bounds;
    const auto& boids = m_sim.boids();
    const bool fresh = m_handles.size() != boids.size();
    if (fresh) m_handles.resize(boids.size());
    for (size_t i = 0; i < boids.size(); ++i) {
        const Boid& b = boids[i];
        const glm::vec3 at = b.position + (b.velocity + b.drift) * ahead;
        const glm::mat4 m = glm::translate(glm::mat4(1.0f), at) * glm::mat4_cast(b.rotation) * glm::scale(glm::mat4(1.0f), glm::vec3(b.scale));
        const glm::vec4 custom(b.phase, b.effort, b.bend, 0.88f + 0.24f * b.temper);
        InstanceGroup& g = *m_groups[i % m_groups.size()];
        if (fresh) {
            m_handles[i] = g.add(m, custom);
        } else {
            g.set(m_handles[i], m);
            g.setCustom(m_handles[i], custom);
        }
        bounds.expand(at);
    }
    if (boids.empty()) return;
    const float reach = m_bodyRadius * std::max(scaleRange.x, scaleRange.y);
    bounds.min -= glm::vec3(reach);
    bounds.max += glm::vec3(reach);
    for (auto& g : m_groups) g->setBounds(bounds);
}

void registerFlockTypes(TypeRegistry& r)
{
    r.add<FlockThreat>("FlockThreat", [](TypeBuilder<FlockThreat>& t) {
        t.category("World");
        t.about("Something that flocks of fish or birds flee from: a player, a predator, a car.");
        t.field("size", &FlockThreat::size).range(0.0f, 20.0f).speed(0.05f).label("Scare size").unit("×")
            .tooltip("Multiplies the distance flocks flee from it: 2 scares them from twice as far.");
        t.field("offset", &FlockThreat::offset).tooltip("Where on the object the threat is, in meters along its own axes.");
    });
    r.add<Flock>("Flock", [](TypeBuilder<Flock>& t) {
        t.category("World");
        t.about("A shoal of fish or a flock of birds that steers itself along a route. Scenery only: it has no collision.");
        t.field("model", &Flock::model).assets(".gltf .glb").list("|;")
            .tooltip("Model of one animal at rest, looking down -Z. With several, they mix in the flock.");
        t.enumField("habitat", &Flock::habitat, {"Water", "Air"}).tooltip("Fish stay in the water, off the bed and the banks. Birds fly over the route.");
        t.field("count", &Flock::count).range(0, 5000).tooltip("How many animals there are.");
        t.field("scaleRange", &Flock::scaleRange).fromTo().label("Size range").unit("×")
            .tooltip("Each animal gets a random size between these, as a multiple of the model's.");
        t.field("route", &Flock::route).choices(objectChoices<Spline>).header("Route")
            .tooltip("Object whose spline they follow, such as a river. Empty uses this object's own spline, or a circle around it.");
        t.field("routeFrom", &Flock::routeFrom).range(0.0f, 100000.0f).speed(0.5f).label("Route start").unit("m")
            .tooltip("Where on the route their stretch begins, measured along it.");
        t.field("routeTo", &Flock::routeTo).range(0.0f, 100000.0f).speed(0.5f).label("Route end").unit("m")
            .tooltip("Where on the route their stretch ends. They go back and forth between the two. 0 uses the whole rest of the route.");
        t.field("radius", &Flock::radius).range(0.0f, 5000.0f).speed(0.1f).label("Circle radius").unit("m")
            .tooltip("Size of the circle they follow when there is no route.");
        t.field("routeSpeed", &Flock::routeSpeed).range(0.0f, 50.0f).speed(0.01f).unit("m/s")
            .tooltip("How fast the flock moves along the route. 0 keeps it in one place.");
        t.field("spread", &Flock::spread).range(0.05f, 500.0f).speed(0.05f).label("Roaming distance").unit("m")
            .tooltip("How far animals stray from the flock's place on the route before they turn back.");
        t.field("height", &Flock::height).label("Height limits").unit("m")
            .tooltip("Fish: distance kept from the bed, then from the surface. Birds: lowest, then highest flight above the route.");
        t.field("cruiseSpeed", &Flock::cruiseSpeed).range(0.01f, 60.0f).speed(0.01f).header("Movement").unit("m/s")
            .tooltip("Normal speed through the water or air.");
        t.field("turnRate", &Flock::turnRate).range(1.0f, 1000.0f).speed(1.0f).label("Turn speed").unit("°/s")
            .tooltip("The fastest they can turn at cruise speed.");
        t.field("beatRate", &Flock::beatRate).range(0.0f, 30.0f).speed(0.05f).label("Beat rate").unit("/s")
            .tooltip("Tail or wing beats each second at cruise speed.");
        t.field("beatSize", &Flock::beatSize).range(0.0f, 2.0f).speed(0.005f).label("Beat size")
            .tooltip("Fish: how far the tail swings, as a share of the body length. Birds: how far the wings swing, in radians.");
        t.field("glide", &Flock::glide).range(0.0f, 1.0f).speed(0.01f).label("Glide time")
            .tooltip("Birds only: share of the time they glide instead of flapping. 0 never glides.");
        t.field("wingRaise", &Flock::wingRaise).range(-1.0f, 1.0f).speed(0.005f).label("Wing raise").radians()
            .tooltip("Birds only: how far the wings are raised in a glide. Below 0 they hang down.");
        t.field("spacing", &Flock::spacing).range(0.01f, 50.0f).speed(0.01f).header("Flocking").unit("m").tooltip("Distance the animals keep from each other.");
        t.field("sight", &Flock::sight).range(0.05f, 200.0f).speed(0.05f).label("Sight distance").unit("m")
            .tooltip("How far away they notice their neighbors.");
        t.field("separation", &Flock::separation).range(0.0f, 10.0f).speed(0.01f).tooltip("How strongly they keep apart. Higher makes a looser flock.");
        t.field("alignment", &Flock::alignment).range(0.0f, 10.0f).speed(0.01f).tooltip("How strongly they turn the same way as their neighbors.");
        t.field("cohesion", &Flock::cohesion).range(0.0f, 10.0f).speed(0.01f).tooltip("How strongly they close up. Higher makes a tighter flock.");
        t.field("wander", &Flock::wander).range(0.0f, 10.0f).speed(0.01f).tooltip("How much each animal goes its own way.");
        t.field("fleeDistance", &Flock::fleeDistance).range(0.0f, 500.0f).speed(0.05f).header("Fleeing").unit("m")
            .tooltip("How near a flock threat scares them, times that threat's scare size. 0 means nothing does.");
        t.field("burstSpeed", &Flock::burstSpeed).range(0.01f, 60.0f).speed(0.01f).label("Flee speed").unit("m/s").tooltip("Speed while they flee.");
        t.field("calmTime", &Flock::calmTime).range(0.1f, 60.0f).speed(0.05f).label("Calm down time").unit("s").tooltip("How long until a scare is forgotten.");
        t.field("viewDistance", &Flock::viewDistance).range(1.0f, 5000.0f).speed(1.0f).header("Shadows and distance").label("Draw distance").unit("m")
            .tooltip("The flock is not drawn beyond this, and stops moving a little further out.");
        t.field("shadowDistance", &Flock::shadowDistance).range(0.0f, 5000.0f).speed(1.0f).unit("m")
            .tooltip("The animals cast no shadows beyond this distance. 0 turns their shadows off.");
        t.field("wing", &Flock::wing).header("Advanced", true).label("Wing joints")
            .tooltip("Birds only: where the wing leaves the body, then its wrist. 0 is the middle of the bird, 1 is the wing tip.");
        t.field("seed", &Flock::seed).label("Random seed").tooltip("Change this for different sizes, places and habits.");
        t.onChanged([](Flock& f) { f.markDirty(); });
    });
}

} // namespace ve
