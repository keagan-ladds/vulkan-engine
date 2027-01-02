#include "ve/world/WaterInteraction.hpp"

#include "ve/physics/Physics.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Transform.hpp"
#include "ve/world/WaterSurface.hpp"

#include <algorithm>
#include <cmath>

namespace ve {

namespace {

constexpr float kGravity = 9.81f;

/// How much a disturber at `depth` below the surface (m) touches it: none
/// above the surface by more than its radius, fully once its centre is under,
/// fading out again deeper than 1.5 .. 3 m (a fish doesn't ripple the surface).
float surfaceContact(float depth, float radius)
{
    const float r = std::max(radius, 0.01f);
    const float in = std::clamp((depth + r) / r, 0.0f, 1.0f);
    const float deep = std::clamp((depth - 1.5f) / 1.5f, 0.0f, 1.0f);
    return in * (1.0f - deep * deep * (3.0f - 2.0f * deep));
}

} // namespace

// --- Asking -------------------------------------------------------------------

WaterSample waterAt(const Scene& scene, float x, float z)
{
    const Terrain* terrain = Terrain::find(scene);
    WaterSample found = terrain ? terrain->water(x, z) : WaterSample{};
    const WaterSurface* surface = scene.findFirst<WaterSurface>();
    if (!surface || surface->planes().empty()) return found;
    const std::shared_ptr<const TerrainData> data = terrain ? terrain->data() : nullptr;
    for (const WaterSurface::Plane& p : surface->planes()) {
        const glm::vec2 in = p.size * 0.5f - glm::abs(glm::vec2(x - p.centre.x, z - p.centre.z));
        if (in.x < 0.0f || in.y < 0.0f || (found.wet && found.surface >= p.centre.y)) continue;
        const float depth = data ? p.centre.y - data->height(x, z) : 1000.0f;
        if (depth <= 0.0f) continue;
        found = {};
        found.wet = true;
        found.surface = p.centre.y;
        found.depth = depth;
        found.shore = std::min(in.x, in.y);
    }
    return found;
}

std::optional<WaterHit> waterCrossing(const Scene& scene, const glm::vec3& from, const glm::vec3& to)
{
    // (Steps of 1 m along the ground at first: the surface is level or nearly so, its edges are what could be missed.)
    const float length = glm::distance(from, to), flat = glm::length(glm::vec2(to.x - from.x, to.z - from.z));
    if (length < 1e-5f) return {};
    const int steps = std::clamp(int(std::ceil(flat)), 1, 512);
    const auto above = [&](float t, WaterSample& w) {
        const glm::vec3 p = glm::mix(from, to, t);
        w = waterAt(scene, p.x, p.z);
        return !w.wet || p.y > w.surface;
    };
    WaterSample w;
    if (!above(0.0f, w)) return {};
    for (int i = 1; i <= steps; ++i) {
        float a = float(i - 1) / float(steps), b = float(i) / float(steps);
        if (above(b, w)) continue;
        WaterSample at = w;
        for (int k = 0; k < 20; ++k) {
            const float mid = (a + b) * 0.5f;
            if (above(mid, w)) a = mid;
            else b = mid, at = w;
        }
        const glm::vec3 p = glm::mix(from, to, b);
        // (Into the side of the water, through its bank: the ground was hit, not the surface.)
        if (at.surface - p.y > 0.05f + 1e-3f * length) return {};
        return WaterHit{{p.x, at.surface, p.z}, b * length, at};
    }
    return {};
}

// --- WaterDisturber ----------------------------------------------------------

void WaterDisturber::start()
{
    // The scene's WaterSurface tracks disturbers (there may be no river or
    // lake yet: the sea, or water added later in the editor).
    WaterSurface::ensure(gameObject().scene());
}

// --- WaterSurface: disturbers, splashes, events ------------------------------

std::function<void()>& WaterSurface::simulationPanel()
{
    static std::function<void()> panel;
    return panel;
}

void WaterSurface::setSimulationPanel(std::function<void()> panel)
{
    simulationPanel() = std::move(panel);
}

int WaterSurface::listen(WaterListener listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace_back(id, std::move(listener));
    return id;
}

void WaterSurface::unlisten(int id)
{
    std::erase_if(m_listeners, [id](const auto& l) { return l.first == id; });
}

void WaterSurface::setPlane(const Plane& plane)
{
    const auto it = std::find_if(m_planes.begin(), m_planes.end(), [&](const Plane& p) { return p.object == plane.object; });
    if (it == m_planes.end()) m_planes.push_back(plane);
    else if (*it == plane) return;
    else *it = plane;
    ++m_planeChanges;
}

void WaterSurface::removePlane(uint64_t object)
{
    if (std::erase_if(m_planes, [object](const Plane& p) { return p.object == object; })) ++m_planeChanges;
}

void WaterSurface::splash(const glm::vec3& position, float radius, float strength)
{
    WaterImpulse i;
    i.position = position;
    i.radius = std::max(radius, 0.05f);
    i.push = std::max(strength, 0.0f);
    i.foam = std::clamp(strength * 4.0f, 0.0f, 1.0f);
    m_splashes.push_back(i);
}

void WaterSurface::lateUpdate(float dt)
{
    updateDisturbers(dt);
}

void WaterSurface::updateDisturbers(float dt)
{
    m_impulses.clear();
    m_disturberStats = {};
    std::vector<std::pair<WaterDisturber*, WaterEvent>> events;
    scene().forEach<WaterDisturber>([&](WaterDisturber& d) {
        if (!d.isActive()) {
            d.m_tracked = false;
            d.m_inWater = false;
            return;
        }
        ++m_disturberStats.tracked;
        const glm::vec3 p = d.transform().transformPoint(d.offset);
        d.m_velocity = d.m_tracked && dt > 0.0f ? (p - d.m_position) / dt : glm::vec3(0.0f);
        // A teleport isn't motion.
        if (glm::length(d.m_velocity) > 100.0f) d.m_velocity = glm::vec3(0.0f);
        d.m_position = p;
        d.m_water = waterAt(scene(), p.x, p.z);
        const float before = d.m_depth;
        const bool wasIn = d.m_inWater, wasTracked = d.m_tracked;
        d.m_depth = d.m_water.wet ? d.m_water.surface - p.y : -1e30f;
        d.m_inWater = d.m_water.wet && d.m_depth > -std::max(d.radius, 0.01f);
        d.m_tracked = true;

        const glm::vec3 rel = d.m_velocity - glm::vec3(d.m_water.flow.x, 0.0f, d.m_water.flow.y);
        const float speed = glm::length(rel);
        WaterEvent e;
        e.position = p;
        e.depth = d.m_depth;
        e.speed = speed;
        e.body = d.m_water.body;
        if (wasTracked) {
            if (d.m_inWater != wasIn) {
                e.kind = d.m_inWater ? WaterEvent::Enter : WaterEvent::Leave;
                events.emplace_back(&d, e);
            }
            if (d.m_water.wet && before > -1e29f)
                for (float mark : d.depthMarks)
                    if ((before < mark) != (d.m_depth < mark)) {
                        WaterEvent m = e;
                        m.kind = WaterEvent::DepthPast;
                        m.mark = mark;
                        m.deeper = d.m_depth >= mark;
                        events.emplace_back(&d, m);
                    }
        }
        if (!d.m_inWater) return;
        ++m_disturberStats.inWater;
        // Into the simulation: pushes the surface in proportion to its speed
        // through the water (a still foot in still water leaves no ripples),
        // plus a splash where it came in fast from above.
        const float contact = surfaceContact(d.m_depth, d.radius);
        WaterImpulse i;
        i.position = {p.x, d.m_water.surface, p.z};
        i.radius = std::max(d.radius, 0.05f);
        i.velocity = {rel.x, rel.z};
        i.push = d.strength * contact * std::min(speed, 6.0f) * dt * 0.25f;
        if (wasTracked && !wasIn) i.push += d.strength * std::clamp(-d.m_velocity.y, 0.0f, 12.0f) * 0.04f;
        i.foam = d.foam * contact * std::clamp(speed * 0.5f, 0.0f, 1.0f) * std::min(dt * 2.0f, 1.0f);
        if (i.push > 0.0f || i.foam > 0.0f) m_impulses.push_back(i);
    });
    // Splashes: only where there is water, at its surface.
    m_disturberStats.splashes = uint32_t(m_splashes.size());
    for (WaterImpulse i : m_splashes) {
        const WaterSample w = waterAt(scene(), i.position.x, i.position.z);
        if (!w.wet) continue;
        i.position.y = w.surface;
        m_impulses.push_back(i);
    }
    m_splashes.clear();
    // Events last: a listener may add, remove or move disturbers.
    for (auto& [d, e] : events) {
        if (d->onWater) d->onWater(*d, e);
        for (auto& [id, l] : m_listeners)
            if (l) l(*d, e);
    }
}

// --- Buoyancy -----------------------------------------------------------------

void Buoyancy::fixedUpdate(float dt)
{
    Rigidbody* rb = gameObject().getComponent<Rigidbody>();
    m_submerged = 0.0f;
    if (!rb || !rb->created() || rb->type != BodyType::Dynamic || dt <= 0.0f) return;

    // The shape: sample points, volume and the height each point stands for.
    const glm::vec3 size = rb->shapeSize * transform().localScale();
    std::vector<glm::vec3> local = points;
    if (local.empty()) {
        if (rb->shape != ColliderShape::Custom) {
            const glm::vec3 h = rb->shapeSize * 0.4f;
            for (int c = 0; c < 8; ++c)
                local.push_back(rb->shapeOffset + glm::vec3(c & 1 ? h.x : -h.x, c & 2 ? h.y : -h.y, c & 4 ? h.z : -h.z));
        } else {
            local.push_back(glm::vec3(0.0f));
        }
    }
    float vol = volume;
    if (vol <= 0.0f) {
        switch (rb->shape) {
        case ColliderShape::Sphere: vol = 4.18879f * std::pow(size.x * 0.5f, 3.0f); break;
        case ColliderShape::Capsule:
        case ColliderShape::Cylinder: vol = 3.14159f * size.x * size.x * 0.25f * size.y; break;
        default: vol = size.x * size.y * size.z; break;
        }
    }
    const float height = pointHeight > 0.0f ? pointHeight : std::max(size.y * 0.5f, 0.05f);
    const float mass = rb->mass > 0.0f ? rb->mass : vol * 1000.0f;
    const float n = float(local.size());
    const glm::vec3 centre = transform().position();
    const glm::vec3 v = rb->linearVelocity(), w = rb->angularVelocity();
    float under = 0.0f;
    for (const glm::vec3& lp : local) {
        const glm::vec3 p = transform().transformPoint(lp);
        const WaterSample s = waterAt(gameObject().scene(), p.x, p.z);
        if (!s.wet) continue;
        // Fully under at `height` below the point's own height, out at the surface.
        const float f = std::clamp((s.surface - (p.y - height * 0.5f)) / height, 0.0f, 1.0f);
        if (f <= 0.0f) continue;
        under += f;
        // Archimedes: the displaced water's weight, up.
        glm::vec3 impulse(0.0f, waterDensity * kGravity * (vol / n) * f * dt, 0.0f);
        // Drag towards the water's velocity (the flow carries it along).
        const glm::vec3 pv = v + glm::cross(w, p - centre);
        const glm::vec3 waterV(s.flow.x * flowPush, 0.0f, s.flow.y * flowPush);
        const glm::vec3 rel = pv - waterV;
        const float k = 1.0f - std::exp(-std::max(drag, 0.0f) * f * dt);
        const float kv = 1.0f - std::exp(-std::max(bobDamping, 0.0f) * f * dt);
        impulse -= (mass / n) * glm::vec3(rel.x * k, rel.y * kv, rel.z * k);
        rb->addImpulseAt(impulse, p);
    }
    m_submerged = under / n;
    if (m_submerged > 0.0f && angularDrag > 0.0f) rb->setAngularVelocity(w * std::exp(-angularDrag * m_submerged * dt));
}

// --- Reflection ---------------------------------------------------------------

void registerWaterInteractionTypes(TypeRegistry& r)
{
    r.add<WaterDisturber>("WaterDisturber", [](TypeBuilder<WaterDisturber>& t) {
        t.category("World");
        t.about("Makes ripples and foam where the object moves through water: a foot, a wheel, a hull.");
        t.field("radius", &WaterDisturber::radius).range(0.01f, 20.0f).speed(0.01f).unit("m")
            .tooltip("Size of the part that touches the water. A foot is about 0.3, a wheel 0.5.");
        t.field("strength", &WaterDisturber::strength).range(0.0f, 10.0f).speed(0.01f)
            .tooltip("How hard it pushes the water as it moves. 1 is a wading person. 0 leaves no ripples.");
        t.field("foam", &WaterDisturber::foam).range(0.0f, 4.0f).speed(0.01f)
            .tooltip("How much foam it leaves as it moves. 1 is a wading person, 0 leaves none.");
        t.field("offset", &WaterDisturber::offset).tooltip("Where on the object it touches the water, in meters along the object's own axes.");
        t.property(
             "depthMarks", FieldKind::Json, [](const WaterDisturber& d) { return Json(d.depthMarks); },
             [](WaterDisturber& d, const Json& j) {
                 d.depthMarks.clear();
                 if (j.is_array())
                     for (const Json& v : j)
                         if (v.is_number()) d.depthMarks.push_back(v.get<float>());
             })
            .tooltip("Depths in meters that tell the game when they are crossed, such as [0.6, 1.2]. Empty reports only entering and leaving.");
    });
    r.add<Buoyancy>("Buoyancy", [](TypeBuilder<Buoyancy>& t) {
        t.category("Physics");
        t.about("Makes a dynamic rigidbody float: water pushes it up, slows it and carries it along.");
        t.field("volume", &Buoyancy::volume).range(0.0f, 10000.0f).speed(0.01f).unit("m³")
            .tooltip("Volume that can be under water. More floats higher. 0 takes it from the rigidbody's shape.");
        t.field("waterDensity", &Buoyancy::waterDensity).range(100.0f, 3000.0f).speed(1.0f).unit("kg/m³")
            .tooltip("Weight of the water. Fresh water is 1000. Heavier liquids, such as mud, lift more.");
        t.field("flowPush", &Buoyancy::flowPush).range(0.0f, 2.0f).speed(0.01f)
            .tooltip("How much the current carries it along. 0 is not at all, 1 is at the speed of the water.");
        t.field("drag", &Buoyancy::drag).range(0.0f, 20.0f).speed(0.01f).header("Damping").unit("/s")
            .tooltip("How quickly it loses speed through the water when fully under.");
        t.field("bobDamping", &Buoyancy::bobDamping).range(0.0f, 50.0f).speed(0.05f).unit("/s")
            .tooltip("How quickly bobbing up and down dies away when fully under.");
        t.field("angularDrag", &Buoyancy::angularDrag).range(0.0f, 20.0f).speed(0.01f).label("Spin damping").unit("/s")
            .tooltip("How quickly spinning dies away when fully under.");
        t.property(
             "points", FieldKind::Json,
             [](const Buoyancy& b) {
                 Json a = Json::array();
                 for (const glm::vec3& p : b.points) a.push_back({p.x, p.y, p.z});
                 return a;
             },
             [](Buoyancy& b, const Json& j) {
                 b.points.clear();
                 if (j.is_array())
                     for (const Json& v : j)
                         if (v.is_array() && v.size() == 3) b.points.emplace_back(v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
             })
            .header("Advanced", true).label("Sample points").tooltip("Places that the water pushes up, as [[x, y, z], ...] in meters. Empty uses the corners of the rigidbody's shape.");
        t.field("pointHeight", &Buoyancy::pointHeight).range(0.0f, 100.0f).speed(0.01f).unit("m")
            .tooltip("Depth at which a sample point counts as fully under water. 0 uses half the height of the shape.");
    });
}

} // namespace ve
