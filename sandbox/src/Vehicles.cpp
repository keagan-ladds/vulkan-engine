#include "Vehicles.hpp"

#include "Player.hpp"

#include <ve/gameplay/Interaction.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Reflection.hpp>

namespace savanna {

VE_REGISTER_TYPE(DriveSeat, "DriveSeat")
{
    t.category("Savanna");
    t.field("exitOffset", &DriveSeat::exitOffset).tooltip("where the driver steps out, in the vehicle's space (m; +x right)");
    t.field("cameraTarget", &DriveSeat::cameraTarget).tooltip("what the chase camera looks at, in the vehicle's space (m)");
    t.field("cameraDistance", &DriveSeat::cameraDistance).range(1.0f, 30.0f).tooltip("m behind the target");
    t.field("cameraHeight", &DriveSeat::cameraHeight).range(-2.0f, 15.0f).tooltip("m above the target");
    t.field("reach", &DriveSeat::reach).range(0.5f, 10.0f).tooltip("m from the eye to get in");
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

} // namespace savanna
