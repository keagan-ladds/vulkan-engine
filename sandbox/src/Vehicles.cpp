#include "Vehicles.hpp"

#include "Player.hpp"

#include <ve/gameplay/Interaction.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/TerrainSpline.hpp>

#include <cstdio>
#include <filesystem>
#include <limits>
#include <sstream>

namespace savanna {

VE_REGISTER_TYPE(DriveSeat, "DriveSeat")
{
    t.category("Savanna");
    t.field("exitOffset", &DriveSeat::exitOffset).tooltip("where the driver steps out, in the vehicle's space (m; +x right)");
    t.field("cameraTarget", &DriveSeat::cameraTarget).tooltip("what the chase camera looks at, in the vehicle's space (m)");
    t.field("cameraDistance", &DriveSeat::cameraDistance).range(1.0f, 30.0f).tooltip("m behind the target");
    t.field("cameraHeight", &DriveSeat::cameraHeight).range(-2.0f, 15.0f).tooltip("m above the target");
    t.field("reach", &DriveSeat::reach).range(0.5f, 10.0f).tooltip("m from the eye to get in");
    t.field("driverSeat", &DriveSeat::driverSeat).tooltip("where an NPC driver sits, in the vehicle's space (m)");
}

ve::Vehicle* DriveSeat::vehicle() const
{
    return gameObject().getComponent<ve::Vehicle>();
}

void DriveSeat::setOccupied(bool occupied)
{
    m_occupied = occupied;
    if (ve::Vehicle* v = vehicle()) {
        v->throttle = v->steering = v->brake = 0.0f;
        v->handBrake = occupied ? 0.0f : 1.0f;
    }
}

int DriveSeat::board(uint64_t id, bool driver)
{
    if (driver) {
        if (m_occupied) return m_driver == id ? 0 : -1;
        setOccupied(true);
        m_driver = id;
        return 0;
    }
    m_passengers.resize(passengerSeats.size(), 0);
    for (size_t i = 0; i < m_passengers.size(); ++i)
        if (m_passengers[i] == id) return int(i) + 1;
    for (size_t i = 0; i < m_passengers.size(); ++i)
        if (m_passengers[i] == 0) {
            m_passengers[i] = id;
            return int(i) + 1;
        }
    return -1;
}

void DriveSeat::leave(uint64_t id)
{
    if (id != 0 && m_driver == id) {
        m_driver = 0;
        setOccupied(false);
    }
    for (uint64_t& p : m_passengers)
        if (p == id) p = 0;
}

int DriveSeat::freePassengerSeats() const
{
    int used = 0;
    for (const uint64_t p : m_passengers) used += p != 0 ? 1 : 0;
    return int(passengerSeats.size()) - used;
}

glm::vec3 DriveSeat::seatPosition(int seat) const
{
    if (seat <= 0 || size_t(seat) > passengerSeats.size()) return driverSeat;
    return passengerSeats[size_t(seat - 1)];
}

void DriveSeat::start()
{
    setOccupied(false);
    // "Drive" from beside it: the player's Interactor finds it through the chassis' collider.
    auto* use = gameObject().getComponent<ve::Interactable>();
    if (!use) use = &gameObject().addComponent<ve::Interactable>();
    use->reach = reach;
    use->focusOffset = cameraTarget * 0.5f;
    use->promptFn = [this]() -> std::string { return m_occupied ? std::string() : std::string("Drive"); };
    use->onUse = [this](ve::GameObject& user) {
        if (auto* player = dynamic_cast<Player*>(&user); player && !m_occupied) player->enterVehicle(*this);
    };
}

DriveDemo::DriveDemo(const std::string& script, std::string recordFolder) : GameObject("DriveDemo"), m_record(std::move(recordFolder))
{
    if (script.starts_with("road:")) {
        m_road = script.substr(5);
        if (const size_t colon = m_road.rfind(':'); colon != std::string::npos) {
            m_roadSpeed = std::strtof(m_road.c_str() + colon + 1, nullptr);
            m_road.resize(colon);
        }
        if (!m_record.empty()) std::filesystem::create_directories(m_record);
        return;
    }
    std::stringstream in(script);
    std::string part;
    while (std::getline(in, part, ';')) {
        Segment s;
        if (std::sscanf(part.c_str(), "%f:%f:%f:%f", &s.seconds, &s.throttle, &s.steering, &s.handBrake) >= 3) m_script.push_back(s);
    }
    if (!m_record.empty()) std::filesystem::create_directories(m_record);
}

namespace {
/// Says what the vehicle bumps into (not the ground it drives on).
class BumpLog : public ve::Component {
public:
    void onCollisionEnter(const ve::Collision& c) override
    {
        if (c.impactSpeed < 1.0f || c.normal.y > 0.8f) return;
        std::fprintf(stderr, "[drive] bumped into %s (surface '%s') at [%.1f, %.1f, %.1f], %.1f m/s, normal (%.2f, %.2f, %.2f)\n", c.other ? c.other->name().c_str() : "a plant or rock",
                     c.otherSurface.c_str(), c.point.x, c.point.y, c.point.z, c.impactSpeed, c.normal.x, c.normal.y, c.normal.z);
    }
};
} // namespace

bool DriveDemo::followRoad(DriveSeat& seat, float dt, glm::vec3& ask)
{
    std::shared_ptr<const ve::SplinePath> path;
    scene().forEachActive<ve::TerrainSpline>([&](ve::TerrainSpline& road) {
        if (auto* s = road.getComponent<ve::Spline>(); s && road.name() == m_road) path = s->path();
    });
    const ve::Vehicle* v = seat.vehicle();
    if (!path || path->empty() || !v) {
        std::fprintf(stderr, "[drive] no road '%s' in the scene\n", m_road.c_str());
        return false;
    }
    const glm::vec3 p = seat.transform().position();
    if (m_along < 0.0f) {
        m_backwards = glm::distance(p, path->samples().back().position) < glm::distance(p, path->samples().front().position);
        m_along = 0.0f;
        // Onto the road, facing along it (then the first seconds stand still: the ground around may still be loading).
        const glm::vec3 from = m_backwards ? path->samples().back().position : path->samples().front().position;
        const glm::vec3 next = m_backwards ? path->at(path->length() - 8.0f).position : path->at(8.0f).position;
        const ve::Terrain* terrain = ve::Terrain::find(scene());
        const glm::vec3 at(from.x, (terrain ? terrain->height(from.x, from.z) : from.y) + 0.5f, from.z);
        if (auto* body = seat.gameObject().getComponent<ve::Rigidbody>()) body->teleport(at, glm::angleAxis(std::atan2(from.x - next.x, from.z - next.z), glm::vec3(0, 1, 0)));
        seat.gameObject().addComponent<BumpLog>();
        return true;
    }
    if (m_driveT < 3.0f) {
        ask = {0.0f, 0.0f, 1.0f};
        return true;
    }
    const float length = path->length(), speed = v->forwardSpeed();
    const auto place = [&](float d) { return path->at(m_backwards ? length - d : d).position; };
    // How far along: the nearest point of the next few metres.
    float off = std::numeric_limits<float>::max();
    for (float d = m_along, end = std::min(m_along + 15.0f, length); d <= end; d += 0.5f) {
        const glm::vec3 q = place(d) - p;
        if (const float s = std::hypot(q.x, q.z); s < off) off = s, m_along = d;
    }
    // Steer for a point ahead; slow down for the bends within braking distance.
    const glm::vec3 to = place(std::min(m_along + 6.0f + 0.6f * std::abs(speed), length)) - p, ahead = seat.transform().forward();
    const float turn = std::atan2(ahead.x * to.z - ahead.z * to.x, ahead.x * to.x + ahead.z * to.z); // > 0 to the right
    float wanted = m_roadSpeed;
    for (float d = m_along; d < std::min(m_along + 45.0f, length - 12.0f); d += 4.0f) {
        const glm::vec3 a = place(d), b = place(d + 6.0f), c = place(d + 12.0f);
        const float bend = std::abs(std::remainder(std::atan2(c.z - b.z, c.x - b.x) - std::atan2(b.z - a.z, b.x - a.x), 6.2831853f)) / 6.0f;
        wanted = std::min(wanted, std::sqrt(3.0f / std::max(bend, 1e-3f) + 4.0f * (d - m_along)));
    }
    ask = {std::clamp(0.4f * (wanted - speed), -1.0f, 1.0f), std::clamp(2.0f * turn, -1.0f, 1.0f), 0.0f};
    if (off > m_furthestOff) m_furthestOff = off, m_offAt = p;
    if (const float lean = glm::degrees(std::acos(std::clamp(seat.transform().up().y, -1.0f, 1.0f))); lean > m_mostLean) m_mostLean = lean, m_leanAt = p;
    if (const ve::Terrain* terrain = ve::Terrain::find(scene())) m_deepest = std::max(m_deepest, terrain->water(p.x, p.z).depth);
    m_stuck = m_driveT > 6.0f && std::abs(speed) < 0.5f ? m_stuck + dt : 0.0f;
    const bool there = m_along > length - 8.0f;
    if (!there && m_stuck < 5.0f) return true;
    std::fprintf(stderr, "[drive] %s '%s': %.0f of %.0f m in %.1f s (%.1f m/s); at most %.1f m off its middle at [%.0f, %.0f], leaning %.0f degrees at [%.0f, %.0f], in %.2f m of water\n",
                 there ? "drove" : "STUCK on", m_road.c_str(), m_along, length, m_driveT - 3.0f, m_along / std::max(m_driveT - 3.0f, 0.1f), m_furthestOff, m_offAt.x, m_offAt.z, m_mostLean,
                 m_leanAt.x, m_leanAt.z, m_deepest);
    return false;
}

void DriveDemo::update(float dt)
{
    m_t += dt;
    Player* player = localPlayer(scene());
    if (!player || m_t < 0.5f) return;
    if (!m_driving) {
        DriveSeat* best = nullptr;
        float nearest = std::numeric_limits<float>::max();
        scene().forEach<DriveSeat>([&](DriveSeat& seat) {
            const float d = glm::distance(seat.transform().position(), player->transform().position());
            if (d < nearest) nearest = d, best = &seat;
        });
        if (!best) {
            std::fprintf(stderr, "[drive] no DriveSeat in the scene\n");
            engine().quit();
            return;
        }
        player->enterVehicle(*best);
        m_driving = true;
    }
    // Which segment now.
    float start = 0.0f;
    const Segment* now = nullptr;
    for (const Segment& s : m_script) {
        if (m_driveT < start + s.seconds) {
            now = &s;
            break;
        }
        start += s.seconds;
    }
    DriveSeat* seat = player->vehicleSeat();
    const ve::Vehicle* v = seat ? seat->vehicle() : nullptr;
    if (v && m_driveT >= m_logT) {
        const glm::vec3 p = seat->transform().position();
        std::fprintf(stderr, "[drive] t %.2f  at (%.2f, %.2f, %.2f)  heading %.1f deg  %.2f m/s  gear %d  lean %.1f deg\n", m_driveT, p.x, p.y,
                     p.z, glm::degrees(ve::math::yawOf(seat->transform().forward())), v->forwardSpeed(), v->gear(),
                     glm::degrees(std::acos(std::clamp(seat->transform().up().y, -1.0f, 1.0f))));
        m_logT += 0.5f;
    }
    glm::vec3 ask(0.0f);
    if (now) ask = {now->throttle, now->steering, now->handBrake};
    if (!v || !(m_road.empty() ? now != nullptr : followRoad(*seat, dt, ask))) {
        engine().quit();
        return;
    }
    player->driveOverride = ask;
    if (!m_record.empty()) {
        char name[32];
        std::snprintf(name, sizeof(name), "frame_%04d.png", m_frame);
        renderer().requestCapture((std::filesystem::path(m_record) / name).string());
    }
    ++m_frame;
    m_driveT += dt;
}

} // namespace savanna
