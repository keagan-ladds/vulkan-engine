#version 460
// Icon baking: what an impostor shows there (ve_impostor_surface.glsl), lit like icon_material.frag.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_impostor_surface.glsl"

layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 eye;
    vec4 sunDir;
    vec4 sunColor;
    vec4 sky;
} pc;

layout(location = 0) in vec3 inObjPos;
layout(location = 0) out vec4 outColor;

void main()
{
    VeMaterial m = materials[floatBitsToUint(pc.sunDir.w)];
    vec4 albedo;
    vec3 normal;
    vec2 roughTrans;
    veImpostorSurface(m, inObjPos, pc.eye.xyz, albedo, normal, roughTrans);
    if (albedo.a < m.params[1].y) discard;
    vec3 n = normalize(normal + vec3(0.0, 1e-4, 0.0));
    float sun = max(dot(n, -normalize(pc.sunDir.xyz)), 0.0);
    vec3 ambient = mix(pc.sky.rgb * pc.sky.w, pc.sky.rgb, n.y * 0.5 + 0.5);
    outColor = vec4(albedo.rgb / max(albedo.a, 1e-4) * (ambient + pc.sunColor.rgb * sun * 1.15), 1.0);
}
