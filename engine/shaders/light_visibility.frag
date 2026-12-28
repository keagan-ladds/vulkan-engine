#version 460
// @ve-ray-tracing (shadow rays where shadows are ray traced: cmake/Shaders.cmake)
// LightVisibilityPass: how much of the sun, the lamps, the sky and the sunlit
// ground's bounce reaches each visible surface, once per pixel, over the depth and the
// geometric normals of the depth pre-pass. The `.lv` variants of the material
// shaders and of the passes that light a pixel again (SSGI, contact shadows)
// read these in place of working them out (ve_lighting.glsl, VE_LIGHT_VISIBILITY).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_visibility_terms.glsl"

layout(push_constant) uniform Push {
    uint softTex; // light_visibility_soft.frag's result (half size)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec2 outSun;    // directional lights 0 and 1
layout(location = 1) out vec4 outSky;    // x sky visibility, y the same along the mirrored view ray, z ground bounce visibility
layout(location = 2) out float outDepth; // the depth these belong to
layout(location = 3) out vec4 outLamps;  // point lights 0 to 3

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    outSun = vec2(1.0);
    outSky = vec4(1.0);
    outLamps = vec4(1.0);
    float depth = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.x)], pixel, 0).r;
    outDepth = depth;
    if (depth <= 0.0) return;
    // The pre-pass's normal: w = 1, or 2 for a surface that light passes through.
    vec4 g = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.z)], pixel, 0);
    if (g.w <= 0.0) return;
    vec3 N = normalize(g.xyz);
    bool translucent = g.w > 1.5;
    vec3 P = vePixelWorld(pixel, depth);
    float viewDepth = dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz);

    for (uint i = 0u; i < min(frame.lightCounts.x, 2u); ++i) {
        float ndl = dot(N, -lights.directional[i].direction.xyz);
        // Turned well away (a normal map tilts a surface less than this): the light doesn't reach it.
        if (!translucent && ndl < -0.35) continue;
        // A leaf's back is offset towards the light, as veTranslucentLighting does.
        outSun[i] = veDirectionalShadow(i, P, translucent && ndl < 0.0 ? -N : N, viewDepth);
    }

    // The lamps (the first four; the others are looked up where they are lit).
    // One whose light is lost in what the surface has anyway casts no shadow.
    float around = veLuminance(mix(frame.ambientGround.rgb, frame.ambientSky.rgb, N.y * 0.5 + 0.5) * (1.0 - 0.9 * frame.skyVisibility.x));
    if (frame.lightCounts.x > 0u)
        around += veLuminance(lights.directional[0].color.rgb) * max(dot(N, -lights.directional[0].direction.xyz), 0.0) * outSun[0] / VE_PI;
    for (uint i = 0u; i < min(frame.lightCounts.y, 4u); ++i) {
        VePointLight L = lights.point[i];
        vec3 toLight = L.positionRange.xyz - P;
        float dist = length(toLight);
        if (dist >= L.positionRange.w) continue;
        vec3 l = toLight / dist;
        float ndl = dot(N, l);
        if (!translucent && ndl < -0.35) continue;
        vec3 light = L.color.rgb * veSpotColor(L, l) * vePointAttenuation(dist, L.positionRange.w);
        if (veLuminance(light) / VE_PI * (translucent ? 1.0 : min(ndl + 0.35, 1.0)) < around * 0.008) continue;
        outLamps[i] = vePointShadow(i, P, translucent && ndl < 0.0 ? -N : N);
    }

    // The soft terms: from the four half-size texels around, those on the same
    // surface (near its plane, facing the same way) or else the closest to it.
    ivec2 size = textureSize(veTextures[nonuniformEXT(pc.softTex)], 0);
    vec2 at = (vec2(pixel) - 0.5) * 0.5; // (texel t's 2x2 is centred on pixel 2t + 0.5)
    ivec2 base = ivec2(floor(at));
    vec2 f = at - vec2(base);
    float tolerance = 0.03 + 0.004 * viewDepth;
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        ivec2 t = clamp(base + o, ivec2(0), size - 1);
        vec4 soft = texelFetch(veTextures[nonuniformEXT(pc.softTex)], t, 0);
        ivec2 q = veSoftPixel(t, int(soft.w * 3.0 + 0.5));
        float d = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.x)], q, 0).r;
        if (d <= 0.0) continue;
        vec4 there = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.z)], q, 0);
        vec3 away = vePixelWorld(q, d) - P;
        vec2 near = mix(1.0 - f, f, vec2(o)) + 0.05;
        float same = smoothstep(0.8, 0.95, dot(normalize(there.xyz + vec3(0.0, 1e-9, 0.0)), N))
                   * clamp(2.0 - 2.0 * abs(dot(away, N)) / tolerance, 0.0, 1.0);
        float w = near.x * near.y * (same + 1e-3 / (1.0 + dot(away, away) / (tolerance * tolerance)));
        sum += soft.xyz * w;
        weight += w;
    }
    if (weight > 0.0) outSky.xyz = sum / weight;
}
