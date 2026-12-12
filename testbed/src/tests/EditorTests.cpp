// The editor's asset browser and picker: assets go into the scene by type
// (a model, a sound, an image as a decal), cook settings saved from the
// browser reach a loaded texture at once (a .texture with a smaller max size
// shrinks it; resetting brings it back), model settings land in a .model
// file, thumbnails get made, and Edit mode shows the browser with the picker
// open (screenshots "browser" and "picker" with --shots).

#include "TestUtil.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Decal.hpp>
#include <ve/scene/MeshComponents.hpp>

#include <filesystem>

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

    void setup(Context& ctx) override
    {
        box(ctx, "Ground", {0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}, {0.5f, 0.55f, 0.5f, 1.0f}, ve::BodyType::Static);
        m_editor = ve::GameObject::engine().editor();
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
            ctx.fail("no editor (EngineConfig::enableEditor)");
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

            // Texture settings reach the loaded texture.
            m_texture = assets.loadTexture(kImage);
            ctx.check("the image loads at 256 px", m_texture && m_texture->width() == 256, m_texture ? std::to_string(m_texture->width()) : "null");
            ve::TextureSettings ts = assets.textureSettings(kImage);
            ts.maxSize = 64;
            const bool saved = m_editor->saveTextureSettings(kImage, ts);
            ctx.check("texture settings saved", saved && fs::exists(m_folder / "checker.png.texture"));
            ctx.check("max size 64 shrinks the loaded texture in place", m_texture && m_texture->width() == 64, std::to_string(m_texture->width()));
            ctx.check("the texture's settings read back", assets.textureSettings(kImage).maxSize == 64);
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

            // The browser and the picker, in Edit mode.
            m_editor->browseTo(kImage);
            ctx.check("browseTo selects the asset", m_editor->browsedAsset() == kImage);
            m_editor->showAssetBrowser(true);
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
                ctx.screenshot("browser");
                m_stage = 2;
            } else if (m_waited > 300) {
                ctx.fail("thumbnails not made in 300 frames");
            }
            break;
        case 2:
            m_editor->pickAsset("Choose a texture", ".png .jpg", kImage, nullptr);
            m_stage = 3;
            break;
        case 3:
            ctx.check("the picker is open", m_editor->pickerOpen());
            ctx.screenshot("picker");
            m_stage = 4;
            break;
        case 4:
            m_editor->setMode(ve::Editor::Mode::Off);
            m_stage = 5;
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

TB_TEST(EditorAssets, "editor.assets", "The asset browser places assets, saves cook settings and makes thumbnails");
