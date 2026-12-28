#pragma once

// =============================================================================
// UnderwaterPass - what the camera sees from inside the water
// (docs/11-rivers.md section 15).
//
// Each frame it finds the water the camera is in: the River or Lake under it
// (ve::Terrain::water, styled by that body's ve::WaterLook) or a vfx::Water
// plane around it. While any part of the lens (the near plane) is under that
// water's surface it draws over SceneColor (underwater.frag), after the
// transparent pass and the fog:
//
//   - the scene through the water: each colour absorbed with distance and
//     replaced by the light the water scatters (the body's deepColor,
//     shallowColor and absorption, times its underwaterFog), exactly as the
//     surface shows it looking in from above;
//   - caustics on everything under the surface (the body's caustics fields);
//   - god rays: shafts of sunlight, cut by the shadows of whatever stands in
//     or floats on the water (the body's godRays; 0 = none);
//   - the water line: with the camera half under, the picture above the
//     line is untouched and the picture below it is under water, separated
//     by the meniscus (a thin band that bends the view, dark with a bright
//     rim). The lens is a dome around the camera, so the line bows when the
//     eye is a little over or under the surface; it follows the surface's
//     ripples and waves, and wanders a little along its length, as water
//     clings to glass. The water's own shaders end the surface at the same
//     dome, so line and surface always meet.
//
// The surface seen from below (the window to the sky straight up, the mirror
// around it) is the water material's work (river.frag, water.frag).
//
// addDefaultEffects adds it. It costs nothing while the camera is out of
// the water. state() tells game code where the camera is (muffle the sound,
// start a breath timer).
// =============================================================================

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>

#include <glm/glm.hpp>

#include <cstdint>

namespace vfx {

/// Draws the view from inside rivers, lakes and water planes (see the top of this file).
class UnderwaterPass : public ve::RenderPass {
public:
    UnderwaterPass();
    ~UnderwaterPass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    bool enabled = true;          ///< Off: the camera sees through the water as through air.
    float fog = 1.0f;             ///< Multiplier on every water's fog (on top of WaterLook::underwaterFog).
    float caustics = 1.0f;        ///< Multiplier on every water's caustics under water (0 = none).
    float godRays = 1.0f;         ///< Multiplier on every water's god rays (0 = none: no march).
    int godRaySteps = 12;         ///< Samples along each view ray for the god rays (4..48).
    /// Half the meniscus band's thickness, in pixels on a 1080-line picture
    /// (it scales with the resolution).
    float meniscusWidth = 8.0f;
    float meniscusStrength = 1.0f; ///< How strongly the band bends and darkens the view (0 = a plain line).
    /// How much the view wobbles under water (fraction of the picture; 0 = none).
    float distortion = 0.0015f;
    /// How far the water pulls the colours apart (1 = as designed, 0 = none):
    /// coloured fringes in the meniscus, and towards the edges of the view
    /// under water (none at its centre).
    float chromaticAberration = 1.0f;

    /// Where the camera is relative to the water (last prepared frame).
    struct State {
        bool inWater = false;     ///< The camera is over (or in) water and its lens reaches under the surface: the pass draws.
        bool eyeUnder = false;    ///< The camera's own position is under the surface.
        float surface = 0.0f;     ///< The still surface's height at the camera (m, world).
        /// How far the camera is below the surface (m; negative = above it).
        float depth = 0.0f;
        /// How much of the picture is under the water line (0..1, from the
        /// still surface, to a few percent: ripples move the line a little).
        float covered = 0.0f;
        uint64_t body = 0;        ///< The River / Lake (0: a vfx::Water plane).
    };
    /// See State.
    const State& state() const { return m_state; }

    /// The radius of the lens (m): the dome around the camera whose points
    /// are tested against the water (clear of the near plane out to the
    /// picture's corners).
    /// @param tanHalfFovX tangent of half the horizontal field of view
    /// @param tanHalfFovY tangent of half the vertical field of view
    static float lensRadius(float nearPlane, float tanHalfFovX, float tanHalfFovY);

private:
    struct Push {
        glm::vec4 scatter;
        glm::vec4 extinction;
        glm::vec4 caustics;
        glm::vec4 flow;
        glm::vec4 lens;
        glm::vec4 optics;
        uint32_t scene = 0;
        uint32_t depth = 0;
    };
    State m_state;
    Push m_push{};
    ve::TextureId m_copy = ve::kNoTexture;
    ve::PipelineHandle m_pipeline;
};

} // namespace vfx
