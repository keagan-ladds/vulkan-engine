#include "Shell.hpp"

#include "Session.hpp"
#include "Settings.hpp"
#include "Theme.hpp"
#include "Viewport.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Window.hpp>
#include <ve/editor/Editor.hpp>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <FloatingDockContainer.h>
#include <IconProvider.h>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QStatusBar>
#include <QThread>
#include <QToolBar>

#include <chrono>

namespace veditor {

namespace {

constexpr int kLayoutVersion = 3; // (another number: saved layouts are left alone, everyone starts with the default)

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

QString layoutFile() { return QString::fromStdString((settingsFolder() / "layout.ini").string()); }

} // namespace

Shell::Shell(ve::Engine& engine, Session& session, Viewport* viewport) : m_engine(engine), m_session(session), m_viewport(viewport)
{
    setWindowIcon(icon("cube", colors::kPrefab));
    m_toolbar = addToolBar("Tools");
    m_toolbar->setObjectName("toolbar");
    m_toolbar->setMovable(false);
    m_toolbar->setIconSize({18, 18});

    using ads::CDockManager;
    CDockManager::setConfigFlags(CDockManager::DefaultNonOpaqueConfig); // (a preview while dragging: the engine's window stays put)
    CDockManager::setConfigFlag(CDockManager::OpaqueSplitterResize, true);
    CDockManager::setConfigFlag(CDockManager::DragPreviewIsDynamic, true);
    CDockManager::setConfigFlag(CDockManager::DockAreaHasUndockButton, false);
    CDockManager::setConfigFlag(CDockManager::DockAreaHasTabsMenuButton, false);
    CDockManager::setConfigFlag(CDockManager::DockAreaHasCloseButton, false);
    CDockManager::setConfigFlag(CDockManager::AlwaysShowTabs, true);
    CDockManager::setConfigFlag(CDockManager::FloatingContainerHasWidgetTitle, true);
    CDockManager::setAutoHideConfigFlags(CDockManager::DefaultAutoHideConfig);
    CDockManager::iconProvider().registerCustomIcon(ads::TabCloseIcon, icon("close", colors::kDim));
    CDockManager::iconProvider().registerCustomIcon(ads::DockAreaCloseIcon, icon("close", colors::kDim));
    CDockManager::iconProvider().registerCustomIcon(ads::AutoHideIcon, icon("pin", colors::kDim));
    m_docks = new CDockManager(this);
    m_docks->setStyleSheet(dockStyle());

    m_message = new QLabel;
    m_activity = new QLabel;
    m_scene = new QLabel;
    m_speed = new QLabel;
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(m_message, 1);
    statusBar()->addPermanentWidget(m_activity);
    statusBar()->addPermanentWidget(m_scene);
    statusBar()->addPermanentWidget(m_speed);
    for (const char* name : {"File", "Edit", "Create", "Transform", "Assets", "Scene", "Code", "Game", "View", "Window", "Help"}) menuFor(name);

    m_viewport->onTitle = [this](const std::string& title) { setWindowTitle(QString::fromStdString(title)); };
    addPanel({.id = "scene", .title = "Scene", .area = Area::Center,
              .make = [this](Shell&) {
                  QWidget* holder = QWidget::createWindowContainer(m_viewport);
                  holder->setMinimumSize(160, 120);
                  holder->setFocusPolicy(Qt::StrongFocus);
                  holder->setAcceptDrops(true); // (it passes them on: Viewport::onDrag)
                  return holder;
              },
              .closable = false});

    every(0.15, this, [this] { refreshCommands(); });
    m_countedFrom = now();
}

Shell::~Shell() = default;

ve::Editor& Shell::editor() { return *ve::Editor::of(m_engine); }

ads::CDockWidget* Shell::dock(const QString& id) const { return m_docks->findDockWidget(id); }

void Shell::addToWindowMenu(QAction* action)
{
    QMenu* menu = menuFor("Window");
    const QList<QAction*> all = menu->actions();
    const qsizetype reset = all.indexOf(m_actions.value("window.reset"));
    menu->insertAction(reset > 0 ? all[reset - 1] : nullptr, action); // (over the line before "Reset layout")
}

void Shell::addPanel(Panel panel)
{
    auto* widget = new ads::CDockWidget(m_docks, panel.title);
    widget->setObjectName(panel.id);
    QWidget* content = panel.make(*this);
    widget->setWidget(content, ads::CDockWidget::ForceNoScrollArea);
    // (At the sides, a column of names and fields has to fit: narrower, its right half would be cut off.)
    const bool column = panel.area == Area::Left || panel.area == Area::LeftBottom || panel.area == Area::Right;
    if (column) content->setMinimumSize(290, 100);
    widget->setMinimumSizeHintMode(column ? ads::CDockWidget::MinimumSizeHintFromContentMinimumSize : ads::CDockWidget::MinimumSizeHintFromContent);
    if (!panel.closable) widget->setFeature(ads::CDockWidget::DockWidgetClosable, false);
    if (panel.area == Area::Window) {
        m_docks->addDockWidgetFloating(widget)->resize(panel.size);
        widget->toggleView(false);
        addToWindowMenu(widget->toggleViewAction());
        m_panels.push_back(std::move(panel));
        return;
    }
    // Next to a panel that is there already, else at that side of the window.
    ads::CDockAreaWidget* beside = nullptr;
    for (const Panel& other : m_panels)
        if (other.area == panel.area) beside = dock(other.id)->dockAreaWidget();
    const auto side = panel.area == Area::Left ? ads::LeftDockWidgetArea : panel.area == Area::Right ? ads::RightDockWidgetArea : panel.area == Area::Bottom ? ads::BottomDockWidgetArea : ads::CenterDockWidgetArea;
    if (!beside && panel.area == Area::LeftBottom) {
        for (const Panel& other : m_panels)
            if (other.area == Area::Left) beside = dock(other.id)->dockAreaWidget();
        m_docks->addDockWidget(beside ? ads::BottomDockWidgetArea : ads::LeftDockWidgetArea, widget, beside);
    } else if (beside) m_docks->addDockWidget(ads::CenterDockWidgetArea, widget, beside);
    else m_docks->addDockWidget(side, widget);
    addToWindowMenu(widget->toggleViewAction());
    if (!panel.closable) widget->toggleViewAction()->setVisible(false);
    m_panels.push_back(std::move(panel));
}

QWidget* Shell::openPopup()
{
    if (QWidget* popup = QApplication::activePopupWidget()) return popup;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (w->windowType() == Qt::Popup && w->isVisible() && w->testAttribute(Qt::WA_DontShowOnScreen)) return w;
    return nullptr;
}

void Shell::togglePanel(const QString& id)
{
    ads::CDockWidget* widget = dock(id);
    if (!widget) return;
    if (panelVisible(id) && widget->features().testFlag(ads::CDockWidget::DockWidgetClosable)) widget->toggleView(false);
    else showPanel(id);
}

void Shell::showEditorOf(const std::string& path)
{
    for (const auto& [extension, open] : m_openers)
        if (path.ends_with(extension)) return open(path);
    showPanel("asset");
}

std::vector<std::string> Shell::assetsOf(const std::string& extensions) { return editor().listAssets(extensions); }
bool Shell::canGoTo(const std::string&) const { return true; }
void Shell::goTo(const std::string& path, const QWidget* from) { goToAsset(*this, path, from); }

const OwnCommand* Shell::ownCommand(const QString& id) const
{
    const QWidget* keyboard = QApplication::focusWidget();
    if (!keyboard && testAttribute(Qt::WA_DontShowOnScreen)) keyboard = focusWidget(); // (headless: the window never has the keyboard)
    for (const QWidget* w = keyboard; w; w = w->parentWidget())
        for (const Panel& p : m_panels)
            if (!p.commands.empty() && w == panel(p.id))
                for (const OwnCommand& c : p.commands)
                    if (c.id == id) return &c;
    return nullptr;
}

QMenu* Shell::menuFor(const QString& path)
{
    if (const auto it = m_menus.constFind(path); it != m_menus.constEnd()) return *it;
    const qsizetype slash = path.lastIndexOf('/');
    QMenu* menu = slash < 0 ? menuBar()->addMenu(path) : menuFor(path.left(slash))->addMenu(path.mid(slash + 1));
    menu->setToolTipsVisible(true);
    connect(menu, &QMenu::aboutToShow, this, [this] { refreshCommands(); });
    return m_menus[path] = menu;
}

void Shell::addCommand(Command command)
{
    if (command.separator && !command.menu.isEmpty()) menuFor(command.menu)->addSeparator();
    if (command.fill) {
        QMenu* menu = menuFor(command.menu + "/" + command.text);
        connect(menu, &QMenu::aboutToShow, this, [menu, fill = command.fill] {
            menu->clear();
            fill(*menu);
            if (menu->isEmpty()) menu->addAction("(none)")->setEnabled(false);
        });
        m_commands.push_back(std::move(command));
        return;
    }
    auto* action = new QAction(command.text, this);
    action->setObjectName(command.id);
    action->setShortcut(command.shortcut);
    action->setShortcutContext(Qt::ApplicationShortcut); // (also from a panel that is a window of its own)
    action->setCheckable(bool(command.checked));
    QString tip = command.tip.isEmpty() ? command.text : command.tip;
    if (!command.icon.isEmpty() && !command.shortcut.isEmpty()) tip += "  (" + command.shortcut.toString(QKeySequence::NativeText) + ")";
    action->setToolTip(tip);
    connect(action, &QAction::triggered, this, [this, id = command.id, run = command.run] {
        if (const OwnCommand* own = ownCommand(id)) own->run();
        else run();
        refreshCommands();
    });
    addAction(action);
    if (!command.menu.isEmpty()) menuFor(command.menu)->addAction(action);
    if (!command.icon.isEmpty()) {
        action->setIcon(icon(command.icon));
        action->setIconVisibleInMenu(false);
        if (command.separator) m_toolbar->addSeparator();
        m_toolbar->addAction(action);
    }
    m_actions[command.id] = action;
    m_commands.push_back(std::move(command));
}

void Shell::refreshCommands()
{
    for (const Command& c : m_commands) {
        if (c.fill) continue;
        QAction* action = m_actions.value(c.id);
        if (const OwnCommand* own = ownCommand(c.id)) {
            action->setEnabled(!own->enabled || own->enabled());
            action->setText(c.text);
            continue;
        }
        action->setEnabled(!c.enabled || c.enabled());
        if (c.checked) action->setChecked(c.checked());
        if (c.label) action->setText(c.label());
    }
    if (QAction* play = m_actions.value("game.play"); play && play->isChecked() != m_playing) {
        m_playing = play->isChecked();
        play->setIcon(m_playing ? icon("stop", colors::kError) : icon("play"));
    }
    const Activity activity = m_session.activity();
    m_activity->setText(QString::fromStdString(activity.text));
    m_activity->setStyleSheet("color: " + (activity.kind == Activity::Kind::Failed ? colors::kError : activity.kind == Activity::Kind::Playing ? colors::kGood : colors::kWarning).name());
    const size_t count = editor().selection().size();
    m_message->setText(QString::fromStdString(editor().status()));
    const std::string& path = editor().scenePath();
    m_scene->setText(QString::fromStdString(path.empty() ? "New scene" : path) + (editor().unsavedChanges() ? "*" : "") + (count > 1 ? QString("   %1 selected").arg(count) : QString()));
}

void Shell::every(double seconds, QObject* owner, std::function<void()> update)
{
    m_updates.push_back({seconds, 0.0, owner, std::make_shared<std::function<void()>>(std::move(update))});
    if (owner == this) return;
    connect(owner, &QObject::destroyed, this, [this, owner] {
        std::erase_if(m_updates, [&](const Update& u) { return u.owner == owner; });
    });
}

bool Shell::frame()
{
    // (A dialog opened by the engine's frame runs an event loop in it: no frame inside that.)
    if (m_inFrame) {
        QThread::msleep(5);
        return true;
    }
    m_inFrame = true;
    const bool more = m_engine.step();
    m_inFrame = false;
    if (!more) {
        m_ending = true;
        return false;
    }
    const double time = now();
    // (While a dialog or a menu is open the panels wait: it may belong to a widget they would make again.)
    const bool open = QApplication::activeModalWidget() || openPopup();
    for (size_t i = 0; !open && i < m_updates.size(); ++i) {
        if (time - m_updates[i].last < m_updates[i].seconds) continue;
        m_updates[i].last = time;
        const auto run = m_updates[i].run; // (it may add or remove some; not a copy of the function: it can remember things)
        (*run)();
    }
    ++m_frames;
    if (time - m_countedFrom > 0.5) {
        m_speed->setText(QString("%1 fps").arg(int(m_frames / (time - m_countedFrom) + 0.5)));
        m_frames = 0;
        m_countedFrom = time;
    }
    return true;
}

void Shell::closePanels()
{
    m_updates.clear();
    for (const Panel& p : m_panels) {
        ads::CDockWidget* d = p.id == "scene" ? nullptr : dock(p.id);
        if (!d) continue;
        m_docks->removeDockWidget(d);
        delete d;
    }
}

QWidget* Shell::panel(const QString& id) const
{
    const ads::CDockWidget* d = dock(id);
    return d ? d->widget() : nullptr;
}

void Shell::showPanel(const QString& id)
{
    if (ads::CDockWidget* d = dock(id)) {
        d->toggleView(true);
        d->raise();
    }
}

bool Shell::panelVisible(const QString& id) const
{
    const ads::CDockWidget* d = dock(id);
    return d && !d->isClosed() && d->isCurrentTab();
}

void Shell::floatPanel(const QString& id, bool floating)
{
    ads::CDockWidget* d = dock(id);
    if (!d || d->isFloating() == floating) return;
    if (floating) {
        const QSize size = d->size();
        d->setFloating();
        d->floatingDockContainer()->resize(size);
        return;
    }
    for (const Panel& p : m_panels)
        if (p.id == id) m_docks->addDockWidget(p.area == Area::Left || p.area == Area::LeftBottom ? ads::LeftDockWidgetArea : p.area == Area::Right ? ads::RightDockWidgetArea : p.area == Area::Bottom ? ads::BottomDockWidgetArea : ads::CenterDockWidgetArea, d);
}

bool Shell::panelFloating(const QString& id) const
{
    const ads::CDockWidget* d = dock(id);
    return d && d->isFloating();
}

void Shell::defaultSizes()
{
    // The view gets the room, the sides what they need.
    auto split = [this](const char* id, const QList<int>& sizes) {
        ads::CDockWidget* d = dock(id);
        if (d && m_docks->splitterSizes(d->dockAreaWidget()).size() == sizes.size()) m_docks->setSplitterSizes(d->dockAreaWidget(), sizes);
    };
    split("inspector", {330, 960, 390});
    split("hierarchy", {400, 540});
    showPanel("inspector"); // (in front of the asset editor)
    split("scene", {640, 290});
}

void Shell::restoreLayout()
{
    resize(1680, 980);
    defaultSizes();
    m_defaultLayout = m_docks->saveState(kLayoutVersion);
    if (ve::env::flag("VE_HEADLESS")) return; // (tests start from the same one)
    const QSettings saved(layoutFile(), QSettings::IniFormat);
    if (!restoreGeometry(saved.value("window").toByteArray())) setWindowState(Qt::WindowMaximized);
    m_docks->restoreState(saved.value("panels").toByteArray(), kLayoutVersion);
}

void Shell::resetLayout()
{
    m_docks->restoreState(m_defaultLayout, kLayoutVersion);
    defaultSizes(); // (the saved ones are from before the window was first laid out)
}

void Shell::saveLayout()
{
    if (ve::env::flag("VE_HEADLESS")) return;
    QSettings saved(layoutFile(), QSettings::IniFormat);
    saved.setValue("window", saveGeometry());
    saved.setValue("panels", m_docks->saveState(kLayoutVersion));
}

void Shell::closeEvent(QCloseEvent* event)
{
    if (m_ending) return event->accept();
    event->ignore(); // (the editor asks about unsaved changes first, then ends the loop)
    m_engine.window().requestClose();
}

} // namespace veditor
