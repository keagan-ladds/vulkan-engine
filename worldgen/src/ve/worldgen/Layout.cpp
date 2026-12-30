#include "ve/worldgen/Layout.hpp"

#include "ve/core/FileSystem.hpp"
#include "ve/core/Jobs.hpp"

#include <stb_image.h>

#include <cmath>
#include <memory>
#include <stdexcept>

namespace ve::worldgen {

namespace {

constexpr float kLandCell = 16.0f; // sample distance (m) of a described land: painted images are about that fine

// A square grey image as 0..65535 (8-bit ones are widened: value x 257).
Grid<float> loadGrey(const std::filesystem::path& file, float extent)
{
    const auto bytes = vfs::read(file);
    if (!bytes) throw std::runtime_error("can't read " + file.string());
    int w = 0, h = 0, channels = 0;
    const std::unique_ptr<stbi_us, void (*)(void*)> pixels(stbi_load_16_from_memory(bytes->data(), int(bytes->size()), &w, &h, &channels, 1), stbi_image_free);
    if (!pixels) throw std::runtime_error(file.string() + ": " + stbi_failure_reason());
    if (w != h || w < 2) throw std::runtime_error(file.string() + ": should be square, is " + std::to_string(w) + " x " + std::to_string(h));
    Grid<float> grid(w, extent);
    for (size_t i = 0; i < grid.count(); ++i) grid[i] = float(pixels.get()[i]);
    return grid;
}

// A smooth surface over the samples (cubic B-spline): it averages a little, so
// pixels, brush edges and 8-bit steps of a painting don't show.
float smoothSample(const Grid<float>& g, glm::vec2 p)
{
    const glm::vec2 at = glm::clamp((p + 0.5f * g.extent()) / g.cell(), glm::vec2(0.0f), glm::vec2(float(g.side() - 1)));
    const glm::ivec2 i(at);
    const glm::vec2 f = at - glm::vec2(i), f2 = f * f, f3 = f2 * f, one(1.0f);
    const glm::vec2 w[4] = {(one - f) * (one - f) * (one - f) / 6.0f, (3.0f * f3 - 6.0f * f2 + 4.0f) / 6.0f, (-3.0f * f3 + 3.0f * f2 + 3.0f * f + 1.0f) / 6.0f, f3 / 6.0f};
    float sum = 0.0f;
    for (int z = 0; z < 4; ++z)
        for (int x = 0; x < 4; ++x)
            sum += w[x].x * w[z].y * g.at(std::clamp(i.x + x - 1, 0, g.side() - 1), std::clamp(i.y + z - 1, 0, g.side() - 1));
    return sum;
}

} // namespace

Layout::Layout(const Recipe& recipe) : m_size(recipe.size), m_names(recipe.biomes), m_elevation(2, recipe.size, recipe.heightRange.x)
{
    for (const Layer& layer : recipe.layers)
        if (const auto* o = std::get_if<LayoutElevationLayer>(&layer.op)) {
            m_warp = o->warp;
            m_warpScale = o->warpScale;
            m_warpSeed = layerSeed(recipe.seed, layer.id);
            break;
        }
}

Layout Layout::load(const std::filesystem::path& folder, const Recipe& recipe)
{
    Layout layout(recipe);
    layout.m_folder = folder;
    if (const std::filesystem::path land = folder / "layout" / "land.json"; vfs::exists(land)) {
        for (const char* painted : {"elevation.png", "biomes.png"})
            if (vfs::exists(folder / "layout" / painted)) throw std::runtime_error(land.string() + ": there is a painted " + painted + " too: remove one of them");
        layout.setLand(Land::load(land, recipe), recipe);
        return layout;
    }
    Grid<float> elevation = loadGrey(folder / "layout" / "elevation.png", recipe.size);
    for (float& v : elevation.values()) v = glm::mix(recipe.heightRange.x, recipe.heightRange.y, v / 65535.0f);
    layout.setElevation(std::move(elevation));
    if (const std::filesystem::path file = folder / "layout" / "biomes.png"; vfs::exists(file)) {
        Grid<float> biomes = loadGrey(file, recipe.size);
        for (float& v : biomes.values()) v = std::round(v / 257.0f);
        try {
            layout.setBiomes(biomes);
        } catch (const std::runtime_error& e) {
            throw std::runtime_error(file.string() + ": " + e.what());
        }
    }
    return layout;
}

void Layout::setBiomes(const Grid<float>& values)
{
    m_regions.clear();
    for (const auto& [value, name] : m_names) m_regions.try_emplace(name, values.side(), values.extent(), 0.0f);
    for (size_t i = 0; i < values.count(); ++i) {
        const auto it = m_names.find(int(values[i]));
        if (it == m_names.end())
            throw std::runtime_error("the pixel in column " + std::to_string(i % size_t(values.side())) + ", row " + std::to_string(i / size_t(values.side())) +
                                     " is " + std::to_string(int(values[i])) + ", which no biome has");
        m_regions.at(it->second)[i] = 1.0f;
    }
}

glm::vec2 Layout::bent(glm::vec2 p, float cell) const
{
    return m_warp > 0.0f ? p + warpOffset(p, m_warp, m_warpScale, m_warpSeed, cell) : p;
}

float Layout::elevation(glm::vec2 p, float cell) const { return smoothSample(m_elevation, bent(p, cell)); }

Grid<float> Layout::faded(const Grid<float>& region, float blend, int side) const
{
    Grid<float> out(side, m_size, 0.0f);
    const Grid<float> soft = blur(region, 0.5f * blend);
    jobs::parallelFor(size_t(side), [&](size_t z) {
        for (int x = 0; x < side; ++x) out.at(x, int(z)) = std::clamp(smoothSample(soft, bent(out.position(x, int(z)), out.cell())), 0.0f, 1.0f);
    });
    return out;
}

Grid<float> Layout::biome(const std::string& name, float blend, int side) const
{
    const auto region = m_regions.find(name);
    return region == m_regions.end() ? Grid<float>(side, m_size, 0.0f) : faded(region->second, blend, side);
}

Grid<float> Layout::feature(const std::string& name, float blend, int side) const
{
    const auto area = m_areas.find(name);
    if (area == m_areas.end()) throw std::runtime_error("no terrain feature is called \"" + name + "\" (layout/land.json)");
    return faded(area->second, blend, side);
}

Layout Layout::described(const std::filesystem::path& folder, const Land& land, const Recipe& recipe)
{
    Layout layout(recipe);
    layout.m_folder = folder;
    layout.setLand(land, recipe);
    return layout;
}

void Layout::setLand(const Land& land, const Recipe& recipe)
{
    DrawnLand drawn = drawLand(land, recipe, recipe.side(kLandCell));
    setElevation(std::move(drawn.elevation));
    if (!drawn.biomes.empty()) setBiomes(drawn.biomes);
    m_areas = std::move(drawn.areas);
}

Grid<float> Layout::image(const std::string& path, int side) const
{
    const Grid<float> painted = loadGrey(m_folder / path, m_size);
    Grid<float> out(side, m_size);
    jobs::parallelFor(size_t(side), [&](size_t z) {
        for (int x = 0; x < side; ++x) out.at(x, int(z)) = smoothSample(painted, out.position(x, int(z))) / 65535.0f;
    });
    return out;
}

} // namespace ve::worldgen
