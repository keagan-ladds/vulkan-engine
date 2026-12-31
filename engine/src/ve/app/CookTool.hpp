#pragma once

// =============================================================================
// CookTool - the `vecook` command line as a function: cooks a game's assets
// into its cook cache, checks them, or packages a release (the options are
// listed at the top of CookTool.cpp; `vecook --help`).
//
// A game can offer it as `<game> --cook [options]`: run from the game's own
// executable it knows the game's registered types, which prefab icons of
// game-defined objects need (vecook alone skips those):
//
//   int main(int argc, char** argv) {
//       if (argc > 1 && std::string(argv[1]) == "--cook") {
//           argv[1] = argv[0];                   // (drop "--cook": the options follow)
//           return ve::cookToolMain(argc - 1, argv + 1);
//       }
//       ...
//
// With `--world <scene>` the scene is loaded and started on a headless engine
// to cook its terrain, foliage and the foliage's impostors: register whatever the scene's objects need
// that the game normally sets up at startup (MeshLibrary meshes for foliage
// layers) before calling cookToolMain.
// =============================================================================

namespace ve {

struct RendererSettings;

/// Runs the cooker / packager with command-line arguments (argv[0] is the
/// program name). Creates a headless Engine only if a cook needs the renderer.
/// @param renderer the game's renderer settings: a big world needs its room for instances (null: the defaults)
/// @return the process exit code (0 = everything cooked / current).
int cookToolMain(int argc, char** argv, const RendererSettings* renderer = nullptr);

} // namespace ve
