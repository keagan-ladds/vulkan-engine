# ve_editor - the scene editor's working part: selection, undo, scene files, the gizmo and
# tools in the view, asset files (docs/05-editor.md). A program that edits links it and calls
# ve::Editor::install(engine); neither the engine nor a finished game contains it.
# Its native window is veditor/qt.
file(GLOB_RECURSE VE_EDITOR_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(ve_editor STATIC EXCLUDE_FROM_ALL ${VE_EDITOR_SOURCES}) # (built for the programs that use it)
target_include_directories(ve_editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ve_editor PUBLIC ve_engine)
ve_set_warnings(ve_editor)
ve_compile_shaders(ve_editor
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/shaders/editor_pick.vert ${CMAKE_CURRENT_SOURCE_DIR}/shaders/editor_pick.frag
    INCLUDE_DIRS ${VE_ENGINE_SHADER_INCLUDE})
