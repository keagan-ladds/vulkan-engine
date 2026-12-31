#version 460
// Motion vectors of wind sway (see velocity_wind.vert): alpha-tested like the
// surface (leaf cards move only where there is a leaf), kept only where it is
// the visible surface (depth tested against SceneDepth before this runs).
#include "ve.glsl"

layout(location = 0) in vec4 inCurrent;
layout(location = 1) in vec4 inPrevious;
layout(location = 2) in vec2 inUV;

layout(location = 0) out vec2 outVelocity;

void main()
{
    veStandardCutout(veMaterial(), inUV);
    vec2 current = inCurrent.xy / inCurrent.w * 0.5 + 0.5 - frame.jitter.xy;
    vec2 previous = inPrevious.xy / inPrevious.w * 0.5 + 0.5;
    outVelocity = previous - current;
}
