#pragma once

// =============================================================================
// TemporalAccumulator - accumulates a noisy screen-space buffer over frames
// (used by ScreenSpaceGIPass, ScreenSpaceReflectionsPass, the clouds of
// AtmospherePass and VolumetricFogPass).
//
// Owns two ping-ponged history buffers (+ linear depth for rejection). Each
// frame: reproject the history with frame.prevViewProj, reject it where the
// surface changed, clip it to the current 3x3 neighbourhood (mean +- gamma
// sigma) and blend in the new frame. The noisy pass should vary its sampling
// pattern every frame (e.g. by frame.time.z), or there is nothing new to add.
// Sky pixels (nothing drawn) and far-away things (clouds) are reprojected by
// view direction instead (see Reprojection). A camera jump (teleport, cut)
// drops the history by itself.
//
//   setup():   m_accum.setup(renderer(), graph, "SSR", 0.5f);
//   declare(): m_accum.declare(builder);
//   execute(): TextureId smooth = m_accum.resolve(ctx, noisyBuffer);  // Sampled on return
// =============================================================================

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>

#include <glm/glm.hpp>

#include <string>

namespace vfx {

/// Accumulates a noisy screen-space result over frames, reprojected with the camera (SSR, SSGI, clouds, fog).
class TemporalAccumulator {
public:
    /// How a pixel's previous value is found.
    enum class Reprojection {
        Surfaces,       ///< By the surface's world position (scene depth); sky pixels aren't accumulated (SSR, SSGI).
        SurfacesAndSky, ///< Surfaces as above, sky pixels by view direction (fog: it fills the sky too).
        Distant,        ///< Everything by view direction (clouds: kilometres away, only the camera's turning matters).
    };
    ~TemporalAccumulator();
    /// Creates its history textures (`name` prefix, at `scale` of the screen).
    void setup(ve::Renderer& renderer, ve::RenderGraph& graph, const std::string& name, float scale);
    /// Declares its texture uses for this frame.
    void declare(ve::PassBuilder& builder);
    /// Returns the accumulated texture (in Access::Sampled), or `current` if disabled.
    ve::TextureId resolve(ve::RenderContext& ctx, ve::TextureId current);
    /// Drops the history (after a cut or resize).
    void invalidate() { m_valid = false; }

    bool enabled = true;  ///< Off: no accumulation (the raw result is used).
    float blend = 0.1f;     ///< weight of the new frame (~1/blend frames of history; a fresh pixel averages evenly until it has that many)
    float clipGamma = 1.5f; ///< neighbourhood clip width in sigmas (smaller = less ghosting, more noise)
    Reprojection reprojection = Reprojection::Surfaces; ///< How history is found (see Reprojection).
    float cutDistance = 20.0f; ///< A camera jump longer than this (metres, in one frame) drops the history.

private:
    ve::Renderer* m_renderer = nullptr;
    ve::TextureId m_history[2] = {ve::kNoTexture, ve::kNoTexture};
    ve::TextureId m_depth[2] = {ve::kNoTexture, ve::kNoTexture};
    ve::PipelineHandle m_pipeline;
    uint32_t m_frame = 0;
    bool m_valid = false;
    glm::vec3 m_lastCamera{0.0f};
};

} // namespace vfx
