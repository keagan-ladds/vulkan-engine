#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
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

// Parallax occlusion (params[12].z depth in metres, textures[14] height): the
// texture coordinates move to where the view ray meets the height field, and
// jump between neighbouring pixels at its steps, so the material's textures
// are then sampled with the surface's own derivatives instead of the hardware's.
bool gParallax = false;
vec2 gUvDx, gUvDy;

vec4 stdSample(uint index, vec2 uv)
{
    if (gParallax) {
        float bias = exp2(frame.jitter.z); // (veSample's LOD bias: sharper while upscaling)
        return veSampleGrad(index, uv, gUvDx * bias, gUvDy * bias);
    }
    return veSample(index, uv);
}
vec4 stdSampleOr(uint index, vec2 uv, vec4 fallback) { return index != VE_INVALID ? stdSample(index, uv) : fallback; }

void main()
{
    // Position and texture coordinate derivatives (decal texture LODs,
    // parallax): here, before any discard.
    vec3 dPdx = dFdx(inWorldPos), dPdy = dFdy(inWorldPos);
    VeMaterial m = veMaterial();
    vec2 uv = inUV * m.params[3].xy;
    gUvDx = dFdx(uv);
    gUvDy = dFdy(uv);
    veLodDither(inLodFade);

    vec3 Ng = dot(inNormal, inNormal) > 1e-12 ? normalize(inNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) Ng = -Ng;
    float parallaxDepth = m.params[12].z;
    // (not in a probe's capture, and not where the relief is under a pixel deep)
    float parallaxDetail = parallaxDepth > 0.0 && !veIsCapture() ? veParallaxDetail(inWorldPos, parallaxDepth) : 0.0;
    parallaxDepth *= parallaxDetail;
    vec3 gu, gv;
    VeParallaxHit hit;
    if (parallaxDepth > 0.0 && m.textures[14] != VE_INVALID && veParallaxGradients(dPdx, dPdy, gUvDx, gUvDy, Ng, gu, gv)) {
        hit = veParallax(m.textures[14], uv, gu, gv, Ng, normalize(frame.cameraPosition.xyz - inWorldPos), parallaxDepth, gUvDx, gUvDy);
        uv = hit.uv;
        gParallax = true;
    }

    vec4 base = m.params[0] * stdSampleOr(m.textures[0], uv, vec4(1.0));
    // Vertex colour: tints the base colour. Its alpha is opacity, or, with
    // vertex occlusion (params[12].y), how much fill light reaches the vertex.
    float vertexOcclusion = m.params[12].y;
    vec4 tint = mix(vec4(1.0), inColor, m.params[3].z);
    if (vertexOcclusion > 0.0) tint.a = 1.0;
    base *= tint;
    float cutoff = m.params[1].w;
#ifndef VE_PERF_NO_DISCARD // perf experiment (docs/18-perf-tests.md): no discard in the shader at all
    if (cutoff > 0.0 && base.a < cutoff) discard;
#endif

    // (A scan thinned to a few triangles can carry a zero normal or a tangent
    // along its normal: normalizing those gives NaN, which TAA then spreads.)
    // Ng: the geometric normal, flipped on back faces (double-sided materials
    // light their back side correctly); decals are oriented on it.
    vec3 N = Ng;
    if (m.textures[1] != VE_INVALID) {
        vec3 tn = veUnpackNormal(stdSample(m.textures[1], uv));
        tn.xy *= m.params[1].z;
        vec3 T = inTangent.xyz - N * dot(N, inTangent.xyz);
        T = dot(T, T) > 1e-10 ? normalize(T) : normalize(cross(N, abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
        vec3 B = cross(N, T) * inTangent.w;
        N = normalize(mat3(T, B, N) * tn);
    } else if (gParallax) {
        N = veParallaxNormal(m.textures[14], uv, gu, gv, Ng, parallaxDepth, gUvDx, gUvDy); // the relief's own slopes
    }
    // The relief shades itself from the sun (params[12].w: how much).
    if (gParallax && m.params[12].w > 0.0 && frame.lightCounts.x > 0u)
        veSun0SelfShadow = mix(1.0, veParallaxShadow(m.textures[14], hit, gu, gv, Ng, -lights.directional[0].direction.xyz,
                                                     parallaxDepth, gUvDx, gUvDy), m.params[12].w * parallaxDetail);

    float roughness = m.params[1].x;
    float metallic = m.params[1].y;
    if (m.textures[2] != VE_INVALID) {
        vec4 mr = stdSample(m.textures[2], uv);
        roughness *= mr.g; // glTF: G = roughness, B = metallic
        metallic *= mr.b;
    }

    // Iridescence (params[15]: x strength, y film thickness in nm): interference
    // colours the metal's reflection by the angle it is seen at.
    if (m.params[15].x > 0.0) {
        float seen = abs(dot(N, normalize(frame.cameraPosition.xyz - inWorldPos)));
        base.rgb *= mix(vec3(1.0), veThinFilm(seen, m.params[15].y), m.params[15].x * metallic);
    }

    VeSurface s;
    s.position = inWorldPos;
    s.normal = N;
    s.albedo = base.rgb;
    s.roughness = roughness;
    s.metallic = metallic;
    s.ao = m.textures[4] != VE_INVALID ? stdSample(m.textures[4], uv).r : 1.0;
    if (vertexOcclusion > 0.0) s.ao *= mix(1.0, inColor.a, vertexOcclusion);
    s.microShadow = 0.0;
    s.emissive = m.params[2].rgb * m.params[2].w * stdSampleOr(m.textures[3], uv, vec4(1.0)).rgb;
    // Decals (bullet holes, puddles, cracks): params[3].w = the layers not received.
    veApplyDecals(s, Ng, dPdx, dPdy, ~floatBitsToUint(m.params[3].w));

    // Glass (params[12].x, blended materials): alpha is how opaque the sheet's
    // body is. It thins the diffuse light and what shows through; the
    // reflection stays whole. Written for the blend src*a + dst*(1-a):
    // a = everything the sheet keeps from the background, colour = light / a.
    float alpha = base.a;
    if (m.params[12].x > 0.5) {
        vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
        float f0 = mix(0.04, max(s.albedo.r, max(s.albedo.g, s.albedo.b)), s.metallic);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - clamp(dot(s.normal, V), 0.0, 1.0), 5.0);
        // The sheet's far face reflects too, seen through the body twice.
        float through = (1.0 - base.a) * (1.0 - base.a);
        float faces = 1.0 + through * (1.0 - fresnel) / (1.0 + fresnel);
        // (Never 0, which the divisions below could not take: a clear sheet of
        // black metal seen straight on mirrors nothing.)
        alpha = max(1.0 - (1.0 - base.a) * (1.0 - min(fresnel * faces, 1.0)), 1e-3);
        veDiffuseWeight = base.a / alpha;
        veSpecularWeight = faces / alpha;
        s.emissive /= alpha;
    }

    // Translucency (params[11], textures[15]): after the decals, which change the albedo.
#ifndef VE_PERF_NO_TRANSLUCENCY // perf experiment (docs/18-perf-tests.md): code compiled out
    vec3 transmittance = veStandardTranslucency(m, uv, s);
#else
    vec3 transmittance = vec3(0.0);
#endif
    // Retro-reflection (params[13]: x gain, y lobe width in degrees, z rainbow, w mask tiling;
    // textures[13]: R strength, G hue offset per prism cell).
    if (m.params[13].x > 0.0) {
        veRetroGain = m.params[13].x;
        veRetroSpread = 1.0 - cos(radians(max(m.params[13].y, 0.05)));
        veRetroRainbow = m.params[13].z;
        if (m.textures[13] != VE_INVALID) {
            vec2 mask = veSample(m.textures[13], uv * (m.params[13].w > 0.0 ? m.params[13].w : 1.0)).rg;
            veRetroGain *= mask.r;
            veRetroPhase = mask.g;
        }
    }
    vec3 color = veEvaluateLighting(s);
    if (transmittance != vec3(0.0) && !veIsCapture()) color += veTranslucentLighting(s, transmittance) * veDiffuseWeight;
    // (The sun's glint in clear glass, divided by a small alpha, would leave the 16-bit float range.)
    if (alpha != base.a) color = min(color, vec3(60000.0));

    outColor = veIsCapture() ? veCaptureColor(s.emissive, inWorldPos) : vec4(color, alpha);
    // (Baked occlusion: the screen-space fill light passes keep off.)
    outGBuffer = veGBuffer(s.normal, s.roughness, vertexOcclusion > 0.0);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
