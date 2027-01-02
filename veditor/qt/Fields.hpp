#pragma once

// Widgets that show and edit one value of a reflected field (ve/scene/Reflection.hpp).

#include <ve/scene/Reflection.hpp>

#include <QDoubleSpinBox>
#include <QWidget>

#include <functional>
#include <string>
#include <vector>

namespace veditor {

/// What a field's widget asks of the program it is in.
class FieldHost {
public:
    virtual ~FieldHost() = default;
    /// The project's asset files with one of these extensions, sorted ("" = all). Empty until the folders were read.
    /// @param extensions ".png .jpg"
    virtual std::vector<std::string> assetsOf(const std::string& extensions) = 0;
    /// Whether goTo() leads somewhere for this kind of file ("" = no file yet: whether it does for any).
    virtual bool canGoTo(const std::string& path) const = 0;
    /// Shows an asset file where it is edited.
    /// @param from the widget that asked
    virtual void goTo(const std::string& path, const QWidget* from) = 0;
};

/// A number: type it, turn the wheel over it when it has the keyboard, or drag it sideways.
class NumberBox : public QDoubleSpinBox {
    Q_OBJECT
public:
    /// @param speed how much a pixel of dragging changes it
    /// @param whole only whole numbers
    explicit NumberBox(double speed, bool whole = false);

    std::function<void()> onChange; ///< The user changed it (again and again during a drag).
    std::function<void()> onDone;   ///< The change is finished: the mouse is up, Enter, the keyboard left.
    /// Whether it's being typed in or dragged: leave its value alone.
    bool busy() const;
    /// Shows a value without calling onChange.
    void show(double value);
    /// Shows what the number is in after it ("m", "°"; "" = nothing).
    void setUnit(const QString& unit);
    /// What a 0 is shown as ("Off", "Automatic"; "" = 0).
    void setZero(const QString& text);

protected:
    bool eventFilter(QObject* object, QEvent* event) override;
    bool event(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    QString textFromValue(double value) const override;
    double valueFromText(const QString& text) const override;
    QValidator::State validate(QString& text, int& at) const override;
    void stepBy(int steps) override;

private:
    QString numberIn(const QString& text) const; ///< Without the unit.

    double m_speed;
    QString m_unit, m_zero;
    bool m_pressed = false, m_dragging = false, m_changed = false;
    double m_from = 0.0;
    int m_startX = 0;
};

/// Shows and edits one field.
class FieldWidget : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    std::function<void(const ve::Json&)> onChange; ///< The user made it this (again and again during a drag).
    std::function<void()> onDone;                  ///< The change is finished: one undo step.
    /// The component or object it belongs to, for lists of names that depend on it (may be empty, or give null).
    std::function<const void*()> object;
    ve::FieldInfo field; ///< What it edits: its kind, range and names, for who works it without the mouse.
    /// Shows a value. Does nothing to a widget that is busy.
    /// @param mixed the selected objects have different ones (this is the active one's)
    void show(const ve::Json& value, bool mixed)
    {
        m_value = value;
        display(value, mixed);
    }
    /// The value show() got last.
    const ve::Json& value() const { return m_value; }
    /// Whether the user is in the middle of changing it.
    virtual bool busy() const { return false; }

protected:
    /// Does what show() says.
    virtual void display(const ve::Json& value, bool mixed) = 0;

private:
    ve::Json m_value;
};

/// The widget for a field's kind.
FieldWidget* makeFieldWidget(FieldHost& host, const ve::FieldInfo& field);
/// The one for a vec3 with X, Y and Z (a transform's position...).
/// @param speed how much a pixel of dragging changes a value
FieldWidget* makeVectorWidget(int size, float speed, float min = 0.0f, float max = 0.0f);

} // namespace veditor
