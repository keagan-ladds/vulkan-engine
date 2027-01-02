#include "Player.hpp"

#include "ai/Combat.hpp"
#include "ai/Faction.hpp"
#include "ai/Perception.hpp"

#include "Building.hpp"
#include "Footsteps.hpp"
#include "Grenade.hpp"
#include "Props.hpp"
#include "SavannaLayout.hpp"
#include "SceneLookup.hpp"
#include "Wildfire.hpp"

#include <ve/world/WorldStreamer.hpp>
#include <ve/gameplay/Interaction.hpp>
#include <ve/world/Grass.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WaterInteraction.hpp>

#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Input.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/core/Time.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Flock.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <random>

namespace savanna {

using ve::Key;

Player* localPlayer(const ve::Scene& scene)
{
    static ve::ObjectRef<Player> s_player; // (validated on every call: a new level has a new player)
    return findCached(scene, s_player);
}

Player::Player() : GameObject("Player")
{
    if (const auto n = ve::env::get("SAVANNA_SHOOT")) m_testShots = std::atoi(std::string(*n).c_str());
    m_testGrenade = ve::env::flag("SAVANNA_GRENADE"); // =1: take the scene's grenades and throw one, 2 s in
    // Input actions: gameplay code asks for "Jump" rather than a specific key,
    // so bindings can change without touching the logic.
    ve::Input& in = input();
    in.bindAction("Jump", Key::Space);
    in.bindAction("Sprint", Key::LShift);
    in.bindAction("Use", Key::E);
    in.bindAction("Use", ve::MouseButton::Left);
    in.bindAction("Throw", Key::Q);
    in.bindAction("Throw", ve::MouseButton::Right);
    in.bindAction("ThrowHeld", ve::MouseButton::Left); // (with a grenade in hand: "Use" is then the key only)
    in.bindAction("ToggleFly", Key::F);
    in.bindAction("Shoot", Key::V);
    in.bindAction("Shoot", ve::GamepadButton::LeftShoulder);
    in.bindAction("Torch", Key::T);
    in.bindAction("Torch", ve::GamepadButton::DPadDown);
    in.bindAction("LightFire", Key::G);
    // Gamepad (Xbox layout): left stick moves, right stick looks.
    in.bindAction("Jump", ve::GamepadButton::A);
    in.bindAction("Use", ve::GamepadButton::X);
    in.bindAction("Throw", ve::GamepadAxis::RightTrigger);
    in.bindAction("Sprint", ve::GamepadButton::LeftStick);
    in.bindAction("ToggleFly", ve::GamepadButton::Y);
    in.bindAxis("MoveX", Key::A, Key::D);
    in.bindAxis("MoveX", ve::GamepadAxis::LeftX);
    in.bindAxis("MoveY", Key::S, Key::W);
    in.bindAxis("MoveY", ve::GamepadAxis::LeftY, -1.0f); // stick up = forward
    in.bindAxis("LookX", ve::GamepadAxis::RightX);
    in.bindAxis("LookY", ve::GamepadAxis::RightY);

    // Physics capsule that walks over terrain, rocks and steps, collides with
    // trees and huts, and pushes crates. Its position is our feet.
    m_controller = &addComponent<ve::CharacterController>();
    m_controller->radius = 0.35f;
    m_controller->height = 1.8f;
    m_controller->maxSlopeDegrees = 48.0f;
    m_controller->stepHeight = 0.45f;
    addComponent<ve::GrassBender>().radius = 0.7f; // walking through grass parts it
    // Wading leaves ripples and foam (the engine's ripple simulation), and
    // tells us how deep the water at our feet is.
    m_wade = &addComponent<ve::WaterDisturber>();
    m_wade->radius = 0.2f; // (the legs: narrow, so the ripples are small)
    m_wade->depthMarks = {0.45f, 1.1f}; // knee deep, waist deep
    addComponent<ve::Interactor>().action = "Use";   // looks for ve::Interactables (trees, bushes, sunstones)
    // A side in the faction system, and something NPCs can see (docs/19-npc-architecture.md).
    addComponent<Faction>("player");
    addComponent<Perceivable>().center = {0.0f, 1.1f, 0.0f};
    addComponent<ve::FlockThreat>().offset = {0.0f, 0.9f, 0.0f}; // fish and birds keep away
}

void Player::start()
{
    addComponent<ve::StreamingFocus>(); // the streamed world loads around every player (a host: all of them)
    // The camera lives on a child "Head" object at eye height: the body only
    // yaws, the head also pitches.
    ve::GameObject& head = scene().spawn("Head");
    m_head = &head;
    head.setParent(this, false);
    head.transform().setLocalPosition({0.0f, eyeHeight, 0.0f});
    auto& cam = head.addComponent<ve::Camera>();
    cam.fovDegrees = 65.0f;
    cam.nearPlane = 0.1f;
    cam.farPlane = 4000.0f;
    // A torch held a little right of and below the eyes (a ve::SpotLight
    // shines along its object's forward, like the camera): T / pad d-pad down.
    ve::GameObject& torch = scene().spawn("Flashlight"); // (not "Torch": the camp torches are found by that name)
    torch.setParent(&head, false);
    torch.transform().setLocalPosition({0.25f, -0.2f, 0.0f});
    auto& beam = torch.addComponent<ve::SpotLight>();
    beam.color = {1.0f, 0.9f, 0.75f};
    beam.intensity = 40.0f;
    beam.range = 30.0f;
    beam.castShadows = true;
    // An old torch: the cookie shapes the beam (dim bulb hole, hot ring,
    // dented-reflector ripples, a wide dim spill) and the cheap lens fringes
    // it red outside / blue inside. The cone itself is only the outer edge
    // now. SAVANNA_TORCH_COOKIE=0: the plain cone, for comparison.
    if (ve::env::flag("SAVANNA_TORCH_COOKIE", true)) {
        beam.innerAngle = 26.0f;
        beam.outerAngle = 32.0f;
        beam.cookie = "textures/torch_cookie_mask.png";
        beam.chromaticAberration = 0.03f;
    } else {
        beam.innerAngle = 12.0f;
        beam.outerAngle = 24.0f;
    }
    beam.enabled = ve::env::flag("SAVANNA_TORCH"); // SAVANNA_TORCH=1: start with it on (screenshots)
    m_torch = &beam;
    input().setMouseCaptured(true);
}

ve::SpotLight* Player::torch() const
{
    return m_torch.get(scene());
}

void Player::setTorch(bool on)
{
    if (ve::SpotLight* t = torch()) t->enabled = on;
}

void Player::setThrowable(std::shared_ptr<ve::Mesh> mesh, std::shared_ptr<ve::Material> material, ve::Collider collider)
{
    m_rockMesh = std::move(mesh);
    m_rockMaterial = std::move(material);
    m_rockCollider = std::move(collider);
}

void Player::teleport(const glm::vec3& feet, float yaw)
{
    m_yaw = yaw;
    transform().setPosition(feet);
    m_controller->teleport(feet);
}

void Player::startAt(const glm::vec3& feet, float yaw)
{
    exitVehicle(); // (nothing on foot)
    m_fly = m_jumpRequested = false;
    m_walkVelocity = glm::vec3(0.0f);
    m_fallSpeed = 0.0f; // (a fall before this doesn't hurt on landing here)
    m_pitch = 0.0f;
    teleport(feet, yaw);
}

void Player::saveState(ve::Json& out) const
{
    const glm::vec3 p = transform().position();
    out = {{"position", {p.x, p.y, p.z}}, {"yaw", m_yaw}, {"pitch", m_pitch}, {"flying", m_fly}, {"health", health}, {"stamina", stamina}};
}

void Player::loadState(const ve::Json& in)
{
    const ve::Json& p = in.value("position", ve::Json::array());
    if (p.is_array() && p.size() == 3) teleport({p[0].get<float>(), p[1].get<float>(), p[2].get<float>()}, in.value("yaw", m_yaw));
    m_pitch = in.value("pitch", m_pitch);
    m_fly = in.value("flying", m_fly);
    health = in.value("health", maxHealth);
    stamina = in.value("stamina", maxStamina);
}

void Player::damage(float amount, const std::string& cause)
{
    if (amount <= 0.0f || m_fly) return;
    health = std::max(0.0f, health - amount);
    m_sinceHurt = 0.0f;
    if (health > 0.0f) return;
    // Collapsed: wake up where the scene starts, a little worse for wear.
    notify("You collapsed (" + cause + ") and woke up at the camp", 4.0f);
    health = maxHealth * 0.5f;
    stamina = maxStamina;
    const ve::Terrain* t = ve::Terrain::find(scene());
    if (const auto* marker = scene().findFirst<PlayerStart>()) return teleport(marker->feet(t), marker->yaw());
    const glm::vec2 c = layout::kCamp + glm::vec2(6.0f, 6.0f);
    teleport({c.x, t ? t->height(c.x, c.y) : 3.2f, c.y}, m_yaw);
}

void Player::setPose(const glm::vec3& feet, float yawDegrees, float pitchDegrees)
{
    teleport(feet, glm::radians(yawDegrees));
    m_pitch = glm::radians(pitchDegrees);
    m_fly = true;
}

bool Player::grounded() const
{
    return m_controller->grounded();
}

glm::vec3 Player::eyePosition() const
{
    const ve::GameObject* head = m_head.get(scene());
    return head ? head->transform().position() : transform().position() + glm::vec3(0, eyeHeight, 0);
}

glm::vec3 Player::lookDirection() const
{
    const ve::GameObject* head = m_head.get(scene());
    return head ? head->transform().forward() : transform().forward();
}

void Player::throwRock()
{
    if (!m_rockMesh || !m_rockCollider.valid()) return;
    // A small dynamic body launched along the view direction. The renderer
    // and physics both pick it up automatically from its components.
    auto& rock = scene().spawn("Thrown rock");
    rock.tag = "thrown";
    const glm::vec3 dir = lookDirection();
    rock.transform().setPosition(eyePosition() + dir * 0.7f);
    rock.transform().setLocalScale(0.22f);
    rock.addComponent<ve::MeshRenderer>(m_rockMesh, m_rockMaterial);
    auto& body = rock.addComponent<ve::Rigidbody>(m_rockCollider, ve::BodyType::Dynamic);
    body.layer = "Debris";  // (Savanna's collision layer for loose things: the Use ray looks past them)
    body.surface = "Stone";
    body.mass = 3.0f;
    body.restitution = 0.25f;
    body.friction = 0.8f;
    body.continuousCollision = true; // fast + small: don't tunnel through things
    body.setLinearVelocity(dir * throwSpeed + m_controller->velocity());
    // A splash where it lands in water (the disturber's entry, scaled by how fast it falls).
    auto& splash = rock.addComponent<ve::WaterDisturber>();
    splash.radius = 0.3f;
    splash.strength = 2.0f;

    // Keep the world tidy: only the most recent rocks stay.
    m_thrown.push_back(&rock);
    if (m_thrown.size() > 30) {
        if (ve::GameObject* oldest = m_thrown.front().get(scene())) oldest->destroy();
        m_thrown.pop_front();
    }
}

void Player::equip(int slot)
{
    if (slot < 0 || slot >= kHotbarSlots) return;
    const std::string& item = gameState().inventory.slots[size_t(slot)].item;
    if (item.empty()) return;
    const ItemType* type = itemType(item);
    if (slot == m_held) m_held = -1;
    else if (type && type->held) {
        m_held = slot;
        notify(type->name + " in hand: click to throw, " + std::to_string(slot + 1) + " to put it away");
    }
}

bool Player::throwHeld()
{
    if (m_held < 0 || m_driving || m_sinceThrow < 0.6f) return false;
    Inventory::Stack& stack = gameState().inventory.slots[size_t(m_held)];
    if (stack.item != "grenade") return false;
    m_sinceThrow = 0.0f;
    if (--stack.count <= 0) {
        stack = {};
        m_held = -1;
    }
    const glm::vec3 eye = eyePosition(), dir = lookDirection();
    // Out in front of us even when looking down (it would bounce off our own capsule), but not into a wall.
    const glm::vec3 ahead(-std::sin(m_yaw), 0.0f, -std::cos(m_yaw));
    glm::vec3 out = dir * 0.6f;
    out += ahead * std::max(0.5f - glm::dot(out, ahead), 0.0f);
    const float reach = glm::length(out);
    out /= reach;
    const auto wall = physics().raycast(eye, out, reach + 0.15f);
    auto& grenade = scene().spawn<Grenade>();
    grenade.transform().setPosition(eye + out * (wall ? std::max(wall->distance - 0.15f, 0.0f) : reach));
    grenade.velocity = dir * throwSpeed + glm::vec3(0.0f, 2.5f, 0.0f) + m_controller->velocity();
    return true;
}

void Player::push(const glm::vec3& velocity)
{
    if (m_fly || m_driving) return;
    m_walkVelocity += glm::vec3(velocity.x, 0.0f, velocity.z);
    if (velocity.y > 1.0f) m_controller->jump(velocity.y);
}

// The hotbar's keys, and the thing in the hand.
void Player::updateHeld()
{
    ve::Input& in = input();
    m_sinceThrow += time().deltaTime;
    if (!m_driving && !Builder::building(scene()))
        for (int i = 0; i < kHotbarSlots; ++i)
            if (in.keyPressed(Key(int(Key::Num1) + i))) equip(i);
    if (m_held >= 0) { // (it may have been moved or dropped in the inventory)
        const ItemType* type = itemType(gameState().inventory.slots[size_t(m_held)].item);
        if (!type || !type->held) m_held = -1;
    }
    const bool holding = m_held >= 0 && !m_driving && !Builder::building(scene());
    // A click throws, so it doesn't use what we look at as well: E still does.
    if (auto* use = getComponent<ve::Interactor>()) {
        use->action = holding ? "" : "Use";
        if (holding && in.actionPressed("Use") && !in.actionPressed("ThrowHeld")) use->interact();
    }
    ve::GameObject* visual = m_heldVisual.get(scene());
    if (!visual && holding) {
        if (ve::GameObject* head = m_head.get(scene())) {
            visual = &scene().spawn("Held item");
            visual->setParent(head, false);
            visual->transform().setLocalPosition({0.27f, -0.3f, -0.6f});
            visual->transform().setLocalScale(kGrenadeScale);
            addGrenadeMesh(*visual);
            m_heldVisual = visual;
        }
    }
    if (visual) visual->setActive(holding && m_sinceThrow > 0.4f); // (the next one after a moment)
}

bool Player::shoot(const glm::vec3& direction)
{
    const auto hit = physics().raycast(eyePosition(), direction, 150.0f);
    // NPCs hear it, NPCs it nearly hits keep their heads down, and whoever it hits is hurt
    // (docs/19-npc-architecture.md).
    Perception::emitSound(scene(), {eyePosition(), kGunshotRange, id(), true});
    suppressAlong(scene(), eyePosition(), hit ? hit->point : eyePosition() + glm::normalize(direction) * 150.0f, id(),
                  hit ? hit->gameObject : nullptr);
    if (!hit) return false;
    if (hit->gameObject && applyDamage(*hit->gameObject, kShotDamage, id(), eyePosition())) return true;
    // Only on things that don't move: a decal stays where it was put (a
    // crate rolling away would leave its hole floating in the air).
    if (hit->body && hit->body->type != ve::BodyType::Static) return false;
    if (!m_bulletHole.albedoTexture) {
        m_bulletHole.albedoTexture = assets().loadTexture("textures/decals/bullet_hole_albedo.png");
        m_bulletHole.normalTexture = assets().loadTexture("textures/decals/bullet_hole_normal.png");
        m_bulletHole.normalStrength = 1.5f;
        m_bulletHole.roughness = 0.95f; // torn, dusty: never shiny (even in a wet puddle)
        m_bulletHole.roughnessOpacity = 1.0f;
        m_bulletHole.sortOrder = 10;   // over puddles and cracks
        m_bulletHole.drawDistance = 60.0f;
    }
    static std::mt19937 rng(4242);
    const float spin = std::uniform_real_distribution<float>(0.0f, 6.2831853f)(rng);
    const float size = std::uniform_real_distribution<float>(0.16f, 0.24f)(rng);
    // 60 s, then a 3 s fade; the system's ring buffer replaces the oldest when full.
    renderer().decals().spawn(m_bulletHole, ve::DecalSystem::onSurface(hit->point, hit->normal, {size, size}, 0.15f, spin),
                              60.0f, 3.0f);
    return true;
}

void Player::update(float)
{
    ve::Input& in = input();
    // (Escape opens the pause menu and Tab the inventory: MainMenu.hpp, Inventory.hpp.)
    if (in.actionPressed("Torch")) {
        if (ve::SpotLight* t = torch()) t->enabled = !t->enabled;
    }
    updateHeld();
    if (m_driving) {
        drive(time().deltaTime);
        return;
    }

    // Look (always in real time, unaffected by Time::timeScale).
    if (in.mouseCaptured()) {
        const glm::vec2 d = in.mouseDelta() * mouseSensitivity;
        m_yaw -= d.x;
        m_pitch = std::clamp(m_pitch - d.y, -1.5f, 1.5f);
    }
    // Gamepad look: radians per second at full deflection.
    const float stick = 2.6f * time().unscaledDeltaTime;
    m_yaw -= in.axisValue("LookX") * stick;
    m_pitch = std::clamp(m_pitch - in.axisValue("LookY") * stick, -1.5f, 1.5f);
    transform().setLocalRotation(glm::angleAxis(m_yaw, glm::vec3(0, 1, 0)));
    if (ve::GameObject* head = m_head.get(scene())) head->transform().setLocalRotation(glm::angleAxis(m_pitch, glm::vec3(1, 0, 0)));

    // Edges ("pressed this frame") must be read in update(): fixedUpdate may
    // run zero or several times per frame. Hand them over as flags.
    if (in.actionPressed("Jump") && (m_fly || stamina >= 10.0f)) m_jumpRequested = true;

    // Vitals: stamina comes back a moment after it was last used, health
    // slowly after a while without getting hurt. Standing in a fire burns.
    const float dt = time().deltaTime;
    m_sinceStamina += dt;
    m_sinceHurt += dt;
    if (m_sinceStamina > 0.8f) stamina = std::min(maxStamina, stamina + 18.0f * dt);
    if (m_exhausted && stamina > maxStamina * 0.3f) m_exhausted = false;
    if (m_sinceHurt > 4.0f) health = std::min(maxHealth, health + 1.5f * dt);
    if (!m_fly)
        for (const auto& campfire : Campfire::all())
            if (const Campfire* fire = campfire.get(scene())) {
                const glm::vec3 d = transform().position() - fire->transform().position();
                if (glm::length(glm::vec2(d.x, d.z)) < 0.95f && std::abs(d.y) < 1.2f) damage(22.0f * dt, "burnt");
            }
    if (in.actionPressed("ToggleFly")) {
        m_fly = !m_fly;
        if (!m_fly) m_controller->teleport(transform().position()); // land where we are
    }

    if (!Builder::building(scene())) { // (there the mouse places and removes pieces)
        if (m_held >= 0) {
            if (in.actionPressed("ThrowHeld") || in.actionPressed("Throw")) throwHeld();
        } else if (in.actionPressed("Throw")) {
            throwRock();
        }
    }
    if (m_testGrenade && time().time > 2.0f) { // (test hook) the whole way: pick up, hold, throw
        m_testGrenade = false;
        if (auto* pickup = scene().findFirst<GrenadePickup>()) pickup->pickUp();
        for (int i = 0; i < kHotbarSlots && m_held < 0; ++i) equip(i);
        const bool thrown = throwHeld();
        ve::log::info("SAVANNA_GRENADE: thrown {}, {} left", thrown, gameState().inventory.count("grenade"));
    }
    if (in.actionPressed("Shoot")) shoot();
    if (in.actionPressed("LightFire")) { // the grass a few steps ahead
        const glm::vec3 d = lookDirection();
        const glm::vec2 ahead = glm::length(glm::vec2(d.x, d.z)) > 1e-3f ? glm::normalize(glm::vec2(d.x, d.z)) : glm::vec2(0.0f, -1.0f);
        if (auto* fire = scene().findFirst<Wildfire>()) fire->light(transform().position() + glm::vec3(ahead.x, 0.0f, ahead.y) * 2.5f);
    }
    if (m_testShots > 0 && time().time > 1.0f) {
        // (test hook) a spread of shots around the view centre, all at once
        std::mt19937 spread(99);
        std::normal_distribution<float> n(0.0f, 0.06f);
        const glm::vec3 d = lookDirection(), r = transform().right(), u = glm::cross(r, d);
        for (; m_testShots > 0; --m_testShots) shoot(glm::normalize(d + r * n(spread) + u * n(spread)));
    }

    if (m_fly) {
        // Free flight (noclip): move directly, dragging the physics capsule along.
        const float flyDt = time().unscaledDeltaTime; // flying ignores slow motion
        glm::vec3 move = lookDirection() * in.axisValue("MoveY") + transform().right() * in.axisValue("MoveX");
        move.y += in.axis(Key::LCtrl, Key::Space);
        const float speed = flySpeed * (in.actionDown("Sprint") ? 4.0f : 1.0f);
        glm::vec3 p = transform().position() + move * speed * flyDt;
        if (const ve::Terrain* t = ve::Terrain::find(scene())) p.y = std::max(p.y, t->height(p.x, p.z));
        m_controller->teleport(p);
    }
}

void Player::fixedUpdate(float)
{
    if (m_fly || m_driving) return;
    ve::Input& in = input();

    // Desired horizontal velocity from WASD, relative to where we face.
    const glm::vec3 fwd = glm::vec3(-std::sin(m_yaw), 0.0f, -std::cos(m_yaw));
    const glm::vec3 right = glm::vec3(std::cos(m_yaw), 0.0f, -std::sin(m_yaw));
    glm::vec3 wish = fwd * in.axisValue("MoveY") + right * in.axisValue("MoveX");
    if (glm::length(wish) > 1.0f) wish = glm::normalize(wish);
    const glm::vec3 feet = transform().position();
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    // Water slows us down, more the deeper it is (knee deep: 3/4, waist deep: under half).
    const float wadeDepth = m_wade && m_wade->inWater() ? std::max(m_wade->depth(), 0.0f) : 0.0f;
    const bool wading = wadeDepth > 0.0f || (terrain && terrain->height(feet.x, feet.z) < terrain->waterLevel - 0.3f);
    const float dt = time().fixedDeltaTime;
    m_sprinting = in.actionDown("Sprint") && !m_exhausted && glm::length(wish) > 0.1f && m_controller->grounded();
    if (m_sprinting) {
        stamina = std::max(0.0f, stamina - 20.0f * dt);
        m_sinceStamina = 0.0f;
        if (stamina <= 0.0f) m_exhausted = true;
    }
    float speed = m_sprinting ? sprintSpeed : walkSpeed;
    if (wading) speed *= wadeDepth > 0.0f ? 1.0f - 0.6f * std::min(wadeDepth / 1.1f, 1.0f) : 0.5f;

    // Smooth the horizontal velocity: snappy on the ground, floaty in the air.
    const float accel = m_controller->grounded() ? 12.0f : 2.0f;
    m_walkVelocity += (wish * speed - m_walkVelocity) * std::min(1.0f, accel * time().fixedDeltaTime);

    if (m_jumpRequested && m_controller->grounded()) {
        m_controller->jump(jumpSpeed);
        stamina = std::max(0.0f, stamina - 10.0f);
        m_sinceStamina = 0.0f;
    }
    m_jumpRequested = false;
    // Falls: the faster the landing, the more it hurts.
    const bool grounded = m_controller->grounded();
    if (!grounded) m_fallSpeed = std::max(m_fallSpeed, -m_controller->velocity().y);
    else if (!m_wasGrounded) {
        if (m_fallSpeed > 11.0f) damage((m_fallSpeed - 11.0f) * 9.0f, "a bad fall");
        m_fallSpeed = 0.0f;
    }
    if (grounded && !m_wasGrounded) footstep(); // landing
    m_wasGrounded = grounded;
    // The controller applies gravity, collides, climbs steps and pushes crates.
    m_controller->move(m_walkVelocity, time().fixedDeltaTime);
    // Footsteps every stride, by surface.
    const float v = glm::length(glm::vec2(m_walkVelocity.x, m_walkVelocity.z));
    if (grounded && v > 0.6f) {
        m_stride += v * dt;
        if (m_stride > (m_sprinting ? 2.3f : 1.5f)) {
            m_stride = 0.0f;
            footstep();
        }
    }
}

DriveSeat* Player::vehicleSeat() const
{
    return m_driving ? m_seat.get(scene()) : nullptr;
}

void Player::enterVehicle(DriveSeat& seat)
{
    if (m_driving || !seat.vehicle()) return;
    m_seat = &seat;
    m_driving = true;
    seat.setOccupied(true);
    m_fly = false;
    m_walkVelocity = glm::vec3(0.0f);
    m_steer = m_lookYaw = m_lookPitch = m_driveTime = 0.0f;
    m_chaseYaw = ve::math::yawOf(seat.transform().forward());
    m_controller->setCollision(false); // (the capsule would sit inside the chassis)
    if (auto* look = getComponent<ve::Interactor>()) look->enabled = false;
    drive(0.0f); // the camera behind it now, not next frame
}

void Player::exitVehicle()
{
    if (!m_driving) return;
    DriveSeat* seat = m_seat.get(scene());
    m_driving = false;
    m_seat = nullptr;
    glm::vec3 feet = transform().position();
    float yaw = m_yaw;
    if (seat) {
        seat->setOccupied(false);
        // Step out beside it: the seat's side first, then the other; on the
        // ground there, where a standing capsule fits.
        const ve::Transform& t = seat->transform();
        const auto* chassis = seat->gameObject().getComponent<ve::Rigidbody>();
        ve::QueryFilter filter;
        filter.ignore = chassis;
        bool found = false;
        for (const float side : {1.0f, -1.0f}) {
            const glm::vec3 local = seat->exitOffset * glm::vec3(side, 1.0f, 1.0f);
            const glm::vec3 at = glm::vec3(t.worldMatrix() * glm::vec4(local, 1.0f));
            const auto ground = physics().raycast(at + glm::vec3(0.0f, 2.5f, 0.0f), {0.0f, -1.0f, 0.0f}, 6.0f, filter);
            if (!ground) continue;
            const glm::vec3 stand = ground->point + glm::vec3(0.0f, 0.05f, 0.0f);
            const float r = m_controller->radius, h = m_controller->height;
            ve::QueryFilter solid;
            if (!physics().overlapSphere(stand + glm::vec3(0.0f, r + 0.05f, 0.0f), r, solid).empty() ||
                !physics().overlapSphere(stand + glm::vec3(0.0f, h - r, 0.0f), r, solid).empty())
                continue;
            feet = stand;
            found = true;
            break;
        }
        if (!found) feet = glm::vec3(t.worldMatrix() * glm::vec4(seat->exitOffset, 1.0f)) + glm::vec3(0.0f, 1.0f, 0.0f);
        yaw = m_chaseYaw + m_lookYaw;
    }
    teleport(feet, yaw);
    m_controller->setCollision(true);
    m_pitch = 0.0f;
    if (auto* look = getComponent<ve::Interactor>()) look->enabled = true;
}

void Player::drive(float dt)
{
    DriveSeat* seat = m_seat.get(scene());
    ve::Vehicle* vehicle = seat ? seat->vehicle() : nullptr;
    if (!vehicle) { // (deleted under us)
        exitVehicle();
        return;
    }
    ve::Input& in = input();
    m_driveTime += dt;
    if (m_driveTime > 0.3f && in.actionPressed("Use")) { // (not the press that got us in)
        exitVehicle();
        return;
    }

    // The pedals: forwards / backwards, braking first when it asks for the
    // other way while still moving (the gearbox would fight it otherwise).
    const glm::vec3 ask = driveOverride ? *driveOverride
                                        : glm::vec3(in.axisValue("MoveY"), in.axisValue("MoveX"), in.actionDown("Jump") ? 1.0f : 0.0f);
    const float speed = vehicle->forwardSpeed();
    if (ask.x * speed < 0.0f && std::abs(speed) > 1.0f) {
        vehicle->throttle = 0.0f;
        vehicle->brake = std::abs(ask.x);
    } else {
        vehicle->throttle = ask.x;
        vehicle->brake = 0.0f;
    }
    // Steering eases to full lock in a third of a second (keys are all or nothing), and
    // locks less the faster it goes: no more than corners at half a g (a turn of radius
    // wheelbase / tan(angle) at speed v pulls v^2 tan(angle) / wheelbase), which a jeep's
    // high body takes without rolling (full lock at 10 m/s pulls over a g and rolls it).
    m_steer += std::clamp(ask.y - m_steer, -3.0f * dt, 3.0f * dt);
    constexpr float kMaxLateral = 5.0f; // m/s^2
    const float wheelbase = std::abs(vehicle->rearAxle - vehicle->frontAxle);
    const float lock = glm::radians(std::max(vehicle->maxSteerAngle, 1.0f));
    const float grip = std::atan(kMaxLateral * wheelbase / std::max(speed * speed, 1e-3f));
    vehicle->steering = m_steer * std::min(1.0f, grip / lock);
    vehicle->handBrake = std::clamp(ask.z, 0.0f, 1.0f);

    // The chase camera: behind the vehicle (its heading, smoothed), swung by the mouse / right stick,
    // drifting back behind it once it moves.
    const glm::vec2 mouse = in.mouseCaptured() ? in.mouseDelta() * mouseSensitivity : glm::vec2(0.0f);
    const float stick = 2.6f * time().unscaledDeltaTime;
    const float swing = -mouse.x - in.axisValue("LookX") * stick;
    m_lookYaw += swing;
    m_lookPitch = std::clamp(m_lookPitch + mouse.y + in.axisValue("LookY") * stick, -0.25f, 1.1f);
    if (std::abs(speed) > 3.0f && swing == 0.0f) m_lookYaw *= std::exp(-1.5f * dt);
    const ve::Transform& t = seat->transform();
    const float heading = ve::math::yawOf(t.forward());
    const float turn = std::remainder(heading - m_chaseYaw, 6.2831853f);
    m_chaseYaw += turn * (1.0f - std::exp(-5.0f * dt));
    const float yaw = m_chaseYaw + m_lookYaw, pitch = 0.2f + m_lookPitch;
    const glm::vec3 target = glm::vec3(t.worldMatrix() * glm::vec4(seat->cameraTarget, 1.0f));
    const glm::vec3 back(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch));
    const glm::vec3 lift(0.0f, seat->cameraHeight, 0.0f);
    float reach = seat->cameraDistance;
    ve::QueryFilter filter; // (walls and the ground pull the camera in; not the vehicle itself)
    filter.ignore = seat->gameObject().getComponent<ve::Rigidbody>();
    filter.dynamics = false;
    const glm::vec3 pivot = target + lift * 0.5f, toEye = glm::normalize(back * reach + lift * 0.5f);
    const float span = glm::length(back * reach + lift * 0.5f);
    if (const auto hit = physics().sphereCast(pivot, 0.25f, toEye, span, filter)) reach *= std::max(hit->distance / span, 0.15f);
    glm::vec3 eye = target + lift * (reach / seat->cameraDistance) + back * reach;
    if (const ve::Terrain* ground = ve::Terrain::find(scene())) eye.y = std::max(eye.y, ground->height(eye.x, eye.z) + 0.4f);
    const glm::vec3 look = target - eye;
    m_yaw = ve::math::yawOf(look);
    m_pitch = std::asin(std::clamp(look.y / std::max(glm::length(look), 1e-4f), -1.0f, 1.0f));
    m_controller->teleport(eye - glm::vec3(0.0f, eyeHeight, 0.0f));
    transform().setLocalRotation(glm::angleAxis(m_yaw, glm::vec3(0, 1, 0)));
    if (ve::GameObject* head = m_head.get(scene())) head->transform().setLocalRotation(glm::angleAxis(m_pitch, glm::vec3(1, 0, 0)));
}

void Player::footstep()
{
    // The physics surface underfoot -> a sound (Footsteps.hpp).
    m_stepSurface = m_controller->groundSurface();
    const glm::vec3 feet = transform().position();
    // NPCs nearby hear it: a sprint carries further (docs/19-npc-architecture.md).
    Perception::emitSound(scene(), {feet, m_sprinting ? kSprintStepRange : kStepRange, id()});
    const std::string sound = footstepSound(scene(), m_stepSurface, feet);
    m_stepSound = sound;
    static std::mt19937 rng(5);
    const int variant = int(rng() % 3);
    try {
        auto clip = assets().loadAudio("audio/footstep_" + sound + "_" + std::to_string(variant) + ".wav");
        ve::OneShotSettings s;
        s.volume = m_sprinting ? 0.45f : 0.3f;
        s.pitch = std::uniform_real_distribution<float>(0.9f, 1.1f)(rng);
        s.position = feet;
        s.maxDistance = 25.0f;
        audio().playOneShot(*clip, s);
    } catch (const std::exception&) {
    }
}

} // namespace savanna

namespace savanna {
ve::Camera* Player::camera() const
{
    const ve::GameObject* head = m_head.get(scene());
    return head ? head->getComponent<ve::Camera>() : nullptr;
}
} // namespace savanna
