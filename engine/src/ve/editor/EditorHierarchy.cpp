// The hierarchy panel (tree, drag & drop parenting, context menu) and the
// Create menu. See Editor.hpp.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>

namespace ve {

using namespace editor_internal;

namespace {

glm::vec3 placementPoint(const Engine& engine, const ViewProjector& view)
{
    glm::vec3 ro, rd;
    view.ray(view.size * 0.5f, ro, rd);
    if (auto hit = const_cast<Engine&>(engine).physics().raycast(ro, rd, 300.0f)) return hit->point;
    return ro + rd * 8.0f;
}

} // namespace

void Editor::setHierarchyFilter(const std::string& filter)
{
    std::snprintf(m_filter, sizeof(m_filter), "%s", filter.c_str());
}

bool Editor::matchesHierarchyFilter(const GameObject& object) const
{
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return s;
    };
    const std::string name = lower(object.name());
    std::istringstream in(lower(m_filter));
    for (std::string w; in >> w;) {
        if (w.size() > 2 && w.compare(0, 2, "t:") == 0) {
            // A class: the object's own, or one of its components'.
            const std::string type = w.substr(2);
            bool found = false;
            if (const TypeInfo* t = TypeRegistry::get().of(object)) found = lower(t->name).find(type) != std::string::npos;
            for (const auto& c : object.components()) {
                if (found) break;
                if (c->isRemoved()) continue;
                if (const TypeInfo* t = TypeRegistry::get().of(*c)) found = lower(t->name).find(type) != std::string::npos;
            }
            if (!found) return false;
        } else if (name.find(w) == std::string::npos) {
            return false;
        }
    }
    return true;
}

size_t Editor::selectAllVisible()
{
    std::vector<GameObject*> all;
    const bool filtered = std::any_of(m_filter, m_filter + std::strlen(m_filter), [](char c) { return !std::isspace((unsigned char)c); });
    for (const auto& up : m_engine->scene().objects()) {
        GameObject& o = *up;
        if (o.isDestroyed() || o.hideInHierarchy || o.id() == m_camera.id() || o.id() == m_pivot.id()) continue;
        if (!m_showCodeObjects && !o.persistent) continue;
        if (filtered) {
            if (matchesHierarchyFilter(o)) all.push_back(&o);
            continue;
        }
        // Whole objects: not inside another listed one.
        bool inside = false;
        for (const Transform* t = o.transform().parent(); t && !inside; t = t->parent())
            inside = !t->gameObject().hideInHierarchy && (m_showCodeObjects || t->gameObject().persistent);
        if (!inside) all.push_back(&o);
    }
    selectMany(all);
    return all.size();
}

void Editor::hierarchyClick(GameObject& o)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyShift) rangeSelect(o);
    else if (io.KeyCtrl) toggleSelection(&o);
    else select(&o);
}

void Editor::hierarchyDrop(GameObject* target, uint64_t draggedId)
{
    // Dragging a selected object moves every selected one (one undo step).
    GameObject* dragged = m_engine->scene().findById(draggedId);
    if (!dragged) return;
    std::vector<GameObject*> moving;
    if (isSelected(*dragged)) moving = selectionRoots(true);
    else if (dragged->persistent) moving.push_back(dragged); // code objects keep their hierarchy
    // No cycles: the target must not be inside a moved object.
    std::erase_if(moving, [&](GameObject* m) {
        for (Transform* t = target ? &target->transform() : nullptr; t; t = t->parent())
            if (&t->gameObject() == m) return true;
        return false;
    });
    if (moving.empty()) return;
    beginMultiEdit(moving);
    for (GameObject* m : moving) m->setParent(target, true);
    const std::string what = moving.size() == 1 ? moving[0]->name() : std::to_string(moving.size()) + " objects";
    endMultiEdit((target ? "Parent " : "Unparent ") + what);
}

void Editor::drawHierarchy()
{
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, kMenuHeight), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kHierarchyWidth, io.DisplaySize.y - kMenuHeight), ImGuiCond_Always);
    ImGui::Begin("Hierarchy", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    const bool filtered = std::any_of(m_filter, m_filter + std::strlen(m_filter), [](char c) { return !std::isspace((unsigned char)c); });
    ImGui::SetNextItemWidth(filtered ? -70.0f : -1.0f);
    ImGui::InputTextWithHint("##filter", "Filter (name, t:Type)...", m_filter, sizeof(m_filter));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Words in the name; t:Name matches the object's class or a component\n(\"t:light\" finds every light, \"lamp t:pointlight\" the lamps with one)");
    if (filtered) {
        ImGui::SameLine();
        if (ImGui::Button("Select all")) selectAllVisible();
    }
    ImGui::Checkbox("Code objects", &m_showCodeObjects);
    ImGui::Separator();

    Scene& scene = m_engine->scene();
    m_hierarchyDrawing.clear();
    // Drop on empty space: unparent.
    ImGui::BeginChild("##tree");
    for (const auto& o : scene.objects()) {
        if (o->isDestroyed() || o->hideInHierarchy) continue;
        if (filtered) {
            if (!m_showCodeObjects && !o->persistent) continue;
            if (!matchesHierarchyFilter(*o)) continue;
            m_hierarchyDrawing.push_back(o->id());
            if (ImGui::Selectable((o->name() + "##" + std::to_string(o->id())).c_str(), isSelected(*o))) hierarchyClick(*o);
            continue;
        }
        if (o->transform().parent()) continue;
        drawHierarchyNode(*o);
    }
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, std::max(ImGui::GetContentRegionAvail().y, 40.0f)));
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("VE_OBJECT")) {
            uint64_t id;
            std::memcpy(&id, p->Data, sizeof(id));
            hierarchyDrop(nullptr, id);
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::EndChild();
    m_hierarchyOrder.swap(m_hierarchyDrawing);
    ImGui::End();
}

void Editor::drawHierarchyNode(GameObject& o)
{
    if (o.isDestroyed() || o.hideInHierarchy) return;
    if (!m_showCodeObjects && !o.persistent) {
        // Still show persistent descendants of code objects.
        for (Transform* c : o.transform().children()) drawHierarchyNode(c->gameObject());
        return;
    }
    m_hierarchyDrawing.push_back(o.id());
    bool hasChildren = false;
    for (Transform* c : o.transform().children()) {
        if (!c->gameObject().isDestroyed() && !c->gameObject().hideInHierarchy) hasChildren = true;
    }
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf;
    if (isSelected(o)) flags |= ImGuiTreeNodeFlags_Selected;

    if (!o.persistent) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.55f, 0.55f, 1.0f));
    else if (!o.activeSelf()) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.7f, 0.5f, 0.5f, 1.0f));
    ImGui::PushID(static_cast<int>(o.id() ^ (o.id() >> 32)));
    // Prefab instances in blue (like the editors people know).
    const bool instance = o.getComponent<PrefabInstance>() != nullptr;
    if (instance) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.75f, 1.0f, 1.0f));
    const bool open = ImGui::TreeNodeEx("##node", flags, "%s", o.name().c_str());
    if (instance) ImGui::PopStyleColor();
    if (!o.persistent || !o.activeSelf()) ImGui::PopStyleColor();
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) hierarchyClick(o);

    if (ImGui::BeginDragDropSource()) {
        const uint64_t id = o.id();
        ImGui::SetDragDropPayload("VE_OBJECT", &id, sizeof(id));
        const size_t n = isSelected(o) ? selectionRoots(true).size() : 1;
        if (n > 1) ImGui::Text("%zu objects", n);
        else ImGui::Text("%s", o.name().c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("VE_OBJECT")) {
            uint64_t id;
            std::memcpy(&id, p->Data, sizeof(id));
            hierarchyDrop(&o, id);
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem()) {
        // On a selected object the menu works on the whole selection.
        if (!isSelected(o)) select(&o);
        const size_t n = selection().size();
        const std::string suffix = n > 1 ? " (" + std::to_string(n) + ")" : "";
        if (ImGui::MenuItem(("Duplicate" + suffix).c_str())) duplicateSelection();
        if (ImGui::MenuItem(("Delete" + suffix).c_str(), nullptr, false, o.persistent)) deleteSelection();
        if (ImGui::MenuItem(("Group" + suffix).c_str(), nullptr, false, o.persistent)) groupSelection();
        if (!o.persistent && TypeRegistry::get().of(o) && ImGui::MenuItem("Make persistent (save in scene)")) {
            beginEdit(o);
            o.persistent = true;
            const bool plain = typeid(o) == typeid(GameObject);
            for (const auto& c : o.components()) {
                if (plain && !c->isRemoved() && TypeRegistry::get().of(*c)) c->persistent = true;
            }
            endEdit("Make persistent");
        }
        ImGui::EndPopup();
    }
    if (open) {
        for (Transform* c : o.transform().children()) drawHierarchyNode(c->gameObject());
        ImGui::TreePop();
    }
    ImGui::PopID();
}

// Part of the main menu bar (drawMenuBar): new objects go in front of the camera.
void Editor::drawCreateMenu()
{
    const ViewProjector view = ViewProjector::from(m_engine->renderer().frameData().camera,
                                                   {ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y});
    auto newObject = [&](const std::string& type, const std::string& name, Json components = Json::array()) {
        const glm::vec3 p = placementPoint(*m_engine, view);
        Json j{{"type", type}, {"name", name}, {"position", {p.x, p.y, p.z}}};
        if (!components.empty()) j["components"] = std::move(components);
        createObject(j, nullptr, "Create " + name);
    };

    if (ImGui::BeginMenu("Create")) {
        if (ImGui::MenuItem("Empty")) newObject("GameObject", "GameObject");
        if (ImGui::BeginMenu("Primitive")) {
            const char* shapes[] = {"Cube", "Sphere", "Cylinder", "Plane"};
            for (int i = 0; i < 4; ++i) {
                if (ImGui::MenuItem(shapes[i])) {
                    Json size = i == 3 ? Json{10.0f, 1.0f, 10.0f} : Json{1.0f, 1.0f, 1.0f};
                    newObject("GameObject", shapes[i],
                              Json::array({{{"type", "PrimitiveRenderer"}, {"fields", {{"shape", i}, {"size", size}}}}}));
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Model")) {
            const auto models = listAssets(".gltf .glb");
            if (ImGui::MenuItem("Browse...")) {
                const glm::vec3 p = placementPoint(*m_engine, view);
                pickAsset("Add a model", ".gltf .glb", "", [this, p](const std::string& path) {
                    if (!path.empty()) placeAsset(path, p);
                });
            }
            ImGui::Separator();
            if (models.empty()) ImGui::TextDisabled("No .gltf/.glb files in assets/");
            for (const auto& m : models) {
                if (ImGui::MenuItem(m.c_str())) {
                    const std::string name = std::filesystem::path(m).stem().string();
                    newObject("GameObject", name,
                              Json::array({{{"type", "ModelInstance"}, {"fields", {{"path", m}, {"staticColliders", true}}}}}));
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Prefab")) {
            const auto prefabs = listAssets(".prefab");
            if (ImGui::MenuItem("Browse...")) {
                const glm::vec3 p = placementPoint(*m_engine, view);
                pickAsset("Add a prefab", ".prefab", "", [this, p](const std::string& path) {
                    if (!path.empty()) placeAsset(path, p);
                });
            }
            ImGui::Separator();
            if (prefabs.empty()) ImGui::TextDisabled("No .prefab files in assets/ (Edit > Save as prefab)");
            for (const auto& path : prefabs) {
                if (!ImGui::MenuItem(path.c_str())) continue;
                if (prefab::load(path)) {
                    // An instance (linked to the file: prefab edits reach it), in front of the camera.
                    const glm::vec3 p = placementPoint(*m_engine, view);
                    createObject(Json{{"prefab", path}, {"position", {p.x, p.y, p.z}}}, nullptr,
                                 "Create " + std::filesystem::path(path).stem().string());
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Light")) {
            if (ImGui::MenuItem("Point light")) newObject("GameObject", "Point Light", Json::array({{{"type", "PointLight"}}}));
            if (ImGui::MenuItem("Spot light")) newObject("GameObject", "Spot Light", Json::array({{{"type", "SpotLight"}}}));
            if (ImGui::MenuItem("Ambient probe (interior box)"))
                newObject("GameObject", "Ambient Probe", Json::array({{{"type", "AmbientProbe"}}}));
            if (ImGui::MenuItem("Reflection probe (room)"))
                newObject("GameObject", "Reflection Probe", Json::array({{{"type", "ReflectionProbe"}}}));
            if (ImGui::MenuItem("Reflection probe grid (area)"))
                newObject("GameObject", "Reflection Probe Grid", Json::array({{{"type", "ReflectionProbeGrid"}}}));
            if (ImGui::MenuItem("Directional light"))
                newObject("GameObject", "Directional Light", Json::array({{{"type", "DirectionalLight"}}}));
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Decal")) {
            // A 2 x 2 m box projecting straight down onto the ground (rotated -90 degrees about X).
            const glm::vec3 p = placementPoint(*m_engine, view);
            const float h = 0.70710678f;
            Json j{{"type", "GameObject"}, {"name", "Decal"}, {"position", {p.x, p.y, p.z}},
                   {"rotation", {-h, 0.0f, 0.0f, h}}, {"scale", {2.0f, 2.0f, 1.0f}},
                   {"components", Json::array({{{"type", "DecalProjector"}}})}};
            createObject(j, nullptr, "Create Decal");
        }
        if (ImGui::BeginMenu("Spline")) {
            // A short straight spline on the ground in front of the camera, ready
            // to edit (Ctrl+click adds points); presets add what follows it.
            auto make = [&](const char* type, const char* name, Json fields, Json extra, float halfLength) {
                const glm::vec3 p = placementPoint(*m_engine, view);
                Json comps = Json::array({{{"type", "Spline"},
                                           {"fields", {{"points", Json::array({{-halfLength, 0.0f, 0.0f, 1.0f}, {halfLength, 0.0f, 0.0f, 1.0f}})}}}}});
                for (Json& c : extra) comps.push_back(std::move(c));
                Json j{{"type", type}, {"name", name}, {"position", {p.x, p.y, p.z}}, {"components", comps}};
                if (!fields.is_null()) j["fields"] = std::move(fields);
                if (GameObject* o = createObject(j, nullptr, std::string("Create ") + name)) {
                    select(o);
                    m_splineEdit = true;
                    m_splinePoint = 1;
                }
            };
            if (ImGui::MenuItem("Spline")) make("GameObject", "Spline", Json(), Json::array(), 5.0f);
            if (ImGui::MenuItem("Fence")) {
                // Posts every 2.5 m with two straight rails; trees cleared 3 m wide (pick the post mesh in the inspector).
                make("SplineInstancer", "Fence",
                     {{"spacing", 2.5f}, {"collision", true}, {"cableAttach", "0,1.0,0; 0,0.55,0"}, {"cableRadius", 0.04f},
                      {"cableColor", {0.30f, 0.21f, 0.13f}}},
                     Json::array({{{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"width", 3.0f}, {"falloff", 0.5f}, {"foliage", true}, {"grass", false}}}}}),
                     10.0f);
            }
            if (ImGui::MenuItem("Powerline")) {
                // Poles every ~45 m, three sagging cables; a 14 m corridor without trees.
                make("SplineInstancer", "Powerline",
                     {{"spacing", 45.0f}, {"cableAttach", "0,8.65,-1.0; 0,8.65,0; 0,8.65,1.0"}, {"cableSag", 0.03f}, {"cableRadius", 0.012f},
                      {"viewDistance", 2500.0f}},
                     Json::array({{{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"width", 14.0f}, {"falloff", 2.0f}, {"foliage", true}, {"grass", false}}}}}),
                     45.0f);
            }
            if (ImGui::MenuItem("Road")) {
                // A 6 m road: flattened land with 6 m embankments; trees cleared 16 m wide,
                // grass 8 m (pick a biome to paint, and / or a surface material, in the inspector).
                make("TerrainSpline", "Road", {{"width", 6.0f}, {"falloff", 6.0f}},
                     Json::array({{{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"width", 16.0f}, {"falloff", 1.0f}, {"foliage", true}, {"grass", false}}}},
                                  {{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"width", 8.0f}, {"falloff", 1.5f}, {"foliage", false}, {"grass", true}}}}}),
                     20.0f);
            }
            if (ImGui::MenuItem("Two-track")) {
                // A dirt two-track: two ruts (pick their material in the inspector), grass kept on the
                // crown and verges, trees cleared 7 m wide, the road's biome painted lightly.
                make("TerrainSpline", "Two-track",
                     {{"width", 3.4f}, {"falloff", 4.0f}, {"smoothing", 20.0f}, {"biomeStrength", 0.3f}, {"tracks", 2}, {"uvLength", 3.0f}},
                     Json::array({{{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"width", 7.0f}, {"falloff", 1.0f}, {"foliage", true}, {"grass", false}}}},
                                  {{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"falloff", 0.12f}, {"foliage", false}, {"grass", true}, {"tracks", true}}}}}),
                     20.0f);
            }
            if (ImGui::MenuItem("Path")) {
                // A 2 m footpath following the ground: gentle shaping, grass worn away.
                make("TerrainSpline", "Path", {{"width", 2.0f}, {"falloff", 2.0f}, {"smoothing", 8.0f}},
                     Json::array({{{"type", "FoliageExclusion"},
                                   {"fields", {{"spline", true}, {"width", 3.0f}, {"falloff", 1.0f}, {"foliage", true}, {"grass", true}}}}}),
                     10.0f);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Water")) {
            // Rivers (drawn from source to mouth) and lakes (a closed shoreline at the
            // object's height); docs/11-rivers.md. Ctrl+click adds points.
            // Each preset fills in its shape, its look and what it paints; the
            // biomes only if the scene's terrain has one of the names.
            auto has = [&](std::initializer_list<const char*> names, bool sub) -> std::string {
                if (Terrain* t = Terrain::find(m_engine->scene()))
                    for (const char* n : names) {
                        if (!sub && std::any_of(t->biomes.begin(), t->biomes.end(), [&](const TerrainBiome& b) { return b.name == n; })) return n;
                        if (sub && std::any_of(t->subBiomes.begin(), t->subBiomes.end(), [&](const TerrainSubBiome& b) { return b.name == n; })) return n;
                    }
                return {};
            };
            auto colors = [](Json& f, glm::vec3 deep, glm::vec3 shallow) {
                f["deepColor"] = {deep.x, deep.y, deep.z, 1.0f};
                f["shallowColor"] = {shallow.x, shallow.y, shallow.z, 1.0f};
            };
            auto river = [&](const char* name, Json fields, float halfLength) {
                const glm::vec3 p = placementPoint(*m_engine, view);
                // Three points with a gentle bend (source first: the river flows along +x).
                Json comps = Json::array({{{"type", "Spline"},
                                           {"fields", {{"points", Json::array({{-halfLength, 0.0f, 0.0f, 1.0f},
                                                                               {0.0f, 0.0f, halfLength * 0.3f, 1.0f},
                                                                               {halfLength, 0.0f, 0.0f, 1.0f}})}}}}});
                Json j{{"type", "River"}, {"name", name}, {"position", {p.x, p.y, p.z}}, {"components", comps}, {"fields", std::move(fields)}};
                if (GameObject* o = createObject(j, nullptr, std::string("Create ") + name)) {
                    select(o);
                    m_splineEdit = true;
                    m_splinePoint = 2;
                    m_splineMore.clear();
                }
            };
            auto lake = [&](const char* name, Json fields, float radius) {
                const glm::vec3 p = placementPoint(*m_engine, view);
                Json pts = Json::array();
                for (int i = 0; i < 8; ++i) {
                    const float a = float(i) / 8.0f * 6.2831853f;
                    const float r = radius * (i % 2 ? 0.85f : 1.0f); // (a little irregular)
                    pts.push_back({std::cos(a) * r, 0.0f, std::sin(a) * r, 1.0f});
                }
                Json comps = Json::array({{{"type", "Spline"}, {"fields", {{"closed", true}, {"points", std::move(pts)}}}}});
                Json j{{"type", "Lake"}, {"name", name}, {"position", {p.x, p.y, p.z}}, {"components", comps}, {"fields", std::move(fields)}};
                if (GameObject* o = createObject(j, nullptr, std::string("Create ") + name)) {
                    select(o);
                    m_splineEdit = true;
                    m_splinePoint = 0;
                    m_splineMore.clear();
                }
            };
            if (ImGui::MenuItem("River")) {
                // 14 m wide, 2 m deep, gently wandering banks; mud on the banks, gravel below, reeds along the shore.
                Json f{{"width", 14.0f}, {"depth", 2.0f}, {"bankFalloff", 8.0f}, {"edgeNoise", 1.5f}, {"edgeNoiseScale", 20.0f},
                       {"biome", has({"Riverbank", "Mud", "Swamp", "Marsh", "Wetland"}, false)}, {"biomeStrength", 0.6f}, {"biomeFalloff", 6.0f},
                       {"bedBiome", has({"Rocky", "Gravel", "Stone"}, false)}, {"bedBiomeStrength", 0.6f},
                       {"bankSubBiome", has({"Riverbank", "Reeds", "Reedbed"}, true)}, {"bankSubBiomeWidth", 6.0f}, {"shoreMargin", 1.5f}};
                colors(f, {0.04f, 0.08f, 0.06f}, {0.20f, 0.24f, 0.15f});
                river("River", std::move(f), 40.0f);
            }
            if (ImGui::MenuItem("Stream")) {
                // 3 m wide, half a metre deep, clear and quick over stones: more foam at its rapids.
                Json f{{"width", 3.0f}, {"depth", 0.5f}, {"bankFalloff", 3.0f}, {"edgeNoise", 0.4f}, {"edgeNoiseScale", 6.0f}, {"smoothing", 30.0f},
                       {"bedBiome", has({"Rocky", "Gravel", "Stone"}, false)}, {"bedBiomeStrength", 0.8f}, {"shoreMargin", 0.5f},
                       {"absorption", 2.5f}, {"rapidsFoam", 1.4f}, {"flowScale", 2.0f}, {"flowStrength", 0.6f}};
                colors(f, {0.05f, 0.10f, 0.09f}, {0.30f, 0.33f, 0.25f});
                river("Stream", std::move(f), 15.0f);
            }
            if (ImGui::MenuItem("Lake")) {
                // 4 m deep, a 20 m shelf; sand on the shore, reeds round it.
                Json f{{"depth", 4.0f}, {"shelf", 20.0f}, {"bankFalloff", 8.0f}, {"edgeNoise", 2.0f}, {"edgeNoiseScale", 24.0f},
                       {"biome", has({"Sand", "Beach", "Riverbank", "Mud"}, false)}, {"biomeStrength", 0.5f}, {"biomeFalloff", 5.0f},
                       {"bankSubBiome", has({"Riverbank", "Reeds", "Reedbed"}, true)}, {"bankSubBiomeWidth", 5.0f}, {"shoreMargin", 2.0f},
                       {"rippleStrength", 0.15f}};
                colors(f, {0.03f, 0.07f, 0.08f}, {0.18f, 0.24f, 0.18f});
                lake("Lake", std::move(f), 60.0f);
            }
            if (ImGui::MenuItem("Pond")) {
                // A small, shallow, murky pool: a waterhole.
                Json f{{"depth", 1.2f}, {"shelf", 5.0f}, {"bankFalloff", 3.0f}, {"edgeNoise", 0.6f}, {"edgeNoiseScale", 8.0f},
                       {"biome", has({"Mud", "Riverbank", "Swamp"}, false)}, {"biomeStrength", 0.7f}, {"biomeFalloff", 3.0f},
                       {"bankSubBiome", has({"Reeds", "Reedbed", "Riverbank"}, true)}, {"bankSubBiomeWidth", 3.0f}, {"shoreMargin", 0.5f},
                       {"absorption", 2.0f}, {"rippleStrength", 0.08f}, {"caustics", 0.4f}};
                colors(f, {0.07f, 0.08f, 0.04f}, {0.25f, 0.24f, 0.14f});
                lake("Pond", std::move(f), 12.0f);
            }
            if (ImGui::MenuItem("Swamp")) {
                // Shallow water with islands (bed noise breaking the surface), a ragged
                // shore, swamp biome all round, plants let into the shallows.
                Json f{{"depth", 0.8f}, {"shelf", 6.0f}, {"bedNoise", 0.7f}, {"bedNoiseScale", 18.0f}, {"edgeNoise", 4.0f}, {"edgeNoiseScale", 25.0f},
                       {"bankFalloff", 6.0f}, {"biome", has({"Swamp", "Marsh", "Wetland", "Mud"}, false)}, {"biomeStrength", 0.8f},
                       {"biomeFalloff", 15.0f}, {"bankSubBiome", has({"Riverbank", "Reeds", "Reedbed"}, true)}, {"bankSubBiomeWidth", 8.0f},
                       {"shoreMargin", -2.0f}, {"absorption", 3.0f}, {"shoreFoam", 0.1f}, {"rippleStrength", 0.05f}, {"caustics", 0.2f}};
                colors(f, {0.06f, 0.07f, 0.03f}, {0.20f, 0.20f, 0.10f});
                lake("Swamp", std::move(f), 50.0f);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Audio")) {
            if (ImGui::MenuItem("Audio source")) newObject("GameObject", "Audio Source", Json::array({{{"type", "AudioSource"}}}));
            if (ImGui::MenuItem("Audio zone"))
                newObject("GameObject", "Audio Zone",
                          Json::array({{{"type", "AudioZone"},
                                        {"fields", {{"effects", Json::array({{{"bus", "Weather"}, {"volume", 0.3f}, {"lowpass", 450.0f}}})}}}}}));
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Camera")) newObject("GameObject", "Camera", Json::array({{{"type", "Camera"}}}));
        // Game-registered GameObject classes, by category.
        std::string category;
        bool open = false;
        for (const TypeInfo* t : TypeRegistry::get().all(false)) {
            if (!t->creatable || t->name == "GameObject") continue;
            if (t->category != category) {
                if (open) ImGui::EndMenu();
                category = t->category;
                open = ImGui::BeginMenu(category.c_str());
            }
            if (open && ImGui::MenuItem(t->name.c_str())) newObject(t->name, t->name);
        }
        if (open) ImGui::EndMenu();
        ImGui::EndMenu();
    }
}

} // namespace ve
