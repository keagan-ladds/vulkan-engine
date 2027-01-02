# veditor - the editor as a native desktop program, with Qt 6 - and vfxeditor,
# the effect editor (../vfx), which shares its widgets. Built when Qt
# is found: on CMAKE_PREFIX_PATH, or where its installer puts it on Windows
# (C:/Qt/<version>/msvc*_64). Neither the engine nor a game uses Qt.
if(MSVC)
    file(GLOB _qt_installed LIST_DIRECTORIES true C:/Qt/6.*/msvc*_64)
    list(SORT _qt_installed COMPARE NATURAL ORDER DESCENDING)
endif()
find_package(Qt6 6.5 QUIET COMPONENTS Core Gui Widgets Network Svg HINTS ${_qt_installed})
if(NOT Qt6_FOUND)
    message(STATUS "Qt 6 not found: the editors, veditor and vfxeditor, aren't built (docs/29-game-projects.md)")
    return()
endif()

list(APPEND CMAKE_PREFIX_PATH "${Qt6_DIR}/../../..") # (for the docking library's own search)

# Dockable panels: Qt Advanced Docking System (LGPL 2.1, a DLL of its own).
set(BUILD_EXAMPLES OFF)
set(BUILD_STATIC OFF)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW) # (its options take these variables)
set(QT_VERSION_MAJOR 6)
FetchContent_Declare(qtads
    URL https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/archive/refs/tags/v5.1.1.tar.gz
    URL_HASH SHA256=9ce947acbb1984946f9145c976e42e6984f99b98fb414dd7354a290af6d4ff04
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
FetchContent_MakeAvailable(qtads)
set(_ads qtadvanceddocking-qt6)

# The project part (sessions, code builds, packaging) is ../src, without Qt; the window is this folder's.
file(GLOB _project CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)
file(GLOB _sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
add_executable(veditor ${_sources} ${_project})
set_target_properties(veditor PROPERTIES WIN32_EXECUTABLE TRUE AUTOMOC ON)
target_include_directories(veditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_definitions(veditor PRIVATE QT_NO_KEYWORDS) # ("emit", "slots" are names in the engine)
target_link_libraries(veditor PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Svg ${_ads})
ve_editor_program(veditor)

# The effect editor: no scene editor in it (ve_editor), only the widgets for values and the project part it needs.
set(_vfx ${CMAKE_CURRENT_SOURCE_DIR}/../vfx)
file(GLOB _vfx_sources CONFIGURE_DEPENDS ${_vfx}/*.cpp ${_vfx}/*.hpp)
set(_shared CurveFields Fields Form Picker Projects Theme Viewport)
list(TRANSFORM _shared PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM _shared APPEND .cpp)
add_executable(vfxeditor ${_vfx_sources} ${_shared} ${CMAKE_CURRENT_SOURCE_DIR}/../src/CodeBuild.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/Settings.cpp)
set_target_properties(vfxeditor PROPERTIES WIN32_EXECUTABLE TRUE AUTOMOC ON)
target_include_directories(vfxeditor PRIVATE ${_vfx} ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_definitions(vfxeditor PRIVATE QT_NO_KEYWORDS)
target_link_libraries(vfxeditor PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg)
ve_setup_game(vfxeditor OUTPUT_DIR ${VE_EDITOR_DIR} ${_ve_engine_kind})

if(WIN32) # (Qt's DLLs are copied by ve_setup_game; its window plugin is found in platforms/)
    add_custom_command(TARGET vfxeditor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${VE_EDITOR_DIR}/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::QWindowsIntegrationPlugin> ${VE_EDITOR_DIR}/platforms
        VERBATIM)
endif()

# The effects that new ones can start from (EffectDocument.hpp, effectExamples).
file(GLOB _examples CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../effects/examples/effects/*.effect)
add_custom_command(TARGET vfxeditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${VE_EDITOR_DIR}/examples/effects
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_examples} ${VE_EDITOR_DIR}/examples/effects
    VERBATIM)
