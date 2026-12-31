#pragma once

// =============================================================================
// ShadowSetup - where this frame's shadow maps look from (part of Renderer).
//
// Pure math on the camera and the light parameters, no GPU work: fits the
// cascades of a directional light around the camera frustum and builds the
// six cube-face views of a shadowed point light. Each shadow view's matrix
// goes into LightBuffer::shadowViews (for the shaders) and a ShadowView into
// FrameData::shadowViews (for ShadowPass / instance culling).
// =============================================================================

#include "ve/render/FrameData.hpp"

#include <array>

namespace ve {

struct RendererSettings;

/// Builds the frame's shadow views: directional cascades and point / spot cube faces (Renderer internal).
class ShadowSetup {
public:
    /// `settings` is read live (the F1 overlay changes it); `depthClamp` is
    /// whether the device clamps depth in directional shadow pipelines,
    /// `rayTracing` whether it can trace rays.
    void init(const RendererSettings& settings, bool depthClamp, bool rayTracing)
    {
        m_settings = &settings;
        m_depthClamp = depthClamp;
        m_canTrace = rayTracing;
    }
    /// The shadow maps were recreated: nothing in them can be kept.
    void forget()
    {
        m_kept = {};
        m_keptSky = {};
    }

    /// The direction directional shadow maps are rendered from (snapped to
    /// RendererSettings::shadowDirectionStep; lighting keeps the exact one).
    glm::vec3 shadowDirection(const glm::vec3& lightDirection) const;

    /// Fits settings.cascadeCount cascades of directional light `lightIndex`
    /// (shadow slot `shadowSlot`) to the camera in `frame` and fills `gpu`'s
    /// cascade fields. `sceneTop` = highest drawn geometry this frame (bounds
    /// how far towards the sun casters are gathered). A far cascade that is kept
    /// this frame (RendererSettings::shadowFarInterval) gets no ShadowView.
    void buildCascades(FrameData& frame, float sceneTop, const glm::vec3& lightDir, uint32_t lightIndex,
                       uint32_t shadowSlot, GpuDirectionalLight& gpu);

    /// The top-down view of the sky visibility map (RendererSettings::
    /// skyVisibility), a square around the camera in the directional shadow
    /// maps' last layer; fills frame.globals.skyVisibility (strength 0 when
    /// off). `sceneTop` as buildCascades.
    void buildSkyView(FrameData& frame, float sceneTop);

    /// The six cube-face views of point light `lightIndex` (position and range
    /// from gpu.positionRange) in cube map `cube`; sets gpu.shadow.
    void buildPointFaces(FrameData& frame, uint32_t lightIndex, uint32_t cube, GpuPointLight& gpu) const;

private:
    /// What a layer of the directional shadow maps was last drawn with.
    struct Kept {
        bool valid = false;
        uint64_t frame = 0;       ///< when
        glm::mat4 viewProj{1.0f};
        glm::vec3 camera{0.0f};
        glm::vec3 lightDirection{0.0f};
        float texelSize = 0.0f;   ///< m
        float range = 0.0f;       ///< the sky view's half side (m)
    };
    /// Whether layer `kept`, one of those drawn every `interval` frames in turn (`turn`), can stay as it is.
    static bool resting(const Kept& kept, const FrameData& frame, uint32_t interval, uint32_t turn);

    std::array<Kept, kMaxDirectionalLights * kMaxCascades> m_kept{}; ///< per shadow slot and cascade
    Kept m_keptSky;
    const RendererSettings* m_settings = nullptr;
    bool m_depthClamp = false;
    bool m_canTrace = false;
};

} // namespace ve
