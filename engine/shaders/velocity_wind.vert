#version 460
// Motion vectors of wind sway (ve::VelocityPass): a still mesh or GPU instance
// whose material sways (StandardMaterial::setWind), placed with this frame's
// and last frame's wind offset; and of GPU instances that move
// (InstanceGroupDesc::moving), placed where they are and were. Default push constants (draw.*), so the same
// shader serves regular draws and instanced batches.
#include "ve.glsl"
#include "ve_wind.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;
layout(location = 5) in vec4 inWind; // painted wind weights (ve_wind.glsl)

layout(location = 0) out vec4 outCurrent;  // clip position (jittered)
layout(location = 1) out vec4 outPrevious; // last frame's clip position (unjittered)
layout(location = 2) out vec2 outUV;

void main()
{
    mat4 model = veModelMatrix(), modelBefore = vePreviousModelMatrix();
    VeMaterial m = veMaterial();
    vec3 base = (model * vec4(inPosition, 1.0)).xyz;
    vec3 now = base + veWindOffsetAt(inPosition, model, m, frame.time.x, inWind);
    vec3 before = (modelBefore * vec4(inPosition, 1.0)).xyz + veWindOffsetAt(inPosition, modelBefore, m, frame.time.x - frame.time.y, inWind);
    outCurrent = frame.viewProj * vec4(now, 1.0);
    outPrevious = frame.prevViewProj * vec4(before, 1.0);
    outUV = inUV;
    gl_Position = outCurrent;
    gl_Position.z *= 1.0005; // (reversed Z: a hair nearer, so the surface itself passes the depth test and what it hides does not)
}
