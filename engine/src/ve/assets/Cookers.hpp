#pragma once

// =============================================================================
// Cookers - the registry of asset cookers: what vecook (cooking, checking,
// packaging) knows about each kind of cookable file, in one place. Adding a
// new kind (meshes, ...) = one registerCooker() call; vecook and
// `vecook --package` need no changes.
//
// Built in: "texture" (TextureCook.hpp: images -> KTX2), "audio"
// (AudioCook.hpp: WAV / FLAC -> Ogg Vorbis) and "model" (ModelCook.hpp:
// glTF -> .vemodel, with generated LODs / impostors from `<model>.model`) and
// "icon" (IconCook.hpp: prefabs with an "icon" section -> rendered menu icons). A game can register its own
// before calling into the tools (e.g. from a custom cooking tool's main()).
//
// The AssetManager has its own load paths per kind (it needs the cooked
// data in kind-specific ways); this registry is for the tools that treat
// every kind alike.
// =============================================================================

#include "ve/assets/Cook.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ve {

/// One kind of cookable asset: which files, where their cooked copies go, how
/// to check and cook them (see the top of this file).
struct Cooker {
    /// What cook() did.
    struct Result {
        bool ok = false;      ///< The cooked file was written.
        std::string error;    ///< Why not (when !ok).
        std::string summary; ///< one line for logs: "1024x1024 BC7, 11 mips, 1.4 MB"
        uint64_t bytes = 0;  ///< of the cooked file
    };

    std::string name; ///< "texture"
    /// Settings files that sit next to a source ("`<image>`.texture"): read by
    /// the cooker, and only shipped with `shipSettings`.
    std::vector<std::string> settingsExtensions;
    /// The game reads them too (a model's LOD switches): they go into packages.
    bool shipSettings = false;
    /// Does this cooker take `source`? (Extension, and its settings: e.g. a
    /// sound whose .audio says compress: false is shipped as it is.)
    std::function<bool(const std::filesystem::path& source)> handles;
    /// Where the cooked copy of the asset `assetPath` ("textures/a.png") goes.
    std::function<std::filesystem::path(const std::filesystem::path& cacheDir, const std::string& assetPath)> cookedPath;
    /// Is `cooked` current for `source` (with the source's own settings)?
    std::function<CookedState(const std::filesystem::path& cooked, const std::filesystem::path& source)> check;
    /// Cooks `source` into `cooked` (pure CPU work, run on job threads; poll `cancelled`).
    std::function<Result(const std::filesystem::path& source, const std::filesystem::path& cooked, const std::atomic<bool>* cancelled)> cook;
    /// Does cooking `source` need the main thread and a running Engine (the
    /// renderer: impostor baking)? vecook then starts a headless Engine and
    /// cooks it there, after the other cooks. Null = never.
    std::function<bool(const std::filesystem::path& source)> needsRenderer;
    /// Files `source` is made from besides itself (a glTF's .bin buffers): they
    /// don't ship when the cooked copy does. Null = none.
    std::function<std::vector<std::filesystem::path>(const std::filesystem::path& source)> dependencies;
    /// Why this program can't cook `source` ("" = it can): e.g. a prefab icon
    /// whose objects are types only the game registers. The cook tool reports
    /// it instead of cooking (cook it with the game's own `--cook`); the game
    /// makes it on demand meanwhile. Null = always can.
    std::function<std::string(const std::filesystem::path& source)> unsupportedHere;
    /// The source ships too, next to its cooked copy (a prefab is loaded as a
    /// prefab and its icon is cooked): packaging keeps both.
    bool shipSource = false;
};

/// Every registered cooker (the built-in ones first).
const std::vector<Cooker>& cookers();
/// The cooker that takes `source`, or null (the file ships as it is).
const Cooker* cookerFor(const std::filesystem::path& source);
/// Is `file` a settings file only its cooker reads (".texture", ".audio"), so that it doesn't ship?
bool isCookerSettingsFile(const std::filesystem::path& file);
void registerCooker(Cooker cooker);

} // namespace ve
