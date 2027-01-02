#pragma once

// =============================================================================
// HeatHaze - a kind of effect layer of Savanna's own: hot air that shimmers
// along a jet or above a fire. Like ShockWave: a registered layer, and a pass
// with the game's shader (shaders/heat_haze.frag). Used by effects/gas_jet.effect.
// =============================================================================

#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>

#include <glm/glm.hpp>

#include <vector>

namespace savanna {

// Draws the hot air there is: copies the picture and draws it again, shimmering. Added in SavannaGame::start.
class HeatHazePass : public ve::RenderPass {
public:
    HeatHazePass();
    ~HeatHazePass() override;
    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;

    static constexpr size_t kMost = 8; // at once, the strongest in the picture

private:
    struct Haze {
        glm::vec4 from; // where it begins, its radius there (m)
        glm::vec4 to;   // where it ends, its radius there (m)
        glm::vec4 look; // bend (m), size of the ripples (m), how far they have run (m), -
    };
    std::vector<Haze> m_hazes;
    ve::PipelineHandle m_pipeline;
    ve::TextureId m_copy = ve::kNoTexture;
};

} // namespace savanna
