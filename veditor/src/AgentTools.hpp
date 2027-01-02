#pragma once

// The tools an AI agent gets (docs/33-ai-agents.md): their names, what they do and their arguments,
// as MCP lists them. vemcp hands the list out, so it works before an editor is open; the editor has
// a handler for each (veditor/qt/Agent*.cpp). No engine, no Qt.
//
// Few tools, and general ones: a new command, component, field or panel is reached through
// command_run, types, scene_edit and panel_act without a word here. A tool of its own is for what
// those do badly.

#include <nlohmann/json.hpp>

#include <string>

namespace veditor {

/// Every tool, in the form of MCP's tools/list: an array of {name, title, description, inputSchema, annotations}.
const nlohmann::json& agentTools();
/// One of them, or null.
const nlohmann::json* agentTool(const std::string& name);
/// What an agent is told about the editor before it uses any of them.
const char* agentInstructions();
/// Tools vemcp answers itself (editor_start): the editor has no handler for them.
bool answeredByProxy(const std::string& tool);

} // namespace veditor
