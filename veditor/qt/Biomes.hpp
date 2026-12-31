#pragma once

// The plants of a biome or sub-biome as rows of a Form, in the asset editor.

#include "Shell.hpp"

#include <ve/world/Terrain.hpp>

namespace veditor {

class Form;

/// What changes a list of plants.
struct PlantList {
    std::function<std::vector<ve::BiomePlant>*()> list; ///< The list as it is now, null if it is gone.
    std::function<void()> changed;                      ///< Called after each change, again and again during a drag.
};

/// Adds a list of plants: how dense each is, buttons to open and remove it, and to add more.
/// @param grass .grass files; false = .foliage
void addPlants(Shell& shell, Form& form, bool grass, PlantList plants);
} // namespace veditor
