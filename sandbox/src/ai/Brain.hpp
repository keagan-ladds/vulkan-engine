#pragma once

// =============================================================================
// Brain - goals scored from memory, the best one runs
// (docs/19-npc-architecture.md, "The brain").
//
// Every `thinkInterval` the brain asks each Goal for a score (0-1) and runs
// the best; a goal only takes over from the running one when it beats it by
// `hysteresis`, or when the running one reports it is done. A goal's update()
// is a small script: move, face, fire, look around. New behaviour = a new Goal
// subclass in Goals.cpp and a line in makeGoals().
// =============================================================================

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <vector>

namespace savanna {

class Npc;

/// One thing an NPC can be doing (patrol, engage...).
class Goal {
public:
    virtual ~Goal() = default;
    /// Its name ("Patrol") for logs, tests and the overlay.
    virtual const char* name() const = 0;
    /// How much it wants to run now: 0 (not at all) to 1. Called every think.
    virtual float score(Npc& npc) = 0;
    /// It takes over.
    virtual void enter(Npc&) {}
    /// Runs every frame while it is the current goal. Return false when done
    /// (the brain picks again at once).
    virtual bool update(Npc& npc, float dt) = 0;
    /// Another goal takes over (or it finished).
    virtual void exit(Npc&) {}
};

/// The goals an NPC can pick between: Patrol, Watch, Investigate, Engage, Search
/// (Goals.cpp), plus the squad's FollowOrder once it has a Squad.
std::vector<std::unique_ptr<Goal>> makeGoals();

/// Picks and runs an NPC's goals (owned by the Npc).
class Brain {
public:
    float thinkInterval = 0.25f; ///< s between scorings
    float hysteresis = 0.05f;    ///< how much a goal must beat the running one by to take over

    /// Starts with `goals` (makeGoals()).
    explicit Brain(std::vector<std::unique_ptr<Goal>> goals) : m_goals(std::move(goals)) {}

    /// Scores (every thinkInterval) and runs the current goal.
    void update(Npc& npc, float dt);
    /// Drops the current goal (exit()) and picks again next update.
    void reset(Npc& npc);

    /// The running goal, or null.
    const Goal* current() const { return m_current; }
    /// The running goal's name, or "none".
    const char* currentName() const { return m_current ? m_current->name() : "none"; }
    /// Every goal with its latest score, "Patrol 0.10 Engage 0.90 ..." (the overlay).
    std::string scores() const;
    /// The goal called `name`, or null (tests).
    Goal* find(const std::string& name) const;
    /// How many times the current goal changed (tests).
    int switches() const { return m_switches; }

private:
    void think(Npc& npc);
    std::vector<std::unique_ptr<Goal>> m_goals;
    std::vector<float> m_scores;
    Goal* m_current = nullptr;
    float m_untilThink = 0.0f;
    int m_switches = 0;
};

} // namespace savanna
