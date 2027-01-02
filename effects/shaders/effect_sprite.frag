#version 460
// A particle of an effect file. Blended premultiplied, so that what glows
// (alpha 0) and what covers (smoke, drops) can be drawn in one go, in order.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx_fog.glsl"
#include "ve_indoors.glsl"
#include "effect_sprites.glsl"

layout(push_constant) uniform Push {
    uvec2 sprites;
    uvec2 emitters;
    uvec2 lit;
    uvec2 order;
    vec4 fog; // vfxFogInFront
    uint fogTex;
    uint depth;
    uint smoke;         // EffectVolumePass::front(): its light and what comes through (VE_INVALID: no smoke)
    uint smokeDistance;
} pc;

layout(location = 0) in vec2 inCorner;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inPosition;
layout(location = 3) in flat uint inEmitter;
layout(location = 4) in flat uint inSprite;
layout(location = 5) in flat vec3 inRight;
layout(location = 6) in flat vec3 inUp;
layout(location = 7) in flat vec2 inAge;
layout(location = 8) in flat uint inSeed;

layout(location = 0) out vec4 outColor;

vec3 unpackLight(uint v) { return vec3(v & 511u, (v >> 9) & 511u, (v >> 18) & 511u) * exp2(float(v >> 27) - 24.0); }

// The particle's picture: one of a sheet of them, blended into the next one.
vec4 picture(VfxSprites e, vec2 uv)
{
    uint across = max(e.look.w & 0xFFu, 1u), down = max(e.look.w >> 8, 1u), count = across * down;
    if (count == 1u) return veSample(e.look.x, uv);
    vec2 cell = 1.0 / vec2(across, down);
    vec2 dx = dFdx(uv) * cell, dy = dFdy(uv) * cell;
    float at = e.surface.z > 0.0 ? inAge.x * e.surface.z + float(inSeed % count) : inAge.y * float(count - 1u);
    uint a = uint(at) % count, b = e.surface.z > 0.0 ? (a + 1u) % count : min(a + 1u, count - 1u);
    vec2 in_ = clamp(uv, 0.002, 0.998) * cell;
    vec4 A = textureGrad(veTextures[nonuniformEXT(e.look.x)], in_ + vec2(a % across, a / across) * cell, dx, dy);
    vec4 B = textureGrad(veTextures[nonuniformEXT(e.look.x)], in_ + vec2(b % across, b / across) * cell, dx, dy);
    return mix(A, B, fract(at));
}

void main()
{
    VfxSprites e = VfxSpritesList(pc.emitters).e[inEmitter];
    vec2 uv = inCorner * vec2(0.5, -0.5) + 0.5;
    vec3 toCamera = frame.cameraPosition.xyz - inPosition;
    float away = length(toCamera);
    toCamera /= away;
    vec3 face = cross(inRight, inUp);
    if (dot(face, toCamera) < 0.0) face = -face;
    vec4 c = inColor;
    float bump = 1.0;
    vec3 N = face;
    if (e.look.y == VFX_LOOK_LIQUID) {
        // A blob: thick in the middle, its edge eaten away by noise, more so as it gets older.
        vec2 q = inCorner;
        float n = veValueNoise(vec3(q * 2.2, float(inSeed & 1023u) * 0.37 + inAge.x * 1.5)) * 0.7 +
                  veValueNoise(vec3(q * 5.1, float(inSeed & 1023u) * 0.91)) * 0.3;
        float thick = 1.0 - dot(q, q) - (n - 0.25) * mix(0.55, 1.1, inAge.y);
        float soft = max(fwidth(thick), 0.02);
        c.a *= smoothstep(0.0, soft * 2.0, thick);
        if (e.look.x != VE_INVALID) c *= picture(e, uv);
        vec2 slope = q * 0.9 + (vec2(veValueNoise(vec3(q * 4.0 + 3.1, float(inSeed & 255u))), veValueNoise(vec3(q * 4.0 + 9.7, float(inSeed & 255u)))) - 0.5) * 0.9;
        N = normalize(inRight * slope.x + inUp * slope.y + face * sqrt(max(1.0 - min(dot(slope, slope), 0.96), 0.04)));
    } else {
        vec4 tex = picture(e, uv);
        c.a *= tex.a;
        c.rgb *= tex.rgb;
        // A puff is round; a leaf is flat.
        if (e.look.z == VFX_FACE_CAMERA || (e.ids.w & VFX_SPRITES_RIBBON) != 0u) N = normalize(inRight * inCorner.x + inUp * inCorner.y + face * 0.8);
    }
    // Soft where it cuts into something, and gone before it reaches the eye.
    vec2 screen = gl_FragCoord.xy * frame.screenSize.zw;
    float depth = dot(-toCamera * away, frame.cameraForward.xyz);
    float scene = veLinearDepth(veSampleLod(pc.depth, screen, 0.0).r);
    if (e.draw.y > 0.0) c.a *= clamp((scene - depth) / e.draw.y, 0.0, 1.0);
    c.a *= clamp(depth * 2.5 - 0.3, 0.0, 1.0);
    // Smoke in front of it: it is drawn after the smoke, so the smoke is taken off it here.
    if (pc.smoke != VE_INVALID) {
        float smoke = texelFetch(veTextures[pc.smokeDistance], ivec2(screen * vec2(textureSize(veTextures[pc.smokeDistance], 0))), 0).x;
        float width = 0.4 + 0.03 * smoke;
        if (smoke > 0.0 && away > smoke - width) c.a *= mix(1.0, veSampleLod(pc.smoke, screen, 0.0).a, smoothstep(-width, width, away - smoke));
    }
    if (c.a <= 0.002) discard;

    vec3 light = c.rgb * e.draw.w;
    if (e.look.y == VFX_LOOK_LIT || e.look.y == VFX_LOOK_LIQUID) {
        VfxLit l = VfxLitList(pc.lit).l[inSprite];
        float through = e.surface.y;
        vec3 toSun = frame.lightCounts.x > 0u ? -lights.directional[0].direction.xyz : vec3(0.0, 1.0, 0.0);
        vec4 lamp = unpackSnorm4x8(l.lampDirection);
        vec3 sun = unpackLight(l.sun), lamps = unpackLight(l.lamps), fill = unpackLight(l.ambient);
        // Light goes round and through a puff: the more, the less its shape shows.
        float s = mix(max(dot(N, toSun), 0.0), 0.5 + 0.5 * dot(N, toSun), through);
        float m = mix(0.5, mix(max(dot(N, lamp.xyz), 0.0), 0.5 + 0.5 * dot(N, lamp.xyz), through), lamp.w);
        float glare = 1.0 + 1.5 * through * pow(max(-dot(toCamera, toSun), 0.0), 6.0); // (looking towards the sun through it)
        vec3 albedo = c.rgb;
        light = albedo * (sun * s * glare / VE_PI + lamps * m / VE_PI + fill * (0.75 + 0.25 * N.y));
        if (e.look.y == VFX_LOOK_LIQUID) {
            float rough = clamp(e.surface.x, 0.05, 1.0);
            float nv = max(dot(N, toCamera), 0.0), f = 0.02 + 0.98 * pow(1.0 - nv, 5.0) * (1.0 - rough);
            vec3 R = reflect(-toCamera, N), H = normalize(toSun + toCamera);
            vec3 mirrored = mix(frame.ambientGround.rgb, veSkyEnvironment(R, rough), smoothstep(-0.3, 0.3, R.y));
            float a2 = pow(rough, 4.0), nh = max(dot(N, H), 0.0), d = nh * nh * (a2 - 1.0) + 1.0;
            light += (mirrored * f + sun * max(dot(N, toSun), 0.0) * min(a2 / (VE_PI * d * d), 12.0) * 0.04 * 0.25);
        }
        light *= e.draw.w;
    }
    vec4 fog = vfxFogInFront(pc.fogTex, pc.fog, screen, gl_FragCoord.z);
    light *= fog.a;
    bool glows = e.look.y == VFX_LOOK_GLOW;
    if (!glows) light += fog.rgb;
    outColor = vec4(light * c.a, glows ? 0.0 : c.a);
}
