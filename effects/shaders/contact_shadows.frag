#version 460
// @ve-ray-tracing (the sun's shadow includes its shadow ray where shadows are ray traced: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
// Sun contact shadows from the depth buffer (vfx::ContactShadowsPass): the
// small shadows the cascades can't hold. Every sunlit pixel looks a short way
// towards the sun through SceneDepth; where something drawn stands in the
// way, the pixel loses the sun's share of its light. A pebble, a grass tuft's
// foot, a post where it meets the ground: casters under a couple of shadow
// texels, and the gap the shadow bias leaves at every contact.
//
// Output for BlendMode::Multiply: what is left of the pixel's light. The
// forward pass has already lit the pixel, and the thin G-buffer has no albedo,
// so the share is worked out from the lighting itself: a white surface with
// the pixel's normal and roughness, lit by everything, against the same
// without the sun. For a diffuse surface the albedo cancels out.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_lighting.glsl"

layout(push_constant) uniform Push {
    vec4 params; // x reach towards the sun (m), y thickness taken for what is hit (m), z strength (0..1), w steps
    vec4 fade;   // x, y: distance from the camera where the shadows start to fade and where they are gone (m)
    uint depthTex;
    uint normalTex;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main()
{
    outColor = vec4(1.0);
    if (frame.lightCounts.x == 0u || pc.params.z <= 0.0) return;
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec4 g = veSampleLod(pc.normalTex, inUV, 0.0);
    if (depth <= 0.0 || g.w == 0.0) return; // sky, or a shader that writes no G-buffer

    VeDirectionalLight L = lights.directional[0];
    vec3 l = -L.direction.xyz;
    vec3 N = normalize(g.xyz);
    if (dot(N, l) <= 0.0) return; // turned away: it has no sunlight to lose

    vec3 P = veWorldFromDepth(inUV, depth);
    float viewDepth = dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz);
    float fade = 1.0 - smoothstep(pc.fade.x, pc.fade.y, viewDepth);
    if (fade <= 0.0) return;
    if (!veVisibilityAt(inUV, depth)) discard; // (the other program's pixel)
#ifdef VE_LIGHT_VISIBILITY
    if (veDirectionalShadow(0u, P, N, viewDepth) <= 0.0) return; // no sunlight to lose: don't march
#endif

    // The march. Clip position is affine in t: project the ray once.
    // Samples crowd towards the surface (quadratic), where small things
    // stand, but never closer together than a pixel is wide there. The offset
    // changes per pixel and frame, so temporal AA turns the steps into a
    // smooth edge.
    int steps = max(int(pc.params.w), 1);
    float pixel = viewDepth * 2.0 / (abs(frame.proj[1][1]) * frame.screenSize.y); // a pixel's width at this depth (m)
    float jitter = fract(veInterleavedGradientNoise(gl_FragCoord.xy) + fract(frame.time.z * 0.6180340));
    vec4 clip0 = frame.viewProj * vec4(P, 1.0);
    vec4 clipDir = frame.viewProj * vec4(l, 0.0);
    // The depth buffer is exact on a flat surface (depth is linear across the
    // screen there, and the lookup interpolates), so the bias only has to
    // cover rounding: a pebble a centimetre high still counts.
    float bias = 0.002 + 0.0002 * viewDepth;
    float thickness = pc.params.y + 2.0 * pixel;
    float hits = 0.0;
    for (int s = 0; s < steps; ++s) {
        float f = (float(s) + jitter) / float(steps);
        float t = pc.params.x * f * f + pixel * (float(s) + 0.5 + jitter);
        vec4 clip = clip0 + clipDir * t;
        if (clip.w <= frame.cameraPosition.w) break;
        vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        float sd = veSampleLod(pc.depthTex, uv, 0.0).r;
        if (sd * clip.w <= clip.z) continue; // nothing drawn in front of the ray here (reversed Z: larger = nearer)
        // Something is: it shadows the pixel if the ray passes just behind
        // its surface. Further behind, it is something else in the foreground
        // (a grass blade 20 cm nearer the camera is not in the ray's way).
        float behind = clip.w - veLinearDepth(sd);
        if (behind > bias && behind < thickness) {
            // Fading out where the reach ends and towards the far side of the thickness: no hard edges.
            hits += (1.0 - smoothstep(0.75, 1.0, f)) * (1.0 - smoothstep(0.5, 1.0, behind / thickness));
            if (hits >= 2.0) break;
        }
    }
    if (hits <= 0.0) return;
    // A solid thing is met by two lookups or more; a single blade of grass
    // by one, and takes half the sun.
    float hit = min(hits * 0.5, 1.0);

    // The sun's share of the pixel's light.
    VeSurface s = veDefaultSurface(P, N, vec3(1.0));
    s.roughness = abs(g.w); // (negative: veGBuffer's ownFill)
    float sunShadow;
    vec3 total = veEvaluateLighting(s, sunShadow);
    if (sunShadow <= 0.0) return; // already in the cascades' (or a ray's) shadow
    vec3 V = normalize(frame.cameraPosition.xyz - P);
    vec3 sun = veBRDF(s, V, l, L.color.rgb * sunShadow);
    float k = hit * fade * pc.params.z;
    outColor = vec4(clamp((total - sun * k) / max(total, vec3(1e-6)), 0.0, 1.0), 1.0);
}
