#include "PanelTest.hpp"

#include "AssetDrag.hpp"
#include "Fields.hpp"
#include "Session.hpp"
#include "Shell.hpp"
#include "Viewport.hpp"

#include <ve/audio/Music.hpp>
#include <ve/audio/Ambience.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Window.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WorldStreamer.hpp>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDropEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QMenu>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QScrollArea>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>

namespace veditor {

namespace {

int g_result = 1;

class PanelTest : public QObject {
public:
    explicit PanelTest(Shell& shell) : QObject(&shell), m_shell(shell), m_editor(shell.editor())
    {
        // (Real seconds between the steps: the panels follow the scene a few times a second.)
        shell.every(0.5, this, [this] {
            if (!m_shell.engine().loading() && !m_editor.scenePath().empty()) step();
        });
    }

private:
    void check(const char* what, bool ok, const std::string& detail = {})
    {
        std::fprintf(stderr, "[veditor]   %s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
        m_failed |= !ok;
    }
    ve::GameObject* object(const char* name) { return m_shell.engine().scene().find(name); }
    QTreeWidget* tree() { return m_shell.panel("hierarchy")->findChild<QTreeWidget*>("hierarchyTree"); }
    QTreeWidgetItem* row(const char* name)
    {
        const auto found = tree()->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
        return found.isEmpty() ? nullptr : found.first();
    }
    template <class T>
    T* field(const char* name) { return m_shell.panel("inspector")->findChild<T*>(name); }

    void mouse(QWidget* to, QEvent::Type type, QPoint at, Qt::MouseButtons held)
    {
        QMouseEvent e(type, at, to->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held, Qt::NoModifier);
        QApplication::sendEvent(to, &e);
    }
    /// Repeats the step until `done`, for a minute at most.
    int m_phase = 0; // of a step that waits more than once
    bool waitFor(bool done)
    {
        if (done || ++m_tries > 120) {
            m_tries = 0;
            return false;
        }
        --m_step;
        return true;
    }
    static std::string readFile(const std::filesystem::path& file)
    {
        std::ifstream in(file, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
    std::string read(const char* asset) { return readFile(m_shell.session().project().assets() / asset); }
    QListWidgetItem* tile(const char* path)
    {
        auto* tiles = m_shell.panel("assets")->findChild<QListWidget*>("assetTiles");
        for (int i = 0; i < tiles->count(); ++i)
            if (tiles->item(i)->data(Qt::UserRole).toString() == path) return tiles->item(i);
        return nullptr;
    }
    bool pictured(const char* path) { return tile(path) && tile(path)->data(Qt::UserRole + 2).toBool(); }
    /// Drags an asset over a widget and lets go, as Qt reports it.
    bool drop(QWidget* on, const char* asset, QPoint at)
    {
        const std::unique_ptr<QMimeData> data(assetDragData(asset));
        QDragEnterEvent enter(at, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &enter);
        QDragMoveEvent move(at, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &move);
        if (!move.isAccepted()) {
            QDragLeaveEvent leave;
            QApplication::sendEvent(on, &leave);
            return false;
        }
        QDropEvent let(at, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &let);
        return let.isAccepted();
    }
    bool dropOnView(const char* asset)
    {
        QWidget* view = m_shell.panel("scene");
        return drop(view, asset, {view->width() / 2, view->height() * 2 / 3});
    }

    template <class T>
    T* in(const char* panel, const char* name) { return m_shell.panel(panel)->findChild<T*>(name); }
    /// Types a number into a field, and Enter.
    static void type(FieldWidget* field, const char* number)
    {
        auto* box = field->findChild<NumberBox*>();
        box->setFocus();
        box->findChild<QLineEdit*>()->selectAll();
        for (const QChar c : QString(number) + "\r") {
            QKeyEvent e(QEvent::KeyPress, c == '\r' ? int(Qt::Key_Return) : int(c.unicode()), Qt::NoModifier, c);
            QApplication::sendEvent(box, &e);
        }
        QApplication::sendPostedEvents(nullptr, QEvent::MetaCall); // (Enter gives the keyboard back)
    }
    /// The mouse in the engine's view, below its middle.
    void viewMouse(QEvent::Type type, Qt::MouseButtons held)
    {
        const QPointF at(m_shell.viewport().width() * 0.5, m_shell.viewport().height() * 0.75);
        QMouseEvent e(type, at, m_shell.viewport().mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held, Qt::NoModifier);
        QApplication::sendEvent(&m_shell.viewport(), &e);
    }

    void viewKey(int key)
    {
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent e(type, key, Qt::NoModifier, QString(QChar(key)).toLower());
            QApplication::sendEvent(&m_shell.viewport(), &e);
        }
    }

    /// The World Builder's layers: dunes added, kept to a biome and changed. Leaves them in the world, unsaved.
    void layerSteps()
    {
        auto* layers = in<QTreeWidget>("world", "worldLayers");
        const int before = layers->topLevelItemCount();
        for (QAction* a : in<QToolButton>("world", "layerAdd")->menu()->actions())
            if (a->data().toString() == "dunes") a->trigger();
        auto* added = layers->topLevelItem(before);
        check("a layer is added and selected", before > 0 && added && added->text(0) == "dunes" && added->isSelected() && in<FieldWidget>("world", "land.windDegrees") && !in<FieldWidget>("world", "land.where.blend"));
        if (!added || !in<FieldWidget>("world", "land.where.biome")) return;
        // (The menu waits for an answer: chosen once it's open.)
        QTimer::singleShot(0, this, [] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            if (!menu->actions().isEmpty()) menu->setActiveAction(menu->actions().last());
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(menu, &enter);
            menu->close();
        });
        in<FieldWidget>("world", "land.where.biome")->findChild<QToolButton*>("listAdd")->click();
        QApplication::sendPostedEvents();
        m_shell.panel("world")->repaint();
        type(in<FieldWidget>("world", "land.height"), "22");
        added->setCheckState(0, Qt::Unchecked);
        in<QPushButton>("world", "world.Undo")->click();
        check("ticked off and on again by undo", layers->topLevelItem(before)->checkState(0) == Qt::Checked);
        in<QToolButton>("world", "layerUp")->click();
        check("moved up", layers->topLevelItem(before - 1)->text(0) == "dunes" && layers->topLevelItem(before - 1)->isSelected());
        in<QToolButton>("world", "layerDown")->click();
    }

    /// The World Builder's streaming set-up, saved, undone and saved as another scene; then a new world. True once it's over.
    bool worldBuilderSteps()
    {
        const auto again = [this] { waitFor(false); return false; };
        const auto assets = m_shell.session().project().assets();
        const auto files = [&](const std::string& folder) {
            size_t n = 0;
            std::error_code ec;
            for (auto it = std::filesystem::directory_iterator(assets / folder, ec); !ec && it != std::filesystem::directory_iterator(); ++it) ++n;
            return n;
        };
        auto* list = in<QListWidget>("world", "streaming.objects");
        const auto listed = [&](const char* name) -> QListWidgetItem* {
            const auto found = list ? list->findItems(name, Qt::MatchExactly) : QList<QListWidgetItem*>();
            return found.isEmpty() ? nullptr : found.first();
        };
        auto* streamer = ve::WorldStreamer::find(m_shell.engine().scene());
        switch (m_phase) {
        case 5: {
            const ve::Json look = {{"type", "PrimitiveRenderer"}, {"fields", ve::Json::object()}};
            const auto make = [&](const char* name, ve::Json parts) {
                m_editor.createObject({{"type", "GameObject"}, {"name", name}, {"position", {600.0, 0.0, 0.0}}, {"components", std::move(parts)}}, nullptr, "Create");
            };
            make("Camp", ve::Json::array({look}));
            make("Clearing", ve::Json::array({look, {{"type", "FoliageExclusion"}, {"fields", ve::Json::object()}}}));
            m_phase = 6;
            return again();
        }
        case 6:
            if (waitFor(listed("Camp") != nullptr)) return false;
            check("the World Builder lists what can stream, not what shapes the land", listed("Camp") && listed("Camp")->checkState() == Qt::Checked && !listed("Clearing") && !listed("Terrain"));
            in<QPushButton>("world", "button.Set up streaming")->click();
            m_phase = 7;
            return again();
        case 7: {
            if (waitFor(streamer != nullptr)) return false;
            const std::string folder = m_editor.scenePath().substr(0, m_editor.scenePath().size() - 5) + ".sectors";
            check("set up in one step", streamer && streamer->sectorFolder == folder && (!object("Camp") || object("Camp")->getComponent<ve::Streaming>()) && m_editor.undoLabel() == "Set up streaming", streamer ? streamer->sectorFolder : "");
            if (!streamer) return true;
            m_editor.undo();
            check("undone, with the object that had streamed out", !ve::WorldStreamer::find(m_shell.engine().scene()) && object("Camp") && !object("Camp")->getComponent<ve::Streaming>());
            m_editor.redo();
            m_phase = 8;
            return again();
        }
        case 8: {
            if (waitFor(streamer && !object("Camp"))) return false; // (600 m away: it streams out)
            const std::string scene = m_editor.scenePath(), folder = streamer->sectorFolder;
            const bool saved = m_editor.saveScene(scene);
            const std::string file = folder + "/2_0.json", camp = read(file.c_str());
            check("saved: the object is in its chunk's file only", saved && camp.find("\"Camp\"") != std::string::npos && read(scene.c_str()).find("\"Camp\"") == std::string::npos, std::to_string(files(folder)));
            check("saved as another scene, which has its own chunks", m_editor.saveScene("scenes/copy.json") && streamer->sectorFolder == "scenes/copy.sectors" && files("scenes/copy.sectors") == files(folder) &&
                  read("scenes/copy.sectors/2_0.json") == camp, streamer->sectorFolder);
            check("and the first keeps its own", read(file.c_str()) == camp && read(scene.c_str()).find(folder) != std::string::npos);
            m_editor.undo();
            m_editor.redo();
            check("undo doesn't lead the copy back to them", ve::WorldStreamer::find(m_shell.engine().scene())->sectorFolder == "scenes/copy.sectors");
            m_phase = 9;
            return again();
        }
        case 9:
            if (waitFor(streamer && !object("Camp"))) return false;
            m_editor.deleteObject(*streamer);
            m_phase = 10;
            return again();
        case 10:
            check("deleting the streamer brings its objects back into the scene", object("Camp") && m_editor.saveScene("scenes/copy.json") && read("scenes/copy.json").find("\"Camp\"") != std::string::npos);
            m_phase = 11;
            return again();
        case 11:
            // (The dialog waits for an answer: given once it's open.)
            QTimer::singleShot(200, this, [this] {
                auto* dialog = QApplication::activeModalWidget();
                if (!dialog) return;
                auto* create = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
                auto* name = dialog->findChild<QLineEdit*>("newWorld.name");
                name->setText("isle");
                check("a world there is can't be made again", !create->isEnabled() && !dialog->findChild<QLabel*>("newWorld.wrong")->text().isEmpty());
                name->setText("atoll");
                dialog->findChild<QComboBox*>("newWorld.size")->setCurrentIndex(0);
                auto* biomes = dialog->findChild<QListWidget*>("newWorld.biomes");
                for (int i = 0; i < biomes->count(); ++i) biomes->item(i)->setCheckState(biomes->item(i)->text().contains("biomes/test.biome") ? Qt::Checked : Qt::Unchecked);
                dialog->findChild<QCheckBox*>("newWorld.use")->setChecked(true);
                if (ve::env::get("VEDITOR_SHOTS")) dialog->grab().save(QString::fromStdString(std::string(*ve::env::get("VEDITOR_SHOTS")) + "/panels_new_world.png"));
                create->click();
            });
            in<QPushButton>("world", "world.New...")->click();
            m_phase = 12;
            return again();
        case 12: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            if (waitFor(terrain->heightmap == "worlds/atoll/baked/height.r16")) return false;
            check("a new world is made, baked and used by the scene", terrain->heightmap == "worlds/atoll/baked/height.r16" && terrain->size == 1024.0f && !terrain->biomeMapNames.empty() &&
                  !read("worlds/atoll/baked/biomes.png").empty() && in<QComboBox>("world", "world")->currentText() == "atoll" && m_editor.undoLabel() == "Use world atoll",
                  terrain->heightmap + " " + terrain->biomeMapNames + " " + m_editor.undoLabel());
            m_phase = 13;
            return again();
        }
        case 13: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            if (waitFor(!m_editor.bakingTerrainMaps() && std::filesystem::exists(assets / "worlds/atoll/baked/maps/index.vemapi"))) return false;
            check("its maps are baked with it", std::filesystem::exists(assets / "worlds/atoll/baked/maps/index.vemapi"));
            // (At -400, 400: the river made before runs through the middle.)
            const std::string file = read("worlds/atoll/baked/height.r16");
            const auto side = size_t(std::lround(std::sqrt(double(file.size() / 2))));
            const size_t x = size_t(std::lround((512.0 - 400.0) / 1024.0 * double(side - 1))), z = size_t(std::lround((512.0 + 400.0) / 1024.0 * double(side - 1)));
            uint16_t sample = 0;
            if (const size_t at = 2 * (z * side + x); at + 2 <= file.size()) std::memcpy(&sample, file.data() + at, 2);
            const float want = -20.0f + 620.0f * float(sample) / 65535.0f, ground = terrain->height(-400.0f, 400.0f);
            check("the ground is the world's", want > 10.0f && std::abs(ground - want) < 0.1f, std::to_string(ground) + ", baked " + std::to_string(want));
            m_editor.undo();
            check("undone: the scene has its own world again", terrain->heightmap == "worlds/isle/baked/height.r16", terrain->heightmap);
            return true;
        }
        }
        return true;
    }

    // VEDITOR_SHOTS=<folder>: the whole window. The engine's part can't be grabbed: it's put in from a capture.
    void capture()
    {
        if (const auto dir = ve::env::get("VEDITOR_SHOTS")) m_shell.engine().renderer().requestCapture(std::string(*dir) + "/panels_view.png");
    }
    void shot(const char* name)
    {
        const auto dir = ve::env::get("VEDITOR_SHOTS");
        if (!dir) return;
        QPixmap window = m_shell.grab();
        const QWidget* holder = m_shell.panel("scene");
        QPainter(&window).drawPixmap(QRect(holder->mapTo(&m_shell, QPoint()), holder->size()), QPixmap(QString::fromStdString(std::string(*dir) + "/panels_view.png")));
        window.save(QString::fromStdString(std::string(*dir) + "/" + name + ".png"));
    }

    /// VEDITOR_SHOTS: one panel.
    void grab(const char* panel, const char* name)
    {
        if (const auto dir = ve::env::get("VEDITOR_SHOTS")) m_shell.panel(panel)->grab().save(QString::fromStdString(std::string(*dir) + "/" + name + ".png"));
    }

    void step()
    {
        switch (m_step++) {
        case 0: {
            const glm::ivec2 size = m_shell.viewport().pixels();
            const auto drawn = m_shell.engine().window().drawableSize();
            check("the engine draws at the panel's size", int(drawn.width) == size.x && int(drawn.height) == size.y && size.x > 400, std::to_string(drawn.width) + "x" + std::to_string(drawn.height));
            check("the hierarchy lists the scene", row("Crate") && row("Sun"));
            if (row("Crate")) tree()->setCurrentItem(row("Crate"));
            check("a row selects its object", m_editor.selected() && m_editor.selected() == object("Crate"));
            break;
        }
        case 1: {
            auto* position = field<FieldWidget>("position");
            if (!position) {
                check("the inspector shows the position", false);
                return finish();
            }
            const auto boxes = position->findChildren<NumberBox*>();
            check("the inspector shows the position", boxes.size() == 3 && std::abs(boxes[1]->value() - 2.0) < 0.001);
            check("its numbers can be read", boxes[1]->findChild<QLineEdit*>()->text() == "2" && boxes[1]->findChild<QLineEdit*>()->width() > boxes[1]->width() / 2);
            // Dragged sideways, like the user does.
            auto* text = boxes[0]->findChild<QLineEdit*>();
            m_x = object("Crate")->transform().localPosition().x;
            const QPoint at(8, 8);
            mouse(text, QEvent::MouseButtonPress, at, Qt::LeftButton);
            for (int i = 1; i <= 20; ++i) mouse(text, QEvent::MouseMove, at + QPoint(i * 2, 0), Qt::LeftButton);
            check("it moves during the drag", std::abs(object("Crate")->transform().localPosition().x - (m_x + 2.0f)) < 0.01f);
            mouse(text, QEvent::MouseButtonRelease, at + QPoint(40, 0), Qt::NoButton);
            check("a drag is one undo step", m_editor.undoLabel() == "Move" && !m_editor.changing(), m_editor.undoLabel());
            m_shell.refreshCommands(); // (as opening the menu does)
            m_shell.action("edit.undo")->trigger();
            check("undone from the menu", std::abs(object("Crate")->transform().localPosition().x - m_x) < 0.001f && m_editor.undoLabel().empty());
            m_shell.action("edit.redo")->trigger();
            break;
        }
        case 2:
            m_editor.addComponent(*ve::TypeRegistry::get().find("PointLight"));
            break;
        case 3: {
            auto* range = field<FieldWidget>("PointLight.range");
            check("a new component gets its fields", range != nullptr);
            if (!range) return finish();
            type(range, "17");
            check("a field changes the component", object("Crate")->getComponent<ve::PointLight>()->range == 17.0f && m_editor.undoLabel() == "Edit range", m_editor.undoLabel());
            m_editor.moveUnder({object("Sun")->id()}, object("Crate"));
            capture();
            break;
        }
        case 4: {
            QTreeWidgetItem* sun = row("Sun");
            check("the picture has the panel's size", ve::env::get("VEDITOR_SHOTS").value_or("").empty() || QImage(QString::fromStdString(std::string(*ve::env::get("VEDITOR_SHOTS")) + "/panels_view.png")).width() == m_shell.viewport().pixels().x);
            check("Enter gives the keyboard back", field<FieldWidget>("PointLight.range") && !field<FieldWidget>("PointLight.range")->busy());
            check("the tree follows a new parent", sun && sun->parent() && sun->parent()->text(0) == "Crate");
            shot("panels");
            m_editor.undo();
            // Keys reach the engine's window.
            viewKey(Qt::Key_E);
            break;
        }
        case 5:
            check("a key in the view", m_editor.gizmoOptions().mode == ve::GizmoMode::Rotate && m_shell.action("view.rotate")->isChecked());
            check("undo in the tree", row("Sun") && !row("Sun")->parent());
            m_shell.panel("hierarchy")->findChild<QLineEdit*>("hierarchyFilter")->setText("t:directional");
            check("the filter", row("Sun") && !row("Crate"));
            m_shell.panel("hierarchy")->findChild<QLineEdit*>("hierarchyFilter")->clear();
            // The engine's window moves into another one and back, still drawing.
            m_shell.floatPanel("scene", true);
            m_frame = m_shell.engine().renderer().frameNumber();
            break;
        case 6:
            check("the view as a window of its own", m_shell.panelFloating("scene") && m_shell.engine().renderer().frameNumber() > m_frame);
            check("as large as it was", m_shell.viewport().pixels().x > 800, std::to_string(m_shell.viewport().pixels().x));
            m_shell.resetLayout();
            m_shell.floatPanel("inspector", true);
            break;
        case 7:
            check("reset puts it back", !m_shell.panelFloating("scene") && m_shell.panelFloating("inspector"));
            m_shell.resetLayout();
            m_editor.select(nullptr);
            break;
        case 8:
            check("nothing selected, an empty inspector", !field<FieldWidget>("position") && tree()->selectedItems().isEmpty());
            check("still drawing", m_shell.engine().renderer().frameNumber() > m_frame);
            m_shell.showPanel("assets");
            m_shell.panel("assets")->findChild<QLineEdit*>("assetSearch")->setText("m");
            break;
        case 9:
            if (waitFor(pictured("models/fence_post.gltf") && pictured("textures/mud_wall.png"))) return;
            check("the assets, with pictures", pictured("models/fence_post.gltf") && pictured("textures/mud_wall.png") && !tile("audio/footstep_dirt_0.wav"));
            m_editor.browseTo("textures/mud_wall.png"); // (as "Show in browser" does)
            break;
        case 10: {
            check("a file is shown in its folder", tile("textures/mud_wall.png") && tile("textures/mud_wall.png")->isSelected() && !tile("models/fence_post.gltf"));
            auto* mipmaps = m_shell.panel("assets")->findChild<QWidget*>("mipmaps");
            auto* save = m_shell.panel("assets")->findChild<QPushButton*>("import.Save");
            if (!mipmaps || !save) {
                check("its import settings", false);
                return finish();
            }
            check("its import settings", mipmaps->findChild<QCheckBox*>()->isChecked() && !save->isEnabled());
            mipmaps->findChild<QCheckBox*>()->click();
            check("they can be saved once changed", save->isEnabled());
            save->click();
            capture();
            break;
        }
        case 11: {
            const std::string settings = read("textures/mud_wall.png.texture");
            check("they are saved next to it", settings.find("\"mipmaps\": false") != std::string::npos, settings);
            m_editor.select(nullptr);
            check("only what can be placed is taken", !dropOnView("scenes/main.json"));
            check("a model dropped on the view", dropOnView("models/fence_post.gltf") && m_editor.selected() && m_editor.selected()->getComponent<ve::ModelInstance>());
            break;
        }
        case 12: {
            auto* path = field<FieldWidget>("ModelInstance.path");
            if (!path) {
                check("a field for its file", false);
                return finish();
            }
            auto* edit = path->findChild<QLineEdit*>();
            drop(edit, "textures/mud_wall.png", {4, 4});
            check("a field takes no other kind of file", edit->text() == "models/fence_post.gltf", edit->text().toStdString());
            const std::string undo = m_editor.undoLabel();
            drop(edit, "models/fence_post.gltf", {4, 4});
            check("but its own", m_editor.undoLabel() == undo && edit->text() == "models/fence_post.gltf"); // (the same file: nothing to undo)
            m_shell.refreshCommands();
            m_shell.action("create.River")->trigger();
            check("a river from the menu", m_editor.selected() && m_editor.selected()->name() == "River" && m_editor.undoLabel() == "Create River", m_editor.undoLabel());
            m_editor.undo();
            check("undone", object("River") == nullptr);
            m_editor.select(object("Crate"));
            check("a prefab of an object", m_editor.savePrefab(*object("Crate"), m_editor.prefabPathFor(*object("Crate"))) && !read("prefabs/crate.prefab").empty());
            capture();
            break;
        }
        case 13:
            if (m_tries == 0) m_shell.panel("assets")->findChild<QLineEdit*>("assetSearch")->setText("e");
            if (waitFor(pictured("prefabs/crate.prefab"))) return;
            check("a new file is listed, with its picture", pictured("prefabs/crate.prefab"));
            shot("panels_assets");
            m_shell.action("game.settings")->trigger();
            break;
        case 14: {
            auto* panel = m_shell.panel("settings");
            check("the project settings, a window of their own", m_shell.panelVisible("settings") && m_shell.panelFloating("settings"));
            auto* bloom = panel->findChild<QWidget*>("pass.Bloom");
            auto* resolution = panel->findChild<QWidget*>("sunShadowResolution");
            if (!bloom || !resolution) {
                check("with every option", false);
                return finish();
            }
            const bool on = bloom->findChild<QCheckBox*>()->isChecked();
            bloom->findChild<QCheckBox*>()->click();
            check("an effect follows at once", m_shell.engine().renderer().graph().findPass("Bloom")->enabled == !on);
            const auto saved = ve::Json::parse(readFile(m_shell.session().project().folder / "game.veproject"), nullptr, false);
            check("and is saved", saved.is_object() && saved["passes"].value("Bloom", on) == !on);
            panel->findChild<QTabWidget*>("settingsTabs")->setCurrentIndex(2);
            break;
        }
        case 15:
            grab("settings", "panels_settings");
            m_shell.resetLayout();
            check("closed again by the usual layout", !m_shell.panelVisible("settings") && m_shell.panelVisible("inspector") && m_shell.panelVisible("tools"));
            check("new data files", m_editor.createAsset("materials/test.material") && m_editor.createAsset("biomes/test.biome") && m_editor.createAsset("biomes/clearing.subbiome") && m_editor.createAsset("foliage/bush.foliage"));
            m_editor.openAsset("materials/test.material");
            break;
        case 16: {
            check("a material opens in front of the inspector", m_shell.panelVisible("asset"));
            auto* roughness = in<FieldWidget>("asset", "roughness");
            auto* save = in<QPushButton>("asset", "assetSave");
            if (!roughness || !save) {
                check("with its values", false);
                return finish();
            }
            check("nothing to save yet", !save->isEnabled());
            type(roughness, "0.25");
            check("a value is everyone's at once", ve::DataAssets::get("materials/test.material")->value("roughness", 0.0f) == 0.25f && ve::Editor::unsavedAssets() == std::vector<std::string>{"materials/test.material"});
            break;
        }
        case 17:
            grab("asset", "panels_material");
            check("the file waits for Save", in<QPushButton>("asset", "assetSave")->isEnabled() && read("materials/test.material").find("0.25") == std::string::npos);
            in<QPushButton>("asset", "assetSave")->click();
            check("saved", read("materials/test.material").find("0.25") != std::string::npos && ve::Editor::unsavedAssets().empty());
            m_editor.openAsset("biomes/test.biome");
            m_editor.asset().plants(false)->push_back({"foliage/bush.foliage", 1.0f});
            m_editor.asset().commit();
            break;
        case 18: {
            auto* plant = in<FieldWidget>("asset", "plant.foliage/bush.foliage");
            if (!plant) {
                check("a biome lists its plants", false);
                return finish();
            }
            type(plant, "0.5");
            check("a biome lists its plants", m_editor.asset().plants(false)->front().density == 0.5f);
            grab("asset", "panels_biome");
            plant->parentWidget()->findChild<QToolButton*>("button.Edit")->click();
            break;
        }
        case 19: {
            check("a plant opens from its biome", m_editor.asset().path() == "foliage/bush.foliage" && in<FieldWidget>("asset", "spacing"));
            m_editor.previousAsset();
            check("and back", m_editor.asset().path() == "biomes/test.biome" && m_editor.saveAsset("biomes/test.biome"));
            m_editor.createObject({{"type", "Terrain"}, {"name", "Terrain"}, {"position", {0.0f, 0.0f, 0.0f}}}, nullptr, "Create Terrain");
            break;
        }
        case 20: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            if (waitFor(terrain && terrain->data() && in<QPushButton>("tools", "button.Raise"))) return;
            auto* raise = in<QPushButton>("tools", "button.Raise");
            check("a terrain has brushes", terrain && raise);
            if (!raise) return finish();
            raise->click();
            m_editor.beginChange();
            terrain->biomes.push_back(ve::loadBiomeAsset("biomes/test.biome"));
            terrain->subBiomes.push_back(ve::loadSubBiomeAsset("biomes/clearing.subbiome"));
            m_editor.endChange("Add biome");
            m_editor.openAsset("biomes/clearing.subbiome");
            break;
        }
        case 21: {
            auto* radius = in<FieldWidget>("tools", "brush.radius");
            check("one is chosen", m_editor.tools().terrain == 0 && radius && in<QPushButton>("tools", "button.Raise")->isChecked());
            if (!radius) return finish();
            check("a sub-biome opens as a file too", in<FieldWidget>("asset", "grassHeight") && in<QPushButton>("asset", "button.Add grass..."));
            type(radius, "12");
            check("its size", m_editor.tools().brush.radius == 12.0f && m_editor.undoLabel() == "Add biome", m_editor.undoLabel());
            viewMouse(QEvent::MouseMove, Qt::NoButton);
            capture();
            break;
        }
        case 22:
            viewMouse(QEvent::MouseButtonPress, Qt::LeftButton);
            break;
        case 23:
            viewMouse(QEvent::MouseButtonRelease, Qt::NoButton);
            shot("panels_terrain");
            break;
        case 24: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            check("a stroke in the view", terrain->editedTiles() > 0, m_editor.undoLabel());
            in<QPushButton>("tools", "button.Clear all edits")->click();
            break;
        }
        case 25: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            using Maps = ve::Editor::TerrainMapsState;
            if (m_phase == 0) {
                check("cleared, as an undo step", terrain->editedTiles() == 0 && m_editor.undoLabel() == "Clear terrain edits", m_editor.undoLabel());
                m_editor.tools().terrain = -1;
                auto* bake = in<QPushButton>("tools", "button.Bake maps");
                check("no terrain maps yet", bake && m_editor.terrainMapsState(*terrain) == Maps::None && !terrain->maps());
                if (!bake) return finish();
                m_phase = 1;
                bake->click();
            }
            if (m_phase == 1) {
                if (waitFor(!m_editor.bakingTerrainMaps() && terrain->maps() && m_editor.terrainMapsState(*terrain) == Maps::Current)) return;
                check("maps baked into the project", terrain->maps() && m_editor.terrainMapsState(*terrain) == Maps::Current &&
                      std::filesystem::exists(m_shell.session().project().assets() / terrain->mapsFolder / "0_0.vemaps"), terrain->mapsFolder + " " + m_editor.terrainMapsError());
                auto* rain = in<FieldWidget>("tools", "maps.rainfall");
                if (!rain) return finish();
                type(rain, "0.6");
                check("their settings are kept beside them", read("terrain/main_maps/settings.json").find("\"rainfall\":0.6") != std::string::npos);
                m_phase = 2;
            }
            if (waitFor(m_editor.terrainMapsState(*terrain) == Maps::OutOfDate)) return;
            check("another setting: they are out of date", m_editor.terrainMapsState(*terrain) == Maps::OutOfDate);
            shot("panels_maps");
            m_editor.tools().terrain = -1;
            m_shell.refreshCommands();
            m_shell.action("create.River")->trigger();
            break;
        }
        case 26: {
            auto* edit = in<QPushButton>("tools", "button.Edit points");
            check("a river has a curve", edit && in<QPushButton>("tools", "button.Profile"));
            if (!edit) return finish();
            check("a new one's points can be moved at once", edit->isChecked() && m_editor.tools().splinePoints);
            m_editor.selectSplinePoint(1);
            m_shell.showPanel("river");
            break;
        }
        case 27: {
            auto* width = in<FieldWidget>("tools", "point.width");
            auto* lock = in<FieldWidget>("tools", "point.lock");
            check("a point has values", width && lock && m_editor.tools().splinePoints);
            if (!width || !lock) return finish();
            const auto* spline = m_editor.selected()->getComponent<ve::Spline>();
            type(width, "2.5");
            check("which change it", spline->points()[1].width == 2.5f && m_editor.undoLabel() == "Edit spline point", m_editor.undoLabel());
            lock->findChild<QCheckBox*>()->click();
            in<QPushButton>("tools", "button.Select all")->click();
            capture();
            break;
        }
        case 28: {
            auto* spline = m_editor.selected()->getComponent<ve::Spline>();
            check("all of them", m_editor.selectedSplinePoints(*spline).size() == spline->points().size());
            shot("panels_river");
            grab("river", "panels_profile");
            // Its lock, dragged up in the profile: found by its tooltip.
            auto* plot = in<QWidget>("river", "riverPlot");
            const float before = spline->toWorld(spline->points()[1].position).y;
            bool found = false;
            for (int x = 40; x < plot->width() && !found; x += 6)
                for (int y = 6; y < plot->height() && !found; y += 6) {
                    mouse(plot, QEvent::MouseMove, {x, y}, Qt::NoButton);
                    if (!QToolTip::text().startsWith("Lock")) continue;
                    found = true;
                    mouse(plot, QEvent::MouseButtonPress, {x, y}, Qt::LeftButton);
                    mouse(plot, QEvent::MouseMove, {x, y - 20}, Qt::LeftButton);
                    mouse(plot, QEvent::MouseButtonRelease, {x, y - 20}, Qt::NoButton);
                }
            check("a lock is dragged in the profile", found && spline->toWorld(spline->points()[1].position).y > before && m_editor.undoLabel() == "Move river lock", m_editor.undoLabel());
            m_shell.resetLayout();
            m_editor.select(object("Terrain"));
            break;
        }
        case 29: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            if (m_phase == 0 && waitFor(terrain && terrain->foliage() && in<QPushButton>("tools", "button.Erase"))) return;
            if (m_phase == 1) { // (a button does its work a moment later)
                check("one tool has the mouse", m_editor.tools().foliage == 1 && m_editor.tools().terrain == -1);
                m_phase = 0;
                m_editor.tools().foliage = -1;
                m_editor.select(object("Crate"));
                m_editor.addComponent(*ve::TypeRegistry::get().find("ReflectionProbe"));
                break;
            }
            const std::string saved = ve::SceneSerializer::serializeObject(*terrain).dump();
            check("a terrain grows what its biomes list", terrain->foliage() && terrain->foliage()->hideInHierarchy);
            check("the scene stores only which files", saved.find("biomes/test.biome") != std::string::npos && saved.find("biomes/clearing.subbiome") != std::string::npos && saved.find("bush") == std::string::npos, saved);
            auto* erase = in<QPushButton>("tools", "button.Erase");
            check("plants by hand are its tools too", erase && !in<QPushButton>("tools", "button.Edit points"));
            if (!erase) return finish();
            for (const char* gone : {"Foliage", "GrassLayer", "FoliageType"}) check("plants are no objects to create", !ve::TypeRegistry::get().find(gone)->creatable, gone);
            m_editor.tools().terrain = 0;
            erase->click();
            m_phase = 1;
            --m_step;
            return;
        }
        case 30:
            check("a probe too", in<QPushButton>("tools", "button.Capture again") && in<FieldWidget>("tools", "probes.show"));
            if (!m_shell.action("scene.world")) {
                m_step = 34; // (built without it)
                return;
            }
            m_shell.action("scene.world")->trigger();
            break;
        case 31: {
            auto* list = in<QTreeWidget>("world", "worldList");
            if (waitFor(list->topLevelItemCount() == 5)) return;
            check("the World Builder opens the project's world", list->topLevelItemCount() == 5 && m_shell.panelFloating("world"));
            in<QToolButton>("world", "world.Hill")->click();
            auto* map = in<QWidget>("world", "worldMap");
            const QPoint at(map->width() / 2, map->height() / 2);
            mouse(map, QEvent::MouseButtonPress, at, Qt::LeftButton);
            mouse(map, QEvent::MouseMove, at + QPoint(30, 0), Qt::LeftButton);
            mouse(map, QEvent::MouseButtonRelease, at + QPoint(30, 0), Qt::NoButton);
            break;
        }
        case 32: {
            auto* list = in<QTreeWidget>("world", "worldList");
            auto* height = in<FieldWidget>("world", "land.height");
            check("a hill drawn on the map", list->topLevelItemCount() == 6 && list->selectedItems().size() == 1 && list->selectedItems()[0]->text(0) == "Hill" && height);
            if (!height) return finish();
            type(height, "75");
            in<QPushButton>("world", "world.Undo")->click();
            check("a value is one undo step", list->topLevelItemCount() == 6 && in<FieldWidget>("world", "land.height")->findChild<NumberBox*>()->value() != 75.0,
                  std::to_string(list->topLevelItemCount()) + " " + std::to_string(in<FieldWidget>("world", "land.height")->findChild<NumberBox*>()->value()));
            in<QPushButton>("world", "world.Redo")->click();
            check("made again", in<FieldWidget>("world", "land.height")->findChild<NumberBox*>()->value() == 75.0);
            layerSteps();
            in<QPushButton>("world", "world.Bake")->click();
            break;
        }
        case 33: {
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            if (m_phase == 3) { // the scene takes the world: its form has the maps' settings now
                if (waitFor(in<FieldWidget>("world", "maps.rainfall") != nullptr)) return;
                check("the World Builder has the maps' settings", in<FieldWidget>("world", "maps.rainfall") != nullptr);
                in<QPushButton>("world", "world.Bake")->click();
                m_phase = 4;
            }
            if (m_phase == 4) {
                const auto file = m_shell.session().project().assets() / "worlds/isle/baked/maps/index.vemapi";
                if (waitFor(std::filesystem::exists(file) && !m_editor.bakingTerrainMaps())) return;
                check("baking the land bakes its maps", std::filesystem::exists(file) && terrain->mapsFolder == "worlds/isle/baked/maps", terrain->mapsFolder);
                m_phase = 5;
            }
            if (m_phase >= 5) {
                if (!worldBuilderSteps()) return;
                break;
            }
            if (m_tries == 0) grab("world", "panels_layers"); // (the form has its layout now)
            const QString status = in<QLabel>("world", "worldStatus")->text();
            if (waitFor(!status.startsWith("Baking"))) return;
            const bool baked = std::filesystem::exists(m_shell.session().project().assets() / "worlds/isle/baked");
            check("baked, and the land saved", baked && read("worlds/isle/layout/land.json").find("\"Hill\"") != std::string::npos, status.toStdString());
            const std::string recipe = read("worlds/isle/world.json"), dunes = recipe.substr(std::min(recipe.find("\"dunes\""), recipe.size()));
            check("and its layers", dunes.find("\"biome\": \"") != std::string::npos && dunes.find("\"height\": 22") != std::string::npos, dunes.substr(0, 200));
            terrain->heightmap = "worlds/isle/baked/height.r16";
            terrain->size = 1024.0f;
            terrain->heightRange = {-20.0f, 300.0f};
            terrain->mapsFolder.clear();
            m_phase = 3;
            { // (nothing selected: then the form is about the whole world)
                QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QApplication::sendEvent(in<QWidget>("world", "worldMap"), &escape);
            }
            if (waitFor(false)) return;
            break;
        }
        case 34:
            grab("world", "panels_world");
            m_shell.resetLayout();
            break;
        case 35:
            m_editor.createObject({{"type", "GameObject"}, {"name", "Meadow"},
                                   {"components", ve::Json::array({{{"type", "MusicMood"}, {"fields", ve::Json::object()}}, {{"type", "AmbientLayer"}, {"fields", ve::Json::object()}}, {{"type", "TerrainStamp"}, {"fields", ve::Json::object()}}})}},
                                  nullptr, "Create Meadow");
            m_editor.select(object("Meadow"));
            m_shell.showPanel("inspector");
            check("the inspector comes to the front", m_shell.panelVisible("inspector"));
            break;
        case 36: {
            check("and stays there", m_shell.panelVisible("inspector") && m_shell.panel("inspector")->isVisible());
            auto* tracks = field<FieldWidget>("MusicMood.tracks");
            auto* biomes = field<FieldWidget>("AmbientLayer.biomes");
            auto* painted = field<FieldWidget>("TerrainStamp.biome");
            auto* terrain = dynamic_cast<ve::Terrain*>(object("Terrain"));
            check("lists and names have fields", tracks && biomes && painted && terrain);
            if (!tracks || !biomes || !painted || !terrain) return finish();
            const auto* mood = object("Meadow")->getComponent<ve::MusicMood>();
            check("a track list takes sounds", drop(tracks, "audio/footstep_dirt_0.wav", {4, 4}) && drop(tracks, "audio/footstep_dirt_1.wav", {4, 4}) &&
                  mood->tracks == "audio/footstep_dirt_0.wav; audio/footstep_dirt_1.wav" && m_editor.undoLabel() == "Edit tracks", mood->tracks);
            check("and nothing else", !drop(tracks, "textures/mud_wall.png", {4, 4}));
            const auto rows = [](FieldWidget* w) { return w->findChildren<QWidget*>("listRow"); };
            check("a row for each", rows(tracks).size() == 2);
            if (rows(tracks).size() != 2) return finish();
            rows(tracks)[1]->findChild<QToolButton*>("listUp")->click();
            check("in another order", mood->tracks == "audio/footstep_dirt_1.wav; audio/footstep_dirt_0.wav", mood->tracks);
            m_editor.undo();
            check("one undo step", object("Meadow")->getComponent<ve::MusicMood>()->tracks == "audio/footstep_dirt_0.wav; audio/footstep_dirt_1.wav");
            m_editor.redo();
            break;
        }
        case 37: {
            auto* tracks = field<FieldWidget>("MusicMood.tracks");
            auto* biomes = field<FieldWidget>("AmbientLayer.biomes");
            auto* painted = field<FieldWidget>("TerrainStamp.biome");
            const std::string biome = dynamic_cast<ve::Terrain*>(object("Terrain"))->biomes.back().name;
            // (The menu waits for an answer: chosen once it's open.)
            QTimer::singleShot(0, this, [biome] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if (!menu) return;
                for (QAction* a : menu->actions())
                    if (a->data().toString().toStdString() == biome) menu->setActiveAction(a);
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(menu, &enter);
                menu->close();
            });
            biomes->findChild<QToolButton*>("listAdd")->click();
            const auto* layer = object("Meadow")->getComponent<ve::AmbientLayer>();
            check("a biome is chosen from the terrain's", layer->biomes == biome + ":1", layer->biomes);
            if (biomes->findChild<NumberBox*>()) type(biomes, "0.5");
            check("with its weight", layer->biomes == biome + ":0.5" && m_editor.undoLabel() == "Edit biomes", layer->biomes);
            auto* box = painted->findChild<QComboBox*>();
            box->showPopup();
            const int index = box->findData(QString::fromStdString(biome));
            box->hidePopup();
            check("a single biome too", index > 0);
            if (index > 0) box->activated(index);
            check("it is set", object("Meadow")->getComponent<ve::TerrainStamp>()->biome == biome, object("Meadow")->getComponent<ve::TerrainStamp>()->biome);
            if (const auto dir = ve::env::get("VEDITOR_SHOTS"))
                m_shell.panel("inspector")->findChild<QScrollArea*>()->widget()->grab().save(QString::fromStdString(std::string(*dir) + "/panels_lists.png"));
            tracks->findChildren<QWidget*>("listRow")[0]->findChild<QToolButton*>("listRemove")->click();
            check("an item is removed", object("Meadow")->getComponent<ve::MusicMood>()->tracks == "audio/footstep_dirt_0.wav");
            break;
        }
        case 38:
            if (m_shell.session().build().state() == CodeBuild::State::Unsupported) return finish(); // (no compiler)
            std::ofstream(m_shell.session().project().code() / "Broken.cpp") << "int fine;\nint broken = nonsense;\n";
            break;
        case 39: {
            auto* list = m_shell.panel("code")->findChild<QTreeWidget*>("problems");
            if (waitFor(list->topLevelItemCount() > 0)) return;
            check("a mistake brings the Code panel forward", list->topLevelItemCount() > 0 && m_shell.panelVisible("code"));
            if (list->topLevelItemCount() > 0) check("with its place", list->topLevelItem(0)->text(1) == "Broken.cpp:2", list->topLevelItem(0)->text(1).toStdString());
            capture();
            break;
        }
        case 40: {
            check("how the build is", m_shell.panel("code")->findChild<QLabel*>("codeState")->text().startsWith("The build failed"));
            shot("panels_code");
            // Play is here, in the view; standalone is a choice of its own.
            QAction *play = m_shell.action("game.play"), *standalone = m_shell.action("game.standalone");
            play->trigger();
            check("Play plays in the editor's view", m_editor.mode() == ve::Editor::Mode::Play && !m_shell.session().game().running());
            check("not standalone at the same time", !standalone->isEnabled() && play->text() == "Stop");
            play->trigger();
            check("and stops", m_editor.mode() == ve::Editor::Mode::Edit && play->text() == "Play" && standalone->isEnabled() == GameRun::available());
            return finish();
        }
        default: break;
        }
    }

    void finish()
    {
        std::fprintf(stderr, "[veditor] %s panels\n", m_failed ? "FAIL" : "PASS");
        g_result = m_failed ? 1 : 0;
        m_step = 1000;
        m_editor.exitProgram();
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    int m_step = 0, m_tries = 0;
    uint64_t m_frame = 0;
    float m_x = 0.0f;
    bool m_failed = false;
};

} // namespace

void startPanelTest(Shell& shell) { new PanelTest(shell); }
int panelTestResult() { return g_result; }

} // namespace veditor
