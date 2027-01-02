// =============================================================================
// ve_grass.glsl - clump placement for GrassPass (vertex stage).
//
// Material layout written by GrassPass:
//   params[0] = boundsMin.xy, 1/boundsSize.xy      textures[0] = heights (R32F, exact samples)
//   params[1] = colorA.rgb, spacing                textures[1] = mask (x density, y colour mix, z height scale, w cleared by fine shapes)
//   params[2] = colorB.rgb, radius
//   params[3] = minHeight, maxHeight, bladeWidth, fadeStart
//   params[4] = farDensity, windSlot (-1 none), sway, maxTilt (radians)
//   params[5] = mode (0 blades, 1 mesh/cards), alphaCutoff, selfShade, shadow distance (0 = casts none)
//                                                  textures[2] = card / mesh texture
//   params[6] = this LOD's camera distance range (min, max), dither width, coarsest shadow texel drawn into (m)
//   params[7] = detail texture corner xy, 1/size (z = 0: none)  textures[3] = detail (R: grass cleared, fine shapes)
//   params[8] = tintColor.rgb, tinted (1: mask y is 0..0.5 colorA -> colorB, 0.5..1 colorB -> tintColor; GrassDesc::tinted)
//   params[9] = backlight, bladeLight
// draw.custom = tile size, clumps per full tile. Which clump an instance is comes
// from the visible list grass_cull.comp wrote (two words each: tile, clump).
//
// Blade mode, the clump mesh: per blade 3 vertices; tangent.xyz = blade root in
// the clump, uv.x = per-blade random, uv.y = 0 root .. 1 tip, color.r = height factor.
// Mesh mode (cards or authored grass): any mesh, root at the origin, height 1,
// scaled uniformly by the clump height; vertex colour multiplies the clump colour.
// LODs: GrassPass draws each LOD with its own material. A clump belongs to the
// LOD whose distance range holds its (per-clump jittered) distance, so the
// switch is spread over params[6].z metres instead of a hard ring.
// =============================================================================
#ifndef VE_GRASS_GLSL
#define VE_GRASS_GLSL

#include "ve.glsl"
#include "ve_ground.glsl"

// Fields other than `visible`, `mask`, `fade`, `distance`, `lodDistance` and `density` are only
// filled in for visible clumps.
struct VeGrassClump {
    vec3 root;    // world position of the clump on the ground
    float height; // blade height (0 = hidden)
    float width;
    float yaw;
    vec3 tiltAxis; // horizontal
    float tilt;    // radians
    float fade;   // 0..1: grows in/out at the density threshold
    float distance;
    float lodDistance; // `distance`, dithered per clump over the LOD blend
    float density; // 0..1: the share of the full field that stands here (mask x thinning with distance)
    vec4 mask;
    vec3 color;
    bool visible;
};

// Ground height from exact samples (texelFetch: R32F needn't be filterable),
// interpolated over the same two triangles per cell as the terrain mesh
// (split along the (i, j) -> (i+1, j+1) diagonal, like the physics heightfield), so roots sit on the
// rendered surface instead of a bilinear one that floats or sinks mid-cell.
float veGrassGroundHeight(VeMaterial m, vec2 xz)
{
    vec2 res = vec2(textureSize(veTextures[nonuniformEXT(m.textures[0])], 0));
    vec2 t = clamp((xz - m.params[0].xy) * m.params[0].zw, 0.0, 1.0) * (res - 1.0);
    ivec2 i = min(ivec2(floor(t)), ivec2(res) - 2);
    vec2 f = t - vec2(i);
    float h00 = texelFetch(veTextures[nonuniformEXT(m.textures[0])], i, 0).r;
    float h10 = texelFetch(veTextures[nonuniformEXT(m.textures[0])], i + ivec2(1, 0), 0).r;
    float h01 = texelFetch(veTextures[nonuniformEXT(m.textures[0])], i + ivec2(0, 1), 0).r;
    float h11 = texelFetch(veTextures[nonuniformEXT(m.textures[0])], i + ivec2(1, 1), 0).r;
    if (f.x >= f.y) return h00 + (h10 - h00) * f.x + (h11 - h10) * f.y;
    return h00 + (h01 - h00) * f.y + (h11 - h01) * f.x;
}

// veHash12(at * scale + offset), to the bit the same in every program (`precise`: no fused
// multiply-adds in one and not in another). The culling, the shadow and the
// colour programs each place the clumps, and a hash turns the last bit of its
// input into another number altogether: a tuft would not stand on its shadow.
float veGrassHash(vec2 at, float scale, vec2 offset)
{
    precise vec2 p = at * scale + offset;
    precise vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    precise float d = p3.x * (p3.y + 33.33) + p3.y * (p3.z + 33.33) + p3.z * (p3.x + 33.33);
    p3 += d;
    precise float h = fract((p3.x + p3.y) * p3.z);
    return h;
}

// Clump `i` of a tile (origin x/z, size, clumps per full tile). `visible`: it
// stands there at all, whichever LOD it belongs to.
VeGrassClump veGrassClumpAt(VeMaterial m, vec4 tile, float i)
{
    VeGrassClump c;
    // R2 low-discrepancy sequence, offset per tile: any prefix is evenly spread.
    // On its own it is a lattice, and clumps that stand apart (tufts a metre
    // from each other) line up in rows right across the field. So each clump
    // is moved off its place by up to half the spacing of the clumps drawn
    // when it is: the first of a tile, which stand alone where the field has
    // thinned out, the furthest. Wrapped, so it stays inside its tile.
    precise vec2 offset = vec2(veGrassHash(tile.xy, 0.173, vec2(3.1)), veGrassHash(tile.xy, 0.311, vec2(7.7)));
    precise vec2 along = i * vec2(1.618, 2.414);
    precise vec2 jitter = vec2(veGrassHash(tile.xy, 0.37, vec2(along.x, 1.3)), veGrassHash(tile.xy, 0.59, vec2(8.1, along.y))) - 0.5;
    precise vec2 xz = tile.xy + fract(offset + i * vec2(0.7548776662, 0.5698402910) + jitter * inversesqrt(i + 1.0)) * tile.z;

    vec2 uv = (xz - m.params[0].xy) * m.params[0].zw;
    c.mask = veSampleLod(m.textures[1], uv, 0.0);
    // Fine shapes (wheel tracks): mask.w is how much of the texel they clear,
    // averaged; near the camera the detail texture says it sharply.
    float cleared = c.mask.w;
    if (m.params[7].z > 0.0) {
        vec2 duv = (xz - m.params[7].xy) * m.params[7].zw;
        vec2 edge = min(duv, 1.0 - duv);
        float inside = smoothstep(0.0, 0.12, min(edge.x, edge.y)); // fades to the average over the outer 12%
        if (inside > 0.0) cleared = mix(cleared, veSampleLod(m.textures[3], duv, 0.0).r, inside);
    }
    c.mask.x *= 1.0 - cleared;
    float radius = m.params[2].w;
    float fadeStart = m.params[3].w;
    c.distance = length(xz - frame.cameraPosition.xz);
    float t = clamp((c.distance - fadeStart) / max(radius - fadeStart, 1.0), 0.0, 1.0);
    float keep = mix(1.0, m.params[4].x, smoothstep(0.0, 1.0, t)) * (1.0 - smoothstep(radius * 0.85, radius, c.distance));

    // Keep this clump if its index fraction is under the wanted density.
    c.density = c.mask.x * keep;
    float margin = c.density - (i + 0.5) / tile.w;
    c.fade = clamp(margin / 0.02, 0.0, 1.0);
    c.visible = margin > 0.0 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
    c.lodDistance = c.distance + (veGrassHash(xz, 4.37, vec2(2.9)) - 0.5) * m.params[6].z;
    // Hidden clumps (thinned out, outside the map) are dropped by the caller:
    // skip the rest of the per-clump hashes and the ground lookup.
    if (!c.visible) return c;

    float r = veGrassHash(xz, 13.7, vec2(0.31));
    c.height = mix(m.params[3].x, m.params[3].y, r) * c.mask.z * mix(0.4, 1.0, c.fade);
    c.width = m.params[3].z * mix(1.0, 2.5, t); // far blades get wider to keep coverage as they thin out
    c.yaw = veGrassHash(xz, 7.31, vec2(1.7)) * 6.2831853;
    float ta = veGrassHash(xz, 5.17, vec2(9.3)) * 6.2831853;
    c.tiltAxis = vec3(cos(ta), 0.0, sin(ta));
    c.tilt = veGrassHash(xz, 2.71, vec2(4.2)) * m.params[4].w;
    c.width *= mix(0.8, 1.25, veGrassHash(xz, 8.9, vec2(2.2)));
    c.root = vec3(xz.x, veGrassGroundHeight(m, xz) - 0.03, xz.y);
    // (grassTint() in Grass.hpp is the same mix, for tools and tests)
    vec3 tint = m.params[8].w > 0.5
        ? (c.mask.y <= 0.5 ? mix(m.params[1].rgb, m.params[2].rgb, c.mask.y * 2.0) : mix(m.params[2].rgb, m.params[8].rgb, c.mask.y * 2.0 - 1.0))
        : mix(m.params[1].rgb, m.params[2].rgb, c.mask.y);
    c.color = tint * (0.85 + 0.3 * veGrassHash(xz, 3.1, vec2(5.0)));
    vec4 areas = veGroundAreas(xz);
    if (areas != vec4(0.0)) {
        c.color = veGroundTint(c.color, areas);
        c.height *= veGroundGrass(areas);
        c.visible = c.height > 0.02;
    }
    return c;
}

#ifdef VE_VERTEX_STAGE
// The clump being drawn. The culling only lists clumps that stand and belong to
// this LOD; `visible` is false only if the two disagree by a rounding.
VeGrassClump veGrassClump(VeMaterial m)
{
    uint tile = veVisibleInstances[gl_InstanceIndex * 2], i = veVisibleInstances[gl_InstanceIndex * 2 + 1];
    precise vec2 lo = m.params[0].xy + vec2(tile & 0xFFFFu, tile >> 16) * draw.custom.x;
    return veGrassClumpAt(m, vec4(lo, draw.custom.xy), float(i));
}
#endif

// Rotates a clump-local offset by the clump's yaw, then its tilt.
vec3 veGrassRotate(VeGrassClump c, vec3 off)
{
    float s = sin(c.yaw), co = cos(c.yaw);
    off.xz = vec2(co * off.x - s * off.z, s * off.x + co * off.z);
    // Rodrigues rotation around the horizontal tilt axis.
    vec3 k = c.tiltAxis;
    float ct = cos(c.tilt), st = sin(c.tilt);
    return off * ct + cross(k, off) * st + k * dot(k, off) * (1.0 - ct);
}

// Card mode: uniform scale by the clump height, then rotate.
vec3 veGrassCardPosition(VeGrassClump c, vec3 position)
{
    return c.root + veGrassRotate(c, position * c.height);
}

// Blade mode: world position of a clump-mesh vertex (before wind). `position`
// lies on the blade's centre line (unit height); `blade` = the blade's root in
// x / z and the offset to the blade's edge in y / w (x / z, in blade widths).
vec3 veGrassVertexPosition(VeGrassClump c, vec3 position, vec4 blade, vec2 uv, float heightFactor)
{
    vec3 root = vec3(blade.x, 0.0, blade.z);
    float h = c.height * heightFactor;
    vec3 off = (position - root) * h; // lean and arc scale with the height
    off.xz += blade.yw * (c.width * 2.0);
    return c.root + veGrassRotate(c, off + root);
}

// Full placement of a clump-mesh vertex: blades or cards (params[5].x), then
// wind from frame.globalParams[windSlot]. Used by the colour and shadow
// vertex shaders, so shadows match exactly. tip = sway weight (0 root .. 1 tip).
vec3 veGrassPlace(VeMaterial m, VeGrassClump c, vec3 position, vec4 tangent, vec2 uv, vec4 color, out float tip)
{
    bool cards = m.params[5].x > 0.5;
    vec3 world = cards ? veGrassCardPosition(c, position) : veGrassVertexPosition(c, position, tangent, uv, color.r);
    // Mesh clumps can be wider than a terrain cell: shift each vertex by the
    // ground under it (relative to the root) so the whole clump follows the
    // slope instead of floating on the downhill side and sinking uphill.
    if (cards) world.y += veGrassGroundHeight(m, world.xz) - (c.root.y + 0.03);
    tip = cards ? clamp(position.y, 0.0, 1.0) : uv.y;
    float phase = cards ? veHash12(c.root.xz) : uv.x;

    int windSlot = int(m.params[4].y);
    if (windSlot >= 0) {
        vec4 wind = frame.globalParams[windSlot];
        float w = tip * tip * m.params[4].z;
        float t = frame.time.x;
        // Rolling gusts across the field + per-blade flutter.
        float wave = sin(dot(world.xz, wind.xy) * 0.15 - t * 1.6) * 0.5 + 0.5;
        float flutter = sin(t * 5.0 + phase * 30.0 + world.x * 0.7) * 0.25;
        float bend = ((0.25 + wave * 0.75) * wind.z * 0.045 + flutter * 0.05) * c.height;
        world.xz += wind.xy * bend * w;
        world.y -= abs(bend) * w * 0.3;
    }

    // Benders (ve::GrassBender): blades lean away from objects walking
    // through them, the whole blade from its root, more near the centre.
    for (int i = 0; i < VE_MAX_GRASS_BENDERS; ++i) {
        vec4 b = frame.grassBenders[i];
        if (b.w <= 0.0) continue;
        vec2 away = c.root.xz - b.xz;
        float d = length(away);
        // Feet near the ground at the clump (not someone on a roof above it).
        if (d >= b.w || abs(b.y - c.root.y) > 1.5) continue;
        float lean = smoothstep(0.0, 1.0, 1.0 - d / b.w) * 1.2; // radians, up to ~70 degrees
        vec2 dir = d > 1e-3 ? away / d : vec2(1.0, 0.0);
        vec3 rel = world - c.root;
        float h = max(rel.y, 0.0);
        // Rotate the blade about its root towards `dir` (keeps its length).
        world.xz += dir * h * sin(lean);
        world.y -= h * (1.0 - cos(lean));
    }
    return world;
}

#endif
