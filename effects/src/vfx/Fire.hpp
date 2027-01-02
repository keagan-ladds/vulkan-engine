#pragma once

// =============================================================================
// Fire - flames, glowing coals and the shimmer of heat, in one component.
//
//   auto& fire = campfire.addComponent<vfx::Fire>();
//   fire.height = 1.2f;              // flame height (m)
//   fire.radius = 0.45f;             // base radius
//   light.intensity = base * fire.flicker();   // the glow follows the flames
//
// The flames are an effect of two Sprites layers, made from the fields
// (effectOf(), which also turns a fire into an effect file to go on from). The
// coals and the shimmer are FirePass's own.
//
// Heat haze: above each fire a sheet bends what's behind it (and the flames
// themselves) with rising noise, sampling a copy of the screen around the fires.
// Smoke and sparks are separate (ParticleEmitter), as is the light.
// =============================================================================

#include "vfx/InstancedDraw.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/gfx/Resources.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <array>
#include <memory>

namespace vfx {

class EffectInstance;

/// A fire at its object: flames (EffectSpritePass draws them) that rise from its position, coals and heat haze (FirePass).
class Fire : public ve::Component {
public:
    float height = 1.2f;        ///< m, base to the tips
    float radius = 0.45f;       ///< m, base
    float intensity = 6.0f;     ///< HDR brightness of the hottest part
    float temperature = 1.0f;   ///< < 1 redder and lazier, > 1 whiter (and hotter-looking)
    float speed = 1.0f;         ///< animation rate
    int layers = 4;             ///< how dense the flames are (2-6; more = fuller, costs more)
    float coals = 1.0f;         ///< glowing ember bed brightness (0 = none: torches, candles)
    float windInfluence = 1.0f; ///< how far the wind bends the flames
    float haze = 1.0f;          ///< heat shimmer above the flames (0 = none)
    uint32_t seed = 1;          ///< different fires look different

    /// 0.6..1.25: the flames' overall brightness right now (light intensity, sound).
    float flicker() const;
    /// A small wobble for the light's position (m): shadows dance with the flames.
    glm::vec3 lightJitter() const;

    /// Keeps it burning while the editor has the game paused. Engine internal.
    /// @param dt real seconds since the last frame
    void previewInEditor(float dt) { update(dt); }
    /// Puts it out of sight with its object. Engine internal.
    void show(bool shown);

    void update(float dt) override;
    void onDestroy() override;
    Fire();
    ~Fire() override;

private:
    std::unique_ptr<EffectInstance> m_flames;
    std::array<float, 6> m_made{}; ///< the fields m_flames was made from
    float m_time = 0.0f;
};

/// A fire's flames as the content of an effect file (docs/31-effect-files.md), to go on from in the effects editor.
ve::Json effectOf(const Fire& fire);

/// Draws the coals and the heat haze of every Fire in the camera's view (transparent stage, after the flames).
class FirePass : public ve::RenderPass {
public:
    FirePass();
    ~FirePass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    /// Beds of coals and sheets of haze drawn per frame at most (all fires).
    static constexpr uint32_t kMaxInstances = 4096;
    /// Fires in the last frame it prepared: those in the camera's view.
    uint32_t drawn() const { return m_fires; }

private:
    struct Instance {
        glm::vec4 baseHeight;  ///< xyz base, w height
        glm::vec4 shape;       ///< radius, intensity (haze: strength), seed, kind (1 coals, 2 haze)
        glm::vec4 lean;        ///< xz lean of the tips (m), temperature, unused
        glm::vec4 anim;        ///< time (s, scaled by speed), unused
    };

    FrameBuffers m_instances; ///< per frame in flight
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_hazePipeline = VK_NULL_HANDLE;
    ve::TextureId m_hazeCopy{};    ///< the screen around the fires, sampled by the haze
    glm::vec4 m_hazeRect{0.0f};    ///< uv x0, y0, x1, y1 to copy
    uint32_t m_slot = 0;
    uint32_t m_count = 0;          ///< coals
    uint32_t m_hazeCount = 0;      ///< haze sheets, after them
    uint32_t m_fires = 0;
};

} // namespace vfx
