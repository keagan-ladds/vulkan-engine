#version 460
// @ve-ray-tracing
// One face of a reflection probe's lit cube (ReflectionProbePass;
// docs/24-reflection-probes.md). The probe captured, once, what each texel
// of its cube is: base colour, normal, roughness, metallic, emitted light and
// distance. Here those texels are lit with this frame's light, so the cube
// follows the hour, the weather and the lamps without drawing the scene again:
//  - the sun, shadowed by the camera's shadow cascades where a texel's place
//    is inside them (four places in each texel, so a shadow's edge is soft
//    over a texel and not a staircase), and elsewhere by what the probe
//    itself sees: the ray to the sun is followed through the cube's distances
//    (a room's ceiling shadows its floor, the window lets a patch through);
//    on GPUs that trace shadows, by rays;
//  - the lamps that reach the probe (the pass picks them), shadowed by their
//    own shadow map or ray, or by the same walk where they have none;
//  - the sky, by how much of it a texel's side of the room sees (the same
//    walk towards a few directions around the normal);
//  - the room's own bounced light: the cube's most blurred copy from the
//    round before, for what the sky doesn't reach, and a less blurred one in
//    what metal and polish mirror;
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
    uint normal;   // normal + roughness and metallic (veUnpackRoughMetal),
    uint emissive; // emitted light + distance from the capture point,
    uint bounce;   // the most blurred copy of the lit cube
    uint slot;     // the probe's cube in them
    uint face;
    uint flags;    // 1 = `bounce` (and the other blurred copies) hold this cube's light so far
    uint lampCount; // the lamps that light it: 0..16
    vec4 capture;  // xyz = the capture point
    uvec4 lamps;   // their indices in lights.point, 8 bits each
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

// How much of the ray from `P` along `d` gets away, or `reach` metres far (1),
// and how much runs behind something the probe sees (0; behind reeds: their
// cover's share). A point is behind something when it is farther from the
// capture point than what the cube saw that way, but not so much farther
// that it could be past the far side of a wall: what is behind walls is unknown.
// Far behind it, the last step may still have gone through a surface (a ceiling
// met at a shallow angle, a room's corner): the place where the ray passes from
// before what the probe saw to behind it is searched for, and there it is at a
// surface, or well behind the edge of something nearer.
float open(vec3 P, vec3 d, float reach)
{
    float t = 0.1, through = 1.0;
    vec3 before = P - pc.capture.xyz; // the step before, and whether it was before what the probe sees there
    bool inFront = true;
    for (int i = 0; i < 22 && t < reach; ++i) {
        vec3 v = P + d * t - pc.capture.xyz;
        float dist = length(v), seen = seenDistance(v);
        float step = max(0.1, t * 0.3);
        if (dist > seen + 0.05 + 0.03 * dist) {
            vec3 crossed = v;
            bool hit = dist < seen + max(0.8, step * 1.5);
            if (!hit && inFront) {
                vec3 a = before;
                for (int k = 0; k < 5; ++k) {
                    vec3 m = 0.5 * (a + crossed);
                    if (length(m) > seenDistance(m)) crossed = m;
                    else a = m;
                }
                float at = length(crossed);
                hit = at - seenDistance(crossed) < 0.1 + 0.03 * at + 0.1 * step;
            }
            if (hit) through *= 1.0 - seenCover(crossed);
            if (through < 0.02) return 0.0;
            inFront = false;
        } else {
            inFront = true;
        }
        before = v;
        t += step;
    }
    return through;
}

float open(vec3 P, vec3 d) { return open(P, d, 1e6); }

// The sun's (directional light `i`) visibility at `P` from the shadow
// cascades: the finest that holds the point, wherever the camera looks (a
// cascade's map covers more than the slice of the view it is for, but for the
// first L.shadow.w ones: those only where the view looks them up). -1 where
// none does.
float cascades(uint i, vec3 P, vec3 N)
{
    VeDirectionalLight L = lights.directional[i];
    if (L.shadow.x < 0) return -1.0;
    int first = L.shadow.w;
    if (first > 0) {
        vec4 seen = frame.viewProj * vec4(P, 1.0);
        float viewDepth = dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz);
        if (viewDepth > 0.0 && max(abs(seen.x), abs(seen.y)) < seen.w) first = max(veCascadeIndex(L, viewDepth), 0);
    }
    for (int c = first; c < L.shadow.y; ++c) {
        vec4 sp = lights.shadowViews[L.shadow.x + c] * vec4(P + N * L.cascadeTexel[c] * frame.shadowParams.x, 1.0);
        vec3 ndc = sp.xyz / sp.w;
        if (max(abs(ndc.x), abs(ndc.y)) < 0.98 && ndc.z > 0.0 && ndc.z < 1.0) return veSampleCascade(L, c, P, N);
    }
    return -1.0;
}

// How much of directional light `i` reaches the texel: `P` its middle, `at`
// four places in it.
float sunlight(uint i, vec3 P, vec3 at[4], vec3 N, vec3 L)
{
    float walk = -1.0, sum = 0.0; // (the walk is one answer for the texel: its steps are longer than that)
    for (int k = 0; k < 4; ++k) {
        float v = cascades(i, at[k], N);
#ifdef VE_RAY_TRACING
        // (with ray-traced shadows the cascades hold only what rays don't see, grass)
        if (frame.rayTracing.z > 0.5 && lights.directional[i].shadow.x >= 0) {
            sum += abs(v) * (v == 0.0 ? 0.0 : veRtVisible(at[k] + N * 0.05, L, 1e4));
            continue;
        }
#endif
        if (v < 0.0) v = walk = walk < 0.0 ? open(P, L) : walk;
        sum += v;
    }
    return sum * 0.25;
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
    vec4 base = textureLod(veTexturesCubeArray[nonuniformEXT(pc.albedo)], lookup, 0.0);
    vec4 e = textureLod(veTexturesCubeArray[nonuniformEXT(pc.emissive)], lookup, 0.0);
    vec3 N = normalize(g.xyz), V = -dir;
    vec3 P = pc.capture.xyz + dir * e.a + N * 0.03;
    VeSurface s = veDefaultSurface(P, N, base.rgb);
    veUnpackRoughMetal(g.w, s.roughness, s.metallic);
    // (a highlight narrower than a texel would be a spark in the cube)
    s.roughness = max(s.roughness, 0.25);

    // Four places in the texel, on the plane of its surface.
    vec3 at[4];
    float texel = 1.0 / float(textureSize(veTexturesCubeArray[nonuniformEXT(pc.normal)], 0).x);
    float plane = dot(dir, N) * e.a;
    for (int k = 0; k < 4; ++k) {
        vec3 d = veCubeFaceDirection(pc.face, inUV + (vec2(k & 1, k >> 1) - 0.5) * 0.5 * texel);
        float facing = dot(d, N);
        float far = abs(facing) > 1e-3 ? clamp(plane / facing, 0.8 * e.a, 1.25 * e.a) : e.a;
        at[k] = pc.capture.xyz + d * far + N * 0.03;
    }

    vec3 light = e.rgb;
    uint suns = min(frame.lightCounts.x, 2u);
    for (uint i = 0u; i < suns; ++i) {
        vec3 L = -normalize(lights.directional[i].direction.xyz);
        if (dot(N, L) > 0.0) light += veBRDF(s, V, L, lights.directional[i].color.rgb * sunlight(i, P, at, N, L));
    }
    for (uint k = 0u; k < min(pc.lampCount, 16u); ++k) {
        uint i = (pc.lamps[k >> 2] >> (8u * (k & 3u))) & 0xFFu;
        VePointLight lamp = lights.point[i];
        vec3 toLamp = lamp.positionRange.xyz - P;
        float dist = length(toLamp);
        if (dist >= lamp.positionRange.w || dist < 1e-3) continue;
        vec3 L = toLamp / dist;
        if (dot(N, L) <= 0.0) continue;
        vec3 cone = veSpotColor(lamp, L);
        if (all(lessThanEqual(cone, vec3(0.0)))) continue;
        // (no map and no ray, but it casts shadows: the walk, up to just before the lamp's own shade)
        bool walk = lamp.shadow.x < 0 && lamp.shadow.z == 0 && lamp.shadow.y != 0;
        float seen = walk ? open(P, L, 0.85 * dist) : vePointShadow(i, P, N);
        light += veBRDF(s, V, L, lamp.color.rgb * cone * (vePointAttenuation(dist, lamp.positionRange.w) * seen));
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
    bool lit = (pc.flags & 1u) != 0u;
    if (lit) around += textureLod(veTexturesCubeArray[nonuniformEXT(pc.bounce)], vec4(N, float(pc.slot)), 0.0).rgb;
    light += around * s.albedo * (1.0 - s.metallic);

    // What it mirrors: the cube's own light the other way (roughness 0.25 and
    // up are its blurred copies; the sharp one is being drawn), sky behind it.
    vec3 R = reflect(dir, N);
    vec3 mirrored = mix(frame.ambientGround.rgb, veSkyEnvironment(R, s.roughness), smoothstep(-0.2, 0.2, R.y));
    if (lit) {
        vec4 room = veProbeCube(pc.slot, R, s.roughness);
        mirrored = mirrored * (1.0 - room.a) + room.rgb;
    } else {
        mirrored *= sky;
    }
    vec2 AB = veEnvironmentBRDF(s.roughness, max(dot(N, V), 1e-4));
    light += mirrored * (mix(vec3(0.04), s.albedo, s.metallic) * AB.x + AB.y);

    // Far surfaces thin out into the sky behind them, as the air does to hills.
    float cover = base.a * exp(-e.a / 900.0);
    outColor = vec4(min(light, vec3(64.0)) * cover, cover);
}
