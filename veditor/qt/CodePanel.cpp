// The Code panel: how the build is, what is wrong (a double-click opens the
// line in VS Code), and what the build, the game and the packaging printed.
// It comes forward by itself when something new goes wrong.

#include "Session.hpp"
#include "Shell.hpp"
#include "Theme.hpp"

#include <QAction>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace veditor {

namespace {

/// A program's output while it grows: follows the end unless the user scrolled away from it.
class Log : public QPlainTextEdit {
public:
    Log()
    {
        setObjectName("log");
        setReadOnly(true);
        setLineWrapMode(QPlainTextEdit::NoWrap);
        setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    }
    void show(const std::string& all)
    {
        if (all == m_shown) return;
        const bool grown = !m_shown.empty() && all.size() > m_shown.size() && all.compare(0, m_shown.size(), m_shown) == 0;
        const bool atEnd = verticalScrollBar()->value() >= verticalScrollBar()->maximum() - 2;
        if (grown) {
            QTextCursor end(document());
            end.movePosition(QTextCursor::End);
            end.insertText(QString::fromUtf8(all.data() + m_shown.size(), qsizetype(all.size() - m_shown.size())));
        } else {
            setPlainText(QString::fromStdString(all));
        }
        m_shown = all;
        if (atEnd) verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }

private:
    std::string m_shown;
};

/// The list of problems, which says so when there are none.
class ProblemList : public QTreeWidget {
protected:
    void paintEvent(QPaintEvent* event) override
    {
        QTreeWidget::paintEvent(event);
        if (topLevelItemCount() > 0) return;
        QPainter p(viewport());
        p.setPen(colors::kDim);
        p.drawText(viewport()->rect().adjusted(8, 10, -8, -8), Qt::AlignHCenter | Qt::AlignTop, "No problems");
    }
};

class CodePanel : public QWidget {
public:
    explicit CodePanel(Shell& shell) : m_shell(shell), m_session(shell.session())
    {
        m_state = new QLabel;
        m_state->setObjectName("codeState");
        m_state->setWordWrap(true);
        m_load = new QPushButton("Load anyway");
        m_load->setToolTip("Loads the game's code again, although the editor closed unexpectedly while loading it last time.");
        m_new = new QPushButton("New component...");
        m_new->setObjectName("codeNew");
        m_new->setToolTip("Creates a C++ component in the project's code folder and opens it.");
        m_new->hide();
        m_build = new QPushButton("Rebuild");
        m_build->setToolTip("Compiles the game's code and loads it. This also happens whenever a source file is saved.");
        auto* top = new QHBoxLayout;
        top->setContentsMargins(10, 6, 8, 2);
        top->addWidget(m_state, 1);
        top->addWidget(m_load);
        top->addWidget(m_new);
        top->addWidget(m_build);

        m_list = new ProblemList;
        m_list->setObjectName("problems");
        m_list->setColumnCount(2);
        m_list->setHeaderLabels({"Problem", "Location"});
        m_list->header()->setStretchLastSection(false);
        m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        m_tabs = new QTabWidget;
        m_tabs->setDocumentMode(true);
        m_tabs->tabBar()->setDrawBase(false);
        m_tabs->addTab(m_list, "Problems");
        m_tabs->addTab(m_buildLog = new Log, "Build output");
        m_tabs->addTab(m_gameLog = new Log, "Game output");
        m_tabs->addTab(m_packageLog = new Log, "Package output");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addLayout(top);
        layout->addWidget(m_tabs, 1);

        connect(m_load, &QPushButton::clicked, this, [this] { m_session.loadAnyway(); });
        connect(m_new, &QPushButton::clicked, this, [this] {
            if (QAction* create = m_shell.action("code.new")) create->trigger();
        }, Qt::QueuedConnection); // (it opens a dialog)
        connect(m_build, &QPushButton::clicked, this, [this] { m_session.rebuildCode(); });
        connect(m_list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) { // (Enter, or a double-click)
            if (item->parent()) item = item->parent();
            const size_t row = size_t(m_list->indexOfTopLevelItem(item));
            if (row < m_shown.size() && !m_shown[row].file.empty()) openSource(m_shown[row].file, m_shown[row].line);
        });
        shell.every(0.25, this, [this] { refresh(); });
    }

private:
    void refresh()
    {
        if (m_session.takeCodeNotice()) {
            m_tabs->setCurrentIndex(0);
            m_shell.showPanel("code");
        }
        const std::vector<Problem> now = m_session.problems();
        if (now != m_shown) list(now);
        if (!isVisible()) return;
        using State = CodeBuild::State;
        const State state = m_session.build().state();
        QString text = QString::fromStdString(m_session.codeState());
        if (m_session.safeStart()) text += "  Not loaded, because the editor closed unexpectedly while loading it. Fix the code, or load it anyway.";
        m_state->setText(text);
        const QColor color = m_session.safeStart() || state == State::Building ? colors::kWarning : state == State::Failed ? colors::kError : state == State::Ready ? colors::kGood : colors::kDim;
        m_state->setStyleSheet("color: " + color.name());
        m_load->setVisible(m_session.safeStart());
        m_new->setVisible(state == State::NoCode);
        m_build->setEnabled(state != State::NoCode && state != State::Unsupported && state != State::Building);
        m_buildLog->show(m_session.build().output());
        m_gameLog->show(m_session.game().log());
        m_packageLog->show(m_session.package().output());
    }

    void list(const std::vector<Problem>& now)
    {
        m_shown = now;
        m_list->clear();
        for (const Problem& p : now) {
            auto* item = new QTreeWidgetItem(m_list, {QString::fromStdString(p.text), QString::fromStdString(p.where)});
            item->setForeground(0, p.error ? colors::kError : colors::kWarning);
            item->setForeground(1, colors::kDim);
            item->setToolTip(0, QString::fromStdString(p.text) + (p.file.empty() ? QString() : "\n" + QString::fromStdWString(p.file.wstring()) + "\nDouble-click to open it."));
            for (const std::string& more : p.details) (new QTreeWidgetItem(item, {QString::fromStdString(more)}))->setForeground(0, colors::kDim);
            item->setExpanded(true);
        }
        m_tabs->setTabText(0, now.empty() ? QString("Problems") : QString("Problems (%1)").arg(now.size()));
    }

    Shell& m_shell;
    Session& m_session;
    QLabel* m_state;
    QPushButton *m_load, *m_new, *m_build;
    QTabWidget* m_tabs;
    QTreeWidget* m_list;
    Log *m_buildLog, *m_gameLog, *m_packageLog;
    std::vector<Problem> m_shown;
};

} // namespace

void addCode(Shell& shell)
{
    shell.addPanel({.id = "code", .title = "Code", .area = Area::Bottom, .make = [](Shell& s) { return new CodePanel(s); }});
}

} // namespace veditor
