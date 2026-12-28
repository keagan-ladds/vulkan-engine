#pragma once

// =============================================================================
// Generated data - blocks of bytes the engine or a module computes instead of
// loading (noise volumes, lookup maps): seconds of work that never changes, so
// it is cooked like an asset rather than computed when the game starts.
//
//   ve::registerGeneratedData({"cloud_noise_v2_128", bytes, [] { return makeNoise(); }});
//   ...
//   std::vector<uint8_t> noise = ve::loadGeneratedData(assets.cooking().cacheDir, "cloud_noise_v2_128");
//
// `vecook` and `<game> --cook` write every registered block that is missing to
// <cook cache>/generated/<name>.bin (--force: all of them; --check reports the
// missing ones), and --package ships that folder. A game that was never cooked
// still works: loadGeneratedData computes a missing block on the spot and
// writes it, so only its first run pays.
//
// A block is registered by whoever owns it, before the cook runs: the effects
// module's from vfx::registerTypes(), a game's own from its main(). vecook on
// its own only knows the engine's; `<game> --cook` knows them all.
// =============================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ve {

/// One block of generated data (see the top of this file).
struct GeneratedData {
    /// The block's file name in the cache, without the extension. Put a version in it and raise it when the
    /// generator's output changes ("cloud_noise_v2_128"): a cached block is never compared with a fresh one.
    std::string name;
    size_t bytes = 0; ///< Size of what `generate` returns; a cached file of any other size is made again.
    std::function<std::vector<uint8_t>()> generate; ///< Computes the block (may take seconds and use every core).
};

/// Registers a block so that the cook produces it and loadGeneratedData finds it. A name registered before
/// is replaced.
void registerGeneratedData(GeneratedData data);
/// Every registered block, in the order they were registered.
const std::vector<GeneratedData>& generatedData();
/// The registered block called `name`, or null.
const GeneratedData* findGeneratedData(std::string_view name);
/// Where a block lives in a cook cache: `<cacheDir>/generated/<name>.bin`.
std::filesystem::path generatedDataPath(const std::filesystem::path& cacheDir, std::string_view name);
/// Whether the cache holds the block already (a file of its size).
bool generatedDataCooked(const std::filesystem::path& cacheDir, const GeneratedData& data);
/// Computes the block and writes it to the cache. Returns its bytes, empty when the generator returned the
/// wrong size. A file that can't be written is only logged: the bytes are still returned.
/// @param cacheDir the cook cache; empty = don't write
std::vector<uint8_t> cookGeneratedData(const std::filesystem::path& cacheDir, const GeneratedData& data);
/// The bytes of the registered block `name`: read from the cache when it is there (cooked ahead, written by an
/// earlier run, or inside a package), else computed now and written to it. Empty (and an error in the log)
/// when no such block is registered.
/// @param cacheDir the cook cache (AssetManager::cooking().cacheDir); empty = always compute
/// @param computed set to whether the block had to be computed by this call
std::vector<uint8_t> loadGeneratedData(const std::filesystem::path& cacheDir, std::string_view name, bool* computed = nullptr);

} // namespace ve
