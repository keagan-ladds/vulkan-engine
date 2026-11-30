#pragma once

// =============================================================================
// FoliageCook - cooked foliage cells (docs/08-world-streaming.md, phase 2).
//
// A FoliageSystem's placement is a pure function of its rules and the ground,
// but evaluating the rules (density callbacks, biome weights, avoid checks
// against other layers) is most of what streaming costs. Cooking stores what
// they produce: per 256 m sector, one file holding every (layer, cell)'s
// instance list, each with a stamp (the layer's rules, the ground under and
// around the cell, the exclusions reaching it). A cell whose stamp still
// matches loads from the file; any other is placed live, as before.
//
// Files: <terrain's cook folder>/foliage-<hash of the Foliage's name>/<x>_<z>.vefoliage
// (zstd-compressed). The Foliage object sets this up (FoliageSystem::setCooking);
// FoliageSystem cooks stale sectors in the background, nearest the camera
// first, and `vecook --world <scene>` cooks them all.
// =============================================================================

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "ve/world/TerrainCook.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ve::foliage_cook {

/// Bump when the file format or placement changes: every cell recooks.
constexpr uint32_t kVersion = 2;

/// One placed instance, as stored.
struct Instance {
    int32_t gx = 0;          ///< Placement grid square x (the instance id).
    int32_t gz = 0;          ///< Placement grid square z.
    uint32_t variant = 0;    ///< Mesh variant of its layer.
    glm::vec3 position{0.0f};                   ///< World position.
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; ///< World rotation.
    float scale = 1.0f;      ///< Uniform scale.
    float tint = 1.0f;       ///< Brightness factor (the instance colour is derived from it).
};

/// One (layer, cell)'s instances.
struct Cell {
    uint64_t layer = 0;  ///< The layer's cook hash (FoliageCooking::layerHashes): identifies it across runs.
    int cx = 0;          ///< Streaming cell x.
    int cz = 0;          ///< Streaming cell z.
    uint64_t stamp = 0;  ///< What it was placed from (FoliageSystem cell stamp).
    std::vector<Instance> instances; ///< In placement order.
};

/// One sector file: the cells whose centres are in it.
struct Sector {
    std::vector<Cell> cells; ///< Every cooked (layer, cell).
    /// The cell, or null.
    const Cell* find(uint64_t layer, int cx, int cz) const;
    /// Reads a sector file (nullopt if it's missing, unreadable or another version).
    static std::optional<Sector> read(const std::filesystem::path& file);
    /// Writes a sector file. False (and `error`) on failure.
    static bool write(const std::filesystem::path& file, const Sector& sector, std::string* error);
    static constexpr const char* kExtension = ".vefoliage"; ///< File name extension.
};

} // namespace ve::foliage_cook

namespace ve {
/// A FoliageSystem's cooked sectors.
using FoliageCellCache = SectorFiles<foliage_cook::Sector>;
} // namespace ve
