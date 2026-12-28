#version 460
// One face of a reflection probe's captured cube, averaged down from the
// larger picture it was drawn as (ReflectionProbePass;
// docs/24-reflection-probes.md). A texel of the cube is the average of the
// drawn texels in it that hit a surface, and keeps how many did: its cover.
// Thin things (reeds, a far bank, a fence) then cover the share of a texel
// they fill, where drawn at the cube's own size they would hit or miss it.
//   location 0: rgb emitted light, a = distance from the capture point (m)
//   location 1: xyz normal (zero: nothing there), w = roughness and metallic (vePackRoughMetal)
//   location 2: rgb base colour, a = cover (0..1)
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "ve_probes.glsl"

layout(push_constant) uniform Push {
    uint emissive; // the face as drawn (bindless 2D): emitted light + distance,
    uint normal;   // normal + roughness (all zero: no surface),
    uint albedo;   // base colour + metallic
    uint scale;    // drawn texels per cube texel, each way
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outEmissive;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outAlbedo;

void main()
{
    ivec2 base = ivec2(gl_FragCoord.xy) * int(pc.scale);
    vec4 emissive = vec4(0.0);
    vec3 normal = vec3(0.0), albedo = vec3(0.0);
    float roughness = 0.0, metallic = 0.0, hits = 0.0;
    for (uint y = 0u; y < pc.scale; ++y) {
        for (uint x = 0u; x < pc.scale; ++x) {
            ivec2 at = base + ivec2(x, y);
            vec4 n = texelFetch(veTextures[nonuniformEXT(pc.normal)], at, 0);
            if (dot(n.xyz, n.xyz) < 0.25) continue;
            normal += normalize(n.xyz);
            roughness += abs(n.w);
            emissive += texelFetch(veTextures[nonuniformEXT(pc.emissive)], at, 0);
            vec4 colour = texelFetch(veTextures[nonuniformEXT(pc.albedo)], at, 0);
            albedo += colour.rgb;
            metallic += colour.a;
            hits += 1.0;
        }
    }
    if (hits == 0.0) {
        outEmissive = vec4(0.0, 0.0, 0.0, 10000.0);
        outNormal = vec4(0.0);
        outAlbedo = vec4(0.0);
        return;
    }
    float inv = 1.0 / hits;
    outEmissive = emissive * inv;
    // (normals that cancel out, as a tuft's do, leave the way to the capture point's side: up is a fair guess)
    vec3 n = normal * inv;
    outNormal = vec4(dot(n, n) > 0.01 ? normalize(n) : vec3(0.0, 1.0, 0.0), vePackRoughMetal(roughness * inv, metallic * inv));
    outAlbedo = vec4(albedo * inv, hits / float(pc.scale * pc.scale));
}
