#version 460
// Motion vectors (ve::VelocityPass): where this surface was on screen last
// frame minus where it is now (unjittered UV), only where it is the visible
// surface (depth tested against SceneDepth, not written).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(location = 0) in vec4 inCurrent;
layout(location = 1) in vec4 inPrevious;

layout(location = 0) out vec2 outVelocity;

void main()
{
    vec2 current = inCurrent.xy / inCurrent.w * 0.5 + 0.5 - frame.jitter.xy;
    vec2 previous = inPrevious.xy / inPrevious.w * 0.5 + 0.5;
    outVelocity = previous - current;
}
