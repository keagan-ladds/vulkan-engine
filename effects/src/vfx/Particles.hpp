#pragma once

// =============================================================================
// Particles - one stream of particles, set from code or in the editor.
//
//   auto& fire = go.addComponent<vfx::ParticleEmitter>();
//   fire.settings.rate = 60;
//   fire.settings.colorStart = {4.0f, 1.6f, 0.4f, 1.0f};   // HDR: >1 glows with bloom
//   fire.settings.blend = ve::BlendMode::Additive;
//
// The particles move, are sorted and drawn on the GPU with those of effect
// files (EffectSprites.hpp: EffectSpritePass draws both). For anything made of
// more than one stream use an effect file (docs/31-effect-files.md);
// effectOf() turns an emitter into one.
// =============================================================================

#include <ve/assets/DataAsset.hpp>
#include <ve/gfx/Pipeline.hpp>
#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <memory>
#include <vector>

namespace ve {
class Texture;
}

namespace vfx {

struct SpriteEmitter;

/// How an emitter spawns, moves and draws its particles.
struct ParticleSettings {
    float rate = 20.0f;               ///< particles per second while emitting
    uint32_t maxParticles = 512;      ///< Alive at once (up to 65,536); spawning pauses at the limit. Changing it removes those there are.
    float lifetimeMin = 1.0f;         ///< Shortest life (s).
    float lifetimeMax = 2.0f;         ///< Longest life (s).
    /// Spawn volume (local space of the emitter): a box, plus a random point in a sphere.
    glm::vec3 spawnBox{0.0f};
    float spawnRadius = 0.0f;         ///< Radius of the random sphere (m).
    /// Initial velocity = velocity + random in [-velocityRandom, +velocityRandom] (world space).
    glm::vec3 velocity{0.0f, 1.0f, 0.0f};
    glm::vec3 velocityRandom{0.2f};   ///< See velocity.
    glm::vec3 gravity{0.0f};          ///< acceleration (m/s^2)
    float drag = 0.0f;                ///< velocity damping per second
    /// 0..1, pushes along globalParams[SlotWind]: with drag they are drawn into the wind, without it they fly along from birth.
    float windInfluence = 0.0f;
    /// They die where they hit something: what the camera sees, and where it can't tell, the highest thing in their
    /// column (roofs stop rain; RendererSettings::skyVisibility).
    bool collide = false;
    float sizeStart = 0.2f;           ///< Size (m, half the width) when born...
    float sizeEnd = 0.5f;             ///< ...and when it dies.
    float sizeRandom = 0.3f;          ///< +-fraction
    /// Colour over life: start -> mid (at midPoint) -> end. RGB can exceed 1 (HDR).
    glm::vec4 colorStart{1.0f};
    glm::vec4 colorMid{1.0f};                   ///< See colorStart.
    glm::vec4 colorEnd{1.0f, 1.0f, 1.0f, 0.0f}; ///< See colorStart (alpha 0: fades out).
    float midPoint = 0.4f;                      ///< Fraction of the life (0..1) where colorMid applies.
    float rotationSpeed = 0.5f;       ///< random spin, radians/s
    ve::BlendMode blend = ve::BlendMode::AlphaBlend; ///< AlphaBlend or Additive
    bool stretchWithVelocity = false; ///< streaks (rain, sparks)
    float stretch = 0.04f;            ///< seconds of motion per streak
    float softness = 0.5f;            ///< soft-particle fade distance (m)
    std::shared_ptr<ve::Texture> texture; ///< null = the built-in `sprite`
    /// Built-in pictures of a particle.
    enum class Sprite { Soft, Smoke };
    Sprite sprite = Sprite::Soft; ///< Without a `texture`: a soft circle, or a noisy puff of smoke.
    float prewarm = 0.0f; ///< Seconds the emitter has been running when the scene starts (a chimney's smoke already stands there).
};

/// A stream of particles from its object. EffectSpritePass draws them; without it there are none to see.
class ParticleEmitter : public ve::Component {
public:
    ParticleSettings settings;  ///< Change any time.
    bool emitting = true;       ///< Spawn at `rate` (false: live particles finish their lives).

    /// Spawns `count` particles at once (sparks, a puff).
    void burst(uint32_t count);
    /// Removes every live particle.
    void clear();
    /// How many particles live now, in view or not.
    uint32_t alive() const;

    /// Keeps it going while the editor has the game paused. Engine internal.
    /// @param dt real seconds since the last frame
    void previewInEditor(float dt) { update(dt); }
    /// Hides or shows its particles: they wait where they are. Engine internal (an inactive object's are hidden).
    void show(bool shown);

    void update(float dt) override;

private:
    void step(float dt);
    bool ready();
    void give(float dt, uint32_t births, bool scattered);

    std::shared_ptr<SpriteEmitter> m_sprites; ///< its share of the pool; null: nothing lives, or there is no pool
    std::vector<double> m_dies; ///< when the particle at each place dies (m_time)
    uint32_t m_born = 0;        ///< how many were ever born, since m_sprites was made
    uint32_t m_seed = 0;
    double m_time = 0.0, m_last = 0.0; ///< seconds it has run; when the last one is dead
    float m_accumulator = 0.0f;
    bool m_warm = false; // (prewarm has run)
};

/// An emitter as the content of an effect file (docs/31-effect-files.md), to go on from in the effects editor. A
/// Sprites layer throws in a cone where an emitter throws in a box, so the directions are nearly the same, not exactly.
ve::Json effectOf(const ParticleEmitter& emitter);

} // namespace vfx
