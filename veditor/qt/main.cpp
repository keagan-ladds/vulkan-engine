// veditor - the editor as a native desktop program (docs/29-game-projects.md).
//
//   veditor                          choose a project: new, open, recent
//   veditor <folder | game.veproject>  open it
//   veditor --new <folder> [name]    make a project without opening it
//   veditor --mcp [on | off]         whether AI agents may work the editor (docs/33-ai-agents.md)
//   veditor --package <folder> [out]  make the game to give away (default <folder>/builds/<name>)
//
// One project per process: the asset folders are fixed when the Engine starts, so
// opening another one starts the program again. Qt owns the window and the main
// loop, and runs the engine a frame at a time (Shell::frame).

#include "AgentServer.hpp"
#include "AgentTest.hpp"
#include "AutoTest.hpp"
#include "CommandLine.hpp"
#include "EffectTest.hpp"
#include "PanelTest.hpp"
#include "Projects.hpp"
#include "Session.hpp"
#include "Settings.hpp"
#include "Shell.hpp"
#include "Theme.hpp"
#include "Viewport.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Fault.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>

#include <QApplication>
#include <QMessageBox>
#include <QTimer>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

namespace fs = std::filesystem;

bool effectTest() { return ve::env::get("VEDITOR_AUTOTEST").value_or("") == "effects"; }
bool panelTest() { return ve::env::get("VEDITOR_AUTOTEST").value_or("") == "panels"; }

/// Runs the editor on a project until it's closed.
/// @return another project to open next
std::optional<fs::path> runProject(ve::GameProject project)
{
    using namespace veditor;
    rememberProject(project.folder);
    ve::setFaultSourceFolder(project.folder);

    auto* viewport = new Viewport; // (the shell's, once there is one)
    ve::EngineConfig config = project.config();
    config.windowHost = viewport;
    auto engine = std::make_unique<ve::Engine>(config);
    if (!ve::Editor::install(*engine)) throw std::runtime_error("the editor needs a graphics card");
    vfx::addProjectEffects(engine->renderer(), project);

    std::unique_ptr<Shell> shell;
    ve::EditorHost host;
    host.askUnsaved = [&shell](const std::vector<std::string>& what) { return askUnsaved(*shell, what); };
    host.askScenePath = [&shell](const std::string& suggested) { return askScenePath(*shell, suggested); };
    auto session = std::make_unique<Session>(std::move(project), *engine, std::move(host));
    shell = std::make_unique<Shell>(*engine, *session, viewport);
    addBuiltins(*shell);
    if (ve::env::flag("VE_HEADLESS")) shell->setAttribute(Qt::WA_DontShowOnScreen);
    shell->restoreLayout();
    shell->show();
    auto agents = std::make_unique<AgentServer>(*shell);
    addAgentTools(*agents, *shell);
    if (agentTest()) startAgentTest(*agents, *shell);
    else if (panelTest()) startPanelTest(*shell);
    else if (effectTest()) startEffectTest(*shell);
    else startAutoTest(*engine, *session);
    if (!agentTest()) agents->start();

    std::exception_ptr failed; // (an exception must not pass through Qt's event loop)
    QTimer frames;
    QObject::connect(&frames, &QTimer::timeout, &frames, [&] {
        try {
            if (shell->frame()) return;
        } catch (...) {
            failed = std::current_exception();
        }
        frames.stop();
        QApplication::exit();
    });
    frames.start(0);
    QApplication::exec();
    if (failed) std::rethrow_exception(failed);

    agents.reset(); // (its pictures and videos use the engine)
    engine->finish();
    shell->saveLayout();
    session->close();
    const auto next = session->next;
    // The engine draws into the shell's window, and the panels use the engine.
    shell->closePanels();
    session.reset();
    engine.reset();
    return next;
}

} // namespace

int main(int argc, char** argv)
{
    try {
        if (const auto code = veditor::runCommand(argc, argv)) return *code;
        QApplication app(argc, argv);
        QApplication::setApplicationName("veditor");
        QApplication::setQuitOnLastWindowClosed(false); // (the engine's loop ends the program)
        veditor::applyTheme(app);
        try {
            std::optional<fs::path> next;
            if (argc <= 1) {
                next = veditor::chooseProject({});
            } else {
                std::string error;
                if (auto project = ve::GameProject::open(argv[1], &error)) next = runProject(std::move(*project));
                else if (ve::env::flag("VEDITOR_MCP_OWNED")) throw std::runtime_error("can't open the project: " + error); // (nobody would see the start window)
                else next = veditor::chooseProject(QString::fromStdString("Can't open the project: " + error));
            }
            if (next && !veditor::startAgain(argv[0], *next)) throw std::runtime_error("can't start the editor again for " + next->string());
        } catch (const std::exception& e) {
            std::cerr << "Fatal error: " << e.what() << '\n';
            if (!ve::env::flag("VE_HEADLESS")) QMessageBox::critical(nullptr, "The editor has to close", e.what());
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
    if (effectTest()) return veditor::effectTestResult();
    return veditor::agentTest() ? veditor::agentTestResult() : panelTest() ? veditor::panelTestResult() : veditor::autoTestResult();
}
