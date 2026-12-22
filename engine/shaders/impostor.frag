#version 460
// @ve-ray-tracing (also built with ray-traced shadows: cmake/Shaders.cmake)
#include "ve_lighting.glsl"
#include "ve_impostor.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inObjPos;
layout(location = 2) flat in vec3 inObjCamera;
layout(location = 3) flat in mat3 inRotation;
layout(location = 6) flat in vec4 inTint;
layout(location = 7) flat in float inLodFade;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer; // thin G-buffer (see ve.glsl)
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

void main()
{
    VeMaterial m = veMaterial();
    vec3 centre = m.params[0].xyz;
    float radius = m.params[0].w;
    float N = m.params[1].x;

    // Which frames see the object from (about) our direction?
    vec3 v = inObjCamera - centre;
    v.y = max(v.y, 0.0);
    v = length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
    ivec2 f[3];
    vec3 w;
    veImpostorFrames(v, N, f[0], f[1], f[2], w);

    // Blend the three frames, each sampled where our view ray crosses its plane.
    // The normal atlas holds values scaled by coverage (impostor_bake.frag):
    // summed with the same weights, dividing by the summed coverage undoes it.
    vec3 dir = normalize(inObjPos - inObjCamera);
    vec4 albedo = vec4(0.0);
    vec3 normal = vec3(0.0);
    vec2 roughTrans = vec2(0.0);
    for (int k = 0; k < 3; ++k) {
        bool inside;
        vec2 frameUV;
        vec2 uv = veImpostorFrameUV(f[k], N, inObjCamera, dir, centre, radius, inside, frameUV);
        // Explicit gradients, taken here in uniform control flow: implicit
        // ones are undefined inside the `inside` branch, and the atlas uv
        // jumps at frame borders (which picked blurry mips there).
        vec2 dx = dFdx(frameUV) / N, dy = dFdy(frameUV) / N;
        if (!inside) continue;
        vec4 a = veSampleGrad(m.textures[0], uv, dx, dy);
        if (a.a <= 0.0) continue; // contributes nothing below
        // Weight by alpha (premultiplied) so empty texels don't bleed their
        // background colour into the blend.
        albedo += vec4(a.rgb * a.a, a.a) * w[k];
        vec4 nt = veSampleGrad(m.textures[1], uv, dx, dy);
        vec3 fd, fr, fu;
        veImpostorFrameBasis(f[k], N, fd, fr, fu);
        normal += veImpostorNormal(nt, a.a, fd, fr, fu) * (w[k] * a.a);
        roughTrans += nt.ba * w[k];
    }
    // Dither (LOD crossfade) after the texture lookups, so no lane has left
    // the quad before the gradients were taken.
    veLodDither(inLodFade);
    if (albedo.a < m.params[1].y) discard;
    vec3 rgb = albedo.rgb / max(albedo.a, 1e-4);
    roughTrans = clamp(roughTrans / max(albedo.a, 1e-4), 0.0, 1.0);
    if (inTint.w > 0.0) rgb *= inTint.rgb; // same per-instance tint as standard.vert

    VeSurface s = veDefaultSurface(inWorldPos, normalize(inRotation * normalize(normal + vec3(0, 1e-4, 0))), rgb);
    s.roughness = roughTrans.x;
    // Translucency (leaves): as veStandardTranslucency, with the impostor's colour (params[2].rgb).
    vec3 transmittance = vec3(0.0);
    if (roughTrans.y > 0.0 && (frame.lightCounts.w & 4u) == 0u) {
        transmittance = s.albedo * m.params[2].rgb * roughTrans.y;
        s.albedo *= 1.0 - roughTrans.y;
    }
    vec3 color = veEvaluateLighting(s);
    if (transmittance != vec3(0.0) && !veIsCapture()) color += veTranslucentLighting(s, transmittance);
    outColor = veIsCapture() ? veCaptureColor(vec3(0.0), inWorldPos) : vec4(color, 1.0);
    outGBuffer = veGBuffer(s.normal, s.roughness);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
