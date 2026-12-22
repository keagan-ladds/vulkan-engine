#pragma once
// =============================================================================
// Reflection probes (docs/24-reflection-probes.md)
//
// A ReflectionProbe (scene/Components.hpp) is a box whose inside reflects a
// cube map of the scene around a point in it. ReflectionProbePass keeps those
// cubes for the probes nearest the camera:
//
//   capture   one cube face per frame, drawn with the scene's own shaders
//             (PassKind::Capture) from the probe's point: not lit, but what a
//             cube is lit from - base colour, normal + roughness, emitted
//             light and the distance to each texel;
//   light     the captured texels lit with this frame's sun, sky and the
//             light the room bounces (probe_relight.frag), again and again,
//             so the cube follows the time of day and the weather;
//   blur      four blurred copies, for rougher surfaces (probe_blur.frag).
//
// Shaders read them in veAmbient (veReflectionProbes in ve_lighting.glsl):
// box-projected, so a reflected window sits where the window is.
// =============================================================================

#include "ve/render/GpuTypes.hpp"
#include "ve/render/PipelineHandle.hpp"
#include "ve/render/RenderGraph.hpp"

#include <array>
#include <cstdint>

#include <glm/glm.hpp>

namespace ve {

struct FrameData;

/// Captures, lights and blurs the cubes of the ReflectionProbes nearest the
/// camera (see the top of this file). One of the renderer's own passes:
/// `renderer.graph().findPass<ReflectionProbePass>()`.
class ReflectionProbePass : public RenderPass {
public:
    static constexpr uint32_t kFaceSize = 64; ///< Texels across a face of a probe's cube.
    static constexpr uint32_t kBlurSize = 16; ///< Texels across a face of its blurred copies.

    ReflectionProbePass();
    ~ReflectionProbePass() override;

    void setup(RenderGraph& graph) override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;
    void onGui() override;

    /// Picks the probes nearest the camera (of FrameData::reflectionProbeBoxes),
    /// what to do for them this frame (capture a face, or light some), and
    /// fills what shaders read (FrameGlobals::reflectionProbes). The renderer
    /// calls it while it gathers the frame, before instances are culled.
    void schedule(FrameData& frame);
    /// Whether a probe has a lit cube that surfaces in its box reflect.
    /// @param probe the ReflectionProbe component's address
    bool ready(const void* probe) const;
    /// Captures every probe again (after the scene around them changed a lot).
    void invalidate();
    uint32_t captures() const { return m_captures; } ///< Cube faces captured since start.
    uint32_t relights() const { return m_relights; } ///< Cube faces lit since start.

private:
    struct Slot {
        const void* probe = nullptr; ///< whose cube this is: ReflectionProbeBox::id (null: free)
        uint64_t key = 0;        ///< of the probe's box and capture point: a change captures again
        uint32_t captured = 0;   ///< faces captured (6: the whole cube)
        uint32_t relightFace = 0; ///< next face to light
        bool lit = false;        ///< has a lit, blurred cube
        bool seen = false;       ///< among this frame's nearest
        glm::vec3 position{0.0f}; ///< capture point (world)
    };
    struct Job {
        enum class Kind { None, Capture, Relight } kind = Kind::None;
        uint32_t slot = 0, face = 0, faces = 0;
        bool blur = false; ///< Relight: blur the cube afterwards
    };

    std::array<Slot, kMaxReflectionProbes> m_slots;
    Job m_job;
    uint32_t m_cursor = 0; ///< slot the round of relighting is at
    bool m_cleared = false;
    uint32_t m_captures = 0, m_relights = 0;
    TextureId m_albedo = kNoTexture, m_normal = kNoTexture, m_emissive = kNoTexture, m_depth = kNoTexture, m_lit = kNoTexture;
    std::array<TextureId, kReflectionProbeBlurLevels> m_blur{kNoTexture, kNoTexture, kNoTexture, kNoTexture};
    PipelineHandle m_relightPipeline, m_blurPipeline;
};

} // namespace ve
