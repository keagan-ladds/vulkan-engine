// veditor - the standalone editor (docs/29-game-projects.md).
//
//   veditor                          choose a project: new, open, recent
//   veditor <folder | game.veproject>  open it
//   veditor --new <folder> [name]    make a project without opening it
//   veditor --package <folder> [out]  make the game to give away (default <folder>/builds/<name>)
//
// One project per process: the asset folders are fixed when the Engine
// starts, so opening another one starts the program again.

#include "AutoTest.hpp"
#include "Hub.hpp"
#include "Package.hpp"
#include "ProjectEditor.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Process.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

std::filesystem::path thisProgram([[maybe_unused]] const char* argv0)
{
#ifdef _WIN32
    wchar_t path[32768];
    const DWORD n = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
    return std::filesystem::path(std::wstring(path, n));
#else
    std::error_code ec;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path(argv0) : self;
#endif
}

} // namespace

int main(int argc, char** argv)
{
    try {
        std::string path, message;
        if (argc > 2 && std::string(argv[1]) == "--new") {
            std::string error;
            const std::filesystem::path folder = argv[2];
            const auto project = ve::GameProject::create(folder, argc > 3 ? argv[3] : folder.filename().string(), &error);
            if (!project) std::cerr << "Can't make the project: " << error << '\n';
            else std::cout << project->folder.string() << '\n';
            return project ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if (argc > 2 && std::string(argv[1]) == "--package") {
            std::string error;
            const auto project = ve::GameProject::open(argv[2], &error);
            if (!project) {
                std::cerr << "Can't open the project: " << error << '\n';
                return EXIT_FAILURE;
            }
            veditor::Package package;
            package.start(*project, argc > 3 ? std::filesystem::absolute(argv[3]) : std::filesystem::path());
            while (!package.update()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            std::cout << package.output() << '\n' << package.status() << '\n';
            return package.ok() ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if (argc > 1) path = argv[1];

        std::optional<std::filesystem::path> next;
        if (path.empty()) {
            next = veditor::runHub(message);
        } else {
            std::string error;
            if (auto project = ve::GameProject::open(path, &error)) next = veditor::runProject(std::move(*project));
            else next = veditor::runHub("Can't open the project: " + error);
        }
        if (next && !ve::Process::startDetached(thisProgram(argv[0]), {next->string()})) {
            std::cerr << "Can't start the editor again for " << next->string() << '\n';
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
    return veditor::autoTestResult();
}
