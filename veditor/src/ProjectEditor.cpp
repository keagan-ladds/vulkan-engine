#include "ProjectEditor.hpp"

#include "AutoTest.hpp"
#include "Session.hpp"
#include "Settings.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Fault.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>

namespace veditor {

std::optional<std::filesystem::path> runProject(ve::GameProject project)
{
    rememberProject(project.folder);
    ve::setFaultSourceFolder(project.folder);
    ve::EngineConfig config = project.config();
    config.width = 1600; // (the editor's window, not the game's)
    config.height = 900;
    config.enableEditor = true;
    ve::Engine engine(config);
    if (project.effects) vfx::addDefaultEffects(engine.renderer());
    else vfx::registerTypes(); // (scenes may hold its components either way)

    Session session(std::move(project), engine);
    startAutoTest(engine, session);
    engine.run();
    session.close();
    return session.next;
}

} // namespace veditor
