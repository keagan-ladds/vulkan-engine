#pragma once

// Rows of labelled values under headings that open and close: what the
// inspector is made of, and the way to show any other settings.

#include "Fields.hpp"

#include <QColor>
#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <set>
#include <vector>

class QGridLayout;
class QHBoxLayout;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace veditor {

/// "castShadows" -> "Cast shadows".
QString readable(const std::string& name);

/// A heading with rows under it. A click on the heading hides them.
class Section : public QWidget {
public:
    /// @param closed the titles of the sections that are closed: read and kept up to date, must outlive it
    Section(const QString& title, std::set<QString>& closed);
    /// The heading's row, for more widgets at its end.
    QHBoxLayout* bar() { return m_bar; }
    /// Adds a labelled widget. Its property "label" is the QLabel.
    void addRow(const QString& name, QWidget* widget, const QString& tip = {});
    /// Adds a widget over the whole width.
    void addWide(QWidget* widget);

private:
    void setOpen(bool open);

    std::set<QString>& m_closed;
    QString m_title;
    QHBoxLayout* m_bar;
    QToolButton* m_arrow;
    QWidget* m_body;
    QGridLayout* m_grid;
};

/// A button of a Form.
struct FormButton {
    QString text;                   ///< On it.
    QString tip;                    ///< Shown over it.
    std::function<void()> run;      ///< What it does. It may fill the form anew.
    std::function<bool()> enabled;  ///< Whether it can be used now (empty: always).
    std::function<bool()> checked;  ///< Whether it is on, for one of several modes (empty: it isn't).
};

/// One value of a Form.
struct FormValue {
    QString label;                             ///< Its name for people.
    ve::FieldInfo field;                       ///< What it is: kind, range, names, tooltip. Its `name` is the widget's object name; get and set aren't used.
    std::function<ve::Json()> get;             ///< Its value.
    std::function<void(const ve::Json&)> set;  ///< Changes it (again and again during a drag).
    std::function<bool()> enabled;             ///< Whether it can be changed now (empty: always).
    std::function<QString()> note;             ///< A dimmed text after it, asked again at each refresh (empty: none).
    std::vector<FormButton> buttons;           ///< Small ones after it.
    std::optional<ve::Json> standard;          ///< Its usual value: another one gets a button that goes back to it.
};

/// A scrolling page of values that aren't an object's: a project's settings, an asset's.
class Form : public QWidget {
public:
    explicit Form(FieldHost& host);
    std::function<void()> onDone; ///< An edit is finished (the mouse is up, Enter): save, apply.

    /// Removes everything.
    /// @param keepPlace it is filled again with much the same: stay scrolled to where it is
    void clear(bool keepPlace = false);
    /// Starts a section; values go into the newest one.
    /// @param closed it is closed until the user opens it
    Section* addSection(const QString& title, bool closed = false);
    /// Adds a value. Before the first section it starts one without a heading.
    void addValue(FormValue value);
    /// Adds a small heading in the section.
    void addHeading(const QString& text);
    /// Adds a line of text that refresh() asks for again. An empty one takes no room.
    /// @param problem in the colour of a warning
    QLabel* addText(std::function<QString()> text, bool problem = false);
    /// Adds a text that stays as it is.
    void addHint(const QString& text) { addText([text] { return text; }); }
    /// Adds a row of buttons.
    /// @param columns how many side by side; 0 = all of them
    void addButtons(std::vector<FormButton> buttons, int columns = 0);
    /// Adds one thing of a list: its name, more about it, and small buttons.
    /// @param colour a patch of it in front (invalid: none)
    void addItem(const QColor& colour, const QString& name, const QString& detail, std::vector<FormButton> buttons);
    /// Adds any widget over the whole width: into the newest section, or above the first one.
    void addWidget(QWidget* widget);
    /// Shows the values as they are now, but not in a widget that is being used.
    void refresh();
    /// Whether the user is in the middle of an edit.
    bool busy() const;

private:
    struct Row {
        FormValue value;
        FieldWidget* widget;
        QLabel* note;
        QToolButton* reset;
    };
    struct Text {
        QLabel* label;
        std::function<QString()> text;
    };
    struct Button {
        QWidget* widget;
        std::function<bool()> enabled, checked;
    };
    QWidget* makeButton(FormButton button, bool small);

    FieldHost& m_host;
    QVBoxLayout* m_outer;
    QWidget* m_page = nullptr;
    QVBoxLayout* m_layout = nullptr;
    Section* m_section = nullptr;
    std::vector<Row> m_rows;
    std::vector<Text> m_texts;
    std::vector<Button> m_buttons;
    std::set<QString> m_closed, m_known; ///< m_known: sections there were already (closed at first only once)
};

} // namespace veditor
