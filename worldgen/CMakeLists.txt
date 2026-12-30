# ve_worldgen and veworld - the world builder: turns a described (or painted) layout into the
# base terrain of a big world (docs/28-world-builder.md). ve_worldbuilder is the
# working part of its panel in the editor. Tools only: games need none of them.
file(GLOB_RECURSE VE_WORLDGEN_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

add_library(ve_worldgen STATIC ${VE_WORLDGEN_SOURCES})
target_include_directories(ve_worldgen PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ve_worldgen PUBLIC ve_engine)
ve_set_warnings(ve_worldgen)
if(NOT MSVC)
    target_compile_options(ve_worldgen PRIVATE $<$<CONFIG:Debug>:-O2>) # millions of cells: too slow to test unoptimised
endif()

# The editor's World Builder, without its panel (section 11): unlike ve_worldgen it uses the scene, the world and the editor.
add_library(ve_worldbuilder STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/editor/ve/worldbuilder/WorldMap.cpp)
target_include_directories(ve_worldbuilder PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/editor)
target_compile_definitions(ve_worldbuilder INTERFACE VE_WORLD_BUILDER)
target_link_libraries(ve_worldbuilder PUBLIC ve_worldgen ve_editor)
ve_set_warnings(ve_worldbuilder)

add_executable(veworld ${CMAKE_CURRENT_SOURCE_DIR}/tools/veworld.cpp)
target_link_libraries(veworld PRIVATE ve_worldgen)
set_target_properties(veworld PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${VE_OUTPUT_DIR}>")
ve_set_warnings(veworld)
