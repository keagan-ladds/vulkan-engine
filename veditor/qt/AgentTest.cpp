#include "AgentTest.hpp"

#include "Shell.hpp"

#include <ve/core/Env.hpp>
#include <ve/editor/Editor.hpp>

#include <QMetaObject>

#include <cstdio>

namespace veditor {

namespace {
int g_result = 1;
}

bool agentTest() { return ve::env::get("VEDITOR_AUTOTEST").value_or("") == "agents"; }
int agentTestResult() { return g_result; }

void startAgentTest(AgentServer& server, Shell& shell)
{
    // (From the event loop, as an agent's calls are: frames go on while one waits for its answer.)
    QMetaObject::invokeMethod(&server, [&server, &shell] {
        const AgentResult ready = server.callNow("wait", {{"until", "idle"}, {"seconds", 150}});
        std::fprintf(stderr, "[veditor] agents: ready after %.0f s\n", ready.data.value("seconds", 0.0));
        const std::vector<std::string> gaps = agentGaps(server, shell);
        for (const std::string& gap : gaps) std::fprintf(stderr, "[veditor]   FAIL agents can't reach something: %s\n", gap.c_str());
        std::fprintf(stderr, "[veditor] %s agents\n", gaps.empty() ? "PASS" : "FAIL");
        g_result = gaps.empty() ? 0 : 1;
        shell.editor().exitProgram();
    }, Qt::QueuedConnection);
}

} // namespace veditor
