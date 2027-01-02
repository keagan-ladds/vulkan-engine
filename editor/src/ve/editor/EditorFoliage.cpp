// Editor: hand edits on procedural foliage (docs/08-world-streaming.md, phase 7).
// The Terrain's FoliageEdits holds them; Place adds instances where you
// click / drag, Erase takes out what the rules placed (and what was added).

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/Foliage.hpp"

#include <glm/gtc/constants.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace ve {

namespace {

// The foliage layer called `name`, or null.
FoliageType* typeNamed(Foliage& foliage, const std::string& name)
{
    for (Transform* child : foliage.transform().children())
        if (auto* t = child->gameObject().getComponent<FoliageType>(); t && child->gameObject().name() == name) return t;
    return nullptr;
}

float random01(uint32_t& seed)
{
    seed = seed * 1664525u + 1013904223u;
    return float(seed >> 8) / float(1u << 24);
}

// The terrain gets a FoliageEdits if it has none: one that is saved with it, and that undo knows.
void ensureEdits(Terrain& terrain)
{
    if (!terrain.getComponent<FoliageEdits>()) terrain.addComponent<FoliageEdits>().persistent = true;
}

} // namespace

void Editor::clearFoliageEdits(Terrain& terrain)
{
    FoliageEdits* edits = terrain.getComponent<FoliageEdits>();
    if (!edits) return;
    beginEdit(terrain);
    edits->removed.clear();
    edits->added.clear();
    endEdit("Clear foliage edits");
}

void Editor::addPlant(Foliage& foliage, FoliageEdits& edits, const std::string& layer, glm::vec2 point)
{
    const FoliageType* type = typeNamed(foliage, layer);
    if (!type) return;
    FoliageEdits::Added a;
    a.layer = layer;
    a.position = point;
    a.yaw = random01(m_foliageSeed) * glm::two_pi<float>();
    a.scale = type->minScale + (type->maxScale - type->minScale) * random01(m_foliageSeed);
    a.variant = int(random01(m_foliageSeed) * 64.0f); // wraps to the layer's variants
    edits.added.push_back(a);
}

// Placed instances become "Layer@gx,gz"; additions are dropped.
void Editor::takeOutPlants(Foliage& foliage, FoliageEdits& edits, const std::vector<FoliageInstanceInfo>& plants)
{
    const auto& names = foliage.layerNames();
    std::unordered_set<uint64_t> addedHits;
    for (const auto& i : plants) {
        if (FoliageSystem::isAddition(i.id)) {
            addedHits.insert(i.id.packed());
            continue;
        }
        const std::string key = FoliageEdits::removedKey(names[i.id.layer], i.id);
        if (std::find(edits.removed.begin(), edits.removed.end(), key) == edits.removed.end()) edits.removed.push_back(key);
    }
    if (addedHits.empty()) return;
    std::erase_if(edits.added, [&](const FoliageEdits::Added& a) {
        const int l = foliage.layerIndex(a.layer);
        if (l < 0) return false;
        const FoliageAddition fa{uint32_t(l), a.position, a.yaw, a.scale, uint32_t(std::max(a.variant, 0))};
        return addedHits.count(foliage.system()->additionId(fa).packed()) != 0;
    });
}

size_t Editor::placePlants(Terrain& terrain, const std::string& layer, const std::vector<glm::vec2>& points)
{
    Foliage* foliage = terrain.foliage();
    if (!foliage || !typeNamed(*foliage, layer) || points.empty()) return 0;
    // The component first, so the undo snapshot already has it.
    ensureEdits(terrain);
    beginEdit(terrain);
    for (const glm::vec2& p : points) addPlant(*foliage, *terrain.getComponent<FoliageEdits>(), layer, p);
    foliage->applyEditsNow();
    endEdit("Place foliage");
    return points.size();
}

size_t Editor::erasePlants(Terrain& terrain, const std::string& layer, const std::vector<glm::vec2>& points, float radius)
{
    Foliage* foliage = terrain.foliage();
    FoliageSystem* sys = foliage ? foliage->system() : nullptr;
    if (!sys) return 0;
    std::vector<FoliageInstanceInfo> plants;
    std::unordered_set<uint64_t> seen;
    for (uint32_t l = 0; l < sys->layerCount(); ++l) {
        if (!layer.empty() && int(l) != foliage->layerIndex(layer)) continue;
        for (const glm::vec2& p : points)
            for (const auto& i : sys->instancesNear(l, p, radius))
                if (i.state != kFoliageRemoved && seen.insert(i.id.packed()).second) plants.push_back(i);
    }
    if (plants.empty()) return 0;
    ensureEdits(terrain);
    beginEdit(terrain);
    takeOutPlants(*foliage, *terrain.getComponent<FoliageEdits>(), plants);
    foliage->applyEditsNow();
    endEdit("Erase foliage");
    return plants.size();
}

bool Editor::foliageBrush(Terrain& terrain, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse)
{
    const ImGuiIO& io = ImGui::GetIO();
    Foliage* foliage = terrain.foliage();
    FoliageSystem* sys = foliage ? foliage->system() : nullptr;
    const std::optional<glm::vec3> ground = groundUnder(view, mouse);
    if (m_foliageStroke && (!ImGui::IsMouseDown(0) || !sys)) {
        m_foliageStroke = false;
        endEdit(m_tools.foliage == 0 ? "Place foliage" : "Erase foliage");
    }
    if (!ground || !sys) return true;
    const glm::vec3 hit = *ground;
    const glm::vec2 p(hit.x, hit.z);
    const int layer = foliage->layerIndex(m_tools.foliageLayer);
    FoliageType* type = typeNamed(*foliage, m_tools.foliageLayer);

    // The brush: erase radius, or the layer's spacing around the cursor.
    const float r = m_tools.foliage == 1 ? m_tools.foliageRadius : std::max(type ? type->spacing * 0.5f : 1.0f, 0.5f);
    const uint32_t color = m_tools.foliage == 1 ? IM_COL32(255, 110, 90, 230) : IM_COL32(120, 255, 140, 230);
    glm::vec3 prev(0.0f);
    for (int s = 0; s <= 40; ++s) {
        const float a = float(s) / 40.0f * glm::two_pi<float>();
        const glm::vec3 q = hit + glm::vec3(std::cos(a) * r, 0.2f, std::sin(a) * r);
        if (s > 0) dd.line(prev, q, color);
        prev = q;
    }
    // What the erase brush would take out.
    std::vector<FoliageInstanceInfo> under;
    if (m_tools.foliage == 1) {
        for (uint32_t l = 0; l < sys->layerCount(); ++l) {
            if (!m_tools.foliageAllLayers && int(l) != layer) continue;
            for (const auto& i : sys->instancesNear(l, p, m_tools.foliageRadius))
                if (i.state != kFoliageRemoved) under.push_back(i);
        }
        for (const auto& i : under) dd.sphere(i.position + glm::vec3(0, 0.5f, 0), 0.6f, IM_COL32(255, 110, 90, 200));
    }

    if (io.WantCaptureMouse && !m_foliageStroke) return true;
    if (ImGui::IsMouseClicked(0)) {
        // The component first, so the stroke's undo snapshot already has it.
        ensureEdits(terrain);
        beginEdit(terrain);
        m_foliageStroke = true;
        m_foliageLast = glm::vec2(1e30f);
    }
    if (!m_foliageStroke) return true;
    FoliageEdits* edits = terrain.getComponent<FoliageEdits>();
    if (!edits) return true;

    if (m_tools.foliage == 0) {
        if (layer < 0 || !type) return true;
        if (glm::length(p - m_foliageLast) < std::max(type->spacing, 0.5f)) return true;
        m_foliageLast = p;
        addPlant(*foliage, *edits, m_tools.foliageLayer, p);
        foliage->applyEditsNow();
        return true;
    }

    if (under.empty()) return true;
    takeOutPlants(*foliage, *edits, under);
    // Applied right away (Foliage picks edits up within a quarter second otherwise).
    foliage->applyEditsNow();
    return true;
}

} // namespace ve
