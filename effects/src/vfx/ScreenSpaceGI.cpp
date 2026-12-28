#include "vfx/ScreenSpaceGI.hpp"

#include <imgui.h>

namespace vfx {

namespace {
struct TracePush {
    glm::vec4 params;
    uint32_t depthTex;
    uint32_t normalTex;
    uint32_t colorTex;
    uint32_t rays;
    float thickness; // ssgi.frag only
    uint32_t reflectanceTex;
};
struct ApplyPush {
    glm::vec2 size;
    uint32_t ssgi;
    uint32_t depthTex;
    uint32_t normalTex;
};
} // namespace

ScreenSpaceGIPass::ScreenSpaceGIPass(float resolutionScale)
    // Depth-aware 4x4 upsample; blend: dst = src.rgb + dst * src.a.
    : ScreenSpaceTracePass("Screen-space GI", 0, resolutionScale,
                           {"SSGI", "ssgi.frag", "ssgi_apply.frag", ve::BlendMode::InscatterTransmittance, "rt_gi.frag", true})
{
}

void ScreenSpaceGIPass::pushTrace(ve::RenderContext& ctx, const Inputs& in)
{
    // rt_gi.frag: w = bounce ray length; ssgi.frag: w = march steps.
    const float w = rayTraced() ? rayLength : static_cast<float>(steps);
    ctx.push(TracePush{{radius, intensity * (rayTraced() ? rtBounceScale : 1.0f), aoStrength, w},
                       in.depth,
                       in.normal,
                       in.color,
                       static_cast<uint32_t>(rayTraced() ? rtRays : rays),
                       thickness,
                       in.reflectance});
}

void ScreenSpaceGIPass::pushApply(ve::RenderContext& ctx, const Inputs& in, uint32_t result, glm::vec2 size)
{
    ctx.push(ApplyPush{size, result, in.depth, in.normal});
}

void ScreenSpaceGIPass::onGui()
{
    if (renderer().rayTracing().supported()) {
        ImGui::Checkbox("Hardware ray tracing", &rayTracing);
        ImGui::SameLine();
        ImGui::TextDisabled(rayTraced() ? "(tracing)" : "(screen space)");
    }
    ImGui::SliderFloat("Bounce intensity", &intensity, 0.0f, 4.0f);
    ImGui::SliderFloat("AO strength", &aoStrength, 0.0f, 1.0f);
    ImGui::SliderFloat("Radius", &radius, 0.25f, 10.0f);
    if (rayTraced()) {
        ImGui::SliderFloat("Bounce ray length", &rayLength, 1.0f, 50.0f);
        ImGui::SliderFloat("Ray-traced bounce scale", &rtBounceScale, 0.0f, 1.0f);
        ImGui::SliderInt("Rays", &rtRays, 1, 8);
    } else {
        ImGui::SliderFloat("Thickness", &thickness, 0.05f, 5.0f);
        ImGui::SliderInt("Rays", &rays, 1, 16);
        ImGui::SliderInt("Steps", &steps, 2, 32);
    }
    ImGui::Checkbox("Temporal accumulation", &temporal.enabled);
    if (temporal.enabled) ImGui::SliderFloat("New frame weight", &temporal.blend, 0.02f, 1.0f);
}

} // namespace vfx
