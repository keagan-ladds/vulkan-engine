#version 460
// Rivers and lakes, near, the surface pass (ve_surface.glsl): what
// river_shade.frag needs to know to light the pixel. Runs for every one of the
// tessellated surface's small triangles, so it does next to nothing.
#include "ve_surface.glsl"
#include "vfx.glsl"
#include "vfx_water_height.glsl"
#include "vfx_river_in.glsl"

layout(location = 0) out vec4 outData;     // xy flow, z phase offset, w turbulence
layout(location = 1) out vec4 outMaterial; // the material; b flowing

void main()
{
    if (!veSurfaceCovers(vfxRiverOpacity())) discard; // (river.frag draws it)
    if (veSurfaceHidden()) discard;
    if (vfxRiverInsideLens(veMaterial())) discard;
    outData = vec4(inFlow, inColor.r);
    outMaterial = veSurfaceMaterial(vec2(inColor.b, 0.0));
}
