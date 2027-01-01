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

/// What changes a sub-biome's list of plants.
struct PlantRuleList {
    std::function<std::vector<ve::SubBiomePlant>*()> list; ///< The list as it is now, null if it is gone.
    std::function<void()> changed;                         ///< Called after each change, again and again during a drag.
};

/// Adds what a sub-biome does to the plants of the biome it lies in: whether it replaces them all, else how much
/// of them is left, and the plants that are treated in their own way.
/// @param grass .grass files; false = .foliage
void addPlantRules(Shell& shell, Form& form, bool grass, PlantRuleList rules);

/// Whether a sub-biome's list leaves nothing of the biome's plants but what it lists.
bool replacesPlants(const std::vector<ve::SubBiomePlant>& rules);
} // namespace veditor
