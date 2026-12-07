#pragma once

// =============================================================================
// RiverWater - the near look of rivers and lakes (docs/11-rivers.md, 6.2):
// the material factory ve::WaterSurface draws them with (river.vert /
// river.frag; river_far.frag for the far level). registerTypes() installs it.
//
// The shader moves a generated, tiling ripple texture along each vertex's
// flow (two phases half a cycle apart, cross-faded: no visible reset),
// foams at the shore, the rapids and the joins (vertex turbulence), tints by
// depth like vfx::Water, and reflects the sky (and the scene, with ray tracing).
// =============================================================================

#include <ve/world/WaterSurface.hpp>

#include <memory>

namespace ve {
class Material;
class Renderer;
} // namespace ve

namespace vfx {

/// ve::WaterMaterialFactory for rivers and lakes: makes the material the
/// first time (`material` null), then sets its parameters from `look`.
/// `kind.far`: the far level's (river_far.frag) instead of the full one.
void riverWaterMaterial(ve::Renderer& renderer, const ve::WaterLook& look, const ve::WaterMaterialKind& kind,
                        std::shared_ptr<ve::Material>& material);

} // namespace vfx
