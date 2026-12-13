#pragma once

// =============================================================================
// Octahedral impostors: a far-away LOD that draws a whole tree (or any mesh)
// as one camera-facing quad.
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

/// How an impostor is baked.
struct ImpostorSettings {
    uint32_t frames = 12;          ///< frames per atlas side (N x N views)
    uint32_t frameResolution = 128; ///< pixels per frame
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
        return {m_quad, {m_material}, screenSize, maxDistance};
    }

    const std::shared_ptr<Mesh>& mesh() const { return m_quad; }               ///< The quad it's drawn with.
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

    /// An impostor from atlases made earlier (cached bakes): same framing as the
    /// bake that produced them.
    static std::shared_ptr<Impostor> fromAtlases(Renderer& renderer, std::shared_ptr<Texture> albedo, std::shared_ptr<Texture> normal,
                                                 const Framing& framing);

private:
    void finish(Renderer& renderer);
    std::shared_ptr<Mesh> m_quad;
    std::shared_ptr<Material> m_material;
    std::shared_ptr<Texture> m_albedo, m_normal;
    Framing m_framing;
};

} // namespace ve
