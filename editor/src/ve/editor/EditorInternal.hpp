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

/// A file name's extension in lower case (".png").
inline std::string lowerExtension(const std::string& path)
{
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

/// "1 object", "3 objects".
inline std::string counted(size_t n, const std::string& one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); }

/// What people call a type, within a sentence: "SpotLight" -> "spot light". Its title if it has one.
inline std::string nameInText(const TypeInfo& type)
{
    std::string out;
    for (const char c : type.title.empty() ? type.name : type.title) {
        const bool upper = std::isupper(static_cast<unsigned char>(c)) != 0;
        if (upper && !out.empty() && std::islower(static_cast<unsigned char>(out.back()))) out += ' ';
        out += c;
    }
    // (A word in capitals, as in "LOD group", stays.)
    for (size_t i = 0; i < out.size(); ++i)
        if ((i == 0 || out[i - 1] == ' ') && !(i + 1 < out.size() && std::isupper(static_cast<unsigned char>(out[i + 1])))) out[i] = char(std::tolower(static_cast<unsigned char>(out[i])));
    return out;
}

/// Files the list of assets leaves out: settings files next to assets,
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
