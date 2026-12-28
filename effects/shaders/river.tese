#version 460
// Rivers and lakes, tessellation evaluation (ve::WaterSurface;
// docs/11-rivers.md section 14): places the vertices river.tesc asked for
// and moves them up and down with the water (vfxWaterDisplacement: the
// ripple simulation's height and the wind's waves), so wakes and ripples
// near the camera are real shapes. The displacement fades out before
// tessellation does (the plain mesh is flat). river.frag draws the result.
// Material: params[2].z ripple scale, params[5].z tessellation distance (m),
//           params[5].w most levels (1 = off: nothing moves), params[6].x wave height (m).
#include "vfx.glsl"
#include "vfx_water_height.glsl"

layout(triangles, fractional_odd_spacing, ccw) in;

layout(location = 0) in vec3 inWorldPos[];
layout(location = 1) in vec2 inUV[];
layout(location = 2) in vec3 inFlow[];
layout(location = 3) in vec4 inColor[];
layout(location = 4) in float inStill[];

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec2 outUV;
layout(location = 2) out vec3 outFlow;
layout(location = 3) out vec4 outColor;
layout(location = 4) out float outStill;

void main()
{
    vec3 w = gl_TessCoord;
    vec3 pos = w.x * inWorldPos[0] + w.y * inWorldPos[1] + w.z * inWorldPos[2];
    outUV = w.x * inUV[0] + w.y * inUV[1] + w.z * inUV[2];
    outFlow = w.x * inFlow[0] + w.y * inFlow[1] + w.z * inFlow[2];
    outColor = w.x * inColor[0] + w.y * inColor[1] + w.z * inColor[2];

    outStill = pos.y;

    VeMaterial m = veMaterial();
    if (m.params[5].w > 1.5) {
        float fade = vfxWaterDisplacementFade(distance(pos, frame.cameraPosition.xyz), m.params[5].z) * outColor.a;
        if (fade > 0.0) pos.y += vfxWaterDisplacement(pos.xz, m.params[2].z, m.params[6].x) * fade;
    }
    outWorldPos = pos;
    gl_Position = frame.viewProj * vec4(pos, 1.0);
}
