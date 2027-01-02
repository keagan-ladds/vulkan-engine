#version 460
// Hot air: the picture so far, seen through ripples that run along a cone
// from one point to another. See src/HeatHaze.hpp.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint copyTexture;
    uint pad0, pad1, pad2;
    vec4 from; // xyz, radius
    vec4 to;   // xyz, radius
    vec4 look; // bend (m), ripple size (m), how far they have run (m), -
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

float ripples(vec3 p)
{
    return veValueNoise(p) * 0.6 + veValueNoise(p * 2.13 + vec3(3.1, 7.7, 1.3)) * 0.4 - 0.5;
}

void main()
{
    vec3 eye = frame.cameraPosition.xyz, ray = veViewRay(inUV);
    // Where the ray passes the cone's axis closest: s along the axis (0..1), `along` metres from the eye.
    vec3 axis = pc.to.xyz - pc.from.xyz, w = eye - pc.from.xyz;
    float len2 = max(dot(axis, axis), 1e-6), b = dot(ray, axis);
    float across = len2 - b * b;
    float s = across > 1e-5 * len2 ? clamp((dot(axis, w) - b * dot(ray, w)) / across, 0.0, 1.0) : 0.0;
    vec3 onAxis = pc.from.xyz + axis * s;
    float along = dot(onAxis - eye, ray);
    if (along < 0.2) discard;
    vec3 at = eye + ray * along;
    float radius = mix(pc.from.w, pc.to.w, s);
    float mask = (1.0 - smoothstep(0.35, 1.0, distance(at, onAxis) / max(radius, 1e-3))) * smoothstep(0.0, 0.08, s) * (1.0 - smoothstep(0.6, 1.0, s));
    if (mask <= 0.002) discard;
    float depth = veSampleLod(frame.builtinTextures.x, inUV, 0.0).r;
    if (depth > 0.0 && distance(eye, veWorldFromDepth(inUV, depth)) < along - 0.05) discard; // something stands before it

    // The ripples run along the axis and are drawn out along it.
    float len = sqrt(len2);
    vec3 way = axis / len;
    vec3 p = at - way * dot(at - pc.from.xyz, way) * 0.5 - way * pc.look.z;
    p /= pc.look.y;
    vec2 n = vec2(ripples(p), ripples(p + vec3(17.3, 5.1, 9.7)));
    vec2 metresToUV = vec2(abs(frame.proj[0][0]), abs(frame.proj[1][1])) * 0.5 / along;
    float grown = smoothstep(0.05, 0.6, s); // a jet leaves its nozzle straight; the air gets hot and ragged further on
    vec2 src = clamp(inUV + n * 2.0 * pc.look.x * grown * mask * metresToUV, frame.screenSize.zw, 1.0 - frame.screenSize.zw);
    // Nothing that stands before the hot air is pulled into it.
    float there = veSampleLod(frame.builtinTextures.x, src, 0.0).r;
    if (there > 0.0 && distance(eye, veWorldFromDepth(src, there)) < along - radius) src = inUV;
    outColor = vec4(veSampleLod(pc.copyTexture, src, 0.0).rgb, smoothstep(0.0, 0.15, mask));
}
