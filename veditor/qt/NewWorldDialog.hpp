#pragma once

// The World Builder's "New world": asks for a name, size and biomes.

#include "Shell.hpp"

#ifdef VE_WORLD_BUILDER

#include <ve/worldbuilder/WorldMap.hpp>

#include <optional>
#include <string>
#include <vector>

namespace veditor {

/// What the user asked for.
struct NewWorldAnswer {
    ve::worldgen::NewWorld world;    ///< Its settings.
    std::vector<std::string> biomes; ///< The .biome files of its biomes, in the same order.
    bool useInScene = false;         ///< The open scene's terrain takes it.
};

/// Asks; nothing when it is cancelled.
/// @param map where the world will be made
std::optional<NewWorldAnswer> askNewWorld(Shell& shell, const ve::worldbuilder::WorldMap& map);

/// Gives the open scene's terrain the map's world, which has to be baked: one undo step. A scene without a terrain gets one.
/// @param biomes .biome files for the terrain; those of the world's biomes that aren't among them, or the
/// terrain's already, are looked for in the project by name
void useWorldInScene(Shell& shell, const ve::worldbuilder::WorldMap& map, const std::vector<std::string>& biomes = {});

/// The World Builder panel's map.
ve::worldbuilder::WorldMap* worldMap(Shell& shell);

} // namespace veditor

#endif
