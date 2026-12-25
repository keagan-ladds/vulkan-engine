#version 460
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx_fog.glsl"

layout(push_constant) uniform Push {
    uint texture;
    uint flags;     // 2 = additive
    float stretch;
    float softness;
    vec4 fog;       // vfxFogInFront
    uint fogTex;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inViewDepth;

layout(location = 0) out vec4 outColor;

void main()
{
    vec4 tex = veSample(pc.texture, inUV);
    vec4 c = tex * inColor;
    // Soft particles: fade out where the quad intersects scene geometry.
    vec2 screenUV = gl_FragCoord.xy * frame.screenSize.zw;
    float sceneDepth = veLinearDepth(veSampleLod(frame.builtinTextures.x, screenUV, 0.0).r);
    c.a *= clamp((sceneDepth - inViewDepth) / max(pc.softness, 1e-3), 0.0, 1.0);
    if (c.a <= 0.002) discard;
    vec4 fog = vfxFogInFront(pc.fogTex, pc.fog, screenUV, gl_FragCoord.z);
    c.rgb *= fog.a;
    if ((pc.flags & 2u) == 0u) c.rgb += fog.rgb;
    outColor = c;
}
