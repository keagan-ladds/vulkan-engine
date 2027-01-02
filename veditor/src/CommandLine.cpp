#include "CommandLine.hpp"

#include "Package.hpp"
#include "Settings.hpp"

#include <ve/app/GameProject.hpp>
#include <ve/core/Process.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace veditor {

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

std::optional<int> runCommand(int argc, char** argv)
{
    if (argc > 2 && std::string(argv[1]) == "--new") {
        std::string error;
        const std::filesystem::path folder = argv[2];
        const auto project = ve::GameProject::create(folder, argc > 3 ? argv[3] : folder.filename().string(), &error);
        if (!project) std::cerr << "Couldn't create the project: " << error << '\n';
        else std::cout << project->folder.string() << '\n';
        return project ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc > 2 && std::string(argv[1]) == "--package") {
        std::string error;
        const auto project = ve::GameProject::open(argv[2], &error);
        if (!project) {
            std::cerr << "Couldn't open the project: " << error << '\n';
            return EXIT_FAILURE;
        }
        Package package;
        package.start(*project, argc > 3 ? std::filesystem::absolute(argv[3]) : std::filesystem::path());
        while (!package.update()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::cout << package.output() << '\n' << package.status() << '\n';
        return package.ok() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc > 1 && std::string(argv[1]) == "--mcp") {
        const std::string to = argc > 2 ? argv[2] : "";
        if (!to.empty() && to != "on" && to != "off") {
            std::cerr << "veditor --mcp on | off\n";
            return EXIT_FAILURE;
        }
        if (!to.empty() && !allowAgents(to == "on")) {
            std::cerr << "Can't write " << (settingsFolder() / "agents.json").string() << '\n';
            return EXIT_FAILURE;
        }
        std::cout << (agentsAllowed() ? "AI agents of this user can work the editor (MCP): on" : "AI agents can't work the editor (MCP): off") << '\n';
        return EXIT_SUCCESS;
    }
    return std::nullopt;
}

bool startAgain(const char* argv0, const std::filesystem::path& project) { return ve::Process::startDetached(thisProgram(argv0), {project.string()}); }

} // namespace veditor
