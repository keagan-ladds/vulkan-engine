#include "McpServer.hpp"

#include <algorithm>

namespace veditor {

using Json = nlohmann::json;

namespace {

constexpr const char* kModern = "2026-07-28";
constexpr const char* kOlder[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr const char* kVersionKey = "io.modelcontextprotocol/protocolVersion";

enum Code { ParseError = -32700, InvalidRequest = -32600, MethodNotFound = -32601, InvalidParams = -32602, UnsupportedVersion = -32022 };

std::string clientName(const Json& info)
{
    if (!info.is_object()) return {};
    const auto part = [&](const char* key) { return info.contains(key) && info[key].is_string() ? info[key].get<std::string>() : std::string(); };
    return part("name") + (part("version").empty() ? "" : " " + part("version"));
}

} // namespace

McpServer::McpServer(About about, std::function<void(const std::string&)> send) : m_about(std::move(about)), m_send(std::move(send)) {}

Json McpServer::failure(const std::string& text) { return {{"content", Json::array({{{"type", "text"}, {"text", text}}})}, {"isError", true}}; }

void McpServer::write(const Json& message)
{
    const std::string line = message.dump(-1, ' ', false, Json::error_handler_t::replace); // (a log can have bytes that aren't UTF-8)
    std::lock_guard lock(m_sending);
    m_send(line);
}

void McpServer::answer(const Json& id, Json result, bool modern)
{
    if (modern) result["resultType"] = "complete";
    write({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
}

void McpServer::refuse(const Json& id, int code, const std::string& message, Json data)
{
    Json error{{"code", code}, {"message", message}};
    if (!data.is_null()) error["data"] = std::move(data);
    write({{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(error)}});
}

void McpServer::receive(const std::string& line)
{
    if (line.find_first_not_of(" \t\r") == std::string::npos) return;
    const Json message = Json::parse(line, nullptr, false);
    if (message.is_discarded()) return refuse(nullptr, ParseError, "Not JSON");
    if (!message.is_object()) return refuse(nullptr, InvalidRequest, "One JSON-RPC message a line, not a batch");
    const Json id = message.contains("id") ? message["id"] : Json();
    if (!message.contains("method") || !message["method"].is_string()) {
        if (!message.contains("result") && !message.contains("error")) refuse(id, InvalidRequest, "No method");
        return; // (an answer: nothing was asked)
    }
    const std::string method = message["method"];
    const Json params = message.contains("params") && message["params"].is_object() ? message["params"] : Json::object();
    if (message.contains("id")) {
        if (!id.is_string() && !id.is_number_integer()) return refuse(nullptr, InvalidRequest, "The id has to be a string or a whole number");
        return request(method, id, params);
    }
    if (method != "notifications/cancelled" || !params.contains("requestId")) return;
    int number = 0;
    {
        std::lock_guard lock(m_mutex);
        const auto it = std::find_if(m_open.begin(), m_open.end(), [&](const auto& o) { return o.second.id == params["requestId"]; });
        if (it == m_open.end()) return;
        number = it->first;
        m_open.erase(it);
    }
    if (onCancel) onCancel(number);
}

void McpServer::request(const std::string& method, const Json& id, const Json& params)
{
    const Json serverInfo{{"name", m_about.name}, {"title", m_about.title}, {"version", m_about.version}};
    if (method == "initialize") {
        const Json asked = params.value("protocolVersion", Json());
        std::string version = kOlder[0];
        for (const char* v : kOlder)
            if (asked == v) version = v;
        m_initialized = true;
        m_client = clientName(params.value("clientInfo", Json()));
        return answer(id, {{"protocolVersion", version}, {"capabilities", {{"tools", Json::object()}}}, {"serverInfo", serverInfo}, {"instructions", m_about.instructions}}, false);
    }
    const Json meta = params.value("_meta", Json::object());
    const bool modern = meta.is_object() && meta.contains(kVersionKey);
    if (modern && meta[kVersionKey] != kModern)
        return refuse(id, UnsupportedVersion, "Unsupported protocol version", {{"supported", Json::array({kModern})}, {"requested", meta[kVersionKey]}});
    if (method == "ping" && !modern) return answer(id, Json::object(), false);
    if (!modern && !m_initialized) return refuse(id, InvalidParams, std::string("Say which protocol version you speak: params._meta[\"") + kVersionKey + "\"], or open with initialize");
    if (modern && !meta.contains("io.modelcontextprotocol/clientCapabilities")) return refuse(id, InvalidParams, "params._meta has no io.modelcontextprotocol/clientCapabilities");
    if (modern && meta.contains("io.modelcontextprotocol/clientInfo")) m_client = clientName(meta["io.modelcontextprotocol/clientInfo"]);

    if (method == "tools/call") return call(id, params, modern);
    Json result;
    if (method == "tools/list") result = {{"tools", m_about.tools}};
    else if (method == "server/discover" && modern)
        result = {{"supportedVersions", Json::array({kModern})}, {"capabilities", {{"tools", Json::object()}}}, {"instructions", m_about.instructions}, {"_meta", {{"io.modelcontextprotocol/serverInfo", serverInfo}}}};
    else return refuse(id, MethodNotFound, "There is no " + method);
    if (modern) {
        result["ttlMs"] = 3600000; // (the list is part of the program)
        result["cacheScope"] = "public";
    }
    answer(id, std::move(result), modern);
}

void McpServer::call(const Json& id, const Json& params, bool modern)
{
    const std::string name = params.contains("name") && params["name"].is_string() ? params["name"].get<std::string>() : std::string();
    if (std::none_of(m_about.tools.begin(), m_about.tools.end(), [&](const Json& t) { return t["name"] == name; })) return refuse(id, InvalidParams, "Unknown tool: " + name);
    Json arguments = params.value("arguments", Json::object());
    if (!arguments.is_object()) return refuse(id, InvalidParams, "The arguments have to be an object");
    Call c;
    c.tool = name;
    c.arguments = std::move(arguments);
    c.client = m_client;
    {
        std::lock_guard lock(m_mutex);
        c.number = ++m_calls;
        const Json meta = params.value("_meta", Json::object());
        m_open[c.number] = {id, meta.is_object() ? meta.value("progressToken", Json()) : Json(), modern, -1.0};
    }
    c.finish = [this, number = c.number](Json result) {
        Open open;
        {
            std::lock_guard lock(m_mutex);
            const auto it = m_open.find(number);
            if (it == m_open.end()) return; // (cancelled, or answered)
            open = std::move(it->second);
            m_open.erase(it);
        }
        answer(open.id, std::move(result), open.modern);
    };
    c.progress = [this, number = c.number](double done, const std::string& what) {
        Json token;
        {
            std::lock_guard lock(m_mutex);
            const auto it = m_open.find(number);
            if (it == m_open.end() || it->second.progressToken.is_null() || done <= it->second.progress) return;
            it->second.progress = done;
            token = it->second.progressToken;
        }
        Json p{{"progressToken", token}, {"progress", done}, {"total", 1.0}};
        if (!what.empty()) p["message"] = what;
        write({{"jsonrpc", "2.0"}, {"method", "notifications/progress"}, {"params", std::move(p)}});
    };
    if (onCall) onCall(std::move(c));
}

} // namespace veditor
