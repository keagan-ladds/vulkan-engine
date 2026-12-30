#include "Fields.hpp"

#include "AssetDrag.hpp"
#include "Picker.hpp"
#include "Shell.hpp"
#include "Theme.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QAbstractItemView>
#include <QComboBox>
#include <QDropEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QStyle>
#include <QToolButton>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace veditor {

using ve::FieldInfo;
using ve::FieldKind;
using ve::Json;

// -----------------------------------------------------------------------------
// Numbers
// -----------------------------------------------------------------------------

NumberBox::NumberBox(double speed, bool whole) : m_speed(speed)
{
    setDecimals(whole ? 0 : 4);
    setRange(-1e9, 1e9);
    setButtonSymbols(QAbstractSpinBox::NoButtons);
    setKeyboardTracking(false);
    setFocusPolicy(Qt::StrongFocus);
    setSingleStep(whole ? 1.0 : std::max(speed, 0.001) * 10.0);
    setMinimumWidth(40);
    lineEdit()->installEventFilter(this);
    lineEdit()->setCursor(Qt::SizeHorCursor);
    // (Enter gives the keyboard back: Ctrl+Z then undoes the edit, not the typing.)
    connect(lineEdit(), &QLineEdit::returnPressed, this, [this] { clearFocus(); }, Qt::QueuedConnection);
    connect(this, &QDoubleSpinBox::valueChanged, this, [this] {
        m_changed = true;
        if (onChange) onChange();
    });
    connect(this, &QDoubleSpinBox::editingFinished, this, [this] {
        if (!m_dragging && std::exchange(m_changed, false) && onDone) onDone();
    });
}

QString NumberBox::textFromValue(double value) const
{
    QString text = QString::number(value, 'f', decimals());
    if (text.contains('.')) {
        while (text.endsWith('0')) text.chop(1);
        if (text.endsWith('.')) text.chop(1);
    }
    return text == "-0" ? "0" : text;
}

bool NumberBox::busy() const { return m_dragging || m_pressed || hasFocus(); }

void NumberBox::show(double value)
{
    if (busy() || value == this->value()) return;
    const QSignalBlocker quiet(this);
    setValue(value);
}

bool NumberBox::event(QEvent* event)
{
    const bool done = QDoubleSpinBox::event(event);
    // (Styled and without buttons, Qt leaves its text field no width.)
    const auto type = event->type();
    if (type == QEvent::Resize || type == QEvent::Show || type == QEvent::Polish || type == QEvent::StyleChange) lineEdit()->setGeometry(rect().adjusted(1, 1, -1, -1));
    return done;
}

void NumberBox::wheelEvent(QWheelEvent* event)
{
    if (hasFocus()) QDoubleSpinBox::wheelEvent(event);
    else event->ignore(); // (scrolls the panel)
}

void NumberBox::stepBy(int steps)
{
    QDoubleSpinBox::stepBy(steps);
    if (std::exchange(m_changed, false) && onDone) onDone();
}

bool NumberBox::eventFilter(QObject* object, QEvent* event)
{
    if (object != lineEdit() || !isEnabled()) return QDoubleSpinBox::eventFilter(object, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        const auto* e = static_cast<QMouseEvent*>(event);
        if (e->button() != Qt::LeftButton || lineEdit()->hasFocus()) break; // (being typed in: it's text)
        m_pressed = true;
        m_startX = int(e->globalPosition().x());
        m_from = value();
        return true;
    }
    case QEvent::MouseMove: {
        if (!m_pressed) break;
        const auto* e = static_cast<QMouseEvent*>(event);
        const int moved = int(e->globalPosition().x()) - m_startX;
        if (!m_dragging && std::abs(moved) < QApplication::startDragDistance() / 2) return true;
        m_dragging = true;
        const double fine = e->modifiers() & Qt::ShiftModifier ? 0.1 : e->modifiers() & Qt::ControlModifier ? 10.0 : 1.0;
        setValue(m_from + moved * m_speed * fine);
        return true;
    }
    case QEvent::MouseButtonRelease: {
        if (!m_pressed) break;
        m_pressed = false;
        if (std::exchange(m_dragging, false)) {
            if (std::exchange(m_changed, false) && onDone) onDone();
        } else {
            setFocus(Qt::MouseFocusReason); // a click: type
            selectAll();
        }
        return true;
    }
    case QEvent::FocusIn: lineEdit()->setCursor(Qt::IBeamCursor); break;
    case QEvent::FocusOut: lineEdit()->setCursor(Qt::SizeHorCursor); break;
    default: break;
    }
    return QDoubleSpinBox::eventFilter(object, event);
}

namespace {

QHBoxLayout* rowLayout(QWidget* widget)
{
    auto* layout = new QHBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    return layout;
}

class NumberField : public FieldWidget {
public:
    explicit NumberField(const FieldInfo& f) : m_whole(f.kind == FieldKind::Int)
    {
        m_box = new NumberBox(f.speed, m_whole);
        if (f.max > f.min) m_box->setRange(f.min, f.max);
        m_box->onChange = [this] { onChange(m_whole ? Json(int(std::lround(m_box->value()))) : Json(float(m_box->value()))); };
        m_box->onDone = [this] { onDone(); };
        rowLayout(this)->addWidget(m_box);
    }
    void show(const Json& value, bool) override
    {
        if (value.is_number()) m_box->show(value.get<double>());
    }
    bool busy() const override { return m_box->busy(); }

private:
    NumberBox* m_box;
    bool m_whole;
};

class VectorField : public FieldWidget {
public:
    VectorField(int size, float speed, float min, float max)
    {
        static const char* names[] = {"X", "Y", "Z", "W"};
        auto* layout = rowLayout(this);
        for (int i = 0; i < size; ++i) {
            auto* tag = new QLabel(names[i]);
            tag->setObjectName(QString("axis") + names[i]);
            tag->setAlignment(Qt::AlignCenter);
            tag->setFixedWidth(16);
            auto* box = new NumberBox(speed);
            box->setObjectName("axisValue");
            if (max > min) box->setRange(min, max);
            box->onChange = [this] {
                Json value = Json::array();
                for (const NumberBox* b : m_boxes) value.push_back(float(b->value()));
                onChange(value);
            };
            box->onDone = [this] { onDone(); };
            auto* pair = new QHBoxLayout;
            pair->setSpacing(0);
            pair->addWidget(tag);
            pair->addWidget(box, 1);
            layout->addLayout(pair, 1);
            m_boxes.push_back(box);
        }
    }
    void show(const Json& value, bool) override
    {
        if (!value.is_array()) return;
        for (size_t i = 0; i < m_boxes.size() && i < value.size(); ++i) m_boxes[i]->show(value[i].get<double>());
    }
    bool busy() const override
    {
        return std::any_of(m_boxes.begin(), m_boxes.end(), [](const NumberBox* b) { return b->busy(); });
    }

private:
    std::vector<NumberBox*> m_boxes;
};

class BoolField : public FieldWidget {
public:
    BoolField()
    {
        m_box = new QCheckBox;
        rowLayout(this)->addWidget(m_box);
        connect(m_box, &QCheckBox::clicked, this, [this](bool on) {
            m_box->setTristate(false);
            onChange(on);
            onDone();
        });
    }
    void show(const Json& value, bool mixed) override
    {
        m_box->setTristate(mixed);
        m_box->setCheckState(mixed ? Qt::PartiallyChecked : value.is_boolean() && value.get<bool>() ? Qt::Checked : Qt::Unchecked);
    }

private:
    QCheckBox* m_box;
};

// A list that only follows the wheel once it was clicked.
class ListBox : public QComboBox {
protected:
    void wheelEvent(QWheelEvent* event) override { hasFocus() ? QComboBox::wheelEvent(event) : event->ignore(); }
};

class EnumField : public FieldWidget {
public:
    explicit EnumField(const FieldInfo& f)
    {
        m_box = new ListBox;
        m_box->setFocusPolicy(Qt::StrongFocus);
        m_box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        for (const std::string& name : f.enumNames) m_box->addItem(QString::fromStdString(name));
        rowLayout(this)->addWidget(m_box);
        connect(m_box, &QComboBox::activated, this, [this](int index) {
            onChange(index);
            onDone();
        });
    }
    void show(const Json& value, bool) override
    {
        if (!busy() && value.is_number()) m_box->setCurrentIndex(value.get<int>());
    }
    bool busy() const override { return m_box->view()->isVisible(); }

private:
    ListBox* m_box;
};

class TextField : public FieldWidget {
public:
    TextField(Shell& shell, const FieldInfo& f)
    {
        m_edit = new QLineEdit;
        auto* layout = rowLayout(this);
        layout->addWidget(m_edit, 1);
        connect(m_edit, &QLineEdit::returnPressed, m_edit, [this] { m_edit->clearFocus(); }, Qt::QueuedConnection);
        connect(m_edit, &QLineEdit::textEdited, this, [this] { m_changed = true; });
        connect(m_edit, &QLineEdit::editingFinished, this, [this] {
            if (std::exchange(m_changed, false)) set(m_edit->text());
        });
        if (f.assetFilter.empty()) return;
        m_filter = f.assetFilter;
        m_list = f.assetList;
        m_edit->installEventFilter(this); // (assets are dropped on it)
        auto* browse = new QToolButton;
        browse->setText("...");
        browse->setToolTip(f.assetList ? "Add a file" : "Choose a file");
        layout->addWidget(browse);
        connect(browse, &QToolButton::clicked, this, [this, &shell, filter = f.assetFilter, list = f.assetList] {
            const auto path = pickAsset(this, shell.editor(), "Choose a file", filter, list ? std::string() : m_edit->text().toStdString());
            if (!path) return;
            add(*path);
        });
    }
    void show(const Json& value, bool) override
    {
        const QString text = value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
        if (!busy() && text != m_edit->text()) m_edit->setText(text);
    }
    bool busy() const override { return m_edit->hasFocus(); }

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        const auto type = event->type();
        if (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop) return FieldWidget::eventFilter(object, event);
        auto* drop = static_cast<QDropEvent*>(event);
        const auto path = draggedAsset(drop->mimeData());
        if (!path) return false; // (text: as in any other)
        const QString extension = "." + QFileInfo(QString::fromStdString(*path)).suffix().toLower();
        if (!QString::fromStdString(m_filter).split(' ', Qt::SkipEmptyParts).contains(extension)) {
            drop->ignore();
            return true;
        }
        drop->acceptProposedAction();
        if (type == QEvent::Drop) add(*path);
        return true;
    }

private:
    /// Takes a chosen file; a list gets it as one more.
    void add(const std::string& path)
    {
        const QString chosen = QString::fromStdString(path);
        set(m_list && !m_edit->text().isEmpty() ? m_edit->text() + "; " + chosen : chosen);
    }
    void set(const QString& text)
    {
        m_edit->setText(text);
        onChange(text.toStdString());
        onDone();
    }
    QLineEdit* m_edit;
    std::string m_filter;
    bool m_list = false, m_changed = false;
};

float toScreen(float linear) { return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f; }
float toLinear(float screen) { return screen <= 0.04045f ? screen / 12.92f : std::pow((screen + 0.055f) / 1.055f, 2.4f); }

// Fields hold linear colours, which can be brighter than 1; the dialog has the screen's 0..1.
class ColorField : public FieldWidget {
public:
    explicit ColorField(bool alpha) : m_alpha(alpha), m_value(Json::array())
    {
        m_button = new QToolButton;
        m_button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_button->setFixedHeight(24);
        rowLayout(this)->addWidget(m_button);
        connect(m_button, &QToolButton::clicked, this, [this] { choose(); });
    }
    void show(const Json& value, bool) override
    {
        if (busy() || value == m_value || !value.is_array() || value.size() < 3) return;
        m_value = value;
        paint();
    }
    bool busy() const override { return m_choosing; }

private:
    float brightest() const { return std::max({1.0f, m_value[0].get<float>(), m_value[1].get<float>(), m_value[2].get<float>()}); }
    QColor color() const
    {
        const float most = brightest();
        QColor c;
        auto part = [&](size_t i) { return std::clamp(toScreen(m_value[i].get<float>() / most), 0.0f, 1.0f); };
        c.setRgbF(part(0), part(1), part(2), m_alpha && m_value.size() > 3 ? std::clamp(m_value[3].get<float>(), 0.0f, 1.0f) : 1.0f);
        return c;
    }
    void paint()
    {
        m_button->setStyleSheet(QString("QToolButton { background: %1; border: 1px solid #454545; border-radius: 4px; }").arg(color().name()));
        m_button->setToolTip(QString::fromStdString(m_value.dump()) + "  (linear)");
    }
    void choose()
    {
        if (m_value.size() < 3) return;
        m_choosing = true;
        const Json before = m_value;
        const float most = brightest();
        QColorDialog dialog(color(), this);
        dialog.setOption(QColorDialog::ShowAlphaChannel, m_alpha);
        dialog.setOption(QColorDialog::DontUseNativeDialog);
        auto use = [&](const QColor& c) {
            m_value[0] = toLinear(c.redF()) * most;
            m_value[1] = toLinear(c.greenF()) * most;
            m_value[2] = toLinear(c.blueF()) * most;
            if (m_alpha && m_value.size() > 3) m_value[3] = c.alphaF();
            paint();
            onChange(m_value);
        };
        connect(&dialog, &QColorDialog::currentColorChanged, this, use); // (seen in the view while choosing)
        if (dialog.exec() != QDialog::Accepted && m_value != before) {
            m_value = before;
            paint();
            onChange(before);
        }
        m_choosing = false;
        onDone();
    }

    QToolButton* m_button;
    bool m_alpha, m_choosing = false;
    Json m_value;
};

class JsonField : public FieldWidget {
public:
    JsonField()
    {
        m_edit = new QPlainTextEdit;
        m_edit->setFixedHeight(90);
        m_edit->setTabChangesFocus(true);
        rowLayout(this)->addWidget(m_edit);
        m_edit->installEventFilter(this);
    }
    void show(const Json& value, bool) override
    {
        if (busy() || (value == m_value && !m_edit->toPlainText().isEmpty())) return;
        m_value = value;
        m_edit->setPlainText(QString::fromStdString(value.dump(1)));
    }
    bool busy() const override { return m_edit->hasFocus(); }

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::FocusOut) {
            const Json now = Json::parse(m_edit->toPlainText().toStdString(), nullptr, false);
            if (now.is_discarded()) m_edit->setPlainText(QString::fromStdString(m_value.dump(1))); // (not JSON: back to what it was)
            else if (now != m_value) {
                m_value = now;
                onChange(now);
                onDone();
            }
        }
        return FieldWidget::eventFilter(object, event);
    }

private:
    QPlainTextEdit* m_edit;
    Json m_value;
};

} // namespace

FieldWidget* makeVectorWidget(int size, float speed, float min, float max) { return new VectorField(size, speed, min, max); }

FieldWidget* makeFieldWidget(Shell& shell, const FieldInfo& f)
{
    switch (f.kind) {
    case FieldKind::Bool: return new BoolField;
    case FieldKind::Int:
    case FieldKind::Float: return new NumberField(f);
    case FieldKind::Vec2: return new VectorField(2, f.speed, f.min, f.max);
    case FieldKind::Vec3: return new VectorField(3, f.speed, f.min, f.max);
    case FieldKind::Vec4: return new VectorField(4, f.speed, f.min, f.max);
    case FieldKind::Color3: return new ColorField(false);
    case FieldKind::Color4: return new ColorField(true);
    case FieldKind::String:
    case FieldKind::Asset: return new TextField(shell, f);
    case FieldKind::Enum: return new EnumField(f);
    case FieldKind::Json: return new JsonField;
    }
    return new JsonField;
}

} // namespace veditor
