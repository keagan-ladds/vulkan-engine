// The effect editor's two panels: an effect's layers on a timeline, and the
// values of the effect and its selected layer.
//
// Neither knows any kind of layer: what can be added and what it has is what the
// TypeRegistry lists (docs/31-effect-files.md, "Kinds of your own").

#include "EffectPanels.hpp"

#include "EffectWindow.hpp"
#include "Form.hpp"
#include "Theme.hpp"

#include <ve/assets/DataAsset.hpp>
#include <vfx/Effect.hpp>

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
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>

namespace veditor {

namespace {

using ve::DataAssets;
using ve::FieldInfo;
using ve::Json;

QColor colorOfLayer(const std::string& type)
{
    // (Far apart round the circle, in the order the kinds are listed.)
    const auto kinds = ve::TypeRegistry::get().kindsOf<vfx::EffectLayer>();
    const auto at = std::find_if(kinds.begin(), kinds.end(), [&](const ve::TypeInfo* t) { return t->name == type; });
    return QColor::fromHsvF(float(std::fmod(0.08 + 0.381966 * double(at - kinds.begin()), 1.0)), 0.5f, 0.75f);
}

/// "Add layer": every kind there is, and the layers of the examples.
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
        to->addAction(titleOf(*t), [&s, name = t->name] { s.document.addLayer({{"type", name}, {"length", 1.0f}}); })->setToolTip(QString::fromStdString(t->about));
        to->setToolTipsVisible(true);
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
    explicit Tracks(EffectSession& session) : m_s(session), m_doc(m_s.document)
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
            setToolTip(hit.part == Part::Eye ? "Turns the layer on or off, also in the game." : hit.part == Part::Solo ? "Plays only this layer, in this editor." : hit.part == Part::End ? "End of the effect. Drag to change its duration." : hit.part == Part::Bar ? "Solid: emitting. Faded: particles still alive." : "");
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
        else if (e->key() == Qt::Key_Space) m_s.toggle();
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
            p.setBrush(m_s.solo == i ? QColor(0x4a, 0x40, 0x20) : Qt::NoBrush);
            p.drawRoundedRect(QRectF(27, y + kRow * 0.5 - 8, 16, 16), 3, 3); // (a button)
            p.drawText(QRectF(27, y, 16, kRow), Qt::AlignCenter, "S");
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
        const double now = x(std::min({loops ? m_s.effect()->time() : m_s.time(), m_s.length(), span()})); // (held at the end while the last particles fade)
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
    explicit EffectTimeline(EffectWindow& window) : m_s(window.session())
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
        m_play = button("effectPlay", "play", {}, "Plays or pauses the effect (Space).");
        connect(button("effectRestart", "reset", {}, "Restarts the effect."), &QToolButton::clicked, this, [this] { m_s.restart(); });
        m_repeat = button("effectRepeat", {}, "Repeat", "Repeats the preview. Use the effect's Loop setting to repeat it in the game.", true);
        m_speed = new QComboBox;
        m_speed->setObjectName("effectSpeed");
        for (const float v : {0.1f, 0.25f, 0.5f, 1.0f, 2.0f}) m_speed->addItem(QString::number(double(v)) + QChar(0x00d7), v);
        m_speed->setCurrentIndex(3);
        m_speed->setToolTip("Preview speed.");
        bar->addWidget(m_speed);
        m_time = new QLabel;
        m_time->setObjectName("effectTime");
        bar->addSpacing(8);
        bar->addWidget(m_time);
        bar->addStretch(1);
        m_cost = new QLabel;
        m_cost->setObjectName("effectCost");
        m_cost->setToolTip("Live particles, and GPU time per frame.");
        bar->addWidget(m_cost);
        bar->addSpacing(8);
        m_add = new QPushButton("Add layer");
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
        m_tracks = new Tracks(m_s);
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidget(m_tracks);
        layout->addWidget(scroll, 1);
        connect(m_play, &QToolButton::clicked, this, [this] { m_s.toggle(); });
        connect(m_repeat, &QToolButton::clicked, this, [this](bool on) { m_s.repeat = on; });
        connect(m_speed, &QComboBox::currentIndexChanged, this, [this] { m_s.speed = m_speed->currentData().toFloat(); });
        window.every(1.0 / 30.0, [this] { refresh(); });
    }

private:
    void refresh()
    {
        const bool open = !m_s.document.path().empty();
        if (const bool on = m_s.playing; on != m_shownPlaying) m_play->setIcon(icon((m_shownPlaying = on) ? "pause" : "play"));
        m_repeat->setChecked(m_s.repeat);
        m_add->setEnabled(open);
        m_play->setEnabled(open);
        m_time->setText(!open ? QString("No effect open") : !m_s.effect() ? QString("Can't play") : QString("%1 / %2 s").arg(double(std::min(m_s.effect()->file().loop ? m_s.effect()->time() : m_s.time(), m_s.length())), 0, 'f', 2).arg(double(m_s.length()), 0, 'f', 2));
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

class EffectValues : public QWidget {
public:
    explicit EffectValues(EffectWindow& window) : m_doc(window.session().document)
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
        m_save->setToolTip("Saves the effect (Ctrl+S).");
        m_revert = new QPushButton("Revert");
        m_revert->setObjectName("effectRevert");
        m_revert->setToolTip("Discards changes since the last save.");
        bar->addWidget(m_path, 1);
        bar->addWidget(m_save);
        bar->addWidget(m_revert);
        layout->addWidget(m_bar);
        m_form = new Form(window);
        m_form->onDone = [this] { m_doc.finish(); };
        layout->addWidget(m_form, 1);
        connect(m_save, &QPushButton::clicked, this, [&window] { window.save(); });
        connect(m_revert, &QPushButton::clicked, this, [this] { DataAssets::revert(m_doc.path()); });
        fill();
        window.every(0.05, [this] { refresh(); });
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
        if (!f.header.empty()) m_form->addHeading(QString::fromStdString(f.header), f.headerClosed);
        m_form->addValue({.label = labelOf(f), .field = f, .get = [this, place, &f] { return m_doc.value(place, f); },
                          .set = [this, place, &f](const Json& v) { m_doc.setValue(place, f, v); },
                          .enabled = [this, place, &f] { return !f.readOnly && m_doc.usable(place, f); },
                          .standard = m_doc.standard(place, f)});
    }

    void addLayerValue(int layer, const char* what, const char* label, ve::FieldKind kind, const char* tip, const Json& otherwise, const char* unit = "", const char* zero = "")
    {
        FieldInfo f{.name = what, .kind = kind, .min = 0.0f, .max = kind == ve::FieldKind::Float ? 600.0f : 0.0f, .speed = 0.01f, .unit = unit, .zero = zero, .tooltip = tip};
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
            m_form->addHint("No effect open.\n\nAn effect combines particles, smoke, light, decals and sound. Open one with File > Open effect, or create one with File > New effect.");
            return;
        }
        const ve::TypeInfo* effect = m_doc.type({});
        if (m_doc.layers() == 0) {
            m_form->addSection("Templates");
            std::vector<FormButton> examples;
            for (const EffectExample& e : effectExamples())
                examples.push_back({QString::fromStdString(e.name), "Fills this effect with a copy of the template.", [this, &e] { m_doc.replace(e.content); }});
            m_form->addButtons(std::move(examples), 2);
            m_form->addHint("Or build your own with Add layer, above the timeline.");
        }
        if (const int l = m_doc.selected(); l >= 0) fillLayer(l);
        m_form->addSection("Effect");
        if (effect)
            for (const FieldInfo& f : effect->fields) addField({}, f);
        fillControls();
    }

    void fillLayer(int l)
    {
        const ve::TypeInfo* type = m_doc.type({l});
        m_form->addSection(type ? titleOf(*type) + " layer" : QString("Layer"));
        addLayerValue(l, "name", "Name", ve::FieldKind::String, "Name shown in the timeline.", "");
        m_form->addHint(type ? QString::fromStdString(type->about) : "Type: " + readable(m_doc.layerType(l)));
        addLayerValue(l, "start", "Start", ve::FieldKind::Float, "Time at which the layer starts.", 0.0f, "s");
        addLayerValue(l, "length", "Length", ve::FieldKind::Float, "How long the layer lasts. Once triggers it a single time.", 0.0f, "s", "Once");
        if (!type) {
            m_form->addHint("Unknown layer type. Its data is kept. If it comes from the project's code, build the project first.");
            return;
        }
        // (Each heading of the type's fields a section of its own: there are many.)
        bool any = false;
        for (const FieldInfo& f : type->fields) {
            if (f.hidden) continue;
            FieldInfo plain = f;
            if (!f.header.empty() || !any) m_form->addSection(f.header.empty() ? "Settings" : QString::fromStdString(f.header), f.headerClosed);
            any = true;
            m_form->addValue({.label = labelOf(f), .field = f, .get = [this, l, &f] { return m_doc.value({l}, f); },
                              .set = [this, l, &f](const Json& v) { m_doc.setValue({l}, f, v); },
                              .enabled = [this, l, &f] { return !f.readOnly && m_doc.usable({l}, f); },
                              .standard = m_doc.standard({l}, f)});
        }
        if (!m_doc.takesModules(l)) return;
        const Json modules = m_doc.layer(l).value("modules", Json::array());
        for (int m = 0; m < int(modules.size()); ++m) {
            const std::string name = modules[size_t(m)].value("type", std::string());
            const ve::TypeInfo* t = m_doc.type({l, m});
            const bool on = modules[size_t(m)].value("enabled", true);
            Section* section = m_form->addSection(t ? titleOf(*t) : readable(name));
            if (t) section->setToolTip(QString::fromStdString(t->about));
            auto* box = new QCheckBox;
            box->setObjectName("moduleOn." + QString::fromStdString(name));
            box->setChecked(on);
            box->setToolTip("Turns this module on or off.");
            connect(box, &QCheckBox::clicked, this, [this, l, m](bool checked) { m_doc.setModuleEnabled(l, m, checked); }, Qt::QueuedConnection);
            auto* remove = new QToolButton;
            remove->setObjectName("moduleRemove." + QString::fromStdString(name));
            remove->setText(QString(QChar(0x00d7)));
            remove->setToolTip("Removes this module.");
            connect(remove, &QToolButton::clicked, this, [this, l, m] { m_doc.removeModule(l, m); }, Qt::QueuedConnection);
            section->bar()->addWidget(box);
            section->bar()->addWidget(remove);
            if (!t) m_form->addHint("Unknown module type. Its data is kept.");
            else
                for (const FieldInfo& f : t->fields) addField({l, m}, f);
        }
        m_form->addSection("Modules");
        auto* add = new QPushButton("Add module");
        add->setObjectName("effectAddModule");
        add->setToolTip("Adds wind, turbulence, collision or another behavior to the particles.");
        auto* menu = new QMenu(add);
        for (const ve::TypeInfo* t : ve::TypeRegistry::get().kindsOf<vfx::EffectModule>())
            menu->addAction(titleOf(*t), this, [this, l, name = t->name] { m_doc.addModule(l, name); }, Qt::QueuedConnection)->setToolTip(QString::fromStdString(t->about));
        add->setMenu(menu);
        m_form->addWidget(add);
    }

    void fillControls()
    {
        m_form->addSection("Controls", true);
        m_form->addHint("Controls let you adjust an effect where it is placed, without editing the file. Each one multiplies the values it lists.");
        for (int i = 0; i < int(m_doc.controls().size()); ++i) {
            const auto read = [this, i](const char* what, const Json& otherwise) {
                const Json& all = m_doc.controls();
                return size_t(i) < all.size() ? all[size_t(i)].value(what, otherwise) : otherwise;
            };
            m_form->addValue({.label = "Name", .field = {.name = "control." + std::to_string(i) + ".name", .kind = ve::FieldKind::String, .tooltip = "Name shown where the effect is placed."},
                              .get = [read] { return read("name", ""); }, .set = [this, i](const Json& v) { m_doc.setControl(i, "name", v); },
                              .buttons = {{QString(QChar(0x00d7)), "Removes this control.", [this, i] { m_doc.removeControl(i); }}}});
            FieldInfo value{.name = "control." + std::to_string(i) + ".value", .kind = ve::FieldKind::Float, .min = 0.0f, .max = 10.0f, .speed = 0.01f, .tooltip = "Value used unless it is changed where the effect is placed."};
            m_form->addValue({.label = "    Default value", .field = value, .get = [read] { return read("value", 1.0f); }, .set = [this, i](const Json& v) { m_doc.setControl(i, "value", v); }});
            FieldInfo fields{.name = "control." + std::to_string(i) + ".fields", .kind = ve::FieldKind::String, .tooltip = "Values this control multiplies."};
            fields.list.separators = ";";
            fields.choices = [this](const void*) {
                std::vector<ve::FieldChoice> out;
                for (std::string& name : m_doc.controllable()) out.push_back({.value = std::move(name)});
                return out;
            };
            m_form->addValue({.label = "    Multiplies", .field = fields,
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
        m_form->addButtons({{"Add control", "Adds a value that can be changed wherever the effect is placed.", [this] { m_doc.addControl(); }}});
    }

    EffectDocument& m_doc;
    QWidget* m_bar;
    QLabel* m_path;
    QPushButton *m_save, *m_revert;
    Form* m_form;
    std::string m_state;
    uint32_t m_shown = ~0u; ///< the document's version the form shows
};

} // namespace

QWidget* makeEffectTimeline(EffectWindow& window) { return new EffectTimeline(window); }
QWidget* makeEffectValues(EffectWindow& window) { return new EffectValues(window); }

} // namespace veditor
