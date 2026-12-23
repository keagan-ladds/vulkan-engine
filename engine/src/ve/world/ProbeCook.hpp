#pragma once

// =============================================================================
// ProbeCook - the captured cubes of reflection probes in the cook cache
// (docs/24-reflection-probes.md, "Cook and streaming").
//
// A ReflectionProbe's cube holds surfaces, not light, so it is the same in
// every run until what stands around the probe changes. One file per probe
// holds it: <cook cache>/world/probes/<cook id>.veprobe (zstd-compressed),
// read on a worker thread when the probe comes near the camera (so a streamed
// building brings its probe, and the probe its cube). The engine wires this to
// the renderer's ReflectionProbePass:
//
//   - in a development run a probe without a current file is captured and its
//     file written; "current" = same box, same static things around it;
//   - in the editor's Edit mode a probe is also captured again when what
//     stands around it changes;
//   - `vecook --world <scene>` writes the files of all of a scene's probes;
//   - a packaged game reads them and captures nothing (a probe without a file,
//     say one made by the game's own code, is still captured).
// =============================================================================

#include "ve/assets/AssetManager.hpp"
#include "ve/render/ReflectionProbes.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace ve::probe_cook {

/// Bump when the file format or what a capture draws changes: every probe is captured again.
constexpr uint32_t kVersion = 1;

/// The file of a probe's cube.
/// @param cacheDir the cook cache (AssetManager::cooking().cacheDir)
/// @param cookId ReflectionProbeBox::cookId
std::filesystem::path file(const std::filesystem::path& cacheDir, uint64_t cookId);
/// Writes a cube (replacing the file atomically). False (and `error`) on failure.
bool write(const std::filesystem::path& file, const ReflectionProbeCube& cube, std::string* error = nullptr);
/// Reads a cube (nullopt if it's missing, unreadable or another version).
std::optional<ReflectionProbeCube> read(const std::filesystem::path& file);
/// The renderer's store on the cook cache: reads if `options.useCooked`,
/// writes if `options.cookOnDemand`.
ReflectionProbeStore store(const AssetManager::CookOptions& options);

} // namespace ve::probe_cook
