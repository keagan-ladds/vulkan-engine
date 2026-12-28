#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// Rivers and lakes, near, drawn triangle by triangle (ve::WaterSurface; the
// look is vfx_river.glsl's). In frames with a surface pass
// (RendererSettings::surfacePass) only where the water fades over other water:
// the rest is river_surface.frag's and river_shade.frag's.
#extension GL_EXT_control_flow_attributes : require
#include "ve_lighting.glsl"
#include "ve_surface.glsl"
#include "vfx.glsl"
#include "vfx_water.glsl"
#include "vfx_water_height.glsl"
#include "vfx_river.glsl"
#include "vfx_river_in.glsl"

layout(location = 0) out vec4 outColor;

void main()
{
    VeMaterial m = veMaterial();
    float opacity = vfxRiverOpacity();
    if (veSurfaceDrawn() && veSurfaceCovers(opacity)) discard;
    if (vfxRiverInsideLens(m)) discard;
    outColor = vfxRiver(m, VfxRiverPoint(inWorldPos, gl_FragCoord.z, inFlow, inColor.r, inColor.b, opacity));
}
