#version 460
// Ray-traced global illumination (one diffuse bounce) + ambient occlusion:
// what ssgi.frag does, with hardware rays against the whole scene instead of
// marching the depth buffer, so off-screen and hidden geometry bounces light
// and occludes too. Same output, so ssgi_apply.frag and the temporal
// accumulation are shared: rgb = bounce light to add, a = AO multiplier.
//
// A few cosine-distributed rays per pixel (Bayer-rotated, like ssgi.frag, so
// the apply pass's 4x4 average sees all 16 rotations); hits closer than the
// AO radius occlude; every hit's radiance bounces (rt_effects.glsl).
// Each ray also takes a short screen-space march (as ssgi.frag) within the AO
// radius: things the rays can't see (grass, anything RayTracedSurface::None)
// still give contact occlusion where they meet the ground.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "rt_effects.glsl"

layout(push_constant) uniform Push {
    vec4 params; // x AO radius (m), y bounce intensity, z AO strength, w bounce ray length (m)
    uint depthTex;
    uint normalTex;
    uint colorTex;
    uint rays;
    float thickness;     // (ssgi.frag only)
    uint reflectanceTex; // lit_reflectance.frag's result, the size of this pass
    uint raw;            // 1 = for DLSS Ray Reconstruction: unrelated noise per pixel (no 4x4 average follows)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// The first depth-buffer hit along origin + dir * t within tMax (4 steps,
// quadratic, jittered), or -1. Like ssgi.frag's march.
float screenHit(vec3 origin, vec3 dir, float tMax, float jitter, out vec2 hitUV)
{
    hitUV = vec2(0.0);
    vec4 clip0 = frame.viewProj * vec4(origin, 1.0);
    vec4 clipDir = frame.viewProj * vec4(dir, 0.0);
    for (int s = 0; s < 4; ++s) {
        float f = (float(s) + jitter) / 4.0;
        float t = tMax * f * f + 0.05;
        if (t > tMax) break;
        vec4 clip = clip0 + clipDir * t;
        if (clip.w <= frame.cameraPosition.w) break;
        vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        float sd = veSampleLod(pc.depthTex, uv, 0.0).r;
        if (sd <= 0.0) continue; // sky
        float diff = clip.w - veLinearDepth(sd);
        if (diff > 0.02 && diff < tMax) {
            hitUV = uv;
            return t;
        }
    }
    return -1.0;
}

void main()
{
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec4 g = veSampleLod(pc.normalTex, inUV, 0.0);
    if (depth <= 0.0 || g.w <= 0.0) return; // sky, no G-buffer, or a surface with its own fill-light occlusion (veGBuffer)

    vec3 P = veWorldFromDepth(inUV, depth);
    vec3 N = normalize(g.xyz);
    float pixelDepth = veLinearDepth(depth);
    float aoRadius = pc.params.x;
    float rayLength = max(pc.params.w, aoRadius);

    vec3 T = normalize(abs(N.y) < 0.99 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    vec2 pixelNoise = pc.raw != 0u ? vec2(veHash12(gl_FragCoord.xy), veHash12(gl_FragCoord.yx + 71.7))
                                   : vec2(veBayer4(ivec2(gl_FragCoord.xy)), veInterleavedGradientNoise(gl_FragCoord.xy));
    pixelNoise = fract(pixelNoise + veFrameNoise2());
    float rotation = pixelNoise.x;
    float uJitter = pixelNoise.y;

    // Off the surface: the depth buffer's precision, plus the difference
    // between what was rasterised and the (coarser) acceleration structure.
    vec3 origin = P + N * (0.03 + pixelDepth * 0.002);
    vec3 bounce = vec3(0.0);
    float occlusion = 0.0;
    uint rays = max(pc.rays, 1u);
    for (uint i = 0u; i < rays; ++i) {
        float u = (float(i) + uJitter) / float(rays);
        float phi = 6.2831853 * (float(i) * 0.618034 + rotation);
        float sinTheta = sqrt(u);
        vec3 dir = normalize(T * (cos(phi) * sinTheta) + B * (sin(phi) * sinTheta) + N * sqrt(1.0 - u));
        VeRtHit h;
        bool hit = veRtTrace(origin, dir, rayLength, VE_RT_MASK_VISIBLE, veRtRoughCutouts(), h);
        // Closer things the rays don't see (grass), from the depth buffer.
        vec2 sUV;
        float st = screenHit(origin, dir, min(aoRadius, hit ? h.t : aoRadius), uJitter, sUV);
        if (st > 0.0) {
            float f = st / aoRadius;
            occlusion += 1.0 - f * f;
            vec3 c = veSampleLod(pc.colorTex, sUV, 0.0).rgb;
            bounce += c * min(1.0, 4.0 / max(veLuminance(c), 1e-4));
            continue;
        }
        if (!hit) continue;
        float f = h.t / aoRadius;
        if (f < 1.0) occlusion += 1.0 - f * f;
        // Bounce fades out towards the end of the ray (no hard cut-off).
        float fade = 1.0 - smoothstep(0.6, 1.0, h.t / rayLength);
        bounce += rtHitRadiance(h, pc.depthTex, pc.colorTex, 4.0) * fade;
    }
    bounce /= float(rays);
    occlusion /= float(rays);

    bool lit = pc.params.y > 0.0 && max(bounce.r, max(bounce.g, bounce.b)) > 0.0;
    if (!lit && occlusion * pc.params.z <= 0.0) return;

    // As ssgi.frag: the bounce lights the receiving surface by its albedo and
    // the occlusion takes away fill light only, both read off the pixel's own
    // lit colour (the thin G-buffer has neither): lit_reflectance.frag.
    vec4 own = texelFetch(veTextures[nonuniformEXT(pc.reflectanceTex)], ivec2(gl_FragCoord.xy), 0);
    outColor.a = 1.0 - occlusion * pc.params.z * own.a;
    if (lit) outColor.rgb = bounce * own.rgb * pc.params.y;
}
