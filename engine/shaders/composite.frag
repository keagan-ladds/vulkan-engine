#version 460
// HDR scene colour -> display: exposure, tonemapping, grading, vignette.
// Output is linear, 1 = the interface's white: the sRGB swapchain applies the
// gamma encoding, or display_encode.frag an HDR display's.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "ve_display.glsl"

layout(push_constant) uniform Push {
    uint sceneColor;
    float exposure;
    float contrast;
    float saturation;
    vec4 tint; // rgb, w = vignette strength
    int tonemapper;
    uint graded; // 1 = input already graded + tonemapped (linear, up to veDisplayHeadroom()): only vignette + dither
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// Narkowicz's fitted ACES curve: filmic contrast + highlight roll-off.
vec3 acesFitted(vec3 x)
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main()
{
    // (a cap: the sun's disc may be infinite in a half float)
    vec3 c = min(veSample(pc.sceneColor, inUV).rgb * pc.exposure * pc.tint.rgb, 65504.0);
    float headroom = veDisplayHeadroom();

    if (pc.graded == 0u) {
        vec3 scene = c;
        float midGain = 1.0;
        if (pc.tonemapper == 0) {
            c = acesFitted(c);
            midGain = acesFitted(vec3(0.18)).r / 0.18;
        } else if (pc.tonemapper == 1) {
            c = c / (1.0 + c);
            midGain = 1.0 / 1.18;
        }
        if (headroom > 1.0) c = veHdrHighlights(scene, clamp(c, 0.0, 1.0), midGain, headroom);
    }
    c = clamp(c, 0.0, headroom);

    // Grade in a roughly perceptual space (gamma 2.2), then back to linear.
    vec3 g = pow(c, vec3(1.0 / 2.2));
    if (pc.graded == 0u) {
        g = (g - 0.5) * pc.contrast + 0.5;
        float l = veLuminance(g);
        g = mix(vec3(l), g, pc.saturation);
    }
    vec2 d = inUV - 0.5;
    g *= 1.0 - pc.tint.w * smoothstep(0.2, 0.8, dot(d, d) * 2.0);
    // Tiny dither to hide banding in skies/fog (an HDR display's comes with its encoding).
    if (frame.display.z == 0.0) g += (veInterleavedGradientNoise(gl_FragCoord.xy) - 0.5) / 255.0;
    c = min(pow(max(g, 0.0), vec3(2.2)), headroom);

    outColor = vec4(c * frame.display.y, 1.0);
}
