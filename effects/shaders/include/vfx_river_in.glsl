// What river.vert / river.tese hand to the fragment programs that draw a
// river's or lake's triangles (river.frag, river_surface.frag), and the two
// tests both make. Needs ve.glsl, vfx.glsl and vfx_water_height.glsl first.
#ifndef VFX_RIVER_IN_GLSL
#define VFX_RIVER_IN_GLSL

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec2 inUV;    // rivers: x = 0..1 across
layout(location = 2) in vec3 inFlow;  // xy flow (m/s, world x, z), z phase offset
layout(location = 3) in vec4 inColor; // r turbulence, g shore, b flowing, a fade
layout(location = 4) in float inStill; // the still surface's height (m, world)

// How much of the surface there is here (0..1): a tributary fades into its
// parent, and rivers fade out below ~3 pixels wide, as far away. (Has a
// derivative in it: call it before anything is discarded.)
float vfxRiverOpacity()
{
    float across = fwidth(inUV.x);
    return inColor.a * (inColor.b > 0.5 ? smoothstep(1.5, 4.0, 1.0 / max(across, 1e-4)) : 1.0);
}

// Inside the lens (the camera is at the surface): not drawn, so the surface
// ends at the water line vfx::UnderwaterPass draws.
bool vfxRiverInsideLens(VeMaterial m)
{
    return vfxInsideLens(inWorldPos, gl_FragCoord.x * frame.screenSize.z, inStill, m.params[5].w > 1.5, m.params[2].z, m.params[6].x);
}

#endif
