#version 460
// @ve-ray-tracing (shadow rays: cmake/Shaders.cmake)
// LightVisibilityPass, last step: the ray-traced shadows of the lamps after the
// first four (light_visibility.frag) that can reach each pixel, once per pixel.
// How they are stored: ve_lighting.glsl, VE_LAMP_SLOTS. Drawn only in frames that have such lamps.
#include "ve_visibility_terms.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outLamps;

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    uvec4 lamps = uvec4(0u);
    for (uint s = 0u; s < VE_LAMP_SLOTS; ++s) lamps[s >> 3] |= 4u << (3u * (s & 7u)); // (lit)
    float depth = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.x)], pixel, 0).r;
    uint cluster = depth > 0.0 ? veLightCluster((vec2(pixel) + 0.5) * frame.screenSize.zw, veLinearDepth(depth)) : VE_NO_CLUSTER;
    vec4 g = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.z)], pixel, 0);
    if (depth > 0.0 && g.w > 0.0) {
        vec3 N = normalize(g.xyz);
        bool translucent = g.w > 1.5;
        vec3 P = vePixelWorld(pixel, depth);
        // Lamps too faint to cast a visible shadow here, as in light_visibility.frag, but all of them together:
        // dozens of faint ones add up.
        float spare = 0.008 * veLightAround(N, texelFetch(veTextures[nonuniformEXT(frame.lightVisibility.x)], pixel, 0).r);
        VeLightList list = veLightListOf(cluster);
        uint slot = 0u;
        for (uint k = 0u; k < list.count && slot < VE_LAMP_SLOTS; ++k) {
            uint i = veLightAt(list, k);
            VePointLight L = lights.point[i];
            if (!veTakesLampSlot(L)) continue;
            uint at = slot++;
            float ndl;
            float light = veLampLuminance(L, P, N, translucent, ndl);
            if (light < spare) {
                spare -= light;
                continue;
            }
            if (light <= 0.0) continue;
            // (Light through leaves can be any share: rounded up or down at random, which temporal AA averages.)
            float round_ = min(fract(veInterleavedGradientNoise(gl_FragCoord.xy) + frame.time.z * 0.6180340), 0.99);
            uint quarters = uint(vePointShadow(i, P, translucent && ndl < 0.0 ? -N : N) * 4.0 + round_);
            lamps[at >> 3] = bitfieldInsert(lamps[at >> 3], quarters, int(3u * (at & 7u)), 3);
        }
    }
    outLamps = vec4(lamps.xyz, lamps.w << 12 | cluster);
}
