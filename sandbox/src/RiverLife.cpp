#include "RiverLife.hpp"

#include <ve/core/Log.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/scene/Transform.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WaterInteraction.hpp>

#include <glm/gtc/quaternion.hpp>

#include <cmath>

namespace savanna {

namespace {

std::shared_ptr<const ve::SplinePath> riverPath(ve::Scene& scene, const std::string& name)
{
    ve::GameObject* o = scene.find(name);
    ve::Spline* spline = o ? o->getComponent<ve::Spline>() : nullptr;
    return spline ? spline->path() : nullptr;
}

} // namespace

void DriftingBarrels::putIn(ve::GameObject& barrel, int index)
{
    const auto path = riverPath(scene(), river);
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    if (!path || path->empty() || !terrain) return;
    const ve::SplinePath::Sample s = path->at(startAlong + spacing * float(index));
    const ve::WaterSample w = terrain->water(s.position.x, s.position.z);
    const float y = (w.wet ? w.surface : terrain->height(s.position.x, s.position.z)) + 0.6f;
    const glm::quat lying = glm::angleAxis(glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
                            glm::angleAxis(float(index) * 1.3f, glm::vec3(0.0f, 0.0f, 1.0f));
    if (auto* rb = barrel.getComponent<ve::Rigidbody>(); rb && rb->created()) {
        rb->teleport({s.position.x, y, s.position.z}, lying);
        rb->setLinearVelocity(glm::vec3(0.0f));
        rb->setAngularVelocity(glm::vec3(0.0f));
    } else {
        barrel.transform().setPosition({s.position.x, y, s.position.z});
        barrel.transform().setRotation(lying);
    }
}

void DriftingBarrels::update(float dt)
{
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    const auto path = riverPath(scene(), river);
    if (!terrain || !path || path->empty()) return;
    if (!m_spawned) {
        // Wait for the river's water (the terrain's first snapshot).
        const ve::SplinePath::Sample s = path->at(startAlong);
        if (!terrain->water(s.position.x, s.position.z).wet) return;
        m_spawned = true;
        for (int i = 0; i < count; ++i) {
            ve::GameObject& b = scene().spawn("Drifting barrel");
            b.tag = "barrel";
            auto& look = b.addComponent<ve::PrimitiveRenderer>();
            look.shape = ve::PrimitiveRenderer::Shape::Cylinder;
            look.size = {0.6f, 0.9f, 0.6f};
            look.color = i % 2 ? glm::vec4(0.45f, 0.12f, 0.08f, 1.0f) : glm::vec4(0.18f, 0.25f, 0.32f, 1.0f);
            look.roughness = 0.55f;
            auto& body = b.addComponent<ve::Rigidbody>(ve::Collider{}, ve::BodyType::Dynamic);
            body.shape = ve::ColliderShape::Cylinder;
            body.shapeSize = {0.6f, 0.9f, 0.6f};
            body.mass = 60.0f; // (a part-full barrel: floats about half under)
            body.layer = "Debris";
            body.surface = "Wood";
            b.addComponent<ve::Buoyancy>();
            auto& wake = b.addComponent<ve::WaterDisturber>();
            wake.radius = 0.45f;
            wake.strength = 0.8f;
            wake.foam = 0.6f;
            putIn(b, i);
            m_barrels.emplace_back(&b);
            m_stuck.push_back(0.0f);
        }
        return;
    }
    // Back to the top: reached the swamp, stuck on a bank for half a minute,
    // or fell out of the world.
    for (size_t i = 0; i < m_barrels.size(); ++i) {
        ve::GameObject* b = m_barrels[i].get(scene());
        if (!b) continue;
        const glm::vec3 p = b->transform().position();
        const auto* rb = b->getComponent<ve::Rigidbody>();
        const float speed = rb && rb->created() ? glm::length(rb->linearVelocity()) : 1.0f;
        m_stuck[i] = speed < 0.15f ? m_stuck[i] + dt : 0.0f;
        const ve::SplinePath::Closest c = path->closest(p, 60.0f);
        const bool atMouth = std::isfinite(c.separation) && c.distance > path->length() - 15.0f;
        const bool lost = !std::isfinite(c.separation) || p.y < terrain->height(p.x, p.z) - 5.0f;
        if (atMouth || lost || m_stuck[i] > 30.0f) {
            putIn(*b, int(i));
            m_stuck[i] = 0.0f;
        }
    }
}

void WakeTest::start()
{
    auto& d = addComponent<ve::WaterDisturber>();
    d.radius = 0.2f; // (legs, as the player's)
    update(0.0f);
    if (const ve::Terrain* terrain = ve::Terrain::find(scene())) {
        const ve::WaterSample w = terrain->water(m_centre.x, m_centre.y);
        ve::log::info("Wake test at {:.1f}, {:.1f}: ground {:.2f}, water {} at {:.2f} ({:.2f} m deep)", m_centre.x, m_centre.y,
                      terrain->height(m_centre.x, m_centre.y), w.wet ? "yes" : "no", w.surface, w.depth);
    }
}

void WakeTest::update(float dt)
{
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    if (!terrain) return;
    m_angle += dt * 1.5f / 2.0f; // 1.5 m/s on a 2 m radius
    const glm::vec2 p = m_centre + 2.0f * glm::vec2(std::cos(m_angle), std::sin(m_angle));
    transform().setPosition({p.x, terrain->height(p.x, p.y) + 0.1f, p.y});
}

} // namespace savanna
