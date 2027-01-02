// Project settings: the game's window, its effects and the renderer's options.
// An edit shows in the view and is saved when it ends (ProjectSettings).

#include "Form.hpp"
#include "Session.hpp"
#include "Shell.hpp"

#include <ve/app/VideoSettings.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Renderer.hpp>
#include <vfx/Vfx.hpp>

#include <QLabel>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace veditor {

namespace {

using ve::FieldInfo;
using ve::FieldKind;
using ve::Json;

class SettingsPanel : public QWidget {
public:
    explicit SettingsPanel(Shell& shell) : m_shell(shell), m_session(shell.session()), m_project(shell.session().project())
    {
        auto* about = new QLabel("Settings for the whole game. Sky, clouds and fog belong to each scene: see Scene > Environment.");
        about->setObjectName("dim");
        about->setWordWrap(true);
        m_restart = new QLabel("Some changes appear in the editor after a restart. The game uses them right away.");
        m_restart->setObjectName("notice");
        m_restart->setWordWrap(true);
        m_restart->hide();
        m_error = new QLabel;
        m_error->setObjectName("problem");
        m_error->setWordWrap(true);
        m_error->hide();
        auto* tabs = new QTabWidget;
        tabs->setObjectName("settingsTabs");
        tabs->setDocumentMode(true);
        tabs->tabBar()->setDrawBase(false);
        for (Form** form : {&m_game, &m_effects, &m_renderer}) {
            *form = new Form(shell);
            (*form)->onDone = [this] { apply(); };
        }
        tabs->addTab(m_game, "Game");
        tabs->addTab(m_effects, "Effects");
        tabs->addTab(m_renderer, "Graphics");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* top = new QVBoxLayout;
        top->setContentsMargins(12, 10, 12, 6);
        for (QLabel* label : {about, m_restart, m_error}) top->addWidget(label);
        layout->addLayout(top);
        layout->addWidget(tabs, 1);
        fillEffects();
        fillRenderer();
        shell.every(0.25, this, [this] { refresh(); });
    }

private:
    void apply()
    {
        const bool saved = m_session.settings().apply();
        m_error->setVisible(!saved);
        if (!saved) m_error->setText("Settings could not be saved: " + QString::fromStdString(m_session.settings().error()));
        m_restart->setVisible(m_needsRestart);
    }

    void refresh()
    {
        if (std::exchange(m_session.settings().open, false)) m_shell.showPanel("settings");
        if (!isVisible()) return;
        // (The list of scenes is part of the page.)
        std::vector<std::string> scenes = m_shell.editor().listAssets(".json");
        std::erase_if(scenes, [](const std::string& p) { return p.rfind("scenes/", 0) != 0; });
        if (std::find(scenes.begin(), scenes.end(), m_project.startScene) == scenes.end()) scenes.insert(scenes.begin(), m_project.startScene);
        if (scenes != m_scenes && !m_game->busy()) {
            m_scenes = std::move(scenes);
            fillGame();
        }
        for (Form* form : {m_game, m_effects, m_renderer})
            if (form->isVisible()) form->refresh();
    }

    void fillGame()
    {
        ve::GameProject& p = m_project;
        m_game->clear();
        m_game->addValue({.label = "Name",
                          .field = {.name = "name", .kind = FieldKind::String, .tooltip = "Used for the window title, the packaged program, and the folder with players' saves and settings."},
                          .get = [&p] { return Json(p.name); },
                          .set = [&p](const Json& v) {
                              if (const std::string name = QString::fromStdString(v.get<std::string>()).trimmed().toStdString(); !name.empty()) p.name = name;
                          }});
        m_game->addValue({.label = "Start scene", .field = {.name = "startScene", .kind = FieldKind::Enum, .enumNames = m_scenes, .tooltip = "Scene the game opens with."},
                          .get = [this, &p] { return Json(int(std::find(m_scenes.begin(), m_scenes.end(), p.startScene) - m_scenes.begin())); },
                          .set = [this, &p](const Json& v) { p.startScene = m_scenes[v.get<size_t>()]; }});
        m_game->addSection("Window");
        m_game->addValue({.label = "Window mode",
                          .field = {.name = "windowMode", .kind = FieldKind::Enum, .enumNames = {"Windowed", "Borderless", "Fullscreen"},
                                    .tooltip = "How the game starts for a new player. Borderless fills the screen at desktop resolution, Fullscreen can change the resolution."},
                          .get = [&p] { return Json(int(p.windowMode)); },
                          .set = [&p](const Json& v) { p.windowMode = ve::WindowMode(v.get<int>()); }});
        auto sized = [&p] { return p.windowMode != ve::WindowMode::Borderless; };
        m_game->addValue({.label = "Match display resolution", .field = {.name = "automatic", .kind = FieldKind::Bool, .tooltip = "Uses the player's display resolution in fullscreen, or three quarters of it in a window."},
                          .get = [&p] { return Json(p.width == 0); },
                          .set = [&p](const Json& v) {
                              p.width = v.get<bool>() ? 0 : 1600;
                              p.height = v.get<bool>() ? 0 : 900;
                          },
                          .enabled = sized});
        auto size = [&](const char* label, const char* name, int& value, float least) {
            m_game->addValue({.label = label, .field = {.name = name, .kind = FieldKind::Int, .min = 0.0f, .max = 16384.0f, .speed = 1.0f, .unit = "px", .tooltip = "Size of the game's window in pixels."},
                              .get = [&value] { return Json(value); },
                              .set = [&value, least](const Json& v) { value = std::max(int(least), v.get<int>()); },
                              .enabled = [&p, sized] { return sized() && p.width != 0; }});
        };
        size("Width", "width", p.width, 320.0f);
        size("Height", "height", p.height, 180.0f);
        m_game->refresh();
    }

    void fillEffects()
    {
        ve::GameProject& p = m_project;
        m_effects->addValue({.label = "Sky and effects", .field = {.name = "effects", .kind = FieldKind::Bool, .tooltip = "Draws the sky, clouds, fog and the effects below. Off leaves a black background."},
                             .get = [&p] { return Json(p.effects); },
                             .set = [this, &p](const Json& v) {
                                 p.effects = v.get<bool>();
                                 m_needsRestart = true;
                             }});
        m_effects->addSection("Effects");
        for (const vfx::ProjectPass& pass : vfx::projectPasses()) {
            auto note = [this, name = pass.name] {
                const ve::RenderPass* running = m_shell.engine().renderer().graph().findPass(name);
                return running && running->enabled ? QString("%1 ms").arg(double(running->gpuTimeMs), 0, 'f', 2) : QString();
            };
            m_effects->addValue({.label = QString::fromStdString(pass.name), .field = {.name = "pass." + pass.name, .kind = FieldKind::Bool, .tooltip = pass.tooltip + "\nThe number is its GPU time per frame in the current view."},
                                 .get = [&p, pass] {
                                     const auto it = p.passes.find(pass.name);
                                     return Json(it != p.passes.end() ? it->second : pass.standard);
                                 },
                                 .set = [&p, name = pass.name](const Json& v) { p.passes[name] = v.get<bool>(); },
                                 .enabled = [&p] { return p.effects; }, .note = note, .standard = Json(pass.standard)});
        }
    }

    void fillRenderer()
    {
        static const ve::RendererSettings defaults;
        std::string group;
        for (const ve::VideoSetting& s : ve::videoSettings()) {
            if (s.group != group) m_renderer->addSection(QString::fromStdString(group = s.group));
            using Kind = ve::VideoSetting::Kind;
            const bool choice = s.kind == Kind::Choice;
            // (A choice is a string in files, and an index in the list.)
            auto shown = [&s, choice](const ve::RendererSettings& from) {
                const Json v = s.get(from);
                return choice ? Json(int(std::find(s.choices.begin(), s.choices.end(), v.get<std::string>()) - s.choices.begin())) : v;
            };
            FieldInfo field{.name = s.key, .kind = s.kind == Kind::Bool ? FieldKind::Bool : s.kind == Kind::Int ? FieldKind::Int : choice ? FieldKind::Enum : FieldKind::Float,
                            .min = s.min, .max = s.max, .speed = s.kind == Kind::Int ? 0.1f : (s.max - s.min) * 0.002f, .enumNames = s.names, .unit = s.unit, .zero = s.zero,
                            .tooltip = s.tooltip + (s.restart ? "\nTakes effect after the editor is restarted." : "")};
            m_renderer->addValue({.label = QString::fromStdString(s.label), .field = std::move(field), .get = [this, shown] { return shown(m_project.renderer); },
                                  .set = [this, &s, choice](const Json& v) {
                                      s.set(m_project.renderer, choice ? Json(s.choices[v.get<size_t>()]) : v);
                                      m_needsRestart |= s.restart;
                                  },
                                  .enabled = [this, &s] { return !s.usable || s.usable(m_project.renderer); },
                                  .standard = shown(defaults)});
        }
    }

    Shell& m_shell;
    Session& m_session;
    ve::GameProject& m_project;
    QLabel *m_restart, *m_error;
    Form *m_game, *m_effects, *m_renderer;
    std::vector<std::string> m_scenes;
    bool m_needsRestart = false;
};

} // namespace

void addSettings(Shell& shell)
{
    shell.addPanel({.id = "settings", .title = "Project settings", .area = Area::Window, .make = [](Shell& s) { return new SettingsPanel(s); }});
}

} // namespace veditor
