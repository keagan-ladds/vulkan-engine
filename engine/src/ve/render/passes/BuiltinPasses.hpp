#pragma once

#include <cmath>

// =============================================================================
// The engine's built-in render passes (always present, can be disabled):
//
//   ShadowPass       Shadow      directional cascades + point light cubes
//   DepthPrepass     Opaque      depth of the opaque meshes, so OpaquePass shades only what is visible
//   LightVisibilityPass Opaque   sun shadow, sky visibility and ground bounce once per pixel of that depth
//   OpaquePass       Opaque      clears SceneColor (and SceneDepth without a pre-pass), draws opaque + alpha-test queues
//   TransparentPass  Transparent draws the transparent queue back to front
//   VelocityPass     AfterOpaque motion vectors of moving objects (for TAA)
//   TemporalAAPass   PostProcess temporal anti-aliasing (RendererSettings::temporalAA), before other post effects;
//                                also the Temporal upscaler (scene at render size -> PostColor at output size)
//   UpscalePass      PostProcess DLSS (-> PostColor), output-sized depth for overlays, fallback blit
//   CompositePass    Composite   exposure + tonemapping + simple grading -> Backbuffer
//
// Effects (sky, fog, bloom, particles) live in the optional ve_effects module
// and slot in between using RenderStage.
// =============================================================================

#include "ve/render/passes/FullscreenPass.hpp"

namespace ve {

class Shader;

class VendorUpscaler;

/// GPU skinning of every active SkinnedMeshRenderer (first thing in the frame).
class SkinningPass : public RenderPass {
public:
    SkinningPass() : RenderPass("Skinning", RenderStage::Shadow, -200) { runsWhileLoading = true; }
    void declare(PassBuilder&) override {}
    void execute(RenderContext& ctx) override;
};

/// Uploads changed instances and runs GPU culling for every InstanceGroup
/// (camera + directional shadow cascades) before anything is drawn.
class InstanceCullPass : public RenderPass {
public:
    InstanceCullPass() : RenderPass("Instance culling", RenderStage::Shadow, -100) { runsWhileLoading = true; } ///< instance uploads
    void declare(PassBuilder& builder) override; ///< last frame's depth pyramid, if occlusion culling
    void execute(RenderContext& ctx) override;
    void onGui() override;
};

/// Hardware ray tracing: builds this frame's acceleration structures
/// (RayTracingSystem::record) after skinning and instance culling, before
/// anything traces rays. Does nothing on GPUs without ray tracing; disabling
/// it turns ray tracing off (every effect falls back to its rasterised path).
class RayTracingPass : public RenderPass {
public:
    RayTracingPass() : RenderPass("Ray tracing", RenderStage::Shadow, -50) { runsWhileLoading = true; } ///< (loading screens build BLASes without a budget)
    void declare(PassBuilder&) override {}
    void execute(RenderContext& ctx) override;
    void onGui() override;
};

/// Renders directional cascades and point-light cube faces (caching unchanged
/// faces). With enough to draw, the views are recorded in parallel, each into
/// its own secondary command buffer (Renderer::parallelRecording).
class ShadowPass : public RenderPass {
public:
    ShadowPass() : RenderPass("Shadows", RenderStage::Shadow) {}
    ~ShadowPass() override;
    void setup(RenderGraph& graph) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;

private:
    uint64_t materialHash(uint32_t gpuIndex); ///< of its GpuMaterial bytes, cached for this frame
    /// One view to render this frame: its casters, and where it's recorded.
    struct ViewJob {
        const ShadowView* view = nullptr;
        std::vector<uint32_t> items;      ///< casters in the view (reused between frames)
        bool cullLater = false;           ///< a cascade: items are culled where it's recorded (worker)
        VkCommandBuffer cmd = VK_NULL_HANDLE; ///< parallel: its secondary command buffer
        RenderStats stats;                ///< parallel: its draw counts (merged after)
    };
    /// Records one view: (cull a cascade's casters,) begin rendering, items,
    /// instance batches, (other casters), end.
    void recordView(RenderContext& ctx, ViewJob& job, bool worker);

    PipelineHandle m_outsidePipeline;     ///< fills the part of a cascade nobody looks up (ShadowView::outside)
    std::vector<uint32_t> m_casters;      ///< this frame's shadow-casting items
    std::vector<uint32_t> m_lightCasters; ///< the current point light's casters (in range)
    std::vector<ViewJob> m_jobs;          ///< this frame's views to render ([0, m_jobCount))
    size_t m_jobCount = 0;
    std::vector<std::pair<uint64_t, uint64_t>> m_materialHashes; ///< per material: {frame stamp, hash}
    uint64_t m_materialHashStamp = 0;
    std::vector<uint64_t> m_pointFaceHash; ///< per point-shadow layer: inputs of its last render (0 = none)
    uint32_t m_pointFacesRendered = 0, m_pointFacesCached = 0;
};

/// Lays down the depth of the opaque meshes that can take part, so OpaquePass
/// shades each pixel once (RendererSettings::depthPrepass; nothing when off).
class DepthPrepass : public RenderPass {
public:
    DepthPrepass() : RenderPass("Depth pre-pass", RenderStage::Opaque, -100) {}
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;
};

/// How much of the sun, the lamps, the sky and the ground's bounce reaches each pixel of
/// the depth pre-pass, worked out once per pixel for every shader that lights
/// it (frame.lightVisibility; engine/shaders/light_visibility.frag): sun and
/// lamps for every pixel, sky and bounce at half size and spread along each surface. Of the lamps, the
/// first four that cast shadows, ray traced or from shadow maps, and where shadows are ray traced
/// 28 more of those near a pixel (light_visibility_lamps.frag); others are looked up where they are lit. Runs with
/// the pre-pass, does nothing without it.
class LightVisibilityPass : public RenderPass {
public:
    LightVisibilityPass() : RenderPass("Light visibility", RenderStage::Opaque, -90) {}
    ~LightVisibilityPass() override;
    void setup(RenderGraph& graph) override;
    void prepare(FrameData& frame) override; ///< frame.globals.lightVisibility
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;

private:
    TextureId m_soft = kNoTexture; ///< half size: sky and bounce of every fourth pixel
    TextureId m_sun = kNoTexture, m_sky = kNoTexture, m_depth = kNoTexture, m_lamps = kNoTexture;
    TextureId m_lampList = kNoTexture; ///< the ray-traced shadows of the lamps after the first four
    PipelineHandle m_softPipeline, m_pipeline, m_lampListPipeline;
    bool m_lampsStored = false; ///< m_lampList is drawn this frame
};

/// Draws opaque geometry (meshes, instances) into SceneColor, the thin G-buffer and depth.
class OpaquePass : public RenderPass {
public:
    OpaquePass() : RenderPass("Opaque", RenderStage::Opaque) {}
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;
    glm::vec4 clearColor{0.0f, 0.0f, 0.0f, 1.0f}; ///< Background where nothing (not even sky) draws.
};

/// Draws transparent items back to front over the lit scene.
///
/// Items of a shader with ShaderDesc::surfaceFragment (water) are lit once per
/// pixel (RendererSettings::surfacePass): the last of them drawn at a pixel
/// goes into targets of its own first, and is shaded in one draw where the
/// farthest of them comes in the order. So other transparent things are drawn over that
/// surface even where they are under it, unless they are farther away than
/// all of it. One such shader a frame: items of a second one are drawn as usual.
class TransparentPass : public RenderPass {
public:
    TransparentPass() : RenderPass("Transparent", RenderStage::Transparent) {}
    void prepare(FrameData& frame) override; ///< whether anything is lit once per pixel this frame
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;
    /// Whether this frame lights a shader's surfaces once per pixel (see above).
    bool surfacesShaded() const { return m_shader != nullptr; }

private:
    void drawSurfaces(RenderContext& ctx);

    Shader* m_shader = nullptr; ///< this frame's, lit once per pixel (null: none)
    TextureId m_surfaceDepth = kNoTexture, m_surfaceData = kNoTexture, m_surfaceMaterial = kNoTexture; ///< made when first needed
};

/// Depth pyramid for occlusion culling (RendererSettings::occlusionCulling):
/// after the opaque geometry, SceneDepth is reduced to 512x256 .. 1x1 levels
/// holding the farthest depth of their area. Next frame, InstanceCullPass tests
/// each instance's bounding box (projected with last frame's camera) against
/// the level where it covers at most 2x2 texels: if all of it lies behind that
/// depth, it is hidden.
class HiZPass : public RenderPass {
public:
    HiZPass() : RenderPass("Hi-Z pyramid", RenderStage::AfterOpaque, -900) {}
    ~HiZPass() override;
    void setup(RenderGraph& graph) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    /// The pyramid built last frame (for this frame's cull), or null.
    const std::array<uint32_t, kHiZLevels>* lastFrame(uint64_t frameNumber) const;
    const std::array<TextureId, kHiZLevels>& textures() const { return m_levels; } ///< The pyramid's graph textures.

private:
    std::array<TextureId, kHiZLevels> m_levels{};
    std::array<uint32_t, kHiZLevels> m_indices{};
    PipelineHandle m_pipeline;
    uint64_t m_builtFrame = ~0ull;
    bool m_active = false;
};

/// Motion vectors for objects that moved since last frame (their world matrix
/// changed): each is drawn again into Velocity (RG16F, where it was on screen
/// last frame minus where it is now, in UV), where it is the visible surface.
/// Everything else keeps the cleared value (> 10 = "not moving"), for which
/// TAA derives the motion from depth and the camera. Skinned meshes are
/// drawn too, with last frame's skinned vertices, so their deformation moves;
/// other vertex animation (wind) isn't included. Only runs with TAA or DLSS.
class VelocityPass : public RenderPass {
public:
    VelocityPass() : RenderPass("Motion vectors", RenderStage::AfterOpaque, -1000) {}
    ~VelocityPass() override;
    void setup(RenderGraph& graph) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    TextureId velocity() const { return m_velocity; } ///< The motion-vector texture.

private:
    TextureId m_velocity = kNoTexture;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_skinnedPipeline = VK_NULL_HANDLE; ///< two vertex streams: now and last frame
    VkPipeline m_windPipeline = VK_NULL_HANDLE;    ///< still meshes / instances that sway, instances that move (velocity_wind.*)
    VkPipeline m_creaturePipeline = VK_NULL_HANDLE; ///< animals of a flock (velocity_creature.vert)
    bool m_active = false;
};

/// Temporal anti-aliasing: blends the (jittered) frame into a history
/// reprojected with the camera motion (from depth), clipped to the current
/// 3x3 neighbourhood so moving objects don't leave trails. Only runs while
/// Renderer::temporalAAActive() (RendererSettings::temporalAA or the Temporal
/// upscaler; it also jitters the camera). While upscaling, the history is at
/// the output size and each output pixel weighs the render pixels around it
/// by distance: the result goes to PostColor instead of back into SceneColor.
class TemporalAAPass : public RenderPass {
public:
    TemporalAAPass() : RenderPass("Temporal AA", RenderStage::PostProcess, -100) {}
    ~TemporalAAPass() override;
    void setup(RenderGraph& graph) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;

    float feedback = 0.9f; ///< history weight (higher = smoother, more ghosting)

private:
    TextureId m_history[2] = {kNoTexture, kNoTexture};
    PipelineHandle m_pipeline;
    uint32_t m_frame = 0;
    VkExtent3D m_extent{};     ///< history size of the last resolve
    VkExtent2D m_renderSize{}; ///< scene size of the last resolve
    uint64_t m_lastFrame = 0; ///< frame number of the last resolve (history is stale after a gap)
    bool m_active = false;
};

/// While Renderer::upscaling(): resamples SceneDepth into the output-sized
/// PostDepth (Renderer::outputDepth(), for debug lines over the output) and,
/// for a vendor upscaler (DLSS, FSR, XeSS), fills motion vectors for every pixel
/// (VelocityPass's, else camera motion from depth) and has it write PostColor.
/// If nothing else wrote PostColor (TAA disabled, the upscaler failed), it is a
/// bilinear blit of SceneColor. With DLSS Ray Reconstruction
/// (Renderer::rayReconstructionActive()) it first builds the diffuse and
/// specular albedo guides from the G-buffer (rr_guides.frag). Its F1 section
/// holds the upscaler settings.
class UpscalePass : public RenderPass {
public:
    UpscalePass() : RenderPass("Upscaling", RenderStage::PostProcess, -90) {}
    /// Build the Ray Reconstruction guides every frame even while it isn't
    /// running (to look at them, or test them). F1 > Upscaling.
    bool buildRayReconstructionGuides = false;
    /// Ray Reconstruction's diffuse albedo guide (RGBA16F, render size; base
    /// colour × (1 − metallic), 0.5 for the sky); kNoTexture until first built.
    TextureId diffuseAlbedoGuide() const { return m_diffuseGuide; }
    /// Ray Reconstruction's specular albedo guide (RGBA16F, render size; the
    /// environment BRDF's F0 × A + B, 0 for the sky); kNoTexture until first built.
    TextureId specularAlbedoGuide() const { return m_specularGuide; }
    /// World normal (xyz) and roughness (w, 0..1; all 0 for the sky) for Ray Reconstruction (kNoTexture until first built).
    TextureId normalRoughnessGuide() const { return m_normalGuide; }
    /// This frame's motion of every pixel (RG16F, render size: last frame's UV minus this frame's); kNoTexture
    /// unless a vendor upscaler or frame generation runs.
    TextureId motion() const { return m_drawMotion ? m_motion : kNoTexture; }
    /// Ray Reconstruction's specular hit distance: metres from each surface to what it reflects, at the scene's
    /// size (65504 = the sky, 0 = none traced). The pass that traces reflections sets it in every prepare(); it holds for that frame.
    TextureId specularHitDistance = kNoTexture;
    /// Multiplies the jitter handed to the vendor upscaler per axis (1 or -1):
    /// a debugging aid for a runtime whose sign convention differs (thin lines
    /// doubling or the image swimming while still). F1 > Upscaling.
    glm::vec2 jitterSign{1.0f, 1.0f};
    ~UpscalePass() override;
    void setup(RenderGraph& graph) override;
    void prepare(FrameData& frame) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;

private:
    enum class Mode { Off, DepthOnly, Vendor, Blit };
    void blit(RenderContext& ctx); ///< SceneColor -> PostColor (bilinear)
    Mode m_mode = Mode::Off;
    bool m_drawMotion = false;          ///< draw motion() this frame
    bool m_guides = false;              ///< build the Ray Reconstruction guides this frame
    TextureId m_diffuseGuide = kNoTexture, m_specularGuide = kNoTexture, m_normalGuide = kNoTexture;
    TextureId m_hitDistance = kNoTexture; ///< specularHitDistance, taken for this frame
    PipelineHandle m_guidePipeline;     ///< rr_guides.frag
    TextureId m_motion = kNoTexture;  ///< vendor upscaler motion vectors (render size; created on first use)
    PipelineHandle m_motionPipeline;  ///< dlss_motion.frag
    VkPipeline m_depthPipeline = VK_NULL_HANDLE; ///< depth_resample.frag (writes depth only)
    uint64_t m_lastVendorFrame = ~0ull;
    VendorUpscaler* m_lastVendor = nullptr; ///< (a switch resets the history)
};

/// Keeps a copy of the scene from just before transparent things are drawn, in
/// frames with DLSS Ray Reconstruction (its guide against smearing particles
/// and glass); does nothing otherwise.
class OpaqueColorPass : public RenderPass {
public:
    OpaqueColorPass() : RenderPass("Colour before transparency", RenderStage::Transparent, -1000) {}
    void prepare(FrameData& frame) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    /// This frame's copy (SceneColor's size and format), or kNoTexture when there is none.
    TextureId copy() const { return m_active ? m_copy : kNoTexture; }

private:
    bool m_active = false;
    TextureId m_copy = kNoTexture;
};

/// Makes the frames between the last rendered one and this one
/// (Renderer::generatedFrames(); DLSS Frame Generation), last of all passes.
/// They land in the frame's images (Renderer::frameImages()). Does nothing otherwise.
class FrameGenerationPass : public RenderPass {
public:
    FrameGenerationPass() : RenderPass("Frame generation", RenderStage::Overlay, 1 << 20) {}
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    /// How many of this frame's generated frames came out (0 if it failed, or after a cut or gap: there is nothing to go between).
    uint32_t made() const { return m_made; }

private:
    uint32_t m_made = 0;
    uint64_t m_lastFrame = ~0ull;
};

/// On an HDR display (Renderer::hdrFrame()): turns the finished frame from linear
/// colour into the display's signal, after the interface. Does nothing otherwise.
class DisplayEncodePass : public RenderPass {
public:
    DisplayEncodePass() : RenderPass("Display signal", RenderStage::Overlay, (1 << 20) - 1) { runsWhileLoading = finishesPicture = true; }
    ~DisplayEncodePass() override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    /// Draws the backbuffer's signal into the target being rendered to (in the display's format).
    void draw(RenderContext& ctx);

private:
    PipelineHandle m_pipeline;
    VkFormat m_format = VK_FORMAT_UNDEFINED; ///< m_pipeline's
};

/// Copies the picture before the interface is drawn over it, in frames with
/// frame generation: so the interface isn't dragged along with what moves behind it.
class HudlessPass : public RenderPass {
public:
    HudlessPass() : RenderPass("Frame without interface", RenderStage::Overlay, -(1 << 20)) {}
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
};

/// HDR -> display. Settings are public so games can drive them (e.g. dim at night).
class CompositePass : public FullscreenPass {
public:
    CompositePass();
    void prepare(FrameData& frame) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;

    /// A grading pass (e.g. vfx::ColorGradingPass) that already applied exposure,
    /// grading and tonemapping calls this from its prepare() every frame; the
    /// composite then only adds vignette + dither. Cleared after each frame, so
    /// disabling the grading pass falls back to the built-in tonemapping.
    void useGradedInput(TextureId texture) { m_graded = texture; }
    /// exposure * exposureMultiplier * 2^exposureCompensation.
    float effectiveExposure() const { return exposure * exposureMultiplier * std::exp2(exposureCompensation); }

    float exposure = 1.0f;           ///< Linear exposure multiplier.
    float exposureMultiplier = 1.0f; ///< transient boosts (lightning flashes); multiplies exposure
    float exposureCompensation = 0.0f; ///< EV stops on top of everything (photo mode, brightness setting)
    float contrast = 1.05f;    ///< 1 = unchanged.
    float saturation = 1.1f;   ///< 1 = unchanged, 0 = grey.
    float vignette = 0.25f;    ///< Corner darkening (0 = none).
    glm::vec3 tint{1.0f}; ///< colour balance multiplier
    int tonemapper = 0;   ///< 0 = ACES (fitted), 1 = Reinhard, 2 = none

private:
    TextureId m_graded = kNoTexture;
};

} // namespace ve
