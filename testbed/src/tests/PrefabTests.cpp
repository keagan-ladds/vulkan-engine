// Prefabs a tool writes (ve/scene/Prefab.hpp, "Generated prefabs"): hand edits outlive a new version of the file.

#include "TestUtil.hpp"

#include <ve/core/Engine.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/world/Terrain.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace tb;

/// A generated prefab with three stamps is put in the scene and edited by hand; then the tool writes it again with
/// other heights, one stamp less and a new one.
class GeneratedPrefab : public Test {
    std::filesystem::path m_file = std::filesystem::temp_directory_path() / "ve_testbed_generated.prefab";
    int m_version = 0, m_step = 0;
    ve::GameObject* m_root = nullptr;

    void write(const std::string& text)
    {
        std::ofstream(m_file, std::ios::binary) << text;
        std::filesystem::last_write_time(m_file, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2 * ++m_version));
    }
    /// The file, with part ids 11 (Mill), 12 (Pond) and `third`; only a stamp's height is said, the rest left to its defaults.
    static std::string text(float height, int third)
    {
        const auto part = [&](int pid, const std::string& name, float x) {
            return R"({"pid": )" + std::to_string(pid) + R"(, "type": "GameObject", "name": ")" + name + R"(", "position": [)" + std::to_string(x) +
                   R"(, 0, 0], "components": [{"type": "TerrainStamp", "fields": {"height": )" + std::to_string(height) + "}}]}";
        };
        return R"({"version": 2, "generated": true, "object": {"pid": 1, "type": "GameObject", "name": "Features", "children": [)" + part(11, "Mill", 10.0f) + "," +
               part(12, "Pond", 20.0f) + "," + part(third, "Third", 30.0f) + "]}}";
    }
    void setup(Context&) override { write(text(5.0f, 13)); }
    ~GeneratedPrefab() override
    {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
    void update(Context& ctx, float) override
    {
        namespace prefab = ve::prefab;
        const std::string path = m_file.generic_string();
        ve::Scene& scene = ctx.root().scene();
        const auto stamp = [&](const char* name) -> ve::TerrainStamp* {
            ve::GameObject* o = findBelow(*m_root, name);
            return o ? o->getComponent<ve::TerrainStamp>() : nullptr;
        };
        switch (m_step++) { // (a destroyed object is gone in the next frame)
        case 0: {
            m_root = prefab::instantiate(scene, path, {4.0f, 0.0f, 0.0f});
            if (!m_root) return ctx.fail("the prefab can't be read");
            const size_t changes = prefab::countOverrides(prefab::overridesOf(*m_root));
            ctx.check("a new instance has no hand edits, though the file leaves fields out", changes == 0, std::to_string(changes));
            ctx.check("where the first instance stands isn't taken for the prefab's", !prefab::load(path)->at("object").contains("position"));
            ctx.check("nothing is rebuilt while the file stays the same", prefab::reloadChanged(scene) == 0);
            stamp("Mill")->radius = 77.0f;
            findBelow(*m_root, "Third")->transform().setLocalPosition({35.0f, 0.0f, 0.0f});
            findBelow(*m_root, "Pond")->destroy();
            break;
        }
        case 2: {
            ctx.check("it can't be saved over", prefab::isGenerated(path) && !prefab::save(*m_root, path) && !prefab::applyToPrefab(*m_root));
            write(text(8.0f, 14)); // other heights; "Third" is another object now
            const size_t rebuilt = prefab::reloadChanged(scene);
            const auto roots = prefab::instancesOf(scene, path);
            if (!ctx.check("the changed file rebuilds the instance", rebuilt == 1 && !roots.empty())) return ctx.fail("no instance left");
            m_root = roots.back();
            break;
        }
        case 4: {
            const ve::TerrainStamp *mill = stamp("Mill"), *third = stamp("Third");
            if (!mill || !third) return ctx.fail("the instance lost its parts");
            ctx.check("the new version's values arrive", mill->height == 8.0f && third->height == 8.0f, fmt(mill->height));
            ctx.check("the hand-set radius stays", mill->radius == 77.0f, fmt(mill->radius));
            ctx.check("what was removed by hand stays removed", !findBelow(*m_root, "Pond"));
            ctx.check("the edit of a part that is gone goes with it", third->transform().localPosition().x == 30.0f, fmt(third->transform().localPosition().x));
            write("{ half a fi");
            ctx.check("a file that can't be read changes nothing", prefab::reloadChanged(scene) == 0 && stamp("Mill") && stamp("Mill")->height == 8.0f);
            m_root->destroy();
            ctx.pass();
            break;
        }
        default: break;
        }
    }
};
TB_TEST(GeneratedPrefab, "scene.generated_prefab", "Hand edits of a generated prefab's instance outlive a new version of the file");

} // namespace
