// The agents' tools for the editor itself: what it is doing, its commands, waiting, what is wrong.

#include "AgentServer.hpp"
#include "AgentValues.hpp"
#include "Session.hpp"
#include "Shell.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/GameObject.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <QAction>
#include <QMenu>
#include <QTextDocumentFragment>

#include <algorithm>

namespace veditor {

using ve::Json;
using Mode = ve::Editor::Mode;

std::string agentPlain(const QString& text)
{
    if (Qt::mightBeRichText(text)) return QTextDocumentFragment::fromHtml(text).toPlainText().trimmed().toStdString();
    return QString(text).remove('&').section('\t', 0, 0).trimmed().toStdString();
}

std::string agentBusy(Shell& shell)
{
    ve::Engine& engine = shell.engine();
    if (engine.loading() || engine.loadStepsPending()) return "loading: " + engine.loadStatus();
    if (!shell.session().opened()) return "opening the project";
    if (const auto compiles = engine.renderer().compileStatus(); compiles.busy()) return "compiling " + std::to_string(compiles.pipelinesPending + compiles.shadersPending) + " shaders";
    if (const ve::Terrain* ground = ve::Terrain::find(engine.scene()); ground && ground->version() == 0) return "making the terrain";
    if (const auto* streamer = ve::WorldStreamer::find(engine.scene()); streamer && streamer->stats().pending > 0) return "streaming " + std::to_string(streamer->stats().pending) + " objects";
    return {};
}

namespace {

struct Listed {
    std::string id;
    Json about;
    std::function<void()> run;
};

/// The entries of a menu that is filled as it opens.
void listMenu(const QMenu& menu, const std::string& id, const std::string& path, const std::shared_ptr<QMenu>& keep, std::vector<Listed>& out)
{
    for (QAction* a : menu.actions()) {
        if (a->isSeparator()) continue;
        const std::string text = agentPlain(a->text());
        if (a->menu()) {
            listMenu(*a->menu(), id + "/" + text, path + "/" + text, keep, out);
            continue;
        }
        Json j{{"id", id + "/" + text}, {"menu", path}, {"text", text}};
        if (!a->isEnabled()) j["enabled"] = false;
        if (a->isCheckable()) j["on"] = a->isChecked();
        out.push_back({id + "/" + text, std::move(j), [keep, a] { a->trigger(); }});
    }
}

std::vector<Listed> commandsOf(Shell& shell)
{
    std::vector<Listed> all;
    for (const Command& c : shell.commands()) {
        if (c.fill) {
            const auto menu = std::make_shared<QMenu>();
            c.fill(*menu);
            // "File", "Open project" -> "file.open-project"
            const std::string id = (c.menu.toLower().replace('/', '.') + "." + c.text.toLower().replace(' ', '-')).toStdString();
            listMenu(*menu, id, (c.menu + "/" + c.text).toStdString(), menu, all);
            continue;
        }
        Json j{{"id", c.id.toStdString()}, {"menu", c.menu.toStdString()}, {"text", agentPlain(c.label ? c.label() : c.text)}};
        if (!c.tip.isEmpty()) j["about"] = c.tip.toStdString();
        if (!c.shortcut.isEmpty()) j["shortcut"] = c.shortcut.toString().toStdString();
        if (c.enabled && !c.enabled()) j["enabled"] = false;
        if (c.checked) j["on"] = c.checked();
        all.push_back({c.id.toStdString(), std::move(j), c.run});
    }
    for (const Panel& p : shell.panels()) {
        const std::string id = "window." + p.id.toStdString();
        const bool shown = shell.panelVisible(p.id);
        all.push_back({id, {{"id", id}, {"menu", "Window"}, {"text", p.title.toStdString()}, {"on", shown}, {"about", "Shows or hides the panel"}}, [&shell, id = p.id] { shell.togglePanel(id); }});
    }
    return all;
}

Json problemJson(const Problem& p)
{
    Json j{{"level", p.error ? "error" : "warning"}, {"text", p.text}};
    if (!p.where.empty()) j["where"] = p.where;
    if (!p.file.empty()) j["file"] = QString::fromStdWString(p.file.generic_wstring()).toStdString();
    if (p.line > 0) j["line"] = p.line;
    if (!p.details.empty()) j["details"] = p.details;
    return j;
}

const char* modeName(Shell& shell) { return shell.editor().mode() == Mode::Play ? "play" : shell.session().game().running() ? "standalone" : "edit"; }

Json statusOf(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    Session& session = shell.session();
    Json j{{"open", true}, {"project", {{"name", session.project().name}, {"folder", QString::fromStdWString(session.project().folder.generic_wstring()).toStdString()}, {"startScene", session.project().startScene}}},
           {"mode", modeName(shell)}, {"scene", {{"path", ed.scenePath()}, {"unsaved", ed.unsavedChanges()}}}};
    if (ve::env::flag("VE_HEADLESS")) j["headless"] = true;
    if (const std::string busy = agentBusy(shell); !busy.empty()) j["busy"] = busy;
    if (const auto files = ve::Editor::unsavedAssets(); !files.empty()) j["unsavedAssets"] = files;
    j["selection"] = Json::array();
    for (const ve::GameObject* o : ed.selection()) {
        if (j["selection"].size() >= 20) break;
        j["selection"].push_back({{"id", agentId(*o)}, {"name", o->name()}});
    }
    if (!ed.undoLabel().empty()) j["undo"] = ed.undoLabel();
    j["code"] = session.codeState();
    const auto view = ed.view();
    j["camera"] = {{"position", agentJson(view.position)}, {"yaw", glm::degrees(view.yaw)}, {"pitch", glm::degrees(view.pitch)}};
    if (const Activity a = session.activity(); a.kind != Activity::Kind::None) j["activity"] = a.text;
    if (const auto problems = session.problems(); !problems.empty()) j["problems"] = problems.size();
    if (const std::string said = ed.status(); !said.empty()) j["message"] = said;
    if (ed.mode() == Mode::Play && shell.engine().time().timeScale == 0.0f) j["paused"] = true;
    if (Json dialog = openDialog(shell); !dialog.is_null()) j["dialog"] = std::move(dialog);
    return j;
}

} // namespace

void addAgentEditor(AgentServer& server, Shell& shell)
{
    server.handle("editor_status", [&shell](AgentCall&) -> AgentAnswer { return AgentResult{statusOf(shell)}; }, true);

    server.handle("command_list", [&shell](AgentCall& call) -> AgentAnswer {
        const std::string search = call.get<std::string>("search");
        Json commands = Json::array();
        for (Listed& c : commandsOf(shell)) {
            std::string text;
            for (const char* key : {"id", "menu", "text", "about"}) text += c.about.value(key, "") + " ";
            if (search.empty() || agentMatches(search, text)) commands.push_back(std::move(c.about));
        }
        return AgentResult{{{"commands", std::move(commands)}}};
    });

    server.handle("command_run", [&shell](AgentCall& call) -> AgentAnswer {
        const std::string id = call.get<std::string>("id");
        std::vector<Listed> all = commandsOf(shell);
        const auto it = std::find_if(all.begin(), all.end(), [&](const Listed& c) { return c.id == id; });
        if (it == all.end()) throw AgentError("There is no command \"" + id + "\": command_list lists them");
        if (!it->about.value("enabled", true)) throw AgentError("\"" + it->about.value("text", id) + "\" can't be used now");
        // What it asks may come a few frames later (closing the window).
        call.whileDialog = true;
        call.step = [&shell, id, from = agentClock()]() -> AgentAnswer {
            Json dialog = openDialog(shell);
            if (dialog.is_null() && agentClock() - from < 0.25) return std::nullopt;
            Json j{{"done", id}};
            if (const std::string said = shell.editor().status(); !said.empty()) j["message"] = said;
            if (!dialog.is_null()) j["dialog"] = std::move(dialog);
            return AgentResult{std::move(j)};
        };
        const auto run = it->run;
        run();
        return std::nullopt;
    });

    server.handle("wait", [&shell](AgentCall& call) -> AgentAnswer {
        const std::string until = call.get<std::string>("until");
        const int frames = call.get<int>("frames", 0);
        const bool timed = call.has("seconds");
        const double limit = std::clamp(call.get<double>("seconds", until.empty() ? 0.0 : 120.0), 0.0, 1800.0);
        if (until.empty() && frames <= 0 && !timed) throw AgentError("Say what to wait for: until, frames or seconds");
        // What it still waits for; "" = nothing more.
        std::function<std::string()> left;
        Session& session = shell.session();
        const auto code = [&session, looks = session.build().unchangedLooks()] { return session.codeSettled(looks) ? std::string() : std::string("the code is being built"); };
        if (until == "idle")
            left = [&shell, &session, code] {
                if (std::string busy = agentBusy(shell); !busy.empty()) return busy;
                if (session.package().running()) return std::string("the game is being packaged");
                if (shell.editor().bakingTerrainMaps()) return std::string("the terrain's maps are being baked");
                if (worldBaking(shell)) return std::string("the world is being baked");
                return code();
            };
        else if (until == "loaded")
            left = [&shell, &session] {
                if (shell.engine().loading() || shell.engine().loadStepsPending() || !session.opened()) return "loading: " + shell.engine().loadStatus();
                // (The question about unsaved work comes a moment later: whoever asks should see it.)
                return std::string(session.askRecovery() && openDialog(shell).is_null() ? "unsaved work of an earlier time" : "");
            };
        else if (until == "code") left = code;
        else if (until == "packaged") left = [&session] { return session.package().running() ? session.package().status() : std::string(); };
        else if (until == "world_baked") left = [&shell] { return std::string(worldBaking(shell) ? "the world is being baked" : ""); };
        else if (until == "maps_baked") left = [&shell] { return std::string(shell.editor().bakingTerrainMaps() ? "the terrain's maps are being baked" : ""); };
        else if (until == "stopped") left = [&shell] { return std::string(modeName(shell)) == "edit" ? std::string() : std::string("the game is running"); };
        else if (!until.empty()) throw AgentError("until has to be idle, loaded, code, packaged, world_baked, maps_baked or stopped");
        call.step = [&shell, progress = call.progress, until, frames, timed, limit, left, from = agentClock(), counted = 0, quiet = 0, told = 0.0]() mutable -> AgentAnswer {
            const double seconds = agentClock() - from;
            ++counted;
            const auto answer = [&](bool done, const std::string& why) {
                Json j = statusOf(shell);
                j["done"] = done;
                j["seconds"] = seconds;
                if (!why.empty()) j["stillWaitingFor"] = why;
                return AgentResult{std::move(j)};
            };
            if (!left) return (frames > 0 && counted >= frames) || (timed && seconds >= limit) ? AgentAnswer(answer(true, "")) : std::nullopt;
            const std::string waits = left();
            quiet = waits.empty() ? quiet + 1 : 0;
            if (quiet >= 5) return answer(true, "");
            if (seconds >= limit) return answer(false, waits);
            if (seconds - told > 1.0) {
                told = seconds;
                progress(seconds / (seconds + 30.0), waits);
            }
            return std::nullopt;
        };
        return std::nullopt;
    });

    server.handle("problems", [&shell](AgentCall& call) -> AgentAnswer {
        Session& session = shell.session();
        Json j{{"code", session.codeState()}, {"problems", Json::array()}};
        for (const Problem& p : session.problems()) j["problems"].push_back(problemJson(p));
        if (session.safeStart()) j["safeStart"] = "The code wasn't loaded: the editor ended badly while it ran last time. Change it, or load it anyway in the Code panel";
        const std::string level = call.get<std::string>("level", "trace");
        const std::vector<std::string> levels{"trace", "info", "warn", "error"};
        const auto least = std::find(levels.begin(), levels.end(), level) - levels.begin();
        if (least == std::ptrdiff_t(levels.size())) throw AgentError("level has to be trace, info, warn or error");
        std::vector<ve::log::Line> lines = ve::log::history(call.get<uint64_t>("after", 0));
        const uint64_t last = lines.empty() ? call.get<uint64_t>("after", 0) : lines.back().number;
        std::erase_if(lines, [&](const ve::log::Line& l) { return std::ptrdiff_t(l.level) < least; });
        const size_t most = size_t(std::clamp(call.get<int>("lines", 40), 0, 2000));
        j["log"] = Json::array();
        for (size_t i = lines.size() - std::min(lines.size(), most); i < lines.size(); ++i) j["log"].push_back(levels[size_t(lines[i].level)] + ": " + lines[i].text);
        j["lastLine"] = last;
        const auto end = [](const std::string& text) { return text.size() <= 20000 ? text : "...\n" + text.substr(text.size() - 20000); };
        if (call.get<bool>("build", false)) j["buildOutput"] = end(session.build().output());
        if (call.get<bool>("game", false)) j["gameOutput"] = end(session.game().log());
        if (call.get<bool>("package", false)) j["package"] = {{"status", session.package().status()}, {"ok", session.package().ok()}, {"folder", QString::fromStdWString(session.package().folder().generic_wstring()).toStdString()}, {"output", end(session.package().output())}};
        return AgentResult{std::move(j)};
    }, true);
}

} // namespace veditor
