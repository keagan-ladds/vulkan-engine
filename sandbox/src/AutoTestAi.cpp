// AutoTest steps 92-93 (SAVANNA_AUTOTEST=ai), docs/19-npc-architecture.md.
// Step 92: factions, NPC perception and memory. A militia observer 300 m above the camp
// (nothing of the world in the way) with a raider, a militiaman and a
// villager in front, a raider behind it and a raider behind a wall.
// Step 93: an NPC on the camp's navmesh patrols, investigates a noise, fights
// a raider, searches for one that got away, watches the player and fights
// back when shot.

#include "AutoTest.hpp"

#include "Player.hpp"
#include "SavannaLayout.hpp"
#include "Villager.hpp"
#include "ai/Faction.hpp"
#include "ai/Combat.hpp"
#include "ai/Goals.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Route.hpp"

#include <ve/debug/Debug.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/scene/Spline.hpp>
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
        m_step = 93; // NPCs: patrol, investigate, fight, search
    }
}

void AutoTest::npcStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("npc: " + name, ok, detail); };
    // m_aiObjects: 0 the route, 1 the militiaman, then raiders.
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    Npc* m = dynamic_cast<Npc*>(object(1));
    Player* player = localPlayer(scene());
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)" + (m ? std::string(", goal ") + m->brain().currentName() : ""));
        m_aiPhase = 99;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto goal = [&](const char* name) { return m && std::string(m->brain().currentName()) == name; };
    const auto ahead = [&](float metres) { // a navmesh point `metres` in front of the militiaman
        const glm::vec3 p = m->transform().position() + m->transform().forward() * metres;
        ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
        return nav ? nav->nearestPoint(p, {4.0f, 6.0f, 4.0f}).value_or(p) : p;
    };
    const auto spawnNpc = [&](const char* name, const char* archetype, const glm::vec3& at) -> Npc& {
        Npc& n = scene().spawn<Npc>();
        n.setName(name);
        n.archetype = archetype;
        n.seed = int(m_aiObjects.size()) + 3;
        n.transform().setPosition(at);
        m_aiObjects.push_back(n.id());
        return n;
    };
    if (m_aiPhase != 99 && m && m->dead() && m_aiPhase < 9) fail("the militiaman is alive");

    switch (m_aiPhase) {
    case 0: { // the navmesh at the yard: a route and the militiaman; the player out of the way
        ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
        const glm::vec3 yard = groundAt(layout::kCamp + glm::vec2(-24.0f, 24.0f));
        const auto at = nav ? nav->nearestPoint(yard, {3.0f, 6.0f, 3.0f}) : std::nullopt;
        if (!at) {
            if (m_t > 30.0f) fail("a navmesh at the yard");
            break;
        }
        const auto onNav = [&](glm::vec3 p) { return nav->nearestPoint(p, {3.0f, 6.0f, 3.0f}).value_or(p); };
        ve::GameObject& route = scene().spawn("AI test route");
        auto& spline = route.addComponent<ve::Spline>();
        spline.setPoints({{onNav(*at)}, {onNav(*at + glm::vec3(8.0f, 0.0f, 0.0f))}, {onNav(*at + glm::vec3(8.0f, 0.0f, 8.0f))}});
        route.addComponent<Route>().pause = 0.5f;
        m_aiObjects = {route.id()};
        Npc& n = spawnNpc("AI militiaman", "militia_rifleman", *at);
        n.route = "AI test route";
        m_aiPlayerWas = player ? player->transform().position() : glm::vec3(0.0f);
        if (player) player->setPose(groundAt(layout::kCamp + glm::vec2(150.0f, -150.0f)), 0.0f, 0.0f); // out of sight
        FactionTable::get().resetAdjustments();
        ve::debug::setChannel(Npc::kDebugChannel, true);
        next(1);
        break;
    }
    case 1: { // patrol
        auto* patrol = m ? dynamic_cast<PatrolGoal*>(m->brain().find("Patrol")) : nullptr;
        if (patrol && patrol->reached >= 3) {
            check("patrols its route", goal("Patrol"), std::to_string(patrol->reached) + " waypoints in " + std::to_string(int(m_t)) + " s");
            next(2);
        } else if (m_t > 60.0f) fail("patrols its route");
        break;
    }
    case 2: // a noise with no source
        m_aiNoise = ahead(-10.0f); // behind it
        Perception::emitSound(scene(), {m_aiNoise, 40.0f, 0});
        m_aiClosest = 1e9f;
        next(3);
        break;
    case 3: {
        m_aiClosest = std::min(m_aiClosest, glm::distance(m->transform().position(), m_aiNoise));
        auto* inv = dynamic_cast<InvestigateGoal*>(m->brain().find("Investigate"));
        if (inv && inv->done >= 1) {
            check("investigates a noise: goes there (within 2.5 m) and looks around", m_aiClosest < 2.5f,
                  fmt("came within %.1f m, %.0f s", double(m_aiClosest), double(m_t)));
            next(4);
        } else if (m_t > 40.0f) fail("investigates a noise");
        break;
    }
    case 4: // a raider in front, weakened so the fight is short
        spawnNpc("AI raider", "gang_raider", ahead(22.0f));
        next(5);
        break;
    case 5: {
        Npc* r = dynamic_cast<Npc*>(object(2));
        if (!r) {
            fail("the raider exists");
            break;
        }
        if (m_t < 0.1f) break;
        if (r->health().current > 30.0f && !r->health().dead()) r->health().current = 30.0f;
        if (goal("Engage") && !m_aiEngaged) {
            m_aiEngaged = true;
            check("sees the raider and engages", dynamic_cast<EngageGoal*>(m->brain().find("Engage"))->target() == r->id(),
                  fmt("after %.1f s", double(m_t)));
        }
        if (r->dead()) {
            const Weapon* mw = m->weapon();
            const Weapon* rw = r->weapon();
            check("kills it (militia against raiders, no player involved)", m_aiEngaged && mw && mw->hits > 0,
                  fmt("%.0f shots, %.0f hits", double(mw ? mw->shotsFired : 0), double(mw ? mw->hits : 0)) +
                      fmt(", the raider fired %.0f, the militiaman has %.0f hp", double(rw ? rw->shotsFired : 0), double(m->health().current)));
            next(6);
        } else if (m_t > 40.0f) fail("kills the raider");
        break;
    }
    case 6: { // a blind raider that will get away
        Npc& r = spawnNpc("AI raider who runs", "gang_raider", ahead(18.0f));
        (void)r;
        m_aiEngaged = false;
        m_aiPlayerShot = false; // (reused: the raider's shot is fired)
        next(7);
        break;
    }
    case 7: {
        Npc* r = dynamic_cast<Npc*>(object(3));
        if (!r) {
            fail("the second raider exists");
            break;
        }
        r->perception().enabled = false; // it never fights back
        if (!m_aiPlayerShot && m_t > 0.2f) { // it fires a shot: heard, and the militiaman comes to look
            m_aiPlayerShot = true;
            Perception::emitSound(scene(), {r->transform().position() + glm::vec3(0.0f, 1.4f, 0.0f), kGunshotRange, r->id()});
        }
        if (!m_aiEngaged && goal("Engage") && dynamic_cast<EngageGoal*>(m->brain().find("Engage"))->target() == r->id()) {
            m_aiEngaged = true;
            m_aiSearchFrom = r->transform().position();
            const glm::vec3 away = m->transform().position() + glm::normalize(r->transform().position() - m->transform().position()) * 95.0f;
            r->agent().warp(away); // gone, beyond its sight
            next(8);
        } else if (m_t > 30.0f) fail("hears the second raider fire, comes and engages");
        break;
    }
    case 8: {
        auto* search = dynamic_cast<SearchGoal*>(m->brain().find("Search"));
        if (goal("Search") && !m_aiSearching) {
            m_aiSearching = true;
            check("loses it and searches", true, fmt("%.1f s after it vanished", double(m_t)));
        }
        if (search && search->done >= 1) {
            check("searches its last position and around, then gives up", m_aiSearching, fmt("%.0f s, then ", double(m_t)) + m->brain().currentName());
            if (ve::GameObject* r = object(3)) r->destroy();
            next(9);
        } else if (m_t > 60.0f) fail("searches for the raider");
        break;
    }
    case 9: // the player walks up: watched
        if (!player) {
            fail("a player");
            break;
        }
        player->setPose(ahead(9.0f), 0.0f, 0.0f);
        // Sprinting up: the militiaman hears the steps and turns to look.
        Perception::emitSound(scene(), {player->transform().position(), Player::kSprintStepRange, player->id()});
        m_aiShotsBefore = m->weapon()->shotsFired;
        next(10);
        break;
    case 10:
        if (goal("Watch")) {
            check("hears the player run up, watches them (wary, not hostile) and holds fire", m->weapon()->shotsFired == m_aiShotsBefore,
                  fmt("after %.1f s", double(m_t)));
            const glm::vec3 chest = m->transform().position() + glm::vec3(0.0f, 1.2f, 0.0f);
            m_aiPlayerShot = player->shoot(glm::normalize(chest - player->eyePosition()));
            next(11);
        } else if (m_t > 10.0f) fail("watches the player");
        break;
    case 11: {
        const int militia = FactionTable::get().index("ridge_volunteers"), them = FactionTable::get().index("player");
        if (goal("Engage") && dynamic_cast<EngageGoal*>(m->brain().find("Engage"))->target() == player->id()) {
            check("shot by the player: hurt, holds a grudge and fights back", m_aiPlayerShot && m->health().current < m->health().max,
                  fmt("hp %.0f, militia reputation with the player %.0f", double(m->health().current),
                      double(FactionTable::get().reputation(militia, them))));
            next(99);
        } else if (m_t > 10.0f) fail("fights back when shot");
        break;
    }
    case 99: // clean up; ray tracing next
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) g->destroy();
        m_aiObjects.clear();
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        ve::debug::setChannel(Npc::kDebugChannel, false);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 80;
        break;
    }
}

} // namespace savanna
