// =============================================================================
// fluid.glsl - what the smoke and fire simulation's compute shaders share
// (vfx::VolumePool, effects/src/vfx/EffectVolumes.hpp).
//
// A volume is a box of cells, pc.cell metres wide each, standing on the
// effect's place; its floor may be solid, its other sides are open. All of it
// is in the box's own axes, in metres (of an effect at size 1) and seconds:
//   velocity texture  xyz = metres per second
//   matter texture    x = smoke (0..1+), y = heat (0 = air, 1 = flame),
//                     z = fuel not yet burnt (0..1), w = burnt in this step (1/s)
// !!! Keep VfxFluid and the push constants in sync with EffectVolumes.cpp !!!
// =============================================================================
#ifndef VFX_FLUID_GLSL
#define VFX_FLUID_GLSL
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_storage.glsl"

#define FLUID_RESET 1u // nothing was simulated before: read zeros

struct VfxFluid {  // one step of one volume
    vec4 source;   // half its size (m), height of its middle above the floor (m)
    vec4 launch;   // shape (VFX_SOURCE_), outward speed, upward speed (m/s), seed
    vec4 feed;     // how much it gives now (0..1), fuel, heat, smoke
    vec4 motion;   // buoyancy (m/s^2), swirl, drag (1/s), smoke weight (m/s^2)
    vec4 burning;  // burn rate (1/s), expansion, heat per fuel, soot per fuel
    vec4 fading;   // cooling (1/s), smoke fading (1/s), extinction (1/m), brightness
    vec4 wind;     // m/s, how quickly it takes the gas along (1/s)
    vec4 shift;    // how far the box moved in this step (m); w = 1: the floor is solid
    vec4 sun;      // direction towards the sun; w = 0: there is none
    vec4 tint;     // times the light of flames
};
#define VFX_SOURCE_BALL 0
#define VFX_SOURCE_BOX 1
#define VFX_SOURCE_DISC 2

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VfxFluidList { VfxFluid f[]; };

layout(push_constant) uniform Push {
    uvec4 src;       // textures read (each shader says which)
    uint dst;        // storage image written
    uint mode;       // variant of the shader
    uint flags;      // FLUID_*
    uint cells;      // cells of the texture written: across | up << 16
    float cell;      // metres per cell of that texture
    float dt;        // seconds this step covers
    float time;      // seconds since the volume started
    uint noise;      // tileable 3D noise
    uvec2 steps;     // address of the steps (VfxFluidList)
    uint step;       // which one
    float amount;    // (fluid_play.comp)
} pc;
#define fluid VfxFluidList(pc.steps).f[pc.step]

layout(local_size_x = 8, local_size_y = 8, local_size_z = 4) in;

ivec3 fluidCells() { int across = int(pc.cells & 0xFFFFu); return ivec3(across, int(pc.cells >> 16u), across); }
bool fluidOutside(ivec3 c) { return any(greaterThanEqual(c, fluidCells())); }
vec3 fluidUvw(ivec3 c) { return (vec3(c) + 0.5) / vec3(fluidCells()); }
// Metres from the middle of the box's floor.
vec3 fluidPosition(ivec3 c)
{
    float half_ = float(pc.cells & 0xFFFFu) * 0.5;
    return (vec3(c) + 0.5 - vec3(half_, 0.0, half_)) * pc.cell;
}
// Places in the noise, whose lumps are as large for the box whatever its size.
vec3 fluidLumps(vec3 p) { return p * (16.0 / (float(pc.cells & 0xFFFFu) * pc.cell)); }
vec4 fluidRead(uint tex, vec3 uvw) { return textureLod(veTextures3D[tex], uvw, 0.0); }
vec4 fluidFetch(uint tex, ivec3 c) { return texelFetch(veTextures3D[tex], clamp(c, ivec3(0), fluidCells() - 1), 0); }
// 1 inside the box, 0 outside: what flows in is clean air.
float fluidInside(vec3 uvw)
{
    return all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0))) ? 1.0 : 0.0;
}
// How strongly the source fills a place (0..1), lumpy, and which way is out of it.
float fluidSource(vec3 p, out vec3 outward)
{
    VfxFluid f = fluid;
    vec3 d = p - vec3(0.0, f.source.w, 0.0), size = max(f.source.xyz, vec3(pc.cell * 0.75));
    vec3 u = d / size;
    int shape = int(f.launch.x);
    float r = length(u);
    outward = r > 1e-3 ? normalize(d) : vec3(0.0, 1.0, 0.0);
    if (shape == VFX_SOURCE_BOX) r = max(abs(u.x), max(abs(u.y), abs(u.z)));
    else if (shape == VFX_SOURCE_DISC) r = max(length(u.xz), abs(u.y));
    vec3 at = (shape == VFX_SOURCE_BALL ? outward * 0.33 : fluidLumps(p) * 0.15 - vec3(0.0, pc.time * 0.35, 0.0)) + f.launch.w * vec3(0.37, 0.71, 0.13);
    float lumps = fluidRead(pc.noise, at).g * 0.7 + fluidRead(pc.noise, at * 2.7).b * 0.3;
    float radius = 0.2 + 1.9 * lumps * lumps * 1.6;
    return 1.0 - smoothstep(radius * 0.7, radius, r);
}
#endif
