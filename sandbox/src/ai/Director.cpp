#include "ai/Director.hpp"

#include "Player.hpp"
#include "ai/Faction.hpp"
#include "ai/Npc.hpp"
#include "ai/Perception.hpp"
#include "ai/Squad.hpp"
#include "ai/Trace.hpp"

#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Time.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace savanna {

VE_REGISTER_TYPE(Director, "AI director")
{
    t.category("AI");
    t.field("sleepRange", &Director::sleepRange).range(0.0f, 5000.0f).tooltip("m from the nearest player beyond which a calm squad sleeps");
    t.field("wakeRange", &Director::wakeRange).range(0.0f, 5000.0f).tooltip("m from the nearest player within which a sleeping squad wakes");
    t.field("meetRange", &Director::meetRange).range(0.0f, 500.0f).tooltip("m: hostile squads this close meet");
    t.field("walkSpeed", &Director::walkSpeed).range(0.0f, 10.0f).tooltip("m/s of a sleeping squad on foot");
    t.field("driveSpeed", &Director::driveSpeed).range(0.0f, 60.0f).tooltip("m/s of a sleeping squad in its vehicle");
    t.field("unloadRange", &Director::unloadRange).range(0.0f, 20000.0f).tooltip("m: sleeping squads' members unload beyond this (0: the world streamer's)");
    t.field("loadRange", &Director::loadRange).range(0.0f, 20000.0f).tooltip("m: unloaded squads load again within this");
    t.field("quietTime", &Director::quietTime).range(0.0f, 600.0f).tooltip("s without a threat before a squad may sleep");
}

Director* Director::find(const ve::Scene& scene)
{
    Director* found = nullptr;
    scene.forEachActive<Director>([&](Director& d) {
        if (!found) found = &d;
    });
    return found;
}

void Director::note(const std::string& line) const
{
    AiTrace::note("director: " + line);
    static const bool on = ve::env::get("SAVANNA_AI_LOG").has_value();
    if (on) ve::log::info("[ai] {:.1f} s director: {}", double(time().time), line);
}

namespace {


std::string fmt2(float v)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", double(v));
    return b;
}

} // namespace

void Director::settle(Squad& a, Squad& b)
{
    const float A = a.strength(), B = b.strength();
    Squad& winner = A >= B ? a : b;
    Squad& loser = A >= B ? b : a;
    const float W = std::max(A, B), L = std::min(A, B);
    const float left = std::sqrt(std::max(0.0f, W * W - L * L));
    const uint64_t byWinner = winner.leaderId(), byLoser = loser.leaderId();
    loser.takeLosses(L, byWinner);
    winner.takeLosses(W - left, byLoser);
}

void Director::update(float dt)
{
    m_clock += dt;
    m_elapsed += dt;
    if (m_elapsed < interval) return;
    const float step = m_elapsed;
    m_elapsed = 0.0f;

    std::vector<glm::vec3> players;
    scene().forEachActive<Player>([&](Player& p) { players.push_back(p.transform().position()); });
    if (players.empty()) return;
    const auto away = [&](const glm::vec3& p) { // horizontal distance to the nearest player
        float best = std::numeric_limits<float>::infinity();
        for (const glm::vec3& q : players) best = std::min(best, glm::length(glm::vec2(p.x - q.x, p.z - q.z)));
        return best;
    };

    // Unloading: with the WorldStreamer's ranges unless set.
    float unloadAt = unloadRange, loadAt = loadRange;
    if (const ve::WorldStreamer* ws = ve::WorldStreamer::find(scene()); ws && unloadAt <= 0.0f) {
        loadAt = std::max(ws->loadDistance, wakeRange + 20.0f);
        unloadAt = std::max({ws->loadDistance * std::max(ws->unloadFactor, 1.0f), sleepRange + 20.0f, loadAt * 1.2f});
    }

    // Squads: sleep far away, move as tokens, unload further still, wake near a player.
    std::vector<Squad*> squads;
    scene().forEachActive<Squad>([&](Squad& s) {
        if (s.count() > 0) squads.push_back(&s);
    });
    for (Squad* s : squads) {
        if (s->asleep()) {
            s->advance(step, walkSpeed, driveSpeed);
            const float d = away(s->position());
            if (unloadAt > 0.0f && !s->unloaded() && d > unloadAt) {
                s->unload();
                ++unloads;
            } else if (s->unloaded() && (d < loadAt || unloadAt <= 0.0f)) {
                s->load();
                ++loads;
            } else if (d < wakeRange && !s->unloaded() && s->canWake()) { // (no navmesh there yet: it waits)
                s->wake();
                m_heldUntil[s->id()] = m_clock + quietTime;
                ++wakes;
                note(s->name() + " wakes, " + std::to_string(int(d)) + " m from a player");
            }
        } else if (const float d = away(s->position());
                   d > sleepRange && m_clock >= m_heldUntil[s->id()] && s->canSleep(quietTime)) {
            s->sleep();
            ++sleeps;
            note(s->name() + " goes off-screen, " + std::to_string(int(d)) + " m from a player" + (s->riding() ? ", riding" : ""));
        }
    }

    // Meetings: hostile squads close together, at least one of them asleep.
    const FactionTable& table = FactionTable::get();
    for (size_t i = 0; i < squads.size(); ++i)
        for (size_t j = i + 1; j < squads.size(); ++j) {
            Squad& a = *squads[i];
            Squad& b = *squads[j];
            if ((!a.asleep() && !b.asleep()) || a.count() == 0 || b.count() == 0) continue;
            const int fa = a.factionIndex(), fb = b.factionIndex();
            if (fa < 0 || fb < 0 || !(table.hostile(fa, fb) || table.hostile(fb, fa))) continue;
            if (glm::distance(a.position(), b.position()) > meetRange) continue;
            if (a.asleep() && b.asleep()) {
                const float A = a.strength(), B = b.strength();
                settle(a, b);
                ++battles;
                note(a.name() + " (" + fmt2(A) + ") meets " + b.name() + " (" + fmt2(B) + ") off-screen: " +
                     (A >= B ? a.name() : b.name()) + " wins with " + fmt2(A >= B ? a.strength() : b.strength()) + " left");
            } else { // the sleeper wakes and it's fought in full
                // (Both stay awake a while: neither may have seen the other yet.)
                Squad& sleeper = a.asleep() ? a : b;
                if (!sleeper.canWake()) continue; // (it waits for a navmesh)
                sleeper.wake();
                m_heldUntil[a.id()] = m_heldUntil[b.id()] = m_clock + quietTime;
                ++wakes;
                note(sleeper.name() + " wakes: it meets " + (a.asleep() ? b.name() : a.name()));
            }
        }

    // NPCs of no squad, on foot: sleep and wake where they stand.
    scene().forEachActive<Npc>([&](Npc& n) {
        if (n.dead() || n.mounted() || n.squadObject()) return;
        const Known* t = n.perception().bestThreat();
        if (t && n.perception().clock() - t->lastPerceived < quietTime) return;
        if (away(n.transform().position()) <= sleepRange) return;
        n.sleep();
        m_loners.push_back(n.id());
        ++sleeps;
    });
    std::erase_if(m_loners, [&](uint64_t id) {
        auto* n = dynamic_cast<Npc*>(scene().findById(id));
        if (!n || n->isDestroyed() || !n->asleep()) return true;
        if (away(n->transform().position()) >= wakeRange) return false;
        const glm::vec3 f = n->transform().forward();
        n->wake(n->transform().position(), std::atan2(-f.x, -f.z));
        ++wakes;
        return true;
    });
}

} // namespace savanna
