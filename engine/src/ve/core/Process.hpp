#pragma once

// Process - starts another program, reads what it prints and ends it: the
// editor's compiler runs and the game it plays in its own process.
//
//   ve::Process p;
//   if (!p.start("ninja", {"-C", dir}, {.captureOutput = true})) log::error("{}", p.error());
//   while (p.running()) { text += p.takeOutput(); ... }
//   text += p.takeOutput();
//   if (p.exitCode() != 0) ...

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace ve {

/// Another program started by this one. Nothing blocks: ask running() now and
/// then. A process still running when its Process goes away is ended, and so is
/// everything it started; on Windows that also holds if this program crashes.
class Process {
public:
    /// How a program is started.
    struct Options {
        std::filesystem::path workingDirectory;                          ///< Empty: this program's.
        std::vector<std::pair<std::string, std::string>> environment{}; ///< Variables set on top of this program's.
        bool captureOutput = false; ///< Keep what it prints (stdout and stderr together) for takeOutput(); else it goes where this program's does.
        bool showWindow = true;     ///< Windows: off keeps a console program (a compiler) from opening a console.
    };

    Process() = default;
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    /// Starts `program` (a full path, or a name found on the PATH) with `arguments` (quoted as needed).
    /// False, with error(), if it can't be started. Ends the one started before.
    bool start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const Options& options);
    /// Starts a program that lives on by itself (a new editor window). False if it can't be started.
    static bool startDetached(const std::filesystem::path& program, const std::vector<std::string>& arguments);

    /// Whether it was started and hasn't ended yet.
    bool running();
    /// What it returned once it ended (Windows: the exception code if it
    /// crashed, e.g. 0xC0000005; elsewhere: 128 + the signal). -1 before that.
    int exitCode() const { return m_exitCode; }
    /// Ends it now, with everything it started. Nothing if it isn't running.
    void kill();
    /// What it printed since the last call (Options::captureOutput). Call it
    /// regularly: a program that prints a lot waits until somebody reads it.
    std::string takeOutput();
    /// The system's number for it (0 = not started).
    unsigned long id() const { return m_id; }
    /// Why start() failed.
    const std::string& error() const { return m_error; }

private:
    void close();
    void* m_process = nullptr; ///< Windows: the process handle
    void* m_job = nullptr;     ///< Windows: ends its children with it
    void* m_pipe = nullptr;    ///< Windows: the read end of its output
    int m_fd = -1;             ///< elsewhere: the read end of its output
    unsigned long m_id = 0;
    int m_exitCode = -1;
    bool m_running = false;
    std::string m_error;
};

} // namespace ve
