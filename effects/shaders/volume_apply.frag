#version 460
// Lays the reduced-resolution smoke over the scene (dst = src.rgb + dst * src.a),
// from those of the four texels around a pixel that stopped at the same surface.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx_fog.glsl"

layout(push_constant) uniform Push {
    vec4 fog;      // VolumetricFogPass::front()
    uint color;
    uint distance; // smoke distance, scene depth
    uint depthTex;
    uint fogTex;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main()
{
    vec2 size = vec2(textureSize(veTextures[pc.color], 0));
    vec2 at = inUV * size - 0.5;
    ivec2 b = ivec2(floor(at)), top = ivec2(size) - 1;
    vec2 f = at - vec2(b);
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    float here = depth > 0.0 ? veLinearDepth(depth) : 60000.0;
    vec4 sum = vec4(0.0);
    float weight = 0.0, far = 0.0, farWeight = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 c = clamp(b + o, ivec2(0), top);
        vec2 w2 = mix(1.0 - f, f, vec2(o));
        vec2 d = texelFetch(veTextures[pc.distance], c, 0).xy;
        // (Smoke well in front of both surfaces is the same whichever one the texel saw.)
        bool same = abs(d.y - here) < 0.05 * here + 0.1 || (d.x > 0.0 && d.x < 0.8 * min(d.y, here));
        float w = w2.x * w2.y * (same ? 1.0 : 0.002) + 1e-6;
        sum += texelFetch(veTextures[pc.color], c, 0) * w;
        weight += w;
        if (d.x > 0.0) { far += d.x * w; farWeight += w; }
    }
    vec4 c = sum / weight;
    if (c.a >= 0.9999 && veLuminance(c.rgb) <= 0.0) discard;
    if (farWeight > 0.0) {
        vec3 p = frame.cameraPosition.xyz + veViewRay(inUV) * (far / farWeight);
        vec4 clip = frame.viewProj * vec4(p, 1.0);
        vec4 haze = vfxFogInFront(pc.fogTex, pc.fog, inUV, clip.z / clip.w);
        c.rgb = c.rgb * haze.a + haze.rgb * (1.0 - c.a);
    }
    outColor = c;
}
