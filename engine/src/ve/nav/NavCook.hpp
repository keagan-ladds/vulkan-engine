#pragma once

// =============================================================================
// NavCook - cooked navmesh tiles (docs/08-world-streaming.md, phase 5).
//
// A NavMeshSurface tile is built from what it gathers: the terrain's
// triangles around it, static colliders, foliage colliders. Gathering is
// cheap; voxelizing and building the tile (Recast) is not. So tiles are kept
// by a hash of exactly what was gathered (and the settings and placement):
// when a tile is gathered again with the same input, the cooked Detour tile
// is used instead of building it. No stamp to get wrong: different input,
// different hash.
//
// Files: <terrain's cook folder>/nav-<hash of the surface's name>/<x>_<z>.venav,
// one per 256 m sector holding the latest tile for each tile position in it.
// Written as tiles are built (development, when the engine cooks on demand);
// read whenever cooked files are used.
// =============================================================================

#include "ve/world/TerrainCook.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ve::nav_cook {

/// Bump when the tile format or the build changes: every tile rebuilds.
constexpr uint32_t kVersion = 1;

/// One cooked tile: what it was built from (hash) and Detour's tile data.
struct Tile {
    int tx = 0;                ///< Tile column.
    int tz = 0;                ///< Tile row.
    uint64_t input = 0;        ///< Hash of the gathered input, settings and placement.
    std::vector<uint8_t> data; ///< dtNavMesh tile data (empty: the tile has no polygons).
};

/// One sector file: the latest tile for each position in it.
struct Sector {
    std::vector<Tile> tiles; ///< At most one per (tx, tz).
    /// The tile at (tx, tz) if it was built from `input`, else null.
    const Tile* find(int tx, int tz, uint64_t input) const;
    /// Reads a sector file (nullopt if missing, unreadable or another version).
    static std::optional<Sector> read(const std::filesystem::path& file);
    /// Writes a sector file. False (and `error`) on failure.
    static bool write(const std::filesystem::path& file, const Sector& sector, std::string* error);
    static constexpr const char* kExtension = ".venav"; ///< File name extension.
};

} // namespace ve::nav_cook

namespace ve {
/// A NavMeshSurface's cooked tiles.
using NavTileCache = SectorFiles<nav_cook::Sector>;
} // namespace ve
