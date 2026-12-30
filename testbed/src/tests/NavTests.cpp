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

/// Someone walks round a wall; then a crate shuts the way it took and it walks round the other side.
class NavWalker : public Test {
    static constexpr glm::vec3 kFrom{-1.0f, 0.0f, 6.0f}, kTo{-1.0f, 0.0f, -6.0f};
    ve::NavMeshSurface* m_nav = nullptr;
    ve::NavAgent* m_agent = nullptr;
    int m_step = 0, m_since = 0;
    float m_west = 0.0f, m_east = 0.0f, m_fastest = 0.0f;
    uint32_t m_built = 0;
    void setup(Context& ctx) override
    {
        box(ctx, "Nav ground", {0.0f, -0.5f, 0.0f}, {8.0f, 0.5f, 10.0f}, {0.5f, 0.55f, 0.5f, 1.0f}, ve::BodyType::Static);
        box(ctx, "Wall", {0.0f, 1.0f, 0.0f}, {5.0f, 1.0f, 0.5f}, {0.7f, 0.6f, 0.5f, 1.0f}, ve::BodyType::Static); // (3 m free at each end)
        m_nav = &ctx.spawn("Navmesh").addComponent<ve::NavMeshSurface>();
        m_nav->size = {16.0f, 10.0f, 20.0f};
        m_nav->includeTerrain = false;
        ve::GameObject& walker = ctx.spawn("Walker");
        walker.transform().setPosition(kFrom);
        m_agent = &walker.addComponent<ve::NavAgent>();
        ctx.lookAt({0.0f, 20.0f, 14.0f}, {0.0f, 0.0f, 0.0f});
    }
    float timeout() const override { return 60.0f; }
    void update(Context& ctx, float) override
    {
        ++m_since;
        const glm::vec3 p = m_agent->transform().position();
        m_west = std::min(m_west, p.x);
        m_east = std::max(m_east, p.x);
        m_fastest = std::max(m_fastest, glm::length(m_agent->velocity()));
        const auto next = [&] {
            ++m_step;
            m_since = 0;
        };
        if (m_step == 0) {
            if (!m_nav->ready() || m_nav->progress() < 1.0f || !m_agent->onNavMesh()) return;
            const auto near = m_nav->randomPointNear(kFrom, 3.0f);
            ctx.check("a random place near is on the ground", near && std::abs(near->y) < 0.5f && glm::distance(*near, kFrom) < 6.0f);
            ctx.check("the wall is in the way of a straight line", m_nav->raycast(kFrom, kTo).has_value() && !m_nav->raycast(kFrom, kFrom + glm::vec3(3.0f, 0.0f, 0.0f)));
            ctx.check("it sets off", m_agent->setDestination(kTo));
            next();
        } else if (m_step == 1 || m_step == 3) {
            if (m_since < 5 || !m_agent->arrived()) return;
            const glm::vec3 goal = m_step == 1 ? kTo : kFrom;
            ctx.check(m_step == 1 ? "it arrives" : "and back", glm::distance(p, goal) < 0.6f, fmt(p));
            if (m_step == 1) {
                ctx.check("round the nearer end, not faster than it can", m_west < -5.0f && m_east < 1.0f && m_fastest < m_agent->speed + 0.2f, "x " + fmt(m_west, 1) + ", " + fmt(m_fastest, 1) + " m/s");
                m_built = m_nav->stats().tilesBuiltNow;
                box(ctx, "Crate", {-6.5f, 1.0f, 0.0f}, {1.5f, 1.0f, 0.5f}, {0.6f, 0.5f, 0.3f, 1.0f}, ve::BodyType::Static);
                next();
            } else {
                ctx.check("round the other end now", m_east > 5.0f && m_west > -5.0f, "x " + fmt(m_east, 1));
                ctx.pass();
            }
        } else if (m_step == 2) {
            if (m_since == 3) m_nav->rebuild({-8.0f, -1.0f, -5.0f, 1.0f}); // (the crate's body is there now)
            if (m_since < 6 || m_nav->stats().pending > 0) return;
            ctx.check("the ground around the crate is built again", m_nav->stats().tilesBuiltNow > m_built);
            m_west = m_east = 0.0f;
            m_agent->setDestination(kFrom);
            next();
        }
    }
};
TB_TEST(NavWalker, "nav.agent", "NavAgent walks round a wall, and the other way once a crate shuts its path");

} // namespace
