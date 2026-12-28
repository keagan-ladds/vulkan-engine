#pragma once

// Private helpers shared by the editor's source files (Editor*.cpp). Not part
// of the engine's API: only the editor includes this.

#include "ve/editor/Editor.hpp"
#include "ve/render/Geometry.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/GameObject.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace ve::editor_internal {

/// Panel layout (the menu bar on top, hierarchy left, inspector right).
inline constexpr float kMenuHeight = 22.0f;
inline constexpr float kHierarchyWidth = 290.0f;
inline constexpr float kInspectorWidth = 370.0f;

/// A file name's extension in lower case (".png").
inline std::string lowerExtension(const std::string& path)
{
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

/// The type of an asset file (scenes: .json files under scenes/).
inline AssetType assetTypeOf(const std::string& path)
{
    const std::string ext = lowerExtension(path);
    if (ext == ".gltf" || ext == ".glb") return AssetType::Model;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" || ext == ".r16" || ext == ".raw")
        return AssetType::Texture;
    if (ext == ".prefab") return AssetType::Prefab;
    if (ext == ".material") return AssetType::Material;
    if (ext == ".biome") return AssetType::Biome;
    if (ext == ".foliage") return AssetType::Foliage;
    if (ext == ".grass") return AssetType::Grass;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac") return AssetType::Audio;
    if (ext == ".json") return path.rfind("scenes/", 0) == 0 ? AssetType::Scene : AssetType::Data;
    return AssetType::Other;
}

/// A short tag drawn on an asset's tile ("MDL").
inline const char* assetTypeBadge(AssetType t)
{
    static const char* kBadges[] = {"MDL", "IMG", "PFB", "MAT", "BIO", "FOL", "GRS", "SND", "SCN", "DAT", "?"};
    return kBadges[int(t)];
}

/// The type's name for menus and the filter ("Models").
inline const char* assetTypeName(AssetType t)
{
    static const char* kNames[] = {"Models", "Textures", "Prefabs", "Materials", "Biomes", "Foliage", "Grass", "Sounds", "Scenes", "Data", "Other"};
    return kNames[int(t)];
}

/// The type's colour (tiles, badges), as ImGui's packed ABGR.
inline uint32_t assetTypeColor(AssetType t)
{
    static const uint32_t kColors[] = {0xff4fb0e8u, 0xff6ad16au, 0xffe8a34fu, 0xffd46ad4u, 0xff50c8a0u, 0xff3fa05au,
                                       0xff7fd8b0u, 0xffe07a9au, 0xff58d8f0u, 0xffb0b0b0u, 0xff909090u};
    return kColors[int(t)];
}

/// Files the browser and picker never list: settings files next to assets,
/// glTF buffers, temporaries and hidden files (".x").
inline bool hiddenAssetFile(const std::string& path)
{
    const std::string ext = lowerExtension(path);
    const std::string name = std::filesystem::path(path).filename().string();
    return name.empty() || name[0] == '.' || ext == ".texture" || ext == ".model" || ext == ".audio" || ext == ".bin" || ext == ".tmp";
}

/// Whether `path` has one of `extensions` (space-separated, e.g. ".png .jpg"; empty = any).
inline bool matchesExtensions(const std::string& path, const std::string& extensions)
{
    if (extensions.empty()) return true;
    const std::string ext = lowerExtension(path);
    std::istringstream in(extensions);
    for (std::string e; in >> e;)
        if (e == ext) return true;
    return false;
}

/// Case-insensitive "every word of `query` is somewhere in `path`" (search boxes).
inline bool matchesQuery(const std::string& path, const std::string& query)
{
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return s;
    };
    const std::string p = lower(path);
    std::istringstream in(lower(query));
    for (std::string w; in >> w;)
        if (p.find(w) == std::string::npos) return false;
    return true;
}

/// Splits "a; b;c" into its trimmed, non-empty parts (asset list fields).
inline std::vector<std::string> splitAssetList(const std::string& list)
{
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const size_t a = cur.find_first_not_of(" \t"), b = cur.find_last_not_of(" \t");
        if (a != std::string::npos) out.push_back(cur.substr(a, b - a + 1));
        cur.clear();
    };
    for (char c : list) {
        if (c == ';') flush();
        else cur += c;
    }
    flush();
    return out;
}

/// Joins paths into an asset list field's "a; b".
inline std::string joinAssetList(const std::vector<std::string>& items)
{
    std::string s;
    for (const std::string& i : items) s += (s.empty() ? "" : "; ") + i;
    return s;
}

template <class F>
void forSubtree(GameObject& o, F&& fn)
{
    fn(o);
    for (Transform* c : o.transform().children()) forSubtree(c->gameObject(), fn);
}

/// The world bounds of every mesh in an object's subtree (false: it has none).
inline bool subtreeBounds(GameObject& o, AABB& out)
{
    bool any = false;
    forSubtree(o, [&](GameObject& g) {
        if (g.isDestroyed()) return;
        if (auto* mr = g.getComponent<MeshRenderer>(); mr && mr->mesh) {
            const AABB b = mr->mesh->bounds().transformed(g.transform().worldMatrix());
            if (b.valid()) {
                out.expand(b.min);
                out.expand(b.max);
                any = true;
            }
        }
    });
    return any;
}

} // namespace ve::editor_internal
