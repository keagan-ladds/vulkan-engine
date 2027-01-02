#include "EffectWindow.hpp"

#include "CodeBuild.hpp"
#include "EffectPanels.hpp"
#include "Picker.hpp"
#include "Settings.hpp"
#include "Theme.hpp"
#include "Viewport.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Input.hpp>
#include <ve/core/Log.hpp>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QThread>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace veditor {

namespace fs = std::filesystem;
using ve::DataAssets;
using ve::Json;

namespace {

constexpr const char* kExtension = ".effect";

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

QString layoutFile() { return QString::fromStdString((settingsFolder() / "effect-editor.ini").string()); }

QString nameOf(const std::string& path) { return QString::fromStdString(fs::path(path).stem().string()); }

} // namespace

/// The names of the project's files, read by a worker.
struct EffectWindow::Files {
    std::vector<std::string> paths;
};

EffectWindow::EffectWindow(ve::Engine& engine, ve::GameProject project, Viewport* viewport, OneWindow& claim)
    : m_engine(engine), m_project(std::move(project)), m_claim(claim), m_session(engine), m_stage(engine), m_code(std::make_unique<ve::GameCode>(engine, true))
{
    setWindowIcon(icon("light", colors::kWarning));
    m_code->onFault = [this](const ve::Fault& fault, const std::string&) { showStatus("Game code: " + fault.summary()); };

    QWidget* view = QWidget::createWindowContainer(viewport);
    view->setMinimumSize(240, 160);
    view->setFocusPolicy(Qt::StrongFocus);
    auto* top = new QWidget;
    auto* layout = new QVBoxLayout(top);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(stageBar());
    layout->addWidget(view, 1);
    m_timeline = makeEffectTimeline(*this);
    m_values = makeEffectValues(*this);
    m_below = new QSplitter(Qt::Vertical);
    m_below->addWidget(top);
    m_below->addWidget(m_timeline);
    m_side = new QSplitter(Qt::Horizontal);
    m_side->addWidget(m_below);
    m_side->addWidget(m_values);
    for (QSplitter* s : {m_below, m_side}) {
        s->setChildrenCollapsible(false);
        s->setStretchFactor(0, 1);
        s->setStretchFactor(1, 0);
    }
    setCentralWidget(m_side);

    m_message = new QLabel;
    m_speed = new QLabel;
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(m_message, 1);
    statusBar()->addPermanentWidget(m_speed);
    addMenus();
    m_stage.build();
    if (auto* tracks = m_timeline->findChild<QWidget*>("effectTracks")) tracks->setFocus(); // (Space plays and holds)

    every(0.1, [this] { refresh(); });
    every(0.2, [this] {
        const auto wish = m_claim.take();
        if (!wish) return;
        if (!wish->empty()) open(*wish);
        setWindowState(windowState() & ~Qt::WindowMinimized);
        raise();
        activateWindow();
    });
    every(1.0, [this] { updateCode(); });
    every(0.25, [this] { updateAssets(); });
    m_countedFrom = now();
}

EffectWindow::~EffectWindow() { m_scanJob.cancel(); }

QWidget* EffectWindow::stageBar()
{
    auto* holder = new QWidget;
    auto* bar = new QHBoxLayout(holder);
    bar->setContentsMargins(8, 6, 8, 6);
    bar->setSpacing(4);
    m_light = new QComboBox;
    m_light->setObjectName("stageLight");
    m_light->addItems({"Day", "Evening", "Night"}); // (EffectStage::Light)
    m_light->setToolTip("Lighting of the preview. It doesn't affect the game.");
    connect(m_light, &QComboBox::currentIndexChanged, this, [this](int i) { m_stage.setLight(EffectStage::Light(i)); });
    auto* lightLabel = new QLabel("Light");
    lightLabel->setObjectName("dim");
    bar->addWidget(lightLabel);
    bar->addWidget(m_light);
    bar->addSpacing(12);
    const auto button = [&](const char* name, const char* text, const char* tip, bool checkable) {
        auto* b = new QToolButton;
        b->setObjectName(name);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(checkable);
        bar->addWidget(b);
        return b;
    };
    m_ground = button("stageGround", "Ground", "Shows a floor with a line every meter.", true);
    m_wall = button("stageWall", "Wall", "Shows a wall behind the effect, to test collisions.", true);
    m_water = button("stageWater", "Water", "Shows water under the effect, to test splashes.", true);
    connect(m_ground, &QToolButton::clicked, this, [this](bool on) { m_stage.setGround(on); });
    connect(m_wall, &QToolButton::clicked, this, [this](bool on) { m_stage.setWall(on); });
    connect(m_water, &QToolButton::clicked, this, [this](bool on) { m_stage.setWater(on); });
    bar->addStretch(1);
    connect(button("stageView", "Reset view", "Resets the camera (F).\nDrag to orbit, drag with the middle button to pan, scroll to zoom.", false), &QToolButton::clicked, this, [this] { m_stage.resetView(); });
    return holder;
}

void EffectWindow::addMenus()
{
    const auto add = [this](QMenu* menu, const char* id, const char* text, const QKeySequence& key, std::function<void()> run) {
        QAction* a = menu->addAction(text, this, [this, run = std::move(run)] {
            run();
            refresh();
        });
        a->setObjectName(id);
        a->setShortcut(key);
        a->setShortcutContext(Qt::ApplicationShortcut);
        addAction(a);
        return a;
    };
    QMenu* file = menuBar()->addMenu("File");
    add(file, "effect.new", "New effect...", QKeySequence::New, [this] { makeAsked(false); });
    add(file, "effect.open", "Open effect...", QKeySequence::Open, [this] { openAsked(); });
    file->addSeparator();
    m_saveAction = add(file, "effect.save", "Save", QKeySequence::Save, [this] { save(); });
    m_needFile.push_back(add(file, "effect.copy", "Save a copy as...", QKeySequence("Ctrl+Shift+S"), [this] { makeAsked(true); }));
    m_revertAction = add(file, "effect.revert", "Revert to saved", {}, [this] { DataAssets::revert(m_session.document.path()); });
    file->addSeparator();
    add(file, "effect.exit", "Exit", {}, [this] { close(); });
    QMenu* edit = menuBar()->addMenu("Edit");
    m_undoAction = add(edit, "effect.undo", "Undo", QKeySequence::Undo, [this] { m_session.document.undo(); });
    m_redoAction = add(edit, "effect.redo", "Redo", QKeySequence("Ctrl+Y"), [this] { m_session.document.redo(); });
}

// -----------------------------------------------------------------------------
// Files
// -----------------------------------------------------------------------------

void EffectWindow::open(const std::string& path)
{
    if (path == m_session.document.path()) return;
    if (!path.ends_with(kExtension) || !DataAssets::exists(path)) return showStatus("Effect not found: " + path);
    m_session.open(path);
    refresh();
}

bool EffectWindow::create(const std::string& path, const Json& content)
{
    Json all = content;
    if (all.is_null()) {
        all = Json::object();
        const ve::TypeInfo* type = ve::TypeRegistry::get().ofAsset(kExtension);
        const auto made = type && type->make ? type->make() : nullptr;
        if (made)
            for (const ve::FieldInfo& f : type->fields) all[f.name] = f.get(made.get());
    }
    if (DataAssets::exists(path) || !DataAssets::create(path, all)) {
        showStatus("Can't create " + path);
        return false;
    }
    m_scanned = -1e9; // (list it)
    open(path);
    return true;
}

bool EffectWindow::save()
{
    const std::string& path = m_session.document.path();
    if (path.empty()) return false;
    m_session.document.finish();
    const bool ok = DataAssets::save(path);
    showStatus(ok ? "Saved " + path : "Can't save " + path);
    return ok;
}

void EffectWindow::openAsked()
{
    if (const auto path = pickAsset(this, *this, "Open effect", kExtension, m_session.document.path())) open(*path);
}

void EffectWindow::makeAsked(bool copy)
{
    const std::string& from = m_session.document.path();
    const std::string suggested = copy ? from.substr(0, from.size() - std::string(kExtension).size()) + "_2" + kExtension : std::string("effects/new_effect") + kExtension;
    const std::string path = askAssetFile(this, m_project.assets(), copy ? "Save a copy as" : "New effect", suggested, {}, kExtension);
    if (!path.empty()) create(path, copy ? *DataAssets::get(from) : Json(nullptr));
}

/// @return false to stay open
bool EffectWindow::askUnsaved()
{
    QStringList names;
    std::vector<std::string> paths;
    for (const std::string& p : DataAssets::cachedPaths())
        if (DataAssets::dirty(p)) {
            paths.push_back(p);
            names << nameOf(p);
        }
    if (paths.empty()) return true;
    const auto answer = QMessageBox::question(this, "Unsaved changes", "Save the changes to " + names.join(", ") + "?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Discard) return true;
    if (answer != QMessageBox::Save) return false;
    for (const std::string& p : paths)
        if (!DataAssets::save(p)) {
            showStatus("Can't save " + p);
            return false;
        }
    return true;
}

std::vector<std::string> EffectWindow::assetsOf(const std::string& extensions)
{
    m_filesWanted = true;
    const QStringList wanted = QString::fromStdString(extensions).split(' ', Qt::SkipEmptyParts);
    std::vector<std::string> out;
    for (const std::string& p : m_files) {
        const QString extension = QString::fromStdString(p.substr(std::min(p.rfind('.'), p.size()))).toLower();
        if (wanted.isEmpty() || wanted.contains(extension)) out.push_back(p);
    }
    return out;
}

void EffectWindow::updateAssets()
{
    if (m_scan) {
        if (!m_scanJob.done()) return;
        m_files = std::move(m_scan->paths);
        m_scan.reset();
        return;
    }
    if (!m_filesWanted || now() - m_scanned < 5.0) return;
    m_filesWanted = false;
    m_scanned = now();
    m_scan = std::make_shared<Files>();
    m_scanJob = ve::jobs::submit(
        [root = m_project.assets(), out = m_scan](const std::atomic<bool>& cancelled) {
            std::error_code ec;
            for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (cancelled) return;
                const std::string name = it->path().filename().string();
                std::error_code other;
                if (it->is_directory(other)) {
                    if (name[0] == '.') it.disable_recursion_pending();
                } else if (name[0] != '.') {
                    out->paths.push_back(it->path().lexically_relative(root).generic_string());
                }
            }
            std::sort(out->paths.begin(), out->paths.end());
        },
        ve::jobs::Lane::Background);
}

bool EffectWindow::canGoTo(const std::string& path) const { return path.ends_with(kExtension); }

void EffectWindow::goTo(const std::string& path, const QWidget*) { open(path); }

// -----------------------------------------------------------------------------
// The project's code: its own kinds of layers and modules. The editor builds it;
// here the newest build is used, also one made while this is open.
// -----------------------------------------------------------------------------

void EffectWindow::updateCode()
{
    if (!m_loading.empty()) return;
    const fs::path newest = newestModule(m_project);
    std::error_code ec;
    m_codeMissing = newest.empty() && fs::exists(m_project.code(), ec) && !fs::is_empty(m_project.code(), ec);
    if (newest.empty() || newest == m_module) return;
    m_loading = newest;
    m_engine.betweenFrames([this] {
        m_module = std::exchange(m_loading, {});
        m_session.release(); // (its layers may be of the old code)
        if (!m_code->load(m_module, false)) showStatus("The project's code can't be loaded: " + m_code->error());
        m_stage.build(); // (loading code empties the scene)
    });
}

// -----------------------------------------------------------------------------
// The window
// -----------------------------------------------------------------------------

void EffectWindow::showStatus(const std::string& text)
{
    m_message->setText(QString::fromStdString(text));
    m_messageUntil = now() + 6.0;
}

void EffectWindow::refresh()
{
    const std::string& path = m_session.document.path();
    const bool open = !path.empty(), changed = open && DataAssets::dirty(path);
    setWindowTitle((open ? nameOf(path) + (changed ? "*" : "") + " - " : QString()) + QString::fromStdString(m_project.name) + " - Effect editor");
    for (QAction* a : m_needFile) a->setEnabled(open);
    m_saveAction->setEnabled(changed);
    m_revertAction->setEnabled(changed);
    m_undoAction->setEnabled(m_session.document.canUndo());
    m_redoAction->setEnabled(m_session.document.canRedo());
    m_ground->setChecked(m_stage.ground());
    m_wall->setChecked(m_stage.wall());
    m_water->setChecked(m_stage.water());
    if (now() > m_messageUntil) m_message->setText(m_codeMissing ? "The project's code isn't built, so its custom layers don't play. Open the project in the main editor once to build it." : "");
}

bool EffectWindow::frame()
{
    // (A dialog opened by a frame runs an event loop in it: no frame inside that.)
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
    m_stage.update();
    const ve::Input& in = m_engine.input();
    if (in.keyPressed(ve::Key::Space)) m_session.toggle();
    if (in.keyPressed(ve::Key::F)) m_stage.resetView();
    m_session.frame();
    const double time = now();
    // (While a dialog or a menu is open the panels wait: it may belong to a widget they would make again.)
    const bool open = QApplication::activeModalWidget() || QApplication::activePopupWidget();
    for (size_t i = 0; !open && i < m_updates.size(); ++i) {
        if (time - m_updates[i].last < m_updates[i].seconds) continue;
        m_updates[i].last = time;
        m_updates[i].run();
    }
    ++m_frames;
    if (time - m_countedFrom > 0.5) {
        m_speed->setText(QString("%1 fps").arg(int(m_frames / (time - m_countedFrom) + 0.5)));
        m_frames = 0;
        m_countedFrom = time;
    }
    return true;
}

void EffectWindow::release()
{
    m_updates.clear();
    m_scanJob.cancel();
    m_session.release();
    m_code.reset();
}

void EffectWindow::restoreLayout()
{
    resize(1500, 920);
    m_side->setSizes({1100, 400});
    m_below->setSizes({600, 260});
    const QSettings saved(layoutFile(), QSettings::IniFormat);
    restoreGeometry(saved.value("window").toByteArray());
    m_side->restoreState(saved.value("side").toByteArray());
    m_below->restoreState(saved.value("below").toByteArray());
    m_light->setCurrentIndex(std::clamp(saved.value("light").toInt(), 0, 2));
    m_stage.setWater(saved.value("water", false).toBool());
    m_stage.setWall(saved.value("wall", false).toBool());
    m_stage.setGround(saved.value("ground", true).toBool());
}

void EffectWindow::saveLayout()
{
    QSettings saved(layoutFile(), QSettings::IniFormat);
    saved.setValue("window", saveGeometry());
    saved.setValue("side", m_side->saveState());
    saved.setValue("below", m_below->saveState());
    saved.setValue("light", int(m_stage.light()));
    saved.setValue("water", m_stage.water());
    saved.setValue("wall", m_stage.wall());
    saved.setValue("ground", m_stage.ground());
}

void EffectWindow::closeEvent(QCloseEvent* event)
{
    if (m_ending) return event->accept();
    event->ignore(); // (the engine's loop ends the program)
    if (askUnsaved()) m_engine.quit();
}

} // namespace veditor
