#version 460
// Rivers and lakes, tessellation control (ve::WaterSurface; docs/11-rivers.md
// section 14): splits each triangle of the surface by its distance from the
// camera, until an edge is about params[5].x pixels long on screen (never
// finer than params[5].y m), fading back to the plain mesh towards
// params[5].z m. An edge's level comes from its own two ends only, so two
// triangles (and two chunks) sharing it split it the same way: no cracks.
// Triangles outside the view are dropped.
// Material: params[5] = edge pixels, finest edge (m), distance (m), most levels (1 = off).
#include "vfx.glsl"

layout(vertices = 3) out;

layout(location = 0) in vec3 inWorldPos[];
layout(location = 1) in vec2 inUV[];
layout(location = 2) in vec3 inFlow[];
layout(location = 3) in vec4 inColor[];
layout(location = 4) in float inStill[];

layout(location = 0) out vec3 outWorldPos[];
layout(location = 1) out vec2 outUV[];
layout(location = 2) out vec3 outFlow[];
layout(location = 3) out vec4 outColor[];
layout(location = 4) out float outStill[];

float edgeLevel(vec3 a, vec3 b, vec4 t)
{
    float d = distance(0.5 * (a + b), frame.cameraPosition.xyz);
    // The size of a pixel d metres away (m).
    float pixel = 2.0 * d / (abs(frame.proj[1][1]) * frame.screenSize.y);
    float wanted = distance(a, b) / max(t.x * pixel, t.y);
    float fade = 1.0 - smoothstep(0.5 * t.z, t.z, d);
    return clamp(mix(1.0, wanted, fade), 1.0, max(t.w, 1.0));
}

void main()
{
    outWorldPos[gl_InvocationID] = inWorldPos[gl_InvocationID];
    outUV[gl_InvocationID] = inUV[gl_InvocationID];
    outFlow[gl_InvocationID] = inFlow[gl_InvocationID];
    outColor[gl_InvocationID] = inColor[gl_InvocationID];
    outStill[gl_InvocationID] = inStill[gl_InvocationID];
    if (gl_InvocationID != 0) return;

    vec4 t = veMaterial().params[5];
    vec3 p0 = inWorldPos[0], p1 = inWorldPos[1], p2 = inWorldPos[2];
    // Outside the view (all three corners beyond one side, with room for the
    // displacement): no triangles.
    vec4 c0 = frame.viewProj * vec4(p0, 1.0), c1 = frame.viewProj * vec4(p1, 1.0), c2 = frame.viewProj * vec4(p2, 1.0);
    const float kMargin = 1.5; // (m, in clip space w units near the camera)
    bool outside = (c0.x < -c0.w - kMargin && c1.x < -c1.w - kMargin && c2.x < -c2.w - kMargin) ||
                   (c0.x > c0.w + kMargin && c1.x > c1.w + kMargin && c2.x > c2.w + kMargin) ||
                   (c0.y < -c0.w - kMargin && c1.y < -c1.w - kMargin && c2.y < -c2.w - kMargin) ||
                   (c0.y > c0.w + kMargin && c1.y > c1.w + kMargin && c2.y > c2.w + kMargin) ||
                   (c0.w < -kMargin && c1.w < -kMargin && c2.w < -kMargin);
    if (outside) {
        gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = gl_TessLevelOuter[2] = 0.0;
        gl_TessLevelInner[0] = 0.0;
        return;
    }
    float e0 = edgeLevel(p1, p2, t), e1 = edgeLevel(p2, p0, t), e2 = edgeLevel(p0, p1, t);
    gl_TessLevelOuter[0] = e0;
    gl_TessLevelOuter[1] = e1;
    gl_TessLevelOuter[2] = e2;
    gl_TessLevelInner[0] = max(e0, max(e1, e2));
}
