// veplayer - runs a project's game (docs/29-game-projects.md): what the
// editor's Play starts, and a way to play or debug it without the editor.
//
//   veplayer <folder | game.veproject>
//     --scene <file>     start in this scene instead of the project's start scene
//     --module <dll>     the built code; without it veplayer builds the code first
//
// A crash leaves .ve/crashes/crash.json and crash.dmp in the project.

#include "CodeBuild.hpp"

#include <ve/app/GameApp.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Fault.hpp>
#include <ve/core/Log.hpp>
#include <vfx/Vfx.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char** argv)
{
    std::string path, scene, module;
    bool build = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--scene" && i + 1 < argc) {
            scene = argv[++i];
        } else if (a == "--module" && i + 1 < argc) {
            module = argv[++i];
            build = false;
        } else {
            path = a;
        }
    }
    if (path.empty()) {
        std::cerr << "usage: veplayer <project folder> [--scene <file>] [--module <game.dll>]\n";
        return EXIT_FAILURE;
    }
    std::string error;
    const auto project = ve::GameProject::open(path, &error);
    if (!project) {
        std::cerr << "Can't open the project: " << error << '\n';
        return EXIT_FAILURE;
    }
    if (build) {
        veditor::CodeBuild code(*project);
        using State = veditor::CodeBuild::State;
        while (!code.scanned() || code.state() == State::Building) {
            code.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (code.state() == State::Failed) {
            std::cerr << code.output() << "\nThe code doesn't build.\n";
            return EXIT_FAILURE;
        }
        if (code.state() == State::Ready) module = code.module().string();
    }

    ve::installCrashReport(project->generated() / "crashes");
    ve::setFaultSourceFolder(project->folder);
    int result = EXIT_FAILURE;
    ve::Fault fault;
    if (!ve::guarded(
            [&] {
                ve::GameRunOptions options;
                options.module = module;
                options.scene = scene;
                options.setup = [&](ve::Engine& engine) {
                    if (project->effects) vfx::addDefaultEffects(engine.renderer());
                    else vfx::registerTypes();
                };
                result = ve::runGame(*project, options);
            },
            fault)) {
        ve::log::error("The game stopped: {}", fault.summary());
        for (const std::string& call : fault.stack) ve::log::error("    {}", call);
        ve::writeCrashReport(fault);
        std::_Exit(3); // (nothing is safe to clean up any more)
    }
    return result;
}
