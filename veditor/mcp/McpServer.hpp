#pragma once

// MCP, the Model Context Protocol (modelcontextprotocol.io), as a server that has tools: reads the
// client's JSON-RPC messages and writes the answers. It knows nothing of the editor or of pipes:
//
//   McpServer server({.name = "veditor", ...}, [](const std::string& line) { write(line); });
//   server.onCall = [](McpServer::Call call) { ...; call.finish(result); };
//   while (std::getline(std::cin, line)) server.receive(line);
//
// Clients of both kinds are served: those of revision 2026-07-28, which say in every request which
// revision they speak, and older ones, which open with "initialize".

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace veditor {

/// The protocol's side of an MCP server.
class McpServer {
public:
    /// What the server says about itself.
    struct About {
        std::string name;         ///< "veditor"
        std::string title;        ///< For people.
        std::string version;      ///< The program's.
        std::string instructions; ///< For the model: how to use the tools.
        nlohmann::json tools;     ///< An array, as tools/list gives them.
    };
    /// @param send writes one message (a line without its end); any thread may call it, one at a time
    McpServer(About about, std::function<void(const std::string&)> send);

    /// A tool the client called, to be answered once, by any thread.
    struct Call {
        std::string tool;                                          ///< Which; it is in the list.
        nlohmann::json arguments;                                  ///< An object.
        std::string client;                                        ///< The client's name and version.
        int number = 0;                                            ///< For onCancel.
        std::function<void(nlohmann::json)> finish;                ///< The result: {content, structuredContent, isError}.
        std::function<void(double, const std::string&)> progress; ///< How far it is, 0 to 1, and what it does. Rising.
    };
    std::function<void(Call)> onCall;       ///< A tool was called.
    std::function<void(int number)> onCancel; ///< The client no longer wants a call's answer; finish() does nothing any more.

    /// Takes a message of the client's.
    void receive(const std::string& line);

    /// The result of a call that went wrong, for the model to read.
    static nlohmann::json failure(const std::string& text);

private:
    struct Open {
        nlohmann::json id;
        nlohmann::json progressToken;
        bool modern = false;
        double progress = -1.0;
    };
    void answer(const nlohmann::json& id, nlohmann::json result, bool modern);
    void refuse(const nlohmann::json& id, int code, const std::string& message, nlohmann::json data = {});
    void request(const std::string& method, const nlohmann::json& id, const nlohmann::json& params);
    void call(const nlohmann::json& id, const nlohmann::json& params, bool modern);
    void write(const nlohmann::json& message);

    About m_about;
    std::function<void(const std::string&)> m_send;
    std::mutex m_mutex, m_sending;
    std::map<int, Open> m_open; ///< calls that aren't answered, by number
    int m_calls = 0;
    bool m_initialized = false; ///< the client opened with "initialize"
    std::string m_client;
};

} // namespace veditor
