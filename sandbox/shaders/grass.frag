#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (lit once per pixel, with the shadows of light_visibility.frag)
#include "ve_grass_light.glsl"
#include "vfx.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inTip;
layout(location = 4) in float inShade; // (grass_field.vert: GrassDesc::selfShade x the field's density at the clump)

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer; // thin G-buffer (see ve.glsl)
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

void main()
{
    // Grass is lit as if its normal pointed up (like the ground it grows
    // from); this keeps a field of blades soft instead of noisy.
    VeSurface s = veDefaultSurface(inWorldPos, vec3(0.0, 1.0, 0.0), inColor.rgb * mix(1.0, 0.65, VFX_WEATHER.x));
    s.roughness = 0.9;
    s.ao = mix(0.75, 1.0, inTip);
    // Beyond the field's shadows its clumps stand in each other's shade (GrassDesc::selfShade): the sun's light below takes it too.
    s.microShadow = veGrassSelfShade(veMaterial(), inShade, inTip, inWorldPos);
    float sunShadow; // (< 0: the sun is below the ground's horizon)
    vec3 color = veEvaluateLighting(s, sunShadow);

    // Blades stand upright: a low sun that barely lights the ground (the "up"
    // normal above) catches them side on. Averaged over the ways blades face,
    // that is about a third of the sun's light, by how level it shines.
    float shadow = max(sunShadow, 0.0) * veMicroShadow(s.microShadow, max(VFX_SUN.y, 0.0));
    color += VFX_SUN_COLOR.rgb * inColor.rgb * (0.3 * length(VFX_SUN.xz) * shadow) * mix(0.55, 1.0, inTip);

    // Back-lit translucency: blades glow when the low sun is behind them.
    vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
    float back = pow(clamp(dot(-V, VFX_SUN.xyz), 0.0, 1.0), 6.0);
    color += VFX_SUN_COLOR.rgb * back * inColor.rgb * inTip * 0.12 * veMaterial().params[9].x * shadow;
    outColor = vec4(color, 1.0);
    outGBuffer = veGBuffer(vec3(0.0, 1.0, 0.0), 0.9);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
