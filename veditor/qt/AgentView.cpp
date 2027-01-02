// The agents' tools for playing and looking: Play and Stop, input, the view's camera, pictures, videos.

#include "AgentServer.hpp"
#include "AgentValues.hpp"
#include "Session.hpp"
#include "Shell.hpp"
#include "VideoFile.hpp"
#include "Viewport.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Time.hpp>
#include <ve/core/Window.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/editor/EditorInternal.hpp>
#include <ve/render/FrameCapture.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>

#include <SDL.h>

#include <QDateTime>
#include <QImage>

#include <algorithm>
#include <cmath>
#include <set>

namespace veditor {

namespace fs = std::filesystem;
using ve::Json;
using Mode = ve::Editor::Mode;

namespace {

/// What the agents' play and input tools remember between calls.
struct Playing {
    float speed = 1.0f;   ///< The time's, when it isn't paused.
    bool paused = false;
    std::set<int> keys;    ///< Held down: scancodes.
    std::set<int> buttons; ///< ... and SDL's mouse buttons.
};

void releaseAll(Viewport& view, Playing& playing)
{
    for (const int key : std::exchange(playing.keys, {})) view.sendKey(key, false);
    for (const int button : std::exchange(playing.buttons, {})) view.sendMouseButton(button, false);
}

/// Where a picture is taken from.
struct Pose {
    glm::vec3 position{0.0f};
    float yaw = 0.0f, pitch = 0.0f; ///< Radians, as Editor::View.
};

/// Turned towards a place.
Pose lookingAt(const glm::vec3& from, const glm::vec3& at, const Pose& otherwise)
{
    const glm::vec3 d = at - from;
    if (glm::length(d) < 1e-4f) return {from, otherwise.yaw, otherwise.pitch};
    const float flat = std::hypot(d.x, d.z);
    return {from, flat > 1e-4f ? std::atan2(-d.x, -d.z) : otherwise.yaw, std::clamp(std::atan2(d.y, flat), -1.55f, 1.55f)};
}

/// A camera of the agent's own, for as long as it is needed: goes before every other one.
class OwnCamera {
public:
    OwnCamera(ve::Engine& engine, const Pose& pose, float fov) : m_engine(engine)
    {
        auto& object = engine.scene().spawn("Agent Camera");
        object.hideInHierarchy = true;
        object.runInEditor = true;
        auto& camera = object.addComponent<ve::Camera>();
        camera.priority = 2000000;
        camera.farPlane = 6000.0f;
        camera.fovDegrees = fov;
        m_id = object.id();
        move(pose);
    }
    ~OwnCamera()
    {
        if (auto* object = m_engine.scene().findById(m_id)) object->destroy();
    }
    OwnCamera(const OwnCamera&) = delete;
    OwnCamera& operator=(const OwnCamera&) = delete;
    void move(const Pose& pose)
    {
        auto* object = m_engine.scene().findById(m_id);
        if (!object) throw AgentError("Another scene was opened meanwhile");
        object->transform().setPosition(pose.position);
        object->transform().setRotation(glm::quat(glm::vec3(pose.pitch, pose.yaw, 0.0f)));
    }

private:
    ve::Engine& m_engine;
    uint64_t m_id = 0;
};

/// The view as it is now: the game's camera while playing, else the editor's.
Pose poseNow(Shell& shell)
{
    if (shell.editor().mode() == Mode::Play)
        if (const ve::Camera* camera = shell.engine().scene().mainCamera()) {
            const ve::Transform& t = camera->transform();
            return lookingAt(t.position(), t.position() + t.forward(), {});
        }
    const auto view = shell.editor().view();
    return {view.position, view.yaw, view.pitch};
}

Json poseJson(const Pose& p) { return {{"position", agentJson(p.position)}, {"yaw", glm::degrees(p.yaw)}, {"pitch", glm::degrees(p.pitch)}}; }

/// From where an object is seen whole, from the side the view is on.
Pose showing(Shell& shell, const std::string& name, float fov, const Pose& now)
{
    ve::GameObject& o = agentObject(shell, name);
    ve::AABB b;
    if (!ve::editor_internal::subtreeBounds(o, b)) b.expand(o.transform().position());
    const float radius = std::max(glm::length(b.extents()), 0.5f);
    const Pose from{{}, now.yaw, glm::radians(-20.0f)};
    const glm::vec3 forward = glm::quat(glm::vec3(from.pitch, from.yaw, 0.0f)) * glm::vec3(0.0f, 0.0f, -1.0f);
    glm::vec3 eye = b.center() - forward * (radius / std::sin(glm::radians(fov) * 0.5f) * 1.05f);
    if (const ve::Terrain* ground = ve::Terrain::find(shell.engine().scene()); ground && ground->inBounds(eye.x, eye.z) && eye.y > ground->height(eye.x, eye.z) - radius * 4.0f) eye.y = std::max(eye.y, ground->height(eye.x, eye.z) + 1.0f);
    return lookingAt(eye, b.center(), now);
}

/// A picture that is being made. Frames may come while nobody waits any more.
using Pixels = std::shared_ptr<std::optional<ve::FramePixels>>;

QImage imageOf(const ve::FramePixels& p) { return QImage(p.rgba.data(), int(p.width), int(p.height), int(p.width) * 4, QImage::Format_RGBA8888); }

AgentPicture jpegOf(const QImage& image, int quality)
{
    const QImage rgba = image.convertToFormat(QImage::Format_RGBA8888);
    return {"image/jpeg", QByteArray::fromStdString(encodeJpeg(rgba.width(), rgba.height(), rgba.constBits(), quality))};
}

/// A new file for a picture or video, in the project's generated folder.
fs::path captureFile(Shell& shell, std::string name, const char* extension)
{
    const fs::path folder = shell.session().project().generated() / "captures";
    std::error_code ec;
    fs::create_directories(folder, ec);
    std::erase_if(name, [](char c) { return !std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_'; });
    if (name.empty()) name = QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss").toStdString();
    fs::path file = folder / (name + extension);
    for (int i = 2; fs::exists(file, ec); ++i) file = folder / (name + "-" + std::to_string(i) + extension);
    return file;
}

std::string pathText(const fs::path& path) { return QString::fromStdWString(path.generic_wstring()).toStdString(); }

/// Tells when no frames are drawn any more.
struct Patience {
    double since = agentClock();
    void check(double seconds = 60.0) const
    {
        if (agentClock() - since > seconds) throw AgentError("No frame was drawn: the editor's window is minimized, or the graphics card hangs");
    }
};

/// Plays the steps of the input tool, a frame at a time.
class InputPlayer {
public:
    InputPlayer(Shell& shell, std::shared_ptr<Playing> playing, const Json& steps) : m_shell(shell), m_playing(std::move(playing))
    {
        if (!steps.is_array()) throw AgentError("The steps of input have to be a list");
        const std::set<std::string> known{"keys", "buttons", "seconds", "move", "at", "wheel", "text", "hold", "release"};
        for (const Json& s : steps) {
            if (!s.is_object()) throw AgentError("A step of input is an object");
            for (const auto& [key, value] : s.items())
                if (!known.contains(key)) throw AgentError("A step of input has no \"" + key + "\"");
            AgentCall a;
            a.arguments = s;
            Step step;
            for (const std::string& name : a.get<std::vector<std::string>>("keys")) {
                const SDL_Scancode code = SDL_GetScancodeFromName(name.c_str());
                if (code == SDL_SCANCODE_UNKNOWN) throw AgentError("There is no key \"" + name + "\". They are called W, 1, Space, Left Shift, Left Ctrl, Return, Escape, Up, F1...");
                step.keys.push_back(int(code));
            }
            for (const std::string& name : a.get<std::vector<std::string>>("buttons")) {
                const int button = name == "left" ? SDL_BUTTON_LEFT : name == "right" ? SDL_BUTTON_RIGHT : name == "middle" ? SDL_BUTTON_MIDDLE : 0;
                if (!button) throw AgentError("buttons are left, middle and right");
                step.buttons.push_back(button);
            }
            step.seconds = std::clamp(a.get<float>("seconds", 0.0f), 0.0f, 120.0f);
            if (a.has("move")) step.move = agentVec2(s["move"], "move");
            if (a.has("at")) step.at = agentVec2(s["at"], "at");
            step.wheel = a.get<float>("wheel", 0.0f);
            step.text = a.get<std::string>("text");
            step.hold = a.get<bool>("hold", false);
            step.release = a.get<bool>("release", false);
            m_steps.push_back(std::move(step));
        }
    }

    /// Before each frame.
    /// @param dt the game time the last one took (s)
    /// @return false once everything was played and let go of
    bool frame(float dt)
    {
        Viewport& view = m_shell.viewport();
        if (m_at >= m_steps.size()) return false;
        const Step& s = m_steps[m_at];
        if (!m_down) {
            m_down = true;
            m_time = 0.0f;
            m_moved = {};
            if (s.release) releaseAll(view, *m_playing);
            if (s.at) {
                const VkExtent2D size = m_shell.engine().window().drawableSize();
                view.sendMouseMove(*s.at * glm::vec2(float(size.width), float(size.height)), {});
            }
            for (const int key : s.keys)
                if (m_playing->keys.insert(key).second) view.sendKey(key, true);
            for (const int button : s.buttons)
                if (m_playing->buttons.insert(button).second) view.sendMouseButton(button, true);
            if (s.wheel != 0.0f) view.sendWheel(s.wheel);
            if (!s.text.empty()) view.sendText(s.text);
            if (s.seconds <= 0.0f) move(s, 1.0f);
            return true;
        }
        m_time += dt;
        if (s.seconds > 0.0f) move(s, std::min(m_time / s.seconds, 1.0f));
        if (m_time < s.seconds) return true;
        if (!s.hold) {
            for (const int key : s.keys)
                if (m_playing->keys.erase(key)) view.sendKey(key, false);
            for (const int button : s.buttons)
                if (m_playing->buttons.erase(button)) view.sendMouseButton(button, false);
        }
        ++m_at;
        m_down = false;
        return true; // (a frame in which they are up)
    }

private:
    struct Step {
        std::vector<int> keys, buttons;
        float seconds = 0.0f;
        glm::vec2 move{0.0f};
        std::optional<glm::vec2> at;
        float wheel = 0.0f;
        std::string text;
        bool hold = false, release = false;
    };
    /// The mouse, up to a part of its way: whole pixels, none lost.
    void move(const Step& s, float part)
    {
        if (s.move == glm::vec2(0.0f)) return;
        const glm::vec2 to = glm::round(s.move * part);
        if (to != m_moved) m_shell.viewport().sendMouseMove(std::nullopt, to - m_moved);
        m_moved = to;
    }

    Shell& m_shell;
    std::shared_ptr<Playing> m_playing;
    std::vector<Step> m_steps;
    size_t m_at = 0;
    bool m_down = false;
    float m_time = 0.0f;
    glm::vec2 m_moved{0.0f};
};

void needsGame(Shell& shell)
{
    if (shell.editor().mode() == Mode::Play) return;
    throw AgentError(shell.session().game().running() ? "The game runs in a window of its own: tools don't reach into it. Stop it, and use play with action start" : "Nothing is being played: play with action start");
}

/// Lets a paused game run while this is there.
class Running {
public:
    Running(Shell& shell, std::shared_ptr<Playing> playing) : m_shell(shell), m_playing(std::move(playing))
    {
        if (m_playing->paused) m_shell.engine().time().timeScale = m_playing->speed;
    }
    ~Running()
    {
        if (m_playing->paused && m_shell.editor().mode() == Mode::Play) m_shell.engine().time().timeScale = 0.0f;
    }
    Running(const Running&) = delete;
    Running& operator=(const Running&) = delete;

private:
    Shell& m_shell;
    std::shared_ptr<Playing> m_playing;
};

/// The same time for every frame, while this is there.
class SteadyFrames {
public:
    SteadyFrames(ve::Engine& engine, float seconds) : m_engine(engine), m_before(engine.fixedFrameTime()) { engine.setFixedFrameTime(seconds); }
    ~SteadyFrames() { m_engine.setFixedFrameTime(m_before); }
    SteadyFrames(const SteadyFrames&) = delete;
    SteadyFrames& operator=(const SteadyFrames&) = delete;

private:
    ve::Engine& m_engine;
    float m_before;
};

/// Between four places, through the middle two (Catmull-Rom).
glm::vec3 along(const std::vector<glm::vec3>& p, float t)
{
    const float at = std::clamp(t, 0.0f, 1.0f) * float(p.size() - 1);
    const size_t i = std::min(size_t(at), p.size() < 2 ? 0 : p.size() - 2);
    const float f = at - float(i);
    const auto get = [&](std::ptrdiff_t k) { return p[size_t(std::clamp<std::ptrdiff_t>(k, 0, std::ptrdiff_t(p.size()) - 1))]; };
    const std::ptrdiff_t k = std::ptrdiff_t(i);
    const glm::vec3 a = get(k - 1), b = get(k), c = get(k + 1), d = get(k + 2);
    return 0.5f * (2.0f * b + (c - a) * f + (2.0f * a - 5.0f * b + 4.0f * c - d) * f * f + (3.0f * b - a - 3.0f * c + d) * f * f * f);
}

} // namespace

void addAgentView(AgentServer& server, Shell& shell)
{
    const auto playing = std::make_shared<Playing>();
    // (Each has the camera, the next frame's pixels or the length of a frame for itself. Stopping the game never waits.)
    for (const char* tool : {"screenshot", "video", "input"}) server.oneAtATime(tool);
    server.oneAtATime("play", [](const AgentCall& call) { return call.arguments.value("action", Json()) == "step"; });

    server.handle("play", [&shell, playing](AgentCall& call) -> AgentAnswer {
        ve::Editor& ed = shell.editor();
        Session& session = shell.session();
        ve::Engine& engine = shell.engine();
        const std::string action = call.get<std::string>("action");
        const bool runs = ed.mode() == Mode::Play || session.game().running();
        const auto state = [&shell, playing] {
            Json j{{"mode", shell.editor().mode() == Mode::Play ? "play" : shell.session().game().running() ? "standalone" : "edit"}};
            if (shell.editor().mode() == Mode::Play) j["paused"] = playing->paused, j["speed"] = playing->speed, j["gameTime"] = shell.engine().time().time;
            return j;
        };
        if (action == "start" || action == "standalone") {
            if (runs) throw AgentError("The game is running already");
            if (engine.loading()) throw AgentError("A scene is loading: wait until loaded");
            if (action == "standalone") {
                if (!GameRun::available()) throw AgentError("The program that plays it, veplayer, isn't there");
                session.playStandalone();
                if (!session.game().running()) throw AgentError("The game couldn't be started. " + ed.status());
                return AgentResult{state()};
            }
            *playing = {};
            playing->speed = std::clamp(call.get<float>("speed", 1.0f), 0.1f, 10.0f);
            shell.viewport().playQuietly(true);
            ed.play();
            call.step = [&shell, playing, state, patience = Patience(), frames = 0]() mutable -> AgentAnswer {
                patience.check(300.0);
                if (shell.editor().mode() != Mode::Play || shell.engine().loading()) return std::nullopt;
                if (++frames == 1 && playing->speed != 1.0f) shell.engine().time().timeScale = playing->speed;
                if (frames < 5) return std::nullopt; // (its objects have started)
                return AgentResult{state()};
            };
            return std::nullopt;
        }
        if (action == "stop") {
            releaseAll(shell.viewport(), *playing);
            session.stopGame();
            ed.setMode(Mode::Edit);
            shell.viewport().playQuietly(false);
            *playing = {};
            call.step = [&shell, state, frames = 0]() mutable -> AgentAnswer {
                if (++frames < 3) return std::nullopt;
                Json j = state();
                if (const std::string& how = shell.session().game().result(); !how.empty()) j["result"] = how;
                if (const auto problems = shell.session().problems(); !problems.empty()) j["problems"] = problems.size();
                return AgentResult{std::move(j)};
            };
            return std::nullopt;
        }
        needsGame(shell);
        if (call.has("speed")) playing->speed = std::clamp(call.get<float>("speed", 1.0f), 0.1f, 10.0f);
        if (action == "pause" || action == "resume") {
            playing->paused = action == "pause";
            engine.time().timeScale = playing->paused ? 0.0f : playing->speed;
            return AgentResult{state()};
        }
        if (action != "step") throw AgentError("action has to be start, stop, standalone, pause, resume or step");
        playing->paused = true;
        call.step = [&shell, state, run = std::make_shared<Running>(shell, playing), steady = std::make_shared<SteadyFrames>(engine, 1.0f / 60.0f), left = std::clamp(call.get<int>("frames", 1), 1, 10000)]() mutable -> AgentAnswer {
            if (shell.editor().mode() == Mode::Play && --left >= 0) return std::nullopt;
            run.reset();
            return AgentResult{state()};
        };
        return std::nullopt;
    });

    server.handle("input", [&shell, playing](AgentCall& call) -> AgentAnswer {
        needsGame(shell);
        auto player = std::make_shared<InputPlayer>(shell, playing, call.get<Json>("steps", Json::array()));
        shell.viewport().playQuietly(true);
        call.stop = [&shell, playing] { releaseAll(shell.viewport(), *playing); };
        call.step = [&shell, playing, player, run = std::make_shared<Running>(shell, playing), from = shell.engine().time().time]() mutable -> AgentAnswer {
            if (shell.editor().mode() == Mode::Play && player->frame(shell.engine().time().deltaTime)) return std::nullopt;
            run.reset();
            Json j{{"done", true}, {"gameSeconds", shell.engine().time().time - from}, {"camera", poseJson(poseNow(shell))}};
            if (shell.editor().mode() != Mode::Play) j["about"] = "The game ended meanwhile";
            for (const int key : playing->keys) j["held"].push_back(SDL_GetScancodeName(SDL_Scancode(key)));
            return AgentResult{std::move(j)};
        };
        return std::nullopt;
    });

    server.handle("camera", [&shell](AgentCall& call) -> AgentAnswer {
        ve::Editor& ed = shell.editor();
        if (call.arguments.empty()) return AgentResult{poseJson(poseNow(shell))};
        if (ed.mode() != Mode::Edit) throw AgentError("While the game plays its own camera is used. screenshot and video take a position of their own");
        if (call.has("frame")) {
            std::vector<ve::GameObject*> before = ed.selection(), objects;
            for (const std::string& name : call.get<std::vector<std::string>>("frame")) objects.push_back(&agentObject(shell, name));
            ed.selectMany(objects);
            ed.frameSelection();
            ed.selectMany(before);
        }
        const auto view = ed.view();
        Pose pose{view.position, view.yaw, view.pitch};
        if (call.has("position")) pose.position = agentVec3(call.arguments["position"], "position");
        if (call.has("yaw")) pose.yaw = glm::radians(call.get<float>("yaw"));
        if (call.has("pitch")) pose.pitch = glm::radians(call.get<float>("pitch"));
        if (call.has("target")) pose = lookingAt(pose.position, agentPlace(shell, call.arguments["target"], "target"), pose);
        ed.setView({pose.position, pose.yaw, pose.pitch});
        return AgentResult{poseJson(poseNow(shell))};
    });

    server.handle("screenshot", [&shell](AgentCall& call) -> AgentAnswer {
        ve::Engine& engine = shell.engine();
        const bool plays = shell.editor().mode() == Mode::Play;
        const float fov = std::clamp(call.get<float>("fov", 60.0f), 5.0f, 150.0f);
        Pose pose = poseNow(shell);
        const bool own = call.has("position") || call.has("target") || call.has("object") || call.has("fov");
        if (call.has("object")) pose = showing(shell, call.get<std::string>("object"), fov, pose);
        if (call.has("position")) pose.position = agentVec3(call.arguments["position"], "position");
        if (call.has("target")) pose = lookingAt(pose.position, agentPlace(shell, call.arguments["target"], "target"), pose);
        const int width = std::clamp(call.get<int>("width", 1280), 64, 4096), height = std::clamp(call.get<int>("height", width * 9 / 16), 64, 4096);
        const bool interface = call.get<bool>("interface", plays && !own), png = call.get<bool>("png", false), save = call.get<bool>("save", false);
        const bool waits = call.get<bool>("wait", !plays);
        if (engine.renderer().photoCaptureActive()) throw AgentError("A photo is being taken this moment: try again");

        const auto answer = [&shell, pose, png, save, width](const ve::FramePixels& pixels, const std::string& busy) {
            if (pixels.rgba.empty()) throw AgentError("This computer can't read what the window shows. Use interface: false while editing");
            QImage image = imageOf(pixels);
            Json j{{"camera", poseJson(pose)}, {"mode", shell.editor().mode() == Mode::Play ? "play" : "edit"}};
            if (!busy.empty()) j["incomplete"] = busy;
            if (save) {
                const fs::path file = captureFile(shell, {}, ".png");
                if (!ve::savePng(file, {int(pixels.width), int(pixels.height), pixels.rgba})) throw AgentError("Can't write " + pathText(file));
                j["file"] = pathText(file);
            }
            if (image.width() > width) image = image.scaledToWidth(width, Qt::SmoothTransformation);
            j["size"] = {image.width(), image.height()};
            return AgentResult{std::move(j), {png ? agentPicture(image) : jpegOf(image, 88)}};
        };
        // First the camera, then as long as things load, then the picture.
        call.step = [&shell, &engine, camera = own ? std::make_shared<OwnCamera>(engine, pose, fov) : nullptr, pixels = Pixels(), patience = Patience(), answer, plays, interface, waits, width, height, own,
                     from = agentClock(), frames = 0, quiet = 0, busy = std::string()]() mutable -> AgentAnswer {
            if (pixels) {
                if (*pixels) return answer(**pixels, busy);
                patience.check();
                return std::nullopt;
            }
            ++frames;
            busy = agentBusy(shell);
            quiet = busy.empty() ? quiet + 1 : 0;
            // (The terrain, plants and levels of detail follow the camera for some frames; so does the exposure.)
            const int settled = own ? (plays ? 8 : 40) : 2;
            if (waits && (quiet < settled || frames < settled) && agentClock() - from < 120.0) return std::nullopt;
            if (frames < settled || (!plays && !interface && engine.renderer().photoCaptureActive())) return std::nullopt; // (the user takes one)
            pixels = std::make_shared<std::optional<ve::FramePixels>>();
            patience = {};
            const auto done = [pixels](ve::FramePixels p) { *pixels = std::move(p); };
            if (plays || interface) engine.renderer().readFrame(done, interface);
            else engine.renderer().beginPhotoCapture({.width = uint32_t(width), .height = uint32_t(height), .samples = 16, .warmupFrames = 12, .path = {}, .done = done});
            return std::nullopt;
        };
        return std::nullopt;
    });

    server.handle("video", [&shell, playing](AgentCall& call) -> AgentAnswer {
        ve::Engine& engine = shell.engine();
        const bool plays = shell.editor().mode() == Mode::Play;
        struct Film {
            VideoFile file;
            fs::path path;
            int frames = 0, fps = 30, width = 0, keep = 0, at = 0;
            std::vector<glm::vec3> places, targets;
            std::vector<AgentPicture> pictures;
            std::unique_ptr<OwnCamera> camera;
            std::unique_ptr<Running> run;
            std::unique_ptr<SteadyFrames> steady;
            std::unique_ptr<InputPlayer> input;
            Pixels pixels;
            Patience patience;
            int settling = 0, quiet = 0;
            bool interface = false, finished = false;
            ~Film()
            {
                if (finished || path.empty()) return;
                file.close(); // (stopped halfway: nobody knows of it)
                std::error_code ec;
                fs::remove(path, ec);
            }
        };
        auto film = std::make_shared<Film>();
        film->fps = std::clamp(call.get<int>("fps", 30), 1, 60);
        film->frames = std::max(1, int(std::lround(std::clamp(call.get<float>("seconds", 3.0f), 0.0f, 120.0f) * float(film->fps))));
        film->width = std::clamp(call.get<int>("width", 960), 64, 1920) & ~1;
        film->keep = std::clamp(call.get<int>("frames", 4), 0, 12);
        const float fov = std::clamp(call.get<float>("fov", 60.0f), 5.0f, 150.0f);
        for (const Json& p : call.get<Json>("path", Json::array())) {
            if (!p.is_object() || !p.contains("position")) throw AgentError("A place of the path is {position, target}");
            film->places.push_back(agentVec3(p["position"], "position"));
            if (p.contains("target") && !p["target"].is_null()) film->targets.push_back(agentPlace(shell, p["target"], "target"));
        }
        if (!film->targets.empty() && film->targets.size() != film->places.size()) throw AgentError("Either every place of the path has a target, or none has");
        if (call.has("input")) {
            needsGame(shell);
            film->input = std::make_unique<InputPlayer>(shell, playing, call.arguments["input"]);
            shell.viewport().playQuietly(true);
        }
        film->interface = call.get<bool>("interface", plays && film->places.empty());
        const Pose now = poseNow(shell);
        const auto poseAt = [film = film.get(), now](float t) {
            const glm::vec3 at = along(film->places, t);
            if (!film->targets.empty()) return lookingAt(at, along(film->targets, t), now);
            // Without targets: where it goes.
            const float a = std::min(t, 0.98f);
            return film->places.size() < 2 ? Pose{at, now.yaw, now.pitch} : lookingAt(at, at + along(film->places, a + 0.02f) - along(film->places, a), now);
        };
        if (!film->places.empty() || call.has("fov")) film->camera = std::make_unique<OwnCamera>(engine, film->places.empty() ? now : poseAt(0.0f), fov);
        film->path = captureFile(shell, call.get<std::string>("name"), ".avi");
        if (film->input) call.stop = [&shell, playing] { releaseAll(shell.viewport(), *playing); };
        call.step = [&shell, &engine, playing, film, poseAt, progress = call.progress, plays, from = agentClock()]() -> AgentAnswer {
            Film& f = *film;
            if (!f.steady) { // It begins once nothing loads.
                f.quiet = agentBusy(shell).empty() ? f.quiet + 1 : 0;
                if (++f.settling < (f.camera && !plays ? 40 : 3) || (!plays && f.quiet < 5 && agentClock() - from < 120.0)) return std::nullopt;
                f.steady = std::make_unique<SteadyFrames>(engine, 1.0f / float(f.fps));
                f.run = std::make_unique<Running>(shell, playing);
            }
            if (f.pixels) {
                if (!*f.pixels) {
                    f.patience.check();
                    return std::nullopt;
                }
                const ve::FramePixels& p = **f.pixels;
                if (p.rgba.empty()) throw AgentError("This computer can't read what the window shows");
                QImage image = imageOf(p).scaledToWidth(std::min(f.width, int(p.width) & ~1), Qt::SmoothTransformation);
                if (image.height() & 1) image = image.copy(0, 0, image.width(), image.height() - 1);
                const AgentPicture jpeg = jpegOf(image, 85);
                if (f.at == 0 && !f.file.open(f.path, image.width(), image.height(), f.fps)) throw AgentError("Can't write " + pathText(f.path));
                if (!f.file.add(jpeg.bytes.toStdString())) throw AgentError("Can't write the video any further: the disk is full, or it is too long");
                // The pictures: from the first frame to the last, as far apart as they can be.
                const int kept = int(f.pictures.size());
                if (kept < f.keep && f.at >= (f.keep < 2 ? f.frames / 2 : kept * (f.frames - 1) / (f.keep - 1))) f.pictures.push_back(jpegOf(image.width() > 640 ? image.scaledToWidth(640, Qt::SmoothTransformation) : image, 80));
                f.pixels.reset();
                ++f.at;
                if (f.at % 10 == 0) progress(double(f.at) / double(f.frames), "Recording");
                const bool ended = plays && shell.editor().mode() != Mode::Play;
                if (f.at >= f.frames || ended) {
                    f.input.reset();
                    if (plays) releaseAll(shell.viewport(), *playing);
                    f.run.reset();
                    if (!f.file.close()) throw AgentError("Can't write " + pathText(f.path));
                    f.finished = true;
                    Json j{{"file", pathText(f.path)}, {"frames", f.at}, {"fps", f.fps}, {"seconds", double(f.at) / double(f.fps)}, {"size", {image.width(), image.height()}}, {"pictures", f.pictures.size()}};
                    if (ended) j["about"] = "The game ended meanwhile";
                    return AgentResult{std::move(j), std::move(f.pictures)};
                }
            }
            if (f.camera && !f.places.empty()) f.camera->move(poseAt(float(f.at) / float(std::max(f.frames - 1, 1))));
            if (f.input && !f.input->frame(1.0f / float(f.fps) * playing->speed)) f.input.reset();
            f.pixels = std::make_shared<std::optional<ve::FramePixels>>();
            f.patience = {};
            engine.renderer().readFrame([pixels = f.pixels](ve::FramePixels p) { *pixels = std::move(p); }, f.interface);
            return std::nullopt;
        };
        return std::nullopt;
    });
}

} // namespace veditor
