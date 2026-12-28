#include "vfx/ContactShadows.hpp"

#include <algorithm>
#include <imgui.h>

namespace vfx {

namespace {
struct Push {
    glm::vec4 params; // length, thickness, strength, steps
    glm::vec4 fade;   // start, end
    uint32_t depthTex;
    uint32_t normalTex;
};
} // namespace

ContactShadowsPass::ContactShadowsPass()
    // Before ScreenSpaceGIPass (order 0), so the bounce is gathered from the shadowed image.
    : FullscreenPass("Contact shadows", ve::RenderStage::AfterOpaque, -10,
                     {.fragment = "contact_shadows.frag",
                      .output = "SceneColor",
                      .inputs = {"SceneDepth", "SceneNormal"},
                      .blend = ve::BlendMode::Multiply,
                      .samplesShadows = true,
                      .lightVisibility = true})
{
}

void ContactShadowsPass::prepare(ve::FrameData&)
{
    setPush(Push{{length, thickness, std::clamp(strength, 0.0f, 1.0f), static_cast<float>(std::clamp(steps, 1, 64))},
                 {fadeStart, std::max(fadeEnd, fadeStart + 0.01f), 0.0f, 0.0f},
                 inputIndex(0),
                 inputIndex(1)});
}

void ContactShadowsPass::onGui()
{
    ImGui::SliderFloat("Strength", &strength, 0.0f, 1.0f);
    ImGui::SliderFloat("Length (m)", &length, 0.05f, 2.0f);
    ImGui::SliderFloat("Thickness (m)", &thickness, 0.01f, 0.5f);
    ImGui::SliderInt("Steps", &steps, 4, 64);
    ImGui::SliderFloat("Fade start (m)", &fadeStart, 5.0f, 200.0f);
    ImGui::SliderFloat("Fade end (m)", &fadeEnd, 5.0f, 300.0f);
}

} // namespace vfx
