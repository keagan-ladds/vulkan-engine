#include "Package.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace veditor {

namespace fs = std::filesystem;

namespace {

// What a packaged game starts with. The project's settings are part of the program.
std::string mainSource(const ve::GameProject& project)
{
    // (As a list of numbers: any text can go in.)
    std::string bytes;
    for (unsigned char c : project.toJson().dump()) bytes += std::to_string(int(c)) + ",";
    return R"(// Written by the editor: changes are lost.
#include <ve/app/CookTool.hpp>
#include <ve/app/GameApp.hpp>
#include <ve/app/GameModule.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <vfx/Atmosphere.hpp>
#include <vfx/Vfx.hpp>

#include <SDL.h>

#include <cstdlib>
#include <exception>
#include <string>

static const unsigned char kProject[] = {)" + bytes + R"(0};

int main(int argc, char** argv)
{
    vfx::registerTypes();
    if (argc > 1 && std::string(argv[1]) == "--cook") { // (how the editor packages it)
        vfx::registerGeneratedData();
        ve::detail::registerLinkedContent();
        argv[1] = argv[0];
        const ve::RendererSettings renderer = ve::GameProject::fromJson(ve::Json::parse(reinterpret_cast<const char*>(kProject))).config().renderer;
        return ve::cookToolMain(argc - 1, argv + 1, &renderer);
    }
    try {
        const ve::GameProject project = ve::GameProject::fromJson(ve::Json::parse(reinterpret_cast<const char*>(kProject)));
        ve::GameRunOptions options;
        options.packaged = true;
        options.setup = [&](ve::Engine& engine) {
            vfx::addProjectEffects(engine.renderer(), project);
        };
        return ve::runGame(project, options);
    } catch (const std::exception& e) {
        ve::log::error("The game ended: {}", e.what());
        if (!ve::env::flag("VE_HEADLESS")) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "The game had to stop", e.what(), nullptr);
        return EXIT_FAILURE;
    }
}
)";
}

} // namespace

Package::~Package() { cancel(); }

void Package::cancel()
{
    m_process.kill();
    m_step = Step::Idle;
    m_status = "Packaging canceled";
}

bool Package::fail(const std::string& why)
{
    m_step = Step::Idle;
    m_ok = false;
    m_status = why;
    return true;
}

void Package::start(const ve::GameProject& project, const fs::path& out)
{
    m_process.kill();
    m_project = project;
    m_ok = false;
    m_output.clear();
    m_step = Step::Tools;
    m_status = "Looking for the compiler";
    m_source = project.generated() / "build";
    m_out = m_source / "package";
    m_tools = std::make_shared<Toolchain>();
    m_toolJob = ve::jobs::submit([tools = m_tools, work = m_out](const std::atomic<bool>&) { *tools = findToolchain(work); });
    m_folder = out;
}

bool Package::run(Step step, const std::string& status, const fs::path& program, const std::vector<std::string>& arguments)
{
    m_step = step;
    m_status = status;
    m_output += "\n" + status + "\n";
    if (m_process.start(program, arguments, {.workingDirectory = m_source, .environment = m_tools->environment, .captureOutput = true, .showWindow = false})) return false;
    return fail(m_process.error());
}

bool Package::update()
{
    if (m_step == Step::Idle) return false;
    if (m_step == Step::Tools) {
        if (!m_toolJob.done()) return false;
        if (!m_tools->error.empty()) return fail(m_tools->error);
        writeBuildFiles(m_project);
        const std::string source = mainSource(m_project);
        std::ifstream old(m_source / "main.cpp", std::ios::binary);
        std::stringstream text;
        text << old.rdbuf();
        old.close();
        if (text.str() != source) std::ofstream(m_source / "main.cpp", std::ios::binary) << source;
        forgetMovedBuild(m_source, m_out);
        return run(Step::Configure, "Preparing the build", m_tools->cmake, configureArguments(*m_tools, m_source, m_out, true));
    }
    const bool alive = m_process.running();
    m_output += m_process.takeOutput();
    if (alive) return false;
    const bool ok = m_process.exitCode() == 0;
    switch (m_step) {
    case Step::Configure:
        if (!ok) return fail("Couldn't package the game: the build couldn't be prepared. See the package output.");
        return run(Step::Compile, "Compiling the game", m_tools->ninja,
                   {"-C", m_out.generic_string(), "-j", std::to_string(std::max(1u, ve::jobs::hardwareThreads() - 2))});
    case Step::Compile: {
        if (!ok) {
            const auto messages = parseBuildOutput(m_output, m_out);
            return fail(messages.empty() ? "Couldn't package the game: its code doesn't compile. See the package output."
                                         : "Couldn't package the game: its code doesn't compile. " + messages[0].file.filename().string() + ":" + std::to_string(messages[0].line) + " " + messages[0].text);
        }
        fs::path game;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(m_out / "bin", ec))
            if (e.path().extension() == ".exe" && e.path().stem() != "vecook") game = e.path();
        if (game.empty()) return fail("Couldn't package the game: the build made no program. See the package output.");
        if (m_folder.empty()) m_folder = m_project.folder / "builds" / game.stem();
        std::vector<std::string> arguments = {"--cook", "--quiet", "--out", (m_project.generated() / "cooked").string(), "--package", m_folder.string(),
                                              "--game", game.stem().string()};
        // A start scene with terrain: its world is cooked ahead too.
        std::ifstream scene(m_project.assets() / m_project.startScene, std::ios::binary);
        std::stringstream text;
        text << scene.rdbuf();
        if (text.str().find("\"Terrain\"") != std::string::npos) arguments.insert(arguments.end(), {"--world", m_project.startScene});
        arguments.push_back(m_project.assets().string());
        return run(Step::Cook, "Processing the assets", game, arguments);
    }
    case Step::Cook:
        if (!ok) return fail("Couldn't package the game: its assets couldn't be processed. See the package output.");
        m_step = Step::Idle;
        m_ok = true;
        m_status = "Packaged the game in " + m_folder.string();
        return true;
    default: return false;
    }
}

} // namespace veditor
