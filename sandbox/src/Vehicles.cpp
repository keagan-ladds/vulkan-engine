#include "Vehicles.hpp"

#include "Player.hpp"

#include <ve/gameplay/Interaction.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>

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
    std::stringstream in(script);
    std::string part;
    while (std::getline(in, part, ';')) {
        Segment s;
        if (std::sscanf(part.c_str(), "%f:%f:%f:%f", &s.seconds, &s.throttle, &s.steering, &s.handBrake) >= 3) m_script.push_back(s);
    }
    if (!m_record.empty()) std::filesystem::create_directories(m_record);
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
    if (!now || !v) {
        engine().quit();
        return;
    }
    player->driveOverride = glm::vec3(now->throttle, now->steering, now->handBrake);
    if (!m_record.empty()) {
        char name[32];
        std::snprintf(name, sizeof(name), "frame_%04d.png", m_frame);
        renderer().requestCapture((std::filesystem::path(m_record) / name).string());
    }
    ++m_frame;
    m_driveT += dt;
}

} // namespace savanna
