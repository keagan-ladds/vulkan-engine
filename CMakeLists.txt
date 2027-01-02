# =============================================================================
# vulkan-engine
#
#   ve_engine   static library  - the core engine            (engine/)
#   ve_effects  static library  - optional visual add-ons     (effects/)
#   ve_worldgen static library  - the world builder           (worldgen/)
#   veworld     executable      - its command line            (worldgen/)
#   testbed     executable      - the engine's tests          (testbed/)
#   veditor     executable      - the editor for game projects (veditor/)
#   vfxeditor   executable      - the editor for effect files  (veditor/vfx/)
#
# sandbox/ isn't built here: it is Savanna, the demo game, a project that the editor opens.
#
# Everything is output to <build>/bin:  bin/<game>, bin/shaders/*.spv, bin/assets/...
#
# Two ways to use this file:
#  1. Build it directly (engine development): builds the engine, its tests and the editor.
#  2. From a game's own CMakeLists (see templates/game):
#        add_subdirectory(path/to/vulkan-engine vulkan-engine)
#        add_executable(mygame ...)
#        ve_setup_game(mygame ASSETS assets SHADERS ${MY_SHADERS})
#     The tests and the editor are not built in that case.
#  3. Prebuilt: build this tree once, then from a game's CMakeLists
#        find_package(VulkanEngine REQUIRED)   # VulkanEngine_DIR = this build folder
#        add_executable(mygame ...)
#        ve_setup_game(mygame ASSETS assets SHADERS ${MY_SHADERS})
#     The game links the already compiled engine; it never compiles the engine.
#     (cmake/Package.cmake; the build folder must match the game's build type.)
#  4. Installed: `cmake --install build --component VulkanEngine --prefix <dir>`
#     makes a relocatable package (headers + static libraries + vecook +
#     shaders); games find it with -DCMAKE_PREFIX_PATH=<dir> (cmake/Install.cmake).
# =============================================================================
cmake_minimum_required(VERSION 3.26) # 3.25: FetchContent SYSTEM; 3.26: copy_directory_if_different
project(VulkanEngine VERSION 0.1.0 LANGUAGES C CXX)

option(VE_BUILD_EDITOR "Build veditor, the editor for game projects, and vfxeditor, the one for effects (they need Qt 6), and veplayer (docs/29-game-projects.md)" ${PROJECT_IS_TOP_LEVEL})

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# MSVC (Visual Studio, Windows) for everything built in this tree, third-party
# code included: sources are UTF-8, and big translation units (JSON, Jolt) need
# more sections than the default; /MP compiles files in parallel with the
# Visual Studio generator. (Games get /utf-8 through ve_engine's PUBLIC options.)
if(MSVC)
    add_compile_options(/utf-8 /bigobj /MP)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# Single output folder for executables + shaders + assets, in the *top-level*
# build directory (so it's the game's build folder when used as a subproject).
# CACHE INTERNAL makes the values visible to the parent project as well.
set(VE_OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin" CACHE INTERNAL "Where executables, shaders and assets go")
set(VE_SHADER_OUTPUT_DIR "${VE_OUTPUT_DIR}/shaders" CACHE INTERNAL "Compiled SPIR-V output folder")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Dependencies)   # Vulkan, SDL2, glm, + fetched VMA/ImGui/cgltf/stb/miniaudio
include(Shaders)        # ve_compile_shaders()
include(Game)           # ve_setup_game(), ve_set_warnings()
include(Docs)           # 'docs' target: API reference (when Doxygen is installed)

add_subdirectory(engine)
add_subdirectory(effects)
add_subdirectory(editor)
option(VE_BUILD_WORLDGEN "Build the world builder: ve_worldgen, its editor window and veworld (docs/28-world-builder.md)" ${PROJECT_IS_TOP_LEVEL})
if(VE_BUILD_WORLDGEN)
    add_subdirectory(worldgen)
endif()
option(VE_BUILD_TESTBED "Build the testbed (engine feature checks, testbed/README.md)" ${PROJECT_IS_TOP_LEVEL})
if(VE_BUILD_TESTBED)
    add_subdirectory(testbed)
endif()
if(VE_BUILD_EDITOR)
    add_subdirectory(veditor)
endif()

# Lets games find_package(VulkanEngine) against this build folder and link the
# compiled engine instead of building it themselves (cmake/Package.cmake).
option(VE_EXPORT_PACKAGE "Export this build folder as a CMake package for prebuilt-engine games" ${PROJECT_IS_TOP_LEVEL})
if(VE_EXPORT_PACKAGE)
    include(Package)
endif()

# `cmake --install <build> --component VulkanEngine --prefix <dir>`: a
# relocatable package (headers, static libraries, vecook, shaders, CMake
# files) that games use with find_package(VulkanEngine) (cmake/Install.cmake).
option(VE_INSTALL "Generate install rules for the engine package" ${PROJECT_IS_TOP_LEVEL})
if(VE_INSTALL)
    include(Install)
endif()
