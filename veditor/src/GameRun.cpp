#include "GameRun.hpp"


#include <SDL.h>

#include <format>
#include <fstream>

namespace veditor {

namespace fs = std::filesystem;

namespace {
#ifdef _WIN32
constexpr const char* kPlayer = "veplayer.exe";
#else
constexpr const char* kPlayer = "veplayer";
#endif
} // namespace

fs::path programFolder()
{
    static const fs::path folder = [] {
        fs::path p = fs::current_path();
        if (char* base = SDL_GetBasePath()) {
            p = base;
            SDL_free(base);
        }
        return p;
    }();
    return folder;
}

bool GameRun::available()
{
    std::error_code ec;
    return fs::exists(programFolder() / kPlayer, ec);
}

bool GameRun::start(const ve::GameProject& project, const ve::Json& scene, const fs::path& module)
{
    stop();
    m_result.clear();
    m_log.clear();
    m_crash.reset();
    m_crashes = project.generated() / "crashes";
    const fs::path folder = project.generated() / "play";
    std::error_code ec;
    fs::create_directories(folder, ec);
    fs::remove(m_crashes / "crash.json", ec);
    const fs::path file = folder / "scene.json";
    std::ofstream out(file, std::ios::binary);
    out << scene.dump();
    out.close();
    if (!out) {
        m_result = "can't write " + file.string();
        return false;
    }
    std::vector<std::string> arguments = {project.folder.string(), "--scene", file.string(), "--module", module.string()};
    if (!m_process.start(programFolder() / kPlayer, arguments, {.workingDirectory = programFolder(), .environment = {}, .captureOutput = true, .showWindow = true})) {
        m_result = "can't start it: " + m_process.error();
        return false;
    }
    m_started = std::chrono::steady_clock::now();
    m_running = true;
    return true;
}

void GameRun::stop()
{
    if (!m_running) return;
    m_process.kill();
    m_log += m_process.takeOutput();
    m_ended = std::chrono::steady_clock::now();
    m_running = false;
}

bool GameRun::update()
{
    if (!m_running) return false;
    const bool alive = m_process.running(); // (asked first: then nothing it printed is missed)
    m_log += m_process.takeOutput();
    if (m_log.size() > 1000000) m_log.erase(0, m_log.find('\n', m_log.size() - 500000) + 1);
    if (alive) return false;
    m_ended = std::chrono::steady_clock::now();
    m_running = false;
    const int code = m_process.exitCode();
    if (code == 0) return true;
    m_crash = ve::readCrashReport(m_crashes);
    const std::string known = ve::describeExitCode(code);
    m_result = m_crash ? m_crash->summary() : !known.empty() ? known : std::format("it ended with code {} (see its log)", code);
    return true;
}

float GameRun::seconds() const
{
    return std::chrono::duration<float>((m_running ? std::chrono::steady_clock::now() : m_ended) - m_started).count();
}

} // namespace veditor
