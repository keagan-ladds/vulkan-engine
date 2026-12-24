#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// Default GrassPass fragment shader: lit as if the normal pointed up (like the
// ground, keeps a field soft instead of noisy), darker at the roots, with
// back-lit translucency from the first directional light.
#include "ve_grass_light.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inTip;
layout(location = 4) in float inShade; // (grass_field.vert: selfShade x density)

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer;
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

void main()
{
    vec3 N = vec3(0.0, 1.0, 0.0);
    VeSurface s = veDefaultSurface(inWorldPos, N, inColor.rgb);
    s.roughness = 0.9;
    s.ao = mix(0.75, 1.0, inTip);
    s.microShadow = veGrassSelfShade(veMaterial(), inShade, inTip, inWorldPos);
    float sunShadow;
    vec3 color = veEvaluateLighting(s, sunShadow);
    if (frame.lightCounts.x > 0u) {
        VeDirectionalLight L = lights.directional[0];
        vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
        float back = pow(clamp(dot(-V, -L.direction.xyz), 0.0, 1.0), 6.0);
        if (back > 0.0) {
            // Reuse the sun shadow veEvaluateLighting already took (same point, normal and depth).
            if (sunShadow < 0.0) {
                float viewDepth = dot(inWorldPos - frame.cameraPosition.xyz, frame.cameraForward.xyz);
                sunShadow = veDirectionalShadow(0u, inWorldPos, N, viewDepth);
            }
            color += L.color.rgb * back * inColor.rgb * inTip * (0.12 * veMaterial().params[9].x * sunShadow * veMicroShadow(s.microShadow, -L.direction.y));
        }
    }
    outColor = vec4(color, 1.0);
    outGBuffer = veGBuffer(N, 0.9);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
