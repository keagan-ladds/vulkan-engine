# testbed - a lightweight app for checking engine features one at a time
# (testbed/README.md). Built like a game (cmake/Game.cmake).
file(GLOB_RECURSE TESTBED_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

add_executable(testbed ${TESTBED_SOURCES})
target_include_directories(testbed PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
# Tests of the sandbox's shipped content (physics.jeep_prefab) read its assets in place.
target_compile_definitions(testbed PRIVATE TB_SANDBOX_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/../sandbox/assets")
ve_setup_game(testbed
    ASSETS     ${CMAKE_CURRENT_SOURCE_DIR}/assets
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/testbed) # its own folder: not mixed with the savanna's assets
