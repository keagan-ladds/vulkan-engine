// =============================================================================
// fluid.glsl - what the fluid simulation's compute shaders share
// (vfx::FluidVolumePass, effects/src/vfx/FluidVolume.hpp).
//
// The simulation is a box of pc.cells^3 cells, each pc.cell metres wide, its
// floor on the ground and solid, its other sides open. Everything in it is in
// metres and seconds, in the box's own axes:
//   velocity texture  xyz = metres per second
//   matter texture    x = smoke (0..1+), y = heat (0 = air, 1 = flame),
//                     z = fuel not yet burnt (0..1), w = burnt in this step (1/s)
// !!! Keep the push constants in sync with FluidVolume.cpp !!!
// =============================================================================
#ifndef VFX_FLUID_GLSL
#define VFX_FLUID_GLSL

#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_storage.glsl"

#define FLUID_RESET 1u // nothing was simulated before: read zeros
#define FLUID_EMIT 2u  // the source is on

layout(push_constant) uniform Push {
    uvec4 src;       // textures read (each shader says which)
    uint dst;        // storage image written
    uint mode;       // variant of the shader
    uint flags;      // FLUID_*
    uint cells;      // cells along each side of the texture written
    float cell;      // metres per cell of that texture
    float dt;        // seconds this step covers
    float time;      // seconds since the volume started
    uint noise;      // tileable 3D noise
    vec4 source;     // radius (m), height of its centre (m), outward speed (m/s), seed
    vec4 motion;     // buoyancy (m/s^2), swirl, drag (1/s), smoke weight (m/s^2)
    vec4 burning;    // burn rate (1/s), expansion, heat per fuel, soot per fuel
    vec4 fading;     // cooling (1/s), smoke fading (1/s), extinction (1/m), brightness
} pc;

layout(local_size_x = 8, local_size_y = 8, local_size_z = 4) in;

vec3 fluidUvw(ivec3 c) { return (vec3(c) + 0.5) / float(pc.cells); }
// Metres from the middle of the box's floor.
vec3 fluidPosition(ivec3 c)
{
    return (vec3(c) + 0.5 - vec3(float(pc.cells) * 0.5, 0.0, float(pc.cells) * 0.5)) * pc.cell;
}
vec4 fluidRead(uint tex, vec3 uvw) { return textureLod(veTextures3D[tex], uvw, 0.0); }
vec4 fluidFetch(uint tex, ivec3 c)
{
    return texelFetch(veTextures3D[tex], clamp(c, ivec3(0), ivec3(int(pc.cells) - 1)), 0);
}
// 1 inside the box, 0 outside: what flows in is clean air.
float fluidInside(vec3 uvw)
{
    return all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0))) ? 1.0 : 0.0;
}
// How strongly the source fills a place (0..1): a lumpy ball.
float fluidSource(vec3 p, out vec3 outward)
{
    vec3 d = p - vec3(0.0, pc.source.y, 0.0);
    float r = length(d);
    outward = d / max(r, 1e-3);
    vec3 at = outward * 0.33 + pc.source.w * vec3(0.37, 0.71, 0.13);
    float lumps = fluidRead(pc.noise, at).g * 0.7 + fluidRead(pc.noise, at * 2.7).b * 0.3;
    float radius = pc.source.x * (0.2 + 1.9 * lumps * lumps * 1.6);
    return 1.0 - smoothstep(radius * 0.7, radius, r);
}
#endif
