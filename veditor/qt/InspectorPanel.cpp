// The inspector: the selection's name, transform, and the fields of its class
// and components, made from the types' reflection (so a project's own
// components show up by themselves). With several objects selected it shows
// what they share, and an edit reaches them all.

#include "Fields.hpp"
#include "Form.hpp"
#include "Picker.hpp"
#include "Shell.hpp"
#include "Theme.hpp"

#include <ve/core/Engine.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/MissingType.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Scene.hpp>

#include <QCheckBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <set>

namespace veditor {

namespace {

using ve::Component;
using ve::GameObject;
using ve::Json;
using ve::TypeInfo;

/// Which class or component of the selected objects a section is about. Not a pointer:
/// an edit can make an object's components again.
struct Subject {
    const TypeInfo* type = nullptr;
    int nth = -1; ///< the n-th component of that type; -1 = the object itself

    /// It on `object`, or null.
    void* on(GameObject& object) const
    {
        if (nth < 0) return &object;
        return component(object);
    }
    Component* component(GameObject& object) const
    {
        int left = nth;
        for (const auto& c : object.components())
            if (!c->isRemoved() && ve::TypeRegistry::get().of(*c) == type && left-- == 0) return c.get();
        return nullptr;
    }
    bool operator==(const Subject&) const = default;
};

class InspectorPanel : public QWidget {
public:
    explicit InspectorPanel(Shell& shell) : m_shell(shell), m_editor(shell.editor())
    {
        m_scroll = new QScrollArea;
        m_scroll->setWidgetResizable(true);
        m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_scroll);
        rebuild();
        shell.every(0.05, this, [this] { refresh(); });
    }

private:
    /// What the widgets were made for: something else is selected or it has other components: make them again.
    struct Shape {
        std::vector<quint64> ids;
        std::vector<Subject> subjects;
        std::string prefab;
        bool saved = true;
        bool operator==(const Shape&) const = default;
    };
    struct Bound {
        FieldWidget* widget;
        std::function<Json(GameObject&)> get;
        bool mixed = false;
    };

    std::vector<GameObject*> objects() const { return m_editor.selection(); }

    Shape shapeNow() const
    {
        Shape s;
        const std::vector<GameObject*> all = objects();
        for (const GameObject* o : all) s.ids.push_back(o->id());
        if (all.empty()) return s;
        GameObject& active = *all.back();
        s.saved = active.persistent;
        auto& types = ve::TypeRegistry::get();
        const TypeInfo* type = types.of(active);
        if (type && std::all_of(all.begin(), all.end(), [&](GameObject* o) { return types.of(*o) == type; })) s.subjects.push_back({type, -1});
        std::map<const TypeInfo*, int> seen;
        for (const auto& c : active.components()) {
            const TypeInfo* t = c->isRemoved() ? nullptr : types.of(*c);
            if (!t) continue;
            const Subject subject{t, seen[t]++};
            if (std::all_of(all.begin(), all.end(), [&](GameObject* o) { return subject.component(*o); })) s.subjects.push_back(subject);
        }
        if (all.size() == 1 && active.persistent)
            if (GameObject* root = ve::prefab::instanceRootOf(active)) s.prefab = root->getComponent<ve::PrefabInstance>()->prefab;
        return s;
    }

    bool busy() const
    {
        return m_editor.changing() || std::any_of(m_bound.begin(), m_bound.end(), [](const Bound& b) { return b.widget->busy(); });
    }

    void refresh()
    {
        const Shape now = shapeNow();
        if (now != m_shape) {
            if (now.ids == m_shape.ids && busy()) return; // (an edit in progress made components again: when it's done)
            rebuild();
            return;
        }
        const std::vector<GameObject*> all = objects();
        if (all.empty()) return;
        for (Bound& b : m_bound) {
            const Json value = b.get(*all.back());
            const bool mixed = std::any_of(all.begin(), all.end() - 1, [&](GameObject* o) { return b.get(*o) != value; });
            b.widget->show(value, mixed);
            if (mixed == b.mixed) continue;
            b.mixed = mixed;
            if (auto* label = qobject_cast<QLabel*>(b.widget->property("label").value<QObject*>())) label->setStyleSheet(mixed ? "color: " + colors::kMixed.name() : QString());
        }
        if (!m_name->hasFocus()) m_name->setText(QString::fromStdString(all.back()->name()));
        m_active->setChecked(all.back()->activeSelf());
        for (auto& [subject, box] : m_enabled)
            if (const Component* c = subject.component(*all.back())) box->setChecked(c->enabled);
    }

    /// One change of the whole selection, as one undo step.
    void change(const std::string& label, const std::function<void(GameObject&)>& fn, bool moved = false)
    {
        m_editor.beginChange();
        for (GameObject* o : objects()) fn(*o);
        m_editor.endChange(label, moved);
    }

    /// Connects a widget to a value every selected object has.
    void bind(FieldWidget* widget, const std::string& label, std::function<Json(GameObject&)> get, std::function<void(GameObject&, const Json&)> set, bool moved = false)
    {
        widget->onChange = [this, get, set](const Json& value) {
            const std::vector<GameObject*> all = objects();
            if (all.empty()) return;
            m_editor.beginChange();
            const Json before = get(*all.back());
            for (GameObject* o : all) {
                Json mine = value;
                // Vectors: only the elements that were changed (dragging X lines up X, the rest stay).
                if (value.is_array() && before.is_array() && value.size() == before.size() && value.size() <= 4) {
                    const Json own = get(*o);
                    if (own.is_array() && own.size() == value.size())
                        for (size_t i = 0; i < value.size(); ++i)
                            if (value[i] == before[i]) mine[i] = own[i];
                }
                set(*o, mine);
            }
        };
        const std::string count = objects().size() > 1 ? " (" + std::to_string(objects().size()) + " objects)" : "";
        widget->onDone = [this, label = label + count, moved] { m_editor.endChange(label, moved); };
        m_bound.push_back({widget, std::move(get)});
    }

    void rebuild()
    {
        const int scrolled = m_scroll->verticalScrollBar() ? m_scroll->verticalScrollBar()->value() : 0;
        const bool sameObjects = m_shape.ids == shapeNow().ids;
        if (!sameObjects && m_editor.changing()) m_editor.endChange("Edit");
        m_shape = shapeNow();
        m_bound.clear();
        m_enabled.clear();
        auto* page = new QWidget;
        m_page = new QVBoxLayout(page);
        m_page->setContentsMargins(0, 0, 0, 0);
        m_page->setSpacing(0);
        const std::vector<GameObject*> all = objects();
        if (all.empty()) {
            auto* hint = new QLabel("Nothing selected.\nClick an object in the view or the hierarchy.");
            hint->setObjectName("dim");
            hint->setAlignment(Qt::AlignCenter);
            hint->setContentsMargins(20, 40, 20, 20);
            m_page->addWidget(hint);
        } else {
            addObject(all);
            if (!m_shape.prefab.empty()) addPrefab();
            addTransform();
            for (const Subject& s : m_shape.subjects)
                if (s.nth >= 0 || !s.type->fields.empty()) addSubject(s, all);
            addAddButton(all);
        }
        m_page->addStretch(1);
        m_scroll->setWidget(page); // (deletes the old one)
        if (sameObjects) m_scroll->verticalScrollBar()->setValue(scrolled);
        if (!all.empty()) refresh();
    }

    void addObject(const std::vector<GameObject*>& all)
    {
        auto* top = new QWidget;
        auto* grid = new QGridLayout(top);
        grid->setContentsMargins(10, 10, 10, 8);
        m_active = new QCheckBox;
        m_active->setToolTip("Whether it is in the game: off, nothing of it is drawn or runs");
        m_name = new QLineEdit;
        m_name->setObjectName("objectName");
        grid->addWidget(m_active, 0, 0);
        grid->addWidget(m_name, 0, 1);
        grid->setColumnStretch(1, 1);
        connect(m_active, &QCheckBox::clicked, this, [this](bool on) { change(on ? "Activate" : "Deactivate", [on](GameObject& o) { o.setActive(on); }); });
        m_name->setEnabled(all.size() == 1);
        connect(m_name, &QLineEdit::returnPressed, m_name, [edit = m_name] { edit->clearFocus(); }, Qt::QueuedConnection);
        connect(m_name, &QLineEdit::editingFinished, this, [this] {
            const std::string name = m_name->text().toStdString();
            GameObject* o = m_editor.selected();
            if (o && !name.empty() && name != o->name()) change("Rename", [&](GameObject& each) { each.setName(name); });
        });
        const TypeInfo* type = ve::TypeRegistry::get().of(*all.back());
        QString about = all.size() > 1 ? QString("%1 objects. Values that differ are in amber.").arg(all.size()) : type ? QString::fromStdString(type->name) : QString("Unregistered class");
        if (const auto* missing = ve::MissingType::ofObject(*all.back())) about = "Missing class: " + QString::fromStdString(missing->typeName()) + ". Its data is kept.";
        if (!all.back()->persistent) about += "  -  made by the game's code, not saved in the scene";
        auto* label = new QLabel(about);
        label->setObjectName("dim");
        label->setWordWrap(true);
        grid->addWidget(label, 1, 1);
        m_page->addWidget(top);
    }

    /// The top object of the prefab instance the selection is part of.
    GameObject* prefabRoot() const
    {
        GameObject* o = m_editor.selected();
        return o ? ve::prefab::instanceRootOf(*o) : nullptr;
    }

    void addPrefab()
    {
        auto* section = new Section("Prefab", m_closed);
        auto* path = new QLabel(QString::fromStdString(m_shape.prefab));
        path->setWordWrap(true);
        path->setStyleSheet("color: " + colors::kPrefab.name());
        section->addWide(path);
        auto* row = new QWidget;
        auto* buttons = new QHBoxLayout(row);
        buttons->setContentsMargins(0, 0, 0, 0);
        auto button = [&](const char* text, const char* tip, auto fn) {
            auto* b = new QPushButton(text);
            b->setToolTip(tip);
            buttons->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, fn] {
                if (GameObject* root = prefabRoot()) fn(*root);
            }, Qt::QueuedConnection); // (it makes the object, and this button, again)
            return b;
        };
        const bool generated = ve::prefab::isGenerated(m_shape.prefab);
        button("Apply", generated ? "A tool writes this prefab, and would undo it" : "Writes this instance to the prefab's file: every instance follows", [this](GameObject& root) {
            if (QMessageBox::question(this, "Apply to the prefab", "Write these changes to the prefab's file? Every instance follows, and it can't be undone.") == QMessageBox::Yes) m_editor.applyPrefab(root);
        })->setEnabled(!generated);
        button("Revert", "Drops this instance's own changes", [this](GameObject& root) { m_editor.revertPrefab(root); });
        button("Unpack", "A plain object, no longer linked to the file", [this](GameObject& root) { m_editor.unpackPrefab(root); });
        section->addWide(row);
        m_page->addWidget(section);
    }

    void addTransform()
    {
        auto* section = new Section("Transform", m_closed);
        auto json = [](const glm::vec3& v) { return Json{v.x, v.y, v.z}; };
        auto vec = [](const Json& j) { return glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>()); };
        FieldWidget* position = makeVectorWidget(3, 0.05f);
        position->setObjectName("position");
        section->addRow("Position", position, "From its parent (m)");
        bind(position, "Move", [json](GameObject& o) { return json(o.transform().localPosition()); }, [vec](GameObject& o, const Json& j) { o.transform().setLocalPosition(vec(j)); }, true);
        FieldWidget* rotation = makeVectorWidget(3, 0.5f);
        section->addRow("Rotation", rotation, "From its parent (degrees)");
        // The angles that were typed are kept while they still describe the rotation: the same
        // rotation has others too, and a value jumping to those would be confusing.
        bind(rotation, "Rotate",
             [this, json](GameObject& o) {
                 const glm::quat q = o.transform().localRotation();
                 const auto it = m_angles.find(o.id());
                 if (it != m_angles.end() && glm::abs(glm::dot(glm::quat(glm::radians(it->second)), q)) > 0.99999f) return json(it->second);
                 glm::vec3 degrees = glm::degrees(glm::eulerAngles(q));
                 for (int i = 0; i < 3; ++i) degrees[i] = std::round(degrees[i] * 1000.0f) / 1000.0f;
                 return json(m_angles[o.id()] = degrees);
             },
             [this, vec](GameObject& o, const Json& j) {
                 m_angles[o.id()] = vec(j);
                 o.transform().setLocalRotation(glm::quat(glm::radians(vec(j))));
             },
             true);
        FieldWidget* scale = makeVectorWidget(3, 0.01f, 0.001f, 1000.0f);
        section->addRow("Scale", scale);
        bind(scale, "Scale", [json](GameObject& o) { return json(o.transform().localScale()); }, [vec](GameObject& o, const Json& j) { o.transform().setLocalScale(vec(j)); }, true);
        m_page->addWidget(section);
    }

    void addSubject(const Subject& s, const std::vector<GameObject*>& all)
    {
        const std::string& name = s.type->name;
        auto* section = new Section(QString::fromStdString(name), m_closed);
        if (s.nth >= 0) {
            auto* enabled = new QCheckBox;
            enabled->setToolTip("Whether the component works");
            connect(enabled, &QCheckBox::clicked, this, [this, s, name](bool on) {
                change("Toggle " + name, [&](GameObject& o) {
                    Component* c = s.component(o);
                    if (!c) return;
                    c->enabled = on;
                    if (auto* mesh = dynamic_cast<ve::MeshRenderer*>(c)) mesh->refresh(); // (drawn from the GPU's copy)
                });
            });
            section->bar()->addWidget(enabled);
            m_enabled.emplace_back(s, enabled);
            if (std::all_of(all.begin(), all.end(), [&](GameObject* o) { return s.component(*o)->persistent; })) {
                auto* remove = new QToolButton;
                remove->setText(QString(QChar(0x00d7)));
                remove->setToolTip("Remove the component");
                connect(remove, &QToolButton::clicked, this, [this, s] {
                    change("Remove component", [&](GameObject& o) {
                        if (Component* c = s.component(o)) o.removeComponent(c);
                    });
                });
                section->bar()->addWidget(remove);
            }
        }
        for (const ve::FieldInfo& f : s.type->fields) {
            if (f.hidden) continue;
            if (!f.header.empty()) {
                auto* group = new QLabel(QString::fromStdString(f.header));
                group->setObjectName("fieldGroup");
                section->addWide(group);
            }
            FieldWidget* widget = makeFieldWidget(m_shell, f);
            widget->setObjectName(QString::fromStdString(name + "." + f.name));
            widget->setEnabled(!f.readOnly);
            widget->object = [this, s]() -> const void* {
                GameObject* o = m_editor.selected();
                return o ? s.on(*o) : nullptr;
            };
            section->addRow(readable(f.name), widget, QString::fromStdString(f.tooltip));
            bind(widget, "Edit " + f.name,
                 [s, &f](GameObject& o) {
                     const void* at = s.on(o);
                     return at ? f.get(at) : Json();
                 },
                 [s, &f](GameObject& o, const Json& value) {
                     void* at = s.on(o);
                     if (!at) return;
                     f.set(at, value);
                     if (s.type->onChanged) o.scene().guardHook(&o, "onChanged", [&] { s.type->onChanged(at); });
                 });
        }
        for (const InspectorPart& part : m_shell.inspectorParts(name))
            if (QWidget* widget = part(m_shell, all)) section->addWide(widget);
        m_page->addWidget(section);
    }

    void addAddButton(const std::vector<GameObject*>& all)
    {
        auto* holder = new QWidget;
        auto* layout = new QVBoxLayout(holder);
        layout->setContentsMargins(12, 12, 12, 16);
        auto* add = new QPushButton("Add component");
        add->setEnabled(std::any_of(all.begin(), all.end(), [](const GameObject* o) { return o->persistent; }));
        layout->addWidget(add);
        connect(add, &QPushButton::clicked, this, [this] {
            std::vector<const TypeInfo*> types;
            std::vector<Choice> choices;
            for (const TypeInfo* t : ve::TypeRegistry::get().all(true)) {
                if (!t->creatable || !t->addTo) continue;
                types.push_back(t);
                choices.push_back({QString::fromStdString(t->name), QString::fromStdString(t->category)});
            }
            if (const auto chosen = pick(this, "Add component", choices)) m_editor.addComponent(*types[size_t(*chosen)]);
        });
        m_page->addWidget(holder);
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    QScrollArea* m_scroll;
    QVBoxLayout* m_page = nullptr;
    QLineEdit* m_name = nullptr;
    QCheckBox* m_active = nullptr;
    Shape m_shape;
    std::vector<Bound> m_bound;
    std::vector<std::pair<Subject, QCheckBox*>> m_enabled;
    std::map<quint64, glm::vec3> m_angles; ///< by object, as shown (degrees)
    std::set<QString> m_closed;            ///< sections the user closed
};

} // namespace

void addInspector(Shell& shell)
{
    shell.addPanel({.id = "inspector", .title = "Inspector", .area = Area::Right, .make = [](Shell& s) { return new InspectorPanel(s); }});
}

} // namespace veditor
