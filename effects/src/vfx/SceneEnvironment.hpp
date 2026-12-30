#pragma once

// =============================================================================
// SceneEnvironment - a scene's own sky, clouds, fog and picture. The effect
// passes belong to the program and live as long as it does; put one of these in
// a scene and they take its values while that scene is open, also in the editor:
//
//   auto& air = scene.spawn<vfx::SceneEnvironment>();
//   air.fogDensity = 0.04f;                    // thick fog, from the next frame
//
// In a game: change the fields any time (thicken the fog over a minute, say).
// When the last one is gone the passes go back to what they were, so a scene
// without one is as the program set it up. One per scene: the first counts.
//
// Next to the other objects that drive the sky:
//   - A vfx::Weather sets cloud cover and density, haze and storms from its
//     presets; those fields here then do nothing. It multiplies the fog.
//   - A vfx::DayNightCycle sets the exposure; `exposure` here comes on top.
//
// Which passes run at all is the program's choice, not a scene's (in a game
// project: Game > Project settings). Fields of a pass that isn't there do
// nothing.
// =============================================================================

#include "vfx/ColorGrading.hpp"

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

namespace vfx {

/// A scene's own sky, clouds, fog and picture (see the top of this file).
class SceneEnvironment : public ve::GameObject {
public:
    SceneEnvironment();

    // --- Sky ---
    float skyBrightness = 9.0f;   ///< AtmospherePass::sunIlluminance: how bright the sky is.
    float haze = 1.5f;            ///< AtmospherePass::haze: dust in the air; above 1 the horizon whitens and the sun glows wider.
    glm::vec3 sunTint{1.0f};      ///< AtmospherePass::sunTint: the sun's colour on clouds, fog and ground (and on everything with a DayNightCycle).
    float sunSize = 1.0f;         ///< AtmospherePass::sunDiskSize: the sun's disc, times its real size.
    float stars = 1.0f;           ///< AtmospherePass::starBrightness: 0 = none.
    glm::vec3 groundColor{0.3f, 0.25f, 0.18f}; ///< AtmospherePass::groundAlbedo: the land's colour, for the light it throws back up.
    float ambient = 1.0f;         ///< AtmospherePass::ambientScale: the fill light from the sky.
    glm::vec3 nightAmbient{0.010f, 0.014f, 0.028f}; ///< AtmospherePass::nightAmbient: the least fill light, at night.

    // --- Clouds ---
    bool clouds = true;           ///< AtmospherePass::clouds: off = a clear sky.
    float cloudCover = 0.45f;     ///< AtmospherePass::coverage: 0 = clear .. 1 = overcast.
    float cloudDensity = 1.0f;    ///< AtmospherePass::cloudDensity: how solid they are.
    float cloudBottom = 1400.0f;  ///< AtmospherePass::cloudBottom: the layer's lowest height (m).
    float cloudTop = 3200.0f;     ///< AtmospherePass::cloudTop: its highest (m).
    float cloudSize = 9000.0f;    ///< AtmospherePass::baseScale: metres per tile of the clouds' pattern; smaller = more, smaller clouds.
    float cloudWisps = 0.0f;      ///< AtmospherePass::cloudWisps: 0 = crisp lumps .. 1 = shreds.
    glm::vec2 cloudWind{12.0f, 5.0f}; ///< AtmospherePass::windVelocity: how fast they drift (m/s along x and z).
    float storms = 0.0f;          ///< AtmospherePass::storms: thunderstorm towers in the sky, 0..1.

    // --- Fog ---
    bool fog = true;              ///< Off: no fog in this scene, and its pass costs next to nothing.
    float fogDensity = 0.004f;    ///< VolumetricFogPass::density: per metre at fogHeight. 0.004 = a clear day's haze, 0.02 = misty, 0.1 = a few dozen metres of sight.
    float fogHeight = 0.0f;       ///< VolumetricFogPass::baseHeight: the height where it is densest (m).
    float fogFalloff = 0.06f;     ///< VolumetricFogPass::heightFalloff: how fast it thins above that; small = a deep layer, large = a sheet on the ground.
    glm::vec3 fogColor{1.0f, 0.97f, 0.92f}; ///< VolumetricFogPass::albedo: its own colour, on top of the light it catches.
    float fogPatchiness = 0.6f;   ///< VolumetricFogPass::noise: 0 = even, 1 = drifting patches.
    float fogAmbient = 0.5f;      ///< VolumetricFogPass::ambient: how much of the sky's light it scatters.
    float sunShafts = 0.4f;       ///< VolumetricFogPass::sunShafts: how much of the sun's (shafts between trees).
    float lampGlow = 1.0f;        ///< VolumetricFogPass::pointLightGlow: glow around lamps.
    float fogDistance = 0.0f;     ///< VolumetricFogPass::surfaceDistance: how far off the land's haze still grows (m); 0 = 900 m.
    glm::vec2 fogWind{1.5f, 0.6f}; ///< VolumetricFogPass::windVelocity: how fast the patches drift (m/s along x and z).

    // --- Picture ---
    float exposure = 0.0f;        ///< Stops brighter (+) or darker (-).
    float contrast = 1.0f;        ///< 1 = as the program has it.
    float saturation = 1.0f;      ///< 1 = as the program has it, 0 = grey.
    glm::vec3 tint{1.0f};         ///< Multiplies the picture's colour.
    float vignette = 0.25f;       ///< ve::CompositePass::vignette: darker corners, 0 = none.
    float bloom = 0.06f;          ///< BloomPass::intensity: glow around bright things.
    float bloomThreshold = 1.0f;  ///< BloomPass::threshold: how bright that is.
    float temperature = 0.0f;     ///< With the "Color grading" pass: -100 (cool) .. 100 (warm).
    /// With the "Color grading" pass: how bright colours are fitted to the display.
    ColorGradingSettings::Tonemapper tonemapper = ColorGradingSettings::Tonemapper::GranTurismo7;

    void start() override;
    void update(float dt) override;
    void lateUpdate(float dt) override;
    void onDestroy() override;

private:
    bool first() const; ///< the one that counts
    bool m_holds = false; ///< counted among those that keep the program's own values
};

} // namespace vfx
