#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// Standard PBR material. Parameter layout: see ve::StandardMaterial.
#include "ve_lighting.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in vec4 inColor;
layout(location = 5) flat in float inLodFade;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer; // thin G-buffer (see ve.glsl)
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

void main()
{
    // Position derivatives for decal texture LODs: here, before any discard.
    vec3 dPdx = dFdx(inWorldPos), dPdy = dFdy(inWorldPos);
    veLodDither(inLodFade);
    VeMaterial m = veMaterial();
    vec2 uv = inUV * m.params[3].xy;

    vec4 base = m.params[0] * veSampleOr(m.textures[0], uv, vec4(1.0));
    base *= mix(vec4(1.0), inColor, m.params[3].z); // vertex colour
    float cutoff = m.params[1].w;
#ifndef VE_PERF_NO_DISCARD // perf experiment (docs/12-perf-tests.md): no discard in the shader at all
    if (cutoff > 0.0 && base.a < cutoff) discard;
#endif

    vec3 N = normalize(inNormal);
    if (!gl_FrontFacing) N = -N; // double-sided materials light their back side correctly
    vec3 Ng = N;                 // geometric normal (decals are oriented on it)
    if (m.textures[1] != VE_INVALID) {
        vec3 tn = veUnpackNormal(veSample(m.textures[1], uv));
        tn.xy *= m.params[1].z;
        vec3 T = normalize(inTangent.xyz - N * dot(N, inTangent.xyz));
        vec3 B = cross(N, T) * inTangent.w;
        N = normalize(mat3(T, B, N) * tn);
    }

    float roughness = m.params[1].x;
    float metallic = m.params[1].y;
    if (m.textures[2] != VE_INVALID) {
        vec4 mr = veSample(m.textures[2], uv);
        roughness *= mr.g; // glTF: G = roughness, B = metallic
        metallic *= mr.b;
    }

    VeSurface s;
    s.position = inWorldPos;
    s.normal = N;
    s.albedo = base.rgb;
    s.roughness = roughness;
    s.metallic = metallic;
    s.ao = m.textures[4] != VE_INVALID ? veSample(m.textures[4], uv).r : 1.0;
    s.emissive = m.params[2].rgb * m.params[2].w * veSampleOr(m.textures[3], uv, vec4(1.0)).rgb;
    // Decals (bullet holes, puddles, cracks): params[3].w = the layers not received.
    veApplyDecals(s, Ng, dPdx, dPdy, ~floatBitsToUint(m.params[3].w));

    // Translucency (params[11], textures[15]): after the decals, which change the albedo.
#ifndef VE_PERF_NO_TRANSLUCENCY // perf experiment (docs/12-perf-tests.md): code compiled out
    vec3 transmittance = veStandardTranslucency(m, uv, s);
#else
    vec3 transmittance = vec3(0.0);
#endif
    vec3 color = veEvaluateLighting(s);
    if (transmittance != vec3(0.0)) color += veTranslucentLighting(s, transmittance);

    outColor = vec4(color, base.a);
    outGBuffer = veGBuffer(s.normal, s.roughness);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
