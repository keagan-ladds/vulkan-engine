#pragma once

// =============================================================================
// EffectPieces - layers of an effect file that throw things or reach beyond it:
//
//   Debris   chunks, splinters and plates (or parts of a model) that fly, bounce and lie
//   Trail    bands or puffs left behind by what moves: thrown points, debris, the effect itself
//   Shake    the camera trembles
//   Event    tells the game's code that a moment has come
//   Effect   another effect file
//
// Debris is for show: it is moved here, with rays against the physics world,
// and nothing ever touches it. Things that matter to a game are its own.
// =============================================================================

#include "vfx/Effect.hpp"
#include "vfx/EffectSprites.hpp"

#include <ve/core/Curve.hpp>

#include <string>

namespace vfx {

/// What a piece of debris looks like, without a model.
enum class PieceShape {
    Chunk,    ///< A lump: stone, concrete, earth.
    Splinter, ///< Long and thin: wood.
    Plate,    ///< Flat: sheet metal, glass, slate.
};
/// Solid pieces that fly, bounce and come to rest. The layer's length is how long they go on coming (`rate`).
struct DebrisLayer : EffectLayer {
    int burst = 12;               ///< How many at the start.
    float rate = 0.0f;            ///< How many a second over the layer's length.
    glm::vec2 life{4.0f, 7.0f};   ///< Seconds they stay, from, to; then they shrink away.
    PieceShape shape = PieceShape::Chunk; ///< What they look like, without a model.
    std::string model;            ///< A model instead: each piece is one of its parts.
    glm::vec2 size{0.08f, 0.25f}; ///< Their longest side (m), from, to.
    glm::vec3 color{0.16f, 0.14f, 0.12f}; ///< Of the built-in shapes.
    std::string texture;          ///< Times that.
    float roughness = 0.9f;       ///< 0 = a mirror, 1 = dull.
    float metallic = 0.0f;        ///< 1 = bare metal.
    ve::Gradient glow{glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)}; ///< Light they give themselves, over the longest life: hot pieces that cool.
    bool castShadows = true;      ///< They throw shadows.

    glm::vec3 area{0.5f};         ///< They start anywhere in a ball this big (m, end to end).
    glm::vec3 offset{0.0f, 0.2f, 0.0f}; ///< Its middle from the effect's (m).
    glm::vec3 direction{0.0f, 1.0f, 0.0f}; ///< Which way they fly.
    float spread = 60.0f;         ///< How far from it at most (degrees).
    float outwards = 0.3f;        ///< 0 = that way, 1 = away from the middle.
    glm::vec2 speed{5.0f, 12.0f}; ///< At the start (m/s), from, to.
    float inherit = 0.0f;         ///< Share of the motion of what the effect is on that they take along.
    float spin = 700.0f;          ///< How fast they turn at most (degrees/s).
    float weight = 1.0f;          ///< 1 = falls like a stone.
    float drag = 0.1f;            ///< How fast the air stops them (1/s).
    float bounce = 0.3f;          ///< Share of the speed they keep, away from the surface.
    float friction = 0.4f;        ///< Share they lose along it.

    std::unique_ptr<EffectRun> run() const override;
    /// Pieces of all effects together at most; then no more come.
    static constexpr int kMost = 400;
};

/// What leaves a trail.
enum class TrailSource {
    Thrown, ///< Points thrown out for the purpose: streamers, tracers, fireworks.
    Effect, ///< The effect itself, as it is moved: a rocket, a blade.
    Layer,  ///< The pieces of a Debris layer, or the points of another Trail.
};
/// Bands or puffs that stay where something went by.
struct TrailLayer : EffectLayer {
    TrailSource from = TrailSource::Thrown; ///< What leaves it.
    std::string layer;            ///< From::Layer: that layer's name.
    int count = 8;                ///< From::Thrown: how many points.
    glm::vec2 flight{0.5f, 1.2f}; ///< From::Thrown: seconds they fly, from, to.
    glm::vec3 direction{0.0f, 1.0f, 0.0f}; ///< Which way.
    float spread = 60.0f;         ///< How far from it at most (degrees).
    glm::vec2 speed{12.0f, 24.0f};///< At the start (m/s), from, to.
    float weight = 1.0f;          ///< 1 = falls like a stone.
    float flightDrag = 0.3f;      ///< How fast the air stops them (1/s).
    glm::vec3 offset{0.0f, 0.2f, 0.0f}; ///< Where it starts, from the effect's middle (m).

    bool ribbon = true;           ///< One band, else separate puffs.
    float rate = 50.0f;           ///< Puffs, or joints of the band, a second for each point.
    glm::vec2 life{0.6f, 0.9f};   ///< Seconds they stay, from, to.
    glm::vec2 size{0.1f, 0.14f};  ///< How wide (m), from, to.
    ve::Curve sizeOverLife{1.0f}; ///< Times that, over its life.
    ve::Gradient color{{0.0f, glm::vec4(1.0f)}, {1.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)}}; ///< Over its life.
    float brightness = 1.0f;      ///< Times the colour.
    SpriteLook look = SpriteLook::Glow; ///< How it takes light.
    SpritePicture picture = SpritePicture::Soft; ///< What a puff looks like, without a texture; a band shows a cut through it.
    std::string texture;          ///< A picture of your own instead.
    float drift = 0.1f;           ///< How fast it spreads by itself (m/s).
    float rise = 0.0f;            ///< How hard it rises (m/s^2); below 0 = it sinks.
    float drag = 1.0f;            ///< How fast the air stops that (1/s).
    float inherit = 0.0f;         ///< Share of the speed of what left it that it takes along.
    float softness = 0.2f;        ///< Fades where it cuts into things, over this far (m).
    float seeThrough = 0.7f;      ///< Lit: how much light goes through.

    std::unique_ptr<EffectRun> run() const override;
    bool takesModules() const override { return true; }
};

/// The camera trembles, the less the further off it is.
struct ShakeLayer : EffectLayer {
    float strength = 1.0f;        ///< 1 = a heavy blow close by.
    ve::Curve overTime{{0.0f, 1.0f}, {1.0f, 0.0f}}; ///< Times that, over the layer's length.
    glm::vec2 distance{5.0f, 60.0f}; ///< Full up to the first (m), nothing beyond the second.
    float speed = 14.0f;          ///< How fast it trembles (1/s).
    std::unique_ptr<EffectRun> run() const override;
};
/// How much cameras shake, for a game's settings: 0 = not at all, 1 = as effects are made (the default).
void setShakeAmount(float amount);
/// What setShakeAmount() set.
float shakeAmount();

/// Tells the game's code that the effect has come to this moment (EffectInstance::onEvent, EffectPlayer::onEvent).
struct EventLayer : EffectLayer {
    std::string event;            ///< What the code is told; "" = the layer's name.
    std::unique_ptr<EffectRun> run() const override;
};

/// Disturbs the water the effect is at: a hole, rings and froth (ve::WaterSurface::splash). Nothing where there is none.
struct SplashLayer : EffectLayer {
    float radius = 0.4f;          ///< How wide (m).
    float strength = 0.3f;        ///< How far the surface is pushed down (m): 0.05 a pebble, 1 a boulder.
    float every = 0.0f;           ///< Again every so many seconds for the layer's length (0 = once, at its start).
    float scatter = 0.0f;         ///< Each one somewhere within this far (m): rain, a falling jet.
    glm::vec3 offset{0.0f};       ///< From the effect's middle (m).
    std::unique_ptr<EffectRun> run() const override;
};

/// Another effect file, played as part of this one.
struct SubEffectLayer : EffectLayer {
    std::string effect;           ///< Asset path of the .effect file.
    glm::vec3 offset{0.0f};       ///< From this effect's middle (m).
    glm::vec3 direction{0.0f, 1.0f, 0.0f}; ///< Where its "up" points, in this effect's space.
    float size = 1.0f;            ///< Everything in it this much larger.
    float strength = 1.0f;        ///< This many times its particles and light.
    std::unique_ptr<EffectRun> run() const override;
    /// Effects in effects at most: one that holds itself ends there.
    static constexpr int kDeepest = 4;
};

} // namespace vfx
