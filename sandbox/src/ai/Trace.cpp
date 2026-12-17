#include "ai/Trace.hpp"

#include "Player.hpp"
#include "Vehicles.hpp"
#include "ai/Brain.hpp"
#include "ai/Combat.hpp"
#include "ai/Director.hpp"
#include "ai/Faction.hpp"
#include "ai/Goals.hpp"
#include "ai/Npc.hpp"
#include "ai/Route.hpp"
#include "ai/Site.hpp"
#include "ai/Squad.hpp"

#include <ve/core/Engine.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Transform.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Terrain.hpp>

#include <cmath>
#include <cstdio>

namespace savanna {

AiTrace* AiTrace::s_instance = nullptr;

namespace {

double r2(float v)
{
    return std::round(double(v) * 100.0) / 100.0;
}

} // namespace

AiTrace::AiTrace(const std::string& path) : GameObject("AI trace"), m_out(path)
{
    if (!m_out) ve::log::warn("AiTrace: can't write {}", path);
    if (const auto s = ve::env::get("SAVANNA_AI_TRACE_SECONDS")) seconds = std::strtof(std::string(*s).c_str(), nullptr);
    s_instance = this;
}

AiTrace::~AiTrace()
{
    if (s_instance == this) s_instance = nullptr;
}

void AiTrace::note(const std::string& line)
{
    if (s_instance) s_instance->m_notes.push_back(line);
}

bool AiTrace::writeMap()
{
    // Walkable cells: a navmesh point within a cell's reach at the ground's height.
    const ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    if (!nav || !nav->ready() || nav->progress() < 1.0f) return false;
    glm::vec4 area(0.0f);
    if (const auto a = ve::env::get("SAVANNA_AI_TRACE_AREA");
        !a || std::sscanf(std::string(*a).c_str(), "%f,%f,%f,%f", &area.x, &area.y, &area.z, &area.w) != 4) {
        glm::vec3 c(0.0f);
        bool found = false;
        scene().forEachActive<Site>([&](Site& s) {
            if (!found) c = s.transform().position(), found = true;
        });
        if (!found)
            scene().forEachActive<Player>([&](Player& p) { c = p.transform().position(); });
        area = {c.x - 80.0f, c.z - 80.0f, c.x + 80.0f, c.z + 80.0f};
    }
    const float cell = 0.5f;
    const int w = std::max(1, int((area.z - area.x) / cell)), h = std::max(1, int((area.w - area.y) / cell));
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    ve::Json rows = ve::Json::array();
    for (int j = 0; j < h; ++j) {
        std::string row(size_t(w), '.');
        for (int i = 0; i < w; ++i) {
            const float x = area.x + (float(i) + 0.5f) * cell, z = area.y + (float(j) + 0.5f) * cell;
            const float y = terrain ? terrain->height(x, z) : 0.0f;
            if (const auto q = nav->nearestPoint({x, y, z}, {0.3f, 1.0f, 0.3f}); q && std::abs(q->x - x) < 0.3f && std::abs(q->z - z) < 0.3f)
                row[size_t(i)] = '#';
        }
        rows.push_back(std::move(row));
    }
    // Splines (roads, patrol routes), sampled every 2 m: name, whether it's a Route, the points.
    ve::Json paths = ve::Json::array();
    scene().forEachActive<ve::Spline>([&](ve::Spline& sp) {
        const auto path = sp.path();
        if (!path || path->length() <= 0.0f) return;
        ve::Json points = ve::Json::array();
        for (float d = 0.0f;; d = std::min(d + 2.0f, path->length())) {
            const glm::vec3 p = path->at(d).position;
            points.push_back({r2(p.x), r2(p.z)});
            if (d >= path->length()) break;
        }
        paths.push_back({sp.gameObject().name(), sp.gameObject().getComponent<Route>() != nullptr, std::move(points)});
    });
    ve::Json map = {{"x0", area.x}, {"z0", area.y}, {"cell", cell}, {"w", w}, {"h", h}, {"rows", std::move(rows)}, {"paths", std::move(paths)}};
    if (const Director* d = Director::find(scene())) map["director"] = {r2(d->sleepRange), r2(d->wakeRange), r2(d->meetRange)};
    m_out << ve::Json{{"map", std::move(map)}}.dump() << '\n';
    return true;
}

void AiTrace::update(float dt)
{
    if (!m_out) return;
    if (!m_mapped) {
        // Wait for the navmesh (at most 20 s), then draw the map once.
        m_mapWait += dt;
        if (!writeMap() && m_mapWait < 20.0f) return;
        m_mapped = true;
    }
    m_time += dt;
    if (seconds > 0.0f && m_time >= seconds) {
        m_out.flush();
        engine().quit();
        return;
    }
    if ((m_untilFrame -= dt) > 0.0f) return;
    m_untilFrame += interval;

    ve::Json npcs = ve::Json::array(), vehicles = ve::Json::array(), sites = ve::Json::array(), shots = ve::Json::array();
    scene().forEachActive<Npc>([&](Npc& n) {
        const glm::vec3 p = n.transform().position(), f = n.transform().forward();
        const Faction* fac = n.getComponent<Faction>();
        const float hp = n.health().current / std::max(n.health().max, 1.0f);
        const auto* engage = dynamic_cast<const EngageGoal*>(n.brain().current());
        npcs.push_back({n.name(), fac ? fac->id : std::string(), r2(p.x), r2(p.z), r2(f.x), r2(f.z), n.brain().currentName(),
                        r2(hp), n.dead(), n.mounted(), engage && engage->inCover()});
        if (const Weapon* w = n.weapon()) {
            int& seen = m_shots[n.id()];
            if (w->shotsFired != seen) {
                seen = w->shotsFired;
                if (const Shot* s = w->lastShot()) shots.push_back({r2(s->from.x), r2(s->from.z), r2(s->to.x), r2(s->to.z), s->wounded});
            }
        }
    });
    scene().forEachActive<DriveSeat>([&](DriveSeat& d) {
        const ve::Transform& t = d.gameObject().transform();
        const glm::vec3 p = t.position(), f = t.forward();
        vehicles.push_back({d.gameObject().name(), r2(p.x), r2(p.z), r2(f.x), r2(f.z)});
    });
    scene().forEachActive<Site>([&](Site& s) {
        const glm::vec3 p = s.transform().position();
        sites.push_back({s.name(), s.faction, r2(p.x), r2(p.z), r2(s.radius), alarmName(s.alarm())});
    });
    ve::Json tokens = ve::Json::array(); // squads asleep off-screen (Director.hpp)
    scene().forEachActive<Squad>([&](Squad& s) {
        if (!s.asleep() || s.members().empty()) return;
        const glm::vec3 p = s.position(), f = s.heading();
        const Faction* fac = s.leader()->getComponent<Faction>();
        tokens.push_back({s.name(), fac ? fac->id : std::string(), r2(p.x), r2(p.z), r2(f.x), r2(f.z), int(s.members().size()),
                          r2(s.strength()), s.riding()});
    });
    ve::Json frame = {{"t", r2(m_time)}, {"npcs", std::move(npcs)}, {"vehicles", std::move(vehicles)}, {"sites", std::move(sites)},
                      {"shots", std::move(shots)}, {"tokens", std::move(tokens)}};
    ve::Json players = ve::Json::array();
    scene().forEachActive<Player>([&](Player& p) { players.push_back({r2(p.transform().position().x), r2(p.transform().position().z)}); });
    frame["players"] = std::move(players);
    if (!m_notes.empty()) frame["notes"] = std::move(m_notes);
    m_notes.clear();
    m_out << frame.dump() << '\n' << std::flush; // (readable while it records)
}

} // namespace savanna
