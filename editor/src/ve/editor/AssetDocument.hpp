#pragma once

// =============================================================================
// AssetDocument - one data file being edited: a material, a biome, a
// sub-biome, a plant or a grass. A panel shows its parts' fields and calls commit() after a change; the
// scene follows at once (it reads the same shared copy, DataAssets), and the
// file is written by DataAssets::save.
// =============================================================================

#include "ve/assets/DataAsset.hpp"
#include "ve/assets/MaterialAsset.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/Vegetation.hpp"

#include <memory>
#include <string>
#include <vector>

namespace ve {

/// A .material, .biome, .subbiome, .foliage or .grass file open for editing.
class AssetDocument {
public:
    /// What a file holds, by its extension.
    enum class Kind { None, Biome, SubBiome, Foliage, Grass, Material };
    /// The kind of a file (None: nothing that can be edited here).
    static Kind kindOf(const std::string& path);
    /// A new file's content: the kind's defaults.
    /// @param name what a biome or sub-biome is called
    static Json defaults(Kind kind, const std::string& name);

    /// Opens a file; "" closes the one that is open.
    void open(const std::string& path);
    /// The open file's asset path, "" = none.
    const std::string& path() const { return m_path; }
    /// What it is.
    Kind kind() const { return kindOf(m_path); }
    /// Reads it again if it was changed elsewhere (on the disk, reverted): not while a value is being dragged.
    /// @return whether it was
    bool refresh();
    /// Hands the values over to everything that uses the file. It isn't written yet.
    void commit();

    /// A group of the file's values.
    struct Part {
        std::string title;                     ///< Its heading ("" = none needed).
        std::vector<const FieldInfo*> fields;  ///< What is in it.
        void* object = nullptr;                ///< What the fields read and write, until another file is opened.
        bool optional = false;                 ///< Often left alone: closed at first.
    };
    /// Its values in groups.
    std::vector<Part> parts();
    /// The plants a biome or sub-biome lists; null for another kind of file.
    /// @param grass its grass (.grass files), else its foliage (.foliage files)
    std::vector<BiomePlant>* plants(bool grass);
    /// A line about what the file does ("" = nothing to say).
    std::string about() const;

private:
    void load();

    std::string m_path;
    uint64_t m_seen = 0; // DataAssets::generation() the values match
    TerrainBiome m_biome;
    TerrainSubBiome m_subBiome;
    std::unique_ptr<FoliageType> m_foliage;
    std::unique_ptr<GrassLayer> m_grass;
    MaterialAsset m_material;
};

} // namespace ve
