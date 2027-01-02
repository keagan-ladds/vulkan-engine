#pragma once

// =============================================================================
// AssetDocument - one data file being edited: a material, a biome, a
// sub-biome, a plant, a grass, or any other type that is a kind of asset file
// (TypeBuilder::asset: the engine's moods and ambient layers, a game's own). A panel shows its parts' fields and calls commit() after a change; the
// scene follows at once (it reads the same shared copy, DataAssets), and the
// file is written by DataAssets::save.
// =============================================================================

#include "ve/assets/DataAsset.hpp"
#include "ve/assets/MaterialAsset.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/Vegetation.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ve {

/// A data file open for editing: a .material, .biome, .subbiome, .foliage, .grass, or one of a registered asset type.
class AssetDocument {
public:
    /// What a file holds, by its extension.
    enum class Kind { None, Biome, SubBiome, Foliage, Grass, Material, Custom /**< another TypeBuilder::asset type */ };
    /// The kind of a file (None: nothing that can be edited here).
    static Kind kindOf(const std::string& path);
    /// A new file's content: its kind's defaults. A biome or sub-biome is called by the file's name.
    static Json defaults(const std::string& path);

    /// Opens a file; "" closes the one that is open.
    void open(const std::string& path);
    /// The open file's asset path, "" = none.
    const std::string& path() const { return m_path; }
    /// What it is.
    Kind kind() const { return kindOf(m_path); }
    /// The type of a Custom file, else null. Another one after the game's code was loaded anew: its parts() are then other ones.
    const TypeInfo* type() const { return m_type; }
    /// Reads it again if it was changed elsewhere (on the disk, reverted, its type's code loaded anew): not while a value is being dragged.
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
        const TypeInfo* type = nullptr;        ///< What `object` is.
    };
    /// Its values in groups.
    std::vector<Part> parts();
    /// The plants a biome lists; null for another kind of file.
    /// @param grass its grass (.grass files), else its foliage (.foliage files)
    std::vector<BiomePlant>* plants(bool grass);
    /// What a sub-biome does to plants; null for another kind of file.
    /// @param grass to grass (.grass files), else to foliage (.foliage files)
    std::vector<SubBiomePlant>* plantRules(bool grass);
    /// Whether the file is a sub-biome with its own ground (TerrainSubBiome::ownGround): its parts() have a material then.
    bool ownGround() { return kind() == Kind::SubBiome && m_subBiome.ownGround; }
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
    const TypeInfo* m_type = nullptr; // Custom...
    std::shared_ptr<void> m_data;     // ...and one of it
    std::map<std::string, FieldInfo> m_headed; // fields that parts() gives a heading, by their name
};

} // namespace ve
