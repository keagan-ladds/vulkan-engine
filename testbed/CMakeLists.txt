# testbed - a lightweight app for checking engine features one at a time
# (testbed/README.md). Built like a game (cmake/Game.cmake).
file(GLOB_RECURSE TESTBED_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

if(NOT TARGET ve_worldgen) # (VE_BUILD_WORLDGEN=OFF)
    list(FILTER TESTBED_SOURCES EXCLUDE REGEX "(Worldgen|WorldBuilder)Tests\\.cpp$")
endif()

add_executable(testbed ${TESTBED_SOURCES})
target_link_libraries(testbed PRIVATE ve_editor)
if(TARGET ve_worldgen)
    target_link_libraries(testbed PRIVATE ve_worldbuilder)
endif()
target_include_directories(testbed PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
ve_setup_game(testbed
    ASSETS     ${CMAKE_CURRENT_SOURCE_DIR}/assets
    SHADERS    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/testbed_effect_lift.comp
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/testbed) # its own folder, with its own assets
