# veditor and veplayer - the standalone editor for game projects, and the
# program that runs one (docs/29-game-projects.md).
#
# With MSVC both use the engine as a DLL (ve.dll, made here from the object
# files of the static libraries), so a project's code can be a DLL too, loaded
# and replaced while the editor runs. Other compilers link the engine
# statically: projects open and play, but their code isn't built.
set(VE_EDITOR_DIR ${CMAKE_BINARY_DIR}/veditor) # its own folder: no game's assets next to it

if(MSVC)
    add_executable(ve_filter_exports ${CMAKE_CURRENT_SOURCE_DIR}/tools/filter_exports.cpp)
    ve_set_warnings(ve_filter_exports)

    set(_ve_objects $<TARGET_OBJECTS:ve_engine> $<TARGET_OBJECTS:ve_effects> $<TARGET_OBJECTS:ve_thirdparty>)
    set(_ve_listed ${_ve_objects})
    if(TARGET SDL2-static)
        list(APPEND _ve_listed $<TARGET_OBJECTS:SDL2-static>) # (exported, and linked from its library)
    endif()
    add_library(ve_shared SHARED ${_ve_objects})
    set_target_properties(ve_shared PROPERTIES
        OUTPUT_NAME ve
        LINKER_LANGUAGE CXX
        RUNTIME_OUTPUT_DIRECTORY "$<1:${VE_EDITOR_DIR}>"
        ARCHIVE_OUTPUT_DIRECTORY "$<1:${VE_EDITOR_DIR}>"
        PDB_OUTPUT_DIRECTORY "$<1:${VE_EDITOR_DIR}>")
    # PRIVATE: whoever uses the DLL must not get the static libraries as well.
    target_link_libraries(ve_shared PRIVATE ve_engine ve_effects)
    foreach(_lib ve_engine ve_effects)
        target_include_directories(ve_shared SYSTEM INTERFACE $<TARGET_PROPERTY:${_lib},INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
        target_include_directories(ve_shared INTERFACE $<TARGET_PROPERTY:${_lib},INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(ve_shared INTERFACE $<TARGET_PROPERTY:${_lib},INTERFACE_COMPILE_DEFINITIONS>)
        target_compile_options(ve_shared INTERFACE $<TARGET_PROPERTY:${_lib},INTERFACE_COMPILE_OPTIONS>)
        target_compile_features(ve_shared INTERFACE $<TARGET_PROPERTY:${_lib},INTERFACE_COMPILE_FEATURES>)
    endforeach()

    # The export list, from the object files (tools/filter_exports.cpp).
    set(_ve_def ${CMAKE_CURRENT_BINARY_DIR}/ve_$<CONFIG>)
    file(GENERATE OUTPUT ${_ve_def}.objects.txt CONTENT "$<JOIN:${_ve_listed},\n>\n")
    add_custom_command(TARGET ve_shared PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E rm -f ${_ve_def}.all.def
        COMMAND ${CMAKE_COMMAND} -E __create_def ${_ve_def}.all.def ${_ve_def}.objects.txt
        COMMAND ve_filter_exports ${_ve_def}.all.def ${_ve_def}.def
        COMMENT "Listing ve.dll's exports" VERBATIM)
    add_dependencies(ve_shared ve_filter_exports)
    target_link_options(ve_shared PRIVATE /DEF:${_ve_def}.def /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO)
    set(_ve_engine_kind SHARED_ENGINE)
endif()

file(GLOB VEDITOR_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_executable(veditor ${VEDITOR_SOURCES})
target_include_directories(veditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
ve_setup_game(veditor OUTPUT_DIR ${VE_EDITOR_DIR} ${_ve_engine_kind})
if(WIN32)
    target_link_libraries(veditor PRIVATE ole32 uuid)
endif()
if(TARGET ve_worldbuilder) # the World Builder window
    if(_ve_engine_kind) # (its object files: the libraries would bring a second, static engine)
        target_sources(veditor PRIVATE $<TARGET_OBJECTS:ve_worldgen> $<TARGET_OBJECTS:ve_worldbuilder>)
        target_include_directories(veditor PRIVATE $<TARGET_PROPERTY:ve_worldgen,INTERFACE_INCLUDE_DIRECTORIES> $<TARGET_PROPERTY:ve_worldbuilder,INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(veditor PRIVATE VE_WORLD_BUILDER)
    else()
        target_link_libraries(veditor PRIVATE ve_worldbuilder)
    endif()
endif()

add_executable(veplayer ${CMAKE_CURRENT_SOURCE_DIR}/player/main.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/CodeBuild.cpp)
target_include_directories(veplayer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
ve_setup_game(veplayer OUTPUT_DIR ${VE_EDITOR_DIR} ${_ve_engine_kind})
add_dependencies(veditor veplayer) # (Play starts it)

if(MSVC)
    # How the editor builds a project's code: against this engine build.
    get_filename_component(_ve_vulkan "${Vulkan_INCLUDE_DIR}" DIRECTORY)
    foreach(_t veditor veplayer)
        target_compile_definitions(${_t} PRIVATE
            VE_SDK_BUILD_DIR="${CMAKE_BINARY_DIR}" VE_SDK_CONFIG="$<CONFIG>"
            VE_SDK_PROGRAM_DIR="${VE_EDITOR_DIR}" VE_SDK_VULKAN="${_ve_vulkan}")
    endforeach()
endif()

# DLSS looks for its library next to the program (engine/CMakeLists.txt put it in bin/).
file(GLOB _ve_dlss ${VE_OUTPUT_DIR}/nvngx_*.dll)
if(_ve_dlss)
    file(COPY ${_ve_dlss} DESTINATION ${VE_EDITOR_DIR})
endif()
