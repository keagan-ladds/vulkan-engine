#version 460
// Motion vectors of a ve::Flock's animals (ve::VelocityPass): where each vertex
// was last frame, from the instance's place and pose then.
#include "ve.glsl"
#include "ve_creature.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;

layout(location = 0) out vec4 outCurrent;  // clip position (jittered)
layout(location = 1) out vec4 outPrevious; // last frame's clip position (unjittered)
layout(location = 2) out vec2 outUV;

vec4 place(mat4 model, vec4 custom)
{
    vec3 p = inPosition, n = vec3(0.0, 1.0, 0.0), t = vec3(1.0, 0.0, 0.0);
    veCreaturePose(veMaterial(), custom, p, n, t);
    return model * vec4(p, 1.0);
}

void main()
{
    outCurrent = frame.viewProj * place(veModelMatrix(), veInstanceCustom());
    outPrevious = frame.prevViewProj * place(vePreviousModelMatrix(), vePreviousInstanceCustom());
    outUV = inUV;
    gl_Position = outCurrent;
    gl_Position.z *= 1.0005; // (reversed Z: a hair nearer, so the surface itself passes the depth test and what it hides does not)
}
