#version 460
// Rivers and lakes (ve::WaterSurface chunks; drawn by river.frag). The
// vertex data is described at the top of ve/world/WaterSurface.hpp.
// The full material is tessellated near the camera where the device can
// (river.tesc / river.tese take these outputs per corner and write the
// position themselves); without tessellation this is the whole vertex work.
#include "ve.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent; // xz flow (m/s, world), w phase offset
layout(location = 4) in vec4 inColor;   // r turbulence, g shore, b flowing, a fade

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec2 outUV;
layout(location = 2) out vec3 outFlow;  // xy flow (world x, z), z phase offset
layout(location = 3) out vec4 outColor;
layout(location = 4) out float outStill; // the still surface's height (m, world): the tessellated surface moves off it

void main()
{
    vec4 world = veModelMatrix() * vec4(inPosition, 1.0);
    outWorldPos = world.xyz;
    outUV = inUV;
    outFlow = vec3(inTangent.x, inTangent.z, inTangent.w);
    outColor = inColor;
    outStill = world.y;
    gl_Position = frame.viewProj * world;
}
