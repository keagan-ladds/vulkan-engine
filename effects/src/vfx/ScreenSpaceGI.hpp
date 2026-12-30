#pragma once

// =============================================================================
// ScreenSpaceGIPass - one bounce of diffuse light plus ambient occlusion,
// from what's on screen (sunlit ground brightening the underside of a hut's
// roof, firelight spilling onto nearby walls, contact shadows in crevices).
// Optional; not added by addDefaultEffects():
//
//   renderer.graph().addPass<vfx::ScreenSpaceGIPass>();
//
// Short rays are marched at reduced resolution against SceneDepth/SceneNormal;
// hits gather the lit SceneColor. A ray met what the depth buffer shows if it
// is no more than `thickness` behind it; deeper, it passed behind something
// thin and goes on. A surface lights only what lies in front of it, however
// the ray came to be behind it. The result is blurred while upsampling (an
// exact, depth-aware 4x4 average that cancels the Bayer ray rotation) and
// applied as: scene = scene * ao + bounce. Runs in RenderStage::AfterOpaque
// before ScreenSpaceReflectionsPass (so reflections include the bounce).
// The bounce lights a surface by its albedo. The thin G-buffer has none, so
// it is read off the receiving pixel itself: its lit colour over what a white
// surface would show in the same light (veLitReflectance, one lighting
// evaluation per traced pixel that got any bounce). Dark surfaces take little
// of the light off sunlit ground, white ones most of it.
//
// With hardware ray tracing (ve::RayTracingSystem) the rays are traced against
// the whole scene instead (rt_gi.frag): occlusion and bounce from things off
// screen or hidden, longer bounce rays; on-screen hits reuse the lit
// SceneColor, others are shaded from their material (sun + shadow ray, ambient).
// =============================================================================

#include "vfx/ScreenSpaceTrace.hpp"

namespace vfx {

/// Screen-space global illumination: one bounce of light from what's on screen.
class ScreenSpaceGIPass : public ScreenSpaceTracePass {
public:
    /// @param resolutionScale trace resolution relative to the screen.
    explicit ScreenSpaceGIPass(float resolutionScale = 0.5f);
    void onGui() override;

    float radius = 2.5f;     ///< ray length (m)
    float intensity = 1.0f;  ///< bounce light strength
    float aoStrength = 0.7f; ///< 0 = no occlusion
    /// Screen space: how thick (m, along its normal) whatever the depth buffer shows is taken to be. A ray that is
    /// deeper than this behind a surface passed behind something thin and goes on; within it, it met the surface
    /// (occlusion, and bounce where the surface faces the receiving point). Smaller lets light and sky through
    /// railings, posts and grass onto what stands behind them; too small (under the longest step of a ray, about
    /// `radius` / `steps` * 2) and rays slip through solid things. `radius` or more: anything nearer the camera
    /// stops a ray that passes behind it. Not used when the pass traces real rays.
    float thickness = 0.5f;
    int rays = 3;            ///< per pixel per frame (x 16 rotations in the 4x4 upsample, x ~25 frames accumulated)
    int steps = 8;           ///< per ray
    float rayLength = 12.0f; ///< ray traced: how far bounce light is gathered from (m); AO still uses `radius`
    int rtRays = 2;          ///< ray traced: rays per pixel per frame (half as many under Ray Reconstruction, which traces every pixel of the scene)
    /// Ray traced: `intensity` is multiplied by this. Rays gather bounce from
    /// much further than the screen-space march, and the ambient light already
    /// has a ground bounce of its own, so full strength washes out contact
    /// occlusion (0.5: about the screen-space look in sun, a little darker in shade).
    float rtBounceScale = 0.5f;

protected:
    void pushTrace(ve::RenderContext& ctx, const Inputs& in) override;
    /// Sets the apply pass's push constants.
    void pushApply(ve::RenderContext& ctx, const Inputs& in, uint32_t result, glm::vec2 size) override;
};

} // namespace vfx
