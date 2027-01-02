#include "Form.hpp"

#include "Theme.hpp"

#include <QAbstractButton>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace veditor {

using ve::Json;

QString readable(const std::string& name)
{
    QString out;
    for (const QChar c : QString::fromStdString(name)) {
        const bool word = c.isUpper() && !out.isEmpty() && !out.back().isUpper() && !out.back().isSpace();
        if (c == '_') out += ' ';
        else if (word) out += QString(" ") + c.toLower();
        else out += out.isEmpty() ? c.toUpper() : c;
    }
    return out;
}

QString labelOf(const ve::FieldInfo& field) { return field.label.empty() ? readable(field.name) : QString::fromStdString(field.label); }
QString unitOf(const ve::FieldInfo& field)
{
    return field.kind == ve::FieldKind::Vec3 ? QString::fromStdString(field.unit) : QString();
}
QString titleOf(const ve::TypeInfo& type) { return type.title.empty() ? readable(type.name) : QString::fromStdString(type.title); }

static constexpr int kIndent = 14; // of what is in a group

// -----------------------------------------------------------------------------
// Section
// -----------------------------------------------------------------------------

Section::Section(const QString& title, std::set<QString>& closed) : m_closed(closed), m_title(title)
{
    auto* header = new QWidget;
    header->setObjectName("sectionHeader");
    header->setAttribute(Qt::WA_StyledBackground);
    m_bar = new QHBoxLayout(header);
    m_bar->setContentsMargins(6, 0, 6, 0);
    m_arrow = new QToolButton;
    m_arrow->setObjectName("sectionTitle");
    m_arrow->setText(title);
    m_arrow->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_arrow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_bar->addWidget(m_arrow, 1);
    m_body = new QWidget;
    m_grid = new QGridLayout(m_body);
    m_grid->setContentsMargins(12, 8, 10, 10);
    m_grid->setHorizontalSpacing(8);
    m_grid->setVerticalSpacing(5);
    m_grid->setColumnStretch(0, 2);
    m_grid->setColumnStretch(1, 3);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(header);
    layout->addWidget(m_body);
    header->setVisible(!title.isEmpty());
    setOpen(!closed.contains(title));
    connect(m_arrow, &QToolButton::clicked, this, [this] { setOpen(m_body->isHidden()); });
}

void Section::addRow(const QString& name, QWidget* widget, const QString& tip, const QString& unit)
{
    auto* label = new QLabel(unit.isEmpty() ? name : name.toHtmlEscaped() + " <span style='color:" + colors::kDim.name() + "'>(" + unit.toHtmlEscaped() + ")</span>");
    label->setMinimumWidth(40);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label->setToolTip(tip.isEmpty() ? name : tip);
    widget->setToolTip(tip);
    const int row = m_grid->rowCount();
    const bool tall = widget->property("tall").toBool();
    if (!tall) widget->setMinimumHeight(24); // (checkboxes too: even rows)
    // (Every row shares the width the same way, whatever it holds.)
    widget->setSizePolicy(QSizePolicy::Ignored, widget->sizePolicy().verticalPolicy());
    label->setContentsMargins(m_groups.empty() ? 0 : kIndent, tall ? 5 : 0, 0, 0);
    m_grid->addWidget(label, row, 0, tall ? Qt::AlignTop : Qt::Alignment());
    m_grid->addWidget(widget, row, 1);
    widget->setProperty("label", QVariant::fromValue<QObject*>(label));
    addToGroup(label);
    addToGroup(widget);
}

void Section::addWide(QWidget* widget)
{
    m_grid->addWidget(widget, m_grid->rowCount(), 0, 1, 2);
    addToGroup(widget);
}

void Section::addGroup(const QString& title, bool closed)
{
    auto* button = new QToolButton;
    button->setObjectName("fieldGroup");
    button->setText(title);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_grid->addWidget(button, m_grid->rowCount(), 0, 1, 2);
    // (A group that starts closed is remembered when it's open: "+".)
    const size_t at = m_groups.size();
    m_groups.push_back({(closed ? "+" : "") + m_title + "/" + title, button, {}});
    connect(button, &QToolButton::clicked, this, [this, at] { setGroupOpen(at, m_groups[at].title->arrowType() == Qt::RightArrow); });
    setGroupOpen(at, m_closed.contains(m_groups[at].key) == closed);
}

void Section::setGroupOpen(size_t group, bool open)
{
    Group& g = m_groups[group];
    g.title->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    for (QWidget* row : g.rows) row->setVisible(open);
    if (open == g.key.startsWith('+')) m_closed.insert(g.key);
    else m_closed.erase(g.key);
}

void Section::addToGroup(QWidget* widget)
{
    if (m_groups.empty()) return;
    m_groups.back().rows.push_back(widget);
    if (m_groups.back().title->arrowType() == Qt::RightArrow) widget->hide();
}

void Section::setOpen(bool open)
{
    m_body->setVisible(open);
    m_arrow->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    if (open) m_closed.erase(m_title);
    else m_closed.insert(m_title);
}

// -----------------------------------------------------------------------------
// Form
// -----------------------------------------------------------------------------

Form::Form(FieldHost& host) : m_host(host)
{
    m_outer = new QVBoxLayout(this);
    m_outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_outer->addWidget(scroll);
    clear();
}

void Form::clear(bool keepPlace)
{
    m_rows.clear();
    m_texts.clear();
    m_buttons.clear();
    m_section = nullptr;
    m_page = new QWidget;
    m_layout = new QVBoxLayout(m_page);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
    m_layout->addStretch(1);
    auto* scroll = findChild<QScrollArea*>(QString(), Qt::FindDirectChildrenOnly);
    if (const int at = scroll->verticalScrollBar()->value(); keepPlace && at > 0)
        QTimer::singleShot(0, scroll, [scroll, at] { scroll->verticalScrollBar()->setValue(at); }); // (once it is filled)
    // (The old page may hold the button whose click led here: it goes once that is over.)
    if (QWidget* old = scroll->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    scroll->setWidget(m_page);
}

Section* Form::addSection(const QString& title, bool closed)
{
    if (m_known.insert(title).second && closed) m_closed.insert(title);
    m_section = new Section(title, m_closed);
    m_layout->insertWidget(m_layout->count() - 1, m_section);
    return m_section;
}

void Form::addWidget(QWidget* widget)
{
    if (m_section) m_section->addWide(widget);
    else m_layout->insertWidget(m_layout->count() - 1, widget);
}

void Form::addHeading(const QString& text, bool closed)
{
    if (!m_section) addSection({});
    m_section->addGroup(text, closed);
}

QLabel* Form::addText(std::function<QString()> text, bool problem)
{
    auto* label = new QLabel(text());
    label->setObjectName(problem ? "problem" : "dim");
    label->setWordWrap(true);
    label->setVisible(!label->text().isEmpty());
    if (!m_section) label->setContentsMargins(12, 8, 10, 8);
    addWidget(label);
    m_texts.push_back({label, std::move(text)});
    return label;
}

QWidget* Form::makeButton(FormButton button, bool small)
{
    QAbstractButton* b = nullptr;
    if (small) b = new QToolButton;
    else b = new QPushButton;
    b->setText(button.text);
    b->setObjectName("button." + button.text);
    b->setToolTip(button.tip);
    b->setCheckable(bool(button.checked));
    if (button.enabled) b->setEnabled(button.enabled());
    if (button.checked) b->setChecked(button.checked());
    connect(b, &QAbstractButton::clicked, this, [this, run = std::move(button.run)] {
        run();
        refresh();
    }, Qt::QueuedConnection); // (it may remove the button)
    if (button.enabled || button.checked) m_buttons.push_back({b, std::move(button.enabled), std::move(button.checked)});
    return b;
}

void Form::addButtons(std::vector<FormButton> buttons, int columns)
{
    auto* holder = new QWidget;
    auto* grid = new QGridLayout(holder);
    grid->setContentsMargins(0, 2, 0, 2);
    grid->setSpacing(4);
    if (columns <= 0) columns = int(buttons.size());
    for (int i = 0; i < int(buttons.size()); ++i) {
        QWidget* b = makeButton(std::move(buttons[size_t(i)]), false);
        b->setMinimumWidth(30); // (a narrow panel squeezes them instead of cutting the page off)
        grid->addWidget(b, i / columns, i % columns);
    }
    addWidget(holder);
}

void Form::addItem(const QColor& colour, const QString& name, const QString& detail, std::vector<FormButton> buttons)
{
    auto* holder = new QWidget;
    auto* row = new QHBoxLayout(holder);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(2);
    if (colour.isValid()) {
        auto* patch = new QLabel;
        patch->setFixedSize(12, 12);
        patch->setStyleSheet("border-radius: 2px; background: " + colour.name());
        row->addWidget(patch);
        row->addSpacing(6);
    }
    auto* label = new QLabel(name);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label->setToolTip(detail.isEmpty() ? name : name + "\n" + detail);
    row->addWidget(label, 1);
    for (FormButton& b : buttons) row->addWidget(makeButton(std::move(b), true));
    addWidget(holder);
    if (!detail.isEmpty()) addHint(detail);
}

void Form::addValue(FormValue value)
{
    if (!m_section) addSection({});
    auto* holder = new QWidget;
    auto* row = new QHBoxLayout(holder);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);
    FieldWidget* widget = makeFieldWidget(m_host, value.field);
    widget->setObjectName(QString::fromStdString(value.field.name));
    widget->onChange = [set = value.set](const Json& now) { set(now); };
    widget->onDone = [this] {
        if (onDone) onDone();
        refresh();
    };
    row->addWidget(widget, 1);
    holder->setProperty("tall", widget->property("tall"));
    QLabel* note = nullptr;
    if (value.note) {
        note = new QLabel;
        note->setObjectName("dim");
        row->addWidget(note);
    }
    for (const FormButton& b : value.buttons) row->addWidget(makeButton(b, true));
    QToolButton* reset = nullptr;
    if (value.standard) {
        reset = new QToolButton;
        reset->setObjectName("resetField");
        reset->setIcon(icon("reset", colors::kDim));
        reset->setIconSize({13, 13});
        reset->setToolTip("Resets this to its default.");
        QSizePolicy keep = reset->sizePolicy();
        keep.setRetainSizeWhenHidden(true); // (the rows stay lined up)
        reset->setSizePolicy(keep);
        connect(reset, &QToolButton::clicked, this, [this, set = value.set, standard = *value.standard] {
            set(standard);
            if (onDone) onDone();
            refresh();
        });
        row->addWidget(reset);
    }
    m_section->addRow(value.label, holder, QString::fromStdString(value.field.tooltip), unitOf(value.field));
    widget->setProperty("label", holder->property("label"));
    m_rows.push_back({std::move(value), widget, note, reset});
}

void enableRow(FieldWidget& widget, bool on)
{
    widget.setEnabled(on);
    if (auto* label = qobject_cast<QLabel*>(widget.property("label").value<QObject*>())) label->setEnabled(on);
}

void Form::refresh()
{
    for (const Text& t : m_texts) {
        const QString now = t.text();
        if (now == t.label->text()) continue; // (it may be in a closed group: leave it hidden)
        t.label->setText(now);
        t.label->setVisible(!now.isEmpty());
    }
    for (const Button& b : m_buttons) {
        if (b.enabled) b.widget->setEnabled(b.enabled());
        if (b.checked) static_cast<QAbstractButton*>(b.widget)->setChecked(b.checked());
    }
    for (const Row& r : m_rows) {
        const Json now = r.value.get();
        r.widget->show(now, false);
        if (r.value.enabled) enableRow(*r.widget, r.value.enabled());
        if (r.note) r.note->setText(r.value.note());
        if (r.reset) r.reset->setVisible(now != *r.value.standard);
    }
}

bool Form::busy() const
{
    return std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r) { return r.widget->busy(); });
}

} // namespace veditor
