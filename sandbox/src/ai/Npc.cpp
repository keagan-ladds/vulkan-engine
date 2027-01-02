#include "ai/Npc.hpp"

#include "Vehicles.hpp"
#include "ai/Combat.hpp"
#include "ai/Driving.hpp"
#include "ai/Faction.hpp"
#include "ai/Knockdown.hpp"
#include "ai/Perception.hpp"
#include "ai/Route.hpp"
#include "ai/Squad.hpp"
#include "ai/Trace.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/assets/Model.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Time.hpp>
#include <ve/debug/Debug.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/scene/Transform.hpp>
#include <vfx/EffectPlayer.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace savanna {

namespace {
std::vector<ve::FieldChoice> archetypeChoices()
{
    std::vector<ve::FieldChoice> out;
    if (const auto all = ve::DataAssets::get(Npc::kArchetypes); all && all->is_object())
        for (const auto& [name, a] : all->items())
            if (a.is_object()) out.push_back({name, a.value("faction", std::string())});
    return out;
}
} // namespace

VE_REGISTER_TYPE(Npc, "Npc")
{
    t.category("AI");
    t.field("archetype", &Npc::archetype).choices(archetypeChoices).tooltip("an entry of ai/archetypes.json, e.g. militia_rifleman");
    t.field("route", &Npc::route).choices(ve::objectChoices<ve::Spline>).tooltip("the name of an object with a Spline to patrol (\"\": stay near home)");
    t.field("squad", &Npc::squad).choices(ve::objectChoices<Squad>).tooltip("the name of its Squad object (\"\": on its own)");
    t.field("seed", &Npc::seed);
}

VE_REGISTER_TYPE(Route, "Route")
{
    t.category("AI");
    t.enumField("mode", &Route::mode, {"Foot", "Vehicle"}).tooltip("how the patrol travels it");
    t.field("loop", &Route::loop).tooltip("after the last waypoint, back to the first (else back and forth)");
    t.field("pause", &Route::pause).range(0.0f, 120.0f).tooltip("seconds at each waypoint");
    t.field("actions", &Route::actions).list(";").tooltip("waypoint actions, each like '1: look 90 10', '3: dismount 20' or '4: wait 30' (ai/Route.hpp)");
}

namespace {
float yawOf(const glm::vec3& forward)
{
    return std::atan2(-forward.x, -forward.z);
}

ve::GameObject* findDescendant(ve::GameObject& root, const std::string& name)
{
    if (root.name() == name) return &root;
    for (ve::Transform* c : root.transform().children())
        if (ve::GameObject* g = findDescendant(c->gameObject(), name)) return g;
    return nullptr;
}
} // namespace

Npc::Npc() : GameObject("Npc"), m_brain(makeGoals())
{
    addAgent();
    addBody();

    addComponent<Faction>();
    addComponent<Perceivable>().center = {0.0f, 1.1f, 0.0f};
    m_perception = &addComponent<Perception>();
    m_health = &addComponent<Health>();
    m_weapon = &addComponent<Weapon>();
    m_feet = &addComponent<FootMover>();
    m_driver = &addComponent<DriverMover>();
    m_traveller = &addComponent<Traveller>();
    m_mover = m_traveller;
    m_knockdown = &addComponent<Knockdown>();
    m_knockdown->onUp = [this] { // on its feet: back into the world
        if (m_dead || m_asleep) return;
        addBody();
        addAgent();
        log("is on its feet again");
    };
}

void Npc::addAgent()
{
    m_agent = &addComponent<ve::NavAgent>();
    m_agent->radius = 0.35f;
    m_agent->height = 1.8f;
    m_agent->angularSpeed = 300.0f;
    m_agent->stoppingDistance = 0.5f;
}

void Npc::addBody()
{
    // On a layer of its own that doesn't collide with the Default one: a kinematic capsule
    // would shove whatever it walks into (a parked jeep included). Rays still hit it.
    ve::PhysicsWorld& ph = physics();
    ph.setCollision(ph.addLayer("NPCs"), std::max(0, ph.layer("Default")), false);
    auto& body = addComponent<ve::Rigidbody>(ve::Collider{}, ve::BodyType::Kinematic);
    body.layer = "NPCs";
    body.shape = ve::ColliderShape::Capsule;
    body.shapeSize = {0.6f, 1.75f, 0.6f};
    body.shapeOffset = {0.0f, 0.9f, 0.0f};
}

void Npc::applyArchetype()
{
    const auto all = ve::DataAssets::get(kArchetypes);
    if (!all || !all->is_object() || !all->contains(archetype)) {
        ve::log::warn("Npc '{}': no archetype '{}' in {}", name(), archetype, kArchetypes);
        return;
    }
    const ve::Json& a = (*all)[archetype];
    getComponent<Faction>()->id = a.value("faction", std::string());
    m_model = a.value("model", m_model);
    m_health->max = m_health->current = a.value("health", 100.0f);
    if (const ve::Json* p = a.contains("perception") ? &a["perception"] : nullptr) {
        m_perception->sightRange = p->value("sightRange", m_perception->sightRange);
        m_perception->fov = p->value("fov", m_perception->fov);
        m_perception->detectTime = p->value("detectTime", m_perception->detectTime);
        m_perception->memorySeconds = p->value("memorySeconds", m_perception->memorySeconds);
    }
    if (a.contains("weapon")) {
        const ve::Json& w = a["weapon"];
        m_weapon->damage = w.value("damage", m_weapon->damage);
        m_weapon->fireRate = w.value("fireRate", m_weapon->fireRate);
        m_weapon->spread = w.value("spread", m_weapon->spread);
        m_weapon->magazine = w.value("magazine", m_weapon->magazine);
        m_weapon->reloadTime = w.value("reloadTime", m_weapon->reloadTime);
    } else {
        removeComponent(m_weapon); // unarmed
        m_weapon = nullptr;
    }
    if (a.contains("brain")) {
        const ve::Json& b = a["brain"];
        m_tuning.accuracy = b.value("accuracy", m_tuning.accuracy);
        m_tuning.reactionTime = b.value("reactionTime", m_tuning.reactionTime);
        m_tuning.engageRange = b.value("engageRange", m_tuning.engageRange);
        m_tuning.investigateTime = b.value("investigateTime", m_tuning.investigateTime);
        m_tuning.searchRadius = b.value("searchRadius", m_tuning.searchRadius);
        m_tuning.searchPoints = b.value("searchPoints", m_tuning.searchPoints);
        m_tuning.canDrive = b.value("canDrive", m_tuning.canDrive);
        m_feet->walkSpeed = b.value("walkSpeed", m_feet->walkSpeed);
        m_feet->runSpeed = b.value("runSpeed", m_feet->runSpeed);
    }
}

void Npc::buildBody()
{
    try {
        auto m = assets().loadModel(m_model);
        ve::GameObject& body = scene().instantiate(*m, this);
        m_body = &body;
        body.transform().setLocalRotation(glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0))); // the model faces +Z
        if (ve::Animator* animator = body.getComponent<ve::Animator>()) {
            m_animator = animator;
            animator->play("Idle", 0.0f);
        }
        auto& feet = body.addComponent<ve::FootIK>();
        feet.layers = ~(1u << std::max(0, physics().layer("Debris")));
        m_lookIk = &body.addComponent<ve::LookAtIK>();
        // The rifle arm: chest and right arm turn the (hanging) arm onto the target.
        auto& aim = body.addComponent<ve::AimIK>();
        m_aimIk = &aim;
        aim.chain = {{"Chest", 0.2f}, {"UpperArm.R", 0.8f}};
        aim.effector = "UpperArm.R";
        aim.axis = {0.0f, -1.0f, 0.0f};
        aim.maxAngle = 170.0f;
        aim.blendTime = 0.3f;
        // A stand-in rifle in the right hand, along the arm.
        if (m_weapon)
            if (ve::GameObject* hand = findDescendant(body, "Hand.R")) {
                ve::GameObject& rifle = scene().spawn("Rifle");
                rifle.setParent(hand, false);
                rifle.transform().setLocalPosition({0.0f, -0.3f, 0.03f});
                auto& shape = rifle.addComponent<ve::PrimitiveRenderer>();
                shape.size = {0.05f, 0.85f, 0.08f};
                shape.color = {0.06f, 0.05f, 0.045f, 1.0f};
                shape.roughness = 0.5f;
                shape.metallic = 0.6f;
            }
        // The uniform: the archetype's colours on the model's materials, by name.
        const auto all = ve::DataAssets::get(kArchetypes);
        if (all && all->contains(archetype) && (*all)[archetype].contains("tint")) {
            const ve::Json& tint = (*all)[archetype]["tint"];
            std::function<void(ve::GameObject&)> paint = [&](ve::GameObject& g) {
                if (auto* r = g.getComponent<ve::MeshRenderer>())
                    for (auto& mat : r->materials) {
                        if (!mat || !tint.contains(mat->name) || !tint[mat->name].is_array()) continue;
                        const ve::Json& c = tint[mat->name];
                        auto fresh = renderer().createStandardMaterial();
                        fresh->name = mat->name;
                        fresh->setBaseColor({c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), 1.0f}).setRoughness(0.85f);
                        mat = fresh;
                    }
                for (ve::Transform* t : g.transform().children()) paint(t->gameObject());
            };
            paint(body);
        }
    } catch (const std::exception& e) {
        ve::log::warn("Npc '{}': {}", name(), e.what());
    }
}

void Npc::start()
{
    const float kept = m_restoreHealth >= 0.0f ? m_health->current : -1.0f; // (restoreAsleep, and wounds since)
    applyArchetype();
    m_rng.seed(uint32_t(seed) * 2654435761u + 7u);
    m_home = transform().position();
    if (kept >= 0.0f) m_health->current = std::min(kept, m_health->max); // (loaded again: Squad::load)
    m_health->onDeath = [this](uint64_t) { die(); };
    buildBody();
    m_started = true;
    if (mounted()) sit(true); // (seated before it started)
    if (m_killedBy != ~0ull) m_health->damage(m_health->current + 1.0f, m_killedBy, transform().position()); // (killOffScreen)
}

void Npc::killOffScreen(const glm::vec3& at, float yaw, uint64_t killer)
{
    if (m_dead) return;
    wake(at, yaw);
    if (m_started) m_health->damage(m_health->current + 1.0f, killer, at);
    else m_killedBy = killer; // (dies as it starts, at the start of next frame)
}

void Npc::restoreAsleep(float health, float maxHealth)
{
    m_health->current = health;
    m_health->max = maxHealth;
    // Not started yet (it starts when it wakes): off the navmesh and out of physics until then.
    if (m_agent) removeComponent(m_agent);
    m_agent = nullptr;
    if (auto* body = getComponent<ve::Rigidbody>()) removeComponent(body);
    m_restoreHealth = 1.0f; // (keep the health: start() leaves it)
    m_asleep = true;
    setActive(false);
}

void Npc::setMover(Mover* mover)
{
    if (m_mover && m_mover != mover) m_mover->stop();
    m_mover = mover ? mover : m_traveller;
}

bool Npc::dead() const
{
    return m_dead;
}

Squad* Npc::squadObject() const
{
    return Squad::find(scene(), squad);
}

void readRoute(ve::Scene& scene, const std::string& name, RouteView& out, uint64_t& version)
{
    ve::GameObject* g = name.empty() ? nullptr : scene.find(name);
    ve::Spline* s = g ? g->getComponent<ve::Spline>() : nullptr;
    if (!s) {
        out.points.clear();
        version = ~0ull;
        return;
    }
    if (s->version() == version && !out.points.empty()) return;
    version = s->version();
    const auto path = s->path();
    out.points.clear();
    for (size_t i = 0; i < path->pointCount(); ++i) out.points.push_back(path->at(path->pointDistance(i)).position);
    const Route* r = g->getComponent<Route>();
    out.loop = r ? r->loop : s->closed();
    out.pause = r ? r->pause : 3.0f;
    out.vehicle = r && r->mode == Route::Mode::Vehicle;
    out.actions = parseWaypointActions(r ? r->actions : std::string(), out.points.size());
}

std::vector<WaypointAction> parseWaypointActions(const std::string& text, size_t count)
{
    std::vector<WaypointAction> out(count);
    size_t from = 0;
    while (from < text.size()) {
        size_t to = text.find(';', from);
        if (to == std::string::npos) to = text.size();
        const std::string entry = text.substr(from, to - from);
        from = to + 1;
        if (entry.find_first_not_of(" \t") == std::string::npos) continue;
        int index = -1;
        char kind[16] = {};
        float a = -1.0f, b = -1.0f;
        const int n = std::sscanf(entry.c_str(), " %d : %15s %f %f", &index, kind, &a, &b);
        WaypointAction act;
        const std::string k = kind;
        bool ok = n >= 2 && index >= 0 && size_t(index) < count;
        if (ok && k == "wait" && n >= 3) act.kind = WaypointAction::Kind::Wait, act.seconds = a;
        else if (ok && k == "look" && n >= 3) act.kind = WaypointAction::Kind::Look, act.heading = a, act.seconds = n >= 4 ? b : -1.0f;
        else if (ok && k == "dismount") act.kind = WaypointAction::Kind::Dismount, act.seconds = n >= 3 ? a : -1.0f;
        else ok = false;
        if (!ok) {
            ve::log::warnOnce("Route actions: can't read '" + entry + "' (waypoint: wait <s> | look <deg> [<s>] | dismount [<s>])");
            continue;
        }
        out[size_t(index)] = act;
    }
    return out;
}

const RouteView& Npc::routeView()
{
    std::string name = route;
    if (name.empty())
        if (const Squad* s = squadObject()) name = s->route;
    readRoute(scene(), name, m_route, m_routeVersion);
    return m_route;
}

// --- Vehicles ------------------------------------------------------------------------------

namespace {

ve::GameObject* findJoint(ve::GameObject& root, const std::string& name)
{
    if (root.name() == name) return &root;
    for (ve::Transform* c : root.transform().children())
        if (ve::GameObject* g = findJoint(c->gameObject(), name)) return g;
    return nullptr;
}

} // namespace

ve::GameObject* Npc::vehicleObject() const
{
    return mounted() ? m_vehicle.get(const_cast<Npc*>(this)->scene()) : nullptr;
}

glm::vec3 Npc::vehicleVelocity() const
{
    const ve::GameObject* v = vehicleObject();
    const ve::Rigidbody* rb = v ? v->getComponent<ve::Rigidbody>() : nullptr;
    return rb ? rb->linearVelocity() : glm::vec3(0.0f);
}

bool Npc::enterVehicle(ve::GameObject& vehicle, bool driver)
{
    if (m_dead || mounted() || down()) return false;
    DriveSeat* seat = vehicle.getComponent<DriveSeat>();
    if (!seat || !seat->vehicle()) return false;
    const int at = seat->board(id(), driver);
    if (at < 0) return false;
    m_feet->stop();
    relax();
    // Off the navmesh and out of physics (a capsule inside the chassis would push it).
    if (m_agent) removeComponent(m_agent);
    m_agent = nullptr;
    if (auto* body = getComponent<ve::Rigidbody>()) removeComponent(body);
    setParent(&vehicle, true);
    transform().setLocalPosition(seat->seatPosition(at));
    transform().setLocalRotation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    m_vehicle = &vehicle;
    m_seat = at;
    if (at == 0) m_driver->setVehicle(&vehicle);
    sit(true);
    log("gets in " + vehicle.name() + (at == 0 ? " at the wheel" : " as a passenger"));
    return true;
}

bool Npc::exitVehicle()
{
    if (!mounted()) return false;
    ve::GameObject* v = vehicleObject();
    glm::vec3 at = transform().position();
    float yaw = yawOf(transform().forward());
    if (v) {
        if (DriveSeat* seat = v->getComponent<DriveSeat>()) seat->leave(id());
        at = doorOf(*v, m_seat);
        yaw = yawOf(v->transform().forward());
    }
    if (m_seat == 0) {
        m_driver->stop();
        m_driver->setVehicle(nullptr);
    }
    const std::string from = v ? v->name() : std::string("its vehicle");
    setParent(nullptr, true);
    transform().setPosition(at);
    transform().setRotation(glm::angleAxis(yaw, glm::vec3(0, 1, 0)));
    m_vehicle = nullptr;
    m_seat = -1;
    sit(false);
    if (!m_asleep) { // (asleep: wake() puts it on the navmesh)
        addBody();
        addAgent();
    }
    log("gets out of " + from);
    return true;
}

bool Npc::down() const
{
    return !m_knockdown->up();
}

bool Npc::knockDown(const glm::vec3& velocity, float lies)
{
    ve::GameObject* body = m_body.get(scene());
    if (m_dead || m_asleep || mounted() || !body) return false;
    relax();
    if (!m_knockdown->fall(*body, velocity, lies)) return false;
    m_stun = 0.0f;
    m_mover->stop();
    m_brain.reset(*this);
    if (m_agent) removeComponent(m_agent);
    m_agent = nullptr;
    if (auto* capsule = getComponent<ve::Rigidbody>()) removeComponent(capsule);
    m_walking = false;
    return true;
}

glm::vec3 Npc::middle() const
{
    return m_knockdown->middle();
}

void Npc::stun(float seconds)
{
    if (m_dead || m_asleep || mounted() || down() || seconds <= 0.0f) return;
    if (!stunned()) {
        m_stunTime = 0.0f;
        m_mover->stop();
        relax();
        m_brain.reset(*this);
        if (ve::GameObject* body = m_body.get(scene())) {
            m_spine = findJoint(*body, "Spine");
            m_head = findJoint(*body, "Head");
        }
        log("is stunned");
    }
    m_stun = std::max(m_stun, seconds);
}

// Out of the way of vehicles; run over by those it doesn't get out of the way of.
void Npc::mindVehicles(float dt)
{
    constexpr float kSlowest = 1.5f;     // m/s: slower than this doesn't knock anybody over
    constexpr float kBloody = 8.0f;      // m/s
    constexpr float kSees = 1.5f;        // s ahead
    constexpr float kReacts = 0.35f;     // s to react
    static const bool dodges = ve::env::flag("SAVANNA_NPC_DODGE", true); // =0: they stand there (to try being hit)
    const glm::vec3 feet = transform().position();
    if (const auto hit = vehicleHit(scene(), feet, kSlowest)) {
        const float speed = glm::length(hit->velocity);
        // Off to the side it is on, or the vehicle would plough it along.
        if (!knockDown(hit->velocity + hit->side * (1.0f + 0.3f * speed) + glm::vec3(0.0f, std::min(0.25f * speed, 3.5f), 0.0f))) return;
        char b[64];
        std::snprintf(b, sizeof b, "is run over at %.1f m/s", double(speed));
        log(b);
        if (speed >= kBloody)
        { // (Ahead of the vehicle and faster the faster it goes, or it would drive through it.)
            const glm::vec3 way = hit->velocity / speed;
            vfx::play("effects/blood_splash.effect", hit->point + way * 0.5f + hit->side * 0.2f,
                      {.direction = glm::normalize(way + hit->side * 0.5f + glm::vec3(0.0f, 0.45f, 0.0f)), .strength = std::clamp(speed / kBloody, 1.0f, 2.0f),
                       .controls = {{"force", std::clamp(speed / 5.0f, 1.0f, 3.0f)}}});
        }
        return;
    }
    const auto coming = dodges && m_agent && !stunned() ? vehicleComing(scene(), feet, kSees) : std::nullopt;
    if (!coming) {
        m_alarm = 0.0f;
        return;
    }
    if (m_alarm < kReacts && (m_alarm += dt) >= kReacts) log("jumps out of a vehicle's way");
    if (m_alarm >= kReacts) m_feet->stepAside(coming->point, std::max(4.5f, m_feet->runSpeed), 0.5f);
}

void Npc::sit(bool seated)
{
    ve::GameObject* body = m_body.get(scene());
    if (!body) return;
    if (auto* feet = body->getComponent<ve::FootIK>()) feet->enabled = !seated;
    if (ve::Animator* a = m_animator.get(scene())) a->play("Idle", seated ? 0.0f : 0.2f);
    m_walking = false;
    static const char* const kLegs[4] = {"UpperLeg.L", "UpperLeg.R", "LowerLeg.L", "LowerLeg.R"};
    for (int i = 0; i < 4; ++i) m_legs[i] = seated ? findJoint(*body, kLegs[i]) : nullptr;
}

void Npc::ride()
{
    // A passenger gets out once the vehicle has stopped if there's a fight or nobody at the wheel.
    if (driving()) return; // (the Traveller decides for the driver)
    const ve::GameObject* v = vehicleObject();
    const DriveSeat* seat = v ? v->getComponent<DriveSeat>() : nullptr;
    if (glm::length(vehicleVelocity()) > 1.0f) return;
    const Known* t = m_perception->bestThreat();
    const bool contact = t && m_perception->clock() - t->lastPerceived < 5.0f;
    if (contact || !seat || seat->driverId() == 0) exitVehicle();
}

void Npc::lateUpdate(float)
{
    if (stunned() && !mounted() && !down()) { // bent over, swaying
        const float k = glm::smoothstep(0.0f, 0.25f, m_stunTime) * glm::smoothstep(0.0f, 0.6f, m_stun);
        const auto bend = [&](const ve::ObjectRef<>& joint, float forward, float aside) {
            if (ve::GameObject* j = joint.get(scene()))
                j->transform().setLocalRotation(j->transform().localRotation() * glm::angleAxis(glm::radians(forward * k), glm::vec3(1, 0, 0)) *
                                                glm::angleAxis(glm::radians(aside * k), glm::vec3(0, 0, 1)));
        };
        bend(m_spine, 38.0f + 5.0f * std::sin(m_stunTime * 2.1f), 9.0f * std::sin(m_stunTime * 3.3f));
        bend(m_head, 18.0f, 12.0f * std::sin(m_stunTime * 2.7f));
    }
    // Seated: thighs forward, shins down, over whatever the Animator posed this frame.
    if (!mounted()) return;
    for (int i = 0; i < 4; ++i)
        if (ve::GameObject* j = m_legs[i].get(scene()))
            j->transform().setLocalRotation(j->transform().localRotation() *
                                            glm::angleAxis(glm::radians(i < 2 ? -90.0f : 90.0f), glm::vec3(1, 0, 0)));
}

void Npc::face(const glm::vec3& point, float dt)
{
    if (ve::LookAtIK* look = m_lookIk.get(scene())) look->setTarget(point + glm::vec3(0.0f, 0.4f, 0.0f));
    if (!m_agent) return; // (seated: only the head turns)
    m_agent->updateRotation = false;
    const glm::vec3 to = point - transform().position();
    if (glm::length(glm::vec2(to.x, to.z)) < 0.05f) return;
    const float want = std::atan2(-to.x, -to.z), now = yawOf(transform().forward());
    const float turn = std::clamp(std::remainder(want - now, 6.2831853f), -glm::radians(m_agent->angularSpeed) * dt,
                                  glm::radians(m_agent->angularSpeed) * dt);
    transform().setRotation(glm::angleAxis(now + turn, glm::vec3(0, 1, 0)));
}

void Npc::aim(const glm::vec3& point, float dt)
{
    face(point, dt);
    m_aiming = true;
    if (ve::AimIK* a = m_aimIk.get(scene())) a->setTarget(point);
}

void Npc::relax()
{
    if (m_agent) m_agent->updateRotation = true;
    m_aiming = false;
    if (ve::AimIK* a = m_aimIk.get(scene())) a->clearTarget();
    if (ve::LookAtIK* look = m_lookIk.get(scene())) look->clearTarget();
}

void Npc::lookAround(float dt)
{
    m_lookPhase += dt;
    if (!m_agent) { // seated: the head turns
        if (ve::LookAtIK* look = m_lookIk.get(scene()))
            look->setTarget(transform().position() + glm::vec3(0.0f, 1.2f, 0.0f) +
                            glm::angleAxis(std::sin(m_lookPhase * 0.5f) * 1.2f, glm::vec3(0, 1, 0)) * transform().forward() * 10.0f);
        return;
    }
    m_agent->updateRotation = false;
    const float yaw = yawOf(transform().forward()) + std::sin(m_lookPhase * 0.9f) * glm::radians(50.0f) * dt;
    transform().setRotation(glm::angleAxis(yaw, glm::vec3(0, 1, 0)));
}

void Npc::sleep()
{
    if (m_dead || m_asleep) return;
    m_knockdown->standNow();
    m_stun = 0.0f;
    m_mover->stop();
    relax();
    m_brain.reset(*this);
    if (!mounted()) { // off the navmesh and out of physics: nothing invisible to bump into
        if (m_agent) removeComponent(m_agent);
        m_agent = nullptr;
        if (auto* body = getComponent<ve::Rigidbody>()) removeComponent(body);
    }
    log("sleeps (off-screen)");
    m_asleep = true;
    setActive(false);
}

void Npc::wake(const glm::vec3& at, float yaw)
{
    if (!m_asleep) return;
    m_asleep = false;
    setActive(true);
    if (!mounted()) {
        glm::vec3 p = at;
        if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene()))
            if (const auto q = nav->nearestPoint(at, {4.0f, 8.0f, 4.0f})) p = *q;
        transform().setPosition(p);
        transform().setRotation(glm::angleAxis(yaw, glm::vec3(0, 1, 0)));
        addBody();
        addAgent();
    }
    m_perception->clear(); // what it knew is long out of date
    m_brain.reset(*this);
    log("wakes");
}

void Npc::die()
{
    if (m_dead) return;
    exitVehicle(); // (falls out)
    m_dead = true;
    const ve::GameObject* killer = scene().findById(health().lastAttacker());
    log("dies (killed by " + (killer ? killer->name() : std::string("nobody")) + ")");
    m_brain.reset(*this);
    m_mover->stop();
    relax();
    if (m_agent) removeComponent(m_agent); // out of the crowd: others walk around the body
    m_agent = nullptr;
    if (auto* p = getComponent<Perceivable>()) p->enabled = false; // nobody is afraid of the dead
    m_perception->enabled = false;
    if (m_weapon) m_weapon->enabled = false;
    m_knockdown->stayDown = true;
    if (m_knockdown->phase() == Knockdown::Phase::Rising) m_knockdown->standNow();
    if (ve::GameObject* body = m_body.get(scene()); body && !down()) { // on its back where it stood (knocked over: as it lies)
        body->transform().setLocalRotation(glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0)) *
                                           glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0)));
        body->transform().setLocalPosition({0.0f, 0.15f, 0.0f});
        if (ve::Animator* a = m_animator.get(scene())) a->speed = 0.0f;
        if (auto* feet = body->getComponent<ve::FootIK>()) feet->enabled = false;
    }
}

void Npc::log(const std::string& line) const
{
    AiTrace::note(name() + ": " + line);
    static const bool on = ve::env::get("SAVANNA_AI_LOG").has_value();
    if (on) ve::log::info("[ai] {:.1f} s {}: {}", double(time().time), name(), line); // (game time: its own clock stops while it sleeps)
}

void Npc::nearMiss(uint64_t shooter, const glm::vec3& from)
{
    if (m_dead || m_asleep) return;
    const bool was = suppressed();
    m_suppression = std::min(2.0f, m_suppression + kSuppressPerMiss);
    // It knows where that came from, as if it heard the shot right there.
    if (m_perception) m_perception->hear({from, 1.0f + glm::distance(from, m_perception->eye()), shooter, false});
    if (!was && suppressed()) {
        ++pinnedDown;
        log("is pinned down");
    }
}

void Npc::update(float dt)
{
    if (m_dead) return;
    m_suppression = std::max(0.0f, m_suppression - kSuppressDecay * dt);
    if (!mounted() && m_knockdown->phase() != Knockdown::Phase::Down) mindVehicles(dt);
    if (down()) return;
    if (stunned()) {
        m_stun -= dt;
        m_stunTime += dt;
    } else {
        m_brain.update(*this, dt);
    }
    if (m_brain.switches() != m_loggedSwitches) {
        m_loggedSwitches = m_brain.switches();
        const glm::vec3 p = transform().position();
        char b[96];
        std::snprintf(b, sizeof b, " at %.1f %.1f %.1f", double(p.x), double(p.y), double(p.z));
        log(std::string("goal ") + m_brain.currentName() + b + " (" + m_brain.scores() + ")");
    }

    if (mounted()) {
        ride();
        if (ve::debug::enabled(kDebugChannel)) drawDebug();
        return;
    }
    // Walk / Idle from the actual speed.
    const glm::vec3 v = m_feet->velocity();
    const float speed = glm::length(glm::vec2(v.x, v.z));
    const bool walking = speed > 0.25f;
    if (ve::Animator* a = m_animator.get(scene())) {
        if (walking != m_walking) a->play(walking ? "Walk" : "Idle", 0.3f);
        a->speed = walking ? std::clamp(speed / std::max(m_feet->walkSpeed, 0.1f), 0.6f, 2.6f) : 1.0f;
    }
    m_walking = walking;
    if (ve::debug::enabled(kDebugChannel)) drawDebug();
}

void Npc::drawDebug() const
{
    char line[160];
    std::snprintf(line, sizeof line, "%s [%s] %s  hp %.0f  ammo %d  %s %s", name().c_str(), archetype.c_str(), m_brain.currentName(),
                  double(m_health->current), m_weapon ? m_weapon->ammo() : 0, m_mover->kind(), moveStateName(m_mover->state()));
    const glm::vec3 head = transform().position() + glm::vec3(0.0f, 2.3f, 0.0f);
    ve::debug::text(head, line, ve::debug::kYellow);
    ve::debug::text(head + glm::vec3(0.0f, -0.25f, 0.0f), m_brain.scores(), ve::debug::kWhite);
}

} // namespace savanna
