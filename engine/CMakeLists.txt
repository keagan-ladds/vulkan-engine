# ve_engine - the core engine library.
file(GLOB_RECURSE VE_ENGINE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB VE_ENGINE_SHADERS CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.frag
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.comp
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.tesc
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.tese)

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
    target_link_libraries(ve_engine PRIVATE dbghelp dxgi) # function names and lines of a crash (core/Fault.cpp); the display's HDR (core/HdrDisplay.cpp)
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
if(MSVC AND VE_BUILD_EDITOR)
    # Debug information for ve.dll (veditor/): crash reports and stepping into the engine. Doesn't
    # change the code; programs that link the engine statically leave it out.
    target_compile_options(ve_engine PRIVATE $<$<CONFIG:Release>:/Z7>)
endif()

# NVIDIA DLSS Super Resolution, Ray Reconstruction and Frame Generation (optional; ve/render/Dlss.hpp). Point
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
        file(GLOB _dlss_runtime "${VE_DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlss.dll" "${VE_DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlssd.dll" "${VE_DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlssg.dll")
    elseif(UNIX AND NOT APPLE)
        set(_dlss_lib "${VE_DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a")
        file(GLOB _dlss_runtime "${VE_DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.*" "${VE_DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlssd.so.*" "${VE_DLSS_SDK_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlssg.so.*")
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

# AMD FSR upscaling (optional; ve/render/Fsr.hpp). Point VE_FSR_SDK_DIR at a
# checkout of github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK (AMD FSR SDK
# 2.x: Kits/FidelityFX/..., or FidelityFX SDK 1.1: ffx-api/...): the engine
# compiles against its API headers and, on Windows, copies AMD's signed
# runtime DLLs next to the game, where they're loaded at runtime. Nothing is
# linked: without the runtime FSR reports unavailable and the renderer falls
# back to temporal upscaling.
set(VE_FSR_SDK_DIR "" CACHE PATH "AMD FSR / FidelityFX SDK to build FSR support against; empty = off")
if(VE_FSR_SDK_DIR)
    set(_fsr_includes "")
    set(_fsr_runtime "")
    if(EXISTS "${VE_FSR_SDK_DIR}/Kits/FidelityFX/api/include/ffx_api.h")           # AMD FSR SDK 2.x
        set(_fsr_includes "${VE_FSR_SDK_DIR}/Kits/FidelityFX/api/include" "${VE_FSR_SDK_DIR}/Kits/FidelityFX/upscalers/include")
        file(GLOB _fsr_runtime "${VE_FSR_SDK_DIR}/Kits/FidelityFX/signedbin/amd_fidelityfx_loader_vk.dll"
                               "${VE_FSR_SDK_DIR}/Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll")
    elseif(EXISTS "${VE_FSR_SDK_DIR}/ffx-api/include/ffx_api/ffx_api.h")           # FidelityFX SDK 1.1
        set(_fsr_includes "${VE_FSR_SDK_DIR}/ffx-api/include/ffx_api")
        file(GLOB _fsr_runtime "${VE_FSR_SDK_DIR}/PrebuiltSignedDLL/amd_fidelityfx_vk.dll")
    endif()
    if(_fsr_includes)
        target_include_directories(ve_engine SYSTEM PRIVATE ${_fsr_includes})
        target_compile_definitions(ve_engine PRIVATE VE_HAS_FSR)
        target_link_libraries(ve_engine PRIVATE ${CMAKE_DL_LIBS})
        message(STATUS "FSR: building with the SDK in ${VE_FSR_SDK_DIR}")
        if(WIN32 AND _fsr_runtime)
            file(COPY ${_fsr_runtime} DESTINATION "${VE_OUTPUT_DIR}")
        elseif(WIN32)
            message(STATUS "FSR: no signed runtime DLLs in the SDK; put them next to the executable")
        endif()
    else()
        message(WARNING "FSR: VE_FSR_SDK_DIR=${VE_FSR_SDK_DIR} has no FSR API headers; FSR stays off")
    endif()
endif()

# Intel XeSS Super Resolution (optional; ve/render/Xess.hpp). Point
# VE_XESS_SDK_DIR at a checkout of github.com/intel/xess (inc/, bin/): the
# engine compiles against its headers and, on Windows, copies libxess.dll next
# to the game, where it's loaded at runtime (nothing is linked).
set(VE_XESS_SDK_DIR "" CACHE PATH "Intel XeSS SDK (github.com/intel/xess) to build XeSS support against; empty = off")
if(VE_XESS_SDK_DIR)
    if(EXISTS "${VE_XESS_SDK_DIR}/inc/xess/xess_vk.h")
        target_include_directories(ve_engine SYSTEM PRIVATE "${VE_XESS_SDK_DIR}/inc")
        target_compile_definitions(ve_engine PRIVATE VE_HAS_XESS)
        target_link_libraries(ve_engine PRIVATE ${CMAKE_DL_LIBS})
        message(STATUS "XeSS: building with the SDK in ${VE_XESS_SDK_DIR}")
        if(WIN32 AND EXISTS "${VE_XESS_SDK_DIR}/bin/libxess.dll")
            file(COPY "${VE_XESS_SDK_DIR}/bin/libxess.dll" DESTINATION "${VE_OUTPUT_DIR}")
        endif()
    else()
        message(WARNING "XeSS: VE_XESS_SDK_DIR=${VE_XESS_SDK_DIR} has no inc/xess/xess_vk.h; XeSS stays off")
    endif()
endif()

# The null GPU (engine/nullgpu/NullVulkanDriver.cpp): a Vulkan driver with
# nothing behind it, which dedicated servers load instead of the system's
# (EngineConfig::server, VE_NULL_GPU=1). It goes next to every game with its
# loader manifest, ve_null_vulkan.json. Vulkan headers only: it is what the
# loader calls, so it doesn't link the loader.
add_library(ve_null_vulkan SHARED ${CMAKE_CURRENT_SOURCE_DIR}/nullgpu/NullVulkanDriver.cpp)
target_include_directories(ve_null_vulkan SYSTEM PRIVATE ${Vulkan_INCLUDE_DIRS})
target_compile_features(ve_null_vulkan PRIVATE cxx_std_20)
set_target_properties(ve_null_vulkan PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "$<1:${VE_OUTPUT_DIR}>"
    RUNTIME_OUTPUT_DIRECTORY "$<1:${VE_OUTPUT_DIR}>"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
ve_set_warnings(ve_null_vulkan)
set(VE_NULL_GPU_MANIFEST "${VE_OUTPUT_DIR}/ve_null_vulkan.json" CACHE INTERNAL "The null GPU's Vulkan loader manifest")
file(GENERATE OUTPUT "${VE_NULL_GPU_MANIFEST}" CONTENT
"{
    \"file_format_version\": \"1.0.0\",
    \"ICD\": {
        \"library_path\": \"./$<TARGET_FILE_NAME:ve_null_vulkan>\",
        \"api_version\": \"1.3.0\"
    }
}
")
add_dependencies(ve_engine ve_null_vulkan) # (every game gets it)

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

    # ve_rendezvous: the NAT punch-through / relay server (ve/net/Rendezvous.hpp).
    add_executable(ve_rendezvous ${CMAKE_CURRENT_SOURCE_DIR}/tools/ve_rendezvous.cpp)
    target_link_libraries(ve_rendezvous PRIVATE ve_engine)
    set_target_properties(ve_rendezvous PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${VE_OUTPUT_DIR}>")
    ve_set_warnings(ve_rendezvous)
endif()
