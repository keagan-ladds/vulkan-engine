#include "Grenade.hpp"

#include "Inventory.hpp"
#include "Player.hpp"
#include "Props.hpp"
#include "ai/Npc.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/gameplay/Interaction.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <vfx/EffectPlayer.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace savanna {

VE_REGISTER_TYPE(GrenadePickup, "GrenadePickup")
{
    t.category("Savanna");
    t.field("count", &GrenadePickup::count).range(1, 20).tooltip("how many grenades it gives");
}

void addGrenadeMesh(ve::GameObject& object)
{
    static std::weak_ptr<ve::Mesh> shared;
    auto mesh = shared.lock();
    if (!mesh) {
        mesh = ve::Mesh::create(ve::Engine::get().renderer(), itemMesh("grenade"), {}, "grenade");
        shared = mesh;
    }
    object.addComponent<ve::MeshRenderer>(mesh, propMaterial());
}

// -----------------------------------------------------------------------------
// GrenadePickup
// -----------------------------------------------------------------------------

void GrenadePickup::start()
{
    // A few lying together.
    for (int i = 0; i < std::min(count, 3); ++i) {
        ve::GameObject& o = scene().spawn("GrenadeVisual");
        o.setParent(this, false);
        const float a = float(i) * 2.1f;
        o.transform().setLocalPosition({0.07f * std::cos(a), 0.0f, 0.07f * std::sin(a)});
        o.transform().setLocalScale(kGrenadeScale);
        addGrenadeMesh(o);
    }
    // No collider: the player's Interactor finds it in its view cone.
    auto& use = addComponent<ve::Interactable>();
    use.prompt = count == 1 ? "Pick up grenade" : "Pick up grenades";
    use.focusOffset = {0.0f, 0.15f, 0.0f};
    use.onUse = [this](ve::GameObject&) { pickUp(); };
}

void GrenadePickup::pickUp()
{
    if (isDestroyed()) return;
    Inventory& inventory = gameState().inventory;
    const int left = inventory.add("grenade", count);
    if (left == count) return notify("No room for grenades");
    std::string text = "+" + std::to_string(count - left) + " grenades";
    for (int i = 0; i < Player::kHotbarSlots; ++i)
        if (inventory.slots[size_t(i)].item == "grenade") {
            text += ": press " + std::to_string(i + 1) + " to hold one";
            break;
        }
    notify(text, 4.0f);
    if (auto sound = assets().loadAudio("audio/pickup.wav")) audio().playOneShot(*sound, 0.4f);
    count = left;
    if (left == 0) destroy();
}

// -----------------------------------------------------------------------------
// Grenade
// -----------------------------------------------------------------------------

void Grenade::start()
{
    constexpr float size = 0.5f * kGrenadeScale; // of the ball it rolls as (m)
    ve::GameObject& visual = scene().spawn("GrenadeVisual");
    visual.setParent(this, false);
    visual.transform().setLocalPosition({0.0f, -0.5f * kGrenadeScale, 0.0f}); // (its mesh stands on its origin)
    visual.transform().setLocalScale(kGrenadeScale);
    addGrenadeMesh(visual);

    auto& body = addComponent<ve::Rigidbody>(ve::Collider::sphere(size), ve::BodyType::Dynamic);
    body.layer = "Debris"; // (the Use ray looks past it)
    body.surface = "Metal";
    body.mass = 0.5f;
    body.restitution = 0.3f;
    body.friction = 0.9f;
    body.angularDamping = 8.0f; // (a ball would roll on for ever)
    body.continuousCollision = true;
    body.setLinearVelocity(velocity);
    body.setAngularVelocity(glm::cross(glm::vec3(0, 1, 0), velocity) * 0.6f);
    auto& splash = addComponent<ve::WaterDisturber>();
    splash.radius = 0.15f;
    splash.strength = 1.5f;
}

void Grenade::update(float dt)
{
    fuse -= dt;
    if (fuse > 0.0f || isDestroyed()) return;
    const glm::vec3 at = transform().position();
    // The effect stands on the ground it lies on; one that is still in the air goes off there.
    ve::QueryFilter ground;
    ground.dynamics = false;
    const auto hit = physics().raycast(at + glm::vec3(0.0f, 0.1f, 0.0f), {0.0f, -1.0f, 0.0f}, 1.0f, ground);
    vfx::play("effects/grenade_explosion.effect", hit ? hit->point : at, {.direction = hit ? hit->normal : glm::vec3(0, 1, 0)});
    blast(scene(), at + glm::vec3(0.0f, 0.2f, 0.0f), radius, impulse);
    destroy();
}

void blast(ve::Scene& scene, const glm::vec3& at, float radius, float impulse)
{
    constexpr float kFastest = 14.0f;  // m/s
    constexpr float kLift = 0.45f;     // things fly up as well as away
    constexpr float kBehindWall = 0.15f;
    ve::PhysicsWorld& physics = ve::Engine::get().physics();
    // How much of it gets to a place (0..1), and which way it pushes there.
    const auto pushAt = [&](const glm::vec3& place, glm::vec3& way) {
        const glm::vec3 to = place - at;
        const float away = glm::length(to);
        way = glm::normalize((away > 0.01f ? to / away : glm::vec3(0.0f)) + glm::vec3(0.0f, kLift, 0.0f));
        const float k = std::clamp(1.0f - away / radius, 0.0f, 1.0f);
        ve::QueryFilter walls;
        walls.dynamics = false;
        const bool covered = away > 0.3f && physics.raycast(at, to, away - 0.2f, walls).has_value();
        return k * (covered ? kBehindWall : 1.0f);
    };

    ve::QueryFilter loose;
    loose.statics = false;
    std::set<ve::Rigidbody*> pushed;
    for (const ve::RaycastHit& hit : physics.overlapSphere(at, radius, loose)) {
        ve::Rigidbody* body = hit.body;
        if (!body || body->type != ve::BodyType::Dynamic || !pushed.insert(body).second) continue;
        const glm::vec3 place = body->simulatedPosition();
        glm::vec3 way;
        float push = impulse * pushAt(place, way);
        if (body->mass > 0.0f) push = std::min(push, body->mass * kFastest);
        // (Below its middle, so that it tumbles.)
        if (push > 0.0f) body->addImpulseAt(way * push, place - glm::vec3(0.0f, 0.12f, 0.0f));
    }
    if (Player* player = localPlayer(scene)) {
        glm::vec3 way;
        const float k = pushAt(player->transform().position() + glm::vec3(0.0f, 1.0f, 0.0f), way);
        if (k > 0.0f) player->push(way * (10.0f * k));
    }
    scene.forEachActive<Npc>([&](Npc& npc) {
        if (npc.dead() || npc.asleep() || npc.mounted()) return;
        glm::vec3 way;
        const float k = pushAt(npc.middle(), way);
        if (k > 0.35f || (k > 0.0f && npc.down())) npc.knockDown(way * (12.0f * k), 1.5f + 2.5f * k);
        else if (k > 0.05f) npc.stun(1.5f + 5.0f * k);
    });
}

} // namespace savanna
