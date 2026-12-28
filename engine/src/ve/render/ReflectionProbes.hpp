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
// What a probe captures can be kept (ReflectionProbeStore: files in the cook
// cache, ve/world/ProbeCook.hpp): a probe whose cube is there loads it on a
// worker thread and copies it in, and captures nothing.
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

#include "ve/core/Jobs.hpp"
#include "ve/gfx/Resources.hpp"
#include "ve/render/FrameData.hpp"
#include "ve/render/GpuTypes.hpp"
#include "ve/render/PipelineHandle.hpp"
#include "ve/render/RenderGraph.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

namespace ve {

/// What a probe captured, on the CPU: six faces of what its cube is lit from,
/// and what it was captured from. A cooked probe is one of these in a file.
struct ReflectionProbeCube {
    ReflectionProbeBox box;       ///< The probe it is of (its place; id and revision mean nothing here).
    uint64_t surroundings = 0;    ///< Hash of the static things around it (SceneGatherer::probeSurroundings).
    uint32_t faceSize = 0;        ///< Texels across a face.
    std::vector<uint16_t> emissive; ///< Half floats, 4 a texel, face after face: emitted light, distance from the capture point (m).
    std::vector<uint16_t> normal;   ///< Half floats, 4 a texel: normal, roughness and metallic packed in one number.
    std::vector<uint8_t> albedo;    ///< sRGB bytes, 4 a texel: base colour, cover.

    /// Whether every array has the size `faceSize` asks for.
    bool valid() const;
    /// The same cube with faces of another size: averaged down, or its texels repeated.
    /// @param size texels across a face, a power of two
    ReflectionProbeCube resized(uint32_t size) const;
    /// Whether it was captured for a probe with this box, axes and capture point (to half a centimetre).
    bool isOf(const ReflectionProbeBox& other) const;
};

/// Where captured cubes are kept between runs (the engine wires it to the cook
/// cache: ve/world/ProbeCook.hpp). Both functions run on worker threads.
struct ReflectionProbeStore {
    /// The kept cube of a probe (ReflectionProbeBox::cookId), or nothing. Empty: probes are always captured.
    std::function<std::optional<ReflectionProbeCube>(uint64_t cookId)> load;
    /// Keeps a cube just captured. Empty (a packaged game): nothing is kept,
    /// and what `load` returns is used without checking the surroundings.
    std::function<void(uint64_t cookId, const ReflectionProbeCube& cube)> save;
};

/// Captures, lights and blurs the cubes of the ReflectionProbes nearest the
/// camera (see the top of this file). One of the renderer's own passes:
/// `renderer.graph().findPass<ReflectionProbePass>()`.
class ReflectionProbePass : public RenderPass {
public:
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
    /// @param surroundings hash of the static things around a probe (SceneGatherer::probeSurroundings)
    void schedule(FrameData& frame, const std::function<uint64_t(const ReflectionProbeBox&)>& surroundings);
    /// Where captured cubes are loaded from and kept (none until this is called). Every probe starts over from it.
    void setStore(ReflectionProbeStore store);
    /// While on, probes whose surroundings change are captured again (the
    /// editor's Edit mode; it needs a store that keeps cubes).
    bool watchSurroundings = false;
    /// Texels across a face of the cubes now (ReflectionProbeSettings::resolution).
    uint32_t faceSize() const { return m_faceSize; }
    /// Throws the camera probe's cubes away: the next one appears at once instead of fading in (after a teleport or a cut).
    void resetCameraProbe() { m_camera = CameraProbe{}; }
    /// Whether a probe has a lit cube that surfaces in its box reflect, up to date with its box and refresh(), and has faded in.
    /// @param probe the ReflectionProbe component's address
    bool ready(const void* probe) const;
    /// Captures every probe again, whatever the store holds (after the scene around them changed a lot).
    void invalidate();
    /// Whether the camera probe has a lit cube (ReflectionProbeSettings::cameraProbe; a few frames after it is switched on).
    bool cameraProbeReady() const { return m_camera.shown >= 0; }
    uint32_t captures() const { return m_captures; } ///< Cube faces captured since start.
    uint32_t loads() const { return m_loads; } ///< Cubes that came from the store since start.
    uint32_t saves() const { return m_saves; } ///< Cubes handed to the store since start.
    /// Whether a probe is still to be captured, loaded, lit or kept (vecook and tests wait for this).
    bool busy() const;
    uint32_t relights() const { return m_relights; } ///< Cube faces lit since start.

private:
    /// Where a slot's captured surfaces come from.
    enum class Source {
        New,     ///< not decided yet (the store is asked first)
        Loading, ///< a worker reads the kept cube
        Upload,  ///< read: to be copied in
        Capture, ///< to be captured, face by face
        Held,    ///< all there
    };
    struct Slot {
        const void* probe = nullptr; ///< whose cube this is: ReflectionProbeBox::id (null: free)
        uint64_t cookId = 0;     ///< ReflectionProbeBox::cookId
        uint64_t key = 0;        ///< of the probe's box and capture point: a change captures again
        Source source = Source::New;
        uint32_t captured = 0;   ///< faces captured (Source::Capture)
        uint32_t relightFace = 0; ///< next face to light
        bool lit = false;        ///< has a lit, blurred cube (perhaps of before the last change)
        float shown = 0.0f;      ///< how far it has faded in since it was first lit (0..1)
        bool stale = true;       ///< its captured surfaces changed since they were lit: all of it next
        bool save = false;       ///< captured, to be kept
        bool seen = false;       ///< among this frame's nearest
        uint64_t surroundings = 0; ///< hash of what stood around it when last looked
        uint32_t settled = 0;    ///< looks in a row that found the same
        uint64_t changedTo = 0;  ///< (watchSurroundings) what it changed to, while that settles
        glm::vec3 position{0.0f}; ///< capture point (world)
        ReflectionProbeBox box;   ///< the probe's box
        std::shared_ptr<std::optional<ReflectionProbeCube>> loaded; ///< what the worker read
        jobs::Handle loading;
    };
    struct Job {
        enum class Kind { None, Capture, Upload, Relight, Save } kind = Kind::None;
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

    /// A captured cube on its way to the store: copied to the CPU, then handed to a worker.
    struct Readback {
        bool active = false;
        uint64_t frame = 0; ///< the frame that copies it
        uint64_t cookId = 0;
        uint32_t revision = 0;
        ReflectionProbeCube cube; ///< without its texels until they arrive
        Buffer buffer;
    };

    void createTextures();
    /// Moves a slot on towards holding its surfaces (asks the store, waits for the surroundings to settle).
    void advance(Slot& slot, const std::function<uint64_t(const ReflectionProbeBox&)>& surroundings, int& looks);
    void finishReadback();
    void executeUpload(RenderContext& ctx);
    void executeSave(RenderContext& ctx);

    std::array<Slot, kMaxReflectionProbes> m_slots;
    ReflectionProbeStore m_store;
    Readback m_readback;
    std::vector<jobs::Handle> m_saving;
    std::unordered_map<uint64_t, uint32_t> m_kept; ///< cookId -> the refresh() count its kept cube was captured at (this run)
    bool m_trustStore = true; ///< cubes kept before this run count (until invalidate())
    uint32_t m_watchCursor = 0;
    uint32_t m_faceSize = 0;
    Job m_job;
    CameraProbe m_camera;
    uint32_t m_cursor = 0; ///< slot the round of relighting is at
    bool m_cleared = false;
    uint32_t m_captures = 0, m_relights = 0, m_loads = 0, m_saves = 0;
    TextureId m_albedo = kNoTexture, m_normal = kNoTexture, m_emissive = kNoTexture, m_depth = kNoTexture, m_lit = kNoTexture;
    std::array<TextureId, kReflectionProbeBlurLevels> m_blur{kNoTexture, kNoTexture, kNoTexture, kNoTexture};
    TextureId m_drawEmissive = kNoTexture, m_drawNormal = kNoTexture, m_drawAlbedo = kNoTexture; ///< the face as drawn (kCaptureScale x)
    PipelineHandle m_relightPipeline, m_blurPipeline, m_resolvePipeline;
};

} // namespace ve
