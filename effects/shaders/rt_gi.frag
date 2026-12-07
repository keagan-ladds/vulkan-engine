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
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "rt_effects.glsl"

layout(push_constant) uniform Push {
    vec4 params; // x AO radius (m), y bounce intensity, z AO strength, w bounce ray length (m)
    uint depthTex;
    uint normalTex;
    uint colorTex;
    uint rays;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main()
{
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec4 g = veSampleLod(pc.normalTex, inUV, 0.0);
    if (depth <= 0.0 || g.w <= 0.0) return;

    vec3 P = veWorldFromDepth(inUV, depth);
    vec3 N = normalize(g.xyz);
    float pixelDepth = veLinearDepth(depth);
    float aoRadius = pc.params.x;
    float rayLength = max(pc.params.w, aoRadius);

    vec3 T = normalize(abs(N.y) < 0.99 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    float frameOffset = fract(frame.time.z * 0.6180340);
    float rotation = fract(veBayer4(ivec2(gl_FragCoord.xy)) + frameOffset);
    float uJitter = fract(veInterleavedGradientNoise(gl_FragCoord.xy) + frameOffset * 1.618034);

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
        if (!veRtTrace(origin, dir, rayLength, VE_RT_MASK_VISIBLE, h)) continue;
        float f = h.t / aoRadius;
        if (f < 1.0) occlusion += 1.0 - f * f;
        // Bounce fades out towards the end of the ray (no hard cut-off).
        float fade = 1.0 - smoothstep(0.6, 1.0, h.t / rayLength);
        bounce += rtHitRadiance(h, pc.depthTex, pc.colorTex, 4.0) * fade;
    }
    bounce /= float(rays);
    occlusion /= float(rays);

    // As ssgi.frag: no albedo in the thin G-buffer, so the bounce is tinted
    // by the receiving surface's own colour (its chroma).
    vec3 own = veSampleLod(pc.colorTex, inUV, 0.0).rgb;
    vec3 tint = own / max(max(own.r, max(own.g, own.b)), 1e-4) * 0.6;
    outColor = vec4(bounce * tint * pc.params.y, 1.0 - occlusion * pc.params.z);
}
