#version 460
// Settles volume_march.frag's picture over frames: last frame's, found by where
// the smoke was (not the scene behind it), kept within what its neighbours show now.
// Outputs as volume_march.frag's.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint current;
    uint currentDistance;
    uint history;
    uint valid;  // 0: no last frame
    float blend; // weight of the new frame
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outDistance;

void main()
{
    ivec2 c = ivec2(gl_FragCoord.xy), top = textureSize(veTextures[pc.current], 0) - 1;
    vec4 now = texelFetch(veTextures[pc.current], c, 0);
    outDistance = texelFetch(veTextures[pc.currentDistance], c, 0).xy;
    outColor = now;
    vec4 sum = vec4(0.0), squares = vec4(0.0);
    float far = 0.0, count = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            ivec2 at = clamp(c + ivec2(x, y), ivec2(0), top);
            vec4 s = texelFetch(veTextures[pc.current], at, 0);
            s.rgb /= 1.0 + veLuminance(s.rgb); // (a bright speck doesn't widen the range for all)
            sum += s;
            squares += s * s;
            float d = texelFetch(veTextures[pc.currentDistance], at, 0).x;
            if (d > 0.0) { far += d; count += 1.0; }
        }
    if (count == 0.0 || pc.valid == 0u) return;
    vec3 p = frame.cameraPosition.xyz + veViewRay(inUV) * (far / count);
    vec4 prev = frame.prevViewProj * vec4(p, 1.0);
    vec2 uv = prev.xy / prev.w * 0.5 + 0.5;
    if (prev.w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
    vec4 mean = sum / 9.0, spread = sqrt(max(squares / 9.0 - mean * mean, 0.0)) * 1.25;
    vec4 old = veSampleLod(pc.history, uv, 0.0);
    old.rgb /= 1.0 + veLuminance(old.rgb);
    old = clamp(old, mean - spread, mean + spread);
    now.rgb /= 1.0 + veLuminance(now.rgb);
    vec4 r = mix(old, now, pc.blend);
    outColor = vec4(r.rgb / max(1.0 - veLuminance(r.rgb), 1e-3), r.a);
}
