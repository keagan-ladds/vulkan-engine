// The agents' tools for panels and dialogs: they read and work the widgets themselves, so whatever a
// panel has, now or later, can be reached. Also finds what can't (agentGaps).

#include "AgentServer.hpp"
#include "AgentTools.hpp"
#include "AgentValues.hpp"
#include "Fields.hpp"
#include "Session.hpp"
#include "Shell.hpp"

#include <ve/editor/Editor.hpp>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeView>

#include <algorithm>
#include <set>
#include <utility>
#include <typeinfo>

namespace veditor {

using ve::Json;

namespace {

std::string plain(const QString& text) { return agentPlain(text); }

enum class Kind { Field, Tabs, Rows, Choice, Button, Line, Lines, Number, Slider, Canvas, Text, Holder, Unknown };

/// What a widget is to somebody who works it.
Kind kindOf(const QWidget& w)
{
    if (dynamic_cast<const FieldWidget*>(&w)) return Kind::Field;
    if (qobject_cast<const QTabWidget*>(&w)) return Kind::Tabs;
    if (qobject_cast<const QAbstractItemView*>(&w)) return Kind::Rows;
    if (qobject_cast<const QComboBox*>(&w)) return Kind::Choice;
    if (qobject_cast<const QAbstractButton*>(&w)) return Kind::Button;
    if (qobject_cast<const QLineEdit*>(&w)) return Kind::Line;
    if (qobject_cast<const QPlainTextEdit*>(&w)) return Kind::Lines;
    if (qobject_cast<const QAbstractSpinBox*>(&w)) return qobject_cast<const QDoubleSpinBox*>(&w) || qobject_cast<const QSpinBox*>(&w) ? Kind::Number : Kind::Unknown;
    if (qobject_cast<const QScrollBar*>(&w)) return Kind::Holder;
    if (qobject_cast<const QAbstractSlider*>(&w)) return Kind::Slider;
    if (qobject_cast<const QLabel*>(&w)) return Kind::Text;
    const bool parts = std::any_of(w.children().begin(), w.children().end(), [](const QObject* o) { return o->isWidgetType(); });
    if (parts || (w.focusPolicy() == Qt::NoFocus && typeid(w) == typeid(QWidget))) return Kind::Holder;
    // One that paints itself: the mouse and the keyboard are all there is to work it with.
    if (typeid(w) != typeid(QWidget) && std::string(w.metaObject()->className()) == "QWidget") return Kind::Canvas;
    return w.focusPolicy() == Qt::NoFocus ? Kind::Holder : Kind::Unknown;
}

const char* kindName(Kind kind)
{
    switch (kind) {
    case Kind::Field: return "field";
    case Kind::Tabs: return "tabs";
    case Kind::Rows: return "rows";
    case Kind::Choice: return "choice";
    case Kind::Button: return "button";
    case Kind::Line: return "text";
    case Kind::Lines: return "lines";
    case Kind::Number: return "number";
    case Kind::Slider: return "slider";
    case Kind::Canvas: return "canvas";
    default: return "?";
    }
}

struct Control {
    std::string id;
    Kind kind;
    QWidget* widget;
    std::string label; ///< the text before it
};

/// The label of a row a widget is in (Section::addRow).
std::string labelOf(const QWidget* w, const QWidget* root)
{
    for (int i = 0; w && w != root && i < 3; w = w->parentWidget(), ++i)
        if (const auto* label = qobject_cast<QLabel*>(w->property("label").value<QObject*>())) return plain(label->text());
    return {};
}

void walk(QWidget* root, QWidget* w, std::vector<Control>& out)
{
    if (w != root && (!w->isVisibleTo(root) || w->isWindow())) return;
    const Kind kind = kindOf(*w);
    if (kind != Kind::Holder && !(w == root && kind == Kind::Canvas)) {
        Control c{w->objectName().toStdString(), kind, w, labelOf(w, root)};
        if (c.id == "resetField") c.id = "Reset " + std::exchange(c.label, {});
        if (c.id.empty() || c.id.rfind("qt_", 0) == 0 || c.id == "sectionTitle") {
            c.id = c.label;
            if (const auto* b = qobject_cast<QAbstractButton*>(w); b && !plain(b->text()).empty()) c.id = plain(b->text());
            if (c.id.empty()) c.id = w->toolTip().section('\n', 0, 0).left(40).toStdString();
            if (const auto* e = qobject_cast<QLineEdit*>(w); e && c.id.empty()) c.id = plain(e->placeholderText());
            if (c.id.empty()) c.id = kindName(kind);
        }
        out.push_back(std::move(c));
        if (kind != Kind::Tabs) return;
    }
    for (QObject* child : w->children())
        if (child->isWidgetType() && !qobject_cast<QTabBar*>(child)) walk(root, static_cast<QWidget*>(child), out);
}

/// Everything in a panel or dialog that can be worked or read, each with an id of its own.
std::vector<Control> controlsOf(QWidget* root)
{
    std::vector<Control> all;
    walk(root, root, all);
    std::map<std::string, int> seen;
    for (Control& c : all) {
        if (c.kind == Kind::Text) continue;
        if (const int n = ++seen[c.id]; n > 1) c.id += "#" + std::to_string(n);
    }
    return all;
}

std::string rowText(const QModelIndex& row) { return row.data(Qt::DisplayRole).toString().toStdString(); }
std::string rowValue(const QModelIndex& row)
{
    const QVariant v = row.data(Qt::UserRole);
    return v.typeId() == QMetaType::QString ? v.toString().toStdString() : std::string();
}

Json rowsOf(const QAbstractItemView& view, const QModelIndex& parent, int& left)
{
    Json rows = Json::array();
    const QAbstractItemModel& model = *view.model();
    const auto* tree = qobject_cast<const QTreeView*>(&view);
    const auto* list = qobject_cast<const QListView*>(&view);
    for (int r = 0; r < model.rowCount(parent) && left > 0; ++r) {
        if ((tree && tree->isRowHidden(r, parent)) || (list && list->isRowHidden(r))) continue;
        const QModelIndex at = model.index(r, 0, parent);
        --left;
        Json row{{"text", rowText(at)}};
        for (int c = 1; c < model.columnCount(parent); ++c)
            if (const std::string more = rowText(at.siblingAtColumn(c)); !more.empty()) row["more"].push_back(more);
        if (const std::string value = rowValue(at); !value.empty() && value != rowText(at)) row["value"] = value;
        if (const QVariant check = at.data(Qt::CheckStateRole); check.isValid()) row["checked"] = check.toInt() == Qt::Checked;
        if (view.selectionModel() && view.selectionModel()->isSelected(at)) row["selected"] = true;
        if (model.hasChildren(at)) {
            if (tree && tree->isExpanded(at)) row["rows"] = rowsOf(view, at, left);
            else row["closed"] = true;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

Json describe(const Control& c, int limit)
{
    Json j{{"id", c.id}, {"kind", kindName(c.kind)}};
    QWidget* w = c.widget;
    if (!c.label.empty() && c.label != c.id) j["label"] = c.label;
    if (!w->isEnabled()) j["enabled"] = false;
    if (c.kind != Kind::Field && !w->toolTip().isEmpty() && w->toolTip().toStdString() != c.id) j["help"] = w->toolTip().toStdString();
    switch (c.kind) {
    case Kind::Field: {
        const auto& f = *dynamic_cast<FieldWidget*>(w);
        j.update(agentField(f.field, f.object ? f.object() : nullptr, true));
        j.erase("name");
        j["value"] = f.value();
        if (f.field.kind == ve::FieldKind::Enum && f.value().is_number_integer())
            if (const size_t i = f.value().get<size_t>(); i < f.field.enumNames.size()) j["value"] = f.field.enumNames[i];
        break;
    }
    case Kind::Tabs: {
        const auto* tabs = qobject_cast<QTabWidget*>(w);
        for (int i = 0; i < tabs->count(); ++i) j["choices"].push_back(plain(tabs->tabText(i)));
        j["value"] = plain(tabs->tabText(tabs->currentIndex()));
        break;
    }
    case Kind::Rows: {
        int left = limit;
        const auto* view = qobject_cast<QAbstractItemView*>(w);
        j["rows"] = view->model() ? rowsOf(*view, view->rootIndex(), left) : Json::array();
        if (left <= 0) j["cut"] = true;
        break;
    }
    case Kind::Choice: {
        const auto* box = qobject_cast<QComboBox*>(w);
        for (int i = 0; i < std::min(box->count(), limit); ++i) j["choices"].push_back(box->itemText(i).toStdString());
        j["value"] = box->currentText().toStdString();
        break;
    }
    case Kind::Button: {
        const auto* b = qobject_cast<QAbstractButton*>(w);
        if (const std::string t = plain(b->text()); !t.empty() && t != c.id) j["text"] = t;
        if (b->isCheckable()) j["value"] = b->isChecked();
        const auto* tool = qobject_cast<const QToolButton*>(b);
        if (tool && tool->menu())
            for (const QAction* a : tool->menu()->actions())
                if (!a->isSeparator()) j["menu"].push_back(plain(a->text()));
        break;
    }
    case Kind::Line: j["value"] = qobject_cast<QLineEdit*>(w)->text().toStdString(); break;
    case Kind::Lines: {
        const QString text = qobject_cast<QPlainTextEdit*>(w)->toPlainText();
        j["value"] = text.right(20000).toStdString(); // (a log: its end)
        if (qobject_cast<QPlainTextEdit*>(w)->isReadOnly()) j["readOnly"] = true;
        break;
    }
    case Kind::Number:
        if (const auto* d = qobject_cast<QDoubleSpinBox*>(w)) j["value"] = d->value(), j["range"] = {d->minimum(), d->maximum()};
        else if (const auto* i = qobject_cast<QSpinBox*>(w)) j["value"] = i->value(), j["range"] = {i->minimum(), i->maximum()};
        break;
    case Kind::Slider: {
        const auto* s = qobject_cast<QAbstractSlider*>(w);
        j["value"] = s->value();
        j["range"] = {s->minimum(), s->maximum()};
        break;
    }
    case Kind::Canvas: j["size"] = {w->width(), w->height()}; break;
    default: break;
    }
    return j;
}

/// A panel's or dialog's controls and texts in the order they stand.
Json describeAll(QWidget* root, int limit, const std::string& search = {})
{
    Json all = Json::array();
    for (const Control& c : controlsOf(root)) {
        Json j;
        if (c.kind == Kind::Text) {
            const std::string text = plain(qobject_cast<QLabel*>(c.widget)->text());
            // (A row's label is with its control.)
            if (text.empty() || std::any_of(all.begin(), all.end(), [&](const Json& o) { return o.is_string() && o == text; })) continue;
            j = text;
        } else j = describe(c, limit);
        if (search.empty() || agentMatches(search, j.dump())) all.push_back(std::move(j));
    }
    // Labels said twice, as a text and with the control they belong to.
    std::set<std::string> labels;
    for (const Json& j : all)
        if (j.is_object())
            for (const char* key : {"id", "label"})
                if (j.contains(key)) labels.insert(j[key].get<std::string>());
    Json out = Json::array();
    for (Json& j : all)
        if (!j.is_string() || !labels.contains(j.get<std::string>())) out.push_back(std::move(j));
    return out;
}

QModelIndex findRow(const QAbstractItemModel& model, const QModelIndex& parent, const std::string& what, bool below)
{
    for (int r = 0; r < model.rowCount(parent); ++r) {
        const QModelIndex at = model.index(r, 0, parent);
        if (rowText(at) == what || rowValue(at) == what) return at;
    }
    for (int r = 0; below && r < model.rowCount(parent); ++r)
        if (const QModelIndex at = findRow(model, model.index(r, 0, parent), what, true); at.isValid()) return at;
    return {};
}

QModelIndex rowNamed(const QAbstractItemView& view, const std::string& item)
{
    const QAbstractItemModel& model = *view.model();
    if (const QModelIndex at = findRow(model, view.rootIndex(), item, true); at.isValid()) return at;
    QModelIndex at = view.rootIndex();
    for (size_t from = 0; from <= item.size();) { // "House/Door"
        const size_t end = std::min(item.find('/', from), item.size());
        at = findRow(model, at, item.substr(from, end - from), false);
        if (!at.isValid()) throw AgentError("There is no row \"" + item + "\" in it");
        from = end + 1;
    }
    return at;
}

void checkEnabled(const QWidget& w, const std::string& id)
{
    if (!w.isEnabled()) throw AgentError("\"" + id + "\" can't be used now" + (w.toolTip().isEmpty() ? "" : " (" + w.toolTip().toStdString() + ")"));
}

template <class T>
T valueAs(const Json& value, const std::string& id)
{
    try {
        return value.get<T>();
    } catch (const Json::exception&) {
        throw AgentError("\"" + id + "\" can't be " + value.dump());
    }
}

void setValue(const Control& c, const Json& value)
{
    checkEnabled(*c.widget, c.id);
    QWidget* w = c.widget;
    switch (c.kind) {
    case Kind::Field: {
        auto& f = *dynamic_cast<FieldWidget*>(w);
        const Json checked = agentFieldValue(f.field, value);
        const auto change = f.onChange; // (the panel may be made again meanwhile)
        const auto done = f.onDone;
        if (change) change(checked);
        if (done) done();
        return;
    }
    case Kind::Tabs: {
        auto* tabs = qobject_cast<QTabWidget*>(w);
        for (int i = 0; i < tabs->count(); ++i)
            if (value == plain(tabs->tabText(i))) return tabs->setCurrentIndex(i);
        break;
    }
    case Kind::Choice: {
        auto* box = qobject_cast<QComboBox*>(w);
        const QString text = QString::fromStdString(valueAs<std::string>(value, c.id));
        const int at = box->findText(text);
        if (at < 0) break;
        box->setCurrentIndex(at);
        Q_EMIT box->activated(at);
        Q_EMIT box->textActivated(text);
        return;
    }
    case Kind::Button: {
        auto* b = qobject_cast<QAbstractButton*>(w);
        if (!b->isCheckable()) throw AgentError("\"" + c.id + "\" is a button: press it");
        if (b->isChecked() != valueAs<bool>(value, c.id)) b->click();
        return;
    }
    case Kind::Line: {
        auto* edit = qobject_cast<QLineEdit*>(w);
        if (edit->isReadOnly()) throw AgentError("\"" + c.id + "\" is only shown");
        const QString text = QString::fromStdString(value.is_string() ? value.get<std::string>() : value.dump());
        const QPointer<QLineEdit> alive(edit);
        edit->setText(text);
        Q_EMIT edit->textEdited(text);
        if (alive) Q_EMIT edit->editingFinished();
        return;
    }
    case Kind::Lines: {
        auto* edit = qobject_cast<QPlainTextEdit*>(w);
        if (edit->isReadOnly()) throw AgentError("\"" + c.id + "\" is only shown");
        edit->setPlainText(QString::fromStdString(valueAs<std::string>(value, c.id)));
        return;
    }
    case Kind::Number:
        if (auto* d = qobject_cast<QDoubleSpinBox*>(w)) {
            d->setValue(valueAs<double>(value, c.id));
            if (auto* box = dynamic_cast<NumberBox*>(d)) {
                if (box->onChange) box->onChange();
                if (box->onDone) box->onDone();
            } else Q_EMIT d->editingFinished();
        } else if (auto* i = qobject_cast<QSpinBox*>(w)) {
            i->setValue(valueAs<int>(value, c.id));
            Q_EMIT i->editingFinished();
        }
        return;
    case Kind::Slider: qobject_cast<QAbstractSlider*>(w)->setValue(valueAs<int>(value, c.id)); return;
    case Kind::Rows: throw AgentError("\"" + c.id + "\" has rows: select, open or check one of them");
    default: throw AgentError("\"" + c.id + "\" can't be set: use the mouse on it");
    }
    throw AgentError("\"" + c.id + "\" has no choice " + value.dump() + ". There are " + describe(c, 100).value("choices", Json::array()).dump());
}

void openContextMenu(QWidget& w, QPoint at)
{
    if (w.contextMenuPolicy() == Qt::CustomContextMenu) {
        Q_EMIT w.customContextMenuRequested(at);
        return;
    }
    QContextMenuEvent event(QContextMenuEvent::Mouse, at, w.mapToGlobal(at));
    QApplication::sendEvent(&w, &event);
}

void useMouse(QWidget& root, QWidget& w, const AgentCall& call)
{
    const Json points = call.get<Json>("points", Json::array());
    if (!points.is_array() || points.empty()) throw AgentError("mouse needs points: [[x, y], ...] in pixels of the panel's picture");
    const std::string name = call.get<std::string>("button", "left");
    const Qt::MouseButton button = name == "right" ? Qt::RightButton : name == "middle" ? Qt::MiddleButton : Qt::LeftButton;
    std::vector<QPoint> at;
    for (const Json& p : points) {
        const glm::vec2 v = agentVec2(p, "points");
        at.push_back(w.mapFrom(&root, QPoint(int(v.x), int(v.y))));
        if (!w.rect().contains(at.back())) throw AgentError("A point is outside of the control, which is at " + Json{w.mapTo(&root, QPoint()).x(), w.mapTo(&root, QPoint()).y(), w.width(), w.height()}.dump() + " (x, y, width, height)");
    }
    const QPointer<QWidget> alive(&w);
    const auto send = [&](QEvent::Type type, QPoint p, Qt::MouseButton which, Qt::MouseButtons held) {
        if (!alive) return;
        QMouseEvent e(type, p, w.mapToGlobal(p), which, held, Qt::NoModifier);
        QApplication::sendEvent(alive, &e);
    };
    send(QEvent::MouseMove, at.front(), Qt::NoButton, Qt::NoButton);
    send(QEvent::MouseButtonPress, at.front(), button, button);
    if (call.get<bool>("double", false)) {
        send(QEvent::MouseButtonRelease, at.front(), button, Qt::NoButton);
        send(QEvent::MouseButtonDblClick, at.front(), button, button);
    }
    for (size_t i = 1; i < at.size(); ++i)
        for (int k = 1; k <= 8; ++k) send(QEvent::MouseMove, at[i - 1] + (at[i] - at[i - 1]) * k / 8, Qt::NoButton, button);
    send(QEvent::MouseButtonRelease, at.back(), button, Qt::NoButton);
}

void useRow(const Control& c, const std::string& action, const std::string& item)
{
    auto* view = qobject_cast<QAbstractItemView*>(c.widget);
    checkEnabled(*view, c.id);
    const QModelIndex row = rowNamed(*view, item);
    auto* tree = qobject_cast<QTreeView*>(view);
    if (action == "expand" || action == "collapse") {
        if (!tree) throw AgentError("\"" + c.id + "\" isn't a tree");
        return tree->setExpanded(row, action == "expand");
    }
    if (action == "check" || action == "uncheck") {
        if (!(row.flags() & Qt::ItemIsUserCheckable)) throw AgentError("\"" + item + "\" has nothing to tick");
        view->model()->setData(row, int(action == "check" ? Qt::Checked : Qt::Unchecked), Qt::CheckStateRole);
        return;
    }
    if (!(row.flags() & Qt::ItemIsSelectable)) throw AgentError("\"" + item + "\" can't be chosen");
    view->scrollTo(row);
    const QPointer<QAbstractItemView> alive(view);
    const QPersistentModelIndex at(row);
    view->setCurrentIndex(row);
    if (view->selectionModel()) view->selectionModel()->select(row, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (alive && at.isValid()) Q_EMIT view->clicked(at);
    if (action == "menu") {
        if (alive && at.isValid()) openContextMenu(view->contextMenuPolicy() == Qt::CustomContextMenu ? *view : *view->viewport(), view->visualRect(at).center());
    } else if (action == "open") {
        if (alive && at.isValid()) Q_EMIT view->doubleClicked(at);
        if (alive && at.isValid()) Q_EMIT view->activated(at);
    }
}

void act(QWidget& root, const Control& c, const AgentCall& call)
{
    std::string action = call.get<std::string>("action", "");
    const Json value = call.has("value") ? call.arguments["value"] : Json();
    const std::string item = call.get<std::string>("item", "");
    if (action.empty()) action = !value.is_null() ? "set" : !item.empty() ? "select" : "press";
    QWidget* w = c.widget;
    if (action == "set") return setValue(c, value);
    if (action == "mouse") return useMouse(root, *w, call);
    if (action == "key") {
        const QKeySequence keys(QString::fromStdString(value.is_string() ? value.get<std::string>() : std::string()));
        if (keys.isEmpty() || keys[0].key() == Qt::Key_unknown) throw AgentError("There is no key " + value.dump());
        const QPointer<QWidget> alive(w);
        QKeyEvent down(QEvent::KeyPress, keys[0].key(), keys[0].keyboardModifiers()), up(QEvent::KeyRelease, keys[0].key(), keys[0].keyboardModifiers());
        QApplication::sendEvent(w, &down);
        if (alive) QApplication::sendEvent(alive, &up);
        return;
    }
    if (c.kind == Kind::Rows && !item.empty()) return useRow(c, action, item);
    if (action == "menu") {
        const auto* tool = qobject_cast<QToolButton*>(w);
        if (!tool || !tool->menu()) return openContextMenu(*w, w->rect().center());
        checkEnabled(*w, c.id);
        Q_EMIT tool->menu()->aboutToShow();
        for (QAction* a : tool->menu()->actions()) {
            if (plain(a->text()) != item) continue;
            if (!a->isEnabled()) throw AgentError("\"" + item + "\" can't be used now" + (a->toolTip().isEmpty() ? "" : ": " + a->toolTip().toStdString()));
            return a->trigger();
        }
        throw AgentError("Its menu has no \"" + item + "\", but " + describe(c, 100).value("menu", Json::array()).dump());
    }
    auto* button = qobject_cast<QAbstractButton*>(w);
    if (action != "press" || !button) throw AgentError("\"" + c.id + "\" (" + kindName(c.kind) + ") can't be used with " + action);
    checkEnabled(*w, c.id);
    button->click();
}

Control& controlNamed(std::vector<Control>& all, const std::string& id)
{
    for (Control& c : all)
        if (c.kind != Kind::Text && c.id == id) return c;
    for (Control& c : all) // (a label, or a button's text)
        if (c.kind != Kind::Text && (c.label == id || (c.kind == Kind::Button && plain(qobject_cast<QAbstractButton*>(c.widget)->text()) == id))) return c;
    Json ids = Json::array();
    for (const Control& c : all)
        if (c.kind != Kind::Text) ids.push_back(c.id);
    throw AgentError("There is no control \"" + id + "\". There are " + ids.dump());
}

QWidget& panelNamed(Shell& shell, const std::string& id)
{
    if (id == "scene") throw AgentError("The view isn't a panel: use screenshot, camera, input");
    if (QWidget* panel = shell.panel(QString::fromStdString(id))) return *panel;
    std::string ids;
    for (const Panel& p : shell.panels())
        if (p.id != "scene") ids += (ids.empty() ? "" : ", ") + p.id.toStdString();
    throw AgentError("There is no panel \"" + id + "\". There are " + ids);
}

/// Pictures of panels are as big as their widgets, so that the mouse tool can take places from them.
AgentPicture pictureOf(QWidget& w)
{
    QImage image = w.grab().toImage();
    if (image.size() != w.size()) image = image.scaled(w.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return agentPicture(image);
}

/// Brings a panel forward, and calls `then` once it has had time to show what is so now.
AgentAnswer whenShown(Shell& shell, AgentCall& call, const std::string& panel, double seconds, std::function<AgentResult(QWidget&)> then)
{
    if (!shell.panelVisible(QString::fromStdString(panel))) {
        shell.showPanel(QString::fromStdString(panel));
        seconds = std::max(seconds, 0.6); // (some look around only every half a second)
    }
    call.step = [&shell, panel, from = agentClock(), seconds, frames = 0, then = std::move(then)]() mutable -> AgentAnswer {
        if (++frames < 4 || agentClock() - from < seconds) return std::nullopt;
        return then(panelNamed(shell, panel));
    };
    return std::nullopt;
}

// --- Dialogs -----------------------------------------------------------------------------------

QWidget* dialogWidget()
{
    if (QWidget* menu = Shell::openPopup(); qobject_cast<QMenu*>(menu)) return menu;
    if (QWidget* modal = QApplication::activeModalWidget()) return modal;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (qobject_cast<QDialog*>(w) && w->isVisible()) return w;
    return nullptr;
}

void menuItems(const QMenu& menu, const std::string& before, std::vector<std::pair<std::string, QAction*>>& out)
{
    for (QAction* a : menu.actions()) {
        if (a->isSeparator() || !a->isVisible()) continue;
        if (a->menu()) menuItems(*a->menu(), before + plain(a->text()) + "/", out);
        else out.emplace_back(before + plain(a->text()), a);
    }
}

void answerDialog(Shell& shell, const AgentCall& call)
{
    QWidget* w = dialogWidget();
    if (!w) throw AgentError("No dialog is open");
    const std::string choose = call.get<std::string>("choose", "");
    if (auto* menu = qobject_cast<QMenu*>(w)) {
        if (choose.empty()) {
            menu->close();
            return;
        }
        std::vector<std::pair<std::string, QAction*>> items;
        menuItems(*menu, "", items);
        for (const auto& [text, action] : items) {
            if (text != choose) continue;
            if (!action->isEnabled()) throw AgentError("\"" + choose + "\" can't be used now");
            if (!menu->actions().contains(action)) {
                action->trigger();
                menu->close();
                return;
            }
            menu->setActiveAction(action); // (whoever opened the menu waits for what is chosen in it)
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(menu, &enter);
            return;
        }
        throw AgentError("The menu has no \"" + choose + "\"");
    }
    const Json set = call.get<Json>("set", Json::object());
    auto* files = qobject_cast<QFileDialog*>(w);
    if (files) {
        for (const auto& [name, value] : set.items()) {
            if (name != "file") throw AgentError("A file dialog has only \"file\"");
            const std::filesystem::path root = shell.session().project().folder;
            // Paths are taken from the folder the dialog starts in: the assets, usually.
            std::filesystem::path path = QString::fromStdString(valueAs<std::string>(value, name)).toStdWString();
            if (path.is_relative()) {
                const std::filesystem::path assets = shell.session().project().assets();
                path = (std::filesystem::exists(assets / path) || std::filesystem::exists(assets / path.begin()->native()) ? assets : root) / path;
            }
            files->selectFile(QString::fromStdString(agentPathIn(root, QString::fromStdWString(path.wstring()).toStdString())).prepend(QString::fromStdWString(root.wstring()) + "/"));
        }
    } else {
        std::vector<Control> all = controlsOf(w);
        for (const auto& [name, value] : set.items()) setValue(controlNamed(all, name), value);
        if (!choose.empty()) {
            const auto list = std::find_if(all.begin(), all.end(), [](const Control& c) { return c.kind == Kind::Rows; });
            if (list == all.end()) throw AgentError("There is no list to choose from in it");
            useRow(*list, "select", choose);
        }
    }
    const std::string press = call.get<std::string>("press", "");
    if (press.empty()) return;
    std::string texts;
    for (QAbstractButton* b : w->findChildren<QAbstractButton*>()) {
        const std::string text = plain(b->text());
        if (text.empty() || !b->isVisibleTo(w)) continue;
        texts += (texts.empty() ? "" : ", ") + text;
        if (QString::fromStdString(text).compare(QString::fromStdString(press), Qt::CaseInsensitive) != 0) continue;
        checkEnabled(*b, text);
        b->click();
        return;
    }
    auto* dialog = qobject_cast<QDialog*>(w);
    if (dialog && QString::fromStdString(press).compare("cancel", Qt::CaseInsensitive) == 0) return dialog->reject();
    throw AgentError("It has no button \"" + press + "\", but " + texts);
}

} // namespace

Json openDialog(Shell&)
{
    QWidget* w = dialogWidget();
    if (!w) return nullptr;
    Json j{{"title", w->windowTitle().toStdString()}, {"modal", w->isModal() || qobject_cast<QMenu*>(w) != nullptr}};
    if (const auto* menu = qobject_cast<QMenu*>(w)) {
        std::vector<std::pair<std::string, QAction*>> items;
        menuItems(*menu, "", items);
        for (const auto& [text, action] : items) j["menu"].push_back(action->isEnabled() ? Json(text) : Json{{"text", text}, {"enabled", false}});
        return j;
    }
    if (const auto* files = qobject_cast<QFileDialog*>(w)) {
        j["file"] = files->selectedFiles().isEmpty() ? std::string() : files->selectedFiles().first().toStdString();
        for (const QString& f : files->nameFilters()) j["filters"].push_back(f.toStdString());
        j["buttons"] = Json::array({plain(files->labelText(QFileDialog::Accept)), "Cancel"});
        return j;
    }
    if (const auto* box = qobject_cast<QMessageBox*>(w)) {
        j["text"] = box->text().toStdString();
        for (const QAbstractButton* b : box->buttons()) j["buttons"].push_back(plain(b->text()));
        return j;
    }
    j["controls"] = describeAll(w, 200);
    return j;
}

void addAgentPanels(AgentServer& server, Shell& shell)
{
    server.handle("panel_read", [&shell](AgentCall& call) -> AgentAnswer {
        const std::string id = call.get<std::string>("panel", "");
        if (id.empty()) {
            Json panels = Json::array();
            for (const Panel& p : shell.panels())
                if (p.id != "scene") panels.push_back({{"id", p.id.toStdString()}, {"title", p.title.toStdString()}, {"visible", shell.panelVisible(p.id)}});
            return AgentResult{{{"panels", std::move(panels)}}};
        }
        QWidget& panel = panelNamed(shell, id);
        double seconds = 0.1;
        if (const std::string tab = call.get<std::string>("tab", ""); !tab.empty()) {
            std::vector<Control> all = controlsOf(&panel);
            const auto tabs = std::find_if(all.begin(), all.end(), [](const Control& c) { return c.kind == Kind::Tabs; });
            if (tabs == all.end()) throw AgentError("The panel has no tabs");
            setValue(*tabs, tab);
            seconds = 0.6;
        }
        return whenShown(shell, call, id, seconds, [id, search = call.get<std::string>("search", ""), limit = std::clamp(call.get<int>("limit", 100), 1, 2000), picture = call.get<bool>("picture", false)](QWidget& w) {
            AgentResult r{{{"panel", id}, {"controls", describeAll(&w, limit, search)}}};
            if (picture) r.pictures.push_back(pictureOf(w));
            return r;
        });
    });
    server.handle("panel_act", [&shell](AgentCall& call) -> AgentAnswer {
        const std::string id = call.get<std::string>("panel", ""), control = call.get<std::string>("control", "");
        panelNamed(shell, id); // (it throws if there is none)
        const auto work = [&shell, id, control](const AgentCall& c) {
            QWidget& root = panelNamed(shell, id);
            std::vector<Control> all = controlsOf(&root);
            act(root, controlNamed(all, control), c);
        };
        const auto after = [control](QWidget& w) {
            Json j{{"done", true}};
            for (const Control& c : controlsOf(&w))
                if (c.kind != Kind::Text && c.id == control) j["control"] = describe(c, 100);
            return AgentResult{std::move(j)};
        };
        // A panel that wasn't seen until now may still show what was so before. Every panel follows the
        // scene a few times a second: what isn't there may be in a moment.
        const bool seen = shell.panelVisible(QString::fromStdString(id));
        if (!seen) shell.showPanel(QString::fromStdString(id));
        call.step = [&shell, id, work, after, arguments = call.arguments, first = agentClock() + (seen ? 0.0 : 0.6), did = -1.0]() mutable -> AgentAnswer {
            const double now = agentClock();
            if (did >= 0.0) return now - did < 0.15 ? AgentAnswer() : after(panelNamed(shell, id));
            if (now < first) return std::nullopt;
            AgentCall again;
            again.arguments = arguments;
            try {
                work(again);
            } catch (const AgentError&) {
                if (now - first > 1.0) throw;
                return std::nullopt;
            }
            did = agentClock();
            return std::nullopt;
        };
        return std::nullopt;
    });
    server.handle("dialog", [&shell](AgentCall& call) -> AgentAnswer {
        if (call.arguments.empty()) return AgentResult{{{"dialog", openDialog(shell)}}};
        answerDialog(shell, call);
        call.whileDialog = true;
        call.step = [&shell, from = agentClock()]() -> AgentAnswer {
            if (agentClock() - from < 0.3) return std::nullopt; // (what it was opened for may go on, and ask more)
            Json next = openDialog(shell);
            return AgentResult{{{"done", true}, {"dialog", std::move(next)}}};
        };
        return std::nullopt;
    }, true);
}

std::vector<std::string> agentGaps(AgentServer& server, Shell& shell)
{
    std::vector<std::string> gaps;
    // --- Tools
    for (const Json& t : agentTools())
        if (const std::string name = t["name"]; !answeredByProxy(name) && !server.handles(name)) gaps.push_back("The tool " + name + " does nothing: it has no handler");
    // --- The menus and the toolbar, as they are when opened
    const AgentResult listed = server.callNow("command_list", Json::object());
    std::set<std::string> known;
    if (listed.failed) gaps.push_back("command_list: " + listed.data.dump());
    else
        for (const Json& c : listed.data["commands"]) known.insert(c["menu"].get<std::string>() + "/" + c["text"].get<std::string>());
    const std::function<void(QMenu*, const std::string&)> menus = [&](QMenu* menu, const std::string& path) {
        Q_EMIT menu->aboutToShow();
        for (QAction* a : menu->actions()) {
            if (a->isSeparator() || !a->isVisible() || a->text() == "(none)") continue;
            if (a->menu()) menus(a->menu(), path + "/" + plain(a->text()));
            else if (!known.contains(path + "/" + plain(a->text()))) gaps.push_back("The menu entry " + path + "/" + plain(a->text()) + " isn't in command_list");
        }
    };
    for (QAction* a : shell.menuBar()->actions())
        if (a->menu()) menus(a->menu(), plain(a->text()));
    // --- The panels, each page of their tabs
    const auto widgets = [&](const std::string& id, const std::string& what) {
        for (const Control& c : controlsOf(shell.panel(QString::fromStdString(id)))) {
            const std::string name = id + what + ", " + c.id + " (" + c.widget->metaObject()->className() + ")";
            if (c.kind == Kind::Unknown) gaps.push_back("A widget panel_act can't work: " + name + ". Teach kindOf() in AgentPanels.cpp about it");
            if (c.kind == Kind::Canvas && c.widget->objectName().isEmpty()) gaps.push_back("A widget that paints itself has no object name: " + name);
        }
    };
    const auto call = [&](const char* tool, Json arguments, const std::string& what) {
        AgentResult r = server.callNow(tool, std::move(arguments));
        if (r.failed) gaps.push_back(what + ": " + r.data.dump().substr(0, 400));
        return r;
    };
    for (const Panel& p : shell.panels()) {
        if (p.id == "scene") continue;
        const std::string id = p.id.toStdString();
        if (call("panel_read", {{"panel", id}}, "The panel " + id).failed) continue;
        QTabWidget* tabs = nullptr;
        for (const Control& c : controlsOf(shell.panel(p.id)))
            if (c.kind == Kind::Tabs && !tabs) tabs = qobject_cast<QTabWidget*>(c.widget);
        for (int page = 0; page < (tabs ? tabs->count() : 1); ++page) {
            const std::string title = tabs ? plain(tabs->tabText(page)) : std::string();
            if (tabs) call("panel_read", {{"panel", id}, {"tab", title}}, "The panel " + id + ", " + title);
            widgets(id, tabs ? "/" + title : "");
        }
    }
    // --- The types: described, made, seen in the inspector, read, and gone again with undo
    for (const bool components : {false, true})
        for (const ve::TypeInfo* t : ve::TypeRegistry::get().all(components)) {
            const AgentResult about = call("types", {{"names", {t->name}}}, "The type " + t->name + " can't be described");
            for (const ve::FieldInfo& f : t->fields) {
                if (f.hidden || about.failed) continue;
                const std::string all = about.data.dump();
                if (f.shown != ve::FieldShown::AsStored && all.find("\"stored\"") == std::string::npos) gaps.push_back("How " + t->name + "." + f.name + " is stored isn't said");
                const ve::TypeInfo* part = f.structure.empty() ? nullptr : ve::TypeRegistry::get().find(f.structure);
                if (part && all.find("\"" + part->fields.front().name + "\"") == std::string::npos) gaps.push_back("The fields of " + t->name + "." + f.name + " aren't described");
            }
            if (t->isData || !t->creatable) continue;
            const Json what = components ? Json{{"op", "create"}, {"name", "agent test"}, {"position", {0, 5, 0}}, {"components", {t->name}}} : Json{{"op", "create"}, {"name", "agent test"}, {"position", {0, 5, 0}}, {"type", t->name}};
            const AgentResult made = call("scene_edit", {{"operations", Json::array({what})}}, "The type " + t->name + " can't be made");
            if (made.failed) continue;
            const Json id = made.data["results"][0]["id"];
            call("wait", {{"frames", 2}}, "Waiting"); // (some make a part of their own as they start)
            const AgentResult read = call("object_read", {{"objects", {id}}}, "An object with " + t->name + " can't be read");
            if (!read.failed) {
                const Json& o = read.data["objects"][0];
                Json fields = components ? Json() : o.value("fields", Json::object());
                for (const Json& c : o["components"])
                    if (components && c["type"] == t->name) fields = c["fields"];
                for (const ve::FieldInfo& f : t->fields)
                    if (!f.hidden && !fields.contains(f.name)) gaps.push_back("The field " + t->name + "." + f.name + " isn't in object_read");
                // Every field takes what it has: written as it was read.
                Json again = Json::object();
                for (const ve::FieldInfo& f : t->fields)
                    if (!f.hidden && !f.readOnly && fields.contains(f.name)) again[t->name + "." + f.name] = fields[f.name];
                if (!again.empty()) {
                    call("scene_edit", {{"operations", Json::array({Json{{"op", "set"}, {"object", id}, {"fields", again}}})}}, "The fields of " + t->name + " can't be set");
                    const AgentResult after = call("object_read", {{"objects", {id}}}, "An object with " + t->name + " can't be read");
                    if (!after.failed && tidy(after.data["objects"][0]) != tidy(o)) gaps.push_back("Setting the fields of " + t->name + " to what they are changes them: " + Json::diff(tidy(o), tidy(after.data["objects"][0])).dump().substr(0, 400));
                }
            }
            call("select", {{"objects", {id}}}, "An object with " + t->name + " can't be selected");
            for (const char* panel : {"inspector", "tools"}) {
                call("panel_read", {{"panel", panel}}, "The " + std::string(panel) + " of " + t->name);
                widgets(panel, " of " + t->name);
            }
            for (int i = 0; i < 2 && server.callNow("object_read", {{"objects", {id}}}).failed == false; ++i) call("undo", Json::object(), "Making " + t->name + " can't be undone");
            if (!server.callNow("object_read", {{"objects", {id}}}).failed) gaps.push_back("Undo leaves the object with " + t->name);
        }
    return gaps;
}

} // namespace veditor
