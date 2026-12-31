#version 460
// @ve-ray-tracing (also built with ray-traced shadows: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
#include "ve_lighting.glsl"
#include "ve_impostor_surface.glsl"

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
    vec4 albedo;
    vec3 normal;
    vec2 roughTrans;
    veImpostorSurface(m, inObjPos, inObjCamera, albedo, normal, roughTrans);
    // Dither (LOD crossfade) after the texture lookups, so no lane has left
    // the quad before the gradients were taken.
    veLodDither(inLodFade);
    if (albedo.a < m.params[1].y) discard;
    vec3 rgb = albedo.rgb / max(albedo.a, 1e-4);
    roughTrans = clamp(roughTrans / max(albedo.a, 1e-4), 0.0, 1.0);
    if (inTint.w > 0.0) rgb *= inTint.rgb; // same per-instance tint as standard.vert

    VeSurface s = veDefaultSurface(inWorldPos, veImpostorWorldNormal(inRotation, normal), rgb);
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
