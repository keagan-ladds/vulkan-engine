#pragma once

// =============================================================================
// TerrainPlants - grows what a terrain's biomes and sub-biomes list.
//
// A biome file lists plants (".foliage") and grasses (".grass"), each with a
// density. All files the terrain's biomes mention become one layer each: its
// density at a point is the sum over the biomes of (the biome's weight there x
// the density it gives the plant), changed where sub-biomes say so. So a plant that
// several biomes list blends across their borders and is never planted twice.
//
//   Terrain   biomes: savannah.biome {foliage: [Acacias.foliage: 1], grass: [Dry.grass: 1]},
//                     swamp.biome    {foliage: [Acacias.foliage: 0.2, Reeds.foliage: 1]}
//   grows     foliage layers Acacias (Savannah:1, Swamp:0.2), Reeds (Swamp:1), a grass layer Dry
//
// A layer is called what its file is called: hand edits (FoliageEdits), areas
// (FoliageArea), sub-biomes and other plants' `avoid` use that name.
//
// Each Terrain has one of these. The Foliage and GrassLayer objects it makes
// are hidden children of the terrain: a scene file has none of them. Changes
// to any of the files show within a quarter second.
// =============================================================================

#include "ve/scene/ObjectRef.hpp"
#include "ve/scene/Reflection.hpp"

#include <string>
#include <vector>

namespace ve {

class Foliage;
class FoliageType;
class GrassLayer;
class Terrain;

/// Keeps a terrain's plants as its biomes list them.
class TerrainPlants {
public:
    /// @param terrain whose plants; it owns this
    explicit TerrainPlants(Terrain& terrain) : m_terrain(terrain) {}
    /// Makes, changes or removes layers if the biomes, their files or the terrain's settings changed.
    void update();
    /// The terrain's foliage, null when its biomes list none.
    Foliage* foliage() const;

private:
    void updateFoliage();
    void updateGrass();

    Terrain& m_terrain;
    std::string m_foliageState; ///< what the foliage was made from
    std::string m_grassState;   ///< what the grass was made from
    ObjectRef<Foliage> m_foliage;
    std::vector<ObjectRef<GrassLayer>> m_grass;
};

/// A .foliage file's content: a FoliageType's fields without `biomes` (the biome files say where it grows).
Json foliageToJson(const FoliageType& type);
/// Sets a FoliageType from a .foliage file's content; missing keys get their defaults.
void applyFoliageJson(FoliageType& type, const Json& json);
/// A .grass file's content: a GrassLayer's fields without `biomes`.
Json grassToJson(const GrassLayer& grass);
/// Sets a GrassLayer from a .grass file's content; missing keys get their defaults.
void applyGrassJson(GrassLayer& grass, const Json& json);

/// The foliage layers of the open scene's terrain, for FieldRef::choices.
std::vector<FieldChoice> foliageLayerChoices();

} // namespace ve
