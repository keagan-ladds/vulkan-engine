#pragma once

#include "AgentServer.hpp"

namespace veditor {

/// Whether this run checks that agents reach everything (VEDITOR_AUTOTEST=agents).
bool agentTest();
/// Starts the check: once the project is loaded it prints what agents can't reach (agentGaps), and ends the program.
void startAgentTest(AgentServer& server, Shell& shell);
/// The program's exit code after it: 0 = everything can be reached.
int agentTestResult();

} // namespace veditor
