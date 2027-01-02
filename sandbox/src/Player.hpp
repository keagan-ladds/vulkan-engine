#pragma once

// =============================================================================
// Player - first-person character built on ve::CharacterController.
//
// Demonstrates the update/fixedUpdate split:
//  - update():      mouse look, reading one-shot key presses (jump, fly, use, throw)
//  - fixedUpdate(): walking at a fixed 50 Hz through the CharacterController
//                   (gravity, slopes, steps, collisions, pushing crates)
//  - the controller interpolates the rendered position between physics steps,
//    so motion stays smooth even though physics runs at 50 Hz.
// =============================================================================

#include "Vehicles.hpp"

#include <ve/render/Decals.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/GameObject.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/SaveGame.hpp>

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>

namespace ve {
class Mesh;
class Material;
class WaterDisturber;
} // namespace ve

namespace ve {
class Terrain;
}

namespace savanna {


class Player;

// The local player (the one this machine controls; remote players are
// PlayerAvatars). Remembered by id, so it's O(1) in the usual case; null if
// the scene has none.
Player* localPlayer(const ve::Scene& scene);

class Player : public ve::GameObject, public ve::Saveable {
public:
    Player();
    // Save games: where the player stands and looks.
    void saveState(ve::Json& out) const override;
    void loadState(const ve::Json& in) override;

    void start() override;
    void update(float dt) override;
    void fixedUpdate(float dt) override;

    void teleport(const glm::vec3& feet, float yawRadians);
    /// A fresh start there, on foot and looking level: out of any vehicle, not flying, no speed or fall kept.
    /// @param feet world position of the feet (m)
    /// @param yawRadians rotation about Y
    void startAt(const glm::vec3& feet, float yawRadians);
    // Debug: fly mode at a given position, yaw/pitch in degrees.
    void setPose(const glm::vec3& feet, float yawDegrees, float pitchDegrees);
    // What Q / right mouse throws.
    void setThrowable(std::shared_ptr<ve::Mesh> mesh, std::shared_ptr<ve::Material> material, ve::Collider collider);
    void throwRock();
    static constexpr int kHotbarSlots = 8; ///< the inventory's first row: keys 1-8
    /// Takes what is in a hotbar slot in hand, or puts it away if it is there already. Only some items can be held (ItemType::held).
    void equip(int slot);
    int heldSlot() const { return m_held; } ///< the hotbar slot of what is in hand, -1 = nothing
    /// Throws the grenade in hand. @return false if there is none, or the last throw was a moment ago
    bool throwHeld();
    /// An outside push (m/s, world): an explosion. Flying and driving it does nothing.
    void push(const glm::vec3& velocity);
    // V / gamepad left shoulder: a "shot" along the view: NPCs within kGunshotRange hear
    // it, an NPC it hits takes kShotDamage (and holds a grudge), and it leaves a bullet-hole
    // decal (ve::DecalSystem) on whatever static surface it hits. Returns whether it hit.
    // Test hook: SAVANNA_SHOOT=n fires n shots spread around the view a second in.
    static constexpr float kShotDamage = 25.0f; ///< what the player's shot does to an NPC
    static constexpr float kStepRange = 6.0f;        ///< m: NPCs within it hear a walking footstep
    static constexpr float kSprintStepRange = 15.0f; ///< m: ... and a sprinting one
    bool shoot() { return shoot(lookDirection()); }
    bool shoot(const glm::vec3& direction);

    glm::vec3 eyePosition() const;
    glm::vec3 lookDirection() const;
    bool flying() const { return m_fly; }
    bool grounded() const;

    // Vitals (shown by the HUD). Sprinting and jumping use stamina; fire and
    // long falls hurt; both come back over time. At 0 health: wake up at camp.
    float health = 100.0f, maxHealth = 100.0f;
    float stamina = 100.0f, maxStamina = 100.0f;
    void damage(float amount, const std::string& cause);
    bool exhausted() const { return m_exhausted; }

    float walkSpeed = 4.5f;
    float sprintSpeed = 9.0f;
    float flySpeed = 25.0f;
    float jumpSpeed = 5.5f;
    float throwSpeed = 16.0f;
    float eyeHeight = 1.7f;
    float mouseSensitivity = 0.0022f;
    ve::Camera* camera() const;

    // Vehicles (Vehicles.hpp): a DriveSeat's "Drive" puts the player in the
    // driver's seat: the capsule leaves the world (CharacterController::setCollision),
    // the camera chases the vehicle, W / S drive and brake, A / D steer, Space
    // is the hand brake and E gets out beside it.
    void enterVehicle(DriveSeat& seat);
    void exitVehicle();
    bool driving() const { return m_driving; }
    DriveSeat* vehicleSeat() const; // the seat we're in (null on foot)
    // What the driver asks for: throttle -1..1 (W / S), steering -1..1 (A / D),
    // hand brake 0..1 (Space). When set, used instead of the keys (tests).
    std::optional<glm::vec3> driveOverride;

    /// The torch the player carries (a SpotLight on a child of the head), null if deleted.
    ve::SpotLight* torch() const;
    /// Switches the torch on or off (T / pad d-pad down toggles it).
    void setTorch(bool on);

private:
    ve::ComponentRef<ve::SpotLight> m_torch; // the editor can delete it
    ve::CharacterController* m_controller = nullptr; // on this object, added in code (the editor can't remove it)
    ve::WaterDisturber* m_wade = nullptr;           // at the feet: ripples, foam, and how deep we are wading
    ve::ObjectRef<> m_head; // a child (the camera): the editor can delete it
    glm::vec3 m_walkVelocity{0.0f};
    float m_yaw = 0.0f, m_pitch = 0.0f;
    bool m_jumpRequested = false;
    int m_held = -1;               // equip()
    float m_sinceThrow = 10.0f;    // seconds
    ve::ObjectRef<> m_heldVisual;  // in the hand: a child of the head
    void updateHeld();
    bool m_fly = false;
    bool m_exhausted = false;      // stamina ran out: no sprinting until it recovers a bit
    float m_sinceStamina = 10.0f;  // seconds since stamina was used
    float m_sinceHurt = 10.0f;
    float m_fallSpeed = 0.0f;      // fastest downward speed while airborne
    float m_stride = 0.0f;         // metres walked since the last footstep
    std::string m_stepSound;       // the last footstep's sound ("grass", "wood"...)
    std::string m_stepSurface;     // ... and the physics surface it came from
    void footstep();               // by what we stand on (CharacterController::groundSurface)
    // Driving (enterVehicle): the seat, the smoothed steering, the chase camera's
    // swing (mouse) and heading (follows the vehicle), and time since getting in.
    ve::ComponentRef<DriveSeat> m_seat;
    bool m_driving = false;
    float m_steer = 0.0f, m_lookYaw = 0.0f, m_lookPitch = 0.0f, m_chaseYaw = 0.0f, m_driveTime = 0.0f;
    void drive(float dt);          // update() while driving

public:
    const std::string& lastFootstep() const { return m_stepSound; }
    const std::string& lastFootstepSurface() const { return m_stepSurface; }
private:
    bool m_wasGrounded = true;
    bool m_sprinting = false;

    ve::Decal m_bulletHole; // (textures loaded on the first shot)
    int m_testShots = 0;    // SAVANNA_SHOOT
    bool m_testGrenade = false; // SAVANNA_GRENADE=1: picks the scene's grenades up, holds one and throws it
    std::shared_ptr<ve::Mesh> m_rockMesh;
    std::shared_ptr<ve::Material> m_rockMaterial;
    ve::Collider m_rockCollider;
    std::deque<ve::ObjectRef<>> m_thrown; // the editor (or anything else) may delete a rock first
};

} // namespace savanna
