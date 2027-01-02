// Reflection probes in the editor (docs/24-reflection-probes.md, "Settings
// and tools"): the selected probe's box and capture point, "Show reflection
// probes" (a mirror ball at each capture point), and what the tools of
// ReflectionProbe and ReflectionProbeGrid do and say.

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

std::string Editor::probeProblem(const ReflectionProbe& probe) const
{
    const std::string inside = blockedBy(*m_engine, probe);
    return inside.empty() ? inside : "The capture point is inside or touches " + inside + ". Change Capture point to move it into open air.";
}

std::string Editor::probeState(const ReflectionProbe& probe) const
{
    const auto* pass = m_engine->renderer().graph().findPass<ReflectionProbePass>();
    if (!pass) return "Reflection probes aren't available.";
    if (pass->ready(&probe)) return "Captured at " + std::to_string(pass->faceSize()) + " x " + std::to_string(pass->faceSize()) + " pixels per side.";
    return "Not captured yet. Only the " + std::to_string(m_engine->renderer().settings().reflectionProbes.maxActive) + " probes nearest the camera are.";
}

void Editor::captureProbes()
{
    if (auto* pass = m_engine->renderer().graph().findPass<ReflectionProbePass>()) pass->invalidate();
}

void Editor::placeProbes(ReflectionProbeGrid& grid)
{
    GameObject& object = grid.gameObject();
    beginEdit(object);
    const int n = grid.place();
    endEdit("Place reflection probes");
    log::info("Reflection probes: placed {} around '{}'", n, object.name());
}

void Editor::removeProbes(ReflectionProbeGrid& grid)
{
    beginEdit(grid.gameObject());
    grid.clear();
    endEdit("Remove reflection probes");
}

} // namespace ve
