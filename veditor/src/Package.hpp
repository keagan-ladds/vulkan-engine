#pragma once

// Makes the game to give away: one optimised program with the game's code and
// the engine linked in (no DLL of ours, none of the reloading), and one archive
// with the cooked assets and the shaders. docs/29-game-projects.md, section 6.

#include "CodeBuild.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace veditor {

/// One packaging run. start(), then update() every frame until it isn't running.
class Package {
public:
    ~Package();
    /// Starts it, for the project as saved on disk.
    /// @param out the folder it goes to; "" = <project>/builds/<name>
    void start(const ve::GameProject& project, const std::filesystem::path& out = {});
    /// Moves on to the next step when one is done.
    /// @return true once, when it finished (see ok())
    bool update();
    /// Gives up.
    void cancel();

    bool running() const { return m_step != Step::Idle; }
    bool ok() const { return m_ok; }                         ///< The last run worked.
    const std::string& status() const { return m_status; }   ///< What it's doing, or how it ended.
    const std::string& output() const { return m_output; }   ///< Everything the steps printed.
    const std::filesystem::path& folder() const { return m_folder; } ///< Where the game goes.

private:
    enum class Step { Idle, Tools, Configure, Compile, Cook };
    bool run(Step step, const std::string& status, const std::filesystem::path& program, const std::vector<std::string>& arguments);
    bool fail(const std::string& why);

    ve::GameProject m_project;
    Step m_step = Step::Idle;
    std::shared_ptr<Toolchain> m_tools;
    ve::jobs::Handle m_toolJob;
    ve::Process m_process;
    std::filesystem::path m_source, m_out, m_folder;
    std::string m_status, m_output;
    bool m_ok = false;
};

} // namespace veditor
