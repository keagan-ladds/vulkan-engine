#version 460
// The finished frame -> an HDR display's signal (DisplayEncodePass). In: linear
// Rec.709 where 1 is the interface's white. Out: HDR10 (Rec.2020, PQ), or
// scRGB (linear Rec.709, 1 = 80 cd/m2).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "ve_display.glsl"

layout(push_constant) uniform Push {
    uint source;
    float white; // cd/m2 of the value 1
    float peak;  // the brightest the display goes, cd/m2
    uint scrgb;  // 1 = scRGB, 0 = HDR10
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main()
{
    vec3 light = clamp(veSampleLod(pc.source, inUV, 0.0).rgb * pc.white, 0.0, pc.peak);
    if (pc.scrgb != 0u) {
        outColor = vec4(light / 80.0, 1.0);
        return;
    }
    // (10 bits over 10000 cd/m2: skies band without a little noise)
    vec3 signal = vePqEncode(veRec2020(light)) + (veInterleavedGradientNoise(gl_FragCoord.xy) - 0.5) / 1023.0;
    outColor = vec4(clamp(signal, 0.0, 1.0), 1.0);
}
