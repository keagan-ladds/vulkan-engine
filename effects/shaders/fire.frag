#version 460
// A fire's bed of coals: embers that breathe, coloured by a black-body-like
// ramp. Additive HDR output (bloom turns it into glow).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx_fog.glsl"

layout(push_constant) uniform Push {
    vec4 fog; // vfxFogInFront
    uint fogTex;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 1) flat in vec4 inShape;   // radius, intensity, seed, kind
layout(location = 2) flat in vec4 inParams;  // temperature, time
layout(location = 3) in float inViewDepth;

layout(location = 0) out vec4 outColor;

float fbm(vec3 p)
{
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 4; ++i) {
        s += a * veValueNoise(p);
        p = p * 2.03 + vec3(1.7, 9.2, 3.1);
        a *= 0.5;
    }
    return s / 0.9375; // 0..1
}

// Heat 0..1 -> colour: embers (deep red), orange, yellow, near white.
vec3 fireColor(float heat)
{
    return vec3(1.0, 0.2, 0.025) * smoothstep(0.0, 0.35, heat) +
           vec3(0.0, 0.36, 0.05) * smoothstep(0.3, 0.75, heat) +
           vec3(0.0, 0.14, 0.16) * smoothstep(0.75, 1.1, heat);
}

void main()
{
    float intensity = inShape.y, seed = inShape.z;
    float temperature = inParams.x, t = inParams.y;
    vec2 uv = inUV; // -1..1 over the coal bed
    float r = length(uv);
    float n = fbm(vec3(uv * 3.5, seed + t * 0.12));
    float glow = fbm(vec3(uv * 9.0 + 7.0, seed * 0.7 + t * 0.55)); // embers breathing
    float mask = 1.0 - smoothstep(0.3, 1.0, r + (n - 0.5) * 0.6);
    float heat = mask * (0.12 + 0.5 * smoothstep(0.4, 0.8, glow)) * (0.8 + 0.4 * n) * temperature;
    vec3 col = fireColor(heat) * mask * intensity * 0.5;
    const float softness = 0.04;
    // Soft where it meets geometry (logs, stones, ground) and near the camera.
    vec2 screenUV = gl_FragCoord.xy * frame.screenSize.zw;
    float sceneDepth = veLinearDepth(veSampleLod(frame.builtinTextures.x, screenUV, 0.0).r);
    float fade = clamp((sceneDepth - inViewDepth) / softness, 0.0, 1.0) * clamp((inViewDepth - 0.2) / 0.5, 0.0, 1.0);
    col *= fade;
    if (max(col.r, max(col.g, col.b)) <= 1e-4) discard;
    outColor = vec4(col * vfxFogInFront(pc.fogTex, pc.fog, screenUV, gl_FragCoord.z).a, 1.0);
}
