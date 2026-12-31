#version 460
// Puts the reflections found by ssr.frag / rt_reflections.frag on the surfaces
// (blend: dst = src.rgb + dst * (1 - src.a)). The trace holds what is
// reflected, at a reduced resolution (upsampled here with a small blur); how
// much of it a surface mirrors, and in what colour, is worked out here for each
// pixel of the screen from the G-buffer: about 4 % for most things seen head
// on, in their own colour and nearly all of it for metals.
//
// A reflection takes the place of the sky's that the forward pass gave the
// surface. A metal shows nothing else but the highlights of the lights, which
// have to stay: the share of its light that the sky's reflection makes up is
// what goes.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_lighting.glsl"

layout(push_constant) uniform Push {
    vec2 texel; // SSR buffer texel size
    uint ssr;
    uint raw;   // 1 = the trace has the screen's size and goes on as it is (DLSS Ray Reconstruction denoises it)
    uint depthTex;
    uint normalTex;
    uint albedoTex; // SceneAlbedo: base colour, metallic
    float intensity;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// The share of a metal's light that is its reflection of the surroundings (the
// rest: highlights; their shadows are not looked up).
float mirroredShare(VeSurface s, vec3 V)
{
    vec3 perAlbedo, mirrored;
    veAmbientParts(s, V, perAlbedo, mirrored);
    vec3 direct = vec3(0.0);
    for (uint i = 0u; i < frame.lightCounts.x; ++i)
        direct += veBRDF(s, V, -lights.directional[i].direction.xyz, lights.directional[i].color.rgb);
    VeLightList list = veLightList(s.position);
    for (uint k = 0u; k < list.count; ++k) {
        VePointLight L = lights.point[veLightAt(list, k)];
        vec3 toLight = L.positionRange.xyz - s.position;
        float dist = length(toLight);
        if (dist >= L.positionRange.w || dist < 1e-3) continue;
        vec3 l = toLight / dist;
        direct += veBRDF(s, V, l, L.color.rgb * veSpotColor(L, l) * vePointAttenuation(dist, L.positionRange.w));
    }
    float m = veLuminance(mirrored);
    return m / max(m + veLuminance(direct), 1e-5);
}

void main()
{
    outColor = vec4(0.0);
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 c;
    if (pc.raw != 0u) {
        c = texelFetch(veTextures[nonuniformEXT(pc.ssr)], pixel, 0);
    } else {
        vec2 o = pc.texel * 0.5;
        c = veSampleLod(pc.ssr, inUV + vec2(-o.x, -o.y), 0.0);
        c += veSampleLod(pc.ssr, inUV + vec2(o.x, -o.y), 0.0);
        c += veSampleLod(pc.ssr, inUV + vec2(-o.x, o.y), 0.0);
        c += veSampleLod(pc.ssr, inUV + vec2(o.x, o.y), 0.0);
        c *= 0.25;
    }
    if (c.a <= 0.0) return;
    float depth = texelFetch(veTextures[nonuniformEXT(pc.depthTex)], pixel, 0).r;
    vec4 g = texelFetch(veTextures[nonuniformEXT(pc.normalTex)], pixel, 0);
    if (depth <= 0.0 || g.w == 0.0) return;
    vec4 a = texelFetch(veTextures[nonuniformEXT(pc.albedoTex)], pixel, 0);

    VeSurface s = veDefaultSurface(veWorldFromDepth(inUV, depth), normalize(g.xyz), a.rgb);
    s.roughness = abs(g.w); // (negative: veGBuffer's ownFill)
    s.metallic = a.a;
    vec3 V = normalize(frame.cameraPosition.xyz - s.position);
    vec2 AB = veEnvironmentBRDF(s.roughness, max(dot(s.normal, V), 1e-4));
    vec3 F = mix(vec3(0.04), a.rgb, a.a) * AB.x + AB.y; // (as veAmbientParts mirrors the sky)
    c *= min(pc.intensity, 1.0 / c.a); // (the weight stays at most 1)
    float replaced = veLuminance(F);
    if (a.a > 0.05) replaced = mix(replaced, mirroredShare(s, V), a.a);
    outColor = vec4(c.rgb * F, c.a * replaced);
}
