#include "ai/Squad.hpp"

#include "ai/Npc.hpp"
#include "ai/Combat.hpp"
#include "ai/Site.hpp"
#include "ai/Driving.hpp"
#include "ai/Faction.hpp"

#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>

#include <algorithm>
#include <cmath>

namespace savanna {

VE_REGISTER_TYPE(Squad, "Squad")
{
    t.category("AI");
    t.field("route", &Squad::route).tooltip("the name of an object with a Spline (and a Route) the leader walks");
    t.field("radioDelay", &Squad::radioDelay).range(0.0f, 30.0f).tooltip("s before a member's report reaches the others");
    t.field("attackTokens", &Squad::attackTokens).tooltip("members allowed to fire at once");
    t.field("vehicle", &Squad::vehicle).tooltip("the squad's vehicle (an object with a DriveSeat); empty = any free one near");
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
    if (Npc* l = leader()) l->log(std::string(what == Order::Assault ? "assault" : what == Order::Reinforce ? "reinforce" : "no order") + " ordered");
}

void Squad::clearOrder()
{
    m_order = Order::None;
}

float Squad::strength()
{
    float total = 0.0f;
    for (Npc* m : members()) total += std::clamp(m->health().current / std::max(m->health().max, 1.0f), 0.0f, 1.0f);
    return total;
}

void Squad::sizeUpSites()
{
    // A patrol near a hostile site: attack it if strong enough, else go round and report it.
    // (Patrols only: guards without a route and reserves stay at their post.)
    Npc* lead = leader();
    if (!lead || reserve || route.empty() || m_order != Order::None) return;
    const int mine = Faction::indexOf(*lead);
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
            lead->log("sizes up " + site->name() + ": attacks (" + std::to_string(us) + " against " + std::to_string(them) + ")");
            order(Order::Assault, site->transform().position());
            return;
        }
        ++bypasses;
        lead->log("sizes up " + site->name() + ": goes round it and reports (" + std::to_string(us) + " against " + std::to_string(them) + ")");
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
    if ((m_untilListen -= dt) <= 0.0f && !m_asleep) { // (asleep, nobody perceives anything)
        m_untilListen = 0.25f;
        listen();
    }
    if ((m_untilSites -= dt) <= 0.0f) {
        m_untilSites = 1.0f;
        sizeUpSites();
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
    // Head for the route's nearest waypoint first.
    const RouteView& r = lead->routeView();
    m_tokenNext = 0;
    float best = 1e9f;
    for (size_t i = 0; i < r.points.size(); ++i)
        if (const float d = glm::distance(r.points[i], m_tokenAt); d < best) best = d, m_tokenNext = int(i);
    m_tokenStep = 1;
    m_tokenPause = 0.0f;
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
    m_riding = false;
    m_vehicleId = 0;
}

void Squad::advance(float dt, float walkSpeed, float driveSpeed)
{
    Npc* lead = m_asleep ? leader() : nullptr;
    if (!lead) return;
    if (m_tokenPause > 0.0f) {
        m_tokenPause -= dt;
        return;
    }
    const RouteView* r = nullptr;
    glm::vec3 target;
    if (m_order != Order::None) {
        target = m_orderAt;
    } else {
        r = &lead->routeView();
        if (r->points.empty()) return; // stays put
        m_tokenNext = std::clamp(m_tokenNext, 0, int(r->points.size()) - 1);
        target = r->points[size_t(m_tokenNext)];
    }
    glm::vec3 to = target - m_tokenAt;
    to.y = 0.0f;
    const float d = glm::length(to), step = (m_riding ? driveSpeed : walkSpeed) * dt;
    if (d > step) {
        m_tokenDir = to / d;
        m_tokenAt += m_tokenDir * step;
    } else {
        m_tokenAt = target;
        if (!r) {
            lead->log("(off-screen) reaches its order's point");
            clearOrder();
        } else { // the next waypoint: round again, or back and forth
            m_tokenPause = r->pause;
            const int n = int(r->points.size());
            if (r->loop) {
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

void Squad::takeLosses(float loss, uint64_t killer)
{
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
        n->wake(at, yaw);
        h.damage(h.current + 1.0f, killer, m_tokenAt);
    }
    refresh();
    if (m_members.empty()) m_asleep = false;
}

} // namespace savanna
