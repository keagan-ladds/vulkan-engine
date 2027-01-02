#pragma once

// =============================================================================
// AgentServer - the editor's end of the agents' pipe (docs/33-ai-agents.md).
//
// vemcp speaks MCP with the agent's program and passes tool calls on over a
// local pipe that only this user can open. Here each becomes a handler's call,
// on the editor's thread and between two frames, through the same functions
// the panels and menus use. What takes longer is a step that runs after each
// frame until it is done.
//
// A tool is described in ../src/AgentTools.cpp and handled in one of the
// Agent*.cpp files:
//
//   server.handle("select", [&shell](AgentCall& call) -> AgentAnswer {
//       ...                                   // throw AgentError("why not")
//       return AgentResult{{{"selected", n}}};
//   });
// =============================================================================

#include "AgentLink.hpp"

#include <ve/scene/Reflection.hpp>

#include <QByteArray>
#include <QObject>
#include <QPointer>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class QImage;
class QLocalServer;
class QLocalSocket;
class QTimer;

namespace veditor {

class Shell;

/// Why a tool couldn't do what it was asked, in words the agent can act on.
class AgentError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// A picture in an answer.
struct AgentPicture {
    std::string type; ///< "image/jpeg"
    QByteArray bytes; ///< The file.
};
/// Makes one, as PNG.
AgentPicture agentPicture(const QImage& image);

/// What a tool answers.
struct AgentResult {
    ve::Json data;                      ///< Given to the agent as JSON text.
    std::vector<AgentPicture> pictures; ///< After it.
    bool failed = false;                ///< It says why it didn't work.
};
/// Now, or later: from AgentCall::step.
using AgentAnswer = std::optional<AgentResult>;

/// One call of a tool.
struct AgentCall {
    ve::Json arguments;                                           ///< An object.
    std::function<AgentAnswer()> step;                            ///< Set by a handler that answers later: called after each frame until it answers.
    std::function<void()> stop;                                   ///< Called if nobody wants the answer any more: puts back what the steps changed.
    std::function<void(double, const std::string&)> progress;    ///< Tells how far it is (0 to 1).
    bool whileDialog = false;                                     ///< Its steps go on while a dialog is open.

    /// An argument, or `standard` if it isn't there. Throws AgentError if it is something else.
    template <class T>
    T get(const char* name, T standard = {}) const
    {
        const auto it = arguments.find(name);
        if (it == arguments.end() || it->is_null()) return standard;
        try {
            return it->template get<T>();
        } catch (const ve::Json::exception&) {
            throw AgentError(std::string(name) + " can't be " + it->dump().substr(0, 200));
        }
    }
    /// Whether an argument is there.
    bool has(const char* name) const { return arguments.contains(name) && !arguments[name].is_null(); }
};

/// Takes agents' calls while they are allowed to work the editor (agentsAllowed()).
class AgentServer : public QObject {
public:
    using Handler = std::function<AgentAnswer(AgentCall&)>;

    /// Nobody can connect before start().
    explicit AgentServer(Shell& shell);
    ~AgentServer() override;

    /// Says what a tool does.
    /// @param whileDialog it can also be used while a dialog waits for an answer
    void handle(const std::string& tool, Handler handler, bool whileDialog = false);
    /// Says that a tool's calls use what there is only one of (the view, the game's time): while one goes on, the next waits.
    /// @param when which of its calls do (empty: all)
    void oneAtATime(const std::string& tool, std::function<bool(const AgentCall&)> when = {}) { m_takeTurns[tool] = std::move(when); }
    /// Whether a tool has a handler.
    bool handles(const std::string& tool) const { return m_handlers.contains(tool); }
    /// Lets agents in, now or as soon as they are allowed, and out again when they no longer are.
    void start();
    /// Whether an agent is connected.
    bool connected() const;
    /// Runs a tool and waits for its answer, for tests: frames go on meanwhile.
    AgentResult callNow(const std::string& tool, ve::Json arguments);
    /// Whether an agent's call is running something now (a command, a button).
    bool acting() const { return !m_running.empty(); }

private:
    struct Client;
    struct Call;
    bool takesTurns(const Call& call) const; ///< oneAtATime() is meant for it
    void look();
    void open();
    void close();
    void connect();
    void read(const std::shared_ptr<Client>& client);
    void take(const std::shared_ptr<Client>& client, const ve::Json& message);
    void begin(const std::shared_ptr<Call>& call);
    void step(bool dialog);
    void finish(const std::shared_ptr<Call>& call, const AgentResult& result);
    void watch();
    void leave();

    Shell& m_shell;
    std::map<std::string, std::pair<Handler, bool>> m_handlers;
    std::map<std::string, std::function<bool(const AgentCall&)>> m_takeTurns; ///< oneAtATime()
    QLocalServer* m_server = nullptr;
    QTimer* m_watch;
    std::string m_token;
    AgentLink m_link; ///< what the project's file for agents says of this editor
    std::vector<std::shared_ptr<Client>> m_clients;
    std::vector<std::shared_ptr<Call>> m_waiting; ///< not begun: one begins at a time
    std::vector<std::shared_ptr<Call>> m_steps;   ///< answer later
    std::vector<std::shared_ptr<Call>> m_running; ///< their handlers are being run, each inside the one before
    bool m_owned = false;                         ///< an agent started this editor for itself (VEDITOR_MCP_OWNED)
    QObject* m_hides = nullptr;                   ///< keeps dialogs off the screen in a run without a window
    bool m_looked = false;                        ///< the file for the agents was written once
    double m_alone = 0.0;                         ///< when the last agent left (seconds, steady clock)
};

/// The question, dialog or menu that is open, as the dialog tool gives it; null = none.
ve::Json openDialog(Shell& shell);
/// Rounded to what a float holds, so that 0.3 doesn't read 0.30000001192092896.
ve::Json tidy(ve::Json value);
/// How long the program runs (s).
double agentClock();

/// Every tool's handler.
void addAgentTools(AgentServer& server, Shell& shell);
void addAgentEditor(AgentServer& server, Shell& shell); ///< Status, commands, waiting, problems (AgentEditor.cpp).
void addAgentPanels(AgentServer& server, Shell& shell); ///< Panels and dialogs (AgentPanels.cpp).
void addAgentScene(AgentServer& server, Shell& shell);  ///< Types, the scene, terrain (AgentScene.cpp).
void addAgentAssets(AgentServer& server, Shell& shell); ///< Assets and the World Builder (AgentAssets.cpp).
void addAgentView(AgentServer& server, Shell& shell);   ///< Play, input, camera, pictures, video (AgentView.cpp).

/// What agents can't reach: menu entries that command_list doesn't have, widgets of panels that panel_act
/// can't work, tools without a handler, types that can't be described. Empty = nothing. Opens every panel.
std::vector<std::string> agentGaps(AgentServer& server, Shell& shell);

} // namespace veditor
