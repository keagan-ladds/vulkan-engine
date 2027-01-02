#pragma once

// =============================================================================
// vfx - optional visual effects built on the public engine API.
//
//   auto fx = vfx::addDefaultEffects(engine.renderer());
//   fx.atmosphere->setSun(&sunLight);          // which DirectionalLight is the sun
//   fx.fog->density = 0.03f;
//
// Nothing in the engine depends on this module; every effect is just a
// RenderPass (or Component) you can add, remove, replace or copy.
//
// Opt-in passes (not added by addDefaultEffects; add with graph().addPass<T>()):
// ContactShadowsPass, ScreenSpaceGIPass, ScreenSpaceReflectionsPass, DepthOfFieldPass.
// =============================================================================

#include <cstdint>

#include <string>
#include <vector>

namespace ve {
class Renderer;
struct GameProject;
}

namespace vfx {

class AtmospherePass;
class VolumetricFogPass;
class BloomPass;
class EffectBudgetPass;
class EffectSpritePass;
class EffectVolumePass;
class FirePass;
class WaterSimPass;
class UnderwaterPass;

/// Slots in ve::FrameGlobals::globalParams used by the effects (see vfx.glsl).
enum GlobalSlot : uint32_t {
    SlotWind = 0,     ///< xy dir, z strength, w gustiness
    SlotWeather = 1,  ///< x wetness, y rain, z cloud coverage, w fog multiplier
    SlotSun = 2,      ///< xyz towards sun, w illuminance
    SlotSunColor = 3, ///< rgb sun radiance after the atmosphere
    SlotWaterSimOrigins01 = 4, ///< ripple simulation (WaterSimPass): corners of cascades 0, 1 (world x, z, x, z)
    SlotWaterSimOrigins23 = 5, ///< corners of cascades 2, 3
    SlotWaterSimTextures = 6,  ///< sampled texture index of each cascade (-1 = none)
    SlotWaterSim = 7,          ///< x inner window size (m), y cascade count (0 = off)
    SlotWakes = 8,             ///< the wake map (WakePass): corners of its two windows (world x, z, x, z)
    SlotWakeMaps = 9,          ///< xy sampled texture index of each window, zw their widths (m; 0 = no wakes)
};

/// The effect passes vfx::addDefaultEffects added (null for ones left out).
struct Effects {
    AtmospherePass* atmosphere = nullptr;  ///< Sky and clouds.
    VolumetricFogPass* fog = nullptr;  ///< Volumetric fog.
    EffectSpritePass* sprites = nullptr; ///< The particles of effect files, emitters and fires.
    EffectVolumePass* volumes = nullptr; ///< Their smoke and fire.
    EffectBudgetPass* budget = nullptr; ///< Keeps what effects cost within limits.
    FirePass* fire = nullptr;  ///< Coals and heat haze of fires.
    BloomPass* bloom = nullptr;  ///< Bloom.
    WaterSimPass* waterSim = nullptr; ///< Ripples and foam on rivers and lakes.
    UnderwaterPass* underwater = nullptr; ///< The view from inside the water (fog, caustics, god rays, the water line).
};

/// Adds sky + clouds, volumetric fog, fire, particles, bloom and the water
/// ripple simulation with sensible defaults.
/// Also registers the effects' scene types (registerTypes()).
Effects addDefaultEffects(ve::Renderer& renderer);

/// A pass a game project can switch (ve::GameProject::passes, projectPasses()).
struct ProjectPass {
    std::string name;    ///< RenderPass::name(), the key in the project file.
    std::string tooltip; ///< What it does, for people.
    bool standard = false; ///< On in a project that doesn't mention it (one of addDefaultEffects).
};
/// The passes a project can switch, in the order to show them.
const std::vector<ProjectPass>& projectPasses();
/// Sets up the effects a project asks for: addDefaultEffects() if GameProject::effects, the optional passes it switches
/// on, and every pass it lists on or off. Call it again after changing `passes`: a running game follows. (Changing
/// GameProject::effects itself needs a restart.)
void addProjectEffects(ve::Renderer& renderer, const ve::GameProject& project);

/// Registers Fire, ParticleEmitter, SceneEnvironment, Weather, DayNightCycle and Water for scene files and the
/// editor, and the rivers' and lakes' material (ve::WaterSurface; RiverWater.hpp)
/// (called by addDefaultEffects; safe to call more than once).
void registerTypes();

} // namespace vfx
