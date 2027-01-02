#pragma once

// =============================================================================
// EffectLayers - the kinds of layers and modules an effect file can have
// (Effect.hpp). Named for what they do, never for one effect: blood and water
// are both a Sprites layer with the liquid look and a Stains module.
//
//   Layers   Sprites, Volume, Light, Mark, Sound; Debris, Trail, Shake, Event, Effect file (EffectPieces.hpp)
//   Modules  Wind, Turbulence, Collision, Vortex, Attract, Stains
//
// Lengths, speeds and accelerations are those of an effect played at size 1.
// "Up" is the effect's own (EffectOptions::direction).
// =============================================================================

#include "vfx/Effect.hpp"
#include "vfx/EffectPieces.hpp"
#include "vfx/EffectSprites.hpp"
#include "vfx/EffectVolumes.hpp"

#include <ve/core/Curve.hpp>

#include <string>

namespace vfx {

/// Many small pictures that fly: sparks, smoke, dust, drops, leaves.
struct SpritesLayer : EffectLayer {
    int burst = 20;               ///< How many are born at the start.
    float rate = 0.0f;            ///< How many a second over the layer's length.
    SpriteShape shape = SpriteShape::Point; ///< Where they are born.
    glm::vec3 shapeSize{0.5f};    ///< How big that is (m, end to end).
    bool hollow = false;          ///< Only on its surface.
    glm::vec3 offset{0.0f};       ///< Its middle from the effect's (m).
    glm::vec2 life{0.5f, 1.0f};   ///< Seconds they live, from, to.

    glm::vec3 direction{0.0f, 1.0f, 0.0f}; ///< Which way they fly.
    float spread = 30.0f;         ///< How far from it at most (degrees; 180 = any way).
    float outwards = 0.0f;        ///< 0 = that way, 1 = away from the middle of the shape.
    glm::vec2 speed{2.0f, 5.0f};  ///< At birth (m/s), from, to.
    float inherit = 0.0f;         ///< Share of the motion of what the effect is on that they take along.
    float weight = 1.0f;          ///< 1 = falls like a stone, 0 = floats, below 0 = rises.
    float drag = 0.0f;            ///< How fast the air stops them (1/s).

    SpriteLook look = SpriteLook::Glow;    ///< How they take light.
    SpritePicture picture = SpritePicture::Soft; ///< What they look like, without a texture. Liquid makes its own.
    std::string texture;          ///< A picture of your own instead (its opacity is the shape).
    glm::ivec2 sheet{1, 1};       ///< How many pictures it holds across and down, played one after the other.
    float picturesPerSecond = 0.0f; ///< How fast; 0 = once over its life.
    glm::vec2 size{0.1f, 0.2f};   ///< How wide (m), from, to.
    ve::Curve sizeOverLife{1.0f}; ///< Times that, over its life.
    ve::Gradient color{{0.0f, glm::vec4(1.0f)}, {1.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)}}; ///< Over its life.
    float brightness = 1.0f;      ///< Times the colour.
    SpriteFacing facing = SpriteFacing::Camera; ///< Which way they face.
    float stretch = 0.05f;        ///< Facing::Motion: as long as they fly in this time (s).
    float spin = 0.0f;            ///< How fast they turn at most (degrees/s).
    float softness = 0.2f;        ///< Fades where it cuts into things, over this far (m).
    float roughness = 0.2f;       ///< Liquid: 0 = a mirror, 1 = dull.
    float seeThrough = 0.5f;      ///< Lit: how much light goes through: 0 = a solid thing, 1 = thin smoke.

    std::unique_ptr<EffectRun> run() const override;
    bool takesModules() const override { return true; }
    /// Its values for the GPU as the effect plays now, its modules' included.
    GpuSprites values(const EffectStep& step) const;
    /// Particles it can have at once.
    /// @param effect its file (how long it is and whether it repeats) and strength count
    uint32_t most(const EffectInstance& effect) const;
};

/// How many cells a volume has across.
enum class VolumeQuality {
    Coarse,   ///< 32: small or far off.
    Normal,   ///< 64.
    Fine,     ///< 96. Always simulated live.
    VeryFine, ///< 128. Always simulated live.
};
/// Simulated smoke and fire in a box: fireballs, flames, smoke columns, gas. The layer's length is how long it is fed.
struct VolumeLayer : EffectLayer {
    VolumeShape shape = VolumeShape::Ball; ///< What it comes out of.
    glm::vec3 sourceSize{2.0f};   ///< How big that is (m, end to end).
    glm::vec3 offset{0.0f, 1.0f, 0.0f}; ///< Its middle from the effect's (m). Across, the box goes along.
    float width = 8.0f;           ///< Of the box the smoke may fill (m).
    float height = 8.0f;          ///< Of the box (m): half to twice its width.
    float lasts = 4.0f;           ///< Seconds until it is gone once nothing feeds it any more.
    ve::Curve amountOverTime{1.0f}; ///< How much feeds it, over the layer's length. An effect that repeats stays at its middle.

    float fuel = 1.0f;            ///< What burns: flames that last (0..1).
    float heat = 1.0f;            ///< How hot it comes out (0 = cold, 1 = alight).
    float smoke = 0.0f;           ///< Smoke that comes out as it is (0..2).
    float outwards = 4.0f;        ///< How fast it is thrown out (m/s).
    float upwards = 0.0f;         ///< And up (m/s).

    float burnRate = 5.0f;        ///< Share of the fuel that burns a second: low = long flames.
    float swell = 3.0f;           ///< How much it swells as it burns.
    float flameHeat = 1.0f;       ///< How hot its flames get.
    float soot = 1.0f;            ///< Smoke that its flames leave.
    float cooling = 0.6f;         ///< How soon flames cool into smoke (1/s).
    float smokeFade = 0.15f;      ///< How soon smoke thins out (1/s).
    float rise = 8.0f;            ///< How hard heat lifts it (m/s^2).
    float smokeWeight = 0.6f;     ///< How hard smoke falls (m/s^2); below 0 = it rises by itself.
    float swirl = 1.0f;           ///< How much it churns and curls.

    glm::vec3 color{0.11f, 0.095f, 0.08f}; ///< Of the smoke: the share of light it scatters.
    float thickness = 5.0f;       ///< How dense it looks.
    float lampLight = 0.0f;       ///< How much the effect's own Light layers light the smoke: 0 = not at all, 1 = as they light other things.
    glm::vec3 flameColor{1.0f};   ///< Times the colour its heat gives.
    float brightness = 8.0f;      ///< Of the flames.
    float detail = 0.7f;          ///< Fine billows drawn on top (0..1).

    VolumeQuality quality = VolumeQuality::Normal; ///< How fine it is simulated.
    bool onGround = true;         ///< Its floor is solid, else gas leaves the box below too.
    bool reacts = false;          ///< It takes the wind and the effect can move: simulated each time, not recorded once.
    float wind = 1.0f;            ///< If so: how much of the wind it takes (1 = all of it).

    std::unique_ptr<EffectRun> run() const override;
    /// What is simulated.
    /// @param loop the effect repeats and the layer fills its whole length
    VolumeRecipe recipe(bool loop) const;
};

/// A lamp that is there for a moment, or as long as the effect: a flash, a fire's glow.
struct LightLayer : EffectLayer {
    ve::Gradient color{glm::vec4(1.0f, 0.6f, 0.25f, 1.0f)}; ///< Over the layer's length.
    float brightness = 30.0f;     ///< As PointLight::intensity.
    ve::Curve brightnessOverTime{{0.0f, 1.0f}, {1.0f, 0.0f}}; ///< Times that, over the layer's length.
    float range = 8.0f;           ///< How far it reaches (m).
    float flicker = 0.0f;         ///< 0 = steady, 1 = goes out at times.
    float flickerSpeed = 8.0f;    ///< Flickers a second.
    bool castShadows = false;     ///< Things in its way throw shadows (costs more).
    glm::vec3 offset{0.0f, 0.3f, 0.0f}; ///< From the effect's middle (m).

    std::unique_ptr<EffectRun> run() const override;
};

/// Something that stays on the surface the effect is at: a bullet hole, a scorch mark, a puddle.
struct MarkLayer : EffectLayer {
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; ///< Where to look for the surface.
    float distance = 1.0f;        ///< How far (m).
    SpritePicture picture = SpritePicture::Burn; ///< What it looks like, without a texture.
    std::string texture;          ///< A picture of your own instead (its opacity is the shape).
    std::string normalTexture;    ///< Its bumps.
    glm::vec2 size{0.8f, 1.2f};   ///< How wide (m), from, to.
    ve::Curve sizeOverTime{1.0f}; ///< Times that, over the layer's length: a puddle that grows.
    ve::Gradient color{glm::vec4(0.02f, 0.018f, 0.016f, 0.9f)}; ///< Over the layer's length; then it stays at the last.
    float roughness = 0.9f;       ///< 0 = wet, 1 = dull.
    float stays = 60.0f;          ///< Seconds until it fades away (0 = until there are too many).
    float fade = 5.0f;            ///< Seconds that takes.
    bool onCharacters = false;    ///< It shows on characters too.

    std::unique_ptr<EffectRun> run() const override;
};

/// A sound: one of several at random, or one that goes on for the layer's length.
struct SoundLayer : EffectLayer {
    std::string clips;            ///< Sound files; one of them is played.
    float volume = 1.0f;          ///< 1 = as it is in the file.
    glm::vec2 pitch{0.95f, 1.05f};///< 1 = as it is in the file, 2 = an octave up; from, to.
    bool loop = false;            ///< Goes on for the layer's length, else plays once.
    glm::vec2 distance{2.0f, 60.0f}; ///< Loud up to the first (m), not heard beyond the second.
    std::string bus = "SFX";      ///< The mixer bus it plays on.

    std::unique_ptr<EffectRun> run() const override;
};

/// The scene's wind carries the particles.
struct WindModule : EffectModule {
    float amount = 1.0f;          ///< 1 = as fast as the wind.
    float grip = 1.0f;            ///< How soon they are (1/s); adds to the drag.
    void apply(SpriteEmitter& sprites, const EffectStep& step) const override;
};

/// Swirls in the air push the particles about.
struct TurbulenceModule : EffectModule {
    float strength = 4.0f;        ///< How hard (m/s^2).
    float size = 0.8f;            ///< How big the swirls are (m).
    float change = 0.5f;          ///< How fast they change (1/s).
    void apply(SpriteEmitter& sprites, const EffectStep& step) const override;
};

/// The particles hit what the camera sees, and the ground under the effect.
struct CollisionModule : EffectModule {
    SpriteHit hit = SpriteHit::Bounce; ///< What they do then.
    float bounce = 0.4f;          ///< Share of the speed they keep, away from the surface.
    float friction = 0.3f;        ///< Share they lose along it.
    bool water = false;           ///< On water it is the surface that stops them, and nothing else: drops that fall back into it.
    void apply(SpriteEmitter& sprites, const EffectStep& step) const override;
};

/// The particles turn round a line through the effect.
struct VortexModule : EffectModule {
    glm::vec3 axis{0.0f, 1.0f, 0.0f}; ///< The line.
    float strength = 10.0f;       ///< How hard they are pushed round it (1/s^2).
    float pull = 10.0f;           ///< How hard towards it (1/s^2).
    void apply(SpriteEmitter& sprites, const EffectStep& step) const override;
};

/// A point pulls the particles in, or pushes them away.
struct AttractModule : EffectModule {
    glm::vec3 point{0.0f};        ///< From the effect's middle (m).
    float strength = 10.0f;       ///< How hard (m/s^2); below 0 = away.
    void apply(SpriteEmitter& sprites, const EffectStep& step) const override;
};

/// Where some of the particles land, they leave a mark: drops of any liquid, soot, mud.
struct StainsModule : EffectModule {
    float share = 0.15f;          ///< How many of the particles do (0..1).
    int most = 16;                ///< At most this many each time the effect plays.
    SpritePicture picture = SpritePicture::Splat; ///< What it looks like, without a texture.
    std::string texture;          ///< A picture of your own instead.
    glm::vec2 size{0.1f, 0.35f};  ///< How wide (m), from, to. Drops that come in flat leave a longer one.
    glm::vec4 color{0.1f, 0.1f, 0.1f, 1.0f}; ///< Its colour.
    float roughness = 0.15f;      ///< 0 = wet, 1 = dull.
    float stays = 60.0f;          ///< Seconds until it fades away (0 = until there are too many).
    float fade = 8.0f;            ///< Seconds that takes.
    bool onCharacters = false;    ///< It shows on characters too.
    void apply(SpriteEmitter& sprites, const EffectStep& step) const override;
    std::unique_ptr<EffectRun> run() const override;
};

/// Registers the layers and modules above and the effect file's own type (registerTypes() calls it).
void registerEffectLayers();

} // namespace vfx
