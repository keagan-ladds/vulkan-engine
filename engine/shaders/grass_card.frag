#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
// GrassPass fragment shader for alpha-clipped grass cards: texture (textures[2])
// x clump colour, discard below the alpha cutoff (params[5].y). Lit like
// grass_field.frag (normal up, back-lit translucency).
#include "ve_grass_light.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inTip;
layout(location = 3) in vec2 inUV;
layout(location = 4) in float inShade; // (grass_field.vert: selfShade x density)

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer;
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

void main()
{
    VeMaterial m = veMaterial();
    vec4 tex = veSampleOr(m.textures[2], inUV, vec4(1.0));
    // Sharpen alpha with distance-independent derivatives so thin blades
    // survive minification instead of fading out in the mip chain.
    float alpha = (tex.a - m.params[5].y) / max(fwidth(tex.a), 1e-4) + 0.5;
    if (alpha < 0.5) discard;

    vec3 N = vec3(0.0, 1.0, 0.0);
    VeSurface s = veDefaultSurface(inWorldPos, N, tex.rgb * inColor.rgb);
    s.roughness = 0.9;
    s.ao = mix(0.7, 1.0, inTip);
    s.microShadow = veGrassSelfShade(m, inShade, inTip, inWorldPos);
    float sunShadow;
    vec3 color = veEvaluateLighting(s, sunShadow);
    // A mesh without a picture is blades of real geometry: near by, their own sides (a card's plane says nothing about the blades on it).
    vec3 face = normalize(cross(dFdx(inWorldPos), dFdy(inWorldPos)) + vec3(0.0, 1e-12, 0.0));
    float known = m.textures[2] == VE_INVALID ? 0.75 * (1.0 - smoothstep(6.0, 25.0, distance(inWorldPos, frame.cameraPosition.xyz))) : 0.0;
    color += veGrassSun(m, s, face, known, inTip, inShade, sunShadow);
    color += veGroundGlow(inWorldPos.xz, veGroundAreas(inWorldPos.xz)) * (1.0 - inTip);
    outColor = vec4(color, 1.0);
    outGBuffer = veGBuffer(N, 0.9);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
