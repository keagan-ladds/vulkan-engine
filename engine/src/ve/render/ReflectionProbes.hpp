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
//             cube is lit from - base colour, normal, roughness, metallic,
//             emitted light and the distance to each texel, drawn four times larger
//             and averaged down with how much of each texel is covered
//             (probe_resolve.frag);
//   light     the captured texels lit with this frame's sun, lamps, sky
//             and the light the room bounces (probe_relight.frag), again and
//             again, so the cube follows the time of day, the weather and
//             whichever lamps are on;
//   blur      four blurred copies, for rougher surfaces (probe_blur.frag).
//
// Shaders read them in veAmbient (veReflectionProbes in ve_lighting.glsl):
// box-projected, so a reflected window sits where the window is.
//
// The camera probe (ReflectionProbeSettings::cameraProbe) is one more cube
// that follows the camera, for everything outside the boxes: captured again
// as the camera moves (six frames, into the spare of its two cubes), lit, and
// faded in over the one before. Surfaces near the camera reflect it along
// the reflected ray as it is (veCameraProbe: no box, it is "what is around
// here"), and water its far shore.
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
    /// A face is drawn this many times larger each way and averaged down, so
    /// that thin things (reeds, a far bank, a fence) cover the share of a
    /// texel they fill instead of hitting or missing it.
    static constexpr uint32_t kCaptureScale = 4;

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
    /// Throws the camera probe's cubes away: the next one appears at once instead of fading in (after a teleport or a cut).
    void resetCameraProbe() { m_camera = CameraProbe{}; }
    /// Whether a probe has a lit cube that surfaces in its box reflect.
    /// @param probe the ReflectionProbe component's address
    bool ready(const void* probe) const;
    /// Captures every probe again (after the scene around them changed a lot).
    void invalidate();
    /// Whether the camera probe has a lit cube (ReflectionProbeSettings::cameraProbe; a few frames after it is switched on).
    bool cameraProbeReady() const { return m_camera.shown >= 0; }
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
        bool blur = false;   ///< Relight: blur the cube afterwards
        bool twice = false;  ///< Relight: light, blur, and again (a new cube gets its bounce at once)
        bool camera = false; ///< the camera probe's cube
        bool hadLight = false; ///< Relight: the cube was lit before (its blurred copy is its bounce)
        glm::vec3 position{0.0f}; ///< capture point (world)
    };
    /// The probe that follows the camera: two cubes, one shown and one being captured.
    struct CameraProbe {
        int shown = -1;          ///< which of its two cubes is shown (-1: none yet)
        bool hasOlder = false;   ///< the other one holds the cube before (to fade from)
        float blend = 1.0f;      ///< share of the shown cube (it fades in over the older)
        bool capturing = false;  ///< the other cube is being captured
        uint32_t captured = 0;   ///< faces of it so far
        glm::vec3 pending{0.0f}; ///< where from
        glm::vec3 position{0.0f}; ///< where the shown cube was captured from
        float age = 0.0f;        ///< seconds since
        bool owesRound = false;  ///< the boxes get a turn at being lit before its next capture
    };

    std::array<Slot, kMaxReflectionProbes> m_slots;
    Job m_job;
    CameraProbe m_camera;
    uint32_t m_cursor = 0; ///< slot the round of relighting is at
    bool m_cleared = false;
    uint32_t m_captures = 0, m_relights = 0;
    TextureId m_albedo = kNoTexture, m_normal = kNoTexture, m_emissive = kNoTexture, m_depth = kNoTexture, m_lit = kNoTexture;
    std::array<TextureId, kReflectionProbeBlurLevels> m_blur{kNoTexture, kNoTexture, kNoTexture, kNoTexture};
    TextureId m_drawEmissive = kNoTexture, m_drawNormal = kNoTexture, m_drawAlbedo = kNoTexture; ///< the face as drawn (kCaptureScale x)
    PipelineHandle m_relightPipeline, m_blurPipeline, m_resolvePipeline;
};

} // namespace ve
