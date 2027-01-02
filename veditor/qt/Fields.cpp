#include "Fields.hpp"

#include "AssetDrag.hpp"
#include "CurveFields.hpp"
#include "Picker.hpp"
#include "Theme.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QAbstractItemView>
#include <QComboBox>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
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

// Values that stand for "no limit" in components (1e6 and more) are shown in words.
static constexpr double kUnlimited = 1e6;

NumberBox::NumberBox(double speed, bool whole) : m_speed(speed)
{
    setDecimals(whole ? 0 : 4);
    setRange(-1e9, 1e9);
    setButtonSymbols(QAbstractSpinBox::NoButtons);
    setKeyboardTracking(false);
    setFocusPolicy(Qt::StrongFocus);
    setSingleStep(whole ? 1.0 : std::max(speed, 0.001) * 10.0);
    lineEdit()->setTextMargins(3, 0, 0, 0); // (starts where the text of other fields does)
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
    if (value == 0.0 && !m_zero.isEmpty()) return m_zero;
    if (std::abs(value) >= kUnlimited) return "No limit";
    QString text = QString::number(value, 'f', decimals());
    if (text.contains('.')) {
        while (text.endsWith('0')) text.chop(1);
        if (text.endsWith('.')) text.chop(1);
    }
    return (text == "-0" ? "0" : text) + m_unit;
}

// (The unit is part of the text, not Qt's suffix: "No limit" and "Off" have none.)
QString NumberBox::numberIn(const QString& text) const
{
    const QString unit = m_unit.trimmed(), all = text.trimmed();
    return !unit.isEmpty() && all.endsWith(unit) ? all.chopped(unit.size()).trimmed() : all;
}

double NumberBox::valueFromText(const QString& text) const
{
    if (!m_zero.isEmpty() && text == m_zero) return 0.0;
    return text == "No limit" ? value() : QDoubleSpinBox::valueFromText(numberIn(text));
}

QValidator::State NumberBox::validate(QString& text, int& at) const
{
    if (text == "No limit" || (!m_zero.isEmpty() && text == m_zero)) return QValidator::Acceptable;
    QString number = numberIn(text);
    int end = std::min(at, int(number.size()));
    return QDoubleSpinBox::validate(number, end);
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

void NumberBox::setUnit(const QString& unit)
{
    m_unit = unit.isEmpty() || unit == "°" || unit == "%" ? unit : " " + unit;
    lineEdit()->setText(textFromValue(value()));
}

void NumberBox::setZero(const QString& text)
{
    m_zero = text;
    lineEdit()->setText(textFromValue(value()));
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
    explicit NumberField(const FieldInfo& f) : m_whole(f.kind == FieldKind::Int), m_shown(f.shown)
    {
        using ve::FieldShown;
        m_box = new NumberBox(m_shown == FieldShown::AsStored ? f.speed : 0.5, m_whole);
        if (m_shown != FieldShown::AsStored) m_box->setDecimals(m_shown == FieldShown::Size ? 2 : 1);
        if (m_shown == FieldShown::Size) m_box->setRange(0.0, kUnlimited * 0.1); // (a frequency: 0 = none)
        else if (f.max > f.min) m_box->setRange(ve::toShown(m_shown, f.min), ve::toShown(m_shown, f.max));
        m_box->setUnit(QString::fromStdString(f.unit));
        m_box->setZero(QString::fromStdString(f.zero));
        m_box->onChange = [this, f] {
            if (m_whole) return onChange(int(std::lround(m_box->value())));
            double value = ve::toStored(m_shown, m_box->value());
            if (m_shown != FieldShown::AsStored && f.max > f.min) value = std::clamp(value, double(f.min), double(f.max));
            onChange(float(value));
        };
        m_box->onDone = [this] { onDone(); };
        rowLayout(this)->addWidget(m_box);
    }
    void display(const Json& value, bool) override
    {
        if (value.is_number()) m_box->show(ve::toShown(m_shown, value.get<double>()));
    }
    bool busy() const override { return m_box->busy(); }

private:
    NumberBox* m_box;
    bool m_whole;
    ve::FieldShown m_shown;
};

class VectorField : public FieldWidget {
public:
    VectorField(int size, float speed, float min, float max, bool fromTo = false, const std::string& unit = {}, bool ground = false)
    {
        const char* names[] = {"X", ground ? "Z" : "Y", "Z", "W"};
        auto* layout = rowLayout(this);
        for (int i = 0; i < size; ++i) {
            auto* tag = new QLabel(!fromTo ? names[i] : i == 0 ? "From" : "To");
            tag->setObjectName(fromTo ? QString("rangeEnd") : QString("axis") + names[i]);
            tag->setAlignment(Qt::AlignCenter);
            if (fromTo) tag->setContentsMargins(4, 0, 4, 0);
            else tag->setFixedWidth(16);
            tag->setSizePolicy(tag->sizePolicy().horizontalPolicy(), QSizePolicy::Expanding);
            auto* box = new NumberBox(speed);
            box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding); // (as high as its tag)
            box->setObjectName("axisValue");
            if (max > min) box->setRange(min, max);
            if (size == 2) box->setUnit(QString::fromStdString(unit)); // (three are too narrow for it: the label says it)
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
    void display(const Json& value, bool) override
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
    void display(const Json& value, bool mixed) override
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
    void display(const Json& value, bool) override
    {
        if (!busy() && value.is_number()) m_box->setCurrentIndex(value.get<int>());
    }
    bool busy() const override { return m_box->view()->isVisible(); }

private:
    ListBox* m_box;
};

bool takes(const std::string& filter, const std::string& path)
{
    const QString extension = "." + QFileInfo(QString::fromStdString(path)).suffix().toLower();
    return QString::fromStdString(filter).split(' ', Qt::SkipEmptyParts).contains(extension);
}

/// Goes to the asset a field names.
class GoToButton : public QToolButton {
public:
    explicit GoToButton(FieldHost& host) : m_host(host)
    {
        setObjectName("goToAsset");
        setIcon(veditor::icon("open", QColor(0xa8, 0xa8, 0xa8)));
        setIconSize({13, 13});
        setFixedWidth(20);
        setAsset({});
        connect(this, &QToolButton::clicked, this, [this] { m_host.goTo(std::string(m_asset), this); });
    }
    /// @param path "" = the field names none
    void setAsset(const std::string& path)
    {
        if (path == m_asset && !toolTip().isEmpty()) return;
        m_asset = path;
        setEnabled(m_host.canGoTo(path) && !path.empty());
        setToolTip(path.empty() ? "No file chosen." : "Opens " + QString::fromStdString(path) + " in its editor.");
    }

private:
    FieldHost& m_host;
    std::string m_asset;
};

class TextField : public FieldWidget {
public:
    TextField(FieldHost& host, const FieldInfo& f) : m_filter(f.assetFilter)
    {
        m_edit = new QLineEdit;
        auto* layout = rowLayout(this);
        layout->addWidget(m_edit, 1);
        connect(m_edit, &QLineEdit::returnPressed, m_edit, [this] { m_edit->clearFocus(); }, Qt::QueuedConnection);
        connect(m_edit, &QLineEdit::textEdited, this, [this] { m_changed = true; });
        connect(m_edit, &QLineEdit::editingFinished, this, [this] {
            if (std::exchange(m_changed, false)) set(m_edit->text());
        });
        if (m_filter.empty()) return;
        m_edit->installEventFilter(this); // (assets are dropped on it)
        auto* browse = new QToolButton;
        browse->setIcon(icon("folder", QColor(0xa8, 0xa8, 0xa8)));
        browse->setIconSize({14, 14});
        browse->setToolTip("Choose a file.");
        layout->addWidget(browse);
        m_goTo = new GoToButton(host);
        layout->addWidget(m_goTo);
        connect(browse, &QToolButton::clicked, this, [this, &host] {
            if (const auto path = pickAsset(this, host, "Choose a file", m_filter, m_edit->text().toStdString())) set(QString::fromStdString(*path));
        });
    }
    void display(const Json& value, bool) override
    {
        const QString text = value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
        if (!busy() && text != m_edit->text()) m_edit->setText(text);
        if (m_goTo && !busy()) m_goTo->setAsset(text.toStdString());
    }
    bool busy() const override { return m_edit->hasFocus(); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        const auto type = event->type();
        if (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop) return FieldWidget::eventFilter(watched, event);
        auto* drop = static_cast<QDropEvent*>(event);
        const auto path = draggedAsset(drop->mimeData());
        if (!path) return false; // (text: as in any other)
        if (!takes(m_filter, *path)) {
            drop->ignore();
            return true;
        }
        drop->acceptProposedAction();
        if (type == QEvent::Drop) set(QString::fromStdString(*path));
        return true;
    }

private:
    void set(const QString& text)
    {
        m_edit->setText(text);
        onChange(text.toStdString());
        onDone();
    }
    QLineEdit* m_edit;
    GoToButton* m_goTo = nullptr; ///< (a field for files)
    std::string m_filter;
    bool m_changed = false;
};

// Shows a name; opened, it lists what there is to choose from now.
class ChoiceBox : public ListBox {
public:
    using Names = std::function<std::vector<ve::FieldChoice>()>;
    /// @param none lists "(none)" too
    /// @param others a name that isn't listed can be typed
    ChoiceBox(Names names, bool none, bool others) : m_names(std::move(names)), m_none(none), m_others(others)
    {
        setFocusPolicy(Qt::StrongFocus);
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumWidth(40);
        connect(this, &QComboBox::activated, this, [this](int index) {
            const QVariant value = itemData(index);
            if (value.isValid()) return choose(value.toString());
            if (const auto name = typeName(this)) choose(*name);
        });
    }
    std::function<void(const std::string&)> onPick; ///< The user chose this name.

    void setValue(const std::string& value)
    {
        const QString now = QString::fromStdString(value);
        // (Listing the names can take a while: not every time.)
        if (now == m_value && m_checked.isValid() && m_checked.elapsed() < 2000) return;
        m_value = now;
        m_checked.start();
        const auto names = m_names();
        const auto named = std::find_if(names.begin(), names.end(), [&](const ve::FieldChoice& c) { return c.value == value; });
        m_asset = named == names.end() ? std::string() : named->asset;
        m_files = std::any_of(names.begin(), names.end(), [](const ve::FieldChoice& c) { return !c.asset.empty(); });
        const bool known = value.empty() || m_others || std::any_of(names.begin(), names.end(), [&](const ve::FieldChoice& c) { return c.value == value; });
        if (known == m_unknown) {
            m_unknown = !known;
            setStyleSheet(known ? QString() : QString("QComboBox { color: %1; }").arg(colors::kWarning.name()));
            setToolTip(known ? QString() : "Nothing with this name exists in the scene or project.");
        }
        update();
    }
    bool open() const { return m_choosing || view()->isVisible(); }
    /// The file the name stands for ("" = none), and whether any of the names stands for one.
    const std::string& asset() const { return m_asset; }
    bool files() const { return m_files; }

    /// Asks for a name that isn't listed.
    static std::optional<QString> typeName(QWidget* parent)
    {
        bool ok = false;
        const QString name = QInputDialog::getText(parent, "Other name", "Name:", QLineEdit::Normal, {}, &ok).trimmed();
        return ok && !name.isEmpty() ? std::optional(name) : std::nullopt;
    }

    void showPopup() override
    {
        const auto names = m_names();
        const QSignalBlocker quiet(this);
        clear();
        if (m_none) addItem("(none)", QString());
        for (const ve::FieldChoice& c : names) {
            const QString name = QString::fromStdString(c.value);
            addItem(c.note.empty() ? name : name + "    " + QString::fromStdString(c.note), name);
        }
        if (m_others) addItem("Other name...");
        setCurrentIndex(findData(m_value));
        if (count() > 30) return search(); // (a long list is searched)
        view()->setMinimumWidth(view()->sizeHintForColumn(0) + 24);
        QComboBox::showPopup();
    }

protected:
    void initStyleOption(QStyleOptionComboBox* option) const override
    {
        QComboBox::initStyleOption(option);
        option->currentText = m_value.isEmpty() ? "(none)" : m_value; // (without the note)
    }

private:
    void search()
    {
        std::vector<Choice> choices;
        for (int i = 0; i < count(); ++i) choices.push_back({itemText(i), {}});
        const QPointer<ChoiceBox> self(this);
        m_choosing = true;
        const auto chosen = pick(this, "Choose", choices, currentText());
        if (!self) return;
        m_choosing = false;
        if (chosen) activated(*chosen);
    }
    void choose(const QString& name)
    {
        if (name == m_value) return;
        m_checked.invalidate();
        setValue(name.toStdString());
        if (onPick) onPick(name.toStdString());
    }

    Names m_names;
    bool m_none, m_others, m_unknown = false, m_choosing = false, m_files = false;
    std::string m_asset;
    QString m_value;
    QElapsedTimer m_checked;
};

/// What `field` can be set to now.
std::vector<ve::FieldChoice> namesFor(const FieldWidget& widget, const FieldInfo& field)
{
    auto names = field.choices(widget.object ? widget.object() : nullptr);
    // (A name with a separator in it would become two items.)
    std::erase_if(names, [&](const ve::FieldChoice& c) { return !field.list.separators.empty() && c.value.find_first_of(field.list.separators) != std::string::npos; });
    return names;
}

class ChoiceField : public FieldWidget {
public:
    ChoiceField(FieldHost& host, const FieldInfo& f) : m_field(f)
    {
        m_box = new ChoiceBox([this] { return namesFor(*this, m_field); }, true, f.otherNames);
        m_box->onPick = [this](const std::string& name) {
            onChange(name);
            onDone();
        };
        auto* layout = rowLayout(this);
        layout->addWidget(m_box, 1);
        m_goTo = new GoToButton(host);
        m_goTo->hide();
        layout->addWidget(m_goTo);
    }
    void display(const Json& value, bool) override
    {
        if (busy()) return;
        m_box->setValue(value.is_string() ? value.get<std::string>() : std::string());
        m_goTo->setVisible(m_box->files());
        m_goTo->setAsset(m_box->asset());
    }
    bool busy() const override { return m_box->open(); }

private:
    FieldInfo m_field;
    ChoiceBox* m_box;
    GoToButton* m_goTo;
};

// A string of several items (ve/scene/FieldList.hpp): a row for each, and a button for one more.
class ListField : public FieldWidget {
public:
    ListField(FieldHost& host, const FieldInfo& f) : m_host(host), m_field(f)
    {
        setProperty("tall", true); // (its label stands at the first row)
        setAcceptDrops(!f.assetFilter.empty());
        m_layout = new QVBoxLayout(this);
        m_layout->setContentsMargins(0, 0, 0, 0);
        m_layout->setSpacing(3);
        auto* foot = new QWidget;
        auto* row = rowLayout(foot);
        m_add = new QToolButton;
        m_add->setObjectName("listAdd");
        m_add->setText("+ Add");
        m_add->setToolTip(files() ? "Add a file. You can also drop one here from the Assets panel." : "Add an item.");
        row->addWidget(m_add);
        row->addStretch(1);
        if (!f.list.valueName.empty()) {
            m_note = new QLabel(QString::fromStdString(f.list.valueName)); // (says what the numbers above it are)
            m_note->setObjectName("dim");
            m_note->setContentsMargins(0, 0, 24, 0);
            row->addWidget(m_note);
        }
        m_layout->addWidget(foot);
        connect(m_add, &QToolButton::clicked, this, [this] { addOne(); });
    }

    void display(const Json& value, bool) override
    {
        const std::string text = value.is_string() ? value.get<std::string>() : std::string();
        if (busy()) return;
        if (m_shown && text == m_text) {
            for (Row& r : m_rows) mark(r);
            return;
        }
        m_shown = true;
        m_text = text;
        m_items = ve::splitFieldItems(m_field.list, text);
        fill();
    }
    bool busy() const override
    {
        return m_choosing || std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r) {
            const auto editing = [](const NumberBox* n) { return n && n->busy(); };
            return (r.choice && r.choice->open()) || (r.side && r.side->view()->isVisible()) || editing(r.low) || editing(r.high) || editing(r.soft) || (r.name && r.name->hasFocus()) || (r.number && r.number->busy()) || (r.text && r.text->hasFocus());
        });
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override { over(event); }
    void dragMoveEvent(QDragMoveEvent* event) override { over(event); }
    void dropEvent(QDropEvent* event) override
    {
        if (!over(event)) return;
        addFile(*draggedAsset(event->mimeData()));
    }

private:
    using Value = ve::FieldList::Value;
    struct Row {
        QWidget* holder = nullptr;
        QPushButton* file = nullptr;  ///< a file: click for another
        ChoiceBox* choice = nullptr;  ///< a name of something
        QLineEdit* name = nullptr;    ///< any text
        NumberBox* number = nullptr;
        QLineEdit* text = nullptr;    ///< its value, a text
        QComboBox* side = nullptr;    ///< a range: within or not
        NumberBox *low = nullptr, *high = nullptr, *soft = nullptr;
        GoToButton* goTo = nullptr;   ///< to its file, where items can have one
    };

    /// Whether the items are files (else, with a filter, their values can be).
    bool files() const { return !m_field.assetFilter.empty() && m_field.list.value == Value::None; }

    bool over(QDropEvent* event)
    {
        const auto path = draggedAsset(event->mimeData());
        const bool ok = path && isEnabled() && takes(m_field.assetFilter, *path);
        ok ? event->acceptProposedAction() : event->ignore();
        return ok;
    }

    std::optional<std::string> chooseFile(const std::string& current)
    {
        const QPointer<ListField> self(this);
        m_choosing = true;
        const auto path = pickAsset(this, m_host, "Choose a file", m_field.assetFilter, current);
        if (!self) return std::nullopt;
        m_choosing = false;
        return path;
    }

    void addOne()
    {
        if (files()) {
            if (const auto path = chooseFile({})) addFile(*path);
            return;
        }
        if (!m_field.choices) {
            // Typed: an empty row, which counts once it has a text.
            if (m_items.empty() || !m_items.back().name.empty()) m_items.push_back({});
            fill();
            m_rows.back().name->setFocus();
            return;
        }
        QMenu menu(this);
        const auto names = namesFor(*this, m_field);
        for (const ve::FieldChoice& c : names) {
            // (A range can be there twice: within one, and not within another.)
            if (m_field.list.value != Value::Range && std::any_of(m_items.begin(), m_items.end(), [&](const ve::FieldItem& i) { return i.name == c.value; })) continue;
            const QString name = QString::fromStdString(c.value);
            menu.addAction(QString(name).replace('&', "&&") + (c.note.empty() ? "" : "    " + QString::fromStdString(c.note)))->setData(name);
        }
        if (menu.isEmpty()) menu.addAction(names.empty() ? "Nothing to choose from" : "Everything is already in the list")->setEnabled(false);
        if (m_field.otherNames) {
            menu.addSeparator();
            menu.addAction("Other name...");
        }
        const QPointer<ListField> self(this);
        m_choosing = true;
        std::optional<QString> name;
        if (const QAction* chosen = menu.exec(m_add->mapToGlobal(QPoint(0, m_add->height()))))
            name = chosen->data().isValid() ? std::optional(chosen->data().toString()) : ChoiceBox::typeName(this);
        if (!self) return;
        m_choosing = false;
        if (!name) return;
        const std::string chosen = name->toStdString();
        add({chosen, m_field.list.value == Value::Number ? number(m_field.list.standard) : m_field.list.value == Value::Range ? wholeRange(chosen) : std::string()});
    }
    void addFile(const std::string& path)
    {
        if (files()) add({path, {}});
        else add({QFileInfo(QString::fromStdString(path)).completeBaseName().toStdString(), path});
    }
    void add(ve::FieldItem item)
    {
        m_items.push_back(std::move(item));
        changed();
    }

    // A range's row: "!moisture" is the name of one that is turned round.
    static bool turned(const std::string& name) { return name.starts_with('!'); }
    static std::string plain(const std::string& name) { return turned(name) ? name.substr(1) : name; }
    ve::FieldChoice choiceOf(const std::string& name) const
    {
        for (const ve::FieldChoice& c : namesFor(*this, m_field))
            if (c.value == plain(name)) return c;
        return {plain(name), {}, 0.0f, 0.0f, {}};
    }
    std::string wholeRange(const std::string& name) const
    {
        const ve::FieldChoice c = choiceOf(name);
        return ve::FieldRange{c.min, c.max > c.min ? c.max : c.min + 1.0f}.text();
    }

    static std::string number(double value) { return QString::number(value, 'g', 6).toStdString(); }

    /// Tells about the items as they are now.
    void changed(bool rows = true, bool done = true)
    {
        const std::string before = m_text;
        m_text = ve::joinFieldItems(m_field.list, m_items, m_text);
        if (rows) {
            m_items = ve::splitFieldItems(m_field.list, m_text); // (typed text may have a separator in it)
            fill();
        }
        if (m_text != before) onChange(m_text);
        if (done) onDone();
    }

    QToolButton* button(const char* name, const QString& text, const QString& tip, std::function<void()> run)
    {
        auto* b = new QToolButton;
        b->setObjectName(name);
        if (text == "...") b->setIcon(icon("folder", QColor(0xa8, 0xa8, 0xa8)));
        else b->setText(text);
        b->setToolTip(tip);
        b->setFixedWidth(20);
        connect(b, &QToolButton::clicked, this, std::move(run));
        return b;
    }

    QLineEdit* edit(size_t i, std::string ve::FieldItem::* part)
    {
        auto* e = new QLineEdit(QString::fromStdString(m_items[i].*part));
        e->setMinimumWidth(40);
        connect(e, &QLineEdit::returnPressed, e, [e] { e->clearFocus(); }, Qt::QueuedConnection);
        connect(e, &QLineEdit::editingFinished, this, [this, i, part, e] {
            const std::string now = e->text().trimmed().toStdString();
            if (i >= m_items.size() || m_items[i].*part == now) return;
            m_items[i].*part = now;
            changed();
        });
        return e;
    }

    void fill()
    {
        for (const Row& r : m_rows) { // (one of their buttons may be what called this)
            r.holder->hide();
            r.holder->setParent(nullptr);
            r.holder->deleteLater();
        }
        m_rows.clear();
        if (m_note) m_note->setVisible(!m_items.empty());
        const ve::FieldList& list = m_field.list;
        for (size_t i = 0; i < m_items.size(); ++i) {
            Row r;
            r.holder = new QWidget;
            r.holder->setObjectName("listRow");
            auto* row = rowLayout(r.holder);
            row->setSpacing(2);
            const ve::FieldItem& item = m_items[i];
            if (files()) {
                r.file = new QPushButton;
                r.file->setObjectName("listFile");
                r.file->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                r.file->setText(QFileInfo(QString::fromStdString(item.name)).fileName());
                connect(r.file, &QPushButton::clicked, this, [this, i] {
                    const auto path = chooseFile(m_items[i].name);
                    if (!path || i >= m_items.size() || *path == m_items[i].name) return;
                    m_items[i].name = *path;
                    changed();
                });
                row->addWidget(r.file, 1);
            } else if (m_field.choices) {
                r.choice = new ChoiceBox([this] { return namesFor(*this, m_field); }, false, m_field.otherNames);
                r.choice->onPick = [this, i](const std::string& name) {
                    if (m_field.list.value == Value::Range) { // (another map: other numbers)
                        m_items[i] = {(turned(m_items[i].name) ? "!" : "") + name, wholeRange(name)};
                        QTimer::singleShot(0, this, [this] { changed(); }); // (the row that calls is replaced)
                        return;
                    }
                    m_items[i].name = name;
                    changed(false);
                };
                row->addWidget(r.choice, 3);
            } else {
                r.name = edit(i, &ve::FieldItem::name);
                row->addWidget(r.name, 2);
            }
            if (list.value == Value::Number) {
                r.number = new NumberBox(list.max > list.min && list.max - list.min <= 20.0f ? 0.01 : 0.1);
                bool read = false;
                const double value = QString::fromStdString(item.value).toDouble(&read);
                // (A value outside the range is shown as it is.)
                if (list.max > list.min) r.number->setRange(std::min(double(list.min), value), std::max(double(list.max), value));
                r.number->show(read ? value : list.standard);
                r.number->setToolTip(QString::fromStdString(list.valueName));
                r.number->onChange = [this, i, box = r.number] {
                    m_items[i].value = number(box->value());
                    changed(false, false);
                };
                r.number->onDone = [this] { onDone(); };
                row->addWidget(r.number, 1);
            } else if (list.value == Value::Range) {
                r.side = new ListBox;
                r.side->setObjectName("rangeSide");
                r.side->addItems({"Within", "Not within"});
                r.side->setCurrentIndex(turned(item.name) ? 1 : 0);
                r.side->setToolTip("Within: only inside this range. Not within: only outside it.");
                connect(r.side, &QComboBox::activated, this, [this, i](int index) {
                    m_items[i].name = (index == 1 ? "!" : "") + plain(m_items[i].name);
                    changed(false);
                });
                row->addWidget(r.side, 2);
            } else if (list.value == Value::Text) {
                r.text = edit(i, &ve::FieldItem::value);
                r.text->setPlaceholderText(QString::fromStdString(list.valueName));
                row->addWidget(r.text, 3);
                if (!m_field.assetFilter.empty())
                    row->addWidget(button("listBrowse", "...", "Choose a file.", [this, i] {
                        const auto path = chooseFile(m_items[i].value);
                        if (!path || i >= m_items.size()) return;
                        m_items[i].value = *path;
                        changed();
                    }));
            } else if (m_items.size() > 1) {
                for (const int step : {-1, 1}) {
                    auto* move = button(step < 0 ? "listUp" : "listDown", QString(QChar(step < 0 ? 0x2191 : 0x2193)), step < 0 ? "Move up." : "Move down.", [this, i, step] {
                        std::swap(m_items[i], m_items[i + size_t(step)]);
                        changed();
                    });
                    move->setEnabled(step < 0 ? i > 0 : i + 1 < m_items.size());
                    row->addWidget(move);
                }
            }
            if (!m_field.assetFilter.empty() || r.choice) {
                r.goTo = new GoToButton(m_host);
                r.goTo->setVisible(!r.choice);
                row->addWidget(r.goTo);
            }
            row->addWidget(button("listRemove", QString(QChar(0x00d7)), "Remove this item.", [this, i] {
                m_items.erase(m_items.begin() + std::ptrdiff_t(i));
                changed();
            }));
            if (list.value == Value::Range) r.holder = withNumbers(r, i);
            m_layout->insertWidget(int(i), r.holder);
            m_rows.push_back(r);
            mark(m_rows.back());
        }
    }

    /// A range's row with its numbers in a second line under it.
    QWidget* withNumbers(Row& r, size_t i)
    {
        auto* both = new QWidget;
        both->setObjectName("rangeRow");
        auto* lines = new QVBoxLayout(both);
        lines->setContentsMargins(0, 0, 0, 4);
        lines->setSpacing(2);
        lines->addWidget(r.holder);
        auto* numbers = new QWidget;
        auto* row = rowLayout(numbers);
        row->setSpacing(4);
        const ve::FieldChoice c = choiceOf(m_items[i].name);
        const auto range = ve::FieldRange::parse(m_items[i].value);
        const auto word = [&](const QString& text) {
            auto* l = new QLabel(text);
            l->setObjectName("dim");
            row->addWidget(l);
        };
        const QString unit = c.unit.empty() ? QString() : " (" + QString::fromStdString(c.unit) + ")";
        const auto box = [&](const char* name, float value, const QString& tip) {
            auto* n = new NumberBox(c.max > c.min && c.max - c.min <= 20.0f ? 0.01 : 1.0);
            n->setObjectName(name);
            if (c.max > c.min) n->setRange(std::min(c.min, value), std::max(c.max, value));
            n->setToolTip(tip + unit);
            row->addWidget(n, 1);
            return n;
        };
        const ve::FieldRange now = range.value_or(ve::FieldRange{c.min, c.max});
        word("From");
        r.low = box("rangeLow", now.low, "Lowest value.");
        r.low->show(now.low);
        word("To");
        r.high = box("rangeHigh", now.high, "Highest value.");
        r.high->show(now.high);
        word("Fade");
        r.soft = box("rangeSoft", std::max(now.soft, 0.0f), "Distance beyond each end over which the effect fades.");
        // (Not said: a tenth of the range, and shown so until it is changed.)
        r.soft->show(now.soft >= 0.0f ? now.soft : 0.1f * (now.high - now.low));
        if (!c.unit.empty()) word(QString::fromStdString(c.unit));
        for (NumberBox* n : {r.low, r.high, r.soft}) {
            n->onChange = [this, i, low = r.low, high = r.high, soft = r.soft, n] {
                const auto before = ve::FieldRange::parse(m_items[i].value);
                // (An end moved past the other takes it along.)
                if (low->value() > high->value()) (n == low ? high : low)->show(n->value());
                ve::FieldRange to{float(low->value()), float(high->value())};
                if (n == soft || (before && before->soft >= 0.0f)) to.soft = float(soft->value());
                else soft->show(0.1f * (to.high - to.low));
                m_items[i].value = to.text();
                changed(false, false);
            };
            n->onDone = [this] { onDone(); };
        }
        lines->addWidget(numbers);
        return both;
    }

    /// Shows whether what a row names is there.
    void mark(Row& r)
    {
        const size_t i = size_t(&r - m_rows.data());
        if (i >= m_items.size()) return;
        const std::string& name = m_items[i].name;
        if (r.choice) r.choice->setValue(m_field.list.value == Value::Range ? plain(name) : name);
        if (r.goTo) {
            if (r.choice) r.goTo->setVisible(r.choice->files());
            r.goTo->setAsset(r.choice ? r.choice->asset() : r.file ? name : m_items[i].value.find('.') != std::string::npos ? m_items[i].value : std::string());
        }
        if (!r.file) return;
        const std::vector<std::string> all = m_host.assetsOf(m_field.assetFilter);
        const bool missing = !all.empty() && std::find(all.begin(), all.end(), name) == all.end(); // (none: the folders are still being read)
        const QString tip = QString::fromStdString(name) + (missing ? "\nThere is no such file" : "");
        if (r.file->toolTip() == tip) return;
        r.file->setToolTip(tip);
        r.file->setStyleSheet(missing ? QString("QPushButton { color: %1; }").arg(colors::kWarning.name()) : QString());
    }

    FieldHost& m_host;
    FieldInfo m_field;
    QVBoxLayout* m_layout;
    QToolButton* m_add;
    QLabel* m_note = nullptr;
    std::string m_text; ///< the field's, as it was shown or changed last
    std::vector<ve::FieldItem> m_items;
    std::vector<Row> m_rows;
    bool m_shown = false, m_choosing = false;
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
    void display(const Json& value, bool) override
    {
        if (busy() || value == m_value || !value.is_array() || value.size() < 3) return;
        m_value = value;
        paint();
    }
    bool busy() const override { return m_choosing; }

protected:
    void changeEvent(QEvent* event) override
    {
        FieldWidget::changeEvent(event);
        if (event->type() == QEvent::EnabledChange && m_value.size() >= 3) paint();
    }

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
        // (One without effect is mostly the panel's own grey.)
        const QColor full = color(), shown = isEnabled() ? full : QColor((full.red() + 3 * 0x26) / 4, (full.green() + 3 * 0x26) / 4, (full.blue() + 3 * 0x26) / 4);
        m_button->setStyleSheet(QString("QToolButton { background: %1; border: 1px solid %2; border-radius: 4px; }").arg(shown.name(), isEnabled() ? "#454545" : "#333333"));
        m_button->setToolTip(QString("Click to change the color.\nRed %1, green %2, blue %3").arg(m_value[0].get<double>(), 0, 'g', 3).arg(m_value[1].get<double>(), 0, 'g', 3).arg(m_value[2].get<double>(), 0, 'g', 3));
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
    void display(const Json& value, bool) override
    {
        if (busy() || (value == m_value && !m_edit->toPlainText().isEmpty())) return;
        m_value = value;
        m_edit->setPlainText(QString::fromStdString(value.dump(1)));
    }
    bool busy() const override { return m_edit->hasFocus(); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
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
        return FieldWidget::eventFilter(watched, event);
    }

private:
    QPlainTextEdit* m_edit;
    Json m_value;
};

} // namespace

FieldWidget* makeVectorWidget(int size, float speed, float min, float max)
{
    auto* widget = new VectorField(size, speed, min, max);
    widget->field.kind = size == 2 ? FieldKind::Vec2 : size == 3 ? FieldKind::Vec3 : FieldKind::Vec4;
    widget->field.min = min;
    widget->field.max = max;
    return widget;
}

namespace {

FieldWidget* newFieldWidget(FieldHost& host, const FieldInfo& f)
{
    switch (f.kind) {
    case FieldKind::Bool: return new BoolField;
    case FieldKind::Int:
    case FieldKind::Float: return new NumberField(f);
    case FieldKind::Vec2: return new VectorField(2, f.speed, f.min, f.max, f.fromTo, f.unit, f.alongGround);
    case FieldKind::Vec3: return new VectorField(3, f.speed, f.min, f.max);
    case FieldKind::Vec4: return new VectorField(4, f.speed, f.min, f.max);
    case FieldKind::Color3: return new ColorField(false);
    case FieldKind::Color4: return new ColorField(true);
    case FieldKind::String:
    case FieldKind::Asset:
        if (!f.list.separators.empty()) return new ListField(host, f);
        if (f.choices) return new ChoiceField(host, f);
        return new TextField(host, f);
    case FieldKind::Enum: return new EnumField(f);
    case FieldKind::Curve: return makeCurveWidget(f);
    case FieldKind::Gradient: return makeGradientWidget();
    case FieldKind::Json: return new JsonField;
    }
    return new JsonField;
}

} // namespace

FieldWidget* makeFieldWidget(FieldHost& host, const FieldInfo& f)
{
    FieldWidget* widget = newFieldWidget(host, f);
    widget->field = f;
    return widget;
}

} // namespace veditor
