#include "ProjectEditor.hpp"

#include "AutoTest.hpp"
#include "Session.hpp"
#include "Settings.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Fault.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>
#ifdef VE_WORLD_BUILDER
#include <ve/worldbuilder/WorldBuilder.hpp>
#endif

namespace veditor {

std::optional<std::filesystem::path> runProject(ve::GameProject project)
{
    rememberProject(project.folder);
    ve::setFaultSourceFolder(project.folder);
    ve::EngineConfig config = project.config();
    config.width = 1600; // (the editor's window, not the game's)
    config.height = 900;
    config.windowMode = ve::WindowMode::Windowed;
    config.enableEditor = true;
    ve::Engine engine(config);
    vfx::addProjectEffects(engine.renderer(), project);

    Session session(std::move(project), engine);
#ifdef VE_WORLD_BUILDER
    ve::worldbuilder::install(engine); // (View > World Builder)
#endif
    startAutoTest(engine, session);
    engine.run();
    session.close();
    return session.next;
}

} // namespace veditor
