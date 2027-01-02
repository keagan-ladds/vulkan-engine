// The World Builder: a map of the described land, on which its features and
// biome regions are drawn (docs/28-world-builder.md). The map and what the
// mouse does on it are ve::worldbuilder::WorldMap's; this is its window.

#include "Shell.hpp"

#ifdef VE_WORLD_BUILDER

#include "Form.hpp"
#include "NewWorldDialog.hpp"
#include "QtCanvas.hpp"
#include "StreamingForm.hpp"
#include "TerrainMapsForm.hpp"
#include "Theme.hpp"

#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/worldbuilder/WorldMap.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <optional>
#include <utility>

#include <algorithm>
#include <utility>

namespace veditor {

namespace {

using ve::Json;
using ve::worldbuilder::WorldMap;
using ve::worldgen::LandFeature;
using ve::worldgen::LandItem;
using ve::worldgen::LandShape;
using ToolKind = WorldMap::Tool::Kind;

QString text(const std::string& s) { return QString::fromStdString(s); }

constexpr int kPatch = 12, kPatchGap = 6;        // a colour's square, and the room between it and a tool's name
constexpr uint32_t kRegionColour = 0xff4a92b0; // the tool's (ABGR): each region has its biome's

/// A square of a colour.
/// @param gap empty room to the right of it (pixels)
QIcon patch(uint32_t abgr, int gap = 0)
{
    QPixmap map(kPatch + gap, kPatch);
    map.fill(Qt::transparent);
    QPainter painter(&map);
    painter.fillRect(0, 0, kPatch, kPatch, QColor(int(abgr & 255), int(abgr >> 8 & 255), int(abgr >> 16 & 255)));
    painter.end();
    return map;
}

class MapView : public QWidget {
public:
    explicit MapView(WorldMap& map) : m_map(map)
    {
        setObjectName("worldMap");
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumSize(200, 200);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        place();
        QPainter painter(this);
        painter.fillRect(rect(), QColor(5, 6, 8));
        QtCanvas canvas(painter);
        m_map.paint(canvas);
    }
    void mousePressEvent(QMouseEvent* e) override { mouse(e, true, false); }
    void mouseDoubleClickEvent(QMouseEvent* e) override { mouse(e, true, true); }
    void mouseReleaseEvent(QMouseEvent* e) override { mouse(e, false, false); }
    void mouseMoveEvent(QMouseEvent* e) override { mouse(e, false, false); }
    void leaveEvent(QEvent*) override { m_map.mouse({.at = m_at}); }
    void wheelEvent(QWheelEvent* e) override
    {
        place();
        m_map.mouse({.at = {float(e->position().x()), float(e->position().y())}, .over = true, .wheel = float(e->angleDelta().y()) / 120.0f});
        update();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        switch (e->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter: m_map.key(WorldMap::Key::Finish); break;
        case Qt::Key_Backspace: m_map.key(WorldMap::Key::Back); break;
        case Qt::Key_Escape: m_map.key(WorldMap::Key::Escape); break;
        case Qt::Key_Delete: m_map.key(WorldMap::Key::Delete); break;
        default: return QWidget::keyPressEvent(e);
        }
        update();
    }

private:
    void place() { m_map.place({0.0f, 0.0f}, {float(width()), float(height())}); }
    void mouse(QMouseEvent* e, bool pressed, bool twice)
    {
        place();
        const glm::vec2 at{float(e->position().x()), float(e->position().y())};
        const bool left = e->button() == Qt::LeftButton, moving = e->type() == QEvent::MouseMove && (e->buttons() & (Qt::RightButton | Qt::MiddleButton));
        m_map.mouse({.at = at, .over = rect().contains(e->position().toPoint()), .pressed = pressed && left, .down = (e->buttons() & Qt::LeftButton) != 0, .doubleClicked = twice && left,
                     .ctrl = (e->modifiers() & Qt::ControlModifier) != 0, .pan = moving ? at - m_at : glm::vec2(0.0f)});
        m_at = at;
        update();
    }

    WorldMap& m_map;
    glm::vec2 m_at{-1.0f};
};

class WorldPanel : public QWidget {
public:
    explicit WorldPanel(Shell& shell) : m_shell(shell), map(shell.engine())
    {
        setObjectName("worldBuilder");
        map.onLandBaked = [this](ve::Terrain& terrain) { m_shell.editor().bakeTerrainMaps(terrain, true); };
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(6);

        auto* bar = new QHBoxLayout;
        m_world = new QComboBox;
        m_world->setObjectName("world");
        m_world->setMinimumWidth(170);
        m_world->setToolTip("World to edit.");
        bar->addWidget(m_world);
        const auto button = [&](QHBoxLayout* in, const char* label, const char* tip, std::function<void()> run) {
            auto* b = new QPushButton(label);
            b->setObjectName(QString("world.") + label);
            b->setToolTip(tip);
            in->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, run] {
                run();
                refresh();
            });
            return b;
        };
        m_new = button(bar, "New...", "Creates a new world.", [this] {
            const auto asked = askNewWorld(m_shell, map);
            if (!asked || !map.createWorld(asked->world)) return;
            m_useBiomes.reset();
            if (asked->useInScene && map.bake()) m_useBiomes = asked->biomes;
        });
        m_save = button(bar, "Save", "Saves the world (Ctrl+S).", [this] { map.save(); });
        m_undo = button(bar, "Undo", "Undoes the last change to the world (Ctrl+Z).", [this] { map.undo(); });
        m_redo = button(bar, "Redo", "Repeats the change that was undone (Ctrl+Y).", [this] { map.redo(); });
        m_bake = button(bar, "Bake", "Saves, then generates the terrain and biome map used by scenes.\nRivers and roads follow the new ground. Buildings and leveled ground keep their height.",
                        [this] { if (map.baking()) map.stopBake();
                            else map.bake(); });
        m_again = button(bar, "Reload", "Loads the world from disk again and discards unsaved changes.", [this] { map.openWorld(std::filesystem::path(map.land()->folder())); });
        m_status = new QLabel;
        m_status->setObjectName("worldStatus");
        m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        bar->addWidget(m_status, 1);
        layout->addLayout(bar);
        connect(m_world, &QComboBox::activated, this, [this](int i) {
            const auto worlds = map.worlds();
            if (size_t(i) < worlds.size() && !(map.land() && worlds[size_t(i)] == map.land()->folder())) map.openWorld(worlds[size_t(i)]);
            refresh();
        });

        m_tools = new QWidget;
        auto* tools = new QHBoxLayout(m_tools);
        tools->setContentsMargins(0, 0, 0, 0);
        tools->setSpacing(3);
        const auto tool = [&](const QString& name, const char* tip, const WorldMap::Tool& t, uint32_t colour) {
            auto* b = new QToolButton;
            b->setObjectName("world." + name);
            b->setText(name);
            b->setToolTip(tip);
            b->setCheckable(true);
            b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            if (colour) {
                b->setIcon(patch(colour, kPatchGap));
                b->setIconSize({kPatch + kPatchGap, kPatch});
            }
            tools->addWidget(b);
            connect(b, &QToolButton::clicked, this, [this, t] {
                map.setTool(t);
                refresh();
            });
            m_toolButtons.emplace_back(b, t);
        };
        tool("Select", "Selects, moves and reshapes what is on the map.", {}, 0);
        for (const LandFeature::Type type : WorldMap::kTypes)
            tool(WorldMap::typeLabel(type), WorldMap::typeHelp(type), {ToolKind::Feature, type, WorldMap::usualShape(type)}, WorldMap::typeColour(type));
        tool("Biome region", "Draws an area with its own biome. The biome of a hill, valley or lake goes on top.", {ToolKind::Region, LandFeature::Type::Area, LandShape::Kind::Outline}, kRegionColour);
        tools->addStretch(1);
        m_shape = new QComboBox;
        for (const auto& [label, shape] : {std::pair{"Outline", LandShape::Kind::Outline}, std::pair{"Line", LandShape::Kind::Line}, std::pair{"Circle", LandShape::Kind::Round}, std::pair{"Map border", LandShape::Kind::Border}})
            m_shape->addItem(label, int(shape));
        m_shape->setToolTip("Shape to draw.");
        m_biome = new QComboBox;
        m_biome->setToolTip("Biome of the new region.");
        tools->addWidget(m_shape);
        tools->addWidget(m_biome);
        layout->addWidget(m_tools);
        connect(m_shape, &QComboBox::activated, this, [this] {
            WorldMap::Tool t = map.tool();
            t.shape = LandShape::Kind(m_shape->currentData().toInt());
            map.setTool(t);
        });
        connect(m_biome, &QComboBox::activated, this, [this] { map.regionBiome = m_biome->currentText().toStdString(); });

        auto* split = new QSplitter;
        auto* left = new QWidget;
        auto* leftLayout = new QVBoxLayout(left);
        leftLayout->setContentsMargins(0, 0, 0, 0);
        m_view = new MapView(map);
        leftLayout->addWidget(m_view, 1);
        auto* shows = new QHBoxLayout;
        const auto show = [&](const char* id, const char* name, bool& on, const char* tip) {
            auto* box = new QCheckBox(name);
            box->setObjectName(id);
            box->setChecked(on);
            box->setToolTip(tip);
            connect(box, &QCheckBox::toggled, this, [this, &on](bool now) {
                on = now;
                m_view->update();
            });
            shows->addWidget(box);
        };
        shows->addWidget(new QLabel("Show:"));
        show("world.Biomes", "Biomes", map.showBiomes, "Colors the map by biome instead of height.");
        show("world.Shapes", "Shapes", map.showShapes, "Shows the outlines of features and regions.");
        show("world.Names", "Names", map.showNames, "Shows the names of features.");
        show("world.Scene", "Scene", map.showScene, "Shows the open scene's rivers, roads, leveled ground (rings) and prefabs (dots).");
        auto* line = new QFrame;
        line->setFrameShape(QFrame::VLine);
        line->setStyleSheet("color: #454545");
        shows->addSpacing(4);
        shows->addWidget(line);
        shows->addSpacing(4);
        show("world.Erosion", "Preview erosion", map.autoErode, "Shows the eroded ground after each change. This takes a few seconds, more for large worlds.");
        shows->addStretch(1);
        button(shows, "Fit map", "Zooms out to show the whole map.", [this] { map.showAll(); });
        leftLayout->addLayout(shows);
        m_help = new QLabel;
        m_help->setObjectName("dim");
        m_help->setWordWrap(true);
        leftLayout->addWidget(m_help);
        split->addWidget(left);

        auto* right = new QSplitter(Qt::Vertical);
        auto* drawn = new QWidget;
        auto* drawnLayout = new QVBoxLayout(drawn);
        drawnLayout->setContentsMargins(0, 0, 0, 0);
        drawnLayout->setSpacing(3);
        auto* drawnTitle = new QLabel("Features and regions");
        drawnTitle->setToolTip("Everything drawn on the map. Select a row to change its settings.");
        auto* drawnBar = new QHBoxLayout;
        drawnBar->setContentsMargins(8, 4, 0, 4);
        drawnBar->addWidget(drawnTitle);
        drawnLayout->addLayout(drawnBar);
        m_listHint = new QLabel("Nothing drawn yet. Choose a tool above and draw on the map.");
        m_listHint->setObjectName("dim");
        m_listHint->setWordWrap(true);
        m_listHint->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        m_listHint->setContentsMargins(8, 4, 8, 4);
        m_listHint->hide();
        drawnLayout->addWidget(m_listHint, 1);
        m_list = new QTreeWidget;
        m_list->setObjectName("worldList");
        m_list->setHeaderHidden(true);
        m_list->setRootIsDecorated(false);
        m_list->setColumnCount(2);
        m_list->header()->setStretchLastSection(false);
        m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] {
            const auto rows = m_list->selectedItems();
            if (m_filling || !map.land() || rows.isEmpty()) return;
            const auto entries = map.entries();
            const size_t i = size_t(m_list->indexOfTopLevelItem(rows.first()));
            if (i < entries.size()) map.pick(entries[i].item);
        });
        drawnLayout->addWidget(m_list, 1);
        right->addWidget(drawn);
        right->addWidget(makeLayers());
        m_form = new Form(shell);
        // (A drag of a value is one undo step.)
        m_form->onDone = [this] {
            if (map.land() && map.land()->changing() && !map.dragging()) map.land()->endChange();
        };
        right->addWidget(m_form);
        right->setSizes({200, 210, 330});
        split->addWidget(right);
        split->setStretchFactor(0, 1);
        split->setSizes({820, 330});
        split->setChildrenCollapsible(false);
        layout->addWidget(split, 1);

        m_since.start();
        shell.every(0.05, this, [this] {
            // (Nothing is looked for, read or computed before it is opened.)
            if (!m_shell.panelVisible("world") && !map.baking()) return void(m_since.restart());
            map.update(float(m_since.restart()) / 1000.0f);
            if (m_useBiomes && !map.baking()) { // (a new world's first bake is over)
                const auto biomes = *std::exchange(m_useBiomes, std::nullopt);
                if (!map.bad()) useScene(biomes);
            }
            refresh();
        });
    }

    void refresh()
    {
        const auto* land = map.land();
        const bool drawing = land && map.tool().kind != ToolKind::Select;
        fillWorlds();
        for (QWidget* w : std::initializer_list<QWidget*>{m_save, m_undo, m_redo, m_bake, m_tools}) w->setEnabled(land != nullptr);
        m_new->setEnabled(m_world->isEnabled()); // (another world opens: not with unsaved changes)
        m_again->setVisible(map.changedOnDisk());
        m_status->setText(text(map.status()));
        m_status->setToolTip(m_status->text());
        m_status->setStyleSheet("color: " + (map.bad() ? colors::kError : colors::kDim).name());
        m_help->setText(land ? map.help() : "Choose a world above, or create one with New. Worlds are stored in the project's assets/worlds folder.");
        if (land) {
            m_save->setEnabled(land->unsaved());
            m_undo->setEnabled(land->canUndo());
            m_redo->setEnabled(land->canRedo());
            m_bake->setText(map.baking() ? "Stop" : "Bake");
            m_bake->setDefault(!map.baking()); // (drawn as the main button)
            for (const auto& [b, t] : m_toolButtons) {
                b->setChecked(map.tool().kind == t.kind && (t.kind != ToolKind::Feature || map.tool().type == t.type));
                if (t.kind == ToolKind::Region) b->setVisible(!land->recipe().biomes.empty());
                if (t.kind == ToolKind::Feature && t.type == LandFeature::Type::Lake) b->setEnabled(land->recipe().seaLevel != ve::worldgen::kNoSea);
            }
        }
        m_shape->setVisible(drawing && !(map.tool().kind == ToolKind::Feature && map.tool().type == LandFeature::Type::Valley));
        m_shape->setCurrentIndex(m_shape->findData(int(map.tool().shape)));
        m_biome->setVisible(drawing && map.tool().kind == ToolKind::Region);
        m_biome->setCurrentText(text(map.regionBiome));
        fillList();
        fillLayers();
        fillForm();
        m_view->update();
    }

private:
    /// The recipe's layers: what is done to the drawn land, from the top down.
    QWidget* makeLayers()
    {
        m_layerBox = new QWidget;
        auto* layout = new QVBoxLayout(m_layerBox);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(3);
        auto* bar = new QHBoxLayout;
        bar->setContentsMargins(8, 0, 0, 0);
        auto* title = new QLabel("Layers");
        title->setToolTip("Steps applied to the drawn land when it is baked, from top to bottom.\nErosion affects the layers above it.");
        bar->addWidget(title);
        bar->addStretch(1);
        const auto button = [&](const char* name, const char* label, const char* tip, std::function<void()> run) {
            auto* b = new QToolButton;
            b->setObjectName(name);
            b->setText(QString::fromUtf8(label));
            b->setToolTip(tip);
            bar->addWidget(b);
            connect(b, &QToolButton::clicked, this, [this, run] {
                run();
                refresh();
            });
            return b;
        };
        m_layerUp = button("layerUp", "\u2191", "Moves the layer up, to be applied earlier.", [this] { map.moveLayer(-1); });
        m_layerDown = button("layerDown", "\u2193", "Moves the layer down, to be applied later.", [this] { map.moveLayer(1); });
        auto* add = button("layerAdd", "Add \u25be", "Adds a layer.", [] {});
        auto* menu = new QMenu(add);
        menu->setToolTipsVisible(true);
        for (const ve::worldgen::LayerType& type : ve::worldgen::layerTypes()) {
            QAction* a = menu->addAction(text(type.label), this, [this, op = type.op] {
                map.addLayer(op);
                refresh();
            });
            a->setData(text(type.op));
        }
        connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            for (QAction* a : menu->actions()) {
                const std::string op = a->data().toString().toStdString(), wrong = map.cantAdd(op);
                a->setEnabled(wrong.empty());
                a->setToolTip(text(wrong.empty() ? ve::worldgen::layerType(op)->help : wrong));
            }
        });
        add->setMenu(menu);
        add->setPopupMode(QToolButton::InstantPopup);
        layout->addLayout(bar);
        m_layers = new QTreeWidget;
        m_layers->setObjectName("worldLayers");
        m_layers->setHeaderHidden(true);
        m_layers->setRootIsDecorated(false);
        m_layers->setColumnCount(2);
        m_layers->header()->setStretchLastSection(false);
        m_layers->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_layers->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        connect(m_layers, &QTreeWidget::itemSelectionChanged, this, [this] {
            const auto rows = m_layers->selectedItems();
            if (!m_filling && map.land() && !rows.isEmpty()) map.pickLayer(m_layers->indexOfTopLevelItem(rows.first()));
        });
        connect(m_layers, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* row) {
            if (!m_filling) map.enableLayer(m_layers->indexOfTopLevelItem(row), row->checkState(0) == Qt::Checked);
        });
        layout->addWidget(m_layers, 1);
        return m_layerBox;
    }

    void fillLayers()
    {
        const auto layers = map.layers();
        const int selected = map.land() ? map.land()->selectedLayer() : -1;
        m_layerBox->setEnabled(map.land() != nullptr);
        m_layerUp->setEnabled(selected > 0);
        m_layerDown->setEnabled(selected >= 0 && size_t(selected) + 1 < layers.size());
        m_filling = true;
        while (m_layers->topLevelItemCount() > int(layers.size())) delete m_layers->takeTopLevelItem(m_layers->topLevelItemCount() - 1);
        for (int i = 0; i < int(layers.size()); ++i) {
            const auto& layer = layers[size_t(i)];
            QTreeWidgetItem* row = m_layers->topLevelItem(i);
            if (!row) {
                row = new QTreeWidgetItem(m_layers);
                row->setToolTip(0, "Includes this layer when baking.");
                row->setForeground(1, colors::kDim);
            }
            if (row->text(0) != text(layer.name)) row->setText(0, text(layer.name));
            if (row->text(1) != text(layer.kind)) row->setText(1, text(layer.kind));
            const Qt::CheckState on = layer.on ? Qt::Checked : Qt::Unchecked;
            if (row->data(0, Qt::CheckStateRole).isNull() || row->checkState(0) != on) row->setCheckState(0, on);
            if (row->isSelected() != (i == selected)) {
                row->setSelected(i == selected);
                if (i == selected) m_layers->scrollToItem(row);
            }
        }
        m_filling = false;
    }

    void useScene(const std::vector<std::string>& biomes = {})
    {
        useWorldInScene(m_shell, map, biomes);
        if (auto* terrain = ve::Terrain::find(m_shell.engine().scene())) m_shell.editor().bakeTerrainMaps(*terrain, true);
    }

    void fillWorlds()
    {
        const auto* land = map.land();
        m_world->setEnabled(!(land && land->unsaved()) && !map.baking());
        if (m_world->view()->isVisible()) return;
        QStringList names;
        for (const auto& world : map.worlds()) names << text(world.filename().string());
        const QString now = land ? text(land->folder().filename().string()) : QString();
        if (names != m_worldNames) {
            m_worldNames = names;
            m_world->clear();
            m_world->addItems(names);
        }
        if (m_world->currentText() != now || !land) m_world->setCurrentIndex(land ? int(names.indexOf(now)) : -1);
        m_world->setPlaceholderText(names.isEmpty() ? "No worlds in assets/worlds" : "Choose a world");
    }

    void fillList()
    {
        const auto entries = map.entries();
        std::string now;
        for (const auto& e : entries) now += e.name + "\f" + e.kind + "\f" + std::to_string(e.colour) + "\n";
        m_filling = true;
        if (now != m_listed) {
            m_listed = now;
            m_list->clear();
            for (const auto& e : entries) {
                auto* row = new QTreeWidgetItem(m_list, {text(e.name), text(e.kind)});
                row->setIcon(0, patch(e.colour));
                row->setForeground(1, colors::kDim);
            }
            QStringList biomes;
            if (map.land())
                for (const auto& [value, name] : map.land()->recipe().biomes) biomes << text(name);
            m_biome->clear();
            m_biome->addItems(biomes);
            m_biome->setCurrentText(text(map.regionBiome));
        }
        const bool nothing = map.land() && entries.empty();
        m_list->setVisible(!nothing);
        m_listHint->setVisible(nothing);
        const LandItem selected = map.land() ? map.land()->selected() : LandItem{};
        for (size_t i = 0; i < entries.size(); ++i) {
            QTreeWidgetItem* row = m_list->topLevelItem(int(i));
            if (const bool on = entries[i].item == selected; row->isSelected() != on) {
                row->setSelected(on);
                if (on) m_list->scrollToItem(row);
            }
        }
        m_filling = false;
    }

    void fillForm()
    {
        const LandItem item = map.land() ? map.land()->selected() : LandItem{};
        const int layer = map.land() ? map.land()->selectedLayer() : -1;
        const std::vector<WorldMap::Setting> settings = map.settings();
        std::string now = map.land() ? map.land()->folder().string() + (item.region ? "r" : "f") + std::to_string(item.index) + "l" + std::to_string(layer) : "none";
        for (const auto& s : settings) {
            now += "\n" + s.section + "\f" + s.label + "\f" + s.field.name + "\f" + s.field.tooltip;
            for (const std::string& n : s.field.enumNames) now += "\f" + n;
            now += "\f" + s.standard.dump();
        }
        if (!item && layer < 0) {
            now += map.sceneUsesIt() ? "\nmaps" + streamingRows(m_shell) : "\nuse";
            for (const std::string& f : map.findings()) now += "\n" + f;
        }
        if (now == m_formed || (m_form->busy() && map.land() && map.land()->changing())) return m_form->refresh();
        m_formed = now;
        m_form->clear();
        if (!map.land()) return;
        // (Rows outlive what they are about until the next refresh.)
        const auto valid = [this, item, layer] { return map.land() && map.land()->selected() == item && map.land()->selectedLayer() == layer; };
        std::string section;
        const auto rename = [&] {
            m_form->addValue({.label = "Name", .field = {.name = "land.name", .kind = ve::FieldKind::String,
                                                           .tooltip = layer >= 0 ? "Name of the layer. It also sets the random pattern, so renaming moves its hills or dunes." : "Name shown on the map."},
                              .get = [this, valid, item, layer] {
                                  if (!valid()) return Json();
                                  return Json(layer >= 0 ? map.layers()[size_t(layer)].name : map.land()->land().features[size_t(item.index)].name);
                              },
                              .set = [this, valid](const Json& v) {
                                  if (valid()) map.rename(v.get<std::string>());
                              }});
        };
        bool named = layer < 0 && (!item || item.region);
        for (const auto& s : settings) {
            if (s.section != section) m_form->addSection(text(section = s.section));
            if (!std::exchange(named, true)) rename();
            ve::FieldInfo field = s.field;
            field.name = "land." + field.name;
            m_form->addValue({.label = text(s.label), .field = std::move(field),
                              .get = [this, valid, s] { return valid() ? map.value(s) : Json(); },
                              .set = [this, valid, s](const Json& v) {
                                  if (!valid()) return;
                                  if (!map.land()->changing()) map.land()->beginChange();
                                  map.change(s, v);
                              },
                              .standard = s.standard.is_null() ? std::nullopt : std::optional(s.standard)});
            if (s.wrong) m_form->addText([tip = text(s.field.tooltip)] { return tip; }, true);
        }
        if (layer >= 0) {
            m_form->addHint("Without conditions, the layer covers the whole map.");
            m_form->addButtons({{"Remove", "Removes this layer.", [this] { map.removeSelected(); }}});
            return m_form->refresh();
        }
        if (item) {
            if (item.region) m_form->addHint("Drawn over the regions listed before it.");
            m_form->addButtons({{"Remove", "Removes the selection (Delete on the map).", [this] { map.removeSelected(); }}});
            return m_form->refresh();
        }
        if (!map.findings().empty()) {
            m_form->addSection("Bake report");
            for (const std::string& f : map.findings()) m_form->addText([f = text(f)] { return f; }, true);
        }
        m_form->addHint("Select a feature, region or layer to edit it.");
        if (map.sceneUsesIt()) {
            addTerrainMaps(m_shell, *m_form);
            addStreaming(m_shell, *m_form, m_streaming);
        } else {
            m_form->addSection("Open scene");
            m_form->addText([this] { return map.baked() ? QString("The open scene doesn't use this world.") : QString("The open scene doesn't use this world. Bake the world first to use it."); });
            m_form->addButtons({{"Use in the open scene", "Applies this world's ground, size and biomes to the scene's terrain, or adds a terrain. This can be undone.",
                                 [this] { useScene(); }, [this] { return map.baked() && !map.baking() && m_shell.editor().mode() == ve::Editor::Mode::Edit; }}});
        }
        m_form->refresh();
    }

    Shell& m_shell;
    QComboBox *m_world, *m_shape, *m_biome;
    QPushButton *m_new, *m_save, *m_undo, *m_redo, *m_bake, *m_again;
    QLabel *m_status, *m_help, *m_listHint;
    QWidget* m_tools;
    std::vector<std::pair<QToolButton*, WorldMap::Tool>> m_toolButtons;
    MapView* m_view;
    QTreeWidget *m_list, *m_layers;
    QWidget* m_layerBox;
    QToolButton *m_layerUp, *m_layerDown;
    Form* m_form;
    QElapsedTimer m_since;
    StreamingChoice m_streaming;
    std::optional<std::vector<std::string>> m_useBiomes; ///< The new world goes into the scene once it is baked, with these biome files.
    QStringList m_worldNames;
    std::string m_listed, m_formed; ///< what the list and the form were filled for
    bool m_filling = false;

public:
    WorldMap map; ///< (Made last, so it ends first: the widgets only refer to it.)
};

} // namespace

WorldMap* worldMap(Shell& shell)
{
    auto* panel = static_cast<WorldPanel*>(shell.panel("world"));
    return panel ? &panel->map : nullptr;
}

void addWorldBuilder(Shell& shell)
{
    QPointer<WorldPanel> made;
    const auto map = [&shell] { return static_cast<WorldPanel*>(shell.panel("world")); };
    const auto can = [map](bool (ve::worldgen::LandEditor::*what)() const) {
        return [map, what] {
            const auto* land = map()->map.land();
            return land && (land->*what)();
        };
    };
    using Land = ve::worldgen::LandEditor;
    shell.addPanel({.id = "world", .title = "World Builder", .area = Area::Window,
                    .make = [&made](Shell& s) {
                        made = new WorldPanel(s);
                        return made.data();
                    },
                    .size = {1180, 800},
                    .commands = {{"scene.save", [map] { map()->map.save(); }, can(&Land::unsaved)},
                                 {"edit.undo", [map] { map()->map.undo(); }, can(&Land::canUndo)},
                                 {"edit.redo", [map] { map()->map.redo(); }, can(&Land::canRedo)}}});
    shell.addCommand({.id = "scene.world", .menu = "Scene", .text = "World Builder", .tip = "Design large terrains on a map: hills, valleys, lakes and biomes.", .run = [&shell] { shell.showPanel("world"); }});
    // (Its changes are asked about before the program ends.)
    shell.editor().addDocument({.title = "World Builder",
                                .unsaved = [panel = made] { return panel && panel->map.land() && panel->map.land()->unsaved(); },
                                .save = [panel = made] { return !panel || panel->map.save(); }});
}

} // namespace veditor

#else

namespace veditor {
void addWorldBuilder(Shell&) {}
} // namespace veditor

#endif
