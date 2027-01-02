#pragma once

// Builds a project's C++ (code/) and shaders (shaders/) in the background
// whenever a file changes, with the compiler, CMake and Ninja of the installed
// Visual Studio. The result is a folder in .ve/modules/ with game.dll and
// game.pdb, a new one per build: Windows keeps a loaded DLL's file locked, and
// a debugger its PDB. docs/29-game-projects.md, section 7.

#include <ve/app/GameProject.hpp>
#include <ve/core/Jobs.hpp>
#include <ve/core/Process.hpp>

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace veditor {

/// One line of the compiler's (or linker's, glslc's, CMake's) output worth showing.
struct BuildMessage {
    bool error = false;         ///< Else a warning.
    std::filesystem::path file; ///< Full path ("" = none, e.g. the linker).
    int line = 0;               ///< Line in `file` (0 = none).
    std::string code;           ///< "C2065", "LNK2019", "" for shaders.
    std::string text;           ///< The message.
};

/// Turns build output into messages (each once).
/// @param base what relative paths in it start from
std::vector<BuildMessage> parseBuildOutput(const std::string& output, const std::filesystem::path& base);

/// Where Visual Studio's tools are, and the environment they need.
struct Toolchain {
    std::filesystem::path cmake, ninja;
    std::vector<std::pair<std::string, std::string>> environment; ///< On top of this program's.
    std::string error; ///< Why it can't be used ("" = it can).
};
/// Finds the newest Visual Studio (or its Build Tools) with C++. Takes a second or two.
/// @param work a folder for a temporary script
Toolchain findToolchain(const std::filesystem::path& work);

/// Writes the CMake project that builds a game project's code, when it changed.
/// Two builds use it: the DLL for the editor, and with VE_PACKAGE=ON the shipped program.
/// @return the folder it's in
std::filesystem::path writeBuildFiles(const ve::GameProject& project);
/// Removes a build folder that was configured for a project somewhere else: a copied or moved project would go on building
/// the other one's code.
/// @param source the folder writeBuildFiles() gave
/// @param out where it is built
void forgetMovedBuild(const std::filesystem::path& source, const std::filesystem::path& out);
/// The arguments that configure it into `out`.
/// @param package the shipped program instead of the DLL
std::vector<std::string> configureArguments(const Toolchain& tools, const std::filesystem::path& source, const std::filesystem::path& out, bool package);

/// Watches and builds one project's code. Call update() every frame.
class CodeBuild {
public:
    /// What it's doing.
    enum class State {
        NoCode,      ///< code/ has no .cpp and shaders/ is empty
        Unsupported, ///< this editor can't build code (not built with MSVC), or there is no Visual Studio
        Building,
        Failed,      ///< messages() says why; the last good module stays in use
        Ready,       ///< module() is up to date
    };

    /// @param project whose code (its name and folders are copied)
    explicit CodeBuild(const ve::GameProject& project);
    ~CodeBuild();

    /// Looks for changed files (twice a second, on a worker), starts builds and collects their results.
    void update();
    /// Builds again now, even if nothing changed.
    void rebuild();

    State state() const { return m_state; }
    /// Why the state is Unsupported.
    const std::string& problem() const { return m_problem; }
    /// The errors and warnings of the last build, errors first.
    const std::vector<BuildMessage>& messages() const { return m_messages; }
    /// Everything the last build printed.
    const std::string& output() const { return m_output; }
    /// How long the last build took, from noticing the change (s).
    float seconds() const { return m_seconds; }
    /// Number of builds finished so far, failed ones included.
    int builds() const { return m_builds; }
    /// The newest good module's game.dll (it exists), "" if there is none for this engine.
    const std::filesystem::path& module() const { return m_module; }
    /// The first look at the files is done: state() and module() mean something.
    bool scanned() const { return m_scanned; }
    /// How often the code's files were looked at and were the ones already built. A file written before now is noticed, or built, once this is 2 higher.
    uint32_t unchangedLooks() const { return m_unchangedLooks; }

private:
    struct Scan {
        std::string fingerprint; ///< changes with any file's name, size or time
        bool code = false, shaders = false;
    };
    static Scan scan(const std::filesystem::path& code, const std::filesystem::path& shaders);
    void start();
    void startNinja();
    void finish(bool ok);
    void findModule();

    ve::GameProject m_project;
    std::filesystem::path m_source, m_out; ///< the generated CMake project, its build folder
    State m_state = State::NoCode;
    std::string m_problem;
    std::vector<BuildMessage> m_messages;
    std::string m_output;
    std::filesystem::path m_module;
    std::string m_moduleFingerprint;

    ve::jobs::Handle m_scanJob, m_toolJob;
    std::shared_ptr<Scan> m_scan;
    std::shared_ptr<Toolchain> m_tools;
    std::string m_seen, m_building, m_built; ///< fingerprints: last look, the build running, the last build
    ve::Process m_process;
    uint32_t m_unchangedLooks = 0;
    bool m_configuring = false, m_scanned = false, m_running = false;
    std::chrono::steady_clock::time_point m_nextScan{}, m_started{};
    float m_seconds = 0.0f;
    int m_builds = 0;
};

/// The newest code built for a project that this program can load, without building or looking at the sources.
/// @return its game.dll, "" if there is none
std::filesystem::path newestModule(const ve::GameProject& project);

/// Opens a source file at a line in VS Code (or what the system opens it with).
void openSource(const std::filesystem::path& file, int line);

} // namespace veditor
