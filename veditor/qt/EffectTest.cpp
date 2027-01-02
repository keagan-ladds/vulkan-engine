#include "EffectTest.hpp"

#include "AssetDrag.hpp"
#include "GameRun.hpp"
#include "Session.hpp"
#include "Shell.hpp"
#include "Viewport.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/Area.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDropEvent>
#include <QMimeData>

#include <cstdio>
#include <filesystem>
#include <memory>

namespace veditor {

namespace {

namespace fs = std::filesystem;
using ve::Json;

constexpr const char* kFile = "effects/test.effect";
int g_result = 1;

class EffectTest : public QObject {
public:
    explicit EffectTest(Shell& shell) : QObject(&shell), m_shell(shell), m_editor(shell.editor())
    {
        // (Real seconds between the steps: the panels follow the file a few times a second.)
        shell.every(0.25, this, [this] {
            if (!m_shell.engine().loading() && !m_editor.scenePath().empty()) step();
        });
        // (Time runs faster than the steps without a screen: an effect can be over between two.)
        shell.every(0.0, this, [this] {
            if (m_editor.mode() == ve::Editor::Mode::Play) m_most = std::max(m_most, alive());
        });
    }

private:
    void check(const char* what, bool ok, const std::string& detail = {})
    {
        std::fprintf(stderr, "[veditor]   %s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
        m_failed |= !ok;
    }
    /// Repeats the step until `done`, for a minute at most.
    bool waitFor(bool done)
    {
        if (done || ++m_tries > 240) {
            m_tries = 0;
            return false;
        }
        --m_step;
        return true;
    }
    template <class T>
    T* in(const char* panel, const QString& name) { return m_shell.panel(panel)->findChild<T*>(name); }
    bool click(const char* panel, const QString& name)
    {
        auto* b = in<QAbstractButton>(panel, name);
        if (b) b->click();
        return b != nullptr;
    }
    /// Something that plays, as a file.
    static Json example()
    {
        const vfx::ParticleEmitter e;
        return vfx::effectOf(e);
    }
    uint32_t alive()
    {
        const auto* pass = m_shell.engine().renderer().graph().findPass<vfx::EffectSpritePass>();
        return pass ? pass->pool()->alive() : 0;
    }
    const vfx::EffectPlayer* player()
    {
        const vfx::EffectPlayer* found = nullptr;
        m_shell.engine().scene().forEachActive<vfx::EffectPlayer>([&](vfx::EffectPlayer& p) { found = &p; });
        return found;
    }
    void step()
    {
        switch (m_step++) {
        case 0:
            // (In the effect editor itself, which this run doesn't start: EffectEditorTest.cpp.)
            m_shell.setOpener(".effect", [this](const std::string& path) { m_opened = path; });
            if (waitFor(m_shell.session().build().state() == CodeBuild::State::Unsupported || ve::TypeRegistry::get().find("Project lift"))) return;
            check("the effect editor is there to be started", fs::exists(programFolder() / effectEditorProgram()));
            check("a new effect", m_editor.createAsset(kFile, example()));
            m_editor.openAsset(kFile);
            break;
        case 1: {
            if (waitFor(!m_opened.empty())) return;
            check("opening one opens the effect editor", m_opened == kFile, m_opened);
            // Into the scene.
            QWidget* view = m_shell.panel("scene");
            const QPoint at(view->width() / 2, view->height() * 2 / 3);
            const std::unique_ptr<QMimeData> data(assetDragData(kFile));
            QDragEnterEvent enter(at, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view, &enter);
            QDragMoveEvent move(at, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view, &move);
            QDropEvent let(at, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view, &let);
            const auto* placed = player();
            check("dragged into the view, it is placed", placed && placed->effect == kFile);
            break;
        }
        case 2:
            m_shell.action("game.play")->trigger();
            break;
        case 3: {
            const auto* placed = player();
            if (waitFor(placed && m_most > 0)) return;
            check("and plays in the game", m_editor.mode() == ve::Editor::Mode::Play && placed && m_most > 0, std::to_string(m_most) + " particles");
            m_shell.action("game.play")->trigger();
            break;
        }
        case 4: {
            if (waitFor(m_editor.mode() == ve::Editor::Mode::Edit)) return;
            // A fire as it was made before there were effect files.
            ve::GameObject& o = m_shell.engine().scene().spawn("Old fire");
            o.persistent = true;
            o.addComponent<vfx::Fire>().persistent = true;
            m_editor.select(&o);
            m_old = &o;
            break;
        }
        case 5:
            if (waitFor(in<QAbstractButton>("inspector", "toEffect"))) return;
            m_opened.clear();
            check("a fire can become an effect file", click("inspector", "toEffect"));
            break;
        case 6: {
            constexpr const char* kMade = "effects/old_fire.effect";
            const auto* p = m_old ? m_old->getComponent<vfx::EffectPlayer>() : nullptr;
            if (waitFor(p && p->playing())) return;
            const Json made = *ve::DataAssets::get(kMade);
            check("it has the fire's flames, and plays them", p && p->playing() && made.contains("layers") && made["layers"].size() == 2 && !m_old->getComponent<vfx::Fire>()->enabled, made.dump().substr(0, 120));
            check("and the effect editor opens with it", m_opened == kMade, m_opened);
            m_old->destroy();
            m_old = nullptr;
            // An effect over an area, tried on in the editor.
            ve::GameObject& o = m_shell.engine().scene().spawn("Area");
            o.persistent = true;
            auto& a = o.addComponent<vfx::AreaEffect>();
            a.persistent = true;
            a.effect = kMade;
            a.tryRadius = 4.0f;
            m_old = &o;
            break;
        }
        case 7: {
            const auto* a = m_old->getComponent<vfx::AreaEffect>();
            if (waitFor(a->playing() && alive() > 0)) return;
            check("an effect is tried on over an area", a->playing() && alive() > 0, std::to_string(alive()) + " particles");
            break;
        }
        case 8: return finish();
        default: break;
        }
    }

    void finish()
    {
        std::fprintf(stderr, "[veditor] %s effects\n", m_failed ? "FAIL" : "PASS");
        g_result = m_failed ? 1 : 0;
        m_step = 1000;
        m_editor.exitProgram();
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    int m_step = 0, m_tries = 0;
    uint32_t m_most = 0; ///< particles in Play
    std::string m_opened; ///< what the effect editor was asked to show
    ve::GameObject* m_old = nullptr;
    bool m_failed = false;
};

} // namespace

void startEffectTest(Shell& shell) { new EffectTest(shell); }
int effectTestResult() { return g_result; }

} // namespace veditor
