#version 460
// How thick smoke moves on the screen, for what settles the picture over
// frames (TAA, DLSS): as the smoke stands in the world, not as the scene behind it.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint color;    // volume_resolve.frag's
    uint distance;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec2 outMotion;

void main()
{
    ivec2 c = min(ivec2(inUV * vec2(textureSize(veTextures[pc.distance], 0))), textureSize(veTextures[pc.distance], 0) - 1);
    float d = texelFetch(veTextures[pc.distance], c, 0).x;
    if (d <= 0.0 || texelFetch(veTextures[pc.color], c, 0).a > 0.5) discard;
    vec4 prev = frame.prevViewProj * vec4(frame.cameraPosition.xyz + veViewRay(inUV) * d, 1.0);
    if (prev.w <= 0.0) discard;
    outMotion = prev.xy / prev.w * 0.5 + 0.5 - (inUV - frame.jitter.xy);
}
