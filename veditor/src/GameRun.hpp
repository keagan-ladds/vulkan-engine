#pragma once

// The game played in its own process (veplayer), so nothing it does can hurt
// the editor: a crash there is a report here, a game that hangs is ended with Stop.

#include <ve/app/GameProject.hpp>
#include <ve/core/Fault.hpp>
#include <ve/core/Process.hpp>

#include <chrono>
#include <optional>
#include <string>

namespace veditor {

/// The running game, if any, and how the last one ended.
class GameRun {
public:
    /// Whether there is a veplayer next to this program.
    static bool available();
    /// Starts the game in `scene` as it is now, saved or not. Ends the one running.
    /// @param module its code, a game.dll ("" = none)
    /// @return false with result() saying why
    bool start(const ve::GameProject& project, const ve::Json& scene, const std::filesystem::path& module);
    /// Ends it now.
    void stop();
    /// Collects its output and notices its end. Call it every frame.
    /// @return true once, when it ended by itself
    bool update();
    bool running() const { return m_running; }
    /// How the last run ended, for people ("" = normally, or it's still running).
    const std::string& result() const { return m_result; }
    /// The crash behind result(), if it left a report.
    const std::optional<ve::Fault>& crash() const { return m_crash; }
    /// What it printed (the end of it, if that is a lot).
    const std::string& log() const { return m_log; }
    /// How long it has been running, or ran (s).
    float seconds() const;

private:
    ve::Process m_process;
    std::filesystem::path m_crashes;
    std::string m_result, m_log;
    std::optional<ve::Fault> m_crash;
    std::chrono::steady_clock::time_point m_started{}, m_ended{};
    bool m_running = false;
};

/// This program's folder.
std::filesystem::path programFolder();

} // namespace veditor
