#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// Rivers and lakes, near, lit once per pixel from what river_surface.frag
// stored (ve_surface.glsl; the look is vfx_river.glsl's).
#extension GL_EXT_control_flow_attributes : require
#include "ve_lighting.glsl"
#include "ve_surface.glsl"
#include "vfx.glsl"
#include "vfx_water.glsl"
#include "vfx_water_height.glsl"
#include "vfx_river.glsl"

layout(location = 0) out vec4 outColor;

void main()
{
    VeSurfacePixel p;
    if (!veSurfacePixel(p)) discard;
    outColor = vfxRiver(materials[p.materialIndex], VfxRiverPoint(p.position, p.depth, p.data.xyz, p.data.w, p.spare.x, 1.0));
}
