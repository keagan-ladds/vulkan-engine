#pragma once

// =============================================================================
// ContactShadowsPass - the sun's small shadows, from what's on screen: a
// pebble on the ground, the foot of a grass tuft, a post where it meets the
// floor. The shadow cascades can't hold these (casters under a couple of
// texels are skipped, and the shadow bias leaves a lit gap at every contact),
// and without them things look pasted onto the ground. Optional; not added by
// addDefaultEffects():
//
//   renderer.graph().addPass<vfx::ContactShadowsPass>();
//
// Every sunlit pixel within `fadeEnd` of the camera marches a short way
// (`length`) towards the sun through SceneDepth; where something drawn stands
// in the way, the sun's share of the pixel's light is taken out of SceneColor
// (contact_shadows.frag works the share out from the lighting itself, as the
// thin G-buffer has no albedo). Full resolution, one depth lookup per step,
// jittered per pixel and frame for temporal AA. Runs in
// RenderStage::AfterOpaque before ScreenSpaceGIPass, so bounce light and
// reflections see the shadows.
//
// It only knows what is on screen: something behind the camera or hidden
// behind another object casts nothing here (the cascades still do), and a
// ray that passes more than `thickness` behind what is drawn is taken to
// pass behind something in the foreground, not through it.
//
// With ray-traced sun shadows the pass still runs: rays already shadow what
// is in the acceleration structure (those pixels are left alone), and this
// adds what rays can't see, grass above all.
// =============================================================================

#include <ve/render/passes/FullscreenPass.hpp>

namespace vfx {

/// Screen-space contact shadows for the first directional light (see the top of this file).
class ContactShadowsPass : public ve::FullscreenPass {
public:
    ContactShadowsPass();
    void prepare(ve::FrameData& frame) override;
    void onGui() override;

    float strength = 1.0f;   ///< How much of the sun's light an occluded pixel loses (0 = none: the pass does nothing, 1 = all of it).
    float length = 0.35f;    ///< How far towards the sun a pixel looks for something in the way (m). Longer shadows are the cascades' job.
    /// How thick whatever the march meets is taken to be (m): it shadows a
    /// pixel whose ray passes less than this far behind its visible surface
    /// (plus two pixels' width at that distance). Too small and only the
    /// very edge of a thing casts (at 0.06 a grass tuft has next to no shade
    /// at its foot); too large and whatever is in the foreground shadows what
    /// is behind it (at 0.25 a tuft casts a solid lump).
    float thickness = 0.12f;
    float fadeStart = 45.0f; ///< Distance from the camera where the shadows start to fade (m).
    float fadeEnd = 70.0f;   ///< Distance from the camera beyond which no pixel is marched (m).
    int steps = 16;          ///< Depth lookups per sunlit pixel (1..64).
};

} // namespace vfx
