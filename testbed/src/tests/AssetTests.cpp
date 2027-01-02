// Assets as games write them: settings by file name and beside the file, material files edited while in use, model
// lists, and decals that go away by themselves.

#include "TestUtil.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/render/Decals.hpp>
#include <ve/world/LodModel.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace tb;
namespace fs = std::filesystem;

class Files : public Test {
    fs::path m_dir = fs::temp_directory_path() / "ve_testbed_assets";
    std::shared_ptr<ve::Material> m_material;
    std::string m_path;
    ~Files() override
    {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    void write(const char* name, const char* text) const { std::ofstream(m_dir / name, std::ios::binary) << text; }
    void setup(Context& ctx) override
    {
        fs::create_directories(m_dir);
        ve::AssetManager& assets = ve::GameObject::assets();
        const auto settings = [&](const char* name) { return assets.textureSettings((m_dir / name).generic_string()); };
        ctx.check("textures by name: colour, normals, data", settings("wall.png").type == ve::TextureType::Color && settings("wall_normal.png").type == ve::TextureType::Normal &&
                                                                  settings("wall_mask.png").type == ve::TextureType::Data);
        write("table.png", "");
        write("table.png.texture", R"({"type": "Data", "mipmaps": false, "compress": false})");
        const ve::TextureSettings table = settings("table.png");
        ctx.check("or as the file beside it says", table.type == ve::TextureType::Data && !table.mipmaps && !table.compress);
        write("leaf.material", R"({"mode": "Cutout", "roughness": 0.8, "translucency": 0.3, "params": [{"slot": 4, "value": [1, 0, 0, 0]}]})");
        m_path = (m_dir / "leaf.material").generic_string();
        m_material = assets.loadMaterial(m_path);
        const auto* standard = dynamic_cast<const ve::StandardMaterial*>(m_material.get());
        ctx.check("a material file: its mode, values and extra parameters",
                  standard && &m_material->shader() == ve::GameObject::renderer().builtinShader(ve::BuiltinShader::StandardCutout).get() &&
                      std::abs(standard->translucency() - 0.3f) < 1e-4f && m_material->vector(4).x == 1.0f);
        ctx.check("loaded twice it is one material", assets.loadMaterial(m_path) == m_material);
        ve::Json edited = *ve::DataAssets::get(m_path);
        edited["roughness"] = 0.25f;
        ve::DataAssets::set(m_path, edited);
        const std::string one = "models/villager.gltf";
        const auto single = ve::loadLodModel(assets, one), two = ve::loadLodModel(assets, one + " | " + one), levels = ve::loadLodModel(assets, one + "; " + one);
        const size_t v = single.variants.size(), l = v ? single.variants[0].levels.size() : 0;
        ctx.check("model lists: '|' for variants, ';' for levels", v > 0 && two.variants.size() == 2 * v && levels.variants.size() == v && levels.variants[0].levels.size() == l + 1,
                  std::to_string(two.variants.size()) + " variants, " + std::to_string(levels.variants.empty() ? 0 : levels.variants[0].levels.size()) + " levels");
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5) return;
        ctx.check("an edit of the file's data shows on the material in use", std::abs(m_material->vector(1).x - 0.25f) < 1e-4f, fmt(m_material->vector(1).x, 2));
        ve::DataAssets::revert(m_path);
        ctx.check("a file that is read isn't broken", !ve::DataAssets::broken(m_path));
        write("leaf.material", R"({"roughness": 0.5,,})");
        ve::DataAssets::revert(m_path);
        ctx.check("one that can't be parsed says so and keeps what was read before", ve::DataAssets::broken(m_path) && ve::DataAssets::get(m_path)->contains("roughness"));
        ctx.pass();
    }
};
TB_TEST(Files, "assets.files", "Texture settings, material files and their live edits, model lists");

class BriefDecal : public Test {
    uint32_t m_before = 0;
    ve::DecalSystem::Handle m_kept = 0;
    void setup(Context& ctx) override
    {
        ve::DecalSystem& decals = ve::GameObject::renderer().decals();
        m_before = decals.count();
        const glm::mat4 at = ve::DecalSystem::onSurface(glm::vec3(0.0f), {0, 1, 0}, {1, 1});
        decals.spawn({}, at, 0.3f, 0.2f);
        m_kept = decals.spawn({}, at);
        ctx.check("two more", decals.count() == m_before + 2);
    }
    void update(Context& ctx, float) override
    {
        ve::DecalSystem& decals = ve::GameObject::renderer().decals();
        if (ctx.time() < 1.0f) return;
        ctx.check("the brief one is gone, the other stays", decals.count() == m_before + 1, std::to_string(decals.count() - m_before));
        decals.remove(m_kept);
        ctx.check("until it is removed", decals.count() == m_before);
        ctx.pass();
    }
};
TB_TEST(BriefDecal, "render.decal_lifetime", "DecalSystem::spawn: a decal fades and goes after its time, others stay");

} // namespace
