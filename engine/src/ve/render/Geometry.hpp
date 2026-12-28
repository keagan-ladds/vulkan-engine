#pragma once

// =============================================================================
// Geometry - the engine's fixed vertex format plus bounding volumes.
// =============================================================================

#include <vulkan/vulkan.h>

#include <glm/glm.hpp>

#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>

namespace ve {

/// The one vertex layout every mesh uses (68 bytes). Having a single format
/// means any material/shader can draw any mesh. Unused attributes cost a bit
/// of memory but keep everything simple.
struct Vertex {
    glm::vec3 position{0.0f};              ///< Object-space position.
    glm::vec3 normal{0.0f, 1.0f, 0.0f};    ///< Unit normal.
    glm::vec2 uv{0.0f};                    ///< Texture coordinate.
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f}; ///< xyz = tangent, w = bitangent sign
    glm::vec4 color{1.0f};                     ///< vertex colour (great for low-poly art)
    /// Painted wind weights, each 0..255 for 0..1 (ve_wind.glsl; a glTF's
    /// `_WIND` attribute). x = branch: how far this vertex rides its branch's
    /// own sway (0 at the trunk, 1 at the branch tip; amount:
    /// StandardMaterial::setWindBranch). y = flutter: the quick leaf shake
    /// (0 on wood and where a leaf joins its stalk, 1 at leaf tips). z = phase:
    /// one value per branch or leaf, so they don't move in step. w = 255 when
    /// the weights are authored; 0 (the default) keeps the unpainted behaviour:
    /// no branch sway, and a flutter that grows with height.
    glm::u8vec4 wind{0};

    /// The vertex buffer binding every mesh pipeline uses.
    static VkVertexInputBindingDescription binding()
    {
        return {0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    }

    /// The attribute layout (locations 0..5: position, normal, uv, tangent, colour, wind weights).
    static std::array<VkVertexInputAttributeDescription, 6> attributes()
    {
        return {{
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
            {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
            {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
            {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
            {5, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, wind)},
        }};
    }
};
static_assert(sizeof(Vertex) == 68);

/// Axis-aligned bounding box.
struct AABB {
    glm::vec3 min{FLT_MAX};   ///< Minimum corner (empty box: +FLT_MAX).
    glm::vec3 max{-FLT_MAX};  ///< Maximum corner (empty box: -FLT_MAX).

    bool valid() const { return min.x <= max.x; }            ///< Whether it contains anything.
    glm::vec3 center() const { return (min + max) * 0.5f; }  ///< The centre point.
    glm::vec3 extents() const { return (max - min) * 0.5f; } ///< Half the size along each axis.

    /// Grows the box to include a point.
    void expand(const glm::vec3& p)
    {
        min = glm::min(min, p);
        max = glm::max(max, p);
    }
    /// Grows the box to include another (an empty one changes nothing).
    void expand(const AABB& b)
    {
        if (!b.valid()) return;
        expand(b.min);
        expand(b.max);
    }

    /// Bounds of this box after an affine transform (Arvo's method: project
    /// the extents through the absolute rotation/scale matrix).
    AABB transformed(const glm::mat4& m) const
    {
        const glm::vec3 c = glm::vec3(m * glm::vec4(center(), 1.0f));
        const glm::vec3 e = extents();
        glm::vec3 r;
        for (int i = 0; i < 3; ++i) {
            r[i] = std::abs(m[0][i]) * e.x + std::abs(m[1][i]) * e.y + std::abs(m[2][i]) * e.z;
        }
        return {c - r, c + r};
    }
};

/// Six planes (ax + by + cz + d >= 0 is inside) extracted from a view-projection matrix.
struct Frustum {
    std::array<glm::vec4, 6> planes{}; ///< Left, right, the two vertical planes, then the two depth planes (normals point inside).

    /// The frustum of a view-projection matrix.
    static Frustum fromMatrix(const glm::mat4& m)
    {
        // Gribb-Hartmann extraction. glm is column-major: row i = (m[0][i], m[1][i], m[2][i], m[3][i]).
        auto row = [&](int i) { return glm::vec4(m[0][i], m[1][i], m[2][i], m[3][i]); };
        Frustum f;
        f.planes[0] = row(3) + row(0); // left
        f.planes[1] = row(3) - row(0); // right
        f.planes[2] = row(3) + row(1); // bottom/top (Y flip makes the names irrelevant)
        f.planes[3] = row(3) - row(1);
        f.planes[4] = row(2);          // z >= 0   (Vulkan depth range [0,1])
        f.planes[5] = row(3) - row(2); // z <= w
        for (auto& p : f.planes) p /= glm::length(glm::vec3(p));
        return f;
    }

    /// Whether a world-space box is (at least partly) inside. Conservative: may say yes for boxes just outside a corner.
    bool intersects(const AABB& box) const
    {
        const glm::vec3 c = box.center();
        const glm::vec3 e = box.extents();
        for (const auto& p : planes) {
            const float r = e.x * std::abs(p.x) + e.y * std::abs(p.y) + e.z * std::abs(p.z);
            if (glm::dot(glm::vec3(p), c) + p.w < -r) return false;
        }
        return true;
    }

    /// Whether a sphere is (at least partly) inside.
    bool intersectsSphere(const glm::vec3& center, float radius) const
    {
        for (const auto& p : planes) {
            if (glm::dot(glm::vec3(p), center) + p.w < -radius) return false;
        }
        return true;
    }
};

} // namespace ve
