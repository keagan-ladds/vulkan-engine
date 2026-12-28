#pragma once

// =============================================================================
// Combat - health, a hitscan rifle and who hurt whom
// (docs/19-npc-architecture.md, step 2).
//
//   if (auto shot = rifle.fire(target, 2.0f, rng)) ...   // a ray, a gunshot NPCs hear
//   applyDamage(*hit, 20.0f, shooter.id(), muzzle);       // NPC Health or the Player
//
// Every hit tells the victim's Perception who did it (a grudge) and makes the
// victim's faction like the attacker's a little less (FactionTable::adjust),
// so shooting at the militia turns them hostile. Every shot is a Stimulus.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <random>

namespace savanna {

/// Reputation lost by the victim's faction towards the attacker's per hit (FactionTable::adjust).
constexpr float kReputationPerHit = -15.0f;
/// How far a gunshot carries (m): what NPCs within it hear (Perception::emitSound).
constexpr float kGunshotRange = 120.0f;

/// An NPC's hit points. At 0 it is dead (Npc lies down and stops thinking).
class Health : public ve::Component {
public:
    float max = 100.0f;     ///< full health
    float current = 100.0f; ///< now (0 = dead)

    /// Whether it is dead.
    bool dead() const { return current <= 0.0f; }
    /// Takes `amount` of damage from `attacker` (an object id, 0 unknown) shooting
    /// from `from`; does nothing once dead. Returns the damage taken.
    float damage(float amount, uint64_t attacker, const glm::vec3& from);
    /// The object that last hurt it (0: nobody yet).
    uint64_t lastAttacker() const { return m_lastAttacker; }
    /// Called once, when it dies: `killer` is the object id of the last attacker.
    std::function<void(uint64_t killer)> onDeath;

private:
    uint64_t m_lastAttacker = 0;
};

/// Damages `target`: the Health on it or a parent, or the Player. Also tells
/// the victim's Perception (a grudge) and lowers its faction's reputation with
/// the attacker's. Returns false if `target` can't be hurt.
bool applyDamage(ve::GameObject& target, float amount, uint64_t attacker, const glm::vec3& from);

/// m: a round passing this close to an NPC (and not hitting it) is a near miss (Npc::nearMiss).
inline constexpr float kNearMiss = 2.5f;

/// A round flew from `from` to `to`, fired by object `shooter`, hitting `hit` (null:
/// nothing): every NPC but the shooter that it hit, or whose body it passed within
/// kNearMiss of, feels it (Npc::nearMiss). Weapon::fire and the player's shots call this.
void suppressAlong(ve::Scene& scene, const glm::vec3& from, const glm::vec3& to, uint64_t shooter, const ve::GameObject* hit);

/// One shot (Weapon::fire).
struct Shot {
    glm::vec3 from{0.0f};          ///< the muzzle
    glm::vec3 to{0.0f};            ///< where the round stopped (a hit, or the end of its range)
    ve::GameObject* hit = nullptr; ///< what it hit (null: nothing, or the ground)
    bool wounded = false;          ///< it hurt something (applyDamage succeeded)
};

/// A hitscan rifle: rounds are rays. Put it on the NPC (or anything with a
/// muzzle); fire() handles the rate, the magazine and reloading.
class Weapon : public ve::Component {
public:
    float damage = 20.0f;        ///< per hit
    float fireRate = 2.0f;       ///< shots per second at most
    float range = 150.0f;        ///< m
    float spread = 1.0f;         ///< the weapon's own inaccuracy (degrees, cone half-angle)
    int magazine = 20;           ///< rounds per magazine
    float reloadTime = 2.5f;     ///< s
    glm::vec3 muzzleOffset{0.2f, 1.45f, -0.6f}; ///< the muzzle in the owner's space (m)

    void start() override;
    void update(float dt) override;

    /// Whether it can fire now: loaded, not reloading, not between shots.
    bool ready() const { return m_ammo > 0 && m_reload <= 0.0f && m_cooldown <= 0.0f; }
    /// Rounds left in the magazine.
    int ammo() const { return m_ammo; }
    /// Whether it is reloading.
    bool reloading() const { return m_reload > 0.0f; }
    /// Starts a reload (no-op while reloading or full).
    void reload();
    /// The muzzle in world space.
    glm::vec3 muzzle() const;

    /// Fires one round at `target` if ready(): the direction is off by up to
    /// `errorDegrees` plus spread (random, from `rng`). Hits damage what they hit
    /// (applyDamage); the shot is heard (kGunshotRange); an empty magazine reloads.
    std::optional<Shot> fire(const glm::vec3& target, float errorDegrees, std::mt19937& rng);
    /// Whether a shot at `target` could hit a friend: something Perceivable that
    /// this weapon's owner is Friendly towards (its own side included) inside the
    /// cone of fire (`errorDegrees` plus spread, plus the friend's radius and
    /// 0.3 m) anywhere from its knees to its head, before or beyond the target (a
    /// miss flies on to `range`). Returns that friend, or nullptr if clear.
    ve::GameObject* friendInLine(const glm::vec3& target, float errorDegrees);

    int shotsFired = 0; ///< rounds fired since it started
    int hits = 0;       ///< of those, rounds that hurt something
    /// The latest round fired (null before the first): what AiTrace records.
    const Shot* lastShot() const { return m_lastShot ? &*m_lastShot : nullptr; }

private:
    int m_ammo = 0;
    std::optional<Shot> m_lastShot;
    float m_cooldown = 0.0f, m_reload = 0.0f, m_flash = 0.0f;
    ve::GameObject* m_flashLight = nullptr;
};

} // namespace savanna
