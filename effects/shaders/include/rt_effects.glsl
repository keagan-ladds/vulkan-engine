// =============================================================================
// rt_effects.glsl - shared by the ray-traced versions of the screen-space
// effects (rt_gi.frag, rt_reflections.frag). Hardware ray tracing only.
//
// Hybrid hit shading: a hit that is on screen and not hidden there takes the
// lit SceneColor at that pixel (it has everything: point lights, fire, the
// material's own shading); anything else is shaded from the hit's material
// with the sun (+ a shadow ray), the ambient and emissive (veRtShadeHit).
// =============================================================================
#ifndef RT_EFFECTS_GLSL
#define RT_EFFECTS_GLSL

#include "ve_raytracing.glsl"

// Light leaving hit `h` back along the ray, clamped to tame fireflies.
// depthTex / colorTex: SceneDepth and the lit SceneColor (bindless indices).
vec3 rtHitRadiance(VeRtHit h, uint depthTex, uint colorTex, float maxLuminance)
{
    if (veRtSeesInside(h)) return vec3(0.0);
    vec3 c;
    vec4 clip = frame.viewProj * vec4(h.position, 1.0);
    vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    bool onScreen = clip.w > frame.cameraPosition.w && all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
    bool reused = false;
    if (onScreen) {
        float d = veSampleLod(depthTex, uv, 0.0).r;
        // Visible there (not behind something): the depth buffer agrees.
        if (d > 0.0 && abs(veLinearDepth(d) - clip.w) < 0.05 * clip.w + 0.1) {
            c = veSampleLod(colorTex, uv, 0.0).rgb;
            reused = true;
        }
    }
    if (!reused) c = veRtShadeHit(h);
    return c * min(1.0, maxLuminance / max(veLuminance(c), 1e-4));
}

#endif
