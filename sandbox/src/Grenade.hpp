#pragma once

// =============================================================================
// Grenades: a GrenadePickup in the scene puts some in the inventory; a number key
// takes one in hand (Player::equip), a click throws it. It bounces and rolls until
// its fuse is out, then effects/grenade_explosion.effect plays and everything loose
// around it is thrown outwards.
//
// Like the other pickups they are each machine's own in a multiplayer game.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

namespace savanna {

/// Grenades lying on the ground ("Pick up grenades").
class GrenadePickup : public ve::GameObject {
public:
    GrenadePickup() : GameObject("GrenadePickup") { tag = "pickup"; }
    int count = 3; ///< How many it gives.

    void start() override;
    void pickUp(); ///< Into the inventory; what doesn't fit stays.
};

/// A thrown one.
class Grenade : public ve::GameObject {
public:
    Grenade() : GameObject("Grenade") {}
    float fuse = 2.5f;     ///< Seconds until it goes off.
    float radius = 9.0f;   ///< How far it pushes things (m).
    float impulse = 450.0f; ///< The push right beside it (N s), less further off.
    glm::vec3 velocity{0.0f}; ///< It is thrown with (m/s).

    void start() override;
    void update(float dt) override;
};

/// Pushes loose things and the player away from a point, less the further off they are and hardly through walls.
/// NPCs on foot are thrown down when near and stunned further off; nobody is hurt.
/// @param at where (world)
/// @param radius how far it reaches (m)
/// @param impulse the push in the middle (N s); light things are never thrown faster than about 14 m/s
void blast(ve::Scene& scene, const glm::vec3& at, float radius, float impulse);

/// A grenade's size in the world, times its inventory mesh.
inline constexpr float kGrenadeScale = 0.08f;
/// Gives an object the look of one.
void addGrenadeMesh(ve::GameObject& object);

} // namespace savanna
