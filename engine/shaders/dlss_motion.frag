#version 460
// Motion vectors for every pixel (ve::UpscalePass, for DLSS): VelocityPass's
// where an object moved, else the camera's motion from depth. Like Velocity:
// last frame's unjittered UV minus this frame's (DLSS scales it to pixels).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint depth;    // SceneDepth
    uint velocity; // VelocityPass output (RG16F; > 10 = not moving), ~0u = none
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec2 outMotion;

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (pc.velocity != 0xFFFFFFFFu) {
        vec2 v = texelFetch(veTextures[nonuniformEXT(pc.velocity)], p, 0).xy;
        if (v.x < 10.0) {
            outMotion = v;
            return;
        }
    }
    vec2 uv = (vec2(p) + 0.5) * frame.screenSize.zw;
    float d = texelFetch(veTextures[nonuniformEXT(pc.depth)], p, 0).r;
    vec4 prev = frame.prevViewProj * vec4(veWorldFromDepth(uv, max(d, 1e-7)), 1.0);
    outMotion = prev.w > 0.0 ? prev.xy / prev.w * 0.5 + 0.5 - (uv - frame.jitter.xy) : vec2(0.0);
}
