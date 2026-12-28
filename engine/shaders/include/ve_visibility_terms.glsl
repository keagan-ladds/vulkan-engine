#ifndef VE_VISIBILITY_TERMS_GLSL
#define VE_VISIBILITY_TERMS_GLSL
// LightVisibilityPass's two steps (light_visibility_soft.frag,
// light_visibility.frag): the terms that vary slowly over a surface.
#include "ve_lighting.glsl"

// Pixel `k` (0..3) of the 2x2 that texel `t` of the half-size step stands for.
ivec2 veSoftPixel(ivec2 t, int k) { return min(t * 2 + ivec2(k & 1, k >> 1), ivec2(frame.screenSize.xy) - 1); }

vec3 vePixelWorld(ivec2 pixel, float depth) { return veWorldFromDepth((vec2(pixel) + 0.5) * frame.screenSize.zw, depth); }

// x sky visibility, y the same along the mirrored view ray, z ground bounce
// visibility, at a surface point with the geometric normal N.
vec3 veSoftVisibility(vec3 P, vec3 N)
{
    vec3 result = vec3(1.0);
    VeSurface s = veDefaultSurface(P, N, vec3(1.0));
    float known;
    float open = veOpenAbove(P + N * 0.12 + vec3(0.0, 0.1, 0.0), known);
    result.z = veGroundBounceVisibility(s, 1.0 - open);
    // (Well inside an AmbientProbe's box the sky is replaced: veAmbient.)
    vec3 unused;
    if (veAmbientProbe(P, N, unused) < 1.0) {
        vec3 V = normalize(frame.cameraPosition.xyz - P);
        result.x = veSkyVisibility(P, N, reflect(-V, N), result.y);
    }
    return result;
}
#endif
