#pragma once

// =============================================================================
// Goals - what an NPC can be doing (Brain.hpp picks between them).
//
//   Patrol       0.1   walk the route's waypoints, pausing at each (or stay home)
//   Follow       0.2   a squad member: keep its place behind the leader
//   Watch        0.35  a wary stranger in view nearby: stop and keep an eye on them
//   Investigate  0.5   a noise with no source, or a half-seen figure: go and look
//   Order        0.55  a squad leader with an order (assault, reinforce): go there (noises
//                      don't distract it), look round
//   Search       0.7   a threat seen earlier, gone from view: its last position, then around it
//   Engage       0.9   a threat in view (or just lost): aim, close in, fire (in a squad:
//                      only with an attack token; without one, flank; a target that ducks
//                      out of sight gets suppressing fire while the others close in)
//   Retreat      0.95  its squad is falling back: run to the regroup point, don't fire
//   Flee         0.97  a civilian near a threat or gunfire, or a badly hurt loner: run away
//
// Each holds only its own state; everything it knows comes from the Npc's
// memory (Perception) and parts.
// =============================================================================

#include "ai/Brain.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <map>

namespace savanna {

/// Walks the route (Npc::routeView), pausing at each waypoint; without one, stays home.
class PatrolGoal : public Goal {
public:
    const char* name() const override { return "Patrol"; }
    float score(Npc&) override { return 0.1f; }
    void enter(Npc& npc) override;
    void exit(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    int reached = 0; ///< waypoints reached so far (tests)
    int actions = 0; ///< waypoint actions carried out (Route::actions; tests)
    /// The waypoint it is walking to (an index into the route's points).
    int next() const { return int(m_index); }
    /// Which way it goes along a back-and-forth route: +1 (on) or -1 (back).
    int dir() const { return m_dir; }
    /// Next time it takes over, it heads for waypoint `index` going `dir` (+1/-1), not the nearest
    /// one (a squad woken mid-route carries on where its token was going).
    void resumeAt(int index, int dir) { m_resume = index, m_resumeDir = dir; }
    /// The waypoint resumeAt() set, until it takes over and heads there; -1 when none (tests).
    int pendingResume() const { return m_resume; }

private:
    size_t m_index = 0;
    int m_dir = 1;
    float m_wait = 0.0f;
    int m_resume = -1, m_resumeDir = 1;
};

/// A squad member (not the leader) keeps its place in the wedge behind the leader,
/// and looks around when the leader stops. Beats Patrol; anything urgent beats it.
class FollowGoal : public Goal {
public:
    const char* name() const override { return "Follow"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
};

/// The squad leader carries out the squad's order (Squad::order): runs to the
/// place (a vehicle if far) and, there, investigates (a disturbance at the spot);
/// then the order is done. An assault on a site nobody defends any more holds it
/// first, until it changes hands (or holdForCapture). Beats Patrol, Follow, Watch
/// and Investigate.
class OrderGoal : public Goal {
public:
    float arriveRadius = 6.0f;    ///< m from the order's place that counts as there
    float holdForCapture = 30.0f; ///< s an assault holds a site nobody defends, for it to change hands (Site::captureTime), before it gives up
    const char* name() const override { return "Order"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    int done = 0; ///< orders carried out (tests)

private:
    float m_holding = 0.0f; // s it has held an undefended site it came to take
};

/// Keeps an eye on a wary (not hostile) stranger in view within `range`.
class WatchGoal : public Goal {
public:
    float range = 25.0f;     ///< m
    float watchTime = 12.0f; ///< s it keeps an eye on someone who keeps their distance, then goes back to work
    float closeRange = 6.0f; ///< m: closer than this, it watches them however long it takes
    const char* name() const override { return "Watch"; }
    float score(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    void exit(Npc& npc) override;

private:
    uint64_t m_target = 0;
    std::map<uint64_t, float> m_watched; ///< entity -> seconds watched
};

/// Goes to a noise with no known source or a half-seen figure, and looks around there.
class InvestigateGoal : public Goal {
public:
    const char* name() const override { return "Investigate"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    int done = 0; ///< investigations finished (tests)

private:
    bool pick(Npc& npc, glm::vec3& at, uint64_t& id, float& stamp) const;
    glm::vec3 m_at{0.0f};
    uint64_t m_id = 0;       ///< the entity looked for (0: a disturbance)
    float m_stamp = 0.0f;    ///< its lastPerceived / the disturbance's time
    float m_look = -1.0f;    ///< < 0: on the way; else seconds of looking left
    float m_handledNoise = -1.0f;
    std::map<uint64_t, float> m_handled; ///< entity -> lastPerceived when investigated
};

/// Fights the best threat (Perception::bestThreat) while it is in view or just lost.
class EngageGoal : public Goal {
public:
    float lostAfter = 1.5f; ///< s out of view before Search takes over
    /// s a squad member with an attack token keeps firing at where a target ducked out of
    /// sight (suppressing fire), while the others close in; then Search.
    float suppressTime = 4.0f;
    int suppressShots = 0; ///< rounds fired at a target out of sight (tests)
    const char* name() const override { return "Engage"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    void exit(Npc& npc) override;
    uint64_t target() const { return m_target; } ///< who it is fighting (tests)
    int heldFire = 0; ///< times it held fire because a friend was in the line (tests)
    /// m: how far from where it stands it looks for cover from the target (0 = never). Cover
    /// is a spot behind something static (a wall, sandbags, a rock, a building, the lie of the
    /// land) that hides its body from the target while it can still see and fire over it.
    float coverRadius = 12.0f;
    int coverTaken = 0; ///< times it got to cover (tests)
    /// At its cover spot now.
    bool inCover() const { return m_inCover; }

private:
    uint64_t m_target = 0;
    float m_react = 0.0f;
    glm::vec3 m_flank{0.0f};
    bool m_flanking = false;
    float m_sidestep = 0.0f; // seconds left stepping out of a friend's way
    bool findCover(Npc& npc, const glm::vec3& threat);
    glm::vec3 m_cover{0.0f};
    bool m_hasCover = false, m_inCover = false;
    float m_coverCheck = 0.0f; // s until it looks at its cover again
    float m_toCover = 0.0f;    // s spent getting to the current spot
    glm::vec3 m_badCover{0.0f};
    float m_badCoverFor = 0.0f; // s it still skips m_badCover (a spot it couldn't reach)
};

/// The squad is falling back (Squad::retreating): runs to its place round the regroup point,
/// facing the threat, and doesn't fire. Beats Engage.
class RetreatGoal : public Goal {
public:
    const char* name() const override { return "Retreat"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    void exit(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
};

/// Runs away: a civilian (no weapon) from a threat it knows of, a gunshot it heard or
/// rounds flying past, within fleeRange; an armed NPC with no squad mates left from its
/// threat once its health is below woundedBelow. It runs fleeDistance away from it, and
/// again while it is still near, until nothing has troubled it for calmAfter. Beats
/// everything else.
class FleeGoal : public Goal {
public:
    const char* name() const override { return "Flee"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    void exit(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    float fleeRange = 50.0f;    ///< m: a threat or a shot this close makes a civilian run (once running, it keeps on till 1.6 times this)
    float fleeDistance = 40.0f; ///< m it runs each time, away from what scared it
    float calmAfter = 8.0f;     ///< s since it last perceived the danger before it stops
    float woundedBelow = 0.3f;  ///< share of max health below which an armed loner runs
    int fled = 0;               ///< times it started running (tests)

private:
    /// What it runs from, if anything (into `at`).
    bool danger(Npc& npc, glm::vec3& at) const;
    glm::vec3 m_to{0.0f};
    float m_replan = 0.0f;
    bool m_running = false;     // (fleeRange stretches while it runs)
    float m_logged = -1e9f;     // Perception::clock() of its last "flees" log line
};

/// Searches for a threat that got away: its last known position, then points around it.
class SearchGoal : public Goal {
public:
    const char* name() const override { return "Search"; }
    float score(Npc& npc) override;
    void enter(Npc& npc) override;
    bool update(Npc& npc, float dt) override;
    int done = 0; ///< searches finished (tests)

private:
    const struct Known* pick(Npc& npc) const;
    uint64_t m_target = 0;
    glm::vec3 m_center{0.0f};
    int m_point = 0;        ///< 0: going to the last known position; then search points
    float m_look = -1.0f;   ///< < 0: moving; else seconds of looking left
    std::map<uint64_t, float> m_searched; ///< entity -> lastPerceived when searched
};

} // namespace savanna
