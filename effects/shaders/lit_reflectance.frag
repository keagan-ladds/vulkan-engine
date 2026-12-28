#version 460
// @ve-ray-tracing (the white surface is shadowed as the forward pass shadowed the pixel: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
// How much light each surface sends back, and how much of its light is fill
// light, for the trace shaders of vfx::ScreenSpaceTracePass that light the
// pixels they trace from (ssgi.frag, rt_gi.frag). The thin G-buffer holds
// neither, so both are read off the pixel's own lit colour (veLitReflectance),
// at the resolution of the trace. A pass of its own because it is a whole
// lighting evaluation: inside a shader that traces rays it slows every ray,
// also where it is not reached.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_lighting.glsl"

layout(push_constant) uniform Push {
    uint depthTex;
    uint normalTex;
    uint colorTex;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor; // rgb = reflectance, a = share of fill light (both 0..1)

void main()
{
    outColor = vec4(0.0);
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec4 g = veSampleLod(pc.normalTex, inUV, 0.0);
    if (depth <= 0.0 || g.w <= 0.0) return; // nothing is traced here (as the trace shaders)
    float ambientShare;
    if (!veVisibilityAt(inUV, depth)) discard; // (the other program's pixel)
    vec3 own = veSampleLod(pc.colorTex, inUV, 0.0).rgb;
    vec3 reflectance = veLitReflectance(veWorldFromDepth(inUV, depth), normalize(g.xyz), g.w, own, ambientShare);
    outColor = vec4(reflectance, ambientShare);
}
