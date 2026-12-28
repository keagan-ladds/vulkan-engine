// Navigation checks: a walkers' navmesh and a vehicles' one over the same
// ground, and NavMeshSurface::find picking between them by agent size.

#include "TestUtil.hpp"

#include <ve/nav/Navigation.hpp>

#include <cmath>

namespace {

using namespace tb;

float pathLength(const ve::NavPath& p)
{
    float length = 0.0f;
    for (size_t i = 1; i < p.corners.size(); ++i) length += glm::distance(p.corners[i - 1], p.corners[i]);
    return length;
}

/// A wall across the middle with a 2 m gap: people walk through it, a car
/// (1.2 m agent radius: 2.4 m across) has to go round the wall's end.
class NavVehicleSurface : public Test {
    ve::NavMeshSurface* m_walk = nullptr;
    ve::NavMeshSurface* m_car = nullptr;
    void setup(Context& ctx) override
    {
        box(ctx, "Nav ground", {0.0f, -0.5f, 0.0f}, {32.0f, 0.5f, 22.0f}, {0.5f, 0.55f, 0.5f, 1.0f}, ve::BodyType::Static);
        box(ctx, "Wall west", {-11.0f, 1.0f, 0.0f}, {10.0f, 1.0f, 0.5f}, {0.7f, 0.6f, 0.5f, 1.0f}, ve::BodyType::Static);
        box(ctx, "Wall east", {11.0f, 1.0f, 0.0f}, {10.0f, 1.0f, 0.5f}, {0.7f, 0.6f, 0.5f, 1.0f}, ve::BodyType::Static);
        // The car's surface first: find() mustn't depend on the order.
        m_car = &ctx.spawn("Car navmesh").addComponent<ve::NavMeshSurface>();
        m_car->settings.agentRadius = 1.2f;
        m_car->settings.cellSize = 0.5f;
        m_car->size = {64.0f, 10.0f, 44.0f};
        m_car->includeTerrain = false;
        m_walk = &ctx.spawn("Walk navmesh").addComponent<ve::NavMeshSurface>();
        m_walk->size = {64.0f, 10.0f, 44.0f};
        m_walk->includeTerrain = false;
        ctx.lookAt({0.0f, 40.0f, 25.0f}, {0.0f, 0.0f, 0.0f});
    }
    float timeout() const override { return 30.0f; }
    void update(Context& ctx, float) override
    {
        if (!m_walk->ready() || !m_car->ready() || m_walk->progress() < 1.0f || m_car->progress() < 1.0f) return;
        ve::Scene& scene = ctx.root().scene();
        ctx.check("find() gives the walkers' surface", ve::NavMeshSurface::find(scene) == m_walk);
        ctx.check("find(1.2) gives the vehicles' surface", ve::NavMeshSurface::find(scene, 1.2f) == m_car);
        ctx.check("find(3) (none that wide) gives the widest", ve::NavMeshSurface::find(scene, 3.0f) == m_car);
        const glm::vec3 from(0.0f, 0.0f, 10.0f), to(0.0f, 0.0f, -10.0f);
        const ve::NavPath walk = m_walk->findPath(from, to), car = m_car->findPath(from, to);
        const float lw = pathLength(walk), lc = pathLength(car);
        ctx.check("people walk through the 2 m gap", walk.complete && lw < 22.0f, "path " + fmt(lw) + " m");
        ctx.check("a car goes round the wall", car.complete && lc > 40.0f, "path " + fmt(lc) + " m");
        float closest = 1e9f; // how near the car's path comes to the wall (its corners)
        for (const glm::vec3& c : car.corners) closest = std::min(closest, std::abs(c.z) - 0.5f + (std::abs(c.x) > 21.0f ? 99.0f : 0.0f));
        const auto inGap = m_car->nearestPoint({0.0f, 0.0f, 0.0f}, {0.6f, 2.0f, 0.6f});
        ctx.check("the vehicles' navmesh keeps 1.2 m from walls", !inGap && closest >= 1.0f,
                  std::string(inGap ? "has a polygon in the gap" : "none in the gap") + ", corners " + fmt(closest) + " m from the wall face");
        ctx.pass();
    }
};
TB_TEST(NavVehicleSurface, "nav.vehicle_surface", "A walkers' and a vehicles' navmesh: people go through a 2 m gap, a car round the wall");

} // namespace
