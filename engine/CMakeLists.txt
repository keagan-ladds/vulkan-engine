# ve_engine - the core engine library.
file(GLOB_RECURSE VE_ENGINE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB VE_ENGINE_SHADERS CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.frag
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.comp)

add_library(ve_engine STATIC ${VE_ENGINE_SOURCES})
target_include_directories(ve_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(ve_engine PUBLIC cxx_std_20) # games linking the engine get C++20 too
target_link_libraries(ve_engine PUBLIC ve_thirdparty Vulkan::Vulkan SDL2::SDL2 glm::glm nlohmann_json::nlohmann_json)
target_link_libraries(ve_engine PRIVATE Jolt meshoptimizer Recast Detour DetourCrowd enet ve_bcenc ve_vorbis ve_zstd) # physics, mesh simplification, navmesh, networking, BC texture / Vorbis encoding, zstd archives: hidden behind engine APIs
target_compile_definitions(ve_engine PUBLIC
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE   # Vulkan clip-space depth is [0, 1]
    GLM_ENABLE_EXPERIMENTAL       # glm/gtx/* (quaternion helpers, matrix_decompose)
    SDL_MAIN_HANDLED)
if(WIN32)
    # windows.h (pulled in by SDL, miniaudio...) must not define min/max
    # macros or the rarely used APIs; the CRT's "use the _s functions" warnings
    # (getenv, fopen, localtime) aren't portable advice.
    target_compile_definitions(ve_engine PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    # Engine headers are UTF-8 (comments, symbols): games compiling them need it too.
    # /permissive- and /Zc:__cplusplus: standard C++ behaviour, as on GCC / Clang.
    target_compile_options(ve_engine PUBLIC /utf-8 /permissive- /Zc:__cplusplus)
endif()
ve_set_warnings(ve_engine)

# NVIDIA DLSS Super Resolution (optional; ve/render/Dlss.hpp). Point
# VE_DLSS_SDK_DIR at a checkout of github.com/NVIDIA/DLSS (include/, lib/):
# the engine links NGX and copies the DLSS runtime library next to the game
# when the SDK has it. Without it DLSS is a stub and the renderer falls back to
# temporal upscaling.
set(VE_DLSS_SDK_DIR "" CACHE PATH "NVIDIA DLSS SDK (github.com/NVIDIA/DLSS) to build DLSS support against; empty = off")
if(VE_DLSS_SDK_DIR)
    set(_dlss_lib "")
    set(_dlss_runtime "")
    if(WIN32 AND MSVC)
        set(_dlss_lib "${VE_DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_d$<$<CONFIG:Debug>:_dbg>.lib")
        file(GLOB _dlss_runtime "${VE_DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlss.dll")
    elseif(UNIX AND NOT APPLE)
        set(_dlss_lib "${VE_DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a")
        file(GLOB _dlss_runtime "${VE_DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.*")
    endif()
    if(_dlss_lib AND EXISTS "${VE_DLSS_SDK_DIR}/include/nvsdk_ngx_vk.h" AND (MSVC OR EXISTS "${_dlss_lib}"))
        target_include_directories(ve_engine SYSTEM PRIVATE "${VE_DLSS_SDK_DIR}/include")
        target_compile_definitions(ve_engine PRIVATE VE_HAS_DLSS)
        target_link_libraries(ve_engine PRIVATE "${_dlss_lib}" ${CMAKE_DL_LIBS})
        message(STATUS "DLSS: building with the SDK in ${VE_DLSS_SDK_DIR}")
        if(_dlss_runtime)
            file(COPY ${_dlss_runtime} DESTINATION "${VE_OUTPUT_DIR}") # NGX looks next to the executable
        else()
            message(STATUS "DLSS: no runtime library in the SDK (git lfs pull?); put it next to the executable")
        endif()
    else()
        message(WARNING "DLSS: VE_DLSS_SDK_DIR=${VE_DLSS_SDK_DIR} has no NGX headers / library for this platform; DLSS stays off")
    endif()
endif()

# Engine shaders; the include folder is exported for effects and games.
set(VE_ENGINE_SHADER_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/include CACHE INTERNAL "")
ve_compile_shaders(ve_engine SOURCES ${VE_ENGINE_SHADERS} INCLUDE_DIRS ${VE_ENGINE_SHADER_INCLUDE})

# vecook: the asset cooker as a command-line tool (engine/tools/vecook.cpp),
# built next to the game so its defaults find the game's assets and cache.
option(VE_BUILD_TOOLS "Build the engine's command-line tools (vecook)" ON)
if(VE_BUILD_TOOLS)
    add_executable(vecook ${CMAKE_CURRENT_SOURCE_DIR}/tools/vecook.cpp)
    target_link_libraries(vecook PRIVATE ve_engine)
    set_target_properties(vecook PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${VE_OUTPUT_DIR}>")
    ve_set_warnings(vecook)
endif()
