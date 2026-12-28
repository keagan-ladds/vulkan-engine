// AutoTest steps 92-93 (SAVANNA_AUTOTEST=ai), docs/19-npc-architecture.md.
// Step 92: factions, NPC perception and memory. A militia observer 300 m above the camp
// (nothing of the world in the way) with a raider, a militiaman and a
// villager in front, a raider behind it and a raider behind a wall.
// Step 93: an NPC on the camp's navmesh patrols, investigates a noise, fights
// a raider, searches for one that got away, watches the player and fights
// back when shot.
// Step 96: sites: the alarm, the garrison told at once, reserves sent; patrols size up sites (attack, or go round and report).
// Step 95: vehicles: walk a short trip, drive a long one, a squad on a vehicle route, contact; saved reputations.
// Step 94: a squad of three: a wedge behind the leader, the radio, attack
// tokens, a search spread round the last known position.

#include "AutoTest.hpp"

#include "Hud.hpp"

#include "Player.hpp"
#include "SavannaLayout.hpp"
#include "Vehicles.hpp"
#include "Villager.hpp"
#include "ai/Faction.hpp"
#include "ai/Combat.hpp"
#include "ai/Director.hpp"
#include "ai/Driving.hpp"
#include "ai/Goals.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Roads.hpp"
#include "ai/Route.hpp"
#include "ai/Site.hpp"
#include "ai/Trace.hpp"
#include "ai/Squad.hpp"

#include <ve/core/Log.hpp>
#include <ve/debug/Debug.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/SaveGame.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Flock.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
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
        if (auto* flee = dynamic_cast<FleeGoal*>(r->brain().find("Flee"))) flee->woundedBelow = 0.0f; // (it fights to the end)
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
            r->agent()->warp(away); // gone, beyond its sight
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
            next(20);
        } else if (m_t > 60.0f) fail("searches for the raider");
        break;
    }
    case 23: { // pinned down behind the wall: no shots while suppressed; firing again after
        Npc* r = dynamic_cast<Npc*>(scene().findById(m_aiObjects.back()));
        if (!r) {
            fail("the raider in the open exists");
            break;
        }
        r->perception().enabled = false;
        if (r->weapon()) r->weapon()->enabled = false;
        r->health().current = r->health().max;
        if (m->suppressed()) {
            if (m->weapon()->shotsFired > m_aiShotsBefore) m_aiShotsBefore = 1 << 30; // (fired while pinned: fails below)
            break;
        }
        if (m_aiShotsBefore >= (1 << 30) || m_t > 8.0f || m->weapon()->shotsFired > m_aiShotsBefore) {
            const bool held = m_aiShotsBefore < (1 << 30);
            check("pinned down by rounds flying past, he keeps his head down behind the wall and holds fire, then fights on",
                  held && m->pinnedDown >= 1 && m->weapon()->shotsFired > m_aiShotsBefore,
                  std::string(held ? "held fire" : "FIRED") + fmt(" for %.1f s pinned down", double(m_t)));
            r->destroy();
            if (ve::GameObject* w = scene().findById(m_aiObjects[m_aiObjects.size() - 2])) w->destroy();
            next(9);
        }
        break;
    }
    case 20: { // off his route, home and standing: then a low wall (1.2 m) to his right, across the way he faces
        m->route = "";
        const glm::vec3 home = m->home(), at = m->transform().position();
        if (!goal("Patrol") || glm::length(glm::vec2(at.x - home.x, at.z - home.z)) > 1.6f || m_t < 1.0f) {
            if (m_t > 40.0f) fail("goes home before the cover test");
            break;
        }
        const glm::vec3 f = m->transform().forward(), right = glm::vec3(m->transform().worldMatrix()[0]);
        m_aiCoverAt = m->transform().position() + glm::normalize(right) * 4.0f + f * 1.2f + glm::vec3(0.0f, 0.6f, 0.0f);
        ve::GameObject& wall = scene().spawn("AI cover wall");
        wall.transform().setPosition(m_aiCoverAt);
        wall.transform().setRotation(m->transform().rotation());
        auto& body = wall.addComponent<ve::Rigidbody>(ve::Collider{}, ve::BodyType::Static);
        body.shape = ve::ColliderShape::Box;
        body.shapeSize = {3.0f, 1.2f, 0.6f};
        m_aiObjects.push_back(wall.id()); // (then the raider: the last two)
        m_aiFacing = f;
        m_aiNavAsked = false;
        next(21);
        break;
    }
    case 21: { // once the navmesh goes round the wall: a raider 25 m ahead that can't see or fire
        ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
        if (!m_aiNavAsked) { // (its body exists now) a wall put up in play: the navmesh is told
            if (nav) nav->rebuild({m_aiCoverAt.x - 3.0f, m_aiCoverAt.z - 3.0f, m_aiCoverAt.x + 3.0f, m_aiCoverAt.z + 3.0f});
            m_aiNavAsked = true;
            break;
        }
        // (The nearest navmesh point to the wall's foot is off its footprint once it goes round.)
        const auto q = nav ? nav->nearestPoint(m_aiCoverAt - glm::vec3(0.0f, 0.6f, 0.0f), {0.1f, 0.3f, 0.1f}) : std::nullopt;
        const bool carved = nav && (!q || glm::length(glm::vec2(q->x - m_aiCoverAt.x, q->z - m_aiCoverAt.z)) > 0.5f);
        if (!carved && m_t < 6.0f) break;
        ve::log::info("[autotest] npc: the navmesh {} the wall after {:.1f} s", carved ? "goes round" : "still covers", m_t);
        Npc& r = spawnNpc("AI raider in the open", "gang_raider", ahead(25.0f));
        r.transform().setPosition(nav ? nav->nearestPoint(m->transform().position() + m_aiFacing * 25.0f, {4.0f, 6.0f, 4.0f})
                                            .value_or(r.transform().position())
                                      : r.transform().position());
        m_aiShotsBefore = -1;
        next(22);
        break;
    }
    case 22: {
        Npc* r = dynamic_cast<Npc*>(scene().findById(m_aiObjects.back()));
        auto* engage = dynamic_cast<EngageGoal*>(m->brain().find("Engage"));
        if (!r || !engage) {
            fail("the raider in the open exists");
            break;
        }
        r->perception().enabled = false;
        if (r->weapon()) r->weapon()->enabled = false;
        r->health().current = r->health().max; // (it stands: no hurry)
        if (engage->inCover() && m_aiShotsBefore < 0) m_aiShotsBefore = m->weapon()->shotsFired;
        if (m_aiShotsBefore >= 0 && m->weapon()->shotsFired > m_aiShotsBefore) {
            const glm::vec3 p = m->transform().position();
            const glm::vec3 chest = p + glm::vec3(0.0f, 0.9f, 0.0f);
            const glm::vec3 to = r->transform().position() + glm::vec3(0.0f, 1.5f, 0.0f) - chest;
            ve::QueryFilter statics;
            statics.dynamics = false;
            const auto hit = physics().raycast(chest, glm::normalize(to), 2.0f, statics);
            const float fromWall = glm::length(glm::vec2(p.x - m_aiCoverAt.x, p.z - m_aiCoverAt.z));
            check("in a fight, takes cover behind a low wall nearby (the wall between him and the raider) and fires over it",
                  goal("Engage") && engage->coverTaken >= 1 && hit && fromWall < 2.5f && glm::dot(p - m_aiCoverAt, m_aiFacing) < 0.0f,
                  fmt("%.1f m from the wall, ", double(fromWall)) + (hit ? "hidden from the raider" : "in the open") + ", " +
                      std::to_string(m->weapon()->shotsFired - m_aiShotsBefore) + " shots from there");
            // Rounds fly past him: pinned down there, he holds fire until it wears off.
            for (int i = 0; i < 8; ++i) m->nearMiss(r->id(), r->transform().position() + glm::vec3(0.0f, 1.4f, 0.0f));
            m_aiShotsBefore = m->weapon()->shotsFired;
            next(23);
        } else if (m_t > 20.0f) {
            fail(std::string("takes cover and fires (") + (engage->inCover() ? "in cover" : "not in cover") + ")");
        }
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
        m_step = 94; // squads
        break;
    }
}

void AutoTest::squadStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("squad: " + name, ok, detail); };
    // m_aiObjects: 0 the route, 1 the squad, 2-4 its members (2 leads), 5 the raider.
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    const auto member = [&](int i) { return dynamic_cast<Npc*>(object(size_t(2 + i))); };
    Squad* squad = dynamic_cast<Squad*>(object(1));
    Player* player = localPlayer(scene());
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)");
        m_aiPhase = 99;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto goalOf = [&](int i) { return member(i) ? std::string(member(i)->brain().currentName()) : std::string("gone"); };
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    const auto onNav = [&](glm::vec3 p) { return nav ? nav->nearestPoint(p, {4.0f, 8.0f, 4.0f}).value_or(p) : p; };
    if (m_aiPhase > 0 && m_aiPhase < 99 && (!squad || !member(0) || !member(1) || !member(2))) {
        fail("the squad is whole");
        return;
    }

    switch (m_aiPhase) {
    case 0: {
        const glm::vec3 yard = groundAt(layout::kCamp + glm::vec2(-24.0f, 24.0f));
        const auto at = nav ? nav->nearestPoint(yard, {3.0f, 6.0f, 3.0f}) : std::nullopt;
        if (!at) {
            if (m_t > 30.0f) fail("a navmesh at the yard");
            break;
        }
        ve::GameObject& route = scene().spawn("AI squad route");
        route.addComponent<ve::Spline>().setPoints({{onNav(*at)}, {onNav(*at + glm::vec3(16.0f, 0.0f, 0.0f))},
                                                    {onNav(*at + glm::vec3(16.0f, 0.0f, 14.0f))}});
        route.addComponent<Route>().pause = 2.0f;
        Squad& sq = scene().spawn<Squad>();
        sq.setName("AI test squad");
        sq.route = "AI squad route";
        m_aiObjects = {route.id(), sq.id()};
        for (int i = 0; i < 3; ++i) {
            Npc& n = scene().spawn<Npc>();
            n.setName("AI squad member " + std::to_string(i));
            n.archetype = "militia_rifleman";
            n.squad = "AI test squad";
            n.seed = 20 + i;
            n.transform().setPosition(onNav(*at + glm::vec3(-2.0f * float(i), 0.0f, 2.0f * float(i))));
            m_aiObjects.push_back(n.id());
        }
        if (player) {
            m_aiPlayerWas = player->transform().position();
            player->setPose(groundAt(layout::kCamp + glm::vec2(150.0f, -150.0f)), 0.0f, 0.0f);
        }
        FactionTable::get().resetAdjustments();
        m_aiMaxTokens = 0;
        next(1);
        break;
    }
    case 1: { // on the move: the leader walks the route, the others in a wedge behind
        auto* patrol = dynamic_cast<PatrolGoal*>(member(0)->brain().find("Patrol"));
        if (patrol && patrol->reached >= 2 && m_t > 12.0f) {
            const glm::vec3 lead = member(0)->transform().position();
            const float d1 = glm::distance(member(1)->transform().position(), lead), d2 = glm::distance(member(2)->transform().position(), lead);
            check("the first member leads the route, the others follow in a wedge",
                  squad->leader() == member(0) && goalOf(0) == "Patrol" && goalOf(1) == "Follow" && goalOf(2) == "Follow" && d1 < 9.0f && d2 < 9.0f,
                  fmt("%.0f waypoints; the others %.1f", double(patrol->reached), double(d1)) + fmt(" and %.1f m from the leader", double(d2)));
            // Only the leader can see: the others learn by radio.
            member(1)->perception().sightRange = 0.0f;
            member(2)->perception().sightRange = 0.0f;
            const glm::vec3 p = member(0)->transform().position() + member(0)->transform().forward() * 24.0f;
            Npc& r = scene().spawn<Npc>();
            r.setName("AI squad raider");
            r.archetype = "gang_raider";
            r.transform().setPosition(onNav(p));
            m_aiObjects.push_back(r.id());
            m_aiSpotted = -1.0f;
            next(2);
        } else if (m_t > 60.0f) fail("leads and follows");
        break;
    }
    case 2: { // the radio
        Npc* r = dynamic_cast<Npc*>(object(5));
        if (!r) {
            fail("the raider exists");
            break;
        }
        r->perception().enabled = false; // blind: it never fights back
        if (r->health().max < 5000.0f) r->health().max = r->health().current = 5000.0f;
        const Known* seen = member(0)->perception().find(r->id());
        if (m_aiSpotted < 0.0f && seen && seen->spotted()) m_aiSpotted = m_t;
        const Known* k1 = member(1)->perception().find(r->id());
        const Known* k2 = member(2)->perception().find(r->id());
        if (m_aiSpotted >= 0.0f && k1 && k2 && k1->spotted() && k2->spotted()) {
            const float delay = m_t - m_aiSpotted;
            check("the leader spots a raider; the others, who can't see, hear it on the radio after radioDelay",
                  k1->how == Sense::Radio && k2->how == Sense::Radio && delay >= squad->radioDelay - 0.05f && delay < squad->radioDelay + 0.6f,
                  fmt("%.2f s later (radioDelay %.1f)", double(delay), double(squad->radioDelay)));
            member(1)->perception().sightRange = 70.0f;
            member(2)->perception().sightRange = 70.0f;
            for (int i = 0; i < 3; ++i) m_aiShots[i] = member(i)->weapon()->shotsFired;
            next(3);
        } else if (m_t > 20.0f) fail("the radio");
        break;
    }
    case 3: { // attack tokens: at most attackTokens firing; they go round
        m_aiMaxTokens = std::max(m_aiMaxTokens, squad->tokensHeld());
        if (m_t > 16.0f) {
            int fired = 0;
            std::string shots;
            for (int i = 0; i < 3; ++i) {
                const int n = member(i)->weapon()->shotsFired - m_aiShots[i];
                fired += n > 0 ? 1 : 0;
                shots += (i ? ", " : "") + std::to_string(n);
            }
            check("in the fight at most attackTokens fire at once, and the tokens go round (all three fire)",
                  m_aiMaxTokens <= squad->attackTokens && fired == 3,
                  "most tokens held " + std::to_string(m_aiMaxTokens) + ", shots " + shots);
            int held = 0;
            bool friendlyFire = false;
            for (int i = 0; i < 3; ++i) {
                if (auto* e = dynamic_cast<EngageGoal*>(member(i)->brain().find("Engage"))) held += e->heldFire;
                for (int j = 0; j < 3; ++j) friendlyFire |= member(i)->health().lastAttacker() == member(j)->id();
            }
            check("nobody shoots a squad mate: they hold fire and step aside when one is in the line",
                  !friendlyFire && held > 0, "held fire " + std::to_string(held) + (friendlyFire ? " times; a member was hit by a friend" : " times; no one hit by a friend"));
            // The raider vanishes: the squad searches.
            Npc* r = dynamic_cast<Npc*>(object(5));
            const glm::vec3 a = (member(0)->transform().position() + member(1)->transform().position() + member(2)->transform().position()) / 3.0f;
            r->agent()->warp(a + glm::normalize(r->transform().position() - a + glm::vec3(1e-3f, 0.0f, 0.0f)) * 160.0f);
            m_aiSpread = 0.0f;
            next(4);
        }
        break;
    }
    case 4: { // the search spreads out
        for (int i = 0; i < 3; ++i)
            for (int j = i + 1; j < 3; ++j)
                if (goalOf(i) == "Search" && goalOf(j) == "Search")
                    m_aiSpread = std::max(m_aiSpread, glm::distance(member(i)->transform().position(), member(j)->transform().position()));
        int done = 0;
        for (int i = 0; i < 3; ++i)
            if (auto* sg = dynamic_cast<SearchGoal*>(member(i)->brain().find("Search")); sg && sg->done >= 1) ++done;
        if (done == 3) {
            check("each searches its own side of the last known position, then they fall in again",
                  m_aiSpread > 6.0f, fmt("up to %.1f m apart while searching; now ", double(m_aiSpread)) + goalOf(0) + ", " + goalOf(1) + ", " + goalOf(2));
            next(99);
        } else if (m_t > 70.0f) fail("searches spread out");
        break;
    }
    case 99:
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) g->destroy();
        m_aiObjects.clear();
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 95; // vehicles
        break;
    }
}

void AutoTest::vehicleNpcStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("vehicles: " + name, ok, detail); };
    // m_aiObjects: 0 the jeep, 1 the drive route, 2 the driver; then 3 the convoy route, 4 the squad, 5-6 its members, 7 the raider.
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    const auto npcAt = [&](size_t i) { return dynamic_cast<Npc*>(object(i)); };
    ve::GameObject* jeep = object(0);
    Player* player = localPlayer(scene());
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    const auto onNav = [&](glm::vec3 p) { return nav ? nav->nearestPoint(p, {4.0f, 8.0f, 4.0f}).value_or(p) : p; };
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)");
        m_aiPhase = 98;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto where = [](const Npc* n) {
        if (!n) return std::string("gone");
        return std::string(n->driving() ? "at the wheel" : n->mounted() ? "a passenger" : "on foot") + ", " + n->traveller().kind() + ", " +
               n->brain().currentName();
    };
    if (m_aiPhase > 0 && m_aiPhase < 98 && !jeep) {
        fail("the jeep is there");
        return;
    }

    switch (m_aiPhase) {
    case 0: { // the jeep in the yard, facing open ground; a driver beside it with a near waypoint and a far one
        const glm::vec2 yard = layout::kCamp + glm::vec2(-24.0f, 24.0f);
        const glm::vec3 floor = groundAt(yard);
        const auto hit = physics().raycast(floor + glm::vec3(0.0f, 5.0f, 0.0f), {0, -1, 0}, 10.0f);
        const auto there = nav ? nav->nearestPoint(floor, {3.0f, 6.0f, 3.0f}) : std::nullopt;
        if (!hit || std::abs(hit->point.y - floor.y) > 0.5f || !there) {
            if (m_t > 30.0f) fail("ground and a navmesh at the yard");
            break;
        }
        // The heading with the most open ground ahead (a jeep-sized box swept 60 m).
        float heading = 0.0f, best = -1.0f;
        for (int i = 0; i < 16; ++i) {
            const float yaw = float(i) * 0.39269908f;
            const glm::vec3 dir(-std::sin(yaw), 0.0f, -std::cos(yaw));
            const auto blocked = physics().boxCast(floor + glm::vec3(0.0f, 1.1f, 0.0f) + dir * 2.5f, {0.9f, 0.5f, 0.5f},
                                                   glm::angleAxis(yaw, glm::vec3(0, 1, 0)), dir, 60.0f);
            const float clear = blocked ? blocked->distance : 60.0f;
            if (clear > best) best = clear, heading = yaw;
        }
        ve::GameObject* j = ve::prefab::instantiate(scene(), "prefabs/militia/jeep.prefab", floor + glm::vec3(0.0f, 0.3f, 0.0f),
                                                    glm::angleAxis(heading, glm::vec3(0, 1, 0)));
        if (!j || !j->getComponent<DriveSeat>()) {
            fail("the jeep prefab");
            break;
        }
        j->setName("AI jeep");
        const glm::vec3 dir(-std::sin(heading), 0.0f, -std::cos(heading));
        const glm::vec3 side(std::cos(heading), 0.0f, -std::sin(heading)); // the jeep's right (its door side)
        const glm::vec3 start = onNav(floor + side * 5.0f + dir * 1.0f);
        ve::GameObject& route = scene().spawn("AI drive route");
        route.addComponent<ve::Spline>().setPoints({{onNav(start + side * 4.0f)}, {onNav(floor + dir * 55.0f)}});
        Route& r = route.addComponent<Route>();
        r.loop = false;
        r.pause = 1.0f;
        Npc& n = scene().spawn<Npc>();
        n.setName("AI driver");
        n.archetype = "militia_rifleman";
        n.route = "AI drive route";
        n.seed = 31;
        n.transform().setPosition(start);
        m_aiObjects = {j->id(), route.id(), n.id()};
        if (player) {
            m_aiPlayerWas = player->transform().position();
            player->setPose(groundAt(layout::kCamp + glm::vec2(150.0f, -150.0f)), 0.0f, 0.0f);
        }
        FactionTable::get().resetAdjustments();
        m_aiMounted = false;
        m_aiJeepFrom = j->transform().position();
        ve::log::info("[autotest] vehicles: open ground {} m ahead of the jeep", int(best));
        next(1);
        break;
    }
    case 1: { // a short trip on foot
        Npc* n = npcAt(2);
        auto* patrol = n ? dynamic_cast<PatrolGoal*>(n->brain().find("Patrol")) : nullptr;
        if (!patrol) {
            fail("the driver patrols");
            break;
        }
        m_aiMounted |= n->mounted();
        if (patrol->reached >= 1) {
            check("a short trip (4 m) is walked, not driven", !m_aiMounted, where(n));
            m_aiMounted = false;
            m_aiJeepFrom = jeep->transform().position();
            next(2);
        } else if (m_t > 20.0f) fail("walks the short trip");
        break;
    }
    case 2: { // the long one: to the jeep, in, drive, out, walk the rest
        Npc* n = npcAt(2);
        auto* patrol = dynamic_cast<PatrolGoal*>(n->brain().find("Patrol"));
        m_aiMounted |= n->driving();
        if (patrol->reached >= 2) {
            const float moved = glm::distance(jeep->transform().position(), m_aiJeepFrom);
            const float off = glm::distance(n->transform().position(), n->routeView().points[1]);
            check("a long trip (55 m): walks to the jeep, drives it most of the way, gets out and walks the rest",
                  m_aiMounted && n->traveller().drives == 1 && moved > 35.0f && !n->mounted() && n->agent() && off < 2.5f,
                  fmt("the jeep moved %.0f m; he ended ", double(moved)) + fmt("%.1f m from the waypoint, ", double(off)) + where(n) +
                      ", backed up " + std::to_string(n->driver().reverses) + " times");
            // At the wheel of the stopped jeep, a short trip is walked: he gets out.
            const bool seated = n->enterVehicle(*jeep, true);
            n->mover().moveTo(onNav(jeep->transform().position() - jeep->transform().forward() * 7.0f), Urgency::Walk);
            check("at the wheel of a stopped vehicle, a short trip (7 m) is walked: he gets out", seated && !n->mounted() &&
                  n->traveller().leg() == Traveller::Leg::Foot, where(n));
            // On to the convoy: a squad of two with the jeep and a route round it.
            n->destroy();
            const glm::vec3 a = onNav(jeep->transform().position() - jeep->transform().forward() * 40.0f);
            const glm::vec3 b = onNav(jeep->transform().position() + jeep->transform().forward() * 8.0f);
            ve::GameObject& route = scene().spawn("AI convoy route");
            route.addComponent<ve::Spline>().setPoints({{a}, {b}});
            Route& r = route.addComponent<Route>();
            r.mode = Route::Mode::Vehicle;
            r.loop = true;
            r.pause = 1.0f;
            Squad& sq = scene().spawn<Squad>();
            sq.setName("AI convoy");
            sq.route = "AI convoy route";
            sq.vehicle = "AI jeep";
            m_aiObjects.resize(3);
            m_aiObjects.push_back(route.id());
            m_aiObjects.push_back(sq.id());
            const glm::vec3 side = glm::vec3(jeep->transform().worldMatrix()[0]);
            for (int i = 0; i < 2; ++i) {
                Npc& m = scene().spawn<Npc>();
                m.setName(i == 0 ? "AI convoy driver" : "AI convoy rifleman");
                m.archetype = "militia_rifleman";
                m.squad = "AI convoy";
                m.seed = 40 + i;
                m.transform().setPosition(onNav(jeep->transform().position() + side * (5.0f + 2.0f * float(i))));
                m_aiObjects.push_back(m.id());
            }
            // And a militiaman of no squad by the jeep, to see that he leaves the convoy's jeep alone.
            Npc& h = scene().spawn<Npc>();
            h.setName("AI hitchhiker");
            h.archetype = "militia_rifleman";
            h.seed = 45;
            h.transform().setPosition(onNav(jeep->transform().position() - side * 3.0f));
            m_aiHitchhiker = h.id();
            m_aiMounted = m_aiApart = false;
            next(3);
        } else if (m_t > 90.0f) fail("drives the long trip (" + where(n) + ")");
        break;
    }
    case 3: { // a vehicle route: the leader drives, the other rides; both stay aboard round it
        Npc* lead = npcAt(5);
        Npc* other = npcAt(6);
        if (!lead || !other) {
            fail("the convoy is there");
            break;
        }
        if (auto* h = dynamic_cast<Npc*>(scene().findById(m_aiHitchhiker)); h && m_t > 0.3f) {
            // The jeep is free and near, but the convoy's: a long trip is walked.
            const bool free = !jeep->getComponent<DriveSeat>()->occupied() && !lead->squadObject()->members().empty();
            h->mover().moveTo(onNav(h->transform().position() + jeep->transform().forward() * 55.0f), Urgency::Walk);
            check("a long trip (55 m) beside another squad's free jeep is walked: it's theirs", free && h->traveller().leg() == Traveller::Leg::Foot,
                  std::string(free ? "the jeep free; " : "the jeep taken already; ") + where(h));
            h->destroy();
            m_aiHitchhiker = 0;
        }
        const bool together = lead->driving() && other->mounted() && other->vehicleObject() == lead->vehicleObject();
        if (glm::length(lead->vehicleVelocity()) > 3.0f && !together && !m_aiApart) { // drove off without him
            m_aiApart = true;
            ve::log::info("[autotest] vehicles: the jeep moves at {:.1f} m/s with the leader {} and the other {}", glm::length(lead->vehicleVelocity()),
                          where(lead), where(other));
        }
        m_aiMounted |= together && glm::length(lead->vehicleVelocity()) > 3.0f;
        auto* patrol = dynamic_cast<PatrolGoal*>(lead->brain().find("Patrol"));
        if (patrol && patrol->reached >= 2 && m_aiMounted) {
            check("on a vehicle route the leader drives the squad's jeep, the other gets in first and rides along; round the route",
                  together && !m_aiApart, std::to_string(patrol->reached) + " waypoints; the leader " + where(lead) + "; the other " + where(other));
            // The passenger sits: hips at seat height, thighs forward, shins down, feet in the tub.
            const std::function<ve::GameObject*(ve::GameObject&, const std::string&)> joint = [&](ve::GameObject& g, const std::string& n) -> ve::GameObject* {
                if (g.name() == n) return &g;
                for (ve::Transform* c : g.transform().children())
                    if (ve::GameObject* f = joint(c->gameObject(), n)) return f;
                return nullptr;
            };
            ve::GameObject* hips = joint(*other, "Hips");
            ve::GameObject* knee = joint(*other, "LowerLeg.L");
            ve::GameObject* foot = joint(*other, "Foot.L");
            if (hips && knee && foot) {
                const glm::vec3 base = jeep->transform().position(), fwd = jeep->transform().forward();
                const glm::vec3 h = hips->transform().position(), k = knee->transform().position(), f = foot->transform().position();
                const float hipHeight = h.y - base.y, forward = glm::dot(k - h, fwd), shin = k.y - f.y, feet = f.y - base.y;
                check("a seated rider sits: hips at seat height, knees forward of the hips, shins down, feet in the tub",
                      hipHeight > 0.5f && hipHeight < 1.3f && forward > 0.25f && shin > 0.25f && feet > 0.15f,
                      fmt("hips %.2f m above the jeep's origin, knees %.2f m ahead of them", double(hipHeight), double(forward)) +
                          fmt(", shins %.2f m tall, feet %.2f m above the origin", double(shin), double(feet)));
            } else {
                check("a seated rider sits", false, "no Hips / LowerLeg.L / Foot.L joints");
            }
            // Contact: a raider ahead.
            Npc& r = scene().spawn<Npc>();
            r.setName("AI roadside raider");
            r.archetype = "gang_raider";
            r.transform().setPosition(onNav(jeep->transform().position() + jeep->transform().forward() * 30.0f));
            m_aiObjects.push_back(r.id());
            next(4);
        } else if (m_t > 90.0f) fail("patrols the vehicle route (" + where(lead) + "; " + where(other) + ")");
        break;
    }
    case 4: { // contact: they stop, get out and fight on foot
        Npc* lead = npcAt(5);
        Npc* other = npcAt(6);
        if (Npc* r = npcAt(7)) {
            r->perception().enabled = false; // blind; the convoy has the measure of it
            if (r->weapon()) r->weapon()->enabled = false;
            r->health().max = r->health().current = 5000.0f;
        }
        const bool out = !lead->mounted() && !other->mounted();
        const bool fighting = lead->brain().currentName() == std::string("Engage") && other->brain().currentName() == std::string("Engage");
        if (out && fighting) {
            check("they meet a raider: the jeep stops, both get out and fight on foot", glm::length(jeep->getComponent<ve::Rigidbody>()->linearVelocity()) < 2.0f,
                  "the leader " + where(lead) + "; the other " + where(other));
            next(5);
        } else if (m_t > 25.0f) fail("get out and fight (" + where(lead) + "; " + where(other) + ")");
        break;
    }
    case 5: { // saved reputations: the player has upset the militia; a save keeps it
        const FactionTable& ft = FactionTable::get();
        FactionTable& table = FactionTable::get();
        const int militia = ft.index("ridge_volunteers"), drifter = ft.index("player");
        table.adjust(militia, drifter, -40.0f);
        const float upset = ft.reputation(militia, drifter);
        const bool saved = saveProgress(scene(), "aitest");
        const auto slot = ve::save::read("aitest");
        table.resetAdjustments();
        const float forgot = ft.reputation(militia, drifter);
        if (slot && slot->contains("game")) applyGameData((*slot)["game"]);
        const float back = ft.reputation(militia, drifter);
        ve::save::remove("aitest");
        check("faction reputations are saved with the game and come back on loading",
              saved && slot && std::abs(back - upset) < 0.01f && std::abs(forgot - upset) > 1.0f,
              fmt("militia towards the player %.0f; after a reset %.0f", double(upset), double(forgot)) + fmt("; loaded %.0f", double(back)));
        next(6);
        break;
    }
    case 6: { // roads: the jeep 10 m off the savanna's dirt road, a driver beside it
        ve::GameObject* road = scene().find("Dirt road");
        ve::Spline* sp = road ? road->getComponent<ve::Spline>() : nullptr;
        const auto path = sp ? sp->path() : nullptr;
        if (!path || path->length() < 80.0f) {
            check("drivers keep to the road", false, "no 'Dirt road' in the scene");
            next(98);
            break;
        }
        const auto along = [&](float d) { return path->at(d).position; };
        glm::vec3 tangent = along(11.0f) - along(10.0f);
        tangent = glm::normalize(glm::vec3(tangent.x, 0.0f, tangent.z));
        glm::vec3 normal(-tangent.z, 0.0f, tangent.x);
        if (normal.z < 0.0f) normal = -normal; // (towards the camp: the navmesh)
        m_aiRoadFrom = onNav(along(10.0f) + normal * 10.0f);
        m_aiRoadTo = onNav(along(60.0f) + normal * 6.0f);
        m_aiAcross = onNav(along(30.0f) + normal * 50.0f);
        if (auto* rb = jeep->getComponent<ve::Rigidbody>()) {
            rb->teleport(m_aiRoadFrom + glm::vec3(0.0f, 0.4f, 0.0f), glm::quatLookAt(-tangent, glm::vec3(0, 1, 0)));
            rb->setLinearVelocity(glm::vec3(0.0f));
        }
        Npc& d = scene().spawn<Npc>();
        d.setName("AI road driver");
        d.archetype = "militia_rifleman";
        d.seed = 47;
        d.transform().setPosition(onNav(m_aiRoadFrom + normal * 3.0f));
        m_aiObjects.push_back(d.id());
        next(7);
        break;
    }
    case 7: {
        auto* d = dynamic_cast<Npc*>(scene().findById(m_aiObjects.back()));
        if (!d || m_t < 0.5f) break;
        ve::GameObject* road = scene().find("Dirt road");
        const auto path = road->getComponent<ve::Spline>()->path();
        const auto offRoad = [&](const glm::vec3& p) { // flat metres from the centre line
            float best = 1e9f;
            for (float s = 0.0f; s < path->length(); s += 1.0f)
                best = std::min(best, glm::length(glm::vec2(p.x - path->at(s).position.x, p.z - path->at(s).position.z)));
            return best;
        };
        const bool seated = d->enterVehicle(*jeep, true);
        d->driver().moveTo(m_aiRoadTo, Urgency::Walk);
        int onRoad = 0;
        for (const glm::vec3& p : d->driver().path()) onRoad += offRoad(p) < 1.0f ? 1 : 0;
        const std::string along = d->driver().road();
        d->driver().moveTo(m_aiAcross, Urgency::Walk);
        const std::string across = d->driver().road();
        check("a driver keeps to the road when one runs from near the start to near the end; across country, not",
              seated && along == "Dirt road" && onRoad >= 10 && across.empty(),
              "along: " + (along.empty() ? std::string("cross-country") : "by " + along) + ", " + std::to_string(onRoad) +
                  " path points on the centre line; away from it: " + (across.empty() ? std::string("cross-country") : "by " + across));
        d->driver().stop();
        d->exitVehicle();
        next(98);
        break;
    }
    case 98:
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) g->destroy();
        m_aiObjects.clear();
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 96; // sites
        break;
    }
}

namespace {

std::string aiTracePath()
{
    return (std::filesystem::temp_directory_path() / "savanna_ai_trace_test.jsonl").string();
}

// The trace of the site fight so far: a map with walkable cells and the routes'
// splines, then frames with the raider, shots and the post's alarm in the log lines.
template <class Check>
void checkTrace(const Check& check)
{
    std::ifstream in(aiTracePath());
    std::string line;
    int frames = 0, walkable = 0, shots = 0;
    bool map = false, raider = false, dead = false, combat = false;
    while (std::getline(in, line)) {
        const ve::Json j = ve::Json::parse(line, nullptr, false);
        if (j.is_discarded()) continue;
        if (j.contains("map")) {
            map = true;
            for (const auto& row : j["map"]["rows"]) {
                const std::string cells = row.get<std::string>();
                walkable += int(std::count(cells.begin(), cells.end(), '#'));
            }
            continue;
        }
        ++frames;
        for (const auto& n : j["npcs"])
            if (n[0] == "AI site raider") raider = true, dead |= n[8].get<bool>();
        shots += int(j["shots"].size());
        for (const auto& note : j.value("notes", ve::Json::array())) combat |= note.get<std::string>().find("AI post: combat") != std::string::npos;
    }
    check("the trace (SAVANNA_AI_TRACE) records it: a navmesh map, the raider until it died, the shots, the alarm",
          map && walkable > 1000 && frames > 50 && raider && dead && shots > 0 && combat,
          std::to_string(frames) + " frames, " + std::to_string(walkable) + " walkable cells, " + std::to_string(shots) + " shots" +
              (raider ? (dead ? ", the raider dead" : ", the raider alive") : ", no raider") + (combat ? ", combat logged" : ", no combat logged"));
}

} // namespace

void AutoTest::siteStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("sites: " + name, ok, detail); };
    Player* player = localPlayer(scene());
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    const auto onNav = [&](glm::vec3 p) { return nav ? nav->nearestPoint(p, {4.0f, 8.0f, 4.0f}).value_or(p) : p; };
    const auto ground = [&](glm::vec2 offset) { return onNav(groundAt(layout::kCamp + offset)); };
    const auto find = [&](const std::string& name) { return scene().find(name); };
    const auto site = [&](const std::string& name) { return dynamic_cast<Site*>(find(name)); };
    const auto squad = [&](const std::string& name) { return Squad::find(scene(), name); };
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)");
        m_aiPhase = 98;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto spawnSquad = [&](const std::string& name, const std::string& archetype, int count, glm::vec2 at, const std::string& route,
                                bool reserve) {
        Squad& sq = scene().spawn<Squad>();
        sq.setName(name);
        sq.route = route;
        sq.reserve = reserve;
        m_aiObjects.push_back(sq.id());
        for (int i = 0; i < count; ++i) {
            Npc& n = scene().spawn<Npc>();
            n.setName(name + " " + std::to_string(i));
            n.archetype = archetype;
            n.squad = name;
            n.seed = 60 + int(m_aiObjects.size());
            n.transform().setPosition(ground(at + glm::vec2(2.0f * float(i), 1.5f * float(i % 2))));
            m_aiObjects.push_back(n.id());
        }
    };
    const auto spawnRoute = [&](const std::string& name, glm::vec2 a, glm::vec2 b) {
        ve::GameObject& r = scene().spawn(name);
        r.addComponent<ve::Spline>().setPoints({{ground(a)}, {ground(b)}});
        r.addComponent<Route>().pause = 2.0f;
        m_aiObjects.push_back(r.id());
    };
    const auto spawnSite = [&](const std::string& name, const std::string& faction, glm::vec2 at, const std::string& squads) {
        Site& st = scene().spawn<Site>();
        st.setName(name);
        st.faction = faction;
        st.squads = squads;
        st.calmTime = 5.0f;
        st.transform().setPosition(ground(at));
        m_aiObjects.push_back(st.id());
    };
    // The post (militia) in the yard, a second militia post 60 m off with a reserve, a gang camp 84 m the other way.
    const glm::vec2 postAt(-24.0f, 24.0f), farAt(18.0f, -18.0f), campAt(60.0f, 30.0f), gangAt(36.0f, -36.0f);

    switch (m_aiPhase) {
    case 0: {
        if (!nav || !nav->nearestPoint(groundAt(layout::kCamp + postAt), {3.0f, 6.0f, 3.0f})) {
            if (m_t > 30.0f) fail("a navmesh at the yard");
            break;
        }
        m_aiObjects.clear();
        spawnSite("AI post", "ridge_volunteers", postAt, "AI post guards, AI post reserve");
        spawnSquad("AI post guards", "militia_rifleman", 2, postAt + glm::vec2(2.0f, 0.0f), "", false);
        spawnSquad("AI post reserve", "militia_rifleman", 1, postAt + glm::vec2(-6.0f, 8.0f), "", true);
        spawnSite("AI far post", "ridge_volunteers", farAt, "AI far reserve");
        spawnSquad("AI far reserve", "militia_rifleman", 1, farAt, "", true);
        // Record it all (SAVANNA_AI_TRACE's recorder), to read back after the fight.
        m_aiObjects.push_back(scene().spawn<AiTrace>(aiTracePath()).id());
        if (player) {
            m_aiPlayerWas = player->transform().position();
            player->setPose(groundAt(layout::kCamp + glm::vec2(150.0f, -150.0f)), 0.0f, 0.0f);
        }
        FactionTable::get().resetAdjustments();
        next(1);
        break;
    }
    case 1: { // all quiet, then a raider at the post: the alarm
        if (m_t < 3.0f) break;
        Site* post = site("AI post");
        if (!find("AI site raider")) {
            check("with nobody about, the sites are calm",
                  post && post->alarm() == Alarm::Calm && site("AI far post")->alarm() == Alarm::Calm,
                  std::string("the post ") + alarmName(post->alarm()));
            Npc& r = scene().spawn<Npc>();
            r.setName("AI site raider");
            r.archetype = "gang_raider";
            r.transform().setPosition(ground(postAt + glm::vec2(16.0f, 12.0f)));
            m_aiObjects.push_back(r.id());
            m_aiFarFrom = glm::distance(find("AI far reserve 0")->transform().position(), post->transform().position());
            break;
        }
        Npc* r = dynamic_cast<Npc*>(find("AI site raider"));
        r->perception().enabled = false; // harmless: blind, its rifle off
        if (r->weapon()) r->weapon()->enabled = false;
        if (r->health().max < 5000.0f) r->health().max = r->health().current = 5000.0f;
        if (int(m_t * 2.0f) != int((m_t - 1.0f / 30.0f) * 2.0f)) { // it shuffles about, making a noise now and then
            Stimulus s;
            s.position = r->transform().position();
            s.range = 25.0f;
            s.source = r->id();
            Perception::emitSound(scene(), s);
        }
        if (post->alarm() == Alarm::Combat) {
            bool everyone = true;
            for (const char* n : {"AI post guards 0", "AI post guards 1", "AI post reserve 0"})
                if (auto* m = dynamic_cast<Npc*>(find(n)); !m || !m->perception().find(r->id())) everyone = false;
            Squad* mine = squad("AI post reserve");
            Squad* far = squad("AI far reserve");
            check("a raider at the post: combat; the whole garrison knows of it at once, the post's reserve and the far post's are sent",
                  everyone && post->alarms == 1 && mine->currentOrder() == Squad::Order::Reinforce && far->currentOrder() == Squad::Order::Reinforce,
                  std::string("garrison ") + (everyone ? "all know" : "NOT all know") + "; reserves: the post's " +
                      (mine->currentOrder() == Squad::Order::Reinforce ? "sent" : "not sent") + ", the far post's " +
                      (far->currentOrder() == Squad::Order::Reinforce ? "sent" : "not sent"));
            next(2);
        } else if (m_t > 20.0f) fail(std::string("the post goes to combat (") + alarmName(post->alarm()) + ")");
        break;
    }
    case 2: { // the far reserve comes; the raider dies; the alarm winds down
        Site* post = site("AI post");
        Npc* r = dynamic_cast<Npc*>(find("AI site raider"));
        const float far = glm::distance(find("AI far reserve 0")->transform().position(), post->transform().position());
        if (r && !r->dead() && (m_t > 12.0f || far < m_aiFarFrom - 15.0f)) {
            check("the far post's reserve heads for the post", far < m_aiFarFrom - 15.0f,
                  fmt("from %.0f m to %.0f m away", double(m_aiFarFrom), double(far)));
            r->health().damage(r->health().current + 1.0f, 0, r->transform().position());
            m_aiSawAlert = false;
        }
        if (r && r->dead()) {
            m_aiSawAlert |= post->alarm() == Alarm::Alert;
            if (m_aiSawAlert && post->alarm() == Alarm::Calm) {
                check("with the raider dead it drops back: combat, then alert, then calm", true, std::to_string(int(m_t)) + " s");
                checkTrace(check);
                next(3);
            } else if (m_t > 90.0f) fail(std::string("the alarm winds down (") + alarmName(post->alarm()) + ")");
        }
        break;
    }
    case 3: { // a militia scout near the gang camp, too weak to take it: goes round and reports it
        if (!squad("AI scout")) {
            // (The camp only now: gunfire at the post carries 120 m, and its gang would come.)
            spawnSite("AI gang camp", "salt_road_gang", campAt, "AI camp gang");
            spawnSquad("AI camp gang", "gang_raider", 3, campAt, "", false);
            spawnRoute("AI scout route", postAt + glm::vec2(4.0f, -4.0f), postAt + glm::vec2(12.0f, -10.0f));
            spawnSquad("AI scout", "militia_rifleman", 1, postAt + glm::vec2(4.0f, -4.0f), "AI scout route", false);
            m_aiReports = site("AI post")->reports;
            break;
        }
        Squad* scout = squad("AI scout");
        if (scout->bypasses + scout->assaults > 0) {
            Site* post = site("AI post");
            check("a militia scout (1) near the gang camp (3) goes round it and reports it: the post is alerted",
                  scout->bypasses == 1 && scout->assaults == 0 && scout->currentOrder() == Squad::Order::None && post->reports > m_aiReports &&
                      post->alarm() != Alarm::Calm,
                  std::string("the post ") + alarmName(post->alarm()) + ", " + std::to_string(post->reports - m_aiReports) + " report(s)");
            next(4);
        } else if (m_t > 10.0f) fail("the scout sizes up the camp");
        break;
    }
    case 4: { // gang patrols near the post (3 strong): one alone goes round it, four attack it
        if (!squad("AI weak gang")) {
            spawnRoute("AI gang route", gangAt, gangAt + glm::vec2(8.0f, 0.0f));
            spawnSquad("AI weak gang", "gang_raider", 1, gangAt, "AI gang route", false);
            spawnSquad("AI strong gang", "gang_raider", 4, gangAt + glm::vec2(0.0f, 6.0f), "AI gang route", false);
            m_aiFarFrom = 0.0f;
            break;
        }
        Squad* weak = squad("AI weak gang");
        Squad* strong = squad("AI strong gang");
        Site* post = site("AI post");
        Npc* lead = strong->leader();
        if (lead && strong->assaults > 0 && m_aiFarFrom == 0.0f) m_aiFarFrom = glm::distance(lead->transform().position(), post->transform().position());
        const float now = lead ? glm::distance(lead->transform().position(), post->transform().position()) : 0.0f;
        if (weak->bypasses + weak->assaults > 0 && strong->assaults > 0 && m_aiFarFrom > 0.0f && (now < m_aiFarFrom - 10.0f || m_t > 15.0f)) {
            // (The lone one may well attack the far post, held by one.)
            check("a lone raider near the post (3) goes round it; four attack it and head for it",
                  weak->bypasses == 1 && strong->assaults == 1 && now < m_aiFarFrom - 10.0f,
                  "the lone one went round " + std::to_string(weak->bypasses) + " site(s) and attacks " + std::to_string(weak->assaults) +
                      fmt("; the four's leader from %.0f m to %.0f m", double(m_aiFarFrom), double(now)) +
                      std::string(strong->currentOrder() == Squad::Order::Assault ? " (assault)" : " (order done)"));
            next(98);
        } else if (m_t > 20.0f) fail("the gangs size up the post");
        break;
    }
    case 98:
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) g->destroy();
        m_aiObjects.clear();
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 97; // off-screen squads
        break;
    }
}

void AutoTest::offscreenStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("off-screen: " + name, ok, detail); };
    Player* player = localPlayer(scene());
    Director* director = Director::find(scene());
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    const auto onNav = [&](glm::vec3 p) { return nav ? nav->nearestPoint(p, {4.0f, 8.0f, 4.0f}).value_or(p) : p; };
    const auto ground = [&](glm::vec2 offset) { return onNav(groundAt(layout::kCamp + offset)); };
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    const auto npc = [&](size_t i) { return dynamic_cast<Npc*>(object(i)); };
    const auto squad = [&](size_t i) { return dynamic_cast<Squad*>(object(i)); };
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)");
        m_aiPhase = 98;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto spawnSquad = [&](const std::string& name, const std::string& archetype, int count, glm::vec2 at, const std::string& route) {
        Squad& sq = scene().spawn<Squad>();
        sq.setName(name);
        sq.route = route;
        m_aiObjects.push_back(sq.id());
        for (int i = 0; i < count; ++i) {
            Npc& n = scene().spawn<Npc>();
            n.setName(name + " " + std::to_string(i));
            n.archetype = archetype;
            n.squad = name;
            n.seed = 80 + int(m_aiObjects.size());
            n.transform().setPosition(ground(at + glm::vec2(2.0f * float(i), 1.5f * float(i % 2))));
            m_aiObjects.push_back(n.id());
        }
    };
    const auto hidden = [](const Npc* n) {
        return n && n->asleep() && !n->activeSelf() && !n->agent() && !n->getComponent<ve::Rigidbody>();
    };
    // The player out west; the patrol's route 60 m east of it, a jeep south of that.
    const glm::vec2 playerAt(-70.0f, -60.0f), routeA(0.0f, -60.0f), routeB(60.0f, -60.0f), gangAt(30.0f, -60.0f), awayAt(40.0f, 40.0f);
    // The savanna's dirt road (from the camp west, out of the navmesh past 75 m): where things go along it.
    ve::GameObject* roadObject = scene().find("Dirt road");
    ve::Spline* roadSpline = roadObject ? roadObject->getComponent<ve::Spline>() : nullptr;
    const auto roadPath = roadSpline ? roadSpline->path() : nullptr;
    const auto along = [&](float d) { return roadPath ? roadPath->at(d).position : glm::vec3(0.0f); };
    const auto roadSide = [&](float d) { // the side towards the camp
        glm::vec3 t = along(d + 1.0f) - along(d);
        t = glm::normalize(glm::vec3(t.x, 0.0f, t.z) + glm::vec3(1e-6f, 0.0f, 0.0f));
        glm::vec3 n(-t.z, 0.0f, t.x);
        return n.z < 0.0f ? -n : n;
    };
    const auto offRoad = [&](const glm::vec3& p) { // flat metres from the centre line
        float best = 1e9f;
        for (float d = 0.0f; roadPath && d < roadPath->length(); d += 1.0f)
            best = std::min(best, glm::length(glm::vec2(p.x - along(d).x, p.z - along(d).z)));
        return best;
    };
    const auto flatTo = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); };
    // m_aiObjects: 0 the route, 1 the patrol, 2-3 its members, 4 the gang, 5 its member; then 6 the jeep, 7 the drivers, 8 the driver.

    if (m_aiPhase > 0 && m_aiPhase < 98 && !director) {
        fail("a Director");
        return;
    }
    switch (m_aiPhase) {
    case 0: {
        if (!director || !player || !nav || !nav->nearestPoint(groundAt(layout::kCamp + routeA), {3.0f, 6.0f, 3.0f}) || !roadPath ||
            roadPath->length() < 160.0f) {
            if (m_t > 30.0f) fail("a Director, a player, a navmesh and the dirt road");
            break;
        }
        float* was = m_aiDirectorWas;
        was[0] = director->sleepRange, was[1] = director->wakeRange, was[2] = director->meetRange;
        was[3] = director->walkSpeed, was[4] = director->driveSpeed, was[5] = director->quietTime;
        was[6] = director->unloadRange, was[7] = director->loadRange;
        // Small ranges, so it all fits in the navmesh round the camp; a brisk token.
        director->sleepRange = 30.0f, director->wakeRange = 20.0f, director->meetRange = 12.0f;
        director->walkSpeed = 5.0f, director->quietTime = 2.0f;
        m_aiPlayerWas = player->transform().position();
        player->setPose(groundAt(layout::kCamp + playerAt), 0.0f, 0.0f);
        m_aiObjects.clear();
        ve::GameObject& route = scene().spawn("AI far route");
        route.addComponent<ve::Spline>().setPoints({{ground(routeA)}, {ground(routeB)}});
        Route& r = route.addComponent<Route>();
        r.loop = false;
        r.pause = 1.0f;
        m_aiObjects.push_back(route.id());
        spawnSquad("AI far patrol", "militia_rifleman", 2, routeA, "AI far route");
        next(1);
        break;
    }
    case 1: { // the patrol, 70 m off, sleeps; a gang appears on its route
        Squad* patrol = squad(1);
        if (patrol && patrol->asleep() && hidden(npc(2)) && hidden(npc(3))) {
            const float st = patrol->strength();
            check("a calm squad far from the player sleeps: hidden, no navmesh agent or body, still counted",
                  st > 1.99f && patrol->members().size() == 2, fmt("strength %.2f, ", double(st)) + std::to_string(director->sleeps) + " asleep so far");
            m_aiTokenFrom = patrol->position();
            spawnSquad("AI far gang", "gang_raider", 1, gangAt, "");
            next(2);
        } else if (m_t > 10.0f) fail("a calm squad far from the player sleeps");
        break;
    }
    case 2: { // the token walks the route into the gang (asleep too): settled by strength
        Squad* patrol = squad(1);
        Npc* raider = npc(5);
        if (patrol && raider && raider->dead()) {
            const float st = patrol->strength(), moved = glm::distance(patrol->position(), m_aiTokenFrom);
            const float apart = glm::distance(raider->transform().position(), patrol->position());
            const Npc* hurt = npc(3);
            check("a sleeping squad moves along its route as a token", moved > 10.0f && patrol->asleep(), fmt("%.0f m along", double(moved)));
            check("hostile tokens that meet settle it by strength: two against one leaves sqrt(3); the loser lies dead where they met",
                  director->battles == 1 && std::abs(st - 1.732f) < 0.02f && patrol->members().size() == 2 && raider->activeSelf() && apart < 20.0f &&
                      hurt && hurt->health().current < hurt->health().max,
                  fmt("strength left %.3f, ", double(st)) + fmt("the raider dead %.0f m from the token, ", double(apart)) +
                      std::to_string(director->battles) + " battle(s)");
            // The player comes near: it wakes.
            player->setPose(patrol->position() + patrol->heading() * 12.0f, 0.0f, 0.0f);
            m_aiMark = 0.0f;
            next(3);
        } else if (m_t > 30.0f) fail("hostile tokens that meet settle it by strength");
        break;
    }
    case 3: {
        Squad* patrol = squad(1);
        Npc* lead = npc(2);
        Npc* other = npc(3);
        if (patrol && !patrol->asleep() && lead && m_aiMark == 0.0f) { // the moment it wakes
            const auto* p = dynamic_cast<const PatrolGoal*>(lead->brain().find("Patrol"));
            const int want = patrol->tokenNext(), got = p ? (p->pendingResume() >= 0 ? p->pendingResume() : p->next()) : -1;
            check("woken, its leader carries on to the waypoint its token was going to", want == got,
                  "token to waypoint " + std::to_string(want) + ", the leader to " + std::to_string(got));
            m_aiMark = 1.0f;
        }
        if (patrol && !patrol->asleep() && lead && other && m_t > 2.0f) {
            m_aiMark = 0.0f;
            const bool shown = lead->activeSelf() && other->activeSelf() && lead->agent() && other->agent() &&
                               lead->getComponent<ve::Rigidbody>() && other->getComponent<ve::Rigidbody>();
            const float gap = glm::distance(lead->transform().position(), other->transform().position());
            const std::string goal = lead->brain().currentName();
            check("a sleeping squad wakes round its token when the player comes near, and carries on",
                  shown && gap < 12.0f && lead->brain().current() != nullptr, // (often Investigate: the player is there)
                  std::string(shown ? "shown, on the navmesh" : "NOT all shown") + fmt(", %.1f m apart, ", double(gap)) + "the leader's goal " + goal);
            // Next: a driver in a jeep 7 m off the dirt road, facing along it (the player beside it,
            // so the driver stays awake to get in); its order: 52 m down the road, 3 m off it.
            m_aiRoadFrom = onNav(along(8.0f) + roadSide(8.0f) * 7.0f);
            m_aiRoadTo = onNav(along(60.0f) + roadSide(60.0f) * 3.0f);
            const glm::vec3 jeepAt3 = m_aiRoadFrom;
            const glm::vec3 jeepDir = glm::normalize(glm::vec3(along(60.0f).x - along(8.0f).x, 0.0f, along(60.0f).z - along(8.0f).z));
            player->setPose(jeepAt3 + roadSide(8.0f) * 10.0f, 0.0f, 0.0f);
            const glm::vec3 floor = groundAt({jeepAt3.x, jeepAt3.z});
            ve::GameObject* j = ve::prefab::instantiate(scene(), "prefabs/militia/jeep.prefab", floor + glm::vec3(0.0f, 0.3f, 0.0f),
                                                        glm::angleAxis(std::atan2(-jeepDir.x, -jeepDir.z), glm::vec3(0, 1, 0)));
            if (!j) {
                fail("the jeep prefab");
                break;
            }
            j->setName("AI far jeep");
            m_aiObjects.push_back(j->id());
            spawnSquad("AI far drivers", "militia_rifleman", 1, glm::vec2(jeepAt3.x, jeepAt3.z) - layout::kCamp + glm::vec2(roadSide(8.0f).x, roadSide(8.0f).z) * 4.0f, "");
            squad(7)->vehicle = "AI far jeep";
            next(4);
        } else if (m_t > 10.0f) fail("a sleeping squad wakes when the player comes near");
        break;
    }
    case 4: { // the driver gets in, is ordered east and sleeps at the wheel
        ve::GameObject* jeep = object(6);
        Squad* drivers = squad(7);
        Npc* d = npc(8);
        if (!jeep || !drivers || !d) {
            fail("the jeep and its driver");
            break;
        }
        if (!d->mounted() && m_t > 0.5f && d->enterVehicle(*jeep, true)) { // ordered down the road; the player goes away
            drivers->order(Squad::Order::Reinforce, m_aiRoadTo);
            player->setPose(groundAt(layout::kCamp + awayAt), 0.0f, 0.0f);
            m_aiSeenRoad.clear();
            m_aiOffRoad = 0.0f;
        }
        if (drivers->asleep()) {
            check("a squad at the wheel sleeps riding: the jeep hidden with it", drivers->riding() && !jeep->activeSelf() && d->mounted(),
                  std::string(drivers->riding() ? "riding" : "NOT riding") + (jeep->activeSelf() ? ", the jeep shown" : ", the jeep hidden"));
            m_aiTokenFrom = drivers->position();
            next(5);
        } else if (m_t > 10.0f) fail("a squad at the wheel sleeps");
        break;
    }
    case 5: { // it drives off-screen to its order (8 m/s), then the player comes near
        ve::GameObject* jeep = object(6);
        Squad* drivers = squad(7);
        Npc* d = npc(8);
        if (!jeep || !drivers || !d) {
            fail("the jeep and its driver");
            break;
        }
        if (drivers->asleep() && !drivers->tokenRoad().empty()) m_aiSeenRoad = drivers->tokenRoad();
        if (drivers->asleep() && flatTo(drivers->position(), m_aiTokenFrom) > 12.0f && flatTo(drivers->position(), m_aiRoadTo) > 12.0f)
            m_aiOffRoad = std::max(m_aiOffRoad, offRoad(drivers->position()));
        if (drivers->asleep() && drivers->currentOrder() == Squad::Order::None) {
            const float moved = glm::distance(drivers->position(), m_aiTokenFrom);
            const float jeepOff = glm::length(glm::vec2(jeep->transform().position().x - drivers->position().x,
                                                        jeep->transform().position().z - drivers->position().z));
            check("a riding token drives to its order's point, its hidden jeep along with it", moved > 30.0f && m_t < 12.0f && jeepOff < 1.0f,
                  fmt("%.0f m in ", double(moved)) + fmt("%.1f s; the jeep ", double(m_t)) + fmt("%.1f m from the token", double(jeepOff)));
            check("a riding token keeps to the road between", m_aiSeenRoad == "Dirt road" && m_aiOffRoad < 4.0f,
                  "by " + (m_aiSeenRoad.empty() ? std::string("no road") : m_aiSeenRoad) + fmt(", at most %.1f m off its centre line", double(m_aiOffRoad)));
            player->setPose(drivers->position() + glm::vec3(0.0f, 0.0f, 15.0f), 0.0f, 0.0f);
            next(6);
        } else if (m_t > 20.0f) fail("a riding token drives to its order's point");
        break;
    }
    case 6: {
        ve::GameObject* jeep = object(6);
        Squad* drivers = squad(7);
        Npc* d = npc(8);
        if (jeep && drivers && d && !drivers->asleep()) { // checked as it wakes: at its post, it may get out after
            const glm::vec3 up = jeep->transform().rotation() * glm::vec3(0, 1, 0);
            check("it wakes at the wheel of its jeep, where the token got to, upright",
                  jeep->activeSelf() && d->activeSelf() && d->driving() && d->vehicleObject() == jeep && up.y > 0.9f &&
                      flatTo(jeep->transform().position(), m_aiRoadTo) < 6.0f,
                  std::string(d->driving() ? "at the wheel" : "NOT at the wheel") + fmt(", the jeep %.1f m from the order's point", double(flatTo(jeep->transform().position(), m_aiRoadTo))) +
                      fmt(", up %.2f", double(up.y)));
            // The driver goes (the jeep is free and nobody's), and a squad of two on foot stands by it.
            d->exitVehicle();
            drivers->destroy();
            d->destroy();
            const glm::vec3 side = glm::vec3(jeep->transform().worldMatrix()[0]);
            const glm::vec3 by = onNav(jeep->transform().position() + side * 6.0f);
            spawnSquad("AI far walkers", "militia_rifleman", 2, glm::vec2(by.x, by.z) - layout::kCamp, "");
            player->setPose(by + side * 10.0f, 0.0f, 0.0f);
            next(7);
        } else if (m_t > 10.0f) fail("it wakes at the wheel of its jeep");
        break;
    }
    case 7: { // sent back up the road (52 m, long enough to drive) and left alone: it takes the jeep off-screen
        ve::GameObject* jeep = object(6);
        Squad* walkers = squad(9);
        Npc* a = npc(10);
        Npc* b = npc(11);
        if (!jeep || !walkers || !a || !b) {
            fail("the walkers and the jeep");
            break;
        }
        if (walkers->currentOrder() == Squad::Order::None && walkers->boardings == 0 && m_t > 1.0f && m_t < 2.0f) {
            walkers->order(Squad::Order::Reinforce, m_aiRoadFrom);
            player->setPose(groundAt(layout::kCamp + awayAt), 0.0f, 0.0f);
        }
        if (walkers->asleep() && walkers->riding()) {
            check("a sleeping squad on foot with a long trip walks to a free jeep near and takes it", walkers->boardings == 1 &&
                  !jeep->activeSelf() && a->driving() && b->mounted() && a->vehicleObject() == jeep,
                  std::string(a->driving() ? "the leader at the wheel" : "the leader NOT at the wheel") + (b->mounted() ? ", the other aboard" : ", the other NOT aboard"));
            director->unloadRange = 60.0f, director->loadRange = 45.0f;
            next(8);
        } else if (m_t > 25.0f) fail("a sleeping squad on foot takes a jeep off-screen");
        break;
    }
    case 8: { // further than unloadRange: its members are unloaded; then nearer: loaded again
        ve::GameObject* jeep = object(6);
        Squad* walkers = squad(9);
        const auto gone = [&](size_t i) {
            const ve::GameObject* g = object(i);
            return !g || g->isDestroyed();
        };
        if (walkers && walkers->unloaded()) {
            const DriveSeat* seat = jeep ? jeep->getComponent<DriveSeat>() : nullptr;
            check("far beyond the streaming range a sleeping squad's members are unloaded, the squad kept as a token",
                  gone(10) && gone(11) && walkers->count() == 2 && std::abs(walkers->strength() - 2.0f) < 0.01f && seat && !seat->occupied() &&
                      !jeep->activeSelf() && walkers->riding(),
                  std::to_string(walkers->count()) + fmt(" members in records, strength %.2f", double(walkers->strength())) +
                      (seat && !seat->occupied() ? ", the jeep's seats free" : ", the jeep's seats NOT free"));
            director->unloadRange = 500.0f, director->loadRange = 400.0f;
            next(9);
        } else if (m_t > 10.0f) fail("a far sleeping squad is unloaded");
        break;
    }
    case 9: {
        Squad* walkers = squad(9);
        Npc* a = npc(10);
        Npc* b = npc(11);
        if (walkers && !walkers->unloaded() && m_t > 0.3f) {
            check("back within the streaming range its members are loaded again: same ids, asleep, in their seats",
                  a && b && a->asleep() && b->asleep() && !a->activeSelf() && a->driving() && b->mounted() && walkers->asleep(),
                  std::string(a && b ? "both back" : "NOT both back") + (a && a->driving() ? ", the leader at the wheel" : ""));
            player->setPose(walkers->position() + glm::vec3(0.0f, 0.0f, 12.0f), 0.0f, 0.0f);
            next(10);
        } else if (m_t > 10.0f) fail("an unloaded squad is loaded again");
        break;
    }
    case 10: {
        ve::GameObject* jeep = object(6);
        Squad* walkers = squad(9);
        Npc* a = npc(10);
        if (walkers && !walkers->asleep() && a) {
            check("and wakes at the wheel of the jeep", a->activeSelf() && a->driving() && jeep && jeep->activeSelf() && a->agent() == nullptr,
                  std::string(a->driving() ? "at the wheel" : "NOT at the wheel") + (jeep && jeep->activeSelf() ? ", the jeep shown" : ", the jeep hidden"));
            // A reserve that goes home: near the camp, the player with it.
            const glm::vec3 home = ground(glm::vec2(10.0f, -20.0f));
            spawnSquad("AI far reserve", "militia_rifleman", 1, glm::vec2(10.0f, -20.0f), "");
            squad(12)->reserve = true;
            squad(12)->holdTime = 3.0f;
            player->setPose(home + glm::vec3(8.0f, 0.0f, 8.0f), 0.0f, 0.0f);
            m_aiTokenFrom = home;
            next(11);
        } else if (m_t > 10.0f) fail("the loaded squad wakes");
        break;
    }
    case 11: { // sent 20 m off, it holds there (3 s of quiet), then walks home
        Squad* res = squad(12);
        Npc* r = npc(13);
        if (!res || !r) {
            fail("the reserve");
            break;
        }
        if (m_t > 1.0f && res->returns == 0 && res->currentOrder() == Squad::Order::None && flatTo(res->post(), res->home()) < 1.0f) res->order(Squad::Order::Reinforce, onNav(m_aiTokenFrom + glm::vec3(20.0f, 0.0f, 0.0f)));
        if (res->returns == 1 && flatTo(r->transform().position(), res->home()) < 3.0f) {
            check("a reserve holds where it was sent until it has been quiet a while, then goes home", flatTo(res->home(), m_aiTokenFrom) < 3.0f,
                  fmt("home again after %.0f s", double(m_t)));
            spawnSquad("AI far scouts", "militia_rifleman", 1, glm::vec2(0.0f, -10.0f), "");
            next(12);
        } else if (m_t > 60.0f) fail("a reserve goes home after its order");
        break;
    }
    case 12: { // a scout sent off the navmesh (the road 150 m out) doesn't wake there, even with the player beside it
        Squad* sc = squad(14);
        if (!sc) {
            fail("the scout");
            break;
        }
        if (m_t > 1.0f && !sc->asleep() && sc->currentOrder() == Squad::Order::None) {
            sc->order(Squad::Order::Reinforce, along(150.0f));
            player->setPose(groundAt(layout::kCamp + awayAt), 0.0f, 0.0f);
        }
        if (sc->asleep() && sc->currentOrder() == Squad::Order::None && m_t > 2.0f) {
            if (m_aiMark <= 0.0f) m_aiMark = m_t;
            player->setPose(sc->position() + glm::vec3(8.0f, 0.0f, 0.0f), 0.0f, 0.0f);
            if (m_t - m_aiMark > 3.0f) {
                check("off the navmesh a sleeping squad doesn't wake, even with the player beside it", sc->asleep() && !sc->canWake(),
                      fmt("its token %.0f m along the road", double(150.0f)));
                sc->order(Squad::Order::Reinforce, onNav(along(40.0f)));
                m_aiMark = 0.0f;
                next(13);
            }
        } else if (m_t > 60.0f) fail("a scout goes off the navmesh");
        break;
    }
    case 13: { // ordered back, the player with it: it wakes once its token is on the navmesh
        Squad* sc = squad(14);
        Npc* s1 = npc(15);
        if (sc && sc->asleep()) player->setPose(sc->position() + glm::vec3(8.0f, 0.0f, 0.0f), 0.0f, 0.0f);
        if (sc && s1 && !sc->asleep()) {
            const auto on = nav->nearestPoint(s1->transform().position(), {0.5f, 2.0f, 0.5f});
            check("and wakes once its token is back on the navmesh", on && s1->agent() != nullptr,
                  on ? "standing on the navmesh" : "NOT on the navmesh");
            next(98);
        } else if (m_t > 60.0f) fail("the scout wakes back on the navmesh");
        break;
    }
    case 98:
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) {
                if (auto* n = dynamic_cast<Npc*>(g); n && n->mounted()) n->exitVehicle();
                g->destroy();
            }
        m_aiObjects.clear();
        if (director) {
            const float* was = m_aiDirectorWas;
            director->sleepRange = was[0], director->wakeRange = was[1], director->meetRange = was[2];
            director->walkSpeed = was[3], director->driveSpeed = was[4], director->quietTime = was[5];
            director->unloadRange = was[6], director->loadRange = was[7];
        }
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 98;
        break;
    }
}

// --- Step 98: squad tactics ---------------------------------------------------------------
// Suppression and suppressing fire, falling back and regrouping, calling for help to the
// squad's own position, civilians and badly hurt loners running away (docs/19-npc-architecture.md).
void AutoTest::tacticsStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("tactics: " + name, ok, detail); };
    Player* player = localPlayer(scene());
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    const auto onNav = [&](glm::vec3 p) { return nav ? nav->nearestPoint(p, {4.0f, 8.0f, 4.0f}).value_or(p) : p; };
    const auto ground = [&](glm::vec2 offset) { return onNav(groundAt(layout::kCamp + offset)); };
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    const auto npc = [&](size_t i) { return dynamic_cast<Npc*>(object(i)); };
    const auto squad = [&](size_t i) { return dynamic_cast<Squad*>(object(i)); };
    const auto flatTo = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); };
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)");
        m_aiPhase = 98;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto spawnSquad = [&](const std::string& name, const std::string& archetype, int count, glm::vec2 at) -> Squad& {
        Squad& sq = scene().spawn<Squad>();
        sq.setName(name);
        m_aiObjects.push_back(sq.id());
        for (int i = 0; i < count; ++i) {
            Npc& n = scene().spawn<Npc>();
            n.setName(name + " " + std::to_string(i));
            n.archetype = archetype;
            n.squad = name;
            n.seed = 120 + int(m_aiObjects.size());
            n.transform().setPosition(ground(at + glm::vec2(2.5f * float(i), 1.5f * float(i % 2))));
            m_aiObjects.push_back(n.id());
        }
        return sq;
    };
    const auto spawnLone = [&](const std::string& name, const std::string& archetype, glm::vec2 at) -> Npc& {
        Npc& n = scene().spawn<Npc>();
        n.setName(name);
        n.archetype = archetype;
        n.seed = 120 + int(m_aiObjects.size());
        n.transform().setPosition(ground(at));
        m_aiObjects.push_back(n.id());
        return n;
    };
    const auto dummy = [](Npc* n) { // can't see, fire or die: something to shoot at
        if (!n) return;
        n->perception().enabled = false;
        if (n->weapon()) n->weapon()->enabled = false;
        if (n->health().max < 5000.0f) n->health().max = 5000.0f;
        n->health().current = n->health().max;
        if (auto* f = dynamic_cast<FleeGoal*>(n->brain().find("Flee"))) f->woundedBelow = 0.0f;
    };
    const auto engage = [](Npc* n) { return n ? dynamic_cast<EngageGoal*>(n->brain().find("Engage")) : nullptr; };
    const auto goalOf = [](Npc* n) { return std::string(n ? n->brain().currentName() : "none"); };
    // m_aiObjects: 0 the squad, 1-3 its members, 4 the target (phases 1-2); then 5 the post, 6 the
    // reserve, 7 its member, 8 the squad, 9-12 its members, 13-15 the gang (phases 3-5); then 16 a
    // villager, 17 a raider, 18 another villager, 19 a wounded militiaman, 20 a raider (phases 6-8).

    switch (m_aiPhase) {
    case 0: {
        if (!player || !nav || !nav->nearestPoint(groundAt(layout::kCamp + glm::vec2(0.0f, -20.0f)), {3.0f, 6.0f, 3.0f})) {
            if (m_t > 30.0f) fail("a player and a navmesh at the camp");
            break;
        }
        m_aiObjects.clear();
        m_aiPlayerWas = player->transform().position();
        player->setPose(groundAt(layout::kCamp + glm::vec2(-90.0f, 90.0f)), 0.0f, 0.0f); // (out of everyone's sight)
        spawnSquad("AI tac squad", "militia_rifleman", 3, glm::vec2(-3.0f, -20.0f));
        dummy(&spawnLone("AI tac target", "gang_raider", glm::vec2(0.0f, -45.0f))); // (ahead: NPCs start facing -Z)
        next(1);
        break;
    }
    case 1: { // three riflemen fire at a raider in the open (it can't fire back): it is pinned down
        Npc* target = npc(4);
        dummy(target);
        if (target && target->pinnedDown >= 1) {
            check("rounds flying past a target pin it down (two rifles do it)", true, fmt("after %.1f s", double(m_t)));
            // It ducks out of sight (nobody can see it now).
            if (auto* p = target->getComponent<Perceivable>()) p->visibility = 0.0f;
            for (int i = 0; i < 3; ++i) m_aiDistances[i] = npc(1 + size_t(i)) ? flatTo(npc(1 + size_t(i))->transform().position(), target->transform().position()) : 0.0f;
            next(2);
        } else if (m_t > 25.0f) fail("the squad's fire pins the target down");
        break;
    }
    case 2: { // out of sight: a member with a token fires at where it went, another closes in
        Npc* target = npc(4);
        dummy(target);
        if (!target) {
            fail("the target");
            break;
        }
        int suppressing = 0;
        float closed = 0.0f;
        for (int i = 0; i < 3; ++i)
            if (Npc* n = npc(1 + size_t(i))) {
                if (EngageGoal* e = engage(n); e && e->suppressShots > 0) ++suppressing;
                closed = std::max(closed, m_aiDistances[i] - flatTo(n->transform().position(), target->transform().position()));
            }
        if ((suppressing > 0 && closed > 3.0f) || m_t > 6.0f) {
            check("when it ducks out of sight, a member keeps firing at where it went (suppressing fire) while another closes in",
                  suppressing > 0 && closed > 3.0f, std::to_string(suppressing) + fmt(" suppressing, one closed in %.1f m", double(closed)));
            for (int i = 0; i < 5; ++i)
                if (ve::GameObject* g = object(size_t(i))) g->destroy();
            // Next: a militia post with a reserve, a squad of four 45 m off, and three raiders 30 m ahead of the squad.
            Site& st = scene().spawn<Site>();
            st.setName("AI tac post");
            st.faction = "ridge_volunteers";
            st.squads = "AI tac reserve";
            st.transform().setPosition(ground(glm::vec2(-40.0f, -40.0f)));
            m_aiObjects.push_back(st.id());
            Squad& reserve = spawnSquad("AI tac reserve", "militia_rifleman", 1, glm::vec2(-40.0f, -40.0f));
            reserve.reserve = true;
            Squad& sq = spawnSquad("AI tac patrol", "militia_rifleman", 4, glm::vec2(-6.0f, 5.0f));
            sq.retreatDistance = 30.0f;
            for (int i = 0; i < 3; ++i) dummy(&spawnLone("AI tac gang " + std::to_string(i), "gang_raider", glm::vec2(-6.0f + 4.0f * float(i), -25.0f)));
            next(3);
        }
        break;
    }
    case 3: { // the patrol fights; two of the four fall: outnumbered, it calls for help and falls back
        Squad* sq = squad(8);
        Squad* reserve = squad(6);
        for (size_t i = 13; i <= 15; ++i) dummy(npc(i));
        if (!sq || !reserve) {
            fail("the patrol and the reserve");
            break;
        }
        bool fighting = false;
        for (size_t i = 9; i <= 12; ++i) fighting |= goalOf(npc(i)) == "Engage";
        if (fighting && m_aiMark == 0.0f && m_t > 2.0f) {
            for (size_t i = 11; i <= 12; ++i)
                if (Npc* n = npc(i)) n->health().damage(n->health().current + 1.0f, m_aiObjects[13], n->transform().position());
            m_aiMark = 1.0f;
        }
        if (sq->retreating()) {
            const bool help = sq->calls == 1 && reserve->currentOrder() == Squad::Order::Reinforce &&
                              flatTo(reserve->orderTarget(), sq->position()) < 12.0f;
            check("two of four down and outnumbered, the patrol calls its post for help to where it is: the reserve is sent there", help,
                  std::to_string(sq->calls) + " call(s); the reserve " +
                      (reserve->currentOrder() == Squad::Order::Reinforce ? fmt("sent %.0f m from the patrol", double(flatTo(reserve->orderTarget(), sq->position())))
                                                                         : std::string("NOT sent")));
            glm::vec3 c;
            sq->threatsKnown(c);
            m_aiTokenFrom = c;
            m_aiRoadFrom = sq->position();
            for (int i = 0; i < 2; ++i) m_aiShots[i] = npc(9 + size_t(i)) ? npc(9 + size_t(i))->weapon()->shotsFired : 0;
            m_aiMark = 0.0f;
            next(4);
        } else if (m_t > 30.0f) fail(std::string("the patrol falls back (") + (fighting ? "fighting" : "NOT fighting") + ")");
        break;
    }
    case 4: { // falling back: the two run (Retreat), don't fire, and regroup away from the raiders
        Squad* sq = squad(8);
        for (size_t i = 13; i <= 15; ++i) dummy(npc(i));
        Npc* a = npc(9);
        Npc* b = npc(10);
        if (!sq || !a || !b) {
            fail("the patrol's two");
            break;
        }
        if (sq->retreating()) {
            if (goalOf(a) == "Retreat" || goalOf(b) == "Retreat") m_aiMark = 1.0f;
            if (a->weapon()->shotsFired > m_aiShots[0] || b->weapon()->shotsFired > m_aiShots[1]) m_aiShots[2] = 1;
        }
        if (sq->regroups == 1) {
            const glm::vec3 at = sq->regroupPoint();
            const float further = flatTo(at, m_aiTokenFrom) - flatTo(m_aiRoadFrom, m_aiTokenFrom);
            check("it falls back (running, holding fire) and regroups further from the raiders",
                  m_aiMark == 1.0f && m_aiShots[2] == 0 && further > 15.0f && flatTo(a->transform().position(), at) < 9.0f &&
                      flatTo(b->transform().position(), at) < 9.0f,
                  std::string(m_aiMark == 1.0f ? "ran" : "did NOT run") + (m_aiShots[2] ? ", FIRED" : ", held fire") +
                      fmt(", the regroup point %.0f m further from them", double(further)) + fmt(" after %.0f s", double(m_t)));
            m_aiMark = 0.0f;
            for (size_t i = 0; i < m_aiObjects.size(); ++i)
                if (ve::GameObject* g = object(i)) g->destroy();
            m_aiObjects.clear();
            // Next (numbered afresh): a villager, a raider 20 m ahead of it (it can't see or fire).
            Npc& v = spawnLone("AI tac villager", "villager", glm::vec2(10.0f, -30.0f));
            spawnLone("AI tac raider", "gang_raider", glm::vec2(10.0f, -50.0f));
            m_aiRoadFrom = v.transform().position();
            next(5);
        } else if (m_t > 40.0f) fail("the patrol regroups");
        break;
    }
    case 5: { // the villager sees an armed enemy: it runs
        Npc* v = npc(0);
        Npc* r = npc(1);
        dummy(r);
        if (!v || !r) {
            fail("the villager and the raider");
            break;
        }
        if (m_t < 0.5f) v->face(r->transform().position(), 1.0f);
        auto* flee = dynamic_cast<FleeGoal*>(v->brain().find("Flee"));
        const float away = flatTo(v->transform().position(), r->transform().position()) - flatTo(m_aiRoadFrom, r->transform().position());
        if (flee && flee->fled >= 1 && away > 15.0f) {
            check("a villager who sees an armed enemy runs from it", goalOf(v) == "Flee", fmt("%.0f m further off", double(away)) + fmt(" after %.0f s", double(m_t)));
            r->destroy();
            // Another villager, a shot fired 25 m off.
            Npc& v2 = spawnLone("AI tac villager 2", "villager", glm::vec2(-30.0f, 0.0f));
            m_aiRoadFrom = v2.transform().position();
            m_aiRoadTo = ground(glm::vec2(-30.0f, 25.0f));
            next(6);
        } else if (m_t > 20.0f) fail("the villager runs from the raider (" + goalOf(v) + fmt(", %.0f m further off)", double(away)));
        break;
    }
    case 6: {
        Npc* v2 = npc(2);
        if (!v2) {
            fail("the second villager");
            break;
        }
        if (m_aiMark == 0.0f && m_t > 1.0f) {
            // Birds circling over the spot, which the shot puts to flight.
            auto& birds = scene().spawn<ve::Flock>();
            birds.setName("AI tac birds");
            birds.transform().setPosition(m_aiRoadTo + glm::vec3(0.0f, 20.0f, 0.0f));
            birds.habitat = ve::FlockHabitat::Air;
            birds.count = 5;
            birds.fleeDistance = 0.0f;
            birds.update(0.02f);
            const auto afraid = [&] {
                float most = 0.0f;
                for (const ve::Boid& b : birds.simulation().boids()) most = std::max(most, b.fear);
                return most;
            };
            const float before = afraid();
            Perception::emitSound(scene(), {m_aiRoadTo + glm::vec3(0.0f, 1.4f, 0.0f), kGunshotRange, 0, true});
            check("a shot puts the birds near it to flight", birds.simulation().boids().size() == 5 && before == 0.0f && afraid() > 0.5f,
                  fmt("fear %.2f", double(before)) + fmt(" -> %.2f", double(afraid())));
            birds.destroy();
            m_aiMark = 1.0f;
        }
        auto* flee = dynamic_cast<FleeGoal*>(v2->brain().find("Flee"));
        const float away = flatTo(v2->transform().position(), m_aiRoadTo) - flatTo(m_aiRoadFrom, m_aiRoadTo);
        if (flee && flee->fled >= 1 && away > 15.0f) {
            check("a villager who hears a shot nearby runs from it", true, fmt("%.0f m further off", double(away)) + fmt(" after %.0f s", double(m_t)));
            m_aiMark = 0.0f;
            // A militiaman on his own, badly hurt, with a raider in sight (it can't see or fire).
            Npc& w = spawnLone("AI tac wounded", "militia_rifleman", glm::vec2(30.0f, -30.0f));
            spawnLone("AI tac raider 2", "gang_raider", glm::vec2(30.0f, -55.0f));
            m_aiRoadFrom = w.transform().position();
            next(7);
        } else if (m_t > 20.0f) fail("the villager runs from the shot (" + goalOf(v2) + fmt(", %.0f m further off)", double(away)));
        break;
    }
    case 7: {
        Npc* w = npc(3);
        Npc* r = npc(4);
        dummy(r);
        if (!w || !r) {
            fail("the wounded militiaman and the raider");
            break;
        }
        if (m_t < 0.5f) {
            w->face(r->transform().position(), 1.0f);
            w->health().current = 0.2f * w->health().max;
        }
        auto* flee = dynamic_cast<FleeGoal*>(w->brain().find("Flee"));
        const float away = flatTo(w->transform().position(), r->transform().position()) - flatTo(m_aiRoadFrom, r->transform().position());
        if (flee && flee->fled >= 1 && away > 15.0f) {
            check("a militiaman on his own and badly hurt runs from the enemy rather than fight", true, fmt("%.0f m further off", double(away)));
            next(98);
        } else if (m_t > 20.0f) fail("the wounded militiaman runs (" + goalOf(w) + fmt(", %.0f m further off)", double(away)));
        break;
    }
    case 98:
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) {
                if (auto* n = dynamic_cast<Npc*>(g); n && n->mounted()) n->exitVehicle();
                g->destroy();
            }
        m_aiObjects.clear();
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_aiMark = 0.0f;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 99;
        break;
    default:
        break;
    }
}

void AutoTest::roadsStep()
{
    const auto check = [](const std::string& name, bool ok, const std::string& detail = {}) { AutoTest::check("roads: " + name, ok, detail); };
    Player* player = localPlayer(scene());
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    const auto onNav = [&](glm::vec3 p) { return nav ? nav->nearestPoint(p, {4.0f, 8.0f, 4.0f}).value_or(p) : p; };
    const auto object = [&](size_t i) { return i < m_aiObjects.size() ? scene().findById(m_aiObjects[i]) : nullptr; };
    const auto npc = [&](size_t i) { return dynamic_cast<Npc*>(object(i)); };
    const auto fail = [&](const std::string& what) {
        check(what, false, "timed out (" + std::to_string(int(m_t)) + " s)");
        m_aiPhase = 98;
    };
    const auto next = [&](int phase) {
        m_aiPhase = phase;
        m_t = 0.0f;
    };
    const auto flatTo = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); };
    ve::GameObject* road = scene().find("Dirt road");
    const auto path = road && road->getComponent<ve::Spline>() ? road->getComponent<ve::Spline>()->path() : nullptr;
    const auto along = [&](float d) { return path->at(d).position; };
    const auto offRoad = [&](const glm::vec3& p) { // flat metres from the dirt road's centre line
        float best = 1e9f;
        for (float s = 0.0f; s < path->length(); s += 0.5f)
            best = std::min(best, glm::length(glm::vec2(p.x - along(s).x, p.z - along(s).z)));
        return best;
    };
    // A jeep at `at` facing `dir` and a squad of one with it and a vehicle route there and back:
    // first `ahead` (a little way on), then `behind` (back the way it faces from). Returns false
    // if the prefab won't load.
    const auto jeepPatrol = [&](const std::string& name, const glm::vec3& at, const glm::vec3& dir, const glm::vec3& ahead, const glm::vec3& behind) {
        ve::GameObject* j = ve::prefab::instantiate(scene(), "prefabs/militia/jeep.prefab", groundAt({at.x, at.z}) + glm::vec3(0.0f, 0.3f, 0.0f),
                                                    glm::angleAxis(std::atan2(-dir.x, -dir.z), glm::vec3(0, 1, 0)));
        if (!j) return false;
        j->setName(name + " jeep");
        m_aiObjects.push_back(j->id());
        ve::GameObject& route = scene().spawn(name + " route");
        route.addComponent<ve::Spline>().setPoints({{ahead}, {behind}});
        Route& r = route.addComponent<Route>();
        r.mode = Route::Mode::Vehicle;
        r.loop = false;
        r.pause = 1.0f;
        m_aiObjects.push_back(route.id());
        Squad& sq = scene().spawn<Squad>();
        sq.setName(name);
        sq.route = name + " route";
        sq.vehicle = name + " jeep";
        m_aiObjects.push_back(sq.id());
        Npc& d = scene().spawn<Npc>();
        d.setName(name + " driver");
        d.archetype = "militia_rifleman";
        d.squad = name;
        d.seed = 61;
        d.transform().setPosition(onNav(at + glm::vec3(dir.z, 0.0f, -dir.x) * 3.0f));
        d.perception().enabled = false; // (nothing to look into: just the driving)
        m_aiObjects.push_back(d.id());
        m_aiRoadTo = behind;
        m_aiMark = 0.0f;
        return true;
    };
    // The patrol's driver has turned round and come back to the waypoint behind (or given up).
    const auto backAgain = [&](Npc* d) {
        ve::GameObject* j = object(0);
        return d && j && d->driving() && glm::length(glm::vec2(j->transform().position().x - m_aiRoadTo.x, j->transform().position().z - m_aiRoadTo.z)) < 8.0f;
    };
    const auto ground = [&](glm::vec2 offset) { return onNav(groundAt(layout::kCamp + offset)); };
    const auto squadAt = [&](size_t i) { return dynamic_cast<Squad*>(object(i)); };
    const auto spawnSquad = [&](const std::string& name, const std::string& archetype, int count, glm::vec2 at) -> Squad& {
        Squad& sq = scene().spawn<Squad>();
        sq.setName(name);
        m_aiObjects.push_back(sq.id());
        for (int i = 0; i < count; ++i) {
            Npc& n = scene().spawn<Npc>();
            n.setName(name + " " + std::to_string(i));
            n.archetype = archetype;
            n.squad = name;
            n.seed = 150 + int(m_aiObjects.size());
            n.transform().setPosition(ground(at + glm::vec2(2.5f * float(i), 1.5f * float(i % 2))));
            m_aiObjects.push_back(n.id());
        }
        return sq;
    };
    const auto clearObjects = [&] {
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) {
                if (auto* n = dynamic_cast<Npc*>(g); n && n->mounted()) n->exitVehicle();
                g->destroy();
            }
        m_aiObjects.clear();
    };
    // m_aiObjects: 0 the jeep, 1 the route, 2 the squad, 3 the driver (phases 1, then 2); then
    // 0 the site, 1 its garrison, 2 its guard, 3 the raiders, 4-5 them (phases 3-4); then 0 a foot
    // route, 1 its squad, 2 the walker (phase 5-6); then the jeep patrol again and 4 a rifleman (7-8).

    switch (m_aiPhase) {
    case 0: { // the road network: roads that meet, the shortest way over them
        RoadNetwork net;
        net.add("A", {{0, 0, 0}, {100, 0, 0}}, 4.0f);          // west to east
        net.add("B", {{50, 0, 2}, {50, 0, 80}}, 4.0f);         // north from A's middle (a T)
        net.add("E", {{20, 0, -30}, {20, 0, 30}}, 4.0f);       // across A (an X)
        net.add("Far", {{200, 0, 200}, {260, 0, 200}}, 4.0f);  // on its own
        net.link();
        const auto t = net.route({5, 0, 3}, {52, 0, 75}, 25.0f);
        float worst = 0.0f; // how far its points stray from the centre lines
        if (t)
            for (const glm::vec3& p : t->points) worst = std::max(worst, net.nearest(p, 100.0f)->off);
        check("roads meet at a T and at an X (and not where they don't)", net.junctions().size() == 2,
              std::to_string(net.junctions().size()) + " junction(s)");
        check("a trip goes along one road and turns up the next, on the centre lines",
              t && t->names == "A > B" && std::abs(t->length - 118.0f) < 4.0f && worst < 0.2f,
              t ? t->names + fmt(", %.0f m, points within %.2f m of a centre line", double(t->length), double(worst)) : std::string("none"));
        const auto x = net.route({18, 0, 28}, {50, 0, 78}, 25.0f);
        check("across the X: down one road, along the second, up the third", x && x->names == "E > A > B",
              x ? x->names + fmt(", %.0f m", double(x->length)) : std::string("none"));
        check("no trip to a road that joins none", !net.route({5, 0, 3}, {230, 0, 203}, 25.0f).has_value());
        const RoadNetwork here = RoadNetwork::gather(scene(), kRoadWidth);
        std::string names;
        for (const auto& r : here.roads()) names += (names.empty() ? "" : ", ") + r.name;
        check("the savanna's roads and tracks (2.5 m wide or more; not footpaths)", here.roads().size() >= 2 && names.find("Footpath") == std::string::npos,
              names + "; " + std::to_string(here.junctions().size()) + " junction(s)");
        if (!path || path->length() < 120.0f || !player || !nav) {
            check("a dirt road, a player and a navmesh", false);
            m_aiPhase = 98;
            break;
        }
        m_aiObjects.clear();
        m_aiPlayerWas = player->transform().position();
        // On the dirt road, facing along it; its route: 8 m on, then 46 m back.
        const glm::vec3 a = along(70.0f), b = along(72.0f);
        const glm::vec3 dir = glm::normalize(glm::vec3(b.x - a.x, 0.0f, b.z - a.z));
        if (!jeepPatrol("AI turning", a, dir, onNav(along(78.0f)), onNav(along(32.0f)))) {
            check("the jeep prefab", false);
            m_aiPhase = 98;
            break;
        }
        next(1);
        break;
    }
    case 1: { // at the end of its leg the patrol turns round in three points without leaving the road (5 m wide)
        Npc* d = npc(3);
        if (object(0)) m_aiMark = std::max(m_aiMark, offRoad(object(0)->transform().position()));
        if (!backAgain(d) && m_t < 90.0f) break;
        const int turns = d ? d->driver().threePointTurns : 0;
        check("a road patrol turns round on a 5 m road in three points, its wheels on the verge at most",
              backAgain(d) && turns >= 1 && m_aiMark < 4.6f,
              std::to_string(turns) + " three-point turn(s), " + fmt("at most %.1f m off the centre line, ", double(m_aiMark)) +
                  (backAgain(d) ? "back" : "NOT back") + fmt(" after %.0f s", double(m_t)));
        if (d && d->mounted()) d->exitVehicle();
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) g->destroy();
        m_aiObjects.clear();
        // Off the road, in the open: room for a U-turn. The spot 25-45 m off it with the most vehicle navmesh round it.
        ve::NavMeshSurface* car = ve::NavMeshSurface::find(scene(), kVehicleClearance);
        const glm::vec3 a = along(60.0f);
        glm::vec3 open = a, dir(0.0f, 0.0f, -1.0f);
        int best = -1;
        for (int i = 0; i < 24; ++i) {
            const float ang = float(i) * 0.2617994f, dist = 25.0f + float(i % 3) * 10.0f;
            const glm::vec3 c = onNav(a + glm::vec3(std::cos(ang), 0.0f, std::sin(ang)) * dist);
            if (offRoad(c) < 18.0f) continue;
            int room = 0;
            for (int k = 0; k < 16; ++k)
                room += car->nearestPoint(c + glm::vec3(std::cos(float(k) * 0.3927f), 0.0f, std::sin(float(k) * 0.3927f)) * 9.0f, {0.5f, 4.0f, 0.5f}) ? 1 : 0;
            if (room > best) best = room, open = c, dir = glm::normalize(glm::vec3(-std::sin(ang), 0.0f, std::cos(ang)));
        }
        if (!jeepPatrol("AI open", open, dir, onNav(open + dir * 8.0f), onNav(open - dir * 30.0f))) {
            fail("the jeep prefab");
            break;
        }
        next(2);
        break;
    }
    case 2: { // in the open it turns round in one arc
        Npc* d = npc(3);
        if (!backAgain(d) && m_t < 60.0f) break;
        const int turns = d ? d->driver().threePointTurns : -1;
        check("in the open a patrol turns round in one arc (room for it on the vehicles' navmesh)", backAgain(d) && turns == 0,
              std::to_string(turns) + " three-point turn(s), " + (backAgain(d) ? "back" : "NOT back") + fmt(" after %.0f s", double(m_t)));
        clearObjects();
        // A militia post held by one guard (it can't fire back), and two raiders ordered to take it.
        player->setPose(groundAt(layout::kCamp + glm::vec2(-90.0f, 90.0f)), 0.0f, 0.0f); // (out of everyone's sight)
        Site& st = scene().spawn<Site>();
        st.setName("AI small post");
        st.faction = "ridge_volunteers";
        st.squads = "AI post guard";
        st.radius = 15.0f;
        st.captureTime = 3.0f;
        st.helpRange = 0.0f;
        st.transform().setPosition(ground(glm::vec2(-40.0f, -40.0f)));
        m_aiObjects.push_back(st.id());
        spawnSquad("AI post guard", "militia_rifleman", 1, glm::vec2(-40.0f, -42.0f));
        spawnSquad("AI takers", "gang_raider", 2, glm::vec2(-40.0f, -10.0f)).order(Squad::Order::Assault, st.transform().position());
        next(3);
        break;
    }
    case 3: { // the raiders kill the guard and hold the ground: the post is theirs
        auto* st = dynamic_cast<Site*>(object(0));
        if (Npc* guard = npc(2)) {
            if (guard->weapon()) guard->weapon()->enabled = false;
            guard->health().max = std::min(guard->health().max, 30.0f);
            guard->health().current = std::min(guard->health().current, guard->health().max);
        }
        if (st && st->captures > 0) {
            Squad* takers = squadAt(3);
            check("with its garrison dead, the squad that holds its ground takes the site: its faction, its garrison",
                  st->faction == "salt_road_gang" && st->squads == "AI takers" && st->takenBy() == "AI takers" && takers && takers->route.empty() &&
                      flatTo(takers->post(), st->transform().position()) < 0.5f,
                  st->name() + " now " + st->faction + ", garrison '" + st->squads + fmt("', taken after %.0f s", double(m_t)));
            next(4);
        } else if (m_t > 60.0f)
            fail("raiders take a site whose garrison is dead");
        break;
    }
    case 4: { // and stay: it's their post now
        if (m_t < 10.0f) break;
        auto* st = dynamic_cast<Site*>(object(0));
        float worst = 0.0f;
        int alive = 0;
        for (size_t i : {size_t(4), size_t(5)})
            if (Npc* r = npc(i); r && st) worst = std::max(worst, flatTo(r->transform().position(), st->transform().position())), ++alive;
        check("the new garrison stays at the post", st && alive > 0 && worst < st->radius && st->captures == 1,
              std::to_string(alive) + fmt(" raider(s) alive, at most %.0f m from it", double(worst)));
        clearObjects();
        // A walker with a route: at waypoint 0 it looks east for 2 s, at waypoint 1 it waits 5 s.
        const glm::vec3 w0 = ground(glm::vec2(-30.0f, -30.0f)), w1 = ground(glm::vec2(-30.0f, -42.0f)), w2 = ground(glm::vec2(-20.0f, -36.0f));
        ve::GameObject& route = scene().spawn("AI action route");
        route.addComponent<ve::Spline>().setPoints({{w0}, {w1}, {w2}});
        Route& r = route.addComponent<Route>();
        r.loop = true;
        r.pause = 1.0f;
        r.actions = "0: look 90 2; 1: wait 5; 7: bogus";
        m_aiObjects.push_back(route.id());
        spawnSquad("AI walker", "militia_rifleman", 1, glm::vec2(-31.0f, -29.0f)).route = "AI action route";
        if (Npc* w = npc(2)) w->perception().enabled = false;
        m_aiMark = -1.0f;
        next(5);
        break;
    }
    case 5: { // at waypoint 0 it faces east
        Npc* w = npc(2);
        auto* patrol = w ? dynamic_cast<PatrolGoal*>(w->brain().find("Patrol")) : nullptr;
        if (!patrol || patrol->reached < 1 || m_t < 1.0f) {
            if (m_t > 40.0f) fail("a walker reaches its first waypoint");
            if (patrol && patrol->reached >= 1 && m_aiMark < 0.0f) m_aiMark = m_t; // (arrived)
            break;
        }
        if (m_aiMark < 0.0f || m_t - m_aiMark < 1.2f) {
            if (m_aiMark < 0.0f) m_aiMark = m_t;
            break;
        }
        const glm::vec3 f = w->transform().forward();
        check("a waypoint action: it faces the heading given (90: east)", f.x > 0.85f && patrol->actions >= 1,
              fmt("facing %.2f %.2f, ", double(f.x), double(f.z)) + std::to_string(patrol->actions) + " action(s)");
        m_aiMark = -1.0f;
        next(6);
        break;
    }
    case 6: { // at waypoint 1 it waits 5 s
        Npc* w = npc(2);
        auto* patrol = w ? dynamic_cast<PatrolGoal*>(w->brain().find("Patrol")) : nullptr;
        if (!patrol) break;
        if (patrol->reached >= 2 && m_aiMark < 0.0f) m_aiMark = m_t;
        if (m_aiMark < 0.0f || patrol->next() == 1) {
            if (m_t > 60.0f) fail("a walker waits at its second waypoint");
            break;
        }
        // It has set off for waypoint 2: how long it stood there.
        check("a waypoint action: it waits the time given (5 s, not the route's 1 s pause)", m_t - m_aiMark > 4.5f && patrol->actions >= 2,
              fmt("set off after %.1f s, ", double(m_t - m_aiMark)) + std::to_string(patrol->actions) + " action(s)");
        clearObjects();
        // A jeep patrol on the dirt road with a rifleman: at the far waypoint everyone gets out for 6 s.
        const glm::vec3 a = along(70.0f), b = along(72.0f);
        const glm::vec3 dir = glm::normalize(glm::vec3(b.x - a.x, 0.0f, b.z - a.z));
        if (!jeepPatrol("AI checkpoint", a, dir, onNav(along(76.0f)), onNav(along(110.0f)))) {
            fail("the jeep prefab");
            break;
        }
        if (auto* route = object(1)) route->getComponent<Route>()->actions = "1: dismount 6";
        Npc& n = scene().spawn<Npc>();
        n.setName("AI checkpoint rifleman");
        n.archetype = "militia_rifleman";
        n.squad = "AI checkpoint";
        n.seed = 62;
        n.transform().setPosition(onNav(a + glm::vec3(dir.z, 0.0f, -dir.x) * 5.0f));
        n.perception().enabled = false;
        m_aiObjects.push_back(n.id());
        m_aiRoadTo = onNav(along(110.0f));
        m_aiMark = -1.0f;
        next(7);
        break;
    }
    case 7: { // they drive there, get out and look round
        Npc *d = npc(3), *r = npc(4);
        if (!d || !r) {
            fail("the checkpoint patrol");
            break;
        }
        auto* patrol = dynamic_cast<PatrolGoal*>(d->brain().find("Patrol"));
        if (m_aiMark < 0.0f && patrol && patrol->actions >= 1 && !d->mounted() && !r->mounted()) {
            m_aiMark = m_t;
            check("a waypoint action on a vehicle route: at the checkpoint everyone gets out",
                  flatTo(d->transform().position(), m_aiRoadTo) < 12.0f, fmt("the driver %.0f m from it", double(flatTo(d->transform().position(), m_aiRoadTo))));
        }
        if (m_aiMark >= 0.0f && d->driving() && r->mounted() && d->traveller().leg() == Traveller::Leg::Driving) {
            check("then they get back in and drive on", m_t - m_aiMark > 5.0f, fmt("after %.1f s out", double(m_t - m_aiMark)));
            m_aiPhase = 98;
        } else if (m_t > 120.0f)
            fail(m_aiMark < 0.0f ? "a vehicle patrol dismounts at a waypoint" : "the patrol gets back in and drives on");
        break;
    }
    case 98:
        for (uint64_t id : m_aiObjects)
            if (ve::GameObject* g = scene().findById(id)) {
                if (auto* n = dynamic_cast<Npc*>(g); n && n->mounted()) n->exitVehicle();
                g->destroy();
            }
        m_aiObjects.clear();
        if (player) player->setPose(m_aiPlayerWas, 0.0f, 0.0f);
        FactionTable::get().resetAdjustments();
        m_aiPhase = 0;
        m_aiMark = 0.0f;
        m_t = 0.0f;
        m_stepFrame = m_frames;
        m_step = 80;
        break;
    default:
        break;
    }
}

} // namespace savanna
