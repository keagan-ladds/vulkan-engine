// The widgets for numbers and colours that change along 0..1 (ve::Curve,
// ve::Gradient): drawn, and edited by dragging their keys.

#include "CurveFields.hpp"

#include "Theme.hpp"

#include <ve/core/Curve.hpp>

#include <QColorDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace veditor {

using ve::Json;

namespace {

constexpr int kMargin = 7; ///< round the plot, so that keys at its edge can be seen whole

float toScreen(float linear) { return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f; }
float toLinear(float screen) { return screen <= 0.04045f ? screen / 12.92f : std::pow((screen + 0.055f) / 1.055f, 2.4f); }

/// A colour on the screen; one that is brighter than white keeps its hue.
QColor shown(const glm::vec4& c, bool opacity)
{
    const float most = std::max({1.0f, c.r, c.g, c.b});
    QColor q;
    const auto part = [&](float v) { return std::clamp(toScreen(std::max(v, 0.0f) / most), 0.0f, 1.0f); };
    q.setRgbF(part(c.r), part(c.g), part(c.b), opacity ? std::clamp(c.a, 0.0f, 1.0f) : 1.0f);
    return q;
}

QHBoxLayout* rowOf(QWidget* w)
{
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);
    return row;
}

/// Keys along 0..1 that the mouse moves: what curves and gradients share.
/// A drag moves one, a double click adds one or takes one away, as do Delete and a right click.
class KeyStrip : public QWidget {
public:
    KeyStrip()
    {
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
    }
    bool dragging() const { return m_dragging; }
    int key() const { return m_key; }
    void choose(int key)
    {
        m_key = key;
        update();
    }

    std::function<void()> onPick, onDone;

protected:
    virtual int keys() const = 0;
    virtual QPointF at(int key) const = 0;              ///< where it is drawn
    virtual int move(int key, QPointF to) = 0;          ///< @return its place in the list now
    virtual int add(QPointF to) = 0;                    ///< @return its place in the list
    virtual void remove(int key) = 0;

    QRectF plot() const { return QRectF(rect()).adjusted(kMargin, kMargin, -kMargin, -kMargin); }
    float along(double x) const { return float(std::clamp((x - plot().left()) / std::max(plot().width(), 1.0), 0.0, 1.0)); }

    void mousePressEvent(QMouseEvent* e) override
    {
        const int hit = under(e->position());
        if (e->button() == Qt::RightButton) {
            if (hit >= 0) take(hit);
            return;
        }
        if (e->button() != Qt::LeftButton) return;
        m_key = hit;
        m_dragging = hit >= 0;
        if (onPick) onPick();
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_dragging && m_key >= 0) {
            m_key = move(m_key, e->position());
            m_moved = true;
            update();
        } else setCursor(under(e->position()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        m_dragging = false;
        if (std::exchange(m_moved, false) && onDone) onDone();
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton) return;
        if (const int hit = under(e->position()); hit >= 0) return take(hit);
        m_key = add(e->position());
        m_dragging = true; // (and on with the mouse)
        m_moved = true;
        if (onPick) onPick();
        update();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && m_key >= 0) take(m_key);
        else QWidget::keyPressEvent(e);
    }

private:
    int under(QPointF p) const
    {
        int best = -1;
        double near = 10.0;
        for (int i = 0; i < keys(); ++i)
            if (const QPointF d = at(i) - p; std::hypot(d.x(), d.y()) < near) {
                near = std::hypot(d.x(), d.y());
                best = i;
            }
        return best;
    }
    void take(int key)
    {
        if (keys() < 2) return;
        m_dragging = false;
        remove(key);
        m_key = -1;
        if (onPick) onPick();
        if (onDone) onDone();
        update();
    }

    int m_key = -1;
    bool m_dragging = false, m_moved = false;
};

// --- Curve ---------------------------------------------------------------------------

class CurveStrip : public KeyStrip {
public:
    explicit CurveStrip(const ve::FieldInfo& f) : m_min(f.min), m_max(f.max)
    {
        setObjectName("curve");
        setFixedHeight(84);
        setToolTip("Drag points to change the curve. Double-click to add or remove one.");
    }
    std::vector<ve::Curve::Key> list{{0.0f, 1.0f}};
    std::function<void()> onChange;

protected:
    int keys() const override { return int(list.size()); }
    /// The value at the top of the plot: as far as the curve needs.
    float top() const
    {
        if (dragging()) return m_top;
        float most = 0.0f;
        for (const auto& k : list) most = std::max(most, k.value);
        m_top = std::max(most * 1.15f, 1.0f);
        if (m_max > m_min) m_top = std::min(m_top, m_max);
        return m_top;
    }
    float bottom() const
    {
        float least = m_max > m_min ? std::max(m_min, 0.0f) : 0.0f;
        for (const auto& k : list) least = std::min(least, k.value);
        return least;
    }
    double y(float value) const { return plot().bottom() - (value - bottom()) / std::max(top() - bottom(), 1e-6f) * plot().height(); }
    QPointF at(int i) const override { return {plot().left() + list[size_t(i)].t * plot().width(), y(list[size_t(i)].value)}; }
    ve::Curve::Key keyAt(QPointF p) const
    {
        float v = bottom() + float((plot().bottom() - p.y()) / plot().height()) * (top() - bottom());
        v = m_max > m_min ? std::clamp(v, m_min, m_max) : v;
        return {std::round(along(p.x()) * 200.0f) / 200.0f, std::round(v * 1000.0f) / 1000.0f};
    }
    int put(ve::Curve::Key k)
    {
        const auto place = std::upper_bound(list.begin(), list.end(), k, [](const auto& a, const auto& b) { return a.t < b.t; });
        const int i = int(place - list.begin());
        list.insert(place, k);
        onChange();
        return i;
    }
    int move(int i, QPointF p) override
    {
        // (Above the plot it grows further, as a drag of a number would.)
        if (p.y() < plot().top() && (m_max <= m_min || m_top < m_max)) m_top = m_max > m_min ? std::min(m_top * 1.03f, m_max) : m_top * 1.03f;
        const auto k = keyAt(p);
        list.erase(list.begin() + i);
        return put(k);
    }
    int add(QPointF p) override { return put(keyAt(p)); }
    void remove(int i) override
    {
        list.erase(list.begin() + i);
        onChange();
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0x45, 0x45, 0x45)));
        p.setBrush(QColor(0x1b, 0x1b, 0x1b));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        p.setPen(QColor(0x30, 0x30, 0x30));
        for (int i = 1; i < 4; ++i) p.drawLine(QPointF(plot().left() + plot().width() * i / 4, plot().top()), QPointF(plot().left() + plot().width() * i / 4, plot().bottom()));
        if (top() > 1.0f) p.drawLine(QPointF(plot().left(), y(1.0f)), QPointF(plot().right(), y(1.0f)));
        const ve::Curve curve{list};
        QPainterPath line;
        for (int i = 0; i <= 64; ++i) {
            const QPointF q(plot().left() + plot().width() * i / 64.0, y(curve.at(float(i) / 64.0f)));
            i == 0 ? line.moveTo(q) : line.lineTo(q);
        }
        QPainterPath under = line;
        under.lineTo(plot().bottomRight());
        under.lineTo(plot().bottomLeft());
        QColor fill = colors::kAccent;
        fill.setAlpha(40);
        p.fillPath(under, fill);
        p.setPen(QPen(colors::kAccent, 1.8));
        p.setBrush(Qt::NoBrush);
        p.drawPath(line);
        for (int i = 0; i < keys(); ++i) {
            p.setPen(QPen(QColor(0x1b, 0x1b, 0x1b), 1));
            p.setBrush(i == key() ? QColor(Qt::white) : colors::kAccent.lighter(140));
            p.drawEllipse(at(i), 4.5, 4.5);
        }
        QFont font = p.font();
        font.setPixelSize(10);
        p.setFont(font);
        p.setPen(colors::kDim);
        p.drawText(plot().adjusted(2, -2, -2, 0), Qt::AlignTop | Qt::AlignRight, QString::number(key() >= 0 && key() < keys() ? list[size_t(key())].value : top(), 'g', 3));
    }

private:
    float m_min, m_max;
    mutable float m_top = 1.0f;
};

class CurveField : public FieldWidget {
public:
    explicit CurveField(const ve::FieldInfo& f)
    {
        setProperty("tall", true);
        m_strip = new CurveStrip(f);
        rowOf(this)->addWidget(m_strip);
        m_strip->onChange = [this] {
            Json j = Json::array();
            for (const auto& k : m_strip->list) j.push_back({k.t, k.value});
            m_value = j;
            onChange(j);
        };
        m_strip->onDone = [this] { onDone(); };
    }
    void display(const Json& value, bool) override
    {
        if (busy() || value == m_value) return;
        ve::Curve curve;
        ve::detail::fromJson(value, curve);
        m_value = value;
        m_strip->list = curve.keys();
        m_strip->choose(-1);
    }
    bool busy() const override { return m_strip->dragging(); }

private:
    CurveStrip* m_strip;
    Json m_value;
};

// --- Gradient ------------------------------------------------------------------------

class GradientStrip : public KeyStrip {
public:
    GradientStrip()
    {
        setObjectName("gradient");
        setFixedHeight(40);
        setToolTip("Click a marker to edit its color, or drag it. Double-click to add or remove one.");
    }
    std::vector<ve::Gradient::Key> list{{0.0f, glm::vec4(1.0f)}};
    std::function<void()> onChange;

protected:
    int keys() const override { return int(list.size()); }
    QRectF bar() const { return plot().adjusted(0, -3, 0, -12); }
    QPointF at(int i) const override { return {plot().left() + list[size_t(i)].t * plot().width(), plot().bottom() - 4}; }
    int put(ve::Gradient::Key k)
    {
        const auto place = std::upper_bound(list.begin(), list.end(), k, [](const auto& a, const auto& b) { return a.t < b.t; });
        const int i = int(place - list.begin());
        list.insert(place, k);
        onChange();
        return i;
    }
    int move(int i, QPointF p) override
    {
        ve::Gradient::Key k = list[size_t(i)];
        k.t = std::round(along(p.x()) * 200.0f) / 200.0f;
        list.erase(list.begin() + i);
        return put(k);
    }
    int add(QPointF p) override { return put({along(p.x()), ve::Gradient{list}.at(along(p.x()))}); }
    void remove(int i) override
    {
        list.erase(list.begin() + i);
        onChange();
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        // (A single colour has one mark: the whole bar is it.)
        if (list.size() == 1 && e->button() == Qt::LeftButton && bar().contains(e->position())) {
            choose(0);
            if (onPick) onPick();
            return;
        }
        KeyStrip::mousePressEvent(e);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const ve::Gradient gradient{list};
        // The colour above, how much covers below it: over squares.
        const QRectF b = bar();
        for (int y = 0; y * 6 < b.height(); ++y)
            for (int x = 0; x * 6 < b.width(); ++x)
                p.fillRect(QRectF(b.left() + x * 6, b.top() + y * 6, 6, 6).intersected(b), (x + y) % 2 ? QColor(0x55, 0x55, 0x55) : QColor(0x38, 0x38, 0x38));
        for (int x = 0; x < int(b.width()); ++x) {
            const glm::vec4 c = gradient.at(float(x) / float(std::max(b.width() - 1.0, 1.0)));
            p.fillRect(QRectF(b.left() + x, b.top(), 1.0, b.height() * 0.5), shown(c, false));
            p.fillRect(QRectF(b.left() + x, b.top() + b.height() * 0.5, 1.0, b.height() * 0.5), shown(c, true));
        }
        p.setPen(QColor(0x45, 0x45, 0x45));
        p.setBrush(Qt::NoBrush);
        p.drawRect(b.adjusted(-0.5, -0.5, 0.5, 0.5));
        for (int i = 0; i < keys(); ++i) {
            const QPointF q = at(i);
            QPolygonF mark;
            mark << QPointF(q.x(), b.bottom() + 1) << QPointF(q.x() + 5, q.y()) << QPointF(q.x() + 5, q.y() + 7) << QPointF(q.x() - 5, q.y() + 7) << QPointF(q.x() - 5, q.y());
            p.setPen(QPen(i == key() ? QColor(Qt::white) : QColor(0x8a, 0x8a, 0x8a), i == key() ? 1.6 : 1.0));
            p.setBrush(shown(list[size_t(i)].color, false));
            p.drawPolygon(mark);
        }
    }
};

class GradientField : public FieldWidget {
public:
    GradientField()
    {
        setProperty("tall", true);
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(3);
        m_strip = new GradientStrip;
        column->addWidget(m_strip);
        m_key = new QWidget;
        auto* row = new QGridLayout(m_key);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        row->setColumnStretch(2, 1);
        m_swatch = new QToolButton;
        m_swatch->setObjectName("gradientColour");
        m_swatch->setFixedSize(30, 22);
        m_swatch->setToolTip("Color of the selected marker.");
        m_bright = new NumberBox(0.02);
        m_bright->setObjectName("gradientBrightness");
        m_bright->setRange(0.0, 10000.0);
        m_bright->setToolTip("Brightness of the marker. Above 1 it glows.");
        m_opacity = new NumberBox(0.004);
        m_opacity->setObjectName("gradientOpacity");
        m_opacity->setRange(0.0, 1.0);
        m_opacity->setToolTip("Opacity of the marker. 0 is invisible, 1 is solid.");
        const auto named = [](const char* text) {
            auto* l = new QLabel(text);
            l->setObjectName("dim");
            return l;
        };
        row->addWidget(m_swatch, 0, 0);
        row->addWidget(named("Brightness"), 0, 1);
        row->addWidget(m_bright, 0, 2);
        row->addWidget(named("Opacity"), 1, 1);
        row->addWidget(m_opacity, 1, 2);
        column->addWidget(m_key);
        m_strip->onChange = [this] { send(); };
        m_strip->onPick = [this] { showKey(); };
        m_strip->onDone = [this] { onDone(); };
        connect(m_swatch, &QToolButton::clicked, this, [this] { choose(); });
        m_bright->onChange = [this] {
            glm::vec4& c = color();
            const float most = std::max({c.r, c.g, c.b}), to = float(m_bright->value());
            c = most > 1e-6f ? glm::vec4(glm::vec3(c) * (to / most), c.a) : glm::vec4(glm::vec3(to), c.a);
            send();
        };
        m_opacity->onChange = [this] {
            color().a = float(m_opacity->value());
            send();
        };
        m_bright->onDone = m_opacity->onDone = [this] { onDone(); };
        showKey();
    }
    void display(const Json& value, bool) override
    {
        if (busy() || value == m_value) return;
        ve::Gradient gradient;
        ve::detail::fromJson(value, gradient);
        m_value = value;
        m_strip->list = gradient.keys();
        if (m_strip->key() >= int(m_strip->list.size()) || m_strip->key() < 0) m_strip->choose(0);
        m_strip->update();
        showKey();
    }
    bool busy() const override { return m_choosing || m_strip->dragging() || m_bright->busy() || m_opacity->busy(); }

private:
    glm::vec4& color() { return m_strip->list[size_t(std::clamp(m_strip->key(), 0, int(m_strip->list.size()) - 1))].color; }
    void send()
    {
        Json j = Json::array();
        for (const auto& k : m_strip->list) j.push_back({k.t, k.color.r, k.color.g, k.color.b, k.color.a});
        m_value = j;
        onChange(j);
        showKey();
    }
    void showKey()
    {
        m_key->setEnabled(m_strip->key() >= 0);
        const glm::vec4 c = color();
        m_swatch->setStyleSheet(QString("QToolButton { background: %1; border: 1px solid #454545; border-radius: 4px; }").arg(shown(c, false).name()));
        if (!m_bright->busy()) m_bright->show(std::max({c.r, c.g, c.b}));
        if (!m_opacity->busy()) m_opacity->show(c.a);
        m_strip->update();
    }
    void choose()
    {
        m_choosing = true;
        const glm::vec4 before = color();
        const float most = std::max({1.0f, before.r, before.g, before.b});
        QColorDialog dialog(shown(before, false), this);
        dialog.setOption(QColorDialog::DontUseNativeDialog);
        connect(&dialog, &QColorDialog::currentColorChanged, this, [&](const QColor& q) { // (seen in the view while choosing)
            color() = {toLinear(float(q.redF())) * most, toLinear(float(q.greenF())) * most, toLinear(float(q.blueF())) * most, before.a};
            send();
        });
        if (dialog.exec() != QDialog::Accepted && color() != before) {
            color() = before;
            send();
        }
        m_choosing = false;
        onDone();
    }

    GradientStrip* m_strip;
    QWidget* m_key;
    QToolButton* m_swatch;
    NumberBox *m_bright, *m_opacity;
    Json m_value;
    bool m_choosing = false;
};

} // namespace

FieldWidget* makeCurveWidget(const ve::FieldInfo& field) { return new CurveField(field); }
FieldWidget* makeGradientWidget() { return new GradientField; }

} // namespace veditor
