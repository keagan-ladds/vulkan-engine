#ifndef VE_INDOORS_GLSL
#define VE_INDOORS_GLSL
// =============================================================================
// ve_indoors.glsl - the light of the sky, and what replaces it inside
// buildings: AmbientProbe boxes (one colour) and ReflectionProbe boxes (a cube
// of the room: docs/24-reflection-probes.md). Part of ve_lighting.glsl
// (veAmbient), and of ve_raytracing.glsl for what rays hit.
//
//   veSkyEnvironment(dir, roughness)       the sky's light from `dir`
//   veAmbientProbe(P, N, light)            the AmbientProbe boxes at a point
//   veReflectionProbes(P, N, R, r, light)  what a surface in a room mirrors
//   veProbeLight(P, N, light)              the room's light falling on it
//   veIndoorAmbient(P, N, outdoors)        both kinds of box over `outdoors`
// =============================================================================
#include "ve.glsl"

// Light from the sky in direction `dir`, blurred for `roughness` (1 = the
// diffuse light on a surface facing `dir`): the sky environment map
// (Environment::skyEnvironmentTexture) or, without one, the flat
// frame.ambientSky. Directions below the horizon return the horizon's light;
// what lies below is the ground's (veAmbientGround), mixed in by the caller.
vec3 veSkyEnvironment(vec3 dir, float roughness)
{
    uint tex = frame.builtinTextures.w;
    if (tex == VE_INVALID) return frame.ambientSky.rgb;
    // Texel centres span the range (sky_env.frag): 64 across, 32 per band.
    float v = (0.5 + (1.0 - asin(clamp(dir.y, 0.0, 1.0)) / (VE_PI * 0.5)) * 31.0) / 32.0;
    float u = 0.5 / 64.0;
    float len2 = dot(dir.xz, dir.xz);
    if (len2 > 1e-8) {
        vec2 sun = vec2(cos(frame.ambientSky.w), sin(frame.ambientSky.w));
        u = (0.5 + acos(clamp(dot(dir.xz * inversesqrt(len2), sun), -1.0, 1.0)) / VE_PI * 63.0) / 64.0;
    }
    float level = clamp(roughness, 0.0, 1.0) * float(VE_SKY_ENV_LEVELS - 1);
    float l0 = min(floor(level), float(VE_SKY_ENV_LEVELS - 2));
    vec3 a = textureLod(veTextures[nonuniformEXT(tex)], vec2(u, (l0 + v) / float(VE_SKY_ENV_LEVELS)), 0.0).rgb;
    vec3 b = textureLod(veTextures[nonuniformEXT(tex)], vec2(u, (l0 + 1.0 + v) / float(VE_SKY_ENV_LEVELS)), 0.0).rgb;
    return mix(a, b, level - l0);
}

// Interior ambient boxes (ve::AmbientProbe) at a surface point: returns how
// far inside one it is (0 = outdoors, 1 = fully inside) and, in `light`, the
// ambient radiance there (the same from every direction). A point counts by
// where the spot half a fade distance along its normal lies, so the two faces
// of a thin wall fall on different sides of a box fitted to the room.
float veAmbientProbe(vec3 P, vec3 N, out vec3 light)
{
    light = vec3(0.0);
    float total = 0.0;
    for (uint i = 0u; i < frame.ambientProbeInfo.x; ++i) {
        float fade = frame.ambientProbes[i].halfExtents.w;
        vec4 q = vec4(P + N * (fade * 0.5), 1.0);
        vec4 local = vec4(dot(frame.ambientProbes[i].rows[0], q), dot(frame.ambientProbes[i].rows[1], q),
                          dot(frame.ambientProbes[i].rows[2], q), 1.0);
        vec3 d = abs(local.xyz) - frame.ambientProbes[i].halfExtents.xyz;
        float roof = max(dot(frame.ambientProbes[i].planes[0], local), dot(frame.ambientProbes[i].planes[1], local));
        float k = 1.0 - smoothstep(-0.5 * fade, 0.5 * fade, max(max(d.x, roof), max(d.y, d.z)));
        light += frame.ambientProbes[i].color.rgb * k;
        total += k;
    }
    if (total <= 0.0) return 0.0;
    // Relative to outdoors: half of what the sky and the (sunlit) ground give.
    light *= 0.5 * (frame.ambientSky.rgb + frame.ambientGround.rgb) / max(total, 1.0);
    return min(total, 1.0);
}

// A reflection probe's cube `slot` towards `dir`, blurred for `roughness`
// (the lit cube and its four blurred copies, mixed): rgb = the light of the
// surfaces the probe saw that way times a = how much of that way they cover
// (the rest is sky, which the caller adds).
vec4 veProbeCube(uint slot, vec3 dir, float roughness)
{
    float level = clamp(roughness, 0.0, 1.0) * float(VE_PROBE_BLUR_LEVELS);
    int l0 = min(int(level), VE_PROBE_BLUR_LEVELS - 1), l1 = l0 + 1;
    vec4 lookup = vec4(dir, float(slot));
    uint t0 = l0 == 0 ? frame.reflectionProbeInfo.y : frame.reflectionProbeBlur[l0 - 1];
    uint t1 = frame.reflectionProbeBlur[l1 - 1];
    vec4 a = textureLod(veTexturesCubeArray[nonuniformEXT(t0)], lookup, 0.0);
    vec4 b = textureLod(veTexturesCubeArray[nonuniformEXT(t1)], lookup, 0.0);
    // (below the first copy the blur grows with the square of the roughness: a polished surface stays a mirror)
    float f = level - float(l0);
    return mix(a, b, l0 == 0 ? f * f : f);
}

// How far inside probe `p`'s box a surface is (0 = outside, 1 = well inside):
// by where it is and which way it faces, as veAmbientProbe. Less while the
// probe fades in.
float veProbeBox(VeReflectionProbe p, vec3 P, vec3 N)
{
    float fade = p.halfExtents.w;
    vec4 q = vec4(P + N * (fade * 0.5), 1.0);
    vec3 d = abs(vec3(dot(p.rows[0], q), dot(p.rows[1], q), dot(p.rows[2], q))) - p.halfExtents.xyz;
    return p.params.z * (1.0 - smoothstep(-0.5 * fade, 0.5 * fade, max(d.x, max(d.y, d.z))));
}

// Where in probe `p`'s cube to look for what lies from `P` along `R`: towards
// the place where that ray leaves the box, from where the cube was captured.
vec3 veProbeTowards(VeReflectionProbe p, vec3 P, vec3 R)
{
    vec4 at = vec4(P, 1.0);
    vec3 lp = vec3(dot(p.rows[0], at), dot(p.rows[1], at), dot(p.rows[2], at));
    vec3 lr = vec3(dot(p.rows[0].xyz, R), dot(p.rows[1].xyz, R), dot(p.rows[2].xyz, R));
    lr = mix(lr, vec3(1e-5), lessThan(abs(lr), vec3(1e-5)));
    vec3 walls = (p.halfExtents.xyz * sign(lr) - lp) / lr;
    float t = max(min(walls.x, min(walls.y, walls.z)), 0.0);
    return P + R * t - p.capture.xyz;
}

// What the reflection probes (ve::ReflectionProbe) show along the reflected
// ray `R` from the point `P` with normal `N`: `light` (rgb = the room's light
// times a = how much of that way the room covers; the sky fills the rest),
// and how much it replaces the outdoor reflection there (0 = in no probe's
// box, 1 = well inside one). Box-projected: the ray is followed to where it
// leaves the probe's box and the cube is looked up towards that point from
// where it was captured, so the reflection of a wall sits on the wall. A
// point is inside by where it is and which way it faces (as veAmbientProbe):
// fit the box to the room's inner faces.
float veReflectionProbes(vec3 P, vec3 N, vec3 R, float roughness, out vec4 light)
{
    light = vec4(0.0);
    float total = 0.0, held = 0.0;
    uint count = min(frame.reflectionProbeInfo.x, uint(VE_MAX_REFLECTION_PROBES));
    for (uint i = 0u; i < count; ++i) {
        VeReflectionProbe p = frame.reflectionProbes[i];
        float k = veProbeBox(p, P, N);
        if (k <= 0.0) continue;
        vec3 dir = veProbeTowards(p, P, R);
        vec4 c = veProbeCube(uint(p.capture.w + 0.5), dir, roughness);
        light += vec4(c.rgb * p.params.x, c.a) * k;
        total += k;
        held = max(held, k);
    }
    if (total > 0.0) light /= total;
    return held;
}

// The light a room (the ReflectionProbe boxes that hold the point) sheds on a
// matte surface at `P` facing `N`: its walls lit by the sun's patches and the
// lamps, and the sky through its windows. `light` is what a white surface
// there would send back of it; returns how much it replaces the outdoor
// ambient (0 = in no such box, or its ReflectionProbe::diffuse is 0).
//
// Five looks into the cube: straight out in its most blurred copy, for what
// comes in at a low angle, and four ways around in the one before; together
// about a cosine's lobe (mean cosine 0.67). Each is aimed at where it meets
// the room's walls, so a surface by the window is lighter than one across the
// room though both read the same cube; one look alone is off by about twice
// as much away from the capture point.
float veProbeLight(vec3 P, vec3 N, out vec3 light)
{
    light = vec3(0.0);
    float total = 0.0, held = 0.0;
    uint count = min(frame.reflectionProbeInfo.x, uint(VE_MAX_REFLECTION_PROBES));
    if (count == 0u) return 0.0;
    vec3 T = normalize(cross(N, abs(N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    vec3 open = vec3(0.0); // the ways that lead out of the room, by how much they do
    float opening = 0.0;
    for (uint i = 0u; i < count; ++i) {
        VeReflectionProbe p = frame.reflectionProbes[i];
        if (p.params.y <= 0.0) continue;
        float k = veProbeBox(p, P, N) * p.params.y;
        if (k <= 0.0) continue;
        for (int j = 0; j < 5; ++j) {
            vec3 d = N;
            float share = k * 0.3;
            uint cube = frame.reflectionProbeBlur[VE_PROBE_BLUR_LEVELS - 1];
            if (j > 0) {
                float x = (j & 1) != 0 ? 0.46 : -0.46, y = j > 2 ? 0.46 : -0.46; // (40 degrees off N)
                d = N * 0.76 + T * x + B * y;
                share = k * 0.175;
                cube = frame.reflectionProbeBlur[VE_PROBE_BLUR_LEVELS - 2];
            }
            vec4 c = textureLod(veTexturesCubeArray[nonuniformEXT(cube)], vec4(veProbeTowards(p, P, d), p.capture.w), 0.0);
            light += c.rgb * (share * p.params.x);
            open += d * (share * (1.0 - c.a));
            opening += share * (1.0 - c.a);
        }
        total += k;
        held = max(held, k);
    }
    if (total <= 0.0) return 0.0;
    if (opening > 1e-3) {
        vec3 d = normalize(open + N * 1e-4);
        light += opening * mix(frame.ambientGround.rgb, veSkyEnvironment(d, 1.0), smoothstep(-0.5, 0.5, d.y));
    }
    light /= total;
    return held;
}

// The ambient light on a surface that may be indoors: `outdoors`, or what the
// AmbientProbe and ReflectionProbe boxes that hold it put in its place.
vec3 veIndoorAmbient(vec3 P, vec3 N, vec3 outdoors)
{
    vec3 light;
    float inside = veAmbientProbe(P, N, light);
    // (a little more from above than from below, so shapes still read)
    vec3 ambient = mix(outdoors, light * (0.85 + 0.15 * N.y), inside);
    float held = veProbeLight(P, N, light);
    return mix(ambient, light, held);
}

// The height (world y) of the highest thing in `p`'s column, from the
// top-down depth map (`view` and `layer` as veSkyVisibility has them): the
// ground in the open, a roof or a crown where there is one. `otherwise` where
// the map holds nothing or does not reach (within half a metre of its edge).
float veTopHeight(mat4 view, float layer, vec3 p, float otherwise)
{
    vec2 centre = abs(p.xz - frame.cameraPosition.xz);
    if (frame.skyVisibility.x <= 0.0 || max(centre.x, centre.y) > frame.skyVisibility.y - 0.5) return otherwise;
    vec4 sp = view * vec4(p, 1.0);
    float depth = textureLod(veDirShadowDepth, vec3(sp.xy * 0.5 + 0.5, layer), 0.0).r;
    // The map looks straight down, so its depth falls evenly with height: by view[1][2] a metre.
    return depth < 0.9999 ? p.y + (depth - sp.z) / view[1][2] : otherwise;
}

#endif // VE_INDOORS_GLSL
