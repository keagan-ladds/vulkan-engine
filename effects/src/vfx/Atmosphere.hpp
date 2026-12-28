#pragma once

// =============================================================================
// AtmospherePass - physically based sky, sun/moon discs, stars and
// volumetric clouds. Runs in RenderStage::Sky after opaque geometry and only
// touches pixels where nothing was drawn.
//
// Each frame it:
//   1. renders a small sky-view LUT ("SkyViewLUT", usable by other passes),
//   2. raymarches clouds at reduced resolution ("CloudBuffer"), with fewer
//      steps than a single frame needs, and accumulates them over frames
//      (temporalClouds: each frame starts its rays at a different offset;
//      the history follows the camera's turning),
//   3. composites sky + sun + stars + clouds into SceneColor,
//   4. blurs the LUT into the sky environment map ("SkyEnvironment"), which
//      lit surfaces read for their ambient light and reflections
//      (ve::Environment::skyEnvironmentTexture; with driveAmbient).
// In prepare() it also publishes the sun direction/colour as global shader
// params and (optionally) sets the renderer's ambient light from the sky.
//
// The sun's *light* colour isn't changed automatically; use
// AtmospherePass::sunTransmittance() to colour your DirectionalLight (see
// the sandbox DayNightCycle).
// =============================================================================

#include "vfx/TemporalAccumulator.hpp"

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <memory>

namespace ve {
class DirectionalLight;
class Texture;
} // namespace ve

namespace vfx {

/// The sky: atmosphere scattering, sun / moon, stars and volumetric clouds (see the top of this file).
class AtmospherePass : public ve::RenderPass {
public:
    AtmospherePass();
    ~AtmospherePass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    // --- Sources ---------------------------------------------------------------
    /// By GameObject id (looked up every frame, so deleting the light's object
    /// can't leave a dangling pointer). Empty / missing: no sun / moon.
    ve::ObjectRef<> sunObject;  ///< its DirectionalLight is the sun; else the brightest directional light
    ve::ObjectRef<> moonObject; ///< optional, its DirectionalLight draws a moon disc
    void setSun(const ve::DirectionalLight* light);   ///< Sets sunObject from a light (null = none).
    void setMoon(const ve::DirectionalLight* light);  ///< Sets moonObject from a light (null = none).

    // --- Sky -------------------------------------------------------------------
    float sunIlluminance = 9.0f;  ///< overall sky brightness
    /// Multiplies the sun's colour where it lights things: the scene's sun light (DayNightCycle), the ground's
    /// bounce, the clouds and the fog. The sky itself keeps the model's colours. (1, 1, 1) = the sun as the
    /// model's clean air leaves it; dust and smoke redden a low sun more, e.g. (1, 1, 0.8).
    glm::vec3 sunTint{1.0f};
    float haze = 1.5f;            ///< aerosol (Mie) amount: >1 = hazy, dusty air
    float mieAnisotropy = 0.8f;   ///< size of the glow around the sun
    float multipleScattering = 1.0f; ///< Approximate multiple scattering: brightens the sky's base colour.
    float sunDiskSize = 1.0f;     ///< multiplier on the real 0.27 degree radius
    float sunDiskBrightness = 40.0f; ///< Multiplier on the sun disc's radiance.
    float starBrightness = 1.0f;     ///< Night stars (0 = none).
    float overcast = 0.0f;        ///< 0..1: blocks direct sun, greys the sky (set by Weather)
    glm::vec3 groundAlbedo{0.3f, 0.25f, 0.18f}; ///< Ground colour bouncing light back into the sky / ambient.

    // --- Ambient ---------------------------------------------------------------
    /// Set the renderer's ambient light from the sky each frame: the two flat
    /// colours of ve::Environment and its sky environment map (directional sky
    /// light and sky reflections on every lit surface). Off: neither is touched
    /// and the environment map is withdrawn, so the game's own colours apply.
    bool driveAmbient = true;
    float ambientScale = 1.0f;    ///< Multiplier on the ambient derived from the sky.
    /// How much of the sunlight on the ground comes back as fill light (on walls, under roofs): a
    /// multiplier on what a matte ground of `groundAlbedo` reflects of a sun of `sunIlluminance`.
    /// 1 = that reflection, right for a sun light as bright as the sky's sun (a DirectionalLight of
    /// intensity `sunIlluminance`); the default, pi, is the brighter fill the engine has always had.
    float groundBounce = 3.14159265f;
    glm::vec3 nightAmbient{0.010f, 0.014f, 0.028f}; ///< Minimum ambient at night (linear RGB, moonlit sky).

    // --- Clouds ----------------------------------------------------------------
    bool clouds = true;           ///< Draw volumetric clouds.
    float cloudBottom = 1400.0f;  ///< meters
    float cloudTop = 3200.0f;     ///< meters
    float coverage = 0.45f;       ///< 0 = clear, 1 = overcast
    float cloudDensity = 1.0f;    ///< Cloud opacity multiplier.
    float baseScale = 9000.0f;    ///< meters per noise tile (cloud size)
    float detailScale = 1700.0f;  ///< Meters per detail noise tile (erodes the cloud edges).
    float detailStrength = 0.35f; ///< How deep the clouds' surface is carved between its lumps (0..1; 0 = smooth blobs).
    float cloudForwardScattering = 0.6f; ///< Silver lining towards the sun (phase anisotropy 0..1).
    glm::vec2 windVelocity{12.0f, 5.0f}; ///< m/s
    /// Moves the cloud layer over the world (m, along x and z), on top of the wind's drift: picks which clouds a
    /// level's sky starts with, e.g. a gap in front of a low sun.
    glm::vec2 cloudOffset{0.0f};
    /// How far the clouds' edges fray: 0 = the crisp lumps of cumulus, 1 = drawn out into shreds that thin away
    /// (stratocumulus breaking up in the evening). Two more noise fetches a lit sample above 0.
    float cloudWisps = 0.0f;
    /// Keeps the cloud layer off the sun: how far (degrees) from the edge of its disc the clouds are whole again. They
    /// draw back gradually, and the first quarter is always clear, so the disc keeps its round outline. The storm cells
    /// stay where they are. 0, the default: clouds pass in front of the sun as they drift.
    float sunClearing = 0.0f;
    int cloudSteps = 40;          ///< Most lit samples per ray through the cloud layer per frame without temporalClouds (quality vs speed; clear air is stepped over in cheap coarse steps).
    /// Accumulate the clouds over frames (TemporalAccumulator), so far fewer
    /// steps per frame (temporalCloudSteps) give the same picture (the
    /// sandbox's sky pass: ~25% less GPU time). Off: cloudSteps every frame.
    bool temporalClouds = true;
    int temporalCloudSteps = 14;  ///< The same per frame with temporalClouds.
    int cloudLightSteps = 5;      ///< Steps towards the sun per sample (cloud self-shadowing).

    // --- Storm cells (cumulonimbus) -------------------------------------------
    /// How many thunderstorm cells stand in the sky, 0..1: 0 = none (and no cost), 0.2 = a few towers on the
    /// horizon, 1 = every cell of the storm map (about one per 24 km at the default stormScale). The cells
    /// rise from cloudBottom to stormTop, the full-grown ones with an anvil, in addition to the cloud layer
    /// (which `coverage` still sets). A cell grows from a low tower to its full height as the value passes
    /// it, so a slow change builds the storms up. Set by Weather.
    float storms = 0.0f;
    float stormTop = 11500.0f;    ///< Altitude of the anvils (m): the top of the tallest cells.
    float stormScale = 96000.0f;  ///< Metres per tile of the storm map: the spacing and the size of the cells.
    /// Moves the storm map over the world (m, along x and z): animate it to let the cells drift. At (0, 0)
    /// the cells that come first as `storms` rises stand furthest from the world's origin (50 km and more
    /// at the default stormScale) and the last ones over it, so a level built round the origin sees a few
    /// storms on its horizon and a full storm overhead.
    glm::vec2 stormOffset{0.0f};
    int stormSteps = 48;          ///< Most lit samples per ray through the storm cells (clear sky is stepped over, in at most 4x as many cheap steps).

    // --- Results (valid after prepare) ----------------------------------------
    glm::vec3 towardsSun() const { return m_sunDir; }       ///< Unit direction towards the sun.
    glm::vec3 skyAmbient() const { return m_ambientSky; }   ///< The ambient light derived from the sky.
    /// Bindless index of the tileable 3D noise (R = Perlin-Worley, GBA = Worley).
    uint32_t noiseTextureIndex() const;

    /// Fraction of sunlight (per RGB channel) that survives the trip through the
    /// atmosphere for a sun in direction `towardsSun`. ~white at noon, orange/red
    /// at sunset, fading to 0 as the sun goes under the horizon.
    /// @param haze how thick the air's dust is (AtmospherePass::haze).
    /// @param altitude metres above the ground (> 0) of the place that is lit: the sun sets later on a high cloud.
    static glm::vec3 sunTransmittance(const glm::vec3& towardsSun, float haze = 1.5f, float altitude = 2.0f);
    /// Sky radiance in direction `dir` (CPU version of the LUT shader; coarse).
    static glm::vec3 skyRadiance(const glm::vec3& dir, const glm::vec3& towardsSun, float haze, float mieG,
                                 float multiScatter);

private:
    ve::TextureId m_lut = ve::kNoTexture;
    ve::TextureId m_clouds = ve::kNoTexture;
    ve::PipelineHandle m_lutPipeline;
    ve::PipelineHandle m_cloudPipeline;
    ve::PipelineHandle m_skyPipeline;
    ve::TextureId m_environment = ve::kNoTexture; ///< "SkyEnvironment" (ve::Environment::skyEnvironmentTexture)
    ve::PipelineHandle m_environmentPipeline;
    bool m_environmentRendered = false; ///< it has content (published from the frame after the first execute)
    std::shared_ptr<ve::Texture> m_noise;
    std::shared_ptr<ve::Texture> m_storms; ///< the storm map (Noise.hpp: generateStormMap)
    TemporalAccumulator m_cloudHistory; ///< temporalClouds

    /// sunObject / moonObject resolved in prepare(); valid for the current frame only.
    ve::DirectionalLight* m_sun = nullptr;
    ve::DirectionalLight* m_moon = nullptr;
    glm::vec3 m_sunDir{0.0f, 1.0f, 0.0f};
    glm::vec3 m_sunRadiance{1.0f};
    glm::vec3 m_ambientSky{0.0f};
    glm::vec2 m_windOffset{0.0f};
    float m_cameraHeight = 1.0f;
};

/// Registers what the effects compute once and keep (the clouds' noise volume and storm map, the water's foam sheet) with
/// ve::registerGeneratedData, so that a cook writes them ahead of the game's first run. Call it before
/// ve::cookToolMain in a game that uses the effects (AtmospherePass and vfx::registerTypes call it too).
void registerGeneratedData();

} // namespace vfx
