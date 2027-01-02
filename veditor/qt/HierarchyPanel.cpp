// The hierarchy: the scene's objects as a tree. It follows the scene (looked
// at a few times a second) rather than being told about every change.

#include "Shell.hpp"
#include "Theme.hpp"

#include <ve/audio/Ambience.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/audio/Music.hpp>
#include <ve/core/Engine.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/ProbePlacement.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/world/WaterBody.hpp>
#include <ve/world/WaterSurface.hpp>
#include <vfx/Area.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>
#include <vfx/SceneEnvironment.hpp>
#include <vfx/Water.hpp>

#include <QDropEvent>
#include <QHash>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <typeinfo>

namespace veditor {

namespace {

quint64 idOf(const QTreeWidgetItem* item) { return item ? item->data(0, Qt::UserRole).toULongLong() : 0; }

template <class... T, class From>
bool isAny(const From& o) { return (dynamic_cast<const T*>(&o) || ...); }

/// Icons for what an object has. With several, the first of these is shown.
constexpr const char* kPartIcons[] = {"camera", "spline", "cube", "effect", "light", "sound", "probe", "empty"};

/// The place in kPartIcons of a component's icon.
size_t partIcon(const ve::Component& c)
{
    // (By the name of its class, as a game's own classes go and come back when its code is loaded.)
    static std::map<std::string, size_t, std::less<>> known;
    const char* name = typeid(c).name();
    if (const auto it = known.find(name); it != known.end()) return it->second;
    const size_t at = isAny<ve::Camera>(c)                                                                           ? 0
                      : isAny<ve::Spline>(c)                                                                         ? 1
                      : isAny<ve::MeshRenderer, ve::PrimitiveRenderer, ve::ModelInstance>(c)                         ? 2
                      : isAny<vfx::ParticleEmitter, vfx::EffectPlayer, vfx::Fire, vfx::AreaEffect>(c)                ? 3
                      : isAny<ve::PointLight, ve::SpotLight, ve::DirectionalLight>(c)                                ? 4
                      : isAny<ve::AudioSource, ve::AudioZone, ve::MusicPlayer, ve::MusicZone, ve::AmbiencePlayer>(c) ? 5
                      : isAny<ve::ReflectionProbe, ve::ReflectionProbeGrid>(c)                                       ? 6
                                                                                                                     : 7;
    return known.emplace(name, at).first->second;
}

/// The icon of an object that is something by itself, else null.
const char* ownIcon(const ve::GameObject& o)
{
    if (typeid(o) == typeid(ve::GameObject)) return nullptr;
    if (isAny<ve::Terrain>(o)) return "terrain";
    if (isAny<ve::River, ve::Lake, ve::WaterSurface, vfx::Water>(o)) return "water";
    if (isAny<ve::Foliage, ve::GrassLayer>(o)) return "plant";
    if (isAny<vfx::SceneEnvironment>(o)) return "environment";
    return nullptr;
}

class Tree : public QTreeWidget {
public:
    explicit Tree(Shell& shell) : m_shell(shell), m_editor(shell.editor())
    {
        setHeaderHidden(true);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setDragDropMode(QAbstractItemView::InternalMove);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setUniformRowHeights(true);
        setIndentation(16);
        setIconSize({14, 14});
    }

    /// Whether rows are being dragged.
    bool dragging() const { return state() == DraggingState; }
    std::function<void()> onMoved; ///< Objects were put somewhere else.

protected:
    void dropEvent(QDropEvent* event) override
    {
        // The scene is changed, and the tree follows it.
        QTreeWidgetItem* target = itemAt(event->position().toPoint());
        const DropIndicatorPosition where = dropIndicatorPosition();
        if (target && where != OnItem) target = target->parent(); // (between two: next to them)
        std::vector<uint64_t> ids;
        for (const QTreeWidgetItem* item : selectedItems()) ids.push_back(idOf(item));
        m_editor.moveUnder(ids, target ? m_shell.engine().scene().findById(idOf(target)) : nullptr);
        event->setDropAction(Qt::IgnoreAction);
        event->accept();
        if (onMoved) onMoved();
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Delete) m_editor.deleteSelection();
        else if (event->key() == Qt::Key_Escape) m_editor.select(nullptr);
        else QTreeWidget::keyPressEvent(event);
    }

private:
    Shell& m_shell;
    ve::Editor& m_editor;
};

class HierarchyPanel : public QWidget {
public:
    explicit HierarchyPanel(Shell& shell) : m_shell(shell), m_editor(shell.editor())
    {
        m_filter = new QLineEdit;
        m_filter->setObjectName("hierarchyFilter");
        m_filter->setPlaceholderText("Search by name, or t:Light");
        m_filter->setToolTip("Finds objects by name. Type t: to search by type instead, such as t:light for every light.");
        m_filter->setClearButtonEnabled(true);
        m_filter->setMaxLength(63);
        m_tree = new Tree(shell);
        m_tree->setObjectName("hierarchyTree");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 6, 6, 0);
        layout->setSpacing(6);
        layout->addWidget(m_filter);
        layout->addWidget(m_tree, 1);

        connect(m_filter, &QLineEdit::textChanged, this, [this](const QString& text) {
            m_editor.setHierarchyFilter(text.toStdString());
            refresh();
        });
        connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] { selectInScene(); });
        connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) { rename(item); });
        connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item) { renamed(item); });
        connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& at) { menu(at); });
        m_tree->onMoved = [this] { refresh(); };
        shell.every(0.2, this, [this] { refresh(); });
        shell.every(0.03, this, [this] { followSelection(); });
    }

private:
    /// What a row shows of an object.
    struct Row {
        quint64 id, parent;
        QString name;
        int look; ///< 0 = plain, 1 = prefab instance, 2 = switched off, 3 = made by code
        const char* icon;
        bool operator==(const Row&) const = default;
    };

    ve::Scene& scene() { return m_shell.engine().scene(); }

    Row rowOf(ve::GameObject& o, quint64 parent)
    {
        const char* icon = ownIcon(o);
        if (!icon) {
            size_t part = std::size(kPartIcons) - 1;
            for (const auto& c : o.components())
                if (!c->isRemoved()) part = std::min(part, partIcon(*c));
            icon = kPartIcons[part];
        }
        const int look = !o.persistent ? 3 : !o.activeSelf() ? 2 : o.getComponent<ve::PrefabInstance>() ? 1 : 0;
        return {o.id(), parent, QString::fromStdString(o.name()), look, icon};
    }

    void collect(ve::GameObject& o, quint64 parent, std::vector<Row>& out)
    {
        if (o.isDestroyed() || o.hideInHierarchy) return;
        const bool shown = o.persistent || m_editor.codeObjectsShown();
        if (shown) out.push_back(rowOf(o, parent)); // (the saved parts of a hidden code object move up)
        for (ve::Transform* child : o.transform().children()) collect(child->gameObject(), shown ? o.id() : parent, out);
    }

    void refresh()
    {
        if (m_editing || m_tree->dragging()) return; // (not while a row is being held)
        std::vector<Row> rows;
        const bool filtered = !m_filter->text().trimmed().isEmpty();
        for (const auto& o : scene().objects()) {
            if (filtered) {
                if (o->isDestroyed() || o->hideInHierarchy || (!o->persistent && !m_editor.codeObjectsShown())) continue;
                if (m_editor.matchesHierarchyFilter(*o)) rows.push_back(rowOf(*o, 0));
            } else if (!o->transform().parent()) {
                collect(*o, 0, rows);
            }
        }
        if (rows == m_rows) return;
        const QSignalBlocker quiet(m_tree);
        const bool same = rows.size() == m_rows.size() && std::equal(rows.begin(), rows.end(), m_rows.begin(), [](const Row& a, const Row& b) { return a.id == b.id && a.parent == b.parent; });
        if (!same) {
            // Another structure: made again, with what was open still open.
            QSet<quint64> open;
            for (auto it = m_items.cbegin(); it != m_items.cend(); ++it)
                if (it.value()->isExpanded()) open.insert(it.key());
            m_tree->setUpdatesEnabled(false);
            m_tree->clear();
            m_items.clear();
            QList<QTreeWidgetItem*> top;
            for (const Row& r : rows) {
                QTreeWidgetItem* parent = m_items.value(r.parent);
                auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem;
                item->setData(0, Qt::UserRole, r.id);
                m_items[r.id] = item;
                if (!parent) top << item;
            }
            m_tree->addTopLevelItems(top);
            for (const quint64 id : open)
                if (QTreeWidgetItem* item = m_items.value(id)) item->setExpanded(true);
            m_tree->setUpdatesEnabled(true);
            m_shown.clear(); // (selects them again)
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            const Row& r = rows[i];
            if (same && r == m_rows[i]) continue;
            QTreeWidgetItem* item = m_items[r.id];
            const QColor tint = r.look == 1 ? colors::kPrefab : r.look == 2 ? colors::kInactive : r.look == 3 ? colors::kDim : colors::kText;
            item->setText(0, r.name);
            item->setForeground(0, tint);
            item->setIcon(0, icon(r.icon, r.look == 0 ? colors::kDim : tint));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled | (r.look != 3 ? Qt::ItemIsDragEnabled | Qt::ItemIsEditable : Qt::NoItemFlags));
        }
        m_rows = std::move(rows);
        followSelection();
    }

    /// Selected in the view, by undo...: the tree shows it.
    void followSelection()
    {
        std::vector<quint64> now;
        for (const ve::GameObject* o : m_editor.selection()) now.push_back(o->id());
        if (now == m_shown) return;
        m_shown = now;
        const QSignalBlocker quiet(m_tree);
        m_tree->clearSelection();
        QTreeWidgetItem* active = nullptr;
        for (const quint64 id : now)
            if (QTreeWidgetItem* item = m_items.value(id)) {
                item->setSelected(true);
                active = item;
            }
        if (active) {
            m_tree->setCurrentItem(active, 0, QItemSelectionModel::NoUpdate);
            m_tree->scrollToItem(active);
        }
    }

    void selectInScene()
    {
        std::vector<ve::GameObject*> objects;
        ve::GameObject* active = nullptr;
        for (const QTreeWidgetItem* item : m_tree->selectedItems())
            if (ve::GameObject* o = scene().findById(idOf(item))) (item == m_tree->currentItem() ? active = o : objects.emplace_back(o));
        if (active) objects.push_back(active); // (the last one clicked is the active one)
        m_editor.selectMany(objects);
        m_shown.clear();
        for (const ve::GameObject* o : m_editor.selection()) m_shown.push_back(o->id());
    }

    void rename(QTreeWidgetItem* item)
    {
        if (!item || !(item->flags() & Qt::ItemIsEditable)) return;
        m_editing = true;
        m_tree->editItem(item);
        // (Closed without a change: no itemChanged.)
        connect(m_tree->itemDelegate(), &QAbstractItemDelegate::closeEditor, this, [this] { m_editing = false; }, Qt::SingleShotConnection);
    }

    void renamed(QTreeWidgetItem* item)
    {
        if (!m_editing) return;
        ve::GameObject* o = scene().findById(idOf(item));
        const std::string name = item->text(0).trimmed().toStdString();
        if (!o || name.empty() || name == o->name()) return;
        m_editor.select(o);
        m_editor.beginChange();
        o->setName(name);
        m_editor.endChange("Rename");
    }

    void menu(const QPoint& at)
    {
        QMenu menu;
        if (QTreeWidgetItem* item = m_tree->itemAt(at)) {
            menu.addAction("Rename", [this, item] { rename(item); })->setEnabled(bool(item->flags() & Qt::ItemIsEditable));
            for (const char* id : {"edit.duplicate", "edit.delete", "edit.group"}) menu.addAction(m_shell.action(id));
            ve::GameObject* o = scene().findById(idOf(item));
            if (o && !o->persistent && ve::TypeRegistry::get().of(*o)) {
                menu.addSeparator();
                menu.addAction("Keep in scene", [this, id = o->id()] {
                    if (ve::GameObject* made = scene().findById(id)) m_editor.makePersistent(*made);
                })->setToolTip("This object was created by the game's code. Keeping it saves it with the scene.");
            }
        } else {
            menu.addAction(m_shell.action("create.Empty"));
        }
        m_shell.refreshCommands();
        menu.exec(m_tree->viewport()->mapToGlobal(at));
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    QLineEdit* m_filter;
    Tree* m_tree;
    std::vector<Row> m_rows;
    QHash<quint64, QTreeWidgetItem*> m_items;
    std::vector<quint64> m_shown; ///< the selection the tree shows
    bool m_editing = false;
};

} // namespace

void addHierarchy(Shell& shell)
{
    shell.addPanel({.id = "hierarchy", .title = "Hierarchy", .area = Area::Left, .make = [](Shell& s) { return new HierarchyPanel(s); }});
}

} // namespace veditor
