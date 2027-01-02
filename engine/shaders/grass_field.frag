#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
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
    // The ribbon's own side: seen near by; further off blades are finer than a pixel and the mean of them is steadier.
    vec3 face = normalize(cross(dFdx(inWorldPos), dFdy(inWorldPos)) + vec3(0.0, 1e-12, 0.0));
    float known = 0.75 * (1.0 - smoothstep(6.0, 25.0, distance(inWorldPos, frame.cameraPosition.xyz)));
    color += veGrassSun(veMaterial(), s, face, known, inTip, inShade, sunShadow);
    color += veGroundGlow(inWorldPos.xz, veGroundAreas(inWorldPos.xz)) * (1.0 - inTip);
    outColor = vec4(color, 1.0);
    outGBuffer = veGBuffer(N, 0.9);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
