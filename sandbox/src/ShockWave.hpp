#pragma once

// =============================================================================
// ShockWave - a kind of effect layer of Savanna's own: a shell of pressed air
// that runs outwards and bends what is seen through it. It shows what a game
// can add to the effect editor without touching the engine: the layer is a
// registered class, and what it draws is a render pass with the game's shader
// (shaders/shock_wave.frag). Used by effects/grenade_explosion.effect.
// =============================================================================

#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>

#include <glm/glm.hpp>

#include <array>

namespace savanna {

// Draws the waves that are running: copies the picture and draws it again, bent. Added in SavannaGame::start.
class ShockWavePass : public ve::RenderPass {
public:
    ShockWavePass();
    ~ShockWavePass() override;
    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;

    static constexpr int kMost = 3; // waves at once, the strongest in the picture

private:
    struct Wave {
        glm::vec4 sphere; // centre, radius (m)
        glm::vec4 look;   // thickness (m), bend (m), brightness, -
    };
    std::array<Wave, kMost> m_waves{};
    int m_count = 0;
    ve::PipelineHandle m_pipeline;
    ve::TextureId m_copy = ve::kNoTexture;
};

} // namespace savanna
