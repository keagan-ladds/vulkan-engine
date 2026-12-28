#include "ai/Driving.hpp"

#include "Vehicles.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Roads.hpp"
#include "ai/Squad.hpp"

#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/scene/Transform.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/TerrainSpline.hpp>

#include <algorithm>
#include <optional>
#include <cmath>
#include <cstdio>

namespace savanna {

namespace {

glm::vec2 flat(const glm::vec3& v)
{
    return {v.x, v.z};
}

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    return glm::length(flat(a) - flat(b));
}

} // namespace

glm::vec3 doorOf(const ve::GameObject& vehicle, int seat)
{
    const DriveSeat* s = vehicle.getComponent<DriveSeat>();
    glm::vec3 local = s ? s->exitOffset : glm::vec3(1.6f, 0.0f, -0.3f);
    if (s && seat > 0) { // a passenger: out on its own side, level with its seat
        const glm::vec3 p = s->seatPosition(seat);
        local = glm::vec3((p.x < 0.0f ? -1.0f : 1.0f) * std::abs(s->exitOffset.x), 0.0f, p.z);
    }
    glm::vec3 at = glm::vec3(vehicle.transform().worldMatrix() * glm::vec4(local, 1.0f));
    if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(const_cast<ve::GameObject&>(vehicle).scene()))
        if (const auto q = nav->nearestPoint(at, {2.5f, 4.0f, 2.5f})) at = *q;
    return at;
}

// --- DriverMover ----------------------------------------------------------------------------

void DriverMover::setVehicle(ve::GameObject* vehicle)
{
    m_vehicle = vehicle;
    if (!vehicle) m_state = MoveState::Idle;
}

ve::Vehicle* DriverMover::vehicle() const
{
    ve::GameObject* g = m_vehicle.get(const_cast<ve::GameObject&>(gameObject()).scene());
    return g ? g->getComponent<ve::Vehicle>() : nullptr;
}

glm::vec3 DriverMover::velocity() const
{
    const ve::Vehicle* v = vehicle();
    const ve::Rigidbody* rb = v ? v->gameObject().getComponent<ve::Rigidbody>() : nullptr;
    return rb ? rb->linearVelocity() : glm::vec3(0.0f);
}

void DriverMover::release(float brake, float handBrake)
{
    if (ve::Vehicle* v = vehicle()) {
        v->throttle = 0.0f;
        v->steering = 0.0f;
        v->brake = brake;
        v->handBrake = handBrake;
    }
}

void DriverMover::moveTo(const glm::vec3& target, Urgency urgency)
{
    m_urgency = urgency;
    if ((m_state == MoveState::Moving || m_state == MoveState::Arrived) && flatDistance(target, m_target) < 0.5f) return;
    m_target = target;
    m_attempts = 0;
    m_turn = 0;
    m_noTurn = false;
    m_bestRemaining = 1e9f;
    m_noProgress = 0.0f;
    if (!vehicle()) {
        m_state = MoveState::Failed;
        return;
    }
    m_state = MoveState::Moving;
    plan();
}

void DriverMover::stop()
{
    if (m_state == MoveState::Moving) release(1.0f, 0.0f); // brake; the hand brake once it's slow (update)
    m_state = MoveState::Idle;
    m_path.clear();
    m_turn = 0;
}

std::optional<RoadPath> planRoadPath(ve::Scene& scene, const glm::vec3& from, const glm::vec3& to, float roadWidth, float roadReach)
{
    // The shortest way over the road network (Roads.hpp) from the road point nearest
    // the start to the one nearest the end, if both are within roadReach and it covers
    // 20 m or more: the navmesh onto it, merging at an angle, the centre lines (round
    // anything on them), then the navmesh off it to the end. Without a navmesh there:
    // straight on and off.
    const RoadNetwork net = RoadNetwork::gather(scene, roadWidth);
    const auto trip = net.route(from, to, roadReach);
    if (!trip || trip->length < 20.0f) return std::nullopt;
    const auto s = net.nearest(from, roadReach), e = net.nearest(to, roadReach);
    // Join a little way on (merging at an angle) and leave a little early.
    const float joinAfter = std::min(s->off + 4.0f, 0.3f * trip->length), leaveBefore = std::min(e->off, 0.3f * trip->length);
    std::vector<glm::vec3> line;
    {
        float travelled = 0.0f;
        for (size_t i = 0; i < trip->points.size(); ++i) {
            if (i > 0) travelled += flatDistance(trip->points[i - 1], trip->points[i]);
            if (travelled >= joinAfter && travelled <= trip->length - leaveBefore) line.push_back(trip->points[i]);
        }
    }
    if (line.size() < 2) line = {trip->points.front(), trip->points.back()};

    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene, kVehicleClearance);
    const ve::Terrain* terrain = ve::Terrain::find(scene);
    std::vector<glm::vec3> centre;
    for (glm::vec3 q : line) {
        q.y = terrain ? terrain->height(q.x, q.z) : q.y;
        const auto on = nav ? nav->nearestPoint(q, {1.0f, 4.0f, 1.0f}) : std::nullopt;
        if (on) q.y = on->y;
        // Something on the road (a nav raycast stops short): round it on the navmesh.
        if (on && !centre.empty() && nav->raycast(centre.back(), q)) {
            const std::vector<glm::vec3> round = nav->findPath(centre.back(), q).corners;
            if (round.size() > 2) centre.insert(centre.end(), round.begin() + 1, round.end() - 1);
        }
        centre.push_back(q);
    }
    RoadPath r;
    r.road = trip->names;
    std::vector<glm::vec3> onto = nav ? nav->findPath(from, centre.front()).corners : std::vector<glm::vec3>{};
    r.points = onto.empty() ? std::vector<glm::vec3>{from} : std::move(onto);
    r.points.insert(r.points.end(), centre.begin() + 1, centre.end());
    const std::vector<glm::vec3> off = nav ? nav->findPath(centre.back(), to).corners : std::vector<glm::vec3>{};
    if (off.size() > 1) r.points.insert(r.points.end(), off.begin() + 1, off.end());
    else r.points.push_back(to);
    return r;
}

bool DriverMover::roadPath(const glm::vec3& from, const glm::vec3& to)
{
    if (!ve::NavMeshSurface::find(gameObject().scene())) return false;
    auto r = planRoadPath(gameObject().scene(), from, to, roadWidth, roadReach);
    if (!r) return false;
    m_path = std::move(r->points);
    m_road = std::move(r->road);
    return true;
}

void DriverMover::plan()
{
    ve::Vehicle* v = vehicle();
    if (!v) return;
    const glm::vec3 p = v->transform().position();
    m_path.clear();
    m_road.clear();
    if (!roadPath(p, m_target))
        for (ve::NavMeshSurface* nav : {ve::NavMeshSurface::find(gameObject().scene(), kVehicleClearance), ve::NavMeshSurface::find(gameObject().scene())})
            if (nav && m_path.size() < 2) m_path = nav->findPath(p, m_target).corners; // (the walkers' if the vehicles' has nothing near)
    if (m_path.size() < 2) m_path = {p, m_target};
    m_path.front() = p;
    if (const Npc* n = dynamic_cast<const Npc*>(&gameObject())) {
        float length = 0.0f;
        for (size_t i = 1; i < m_path.size(); ++i) length += glm::distance(m_path[i - 1], m_path[i]);
        char b[128];
        std::snprintf(b, sizeof b, "drives to %.0f %.0f %.0f: %zu corners, %.0f m", double(m_target.x), double(m_target.y), double(m_target.z),
                      m_path.size(), double(length));
        n->log(b + (m_road.empty() ? std::string() : ", by " + m_road));
    }
    m_segment = 0;
    m_sinceReplan = 0.0f;
    m_crawl = 0.0f;
}

void DriverMover::update(float dt)
{
    ve::Vehicle* v = vehicle();
    if (!v) {
        if (m_state == MoveState::Moving) m_state = MoveState::Failed;
        return;
    }
    const float speed = v->forwardSpeed();
    if (m_state != MoveState::Moving) {
        if (std::abs(speed) < 0.6f) v->handBrake = 1.0f; // parked
        return;
    }
    if (m_path.size() < 2) plan();
    m_sinceReplan += dt;

    const glm::mat4 m = v->transform().worldMatrix();
    const glm::vec2 p = flat(glm::vec3(m[3]));
    const glm::vec2 right = glm::normalize(flat(glm::vec3(m[0])) + glm::vec2(1e-6f));
    const glm::vec2 forward = -glm::normalize(flat(glm::vec3(m[2])) + glm::vec2(1e-6f));

    // The closest point on the path, from the current segment on.
    const auto segment = [&](size_t i) { return std::pair{flat(m_path[i]), flat(m_path[i + 1])}; };
    float u = 0.0f;
    for (;;) {
        const auto [a, b] = segment(m_segment);
        const glm::vec2 ab = b - a;
        const float len2 = std::max(glm::dot(ab, ab), 1e-6f);
        u = std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f);
        if (u < 1.0f || m_segment + 2 >= m_path.size()) break;
        ++m_segment;
    }
    const auto [a0, b0] = segment(m_segment);
    const glm::vec2 closest = a0 + (b0 - a0) * u;
    float remaining = glm::length(b0 - closest);
    for (size_t i = m_segment + 1; i + 1 < m_path.size(); ++i) remaining += glm::length(flat(m_path[i + 1]) - flat(m_path[i]));

    // Way off the path (pushed, or it cut a corner wide): plan again from here.
    // (Not while turning round: the arc swings it off the path and back.)
    if (glm::length(p - closest) > 6.0f && m_sinceReplan > 2.0f && m_turn == 0 && !m_behind) {
        plan();
        return;
    }

    // There: stop, then the hand brake.
    if (remaining < arriveRadius) {
        release(1.0f, std::abs(speed) < 0.6f ? 1.0f : 0.0f);
        if (std::abs(speed) < 0.6f) m_state = MoveState::Arrived;
        return;
    }
    // Progress overall (a long way round is fine; going nowhere for 25 s is not).
    if (remaining < m_bestRemaining - 1.0f) {
        m_bestRemaining = remaining;
        m_noProgress = 0.0f;
    } else if ((m_noProgress += dt) > 25.0f) {
        release(1.0f, 1.0f);
        m_state = MoveState::Failed;
        return;
    }

    // Backing up out of trouble.
    if (m_reverse > 0.0f) {
        v->throttle = -0.6f;
        v->steering = m_reverseSteer;
        v->brake = 0.0f;
        v->handBrake = 0.0f;
        if ((m_reverse -= dt) <= 0.0f) plan();
        return;
    }

    // Pure pursuit: a point `ahead` metres along the path, and the arc that reaches it.
    const float ahead = lookAhead + 0.5f * std::abs(speed);
    glm::vec2 goal = flat(m_path.back());
    {
        float left = ahead;
        glm::vec2 from = closest;
        for (size_t i = m_segment; i + 1 < m_path.size(); ++i) {
            const glm::vec2 to = flat(m_path[i + 1]);
            const float len = glm::length(to - from);
            if (len >= left) {
                goal = from + (to - from) * (left / std::max(len, 1e-4f));
                break;
            }
            left -= len;
            from = to;
        }
    }
    const glm::vec2 d = goal - p;
    const float lx = glm::dot(d, right), lz = glm::dot(d, forward);
    const float dist2 = std::max(lx * lx + lz * lz, 1e-3f);
    const float curvature = 2.0f * lx / dist2;
    const float wheelBase = std::max(v->rearAxle - v->frontAxle, 1.0f);
    const float maxSteer = glm::radians(std::max(v->maxSteerAngle, 1.0f));
    float steer = std::clamp(std::atan(wheelBase * curvature) / maxSteer, -1.0f, 1.0f);
    if (lz < 0.0f) steer = lx < 0.0f ? -1.0f : 1.0f; // behind: full lock round

    // Turning round where a U-turn won't fit: in three points (checked once a trip).
    const float bearing = std::atan2(lx, lz); // (0 ahead, + right)
    m_behind = std::abs(bearing) > glm::radians(80.0f);
    if (m_turn == 0 && !m_noTurn && std::abs(bearing) > glm::radians(100.0f) && remaining > arriveRadius + 4.0f) {
        m_noTurn = true;
        const int side = lx < 0.0f ? -1 : 1;
        if (!roomToTurn(glm::vec3(m[3]), forward, right, side, wheelBase / std::tan(maxSteer))) {
            m_turn = 2; // (stop first)
            m_turnNext = 1;
            m_turnSide = side;
            m_turnLegs = 0;
            m_turnTime = 0.0f;
            ++threePointTurns;
            if (const Npc* n = dynamic_cast<const Npc*>(&gameObject())) n->log(m_turnRoad >= 0 ? "turns round in three points on the road" : "turns round in three points");
        }
    }
    if (m_turn != 0 && threePointTurn(dt, speed, bearing, glm::vec3(m[3]), forward)) return;

    // How fast: the cruise, slower for this bend, the bends ahead and the end.
    const float cruise = m_urgency == Urgency::Run ? fastSpeed : cruiseSpeed;
    const float decel = 3.0f;
    float target = std::min(cruise, std::sqrt(cornerGrip / std::max(std::abs(curvature), 1e-3f)));
    target = std::min(target, std::sqrt(2.0f * decel * std::max(remaining - 0.5f * arriveRadius, 0.0f)) + 0.5f);
    {
        float distance = glm::length(b0 - closest);
        for (size_t i = m_segment + 1; i + 1 < m_path.size() && distance < 30.0f; ++i) {
            const glm::vec2 in = glm::normalize(flat(m_path[i]) - flat(m_path[i - 1]) + glm::vec2(1e-6f));
            const glm::vec2 out = glm::normalize(flat(m_path[i + 1]) - flat(m_path[i]) + glm::vec2(1e-6f));
            const float turn = std::acos(std::clamp(glm::dot(in, out), -1.0f, 1.0f));
            if (turn > 0.35f) {
                const float atCorner = std::max(3.0f, cruise * std::cos(turn * 0.5f) * std::cos(turn * 0.5f));
                target = std::min(target, std::sqrt(atCorner * atCorner + 2.0f * decel * distance));
            }
            distance += glm::length(flat(m_path[i + 1]) - flat(m_path[i]));
        }
    }

    const float error = target - speed;
    float throttle = 0.0f, brake = 0.0f;
    if (error > -1.0f) throttle = std::clamp(0.15f + 0.25f * error, 0.0f, 1.0f);
    else brake = std::clamp(-0.25f * error, 0.2f, 1.0f);
    v->throttle = throttle;
    v->steering = steer;
    v->brake = brake;
    v->handBrake = 0.0f;

    // Stuck (against a tree, a wall): back up the other way round, then try again.
    if (throttle > 0.3f && std::abs(speed) < 0.5f) m_crawl += dt;
    else m_crawl = 0.0f;
    if (m_crawl > stuckTime) {
        m_crawl = 0.0f;
        if (++m_attempts > 5) {
            release(1.0f, 1.0f);
            m_state = MoveState::Failed;
            return;
        }
        ++reverses;
        m_reverse = 1.6f;
        m_reverseSteer = steer > 0.0f ? -1.0f : 1.0f;
    }
}

bool DriverMover::roomToTurn(const glm::vec3& p, const glm::vec2& forward, const glm::vec2& right, int side, float radius)
{
    // On a road: the room is the road and turnMargin of verge. Off it: the vehicles' navmesh.
    m_turnRoad = -1;
    m_turnLine.clear();
    const RoadNetwork net = RoadNetwork::gather(gameObject().scene(), roadWidth);
    if (const auto at = net.nearest(p, 50.0f)) {
        const RoadNetwork::Road& road = net.roads()[size_t(at->road)];
        if (at->off <= 0.5f * road.width + 0.5f) {
            m_turnRoad = at->road;
            m_turnLine = road.line;
            m_turnHalfWidth = 0.5f * road.width;
        }
    }
    // The U-turn's half circle (the car's middle), on full lock towards `side`.
    const glm::vec2 centre = flat(p) + right * (float(side) * radius);
    for (int i = 1; i <= 8; ++i) {
        const float a = 3.14159265f * float(i) / 8.0f;
        const glm::vec2 q = centre + radius * (-right * (float(side) * std::cos(a)) + forward * std::sin(a));
        if (outOfRoom(glm::vec3(q.x, p.y, q.y))) return false;
    }
    return true;
}

bool DriverMover::outOfRoom(const glm::vec3& q) const
{
    if (m_turnRoad >= 0) {
        float off = 1e9f;
        for (size_t i = 0; i + 1 < m_turnLine.size(); ++i) {
            const glm::vec2 a = flat(m_turnLine[i]), ab = flat(m_turnLine[i + 1]) - a;
            const float t = std::clamp(glm::dot(flat(q) - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
            off = std::min(off, glm::length(flat(q) - (a + ab * t)));
        }
        return off > m_turnHalfWidth + turnMargin;
    }
    const ve::NavMeshSurface* nav = ve::NavMeshSurface::find(const_cast<ve::GameObject&>(gameObject()).scene(), kVehicleClearance);
    return nav && !nav->nearestPoint(q, {0.5f, 4.0f, 0.5f});
}

bool DriverMover::threePointTurn(float dt, float speed, float bearing, const glm::vec3& p, const glm::vec2& forward)
{
    ve::Vehicle* v = vehicle();
    const float side = float(m_turnSide);
    const float reach = 0.5f * std::abs(v->rearAxle - v->frontAxle) + 0.8f; // m from the middle to a bumper
    const glm::vec3 front = p + glm::vec3(forward.x, 0.0f, forward.y) * reach, rear = p - glm::vec3(forward.x, 0.0f, forward.y) * reach;
    const auto stopThen = [&](int leg) {
        m_turn = 2;
        m_turnNext = leg;
        m_turnTime = 0.0f;
        if (++m_turnLegs > 7) m_turnNext = 0; // (give up: one wide arc)
    };
    m_turnTime += dt;
    v->handBrake = 0.0f;
    switch (m_turn) {
    case 1: // forward on full lock, towards where it's going
        v->steering = side;
        v->brake = 0.0f;
        v->throttle = std::abs(speed) < 2.0f ? 0.4f : 0.0f;
        if (std::abs(bearing) < glm::radians(50.0f)) {
            m_turn = 0;
            return false;
        }
        if (outOfRoom(front) || m_turnTime > 5.0f) stopThen(3);
        break;
    case 3: // back on the other lock: the nose keeps swinging round
        v->steering = -side;
        v->brake = 0.0f;
        v->throttle = std::abs(speed) < 2.0f ? -0.45f : 0.0f;
        if (std::abs(bearing) < glm::radians(60.0f)) stopThen(0);
        else if (outOfRoom(rear) || m_turnTime > 5.0f) stopThen(1);
        break;
    default: // stopping; the wheels turn for the next leg meanwhile
        v->throttle = 0.0f;
        v->brake = 1.0f;
        v->steering = m_turnNext == 3 ? -side : m_turnNext == 1 ? side : 0.0f;
        if (std::abs(speed) < 0.3f && m_turnTime > 0.3f) {
            m_turn = m_turnNext;
            m_turnTime = 0.0f;
            if (m_turn == 0) {
                m_sinceReplan = 0.0f;
                return false;
            }
        }
        break;
    }
    return true;
}

// --- Traveller ------------------------------------------------------------------------------

Npc& Traveller::npc() const
{
    return static_cast<Npc&>(const_cast<ve::GameObject&>(gameObject()));
}

ve::GameObject* Traveller::vehicleObject() const
{
    return m_vehicle.get(const_cast<ve::GameObject&>(gameObject()).scene());
}

bool Traveller::inContact() const
{
    const Perception& p = npc().perception();
    const Known* t = p.bestThreat();
    return t && p.clock() - t->lastPerceived < 5.0f;
}

ve::GameObject* Traveller::chooseVehicle() const
{
    Npc& n = npc();
    ve::Scene& s = n.scene();
    const auto free = [&](ve::GameObject* g) {
        const DriveSeat* seat = g ? g->getComponent<DriveSeat>() : nullptr;
        return seat && seat->vehicle() && (!seat->occupied() || seat->driverId() == n.id());
    };
    const Squad* mine = n.squadObject();
    if (mine && !mine->vehicle.empty())
        if (ve::GameObject* g = s.find(mine->vehicle); free(g)) return g;
    // Another squad's vehicle is theirs while any of them lives.
    std::vector<std::string> claimed;
    s.forEachActive<Squad>([&](Squad& other) {
        if (&other != mine && !other.vehicle.empty() && !other.members().empty()) claimed.push_back(other.vehicle);
    });
    ve::GameObject* best = nullptr;
    float bestDistance = vehicleSearch;
    s.forEachWithin<DriveSeat>(n.transform().position(), vehicleSearch, [&](DriveSeat& seat, float d) {
        if (std::find(claimed.begin(), claimed.end(), seat.gameObject().name()) != claimed.end()) return;
        if (d < bestDistance && free(&seat.gameObject())) {
            best = &seat.gameObject();
            bestDistance = d;
        }
    });
    return best;
}

void Traveller::walk(const glm::vec3& to)
{
    npc().feet().moveTo(to, m_urgency);
}

void Traveller::plan()
{
    Npc& n = npc();
    m_wait = 0.0f;
    // At the wheel of a stopped vehicle, a short trip off a vehicle route is walked: get out.
    if (n.mounted() && n.driving() && !preferVehicle && !stayAboard && glm::length(n.vehicleVelocity()) < 1.5f &&
        flatDistance(n.transform().position(), m_target) <= driveDistance)
        n.exitVehicle();
    if (n.mounted()) {
        if (n.driving()) {
            m_leg = Leg::Driving;
            n.driver().moveTo(m_target, m_urgency);
        } else {
            m_leg = Leg::Riding;
        }
        return;
    }
    const float distance = flatDistance(n.transform().position(), m_target);
    if (n.tuning().canDrive && !inContact() && (preferVehicle || distance > driveDistance))
        if (ve::GameObject* v = chooseVehicle()) {
            const float toVehicle = flatDistance(n.transform().position(), v->transform().position());
            if (preferVehicle || toVehicle < 0.5f * distance) { // (not a detour longer than the trip)
                m_vehicle = v;
                m_leg = Leg::ToVehicle;
                walk(doorOf(*v, 0));
                return;
            }
        }
    m_leg = Leg::Foot;
    walk(m_target);
}

void Traveller::moveTo(const glm::vec3& target, Urgency urgency)
{
    m_urgency = urgency;
    if (m_leg != Leg::None && flatDistance(target, m_target) < 0.25f) {
        if (m_leg == Leg::Foot || m_leg == Leg::LastLeg) walk(m_target); // (the same target: FootMover keeps going)
        return;
    }
    m_target = target;
    plan();
}

void Traveller::stop()
{
    Npc& n = npc();
    if (n.mounted() && n.driving()) n.driver().stop();
    n.feet().stop();
    m_leg = Leg::None;
}

MoveState Traveller::state() const
{
    Npc& n = npc();
    switch (m_leg) {
    case Leg::None: return MoveState::Idle;
    case Leg::Foot:
    case Leg::LastLeg: return n.feet().state();
    case Leg::Driving: return n.driver().state() == MoveState::Arrived ? MoveState::Arrived : MoveState::Moving;
    case Leg::ToVehicle:
    case Leg::Boarding:
    case Leg::Riding: return MoveState::Moving;
    }
    return MoveState::Idle;
}

glm::vec3 Traveller::velocity() const
{
    return npc().mounted() ? npc().vehicleVelocity() : npc().feet().velocity();
}

const char* Traveller::kind() const
{
    switch (m_leg) {
    case Leg::None: return "idle";
    case Leg::Foot: return "foot";
    case Leg::ToVehicle: return "to vehicle";
    case Leg::Boarding: return "boarding";
    case Leg::Driving: return "driving";
    case Leg::LastLeg: return "last leg";
    case Leg::Riding: return "riding";
    }
    return "?";
}

void Traveller::update(float dt)
{
    Npc& n = npc();
    if (n.dead()) return;
    // A fight: a driver stops and gets out, whatever the trip (passengers follow: Npc::ride).
    if (n.mounted() && n.driving() && inContact()) {
        n.driver().stop();
        if (glm::length(n.vehicleVelocity()) < 1.5f && n.exitVehicle() && m_leg != Leg::None) {
            m_leg = Leg::Foot;
            walk(m_target);
        }
        return;
    }
    switch (m_leg) {
    case Leg::ToVehicle: {
        ve::GameObject* v = vehicleObject();
        const DriveSeat* seat = v ? v->getComponent<DriveSeat>() : nullptr;
        if (!seat || (seat->occupied() && seat->driverId() != n.id()) || inContact()) { // taken, gone, or a fight
            m_leg = Leg::Foot;
            walk(m_target);
            break;
        }
        const glm::vec3 door = doorOf(*v, 0);
        const float d = flatDistance(n.transform().position(), door);
        const MoveState s = n.feet().state();
        if (d < 1.5f || ((s == MoveState::Arrived || s == MoveState::Failed) && d < 4.0f)) {
            if (n.enterVehicle(*v, true)) {
                m_leg = Leg::Boarding;
                m_wait = 0.0f;
            } else {
                m_leg = Leg::Foot;
                walk(m_target);
            }
        } else if (s == MoveState::Failed) {
            m_leg = Leg::Foot;
            walk(m_target);
        } else {
            walk(door);
        }
        break;
    }
    case Leg::Boarding: {
        // Wait for the squad (those near enough to come) to get in.
        m_wait += dt;
        bool all = true;
        if (Squad* squad = n.squadObject())
            for (Npc* m : squad->members())
                if (m != &n && m->vehicleObject() != n.vehicleObject() && flatDistance(m->transform().position(), n.transform().position()) < 40.0f)
                    all = false;
        if (all || m_wait > boardWait) {
            m_leg = Leg::Driving;
            n.driver().moveTo(m_target, m_urgency);
        }
        break;
    }
    case Leg::Driving: {
        DriverMover& d = n.driver();
        if (!n.mounted()) { // (thrown out some other way)
            m_leg = Leg::Foot;
            walk(m_target);
            break;
        }
        if (d.state() == MoveState::Idle) d.moveTo(m_target, m_urgency);
        if (d.state() == MoveState::Arrived) {
            if (m_wait >= 0.0f) {
                ++drives;
                m_wait = -1.0f; // (counted)
            }
            if (!stayAboard && n.exitVehicle()) {
                m_leg = Leg::LastLeg;
                walk(m_target);
            }
        } else if (d.state() == MoveState::Failed && n.exitVehicle()) {
            m_leg = Leg::Foot;
            walk(m_target);
        }
        break;
    }
    case Leg::Riding:
        if (!n.mounted()) {
            m_leg = Leg::Foot;
            walk(m_target);
        }
        break;
    case Leg::Foot:
        // Walking a trip it would rather drive (planned in a fight, or with no vehicle free):
        // every 2 s, see whether it can take one now.
        if ((m_wait += dt) >= 2.0f) {
            m_wait = 0.0f;
            if (n.tuning().canDrive && !inContact() && (preferVehicle || flatDistance(n.transform().position(), m_target) > driveDistance) &&
                chooseVehicle())
                plan();
        }
        break;
    default: break;
    }
}

} // namespace savanna
