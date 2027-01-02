#include "EffectTest.hpp"

#include "AssetDrag.hpp"
#include "Fields.hpp"
#include "Session.hpp"
#include "Shell.hpp"
#include "Viewport.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/Area.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Fire.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDropEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>

#include <cstdio>
#include <fstream>
#include <memory>

namespace veditor {

namespace {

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
    /// Chooses from a button's menu, as it is once it opens.
    bool choose(const char* panel, const QString& button, const QString& item)
    {
        auto* b = in<QPushButton>(panel, button);
        if (!b || !b->menu()) return false;
        Q_EMIT b->menu()->aboutToShow();
        for (QAction* a : b->menu()->actions()) {
            if (a->text() == item) return a->trigger(), true;
            if (!a->menu()) continue;
            for (QAction* inner : a->menu()->actions())
                if (inner->text() == item) return inner->trigger(), true;
        }
        return false;
    }
    void mouse(QWidget* to, QEvent::Type type, QPointF at, Qt::MouseButtons held)
    {
        QMouseEvent e(type, at, to->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held, Qt::NoModifier);
        QApplication::sendEvent(to, &e);
    }
    void drag(QWidget* in, QPointF from, QPointF to)
    {
        mouse(in, QEvent::MouseButtonPress, from, Qt::LeftButton);
        for (int i = 1; i <= 4; ++i) mouse(in, QEvent::MouseMove, from + (to - from) * (i / 4.0), Qt::LeftButton);
        mouse(in, QEvent::MouseButtonRelease, to, Qt::NoButton);
    }
    static void type(FieldWidget* field, const char* number)
    {
        auto* box = field->findChild<NumberBox*>();
        box->setFocus();
        box->findChild<QLineEdit*>()->selectAll();
        for (const QChar c : QString(number) + "\r") {
            QKeyEvent e(QEvent::KeyPress, c == '\r' ? int(Qt::Key_Return) : int(c.unicode()), Qt::NoModifier, c);
            QApplication::sendEvent(box, &e);
        }
        QApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    }
    /// A command as its key runs it while a panel has the keyboard.
    void command(const char* id)
    {
        in<QWidget>("effectTimeline", "effectTracks")->setFocus();
        m_shell.refreshCommands();
        m_shell.action(id)->trigger();
    }

    static Json file() { return *ve::DataAssets::get(kFile); }
    static Json layer(size_t i)
    {
        const Json j = file();
        return j.contains("layers") && j["layers"].size() > i ? j["layers"][i] : Json::object();
    }
    static size_t layers() { return file().contains("layers") ? file()["layers"].size() : 0; }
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
    /// Where a layer's bar is on the timeline: what Tracks draws.
    QPointF onBar(QWidget* tracks, size_t row, float seconds) const
    {
        const double span = m_span * 1.1;
        return {198.0 + seconds / span * (tracks->width() - 214), 24.0 + 26.0 * double(row) + 13.0};
    }
    void grab(const char* panel, const char* name)
    {
        if (const auto dir = ve::env::get("VEDITOR_SHOTS")) m_shell.panel(panel)->grab().save(QString::fromStdString(std::string(*dir) + "/" + name + ".png"));
    }

    void step()
    {
        QWidget* tracks = in<QWidget>("effectTimeline", "effectTracks");
        switch (m_step++) {
        case 0:
            m_ownKinds = m_shell.session().build().state() != CodeBuild::State::Unsupported;
            if (waitFor(!m_ownKinds || ve::TypeRegistry::get().find("Project lift"))) return;
            check("the project's code is there", !m_ownKinds || ve::TypeRegistry::get().find("Project lift"));
            check("a new effect", m_editor.createAsset(kFile));
            m_editor.openAsset(kFile);
            break;
        case 1:
            if (waitFor(in<QAbstractButton>("effect", "button.Sparks"))) return;
            check("it opens in its own panels", m_shell.panelVisible("effect") && m_shell.panelVisible("effectTimeline"));
            check("an empty one offers the examples", click("effect", "button.Sparks"));
            break;
        case 2:
            if (waitFor(alive() > 0)) return;
            check("it is a copy of the example", layers() > 1, std::to_string(layers()));
            check("and plays in the view", alive() > 0);
            command("edit.undo");
            check("one undo step", layers() == 0);
            command("edit.redo");
            check("and back", layers() > 1);
            break;
        case 3: {
            auto* burst = in<FieldWidget>("effect", "burst");
            auto* curve = in<FieldWidget>("effect", "sizeOverLife");
            auto* colour = in<FieldWidget>("effect", "colour");
            if (!colour) colour = in<FieldWidget>("effect", "color");
            check("the layer's values have fields", burst && curve && colour);
            if (!burst || !curve || !colour) return finish();
            type(burst, "77");
            check("a number is typed", layer(0)["fields"]["burst"] == 77, layer(0)["fields"]["burst"].dump());
            auto* strip = curve->findChild<QWidget*>("curve");
            check("a curve is drawn", strip && colour->findChild<QWidget*>("gradient"));
            if (!strip) return finish();
            const Json before = layer(0)["fields"].value("sizeOverLife", Json());
            const QPointF middle(strip->width() * 0.5, 20.0);
            QMouseEvent twice(QEvent::MouseButtonDblClick, middle, strip->mapToGlobal(middle), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(strip, &twice);
            for (int i = 1; i <= 5; ++i) mouse(strip, QEvent::MouseMove, middle + QPointF(i * 2.0, i * 3.0), Qt::LeftButton);
            mouse(strip, QEvent::MouseButtonRelease, middle + QPointF(10.0, 15.0), Qt::NoButton);
            const Json now = layer(0)["fields"]["sizeOverLife"];
            check("a double click adds a point, and a drag moves it", now.is_array() && now.size() >= 2 && now != before, now.dump());
            command("edit.undo");
            check("all of it one undo step", layer(0)["fields"].value("sizeOverLife", Json()) == before && layer(0)["fields"]["burst"] == 77);
            break;
        }
        case 4: {
            m_span = file()["duration"].get<float>();
            for (size_t i = 0; i < layers(); ++i) m_span = std::max(m_span, layer(i).value("start", 0.0f) + layer(i).value("length", 0.0f));
            const float length = layer(0).value("length", 0.0f);
            drag(tracks, onBar(tracks, 0, length * 0.5f), onBar(tracks, 0, length * 0.5f + m_span * 0.25f));
            check("a layer is dragged along the timeline", std::abs(layer(0).value("start", 0.0f) - m_span * 0.25f) < 0.05f, layer(0).value("start", Json()).dump());
            command("edit.undo");
            check("the drag was one step", layer(0).value("start", 0.0f) < 0.01f);
            mouse(tracks, QEvent::MouseButtonPress, {14.0, 37.0}, Qt::LeftButton);
            mouse(tracks, QEvent::MouseButtonRelease, {14.0, 37.0}, Qt::NoButton);
            check("its eye switches it off", layer(0).value("enabled", true) == false);
            command("edit.undo");
            // The ruler: to a moment, and it stays there.
            mouse(tracks, QEvent::MouseButtonPress, {onBar(tracks, 0, m_span * 0.5f).x(), 12.0}, Qt::LeftButton);
            mouse(tracks, QEvent::MouseButtonRelease, {onBar(tracks, 0, m_span * 0.5f).x(), 12.0}, Qt::NoButton);
            m_text = {};
            break;
        }
        case 5:
            if (m_text.isEmpty()) {
                m_text = in<QLabel>("effectTimeline", "effectTime")->text();
                --m_step;
                return;
            }
            check("a click on the ruler goes there and holds it", std::abs(m_text.split(' ').first().toFloat() - m_span * 0.5f) < 0.06f && in<QLabel>("effectTimeline", "effectTime")->text() == m_text, m_text.toStdString());
            click("effectTimeline", "effectPlay");
            check("a module is added", choose("effect", "effectAddModule", "Wind"));
            break;
        case 6: {
            const auto has = [](const char* type) {
                const Json modules = layer(0).value("modules", Json::array());
                return std::any_of(modules.begin(), modules.end(), [&](const Json& m) { return m["type"] == type; });
            };
            if (waitFor(has("Wind") && in<QAbstractButton>("effect", "moduleRemove.Wind"))) return;
            check("it is in the layer, with its values", has("Wind") && in<QAbstractButton>("effect", "moduleRemove.Wind"));
            click("effect", "moduleRemove.Wind");
            check("a layer is added", choose("effectTimeline", "effectAddLayer", "Light"));
            if (m_ownKinds) {
                check("the project's own layer too", choose("effectTimeline", "effectAddLayer", "Project tick"));
                check("one of it is there", layer(2)["type"] == "Project tick" && layer(1)["type"] == "Light", layer(2).dump());
            }
            mouse(tracks, QEvent::MouseButtonPress, {100.0, 37.0}, Qt::LeftButton); // (the first one again)
            mouse(tracks, QEvent::MouseButtonRelease, {100.0, 37.0}, Qt::NoButton);
            break;
        }
        case 7:
            if (waitFor(in<FieldWidget>("effect", "burst"))) return;
            if (m_ownKinds) check("the project's own module too", choose("effect", "effectAddModule", "Project lift"));
            click("effect", "button.+ Add control");
            break;
        case 8: {
            if (waitFor(in<FieldWidget>("effect", "control.0.fields"))) return;
            check("a control is added", file()["controls"].size() >= 1, file()["controls"].dump());
            grab("effect", "effects_values");
            grab("effectTimeline", "effects_timeline");
            command("scene.save");
            check("Ctrl+S saves the effect", !ve::DataAssets::dirty(kFile));
            std::ifstream in(m_shell.session().project().assets() / kFile);
            const Json saved = Json::parse(in, nullptr, false);
            check("as it is", saved.is_object() && saved["layers"] == file()["layers"] && saved["layers"][0]["fields"]["burst"] == 77);
            m_text = QString::number(layers());
            m_editor.createAsset("effects/other.effect");
            m_editor.openAsset("effects/other.effect");
            break;
        }
        case 9:
            if (waitFor(this->in<QLabel>("effect", "effectPath")->text() == "other")) return;
            check("another one opens", this->in<QLabel>("effect", "effectPath")->text() == "other");
            m_editor.openAsset(kFile);
            break;
        case 10: {
            auto* burst = in<FieldWidget>("effect", "burst");
            if (waitFor(burst)) return;
            check("and the first again, as it was", burst && layers() == m_text.toUInt());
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
        case 11:
            m_shell.action("game.play")->trigger();
            break;
        case 12: {
            const auto* placed = player();
            if (waitFor(placed && m_most > 0)) return;
            check("and plays in the game", m_editor.mode() == ve::Editor::Mode::Play && placed && m_most > 0, std::to_string(m_most) + " particles");
            m_shell.action("game.play")->trigger();
            break;
        }
        case 13: {
            if (waitFor(m_editor.mode() == ve::Editor::Mode::Edit)) return;
            // A fire as it was made before there were effect files.
            ve::GameObject& o = m_shell.engine().scene().spawn("Old fire");
            o.persistent = true;
            o.addComponent<vfx::Fire>().persistent = true;
            m_editor.select(&o);
            m_old = &o;
            break;
        }
        case 14:
            if (waitFor(in<QAbstractButton>("inspector", "toEffect"))) return;
            check("a fire can become an effect file", click("inspector", "toEffect"));
            break;
        case 15: {
            constexpr const char* kMade = "effects/old_fire.effect";
            const auto* p = m_old ? m_old->getComponent<vfx::EffectPlayer>() : nullptr;
            if (waitFor(p && p->playing())) return;
            const Json made = *ve::DataAssets::get(kMade);
            check("it has the fire's flames, and plays them", p && p->playing() && made.contains("layers") && made["layers"].size() == 2 && !m_old->getComponent<vfx::Fire>()->enabled, made.dump().substr(0, 120));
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
        case 16: {
            const auto* a = m_old->getComponent<vfx::AreaEffect>();
            if (waitFor(a->playing() && alive() > 0)) return;
            check("an effect is tried on over an area", a->playing() && alive() > 0, std::to_string(alive()) + " particles");
            break;
        }
        case 17: return finish();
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
    float m_span = 1.0f; ///< the timeline's longest (s)
    QString m_text;
    ve::GameObject* m_old = nullptr;
    bool m_ownKinds = false, m_failed = false;
};

} // namespace

void startEffectTest(Shell& shell) { new EffectTest(shell); }
int effectTestResult() { return g_result; }

} // namespace veditor
