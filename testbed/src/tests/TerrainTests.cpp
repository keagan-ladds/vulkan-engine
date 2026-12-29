// ve::Terrain: what shapes the ground, checked on its samples (nothing is drawn).

#include "TestUtil.hpp"

#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Terrain.hpp>

#include <glm/gtc/quaternion.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace tb;

/// TerrainStampShape::Mode::Image: a 5 x 5 image (white in one place off its middle, grey opposite) adds its heights to
/// the ground where it lies, nothing outside its square, turns with its object, and is loaded again when its file changes.
class ImageStamp : public Test {
    static constexpr float kBase = 3.0f, kHeight = 40.0f, kSize = 64.0f, kStep = kSize / 4.0f; ///< (m; kStep: between the image's samples)
    static constexpr glm::vec2 kAt{20.0f, -30.0f}; ///< the stamp's centre, x and z
    std::filesystem::path m_file = std::filesystem::temp_directory_path() / "ve_testbed_image_stamp.r16";
    ve::Terrain* m_terrain = nullptr;
    ve::GameObject* m_stamp = nullptr;
    int m_step = 0;
    uint64_t m_version = 0;

    void write(uint16_t peak) const
    {
        std::vector<uint8_t> bytes(5 * 5 * 2, 0);
        const auto set = [&](int column, int row, uint16_t v) {
            bytes[size_t(row * 5 + column) * 2] = uint8_t(v & 0xFF);
            bytes[size_t(row * 5 + column) * 2 + 1] = uint8_t(v >> 8);
        };
        set(3, 2, peak);  // one step towards +x
        set(2, 1, 32768); // one step towards -z
        std::ofstream(m_file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    /// Metres above the plain at `offset` from the stamp's centre.
    float above(glm::vec2 offset) const { return m_terrain->height(kAt.x + offset.x, kAt.y + offset.y) - kBase; }

    void setup(Context& ctx) override
    {
        write(65535);
        m_terrain = &ctx.spawn<ve::Terrain>();
        m_terrain->setName("Terrain");
        m_terrain->size = 256.0f;
        m_terrain->cellSize = 1.0f;
        m_terrain->baseHeight = kBase;
        m_terrain->noiseAmplitude = 0.0f;
        m_terrain->waves = glm::vec3(0.0f);
        m_terrain->borderHeight = 0.0f;
        m_terrain->borderNoise = 0.0f;
        m_stamp = &ctx.spawn("Stamp");
        m_stamp->transform().setPosition({kAt.x, 100.0f, kAt.y}); // (its height doesn't matter)
        auto& stamp = m_stamp->addComponent<ve::TerrainStamp>();
        stamp.mode = ve::TerrainStampShape::Mode::Image;
        stamp.image = m_file.string();
        stamp.imageSize = kSize;
        stamp.height = kHeight;
        stamp.falloff = 0.0f;
    }
    ~ImageStamp() override
    {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
    void update(Context& ctx, float) override
    {
        if (m_step > 0 && m_terrain->version() == m_version) return; // (until it has rebuilt)
        const auto near = [](float a, float b) { return std::abs(a - b) < 0.05f; };
        if (m_step == 0) {
            ctx.check("white adds the stamp's height, grey its share", near(above({kStep, 0.0f}), kHeight) && near(above({0.0f, -kStep}), 0.5f * kHeight),
                      fmt(above({kStep, 0.0f}), 2) + " and " + fmt(above({0.0f, -kStep}), 2) + " m");
            ctx.check("between samples it is interpolated", near(above({1.5f * kStep, 0.0f}), 0.5f * kHeight), fmt(above({1.5f * kStep, 0.0f}), 2) + " m");
            ctx.check("black and the land outside stay as they were", near(above({-kStep, 0.0f}), 0.0f) && near(above({kSize, 0.0f}), 0.0f));
            m_stamp->transform().setRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f))); // +x goes to -z
        } else if (m_step == 1) {
            ctx.check("it turns with its object", near(above({0.0f, -kStep}), kHeight) && near(above({-kStep, 0.0f}), 0.5f * kHeight) && near(above({kStep, 0.0f}), 0.0f),
                      fmt(above({0.0f, -kStep}), 2) + " and " + fmt(above({-kStep, 0.0f}), 2) + " m");
            write(16384);
            std::error_code ec;
            std::filesystem::last_write_time(m_file, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(5), ec);
        } else {
            ctx.check("a new export of the image is picked up", near(above({0.0f, -kStep}), 0.25f * kHeight), fmt(above({0.0f, -kStep}), 2) + " m");
            ctx.pass();
        }
        m_version = m_terrain->version();
        ++m_step;
    }
};
TB_TEST(ImageStamp, "world.image_stamp", "TerrainStamp's Image mode: an image's heights on the ground, turned with the object, reloaded when the file changes");

/// Fine ground far away (a high Terrain::lodFactor) can want more LOD meshes than the terrain keeps spare: once built, a
/// still view's land stays as it is (a freed mesh on the way to those on screen left a coarse block there for a while).
class LodHolds : public Test {
    ve::Terrain* m_terrain = nullptr;
    int m_built = 0, m_dropped = 0; ///< frames since the view was first complete, and those among them where it wasn't

    void setup(Context& ctx) override
    {
        m_terrain = &ctx.spawn<ve::Terrain>();
        m_terrain->setName("Terrain");
        m_terrain->size = 1024.0f;
        m_terrain->cellSize = 1.0f;
        m_terrain->chunkCells = 8; // (small and quick to build)
        m_terrain->lodFactor = 8.0f;
        ctx.lookAt({0.0f, 20.0f, 0.0f}, {60.0f, 5.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        const bool whole = m_terrain->loadProgress() >= 1.0f;
        if (m_built == 0 && !whole) {
            if (ctx.time() > 20.0f) ctx.fail("the view's meshes were never all there");
            return;
        }
        m_dropped += whole ? 0 : 1;
        if (++m_built < 120) return;
        ctx.check("a still view keeps its ground", m_dropped == 0, std::to_string(m_dropped) + " of 120 frames had meshes missing");
        ctx.pass();
    }
};
TB_TEST(LodHolds, "world.terrain_lod_holds", "A terrain that wants more LOD meshes than it keeps spare holds a still view's ground");

/// SplinePath::closest looks only in the grid cells near the point: it must find what a search of the whole path finds
/// (an unlimited distance searches it all), for points beside the path, past its ends and off its grid.
class SplineClosest : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        int asked = 0, wrong = 0, found = 0;
        for (const bool closed : {false, true}) {
            const std::vector<ve::SplinePoint> points{{{-310.0f, 4.0f, 95.0f}}, {{-120.0f, 9.0f, -40.0f}}, {{15.0f, 2.0f, 30.0f}}, {{33.0f, 2.0f, 210.0f}}, {{260.0f, 7.0f, 180.0f}}};
            const ve::SplinePath path = ve::SplinePath::build(points, closed, glm::mat4(1.0f), 2.0f);
            for (float x = -420.0f; x <= 420.0f; x += 7.3f)
                for (float z = -200.0f; z <= 360.0f; z += 7.9f)
                    for (const float reach : {5.0f, 40.0f}) {
                        const auto near = path.closest({x, 0.0f, z}, reach), whole = path.closest({x, 0.0f, z}, INFINITY);
                        const bool within = whole.separation <= reach;
                        ++asked;
                        if (within) ++found;
                        if (within != std::isfinite(near.separation) ||
                            (within && (std::abs(near.separation - whole.separation) > 1e-4f || std::abs(near.distance - whole.distance) > 0.01f)))
                            ++wrong;
                    }
        }
        ctx.check("the grid finds what the whole path does", wrong == 0 && found > 100,
                  std::to_string(wrong) + " of " + std::to_string(asked) + " differ (" + std::to_string(found) + " in reach)");
        ctx.pass();
    }
};
TB_TEST(SplineClosest, "world.spline_closest", "SplinePath::closest: the grid's answer is the whole path's");

} // namespace
