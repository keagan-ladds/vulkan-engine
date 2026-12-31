#include "ai/Site.hpp"

#include "ai/Combat.hpp"
#include "ai/Faction.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Squad.hpp"
#include "ai/Trace.hpp"

#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/debug/Debug.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Transform.hpp>

#include <algorithm>

namespace savanna {

VE_REGISTER_TYPE(Site, "Site")
{
    t.category("AI");
    t.field("faction", &Site::faction).choices(factionChoices).tooltip("the faction holding it (ai/factions.json id)");
    t.field("squads", &Site::squads).list(",").choices(ve::objectChoices<Squad>).tooltip("its garrison");
    t.field("radius", &Site::radius).range(1.0f, 500.0f).tooltip("m: the ground it holds");
    t.field("noticeRange", &Site::noticeRange).range(0.0f, 1000.0f).tooltip("m: patrols this close size it up");
    t.field("calmTime", &Site::calmTime).range(0.0f, 600.0f).tooltip("s without trouble before Alert drops to Calm");
    t.field("helpRange", &Site::helpRange).range(0.0f, 5000.0f).tooltip("m: friendly sites this close send their reserves when it fights");
    t.field("captureTime", &Site::captureTime).range(0.0f, 600.0f).tooltip("s a hostile squad must hold it, its garrison all dead, to take it");
}

const char* alarmName(Alarm a)
{
    switch (a) {
    case Alarm::Calm: return "calm";
    case Alarm::Alert: return "alert";
    case Alarm::Combat: return "combat";
    }
    return "?";
}

namespace {

void siteLog(const Site& s, const std::string& line)
{
    AiTrace::note(s.name() + ": " + line);
    static const bool on = ve::env::get("SAVANNA_AI_LOG").has_value();
    if (on) ve::log::info("[ai] site {}: {}", s.name(), line);
}

std::vector<std::string> splitNames(const std::string& list)
{
    std::vector<std::string> out;
    size_t from = 0;
    while (from <= list.size()) {
        size_t to = list.find(',', from);
        if (to == std::string::npos) to = list.size();
        std::string name = list.substr(from, to - from);
        const size_t a = name.find_first_not_of(' '), b = name.find_last_not_of(' ');
        if (a != std::string::npos) out.push_back(name.substr(a, b - a + 1));
        from = to + 1;
    }
    return out;
}

} // namespace

Site::Site() : GameObject("Site")
{
    addComponent<Faction>();
}

void Site::start()
{
    if (auto* f = getComponent<Faction>()) f->id = faction;
}

int Site::factionIndex() const
{
    return FactionTable::get().index(faction);
}

std::vector<Squad*> Site::garrison()
{
    std::vector<Squad*> out;
    for (const std::string& name : splitNames(squads))
        if (Squad* s = Squad::find(scene(), name)) out.push_back(s);
    return out;
}

float Site::strength()
{
    float total = 0.0f;
    for (Squad* s : garrison()) total += s->strength();
    return total;
}

int Site::sendReserves(const glm::vec3& where)
{
    int sent = 0;
    for (Squad* s : garrison())
        if (s->reserve && s->currentOrder() == Squad::Order::None && s->leader()) {
            s->order(Squad::Order::Reinforce, where);
            ++sent;
        }
    if (sent) siteLog(*this, "sends " + std::to_string(sent) + " reserve squad(s)");
    return sent;
}

void Site::report(const glm::vec3& where)
{
    ++reports;
    m_quiet = 0.0f;
    if (m_alarm == Alarm::Calm) setAlarm(Alarm::Alert, "a patrol reports trouble");
    (void)where;
}

void Site::setAlarm(Alarm a, const std::string& why)
{
    if (a == m_alarm) return;
    m_alarm = a;
    siteLog(*this, std::string(alarmName(a)) + " (" + why + ")");
}

void Site::update(float dt)
{
    if ((m_untilCheck -= dt) > 0.0f) return;
    m_untilCheck = 0.5f;
    m_quiet += 0.5f;
    checkCapture(0.5f);
    assess();
    if (ve::debug::enabled(kDebugChannel)) {
        const glm::vec3 c = transform().position();
        const glm::vec3 colour = m_alarm == Alarm::Combat ? glm::vec3(1, 0.2f, 0.1f) : m_alarm == Alarm::Alert ? glm::vec3(1, 0.8f, 0.1f) : glm::vec3(0.3f, 0.9f, 0.4f);
        for (int i = 0; i < 32; ++i) {
            const float a = 6.2831853f * float(i) / 32.0f, b = 6.2831853f * float(i + 1) / 32.0f;
            ve::debug::line(c + radius * glm::vec3(std::cos(a), 0.5f / radius, std::sin(a)), c + radius * glm::vec3(std::cos(b), 0.5f / radius, std::sin(b)),
                            glm::vec4(colour, 1.0f), {.duration = 0.5f});
        }
        ve::debug::text(c + glm::vec3(0.0f, 4.0f, 0.0f), name() + ": " + alarmName(m_alarm), glm::vec4(colour, 1.0f), {.duration = 0.5f});
    }
}

bool Site::defended()
{
    const glm::vec3 at = transform().position();
    const auto near = [&](const glm::vec3& p) { return glm::length(glm::vec2(p.x - at.x, p.z - at.z)) <= radius * 1.5f; };
    for (Squad* s : garrison()) {
        if ((s->unloaded() || s->asleep()) && s->count() > 0 && near(s->position())) return true; // (off-screen: its token)
        for (Npc* m : s->members())
            if (near(m->transform().position())) return true;
    }
    return false;
}

Site* Site::at(ve::Scene& scene, const glm::vec3& p)
{
    Site* found = nullptr;
    scene.forEachActive<Site>([&](Site& s) {
        const glm::vec3 c = s.transform().position();
        if (!found && glm::length(glm::vec2(p.x - c.x, p.z - c.z)) <= s.radius) found = &s;
    });
    return found;
}

void Site::checkCapture(float dt)
{
    // None of the garrison alive on its ground (dead, run off or sent away), and an armed squad
    // hostile to it holding the ground: it changes hands.
    const glm::vec3 at = transform().position();
    if (defended()) {
        m_capturer = 0;
        return;
    }
    const int mine = factionIndex();
    const FactionTable& table = FactionTable::get();
    Squad* taker = nullptr;
    scene().forEachActive<Squad>([&](Squad& s) {
        const int theirs = s.factionIndex();
        if (taker || theirs < 0 || theirs == mine || (mine >= 0 && !table.hostile(theirs, mine))) return;
        const glm::vec3 p = s.position();
        if (s.count() == 0 || glm::length(glm::vec2(p.x - at.x, p.z - at.z)) > radius || !s.armed()) return;
        taker = &s;
    });
    if (!taker || taker->id() != m_capturer) {
        m_capturer = taker ? taker->id() : 0;
        m_holding = 0.0f;
        return;
    }
    if ((m_holding += dt) < captureTime) return;
    // Taken: its faction, its garrison, its alarm.
    const std::string was = faction;
    faction = taker->faction();
    if (auto* f = getComponent<Faction>()) f->id = faction;
    squads = taker->name();
    m_takenBy = taker->name();
    m_capturer = 0;
    m_holding = 0.0f;
    ++captures;
    m_alarm = Alarm::Alert;
    m_quiet = 0.0f;
    siteLog(*this, "taken by " + taker->name() + " (" + was + " to " + faction + ")");
    taker->takePost(at);
}

void Site::assess()
{
    // What the garrison knows: a threat (Combat) or something odd (Alert).
    const Known* threat = nullptr;
    bool odd = false;
    const std::vector<Squad*> squadsNow = garrison();
    for (Squad* s : squadsNow)
        for (Npc* m : s->members()) {
            const Perception& p = m->perception();
            if (const Known* k = p.bestThreat(); k && p.clock() - k->lastPerceived < 3.0f && (!threat || k->lastPerceived > threat->lastPerceived))
                threat = k;
            if (const auto d = p.disturbance(); d && p.clock() - d->time < 10.0f) odd = true;
            for (const Known& k : p.known())
                if (k.hostile() && k.awareness >= 0.25f && p.clock() - k.lastPerceived < 10.0f) odd = true;
        }

    if (threat) {
        m_quiet = 0.0f;
        if (m_alarm != Alarm::Combat) {
            ++alarms;
            setAlarm(Alarm::Combat, "a threat");
            // Everyone in the garrison knows at once; the reserves go; friends nearby send theirs.
            const Known shared = *threat;
            for (Squad* s : squadsNow)
                for (Npc* m : s->members()) m->perception().share(shared);
            sendReserves(shared.position);
            const int mine = factionIndex();
            scene().forEachActive<Site>([&](Site& other) {
                if (&other != this && other.factionIndex() == mine &&
                    glm::distance(other.transform().position(), transform().position()) < helpRange)
                    other.sendReserves(shared.position);
            });
        }
        return;
    }
    if (odd) {
        m_quiet = std::min(m_quiet, 0.0f);
        if (m_alarm == Alarm::Calm) setAlarm(Alarm::Alert, "something odd");
        if (m_alarm != Alarm::Combat) return;
    }
    if (m_alarm == Alarm::Combat && m_quiet > 10.0f) setAlarm(Alarm::Alert, "no threat for 10 s");
    else if (m_alarm == Alarm::Alert && m_quiet > calmTime) setAlarm(Alarm::Calm, "quiet");
}

} // namespace savanna
