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
layout(location = 3) out vec4 outLamps;  // the first four lamps that cast shadows

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    outSun = vec2(1.0);
    outSky = vec4(1.0);
    outLamps = vec4(1.0);
    float depth = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.x)], pixel, 0).r;
    outDepth = depth;
    // The pre-pass's normal: w = 1, or 2 for a surface that light passes through.
    vec4 g = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.z)], pixel, 0);
    bool surface = depth > 0.0 && g.w > 0.0;
    vec3 N = surface ? normalize(g.xyz) : vec3(0.0, 1.0, 0.0);
    bool translucent = g.w > 1.5;
    vec3 P = vePixelWorld(pixel, max(depth, 1e-6));
    float viewDepth = dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz);

    for (uint i = 0u; i < min(frame.lightCounts.x, 2u); ++i) {
        float ndl = dot(N, -lights.directional[i].direction.xyz);
        // Turned well away (a normal map tilts a surface less than this): the light doesn't reach it.
        bool reached = surface && (translucent || ndl >= -0.35);
        // A leaf's back is offset towards the light, as veTranslucentLighting does.
        vec3 facing = translucent && ndl < 0.0 ? -N : N;
#ifdef VE_RAY_TRACING
        // As veDirectionalShadow, with rays shared in each 2x2 block: so every pixel gets here.
        if (frame.rayTracing.z > 0.5 && lights.directional[i].shadow.x >= 0) {
            float raster = reached ? veCascadedShadow(i, P, facing, viewDepth) * (i == 0u ? veSunFilter(P) : 1.0) : 1.0;
            outSun[i] = raster * veRtDirectionalShadowShared(i, P, facing, viewDepth, reached && raster > 0.0);
            continue;
        }
#endif
        if (reached) outSun[i] = veDirectionalShadow(i, P, facing, viewDepth);
    }
    if (!surface) return;

    // The first four lamps that cast shadows (others that are ray traced: light_visibility_lamps.frag).
    // One whose light is lost in what the surface has anyway casts no shadow.
    float around = veLightAround(N, outSun[0]);
    for (uint k = 0u; k < frame.lampVisibility.z; ++k) {
        uint i = (frame.lampVisibility.y >> (8u * k)) & 0xFFu;
        float ndl;
        float light = veLampLuminance(lights.point[i], P, N, translucent, ndl);
        if (light <= 0.0 || light < around * 0.008) continue;
        outLamps[k] = vePointShadow(i, P, translucent && ndl < 0.0 ? -N : N);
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
