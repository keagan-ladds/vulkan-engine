// AutoTest step 92 (SAVANNA_AUTOTEST=ai): factions, NPC perception and memory
// (docs/19-npc-architecture.md). A militia observer 300 m above the camp
// (nothing of the world in the way) with a raider, a militiaman and a
// villager in front, a raider behind it and a raider behind a wall.

#include "AutoTest.hpp"

#include "Player.hpp"
#include "SavannaLayout.hpp"
#include "Villager.hpp"
#include "ai/Faction.hpp"
#include "ai/Perception.hpp"

#include <ve/debug/Debug.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>

#include <cstdio>
#include <string>

namespace savanna {

namespace {
// Offsets from the observer's feet (it looks down -Z).
constexpr glm::vec3 kRaiderFront{3.0f, 0.0f, -20.0f};
constexpr glm::vec3 kMilitiaFront{-4.0f, 0.0f, -15.0f};
constexpr glm::vec3 kVillagerFront{6.0f, 0.0f, -12.0f};
constexpr glm::vec3 kRaiderBehind{0.0f, 0.0f, 20.0f};
constexpr glm::vec3 kRaiderWalled{-12.0f, 0.0f, -25.0f};
constexpr glm::vec3 kWall{-6.0f, 1.3f, -12.5f}; // halfway along the eye's line to the walled raider
constexpr float kMemory = 4.0f;                 // the observer's memorySeconds (short, for the test)

std::string fmt(const char* f, double a, double b = 0.0)
{
    char s[128];
    std::snprintf(s, sizeof s, f, a, b);
    return s;
}
} // namespace

void AutoTest::aiStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("ai: " + name, ok, detail); };
    const glm::vec3 base = groundAt(layout::kCamp) + glm::vec3(0.0f, 300.0f, 0.0f);
    // m_aiObjects: 0 the wall, 1 the observer, 2 raider front, 3 militia, 4 villager, 5 raider behind, 6 raider walled
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    ve::GameObject* observer = object(1);
    Perception* senses = observer ? observer->getComponent<Perception>() : nullptr;

    if (m_aiPhase == 0) { // the faction table, the player's and villagers' sides; then a wall
        FactionTable& t = FactionTable::get();
        t.resetAdjustments();
        const int player = t.index("player"), militia = t.index("ridge_volunteers"), gang = t.index("salt_road_gang"),
                  villagers = t.index("villagers");
        check("factions loaded", t.count() >= 4 && player >= 0 && militia >= 0 && gang >= 0 && villagers >= 0,
              std::to_string(t.count()) + " factions from " + FactionTable::kPath);
        check("stances: militia towards the gang hostile, the player wary, villagers neutral, itself friendly",
              t.stance(militia, gang) == Stance::Hostile && t.stance(militia, player) == Stance::Wary &&
                  t.stance(militia, villagers) == Stance::Neutral && t.stance(militia, militia) == Stance::Friendly);
        check("villagers are no target, even for a gang that hates them",
              t.stance(gang, villagers) == Stance::Hostile && !t.hostile(gang, villagers) && !t.combatant(villagers));
        t.adjust(villagers, player, -500.0f);
        const float clamped = t.reputation(villagers, player);
        const bool turned = t.hostile(villagers, player) && t.stance(villagers, player) == Stance::Hostile;
        t.resetAdjustments();
        check("adjust: villagers turn on the player (kept within -100), then back", clamped == -100.0f && turned &&
              t.stance(villagers, player) == Stance::Neutral, fmt("reputation %.0f", double(clamped)));
        const Player* p = localPlayer(scene());
        const Villager* v = nullptr;
        scene().forEachActive<Villager>([&](Villager& each) { if (!v) v = &each; });
        check("the player is on the player's side and can be seen",
              p && Faction::indexOf(*p) == player && p->getComponent<Perceivable>() != nullptr);
        check("a villager is a villager and can be seen",
              v && Faction::indexOf(*v) == villagers && v->getComponent<Perceivable>() != nullptr);

        ve::GameObject& wall = scene().spawn("AI test wall");
        wall.transform().setPosition(base + kWall);
        wall.addComponent<ve::Rigidbody>(ve::Collider::box({1.5f, 1.5f, 1.5f}), ve::BodyType::Static);
        m_aiObjects = {wall.id()};
        m_aiPhase = 1;
        m_t = 0.0f;
        return;
    }
    if (m_aiPhase == 1) { // the wall's body exists: the observer and its targets
        const glm::vec3 eye = base + glm::vec3(0.0f, 1.6f, 0.0f), walled = base + kRaiderWalled + glm::vec3(0.0f, 1.0f, 0.0f);
        const auto hit = physics().raycast(eye, glm::normalize(walled - eye), glm::distance(eye, walled));
        if (!hit) {
            if (m_t > 5.0f) {
                check("the wall stands between the observer and a raider", false, "no hit after 5 s");
                m_aiPhase = 5;
            }
            return;
        }
        ve::GameObject& o = scene().spawn("AI observer");
        o.transform().setPosition(base);
        o.addComponent<Faction>("ridge_volunteers");
        auto& p = o.addComponent<Perception>();
        p.memorySeconds = kMemory;
        m_aiObjects.push_back(o.id());
        const auto target = [&](const char* name, const char* faction, const glm::vec3& at) {
            ve::GameObject& g = scene().spawn(name);
            g.transform().setPosition(base + at);
            g.addComponent<Faction>(faction);
            g.addComponent<Perceivable>();
            m_aiObjects.push_back(g.id());
        };
        target("AI raider in front", "salt_road_gang", kRaiderFront);
        target("AI militiaman", "ridge_volunteers", kMilitiaFront);
        target("AI villager", "villagers", kVillagerFront);
        target("AI raider behind", "salt_road_gang", kRaiderBehind);
        target("AI raider behind the wall", "salt_road_gang", kRaiderWalled);
        ve::debug::setChannel(Perception::kDebugChannel, true); // (draws every frame: its code runs too)
        m_aiPhase = 2;
        return;
    }
    if (!senses) {
        if (m_aiPhase < 5) {
            check("the observer exists", false);
            m_aiPhase = 5;
        }
    }
    const auto known = [&](size_t i) { return senses && object(i) ? senses->find(object(i)->id()) : nullptr; };

    if (m_aiPhase == 2 && senses->clock() >= 0.5f) { // seeing takes time
        const Known* k = known(2);
        check("sight is gradual: the raider in front is half-noticed after 0.5 s", k && k->awareness > 0.0f && !k->spotted(),
              k ? fmt("awareness %.2f", double(k->awareness)) : "not known");
        m_aiPhase = 3;
    } else if (m_aiPhase == 3 && senses->clock() >= 2.5f) {
        const Known* raider = known(2);
        const Known* militia = known(3);
        const Known* villager = known(4);
        check("spots the raider in front within 2.5 s: hostile, a threat, the best one",
              raider && raider->spotted() && raider->stance == Stance::Hostile && raider->threat() && senses->bestThreat() == raider,
              raider ? fmt("awareness %.2f, ", double(raider->awareness)) + stanceName(raider->stance) : "not known");
        check("sees the militiaman as a friend, not a threat", militia && militia->spotted() && militia->stance == Stance::Friendly && !militia->threat());
        check("sees the villager as neutral, not a threat", villager && villager->spotted() && villager->stance == Stance::Neutral && !villager->threat());
        check("nothing behind it", !known(5));
        check("nothing through the wall", !known(6));
        // Hearing: a shot from the raider behind; a noise with no source.
        Perception::emitSound(scene(), {.position = object(5)->transform().position(), .range = 120.0f, .source = m_aiObjects[5]});
        Perception::emitSound(scene(), {.position = base + glm::vec3(10.0f, 0.0f, 10.0f), .range = 40.0f, .source = 0});
        const Known* heard = known(5);
        check("hears a shot from the raider behind: known by hearing, where it fired",
              heard && heard->how == Sense::Hearing && heard->awareness > 0.5f && !heard->visible &&
                  glm::distance(heard->position, object(5)->transform().position()) < 0.01f,
              heard ? fmt("awareness %.2f", double(heard->awareness)) : "not known");
        const auto noise = senses->disturbance();
        check("a noise with no source is a disturbance to investigate", noise && glm::distance(noise->position, base + glm::vec3(10.0f, 0.0f, 10.0f)) < 0.01f);
        // A grudge: the (non-combatant) villager attacks it.
        senses->onAttacked(m_aiObjects[4], object(4)->transform().position());
        check("attacked by the villager: a grudge makes it a threat", villager && known(4)->grudge && known(4)->threat());
        // The raider in front steps out of view (behind the observer).
        m_aiLastSeen = known(2)->position;
        object(2)->transform().setPosition(base + glm::vec3(0.0f, 0.0f, 45.0f));
        m_aiMark = senses->clock();
        m_aiPhase = 4;
    } else if (m_aiPhase == 4 && senses->clock() >= m_aiMark + 1.0f) {
        const Known* k = known(2);
        check("remembers the raider out of view: where it was last seen, fading",
              k && !k->visible && glm::distance(k->position, m_aiLastSeen) < 0.01f && k->confidence < 1.0f && k->confidence > 0.0f && k->threat(),
              k ? fmt("confidence %.2f", double(k->confidence)) : "forgotten");
        m_aiPhase = 6;
    } else if (m_aiPhase == 6 && senses->clock() >= m_aiMark + kMemory + 0.5f) {
        check("forgets it after memorySeconds", !known(2));
        m_aiPhase = 5;
    }
    if (m_aiPhase == 5) { // clean up; ray tracing next
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) g->destroy();
        m_aiObjects.clear();
        ve::debug::setChannel(Perception::kDebugChannel, false);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 80;
    }
}

} // namespace savanna
