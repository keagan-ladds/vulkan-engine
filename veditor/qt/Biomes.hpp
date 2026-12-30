#pragma once

// The plants of a biome as rows of a Form: in the asset editor for a biome
// file, in the Tools panel for a biome that is in the scene.

#include "Shell.hpp"

#include <ve/world/Terrain.hpp>

namespace veditor {

class Form;

/// What changes a list of plants.
struct PlantList {
    std::function<std::vector<ve::BiomePlant>*()> list; ///< The list as it is now, null if it is gone.
    std::function<void()> before;                       ///< Called before a change (empty: nothing to do).
    std::function<void()> changed;                      ///< Called after each change, again and again during a drag.
    std::function<void()> done;                         ///< The change is finished (empty: nothing to do).
};

/// Adds a list of plants: how dense each is, buttons to open and remove it, and to add more.
/// @param grass .grass files; false = .foliage
void addPlants(Shell& shell, Form& form, bool grass, PlantList plants);
/// What those rows depend on, for ToolPart::state.
std::string plantsState(const ve::TerrainBiome& biome);

} // namespace veditor
