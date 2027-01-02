#include "AgentServer.hpp"

#include "AgentLink.hpp"
#include "AgentTools.hpp"
#include "Session.hpp"
#include "Settings.hpp"
#include "Shell.hpp"
#include "Viewport.hpp"

#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>

#include <QApplication>
#include <QBuffer>
#include <QImage>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>
#include <QWidget>

#include <chrono>
#include <cmath>

namespace veditor {

using ve::Json;

namespace {

constexpr qint64 kLongestMessage = 64 * 1024 * 1024;
constexpr double kAloneSeconds = 30.0;

/// In a run without a window nothing may come up on the user's screen, dialogs neither.
class KeepsHidden : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Polish || event->type() == QEvent::WindowActivate)
            if (auto* widget = qobject_cast<QWidget*>(object); widget && widget->isWindow()) widget->setAttribute(Qt::WA_DontShowOnScreen);
        return false;
    }
};

/// Qt's own file dialogs while an agent works: it can't see or answer the system's.
struct OwnDialogs {
    const bool before = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    OwnDialogs() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true); }
    ~OwnDialogs() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, before); }
};

} // namespace

struct AgentServer::Client {
    QPointer<QLocalSocket> socket;
    bool known = false; ///< it said the token
    std::string name;

    void send(const Json& message)
    {
        if (!socket) return;
        const std::string line = message.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
        socket->write(line.data(), qint64(line.size()));
        socket->flush();
    }
};

struct AgentServer::Call : AgentCall {
    std::shared_ptr<Client> client;             ///< null: callNow()'s
    std::string tool;
    int number = 0;
    std::optional<AgentResult> result;          ///< callNow()'s answer
    bool answered = false;
    QPointer<QWidget> dialogBefore;             ///< open when its handler began
};

namespace {

QWidget* modalWidget()
{
    QWidget* popup = Shell::openPopup();
    return popup ? popup : QApplication::activeModalWidget();
}

} // namespace

double agentClock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

Json tidy(Json value)
{
    if (value.is_number_float()) {
        const double v = value.get<double>();
        if (!std::isfinite(v)) return nullptr;
        return std::strtod(QByteArray::number(v, 'g', 7).constData(), nullptr);
    }
    if (value.is_structured())
        for (Json& part : value) part = tidy(std::move(part));
    return value;
}

AgentPicture agentPicture(const QImage& image)
{
    AgentPicture out{"image/png", {}};
    QBuffer buffer(&out.bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return out;
}

AgentServer::AgentServer(Shell& shell) : QObject(&shell), m_shell(shell), m_watch(new QTimer(this)), m_owned(ve::env::flag("VEDITOR_MCP_OWNED"))
{
    m_alone = agentClock();
    m_shell.every(0.0, this, [this] { step(false); });
    // Not the frames' timer: it goes on while a dialog, opened by a call, runs an event loop of its own.
    QObject::connect(m_watch, &QTimer::timeout, this, [this] { watch(); });
}

AgentServer::~AgentServer()
{
    close();
    // (Not the file of another editor that opened the same project later.)
    const auto& folder = m_shell.session().project().folder;
    std::error_code ec;
    if (const auto link = readAgentLink(folder); link && link->process == qint64(QApplication::applicationPid())) std::filesystem::remove(agentLinkFile(folder), ec);
}

void AgentServer::handle(const std::string& tool, Handler handler, bool whileDialog) { m_handlers[tool] = {std::move(handler), whileDialog}; }

void AgentServer::start()
{
    m_watch->start(15);
    look();
    auto* again = new QTimer(this);
    QObject::connect(again, &QTimer::timeout, this, [this] { look(); });
    again->start(1000);
}

// Whether agents are allowed can change at any time (veditor --mcp on | off).
void AgentServer::look()
{
    const bool allowed = agentsAllowed();
    if (std::exchange(m_looked, true) && allowed == (m_server != nullptr)) {
        // Another editor that had the same project open has closed: agents find this one again.
        const auto& folder = m_shell.session().project().folder;
        if (const auto link = readAgentLink(folder); !link || (link->process != m_link.process && !programRuns(link->process))) writeAgentLink(folder, m_link);
        if (!m_owned || connected() || agentClock() - m_alone < kAloneSeconds) return;
        ve::log::info("The agent that started this editor is gone: ending");
        leave();
        return;
    }
    allowed ? open() : close();
    // (Without agents the file still says that an editor is open, so that they can say what to do.)
    if (allowed) return;
    m_link = {.process = qint64(QApplication::applicationPid()), .headless = ve::env::flag("VE_HEADLESS")};
    writeAgentLink(m_shell.session().project().folder, m_link);
}

void AgentServer::open()
{
    if (ve::env::flag("VE_HEADLESS") && !m_hides) QApplication::instance()->installEventFilter(m_hides = new KeepsHidden(this));
    const std::string name = "veditor-" + randomToken(16);
    m_token = randomToken(32);
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption); // (nobody but this user)
    QObject::connect(m_server, &QLocalServer::newConnection, this, [this] { connect(); });
    m_link = {name, m_token, qint64(QApplication::applicationPid()), ve::env::flag("VE_HEADLESS")};
    if (m_server->listen(QString::fromStdString(name)) && writeAgentLink(m_shell.session().project().folder, m_link)) {
        ve::log::info("AI agents can work this editor (MCP); veditor --mcp off ends that");
        return;
    }
    ve::log::error("AI agents can't work this editor: {}", m_server->errorString().toStdString());
}

void AgentServer::close()
{
    if (!m_server) return;
    for (const auto& call : std::exchange(m_steps, {})) {
        if (call->stop) call->stop();
        const bool asked = call->tool == "dialog" || call->tool == "command_run"; // (File > Exit: done as it was told)
        finish(call, {{{asked ? "message" : "error", "The editor is closing, or agents are no longer allowed to work it"}}, {}, !asked});
    }
    for (const auto& client : std::exchange(m_clients, {})) {
        if (!client->socket) continue;
        client->socket->waitForBytesWritten(200);
        client->socket->deleteLater();
    }
    m_waiting.clear();
    m_server->close();
    m_server->deleteLater();
    m_server = nullptr;
}

void AgentServer::leave()
{
    m_watch->stop();
    m_shell.session().closeUnsaved();
    m_shell.session().leftAlone = true;
    m_shell.editor().exitProgram();
}

bool AgentServer::connected() const
{
    return std::any_of(m_clients.begin(), m_clients.end(), [](const auto& c) { return c->known; });
}

void AgentServer::connect()
{
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        auto client = std::make_shared<Client>();
        client->socket = socket;
        m_clients.push_back(client);
        QObject::connect(socket, &QLocalSocket::readyRead, this, [this, client] { read(client); });
        QObject::connect(socket, &QLocalSocket::disconnected, this, [this, client] {
            // Its calls end with it.
            std::erase_if(m_waiting, [&](const auto& c) { return c->client == client; });
            for (size_t i = 0; i < m_steps.size();) {
                if (m_steps[i]->client != client) {
                    ++i;
                    continue;
                }
                const auto call = m_steps[i];
                m_steps.erase(m_steps.begin() + std::ptrdiff_t(i));
                if (call->stop) call->stop();
            }
            std::erase(m_clients, client);
            m_alone = agentClock();
            if (client->socket) client->socket->deleteLater();
        });
        read(client);
    }
}

void AgentServer::read(const std::shared_ptr<Client>& client)
{
    while (client->socket && client->socket->canReadLine()) {
        const QByteArray line = client->socket->readLine();
        const Json message = Json::parse(line.constData(), line.constData() + line.size(), nullptr, false);
        if (client->known) {
            if (message.is_object()) take(client, message);
            continue;
        }
        if (!message.is_object() || message.value("token", Json()) != m_token) {
            client->socket->abort();
            return;
        }
        client->known = true;
        client->name = message.contains("client") && message["client"].is_string() ? message["client"].get<std::string>() : std::string();
        ve::log::info("An AI agent works this editor: {}", client->name.empty() ? "(no name)" : client->name);
        client->send({{"hello", true}});
    }
    if (client->socket && client->socket->bytesAvailable() > (client->known ? kLongestMessage : 4096)) client->socket->abort();
}

void AgentServer::take(const std::shared_ptr<Client>& client, const Json& message)
{
    const auto number = [&](const char* key) { return message.contains(key) && message[key].is_number_integer() ? message[key].get<int>() : 0; };
    if (const int cancel = number("cancel")) {
        std::erase_if(m_waiting, [&](const auto& c) { return c->client == client && c->number == cancel; });
        for (const auto& call : std::vector(m_steps)) {
            if (call->client != client || call->number != cancel) continue;
            std::erase(m_steps, call);
            if (call->stop) call->stop();
        }
        return;
    }
    auto call = std::make_shared<Call>();
    call->client = client;
    call->number = number("id");
    call->tool = message.contains("tool") && message["tool"].is_string() ? message["tool"].get<std::string>() : std::string();
    call->arguments = message.contains("arguments") && message["arguments"].is_object() ? message["arguments"] : Json::object();
    call->progress = [client, id = call->number](double done, const std::string& what) { client->send({{"id", id}, {"progress", done}, {"message", what}}); };
    m_waiting.push_back(std::move(call));
}

// A call's handler runs from the event loop itself and not from a timer or a socket: those wait for
// it to come back, which it may not before a dialog has been answered - by the next call.
void AgentServer::begin(const std::shared_ptr<Call>& call)
{
    const auto it = m_handlers.find(call->tool);
    if (it == m_handlers.end()) return finish(call, {"There is no tool " + call->tool, {}, true});
    if (!it->second.second)
        if (Json dialog = openDialog(m_shell); !dialog.is_null() && dialog.value("modal", false))
            return finish(call, {{{"error", "A dialog waits for an answer first: use the dialog tool"}, {"dialog", std::move(dialog)}}, {}, true});
    // (Arguments nobody reads are mistakes that would go unnoticed.)
    if (const Json* tool = agentTool(call->tool))
        for (const auto& [name, value] : call->arguments.items()) {
            const Json& known = (*tool)["inputSchema"]["properties"];
            if (!known.contains(name)) return finish(call, {"There is no argument \"" + name + "\". " + known.dump(), {}, true});
            const Json& choices = known[name].value("enum", Json::array());
            if (!value.is_null() && !choices.empty() && std::find(choices.begin(), choices.end(), value) == choices.end())
                return finish(call, {name + " can't be " + value.dump().substr(0, 200) + ", but one of " + choices.dump(), {}, true});
        }
    call->dialogBefore = modalWidget();
    m_running.push_back(call);
    AgentAnswer answer;
    {
        const OwnDialogs own;
        try {
            answer = it->second.first(*call);
        } catch (const std::exception& e) {
            answer = AgentResult{e.what(), {}, true};
        }
    }
    std::erase(m_running, call);
    if (answer) finish(call, *answer);
    else if (!call->answered) m_steps.push_back(call);
}

void AgentServer::step(bool dialog)
{
    for (const auto& call : std::vector(m_steps)) {
        if (std::find(m_steps.begin(), m_steps.end(), call) == m_steps.end()) continue; // (stopped by one before it)
        if (dialog && !call->whileDialog) continue;
        AgentAnswer answer;
        call->dialogBefore = modalWidget();
        m_running.push_back(call); // (it may open a dialog too)
        {
            const OwnDialogs own;
            try {
                answer = call->step();
            } catch (const std::exception& e) {
                answer = AgentResult{e.what(), {}, true};
                if (call->stop) call->stop();
            }
        }
        std::erase(m_running, call);
        if (call->answered) std::erase(m_steps, call);
        if (!answer) continue;
        std::erase(m_steps, call);
        finish(call, *answer);
    }
}

bool AgentServer::takesTurns(const Call& call) const
{
    const auto it = m_takeTurns.find(call.tool);
    return it != m_takeTurns.end() && (!it->second || it->second(call));
}

void AgentServer::watch()
{
    QWidget* modal = modalWidget();
    // What a call opened is its answer: it can't come back before that is dealt with.
    if (modal && !m_running.empty() && !m_running.back()->answered && m_running.back()->dialogBefore != modal) {
        const auto call = m_running.back();
        if (Json dialog = openDialog(m_shell); !dialog.is_null()) finish(call, {{{"dialog", std::move(dialog)}, {"message", "It asks something: answer with the dialog tool"}}, {}, false});
    }
    if (modal) step(true); // (frames' updates wait for the dialog)
    if (m_waiting.empty() || (!m_running.empty() && !modal)) return;
    QMetaObject::invokeMethod(this, [this] {
        const bool taken = std::any_of(m_steps.begin(), m_steps.end(), [this](const auto& c) { return takesTurns(*c); });
        const auto next = std::find_if(m_waiting.begin(), m_waiting.end(), [&](const auto& c) { return !taken || !takesTurns(*c); });
        if (next == m_waiting.end()) return;
        const auto call = *next;
        m_waiting.erase(next);
        begin(call);
    }, Qt::QueuedConnection);
}

void AgentServer::finish(const std::shared_ptr<Call>& call, const AgentResult& result)
{
    if (std::exchange(call->answered, true)) return;
    if (!call->client) {
        call->result = result;
        return;
    }
    Json content = Json::array();
    const Json data = tidy(result.data);
    if (!data.is_null()) content.push_back({{"type", "text"}, {"text", data.is_string() ? data.get<std::string>() : data.dump(-1, ' ', false, Json::error_handler_t::replace)}});
    for (const AgentPicture& p : result.pictures) content.push_back({{"type", "image"}, {"mimeType", p.type}, {"data", p.bytes.toBase64().toStdString()}});
    Json message{{"id", call->number}, {"result", {{"content", std::move(content)}}}};
    if (result.failed) message["result"]["isError"] = true;
    call->client->send(message);
}

AgentResult AgentServer::callNow(const std::string& tool, Json arguments)
{
    auto call = std::make_shared<Call>();
    call->tool = tool;
    call->arguments = std::move(arguments);
    call->progress = [](double, const std::string&) {};
    begin(call);
    while (!call->result) QApplication::processEvents(QEventLoop::AllEvents, 5);
    return *call->result;
}

void addAgentTools(AgentServer& server, Shell& shell)
{
    addAgentEditor(server, shell);
    addAgentPanels(server, shell);
    addAgentScene(server, shell);
    addAgentAssets(server, shell);
    addAgentView(server, shell);
}

} // namespace veditor
