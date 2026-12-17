#include "ai/Goals.hpp"

#include "ai/Combat.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"

#include <ve/nav/Navigation.hpp>
#include <ve/scene/Scene.hpp>

#include <algorithm>

namespace savanna {

std::vector<std::unique_ptr<Goal>> makeGoals()
{
    std::vector<std::unique_ptr<Goal>> goals;
    goals.push_back(std::make_unique<PatrolGoal>());
    goals.push_back(std::make_unique<WatchGoal>());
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
    // Resume at the nearest waypoint.
    const RouteView& r = npc.routeView();
    float best = 1e9f;
    for (size_t i = 0; i < r.points.size(); ++i)
        if (const float d = flatDistance(r.points[i], npc.transform().position()); d < best) best = d, m_index = i;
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
    m_react = npc.tuning().reactionTime;
}

bool EngageGoal::update(Npc& npc, float dt)
{
    const Known* t = npc.perception().bestThreat();
    Weapon* w = npc.weapon();
    if (!t || !w) return false;
    if (t->id != m_target) { // a new target: take a moment to aim
        m_target = t->id;
        m_react = npc.tuning().reactionTime;
    }
    const glm::vec3 me = npc.transform().position();
    const float d = glm::distance(me, t->position);
    Mover& m = npc.mover();
    if (!t->visible || d > npc.tuning().engageRange) m.moveTo(t->position, Urgency::Run);
    else if (m.state() == MoveState::Moving) m.stop();
    npc.aim(t->position, dt);
    if (!t->visible) return true;
    if ((m_react -= dt) > 0.0f) return true;
    // Harder far away and against a moving target.
    const float error = npc.tuning().accuracy + d / 40.0f + std::min(glm::length(t->velocity), 8.0f) * 1.5f;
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
        // The next place to check, somewhere reachable around where it was.
        glm::vec3 next = m_center;
        if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(npc.scene()))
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
