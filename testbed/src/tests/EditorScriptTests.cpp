// What programs use to work the editor and look at the picture without a mouse or a screen (the editor's
// tools for AI agents do: docs/33-ai-agents.md).

#include "TestUtil.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/render/Instancing.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Time.hpp>
#include <ve/core/Window.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/FrameCapture.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/Foliage.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <thread>

namespace {

using namespace tb;

class LogHistory : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        const auto before = ve::log::history();
        const uint64_t last = before.empty() ? 0 : before.back().number;
        ve::log::info("history {}", 1);
        std::thread([] { ve::log::warn("history 2"); }).join();
        const auto now = ve::log::history(last);
        ctx.check("the newer lines, in order, with their level", now.size() == 2 && now[0].text == "history 1" && now[0].level == ve::log::Level::Info && now[1].text == "history 2" && now[1].level == ve::log::Level::Warn);
        ctx.check("numbered on", now.size() == 2 && now[0].number == last + 1 && now[1].number == last + 2 && ve::log::history(last + 2).empty());
        for (int i = 0; i < 2100; ++i) ve::log::trace("history filler");
        const auto full = ve::log::history();
        ctx.check("the last 2000 are kept", full.size() == 2000 && full.back().number - full.front().number == 1999, std::to_string(full.size()));
        ctx.pass();
    }
};
TB_TEST(LogHistory, "core.log_history", "log::history: the newest lines with numbers and levels, 2000 at most, from any thread");

/// The frame as the window shows it, and a photo, handed over in memory; the same time for every frame.
class ReadFrame : public Test {
    std::shared_ptr<std::optional<ve::FramePixels>> m_got = std::make_shared<std::optional<ve::FramePixels>>();
    int m_step = 0, m_waited = 0, m_reads = 0;
    float m_time = 0.0f, m_before = 0.0f;
    bool m_hdr = false; // the setting before
    uint64_t m_from = 0;

    void setup(Context& ctx) override
    {
        box(ctx, "Red", {0.0f, 1.0f, 0.0f}, glm::vec3(1.0f), {1.0f, 0.02f, 0.02f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 1.0f, 4.0f}, {0.0f, 1.0f, 0.0f});
    }
    static bool redInTheMiddle(const ve::FramePixels& p)
    {
        if (p.rgba.size() != size_t(p.width) * p.height * 4) return false;
        const uint8_t* c = &p.rgba[(size_t(p.height / 2) * p.width + p.width / 2) * 4];
        return c[0] > 40 && c[0] > 2 * c[1] && c[3] == 255;
    }
    auto taker()
    {
        m_got->reset();
        m_waited = 0;
        return [got = m_got](ve::FramePixels p) { *got = std::move(p); };
    }
    void update(Context& ctx, float) override
    {
        ve::Engine& engine = ve::GameObject::engine();
        ve::Renderer& r = engine.renderer();
        if (ctx.frame() < 5) return;
        if (m_step > 0 && m_step < 3 && !*m_got && ++m_waited < 200) return;
        switch (m_step++) {
        case 0: r.readFrame(taker()); break;
        case 1: {
            const VkExtent2D size = engine.window().drawableSize();
            ctx.check("the next frame's pixels, at the window's size", *m_got && (*m_got)->width == size.width && (*m_got)->height == size.height && redInTheMiddle(**m_got));
            r.beginPhotoCapture({.width = 320, .height = 200, .samples = 4, .warmupFrames = 2, .path = {}, .done = taker()});
            break;
        }
        case 2:
            ctx.check("a photo of any size, without a file", *m_got && (*m_got)->width == 320 && (*m_got)->height == 200 && redInTheMiddle(**m_got));
            m_before = engine.fixedFrameTime();
            engine.setFixedFrameTime(0.125f);
            break;
        case 3: m_time = engine.time().time; break; // (its first frame may have begun before)
        case 4:
            ctx.check("every frame takes the time that was set", std::abs(engine.time().time - m_time - 0.125f) < 1e-3f && engine.fixedFrameTime() == 0.125f, fmt(engine.time().time - m_time, 4));
            engine.setFixedFrameTime(m_before);
            m_hdr = r.settings().hdrOutput;
            r.settings().hdrOutput = true; // (the picture takes one more pass to the display)
            m_from = ctx.frame();
            break;
        case 5:
            if (ctx.frame() < m_from + 5) { --m_step; break; }
            r.readFrame(taker(), false);
            break;
        case 6:
            if (!*m_got && ++m_waited < 200) { --m_step; break; }
            ctx.check("without the interface, in HDR", *m_got && redInTheMiddle(**m_got), r.hdrStatus());
            ctx.lookAt({0.0f, 1.0f, 4.0f}, {0.0f, 1.0f, 8.0f});
            r.readFrame(taker(), false);
            m_reads = 0;
            break;
        case 7: // (every frame is read, as for a video: none in between draws the interface)
            if (!*m_got && ++m_waited < 200) { --m_step; break; }
            if (++m_reads < 15) {
                r.readFrame(taker(), false);
                --m_step;
                break;
            }
            ctx.check("... each one as it is then", *m_got && !(*m_got)->rgba.empty() && !redInTheMiddle(**m_got));
            r.settings().hdrOutput = m_hdr;
            ctx.pass();
            break;
        }
    }
};
TB_TEST(ReadFrame, "render.read_frame", "Renderer::readFrame and photos in memory: size and colours, without the interface in HDR; Engine::setFixedFrameTime");

/// Several changes as one step; the view; picking without the mouse.
class Scripted : public Test {
    ve::Editor* m_editor = nullptr;
    ve::Editor::Mode m_mode{};
    ve::Editor::View m_view;
    uint64_t m_box = 0;
    int m_step = 0, m_waited = 0;
    std::shared_ptr<std::optional<uint64_t>> m_picked = std::make_shared<std::optional<uint64_t>>();

    void setup(Context&) override {}
    static ve::GameObject* find(uint64_t id)
    {
        ve::GameObject* o = ve::GameObject::engine().scene().findById(id);
        return o && !o->isDestroyed() ? o : nullptr;
    }
    ve::GameObject* make(const char* name)
    {
        return m_editor->createObject({{"type", "GameObject"}, {"name", name}, {"position", {0, 50, 0}}, {"components", ve::Json::array({{{"type", "PrimitiveRenderer"}}})}}, nullptr, std::string("Create ") + name);
    }
    void update(Context& ctx, float) override
    {
        ve::Engine& engine = ve::GameObject::engine();
        if (m_step == 0) {
            m_editor = ve::Editor::of(engine);
            if (!m_editor) return ctx.fail("no editor (Editor::install)");
            ve::Editor& ed = *m_editor;
            m_mode = ed.mode();
            m_view = ed.view();
            const std::string before = ed.undoLabel();
            ed.beginGroup();
            const uint64_t a = make("GroupA")->id(), b = make("GroupB")->id();
            ed.endGroup("Two things");
            ctx.check("a group is one step", ed.undoLabel() == "Two things");
            ed.undo();
            ctx.check("undone together", !find(a) && !find(b) && ed.undoLabel() == before);
            ed.redo();
            ctx.check("and done again", find(a) && find(b));
            ed.undo();
            ed.beginGroup();
            const uint64_t c = make("GroupC")->id();
            ed.cancelGroup();
            ctx.check("a cancelled group never was", !find(c) && ed.undoLabel() == before);

            ed.setMode(ve::Editor::Mode::Edit);
            m_box = make("Pick me")->id();
        } else if (m_step == 3) { // (the camera is there from the first frame of Edit mode on)
            ve::Editor& ed = *m_editor;
            ed.setView({{0.0f, 50.0f, 20.0f}, 0.0f, 0.0f});
            const auto v = ed.view();
            ctx.check("the view is where it was put", glm::length(v.position - glm::vec3(0, 50, 20)) < 1e-3f && std::abs(v.yaw) < 1e-3f && std::abs(v.pitch) < 1e-3f);
            ed.select(find(m_box));
            ed.frameSelection();
            ctx.check("it goes to the selection without turning", ed.view().position.z < 15.0f && ed.view().position.z > 1.0f && std::abs(ed.view().yaw) < 1e-3f, fmt(ed.view().position.z));
            ed.select(nullptr);
        } else if (m_step == 8) { // (seen by a frame before)
            const VkExtent2D size = engine.window().drawableSize();
            m_editor->pickObject({int(size.width / 2), int(size.height / 2)}, [got = m_picked](ve::GameObject* o) { *got = o ? o->id() : 0; });
        } else if (m_step > 8) {
            if (!*m_picked && ++m_waited < 60) return;
            ctx.check("the object at a pixel, without selecting it", *m_picked == m_box && m_editor->selection().empty());
            m_editor->undo();
            m_editor->setView(m_view);
            m_editor->setMode(m_mode);
            return ctx.pass();
        }
        ++m_step;
    }
};
TB_TEST(Scripted, "editor.scripted", "Editor for programs: groups of changes as one undo step, cancelled ones, the view, picking");

/// Brushes and plants by code, each call one undo step.
class ScriptedTerrain : public Test {
    ve::ObjectRef<ve::Terrain> m_terrain;
    int m_step = 0, m_frames = 0;
    size_t m_before = 0;
    std::string m_label;
    static constexpr const char *kPost = "testbed/HandPost.foliage", *kBiome = "testbed/handmade.biome";

    void setup(Context& ctx) override
    {
        ve::MeshLibrary::add("testbed hand post", [](ve::Renderer& r) {
            ve::InstanceLod lod;
            lod.mesh = ve::Mesh::create(r, ve::primitives::cube({0.3f, 2.0f, 0.3f}));
            lod.materials = {r.createStandardMaterial()};
            ve::FoliageMeshes m;
            m.variants = {{lod}};
            return m;
        });
        ve::DataAssets::set(kPost, {{"library", "testbed hand post"}, {"spacing", 40.0f}});
        ve::DataAssets::set(kBiome, {{"name", "Handmade"}, {"foliage", {{{"type", kPost}, {"density", 0.05f}}}}});
        m_terrain = static_cast<ve::Terrain*>(ve::SceneSerializer::createObject(ctx.root().scene(), {{"type", "Terrain"}, {"name", "Hand"}, {"fields", {
            {"size", 256.0f}, {"baseHeight", 20.0f}, {"noiseAmplitude", 0.0f}, {"waves", {0.0f, 0.0f, 0.0f}}, {"borderHeight", 0.0f}, {"borderNoise", 0.0f}, {"foliageFocus", ""}, {"biomes", {{{"asset", kBiome}}}}}}}, nullptr, true));
    }
    void update(Context& ctx, float) override
    {
        ve::Terrain* t = m_terrain.get(ctx.root().scene());
        ve::Editor* ed = ve::Editor::of(ve::GameObject::engine());
        if (!t || !ed) return ctx.fail("no terrain or editor");
        const bool built = t->foliage() && t->foliage()->system();
        if (!built && ++m_frames < 200) return;
        if (m_step == 0 && !ctx.check("the terrain grows its plants", built)) return finish(ctx, t);
        const auto near = [&](glm::vec2 at) { return t->foliage()->system()->query(uint32_t(t->foliage()->layerIndex("HandPost")), at, 1.0f).size(); };
        const std::vector<glm::vec2> places{{31.0f, 7.0f}, {-22.0f, 41.0f}};
        if (m_step == 0) {
            m_label = ed->undoLabel();
            m_before = near(places[0]) + near(places[1]);
            ctx.check("no such plant", ed->placePlants(*t, "Palm", places) == 0 && ed->undoLabel() == m_label);
            ctx.check("placed by hand, one each", ed->placePlants(*t, "HandPost", places) == 2 && near(places[0]) + near(places[1]) == m_before + 2);
            ctx.check("taken out again", ed->erasePlants(*t, "HandPost", {places[0]}, 1.0f) >= 1 && near(places[0]) == 0 && near(places[1]) >= 1);
            ed->undo();
        }
        // (The plants follow an undo within a quarter of a second.)
        if (m_step == 12) {
            ctx.check("undo brings it back", near(places[0]) >= 1);
            ed->undo();
        }
        if (++m_step <= 24) return;
        ctx.check("and undo again takes both away", near(places[0]) + near(places[1]) == m_before);

        ve::Terrain::Brush raise;
        raise.radius = 6.0f;
        raise.strength = 1.0f;
        ed->brushTerrain(*t, raise, {{-40.0f, 0.0f}, {-20.0f, 0.0f}}, 1.0f);
        ctx.check("a stroke is one step", t->editedTiles() > 0 && ed->undoLabel() == "Sculpt terrain");
        ed->undo();
        ctx.check("undone", t->editedTiles() == 0 && ed->undoLabel() == m_label);
        finish(ctx, t);
    }
    static void finish(Context& ctx, ve::Terrain* t)
    {
        t->destroy();
        for (const char* f : {kPost, kBiome}) ve::DataAssets::revert(f);
        ctx.pass();
    }
};
TB_TEST(ScriptedTerrain, "editor.scripted_terrain", "Editor::brushTerrain, placePlants, erasePlants: what they change, each one undo step");

} // namespace
