#include "ai/Goals.hpp"

#include "Vehicles.hpp"
#include "ai/Combat.hpp"
#include "ai/Driving.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Site.hpp"
#include "ai/Squad.hpp"

#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Scene.hpp>

#include <algorithm>

namespace savanna {

std::vector<std::unique_ptr<Goal>> makeGoals()
{
    std::vector<std::unique_ptr<Goal>> goals;
    goals.push_back(std::make_unique<PatrolGoal>());
    goals.push_back(std::make_unique<FollowGoal>());
    goals.push_back(std::make_unique<WatchGoal>());
    goals.push_back(std::make_unique<OrderGoal>());
    goals.push_back(std::make_unique<InvestigateGoal>());
    goals.push_back(std::make_unique<SearchGoal>());
    goals.push_back(std::make_unique<EngageGoal>());
    goals.push_back(std::make_unique<RetreatGoal>());
    goals.push_back(std::make_unique<FleeGoal>());
    return goals;
}

namespace {
float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    return glm::length(glm::vec2(a.x - b.x, a.z - b.z));
}
} // namespace

// --- Patrol -----------------------------------------------------------------------------

void PatrolGoal::enter(Npc& npc)
{
    npc.relax();
    m_wait = 0.0f;
    // A vehicle route is driven: take the (squad's) vehicle even for short legs, and stay aboard.
    const bool drive = npc.routeView().vehicle;
    npc.traveller().preferVehicle = drive;
    npc.traveller().stayAboard = drive;
    // Resume where it was told to (resumeAt), else at the nearest waypoint.
    const RouteView& r = npc.routeView();
    if (m_resume >= 0 && size_t(m_resume) < r.points.size()) {
        m_index = size_t(m_resume), m_dir = m_resumeDir;
        m_resume = -1;
        return;
    }
    m_resume = -1;
    float best = 1e9f;
    for (size_t i = 0; i < r.points.size(); ++i)
        if (const float d = flatDistance(r.points[i], npc.transform().position()); d < best) best = d, m_index = i;
}

void PatrolGoal::exit(Npc& npc)
{
    npc.traveller().preferVehicle = false;
    npc.traveller().stayAboard = false;
}

bool PatrolGoal::update(Npc& npc, float dt)
{
    const RouteView& r = npc.routeView();
    Mover& m = npc.mover();
    if (r.points.empty()) { // its post: a squad's (Squad::post: home, or where an order sent it), else its own home
        Squad* s = npc.squadObject();
        const glm::vec3 post = s ? s->post() : npc.home();
        if (flatDistance(post, npc.transform().position()) > 1.5f) m.moveTo(post, Urgency::Walk);
        else if (m.state() != MoveState::Idle) m.stop();
        return true;
    }
    m_index = std::min(m_index, r.points.size() - 1);
    if (m_wait > 0.0f) {
        const WaypointAction act = r.action(m_index);
        if (act.kind == WaypointAction::Kind::Look) {
            const float h = glm::radians(act.heading);
            npc.face(npc.transform().position() + glm::vec3(std::sin(h), 0.0f, -std::cos(h)) * 10.0f, dt);
        } else
            npc.lookAround(dt);
        if ((m_wait -= dt) > 0.0f) return true;
        // On to the next waypoint: round the loop, or back and forth.
        if (r.points.size() > 1) {
            if (r.loop) m_index = (m_index + 1) % r.points.size();
            else {
                if (m_index + 1 >= r.points.size()) m_dir = -1;
                else if (m_index == 0) m_dir = 1;
                m_index = size_t(int(m_index) + m_dir);
            }
        }
    }
    m.moveTo(r.points[m_index], Urgency::Walk);
    if (m.state() == MoveState::Arrived || m.state() == MoveState::Failed) {
        if (m.state() == MoveState::Arrived) {
            ++reached;
            npc.log("waypoint " + std::to_string(m_index));
        } else {
            npc.log("can't reach waypoint " + std::to_string(m_index));
        }
        m.stop();
        m_wait = std::max(r.pauseAt(m_index), 0.01f);
        // Its action there.
        switch (r.action(m_index).kind) {
        case WaypointAction::Kind::None: break;
        case WaypointAction::Kind::Wait:
            ++actions;
            npc.log("waits " + std::to_string(int(m_wait)) + " s");
            break;
        case WaypointAction::Kind::Look:
            ++actions;
            npc.log("looks " + std::to_string(int(r.action(m_index).heading)) + " degrees");
            break;
        case WaypointAction::Kind::Dismount:
            if (npc.mounted() && npc.exitVehicle()) {
                ++actions;
                npc.log("dismounts: everyone out");
            }
            break;
        }
    }
    return true;
}

// --- Follow -----------------------------------------------------------------------------

float FollowGoal::score(Npc& npc)
{
    Squad* s = npc.squadObject();
    return s && s->indexOf(npc) > 0 ? 0.2f : 0.0f;
}

void FollowGoal::enter(Npc& npc)
{
    npc.relax();
}

float OrderGoal::score(Npc& npc)
{
    Squad* s = npc.squadObject();
    return s && s->currentOrder() != Squad::Order::None && s->leader() == &npc ? 0.55f : 0.0f;
}

void OrderGoal::enter(Npc&)
{
    m_holding = 0.0f;
}

bool OrderGoal::update(Npc& npc, float dt)
{
    Squad* s = npc.squadObject();
    if (!s || s->currentOrder() == Squad::Order::None || s->leader() != &npc) return false;
    const glm::vec3 target = s->orderTarget();
    Mover& m = npc.mover();
    m.moveTo(target, Urgency::Run);
    if (flatDistance(target, npc.transform().position()) < arriveRadius || m.state() == MoveState::Arrived || m.state() == MoveState::Failed) {
        // An assault on a site nobody defends now: hold it until it's ours (Site::captureTime).
        if (s->currentOrder() == Squad::Order::Assault && m_holding < holdForCapture)
            if (Site* site = Site::at(npc.scene(), target); site && site->faction != s->faction() && !site->defended()) {
                if (m_holding == 0.0f) npc.log("holds " + site->name() + ": nobody defends it");
                m_holding += dt;
                if (m.state() != MoveState::Idle) m.stop();
                npc.lookAround(dt);
                return true;
            }
        // There: look round the place (a noise to investigate).
        Stimulus here;
        here.position = target;
        here.range = 50.0f;
        npc.perception().hear(here);
        npc.log("order carried out");
        s->clearOrder();
        ++done;
        return false;
    }
    return true;
}

bool FollowGoal::update(Npc& npc, float dt)
{
    Squad* s = npc.squadObject();
    Npc* lead = s ? s->leader() : nullptr;
    if (!lead || lead == &npc) return false;
    // The leader got out (a dismount) and isn't heading back to the wheel: everyone out.
    if (npc.mounted() && !lead->mounted() && lead->traveller().leg() != Traveller::Leg::ToVehicle) {
        npc.exitVehicle();
        return true;
    }
    // The leader at a wheel: ride along (get in while it stands; if it drove off, follow on foot).
    if (ve::GameObject* car = lead->vehicleObject()) {
        if (npc.vehicleObject() == car || npc.mounted()) {
            npc.lookAround(dt);
            return true;
        }
        const DriveSeat* seat = car->getComponent<DriveSeat>();
        if (seat && seat->freePassengerSeats() > 0 && glm::length(lead->vehicleVelocity()) < 1.0f) {
            int next = 1; // the first free passenger seat
            for (const uint64_t p : seat->passengers()) {
                if (p == 0) break;
                ++next;
            }
            const glm::vec3 door = doorOf(*car, next);
            const float d = flatDistance(door, npc.transform().position());
            Mover& m = npc.mover();
            if (d < 1.5f || ((m.state() == MoveState::Arrived || m.state() == MoveState::Failed) && d < 4.0f))
                npc.enterVehicle(*car, false);
            else
                m.moveTo(door, Urgency::Run);
            return true;
        }
    }
    const glm::vec3 slot = s->slot(npc);
    const float off = flatDistance(slot, npc.transform().position());
    const bool leaderMoving = glm::length(lead->mover().velocity()) > 0.3f;
    Mover& m = npc.mover();
    if (off > 1.2f || leaderMoving) m.moveTo(slot, off > 8.0f ? Urgency::Run : Urgency::Walk);
    else {
        if (m.state() != MoveState::Idle) m.stop();
        npc.lookAround(dt);
    }
    return true;
}

// --- Watch ------------------------------------------------------------------------------

float WatchGoal::score(Npc& npc)
{
    const glm::vec3 me = npc.transform().position();
    for (const Known& k : npc.perception().known()) {
        if (!k.visible || !k.spotted() || k.threat() || k.stance != Stance::Wary) continue;
        const float d = glm::distance(k.position, me);
        const auto w = m_watched.find(k.id);
        if (d < closeRange || (d < range && (w == m_watched.end() || w->second < watchTime))) {
            m_target = k.id;
            return 0.35f;
        }
    }
    return 0.0f;
}

bool WatchGoal::update(Npc& npc, float dt)
{
    const Known* k = npc.perception().find(m_target);
    if (!k || !k->visible) return false;
    m_watched[m_target] += dt;
    if (npc.mover().state() == MoveState::Moving) npc.mover().stop();
    npc.face(k->position, dt);
    return true;
}

void WatchGoal::exit(Npc& npc)
{
    npc.relax();
}

// --- Investigate ------------------------------------------------------------------------

bool InvestigateGoal::pick(Npc& npc, glm::vec3& at, uint64_t& id, float& stamp) const
{
    const Perception& p = npc.perception();
    if (const auto d = p.disturbance(); d && d->time > m_handledNoise && p.clock() - d->time < 30.0f) {
        at = d->position, id = 0, stamp = d->time;
        return true;
    }
    for (const Known& k : p.known()) {
        if (k.spotted() || k.awareness < 0.25f || !(k.hostile() || k.stance == Stance::Wary)) continue;
        if (const auto h = m_handled.find(k.id); h != m_handled.end() && h->second >= k.lastPerceived) continue;
        at = k.position, id = k.id, stamp = k.lastPerceived;
        return true;
    }
    return false;
}

float InvestigateGoal::score(Npc& npc)
{
    glm::vec3 at;
    uint64_t id;
    float stamp;
    return pick(npc, at, id, stamp) ? 0.5f : 0.0f;
}

void InvestigateGoal::enter(Npc& npc)
{
    npc.relax();
    m_look = -1.0f;
    if (!pick(npc, m_at, m_id, m_stamp)) m_look = 0.0f;
}

bool InvestigateGoal::update(Npc& npc, float dt)
{
    Mover& m = npc.mover();
    if (m_look < 0.0f) {
        m.moveTo(m_at, Urgency::Walk);
        if (m.state() == MoveState::Arrived || m.state() == MoveState::Failed || flatDistance(npc.transform().position(), m_at) < 1.5f) {
            m.stop();
            m_look = npc.tuning().investigateTime;
        }
        return true;
    }
    npc.lookAround(dt);
    if ((m_look -= dt) > 0.0f) return true;
    // Nothing here: don't come back for the same thing.
    if (m_id) m_handled[m_id] = m_stamp;
    else m_handledNoise = m_stamp;
    ++done;
    return false;
}

// --- Engage -----------------------------------------------------------------------------

float EngageGoal::score(Npc& npc)
{
    const Known* t = npc.perception().bestThreat();
    if (!t || !npc.weapon()) return 0.0f;
    const float lost = npc.perception().clock() - t->lastPerceived;
    Squad* squad = npc.squadObject();
    const bool suppressing = squad && squad->count() >= 2 && lost < suppressTime; // (it may give suppressing fire)
    return t->visible || lost < lostAfter || suppressing ? 0.9f : 0.0f;
}

namespace {

// Whether standing at `p` hides the body from someone at `threat`: a ray at chest
// height (0.9 m) towards their eyes meets something static within 2 m, while one at
// eye and rifle height (1.55 m) is clear all the way (it can see and fire over).
bool coverAt(const glm::vec3& p, const glm::vec3& threat)
{
    ve::QueryFilter statics;
    statics.dynamics = false;
    const glm::vec3 eye = threat + glm::vec3(0.0f, 1.5f, 0.0f);
    const auto blocked = [&](float height, float within) {
        const glm::vec3 from = p + glm::vec3(0.0f, height, 0.0f);
        const glm::vec3 dir = glm::normalize(eye - from + glm::vec3(1e-4f));
        return ve::GameObject::physics().raycast(from, dir, std::min(within, glm::distance(eye, from) - 0.5f), statics).has_value();
    };
    return blocked(0.9f, 2.0f) && !blocked(1.55f, 1e9f);
}

} // namespace

bool EngageGoal::findCover(Npc& npc, const glm::vec3& threat)
{
    // Rings round where it stands, out to coverRadius: the nearest cover spot within its
    // engagement range (not under 8 m from the threat, and not much further than now) that no
    // friend stands on.
    const glm::vec3 me = npc.transform().position();
    if (coverAt(me, threat)) {
        m_cover = me;
        return true;
    }
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene());
    if (!nav || coverRadius <= 0.0f) return false;
    const float now = flatDistance(me, threat);
    float best = 1e9f;
    for (int ring = 1; ring <= 6; ++ring)
        for (int k = 0; k < 16; ++k) {
            const float r = coverRadius * float(ring) / 6.0f, a = 0.3926991f * (float(k) + 0.5f * float(ring % 2));
            const auto on = nav->nearestPoint(me + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r), {1.0f, 4.0f, 1.0f});
            if (!on) continue;
            const float there = flatDistance(*on, threat);
            const float cost = flatDistance(me, *on) + 0.5f * std::max(0.0f, there - now);
            if (cost >= best || there < 8.0f || there > npc.tuning().engageRange || !coverAt(*on, threat)) continue;
            if (m_badCoverFor > 0.0f && flatDistance(*on, m_badCover) < 2.0f) continue; // couldn't reach it just now
            bool taken = false;
            npc.scene().forEachWithin<Npc>(*on, 1.2f, [&](Npc& o, float) { taken |= &o != &npc && !o.dead(); });
            if (taken) continue;
            best = cost;
            m_cover = *on;
        }
    return best < 1e9f;
}

void EngageGoal::enter(Npc& npc)
{
    m_target = 0;
    m_flanking = false;
    m_sidestep = 0.0f;
    m_hasCover = m_inCover = false;
    m_coverCheck = 0.0f;
    m_react = npc.tuning().reactionTime;
}

bool EngageGoal::update(Npc& npc, float dt)
{
    const Known* t = npc.perception().bestThreat();
    Weapon* w = npc.weapon();
    if (!t || !w) return false;
    if (npc.mounted()) { // nobody fires from a seat: they stop and get out first (Traveller, Npc::ride)
        npc.face(t->position, dt);
        return true;
    }
    if (t->id != m_target) { // a new target: take a moment to aim
        m_target = t->id;
        m_react = npc.tuning().reactionTime;
    }
    const glm::vec3 me = npc.transform().position();
    const float d = glm::distance(me, t->position);
    Mover& m = npc.mover();
    Squad* squad = npc.squadObject();
    m_badCoverFor -= dt;
    // Cover, while it can see the target and is in range (checked every 2 s; a spot that no
    // longer hides it, as the target moves, is given up for another), or while pinned down.
    const bool approach = !t->visible || d > npc.tuning().engageRange;
    const bool pinned = npc.suppressed();
    if ((approach && !pinned) || coverRadius <= 0.0f) {
        m_hasCover = m_inCover = false;
    } else if ((m_coverCheck -= dt) <= 0.0f) {
        m_coverCheck = 2.0f;
        if (!m_hasCover || !coverAt(m_cover, t->position)) {
            m_hasCover = findCover(npc, t->position);
            m_toCover = 0.0f;
        }
        if (!m_hasCover) m_inCover = false;
    }
    bool running = false; // to cover, too far to stop and fire
    if (m_hasCover && m_sidestep <= 0.0f) {
        const float to = flatDistance(me, m_cover);
        if (to > 0.8f && ((m_toCover += dt) > 6.0f || m.state() == MoveState::Failed)) {
            // Can't get there: forget that spot for a while and fight from here.
            m_badCover = m_cover;
            m_badCoverFor = 15.0f;
            m_hasCover = m_inCover = false;
            m_coverCheck = 2.0f;
        } else if (to > 0.8f) {
            m_inCover = false;
            m.moveTo(m_cover, Urgency::Run);
            running = to > 2.5f;
        } else {
            if (m.state() == MoveState::Moving) m.stop();
            if (!m_inCover) {
                m_inCover = true;
                ++coverTaken;
                npc.log("takes cover");
            }
        }
    }
    // Pinned down in (or on the way to) cover: keep its head down, aiming, and don't fire.
    if (pinned && m_hasCover) {
        npc.aim(t->position, dt);
        return true;
    }
    // A token only for a member that could fire now: the target in sight, and not on the run
    // to cover or stepping out of a friend's line (else it would sit on it); or, in a squad,
    // the target just out of sight within range: fire at where it went (suppressing fire).
    const bool canFire = !running && t->visible && m_sidestep <= 0.0f;
    const float lost = npc.perception().clock() - t->lastPerceived;
    const bool suppress = !t->visible && !running && !pinned && m_sidestep <= 0.0f && squad && squad->count() >= 2 &&
                          lost < suppressTime && d < npc.tuning().engageRange;
    const bool mayFire = (canFire || suppress) && (!squad || squad->mayFire(npc));
    if (squad && !canFire && !suppress) squad->returnToken(npc); // (can't use one now: someone else may)
    if (running || (!mayFire && m_hasCover)) { // on the way to cover, or no token: wait there, aiming
        npc.aim(t->position, dt);
        return true;
    }
    if (!mayFire && canFire && squad) {
        // No token: work round the target's side (each member to its own), aiming, ready to take over.
        if (!m_flanking) {
            const glm::vec3 across = glm::normalize(glm::vec3(-(t->position - me).z, 0.0f, (t->position - me).x) + glm::vec3(1e-4f));
            const float side = (squad->indexOf(npc) % 2 == 0) ? 1.0f : -1.0f;
            m_flank = t->position + glm::normalize(me - t->position + glm::vec3(1e-4f)) * std::min(d, 0.6f * npc.tuning().engageRange) +
                      across * side * 0.5f * std::min(d, npc.tuning().engageRange);
            if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene()))
                if (const auto q = nav->nearestPoint(m_flank, {4.0f, 8.0f, 4.0f})) m_flank = *q;
            m_flanking = true;
        }
        m.moveTo(m_flank, Urgency::Run);
        npc.aim(t->position, dt);
        return true;
    }
    m_flanking = false;
    // Harder far away and against a moving target; wider at a target out of sight, or pinned down.
    const float error = npc.tuning().accuracy + d / 40.0f + std::min(glm::length(t->velocity), 8.0f) * 1.5f +
                        (suppress ? 3.0f : 0.0f) + (pinned ? 4.0f : 0.0f);
    npc.aim(t->position, dt);
    if (m_sidestep > 0.0f) { // getting a friend out of the line of fire
        m_sidestep -= dt;
        return true;
    }
    const bool suppressing = suppress && mayFire; // it stays where it is and fires at the spot
    if (approach && !suppressing) m.moveTo(t->position, Urgency::Run);
    else if (!m_hasCover && m.state() == MoveState::Moving) m.stop();
    if (!t->visible && !suppressing) return true;
    if ((m_react -= dt) > 0.0f) return true;
    if (!w->ready() || !mayFire) return true;
    if (ve::GameObject* friend_ = w->friendInLine(t->position, error)) {
        // Hold fire (its token to someone with a clear line); step sideways, away from the friend, for a moment.
        ++heldFire;
        if (squad) squad->returnToken(npc);
        const glm::vec3 to = glm::normalize(t->position - me + glm::vec3(1e-4f));
        glm::vec3 across(-to.z, 0.0f, to.x);
        if (glm::dot(across, friend_->transform().position() - me) > 0.0f) across = -across;
        glm::vec3 step = me + glm::normalize(across + glm::vec3(1e-4f)) * 3.0f;
        if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene()))
            if (const auto q = nav->nearestPoint(step, {3.0f, 6.0f, 3.0f})) step = *q;
        m.moveTo(step, Urgency::Run);
        m_sidestep = 1.0f;
        return true;
    }
    if (w->fire(t->position, error, npc.rng()) && suppressing) {
        if (suppressShots++ == 0) npc.log("gives suppressing fire");
    }
    return true;
}

void EngageGoal::exit(Npc& npc)
{
    npc.relax();
}

// --- Retreat ----------------------------------------------------------------------------

float RetreatGoal::score(Npc& npc)
{
    const Squad* squad = npc.squadObject();
    return squad && squad->retreating() ? 0.95f : 0.0f;
}

void RetreatGoal::enter(Npc& npc)
{
    npc.relax();
}

void RetreatGoal::exit(Npc& npc)
{
    npc.relax();
}

bool RetreatGoal::update(Npc& npc, float dt)
{
    Squad* squad = npc.squadObject();
    if (!squad || !squad->retreating()) return false;
    // Its place in a wedge at the regroup point, facing back towards the threats.
    const glm::vec3 at = squad->regroupPoint(), threats = squad->threatsAt();
    glm::vec3 back = at - threats;
    back.y = 0.0f;
    back = glm::length(back) > 1e-3f ? glm::normalize(back) : glm::vec3(0, 0, 1);
    const glm::vec3 across(-back.z, 0.0f, back.x);
    const int i = std::max(0, squad->indexOf(npc));
    const float row = float((i + 1) / 2), side = (i % 2 == 1) ? -1.0f : 1.0f;
    glm::vec3 spot = at + across * (side * squad->spacing * row * 0.8f) + back * (squad->spacing * row * 0.5f);
    if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene()))
        if (const auto q = nav->nearestPoint(spot, {3.0f, 6.0f, 3.0f})) spot = *q;
    Mover& m = npc.mover();
    if (flatDistance(npc.transform().position(), spot) > 1.5f) {
        m.moveTo(spot, Urgency::Run);
    } else {
        if (m.state() == MoveState::Moving) m.stop();
        npc.aim(threats, dt);
    }
    return true;
}

// --- Flee -------------------------------------------------------------------------------

bool FleeGoal::danger(Npc& npc, glm::vec3& at) const
{
    const Perception& p = npc.perception();
    const glm::vec3 me = npc.transform().position();
    float best = 1e9f;
    const auto consider = [&](const glm::vec3& where, float range) {
        const float d = flatDistance(me, where);
        if (d < range && d < best) best = d, at = where;
    };
    if (!npc.weapon()) { // a civilian: armed enemies, gunfire, rounds flying past
        const float range = fleeRange * (m_running ? 1.6f : 1.0f);
        for (const Known& k : p.known())
            if (k.spotted() && k.combatant && k.hostile() && p.clock() - k.lastPerceived < calmAfter) consider(k.position, range);
        if (const auto g = p.gunshot(); g && p.clock() - g->time < calmAfter) consider(g->position, range);
        return best < 1e8f;
    }
    // An armed loner, badly hurt: away from its threat.
    Squad* squad = npc.squadObject();
    if ((squad && squad->count() > 1) || npc.health().current >= woundedBelow * npc.health().max) return false;
    if (const Known* t = p.bestThreat(); t && p.clock() - t->lastPerceived < calmAfter) consider(t->position, 1e8f);
    return best < 1e8f;
}

float FleeGoal::score(Npc& npc)
{
    glm::vec3 at;
    return danger(npc, at) ? 0.97f : 0.0f;
}

void FleeGoal::enter(Npc& npc)
{
    npc.relax();
    m_replan = 0.0f;
    m_to = npc.transform().position();
    m_running = true;
    ++fled;
    if (npc.perception().clock() - m_logged > 15.0f) npc.log("flees");
    m_logged = npc.perception().clock();
}

void FleeGoal::exit(Npc& npc)
{
    m_running = false;
    npc.relax();
}

bool FleeGoal::update(Npc& npc, float dt)
{
    glm::vec3 from;
    if (!danger(npc, from)) return false;
    const glm::vec3 me = npc.transform().position();
    // Away from it, fleeDistance at a time (again once there, or every 3 s as it moves).
    if ((m_replan -= dt) <= 0.0f || flatDistance(me, m_to) < 2.0f) {
        m_replan = 3.0f;
        glm::vec3 away = me - from;
        away.y = 0.0f;
        away = glm::length(away) > 1e-3f ? glm::normalize(away) : glm::vec3(0, 0, 1);
        m_to = me + away * fleeDistance;
        if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene()))
            if (const auto q = nav->nearestPoint(m_to, {8.0f, 10.0f, 8.0f})) m_to = *q;
    }
    npc.mover().moveTo(m_to, Urgency::Run);
    return true;
}

// --- Search -----------------------------------------------------------------------------

const Known* SearchGoal::pick(Npc& npc) const
{
    const Perception& p = npc.perception();
    const Known* best = nullptr;
    for (const Known& k : p.known()) {
        if (!k.threat() || k.visible || p.clock() - k.lastPerceived < 1.5f) continue;
        if (const auto s = m_searched.find(k.id); s != m_searched.end() && s->second >= k.lastPerceived) continue;
        if (!best || k.lastPerceived > best->lastPerceived) best = &k;
    }
    return best;
}

float SearchGoal::score(Npc& npc)
{
    return pick(npc) ? 0.7f : 0.0f;
}

void SearchGoal::enter(Npc& npc)
{
    npc.relax();
    m_point = 0;
    m_look = -1.0f;
    const Known* k = pick(npc);
    m_target = k ? k->id : 0;
    if (!k) return;
    // Where it was heading: a few seconds on at its last speed (at most a run).
    glm::vec3 v = k->velocity;
    if (glm::length(v) > 6.0f) v = glm::normalize(v) * 6.0f;
    m_center = k->position + glm::vec3(v.x, 0.0f, v.z) * std::min(3.0f, npc.perception().clock() - k->lastPerceived);
    npc.mover().moveTo(m_center, Urgency::Run);
}

bool SearchGoal::update(Npc& npc, float dt)
{
    const Known* k = npc.perception().find(m_target);
    if (!k) return false; // forgotten
    Mover& m = npc.mover();
    if (m_look >= 0.0f) {
        npc.lookAround(dt);
        if ((m_look -= dt) > 0.0f) return true;
        if (++m_point > npc.tuning().searchPoints) {
            m_searched[m_target] = k->lastPerceived;
            ++done;
            return false;
        }
        // The next place to check, somewhere reachable around where it was (in a squad, each member its own side).
        glm::vec3 next = m_center;
        if (Squad* squad = npc.squadObject()) next = squad->searchPoint(npc, m_center, m_point, npc.tuning().searchRadius);
        else if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene()))
            if (const auto p = nav->randomPointNear(m_center, npc.tuning().searchRadius)) next = *p;
        m_look = -1.0f;
        m.moveTo(next, Urgency::Walk);
        return true;
    }
    if (m.state() != MoveState::Moving) {
        m.stop();
        m_look = 2.0f;
    }
    return true;
}

} // namespace savanna
