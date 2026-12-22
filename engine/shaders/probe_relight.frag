#version 460
// One face of a reflection probe's lit cube (ReflectionProbePass;
// docs/24-reflection-probes.md). The probe captured, once, what each texel
// of its cube is: base colour, normal, emitted light and distance. Here those
// texels are lit with this frame's light, so the cube follows the hour and
// the weather without drawing the scene again:
//  - the sun, shadowed by what the probe itself sees: the ray to the sun is
//    followed through the cube's distances (a room's ceiling shadows its
//    floor, the window lets a patch through);
//  - the sky, by how much of it a texel's side of the room sees (the same
//    walk towards a few directions around the normal);
//  - the room's own bounced light: the cube's most blurred copy from the
//    round before, for what the sky doesn't reach;
//  - what the surface emits.
// The result is the surface's light times how much of the texel it covers
// (alpha: 1 on a surface, 0 where the probe saw nothing, less with distance,
// as haze): whoever reads the cube adds the live sky for the rest
// (veAmbient), so clouds and the hour need no relight to show.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "ve_lighting.glsl"
#include "ve_probes.glsl"

layout(push_constant) uniform Push {
    uint albedo;   // cube arrays (bindless): base colour + how much of the texel is covered,
    uint normal;   // normal + roughness,
    uint emissive; // emitted light + distance from the capture point,
    uint bounce;   // the most blurred copy of the lit cube
    uint slot;     // the probe's cube in them
    uint face;
    uint flags;    // 1 = `bounce` holds this cube's light so far
    uint pad;
    vec4 capture;  // xyz = the capture point
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

float seenDistance(vec3 fromCapture)
{
    return textureLod(veTexturesCubeArray[nonuniformEXT(pc.emissive)], vec4(fromCapture, float(pc.slot)), 0.0).a;
}

// How much of that direction what the probe saw covers (reeds: part of it).
float seenCover(vec3 fromCapture)
{
    return textureLod(veTexturesCubeArray[nonuniformEXT(pc.albedo)], vec4(fromCapture, float(pc.slot)), 0.0).a;
}

// How much of the ray from `P` along `d` gets away (1) and how much runs
// behind something the probe sees (0; behind reeds: their cover's share). A point is behind something when it is farther from the
// capture point than what the cube saw that way, but not so much farther
// that it could be past the far side of a wall: what is behind walls is unknown.
float open(vec3 P, vec3 d)
{
    float t = 0.1, through = 1.0;
    for (int i = 0; i < 22; ++i) {
        vec3 v = P + d * t - pc.capture.xyz;
        float dist = length(v), seen = seenDistance(v);
        float step = max(0.1, t * 0.3);
        if (dist > seen + 0.05 + 0.03 * dist && dist < seen + max(0.8, step * 1.5)) {
            through *= 1.0 - seenCover(v);
            if (through < 0.02) return 0.0;
        }
        t += step;
    }
    return through;
}

void main()
{
    vec3 dir = veCubeFaceDirection(pc.face, inUV);
    vec4 lookup = vec4(dir, float(pc.slot));
    vec4 g = textureLod(veTexturesCubeArray[nonuniformEXT(pc.normal)], lookup, 0.0);
    if (dot(g.xyz, g.xyz) < 0.25) {
        outColor = vec4(0.0);
        return;
    }
    vec3 N = normalize(g.xyz);
    vec4 base = textureLod(veTexturesCubeArray[nonuniformEXT(pc.albedo)], lookup, 0.0);
    vec3 albedo = base.rgb;
    vec4 e = textureLod(veTexturesCubeArray[nonuniformEXT(pc.emissive)], lookup, 0.0);
    vec3 P = pc.capture.xyz + dir * e.a + N * 0.03;

    vec3 light = vec3(0.0);
    uint suns = min(frame.lightCounts.x, 2u);
    for (uint i = 0u; i < suns; ++i) {
        vec3 L = -normalize(lights.directional[i].direction.xyz);
        float facing = max(dot(N, L), 0.0);
        if (facing > 0.0) light += lights.directional[i].color.rgb * (facing * open(P, L) / VE_PI); // (a matte surface, as veBRDF lights it)
    }

    // How much sky this side of the room sees: straight out and four ways around.
    vec3 T = normalize(cross(N, abs(N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    float sky = 0.34 * open(P, N);
    for (int i = 0; i < 4; ++i) {
        float a = 0.7854 + 1.5708 * float(i);
        sky += 0.165 * open(P, normalize(N * 0.6 + (T * cos(a) + B * sin(a)) * 0.8));
    }
    vec3 around = mix(frame.ambientGround.rgb, veSkyEnvironment(N, 1.0), N.y * 0.5 + 0.5) * sky;
    // (the blurred cube is surfaces only, each by its cover: the sky's share is the line above)
    if ((pc.flags & 1u) != 0u) around += textureLod(veTexturesCubeArray[nonuniformEXT(pc.bounce)], vec4(N, float(pc.slot)), 0.0).rgb;

    // Far surfaces thin out into the sky behind them, as the air does to hills.
    float cover = base.a * exp(-e.a / 900.0);
    outColor = vec4(min(e.rgb + albedo * (light + around), vec3(64.0)) * cover, cover);
}
