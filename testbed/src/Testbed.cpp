#include "Testbed.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/gfx/Device.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include <cstdio>

namespace tb {

std::vector<TestInfo>& registry()
{
    static std::vector<TestInfo> tests;
    return tests;
}

std::string fmt(float v, int decimals)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, double(v));
    return buf;
}

std::string fmt(const glm::vec3& v, int decimals)
{
    return "(" + fmt(v.x, decimals) + ", " + fmt(v.y, decimals) + ", " + fmt(v.z, decimals) + ")";
}

// --- Context -----------------------------------------------------------------------------

ve::GameObject& Context::spawn(const std::string& name)
{
    ve::GameObject& o = m_root->scene().spawn(name);
    o.setParent(m_root, false);
    return o;
}

bool Context::check(const std::string& what, bool ok, const std::string& detail)
{
    std::fprintf(stderr, "[testbed]   %s %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.empty() ? "" : ": ",
                 detail.c_str());
    if (!ok) m_failed = true;
    return ok;
}

void Context::fail(const std::string& why)
{
    std::fprintf(stderr, "[testbed]   FAIL %s\n", why.c_str());
    m_failed = true;
    m_done = true;
}

void Context::lookAt(const glm::vec3& eye, const glm::vec3& target)
{
    if (!m_camera) return;
    m_camera->transform().setPosition(eye);
    m_camera->transform().setRotation(glm::quatLookAt(glm::normalize(target - eye), glm::vec3(0, 1, 0)));
}

void Context::screenshot(const std::string& name)
{
    if (m_shotDir.empty()) return;
    std::string file = m_name + "_" + name + ".png";
    for (char& c : file)
        if (c == '.' && &c != &file[file.size() - 4]) c = '_';
    ve::GameObject::renderer().requestCapture(m_shotDir + "/" + file);
    m_shotFrame = m_frame;
}

// --- Runner ------------------------------------------------------------------------------

Runner::Runner(std::vector<const TestInfo*> names, ve::GameObject& camera, std::string shotDir)
    : GameObject("Test runner"), m_queue(std::move(names)), m_camera(&camera), m_shotDir(std::move(shotDir)),
      m_interactive(m_queue.empty())
{
    runInEditor = true; // tests that use the editor (editor.*) keep running in Edit mode
}

void Runner::begin(const TestInfo& t)
{
    m_current = &t;
    m_ctx = Context{};
    m_ctx.m_name = t.name;
    m_ctx.m_camera = m_camera;
    m_ctx.m_shotDir = m_shotDir;
    m_ctx.m_root = &scene().spawn("Test: " + t.name);
    m_ctx.lookAt({0.0f, 4.0f, 10.0f}, {0.0f, 1.0f, 0.0f});
    std::fprintf(stderr, "[testbed] %s - %s\n", t.name.c_str(), t.description.c_str());
    m_test = t.make();
    m_test->setup(m_ctx);
}

void Runner::end()
{
    if (!m_ctx.done()) m_ctx.fail("timed out after " + fmt(m_ctx.time(), 1) + " s");
    // What the validation layers found since the last test ended (start-up counts to the first one).
    if (const uint32_t errors = ve::Device::validationErrors(); errors > m_validationErrors) {
        m_ctx.fail("Vulkan validation errors: " + std::to_string(errors - m_validationErrors) + " ([vulkan] lines above)");
        m_validationErrors = errors;
    }
    const bool ok = !m_ctx.failed();
    std::fprintf(stderr, "[testbed] %s %s (%.1f s, %d frames)\n", ok ? "PASS" : "FAIL", m_current->name.c_str(),
                 double(m_ctx.time()), m_ctx.frame());
    m_report.push_back(std::string(ok ? "PASS " : "FAIL ") + m_current->name);
    (ok ? m_passes : m_failures)++;
    m_test.reset();
    if (m_ctx.m_root) m_ctx.m_root->destroy();
    m_ctx.m_root = nullptr;
    m_current = nullptr;
    m_settle = 2; // let the destroyed objects (and their bodies) go before the next test
}

void Runner::fixedUpdate(float dt)
{
    if (!m_test) return;
    ++m_ctx.m_steps;
    m_test->fixedUpdate(m_ctx, dt);
}

void Runner::update(float dt)
{
    if (m_settle > 0) {
        --m_settle;
        return;
    }
    if (m_test) {
        // A finished test stays up until a screenshot it asked for has been
        // rendered (the capture happens at the end of the frame it was asked in).
        if (m_ctx.done()) {
            if (m_ctx.m_shotFrame == m_ctx.m_frame) m_ctx.m_shotFrame = -1; // rendered this frame: end next one
            else end();
            return;
        }
        m_ctx.m_time += dt;
        ++m_ctx.m_frame;
        m_test->update(m_ctx, dt);
        if (m_ctx.time() > m_test->timeout()) end();
        return;
    }
    if (m_interactive) return; // the panel starts tests
    if (m_next < m_queue.size()) {
        begin(*m_queue[m_next++]);
        return;
    }
    std::fprintf(stderr, "[testbed] done: %d passed, %d failed\n", m_passes, m_failures);
    for (const std::string& line : m_report) std::fprintf(stderr, "[testbed]   %s\n", line.c_str());
    engine().quit();
}

void Runner::onGui()
{
    if (!m_interactive) return;
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({360, 420}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Testbed")) {
        ImGui::End();
        return;
    }
    if (m_current) {
        ImGui::Text("Running %s (%.1f s)", m_current->name.c_str(), double(m_ctx.time()));
        if (ImGui::Button("Stop")) end();
    }
    for (const TestInfo& t : registry()) {
        if (ImGui::Selectable(t.name.c_str(), m_current == &t) && !m_current && m_settle == 0) begin(t);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t.description.c_str());
    }
    if (!m_report.empty()) {
        ImGui::Separator();
        for (const std::string& line : m_report) ImGui::TextUnformatted(line.c_str());
    }
    ImGui::End();
}

} // namespace tb
