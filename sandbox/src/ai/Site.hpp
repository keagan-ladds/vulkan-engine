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
// With none of its garrison alive on its ground (within 1.5 radius: dead, run
// off or sent away), an armed squad hostile to it that holds its ground
// (within radius) for captureTime takes it: the site goes
// over to that squad's faction and the squad becomes its garrison
// (Squad::takePost). Its old side's patrols then size it up like any other.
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
    float captureTime = 5.0f;   ///< s an armed hostile squad must hold its ground, with none of its garrison alive on it, to take it

    /// Its alarm now.
    Alarm alarm() const { return m_alarm; }
    /// Its faction's index in the FactionTable (-1 if unknown).
    int factionIndex() const;
    /// Its garrison squads that exist.
    std::vector<Squad*> garrison();
    /// Whether any of its garrison is alive on its ground (within 1.5 times radius; a
    /// squad off-screen by its token). Not: it can be taken (see the top of this file).
    bool defended();
    /// The site whose ground (radius) `p` is on (the first if several); null if none.
    static Site* at(ve::Scene& scene, const glm::vec3& p);
    /// How strong it is: its garrison members alive, each counted by its share of health (0..1).
    float strength();
    /// Sends its reserve squads (Squad::reserve) without an order to `where`.
    /// Returns how many went.
    int sendReserves(const glm::vec3& where);
    /// A patrol of its side reports trouble at `where`: the site goes on Alert.
    void report(const glm::vec3& where);

    int alarms = 0;  ///< times it went to Combat (tests)
    int reports = 0; ///< reports it has had from patrols (tests)
    int captures = 0; ///< times it changed hands (tests)
    /// Who took it last ("" if nobody has): the squad's name.
    const std::string& takenBy() const { return m_takenBy; }

    /// The debug draw channel ("AI sites").
    static constexpr const char* kDebugChannel = "AI sites";

private:
    void assess();
    void checkCapture(float dt);
    void setAlarm(Alarm a, const std::string& why);

    Alarm m_alarm = Alarm::Calm;
    float m_untilCheck = 0.0f, m_quiet = 0.0f;
    uint64_t m_capturer = 0; // the squad holding its ground there (none of the garrison alive)
    float m_holding = 0.0f;  // s it has
    std::string m_takenBy;
};

} // namespace savanna
