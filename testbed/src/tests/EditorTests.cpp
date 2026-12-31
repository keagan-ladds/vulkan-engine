// editor.assets: assets go into the scene by type (a model, a sound, an image
// as a decal), cook settings that are saved reach a loaded texture at once (a
// .texture with a smaller max size shrinks it; resetting brings it back), model
// settings land in a .model file, thumbnails get made, and the list of assets
// follows the disk.
//
// editor.multiselect: the selection set (add, toggle, many), moving / scaling /
// turning several objects around the pivot, duplicate, group and delete as one
// undo step each, box select, and the hierarchy filter by name and class
// (screenshot "multiselect" with --shots: three selected, the shared gizmo).

#include "TestUtil.hpp"

#include <ve/ui/UiLayer.hpp>
#include <ve/core/Window.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Decal.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>

#include <glm/gtc/quaternion.hpp>
#include <SDL.h>
#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace {

using namespace tb;
namespace fs = std::filesystem;

constexpr const char* kImage = "_editortest/checker.png";
constexpr const char* kModel = "models/villager.gltf";

class EditorAssets : public Test {
    ve::Editor* m_editor = nullptr;
    fs::path m_folder;              ///< the test's scratch asset folder (removed at the end)
    std::shared_ptr<ve::Texture> m_texture;
    int m_stage = 0;
    int m_waited = 0;

    static bool has(const std::vector<std::string>& list, const char* path) { return std::find(list.begin(), list.end(), path) != list.end(); }

    void setup(Context& ctx) override
    {
        box(ctx, "Ground", {0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}, {0.5f, 0.55f, 0.5f, 1.0f}, ve::BodyType::Static);
        m_editor = ve::Editor::of(ve::GameObject::engine());
        // A 256 x 256 checkerboard image in a scratch folder of the writable asset path.
        m_folder = ve::GameObject::engine().assets().searchPaths().front() / "_editortest";
        fs::remove_all(m_folder);
        fs::create_directories(m_folder);
        ve::ImagePixels img;
        img.width = img.height = 256;
        img.rgba.resize(size_t(256 * 256 * 4));
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const bool on = ((x / 32) + (y / 32)) % 2 == 0;
                uint8_t* p = &img.rgba[size_t((y * 256 + x) * 4)];
                p[0] = on ? 230 : 40;
                p[1] = on ? 120 : 40;
                p[2] = on ? 40 : 90;
                p[3] = 255;
            }
        ve::savePng(m_folder / "checker.png", img);
        ctx.lookAt({0.0f, 4.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
    }

    /// Places an asset and keeps the object under the test's root (removed with it).
    ve::GameObject* place(Context& ctx, const std::string& path, const glm::vec3& at)
    {
        ve::GameObject* o = m_editor->placeAsset(path, at);
        if (o) o->setParent(&ctx.root(), true);
        return o;
    }

    void update(Context& ctx, float) override
    {
        if (!m_editor) {
            ctx.fail("no editor (Editor::install)");
            return;
        }
        ve::AssetManager& assets = ve::GameObject::engine().assets();
        switch (m_stage) {
        case 0: {
            // Placing by type.
            ve::GameObject* model = place(ctx, kModel, {-2.0f, 0.0f, 0.0f});
            auto* mi = model ? model->getComponent<ve::ModelInstance>() : nullptr;
            ctx.check("a model goes in as a ModelInstance", mi && mi->path == kModel);
            ve::GameObject* decal = place(ctx, kImage, {1.5f, 0.0f, 0.0f});
            auto* dp = decal ? decal->getComponent<ve::DecalProjector>() : nullptr;
            ctx.check("an image goes in as a decal", dp && dp->albedo == kImage);
            ctx.check("other files aren't placed", m_editor->placeAsset("_editortest/notes.txt", {}) == nullptr);
            ctx.check("the placed object is selected", m_editor->selected() == decal);

            // The Create menu's presets.
            size_t made = 0;
            const std::string before = m_editor->undoLabel();
            for (const ve::CreatePreset& p : ve::Editor::createPresets()) {
                ve::GameObject* o = m_editor->createPreset(p.name);
                const bool ok = o && o->name() == p.name && o == m_editor->selected() && (p.group == "Spline" || p.group == "Water") == (o->getComponent<ve::Spline>() != nullptr);
                if (p.name == "River") ctx.check("a river has its three points", ok && o->getComponent<ve::Spline>()->points().size() == 3);
                if (!ok) ctx.check("preset " + p.name, false);
                made += ok;
                if (o) m_editor->undo();
            }
            ctx.check("every preset is made, and undone", made == ve::Editor::createPresets().size() && m_editor->undoLabel() == before, std::to_string(made));
            ctx.check("no such preset", m_editor->createPreset("Volcano") == nullptr);

            // Texture settings reach the loaded texture.
            m_texture = assets.loadTexture(kImage);
            ctx.check("the image loads at 256 px", m_texture && m_texture->width() == 256, m_texture ? std::to_string(m_texture->width()) : "null");
            ve::TextureSettings ts = assets.textureSettings(kImage);
            ts.maxSize = 64;
            const bool saved = m_editor->saveTextureSettings(kImage, ts);
            ctx.check("texture settings saved", saved && fs::exists(m_folder / "checker.png.texture"));
            ctx.check("max size 64 shrinks the loaded texture in place", m_texture && m_texture->width() == 64, std::to_string(m_texture->width()));
            ctx.check("the texture's settings read back", assets.textureSettings(kImage).maxSize == 64);
            using ve::TextureType;
            ctx.check("without a settings file the name tells what an image holds",
                      ve::TextureSettings::typeFromName("wall_nor_gl_2k.jpg") == TextureType::Normal && ve::TextureSettings::typeFromName("wall_arm_1k.jpg") == TextureType::Data &&
                          ve::TextureSettings::typeFromName("wall_diff_2k.jpg") == TextureType::Color);
            ctx.check("defaults: the .texture file goes", m_editor->resetAssetSettings(kImage) && !fs::exists(m_folder / "checker.png.texture"));
            ctx.check("and the texture is full size again", m_texture->width() == 256, std::to_string(m_texture->width()));

            // Model settings: a .model file next to the model.
            const fs::path modelFile = ve::ModelSettings::settingsFile(assets.resolve(kModel));
            const bool hadModelFile = fs::exists(modelFile);
            ve::ModelSettings ms = ve::ModelSettings::forModel(assets.resolve(kModel));
            ms.autoLods = 2;
            ctx.check("model settings saved", m_editor->saveModelSettings(kModel, ms) && fs::exists(modelFile));
            ctx.check("model settings read back", ve::ModelSettings::forModel(assets.resolve(kModel)).autoLods == 2);
            if (!hadModelFile) ctx.check("model defaults restored", m_editor->resetAssetSettings(kModel) && !fs::exists(modelFile));

            // The list and the thumbnails, in Edit mode.
            m_editor->browseTo(kImage);
            ctx.check("browseTo selects the asset", m_editor->browsedAsset() == kImage);
            m_editor->setMode(ve::Editor::Mode::Edit);
            m_stage = 1;
            break;
        }
        case 1:
            // Thumbnails: the image decodes on a worker, the model is drawn on the main thread.
            if (m_editor->mode() != ve::Editor::Mode::Edit) return;
            ++m_waited;
            if (m_editor->thumbnails()->get(kImage) && m_editor->thumbnails()->get(kModel)) {
                int w = 0, h = 0;
                m_editor->thumbnails()->sourceSize(kImage, w, h);
                ctx.check("image and model thumbnails made", m_editor->thumbnails()->made() >= 2,
                          std::to_string(m_editor->thumbnails()->made()));
                ctx.check("the image's own size is known", w == 256 && h == 256, std::to_string(w) + " x " + std::to_string(h));
                m_editor->refreshAssetBrowser();
                m_stage = 2;
            } else if (m_waited > 300) {
                ctx.fail("thumbnails not made in 300 frames");
            }
            break;
        case 2:
            // The list is read by a worker: a refresh returns with the scan still to come in.
            if (m_editor->assetBrowserScanning()) return;
            ctx.check("the assets are listed", m_editor->assetBrowserLists(kImage) && m_editor->assetBrowserLists(kModel));
            std::ofstream(m_folder / "first.txt") << "1";
            m_editor->refreshAssetBrowser();
            ctx.check("a refresh doesn't scan on the main thread",
                      m_editor->assetBrowserScanning() && !m_editor->assetBrowserLists("_editortest/first.txt"));
            ctx.check("the last list stays while it scans", m_editor->assetBrowserLists(kImage));
            // Written while that scan runs, perhaps behind it: this refresh must not be lost.
            std::ofstream(m_folder / "second.txt") << "2";
            m_editor->refreshAssetBrowser();
            m_waited = 0;
            m_stage = 3;
            break;
        case 3:
            if (m_editor->assetBrowserLists("_editortest/first.txt") && m_editor->assetBrowserLists("_editortest/second.txt")) {
                ctx.check("both new files are listed", true);
                const std::vector<std::string> txt = m_editor->listAssets(".txt");
                ctx.check("by extension too", has(txt, "_editortest/first.txt") && has(txt, "_editortest/second.txt"));
                ctx.check("and hold only the extensions asked for", !has(txt, kImage) && has(m_editor->listAssets(".jpg .png"), kImage));
                // Asking for the list keeps it fresh, without a refresh.
                std::ofstream(m_folder / "third.txt") << "3";
                ctx.check("listing doesn't scan on the main thread", !has(m_editor->listAssets(".txt"), "_editortest/third.txt"));
                m_waited = 0;
                m_stage = 4;
            } else if (++m_waited > 240) { // (4 s: less than the 5 s after which it scans by itself)
                ctx.fail("new files not listed in 240 frames");
            }
            break;
        case 4:
            if (has(m_editor->listAssets(".txt"), "_editortest/third.txt")) {
                ctx.check("a new file is listed by itself", true);
                m_stage = 5;
            } else if (++m_waited > 600) {
                ctx.fail("a new file not listed in 600 frames");
            }
            break;
        case 5:
            m_editor->setMode(ve::Editor::Mode::Off);
            m_stage = 6;
            break;
        default:
            if (m_editor->mode() != ve::Editor::Mode::Off) return;
            m_editor->thumbnails()->forget(kImage);
            m_texture.reset();
            fs::remove_all(m_folder);
            ctx.pass();
            break;
        }
    }
    float timeout() const override { return 60.0f; }
};

} // namespace

TB_TEST(EditorAssets, "editor.assets", "Placing assets, saving cook settings, thumbnails and the list of asset files");

namespace {

using namespace tb;

class EditorMultiSelect : public Test {
    ve::Editor* m_editor = nullptr;
    std::vector<uint64_t> m_made; ///< top-level objects the test made (destroyed at the end)
    uint64_t m_a = 0, m_b = 0, m_c = 0;
    int m_stage = 0;
    int m_waited = 0; ///< frames in Edit mode

    void setup(Context& ctx) override
    {
        box(ctx, "Ground", {0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}, {0.5f, 0.55f, 0.5f, 1.0f}, ve::BodyType::Static);
        m_editor = ve::Editor::of(ve::GameObject::engine());
        ctx.lookAt({2.0f, 6.0f, 14.0f}, {2.0f, 0.5f, 0.0f});
    }

    ve::GameObject* find(uint64_t id) const
    {
        ve::GameObject* o = ve::GameObject::engine().scene().findById(id);
        return o && !o->isDestroyed() ? o : nullptr;
    }
    static bool near(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-3f; }
    static std::string str(const glm::vec3& v)
    {
        return std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z);
    }

    void run(Context& ctx)
    {
        ve::Editor& ed = *m_editor;
        auto make = [&](const char* name, float x, bool light) {
            ve::Json j{{"type", "GameObject"}, {"name", name}, {"position", {x, 0.0f, 0.0f}},
                       {"components", ve::Json::array({{{"type", "PrimitiveRenderer"}, {"fields", {{"shape", 0}}}}})}};
            if (light) j["components"].push_back({{"type", "PointLight"}});
            ve::GameObject* o = ed.createObject(j, nullptr, std::string("Create ") + name);
            m_made.push_back(o->id());
            return o;
        };
        ve::GameObject* a = make("MultiA", 0.0f, true);
        ve::GameObject* b = make("MultiB", 2.0f, false);
        ve::GameObject* c = make("MultiC", 4.0f, false);
        m_a = a->id(), m_b = b->id(), m_c = c->id();

        // --- The set ---
        ed.select(a);
        ed.addToSelection(b);
        ctx.check("Shift: two selected, the last active", ed.selection().size() == 2 && ed.selected() == b && ed.isSelected(*a));
        ed.toggleSelection(b);
        ctx.check("Ctrl on the active one: it goes, the other is active", ed.selection().size() == 1 && ed.selected() == a && !ed.isSelected(*b));
        ed.toggleSelection(b);
        ctx.check("Ctrl again: back in", ed.selection().size() == 2 && ed.selected() == b);
        ed.selectMany({a, b, c});
        ctx.check("selectMany", ed.selection().size() == 3 && ed.selected() == c);

        // --- Moving, scaling and turning around the pivot (one undo step each) ---
        ed.setPivot(ve::Editor::Pivot::Center);
        ed.transformSelection({0.0f, 1.0f, 0.0f});
        ctx.check("move: all up 1 m", near(a->transform().position(), {0, 1, 0}) && near(c->transform().position(), {4, 1, 0}));
        ed.transformSelection(glm::vec3(0.0f), glm::quat(1, 0, 0, 0), glm::vec3(2.0f));
        ctx.check("scale x2 about the centre: spread out", near(a->transform().position(), {-2, 1, 0}) && near(c->transform().position(), {6, 1, 0}),
                  str(a->transform().position()));
        ctx.check("and each twice the size", near(b->transform().localScale(), glm::vec3(2.0f)));
        ed.undo();
        ctx.check("undo the scale: one step for all", near(a->transform().position(), {0, 1, 0}) && near(c->transform().localScale(), glm::vec3(1.0f)));
        const glm::quat turn = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0));
        ed.transformSelection(glm::vec3(0.0f), turn);
        // A was 2 m along -x from the centre (2, 1, 0); a quarter turn about +y puts it 2 m along +z.
        ctx.check("turn about the centre", near(a->transform().position(), {2, 1, 2}) && near(b->transform().position(), {2, 1, 0}),
                  str(a->transform().position()));
        ctx.check("and each turned", std::abs(glm::dot(c->transform().rotation(), turn)) > 0.9999f);
        ed.setPivot(ve::Editor::Pivot::Active);
        ed.undo();
        ed.transformSelection(glm::vec3(0.0f), turn);
        ctx.check("pivot Active: the active one stays put", near(c->transform().position(), {4, 1, 0}) && near(a->transform().position(), {4, 1, 4}),
                  str(a->transform().position()));
        ed.undo();
        ed.setPivot(ve::Editor::Pivot::Center);
        ed.undo();
        ctx.check("undo twice more: where they started", near(a->transform().position(), {0, 0, 0}) && near(c->transform().position(), {4, 0, 0}));
        ed.redo();
        ctx.check("redo", near(b->transform().position(), {2, 1, 0}));

        // --- Duplicate ---
        const auto copies = ed.duplicateSelection();
        ctx.check("duplicate: three copies, selected", copies.size() == 3 && ed.selection().size() == 3 && ed.isSelected(*copies[0]));
        const uint64_t copy0 = copies.empty() ? 0 : copies[0]->id();
        ctx.check("copies are where the originals are", !copies.empty() && near(copies[0]->transform().position(), a->transform().position()));
        ed.undo();
        ctx.check("undo: the copies go (one step)", !find(copy0) && find(m_a) && find(m_c));

        // --- Group ---
        ed.selectMany({a, b, c});
        ve::GameObject* group = ed.groupSelection("MultiGroup");
        const uint64_t groupId = group ? group->id() : 0;
        if (group) m_made.push_back(groupId);
        ctx.check("group: a new parent, selected", group && ed.selected() == group && ed.selection().size() == 1);
        ctx.check("members under it, still where they were", group && a->transform().parent() == &group->transform() &&
                                                                  near(a->transform().position(), {0, 1, 0}) && near(c->transform().position(), {4, 1, 0}));
        ctx.check("the group at their centre", group && near(group->transform().position(), {2, 1, 0}));
        ed.undo();
        ctx.check("undo the group: back at the top, group gone", !find(groupId) && find(m_a) && !find(m_a)->transform().parent() &&
                                                                       near(find(m_a)->transform().position(), {0, 1, 0}));
        ed.redo();
        group = find(groupId);
        a = find(m_a);
        ctx.check("redo: grouped again", group && a && a->transform().parent() == &group->transform() && near(a->transform().position(), {0, 1, 0}));

        // --- Hierarchy filter ---
        ed.setHierarchyFilter("t:pointlight");
        ctx.check("filter by component class", a && ed.matchesHierarchyFilter(*a) && find(m_b) && !ed.matchesHierarchyFilter(*find(m_b)));
        ed.setHierarchyFilter("multi t:primitive");
        ctx.check("filter by name and class", find(m_c) && ed.matchesHierarchyFilter(*find(m_c)) && group && !ed.matchesHierarchyFilter(*group));
        ed.setHierarchyFilter("");

        // --- Delete ---
        ed.select(group);
        ctx.check("delete the group (and what's in it)", ed.deleteSelection() == 1 && !find(groupId) && !find(m_a));
        ed.undo();
        group = find(groupId);
        ctx.check("undo the delete: all back", group && find(m_a) && find(m_a)->transform().parent() == &group->transform());
        ed.selectMany({find(m_a), find(m_b), find(m_c)});
    }

    void update(Context& ctx, float) override
    {
        if (!m_editor) {
            ctx.fail("no editor (Editor::install)");
            return;
        }
        switch (m_stage) {
        case 0:
            run(ctx);
            m_editor->setMode(ve::Editor::Mode::Edit);
            m_stage = 1;
            break;
        case 1:
            // Some frames of Edit mode with three selected (the shared gizmo).
            if (m_editor->mode() != ve::Editor::Mode::Edit) return;
            if (++m_waited == 2) {
                // Select all of the filter's matches (objects made a frame ago: the
                // hierarchy lists those that have joined the scene).
                m_editor->setHierarchyFilter("multi T:PointLight");
                const size_t matches = m_editor->selectAllVisible();
                ctx.check("select all matches", matches == 1 && m_editor->selected() == find(m_a), std::to_string(matches));
                m_editor->setHierarchyFilter("");
                // Box select: the whole screen takes in the group (whole objects at the top).
                const ImGuiIO& io = ImGui::GetIO();
                const size_t n = m_editor->boxSelect({0.0f, 0.0f}, {io.DisplaySize.x, io.DisplaySize.y}, false);
                ve::GameObject* group = m_a ? find(m_a) : nullptr;
                group = group && group->transform().parent() ? &group->transform().parent()->gameObject() : nullptr;
                ctx.check("box select over the screen finds the group", n >= 1 && group && m_editor->isSelected(*group) &&
                                                                              !m_editor->isSelected(*find(m_a)),
                          std::to_string(n));
                const size_t none = m_editor->boxSelect({0.0f, 0.0f}, {2.0f, 2.0f}, false);
                ctx.check("a tiny box in the corner finds nothing", none == 0 && !m_editor->selected());
                m_editor->selectMany({find(m_a), find(m_b), find(m_c)});
            }
            if (m_waited == 8) m_stage = 2;
            break;
        case 2:
            ctx.screenshot("multiselect"); // (taken at the end of the frame: Off waits for the next)
            m_stage = 3;
            break;
        case 3:
            m_editor->setMode(ve::Editor::Mode::Off);
            m_stage = 4;
            break;
        default:
            if (m_editor->mode() != ve::Editor::Mode::Off) return;
            m_editor->select(nullptr);
            for (uint64_t id : m_made)
                if (ve::GameObject* o = find(id)) o->destroy();
            ctx.pass();
            break;
        }
    }
    float timeout() const override { return 30.0f; }
};

/// UiLayer::setScale: the interface is laid out in units of `scale` pixels, the mouse arrives in them, and the font is
/// drawn at its size on screen.
class UiScale : public Test {
    int m_frame = 0, m_stage = 0;
    static constexpr float kScales[] = {1.5f, 2.0f, 1.0f};

    static ve::UiLayer& ui() { return ve::Engine::get().ui(); }
    void setup(Context&) override {}
    ~UiScale() override { ui().setScale(0.0f); }
    void update(Context& ctx, float) override
    {
        const float scale = kScales[m_stage];
        const VkExtent2D pixels = ve::Engine::get().window().drawableSize();
        if (m_frame == 0) ui().setScale(scale);
        if (m_frame == 1) {
            SDL_Event e{};
            e.type = SDL_MOUSEMOTION;
            e.motion.windowID = SDL_GetWindowID(ve::Engine::get().window().handle());
            e.motion.x = 300;
            e.motion.y = 150;
            SDL_PushEvent(&e);
        }
        if (++m_frame < 5) return;
        const ImGuiIO& io = ImGui::GetIO();
        const std::string at = "at " + fmt(scale * 100.0f, 0) + " %: ";
        ctx.check(at + "the interface covers the window's pixels",
                  std::abs(io.DisplaySize.x * scale - float(pixels.width)) < 0.01f && std::abs(io.DisplaySize.y * scale - float(pixels.height)) < 0.01f &&
                      io.DisplayFramebufferScale.x == scale,
                  fmt(io.DisplaySize.x, 1) + " x " + fmt(io.DisplaySize.y, 1) + " units");
        ctx.check(at + "the mouse arrives in its units", std::abs(io.MousePos.x - 300.0f / scale) < 0.01f && std::abs(io.MousePos.y - 150.0f / scale) < 0.01f,
                  fmt(io.MousePos.x, 1) + ", " + fmt(io.MousePos.y, 1));
        ctx.check(at + "the font is drawn at its size on screen", io.Fonts->Sources[0].RasterizerDensity == scale && ui().scale() == scale);
        ctx.screenshot("ui_scale_" + fmt(scale, 1));
        m_frame = 0;
        if (++m_stage == 3) {
            m_stage = 2;
            ctx.pass();
        }
    }
};

} // namespace

TB_TEST(EditorMultiSelect, "editor.multiselect", "Selecting several objects: transform around a pivot, duplicate, group, delete, box select, filter");

TB_TEST(UiScale, "editor.ui_scale", "UiLayer::setScale: units, mouse positions and the font follow the interface's scale");
