#include "ai/Perception.hpp"

#include <ve/debug/Debug.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Transform.hpp>
#include <ve/world/Flock.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace savanna {

VE_REGISTER_TYPE(Perceivable, "Perceivable")
{
    t.category("AI");
    t.field("center", &Perceivable::center).tooltip("the point sight rays aim at, in the object's space (m)");
    t.field("radius", &Perceivable::radius).range(0.0f, 10.0f).tooltip("how big it is (m)");
    t.field("visibility", &Perceivable::visibility).range(0.0f, 4.0f).tooltip("1 in the open; lower crouched, dark, camouflaged; 0 invisible");
}

VE_REGISTER_TYPE(Perception, "Perception")
{
    t.category("AI");
    t.field("eyeOffset", &Perception::eyeOffset).tooltip("the eyes, in the object's space (m)");
    t.field("sightRange", &Perception::sightRange).range(0.0f, 500.0f).tooltip("m");
    t.field("fov", &Perception::fov).range(1.0f, 360.0f).tooltip("the view cone's full angle (degrees)");
    t.field("peripheralFov", &Perception::peripheralFov).range(1.0f, 360.0f).tooltip("the wider cone it notices at a third of the rate (degrees)");
    t.field("detectTime", &Perception::detectTime).range(0.05f, 30.0f).tooltip("seconds to spot a fully visible target close by, dead ahead");
    t.field("memorySeconds", &Perception::memorySeconds).range(0.1f, 600.0f).tooltip("how long it remembers what it no longer perceives (s)");
    t.field("interval", &Perception::interval).range(0.0f, 2.0f).tooltip("seconds between sight checks");
}

namespace {

// Whether `object` is `root` or one of its descendants.
bool within(const ve::GameObject* object, const ve::GameObject& root)
{
    for (const ve::Transform* t = object ? &object->transform() : nullptr; t; t = t->parent())
        if (&t->gameObject() == &root) return true;
    return false;
}

} // namespace

const ve::Rigidbody* carrierBody(const ve::GameObject& object)
{
    for (const ve::Transform* t = &object.transform(); t; t = t->parent())
        if (const auto* body = t->gameObject().getComponent<ve::Rigidbody>()) return body;
    return nullptr;
}

namespace {

// A stance's colour on the overlay.
glm::vec3 stanceColor(Stance s)
{
    switch (s) {
    case Stance::Hostile: return {1.0f, 0.15f, 0.1f};
    case Stance::Wary: return {1.0f, 0.8f, 0.1f};
    case Stance::Neutral: return {0.7f, 0.7f, 0.7f};
    case Stance::Friendly: return {0.2f, 1.0f, 0.3f};
    }
    return glm::vec3(1.0f);
}

} // namespace

const char* senseName(Sense s)
{
    switch (s) {
    case Sense::Sight: return "sight";
    case Sense::Hearing: return "hearing";
    case Sense::Attack: return "attack";
    case Sense::Radio: return "radio";
    }
    return "?";
}

glm::vec3 Perceivable::worldCenter() const
{
    return transform().transformPoint(center);
}

void Perception::start()
{
    // Spread the sight checks over the interval: each NPC at its own phase (from its id).
    const uint64_t h = gameObject().id() * 0x9E3779B97F4A7C15ull;
    m_untilSight = interval * float(h >> 40) / float(1ull << 24);
}

void Perception::update(float dt)
{
    m_clock += dt;
    m_sinceSight += dt;
    m_untilSight -= dt;
    if (m_untilSight <= 0.0f) senseNow();
    if (ve::debug::enabled(kDebugChannel)) drawDebug();
}

void Perception::senseNow()
{
    const float elapsed = m_sinceSight;
    m_sinceSight = 0.0f;
    m_untilSight = interval;
    sight(elapsed);
    fade(elapsed);
}

glm::vec3 Perception::eye() const
{
    return transform().transformPoint(eyeOffset);
}

int Perception::faction() const
{
    return Faction::indexOf(gameObject());
}

const Known* Perception::find(uint64_t id) const
{
    for (const Known& k : m_known)
        if (k.id == id) return &k;
    return nullptr;
}

const Known* Perception::bestThreat() const
{
    const glm::vec3 me = eye();
    const Known* best = nullptr;
    for (const Known& k : m_known) {
        if (!k.threat()) continue;
        if (!best || k.lastPerceived > best->lastPerceived + 0.5f ||
            (std::abs(k.lastPerceived - best->lastPerceived) <= 0.5f && glm::distance(k.position, me) < glm::distance(best->position, me)))
            best = &k;
    }
    return best;
}

Known& Perception::entry(uint64_t id, const ve::GameObject* object)
{
    for (Known& k : m_known)
        if (k.id == id) {
            classify(k, object);
            return k;
        }
    Known k;
    k.id = id;
    k.lastPerceived = m_clock;
    classify(k, object);
    m_known.push_back(k);
    return m_known.back();
}

void Perception::classify(Known& k, const ve::GameObject* object) const
{
    if (!object) return; // gone: keep what was known
    const FactionTable& table = FactionTable::get();
    k.faction = Faction::indexOf(*object);
    k.combatant = table.combatant(k.faction);
    k.stance = table.stance(faction(), k.faction);
}

void Perception::sight(float elapsed)
{
    for (Known& k : m_known) k.visible = false;
    if (sightRange <= 0.0f) return;
    const ve::GameObject& self = gameObject();
    const glm::vec3 from = eye();
    const glm::vec3 forward = transform().forward();
    const float cosFov = std::cos(glm::radians(std::min(fov, 360.0f) * 0.5f));
    const float cosPeripheral = std::cos(glm::radians(std::min(peripheralFov, 360.0f) * 0.5f));

    ve::QueryFilter filter;
    filter.characters = true;
    filter.ignore = carrierBody(self); // (its own capsule, or the vehicle it sits in)
    filter.ignoreCharacter = self.getComponent<ve::CharacterController>();

    self.scene().forEachWithin<Perceivable>(from, sightRange + 2.0f, [&](Perceivable& p, float) {
        const ve::GameObject& target = p.gameObject();
        if (within(&target, self) || within(&self, target) || p.visibility <= 0.0f) return;
        const glm::vec3 c = p.worldCenter();
        const glm::vec3 to = c - from;
        const float d = glm::length(to);
        if (d > sightRange || d < 1e-3f) return;
        const glm::vec3 dir = to / d;
        const float cosAngle = glm::dot(dir, forward);
        if (cosAngle < cosPeripheral) return;
        // Line of sight: the first thing the ray hits must be the target itself (or the
        // vehicle it sits in: you see who's in a jeep), or nothing before it.
        if (const auto hit = physics().raycast(from, dir, d, filter);
            hit && !within(hit->gameObject, target) && !within(&target, *hit->gameObject) && hit->distance < d - p.radius)
            return;

        const float angleRate = cosAngle >= cosFov ? 1.0f : 1.0f / 3.0f;
        const float near = d / sightRange;
        const float distanceRate = 1.0f - 0.75f * near * near; // a quarter of the rate at the edge of its range
        Known& k = entry(target.id(), &target);
        if (k.lastPerceived < m_clock) k.velocity = (c - k.position) / (m_clock - k.lastPerceived); // (a new entry: 0)
        k.awareness = std::min(1.0f, k.awareness + elapsed * p.visibility * angleRate * distanceRate / std::max(detectTime, 1e-3f));
        k.position = c;
        k.lastPerceived = m_clock;
        k.confidence = 1.0f;
        k.visible = true;
        k.how = Sense::Sight;
    });
}

void Perception::fade(float elapsed)
{
    const float decay = elapsed / std::max(2.0f * detectTime, 1e-3f);
    for (Known& k : m_known) {
        if (k.visible) continue;
        k.confidence = std::max(0.0f, 1.0f - (m_clock - k.lastPerceived) / std::max(memorySeconds, 1e-3f));
        if (!k.spotted()) k.awareness = std::max(0.0f, k.awareness - decay); // half-noticed and gone: doubt
    }
    // Gone (removed from the world) or dead (its Perceivable switched off): nothing to fear or look for.
    const ve::Scene& scene = gameObject().scene();
    const auto gone = [&](const Known& k) {
        const ve::GameObject* g = scene.findById(k.id);
        const Perceivable* p = g ? g->getComponent<Perceivable>() : nullptr;
        return !g || g->isDestroyed() || (p && !p->enabled);
    };
    std::erase_if(m_known, [&](const Known& k) { return !k.visible && (k.confidence <= 0.0f || k.awareness <= 0.0f || gone(k)); });
    if (m_disturbance && m_clock - m_disturbance->time > memorySeconds) m_disturbance.reset();
}

void Perception::hear(const Stimulus& s)
{
    const float d = glm::distance(s.position, eye());
    if (d > s.range || s.range <= 0.0f) return;
    const float strength = 1.0f - d / s.range;
    const ve::GameObject* source = s.source ? gameObject().scene().findById(s.source) : nullptr;
    if (s.gunshot && source != &gameObject()) m_gunshot = Disturbance{s.position, m_clock, strength};
    if (!source || source == &gameObject()) {
        if (source) return; // its own noise
        m_disturbance = Disturbance{s.position, m_clock, strength};
        return;
    }
    Known& k = entry(s.source, source);
    k.awareness = std::min(1.0f, k.awareness + 0.3f + 0.7f * strength);
    k.lastPerceived = m_clock;
    k.confidence = 1.0f;
    if (k.visible) return; // seen as well: sight keeps its position
    k.position = s.position;
    k.how = Sense::Hearing;
}

void Perception::onAttacked(uint64_t attacker, const glm::vec3& from)
{
    const ve::GameObject* source = attacker ? gameObject().scene().findById(attacker) : nullptr;
    if (!source) {
        m_disturbance = Disturbance{from, m_clock, 1.0f};
        return;
    }
    Known& k = entry(attacker, source);
    // Its own side's stray round is an accident, not a grudge (else squad mates would fight it out).
    if (k.faction < 0 || k.faction != faction()) k.grudge = true;
    k.awareness = 1.0f;
    if (!k.visible) k.position = from;
    k.lastPerceived = m_clock;
    k.confidence = 1.0f;
    k.how = Sense::Attack;
}

void Perception::share(const Known& k)
{
    const ve::GameObject* object = gameObject().scene().findById(k.id);
    if (!object || object == &gameObject()) return;
    if (const Known* had = find(k.id); had && (had->visible || (had->how != Sense::Radio && m_clock - had->lastPerceived < 0.5f)))
        return; // fresher news of its own
    Known& mine = entry(k.id, object);
    mine.position = k.position;
    mine.velocity = k.velocity;
    mine.awareness = std::max(mine.awareness, k.awareness);
    mine.grudge = mine.grudge || k.grudge; // a mate's attacker is everyone's
    mine.lastPerceived = m_clock;
    mine.confidence = 1.0f;
    mine.how = Sense::Radio;
}

void Perception::clear()
{
    m_known.clear();
    m_disturbance.reset();
    m_gunshot.reset();
}

void Perception::emitSound(const ve::Scene& scene, const Stimulus& s)
{
    scene.forEachWithin<Perception>(s.position, s.range + 2.0f, [&](Perception& p, float) { p.hear(s); });
    if (s.gunshot) ve::Flock::startleAll(scene, s.position, s.range); // (birds up, shoals scatter)
}

void Perception::drawDebug() const
{
    const glm::vec3 from = eye();
    const FactionInfo* own = FactionTable::get().info(faction());
    const glm::vec4 coneColor(own ? own->color : glm::vec3(1.0f), 0.8f);
    // The view cone (full rate) on the horizontal plane, a sightRange / 4 long sketch.
    const glm::vec3 f = transform().forward();
    const float yaw = std::atan2(-f.x, -f.z), half = glm::radians(std::min(fov, 360.0f) * 0.5f), len = sightRange * 0.25f;
    const auto dirAt = [](float a) { return glm::vec3(-std::sin(a), 0.0f, -std::cos(a)); };
    ve::debug::line(from, from + dirAt(yaw - half) * len, coneColor);
    ve::debug::line(from, from + dirAt(yaw + half) * len, coneColor);
    const int arc = 12;
    for (int i = 0; i < arc; ++i)
        ve::debug::line(from + dirAt(yaw - half + 2.0f * half * float(i) / arc) * len,
                        from + dirAt(yaw - half + 2.0f * half * float(i + 1) / arc) * len, coneColor);
    for (const Known& k : m_known) {
        const glm::vec3 c = k.grudge ? stanceColor(Stance::Hostile) : stanceColor(k.stance);
        const glm::vec4 color(c, 0.25f + 0.75f * k.confidence);
        ve::debug::line(from, k.position, color, {.thickness = k.spotted() ? 2.5f : 1.0f});
        char label[64];
        std::snprintf(label, sizeof label, "%s %.0f%%%s", senseName(k.how), double(k.awareness * 100.0f), k.threat() ? " THREAT" : "");
        ve::debug::text(k.position + glm::vec3(0.0f, 0.5f, 0.0f), label, color);
    }
    if (m_disturbance) ve::debug::cross(m_disturbance->position, 0.6f, {1.0f, 0.6f, 0.1f, 1.0f});
}

} // namespace savanna
