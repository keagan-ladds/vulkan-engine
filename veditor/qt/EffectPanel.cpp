// The effect editor: an effect file's layers on a timeline ("effectTimeline"),
// and the values of the effect and its selected layer ("effect"). The effect
// plays in the scene's view while it is edited, where the view looked when it
// was opened.
//
// Neither panel knows any kind of layer: what can be added and what it has is
// what the TypeRegistry lists (docs/31-effect-files.md, "Kinds of your own").

#include "EffectDocument.hpp"
#include "Form.hpp"
#include "Session.hpp"
#include "Shell.hpp"
#include "Theme.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Time.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/Effect.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/EffectVolumes.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>

namespace veditor {

namespace {

using ve::DataAssets;
using ve::FieldInfo;
using ve::Json;

/// What both panels work on: the file, and the effect that plays in the view.
class EffectSession : public QObject {
public:
    explicit EffectSession(Shell& shell) : QObject(&shell), m_shell(shell)
    {
        shell.every(0.0, this, [this] { frame(); });
    }

    EffectDocument document;
    bool playing = true;  ///< time passes
    bool repeat = true;   ///< one that ends begins again
    float speed = 1.0f;   ///< 1 = as in the game
    int solo = -1;        ///< only this layer is shown, -1 = all
    QString cost;         ///< what it takes, for people

    bool canPlay() const { return !document.path().empty() && m_shell.editor().mode() == ve::Editor::Mode::Edit && !m_shell.engine().loading(); }
    bool shown() const { return m_shell.panelVisible("effectTimeline") || m_shell.panelVisible("effect"); }
    /// Seconds into the effect.
    float time() const { return m_effect ? m_effect->total() : 0.0f; }
    /// Seconds until it repeats or nothing more begins.
    float length() const
    {
        const FieldInfo* f = field({}, "duration");
        float end = f ? document.value({}, *f).get<float>() : 1.0f;
        return std::max(end, 0.05f);
    }
    const FieldInfo* field(EffectDocument::Place place, const char* name) const
    {
        const ve::TypeInfo* t = document.type(place);
        return t ? t->field(name) : nullptr;
    }

    /// From the beginning.
    void restart()
    {
        if (m_effect) m_effect->restart();
        m_after = 0.0f;
        playing = true;
    }
    /// Shows it as it is at a time: everything up to there is played again.
    void seek(float to)
    {
        make();
        if (!m_effect) return;
        to = std::clamp(to, 0.0f, 60.0f);
        m_effect->solo = solo < 0 ? -1 : document.playedIndex(solo);
        guarded([&] {
            if (to < m_effect->total()) m_effect->restart();
            m_effect->step(to - m_effect->total());
        });
        m_after = 0.0f;
    }
    /// Plays it where the view looks now.
    void moveHere()
    {
        m_place = m_shell.editor().placePoint();
        if (m_effect) m_effect->moveTo(m_place, m_effect->rotation());
        restart();
    }
    vfx::EffectInstance* effect() const { return m_effect.get(); }
    /// Ends the one in the view (the window closes, while the engine is still there).
    void release() { m_effect = nullptr; }

private:
    /// Runs layers, which may be the game's: a mistake in one ends the preview, not the editor.
    template <class Fn>
    void guarded(Fn&& fn)
    {
        if (m_shell.engine().scene().guardHook(nullptr, "effect", fn)) return;
        m_effect = nullptr;
        m_failed = document.version();
        cost = "A layer made a mistake: see the Code panel";
    }
    void make()
    {
        if (m_effect && m_effect->path() == document.path()) return;
        m_effect = nullptr;
        if (!canPlay() || m_failed == document.version()) return;
        m_place = m_shell.editor().placePoint();
        m_effect = std::make_unique<vfx::EffectInstance>(m_shell.engine().scene(), document.path(), m_place, vfx::EffectOptions{.seed = 1});
    }
    void frame()
    {
        if (!canPlay() || !shown()) {
            m_effect = nullptr;
            return;
        }
        make();
        if (!m_effect) return;
        m_effect->solo = solo < 0 ? -1 : document.playedIndex(solo);
        const float dt = std::min(m_shell.engine().time().unscaledDeltaTime, 0.1f) * speed;
        if (playing) {
            guarded([&] { m_effect->step(dt); });
            if (m_effect && m_effect->finished()) {
                m_after += dt;
                if (repeat && m_after > 0.4f) restart();
            }
        } else if (m_edited != document.version()) { // (held: what it is now like at this moment)
            const float at = m_effect->total();
            guarded([&] { m_effect->restart(); });
            if (m_effect) seek(at);
        }
        m_edited = document.version();
        if (m_effect) measure();
    }
    void measure()
    {
        ve::RenderGraph& g = m_shell.engine().renderer().graph();
        const auto* moving = g.findPass<vfx::EffectSimulationPass>();
        const auto* drawing = g.findPass<vfx::EffectSpritePass>();
        if (!moving || !drawing) {
            cost = "Effects are off in the project's settings";
            return;
        }
        float ms = moving->lastGpuTimeMs + drawing->lastGpuTimeMs;
        const auto* gas = g.findPass<vfx::EffectVolumeSimulationPass>();
        const auto* smoke = g.findPass<vfx::EffectVolumePass>();
        if (gas && smoke && smoke->pool()->shown() > 0) ms += gas->lastGpuTimeMs + smoke->lastGpuTimeMs;
        m_ms += (ms - m_ms) * 0.1f;
        cost = QString("%1 particles, %2 ms").arg(drawing->pool()->alive()).arg(double(m_ms), 0, 'f', 2);
    }

    Shell& m_shell;
    std::unique_ptr<vfx::EffectInstance> m_effect;
    glm::vec3 m_place{0.0f};
    float m_after = 0.0f, m_ms = 0.0f;
    uint32_t m_edited = 0, m_failed = ~0u; ///< document versions
};

EffectSession& sessionOf(Shell& shell)
{
    auto* s = static_cast<EffectSession*>(shell.property("effectSession").value<QObject*>());
    if (!s) {
        s = new EffectSession(shell);
        shell.setProperty("effectSession", QVariant::fromValue<QObject*>(s));
    }
    return *s;
}

QColor colorOfLayer(const std::string& type)
{
    // (Far apart round the circle, in the order the kinds are listed.)
    const auto kinds = ve::TypeRegistry::get().kindsOf<vfx::EffectLayer>();
    const auto at = std::find_if(kinds.begin(), kinds.end(), [&](const ve::TypeInfo* t) { return t->name == type; });
    return QColor::fromHsvF(float(std::fmod(0.08 + 0.381966 * double(at - kinds.begin()), 1.0)), 0.5f, 0.75f);
}

/// "+ Add layer": every kind there is, and the layers of the examples.
void fillLayers(EffectSession& s, QMenu& menu)
{
    std::map<std::string, QMenu*> groups;
    for (const ve::TypeInfo* t : ve::TypeRegistry::get().kindsOf<vfx::EffectLayer>()) {
        QMenu* to = &menu;
        if (t->category != "Layers") { // (a game's own)
            QMenu*& group = groups[t->category];
            if (!group) group = menu.addMenu(QString::fromStdString(t->category));
            to = group;
        }
        to->addAction(QString::fromStdString(t->name), [&s, name = t->name] { s.document.addLayer({{"type", name}, {"length", 1.0f}}); });
    }
    menu.addSeparator();
    for (const EffectExample& e : effectExamples()) {
        QMenu* sub = menu.addMenu("From " + QString::fromStdString(e.name).toLower());
        if (!e.content.contains("layers")) continue;
        for (const Json& l : e.content["layers"])
            sub->addAction(QString::fromStdString(l.value("name", std::string("Layer"))) + "  (" + QString::fromStdString(l.value("type", std::string())) + ")", [&s, l] { s.document.addLayer(l); });
    }
}

// -----------------------------------------------------------------------------
// The timeline
// -----------------------------------------------------------------------------

/// The layers, one under the other: names on the left, when they play on the right.
class Tracks : public QWidget {
public:
    explicit Tracks(Shell& shell) : m_s(sessionOf(shell)), m_doc(m_s.document)
    {
        setObjectName("effectTracks");
        setMouseTracking(true);
        setFocusPolicy(Qt::ClickFocus);
    }
    static constexpr int kRuler = 24, kRow = 26, kNames = 190;

    void refresh()
    {
        setMinimumHeight(kRuler + kRow * std::max(m_doc.layers(), 1) + 4);
        update();
    }
    /// Where a time is (pixels).
    double x(float seconds) const { return kNames + 8 + double(seconds / span()) * (width() - kNames - 24); }

protected:
    enum class Part { None, Ruler, End, Eye, Solo, Name, Bar, Edge };
    struct Hit {
        Part part = Part::None;
        int layer = -1;
    };

    float span() const
    {
        if (m_drag.part != Part::None) return m_span; // (it doesn't change under the mouse)
        float end = m_s.length();
        for (int i = 0; i < m_doc.layers(); ++i) end = std::max(end, number(i, "start") + number(i, "length"));
        return m_span = end * 1.1f;
    }
    float number(int layer, const char* what) const
    {
        const Json& l = m_doc.layer(layer);
        const auto at = l.find(what);
        return at != l.end() && at->is_number() ? std::max(at->get<float>(), 0.0f) : 0.0f;
    }
    bool enabled(int layer) const { return m_doc.layer(layer).value("enabled", true); }
    float seconds(double px) const { return std::max(float((px - kNames - 8) / std::max(width() - kNames - 24, 1)) * span(), 0.0f); }
    QRectF bar(int i) const
    {
        const double from = x(number(i, "start")), to = x(number(i, "start") + number(i, "length"));
        return {from, double(kRuler + i * kRow + 5), std::max(to - from, 7.0), double(kRow - 10)};
    }
    Hit under(QPointF p) const
    {
        if (p.y() < kRuler) {
            if (p.x() < kNames) return {};
            return {std::abs(p.x() - x(m_s.length())) < 5 && p.y() < kRuler * 0.6 ? Part::End : Part::Ruler, -1};
        }
        const int i = int((p.y() - kRuler) / kRow);
        if (i >= m_doc.layers()) return {};
        if (p.x() < 24) return {Part::Eye, i};
        if (p.x() < 46) return {Part::Solo, i};
        if (p.x() < kNames) return {Part::Name, i};
        const QRectF b = bar(i);
        if (std::abs(p.x() - b.right()) < 5) return {Part::Edge, i};
        return {b.contains(QPointF(p.x(), b.center().y())) ? Part::Bar : Part::None, i};
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        const Hit hit = under(e->position());
        if (hit.layer >= 0) m_doc.select(hit.layer);
        if (e->button() != Qt::LeftButton) return update();
        if (hit.part == Part::Eye) m_doc.setLayer(hit.layer, "enabled", !enabled(hit.layer)), m_doc.finish();
        else if (hit.part == Part::Solo) m_s.solo = m_s.solo == hit.layer ? -1 : hit.layer;
        else if (hit.part == Part::Ruler) {
            m_s.playing = false;
            m_s.seek(seconds(e->position().x()));
        }
        if (hit.part != Part::None && hit.part != Part::Eye && hit.part != Part::Solo) {
            m_drag = hit;
            m_from = e->position();
            m_start = hit.layer >= 0 ? number(hit.layer, "start") : 0.0f;
            m_length = hit.layer >= 0 ? number(hit.layer, "length") : 0.0f;
        }
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const QPointF p = e->position();
        if (m_drag.part == Part::None) {
            const Hit hit = under(p);
            setCursor(hit.part == Part::Edge || hit.part == Part::End ? Qt::SizeHorCursor : hit.part == Part::Bar ? Qt::OpenHandCursor : Qt::ArrowCursor);
            setToolTip(hit.part == Part::Eye ? "Shown or not, here and in the game" : hit.part == Part::Solo ? "Shows only this one, here" : hit.part == Part::End ? "Where the effect ends or repeats" : "");
            return;
        }
        // (Hundredths of a second; with Shift, tenths.)
        const float grid = e->modifiers() & Qt::ShiftModifier ? 0.1f : 0.01f;
        const auto snap = [grid](float v) { return std::max(std::round(v / grid) * grid, 0.0f); };
        const float moved = float((p.x() - m_from.x()) / std::max(width() - kNames - 24, 1)) * span();
        switch (m_drag.part) {
        case Part::Ruler: m_s.seek(seconds(p.x())); break;
        case Part::End:
            if (const FieldInfo* f = m_s.field({}, "duration")) m_doc.setValue({}, *f, std::max(snap(seconds(p.x())), 0.05f));
            break;
        case Part::Bar: m_doc.setLayer(m_drag.layer, "start", snap(m_start + moved)); break;
        case Part::Edge: m_doc.setLayer(m_drag.layer, "length", snap(m_length + moved)); break;
        case Part::Name: m_to = std::clamp(int((p.y() - kRuler) / kRow), 0, std::max(m_doc.layers() - 1, 0)); break;
        default: break;
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (m_drag.part == Part::Name && m_to >= 0) m_doc.moveLayer(m_drag.layer, m_to);
        m_drag = {};
        m_to = -1;
        m_doc.finish();
        update();
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        if (const Hit hit = under(e->position()); hit.part == Part::Name) rename(hit.layer);
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Delete && m_doc.selected() >= 0) m_doc.removeLayer(m_doc.selected());
        else if (e->key() == Qt::Key_Space) m_s.playing = !m_s.playing;
        else QWidget::keyPressEvent(e);
    }
    void contextMenuEvent(QContextMenuEvent* e) override
    {
        const int i = under(e->pos()).layer;
        QMenu menu;
        if (i >= 0) {
            menu.addAction("Rename...", [this, i] { rename(i); });
            menu.addAction("Duplicate", [this, i] { m_doc.duplicateLayer(i); });
            menu.addAction("Delete", [this, i] { m_doc.removeLayer(i); });
            menu.addSeparator();
        }
        fillLayers(m_s, *menu.addMenu("Add layer"));
        menu.exec(e->globalPos());
        refresh();
    }
    void rename(int i)
    {
        m_drag = {};
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Rename layer", "Name", QLineEdit::Normal, QString::fromStdString(m_doc.layerName(i)), &ok);
        if (ok) m_doc.setLayer(i, "name", name.trimmed().toStdString());
        m_doc.finish();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor line(0x33, 0x33, 0x33);
        QFont small = font();
        small.setPixelSize(10);
        // The ruler: a mark at every round number of seconds that leaves room for its text.
        const double perSecond = x(1.0f) - x(0.0f);
        float step = 0.01f;
        for (const float s : {0.01f, 0.02f, 0.05f, 0.1f, 0.2f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f})
            if (step = s; s * perSecond > 46.0) break;
        p.setFont(small);
        for (float t = 0.0f; t <= span(); t += step) {
            p.setPen(line);
            p.drawLine(QPointF(x(t), kRuler - 7), QPointF(x(t), height()));
            p.setPen(colors::kDim);
            p.drawText(QPointF(x(t) + 3, kRuler - 9), QString::number(double(t), 'g', 3));
        }
        p.setFont(font());
        for (int i = 0; i < m_doc.layers(); ++i) {
            const double y = kRuler + i * kRow;
            const bool known = m_doc.layerKnown(i), on = enabled(i) && (m_s.solo < 0 || m_s.solo == i);
            if (i == m_doc.selected()) p.fillRect(QRectF(0, y, width(), kRow), QColor(0x2f, 0x7d, 0xd1, 46));
            p.setPen(line);
            p.drawLine(QPointF(0, y + kRow - 0.5), QPointF(width(), y + kRow - 0.5));
            // Shown, alone, its name.
            p.setPen(QPen(enabled(i) ? colors::kText : QColor(0x55, 0x55, 0x55), 1.4));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(QPointF(14, y + kRow * 0.5), 6.5, 4.2);
            if (enabled(i)) {
                p.setBrush(colors::kText);
                p.drawEllipse(QPointF(14, y + kRow * 0.5), 1.8, 1.8);
            }
            p.setPen(m_s.solo == i ? colors::kWarning : QColor(0x66, 0x66, 0x66));
            p.drawText(QRectF(26, y, 18, kRow), Qt::AlignCenter, "S");
            const QColor color = known ? colorOfLayer(m_doc.layerType(i)) : QColor(0x66, 0x66, 0x66);
            p.fillRect(QRectF(50, y + 8, 3, kRow - 16), color);
            p.setPen(!known ? colors::kError : on ? colors::kText : colors::kDim);
            const QString name = QString::fromStdString(m_doc.layerName(i)) + (known ? "" : "  (unknown)");
            p.drawText(QRectF(60, y, kNames - 64, kRow), Qt::AlignVCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, kNames - 66));
            // When it plays; what it makes lives on for a while.
            QRectF b = bar(i);
            QColor fill = color;
            if (!on) fill.setAlpha(70);
            if (const FieldInfo* life = m_s.field({i}, "life")) {
                const Json v = m_doc.value({i}, *life);
                const float most = v.is_array() && v.size() > 1 ? std::max(v[0].get<float>(), v[1].get<float>()) : 0.0f;
                QColor tail = fill;
                tail.setAlpha(on ? 60 : 25);
                p.setPen(Qt::NoPen);
                p.setBrush(tail);
                p.drawRoundedRect(QRectF(b.left(), b.top() + 3, x(number(i, "start") + number(i, "length") + most) - b.left(), b.height() - 6), 2, 2);
            }
            p.setPen(i == m_doc.selected() ? QPen(Qt::white, 1.2) : QPen(color.darker(150), 1));
            p.setBrush(fill);
            p.drawRoundedRect(b, 3, 3);
        }
        if (m_drag.part == Part::Name && m_to >= 0 && m_to != m_drag.layer) {
            const double y = kRuler + (m_to > m_drag.layer ? m_to + 1 : m_to) * kRow;
            p.setPen(QPen(colors::kAccent, 2));
            p.drawLine(QPointF(0, y), QPointF(kNames, y));
        }
        p.setPen(line);
        p.drawLine(QPointF(0, kRuler - 0.5), QPointF(width(), kRuler - 0.5));
        p.drawLine(QPointF(kNames, 0), QPointF(kNames, height()));
        // Where it ends, and now.
        const double end = x(m_s.length());
        p.fillRect(QRectF(end, 0, width() - end, height()), QColor(0, 0, 0, 70));
        p.setPen(QPen(colors::kDim, 1));
        p.drawLine(QPointF(end, 0), QPointF(end, height()));
        p.setBrush(colors::kDim);
        p.drawPolygon(QPolygonF() << QPointF(end - 5, 0) << QPointF(end + 5, 0) << QPointF(end, 7));
        if (!m_s.effect()) return;
        const bool loops = m_s.effect()->file().loop;
        const double now = x(std::min(loops ? m_s.effect()->time() : m_s.time(), span()));
        p.setPen(QPen(colors::kWarning, 1.4));
        p.drawLine(QPointF(now, 0), QPointF(now, height()));
        p.setBrush(colors::kWarning);
        p.drawPolygon(QPolygonF() << QPointF(now - 5, kRuler - 8) << QPointF(now + 5, kRuler - 8) << QPointF(now, kRuler - 1));
    }

private:
    EffectSession& m_s;
    EffectDocument& m_doc;
    Hit m_drag;
    QPointF m_from;
    float m_start = 0.0f, m_length = 0.0f;
    int m_to = -1;
    mutable float m_span = 1.0f;
};

class EffectTimeline : public QWidget {
public:
    explicit EffectTimeline(Shell& shell) : m_s(sessionOf(shell))
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* holder = new QWidget;
        auto* bar = new QHBoxLayout(holder);
        bar->setContentsMargins(8, 6, 8, 6);
        bar->setSpacing(4);
        const auto button = [&](const char* name, const QString& picture, const QString& text, const QString& tip, bool checkable = false) {
            auto* b = new QToolButton;
            b->setObjectName(name);
            b->setToolTip(tip);
            b->setCheckable(checkable);
            if (!picture.isEmpty()) b->setIcon(icon(picture));
            else b->setText(text);
            bar->addWidget(b);
            return b;
        };
        m_play = button("effectPlay", "play", {}, "Plays or holds it  (Space over the timeline)");
        connect(button("effectRestart", "reset", {}, "From the beginning"), &QToolButton::clicked, this, [this] { m_s.restart(); });
        m_repeat = button("effectRepeat", {}, "Repeat", "Here it begins again when it is over. Whether it does in the game is the effect's own Loop", true);
        m_speed = new QComboBox;
        m_speed->setObjectName("effectSpeed");
        for (const float v : {0.1f, 0.25f, 0.5f, 1.0f, 2.0f}) m_speed->addItem(QString::number(double(v)) + QChar(0x00d7), v);
        m_speed->setCurrentIndex(3);
        m_speed->setToolTip("How fast it plays here");
        bar->addWidget(m_speed);
        connect(button("effectHere", {}, "Here", "Plays it where the view looks now"), &QToolButton::clicked, this, [this] { m_s.moveHere(); });
        m_time = new QLabel;
        m_time->setObjectName("effectTime");
        bar->addSpacing(8);
        bar->addWidget(m_time);
        bar->addStretch(1);
        m_cost = new QLabel;
        m_cost->setObjectName("effectCost");
        m_cost->setToolTip("What lives now, and what all effects in the view take of the graphics card's time");
        bar->addWidget(m_cost);
        bar->addSpacing(8);
        m_add = new QPushButton("+ Add layer");
        m_add->setObjectName("effectAddLayer");
        auto* menu = new QMenu(m_add);
        menu->setObjectName("effectLayerMenu");
        connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            menu->clear();
            fillLayers(m_s, *menu);
        });
        m_add->setMenu(menu);
        bar->addWidget(m_add);
        layout->addWidget(holder);
        m_tracks = new Tracks(shell);
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidget(m_tracks);
        layout->addWidget(scroll, 1);
        connect(m_play, &QToolButton::clicked, this, [this] {
            if (!m_s.playing && m_s.effect() && m_s.effect()->finished()) m_s.restart();
            else m_s.playing = !m_s.playing;
        });
        connect(m_repeat, &QToolButton::clicked, this, [this](bool on) { m_s.repeat = on; });
        connect(m_speed, &QComboBox::currentIndexChanged, this, [this] { m_s.speed = m_speed->currentData().toFloat(); });
        shell.every(1.0 / 30.0, this, [this, &shell] {
            if (shell.panelVisible("effectTimeline")) refresh();
        });
    }
    ~EffectTimeline() override { m_s.release(); }

private:
    void refresh()
    {
        const bool open = !m_s.document.path().empty();
        if (const bool on = m_s.playing; on != m_shownPlaying) m_play->setIcon(icon((m_shownPlaying = on) ? "pause" : "play"));
        m_repeat->setChecked(m_s.repeat);
        m_add->setEnabled(open);
        m_play->setEnabled(m_s.canPlay());
        m_time->setText(!open ? QString("No effect open") : !m_s.effect() ? QString("It plays here in Edit mode") : QString("%1 / %2 s").arg(double(m_s.effect()->file().loop ? m_s.effect()->time() : m_s.time()), 0, 'f', 2).arg(double(m_s.length()), 0, 'f', 2));
        m_cost->setText(m_s.effect() ? m_s.cost : QString());
        m_tracks->refresh();
    }

    EffectSession& m_s;
    QToolButton *m_play, *m_repeat;
    QComboBox* m_speed;
    QLabel *m_time, *m_cost;
    QPushButton* m_add;
    Tracks* m_tracks;
    bool m_shownPlaying = false;
};

// -----------------------------------------------------------------------------
// The values
// -----------------------------------------------------------------------------

class EffectPanel : public QWidget {
public:
    explicit EffectPanel(Shell& shell) : m_shell(shell), m_editor(shell.editor()), m_s(sessionOf(shell)), m_doc(m_s.document)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_bar = new QWidget;
        auto* bar = new QHBoxLayout(m_bar);
        bar->setContentsMargins(8, 8, 8, 8);
        bar->setSpacing(4);
        m_path = new QLabel;
        m_path->setObjectName("effectPath");
        m_path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_save = new QPushButton("Save");
        m_save->setObjectName("effectSave");
        m_save->setToolTip("Writes the file  (Ctrl+S here)");
        m_revert = new QPushButton("Revert");
        m_revert->setObjectName("effectRevert");
        m_revert->setToolTip("Drops the changes since it was saved");
        bar->addWidget(m_path, 1);
        bar->addWidget(m_save);
        bar->addWidget(m_revert);
        layout->addWidget(m_bar);
        m_form = new Form(shell);
        m_form->onDone = [this] { m_doc.finish(); };
        layout->addWidget(m_form, 1);
        connect(m_save, &QPushButton::clicked, this, [this] { m_editor.saveAsset(m_doc.path()); });
        connect(m_revert, &QPushButton::clicked, this, [this] { DataAssets::revert(m_doc.path()); });
        fill();
        shell.every(0.05, this, [this] { refresh(); });
    }

private:
    using Place = EffectDocument::Place;

    /// What the form was filled for: another one, and it is filled anew.
    std::string state() const
    {
        std::string s = m_doc.path() + "\n" + std::to_string(m_doc.selected()) + "\n" + std::to_string(reinterpret_cast<uintptr_t>(m_doc.type({m_doc.selected()})));
        const Json& l = m_doc.layer(m_doc.selected());
        s += m_doc.layerType(m_doc.selected()) + "\n" + (m_doc.layers() == 0 ? "none" : "");
        if (const auto at = l.find("modules"); at != l.end())
            for (const Json& m : *at) s += "\n" + m.value("type", std::string()) + (m.value("enabled", true) ? "" : " off");
        s += "\n" + std::to_string(m_doc.controls().size());
        return s;
    }

    void refresh()
    {
        const std::string& open = m_editor.asset().path();
        if (open.ends_with(".effect") && open != m_doc.path()) {
            m_doc.open(open);
            m_s.solo = -1;
            m_s.playing = true;
        }
        if (!m_form->busy()) m_doc.refresh();
        if (state() != m_state && !m_form->busy()) fill();
        const std::string& path = m_doc.path();
        const bool changed = !path.empty() && DataAssets::dirty(path);
        m_bar->setVisible(!path.empty());
        m_path->setText(QString::fromStdString(std::filesystem::path(path).stem().string()) + (changed ? "*" : ""));
        m_path->setToolTip(QString::fromStdString(path));
        m_save->setEnabled(changed);
        m_revert->setEnabled(changed);
        if (m_shown == m_doc.version() && !m_form->busy()) return;
        m_shown = m_doc.version();
        m_form->refresh();
    }

    void addField(Place place, const FieldInfo& f)
    {
        if (f.hidden) return;
        if (!f.header.empty()) m_form->addHeading(QString::fromStdString(f.header));
        m_form->addValue({.label = readable(f.name), .field = f, .get = [this, place, &f] { return m_doc.value(place, f); },
                          .set = [this, place, &f](const Json& v) { m_doc.setValue(place, f, v); },
                          .enabled = [&f] { return !f.readOnly; },
                          .standard = m_doc.standard(place, f)});
    }

    void addLayerValue(int layer, const char* what, const char* label, ve::FieldKind kind, const char* tip, const Json& otherwise)
    {
        FieldInfo f{.name = what, .kind = kind, .min = 0.0f, .max = kind == ve::FieldKind::Float ? 600.0f : 0.0f, .speed = 0.01f, .tooltip = tip};
        m_form->addValue({.label = label, .field = f,
                          .get = [this, layer, what, otherwise] { return what == std::string("name") ? Json(m_doc.layerName(layer)) : m_doc.layer(layer).value(what, otherwise); },
                          .set = [this, layer, what](const Json& v) { m_doc.setLayer(layer, what, v); }});
    }

    void fill()
    {
        const std::string now = state();
        const bool same = now.substr(0, now.find('\n')) == m_state.substr(0, m_state.find('\n'));
        m_state = now;
        m_shown = ~0u;
        m_form->clear(same);
        if (m_doc.path().empty()) {
            m_form->addHint("No effect open.\n\nAn effect is sparks, smoke, light, marks and sound that play together. Double-click one in the Assets panel, or make one with Assets > New > Effect.");
            return;
        }
        const ve::TypeInfo* effect = m_doc.type({});
        if (m_doc.layers() == 0) {
            m_form->addSection("Start from");
            std::vector<FormButton> examples;
            for (const EffectExample& e : effectExamples())
                examples.push_back({QString::fromStdString(e.name), "Makes this effect a copy of it, to change", [this, &e] { m_doc.replace(e.content); }});
            m_form->addButtons(std::move(examples), 2);
            m_form->addHint("Or add layers one by one with + Add layer under the view.");
        }
        if (const int l = m_doc.selected(); l >= 0) fillLayer(l);
        m_form->addSection("The effect");
        if (effect)
            for (const FieldInfo& f : effect->fields) addField({}, f);
        fillControls();
    }

    void fillLayer(int l)
    {
        const ve::TypeInfo* type = m_doc.type({l});
        m_form->addSection("Layer");
        addLayerValue(l, "name", "Name", ve::FieldKind::String, "", "");
        m_form->addHint("Kind: " + QString::fromStdString(m_doc.layerType(l)));
        addLayerValue(l, "start", "Start", ve::FieldKind::Float, "Seconds into the effect when it begins.", 0.0f);
        addLayerValue(l, "length", "Length", ve::FieldKind::Float, "Seconds it lasts; 0 = a single moment.", 0.0f);
        if (!type) {
            m_form->addHint("This program doesn't have this kind of layer. What is in the file stays as it is. If it comes from the project's code, build that.");
            return;
        }
        // (Each heading of the type's fields a section of its own: there are many.)
        bool any = false;
        for (const FieldInfo& f : type->fields) {
            if (f.hidden) continue;
            FieldInfo plain = f;
            if (!f.header.empty() || !any) m_form->addSection(f.header.empty() ? "Values" : QString::fromStdString(f.header));
            any = true;
            m_form->addValue({.label = readable(f.name), .field = f, .get = [this, l, &f] { return m_doc.value({l}, f); },
                              .set = [this, l, &f](const Json& v) { m_doc.setValue({l}, f, v); },
                              .enabled = [&f] { return !f.readOnly; },
                              .standard = m_doc.standard({l}, f)});
        }
        if (!m_doc.takesModules(l)) return;
        const Json modules = m_doc.layer(l).value("modules", Json::array());
        for (int m = 0; m < int(modules.size()); ++m) {
            const std::string name = modules[size_t(m)].value("type", std::string());
            const ve::TypeInfo* t = m_doc.type({l, m});
            const bool on = modules[size_t(m)].value("enabled", true);
            Section* section = m_form->addSection(QString::fromStdString(name));
            auto* box = new QCheckBox;
            box->setObjectName("moduleOn." + QString::fromStdString(name));
            box->setChecked(on);
            box->setToolTip("Switches it off for now");
            connect(box, &QCheckBox::clicked, this, [this, l, m](bool checked) { m_doc.setModuleEnabled(l, m, checked); }, Qt::QueuedConnection);
            auto* remove = new QToolButton;
            remove->setObjectName("moduleRemove." + QString::fromStdString(name));
            remove->setText(QString(QChar(0x00d7)));
            remove->setToolTip("Takes it out");
            connect(remove, &QToolButton::clicked, this, [this, l, m] { m_doc.removeModule(l, m); }, Qt::QueuedConnection);
            section->bar()->addWidget(box);
            section->bar()->addWidget(remove);
            if (!t) m_form->addHint("This program doesn't have this kind of module.");
            else
                for (const FieldInfo& f : t->fields) addField({l, m}, f);
        }
        m_form->addSection("More");
        auto* add = new QPushButton("+ Add module");
        add->setObjectName("effectAddModule");
        add->setToolTip("Wind, turbulence, collision... what acts on the particles");
        auto* menu = new QMenu(add);
        for (const ve::TypeInfo* t : ve::TypeRegistry::get().kindsOf<vfx::EffectModule>())
            menu->addAction(QString::fromStdString(t->name), this, [this, l, name = t->name] { m_doc.addModule(l, name); }, Qt::QueuedConnection);
        add->setMenu(menu);
        m_form->addWidget(add);
    }

    void fillControls()
    {
        m_form->addSection("Controls", true);
        m_form->addHint("What whoever places the effect can change without opening it: how much, how strong. A control multiplies the values it lists.");
        for (int i = 0; i < int(m_doc.controls().size()); ++i) {
            const auto read = [this, i](const char* what, const Json& otherwise) {
                const Json& all = m_doc.controls();
                return size_t(i) < all.size() ? all[size_t(i)].value(what, otherwise) : otherwise;
            };
            m_form->addValue({.label = "Name", .field = {.name = "control." + std::to_string(i) + ".name", .kind = ve::FieldKind::String, .tooltip = "What it is called where the effect is placed"},
                              .get = [read] { return read("name", ""); }, .set = [this, i](const Json& v) { m_doc.setControl(i, "name", v); },
                              .buttons = {{QString(QChar(0x00d7)), "Takes the control out", [this, i] { m_doc.removeControl(i); }}}});
            FieldInfo value{.name = "control." + std::to_string(i) + ".value", .kind = ve::FieldKind::Float, .min = 0.0f, .max = 10.0f, .speed = 0.01f, .tooltip = "What it is unless it is set where the effect is placed"};
            m_form->addValue({.label = "    usual value", .field = value, .get = [read] { return read("value", 1.0f); }, .set = [this, i](const Json& v) { m_doc.setControl(i, "value", v); }});
            FieldInfo fields{.name = "control." + std::to_string(i) + ".fields", .kind = ve::FieldKind::String, .tooltip = "The values it multiplies"};
            fields.list.separators = ";";
            fields.choices = [this](const void*) {
                std::vector<ve::FieldChoice> out;
                for (std::string& name : m_doc.controllable()) out.push_back({.value = std::move(name)});
                return out;
            };
            m_form->addValue({.label = "    multiplies", .field = fields,
                              .get = [read] {
                                  std::string text;
                                  for (const Json& f : read("fields", Json::array())) text += (text.empty() ? "" : "; ") + f.get<std::string>();
                                  return Json(text);
                              },
                              .set = [this, i, list = fields.list](const Json& v) {
                                  Json names = Json::array();
                                  for (const ve::FieldItem& item : ve::splitFieldItems(list, v.get<std::string>())) names.push_back(item.name);
                                  m_doc.setControl(i, "fields", names);
                              }});
        }
        m_form->addButtons({{"+ Add control", "A number that whoever places the effect can change", [this] { m_doc.addControl(); }}});
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    EffectSession& m_s;
    EffectDocument& m_doc;
    QWidget* m_bar;
    QLabel* m_path;
    QPushButton *m_save, *m_revert;
    Form* m_form;
    std::string m_state;
    uint32_t m_shown = ~0u; ///< the document's version the form shows
};

/// Below a ParticleEmitter or Fire: goes on with it as an effect file, with all an effect can have.
template <class T>
QWidget* toEffectButton(Shell& shell, const std::vector<ve::GameObject*>& objects)
{
    if (objects.size() != 1) return nullptr;
    auto* button = new QPushButton("Turn into an effect file");
    button->setObjectName("toEffect");
    button->setToolTip("Makes an effect file that looks nearly the same, and plays it here instead");
    QObject::connect(button, &QPushButton::clicked, &shell, [&shell] {
        ve::Editor& ed = shell.editor();
        ve::GameObject* o = ed.selected();
        T* from = o ? o->getComponent<T>() : nullptr;
        if (!from) return;
        std::string name;
        for (const char c : o->name()) name += std::isalnum(uint8_t(c)) ? char(std::tolower(uint8_t(c))) : '_';
        std::string path = "effects/" + name + ".effect";
        for (int i = 2; DataAssets::exists(path); ++i) path = "effects/" + name + "_" + std::to_string(i) + ".effect";
        if (!ed.createAsset(path, vfx::effectOf(*from))) return;
        ed.beginChange();
        from->enabled = false;
        auto& player = o->addComponent<vfx::EffectPlayer>();
        player.persistent = true;
        player.effect = path;
        ed.endChange("Turn into an effect file");
        ed.openAsset(path);
    }, Qt::QueuedConnection); // (the inspector makes its rows, and this button, again)
    return button;
}

} // namespace

void addEffects(Shell& shell)
{
    shell.addInspectorPart("ParticleEmitter", toEffectButton<vfx::ParticleEmitter>);
    shell.addInspectorPart("Fire", toEffectButton<vfx::Fire>);
    ve::Editor& ed = shell.editor();
    EffectDocument& doc = sessionOf(shell).document;
    const std::vector<OwnCommand> commands = {
        {"scene.save", [&ed, &doc] { ed.saveAsset(doc.path()); }, [&doc] { return !doc.path().empty() && DataAssets::dirty(doc.path()); }},
        {"edit.undo", [&doc] { doc.undo(); }, [&doc] { return doc.canUndo(); }},
        {"edit.redo", [&doc] { doc.redo(); }, [&doc] { return doc.canRedo(); }},
    };
    shell.addPanel({.id = "effect", .title = "Effect", .area = Area::Right, .make = [](Shell& s) { return new EffectPanel(s); }, .commands = commands, .opens = ".effect"});
    shell.addPanel({.id = "effectTimeline", .title = "Effect timeline", .area = Area::Bottom, .make = [](Shell& s) { return new EffectTimeline(s); }, .commands = commands, .opens = ".effect"});
}

} // namespace veditor
