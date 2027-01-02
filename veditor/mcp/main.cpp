// vemcp - lets an AI agent work the editor: an MCP server that the agent's program starts, and that
// passes the tools' calls on to the editor of a project (docs/33-ai-agents.md).
//
//   vemcp <project folder>     speaks MCP on its standard input and output until the input ends
//   vemcp --tools              prints the tools and ends
//
// It works before the editor is open (the editor_start tool opens it) and goes on when the editor is
// closed and opened again. It has none of the engine, and no part of it is in the editor, a game or a package.

#include "AgentLink.hpp"
#include "AgentTools.hpp"
#include "EditorPipe.hpp"
#include "McpServer.hpp"

#include <ve/core/Process.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace veditor;

constexpr const char* kNotOpen = "The editor isn't open for this project. editor_start opens it.";
constexpr const char* kNotAllowed = "The editor is open, but AI agents aren't allowed to work it. The user can allow it with: veditor --mcp on (the open editor notices).";

fs::path thisProgram([[maybe_unused]] const char* argv0)
{
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
    return path;
#else
    std::error_code ec;
    const auto self = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::absolute(argv0) : self;
#endif
}

void setVariable(const char* name, const char* value)
{
#ifdef _WIN32
    SetEnvironmentVariableA(name, value);
#else
    setenv(name, value, 1);
#endif
}

/// Whether a process is there (an id may have gone to another program: then the file only looks fresh).
bool runs(int64_t process)
{
#ifdef _WIN32
    HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, DWORD(process));
    const bool there = handle && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
    if (handle) CloseHandle(handle);
    return there;
#else
    return process > 0 && kill(pid_t(process), 0) == 0;
#endif
}

// (string() would give the system's own code page.)
std::string utf8(const fs::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

Json textResult(const Json& data) { return {{"content", Json::array({{{"type", "text"}, {"text", data.dump()}}})}}; }

/// Passes calls on to the project's editor.
class Bridge {
public:
    Bridge(fs::path project, fs::path editor) : m_project(std::move(project)), m_editor(std::move(editor)) {}
    ~Bridge() { m_pipe.close(); }

    void call(McpServer::Call call)
    {
        if (call.tool == "editor_start") {
            // (It waits: on a thread of its own. The program ends without waiting for it.)
            std::thread([this, call = std::move(call)] { start(call); }).detach();
            return;
        }
        std::string why;
        if (!connect(call.client, why)) {
            if (call.tool == "editor_status") call.finish(textResult({{"open", false}, {"project", utf8(m_project)}, {"message", why}}));
            else call.finish(McpServer::failure(why));
            return;
        }
        const int number = call.number;
        const std::string line = Json{{"id", number}, {"tool", call.tool}, {"arguments", call.arguments}}.dump(-1, ' ', false, Json::error_handler_t::replace);
        {
            std::lock_guard lock(m_mutex);
            m_calls.emplace(number, std::move(call));
        }
        if (!m_pipe.send(line)) lost();
    }

    void cancel(int number)
    {
        {
            std::lock_guard lock(m_mutex);
            if (m_calls.erase(number) == 0) return;
        }
        m_pipe.send(Json{{"cancel", number}}.dump());
    }

private:
    /// Connected and let in, or `why` not.
    bool connect(const std::string& client, std::string& why)
    {
        std::lock_guard connecting(m_connecting);
        {
            std::lock_guard lock(m_mutex);
            if (m_state == State::Ready) return true;
        }
        const auto link = readAgentLink(m_project);
        if (!link) {
            why = fs::exists(m_project / "game.veproject") ? kNotOpen : "There is no game.veproject in " + utf8(m_project) + ": start vemcp with a project's folder.";
            return false;
        }
        if (link->pipe.empty()) {
            why = runs(link->process) ? kNotAllowed : kNotOpen; // (or the file is left of one that ended badly)
            return false;
        }
        m_pipe.close();
        {
            std::lock_guard lock(m_mutex);
            m_state = State::Greeting;
        }
        why = kNotOpen; // (the file is left of an editor that ended badly)
        if (!m_pipe.open(agentPipePath(link->pipe), [this](std::string line) { receive(line); }, [this] { lost(); })) return false;
        if (!m_pipe.send(Json{{"token", link->token}, {"client", client}}.dump(-1, ' ', false, Json::error_handler_t::replace))) return false;
        std::unique_lock lock(m_mutex);
        m_changed.wait_for(lock, std::chrono::seconds(60), [&] { return m_state != State::Greeting; }); // (it can be busy with a frame that takes long)
        if (m_state == State::Greeting) why = "The editor is open but doesn't answer.";
        return m_state == State::Ready;
    }

    void receive(const std::string& line)
    {
        const Json j = Json::parse(line, nullptr, false);
        if (!j.is_object()) return;
        if (j.contains("hello")) {
            std::lock_guard lock(m_mutex);
            m_state = State::Ready;
            m_changed.notify_all();
            return;
        }
        const int number = j.value("id", 0);
        McpServer::Call call;
        {
            std::lock_guard lock(m_mutex);
            const auto it = m_calls.find(number);
            if (it == m_calls.end()) return;
            call = it->second;
            if (j.contains("result")) m_calls.erase(it);
        }
        if (j.contains("result")) call.finish(j["result"]);
        else call.progress(j.value("progress", 0.0), j.value("message", ""));
    }

    void lost()
    {
        std::map<int, McpServer::Call> calls;
        {
            std::lock_guard lock(m_mutex);
            m_state = State::Closed;
            calls.swap(m_calls);
            m_changed.notify_all();
        }
        for (auto& [number, call] : calls) call.finish(McpServer::failure("The editor closed before it answered. editor_start opens it again; unsaved work may wait there in a dialog (dialog reads it)."));
    }

    void start(const McpServer::Call& call)
    {
        std::lock_guard starting(m_starting);
        const bool headless = call.arguments.contains("headless") && call.arguments["headless"] == true;
        std::string why;
        bool started = false;
        if (!connect(call.client, why)) {
            if (why != kNotOpen) return call.finish(McpServer::failure(why));
            setVariable("VEDITOR_MCP", "1");
            setVariable("VE_HEADLESS", headless ? "1" : "");
            setVariable("VEDITOR_MCP_OWNED", headless ? "1" : "");
            std::error_code ec;
            fs::remove(agentLinkFile(m_project), ec); // (left by one that ended badly)
            if (!fs::exists(m_editor, ec) || !ve::Process::startDetached(m_editor, {utf8(m_project)})) return call.finish(McpServer::failure("Can't start the editor, " + utf8(m_editor)));
            started = true;
            const auto begin = std::chrono::steady_clock::now();
            while (!connect(call.client, why)) {
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
                if (seconds > 180.0) return call.finish(McpServer::failure("The editor was started but hasn't come up in 3 minutes. " + why));
                call.progress(seconds / (seconds + 20.0) * 0.5, "Starting the editor");
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        }
        // Its scene is loaded once "wait" says so.
        McpServer::Call wait = call;
        wait.tool = "wait";
        wait.arguments = {{"until", "loaded"}, {"seconds", 600}};
        wait.finish = [call, started](Json result) {
            if (result.value("isError", false)) return call.finish(std::move(result));
            Json data = Json::parse(result["content"][0].value("text", ""), nullptr, false);
            if (!data.is_object()) data = Json::object();
            data["started"] = started;
            call.finish(textResult(data));
        };
        this->call(std::move(wait));
    }

    enum class State { Closed, Greeting, Ready };
    const fs::path m_project, m_editor;
    EditorPipe m_pipe;
    std::mutex m_mutex, m_connecting, m_starting;
    std::condition_variable m_changed;
    State m_state = State::Closed;
    std::map<int, McpServer::Call> m_calls; ///< passed on, not answered
};

/// The client's side of the standard streams. What the editor or a library prints must not get into it:
/// standard output is the error output from here on, and a program started from here gets neither.
struct Streams {
    std::FILE* in = nullptr;
    std::FILE* out = nullptr;
    Streams()
    {
#ifdef _WIN32
        const int i = _dup(0), o = _dup(1);
        _setmode(i, _O_BINARY);
        _setmode(o, _O_BINARY);
        in = _fdopen(i, "rb");
        out = _fdopen(o, "wb");
        _dup2(2, 1);
#else
        in = fdopen(fcntl(0, F_DUPFD_CLOEXEC, 3), "rb");
        out = fdopen(fcntl(1, F_DUPFD_CLOEXEC, 3), "wb");
        dup2(2, 1);
        if (const int nothing = open("/dev/null", O_RDONLY); nothing >= 0) {
            dup2(nothing, 0);
            ::close(nothing);
        }
#endif
    }
    bool line(std::string& text)
    {
        text.clear();
        for (int c = 0; (c = std::fgetc(in)) != EOF;) {
            if (c == '\n') return true;
            text += char(c);
        }
        return !text.empty();
    }
};

} // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "--tools") {
        std::cout << agentTools().dump(2) << '\n';
        return EXIT_SUCCESS;
    }
    if (argc > 1 && argv[1][0] == '-') {
        std::cerr << "vemcp <project folder>   an MCP server for the editor, on standard input and output\nvemcp --tools            prints its tools\n";
        return EXIT_FAILURE;
    }
    const char* given = argc > 1 ? argv[1] : std::getenv("CLAUDE_PROJECT_DIR");
    std::error_code ec;
    fs::path project = fs::absolute(given && *given ? given : ".", ec);
    if (project.filename() == "game.veproject") project = project.parent_path();
    project = project.lexically_normal();

    static Streams streams;
    Bridge bridge(project, thisProgram(argv[0]).parent_path() / (thisProgram(argv[0]).extension() == ".exe" ? "veditor.exe" : "veditor"));
    McpServer server({.name = "veditor", .title = "vulkan-engine editor", .version = "1.0", .instructions = agentInstructions(), .tools = agentTools()}, [](const std::string& line) {
        std::fwrite(line.data(), 1, line.size(), streams.out);
        std::fputc('\n', streams.out);
        std::fflush(streams.out);
    });
    server.onCall = [&](McpServer::Call call) { bridge.call(std::move(call)); };
    server.onCancel = [&](int number) { bridge.cancel(number); };
    for (std::string line; streams.line(line);) server.receive(line);
    std::_Exit(EXIT_SUCCESS); // (the client is gone: nobody waits for what is still under way)
}
