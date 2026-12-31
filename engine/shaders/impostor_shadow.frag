#version 460
#include "ve.glsl"
#include "ve_impostor.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec3 inObjPos;
layout(location = 3) flat in vec3 inObjDir;

void main()
{
    VeMaterial m = veMaterial();
    vec3 centre = m.params[0].xyz;
    float radius = m.params[0].w;
    float N = m.params[1].x;
    vec3 v = -inObjDir; // towards the light
    v.y = max(v.y, 0.0);
    v = length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
    ivec2 f0, f1, f2;
    vec3 w;
    veImpostorFrames(v, N, f0, f1, f2, w);
    ivec2 f = w.x >= w.y && w.x >= w.z ? f0 : (w.y >= w.z ? f1 : f2); // nearest frame is enough for shadows
    bool inside;
    vec2 uv = veImpostorFrameUV(f, N, inObjPos - inObjDir * radius * 4.0, inObjDir, centre, radius, inside);
    vec4 a = veSampleLod(m.textures[0], uv, 0.0);
    if (!inside || a.a < m.params[1].y) discard;
    // Translucent leaves let light through, as veStandardShadowTransmission:
    // that share of the shadow's texels is discarded at random (PCF averages it).
    if ((frame.lightCounts.w & 4u) != 0u) return; // RendererSettings::translucency off
    float t = dot(a.rgb * m.params[2].rgb, vec3(0.2126, 0.7152, 0.0722));
    uvec2 p = uvec2(gl_FragCoord.xy) * uvec2(1664525u, 1013904223u);
    uint h = (p.x ^ p.y ^ 0x5bd1e995u) * 0x2c1b3c6du;
    h ^= h >> 15u; h *= 0x297a2d39u; h ^= h >> 12u;
    float r = float(h >> 8u) * (1.0 / 16777216.0);
    // (The leaves' own share, at most 1, only takes away: it is read where it can still decide.)
    if (r < t / max(a.a, 1e-4) && r < t * veSampleLod(m.textures[1], uv, 0.0).a / max(a.a, 1e-4)) discard;
}
