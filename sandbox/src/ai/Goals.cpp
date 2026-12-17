#include "ai/Goals.hpp"

#include "Vehicles.hpp"
#include "ai/Combat.hpp"
#include "ai/Driving.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Squad.hpp"

#include <ve/nav/Navigation.hpp>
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
    // Resume at the nearest waypoint.
    const RouteView& r = npc.routeView();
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
    if (r.points.empty()) {
        if (flatDistance(npc.home(), npc.transform().position()) > 1.5f) m.moveTo(npc.home(), Urgency::Walk);
        else if (m.state() != MoveState::Idle) m.stop();
        return true;
    }
    m_index = std::min(m_index, r.points.size() - 1);
    if (m_wait > 0.0f) {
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
        m_wait = std::max(r.pause, 0.01f);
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

bool OrderGoal::update(Npc& npc, float)
{
    Squad* s = npc.squadObject();
    if (!s || s->currentOrder() == Squad::Order::None || s->leader() != &npc) return false;
    const glm::vec3 target = s->orderTarget();
    Mover& m = npc.mover();
    m.moveTo(target, Urgency::Run);
    if (flatDistance(target, npc.transform().position()) < arriveRadius || m.state() == MoveState::Arrived || m.state() == MoveState::Failed) {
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
    return t->visible || npc.perception().clock() - t->lastPerceived < lostAfter ? 0.9f : 0.0f;
}

void EngageGoal::enter(Npc& npc)
{
    m_target = 0;
    m_flanking = false;
    m_sidestep = 0.0f;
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
    const bool mayFire = !squad || squad->mayFire(npc);
    if (!mayFire) {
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
    // Harder far away and against a moving target.
    const float error = npc.tuning().accuracy + d / 40.0f + std::min(glm::length(t->velocity), 8.0f) * 1.5f;
    npc.aim(t->position, dt);
    if (m_sidestep > 0.0f) { // getting a friend out of the line of fire
        m_sidestep -= dt;
        return true;
    }
    if (!t->visible || d > npc.tuning().engageRange) m.moveTo(t->position, Urgency::Run);
    else if (m.state() == MoveState::Moving) m.stop();
    if (!t->visible) return true;
    if ((m_react -= dt) > 0.0f) return true;
    if (!w->ready()) return true;
    if (ve::GameObject* friend_ = w->friendInLine(t->position, error)) {
        // Hold fire; step sideways, away from the friend, for a moment.
        ++heldFire;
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
    w->fire(t->position, error, npc.rng());
    return true;
}

void EngageGoal::exit(Npc& npc)
{
    npc.relax();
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
