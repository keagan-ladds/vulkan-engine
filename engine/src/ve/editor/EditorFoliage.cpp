// Editor: hand edits on procedural foliage (docs/08-world-streaming.md, phase 7).
// The Foliage object's FoliageEdits holds them; Place adds instances where you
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

// The FoliageType child called `name`, or null.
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

} // namespace

void Editor::drawFoliageTools(Foliage& foliage)
{
    if (!ImGui::CollapsingHeader("Foliage tools", ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::PushID("foliagetools");
    const auto& names = foliage.layerNames();
    static const char* kModes[] = {"Off (select / move)", "Place", "Erase"};
    int mode = m_foliageTool + 1;
    if (ImGui::Combo("Tool", &mode, kModes, IM_ARRAYSIZE(kModes))) m_foliageTool = mode - 1;
    if (!names.empty() && std::find(names.begin(), names.end(), m_foliageLayer) == names.end()) m_foliageLayer = names.front();
    if (m_foliageTool >= 0) {
        if (m_foliageTool == 1) ImGui::Checkbox("All layers", &m_foliageAllLayers);
        if (m_foliageTool == 0 || !m_foliageAllLayers) {
            if (ImGui::BeginCombo("Layer", m_foliageLayer.c_str())) {
                for (const auto& n : names)
                    if (ImGui::Selectable(n.c_str(), n == m_foliageLayer)) m_foliageLayer = n;
                ImGui::EndCombo();
            }
        }
        if (m_foliageTool == 1) ImGui::SliderFloat("Radius", &m_foliageRadius, 0.5f, 100.0f, "%.1f m", ImGuiSliderFlags_Logarithmic);
        ImGui::TextDisabled(m_foliageTool == 0 ? "Left mouse: place one; drag: a row at the layer's spacing."
                                               : "Left mouse / drag: take out what's under the brush.");
        if (names.empty()) ImGui::TextDisabled("(no layers yet: add a FoliageType child)");
    }
    FoliageEdits* edits = foliage.getComponent<FoliageEdits>();
    const size_t removed = edits ? edits->removed.size() : 0, added = edits ? edits->added.size() : 0;
    ImGui::Text("Hand edits: %zu taken out, %zu placed", removed, added);
    if (edits && removed + added > 0 && ImGui::Button("Clear all hand edits")) {
        beginEdit(foliage);
        edits->removed.clear();
        edits->added.clear();
        endEdit("Clear foliage edits");
    }
    ImGui::PopID();
}

bool Editor::foliageBrush(Foliage& foliage, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse)
{
    const ImGuiIO& io = ImGui::GetIO();
    FoliageSystem* sys = foliage.system();
    const std::optional<glm::vec3> ground = groundUnder(view, mouse);
    if (m_foliageStroke && (!ImGui::IsMouseDown(0) || !sys)) {
        m_foliageStroke = false;
        endEdit(m_foliageTool == 0 ? "Place foliage" : "Erase foliage");
    }
    if (!ground || !sys) return true;
    const glm::vec3 hit = *ground;
    const glm::vec2 p(hit.x, hit.z);
    const int layer = foliage.layerIndex(m_foliageLayer);
    FoliageType* type = typeNamed(foliage, m_foliageLayer);

    // The brush: erase radius, or the layer's spacing around the cursor.
    const float r = m_foliageTool == 1 ? m_foliageRadius : std::max(type ? type->spacing * 0.5f : 1.0f, 0.5f);
    const uint32_t color = m_foliageTool == 1 ? IM_COL32(255, 110, 90, 230) : IM_COL32(120, 255, 140, 230);
    glm::vec3 prev(0.0f);
    for (int s = 0; s <= 40; ++s) {
        const float a = float(s) / 40.0f * glm::two_pi<float>();
        const glm::vec3 q = hit + glm::vec3(std::cos(a) * r, 0.2f, std::sin(a) * r);
        if (s > 0) dd.line(prev, q, color);
        prev = q;
    }
    // What the erase brush would take out.
    std::vector<FoliageInstanceInfo> under;
    if (m_foliageTool == 1) {
        for (uint32_t l = 0; l < sys->layerCount(); ++l) {
            if (!m_foliageAllLayers && int(l) != layer) continue;
            for (const auto& i : sys->instancesNear(l, p, m_foliageRadius))
                if (i.state != kFoliageRemoved) under.push_back(i);
        }
        for (const auto& i : under) dd.sphere(i.position + glm::vec3(0, 0.5f, 0), 0.6f, IM_COL32(255, 110, 90, 200));
    }

    if (io.WantCaptureMouse && !m_foliageStroke) return true;
    if (ImGui::IsMouseClicked(0)) {
        // The component first, so the stroke's undo snapshot already has it.
        if (!foliage.getComponent<FoliageEdits>()) foliage.addComponent<FoliageEdits>();
        beginEdit(foliage);
        m_foliageStroke = true;
        m_foliageLast = glm::vec2(1e30f);
    }
    if (!m_foliageStroke) return true;
    FoliageEdits* edits = foliage.getComponent<FoliageEdits>();
    if (!edits) return true;

    if (m_foliageTool == 0) {
        if (layer < 0 || !type) return true;
        if (glm::length(p - m_foliageLast) < std::max(type->spacing, 0.5f)) return true;
        m_foliageLast = p;
        FoliageEdits::Added a;
        a.layer = m_foliageLayer;
        a.position = p;
        a.yaw = random01(m_foliageSeed) * glm::two_pi<float>();
        a.scale = type->minScale + (type->maxScale - type->minScale) * random01(m_foliageSeed);
        a.variant = int(random01(m_foliageSeed) * 64.0f); // wraps to the layer's variants
        edits->added.push_back(a);
        foliage.applyEditsNow();
        return true;
    }

    // Erase: placed instances become "Layer@gx,gz"; additions are dropped.
    if (under.empty()) return true;
    const auto& names = foliage.layerNames();
    std::unordered_set<uint64_t> addedHits;
    for (const auto& i : under) {
        if (FoliageSystem::isAddition(i.id)) {
            addedHits.insert(i.id.packed());
            continue;
        }
        const std::string key = FoliageEdits::removedKey(names[i.id.layer], i.id);
        if (std::find(edits->removed.begin(), edits->removed.end(), key) == edits->removed.end()) edits->removed.push_back(key);
    }
    if (!addedHits.empty()) {
        std::erase_if(edits->added, [&](const FoliageEdits::Added& a) {
            const int l = foliage.layerIndex(a.layer);
            if (l < 0) return false;
            const FoliageAddition fa{uint32_t(l), a.position, a.yaw, a.scale, uint32_t(std::max(a.variant, 0))};
            return addedHits.count(sys->additionId(fa).packed()) != 0;
        });
    }
    // Applied right away (Foliage picks edits up within a quarter second otherwise).
    foliage.applyEditsNow();
    return true;
}

} // namespace ve
