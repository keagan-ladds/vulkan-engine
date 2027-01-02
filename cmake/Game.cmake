# =============================================================================
# Helpers for games built on the engine.
#
# ve_setup_game(<target>
#     [ASSETS  <dir>]          folder copied to <build>/bin/assets on every build
#     [SHADERS <files...>]     GLSL files compiled to <build>/bin/shaders/<name>.spv
#     [NO_EFFECTS]             don't link ve_effects (sky, fog, particles...)
#     [OUTPUT_DIR <dir>]       the game's own folder for the executable, assets/
#                              and a copy of shaders/ (default <build>/bin, shared
#                              by every game in the build)
#     [SHARED_ENGINE]          use the engine as a DLL (ve_shared, veditor/CMakeLists.txt)
#                              instead of linking it in: the editor's programs only
# )
#
# Links the engine, puts the executable in <build>/bin next to the engine's
# shaders, compiles the game's shaders with access to ve.glsl / vfx.glsl,
# and copies the assets. Example (see templates/game/CMakeLists.txt):
#
#   add_executable(mygame src/main.cpp)
#   ve_setup_game(mygame ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets SHADERS ${MY_SHADERS})
#
# Note: shaders are found by file name, so a game's shader names must not
# clash with the engine's (standard.vert, sky.frag, ...). Prefix them if unsure.
# =============================================================================

# This folder (for files games pick up from the engine, e.g. the Windows manifest).
set(VE_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "vulkan-engine's cmake/ folder")

# Warning flags for first-party targets (third-party code is compiled with -w).
function(ve_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
        # A local hiding another local: MSVC's /W4 reports it (C4456), so check it here too.
        target_compile_options(${target} PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wshadow=local> $<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wshadow-uncaptured-local>)
    endif()
endfunction()

function(ve_setup_game TARGET)
    cmake_parse_arguments(ARG "NO_EFFECTS;SHARED_ENGINE" "ASSETS;OUTPUT_DIR" "SHADERS" ${ARGN})
    # Where the executable, its assets/ and shaders/ go: VE_OUTPUT_DIR (shared
    # by every game in the build) unless OUTPUT_DIR gives the game its own folder.
    set(_ve_out "${VE_OUTPUT_DIR}")
    if(ARG_OUTPUT_DIR)
        set(_ve_out "${ARG_OUTPUT_DIR}")
    endif()

    # Prebuilt engine (find_package(VulkanEngine)): imported ve:: targets, and
    # the engine's compiled shaders copied next to the game's.
    if(TARGET ve::ve_engine)
        target_link_libraries(${TARGET} PRIVATE ve::ve_engine)
        set(_ve_spv ${VE_PREBUILT_ENGINE_SHADERS})
        if(NOT ARG_NO_EFFECTS)
            target_link_libraries(${TARGET} PRIVATE ve::ve_effects)
            list(APPEND _ve_spv ${VE_PREBUILT_EFFECTS_SHADERS})
        endif()
        # An installed package also brings vecook: next to the game, like a source build.
        set(_ve_tools "")
        if(VE_PREBUILT_VECOOK AND EXISTS "${VE_PREBUILT_VECOOK}")
            set(_ve_tools COMMAND ${CMAKE_COMMAND} -E copy_if_different ${VE_PREBUILT_VECOOK} ${VE_OUTPUT_DIR})
        endif()
        # ... and the null GPU for dedicated servers (driver + loader manifest).
        if(VE_PREBUILT_NULL_GPU)
            list(APPEND _ve_tools COMMAND ${CMAKE_COMMAND} -E copy_if_different ${VE_PREBUILT_NULL_GPU} ${VE_OUTPUT_DIR})
        endif()
        add_custom_target(${TARGET}_engine_shaders
            COMMAND ${CMAKE_COMMAND} -E make_directory ${VE_SHADER_OUTPUT_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_ve_spv} ${VE_SHADER_OUTPUT_DIR}
            ${_ve_tools}
            COMMENT "Copying prebuilt engine shaders"
            VERBATIM)
        add_dependencies(${TARGET} ${TARGET}_engine_shaders)
    elseif(ARG_SHARED_ENGINE)
        target_link_libraries(${TARGET} PRIVATE ve_shared Vulkan::Vulkan)
    else()
        target_link_libraries(${TARGET} PRIVATE ve_engine)
        if(NOT ARG_NO_EFFECTS)
            target_link_libraries(${TARGET} PRIVATE ve_effects)
        endif()
    endif()
    ve_set_warnings(${TARGET})
    # $<1:...> stops multi-config generators (Visual Studio) adding Debug/ Release/.
    set_target_properties(${TARGET} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${_ve_out}>")
    if(ARG_OUTPUT_DIR)
        # Its own folder: every compiled shader (engine, effects, games) next to it too, and the null GPU
        # (dedicated servers) when it's built here. A target of its own that runs on every build, after the
        # shaders compile (as a post-build step it ran only when the game relinked, so a change to shaders
        # alone never reached the game's copy). One for each folder: programs that share one (veditor,
        # vfxeditor, veplayer) would copy the same files at the same time, which fails on Windows.
        file(RELATIVE_PATH _ve_copy "${CMAKE_BINARY_DIR}" "${_ve_out}")
        string(MAKE_C_IDENTIFIER "ve_copy_shaders_${_ve_copy}" _ve_copy)
        if(NOT TARGET ${_ve_copy})
            set(_ve_null "")
            if(TARGET ve_null_vulkan)
                set(_ve_null COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:ve_null_vulkan> ${VE_NULL_GPU_MANIFEST} ${_ve_out})
            endif()
            add_custom_target(${_ve_copy}
                COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${VE_SHADER_OUTPUT_DIR} ${_ve_out}/shaders
                ${_ve_null}
                COMMENT "Copying shaders to ${_ve_out}")
            if(TARGET ve_null_vulkan)
                add_dependencies(${_ve_copy} ve_null_vulkan)
            endif()
        endif()
        foreach(_ve_shader_target ve_engine_shaders ve_effects_shaders ve_editor_shaders ${TARGET}_engine_shaders)
            if(TARGET ${_ve_shader_target})
                add_dependencies(${_ve_copy} ${_ve_shader_target})
            endif()
        endforeach()
        add_dependencies(${TARGET} ${_ve_copy})
    endif()

    if(WIN32)
        # UTF-8 as the process code page (see cmake/windows/ve.manifest).
        if(MSVC)
            target_sources(${TARGET} PRIVATE ${VE_CMAKE_DIR}/windows/ve.manifest)
        else()
            target_sources(${TARGET} PRIVATE ${VE_CMAKE_DIR}/windows/ve.rc)
        endif()
        # MinGW: link its C++ runtime (libstdc++, libgcc, winpthread) into the
        # executable, so it runs without MinGW's DLLs next to it.
        if(MINGW)
            target_link_options(${TARGET} PRIVATE -static)
        endif()
        # A shared SDL2 (vcpkg, a development package) must sit next to the
        # executable. The SDL2 built from source is static: then there's nothing to copy.
        add_custom_command(TARGET ${TARGET} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:${TARGET}>>,copy_if_different,true>
                    $<TARGET_RUNTIME_DLLS:${TARGET}> $<TARGET_FILE_DIR:${TARGET}>
            COMMAND_EXPAND_LISTS)
    endif()

    if(ARG_SHADERS)
        ve_compile_shaders(${TARGET} SOURCES ${ARG_SHADERS}
            INCLUDE_DIRS ${VE_ENGINE_SHADER_INCLUDE} ${VE_EFFECTS_SHADER_INCLUDE})
        if(ARG_OUTPUT_DIR)
            add_dependencies(${_ve_copy} ${TARGET}_shaders)
        endif()
    endif()

    if(ARG_ASSETS)
        get_filename_component(ASSET_DIR "${ARG_ASSETS}" ABSOLUTE)
        # Lets the engine (editor) read and save assets in the source folder,
        # not the copy in bin/ that the next build would overwrite.
        file(GENERATE OUTPUT ${_ve_out}/ve-source-assets.txt CONTENT "${ASSET_DIR}")
        add_custom_target(${TARGET}_assets
            COMMAND ${CMAKE_COMMAND} -E make_directory ${_ve_out}/assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${ASSET_DIR} ${_ve_out}/assets
            COMMENT "Copying ${TARGET} assets")
        add_dependencies(${TARGET} ${TARGET}_assets)
    endif()
endfunction()
