#pragma once

// =============================================================================
// RiverWater - the near look of rivers and lakes (docs/11-rivers.md, 6.2):
// the material factory ve::WaterSurface draws them with (river.vert /
// river.frag; river_far.frag for the far level). registerTypes() installs it.
//
// The shader moves a generated, tiling ripple texture along each vertex's
// flow (two phases half a cycle apart, cross-faded: no visible reset),
// foams at the shore, the rapids and the joins (vertex turbulence), and
// reflects the sky (and the scene, with ray tracing). Looking in, it shows
// the bed through the water (WaterRefractionPass's copy of the scene, bent
// by the ripples), absorbed per colour channel along the path and lit by the
// light the water scatters, with caustics on the bed: the sharp, bright,
// moving net of lines sunlight focused by the waves draws on a shallow bed
// (procedural: the edges of drifting cells, warped), optionally split into
// colours at their edges (dispersion).
// =============================================================================

#include <ve/render/RenderGraph.hpp>
#include <ve/world/WaterSurface.hpp>

#include <memory>

namespace ve {
class Material;
class Renderer;
class Texture;
} // namespace ve

namespace vfx {

/// ve::WaterMaterialFactory for rivers and lakes: makes the material the
/// first time (`material` null), then sets its parameters from `look`.
/// `kind.far`: the far level's (river_far.frag) instead of the full one.
void riverWaterMaterial(ve::Renderer& renderer, const ve::WaterLook& look, const ve::WaterMaterialKind& kind,
                        std::shared_ptr<ve::Material>& material);

/// The foam sheet every water shader draws foam from (vfxFoam in vfx_water.glsl), shared while something holds it.
std::shared_ptr<ve::Texture> foamTexture(ve::Renderer& renderer);

/// Copies the opaque scene (SceneColor, after the sky and screen-space
/// effects) into "WaterRefraction" before the transparent pass, so rivers
/// and lakes can show what is under them, bent by their ripples. Only on
/// frames where a WaterSurface draws a chunk with the full shader.
/// addDefaultEffects adds it; without it the water blends over the scene
/// instead (no refraction or caustics).
class WaterRefractionPass : public ve::RenderPass {
public:
    WaterRefractionPass();
    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    /// The copy (sampled by river.frag: material textures[3]).
    ve::TextureId copy() const { return m_copy; }

private:
    ve::TextureId m_copy = ve::kNoTexture;
    bool m_active = false;
    bool m_filled = false; ///< copied at least once (until then: copy every frame)
};

} // namespace vfx
