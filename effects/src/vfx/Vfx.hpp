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

namespace ve {
class Renderer;
}

namespace vfx {

class AtmospherePass;
class VolumetricFogPass;
class BloomPass;
class ParticlePass;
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
};

/// The effect passes vfx::addDefaultEffects added (null for ones left out).
struct Effects {
    AtmospherePass* atmosphere = nullptr;  ///< Sky and clouds.
    VolumetricFogPass* fog = nullptr;  ///< Volumetric fog.
    ParticlePass* particles = nullptr;  ///< Particles.
    FirePass* fire = nullptr;  ///< Fire.
    BloomPass* bloom = nullptr;  ///< Bloom.
    WaterSimPass* waterSim = nullptr; ///< Ripples and foam on rivers and lakes.
    UnderwaterPass* underwater = nullptr; ///< The view from inside the water (fog, caustics, god rays, the water line).
};

/// Adds sky + clouds, volumetric fog, fire, particles, bloom and the water
/// ripple simulation with sensible defaults.
/// Also registers the effects' scene types (registerTypes()).
Effects addDefaultEffects(ve::Renderer& renderer);

/// Registers Fire, Weather, DayNightCycle and Water for scene files and the
/// editor, and the rivers' and lakes' material (ve::WaterSurface; RiverWater.hpp)
/// (called by addDefaultEffects; safe to call more than once).
/// ParticleEmitter isn't a scene type yet: add it from code.
void registerTypes();

} // namespace vfx
