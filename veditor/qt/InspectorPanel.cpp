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
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <optional>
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

/// What undo calls a change of a field: "Edit draw distance".
std::string editOf(const ve::FieldInfo& field)
{
    QString name = labelOf(field);
    if (name.size() > 1 && !name[1].isUpper()) name[0] = name[0].toLower(); // ("HDR" stays)
    return "Edit " + name.toStdString();
}

/// The values a new one of this type has, by field. Made once for each type, and again when game code is loaded anew.
/// @param guard the open scene: a mistake in a game's constructor doesn't end the editor there, nor here
const Json& standardsOf(const TypeInfo& type, ve::Scene& guard)
{
    static std::map<std::pair<std::string, int>, Json> known;
    const auto [at, added] = known.try_emplace({type.name, type.module}, Json::object());
    if (!added || !type.creatable || !type.codeOnly.empty() || !(type.isComponent ? bool(type.addTo) : bool(type.spawn))) return at->second;
    try {
        ve::Scene scratch; // (nothing in it ever starts)
        Json values = Json::object();
        const bool good = guard.guardHook(nullptr, "constructor", [&] {
            const void* made = nullptr;
            if (type.isComponent) made = Subject{&type, 0}.on(*[&] { auto* o = &scratch.spawn<GameObject>(); type.addTo(*o); return o; }());
            else made = type.spawn(scratch);
            if (made)
                for (const ve::FieldInfo& f : type.fields)
                    if (!f.hidden && !f.readOnly) values[f.name] = f.get(made);
        });
        if (good) at->second = std::move(values);
    } catch (const std::exception&) {
        at->second = Json::object(); // (one that can't be made alone has no reset buttons)
    }
    return at->second;
}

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
        std::function<bool()> usable = {}; ///< whether it has an effect now (empty: always)
        QToolButton* reset = nullptr;      ///< goes back to `standard`
        Json standard = {};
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
            // (What an engine type makes for itself, such as the bodies of a terrain's ground: not saved, so there is nothing to edit.)
            if (active.persistent && !c->persistent && m_editor.editing()) continue;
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
            if (b.usable) enableRow(*b.widget, b.usable());
            if (b.reset) b.reset->setVisible(mixed || value != b.standard);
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
            auto* hint = new QLabel("Nothing selected.\n\nClick an object in the view or the hierarchy to see and change its properties.");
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
        m_active->setToolTip("Turns the object on or off. An inactive object is neither drawn nor updated.");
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
        QString about = all.size() > 1 ? QString("%1 objects selected. Values that differ are shown in amber.").arg(all.size()) : type ? titleOf(*type) : QString("Unknown type");
        if (const auto* missing = ve::MissingType::ofObject(*all.back())) about = "Missing type: " + QString::fromStdString(missing->typeName()) + ". Its data is kept until the code is back.";
        if (!all.back()->persistent) about += "  -  created by code, not saved with the scene";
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
        button("Apply", generated ? "This prefab is generated by a tool, which would overwrite the change." : "Saves these changes to the prefab, for all of its instances.", [this](GameObject& root) {
            QMessageBox ask(QMessageBox::Question, "Apply to prefab?", "All instances of this prefab will change. This can't be undone.", QMessageBox::Cancel, this);
            const auto* apply = ask.addButton("Apply to prefab", QMessageBox::AcceptRole);
            ask.setDefaultButton(QMessageBox::Cancel);
            ask.exec();
            if (ask.clickedButton() == apply) m_editor.applyPrefab(root);
        })->setEnabled(!generated);
        button("Revert", "Discards this instance's changes and matches the prefab again.", [this](GameObject& root) { m_editor.revertPrefab(root); });
        button("Unpack", "Breaks the link to the prefab and keeps the objects.", [this](GameObject& root) { m_editor.unpackPrefab(root); });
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
        section->addRow("Position", position, "Position relative to the parent object.", "m");
        bind(position, "Move", [json](GameObject& o) { return json(o.transform().localPosition()); }, [vec](GameObject& o, const Json& j) { o.transform().setLocalPosition(vec(j)); }, true);
        FieldWidget* rotation = makeVectorWidget(3, 0.5f);
        section->addRow("Rotation", rotation, "Rotation relative to the parent object.", "°");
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
        section->addRow("Scale", scale, "Size relative to the parent object. 1 is the original size.");
        bind(scale, "Scale", [json](GameObject& o) { return json(o.transform().localScale()); }, [vec](GameObject& o, const Json& j) { o.transform().setLocalScale(vec(j)); }, true);
        m_page->addWidget(section);
    }

    void addSubject(const Subject& s, const std::vector<GameObject*>& all)
    {
        const std::string& name = s.type->name;
        auto* section = new Section(titleOf(*s.type), m_closed);
        section->setToolTip(QString::fromStdString(s.type->about));
        if (s.nth >= 0) {
            auto* enabled = new QCheckBox;
            enabled->setToolTip("Turns this component on or off.");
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
        }
        addMenu(*section, s, s.nth >= 0 && std::all_of(all.begin(), all.end(), [&](GameObject* o) { return s.component(*o)->persistent; }));
        const Json& standards = standardsOf(*s.type, m_shell.engine().scene());
        for (const ve::FieldInfo& f : s.type->fields) {
            if (f.hidden) continue;
            if (!f.header.empty()) section->addGroup(QString::fromStdString(f.header), f.headerClosed);
            const auto standard = standards.find(f.name);
            const TypeInfo* part = f.structure.empty() ? nullptr : ve::TypeRegistry::get().find(f.structure);
            if (!part || !part->make) {
                addField(*section, s, f, name + "." + f.name, {.get = f.get, .set = f.set, .usable = f.usable}, standard != standards.end() ? std::optional<Json>(*standard) : std::nullopt);
                continue;
            }
            // (A struct: each of its fields, read from the whole and written back into it.)
            section->addGroup(labelOf(f), true);
            const std::shared_ptr<void> fresh = part->make();
            for (const ve::FieldInfo& inner : part->fields)
                if (!inner.hidden) addField(*section, s, inner, name + "." + f.name + "." + inner.name, insideOf(f, *part, inner), inner.get(fresh.get()));
        }
        for (const InspectorPart& part : m_shell.inspectorParts(name))
            if (QWidget* widget = part(m_shell, all)) section->addWide(widget);
        m_page->addWidget(section);
    }

    /// How a field is read and written, given the object or component.
    struct Way {
        std::function<Json(const void*)> get;
        std::function<void(void*, const Json&)> set;
        std::function<bool(const void*)> usable;
    };

    /// The way to a field of a struct that a field of the object holds as JSON.
    static Way insideOf(const ve::FieldInfo& outer, const TypeInfo& type, const ve::FieldInfo& inner)
    {
        const auto read = [&outer, &type](const void* at) {
            std::shared_ptr<void> all = type.make();
            const Json now = outer.get(at);
            for (const ve::FieldInfo& f : type.fields)
                if (now.is_object() && now.contains(f.name)) f.set(all.get(), now[f.name]);
            return all;
        };
        return {.get = [read, &inner](const void* at) { return inner.get(read(at).get()); },
                .set = [read, &outer, &type, &inner](void* at, const Json& value) {
                    const std::shared_ptr<void> all = read(at);
                    inner.set(all.get(), value);
                    Json next = Json::object();
                    for (const ve::FieldInfo& f : type.fields) next[f.name] = f.get(all.get());
                    outer.set(at, next);
                },
                // (An empty one keeps no numbers: a file comes first.)
                .usable = [read, &outer, &inner](const void* at) { return (!inner.assetFilter.empty() || !outer.get(at).empty()) && (!inner.usable || inner.usable(read(at).get())); }};
    }

    /// Adds a row for a field.
    /// @param name its widget's object name
    /// @param standard its default, for the reset button (none: no button)
    void addField(Section& section, const Subject& s, const ve::FieldInfo& f, const std::string& name, const Way& way, const std::optional<Json>& standard)
    {
        FieldWidget* widget = makeFieldWidget(m_shell, f);
        widget->setObjectName(QString::fromStdString(name));
        widget->setEnabled(!f.readOnly);
        widget->object = [this, s]() -> const void* {
            GameObject* o = m_editor.selected();
            return o ? s.on(*o) : nullptr;
        };
        // The widget, and room for a button that goes back to the default.
        auto* holder = new QWidget;
        auto* row = new QHBoxLayout(holder);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(2);
        row->addWidget(widget, 1);
        holder->setProperty("tall", widget->property("tall"));
        auto* reset = new QToolButton;
        reset->setObjectName("resetField");
        reset->setIcon(icon("reset", colors::kDim));
        reset->setIconSize({13, 13});
        reset->setFixedWidth(20);
        reset->setToolTip("Resets this to its default.");
        QSizePolicy keep = reset->sizePolicy();
        keep.setRetainSizeWhenHidden(true); // (the rows stay lined up)
        reset->setSizePolicy(keep);
        reset->hide();
        row->addWidget(reset, 0, holder->property("tall").toBool() ? Qt::AlignTop : Qt::Alignment());
        section.addRow(labelOf(f), holder, QString::fromStdString(f.tooltip), unitOf(f));
        widget->setProperty("label", holder->property("label"));
        widget->setToolTip(QString::fromStdString(f.tooltip));
        bind(widget, editOf(f),
             [s, get = way.get](GameObject& o) {
                 const void* at = s.on(o);
                 return at ? get(at) : Json();
             },
             [s, set = way.set](GameObject& o, const Json& value) {
                 void* at = s.on(o);
                 if (!at) return;
                 set(at, value);
                 if (s.type->onChanged) o.scene().guardHook(&o, "onChanged", [&] { s.type->onChanged(at); });
             });
        Bound& bound = m_bound.back();
        if (way.usable && !f.readOnly)
            bound.usable = [widget, usable = way.usable] {
                const void* at = widget->object();
                return !at || usable(at);
            };
        if (!standard || f.readOnly) return;
        bound.reset = reset;
        bound.standard = *standard;
        connect(reset, &QToolButton::clicked, this, [this, s, set = way.set, label = "Reset " + labelOf(f).toLower().toStdString(), value = *standard] {
            change(label, [&](GameObject& o) {
                void* at = s.on(o);
                if (!at) return;
                set(at, value);
                if (s.type->onChanged) o.scene().guardHook(&o, "onChanged", [&] { s.type->onChanged(at); });
            });
        });
    }

    /// Gives fields of the selected objects these values, as one undo step.
    void resetFields(const Subject& s, const Json& values, const std::string& label)
    {
        change(label, [&](GameObject& o) {
            void* at = s.on(o);
            if (!at) return;
            for (const ve::FieldInfo& f : s.type->fields)
                if (const auto it = values.find(f.name); it != values.end()) f.set(at, *it);
            if (s.type->onChanged) o.scene().guardHook(&o, "onChanged", [&] { s.type->onChanged(at); });
        });
    }

    /// The menu at the end of a component's heading.
    void addMenu(Section& section, const Subject& s, bool removable)
    {
        const bool resets = !standardsOf(*s.type, m_shell.engine().scene()).empty();
        if (!resets && !removable) return;
        auto* more = new QToolButton;
        more->setObjectName("componentMenu");
        more->setIcon(icon("more", QColor(0xa8, 0xa8, 0xa8)));
        more->setIconSize({14, 14});
        more->setToolTip("Reset or remove this component.");
        connect(more, &QToolButton::clicked, this, [this, more, s, resets, removable] {
            QMenu menu(more);
            QAction* reset = menu.addAction("Reset to defaults");
            reset->setEnabled(resets);
            QAction* remove = removable ? menu.addAction("Remove component") : nullptr;
            const QAction* chosen = menu.exec(more->mapToGlobal(QPoint(0, more->height())));
            const std::string name = titleOf(*s.type).toLower().toStdString();
            if (chosen == reset) resetFields(s, standardsOf(*s.type, m_shell.engine().scene()), "Reset " + name);
            else if (chosen && chosen == remove)
                change("Remove " + name, [&](GameObject& o) {
                    if (Component* c = s.component(o)) o.removeComponent(c);
                });
        }, Qt::QueuedConnection); // (either makes the panel, and this button, again)
        section.bar()->addWidget(more);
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
                choices.push_back({titleOf(*t), QString::fromStdString(t->category)});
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
