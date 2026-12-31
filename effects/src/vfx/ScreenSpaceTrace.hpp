#pragma once

// =============================================================================
// ScreenSpaceTracePass - the shared shape of ScreenSpaceGIPass and
// ScreenSpaceReflectionsPass:
//   1. trace: a full-screen shader at reduced resolution reads SceneDepth,
//      SceneNormal and the lit SceneColor and writes <Name>Buffer (first, for
//      effects that light the surfaces they trace from: how much light each
//      surface sends back, lit_reflectance.frag);
//   2. TemporalAccumulator blends it with the reprojected history;
//   3. apply: a full-screen shader upsamples the result and blends it over
//      SceneColor.
// Subclasses provide the shader names, blend mode and push constants.
//
// Hardware ray tracing: on GPUs that have it (ve::RayTracingSystem::active()),
// step 1 uses the subclass's ray-traced shader instead (same inputs and
// output, rays against the whole scene instead of the depth buffer), unless
// `rayTracing` is switched off. Steps 2 and 3 stay the same, except that with
// DLSS Ray Reconstruction (ve::Renderer::rayReconstructionActive()) the
// ray-traced result skips step 2: Ray Reconstruction denoises it instead.
// =============================================================================

#include "vfx/TemporalAccumulator.hpp"

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>

#include <string>

namespace vfx {

/// Base of screen-space ray-traced effects (SSR, SSGI): a trace pass at reduced resolution, temporal accumulation, and an apply pass over SceneColor.
class ScreenSpaceTracePass : public ve::RenderPass {
public:
    ~ScreenSpaceTracePass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onResize(ve::RenderGraph&) override { temporal.invalidate(); }

    TemporalAccumulator temporal; ///< accumulates over frames (much less noise); temporal.enabled = false to disable
    /// Trace with hardware ray tracing where the GPU supports it (false: always
    /// the screen-space version, e.g. for A/B comparisons).
    bool rayTracing = true;
    /// Whether this frame traces with hardware rays (set during execute()).
    bool rayTraced() const { return m_rayTraced; }
    /// Whether this frame hands its rays to DLSS Ray Reconstruction as they are: traced at the
    /// scene's full resolution, neither accumulated nor blurred (Renderer::rayReconstructionActive()).
    bool raw() const { return m_raw; }

protected:
    /// The shaders and blending of a derived pass.
    struct Shaders {
        std::string prefix;      ///< "SSGI" -> SSGIBuffer + the accumulator's textures
        std::string trace;       ///< fragment shaders
        std::string apply;  ///< Fragment shader that applies the result to SceneColor.
        ve::BlendMode applyBlend;  ///< How the apply pass blends.
        std::string rayTrace;    ///< Ray-traced trace shader (same push constants, inputs and output); empty = none.
        bool lit = false;        ///< The trace shaders light the surfaces they trace from: Inputs::reflectance is drawn for them (it reads the shadow maps).
        bool hitDistance = false; ///< The ray-traced shader also writes how far its ray went, in metres (location 1): Ray Reconstruction's specular hit distance.
        bool materials = false;   ///< The apply shader reads the surfaces' materials (Inputs::albedo) and lights: it is bound the albedo G-buffer.
    };
    /// @param resolutionScale trace resolution relative to the screen (0.5 = half).
    ScreenSpaceTracePass(std::string name, int order, float resolutionScale, Shaders shaders);

    /// Inputs for the shaders (bindless indices).
    struct Inputs {
        uint32_t depth;   ///< Scene depth.
        uint32_t normal;  ///< Thin G-buffer (normal + roughness).
        uint32_t color;   ///< Scene colour.
        /// The surfaces' reflectance (rgb) and their share of fill light (a), at the trace's size (Shaders::lit; otherwise unset).
        uint32_t reflectance;
        uint32_t albedo; ///< Albedo G-buffer: base colour + metallic (Shaders::materials; otherwise unset).
    };
    /// Push constants for the trace, and for the apply (`result` = the
    /// accumulated buffer, `size` = its size in texels).
    virtual void pushTrace(ve::RenderContext& ctx, const Inputs& in) = 0;
    /// Sets the push constants of the apply pass (`result` = the accumulated trace's bindless index).
    virtual void pushApply(ve::RenderContext& ctx, const Inputs& in, uint32_t result, glm::vec2 size) = 0;

private:
    float m_scale;
    Shaders m_shaders;
    ve::PipelineHandle m_trace;
    ve::PipelineHandle m_drawReflectance, m_drawReflectanceVisibility; ///< the second for frames with a LightVisibilityPass
    ve::PipelineHandle m_apply;
    ve::PipelineHandle m_rayTrace; ///< only on GPUs with ray tracing
    /// The textures of one trace resolution.
    struct Targets {
        ve::TextureId buffer = ve::kNoTexture;      ///< The trace's result.
        ve::TextureId reflectance = ve::kNoTexture; ///< Inputs::reflectance (Shaders::lit).
        ve::TextureId hitDistance = ve::kNoTexture; ///< Shaders::hitDistance (ray tracing GPUs only).
    };
    Targets createTargets(const std::string& prefix, float scale);
    const Targets& targets() const { return m_raw ? m_rawTargets : m_targets; }
    Targets m_targets;    ///< at m_scale
    Targets m_rawTargets; ///< at the scene's resolution, created when raw() is first needed
    bool m_rayTraced = false;
    bool m_raw = false;
};

} // namespace vfx
