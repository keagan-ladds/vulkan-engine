#pragma once

// =============================================================================
// Icon baking - a small picture of a mesh for menus (build menus, inventory
// slots, crafting lists).
//
//   auto icon = ve::ui::bakeIcon(renderer, meshData, 256);   // once, at load
//   image.texture = icon;                                    // a ui::Image
//
// The mesh is drawn on its own (no scene): an orthographic view from above
// and to the side that fits its bounds, a sun and a sky / ground ambient, its
// vertex colours times `tint`, on a transparent background, rendered at twice
// the size and filtered down (smooth edges). Load-time only (it waits for
// the GPU).
// =============================================================================

#include "ve/render/Mesh.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ve {

class GameObject;
class Material;
class Mesh;
class Renderer;
class Texture;

namespace ui {

/// How bakeIcon frames and lights a mesh.
struct IconView {
    float yawDegrees = 35.0f;   ///< around the object (0 = looking along -z)
    float pitchDegrees = 28.0f; ///< down from the horizon
    glm::vec3 sunDirection{-0.45f, -0.8f, -0.4f}; ///< towards which light travels
    glm::vec3 sunColor{1.0f, 0.95f, 0.85f};  ///< Sun colour (linear RGB).
    glm::vec3 skyColor{0.55f, 0.6f, 0.7f};  ///< Ambient light from above (linear RGB).
    glm::vec3 groundColor{0.25f, 0.2f, 0.16f};  ///< Ambient light from below (linear RGB).
    glm::vec4 tint{1.0f};  ///< Multiplies the mesh's vertex colours.
    float padding = 0.06f;      ///< fraction of the icon left around the object
};

/// A picture of `mesh` (its vertex colours times view.tint), `size` x `size`
/// pixels, transparent around it.
std::shared_ptr<Texture> bakeIcon(Renderer& renderer, const MeshData& mesh, uint32_t size = 256, const IconView& view = {});

/// One mesh of a multi-part icon, drawn with its materials.
struct IconPart {
    std::shared_ptr<Mesh> mesh;                         ///< Uploaded mesh.
    std::vector<std::shared_ptr<Material>> materials;   ///< Per submesh slot (StandardMaterial layout: base colour, texture).
    glm::mat4 transform{1.0f};                          ///< Where it sits in the icon's space (e.g. relative to a prefab's root).
};
/// The parts under `root` (its MeshRenderers, visible ones, with their
/// transforms relative to root): what prefab icons draw.
std::vector<IconPart> iconParts(GameObject& root);
/// Renders parts with their materials (base colour, albedo texture, vertex
/// colours, alpha cutoff; lit by view's sun and ambient) and reads the picture
/// back: `size` x `size` RGBA8 (sRGB), rows top first. view.tint is ignored.
/// Main thread; waits for the GPU (load / cook time).
std::vector<uint8_t> renderIconPixels(Renderer& renderer, const std::vector<IconPart>& parts, uint32_t size, const IconView& view = {});

/// Where a PartsRenderer's picture is taken from.
struct PartsCamera {
    glm::vec3 target{0.0f};    ///< What it looks at, in the parts' space (m).
    float distance = 5.0f;     ///< How far it is from there (m).
    float yawDegrees = 35.0f;  ///< Around the target (0 = looking along -z).
    float pitchDegrees = 10.0f; ///< Down from the horizon (-89..89).
    float fovDegrees = 60.0f;  ///< Vertical angle of view.
};

/// Draws parts in perspective again and again, for a preview the user turns:
/// lit like renderIconPixels, and a part may be an impostor's card (an
/// InstanceLod from buildLodChain: its mesh and materials). Main thread, and
/// before the Engine ends; render() waits for the GPU.
class PartsRenderer {
public:
    explicit PartsRenderer(Renderer& renderer);
    ~PartsRenderer();
    PartsRenderer(const PartsRenderer&) = delete;
    PartsRenderer& operator=(const PartsRenderer&) = delete;
    /// The picture: `width` x `height` RGBA8 (sRGB), rows top first,
    /// transparent where nothing is. Empty without parts or pixels.
    /// @param light only its sun, sky and ground colours are used
    /// @param wireframe draws the triangles' edges over it in this colour (linear RGB); none = no edges.
    ///        Ignored if the GPU can't (DeviceFeatures::fillModeNonSolid)
    std::vector<uint8_t> render(const std::vector<IconPart>& parts, uint32_t width, uint32_t height, const PartsCamera& camera,
                                const IconView& light = {}, const std::optional<glm::vec3>& wireframe = std::nullopt);

private:
    struct Pipelines;
    Renderer& m_renderer;
    std::unique_ptr<Pipelines> m_pipelines;
};

} // namespace ui
} // namespace ve
