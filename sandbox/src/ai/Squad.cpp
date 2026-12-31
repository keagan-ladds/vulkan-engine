#include "ai/Squad.hpp"

#include "Vehicles.hpp"
#include "ai/Npc.hpp"
#include "ai/Combat.hpp"
#include "ai/Site.hpp"
#include "ai/Driving.hpp"
#include "ai/Faction.hpp"
#include "ai/Goals.hpp"
#include "ai/Trace.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Time.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Terrain.hpp>

#include <algorithm>
#include <cmath>

namespace savanna {

VE_REGISTER_TYPE(Squad, "Squad")
{
    t.category("AI");
    t.field("route", &Squad::route).choices(ve::objectChoices<ve::Spline>).tooltip("the name of an object with a Spline (and a Route) the leader walks");
    t.field("radioDelay", &Squad::radioDelay).range(0.0f, 30.0f).tooltip("s before a member's report reaches the others");
    t.field("attackTokens", &Squad::attackTokens).tooltip("members allowed to fire at once");
    t.field("vehicle", &Squad::vehicle).choices(ve::objectChoices<DriveSeat>).tooltip("the squad's vehicle (an object with a DriveSeat); empty = any free one near");
    t.field("tokenTime", &Squad::tokenTime).range(0.5f, 30.0f).tooltip("s a member keeps its token");
    t.field("spacing", &Squad::spacing).range(0.5f, 20.0f).tooltip("m between members in the wedge");
    t.field("reserve", &Squad::reserve).tooltip("stays home until its Site sends it");
    t.field("courage", &Squad::courage).range(0.0f, 10.0f).tooltip("attacks a hostile site at least 1/courage as strong as itself; else goes round and reports");
}

Squad* Squad::find(const ve::Scene& scene, const std::string& name)
{
    Squad* found = nullptr;
    if (name.empty()) return nullptr;
    scene.forEachActive<Squad>([&](Squad& s) {
        if (!found && s.name() == name) found = &s;
    });
    return found;
}

void Squad::refresh()
{
    // Members: NPCs naming this squad, alive, in the order they first joined (asleep ones,
    // hidden from forEachActive, by id).
    scene().forEachActive<Npc>([&](Npc& n) {
        if (n.squad == name() && !n.dead() && std::find(m_joined.begin(), m_joined.end(), n.id()) == m_joined.end())
            m_joined.push_back(n.id());
    });
    m_members.clear();
    for (uint64_t id : m_joined) {
        auto* n = dynamic_cast<Npc*>(scene().findById(id));
        if (n && !n->isDestroyed() && n->squad == name() && !n->dead()) m_members.push_back(n);
    }
    if (!m_members.empty()) {
        if (const Faction* f = m_members.front()->getComponent<Faction>(); f && !f->id.empty()) m_faction = f->id;
        if (!m_homeSet) {
            m_homeSet = true;
            m_home = m_post = m_members.front()->transform().position();
        }
    }
}

bool Squad::armed()
{
    if (m_unloaded) {
        const auto all = ve::DataAssets::get(Npc::kArchetypes);
        for (const MemberRecord& r : m_records)
            if (r.health > 0.0f && all && all->is_object() && all->contains(r.archetype) && (*all)[r.archetype].contains("weapon")) return true;
        return false;
    }
    for (Npc* m : members())
        if (m->weapon() && m->weapon()->enabled) return true;
    return false;
}

void Squad::takePost(const glm::vec3& at)
{
    route.clear();
    m_order = Order::None;
    m_holding = false;
    m_retreating = false;
    m_homeSet = true;
    m_home = m_post = at;
    log("takes up post there");
}

glm::vec3 Squad::post()
{
    if (!m_homeSet) refresh();
    return m_post;
}

glm::vec3 Squad::home()
{
    if (!m_homeSet) refresh();
    return m_home;
}

int Squad::factionIndex() const
{
    return m_faction.empty() ? -1 : FactionTable::get().index(m_faction);
}

int Squad::count()
{
    return m_unloaded ? int(m_records.size()) : int(members().size());
}

uint64_t Squad::leaderId()
{
    if (m_unloaded) return m_records.empty() ? 0 : m_records.front().id;
    Npc* l = leader();
    return l ? l->id() : 0;
}

const RouteView& Squad::routeView()
{
    readRoute(scene(), route, m_route, m_routeVersion);
    return m_route;
}

void Squad::log(const std::string& line) const
{
    AiTrace::note(name() + ": " + line);
    static const bool on = ve::env::get("SAVANNA_AI_LOG").has_value();
    if (on) ve::log::info("[ai] {:.1f} s {}: {}", double(time().time), name(), line);
}

const std::vector<Npc*>& Squad::members()
{
    // (Refreshed by update; refresh now if a member died since.)
    if (std::any_of(m_members.begin(), m_members.end(), [](Npc* n) { return n->dead(); })) refresh();
    return m_members;
}

Npc* Squad::leader()
{
    const auto& m = members();
    return m.empty() ? nullptr : m.front();
}

int Squad::indexOf(const Npc& npc)
{
    const auto& m = members();
    for (size_t i = 0; i < m.size(); ++i)
        if (m[i] == &npc) return int(i);
    return -1;
}

glm::vec3 Squad::slot(Npc& npc)
{
    Npc* lead = leader();
    const int i = indexOf(npc);
    if (!lead || i <= 0) return npc.transform().position();
    // A wedge: 1 back-left, 2 back-right, 3 further back-left...
    const float row = float((i + 1) / 2), side = (i % 2 == 1) ? -1.0f : 1.0f;
    const glm::vec3 local(side * spacing * row * 0.8f, 0.0f, spacing * row); // (+z = behind: forward is -z)
    glm::vec3 p = lead->transform().position() + lead->transform().rotation() * local;
    if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene()))
        if (const auto q = nav->nearestPoint(p, {2.0f, 4.0f, 2.0f})) p = *q;
    return p;
}

bool Squad::mayFire(const Npc& npc)
{
    if (const auto it = m_tokens.find(npc.id()); it != m_tokens.end()) return true;
    const bool full = int(m_tokens.size()) >= std::max(attackTokens, 1);
    // A member whose token just ran out lets one who has been waiting go first.
    const auto rest = m_rest.find(npc.id());
    const bool resting = rest != m_rest.end() && rest->second > m_time;
    const bool othersWait = std::any_of(m_waiting.begin(), m_waiting.end(),
                                        [&](const auto& w) { return w.first != npc.id() && m_time - w.second < 0.5f; });
    if (full || (resting && othersWait)) {
        m_waiting[npc.id()] = m_time;
        return false;
    }
    m_waiting.erase(npc.id());
    m_tokens[npc.id()] = m_time + tokenTime;
    return true;
}

void Squad::returnToken(const Npc& npc)
{
    m_tokens.erase(npc.id());
}

glm::vec3 Squad::searchPoint(Npc& npc, const glm::vec3& center, int point, float radius)
{
    const int n = std::max(1, int(members().size())), i = std::max(0, indexOf(npc));
    // Each member its own sector, a different bearing each time round.
    const float a = 6.2831853f * (float(i) + 0.37f * float(point)) / float(n);
    const float r = radius * (0.5f + 0.25f * float(point % 3));
    glm::vec3 p = center + glm::vec3(std::cos(a), 0.0f, std::sin(a)) * r;
    if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene()))
        if (const auto q = nav->nearestPoint(p, {4.0f, 8.0f, 4.0f})) p = *q;
    return p;
}

void Squad::order(Order what, const glm::vec3& where)
{
    m_order = what;
    m_orderAt = where;
    m_holding = false;
    log(std::string(what == Order::Assault ? "assault" : what == Order::Reinforce ? "reinforce" : "no order") + " ordered");
}

void Squad::clearOrder()
{
    if (m_order != Order::None && route.empty()) { // holds there a while, then goes home
        m_post = m_orderAt;
        m_holdLeft = holdTime;
        m_holding = true;
    }
    m_order = Order::None;
}

float Squad::strength()
{
    float total = 0.0f;
    if (m_unloaded)
        for (const MemberRecord& r : m_records) total += std::clamp(r.health / std::max(r.maxHealth, 1.0f), 0.0f, 1.0f);
    else
        for (Npc* m : members()) total += std::clamp(m->health().current / std::max(m->health().max, 1.0f), 0.0f, 1.0f);
    return total;
}

void Squad::sizeUpSites()
{
    // A patrol near a hostile site: attack it if strong enough, else go round and report it.
    // (Patrols only: guards without a route and reserves stay at their post.)
    if (count() == 0 || reserve || route.empty() || m_order != Order::None) return;
    const int mine = factionIndex();
    if (mine < 0) return;
    const glm::vec3 at = position();
    const FactionTable& table = FactionTable::get();
    std::vector<Site*> hostile;
    scene().forEachActive<Site>([&](Site& site) {
        const int theirs = site.factionIndex();
        if (theirs < 0 || !table.hostile(mine, theirs)) return;
        if (glm::distance(site.transform().position(), at) > site.noticeRange) return;
        if (std::find(m_sizedUp.begin(), m_sizedUp.end(), site.id()) != m_sizedUp.end()) return;
        hostile.push_back(&site);
    });
    for (Site* site : hostile) {
        m_sizedUp.push_back(site->id());
        const float us = strength(), them = site->strength();
        if (us >= courage * them) {
            ++assaults;
            log("sizes up " + site->name() + ": attacks (" + std::to_string(us) + " against " + std::to_string(them) + ")");
            order(Order::Assault, site->transform().position());
            return;
        }
        ++bypasses;
        log("sizes up " + site->name() + ": goes round it and reports (" + std::to_string(us) + " against " + std::to_string(them) + ")");
        // Report it to our side's nearest site.
        Site* home = nullptr;
        float best = 1e9f;
        scene().forEachActive<Site>([&](Site& s) {
            const float d = glm::distance(s.transform().position(), at);
            if (s.factionIndex() == mine && d < best && d < s.helpRange) best = d, home = &s;
        });
        if (home) home->report(site->transform().position());
    }
}

void Squad::listen()
{
    // What members perceive right now goes on the radio (each entity at most once a second).
    for (Npc* m : m_members) {
        const Perception& p = m->perception();
        for (const Known& k : p.known()) {
            if (k.how == Sense::Radio || !k.spotted() || p.clock() - k.lastPerceived > 0.3f) continue;
            if (const auto it = m_lastReport.find(k.id); it != m_lastReport.end() && m_time - it->second < 1.0f) continue;
            m_lastReport[k.id] = m_time;
            m_queue.push_back({k, m->id(), m_time + radioDelay});
        }
    }
}

void Squad::update(float dt)
{
    m_time += dt;
    if ((m_untilRefresh -= dt) <= 0.0f) {
        m_untilRefresh = 1.0f;
        refresh();
    }
    if (m_holding) { // where an order sent it: home once it has been quiet long enough
        bool quiet = true;
        for (Npc* m : m_members) {
            const Known* t = m->perception().bestThreat();
            if (t && m->perception().clock() - t->lastPerceived < 5.0f) quiet = false;
        }
        if (quiet && (m_holdLeft -= dt) <= 0.0f) {
            m_holding = false;
            m_post = m_home;
            ++returns;
            log("all quiet: goes home");
        }
    }
    if ((m_untilListen -= dt) <= 0.0f && !m_asleep) { // (asleep, nobody perceives anything)
        m_untilListen = 0.25f;
        listen();
    }
    if ((m_untilSites -= dt) <= 0.0f) {
        m_untilSites = 1.0f;
        sizeUpSites();
    }
    if ((m_untilTactics -= dt) <= 0.0f && !m_asleep) {
        m_untilTactics = 0.5f;
        tactics();
    }
    // Deliver what is due.
    if (m_asleep) m_queue.clear();
    for (auto it = m_queue.begin(); it != m_queue.end();) {
        if (it->deliverAt > m_time) {
            ++it;
            continue;
        }
        for (Npc* m : members())
            if (m->id() != it->from && m->id() != it->what.id) m->perception().share(it->what);
        ++m_relayed;
        it = m_queue.erase(it);
    }
    // Tokens run out (or their holders died): free for the next member.
    std::erase_if(m_tokens, [&](const auto& t) {
        if (t.second <= m_time) {
            m_rest[t.first] = m_time + tokenTime;
            return true;
        }
        return std::none_of(m_members.begin(), m_members.end(), [&](Npc* n) { return n->id() == t.first; });
    });
}

// --- Off-screen ----------------------------------------------------------------------------------

namespace {

float yawFacing(const glm::vec3& dir) // radians about +Y that turn -Z (forward) to `dir`
{
    return std::atan2(-dir.x, -dir.z);
}

float flat(const glm::vec3& a, const glm::vec3& b)
{
    return glm::length(glm::vec2(a.x - b.x, a.z - b.z));
}

float groundY(const ve::Scene& scene, const glm::vec3& p)
{
    const ve::Terrain* terrain = ve::Terrain::find(scene);
    return terrain ? terrain->height(p.x, p.z) : p.y;
}

// Parks a hidden vehicle at `at` (its origin `lift` above the ground) facing `dir`, still.
void park(ve::GameObject& v, const glm::vec3& at, float lift, const glm::vec3& dir)
{
    const glm::quat rot = glm::angleAxis(yawFacing(dir), glm::vec3(0, 1, 0));
    const glm::vec3 p(at.x, groundY(v.scene(), at) + lift, at.z);
    if (auto* rb = v.getComponent<ve::Rigidbody>()) {
        rb->teleport(p, rot);
        rb->setLinearVelocity(glm::vec3(0.0f));
        rb->setAngularVelocity(glm::vec3(0.0f));
    } else {
        v.transform().setPosition(p);
        v.transform().setRotation(rot);
    }
}

} // namespace

glm::vec3 Squad::position()
{
    if (m_asleep) return m_tokenAt;
    if (Npc* l = leader()) return l->transform().position();
    return transform().position();
}

bool Squad::canSleep(float quiet)
{
    const std::vector<Npc*>& m = members();
    if (m_asleep || m.empty()) return false;
    const ve::GameObject* v = m.front()->driving() ? m.front()->vehicleObject() : nullptr;
    for (Npc* n : m) {
        if (n->mounted() ? (!v || n->vehicleObject() != v) : v != nullptr) return false; // getting in or out
        const Perception& p = n->perception();
        const Known* t = p.bestThreat();
        if (t && p.clock() - t->lastPerceived < quiet) return false;
    }
    return true;
}

void Squad::sleep()
{
    const std::vector<Npc*> m = members();
    if (m_asleep || m.empty()) return;
    Npc* lead = m.front();
    ve::GameObject* v = lead->driving() ? lead->vehicleObject() : nullptr;
    const ve::GameObject& where = v ? *v : static_cast<ve::GameObject&>(*lead);
    m_tokenAt = where.transform().position();
    const glm::vec3 f = where.transform().forward();
    m_tokenDir = glm::length(glm::vec2(f.x, f.z)) > 1e-3f ? glm::normalize(glm::vec3(f.x, 0.0f, f.z)) : glm::vec3(0, 0, -1);
    m_riding = v != nullptr;
    m_vehicleId = v ? v->id() : 0;
    m_vehicleLift = v ? m_tokenAt.y - groundY(scene(), m_tokenAt) : 0.0f;
    // Head for the waypoint the leader was patrolling to (else the route's nearest).
    const RouteView& r = routeView();
    m_tokenNext = 0;
    m_tokenStep = 1;
    const auto* patrol = dynamic_cast<const PatrolGoal*>(lead->brain().find("Patrol"));
    if (patrol && lead->brain().current() == patrol && size_t(patrol->next()) < r.points.size()) {
        m_tokenNext = patrol->next(), m_tokenStep = patrol->dir();
    } else {
        float best = 1e9f;
        for (size_t i = 0; i < r.points.size(); ++i)
            if (const float d = glm::distance(r.points[i], m_tokenAt); d < best) best = d, m_tokenNext = int(i);
    }
    m_tokenPause = 0.0f;
    m_canDrive = lead->tuning().canDrive;
    m_driveDistance = lead->traveller().driveDistance;
    m_path.clear();
    m_pathFor = glm::vec3(1e9f);
    for (Npc* n : m) n->sleep();
    if (v) {
        if (auto* car = v->getComponent<ve::Vehicle>()) car->throttle = 0.0f, car->brake = 1.0f, car->steering = 0.0f;
        park(*v, m_tokenAt, m_vehicleLift, m_tokenDir);
        if (auto* rb = v->getComponent<ve::Rigidbody>()) rb->setAwake(false);
        v->setActive(false);
    }
    m_queue.clear();
    m_asleep = true;
}

void Squad::wake()
{
    if (!m_asleep) return;
    if (m_unloaded) load();
    m_asleep = false;
    const std::vector<Npc*> m = members();
    const float yaw = yawFacing(m_tokenDir);
    const glm::quat rot = glm::angleAxis(yaw, glm::vec3(0, 1, 0));
    glm::vec3 at = m_tokenAt;
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    if (nav)
        if (const auto q = nav->nearestPoint(at, {4.0f, 8.0f, 4.0f})) at = *q;
    if (ve::GameObject* v = m_riding ? scene().findById(m_vehicleId) : nullptr) {
        v->setActive(true);
        park(*v, at, m_vehicleLift, m_tokenDir);
        if (auto* rb = v->getComponent<ve::Rigidbody>()) rb->setAwake(true);
        if (auto* car = v->getComponent<ve::Vehicle>()) car->brake = 0.0f;
    }
    for (size_t i = 0; i < m.size(); ++i) {
        // On foot: the leader at the token, the others in the wedge behind (as slot()).
        const float row = float((i + 1) / 2), side = (i % 2 == 1) ? -1.0f : 1.0f;
        const glm::vec3 local(side * spacing * row * 0.8f, 0.0f, spacing * row);
        m[i]->wake(at + rot * local, yaw);
    }
    // The leader carries on to the waypoint the token was going to (not back to the nearest).
    if (!m.empty() && !routeView().points.empty())
        if (auto* patrol = dynamic_cast<PatrolGoal*>(m.front()->brain().find("Patrol"))) patrol->resumeAt(m_tokenNext, m_tokenStep);
    m_riding = false;
    m_vehicleId = 0;
}

bool Squad::canWake()
{
    ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene());
    return !nav || nav->nearestPoint(m_tokenAt, {4.0f, 8.0f, 4.0f}).has_value();
}

void Squad::planToken(const glm::vec3& target)
{
    // By road when riding; else over the navmesh where there is one; else straight.
    m_path.clear();
    m_tokenRoad.clear();
    m_pathFor = target;
    if (m_riding)
        if (auto r = planRoadPath(scene(), m_tokenAt, target, kRoadWidth, 25.0f)) {
            m_path = std::move(r->points);
            m_tokenRoad = std::move(r->road);
        }
    if (m_path.empty())
        if (ve::NavMeshSurface* nav = m_riding ? ve::NavMeshSurface::find(scene(), kVehicleClearance) : ve::NavMeshSurface::find(scene())) {
            std::vector<glm::vec3> c = nav->findPath(m_tokenAt, target).corners;
            if (c.size() >= 2 && flat(c.back(), target) < 4.0f) m_path = std::move(c);
        }
    if (m_path.empty()) m_path = {m_tokenAt, target};
    m_pathIndex = 1;
}

int Squad::threatsKnown(glm::vec3& centre)
{
    std::vector<uint64_t> ids;
    glm::vec3 sum(0.0f);
    for (Npc* m : members())
        for (const Known& k : m->perception().known()) {
            if (!k.threat() || m->perception().clock() - k.lastPerceived > 10.0f) continue;
            if (std::find(ids.begin(), ids.end(), k.id) != ids.end()) continue;
            const ve::GameObject* g = scene().findById(k.id);
            if (const auto* n = dynamic_cast<const Npc*>(g); !g || (n && n->dead())) continue;
            ids.push_back(k.id);
            sum += k.position;
        }
    centre = ids.empty() ? position() : sum / float(ids.size());
    return int(ids.size());
}

bool Squad::callForHelp()
{
    m_lastCall = m_time;
    const glm::vec3 at = position();
    Site* best = nullptr;
    float bestDistance = 1e9f;
    bool atHome = false; // (standing in one of its side's sites: that site's own alarm sends the reserves)
    scene().forEachActive<Site>([&](Site& s) {
        const float d = glm::distance(s.transform().position(), at);
        if (s.factionIndex() != factionIndex() || factionIndex() < 0) return;
        atHome |= d <= s.radius;
        if (d <= s.helpRange && d < bestDistance) best = &s, bestDistance = d;
    });
    if (atHome) return false;
    if (!best) {
        log("calls for help: no friendly site near");
        return false;
    }
    best->report(at);
    const int sent = best->sendReserves(at);
    if (sent == 0) return false; // (its reserves are all out already: the report alone helps)
    log("calls " + best->name() + " for help: " + std::to_string(sent) + " squad(s) sent");
    ++calls;
    return true;
}

void Squad::fallBack(const glm::vec3& threats)
{
    const glm::vec3 at = position();
    glm::vec3 away = at - threats;
    away.y = 0.0f;
    away = glm::length(away) > 1e-3f ? glm::normalize(away) : -m_tokenDir;
    // Home, if it is on the far side from the threats and not much further; else straight back.
    glm::vec3 to = at + away * retreatDistance;
    const glm::vec3 h = home() - at;
    const float hd = glm::length(glm::vec2(h.x, h.z));
    if (hd > 5.0f && hd < retreatDistance * 2.5f && glm::dot(glm::vec2(h.x, h.z) / hd, glm::vec2(away.x, away.z)) > 0.5f) to = home();
    if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene()))
        if (const auto q = nav->nearestPoint(to, {8.0f, 10.0f, 8.0f})) to = *q;
    m_retreating = true;
    m_regroupAt = to;
    m_threatsAt = threats;
    m_retreatLeft = regroupTime;
    ++retreats;
    // It gives up an order; without a route it then holds the regroup point till it's quiet.
    if (m_order != Order::None) m_order = Order::None;
    if (routeView().points.empty()) {
        m_post = to;
        m_holding = true;
        m_holdLeft = holdTime;
    }
    char b[96];
    std::snprintf(b, sizeof b, "falls back %.0f m to regroup (%d left)", double(glm::distance(at, to)), count());
    log(b);
}

void Squad::tactics()
{
    const std::vector<Npc*>& m = members();
    if (m.empty()) return;
    m_peak = std::max(m_peak, int(m.size()));
    if (m_retreating) {
        m_retreatLeft -= 0.5f;
        bool there = true;
        for (Npc* n : m)
            if (flat(n->transform().position(), m_regroupAt) > 4.0f + spacing * 1.5f) there = false;
        if (there || m_retreatLeft <= 0.0f) {
            m_retreating = false;
            ++regroups;
            m_peak = int(m.size());
            log(there ? "regroups" : "regroups (not all made it back)");
        }
        return;
    }
    glm::vec3 centre;
    const int threats = threatsKnown(centre);
    if (threats == 0) return;
    const bool outnumbered = threats > int(m.size());
    const bool fallingBack = retreatBelow > 0.0f && m_peak >= 2 && float(m.size()) <= retreatBelow * float(m_peak) + 1e-3f &&
                             threats >= int(m.size());
    if ((outnumbered || fallingBack) && !reserve && m_time - m_lastCall >= callCooldown) callForHelp();
    if (fallingBack) fallBack(centre);
}

ve::GameObject* Squad::vehicleToTake()
{
    // Its own (within 100 m), else a free one within 35 m that no other squad has claimed.
    const auto free = [](ve::GameObject* g) {
        const DriveSeat* seat = g && g->activeSelf() ? g->getComponent<DriveSeat>() : nullptr;
        return seat && seat->vehicle() && !seat->occupied();
    };
    if (!vehicle.empty())
        if (ve::GameObject* g = scene().find(vehicle); free(g) && flat(g->transform().position(), m_tokenAt) < 100.0f) return g;
    // (Claims are by object, the one each name finds, so two vehicles called the same aren't both claimed.)
    std::vector<const ve::GameObject*> claimed;
    scene().forEachActive<Squad>([&](Squad& other) {
        if (&other != this && !other.vehicle.empty() && other.count() > 0)
            if (const ve::GameObject* g = scene().find(other.vehicle)) claimed.push_back(g);
    });
    ve::GameObject* best = nullptr;
    float bestDistance = 35.0f;
    scene().forEachWithin<DriveSeat>(m_tokenAt, 35.0f, [&](DriveSeat& seat, float d) {
        if (std::find(claimed.begin(), claimed.end(), &seat.gameObject()) != claimed.end()) return;
        if (d < bestDistance && free(&seat.gameObject())) best = &seat.gameObject(), bestDistance = d;
    });
    return best;
}

void Squad::board(ve::GameObject& v)
{
    // Everyone in (the leader at the wheel), or nobody.
    const std::vector<Npc*> m = members();
    DriveSeat* seat = v.getComponent<DriveSeat>();
    if (m.empty() || !seat || m.size() > seat->passengerSeats.size() + 1) return;
    for (size_t i = 0; i < m.size(); ++i)
        if (!m[i]->enterVehicle(v, i == 0)) {
            for (size_t j = 0; j < i; ++j) m[j]->exitVehicle();
            return;
        }
    m_tokenAt = v.transform().position();
    const glm::vec3 f = v.transform().forward();
    if (glm::length(glm::vec2(f.x, f.z)) > 1e-3f) m_tokenDir = glm::normalize(glm::vec3(f.x, 0.0f, f.z));
    m_riding = true;
    m_vehicleId = v.id();
    m_vehicleLift = m_tokenAt.y - groundY(scene(), m_tokenAt);
    if (auto* car = v.getComponent<ve::Vehicle>()) car->throttle = 0.0f, car->brake = 1.0f, car->steering = 0.0f;
    if (auto* rb = v.getComponent<ve::Rigidbody>()) rb->setAwake(false);
    v.setActive(false);
    m_pathFor = glm::vec3(1e9f); // (replan: by road now)
    ++boardings;
    log("takes " + v.name() + " (off-screen)");
}

void Squad::advance(float dt, float walkSpeed, float driveSpeed)
{
    if (!m_asleep || count() == 0) return;
    if (m_tokenPause > 0.0f) {
        m_tokenPause -= dt;
        return;
    }
    // Where to: its order's point, its next waypoint, or its post.
    enum class To { Order, Waypoint, Post, Vehicle } kind;
    const RouteView& r = routeView();
    glm::vec3 target;
    if (m_order != Order::None) {
        target = m_orderAt, kind = To::Order;
    } else if (!r.points.empty()) {
        m_tokenNext = std::clamp(m_tokenNext, 0, int(r.points.size()) - 1);
        target = r.points[size_t(m_tokenNext)], kind = To::Waypoint;
    } else {
        if (flat(m_post, m_tokenAt) < 3.0f) return; // there
        target = m_post, kind = To::Post;
    }
    // A long trip (or a vehicle route) on foot: to a vehicle first, if it can drive and one is free near.
    if (!m_riding && !m_unloaded && m_canDrive && ((kind == To::Waypoint && r.vehicle) || flat(target, m_tokenAt) > m_driveDistance))
        if (ve::GameObject* v = vehicleToTake()) {
            if (flat(v->transform().position(), m_tokenAt) < 4.0f) {
                board(*v);
                return;
            }
            target = v->transform().position(), kind = To::Vehicle;
        }
    if (m_path.empty() || flat(m_pathFor, target) > 0.5f) planToken(target);
    // Along the path.
    float step = (m_riding ? driveSpeed : walkSpeed) * dt;
    while (step > 0.0f && m_pathIndex < m_path.size()) {
        glm::vec3 to = m_path[m_pathIndex] - m_tokenAt;
        to.y = 0.0f;
        const float d = glm::length(to);
        if (d > 1e-3f) m_tokenDir = to / d;
        if (d > step) {
            m_tokenAt += m_tokenDir * step;
            step = 0.0f;
        } else {
            m_tokenAt = glm::vec3(m_path[m_pathIndex].x, m_tokenAt.y, m_path[m_pathIndex].z);
            step -= d;
            ++m_pathIndex;
        }
    }
    if (m_pathIndex >= m_path.size()) { // there
        m_path.clear();
        if (kind == To::Order) {
            log("(off-screen) reaches its order's point");
            clearOrder();
        } else if (kind == To::Waypoint) { // the next waypoint: round again, or back and forth
            m_tokenPause = r.pauseAt(size_t(m_tokenNext)); // (its action's time, off-screen)
            const int n = int(r.points.size());
            if (r.loop) {
                m_tokenNext = (m_tokenNext + 1) % n;
            } else {
                if (m_tokenNext + m_tokenStep < 0 || m_tokenNext + m_tokenStep >= n) m_tokenStep = -m_tokenStep;
                m_tokenNext = std::clamp(m_tokenNext + m_tokenStep, 0, n - 1);
            }
        }
    }
    m_tokenAt.y = groundY(scene(), m_tokenAt);
    if (ve::GameObject* v = m_riding ? scene().findById(m_vehicleId) : nullptr) { // the hidden vehicle comes along
        park(*v, m_tokenAt, m_vehicleLift, m_tokenDir);
        if (auto* rb = v->getComponent<ve::Rigidbody>()) rb->setAwake(false);
    }
}

void Squad::unload()
{
    if (!m_asleep || m_unloaded) return;
    const std::vector<Npc*> m = members();
    if (m.empty()) return;
    m_records.clear();
    for (Npc* n : m) {
        MemberRecord r;
        r.id = n->id();
        r.name = n->name();
        r.archetype = n->archetype;
        r.route = n->route;
        r.seed = n->seed;
        r.persistent = n->persistent;
        r.health = n->health().current;
        r.maxHealth = n->health().max;
        r.seat = n->seat();
        if (ve::GameObject* v = n->vehicleObject())
            if (DriveSeat* seat = v->getComponent<DriveSeat>()) seat->leave(n->id());
        m_records.push_back(std::move(r));
        if (n->persistent) scene().setUnloaded(n->id(), true); // (a save doesn't count it as destroyed)
        n->destroy();
    }
    m_members.clear();
    m_unloaded = true;
    log("unloaded (off-screen, far away)");
}

void Squad::load()
{
    if (!m_unloaded) return;
    ve::GameObject* v = m_riding ? scene().findById(m_vehicleId) : nullptr;
    const glm::quat rot = glm::angleAxis(yawFacing(m_tokenDir), glm::vec3(0, 1, 0));
    for (size_t i = 0; i < m_records.size(); ++i) {
        const MemberRecord& r = m_records[i];
        Npc& n = scene().spawn<Npc>();
        n.setId(r.id); // (the same id: the squad, seats and grudges know it)
        n.setName(r.name);
        n.archetype = r.archetype;
        n.route = r.route;
        n.squad = name();
        n.seed = r.seed;
        n.persistent = r.persistent;
        if (r.persistent) scene().setUnloaded(r.id, false);
        const float row = float((i + 1) / 2), side = (i % 2 == 1) ? -1.0f : 1.0f;
        n.transform().setPosition(m_tokenAt + rot * glm::vec3(side * spacing * row * 0.8f, 0.0f, spacing * row));
        n.restoreAsleep(r.health, r.maxHealth);
        if (v && r.seat >= 0) n.enterVehicle(*v, r.seat == 0);
    }
    m_records.clear();
    m_unloaded = false;
    refresh();
    log("loaded again (still off-screen)");
}

void Squad::takeLosses(float loss, uint64_t killer)
{
    if (m_unloaded) { // records: the last to join go first
        while (loss > 1e-4f && !m_records.empty()) {
            MemberRecord& r = m_records.back();
            const float share = std::clamp(r.health / std::max(r.maxHealth, 1.0f), 0.0f, 1.0f);
            if (share > loss + 1e-4f) {
                r.health -= loss * r.maxHealth;
                break;
            }
            loss -= share;
            log(r.name + " dies (off-screen, unloaded)");
            if (r.persistent) scene().setUnloaded(r.id, false); // gone for good
            m_records.pop_back();
        }
        if (m_records.empty()) {
            m_unloaded = false;
            m_asleep = false;
            if (ve::GameObject* v = m_riding ? scene().findById(m_vehicleId) : nullptr) { // left where they fell
                v->setActive(true);
                park(*v, m_tokenAt, m_vehicleLift, m_tokenDir);
                m_riding = false;
            }
        }
        return;
    }
    std::vector<Npc*> m = members();
    const bool allDie = loss >= strength() - 1e-4f;
    ve::GameObject* v = m_riding ? scene().findById(m_vehicleId) : nullptr;
    if (allDie && v) { // nobody left to drive: the vehicle stays where they fell
        v->setActive(true);
        park(*v, m_tokenAt, m_vehicleLift, m_tokenDir);
        if (auto* rb = v->getComponent<ve::Rigidbody>()) rb->setAwake(true);
        m_riding = false;
    }
    const float yaw = yawFacing(m_tokenDir);
    for (size_t i = m.size(); i-- > 0 && loss > 1e-4f;) {
        Npc* n = m[i];
        Health& h = n->health();
        const float share = std::clamp(h.current / std::max(h.max, 1.0f), 0.0f, 1.0f);
        if (share > loss + 1e-4f) { // wounded
            h.current -= loss * h.max;
            loss = 0.0f;
            break;
        }
        loss -= share;
        // Dead where the fight was (round the token): shown, then killed.
        const float a = 2.3999632f * float(i);
        const glm::vec3 at = m_tokenAt + glm::vec3(std::cos(a), 0.0f, std::sin(a)) * (1.0f + 1.5f * float(i));
        n->killOffScreen(at, yaw, killer);
    }
    refresh();
    if (m_members.empty()) m_asleep = false;
}

} // namespace savanna
