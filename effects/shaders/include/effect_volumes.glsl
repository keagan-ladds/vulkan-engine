// Smoke and fire volumes as the picture sees them (vfx::VolumePool; C++ twin: GpuVolume in EffectVolumes.cpp).
#ifndef EFFECT_VOLUMES_GLSL
#define EFFECT_VOLUMES_GLSL
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

struct VfxVolume {
    vec4 rows[3];  // its box -> world: turned, scaled and moved; the box is in metres, its floor's middle at 0
    vec4 box;      // half its width, its height, a cell (m), the effect's size
    uvec4 tex;     // matter (fluid.glsl), smoke towards the sun and the sky, the fire's light (a = 0: empty), 3D noise
    vec4 look;     // extinction (1/m of the world), brightness, detail (0..1), seed
    vec4 albedo;   // smoke colour; a = forward scattering (0..1)
    vec4 flame;    // times the light of flames; a = how far the detail has drifted up (m)
    uvec4 more;    // x = the light of the effect's lamps (volume_lamps.comp), VE_INVALID: none
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VfxVolumeList { VfxVolume v[]; };

// A point or (w = 0) a direction of the world in the box's own metres.
vec3 vfxToBox(VfxVolume v, vec3 p, float w)
{
    vec3 d = p - vec3(v.rows[0].w, v.rows[1].w, v.rows[2].w) * w;
    return (d.x * v.rows[0].xyz + d.y * v.rows[1].xyz + d.z * v.rows[2].xyz) / (v.box.w * v.box.w);
}
// Where a ray in the box's metres enters and leaves it (x >= y: it misses).
vec2 vfxBoxHit(VfxVolume v, vec3 ro, vec3 rd)
{
    vec3 inv = 1.0 / (rd + vec3(equal(rd, vec3(0.0))) * 1e-6);
    vec3 a = (vec3(-v.box.x, 0.0, -v.box.x) - ro) * inv, b = (v.box.xyx - ro) * inv;
    vec3 lo = min(a, b), hi = max(a, b);
    return vec2(max(lo.x, max(lo.y, lo.z)), min(hi.x, min(hi.y, hi.z)));
}
vec3 vfxBoxUvw(VfxVolume v, vec3 p) { return (p + vec3(v.box.x, 0.0, v.box.x)) / vec3(v.box.x * 2.0, v.box.y, v.box.x * 2.0); }
#endif
