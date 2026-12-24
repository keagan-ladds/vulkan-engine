#version 460
// Shadows of a ve::Flock's animals: shadow.vert in the pose of creature.vert.
#include "ve.glsl"
#include "ve_creature.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec2 outUV;
layout(location = 2) flat out uint outLayerSeed;

void main()
{
    mat4 model = veModelMatrix();
    vec3 p = inPosition, n = vec3(0.0, 1.0, 0.0), t = vec3(1.0, 0.0, 0.0);
    veCreaturePose(veMaterial(), veInstanceCustom(), p, n, t);
    vec4 world = model * vec4(p, 1.0);
    outWorldPos = world.xyz;
    outUV = inUV;
    outLayerSeed = veShadowLayerSeed(model);
    gl_Position = lights.shadowViews[draw.viewIndex] * world;
}
