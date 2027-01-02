#include "EffectEditorTest.hpp"

#include "EffectWindow.hpp"
#include "Fields.hpp"
#include "Viewport.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Process.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/EffectSprites.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QWheelEvent>

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace veditor {

namespace {

using ve::Json;

constexpr const char* kFile = "effects/spark.effect";
int g_result = 1;

class EffectEditorTest : public QObject {
public:
    explicit EffectEditorTest(EffectWindow& window) : QObject(&window), m_window(window)
    {
        // (Real seconds between the steps: the panels follow the file a few times a second.)
        window.every(0.25, [this] {
            if (!m_window.engine().loading()) step();
        });
    }

private:
    void check(const char* what, bool ok, const std::string& detail = {})
    {
        std::fprintf(stderr, "[veditor]   %s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
        m_failed |= !ok;
    }
    /// Repeats the step until `done`, for 20 seconds at most.
    bool waitFor(bool done)
    {
        if (done || ++m_tries > 80) {
            m_tries = 0;
            return false;
        }
        --m_step;
        return true;
    }
    template <class T>
    T* in(const QString& name) { return m_window.findChild<T*>(name); }
    bool click(const QString& name)
    {
        auto* b = in<QAbstractButton>(name);
        if (b) b->click();
        return b != nullptr;
    }
    /// Chooses from a button's menu, as it is once it opens.
    bool choose(const QString& button, const QString& item)
    {
        auto* b = in<QPushButton>(button);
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
    /// A menu's command, if it is enabled.
    void command(const char* id)
    {
        m_window.refresh();
        in<QAction>(id)->trigger();
    }

    static Json file() { return *ve::DataAssets::get(kFile); }
    static Json layer(size_t i)
    {
        const Json j = file();
        return j.contains("layers") && j["layers"].size() > i ? j["layers"][i] : Json::object();
    }
    static size_t layers() { return file().contains("layers") ? file()["layers"].size() : 0; }
    static QWindow* viewport()
    {
        for (QWindow* w : QGuiApplication::allWindows())
            if (dynamic_cast<Viewport*>(w)) return w;
        return nullptr;
    }
    ve::GameObject* camera()
    {
        ve::GameObject* found = nullptr;
        m_window.engine().scene().forEachActive<ve::Camera>([&](ve::Camera& c) { found = &c.gameObject(); });
        return found;
    }
    /// Whether there is something of the stage that way from a metre over its middle.
    bool hits(const glm::vec3& way, float within) { return m_window.engine().physics().raycast({0.0f, 1.0f, 0.0f}, way, within).has_value(); }
    uint32_t alive()
    {
        const auto* pass = m_window.engine().renderer().graph().findPass<vfx::EffectSpritePass>();
        return pass ? pass->pool()->alive() : 0;
    }
    /// Where a layer's bar is on the timeline: what Tracks draws.
    QPointF onBar(QWidget* tracks, size_t row, float seconds) const
    {
        const double span = m_span * 1.1;
        return {198.0 + seconds / span * (tracks->width() - 214), 24.0 + 26.0 * double(row) + 13.0};
    }
    void grab(const char* name)
    {
        if (const auto dir = ve::env::get("VEDITOR_SHOTS")) m_window.grab().save(QString::fromStdString(std::string(*dir) + "/" + name + ".png"));
    }

    void step()
    {
        QWidget* tracks = in<QWidget>("effectTracks");
        switch (m_step++) {
        case 0:
            m_ownKinds = ve::env::flag("VEDITOR_TEST_CODE"); // (the main editor built it: tools/test_editor.py)
            if (waitFor(!m_ownKinds || m_window.codeLoaded())) return;
            check("the project's code is there", !m_ownKinds || ve::TypeRegistry::get().find("Project lift"));
            check("it has a camera and a ground of its own", camera() && hits({0, -1, 0}, 5.0f));
            check("a new effect", m_window.create(kFile));
            break;
        case 1:
            if (waitFor(in<QAbstractButton>("button.Sparks"))) return;
            check("it opens", m_window.session().document.path() == kFile && m_window.windowTitle().startsWith("spark"), m_window.windowTitle().toStdString());
            check("an empty one offers the examples", click("button.Sparks"));
            break;
        case 2:
            if (waitFor(alive() > 0)) return;
            check("it is a copy of the example", layers() > 1, std::to_string(layers()));
            check("and plays in the view", alive() > 0);
            command("effect.undo");
            check("one undo step", layers() == 0);
            command("effect.redo");
            check("and back", layers() > 1);
            break;
        case 3: {
            auto* burst = in<FieldWidget>("burst");
            auto* curve = in<FieldWidget>("sizeOverLife");
            auto* colour = in<FieldWidget>("colour");
            if (!colour) colour = in<FieldWidget>("color");
            check("the layer's values have fields", burst && curve && colour);
            check("those without effect are greyed out", in<FieldWidget>("shapeSize") && !in<FieldWidget>("shapeSize")->isEnabled() && in<FieldWidget>("offset")->isEnabled()); // (a point has no size)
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
            command("effect.undo");
            check("all of it one undo step", layer(0)["fields"].value("sizeOverLife", Json()) == before && layer(0)["fields"]["burst"] == 77);
            break;
        }
        case 4: {
            m_span = file()["duration"].get<float>();
            for (size_t i = 0; i < layers(); ++i) m_span = std::max(m_span, layer(i).value("start", 0.0f) + layer(i).value("length", 0.0f));
            const float length = layer(0).value("length", 0.0f);
            drag(tracks, onBar(tracks, 0, length * 0.5f), onBar(tracks, 0, length * 0.5f + m_span * 0.25f));
            check("a layer is dragged along the timeline", std::abs(layer(0).value("start", 0.0f) - m_span * 0.25f) < 0.05f, layer(0).value("start", Json()).dump());
            command("effect.undo");
            check("the drag was one step", layer(0).value("start", 0.0f) < 0.01f);
            mouse(tracks, QEvent::MouseButtonPress, {14.0, 37.0}, Qt::LeftButton);
            mouse(tracks, QEvent::MouseButtonRelease, {14.0, 37.0}, Qt::NoButton);
            check("its eye switches it off", layer(0).value("enabled", true) == false);
            command("effect.undo");
            // The ruler: to a moment, and it stays there.
            mouse(tracks, QEvent::MouseButtonPress, {onBar(tracks, 0, m_span * 0.5f).x(), 12.0}, Qt::LeftButton);
            mouse(tracks, QEvent::MouseButtonRelease, {onBar(tracks, 0, m_span * 0.5f).x(), 12.0}, Qt::NoButton);
            m_text = {};
            break;
        }
        case 5:
            if (m_text.isEmpty()) {
                m_text = in<QLabel>("effectTime")->text();
                --m_step;
                return;
            }
            check("a click on the ruler goes there and holds it", std::abs(m_text.split(' ').first().toFloat() - m_span * 0.5f) < 0.06f && in<QLabel>("effectTime")->text() == m_text, m_text.toStdString());
            click("effectPlay");
            check("a module is added", choose("effectAddModule", "Wind"));
            break;
        case 6: {
            const auto has = [](const char* type) {
                const Json modules = layer(0).value("modules", Json::array());
                return std::any_of(modules.begin(), modules.end(), [&](const Json& m) { return m["type"] == type; });
            };
            if (waitFor(has("Wind") && in<QAbstractButton>("moduleRemove.Wind"))) return;
            check("it is in the layer, with its values", has("Wind") && in<QAbstractButton>("moduleRemove.Wind"));
            click("moduleRemove.Wind");
            check("a layer is added", choose("effectAddLayer", "Light"));
            if (m_ownKinds) {
                check("the project's own layer too", choose("effectAddLayer", "Project tick"));
                check("one of it is there", layer(2)["type"] == "Project tick" && layer(1)["type"] == "Light", layer(2).dump());
            }
            mouse(tracks, QEvent::MouseButtonPress, {100.0, 37.0}, Qt::LeftButton); // (the first one again)
            mouse(tracks, QEvent::MouseButtonRelease, {100.0, 37.0}, Qt::NoButton);
            break;
        }
        case 7:
            if (waitFor(in<FieldWidget>("burst"))) return;
            if (m_ownKinds) check("the project's own module too", choose("effectAddModule", "Project lift"));
            click("button.Add control");
            break;
        case 8: {
            if (waitFor(in<FieldWidget>("control.0.fields"))) return;
            check("a control is added", file()["controls"].size() >= 1, file()["controls"].dump());
            grab("effect_editor");
            command("effect.save");
            check("Ctrl+S saves the effect", !ve::DataAssets::dirty(kFile));
            std::ifstream from(m_window.project().assets() / kFile);
            const Json saved = Json::parse(from, nullptr, false);
            check("as it is", saved.is_object() && saved["layers"] == file()["layers"] && saved["layers"][0]["fields"]["burst"] == 77);
            m_text = QString::number(layers());
            check("a second effect", m_window.create("effects/other.effect"));
            break;
        }
        case 9:
            if (waitFor(in<QLabel>("effectPath")->text() == "other")) return;
            check("another one opens", in<QLabel>("effectPath")->text() == "other");
            // As the main editor does it: the program is started again, and this one shows the file.
            check("the program is started again", ve::Process::startDetached(QApplication::applicationFilePath().toStdString(), {m_window.project().folder.string(), kFile}));
            break;
        case 10:
            if (waitFor(in<FieldWidget>("burst"))) return;
            check("and the first is shown in this window, as it was", m_window.session().document.path() == kFile && layers() == m_text.toUInt());
            in<QComboBox>("stageLight")->setCurrentIndex(int(EffectStage::Light::Night));
            click("stageWall");
            click("stageWater");
            click("stageView");
            m_window.session().restart();
            break;
        case 11: {
            if (waitFor(alive() > 0)) return;
            check("a wall behind it, and water over the ground", hits({0, 0, -1}, 5.0f) && !hits({0, -1, 0}, 2.0f));
            check("it plays there", alive() > 0);
            click("stageGround");
            break;
        }
        case 12: {
            if (waitFor(!hits({0, -1, 0}, 5.0f))) return;
            check("without a ground", !hits({0, -1, 0}, 5.0f));
            check("nothing is unsaved", !ve::DataAssets::dirty(kFile));
            // The mouse in the view: a drag turns the camera, the wheel comes closer.
            QWindow* view = viewport();
            check("there is a view", view);
            if (!view) return finish();
            m_from = camera()->transform().position();
            const auto at = [&](QEvent::Type type, QPointF p, Qt::MouseButton button, Qt::MouseButtons held) {
                QMouseEvent e(type, p, view->mapToGlobal(p), button, held, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            at(QEvent::MouseButtonPress, {200, 200}, Qt::LeftButton, Qt::LeftButton);
            break;
        }
        case 13: {
            check("a click alone leaves the camera", camera()->transform().position() == m_from);
            QWindow* view = viewport();
            QMouseEvent move(QEvent::MouseMove, {300, 200}, view->mapToGlobal(QPointF(300, 200)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view, &move);
            break;
        }
        case 14: {
            QWindow* view = viewport();
            const glm::vec3 now = camera()->transform().position();
            check("a drag turns the camera round the effect", glm::distance(now, m_from) > 0.5f && std::abs(now.y - m_from.y) < 0.01f);
            QMouseEvent up(QEvent::MouseButtonRelease, {300, 200}, view->mapToGlobal(QPointF(300, 200)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(view, &up);
            m_distance = m_window.stage().distance();
            QWheelEvent wheel({300, 200}, view->mapToGlobal(QPointF(300, 200)), {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(view, &wheel);
            break;
        }
        case 15:
            check("the wheel comes closer", m_window.stage().distance() < m_distance);
            return finish();
        default: break;
        }
    }

    void finish()
    {
        std::fprintf(stderr, "[veditor] %s effect editor\n", m_failed ? "FAIL" : "PASS");
        g_result = m_failed ? 1 : 0;
        m_step = 1000;
        m_window.engine().quit();
    }

    EffectWindow& m_window;
    int m_step = 0, m_tries = 0;
    float m_span = 1.0f; ///< the timeline's longest (s)
    QString m_text;
    glm::vec3 m_from{0.0f}; ///< where the camera was
    float m_distance = 0.0f;
    bool m_ownKinds = false, m_failed = false;
};

} // namespace

void startEffectEditorTest(EffectWindow& window) { new EffectEditorTest(window); }
int effectEditorTestResult() { return g_result; }

} // namespace veditor
