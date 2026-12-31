// The scene as a game uses it: finding objects, changes from hooks, save games with Saveable state, objects that stream
// in and out with the camera, and things kept as data until someone comes near (ProxySet).

#include "TestUtil.hpp"

#include <ve/gameplay/ProxySet.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/SaveGame.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

using namespace tb;

/// A door's state, say: what a save has to keep.
class Memory : public ve::Component, public ve::Saveable {
public:
    int value = 0;
    void saveState(ve::Json& out) const override { out["value"] = value; }
    void loadState(const ve::Json& in) override { value = in.value("value", 0); }
};
VE_REGISTER_TYPE(Memory, "TestbedMemory")
{
    t.category("Tests");
    t.field("value", &Memory::value);
}

class Creature : public ve::GameObject {
public:
    explicit Creature(std::string name = "Creature") : GameObject(std::move(name)) {}
};
class Bird : public Creature {
public:
    Bird() : Creature("Bird") {}
    void onDestroy() override { scene().spawn<Creature>("Feather").setParent(transform().parent() ? &transform().parent()->gameObject() : nullptr); }
};

class Queries : public Test {
    ve::ObjectRef<> m_bird;
    void setup(Context& ctx) override
    {
        ctx.spawn<Creature>().tag = "alive";
        Bird& bird = ctx.spawn<Bird>();
        bird.tag = "alive";
        bird.transform().setPosition({30.0f, 0.0f, 0.0f});
        m_bird = &bird;
    }
    void update(Context& ctx, float) override
    {
        ve::Scene& s = ctx.root().scene();
        if (ctx.frame() == 5) {
            ctx.check("findFirst finds a class", s.findFirst<Bird>() && s.findFirst<Bird>() == m_bird.get(s));
            ctx.check("by tag: both", s.findAllWithTag("alive").size() == 2, std::to_string(s.findAllWithTag("alive").size()));
            int creatures = 0, near = 0;
            s.forEachActive<Creature>([&](Creature&) { ++creatures; });
            s.forEachWithin<Creature>({0.0f, 0.0f, 0.0f}, 10.0f, [&](Creature&, float) { ++near; });
            ctx.check("a class' subclasses count as it", creatures == 2, std::to_string(creatures));
            ctx.check("within a distance: only the near one", near == 1, std::to_string(near));
            m_bird.get(s)->destroy();
        }
        if (ctx.frame() < 10) return;
        ctx.check("a reference to a destroyed object is null", !m_bird.get(s) && !s.find("Bird"));
        ctx.check("an object made while another is destroyed lives", s.find("Feather") != nullptr);
        ctx.pass();
    }
};
TB_TEST(Queries, "scene.queries", "Finding objects by class, tag and distance; references to destroyed ones; spawning from onDestroy");

class SaveSlots : public Test {
    ve::GameObject* m_door = nullptr;
    void setup(Context& ctx) override
    {
        m_door = &box(ctx, "Door", {0.0f, 1.0f, 0.0f}, glm::vec3(0.3f), {0.8f, 0.6f, 0.4f, 1.0f}, ve::BodyType::Static);
        m_door->persistent = true;
        m_door->addComponent<Memory>().value = 3;
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5) return;
        static constexpr const char* kSlot = "testbed_slot";
        ve::Scene& s = ctx.root().scene();
        ctx.check("written", ve::save::saveGame(s, kSlot, {{"day", 7}}));
        bool listed = false;
        for (const auto& slot : ve::save::slots()) listed |= slot.name == kSlot && slot.bytes > 0;
        ctx.check("listed", listed);
        m_door->getComponent<Memory>()->value = 99;
        const auto game = ve::save::loadGame(s, kSlot);
        ctx.check("the game's own data comes back", game && game->value("day", 0) == 7, game ? game->dump() : "nothing read");
        ctx.check("a component's state comes back", m_door->getComponent<Memory>()->value == 3, std::to_string(m_door->getComponent<Memory>()->value));
        ctx.check("data kept per player", ve::save::writePlayer(kSlot, "someone", {{"hat", "red"}}) &&
                                              ve::save::readPlayer(kSlot, "someone").value_or(ve::Json::object()).value("hat", "") == "red");
        ctx.check("removed, with its players' files", ve::save::remove(kSlot) && !ve::save::read(kSlot) && !ve::save::readPlayer(kSlot, "someone"));
        ctx.pass();
    }
};
TB_TEST(SaveSlots, "scene.save_slots", "A save slot: written, listed, loaded with Saveable state and the game's data, removed");

/// A hut 300 m away: out while the camera is far, in with the state it had when it is near, and gone for good once
/// the game destroyed it.
class Streams : public Test {
    ve::ObjectRef<ve::WorldStreamer> m_streamer;
    uint64_t m_hut = 0;
    ve::Json m_save;
    int m_step = 0;
    float m_since = 0.0f;
    ve::Scene* m_scene = nullptr;
    static constexpr glm::vec3 kHut{300.0f, 1.0f, 0.0f};

    ~Streams() override
    {
        // (Roots of their own, as streaming wants: not under the test's.)
        if (!m_scene) return;
        if (auto* o = m_scene->findById(m_hut)) o->destroy();
        if (auto* o = m_streamer.get(*m_scene)) o->destroy();
    }
    void setup(Context& ctx) override
    {
        m_scene = &ctx.root().scene();
        ve::GameObject& hut = box(ctx, "Hut", kHut, glm::vec3(1.0f), {0.8f, 0.6f, 0.4f, 1.0f}, ve::BodyType::Static);
        hut.setParent(nullptr);
        hut.persistent = true;
        hut.addComponent<ve::Streaming>().loadDistance = 100.0f;
        hut.addComponent<Memory>().value = 1;
        for (const auto& c : hut.components()) c->persistent = true; // (part of the level, as if a scene file had them)
        m_hut = hut.id();
        ve::WorldStreamer& w = m_scene->spawn<ve::WorldStreamer>();
        m_streamer = &w;
        near(ctx);
    }
    void near(Context& ctx) { ctx.lookAt(kHut + glm::vec3(0.0f, 3.0f, 20.0f), kHut); }
    void far(Context& ctx) { ctx.lookAt({0.0f, 3.0f, 10.0f}, {0.0f, 0.0f, 0.0f}); }
    void next()
    {
        ++m_step;
        m_since = 0.0f;
    }
    void update(Context& ctx, float dt) override
    {
        m_since += dt;
        ve::WorldStreamer* w = m_streamer.get(*m_scene);
        ve::GameObject* hut = m_scene->findById(m_hut);
        const bool in = hut && !hut->isDestroyed(), out = !in && w->isUnloaded(m_hut);
        switch (m_step) {
        case 0:
            if (m_since < 0.5f) return;
            ctx.check("near: it stays", in && w->stats().loaded == 1);
            hut->getComponent<Memory>()->value = 42; // (its door was opened)
            far(ctx);
            return next();
        case 1:
            if (!out) return;
            ctx.check("far: out, kept as a record", w->stats().unloaded == 1);
            m_save = ve::save::capture(*m_scene);
            near(ctx);
            return next();
        case 2:
            if (!in) return;
            if (!ctx.check("near again: the same object with its state", hut->getComponent<Memory>() && hut->getComponent<Memory>()->value == 42))
                return ctx.fail("nothing to go on with");
            hut->getComponent<Memory>()->value = 5;
            far(ctx);
            return next();
        case 3:
            if (!out) return;
            ve::save::apply(*m_scene, m_save); // (the hut was out, its state 42)
            near(ctx);
            return next();
        case 4:
            if (!in || m_since < 0.5f) return;
            ctx.check("a save made while it was out has its state", hut->getComponent<Memory>()->value == 42, std::to_string(hut->getComponent<Memory>()->value));
            hut->destroy();
            return next();
        case 5:
            if (m_since > 0.5f && m_since < 1.0f) far(ctx);
            if (m_since > 1.5f) near(ctx);
            if (m_since < 2.5f) return;
            ctx.check("destroyed by the game: it doesn't come back", !in && !out);
            ctx.pass();
            return;
        default: return;
        }
    }
};
TB_TEST(Streams, "scene.streaming", "WorldStreamer: an object leaves and returns with the camera, its state kept, also through a save");

/// A scene split into sector files: written, reopened, a damaged file, other folders.
class SectorFiles : public Test {
    static constexpr int kHuts = 6;
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_sectors";
    ve::WorldStreamer* m_streamer = nullptr;
    int m_step = 0;
    float m_since = 0.0f;

    std::string folder(const char* name) const { return (m_dir / name).generic_string(); }
    std::filesystem::path file(const char* name, int hut) const { return m_dir / name / (std::to_string(int(std::floor(float(hut) * 300.0f / 256.0f))) + "_0.json"); }
    static std::string text(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
    size_t files(const char* name) const
    {
        size_t n = 0;
        std::error_code ec;
        for (auto it = std::filesystem::directory_iterator(m_dir / name, ec); !ec && it != std::filesystem::directory_iterator(); ++it) ++n;
        return n;
    }
    /// How many huts the scene file would have, and how many are in the scene.
    static int huts(ve::Scene& scene, bool inFile)
    {
        if (!inFile) {
            int n = 0;
            for (int i = 0; i < kHuts; ++i) n += scene.find("Hut " + std::to_string(i)) != nullptr;
            return n;
        }
        int n = 0;
        const ve::Json file = ve::SceneSerializer::serializeScene(scene, true);
        for (const ve::Json& o : file.at("objects")) n += o.value("name", std::string()).rfind("Hut ", 0) == 0;
        return n;
    }
    void clear(ve::Scene& scene)
    {
        for (int i = 0; i < kHuts; ++i)
            if (ve::GameObject* o = scene.find("Hut " + std::to_string(i))) o->destroy();
        if (m_streamer) m_streamer->destroy();
        m_streamer = nullptr;
    }
    void open(ve::Scene& scene, const char* name)
    {
        m_streamer = &scene.spawn<ve::WorldStreamer>();
        m_streamer->loadDistance = 100.0f;
        m_streamer->sectorFolder = name ? folder(name) : std::string();
    }
    void setup(Context& ctx) override
    {
        std::filesystem::remove_all(m_dir);
        ve::Scene& scene = ctx.root().scene();
        for (int i = 0; i < kHuts; ++i) {
            ve::GameObject& hut = scene.spawn("Hut " + std::to_string(i));
            hut.persistent = true;
            hut.transform().setPosition({float(i) * 300.0f, 0.0f, 10.0f});
            hut.addComponent<ve::Streaming>().persistent = true;
        }
        open(scene, "a");
        ctx.lookAt({0.0f, 2.0f, 0.0f}, {0.0f, 0.0f, 10.0f});
    }
    void update(Context& ctx, float dt) override
    {
        ve::Scene& scene = ctx.root().scene();
        m_since += dt;
        if (m_since < 0.8f) return;
        m_since = 0.0f;
        switch (m_step++) {
        case 0:
            ctx.check("written: a file for each sector", m_streamer->writeSectorFiles() == kHuts && files("a") == size_t(kHuts), std::to_string(files("a")));
            ctx.check("the scene file leaves them out", huts(scene, true) == 0);
            clear(scene);
            return;
        case 1:
            std::ofstream(file("a", 0), std::ios::binary) << "<<<<<<< HEAD\n{}\n";
            open(scene, "a");
            return;
        case 2: {
            ctx.check("a damaged file is known", m_streamer->damagedSectorFiles().size() == 1 && huts(scene, false) == 0);
            ctx.check("saving leaves it alone", m_streamer->writeSectorFiles() == 0 && files("a") == size_t(kHuts) && text(file("a", 0)).starts_with("<<<<<<<"));
            ve::GameObject& hut = scene.spawn("Hut 0");
            hut.persistent = true;
            hut.transform().setPosition({5.0f, 0.0f, 10.0f});
            hut.addComponent<ve::Streaming>().persistent = true;
            std::string error;
            ctx.check("with something to put there it says so and writes nothing", m_streamer->writeSectorFiles(&error) == -1 && error.find("0_0.json") != std::string::npos &&
                      text(file("a", 0)).starts_with("<<<<<<<"), error);
            std::filesystem::remove(file("a", 0));
            ctx.check("deleted, it is made anew", m_streamer->writeSectorFiles() == 1 && files("a") == size_t(kHuts) && m_streamer->damagedSectorFiles().empty());
            clear(scene);
            return;
        }
        case 3:
            open(scene, "a");
            return;
        case 4: {
            ctx.check("opened: only the near ones", huts(scene, false) == 1 && m_streamer->stats().sectorsRead < uint32_t(kHuts), std::to_string(m_streamer->stats().sectorsRead) + " sectors read");
            const std::string before = text(file("a", 5));
            m_streamer->setSectorFolder(folder("b"));
            ctx.check("another folder gets all of them", m_streamer->writeSectorFiles() == kHuts && files("b") == size_t(kHuts) && text(file("b", 5)) == before, std::to_string(files("b")));
            ctx.check("and the old one stays as it was", files("a") == size_t(kHuts) && text(file("a", 5)) == before);
            m_streamer->sectorFolder.clear(); // (as in the inspector)
            m_streamer->writeSectorFiles();
            ctx.check("without a folder the scene file has them all, at once", huts(scene, true) == kHuts, std::to_string(huts(scene, true)));
            m_streamer->setSectorFolder(folder("b"));
            return;
        }
        case 5:
            m_streamer->releaseAll();
            m_streamer->destroy();
            m_streamer = nullptr;
            ctx.check("released before the streamer goes: none is lost", huts(scene, true) == kHuts, std::to_string(huts(scene, true)));
            return;
        default:
            ctx.check("nor after it", huts(scene, true) == kHuts && huts(scene, false) == kHuts);
            clear(scene);
            std::filesystem::remove_all(m_dir);
            return ctx.pass();
        }
    }
};
TB_TEST(SectorFiles, "scene.sector_files", "WorldStreamer: a scene split into sector files; damaged files and folder changes lose nothing");

/// 400 stones as data: those near the focus are objects.
class Proxies : public Test {
    ve::ProxySet* m_set = nullptr;
    ve::GameObject* m_walker = nullptr;
    uint64_t m_near = 0, m_second = 0;
    ve::Json m_save;
    int m_step = 0;
    float m_since = 0.0f;

    void setup(Context& ctx) override
    {
        m_walker = &ctx.spawn("Walker");
        m_set = &ctx.spawn<ve::ProxySet>("Stones");
        ve::Renderer& r = ve::GameObject::renderer();
        ve::ProxyType stone;
        stone.name = "stone";
        ve::InstanceLod lod;
        lod.mesh = ve::Mesh::create(r, ve::primitives::cube(glm::vec3(0.4f)));
        lod.materials = {r.createStandardMaterial()};
        stone.lods = {lod};
        stone.promoteDistance = 6.0f;
        stone.promote = [](ve::Scene& s, const ve::ProxyEntry&) { return &s.spawn("Stone"); };
        const uint32_t type = m_set->addType(stone);
        for (int z = 0; z < 20; ++z)
            for (int x = 0; x < 20; ++x) {
                const uint64_t id = m_set->add(type, {float(x) * 5.0f, 0.2f, float(z) * 5.0f});
                if (x == 0 && z == 0) m_near = id;
                if (x == 1 && z == 0) m_second = id;
            }
        m_set->focus = m_walker;
        ctx.lookAt({-6.0f, 8.0f, -6.0f}, {10.0f, 0.0f, 10.0f});
    }
    void update(Context& ctx, float dt) override
    {
        m_since += dt;
        if (m_since < 0.5f) return;
        m_since = 0.0f;
        switch (m_step++) {
        case 0: {
            ctx.check("only the near ones are objects", m_set->size() == 400 && m_set->promotedCount() == 3,
                      std::to_string(m_set->promotedCount()) + " of " + std::to_string(m_set->size())); // (at 0, 5 m along x, 5 m along z)
            ve::GameObject *first = m_set->promoted(m_near), *second = m_set->promoted(m_second);
            if (!ctx.check("with a link to their entry", first && second && second->getComponent<ve::ProxyLink>())) return ctx.fail("nothing to go on with");
            first->destroy(); // picked up
            second->getComponent<ve::ProxyLink>()->setState(7);
            second->addComponent<Memory>().value = 42;
            return;
        }
        case 1:
            ctx.check("destroyed: its entry is gone", !m_set->find(m_near) && m_set->size() == 399 && m_set->stats().consumed == 1);
            m_walker->transform().setPosition({500.0f, 0.0f, 0.0f});
            return;
        case 2: {
            const ve::ProxyEntry* e = m_set->find(m_second);
            ctx.check("far away: data again", m_set->promotedCount() == 0 && e && e->state == 7);
            m_save = ve::save::capture(ctx.root().scene());
            ctx.check("a save holds only what changed", m_save.dump().size() < 4000, std::to_string(m_save.dump().size()) + " bytes");
            m_set->setState(m_second, 1);
            ve::Json own;
            m_set->saveState(own);
            m_set->setState(m_second, 7);
            ve::Json before;
            m_set->saveState(before);
            m_set->loadState(own);
            ctx.check("loading puts an entry back", m_set->find(m_second) && m_set->find(m_second)->state == 1 && !m_set->find(m_near));
            m_set->loadState(before);
            m_walker->transform().setPosition(glm::vec3(0.0f));
            return;
        }
        default: {
            const ve::GameObject* o = m_set->promoted(m_second);
            const auto* link = o ? o->getComponent<ve::ProxyLink>() : nullptr;
            const auto* memory = o ? o->getComponent<Memory>() : nullptr;
            ctx.check("near again: an object with its state", link && link->state() == 7 && memory && memory->value == 42);
            ctx.check("the one picked up stays away", !m_set->promoted(m_near));
            ctx.pass();
        }
        }
    }
};
TB_TEST(Proxies, "scene.proxy_set", "ProxySet: data far away, objects near, their state kept, only changes saved");

} // namespace
