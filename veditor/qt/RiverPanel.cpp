// The selected river's heights from its source to its mouth: a window of its
// own, opened from the Tools panel. What it shows is ve::RiverProfile's.

#include "QtCanvas.hpp"
#include "Shell.hpp"

#include <ve/editor/Editor.hpp>
#include <ve/editor/RiverProfile.hpp>
#include <ve/world/WaterBody.hpp>

#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QVBoxLayout>

namespace veditor {

namespace {

class Plot : public QWidget {
public:
    explicit Plot(ve::Editor& editor) : m_editor(editor), profile(editor)
    {
        setObjectName("riverPlot");
        setMouseTracking(true);
        setMinimumSize(240, 120);
    }

    ve::River* river() const { return m_editor.selection().size() == 1 ? dynamic_cast<ve::River*>(m_editor.selected()) : nullptr; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        ve::River* r = river();
        if (!r || !profile.problem().empty()) return;
        QPainter painter(this);
        QtCanvas canvas(painter);
        profile.place({0.0f, 0.0f}, {float(width()), float(height())});
        profile.paint(*r, canvas);
    }
    void mousePressEvent(QMouseEvent* e) override { mouse(e, true, false); }
    void mouseDoubleClickEvent(QMouseEvent* e) override { mouse(e, true, true); }
    void mouseReleaseEvent(QMouseEvent* e) override { mouse(e, false, false); }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        mouse(e, false, false);
        QToolTip::showText(e->globalPosition().toPoint(), QString::fromStdString(profile.tip()), this);
    }
    void leaveEvent(QEvent*) override
    {
        if (ve::River* r = river(); r && !profile.dragging()) profile.mouse(*r, {.at = {-1.0f, -1.0f}});
    }

private:
    void mouse(QMouseEvent* e, bool pressed, bool twice)
    {
        ve::River* r = river();
        if (!r || !profile.update(*r)) return;
        const bool left = e->button() == Qt::LeftButton;
        profile.mouse(*r, {.at = {float(e->position().x()), float(e->position().y())}, .over = rect().contains(e->position().toPoint()), .pressed = pressed && left,
                           .down = (e->buttons() & Qt::LeftButton) != 0, .doubleClicked = twice && left});
        update();
    }

    ve::Editor& m_editor;

public:
    ve::RiverProfile profile;
};

class RiverPanel : public QWidget {
public:
    explicit RiverPanel(Shell& shell)
    {
        auto* layout = new QVBoxLayout(this);
        m_title = new QLabel;
        m_plot = new Plot(shell.editor());
        m_notes = new QLabel;
        m_notes->setObjectName("notice");
        m_notes->setWordWrap(true);
        auto* help = new QLabel(ve::RiverProfile::help());
        help->setObjectName("dim");
        help->setWordWrap(true);
        layout->addWidget(m_title);
        layout->addWidget(m_plot, 1);
        layout->addWidget(m_notes);
        layout->addWidget(help);
        shell.every(0.05, this, [this, &shell] {
            if (shell.panelVisible("river")) refresh();
        });
    }

private:
    void refresh()
    {
        ve::River* river = m_plot->river();
        const bool shown = river && m_plot->profile.update(*river);
        m_title->setText(!river ? "Select a river to see its profile." : shown ? QString::fromStdString(river->name()) : QString::fromStdString(m_plot->profile.problem()));
        QStringList notes;
        if (shown)
            for (const std::string& w : m_plot->profile.warnings()) notes << QString::fromStdString(w);
        m_notes->setText(notes.join("\n"));
        m_notes->setVisible(!notes.isEmpty());
        m_plot->update();
    }

    QLabel *m_title, *m_notes;
    Plot* m_plot;
};

} // namespace

void addRiverProfile(Shell& shell)
{
    shell.addPanel({.id = "river", .title = "River profile", .area = Area::Window, .make = [](Shell& s) { return new RiverPanel(s); }, .size = {860, 420}});
}

} // namespace veditor
