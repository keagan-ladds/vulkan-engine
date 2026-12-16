#pragma once

// =============================================================================
// Octahedral impostors: a far-away LOD that draws a whole tree (or any mesh)
// as one camera-facing card.
//
// Baking renders the mesh from N x N directions over the upper hemisphere
// (hemi-octahedral layout) into two atlases: albedo + coverage, and the
// shaded normal (normal maps included) + roughness + translucency. At
// runtime the impostor shader blends the 3 frames nearest the view
// direction and lights the result with the normal engine lighting (leaves
// let light through as StandardMaterial translucency does), so it matches
// day/night and receives shadows. A matching shadow shader makes impostors
// cast shadows facing the light, letting translucent leaves' light through.
//
// The card isn't the whole square around the bounding sphere (mostly empty
// around a tree): baking also records each frame's outline (where its pixels
// can pass the alpha test, per mip), and the vertex shaders draw the card as
// a strip of kImpostorStripBands rows, each as wide as what the blended frames
// can show there, projected from the camera (ve_impostor.glsl). Same pixels as
// the full card, a fraction of the fragments.
//
//   auto imp = ve::Impostor::bake(renderer, *treeMesh, {treeMaterial});
//   desc.lods.push_back(imp->lod(/*screenSize*/ 0.0f));   // last LOD of an InstanceGroup
//
// Baking reads the StandardMaterial parameter layout (base colour, albedo,
// normal and metallic-roughness textures, normal strength, vertex colour
// weight, alpha cutoff, translucency amount / map; the translucency colour is
// one per impostor: the translucent materials' average). It takes a few milliseconds
// per mesh, at load time.
// =============================================================================

#include "ve/render/Instancing.hpp"

#include <memory>
#include <vector>

namespace ve {

class Renderer;
class Mesh;
class Material;
class Texture;

/// Rows of the strip an impostor's card is drawn with (VE_IMPOSTOR_STRIP_BANDS).
constexpr uint32_t kImpostorStripBands = 8;
/// Rows of each frame's outline (VE_IMPOSTOR_OUTLINE_BANDS).
constexpr uint32_t kImpostorOutlineBands = 8;
/// Outline texels per frame and mip level: the frame's box, then two rows each.
constexpr uint32_t kImpostorOutlineTexels = 1 + kImpostorOutlineBands / 2;

/// How an impostor is baked.
struct ImpostorSettings {
    uint32_t frames = 12;          ///< frames per atlas side (N x N views)
    uint32_t frameResolution = 256; ///< pixels per frame (atlas side = frames x this)
    float alphaCutoff = 0.45f;     ///< Alpha below this is cut out when drawing.
    /// Albedo of the atlas's empty texels (alpha 0). Mips and bilinear filtering
    /// blend it into the silhouette's edge, so set it near the object's average
    /// colour (e.g. the foliage tint) to avoid dark or off-colour fringes.
    glm::vec3 backgroundAlbedo{0.3f, 0.3f, 0.3f};
};

/// An octahedral impostor: a mesh rendered from many directions into an atlas,
/// drawn far away as one camera-facing quad picking the closest views.
class Impostor {
public:
    /// Renders `mesh` (with its materials) into albedo / normal atlases on the
    /// GPU and waits for it (load time only).
    static std::shared_ptr<Impostor> bake(Renderer& renderer, const Mesh& mesh,
                                          const std::vector<std::shared_ptr<Material>>& materials,
                                          const ImpostorSettings& settings = {});

    /// Impostors baked (rendered) so far in this run: 0 in a game whose
    /// impostors all come cooked (tests check it).
    static uint32_t bakeCount();

    /// Ready-made LOD level for an InstanceGroup.
    InstanceLod lod(float screenSize = 0.0f, float maxDistance = FLT_MAX) const
    {
        return {m_card, {m_material}, screenSize, maxDistance};
    }

    /// The card it's drawn with: kImpostorStripBands rows of 4 vertices whose
    /// uv says which corner they are (the vertex shaders place them).
    const std::shared_ptr<Mesh>& mesh() const { return m_card; }
    const std::shared_ptr<Material>& material() const { return m_material; }   ///< Its material (atlases + view count).
    const std::shared_ptr<Texture>& albedoAtlas() const { return m_albedo; }   ///< Colour atlas (alpha = coverage).
    /// Normal atlas: rg = the normal in each frame camera's axes, b = roughness,
    /// a = translucency, all scaled by coverage (see impostor_bake.frag).
    const std::shared_ptr<Texture>& normalAtlas() const { return m_normal; }

    /// What frames the impostor: needed to rebuild it from cached atlases.
    struct Framing {
        glm::vec3 centre{0.0f};   ///< Bounding-sphere centre in mesh space.
        float radius = 1.0f;      ///< Bounding-sphere radius (m).
        uint32_t frames = 12;     ///< Views per atlas side.
        float alphaCutoff = 0.45f;///< Alpha test threshold.
        /// Colour of the light translucent parts let through (linear; the
        /// translucent materials' average; white when none are).
        glm::vec3 translucencyColor{1.0f};
    };
    /// How this impostor is framed.
    const Framing& framing() const { return m_framing; }

    /// The atlases' pixels, read back from the GPU (every mip, RGBA8, mip 0
    /// first, tightly packed): for caching the bake (see buildLodChain).
    struct Pixels {
        uint32_t size = 0;                    ///< Mip 0 width = height in pixels.
        uint32_t mips = 0;                    ///< Mip levels.
        std::vector<uint8_t> albedo;          ///< sRGB colour + coverage alpha, all mips.
        std::vector<uint8_t> normal;          ///< Normal xy (frame axes) + roughness + translucency, all mips (see normalAtlas()).
        std::vector<size_t> levelOffsets;     ///< Byte offset of each mip in both buffers.
    };
    /// Copies the atlases back from the GPU (waits for it; load time only).
    Pixels readPixels(Renderer& renderer) const;

    /// Where each frame can be opaque, from the albedo atlas's alpha (`pixels`,
    /// every mip; only `albedo` is read): RGBA8 texels, frames² wide and
    /// kImpostorOutlineTexels × mips high, in frame uv. Per mip level m
    /// (counting texels of mips 0..m that can reach `alphaCutoff` with bilinear
    /// filtering): the frame's box (ymin, ymax, xmin, xmax), then the x range
    /// of each of kImpostorOutlineBands rows splitting ymin..ymax, two per texel.
    /// Empty ranges have min > max. Layout: ve_impostor.glsl.
    static std::vector<uint8_t> outlineFromPixels(const Pixels& pixels, uint32_t frames, float alphaCutoff);

    /// The outline texels (see outlineFromPixels; empty = none: the full card).
    const std::vector<uint8_t>& outline() const { return m_outline; }

    /// An impostor from atlases made earlier (cached bakes): same framing as the
    /// bake that produced them.
    /// @param outline outlineFromPixels() of the same atlas; empty = draw the
    ///                full card (no strip)
    static std::shared_ptr<Impostor> fromAtlases(Renderer& renderer, std::shared_ptr<Texture> albedo, std::shared_ptr<Texture> normal,
                                                 const Framing& framing, std::vector<uint8_t> outline = {});

    /// Swaps in other atlases of the same bake (e.g. its block-compressed copy
    /// from the impostor cache): same size, mip count and framing.
    void replaceAtlases(std::shared_ptr<Texture> albedo, std::shared_ptr<Texture> normal);

private:
    void finish(Renderer& renderer);
    std::shared_ptr<Mesh> m_card;
    std::shared_ptr<Material> m_material;
    std::shared_ptr<Texture> m_albedo, m_normal, m_outlineTexture;
    std::vector<uint8_t> m_outline;
    Framing m_framing;
};

} // namespace ve
