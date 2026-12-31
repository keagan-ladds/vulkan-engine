#version 460
// Ray-traced reflections: what ssr.frag does, with a hardware ray against the
// whole scene instead of marching the depth buffer, so reflections of things
// off screen or hidden behind others are there too (no edge fade, no missing
// undersides). Same output for ssr_apply.frag and the temporal accumulation:
// rgb = what is reflected * weight, a = weight (how far to trust it; how much
// of it the surface mirrors is ssr_apply.frag's to say).
//
// One ray per pixel and frame, its direction importance-sampled from the GGX
// lobe of the surface's roughness (a new sample every frame: the temporal
// accumulator averages them into a glossy reflection). Rays that leave the
// scene keep the material's own sky reflection (weight 0).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "rt_effects.glsl"

layout(push_constant) uniform Push {
    vec4 params;  // x max distance (m), y unused, z unused, w max roughness
    vec4 params2; // x, y unused, z 1 = for DLSS Ray Reconstruction (unrelated noise per pixel), w unused
    uint depthTex;
    uint normalTex;
    uint colorTex;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
layout(location = 1) out float outHitDistance; // metres from the surface to what it reflects; 65504 = the sky, 0 = no ray traced

// GGX distribution of visible normals (Heitz 2018), in the frame (T, B, N).
vec3 sampleGgxVndf(vec3 Ve, float alpha, vec2 u)
{
    vec3 Vh = normalize(vec3(alpha * Ve.x, alpha * Ve.y, Ve.z));
    float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
    vec3 T1 = lensq > 0.0 ? vec3(-Vh.y, Vh.x, 0.0) * inversesqrt(lensq) : vec3(1.0, 0.0, 0.0);
    vec3 T2 = cross(Vh, T1);
    float r = sqrt(u.x);
    float phi = 6.2831853 * u.y;
    float t1 = r * cos(phi);
    float t2 = r * sin(phi);
    float s = 0.5 * (1.0 + Vh.z);
    t2 = (1.0 - s) * sqrt(max(1.0 - t1 * t1, 0.0)) + s * t2;
    vec3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0, 1.0 - t1 * t1 - t2 * t2)) * Vh;
    return normalize(vec3(alpha * Nh.x, alpha * Nh.y, max(0.0, Nh.z)));
}

void main()
{
    outColor = vec4(0.0);
    outHitDistance = 0.0;
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec4 g = veSampleLod(pc.normalTex, inUV, 0.0);
    float roughness = abs(g.w); // (negative: veGBuffer's ownFill)
    if (depth <= 0.0 || roughness <= 0.0 || roughness > pc.params.w) return;

    vec3 P = veWorldFromDepth(inUV, depth);
    vec3 N = normalize(g.xyz);
    vec3 V = normalize(frame.cameraPosition.xyz - P); // towards the eye
    float NdotV = max(dot(N, V), 1e-4);

    // Reflected direction: GGX-sampled half vector (mirror-like below ~0.05).
    vec3 T = normalize(abs(N.y) < 0.99 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    vec2 pixelNoise = pc.params2.z > 0.0 ? vec2(veHash12(gl_FragCoord.xy), veHash12(gl_FragCoord.yx + 71.7))
                                         : vec2(veInterleavedGradientNoise(gl_FragCoord.xy), veBayer4(ivec2(gl_FragCoord.xy)));
    vec2 u = fract(pixelNoise + veFrameNoise2());
    float alpha = roughness * roughness;
    vec3 H = N;
    if (alpha > 0.0025) {
        vec3 Ve = vec3(dot(V, T), dot(V, B), dot(V, N));
        vec3 h = sampleGgxVndf(Ve, alpha, u);
        H = normalize(T * h.x + B * h.y + N * h.z);
    }
    vec3 R = reflect(-V, H);
    if (dot(R, N) <= 0.0) R = reflect(-V, N);

    float pixelDepth = veLinearDepth(depth);
    vec3 origin = P + N * (0.02 + pixelDepth * 0.002);
    VeRtHit h;
    outHitDistance = 65504.0;
    if (!veRtTrace(origin, R, pc.params.x, VE_RT_MASK_VISIBLE, h)) return; // sky: the material's own
    outHitDistance = min(h.t, 65504.0);

    vec3 c = rtHitRadiance(h, pc.depthTex, pc.colorTex, 64.0);
    // Fade out over the upper half of the roughness range (as ssr.frag) and
    // towards the end of the ray.
    float conf = 1.0 - smoothstep(0.5, 1.0, roughness / pc.params.w);
    conf *= 1.0 - smoothstep(0.8, 1.0, h.t / pc.params.x);
    float weight = clamp(conf, 0.0, 1.0);
    outColor = vec4(c * weight, weight);
}
