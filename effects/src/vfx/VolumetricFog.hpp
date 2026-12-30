#pragma once

// =============================================================================
// VolumetricFogPass - raymarched exponential height fog with sun shafts
// (sampling the sun's shadow cascades), sky-coloured ambient and glow around
// nearby point lights. Beyond the cascades the hills' shadow comes from a map
// of the terrain (TerrainShade), so at sunset it climbs through the haze.
//
// Two steps: raymarch at reduced resolution into "FogBuffer" (rgb = light
// scattered towards the camera, a = transmittance), accumulated over frames
// (temporal: fewer steps per frame, each at a different offset), then
// upsample and blend over SceneColor. Runs late in RenderStage::Transparent, so
// water gets fogged too. Each pixel is hazed as far as the solid surface behind
// it, so flames and particles are drawn after it and take the haze in front of
// themselves (front(), vfx_fog.glsl). Requires AtmospherePass (uses its SkyViewLUT and
// cloud noise).
// =============================================================================

#include "vfx/TemporalAccumulator.hpp"
#include "vfx/TerrainShade.hpp"

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>

namespace vfx {

/// What a shader needs to haze something drawn after the fog by its own distance: vfxFogInFront() in vfx_fog.glsl.
struct FogFront {
    glm::vec4 height{0.0f};          ///< density (1/m) at the base height, height falloff (1/m), base height (m), how far off the haze grows (m)
    uint32_t texture = 0xFFFFFFFFu;  ///< bindless index of the frame's fog; 0xFFFFFFFF = no fog, nothing is hazed
};

/// Height fog raymarched per pixel (at reduced resolution): sun shafts through shadows, glow around point and spot lights.
class VolumetricFogPass : public ve::RenderPass {
public:
    /// resolutionScale: 0.5 = half resolution (4x cheaper), 1.0 = full.
    explicit VolumetricFogPass(float resolutionScale = 0.5f);
    ~VolumetricFogPass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;
    /// The map of the hills' shadow it uses beyond the sun's shadow cascades.
    const TerrainShade& terrainShade() const { return m_shade; }

    /// This frame's fog, for a pass that draws see-through things after it (RenderStage::Transparent, order above 50);
    /// call it in execute(). Without a fog pass in `graph`, or with it switched off, nothing is hazed.
    static FogFront front(ve::RenderGraph& graph);

    float density = 0.004f;      ///< extinction per meter at baseHeight; 0 = no fog: the pass then draws nothing
    float heightFalloff = 0.06f; ///< how quickly fog thins with altitude
    float baseHeight = 0.0f;     ///< world Y where the fog is densest
    float noise = 0.6f;          ///< 0 = uniform, 1 = very patchy
    float anisotropy = 0.55f;    ///< forward scattering: glow towards the sun
    float maxDistance = 900.0f;  ///< fog ray length for sky pixels
    /// How far off the haze in front of a surface still grows (m); 0 = maxDistance. In a wide landscape several km:
    /// each range of hills then stands paler behind the last, instead of all alike beyond maxDistance.
    float surfaceDistance = 0.0f;
    int steps = 24;  ///< Raymarch steps per pixel without temporal (quality vs speed).
    /// Accumulate the fog over frames (TemporalAccumulator; sky pixels by view
    /// direction): temporalSteps per frame instead of `steps`, and a sharper
    /// upsample (no blur over the dither). Off: `steps` with a fixed dither.
    bool temporal = true;
    int temporalSteps = 12; ///< Raymarch steps per pixel and frame with `temporal`.
    float ambient = 0.5f;  ///< Ambient (sky) light scattered by the fog.
    float sunShafts = 0.4f;  ///< Strength of sun light scattered by the fog (shafts).
    glm::vec3 albedo{1.0f, 0.97f, 0.92f};  ///< Fog colour (scattering albedo, linear RGB).
    float pointLightGlow = 1.0f;  ///< Strength of point / spot light scattered by the fog.
    glm::vec2 windVelocity{1.5f, 0.6f}; ///< drift of the noise (m/s)

private:
    float m_scale;
    glm::vec2 m_wind{0.0f};
    ve::TextureId m_fog = ve::kNoTexture;
    ve::TextureId m_result = ve::kNoTexture; ///< the frame's fog: m_fog, or its history when temporal
    ve::TextureId m_lut = ve::kNoTexture;
    uint32_t m_noise = 0xFFFFFFFFu;
    ve::PipelineHandle m_march;
    ve::PipelineHandle m_apply;
    TemporalAccumulator m_history; ///< temporal
    TerrainShade m_shade;          ///< the hills' shadow beyond the sun's shadow cascades
};

} // namespace vfx
