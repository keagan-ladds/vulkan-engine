#version 460
// Shells of pressed air that run outwards: the picture so far, bent. A ray
// that only grazes a shell passes through the most of it, so the bend is
// strongest at its rim; where the shell meets the ground or a wall, that
// shifts a little too. See src/ShockWave.hpp.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

const int MOST = 3;
layout(push_constant) uniform Push {
    uint copyTexture;
    int count;
    uint pad0, pad1;
    vec4 waves[MOST * 2]; // centre, radius; thickness, bend, brightness, -
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// Across the shell, -1 (inside) .. 1 (outside): pressed at the front, thinned behind it.
float pulse(float x)
{
    if (abs(x) >= 1.0) return 0.0;
    float w = 1.0 - x * x;
    return w * w * sin((x + 0.25) * 3.14159265) * 1.3;
}

vec2 screen(vec3 world)
{
    vec4 clip = frame.viewProj * vec4(world, 1.0);
    return clip.xy / max(clip.w, 0.05) * 0.5 + 0.5;
}

void main()
{
    vec3 eye = frame.cameraPosition.xyz, ray = veViewRay(inUV);
    float depth = veSampleLod(frame.builtinTextures.x, inUV, 0.0).r;
    vec3 hit = depth > 0.0 ? veWorldFromDepth(inUV, depth) : eye + ray * 1e5;
    float away = distance(eye, hit);

    vec2 offset = vec2(0.0);
    float light = 0.0, nearest = 1e9; // (nearest: the closest shell that bends here)
    for (int i = 0; i < pc.count; ++i) {
        vec3 centre = pc.waves[i * 2].xyz;
        float radius = pc.waves[i * 2].w, thick = pc.waves[i * 2 + 1].x, bend = pc.waves[i * 2 + 1].y, bright = pc.waves[i * 2 + 1].z;
        // The rim: where the ray passes the centre closest.
        float along = dot(centre - eye, ray);
        vec3 closest = eye + ray * along, out_ = closest - centre;
        float b = length(out_);
        float seen = smoothstep(-thick, thick, away - along) * smoothstep(0.5, 2.0, along);
        float f = pulse((b - radius) / thick) * seen;
        if (f != 0.0) {
            offset += screen(closest + out_ / max(b, 1e-3) * bend * f) - screen(closest);
            light += bright * f;
            nearest = min(nearest, along);
        }
        // Where it meets a surface.
        vec3 there = hit - centre;
        float d = length(there), g = depth > 0.0 ? pulse((d - radius) / thick) * 0.45 * smoothstep(0.5, 2.0, away) : 0.0;
        if (g != 0.0) {
            offset += screen(hit + there / max(d, 1e-3) * bend * g) - screen(hit);
            light += bright * g;
            nearest = min(nearest, away);
        }
    }
    vec2 src = clamp(inUV - offset, frame.screenSize.zw, 1.0 - frame.screenSize.zw);
    // Nothing that stands before the wave is pulled into it.
    float there = veSampleLod(frame.builtinTextures.x, src, 0.0).r;
    if (there > 0.0 && distance(eye, veWorldFromDepth(src, there)) < nearest - 4.0) src = inUV;
    vec3 c = veSampleLod(pc.copyTexture, src, 0.0).rgb;
    outColor = vec4(c * max(1.0 + light, 0.0), 1.0);
}
