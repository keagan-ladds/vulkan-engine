// vfxeditor - the effect editor: a window of its own for a project's effect
// files (docs/31-effect-files.md). The editor starts it for an effect that is
// opened there; by itself:
//
//   vfxeditor                                       choose a project
//   vfxeditor <folder | game.veproject> [effect]    open one of its effects, "effects/fire.effect"
//
// One for each project: started again, it opens the effect in the window that is there.

#include "EffectEditorTest.hpp"
#include "EffectWindow.hpp"
#include "OneWindow.hpp"
#include "Projects.hpp"
#include "Settings.hpp"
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

void runProject(ve::GameProject project, const std::string& effect)
{
    using namespace veditor;
    OneWindow claim(project.generated() / "effect-editor");
    if (!claim.first()) return claim.pass(effect);
    rememberProject(project.folder);
    ve::setFaultSourceFolder(project.folder);

    project.effects = true; // (a project that plays without them can still make some)
    auto* viewport = new Viewport; // (the window's, once there is one)
    ve::EngineConfig config = project.config();
    config.windowHost = viewport;
    auto engine = std::make_unique<ve::Engine>(config);
    vfx::addProjectEffects(engine->renderer(), project);
    auto window = std::make_unique<EffectWindow>(*engine, std::move(project), viewport, claim);
    if (ve::env::flag("VE_HEADLESS")) window->setAttribute(Qt::WA_DontShowOnScreen);
    window->restoreLayout();
    window->show();
    if (!effect.empty()) window->open(effect);
    if (ve::env::get("VEDITOR_AUTOTEST")) startEffectEditorTest(*window);

    std::exception_ptr failed; // (an exception must not pass through Qt's event loop)
    QTimer frames;
    QObject::connect(&frames, &QTimer::timeout, &frames, [&] {
        try {
            if (window->frame()) return;
        } catch (...) {
            failed = std::current_exception();
        }
        frames.stop();
        QApplication::exit();
    });
    frames.start(0);
    QApplication::exec();
    if (failed) std::rethrow_exception(failed);

    window->saveLayout();
    window->release();
    engine->finish();
    engine.reset(); // (it draws into the window, which is still there)
}

} // namespace

int main(int argc, char** argv)
{
    try {
        QApplication app(argc, argv);
        QApplication::setApplicationName("vfxeditor");
        QApplication::setQuitOnLastWindowClosed(false); // (the engine's loop ends the program)
        veditor::applyTheme(app);
        try {
            std::string error;
            std::optional<ve::GameProject> project;
            if (argc > 1) project = ve::GameProject::open(argv[1], &error);
            if (!project)
                if (const auto folder = veditor::chooseProject(error.empty() ? QString() : QString::fromStdString("Can't open the project: " + error))) project = ve::GameProject::open(*folder, &error);
            if (project) runProject(std::move(*project), argc > 2 ? argv[2] : "");
        } catch (const std::exception& e) {
            std::cerr << "Fatal error: " << e.what() << '\n';
            if (!ve::env::flag("VE_HEADLESS")) QMessageBox::critical(nullptr, "The effect editor has to close", e.what());
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
    return ve::env::get("VEDITOR_AUTOTEST") ? veditor::effectEditorTestResult() : EXIT_SUCCESS;
}
