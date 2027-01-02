# =============================================================================
# Third-party dependencies
#
# System packages:
#   Vulkan headers + loader + glslc  (Linux: apt; Windows: the LunarG Vulkan SDK)
#   SDL2                             (Linux: apt libsdl2-dev; elsewhere, if no
#                                     SDL2 CMake package is found, it's built
#                                     from source, statically: nothing to install)
#   glm                              (fetched if not installed)
#
# Fetched automatically at configure time. Each is pinned to exact content, by
# the SHA-256 of its archive or by its git commit (a tag can be moved), so a
# changed download stops the build; tools/check_pins.py checks that they all are.
# To update one, change the version and the hash or commit together:
#   Vulkan Memory Allocator, Dear ImGui, cgltf, stb, miniaudio, nlohmann/json,
#   Jolt, meshoptimizer, Recast/Detour, ENet
#
# The fetched libraries are header-only or loose source files, so we compile
# them ourselves into one static library `ve_thirdparty` with warnings off.
# `SOURCE_SUBDIR _none` stops FetchContent from running their own CMake
# scripts (we only want the files).
# =============================================================================
include(FetchContent)

# CMake 4 refuses projects whose cmake_minimum_required is below 3.5 (Recast,
# ENet) and warns below 3.10 (glm, meshoptimizer). Raise those fetched
# projects' minimum to 3.10; projects already above it are unaffected.
if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
endif()

find_package(Vulkan REQUIRED COMPONENTS glslc)

# SDL2: the system's (apt, vcpkg, an SDL2 development package on
# CMAKE_PREFIX_PATH), else built from source. Windows has no system SDL2, so
# a plain checkout configures there with nothing but the Vulkan SDK installed.
find_package(SDL2 CONFIG QUIET)
if(NOT SDL2_FOUND)
    message(STATUS "SDL2 not found: building it from source (static)")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL2_DISABLE_SDL2MAIN ON CACHE BOOL "" FORCE) # the engine has its own main (SDL_MAIN_HANDLED)
    set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(SDL_STATIC_PIC ON CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL2
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG c98c4fbff6d8f3016a3ce6685bf8f43433c3efcc # release-2.30.9
        GIT_SHALLOW TRUE
        SYSTEM)
    FetchContent_MakeAvailable(SDL2)
endif()
if(NOT TARGET SDL2::SDL2)
    add_library(SDL2::SDL2 ALIAS SDL2-static) # the static build's target, under the usual name
endif()

find_package(glm CONFIG QUIET)
if(NOT glm_FOUND)
    FetchContent_Declare(glm
        URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.tar.gz
        URL_HASH SHA256=9f3174561fd26904b23f0db5e560971cbf9b3cbda0b280f04d5c379d03bf234c
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(glm)
endif()

FetchContent_Declare(vma
    URL https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.1.0.tar.gz
    URL_HASH SHA256=ae134ecc37c55634f108e926f85d5d887b670360e77cd107affaf3a9539595f2
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _none)
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9b.tar.gz
    URL_HASH SHA256=8e1bbc76c71d74fef2fb85db7e7ca8eba13d6a86623c54992b60162db554ffdb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _none)
FetchContent_Declare(cgltf
    URL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.14.tar.gz
    URL_HASH SHA256=2f3c97a6b989943f50e7d7f228688f6558fe37b1411c13a350e3560d061707d8
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _none)
FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/f0569113c93ad095470c54bf34a17b36646bbbb5.tar.gz
    URL_HASH SHA256=4d05c96640ae3a8cbdafdad8d344b50ce610802f78aee80154acdb8e266282e0
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _none)
FetchContent_Declare(miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.21.tar.gz
    URL_HASH SHA256=6afb5c231613d2fab4f1c668b7243ff9a7d6d78a7f5a2692c133f026fe508506
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _none)

FetchContent_Declare(nlohmann_json   # JSON for scene files / editor
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")

FetchContent_MakeAvailable(vma imgui cgltf stb miniaudio nlohmann_json)

# Jolt Physics: built with its own CMake (Build/ subfolder). Only engine .cpp
# files include Jolt headers; games never see them. Jolt's SIMD flags are
# PUBLIC (they propagate to ve_engine), so we stick to SSE4.2 (any x86-64 CPU
# since ~2008) rather than AVX2, to keep the engine binary portable.
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
# MSVC: Jolt defaults to the static C runtime (/MT); everything else uses the
# DLL runtime (/MD), and mixing them fails to link (LNK2038).
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
# MSVC: with exceptions off, Jolt passes _HAS_EXCEPTIONS=0 on to ve_engine.
# std::exception is then another type there (stdext::exception) than in games,
# and the engine's catch (const std::exception&) can miss what is thrown.
if(MSVC)
    set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "" FORCE)
endif()
foreach(opt USE_AVX USE_AVX2 USE_AVX512 USE_LZCNT USE_TZCNT USE_F16C USE_FMADD)
    set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(jolt
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.2.0.tar.gz
    URL_HASH SHA256=f478afe3050c885e21403748e10ab18e3e8df8b0982c540e75f1e078ef8b2c88
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR Build
    SYSTEM)                       # treat Jolt headers as system headers (no warnings from them)
FetchContent_MakeAvailable(jolt)

# meshoptimizer: mesh simplification (LOD generation) and vertex cache/fetch
# optimisation. Private to ve_engine (used by MeshData::simplified/optimize).
FetchContent_Declare(meshoptimizer
    URL https://github.com/zeux/meshoptimizer/archive/refs/tags/v0.22.tar.gz
    URL_HASH SHA256=e296cf0685b6421f84bd8a44d0a3cca82a219500f11c793dfbb6087ec86bb1a3
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
FetchContent_MakeAvailable(meshoptimizer)

# Recast & Detour: navmesh building (Recast) and path finding / crowds
# (Detour, DetourCrowd). Private to ve_engine (ve::NavMesh, ve::NavAgent).
# Fetched with git: GitHub archive downloads are blocked in some sandboxes.
set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_DT_POLYREF64 ON CACHE BOOL "" FORCE)  # big tiled worlds: many tiles x polys
FetchContent_Declare(recastnavigation
    GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
    GIT_TAG 6dc1667f580357e8a2154c28b7867bea7e8ad3a7 # v1.6.0
    GIT_SHALLOW TRUE
    SYSTEM)
FetchContent_MakeAvailable(recastnavigation)
foreach(t Recast Detour DetourCrowd)
    if(MSVC)
        target_compile_options(${t} PRIVATE /w)
    else()
        target_compile_options(${t} PRIVATE -w)
    endif()
endforeach()

# ENet: reliable / unreliable UDP channels for ve/net (MIT). Fetched with git
# like Recast (archive downloads are blocked in some sandboxes).
FetchContent_Declare(enet
    GIT_REPOSITORY https://github.com/lsalzman/enet.git
    GIT_TAG 2662c0de09e36f2a2030ccc2c528a3e4c9e8138a # v1.3.18
    GIT_SHALLOW TRUE
    SYSTEM)
FetchContent_MakeAvailable(enet)
if(MSVC)
    target_compile_options(enet PRIVATE /w)
else()
    target_compile_options(enet PRIVATE -w)
    set_target_properties(enet PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
target_include_directories(enet SYSTEM INTERFACE ${enet_SOURCE_DIR}/include)
if(WIN32)
    # Plain signature: ENet's own CMake links these with it under MinGW, and the
    # two signatures can't be mixed on one target. (MSVC: only this call.)
    target_link_libraries(enet ws2_32 winmm)
endif()

# bc7enc_rdo: CPU BC7 (bc7enc) and BC4 / BC5 (rgbcx) block encoders for the
# texture cooker (ve/assets/TextureCook). MIT / public domain. Fetched with
# git like ENet; only the two encoder files are built.
FetchContent_Declare(bc7enc_rdo
    GIT_REPOSITORY https://github.com/richgel999/bc7enc_rdo.git
    GIT_TAG b9438627eef73a1157e84201b6fa6eb2ffd6d9f0
    SOURCE_SUBDIR _none)
FetchContent_MakeAvailable(bc7enc_rdo)
add_library(ve_bcenc STATIC ${bc7enc_rdo_SOURCE_DIR}/bc7enc.cpp ${bc7enc_rdo_SOURCE_DIR}/rgbcx.cpp
    ${bc7enc_rdo_SOURCE_DIR}/bc7decomp.cpp) # (+ the BC7 decoder: CPU pixels from cooked textures)
target_include_directories(ve_bcenc SYSTEM PUBLIC ${bc7enc_rdo_SOURCE_DIR})
set_target_properties(ve_bcenc PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(ve_bcenc PRIVATE /w)
else()
    target_compile_options(ve_bcenc PRIVATE -w)
endif()

# libogg + libvorbis (BSD): the audio cooker's Ogg Vorbis encoder and the
# cooked-file reader (vorbisfile) for ve/assets/AudioCook. Playback decodes
# Vorbis with miniaudio's stb_vorbis. Fetched with git like ENet; the C
# sources are compiled into one private static library (no upstream CMake).
FetchContent_Declare(ogg
    GIT_REPOSITORY https://github.com/xiph/ogg.git
    GIT_TAG e1774cd77f471443541596e09078e78fdc342e4f # v1.3.5
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR _none)
FetchContent_Declare(vorbis
    GIT_REPOSITORY https://github.com/xiph/vorbis.git
    GIT_TAG 0657aee69dec8508a0011f47f3b69d7538e9d262 # v1.3.7
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR _none)
FetchContent_MakeAvailable(ogg vorbis)
set(_ve_ogg_types_dir ${CMAKE_BINARY_DIR}/ve_ogg_include)
file(WRITE ${_ve_ogg_types_dir}/ogg/config_types.h
"#ifndef __CONFIG_TYPES_H__\n#define __CONFIG_TYPES_H__\n#include <stdint.h>\n"
"typedef int16_t ogg_int16_t;\ntypedef uint16_t ogg_uint16_t;\ntypedef int32_t ogg_int32_t;\n"
"typedef uint32_t ogg_uint32_t;\ntypedef int64_t ogg_int64_t;\ntypedef uint64_t ogg_uint64_t;\n#endif\n")
set(_ve_vorbis_sources mdct.c smallft.c block.c envelope.c window.c lsp.c lpc.c analysis.c synthesis.c psy.c
    info.c floor1.c floor0.c res0.c mapping0.c registry.c codebook.c sharedbook.c lookup.c bitrate.c
    vorbisenc.c vorbisfile.c)
list(TRANSFORM _ve_vorbis_sources PREPEND ${vorbis_SOURCE_DIR}/lib/)
add_library(ve_vorbis STATIC ${ogg_SOURCE_DIR}/src/bitwise.c ${ogg_SOURCE_DIR}/src/framing.c ${_ve_vorbis_sources})
target_include_directories(ve_vorbis SYSTEM PUBLIC ${_ve_ogg_types_dir} ${ogg_SOURCE_DIR}/include ${vorbis_SOURCE_DIR}/include)
target_include_directories(ve_vorbis PRIVATE ${vorbis_SOURCE_DIR}/lib)
set_target_properties(ve_vorbis PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(ve_vorbis PRIVATE /w)
    target_compile_definitions(ve_vorbis PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(ve_vorbis PRIVATE -w)
endif()
if(NOT WIN32)
    target_link_libraries(ve_vorbis PRIVATE m)
endif()

# zstd (BSD): compression for .vepak archives (ve/core/Pack): written by
# vecook --package, read by the engine's virtual file system. Fetched with git;
# the library's C sources are compiled directly (no assembly, single-threaded).
FetchContent_Declare(zstd
    GIT_REPOSITORY https://github.com/facebook/zstd.git
    GIT_TAG 794ea1b0afca0f020f4e57b6732332231fb23c70 # v1.5.6
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR _none)
FetchContent_MakeAvailable(zstd)
file(GLOB _ve_zstd_sources ${zstd_SOURCE_DIR}/lib/common/*.c ${zstd_SOURCE_DIR}/lib/compress/*.c
    ${zstd_SOURCE_DIR}/lib/decompress/*.c)
add_library(ve_zstd STATIC ${_ve_zstd_sources})
target_include_directories(ve_zstd SYSTEM PUBLIC ${zstd_SOURCE_DIR}/lib)
target_compile_definitions(ve_zstd PRIVATE ZSTD_DISABLE_ASM XXH_NAMESPACE=ZSTD_)
set_target_properties(ve_zstd PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(ve_zstd PRIVATE /w)
else()
    target_compile_options(ve_zstd PRIVATE -w)
endif()

add_library(ve_thirdparty STATIC
    ${CMAKE_CURRENT_LIST_DIR}/thirdparty/thirdparty_impl.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
)
target_include_directories(ve_thirdparty SYSTEM PUBLIC
    ${vma_SOURCE_DIR}/include
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${cgltf_SOURCE_DIR}
    ${stb_SOURCE_DIR}
    ${miniaudio_SOURCE_DIR}
)
target_compile_definitions(ve_thirdparty PUBLIC
    VMA_STATIC_VULKAN_FUNCTIONS=1     # we link the Vulkan loader directly
    VMA_DYNAMIC_VULKAN_FUNCTIONS=0
)
target_link_libraries(ve_thirdparty PUBLIC Vulkan::Vulkan SDL2::SDL2 ${CMAKE_DL_LIBS})
find_package(Threads REQUIRED)
target_link_libraries(ve_thirdparty PUBLIC Threads::Threads)
if(NOT WIN32)
    target_link_libraries(ve_thirdparty PUBLIC m)
endif()
# Third-party code is not ours to fix: silence its warnings.
if(MSVC)
    target_compile_options(ve_thirdparty PRIVATE /w)
else()
    target_compile_options(ve_thirdparty PRIVATE -w)
endif()
