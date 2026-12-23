// Reflection probes in the editor (docs/24-reflection-probes.md, "Settings
// and tools"): the selected probe's box and capture point, "Show reflection
// probes" (a mirror ball at each capture point), and the inspector's buttons
// and warnings for ReflectionProbe and ReflectionProbeGrid.

#include "ve/editor/Editor.hpp"
#include "ve/editor/EditorInternal.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/editor/Gizmo.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/render/Primitives.hpp"
#include "ve/render/ReflectionProbes.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/ProbePlacement.hpp"

#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace ve {

namespace {

constexpr float kBallRadius = 0.15f;   ///< the mirror balls (m)
constexpr float kBallDistance = 60.0f; ///< probes farther from the camera than this get none (m)

glm::vec3 capturePoint(const ReflectionProbe& p)
{
    return glm::vec3(p.transform().worldMatrix() * glm::vec4(p.offset + p.captureOffset, 1.0f));
}

/// What the capture point is inside of or touches, or "".
std::string blockedBy(const Engine& engine, const ReflectionProbe& p)
{
    QueryFilter filter;
    filter.dynamics = false;
    const auto hits = const_cast<Engine&>(engine).physics().overlapSphere(capturePoint(p), 0.08f, filter);
    if (hits.empty()) return {};
    return hits.front().gameObject ? hits.front().gameObject->name() : std::string("a collider");
}

} // namespace

void Editor::drawProbeShapes(const GameObject& object, DebugDraw& dd)
{
    if (const auto* p = object.getComponent<ReflectionProbe>()) {
        // The box surfaces look their reflection up in, and where its cube is captured from.
        const glm::mat4 box = p->transform().worldMatrix() * glm::translate(glm::mat4(1.0f), p->offset);
        const uint32_t color = IM_COL32(150, 220, 255, 220);
        dd.box(box, glm::abs(p->size) * 0.5f, color);
        const glm::vec3 at = capturePoint(*p);
        const uint32_t point = blockedBy(*m_engine, *p).empty() ? color : IM_COL32(255, 70, 60, 255);
        dd.sphere(at, kBallRadius, point);
        for (int a = 0; a < 3; ++a) {
            glm::vec3 arm(0.0f);
            arm[a] = 0.35f;
            dd.line(at - arm, at + arm, point);
        }
    }
    if (const auto* g = object.getComponent<ReflectionProbeGrid>()) {
        glm::mat4 m = g->transform().worldMatrix();
        for (int a = 0; a < 3; ++a) m[a] = glm::vec4(glm::normalize(glm::vec3(m[a])), 0.0f); // (its size is in metres whatever its scale)
        dd.box(m, glm::abs(g->size) * 0.5f, IM_COL32(150, 220, 255, 150));
    }
}

void Editor::updateProbeBalls()
{
    Scene& scene = m_engine->scene();
    std::vector<glm::vec3> wanted;
    if (m_showProbes && m_mode == Mode::Edit) {
        const glm::vec3 eye = m_engine->renderer().frameData().camera.position;
        scene.forEach<ReflectionProbe>([&](ReflectionProbe& p) {
            if (!p.isActive()) return;
            if (const glm::vec3 at = capturePoint(p); glm::distance(at, eye) < kBallDistance) wanted.push_back(at);
        });
    }
    std::erase_if(m_probeBalls, [&](const ObjectRef<GameObject>& ball) { return !ball.get(scene); });
    while (m_probeBalls.size() > wanted.size()) {
        m_probeBalls.back().get(scene)->destroy();
        m_probeBalls.pop_back();
    }
    if (wanted.empty()) return;
    if (!m_probeBallMesh) {
        Renderer& r = m_engine->renderer();
        m_probeBallMesh = Mesh::create(r, primitives::sphere(kBallRadius, 32, 24));
        // (Its own shader: probes don't capture the balls.)
        ShaderDesc desc;
        desc.name = "ProbeBall";
        auto chrome = r.createMaterial(r.createShader(desc));
        chrome->setVector(0, {0.95f, 0.95f, 0.95f, 1.0f}); // (StandardMaterial's parameters: base colour,
        chrome->setVector(1, {0.03f, 1.0f, 1.0f, 0.0f});   //  roughness, metallic, occlusion,
        chrome->setVector(3, {1.0f, 1.0f, 1.0f, 0.0f});    //  texture scale)
        m_probeBallMaterial = chrome;
    }
    while (m_probeBalls.size() < wanted.size()) {
        GameObject& ball = scene.spawn("Probe ball");
        ball.hideInHierarchy = true;
        ball.addComponent<MeshRenderer>(m_probeBallMesh, m_probeBallMaterial).castShadows = false;
        m_probeBalls.emplace_back(&ball);
    }
    for (size_t i = 0; i < wanted.size(); ++i) m_probeBalls[i].get(scene)->transform().setPosition(wanted[i]);
}

void Editor::drawProbeTools(ReflectionProbe& probe)
{
    auto* pass = m_engine->renderer().graph().findPass<ReflectionProbePass>();
    if (!pass) return;
    const std::string inside = blockedBy(*m_engine, probe);
    if (!inside.empty())
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "The capture point is inside or against %s:\nmove captureOffset into open air.", inside.c_str());
    if (pass->ready(&probe)) ImGui::TextDisabled("Captured (%u texels a face)", pass->faceSize());
    else ImGui::TextDisabled("Not captured yet (the %d probes nearest the camera are)", m_engine->renderer().settings().reflectionProbes.maxActive);
    if (ImGui::Button("Capture again")) probe.refresh();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("After a change it doesn't notice by itself:\nterrain, foliage, a texture, things that aren't static");
    ImGui::SameLine();
    if (ImGui::Button("Capture all")) pass->invalidate();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every probe of the scene, each when the camera comes near.\nvecook --world does all of them in one go.");
    ImGui::Checkbox("Show mirror balls", &m_showProbes);
}

void Editor::drawProbeGridTools(ReflectionProbeGrid& grid)
{
    GameObject& object = grid.gameObject();
    if (ImGui::Button("Place probes")) {
        beginEdit(object);
        const int n = grid.place();
        endEdit("Place reflection probes");
        log::info("Reflection probes: placed {} around '{}'", n, object.name());
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Replaces the probes it placed before.\nThey are ordinary objects under this one: move, fit or delete them.");
    ImGui::SameLine();
    if (ImGui::Button("Remove placed")) {
        beginEdit(object);
        grid.clear();
        endEdit("Remove reflection probes");
    }
    ImGui::Checkbox("Show mirror balls", &m_showProbes);
}

} // namespace ve
