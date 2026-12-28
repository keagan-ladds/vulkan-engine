# =============================================================================
# Uses the glslc path cached by find_package(Vulkan) rather than the
# Vulkan::glslc imported target: imported targets are only visible in the
# directory that created them, and games call this from their own directory.
#
# ve_compile_shaders(<target>
#     SOURCES      <glsl files...>        (.vert .frag .comp .tesc .tese)
#     INCLUDE_DIRS <dirs...>              (searched by #include "...")
# )
#
# Compiles each GLSL file to <bin>/shaders/<filename>.spv (e.g. standard.frag
# -> standard.frag.spv) and makes <target> depend on the results. Shader file
# names must therefore be unique across the engine, effects and game.
#
# glslc writes a depfile (-MD) listing every #included file, so editing
# ve.glsl correctly rebuilds every shader that includes it. Next to each .spv
# go <name>.spv.cmd (the command) and <name>.spv.d (the depfile), which the
# running app uses to recompile edited shaders (shader hot-reload).
#
# Ray-tracing variants: a shader whose source contains the marker comment
# `// @ve-ray-tracing` is compiled a second time with -DVE_RAY_TRACING to
# <filename>.rt.spv. On GPUs with hardware ray tracing the renderer loads that
# variant instead (Renderer::findShader); with VE_RAY_TRACING defined,
# ve_lighting.glsl traces the directional shadows (ve_raytracing.glsl).
#
# Light-visibility variants: likewise, `// @ve-light-visibility` compiles a
# shader with -DVE_LIGHT_VISIBILITY to <filename>.lv.spv (and, with the marker
# above as well, <filename>.lv.rt.spv): it reads the shadows and sky visibility
# LightVisibilityPass stored in place of computing them (ve_lighting.glsl).
#
# VE_SHADER_DEFINES (cache, a list such as "A;B=1") adds defines to every
# shader: perf experiments, see docs/12-perf-tests.md.
# =============================================================================
set(VE_SHADER_DEFINES "" CACHE STRING "Extra preprocessor defines for every shader (list; perf experiments, see docs/12-perf-tests.md)")

function(ve_compile_shaders TARGET)
    cmake_parse_arguments(ARG "" "" "SOURCES;INCLUDE_DIRS" ${ARGN})

    set(INCLUDE_FLAGS "")
    foreach(DIR ${ARG_INCLUDE_DIRS})
        list(APPEND INCLUDE_FLAGS "-I${DIR}")
    endforeach()

    set(EXTRA_DEFINES "")
    foreach(D IN LISTS VE_SHADER_DEFINES)
        list(APPEND EXTRA_DEFINES "-D${D}")
    endforeach()

    set(OUTPUTS "")
    foreach(SRC ${ARG_SOURCES})
        get_filename_component(SRC_ABS "${SRC}" ABSOLUTE)
        get_filename_component(NAME "${SRC}" NAME)
        set(OUT "${VE_SHADER_OUTPUT_DIR}/${NAME}.spv")
        # Stage macro so shared includes can expose stage-specific helpers
        # (e.g. ve.glsl's instancing functions use gl_InstanceIndex: vertex only).
        get_filename_component(EXT "${SRC}" LAST_EXT)
        set(STAGE_DEFINE "")
        if(EXT STREQUAL ".vert")
            set(STAGE_DEFINE "-DVE_VERTEX_STAGE")
        elseif(EXT STREQUAL ".frag")
            set(STAGE_DEFINE "-DVE_FRAGMENT_STAGE")
        elseif(EXT STREQUAL ".comp")
            set(STAGE_DEFINE "-DVE_COMPUTE_STAGE")
        elseif(EXT STREQUAL ".tesc" OR EXT STREQUAL ".tese")
            set(STAGE_DEFINE "-DVE_TESSELLATION_STAGE")
        endif()
        # Every shader once; marked ones (see the top) again with VE_RAY_TRACING.
        set(VARIANT_OUTS "${OUT}")
        set(VARIANT_DEFINES "-DVE_NO_VARIANT")
        file(READ "${SRC_ABS}" SRC_TEXT)
        string(FIND "${SRC_TEXT}" "@ve-ray-tracing" RT_MARKER)
        if(NOT RT_MARKER EQUAL -1)
            list(APPEND VARIANT_OUTS "${VE_SHADER_OUTPUT_DIR}/${NAME}.rt.spv")
            list(APPEND VARIANT_DEFINES "-DVE_RAY_TRACING")
        endif()
        string(FIND "${SRC_TEXT}" "@ve-light-visibility" LV_MARKER)
        if(NOT LV_MARKER EQUAL -1)
            list(APPEND VARIANT_OUTS "${VE_SHADER_OUTPUT_DIR}/${NAME}.lv.spv")
            list(APPEND VARIANT_DEFINES "-DVE_LIGHT_VISIBILITY")
            if(NOT RT_MARKER EQUAL -1)
                list(APPEND VARIANT_OUTS "${VE_SHADER_OUTPUT_DIR}/${NAME}.lv.rt.spv")
                list(APPEND VARIANT_DEFINES "-DVE_LIGHT_VISIBILITY -DVE_RAY_TRACING")
            endif()
        endif()
        list(LENGTH VARIANT_OUTS VARIANT_COUNT)
        math(EXPR VARIANT_LAST "${VARIANT_COUNT} - 1")
        foreach(V RANGE ${VARIANT_LAST})
            list(GET VARIANT_OUTS ${V} VOUT)
            list(GET VARIANT_DEFINES ${V} VDEFINE)
            separate_arguments(VDEFINE)
            get_filename_component(VNAME "${VOUT}" NAME)
            # The same command, one argument per line, for shader hot-reload
            # (engine/src/ve/render/ShaderHotReload.hpp).
            set(CMD_ARGS "${Vulkan_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -O -g ${STAGE_DEFINE} ${VDEFINE} ${EXTRA_DEFINES} ${INCLUDE_FLAGS}
                         -MD -MF "${VOUT}.d" "${SRC_ABS}" -o "${VOUT}")
            list(JOIN CMD_ARGS "\n" CMD_TEXT)
            file(CONFIGURE OUTPUT "${VOUT}.cmd" CONTENT "${CMD_TEXT}\n" @ONLY)
            add_custom_command(
                OUTPUT  "${VOUT}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${VE_SHADER_OUTPUT_DIR}"
                COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -g ${STAGE_DEFINE} ${VDEFINE} ${EXTRA_DEFINES} ${INCLUDE_FLAGS}
                        -MD -MF "${VOUT}.d" "${SRC_ABS}" -o "${VOUT}"
                DEPENDS "${SRC_ABS}"
                DEPFILE "${VOUT}.d"
                COMMENT "glslc ${VNAME}"
                VERBATIM)
            list(APPEND OUTPUTS "${VOUT}")
        endforeach()
    endforeach()

    # Recorded so the package export (cmake/Package.cmake) knows which .spv
    # files belong to the engine and the effects.
    set_property(GLOBAL APPEND PROPERTY VE_SHADER_OUTPUTS_${TARGET} ${OUTPUTS})

    add_custom_target(${TARGET}_shaders DEPENDS ${OUTPUTS})
    add_dependencies(${TARGET} ${TARGET}_shaders)
endfunction()
