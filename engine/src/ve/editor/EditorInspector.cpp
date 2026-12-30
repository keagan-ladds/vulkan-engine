// The inspector panel: the selection's name / transform, its class and
// component fields (drawField), adding and removing components. See Editor.hpp.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/scene/MissingType.hpp"
#include "ve/world/ProbePlacement.hpp"

#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <imgui_internal.h> // ImGuiItemFlags_MixedValue (a checkbox showing "mixed")

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <typeinfo>
#include <vector>

namespace ve {

using namespace editor_internal;

namespace {

std::string componentLabel(const Component& c)
{
    if (const auto* missing = dynamic_cast<const MissingType*>(&c)) return "Missing: " + missing->typeName();
    if (const TypeInfo* t = TypeRegistry::get().of(c)) return t->name;
    std::string n = typeid(c).name();
    // Strip Itanium mangling noise roughly ("N2ve10AudioZoneE" -> "AudioZone").
    std::string out;
    for (size_t i = 0; i < n.size();) {
        if (std::isdigit(static_cast<unsigned char>(n[i]))) {
            size_t len = 0;
            while (i < n.size() && std::isdigit(static_cast<unsigned char>(n[i]))) len = len * 10 + size_t(n[i++] - '0');
            out = n.substr(i, len);
            i += len;
        } else {
            ++i;
        }
    }
    return out.empty() ? n : out;
}

} // namespace

bool Editor::drawField(const FieldInfo& f, void* obj, GameObject* owner)
{
    if (f.hidden) return false;
    if (!f.header.empty()) ImGui::SeparatorText(f.header.c_str());
    bool changed = false;
    const bool ranged = f.max > f.min;
    const char* label = f.name.c_str();
    if (f.readOnly) ImGui::BeginDisabled();
    switch (f.kind) {
    case FieldKind::Bool: {
        bool v = f.get(obj).get<bool>();
        if (ImGui::Checkbox(label, &v)) { f.set(obj, v); changed = true; }
        break;
    }
    case FieldKind::Int: {
        int v = f.get(obj).get<int>();
        if (ImGui::DragInt(label, &v, f.speed, ranged ? int(f.min) : 0, ranged ? int(f.max) : 0)) { f.set(obj, v); changed = true; }
        break;
    }
    case FieldKind::Float: {
        float v = f.get(obj).get<float>();
        if (ImGui::DragFloat(label, &v, f.speed, f.min, f.max, "%.3f", ranged ? ImGuiSliderFlags_AlwaysClamp : 0)) {
            f.set(obj, v);
            changed = true;
        }
        break;
    }
    case FieldKind::Vec2:
    case FieldKind::Vec3:
    case FieldKind::Vec4:
    case FieldKind::Color3:
    case FieldKind::Color4: {
        Json j = f.get(obj);
        float v[4] = {0, 0, 0, 0};
        for (size_t i = 0; i < j.size() && i < 4; ++i) v[i] = j[i].get<float>();
        bool c = false;
        switch (f.kind) {
        case FieldKind::Vec2: c = ImGui::DragFloat2(label, v, f.speed, f.min, f.max); break;
        case FieldKind::Vec3: c = ImGui::DragFloat3(label, v, f.speed, f.min, f.max); break;
        case FieldKind::Vec4: c = ImGui::DragFloat4(label, v, f.speed, f.min, f.max); break;
        case FieldKind::Color3: c = ImGui::ColorEdit3(label, v, ImGuiColorEditFlags_Float); break;
        default: c = ImGui::ColorEdit4(label, v, ImGuiColorEditFlags_Float); break;
        }
        if (c) {
            Json out = Json::array();
            for (size_t i = 0; i < j.size(); ++i) out.push_back(v[i]);
            f.set(obj, out);
            changed = true;
        }
        break;
    }
    case FieldKind::String: {
        if (!f.assetFilter.empty()) { // a path to an asset file (or a list of them): the picker
            std::string v = f.get(obj).get<std::string>();
            if (f.assetList ? assetListField(label, v, f.assetFilter) : assetField(label, v, f.assetFilter)) {
                f.set(obj, v);
                changed = true;
            }
            break;
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s", f.get(obj).get<std::string>().c_str());
        if (ImGui::InputText(label, buf, sizeof(buf))) { f.set(obj, std::string(buf)); changed = true; }
        break;
    }
    case FieldKind::Enum: {
        int v = f.get(obj).get<int>();
        const char* preview = v >= 0 && v < int(f.enumNames.size()) ? f.enumNames[size_t(v)].c_str() : "?";
        if (ImGui::BeginCombo(label, preview)) {
            for (int i = 0; i < int(f.enumNames.size()); ++i) {
                if (ImGui::Selectable(f.enumNames[size_t(i)].c_str(), i == v)) { f.set(obj, i); changed = true; }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldKind::Asset: {
        std::string v = f.get(obj).get<std::string>();
        if (assetField(label, v, f.assetFilter)) {
            f.set(obj, v);
            changed = true;
        }
        break;
    }
    case FieldKind::Json: {
        const std::string text = f.get(obj).dump(1);
        std::vector<char> buf(text.begin(), text.end());
        buf.resize(text.size() + 4096, 0); // room to type (a fixed 2 KB buffer used to cut longer values)
        ImGui::TextUnformatted(label);
        if (ImGui::InputTextMultiline((std::string("##") + f.name).c_str(), buf.data(), buf.size(), ImVec2(-1.0f, 90.0f),
                                      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine)) {
            try {
                f.set(obj, Json::parse(buf.data()));
                changed = true;
            } catch (...) {
                m_status = "Invalid JSON for " + f.name;
                m_statusTime = 3.0f;
            }
        }
        break;
    }
    }
    if (f.readOnly) ImGui::EndDisabled();
    if (!f.tooltip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.tooltip.c_str());

    // Undo bookkeeping: drags span many frames (activate .. deactivate); clicks
    // (checkbox, combo) change and finish in one frame.
    if (!owner) return changed; // (asset files: no undo, they have Revert)
    if (ImGui::IsItemActivated()) beginEdit(*owner);
    if (changed && !m_editing) {
        m_editing = true; // m_editBefore was captured at the start of the inspector frame
    }
    if (ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive())) endEdit("Edit " + f.name);
    else if (ImGui::IsItemDeactivated() && m_editing && !changed) m_editing = false;
    return changed;
}

void Editor::drawInspector()
{
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - kInspectorWidth, kMenuHeight), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kInspectorWidth, io.DisplaySize.y - kMenuHeight), ImGuiCond_Always);
    ImGui::Begin("Inspector", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    GameObject* sel = selected();
    if (sel && selection().size() > 1) {
        drawMultiInspector();
        ImGui::End();
        return;
    }
    if (!sel) {
        ImGui::TextDisabled("Nothing selected.");
        ImGui::TextDisabled("Click an object in the view or the hierarchy.");
        ImGui::End();
        return;
    }
    // "Before" state for one-frame edits (checkbox / combo), see drawField.
    refreshEditBefore(*sel, io.DeltaTime);
    ImGui::PushItemWidth(-130.0f);

    // --- Object ---
    char name[128];
    std::snprintf(name, sizeof(name), "%s", sel->name().c_str());
    if (ImGui::InputText("Name", name, sizeof(name))) sel->setName(name);
    if (ImGui::IsItemActivated()) beginEdit(*sel);
    if (ImGui::IsItemDeactivated()) endEdit("Rename");
    bool active = sel->activeSelf();
    if (ImGui::Checkbox("Active", &active)) {
        m_editing = true;
        sel->setActive(active);
        endEdit(active ? "Activate" : "Deactivate");
    }
    ImGui::SameLine();
    const TypeInfo* type = TypeRegistry::get().of(*sel);
    if (sel->persistent) {
        ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "saved in scene");
    } else {
        ImGui::TextDisabled("code object (not saved)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Created by game code. Edits are live but not saved.\nRight-click it in the hierarchy to make it persistent.");
    }
    if (const MissingType* missing = MissingType::ofObject(*sel)) {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "Missing class: %s", missing->typeName().c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("No code registers this type (it didn't build, or was renamed or removed).\nIts data is kept and saved back unchanged.");
    }
    ImGui::TextDisabled("Type: %s   id %s", type ? type->name.c_str() : "(unregistered)", SceneSerializer::idToString(sel->id()).c_str());
    if (sel->persistent)
        if (GameObject* root = prefab::instanceRootOf(*sel)) {
            drawPrefabSection(*root, *sel);
            sel = selected(); // (Apply / Revert rebuild it: the same id, another object)
            if (!sel) {
                ImGui::PopItemWidth();
                ImGui::End();
                return;
            }
        }

    // --- Transform (local) ---
    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        Transform& t = sel->transform();
        bool moved = false;
        auto track = [&](bool changed, const char* label) {
            if (ImGui::IsItemActivated()) beginEdit(*sel);
            if (changed) moved = true;
            if (ImGui::IsItemDeactivated()) {
                endEdit(label);
                afterTransformEdit(*sel);
            }
        };
        glm::vec3 p = t.localPosition();
        track(ImGui::DragFloat3("Position", &p.x, 0.05f) && (t.setLocalPosition(p), true), "Move");
        // Euler angles are cached per object so dragging doesn't flip at gimbal angles.
        if (m_eulerObject.id() != sel->id() || glm::abs(glm::dot(m_eulerFor, t.localRotation())) < 0.99999f) {
            m_eulerCache = glm::degrees(glm::eulerAngles(t.localRotation()));
            m_eulerFor = t.localRotation();
            m_eulerObject = sel;
        }
        glm::vec3 e = m_eulerCache;
        if (ImGui::DragFloat3("Rotation", &e.x, 0.5f)) {
            m_eulerCache = e;
            t.setLocalRotation(glm::quat(glm::radians(e)));
            m_eulerFor = t.localRotation();
            moved = true;
        }
        track(false, "Rotate");
        glm::vec3 s = t.localScale();
        track(ImGui::DragFloat3("Scale", &s.x, 0.01f, 0.001f, 1000.0f) && (t.setLocalScale(s), true), "Scale");
        (void)moved;
    }

    // --- Class fields ---
    if (type && !type->fields.empty() && ImGui::CollapsingHeader(type->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("class");
        bool changed = false;
        for (const FieldInfo& f : type->fields) changed |= drawField(f, sel, sel);
        if (changed && type->onChanged) sel->scene().guardHook(sel, "onChanged", [&] { type->onChanged(sel); });
        ImGui::PopID();
    }
    if (auto* terrain = dynamic_cast<Terrain*>(sel)) {
        drawTerrainTools(*terrain);
        drawTerrainBiomes(*terrain);
    }
    if (auto* foliage = dynamic_cast<Foliage*>(sel)) drawFoliageTools(*foliage);

    // --- Components ---
    Component* removeMe = nullptr;
    int index = 0;
    // A snapshot: editing a field can rebuild the object, which may remove
    // sibling components (PrimitiveRenderer's MeshRenderer, Terrain colliders).
    m_inspectScratch.clear();
    for (const auto& cp : sel->components()) m_inspectScratch.push_back(cp.get());
    for (Component* cp : m_inspectScratch) {
        if (cp->isRemoved()) continue; // (removed this frame; still alive)
        if (auto* missing = dynamic_cast<MissingType*>(cp); missing && missing->object) continue; // (shown with the object)
        Component& c = *cp;
        const TypeInfo* ct = TypeRegistry::get().of(c);
        ImGui::PushID(index++);
        std::string header = componentLabel(c) + (c.persistent ? "" : "  (code)");
        const bool open = ImGui::CollapsingHeader((header + "###comp").c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        if (c.persistent && ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Remove component")) removeMe = &c;
            ImGui::EndPopup();
        }
        if (open) {
            bool en = c.enabled;
            if (ImGui::Checkbox("Enabled", &en)) {
                m_editing = true;
                c.enabled = en;
                // (A static renderer is batched on the GPU: it must hear about it.)
                if (auto* mr = dynamic_cast<MeshRenderer*>(&c)) mr->refresh();
                endEdit("Toggle " + componentLabel(c));
            }
            if (c.persistent) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) removeMe = &c;
            }
            if (ct) {
                bool changed = false;
                for (const FieldInfo& f : ct->fields) changed |= drawField(f, &c, sel);
                if (changed && ct->onChanged) sel->scene().guardHook(sel, "onChanged", [&] { ct->onChanged(&c); });
                if (auto* spline = dynamic_cast<Spline*>(&c)) drawSplineTools(*spline);
                if (auto* probe = dynamic_cast<ReflectionProbe*>(&c)) drawProbeTools(*probe);
                if (auto* grid = dynamic_cast<ReflectionProbeGrid*>(&c)) drawProbeGridTools(*grid);
            } else if (dynamic_cast<MissingType*>(&c)) {
                ImGui::TextWrapped("No code registers this type (it didn't build, or was renamed or removed). Its data is kept and saved back unchanged.");
            } else {
                ImGui::TextDisabled("Not registered: no editable fields.");
            }
        }
        ImGui::PopID();
    }
    if (removeMe) {
        beginEdit(*sel);
        sel->removeComponent(removeMe);
        endEdit("Remove component");
    }

    // --- Add component ---
    ImGui::Separator();
    if (!sel->persistent) ImGui::BeginDisabled();
    if (ImGui::Button("Add component", ImVec2(-1.0f, 0.0f))) ImGui::OpenPopup("addcomp");
    if (!sel->persistent) {
        ImGui::EndDisabled();
        ImGui::TextDisabled("(make the object persistent to add components)");
    }
    if (ImGui::BeginPopup("addcomp")) {
        std::string category;
        for (const TypeInfo* t : TypeRegistry::get().all(true)) {
            if (!t->creatable || !t->addTo) continue;
            if (t->category != category) {
                category = t->category;
                ImGui::SeparatorText(category.c_str());
            }
            if (ImGui::MenuItem(t->name.c_str())) {
                beginEdit(*sel);
                sel->scene().guardHook(nullptr, "constructor", [&] { t->addTo(*sel)->persistent = true; });
                endEdit("Add " + t->name);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopItemWidth();
    ImGui::End();
}

// -----------------------------------------------------------------------------
// Several objects
// -----------------------------------------------------------------------------

namespace {

const ImVec4 kMixed(1.0f, 0.72f, 0.25f, 1.0f); // values that differ between the selected objects

bool elementwise(FieldKind k)
{
    return k == FieldKind::Vec2 || k == FieldKind::Vec3 || k == FieldKind::Vec4 || k == FieldKind::Color3 || k == FieldKind::Color4;
}

} // namespace

void Editor::multiEditTrack(bool changed, const std::vector<GameObject*>& objects, const std::string& label)
{
    // As drawField: drags span frames, clicks change and finish in one. The
    // cached before-states are from before this frame's change.
    if (ImGui::IsItemActivated() || (changed && !m_multiEditing)) beginMultiEdit(objects, true);
    if (ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive())) endMultiEdit(label);
    else if (ImGui::IsItemDeactivated() && m_multiEditing && !changed) m_multiEditing = false;
}

bool Editor::drawMultiField(const FieldInfo& f, void* main, const std::vector<void*>& others, const std::vector<GameObject*>& objects)
{
    if (f.hidden) return false;
    const Json old = f.get(main);
    const bool mixed = std::any_of(others.begin(), others.end(), [&](void* o) { return f.get(o) != old; });
    if (mixed) ImGui::PushStyleColor(ImGuiCol_Text, kMixed);
    const bool changed = drawField(f, main, nullptr);
    if (mixed) ImGui::PopStyleColor();
    if (mixed && ImGui::IsItemHovered() && f.tooltip.empty())
        ImGui::SetTooltip("Mixed: the selected objects differ (this is the active one's).\nEditing sets it on all of them.");
    if (changed) {
        const Json now = f.get(main);
        for (void* o : others) {
            Json j = f.get(o);
            if (elementwise(f.kind) && j.is_array() && j.size() == now.size() && old.size() == now.size()) {
                for (size_t i = 0; i < now.size(); ++i)
                    if (now[i] != old[i]) j[i] = now[i];
                f.set(o, j);
            } else {
                f.set(o, now);
            }
        }
    }
    multiEditTrack(changed, objects, "Edit " + f.name + " (" + std::to_string(objects.size()) + " objects)");
    return changed;
}

void Editor::drawMultiInspector()
{
    const std::vector<GameObject*> objects = selection();
    GameObject* active = selected();
    refreshMultiBefore(objects, ImGui::GetIO().DeltaTime);
    std::vector<GameObject*> others;
    for (GameObject* o : objects)
        if (o != active) others.push_back(o);
    const std::string count = std::to_string(objects.size()) + " objects";

    ImGui::Text("%zu objects selected", objects.size());
    ImGui::TextDisabled("Active: %s", active->name().c_str());
    ImGui::TextColored(kMixed, "Amber");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextDisabled("= values that differ (the active one's shown)");
    ImGui::PushItemWidth(-130.0f);

    // --- Active ---
    bool on = active->activeSelf();
    const bool mixedActive = std::any_of(others.begin(), others.end(), [&](GameObject* o) { return o->activeSelf() != on; });
    if (mixedActive) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    const bool toggled = ImGui::Checkbox("Active", &on);
    if (mixedActive) ImGui::PopItemFlag();
    if (toggled) {
        beginMultiEdit(objects, true);
        for (GameObject* o : objects) o->setActive(on);
        endMultiEdit((on ? "Activate " : "Deactivate ") + count);
    }

    // --- Transform (local), per element ---
    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto vec3Row = [&](const char* label, glm::vec3 (*get)(const Transform&), void (*set)(Transform&, const glm::vec3&), float speed,
                           float lo, float hi, const char* undo) {
            glm::vec3 v = get(active->transform());
            const glm::vec3 old = v;
            const bool mixed = std::any_of(others.begin(), others.end(), [&](GameObject* o) {
                return glm::any(glm::greaterThan(glm::abs(get(o->transform()) - old), glm::vec3(1e-4f)));
            });
            if (mixed) ImGui::PushStyleColor(ImGuiCol_Text, kMixed);
            const bool changed = ImGui::DragFloat3(label, &v.x, speed, lo, hi);
            if (mixed) ImGui::PopStyleColor();
            if (changed) {
                // Only the edited elements change: dragging X lines up X, the rest stay.
                for (GameObject* o : objects) {
                    glm::vec3 w = get(o->transform());
                    for (int i = 0; i < 3; ++i)
                        if (v[i] != old[i]) w[i] = v[i];
                    set(o->transform(), w);
                }
            }
            const bool done = ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive());
            multiEditTrack(changed, objects, std::string(undo) + " " + count);
            if (done)
                for (GameObject* o : objects) afterTransformEdit(*o);
        };
        vec3Row("Position", [](const Transform& t) { return t.localPosition(); },
                [](Transform& t, const glm::vec3& v) { t.setLocalPosition(v); }, 0.05f, 0.0f, 0.0f, "Move");
        vec3Row("Rotation", [](const Transform& t) { return glm::degrees(glm::eulerAngles(t.localRotation())); },
                [](Transform& t, const glm::vec3& v) { t.setLocalRotation(glm::quat(glm::radians(v))); }, 0.5f, 0.0f, 0.0f, "Rotate");
        vec3Row("Scale", [](const Transform& t) { return t.localScale(); },
                [](Transform& t, const glm::vec3& v) { t.setLocalScale(v); }, 0.01f, 0.001f, 1000.0f, "Scale");
    }

    // --- Class fields: only when they are all the same class ---
    const TypeInfo* type = TypeRegistry::get().of(*active);
    const bool sameType = type && std::all_of(others.begin(), others.end(), [&](GameObject* o) { return TypeRegistry::get().of(*o) == type; });
    if (sameType && !type->fields.empty() && ImGui::CollapsingHeader(type->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("class");
        std::vector<void*> rest(others.begin(), others.end());
        for (const FieldInfo& f : type->fields) {
            if (drawMultiField(f, active, rest, objects) && type->onChanged)
                for (GameObject* o : objects) o->scene().guardHook(o, "onChanged", [&] { type->onChanged(o); });
        }
        ImGui::PopID();
    } else if (!sameType) {
        ImGui::TextDisabled("Different classes: their own fields are hidden.");
    }

    // --- Components that every selected object has ---
    // The n-th component of a class on the active object goes with the n-th of
    // that class on each of the others.
    auto nthOf = [](GameObject& o, const TypeInfo* t, int n) -> Component* {
        for (const auto& c : o.components())
            if (!c->isRemoved() && TypeRegistry::get().of(*c) == t && n-- == 0) return c.get();
        return nullptr;
    };
    m_inspectScratch.clear();
    for (const auto& cp : active->components()) m_inspectScratch.push_back(cp.get());
    std::vector<Component*> removeMe;
    int hidden = 0, index = 0;
    std::vector<std::pair<const TypeInfo*, int>> seen;
    for (Component* cp : m_inspectScratch) {
        if (cp->isRemoved()) continue;
        const TypeInfo* ct = TypeRegistry::get().of(*cp);
        if (!ct) continue;
        int n = 0;
        for (auto& [t, k] : seen)
            if (t == ct) n = ++k;
        if (n == 0) seen.push_back({ct, 0});
        std::vector<Component*> group{cp};
        for (GameObject* o : others)
            if (Component* c = nthOf(*o, ct, n)) group.push_back(c);
        if (group.size() != objects.size()) {
            ++hidden;
            continue;
        }
        ImGui::PushID(index++);
        const bool open = ImGui::CollapsingHeader((ct->name + "###comp").c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        const bool removable = std::all_of(group.begin(), group.end(), [](Component* c) { return c->persistent; });
        if (removable && ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Remove component from all")) removeMe = group;
            ImGui::EndPopup();
        }
        bool rebuilt = false;
        if (open) {
            bool en = cp->enabled;
            const bool mixedEn = std::any_of(group.begin(), group.end(), [&](Component* c) { return c->enabled != en; });
            if (mixedEn) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
            const bool flipped = ImGui::Checkbox("Enabled", &en);
            if (mixedEn) ImGui::PopItemFlag();
            if (flipped) {
                beginMultiEdit(objects, true);
                for (Component* c : group) {
                    c->enabled = en;
                    if (auto* mr = dynamic_cast<MeshRenderer*>(c)) mr->refresh();
                }
                endMultiEdit("Toggle " + ct->name + " (" + count + ")");
            }
            if (removable) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove from all")) removeMe = group;
            }
            std::vector<void*> rest(group.begin() + 1, group.end());
            for (const FieldInfo& f : ct->fields) {
                if (!drawMultiField(f, cp, rest, objects)) continue;
                if (ct->onChanged)
                    for (Component* c : group) c->gameObject().scene().guardHook(&c->gameObject(), "onChanged", [&] { ct->onChanged(c); });
                rebuilt = true; // (onChanged may rebuild objects: other components can go)
                break;
            }
        }
        ImGui::PopID();
        if (rebuilt) break;
    }
    if (hidden) ImGui::TextDisabled("%d component(s) not on every selected object are hidden.", hidden);
    if (!removeMe.empty()) {
        beginMultiEdit(objects);
        for (Component* c : removeMe) c->gameObject().removeComponent(c);
        endMultiEdit("Remove component (" + count + ")");
    }

    // --- Add component (to every persistent one) ---
    ImGui::Separator();
    if (ImGui::Button("Add component to all", ImVec2(-1.0f, 0.0f))) ImGui::OpenPopup("addcomp");
    if (ImGui::BeginPopup("addcomp")) {
        std::string category;
        for (const TypeInfo* t : TypeRegistry::get().all(true)) {
            if (!t->creatable || !t->addTo) continue;
            if (t->category != category) {
                category = t->category;
                ImGui::SeparatorText(category.c_str());
            }
            if (ImGui::MenuItem(t->name.c_str())) {
                beginMultiEdit(objects);
                for (GameObject* o : objects)
                    if (o->persistent) o->scene().guardHook(nullptr, "constructor", [&] { t->addTo(*o)->persistent = true; });
                endMultiEdit("Add " + t->name + " (" + count + ")");
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopItemWidth();
}

void Editor::drawPrefabSection(GameObject& root, const GameObject& selection)
{
    const auto* pi = root.getComponent<PrefabInstance>();
    if (!pi) return;
    ImGui::SeparatorText("Prefab");
    ImGui::TextWrapped("%s%s", pi->prefab.c_str(), &root == &selection ? "" : "  (this object is part of it)");
    // Overrides: what this instance changes from the file (counted now and then:
    // it serializes the instance).
    m_overridesAge += ImGui::GetIO().DeltaTime;
    if (m_overridesOf != root.id() || m_overridesAge > 0.5f) {
        m_overridesOf = root.id();
        m_overridesAge = 0.0f;
        m_overrideCount = prefab::countOverrides(prefab::overridesOf(root));
    }
    if (m_overrideCount) ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.35f, 1.0f), "%zu override(s)", m_overrideCount);
    else ImGui::TextDisabled("same as the prefab");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Overrides are what this instance changes from the prefab.\n"
                          "Edits to the prefab reach every instance, except where they override it.");
    const uint64_t id = root.id();
    const bool generated = prefab::isGenerated(pi->prefab);
    ImGui::BeginDisabled(generated);
    const bool apply = ImGui::Button("Apply");
    ImGui::EndDisabled();
    if (apply) {
        // Not undoable: it writes the prefab file (and rebuilds every instance of it).
        const size_t others = prefab::instancesOf(m_engine->scene(), pi->prefab).size() - 1;
        const std::string path = pi->prefab;
        m_status = prefab::applyToPrefab(root) ? "Applied to " + path + " (" + std::to_string(others) + " other instance(s) updated)"
                                               : "Prefab: can't write " + path;
        m_statusTime = 4.0f;
        m_overridesAge = 1e9f;
        m_editBeforeValid = false;
        return;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(generated ? "A tool writes this prefab (the world builder), and would undo it.\n"
                                      "Your changes stay in the scene as overrides, and survive the next bake."
                                    : "Write this instance to the prefab file: every instance of it\nchanges (keeping its own overrides). Can't be undone.");
    ImGui::SameLine();
    ImGui::BeginDisabled(m_overrideCount == 0);
    if (ImGui::Button("Revert")) {
        ObjectState before = snapshot(id);
        if (GameObject* n = prefab::revert(root)) pushUndo({"Revert to prefab", {before}, {snapshot(n->id())}});
        m_overridesAge = 1e9f;
        ImGui::EndDisabled();
        return;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drop this instance's overrides: exactly the prefab again.");
    ImGui::SameLine();
    if (ImGui::Button("Unpack")) {
        ObjectState before = snapshot(id);
        prefab::unpack(root);
        pushUndo({"Unpack prefab", {before}, {snapshot(id)}});
        return;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("No longer linked to the prefab: a plain copy (prefab edits stop reaching it).");
}

} // namespace ve
