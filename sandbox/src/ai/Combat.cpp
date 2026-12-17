#include "ai/Combat.hpp"

#include "Player.hpp"
#include "ai/Faction.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"

#include <ve/debug/Debug.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Transform.hpp>

#include <algorithm>
#include <cmath>

namespace savanna {

VE_REGISTER_TYPE(Health, "Health")
{
    t.category("AI");
    t.field("max", &Health::max).range(1.0f, 10000.0f);
    t.field("current", &Health::current).range(0.0f, 10000.0f);
}

VE_REGISTER_TYPE(Weapon, "Weapon")
{
    t.category("AI");
    t.field("damage", &Weapon::damage).range(0.0f, 1000.0f).tooltip("per hit");
    t.field("fireRate", &Weapon::fireRate).range(0.1f, 30.0f).tooltip("shots per second");
    t.field("range", &Weapon::range).range(1.0f, 2000.0f).tooltip("m");
    t.field("spread", &Weapon::spread).range(0.0f, 30.0f).tooltip("degrees");
    t.field("magazine", &Weapon::magazine);
    t.field("reloadTime", &Weapon::reloadTime).range(0.0f, 20.0f).tooltip("s");
    t.field("muzzleOffset", &Weapon::muzzleOffset).tooltip("the muzzle in the owner's space (m)");
}

float Health::damage(float amount, uint64_t attacker, const glm::vec3& from)
{
    if (dead() || amount <= 0.0f) return 0.0f;
    const float taken = std::min(amount, current);
    current -= taken;
    if (attacker) m_lastAttacker = attacker;
    if (Perception* p = gameObject().getComponent<Perception>()) p->onAttacked(attacker, from);
    if (dead() && onDeath) onDeath(m_lastAttacker);
    return taken;
}

bool applyDamage(ve::GameObject& target, float amount, uint64_t attacker, const glm::vec3& from)
{
    ve::GameObject* victim = nullptr;
    Health* health = nullptr;
    Player* player = nullptr;
    for (ve::Transform* t = &target.transform(); t && !victim; t = t->parent()) {
        ve::GameObject& g = t->gameObject();
        if ((health = g.getComponent<Health>())) victim = &g;
        else if ((player = dynamic_cast<Player*>(&g))) victim = &g;
    }
    if (!victim) return false;
    if (health) {
        if (health->dead()) return false;
        health->damage(amount, attacker, from);
    } else {
        player->damage(amount, "shot");
    }
    // The victim's side takes it badly.
    if (const ve::GameObject* by = attacker ? victim->scene().findById(attacker) : nullptr)
        FactionTable::get().adjust(Faction::indexOf(*victim), Faction::indexOf(*by), kReputationPerHit);
    return true;
}

void Weapon::start()
{
    m_ammo = magazine;
    // A muzzle flash: a short point light at the muzzle.
    ve::GameObject& flash = gameObject().scene().spawn("Muzzle flash");
    flash.setParent(&gameObject(), false);
    flash.transform().setLocalPosition(muzzleOffset);
    auto& light = flash.addComponent<ve::PointLight>();
    light.color = {1.0f, 0.75f, 0.4f};
    light.intensity = 40.0f;
    light.range = 6.0f;
    light.enabled = false;
    m_flashLight = &flash;
}

void Weapon::update(float dt)
{
    m_cooldown = std::max(0.0f, m_cooldown - dt);
    if (m_reload > 0.0f) {
        m_reload -= dt;
        if (m_reload <= 0.0f) m_ammo = magazine;
    }
    if (m_flash > 0.0f) {
        m_flash -= dt;
        if (m_flash <= 0.0f && m_flashLight)
            if (auto* l = m_flashLight->getComponent<ve::PointLight>()) l->enabled = false;
    }
}

void Weapon::reload()
{
    if (m_reload > 0.0f || m_ammo >= magazine) return;
    m_reload = std::max(reloadTime, 1e-3f);
}

glm::vec3 Weapon::muzzle() const
{
    return transform().transformPoint(muzzleOffset);
}

ve::GameObject* Weapon::friendInLine(const glm::vec3& target, float errorDegrees)
{
    const int me = Faction::indexOf(gameObject());
    if (me < 0) return nullptr;
    const glm::vec3 from = muzzle();
    const glm::vec3 line = target - from;
    const float len = glm::length(line);
    if (len < 1e-3f) return nullptr;
    const glm::vec3 dir = line / len;
    const float reach = std::max(range, len); // a miss flies on past the target
    const float cone = std::tan(glm::radians(std::min(errorDegrees + spread, 60.0f)));
    const FactionTable& table = FactionTable::get();
    ve::GameObject* found = nullptr;
    gameObject().scene().forEachWithin<Perceivable>(from + dir * (reach * 0.5f), reach * 0.5f + 2.0f, [&](Perceivable& p, float) {
        if (found || !p.enabled || &p.gameObject() == &gameObject()) return;
        const int them = Faction::indexOf(p.gameObject());
        if (them < 0 || table.stance(me, them) != Stance::Friendly) return;
        // The body as points from the knees to the head: a shot can clip any of them.
        const glm::vec3 base = p.transform().position();
        const glm::vec3 centre = p.worldCenter();
        for (const float y : {0.5f, centre.y - base.y, 1.75f}) {
            const glm::vec3 c = glm::vec3(centre.x, base.y + y, centre.z) - from;
            const float along = glm::dot(c, dir);
            if (along <= -0.5f || along >= reach) continue; // behind the muzzle, or out of range
            if (std::abs(along - len) < 0.5f && glm::distance(glm::vec3(centre.x, 0.0f, centre.z), glm::vec3(target.x, 0.0f, target.z)) < 0.3f) continue; // the target itself
            if (glm::length(c - dir * std::max(along, 0.0f)) < p.radius + 0.3f + std::max(along, 0.0f) * cone) {
                found = &p.gameObject();
                return;
            }
        }
    });
    return found;
}

void suppressAlong(ve::Scene& scene, const glm::vec3& from, const glm::vec3& to, uint64_t shooter, const ve::GameObject* hit)
{
    const glm::vec3 mid = 0.5f * (from + to);
    const glm::vec3 seg = to - from;
    const float len2 = std::max(glm::dot(seg, seg), 1e-6f);
    scene.forEachWithin<Npc>(mid, 0.5f * std::sqrt(len2) + kNearMiss + 1.0f, [&](Npc& n, float) {
        if (n.id() == shooter || n.dead() || !n.activeSelf()) return;
        for (const ve::Transform* t = hit ? &hit->transform() : nullptr; t; t = t->parent())
            if (&t->gameObject() == &n) {
                n.nearMiss(shooter, from); // (hit: that keeps its head down too)
                return;
            }
        const glm::vec3 body = n.transform().position() + glm::vec3(0.0f, 1.0f, 0.0f);
        const float k = std::clamp(glm::dot(body - from, seg) / len2, 0.0f, 1.0f);
        if (glm::distance(from + seg * k, body) < kNearMiss) n.nearMiss(shooter, from);
    });
}

std::optional<Shot> Weapon::fire(const glm::vec3& target, float errorDegrees, std::mt19937& rng)
{
    if (!ready()) return std::nullopt;
    Shot shot;
    shot.from = muzzle();
    glm::vec3 dir = target - shot.from;
    const float len = glm::length(dir);
    dir = len > 1e-4f ? dir / len : transform().forward();
    // Off by a random angle within the cone (uniform over the disc of directions).
    const float cone = glm::radians(std::max(0.0f, errorDegrees + spread));
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float r = cone * std::sqrt(u(rng)), a = 6.2831853f * u(rng);
    const glm::vec3 side = glm::normalize(std::abs(dir.y) < 0.95f ? glm::cross(dir, glm::vec3(0, 1, 0)) : glm::cross(dir, glm::vec3(1, 0, 0)));
    const glm::vec3 up = glm::cross(side, dir);
    dir = glm::normalize(dir * std::cos(r) + (side * std::cos(a) + up * std::sin(a)) * std::sin(r));

    ve::QueryFilter filter;
    filter.characters = true;
    filter.ignore = carrierBody(gameObject());
    filter.ignoreCharacter = gameObject().getComponent<ve::CharacterController>();
    const auto hit = physics().raycast(shot.from, dir, range, filter);
    shot.to = hit ? hit->point : shot.from + dir * range;
    shot.hit = hit ? hit->gameObject : nullptr;
    if (shot.hit) shot.wounded = applyDamage(*shot.hit, damage, gameObject().id(), shot.from);

    --m_ammo;
    ++shotsFired;
    hits += shot.wounded ? 1 : 0;
    m_lastShot = shot;
    m_cooldown = 1.0f / std::max(fireRate, 0.01f);
    if (m_ammo <= 0) reload();
    if (m_flashLight)
        if (auto* l = m_flashLight->getComponent<ve::PointLight>()) l->enabled = true, m_flash = 0.05f;
    Perception::emitSound(gameObject().scene(), {shot.from, kGunshotRange, gameObject().id(), true});
    suppressAlong(gameObject().scene(), shot.from, shot.to, gameObject().id(), shot.hit);
    if (ve::debug::enabled("AI brains")) ve::debug::line(shot.from, shot.to, {1.0f, 0.9f, 0.4f, 1.0f}, {.duration = 0.15f});
    return shot;
}

} // namespace savanna
