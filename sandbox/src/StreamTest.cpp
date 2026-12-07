#include "StreamTest.hpp"

#include "Building.hpp"
#include "Player.hpp"
#include "World.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/scene/SaveGame.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <functional>

namespace savanna {

namespace {
constexpr const char* kOutpost = "Outpost (north-east)";
constexpr float kOutpostX = 700.0f, kOutpostZ = 560.0f;
const uint64_t kOutpostId = ve::SceneSerializer::idFromString("5a1e00000f010000");
uint64_t s_proxy = 0; // the outpost's far proxy seen from the camp

// The far proxy drawn for the unloaded outpost: "yes (n parts)" / "NO".
std::string proxyState(const ve::Scene& scene, const ve::WorldStreamer& w)
{
    const uint64_t id = w.proxyOf(kOutpostId);
    const ve::GameObject* p = id ? scene.findById(id) : nullptr;
    if (!p) return "NO";
    return "yes (" + std::to_string(p->transform().children().size()) + " meshes)";
}

DoorHinge* doorIn(ve::GameObject& root)
{
    DoorHinge* found = nullptr;
    std::function<void(ve::GameObject&)> visit = [&](ve::GameObject& o) {
        if (auto* d = o.getComponent<DoorHinge>()) found = d;
        for (ve::Transform* c : o.transform().children()) visit(c->gameObject());
    };
    visit(root);
    return found;
}
} // namespace

void StreamTest::log(const std::string& line)
{
    ve::log::info("[streamtest] {}", line);
}

void StreamTest::walkTo(float x, float z)
{
    const ve::Terrain* t = ve::Terrain::find(scene());
    if (Player* p = localPlayer(scene())) p->teleport({x, t ? t->height(x, z) + 0.2f : 10.0f, z}, 0.0f);
}

void StreamTest::update(float dt)
{
    m_t += dt;
    if (engine().loading()) {
        m_t = 0.0f;
        return;
    }
    ve::WorldStreamer* w = ve::WorldStreamer::find(scene());
    ve::GameObject* outpost = scene().findById(kOutpostId);
    auto yes = [](bool b) { return b ? "yes" : "NO"; };
    switch (s_step) {
    case 0:
        if (m_t < 2.0f) return;
        if (!w) {
            log("NO WorldStreamer in the scene");
            engine().quit();
            return;
        }
        log(std::string("at the camp: outposts streamed out ") + yes(!outpost && w->isUnloaded(kOutpostId) && w->stats().unloaded >= 3) + " (" +
            std::to_string(w->stats().unloaded) + " records, " + std::to_string(w->stats().loaded) + " loaded)");
        // Streaming::farDistance 1500 m (the outpost is ~900 m away): its meshes stand in.
        log("far proxy of " + std::string(kOutpost) + " from the camp: " + proxyState(scene(), *w) + ", " +
            std::to_string(w->stats().proxies) + " proxies drawn");
        s_proxy = w->proxyOf(kOutpostId);
        walkTo(kOutpostX, kOutpostZ + 15.0f);
        s_step = 1;
        m_t = 0.0f;
        return;
    case 1:
        if (!outpost && m_t < 20.0f) return;
        {
            DoorHinge* door = outpost ? doorIn(*outpost) : nullptr;
            const ve::GameObject* proxy = s_proxy ? scene().findById(s_proxy) : nullptr;
            log(std::string("walked to ") + kOutpost + ": loaded " + yes(outpost != nullptr) + " after " + std::to_string(m_t).substr(0, 4) +
                " s, with its door " + yes(door != nullptr) + ", children " + std::to_string(outpost ? outpost->transform().children().size() : 0) +
                ", far proxy gone " + yes(s_proxy && (!proxy || proxy->isDestroyed()) && w->proxyOf(kOutpostId) == 0));
            if (door) door->setOpen(true);
        }
        s_step = 2;
        m_t = 0.0f;
        return;
    case 2:
        if (m_t < 1.0f) return;
        walkTo(20.0f, 30.0f); // back to the camp
        s_step = 3;
        m_t = 0.0f;
        return;
    case 3:
        if (outpost && m_t < 20.0f) return;
        log(std::string("walked away: unloaded ") + yes(!outpost && w->isUnloaded(kOutpostId)) + "; saving while it's out");
        if (!ve::save::saveGame(scene(), "streamtest")) log("save: NO");
        s_step = 4;
        reloadWithSave(engine(), "streamtest"); // (this object goes with the level; the next one carries on)
        return;
    case 4:
        if (m_t < 2.0f) return;
        log(std::string("after loading the save: still streamed out ") + yes(!outpost && w && w->isUnloaded(kOutpostId)) +
            ", far proxy " + (w ? proxyState(scene(), *w) : std::string("NO")));
        walkTo(kOutpostX, kOutpostZ + 15.0f);
        s_step = 5;
        m_t = 0.0f;
        return;
    case 5:
        if (!outpost && m_t < 20.0f) return;
        {
            DoorHinge* door = outpost ? doorIn(*outpost) : nullptr;
            log(std::string("back at the outpost: loaded ") + yes(outpost != nullptr) + ", door still open " + yes(door && door->open()));
            // Gameplay destroys it (burnt down...): it must not come back.
            if (outpost) outpost->destroy();
        }
        ve::save::remove("streamtest");
        s_step = 6;
        m_t = 0.0f;
        return;
    case 6:
        if (m_t < 1.0f) return;
        walkTo(20.0f, 30.0f);
        s_step = 7;
        m_t = 0.0f;
        return;
    case 7:
        if (m_t < 3.0f) return;
        walkTo(kOutpostX, kOutpostZ + 15.0f);
        s_step = 8;
        m_t = 0.0f;
        return;
    case 8:
        if (m_t < 5.0f) return;
        log(std::string("destroyed by gameplay: stays gone ") + yes(!outpost && !w->isUnloaded(kOutpostId)) + "; " +
            std::to_string(w->stats().loads) + " loads, " + std::to_string(w->stats().unloads) + " unloads this level");
        log("done");
        s_step = 9;
        engine().quit();
        return;
    default: return;
    }
}

} // namespace savanna
