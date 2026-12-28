#version 460
// Animals of a ve::Flock: standard.vert with the body swimming or the wings
// flapping (ve_creature.glsl). Same outputs, so standard.frag shades it.
#include "ve.glsl"
#include "ve_creature.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in vec4 inColor;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec2 outUV;
layout(location = 3) out vec4 outTangent;
layout(location = 4) out vec4 outColor;
layout(location = 5) flat out float outLodFade;

void main()
{
    mat4 model = veModelMatrix();
    vec4 custom = veInstanceCustom();
    vec3 p = inPosition, n = inNormal, t = inTangent.xyz;
    veCreaturePose(veMaterial(), custom, p, n, t);
    vec4 world = model * vec4(p, 1.0);
    // (instances are turned and scaled evenly: the matrix itself serves for normals)
    outWorldPos = world.xyz;
    outNormal = normalize(mat3(model) * n);
    outTangent = vec4(normalize(mat3(model) * t), inTangent.w);
    outUV = inUV;
    outColor = custom.w > 0.0 ? vec4(inColor.rgb * custom.w, inColor.a) : inColor;
    outLodFade = veInstanceLodFade();
    gl_Position = veViewProj() * world;
}
