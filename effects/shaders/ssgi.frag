#version 460
// @ve-ray-tracing (the receiving surface's albedo is read off its lit colour: veLitReflectance, cmake/Shaders.cmake)
// Screen-space global illumination (one diffuse bounce) + ambient occlusion,
// traced at reduced resolution. A few cosine-distributed rays per pixel are
// marched a short distance through the depth buffer; rays that hit pick up
// that pixel's lit SceneColor as bounce light and count as occlusion.
// Output: rgb = bounce light to add, a = what is left of the pixel once the
// occlusion has taken its share of the fill light (multiplier), for the
// InscatterTransmittance blend (dst = src.rgb + dst * src.a).
// The ray directions follow a 4x4 Bayer pattern; ssgi_apply.frag averages
// exactly 4x4 texels, which always contains all 16 rotations.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_lighting.glsl"

layout(push_constant) uniform Push {
    vec4 params; // x radius (m), y bounce intensity, z AO strength, w steps per ray
    uint depthTex;
    uint normalTex;
    uint colorTex;
    uint rays;
    float thickness; // how thick what the depth buffer shows is taken to be, along its normal (m)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main()
{
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec4 g = veSampleLod(pc.normalTex, inUV, 0.0);
    if (depth <= 0.0 || g.w <= 0.0) return; // sky, no G-buffer, or a surface with its own fill-light occlusion (veGBuffer)

    vec3 P = veWorldFromDepth(inUV, depth);
    vec3 N = normalize(g.xyz);
    float pixelDepth = veLinearDepth(depth);
    float radius = pc.params.x;
    int steps = int(pc.params.w);

    // Tangent frame around N.
    vec3 T = normalize(abs(N.y) < 0.99 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);

    // Both change every frame (golden-ratio sequence) so the temporal
    // accumulator (temporal_accumulate.frag) gathers new samples instead of the same ones.
    float frameOffset = fract(frame.time.z * 0.6180340);
    float rotation = fract(veBayer4(ivec2(gl_FragCoord.xy)) + frameOffset);
    float stepJitter = fract(veInterleavedGradientNoise(gl_FragCoord.xy) + frameOffset * 1.618034);

    vec3 bounce = vec3(0.0);
    float occlusion = 0.0;
    uint rays = max(pc.rays, 1u);
    // Bias the start away from the surface (grows with distance: depth precision).
    vec3 origin = P + N * (0.03 + pixelDepth * 0.002);
    for (uint i = 0u; i < rays; ++i) {
        // Cosine-weighted hemisphere direction (golden-angle spiral, rotated per pixel).
        float u = (float(i) + 0.5) / float(rays);
        float phi = 6.2831853 * (float(i) * 0.618034 + rotation);
        float sinTheta = sqrt(u);
        vec3 dir = normalize(T * (cos(phi) * sinTheta) + B * (sin(phi) * sinTheta) + N * sqrt(1.0 - u));
        // Clip position of origin + dir * t is affine in t: project once per ray.
        vec4 clip0 = frame.viewProj * vec4(origin, 1.0);
        vec4 clipDir = frame.viewProj * vec4(dir, 0.0);

        float tPrev = 0.0;
        for (int s = 0; s < steps; ++s) {
            float f = (float(s) + stepJitter) / float(steps);
            float t = radius * f * f + 0.05;
            float stepLength = t - tPrev;
            tPrev = t;
            vec4 clip = clip0 + clipDir * t;
            if (clip.w <= frame.cameraPosition.w) break;
            vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
            if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
            float sd = veSampleLod(pc.depthTex, uv, 0.0).r;
            if (sd <= 0.0) continue; // sky
            float sceneDepth = veLinearDepth(sd);
            float diff = clip.w - sceneDepth;
            if (diff <= 0.02) continue; // in front of what is drawn there
            // Behind it. The depth buffer says what is nearest the camera at
            // this pixel, not how far back it reaches, so whether the ray met
            // it or passed behind it is a guess: it met it if it is no more
            // than the thing's taken thickness behind the surface, measured
            // along the surface's normal (and never less than the ray gained
            // on the surface over this step: it may have gone in anywhere
            // along it). Measured along the view ray instead, ground seen at
            // a low angle is metres "behind" itself a hand's breadth down.
            // Deeper, the ray passed behind something thin (a railing, a
            // post, a blade of grass) and goes on to what lies beyond.
            vec3 hitP = veWorldFromDepth(uv, sd);
            vec3 hitN = veSampleLod(pc.normalTex, uv, 0.0).xyz;
            bool known = dot(hitN, hitN) > 0.0;
            if (known) {
                hitN = normalize(hitN);
                float behind = dot(hitN, hitP - (origin + dir * t));
                if (behind > max(pc.thickness, abs(dot(hitN, dir)) * stepLength * 1.5)) continue;
            } else if (diff >= radius) {
                continue;
            }
            float falloff = 1.0 - f * f;
            occlusion += falloff;
            // Only light leaving the hit surface towards us bounces: the
            // surface faces back along the ray, and the receiving point lies
            // in front of it. The second is not implied by the first: a ray
            // that rises just behind a sunlit board never met its lit face,
            // and the ground under a deck glowed with the light of the deck's
            // own front edge.
            float facing = 1.0;
            if (known) facing = clamp(dot(hitN, -dir) * 2.0, 0.0, 1.0) * clamp(dot(hitN, P - hitP) / 0.05, 0.0, 1.0);
            // Clamp very bright hits (small emissive objects) to tame fireflies.
            vec3 c = veSampleLod(pc.colorTex, uv, 0.0).rgb;
            c *= min(1.0, 4.0 / max(veLuminance(c), 1e-4));
            bounce += c * facing * falloff;
            break;
        }
    }
    bounce /= float(rays);
    occlusion /= float(rays);
    bool lit = pc.params.y > 0.0 && max(bounce.r, max(bounce.g, bounce.b)) > 0.0;
    if (!lit && occlusion * pc.params.z <= 0.0) return;

    // The bounce lights the receiving surface by its albedo, and the
    // occlusion takes away fill light only: the sun and the lamps have
    // shadows of their own, and a sunlit wall behind a railing is as bright
    // as one in the open. The thin G-buffer holds neither the albedo nor what
    // the pixel's light is made of, so both are read off its own lit colour:
    // a dark surface (rusty steel, wet wood) takes little of the light off
    // sunlit ground, a white wall most of it.
    vec3 own = veSampleLod(pc.colorTex, inUV, 0.0).rgb;
    float ambientShare;
    vec3 reflectance = veLitReflectance(P, N, g.w, own, ambientShare);
    outColor.a = 1.0 - occlusion * pc.params.z * ambientShare;
    if (lit) outColor.rgb = bounce * reflectance * pc.params.y;
}
