#pragma once

// =============================================================================
// Site - an outpost or camp that a faction holds
// (docs/19-npc-architecture.md, "Routes and sites").
//
// A Site names its garrison (squads), and keeps an alarm:
//   - Calm: nothing going on;
//   - Alert: a garrison member is suspicious (a noise, a half-seen figure),
//     or a patrol reported trouble nearby;
//   - Combat: a garrison member has a threat. Every member learns of it at
//     once (Perception::share), the site's reserve squads go to it, and
//     friendly sites within helpRange send theirs.
// It drops back to Alert after 10 s without a threat, and to Calm after
// calmTime.
//
// Patrols of other factions that come within noticeRange size it up
// (Squad::courage): they attack it, or go round it and report it to their
// nearest site.
//
//   {"type": "Site", "fields": {"faction": "ridge_volunteers", "squads": "Gate guard, Perimeter section"}}
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace savanna {

class Squad;

/// A site's state of alarm (see the top of this file).
enum class Alarm { Calm, Alert, Combat };

/// An Alarm's name for logs and the overlay ("calm", "alert", "combat").
const char* alarmName(Alarm a);

/// An outpost or camp (see the top of this file).
class Site : public ve::GameObject {
public:
    Site();
    void start() override;
    void update(float dt) override;

    std::string faction = "ridge_volunteers"; ///< its faction id (ai/factions.json)
    std::string squads;         ///< its garrison: squad names, comma-separated
    float radius = 30.0f;       ///< m: the ground it holds, round its origin
    float noticeRange = 100.0f; ///< m: patrols this close know it's there and size it up
    float calmTime = 45.0f;     ///< s without trouble before Alert drops back to Calm
    float helpRange = 400.0f;   ///< m: friendly sites this close send their reserves when it fights

    /// Its alarm now.
    Alarm alarm() const { return m_alarm; }
    /// Its faction's index in the FactionTable (-1 if unknown).
    int factionIndex() const;
    /// Its garrison squads that exist.
    std::vector<Squad*> garrison();
    /// How strong it is: its garrison members alive, each counted by its share of health (0..1).
    float strength();
    /// Sends its reserve squads (Squad::reserve) without an order to `where`.
    /// Returns how many went.
    int sendReserves(const glm::vec3& where);
    /// A patrol of its side reports trouble at `where`: the site goes on Alert.
    void report(const glm::vec3& where);

    int alarms = 0;  ///< times it went to Combat (tests)
    int reports = 0; ///< reports it has had from patrols (tests)

    /// The debug draw channel ("AI sites").
    static constexpr const char* kDebugChannel = "AI sites";

private:
    void assess();
    void setAlarm(Alarm a, const std::string& why);

    Alarm m_alarm = Alarm::Calm;
    float m_untilCheck = 0.0f, m_quiet = 0.0f;
};

} // namespace savanna
