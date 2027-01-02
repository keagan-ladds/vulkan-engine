#pragma once

// How vemcp (veditor/mcp), the MCP server that an AI agent's program starts, finds the running editor: a
// file in the project's .ve folder that names a local pipe. Used by both programs; no engine, no Qt.
//
// Over the pipe goes one JSON object a line. First vemcp says {"token", "client"} and gets
// {"hello": true}; the pipe closes if the token isn't the file's. Then
//   {"id": 7, "tool": "scene_read", "arguments": {...}}   and   {"cancel": 7}
// go one way, and the other way, for each call, any number of
//   {"id": 7, "progress": 0.5, "message": "..."}   then one   {"id": 7, "result": {...}}
// where the result is MCP's: content, structuredContent, isError.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace veditor {

/// What an open editor tells the agents' side about itself.
struct AgentLink {
    std::string pipe;     ///< The pipe's name, without what the system puts before it. "" = agents aren't allowed in.
    std::string token;    ///< What a client has to say first.
    int64_t process = 0;  ///< The editor's process id.
    bool headless = false; ///< It runs without a window.
};

/// The file, for a project's folder.
std::filesystem::path agentLinkFile(const std::filesystem::path& project);
/// Writes it, readable only by this user where files have such rights; false if it can't.
bool writeAgentLink(const std::filesystem::path& project, const AgentLink& link);
/// Reads it; nothing without a file, or if it is damaged or its pipe has a name no editor would give one.
std::optional<AgentLink> readAgentLink(const std::filesystem::path& project);
/// Random letters and digits that can't be guessed.
/// @param bytes how much randomness; two characters each
/// Whether a program with this process id is running (the id may have gone to another one since).
bool programRuns(int64_t process);
std::string randomToken(size_t bytes);
/// Where the system has a pipe with this name: "\\.\pipe\name", or a socket in the temporary folder.
std::string agentPipePath(const std::string& name);

} // namespace veditor
