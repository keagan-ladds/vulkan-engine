#pragma once

// =============================================================================
// TerrainShade - how high the shadow of the hills stands over the land, for
// kilometres around: what the sun's shadow cascades (tens of metres) can't say.
//
// Used by VolumetricFogPass: at sunset the shadow of a far ridge climbs through
// the haze over a valley, so the haze dims from the ground up, and first where
// the ridge is close.
//
// Two parts. A height map of the scene's ve::Terrain (256 x 256, made by a job
// from the terrain's generator, again only when the terrain changes or the
// camera has gone far). And from it, whenever the sun has moved, a 128 x 128
// map drawn by marching every texel towards the sun: the height above which
// the sun shows, and how soft the shadow's edge is there (the sun is a disc:
// the further the ridge, the softer). vfx.glsl's vfxTerrainShade() reads it.
//
// Terrain only: mountains that are meshes cast nothing here.
//
//   setup():   m_shade.setup(renderer(), graph);
//   prepare(): m_shade.prepare(frame);
//   declare(): m_shade.declare(builder);
//   execute(): m_shade.render(ctx, towardsSun, sunRadius);  // Sampled on return
// =============================================================================

#include <ve/core/Jobs.hpp>
#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <memory>

namespace ve {
class Renderer;
class Terrain;
class TerrainData;
class Texture;
}

namespace vfx {

/// A map of the height up to which the terrain shades the air from the sun (for fog beyond the shadow cascades).
class TerrainShade {
public:
    ~TerrainShade();
    /// Creates its texture ("TerrainShade", RG16F: shadow height above base() and half the width of its edge, metres).
    void setup(ve::Renderer& renderer, ve::RenderGraph& graph);
    /// Finds the scene's terrain and starts or collects the job that reads its heights.
    void prepare(const ve::FrameData& frame);
    /// Declares its texture uses for this frame.
    void declare(ve::PassBuilder& builder);
    /// Redraws the shadow heights if the sun or the heights changed; the texture is in Access::Sampled afterwards.
    /// @param towardsSun unit direction to the sun's centre (it may be under the horizon).
    /// @param sunRadius angular radius of the sun's disc (radians): how fast the shadow's edge softens with distance.
    void render(ve::RenderContext& ctx, const glm::vec3& towardsSun, float sunRadius);

    /// Bindless index of the map for vfxTerrainShade(), or ve::kInvalidIndex: no terrain in the scene, or its heights aren't read yet.
    uint32_t textureIndex() const;
    /// The square it covers: world x and z of its corner, 1 / its side in metres, and the height (m) its values are above.
    glm::vec4 rect() const { return m_rect; }
    /// Side (m) of the square it covers; a smaller terrain is covered whole.
    static constexpr float kMaxSize = 4096.0f;

private:
    struct Heights;
    void request(const std::shared_ptr<const ve::TerrainData>& data, const glm::vec2& centre, float size);

    ve::Renderer* m_renderer = nullptr;
    ve::RenderGraph* m_graph = nullptr;
    ve::ObjectRef<ve::Terrain> m_terrain;
    uint32_t m_searchIn = 0; ///< frames until a scene without a terrain is searched again
    ve::jobs::Handle m_job;
    std::shared_ptr<Heights> m_pending;            ///< what m_job fills
    std::shared_ptr<const ve::TerrainData> m_data; ///< the snapshot last requested
    glm::vec2 m_centre{0.0f};                      ///< ... and the centre of its square
    std::shared_ptr<ve::Texture> m_heights;        ///< the height map in use (null = none yet)
    glm::vec4 m_rect{0.0f};
    float m_top = 0.0f; ///< highest ground in it, above rect().w
    ve::TextureId m_map = ve::kNoTexture;
    ve::PipelineHandle m_pipeline;
    glm::vec4 m_drawnFor{0.0f}; ///< sun direction and radius the map was drawn for (0 = redraw)
};

} // namespace vfx
