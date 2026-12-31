#include "Multiplayer.hpp"

#include "Building.hpp"
#include "Player.hpp"
#include "SavannaLayout.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/core/Log.hpp>
#include <ve/net/NetworkAnimator.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/SaveGame.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Foliage.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>

#include <vfx/DayNight.hpp>
#include <vfx/Weather.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace savanna {

VE_REGISTER_TYPE(PlayerAvatar, "PlayerAvatar")
{
    t.category("Savanna");
    t.field("playerName", &PlayerAvatar::playerName);
}

namespace net = ve::net;

namespace {
// Who may join: only Savanna, same protocol version (set before hosting or
// joining, from SAVANNA_NET or the menus).
void configure(net::Network& n)
{
    n.config.game = "savanna";
    n.config.version = 1;
}
} // namespace

// -----------------------------------------------------------------------------
// PlayerAvatar
// -----------------------------------------------------------------------------

void PlayerAvatar::start()
{
    m_last = transform().position();
    if (auto* no = getComponent<net::NetworkObject>(); no && no->isOwner()) {
        playerName = net().playerName; // ours: tell the others who we are
        no->markDirty();
        return; // (no body: we see the world through our own eyes)
    }
    try {
        auto m = assets().loadModel("models/villager.gltf");
        ve::GameObject& body = scene().instantiate(*m, this);
        body.transform().setLocalRotation(glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0))); // the model faces +Z
        ve::Animator* animator = body.getComponent<ve::Animator>();
        m_animator = animator;
        if (animator) animator->play("Idle", 0.0f);
    } catch (const std::exception& e) {
        ve::log::warn("PlayerAvatar: {}", e.what());
    }
}

void PlayerAvatar::lateUpdate(float dt)
{
    auto* no = getComponent<net::NetworkObject>();
    if (no && no->isOwner()) {
        // Ours: follow the local player (NetworkTransform sends it at the end of the frame).
        if (const Player* player = localPlayer(scene())) {
            transform().setPosition(player->transform().position());
            const glm::vec3 f = player->camera() ? player->camera()->transform().forward() : glm::vec3(0, 0, -1);
            if (glm::length(glm::vec2(f.x, f.z)) > 1e-3f) transform().setRotation(ve::math::yawRotation(ve::math::yawOf(f)));
        }
        return;
    }
    // Someone else's: walk when it moves.
    const glm::vec3 p = transform().position();
    if (dt > 0.0f) m_speed = glm::mix(m_speed, glm::length(glm::vec2(p.x - m_last.x, p.z - m_last.z)) / dt, glm::min(1.0f, dt * 8.0f));
    m_last = p;
    const bool walking = m_speed > 0.4f;
    if (ve::Animator* animator = m_animator.get(scene()); animator && walking != m_walking) animator->play(walking ? "Walk" : "Idle", 0.3f);
    m_walking = walking;
    if (!m_named && !playerName.empty()) {
        m_named = true;
        setName("Avatar: " + playerName);
    }
}

// -----------------------------------------------------------------------------
// Multiplayer
// -----------------------------------------------------------------------------

bool Multiplayer::startFromEnvironment(ve::Engine& engine)
{
    net::Network& n = engine.net();
    configure(n);
    if (const auto name = ve::env::get("SAVANNA_NAME")) n.playerName = *name;
    if (n.online()) return true;
    const auto spec = ve::env::get("SAVANNA_NET");
    if (!spec) return false;
    const std::string s(*spec);
    auto portAfter = [](const std::string& str, size_t colon) {
        return colon == std::string::npos ? net::kDefaultPort : uint16_t(std::atoi(str.c_str() + colon + 1));
    };
    if (s.rfind("host", 0) == 0) {
        if (n.playerName == "Player") n.playerName = "Host";
        return n.host(portAfter(s, s.find(':')));
    }
    if (s.rfind("join:", 0) == 0) {
        const std::string rest = s.substr(5);
        const size_t colon = rest.find(':');
        return n.join(rest.substr(0, colon), portAfter(rest, colon));
    }
    if (s.rfind("code:", 0) == 0) return n.joinCode(s.substr(5)); // through VE_RENDEZVOUS
    ve::log::warn("SAVANNA_NET: use host[:port], join:<address>[:port] or code:<session code>");
    return false;
}

Multiplayer::Multiplayer() : GameObject("Multiplayer")
{
    runInEditor = false;
    // (Hooked up now, not in start(): messages that waited for the loading
    // screen are handled at the top of the next frame, before start() runs.)
    net::Network& n = net();
    configure(n); // (menus host / join too, not just SAVANNA_NET)
    // Host: what joining players get (the save capture minus our own player:
    // they keep theirs), and an avatar for each.
    n.worldSnapshot = [this](net::PeerId) {
        ve::Json world = ve::save::capture(scene());
        if (world.contains("state"))
            for (auto it = world["state"].begin(); it != world["state"].end();) {
                if (it.key().rfind("name:Player", 0) == 0) it = world["state"].erase(it);
                else ++it;
            }
        return world;
    };
    n.onPeerJoined = [this](net::PeerId peer) { spawnAvatar(peer); };
    // Client: the host's world over the level we just built.
    n.onJoined = [this](const ve::Json& world) { ve::save::apply(scene(), world); };
    n.onDisconnected = [](const std::string& reason) { ve::log::warn("Multiplayer: {}", reason); };
    // The host's sky for everyone.
    n.on("world.clock", [this](net::PeerId, net::Reader& r) {
        const float time = r.read<float>();
        const auto weather = vfx::Weather::Type(r.read<uint8_t>());
        if (r.failed() || net().isServer()) return;
        if (auto* dn = scene().findFirst<vfx::DayNightCycle>(); dn && std::abs(dn->timeOfDay - time) > 0.05f) dn->timeOfDay = time;
        if (auto* w = scene().findFirst<vfx::Weather>(); w && w->weather() != weather && weather < vfx::Weather::Type::Count) w->setWeather(weather, 8.0f);
    }, net::From::Host);
}

void Multiplayer::start()
{
    if (net().role() == net::Role::Host) spawnAvatar(net::kServer); // ours, for the others
}

void Multiplayer::onDestroy()
{
    net::Network& n = net();
    n.off("world.clock");
    n.worldSnapshot = nullptr;
    n.onPeerJoined = nullptr;
    n.onJoined = nullptr;
    n.onDisconnected = nullptr;
}

void Multiplayer::spawnAvatar(net::PeerId owner)
{
    // Everyone starts at the camp (the clients' own players do too).
    glm::vec2 at = layout::kCamp + glm::vec2(9.0f + 1.5f * float(owner), 5.0f);
    const ve::Terrain* t = ve::Terrain::find(scene());
    if (ve::GameObject* o = net().spawn(kAvatarPrefab, {at.x, t ? t->height(at.x, at.y) : 3.0f, at.y}, glm::quat(1, 0, 0, 0), owner))
        if (auto* pi = o->getComponent<ve::PrefabInstance>()) pi->saveInGame = false; // players aren't part of the world's save
}

void Multiplayer::update(float dt)
{
    // Chopped trees and picked bushes are world state: the host's changes go
    // to everyone (as save state: the engine sends what changed). The terrain
    // makes its foliage when it starts, maybe after us.
    if (auto* f = m_foliageShared ? nullptr : scene().findFirst<ve::Foliage>()) {
        auto* no = f->getComponent<net::NetworkObject>();
        if (!no) no = &f->addComponent<net::NetworkObject>();
        no->replicateSaveState = true;
        m_foliageShared = true;
    }
    // The host's clock and weather, every couple of seconds.
    net::Network& n = net();
    if (n.role() != net::Role::Host || n.peers().size() < 2) return;
    m_clockTimer -= dt;
    if (m_clockTimer > 0.0f) return;
    m_clockTimer = 2.0f;
    net::Writer w;
    const auto* dn = scene().findFirst<vfx::DayNightCycle>();
    const auto* weather = scene().findFirst<vfx::Weather>();
    w.write(dn ? dn->timeOfDay : 12.0f);
    w.write(uint8_t(weather ? weather->weather() : vfx::Weather::Type::Clear));
    n.toClients("world.clock", w);
}

PlayerAvatar* Multiplayer::avatarOf(net::PeerId peer) const
{
    PlayerAvatar* found = nullptr;
    for (const auto& o : scene().objects())
        if (auto* a = dynamic_cast<PlayerAvatar*>(o.get()); a && !a->isDestroyed())
            if (auto* no = a->getComponent<net::NetworkObject>(); no && no->owner() == peer) found = a;
    return found;
}

int Multiplayer::avatarCount() const
{
    int n = 0;
    for (const auto& o : scene().objects())
        if (dynamic_cast<PlayerAvatar*>(o.get()) && !o->isDestroyed()) ++n;
    return n;
}

} // namespace savanna
