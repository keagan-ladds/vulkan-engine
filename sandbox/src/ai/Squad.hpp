#pragma once

// =============================================================================
// Squad - NPCs that work together (docs/19-npc-architecture.md, "Squads").
//
// A Squad is an object of its own; NPCs join it by naming it (Npc::squad).
// It does three things and leaves the rest to each member's brain:
//   - the radio: what one member perceives reaches the others `radioDelay`
//     seconds later (Perception::share), grudges included;
//   - order on the move: the first member alive leads (walks the squad's
//     route), the others follow in a wedge behind (FollowGoal);
//   - order in a fight: only `attackTokens` members fire at once
//     (mayFire); the others flank, and tokens rotate every few seconds. A
//     search sends each member to its own side of the last known position.
// =============================================================================

#include "ai/Perception.hpp"

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace savanna {

class Npc;

/// A group of NPCs (see the top of this file). Its object's name is what Npc::squad names.
class Squad : public ve::GameObject {
public:
    Squad() : GameObject("Squad") {}

    /// The name of an object with a Spline (and a Route) the leader walks ("" = stay put).
    std::string route;
    float radioDelay = 1.0f;     ///< s before a member's report reaches the others
    int attackTokens = 2;        ///< members allowed to fire at once
    /// The name of the squad's vehicle (an object with a DriveSeat): the leader
    /// drives it on a vehicle route, or for a long trip; "" = any free one near.
    std::string vehicle;
    float tokenTime = 4.0f;      ///< s a member keeps its token before passing it on
    float spacing = 3.0f;        ///< m between members in the wedge

    void update(float dt) override;

    /// The members alive, leader first (in the order they joined).
    const std::vector<Npc*>& members();
    /// The leader: the first member alive (null if none).
    Npc* leader();
    /// `npc`'s place in the squad (0 = leader; -1 if not a member).
    int indexOf(const Npc& npc);
    /// Where follower `npc` should stand: its wedge slot behind the leader.
    glm::vec3 slot(Npc& npc);
    /// Whether `npc` may fire now: it holds one of the attack tokens, or gets one if
    /// one is free. Tokens expire after tokenTime, and a member whose token ran out
    /// lets members already waiting go first for the next tokenTime, so they go round.
    bool mayFire(const Npc& npc);
    /// How many tokens are held now (tests).
    int tokensHeld() const { return int(m_tokens.size()); }
    /// Where member `npc` should look on search point `point` around `center` (each
    /// member on its own side; on the navmesh when there is one).
    glm::vec3 searchPoint(Npc& npc, const glm::vec3& center, int point, float radius);
    /// Reports passed on the radio so far (tests).
    int relayed() const { return m_relayed; }

    /// The squad called `name` in `scene`, or null.
    static Squad* find(const ve::Scene& scene, const std::string& name);

private:
    struct Report {
        Known what;           ///< as the reporter knew it
        uint64_t from = 0;    ///< the reporting member
        float deliverAt = 0;  ///< squad time
    };
    void refresh();
    void listen();

    std::vector<Npc*> m_members;
    std::vector<uint64_t> m_joined;           ///< member ids in the order they joined
    std::vector<Report> m_queue;
    std::map<uint64_t, float> m_lastReport;   ///< entity -> squad time it was last reported
    std::map<uint64_t, float> m_tokens;       ///< member -> squad time its token expires
    std::map<uint64_t, float> m_rest;         ///< member -> until when it lets waiting members go first
    std::map<uint64_t, float> m_waiting;      ///< member -> when it last asked for a token and got none
    float m_time = 0.0f, m_untilRefresh = 0.0f, m_untilListen = 0.0f;
    int m_relayed = 0;
};

} // namespace savanna
