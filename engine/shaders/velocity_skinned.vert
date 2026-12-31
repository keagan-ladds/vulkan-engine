#version 460
// Motion vectors (ve::VelocityPass) of a deforming (skinned) mesh: like
// velocity.vert, with last frame's vertex positions from a second vertex
// stream (SkinningSystem's previous-pose buffer), so swinging limbs move too.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    mat4 model;
    mat4 prevModel;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inPrevPosition;

layout(location = 0) out vec4 outCurrent;  // clip position (jittered)
layout(location = 1) out vec4 outPrevious; // last frame's clip position (unjittered)

void main()
{
    vec4 world = pc.model * vec4(inPosition, 1.0);
    outCurrent = frame.viewProj * world;
    outPrevious = frame.prevViewProj * (pc.prevModel * vec4(inPrevPosition, 1.0));
    gl_Position = outCurrent;
    gl_Position.z *= 1.0005; // (reversed Z: a hair nearer, so the surface itself passes the depth test and what it hides does not)
}
