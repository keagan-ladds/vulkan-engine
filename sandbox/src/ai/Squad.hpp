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
//     search sends each member to its own side of the last known position;
//   - orders: a Site sends its reserve squads where it's attacked, and a
//     patrol (a squad with a route) that comes near a hostile Site sizes it
//     up (courage): it attacks
//     it or goes round it and reports it to its own side's nearest site. The
//     leader carries an order out (OrderGoal); the others follow.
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
    /// Other NPCs leave it alone while any member lives.
    std::string vehicle;
    float tokenTime = 4.0f;      ///< s a member keeps its token before passing it on
    float spacing = 3.0f;        ///< m between members in the wedge
    /// A reserve: it stays home (no route) until its Site sends it (Site::sendReserves),
    /// and doesn't size up sites on its own.
    bool reserve = false;
    /// It attacks a hostile site when its strength() is at least the site's times
    /// this; else it goes round it and reports it. 0 = always attacks.
    float courage = 1.0f;

    /// What the squad has been told to do, beyond its route.
    enum class Order {
        None,      ///< its route (or stay put)
        Assault,   ///< take a hostile site: go there and fight
        Reinforce, ///< help a friendly site: go where it was attacked
    };
    /// Gives the squad an order: the leader goes to `where` (running; a vehicle if far) and
    /// then looks round there; the others follow.
    void order(Order what, const glm::vec3& where);
    /// Its order now.
    Order currentOrder() const { return m_order; }
    /// Where its order sends it.
    glm::vec3 orderTarget() const { return m_orderAt; }
    /// The order is done (or called off).
    void clearOrder();
    /// How strong it is: members alive, each counted by its share of health (0..1).
    float strength();
    int assaults = 0; ///< hostile sites it decided to attack (tests)
    int bypasses = 0; ///< hostile sites it went round and reported (tests)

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

    // --- Off-screen (Director.hpp) -------------------------------------------------------
    /// Asleep: its members are hidden and the squad moves as a token (advance()).
    bool asleep() const { return m_asleep; }
    /// Where the squad is: its token while asleep, else its leader (its own position without members).
    glm::vec3 position();
    /// The way it is heading while asleep (a unit vector in the ground plane).
    glm::vec3 heading() const { return m_tokenDir; }
    /// Moving as a token in a vehicle (its leader was driving when it fell asleep).
    bool riding() const { return m_riding; }
    /// Can it sleep now: members alive, none in a fight (a threat perceived in the last
    /// `quiet` seconds) and either all on foot or all in the vehicle its leader drives.
    bool canSleep(float quiet);
    /// Puts every member to sleep (Npc::sleep) and becomes a token at its leader;
    /// a riding squad hides its vehicle and takes it along.
    void sleep();
    /// Wakes the members round the token: on foot the leader there and the others in
    /// their wedge slots behind; riding, the vehicle there, facing heading(), with them
    /// in their seats.
    void wake();
    /// Moves the token on by `dt` seconds (the Director calls this while it sleeps):
    /// along its route (pausing at each waypoint as the route says) or, with an order,
    /// to the order's point (the order is then done).
    /// @param walkSpeed m/s on foot
    /// @param driveSpeed m/s riding
    void advance(float dt, float walkSpeed, float driveSpeed);
    /// Takes `loss` off strength() (a fight settled off-screen): the members who joined
    /// last die first (shown dead round the token, killed by `killer`, an object id),
    /// and what's left of the loss comes off the next one's health.
    void takeLosses(float loss, uint64_t killer);

private:
    struct Report {
        Known what;           ///< as the reporter knew it
        uint64_t from = 0;    ///< the reporting member
        float deliverAt = 0;  ///< squad time
    };
    void refresh();
    void listen();
    void sizeUpSites();

    std::vector<Npc*> m_members;
    std::vector<uint64_t> m_joined;           ///< member ids in the order they joined
    std::vector<Report> m_queue;
    std::map<uint64_t, float> m_lastReport;   ///< entity -> squad time it was last reported
    std::map<uint64_t, float> m_tokens;       ///< member -> squad time its token expires
    std::map<uint64_t, float> m_rest;         ///< member -> until when it lets waiting members go first
    std::map<uint64_t, float> m_waiting;      ///< member -> when it last asked for a token and got none
    float m_time = 0.0f, m_untilRefresh = 0.0f, m_untilListen = 0.0f, m_untilSites = 0.0f;
    Order m_order = Order::None;
    glm::vec3 m_orderAt{0.0f};
    std::vector<uint64_t> m_sizedUp; ///< sites it has already decided about
    // Off-screen token (see sleep()).
    bool m_asleep = false, m_riding = false;
    glm::vec3 m_tokenAt{0.0f}, m_tokenDir{0.0f, 0.0f, -1.0f};
    int m_tokenNext = 0, m_tokenStep = 1; ///< route waypoint it heads for, and the way along (+1 / -1)
    float m_tokenPause = 0.0f;            ///< s left waiting at a waypoint
    uint64_t m_vehicleId = 0;             ///< the vehicle it rides in while asleep
    float m_vehicleLift = 0.0f;           ///< m from the ground to the vehicle's origin
    int m_relayed = 0;
};

} // namespace savanna
