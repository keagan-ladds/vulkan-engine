// =============================================================================
// ve_raytracing.glsl - hardware ray tracing (ray queries) against the scene.
//
// Only for shaders that run when the GPU supports ray tracing: material
// shaders get it through their `.rt` variant (marker comment
// `// @ve-ray-tracing`, see cmake/Shaders.cmake), effects load their ray-traced
// shaders only when ve::RayTracingSystem::active().
//
//   veScene            the scene's top-level acceleration structure (set 0, binding 15)
//   veRtGeometries[]   per submesh: vertex / index addresses, material, flags (binding 16)
//   veRtVisible(o, d, tMax)        share of light that gets through (shadow rays): 1 = all, 0 = blocked, leaves in between
//   veRtTrace(o, d, tMax, h)       closest hit: position, normal, albedo, emissive
//   veRtShadeHit(h)                its light: sun (+ shadow ray), ambient, emissive
//
// Alpha-tested materials (StandardMaterial cutout) are tested per candidate
// hit, so leaves and fences cast the right shadows, and translucent ones let
// their share of the light through. Where the mesh has opacity micromaps only
// the edges of leaves get that far; veRtRoughCutouts() are ray flags that take
// the micromap's nearest answer there too. Instances of meshes with
// neither are forced opaque (no candidate loop at all).
//
// !!! Keep in sync with GpuRtGeometry in engine/src/ve/render/GpuTypes.hpp !!!
// =============================================================================
#ifndef VE_RAYTRACING_GLSL
#define VE_RAYTRACING_GLSL

#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

#include "ve.glsl"
#include "ve_indoors.glsl"

#define VE_RT_ALPHA_TEST 1u
#define VE_RT_CONSTANT 2u
#define VE_RT_DOUBLE_SIDED 4u
#define VE_RT_SKIP 8u
#define VE_RT_TRANSLUCENT 16u
#define VE_RT_TERRAIN 32u
// TLAS instance masks (RayTracingSystem): bit 0 = casts shadows, bit 1 = seen by
// reflection / GI rays.
#define VE_RT_MASK_SHADOW 1u
#define VE_RT_MASK_VISIBLE 2u

layout(set = 0, binding = 15) uniform accelerationStructureEXT veScene;

struct VeRtGeometry {
    uvec4 addresses; // xy = vertex buffer address (vertex 0), zw = index buffer address
    uint firstIndex;
    uint material;
    uint flags;      // VE_RT_*
    uint indexCount; // the submesh's indices (3 per triangle)
    vec4 albedo;     // VE_RT_CONSTANT: rgb = albedo
};
layout(set = 0, binding = 16, std430) readonly buffer VeRtGeometryBuffer { VeRtGeometry veRtGeometries[]; };

// ve::Vertex is 17 words: floats position 0-2, normal 3-5, uv 6-7, tangent 8-11, colour 12-15,
// then the four wind weight bytes (16).
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer VeRtVertices { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer VeRtIndices { uint i[]; };

// The geometry record of a hit; the id is clamped to the buffer.
// Clamps like this and the one in veRtTriangle keep vertex fetches inside the
// buffers even for SIMD lanes without a hit: lavapipe (Mesa 25.2) evaluates
// these loads for every lane of a fragment batch, with garbage hit data in
// the lanes whose ray missed, and segfaulted on them.
VeRtGeometry veRtRecord(uint id) { return veRtGeometries[min(id, uint(veRtGeometries.length()) - 1u)]; }

// The three vertex indices of a hit triangle (triangle 0 for a primitive past
// the submesh: see veRtRecord).
uvec3 veRtTriangle(VeRtGeometry g, uint primitive)
{
    VeRtIndices ib = VeRtIndices(g.addresses.zw);
    if (primitive >= g.indexCount / 3u) primitive = 0u;
    uint base = g.firstIndex + primitive * 3u;
    return uvec3(ib.i[base], ib.i[base + 1u], ib.i[base + 2u]);
}

vec2 veRtUV(VeRtVertices vb, uvec3 tri, vec3 w)
{
    vec2 a = vec2(vb.v[tri.x * 17u + 6u], vb.v[tri.x * 17u + 7u]);
    vec2 b = vec2(vb.v[tri.y * 17u + 6u], vb.v[tri.y * 17u + 7u]);
    vec2 c = vec2(vb.v[tri.z * 17u + 6u], vb.v[tri.z * 17u + 7u]);
    return a * w.x + b * w.y + c * w.z;
}

// Texture detail for hit shading: no derivatives in a ray query, so pick a
// mip from the hit distance (secondary rays don't need texture detail).
float veRtLod(float t) { return clamp(log2(max(t, 1.0)) + 1.0, 0.0, 8.0); }

// What a candidate (not yet committed) triangle hit lets through: 1 = nothing
// is there (a cutout's hole, a skipped submesh), 0 = solid. With `light`, a
// translucent surface (a leaf) is in between: the share of light that comes
// out of its other side, as veStandardShadowTransmission gives shadow maps.
// Rays that look for a surface (light = false) find a leaf solid.
float veRtCandidateThrough(rayQueryEXT rq, bool light)
{
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false) + rayQueryGetIntersectionGeometryIndexEXT(rq, false);
    VeRtGeometry g = veRtRecord(id);
    if ((g.flags & VE_RT_SKIP) != 0u) return 1.0;
    bool translucent = light && (g.flags & VE_RT_TRANSLUCENT) != 0u;
    if ((g.flags & VE_RT_ALPHA_TEST) == 0u && !translucent) return 0.0;
    VeMaterial m = materials[g.material];
    uvec3 tri = veRtTriangle(g, rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(rq, false);
    vec2 uv = veRtUV(VeRtVertices(g.addresses.xy), tri, vec3(1.0 - b.x - b.y, b.x, b.y));
    float lod = min(veRtLod(rayQueryGetIntersectionTEXT(rq, false)), 3.0);
    vec4 base = m.params[0];
    if (m.textures[0] != VE_INVALID) base *= veSampleLod(m.textures[0], uv * m.params[3].xy, lod);
    if (m.params[1].w > 0.0 && base.a < m.params[1].w) return 1.0;
    if (!translucent) return 0.0;
    vec4 tr = m.params[11];
    float t = tr.w * (1.0 - m.params[1].y) * veLuminance(base.rgb * tr.rgb);
    if (t > 0.0 && m.textures[15] != VE_INVALID) t *= veSampleLod(m.textures[15], uv, lod).r;
    return clamp(t, 0.0, 0.98);
}

// Whether a candidate hit is a surface a ray that looks for one stops at.
bool veRtCandidateSolid(rayQueryEXT rq) { return veRtCandidateThrough(rq, false) == 0.0; }

// Less than this share of the light left: as good as blocked.
#define VE_RT_DARK 0.02

// The share of light that gets from origin + dir * tMax to `origin`: 1 = nothing
// (with `mask`) in between, 0 = something solid, in between where only leaves are
// (each lets its share of what reaches it through).
float veRtVisible(vec3 origin, vec3 dir, float tMax, uint mask)
{
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin, 0.0, dir, tMax);
    float through = 1.0;
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        through *= veRtCandidateThrough(rq, true);
        if (through < VE_RT_DARK) rayQueryConfirmIntersectionEXT(rq);
    }
    return rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT ? through : 0.0;
}
float veRtVisible(vec3 origin, vec3 dir, float tMax) { return veRtVisible(origin, dir, tMax, VE_RT_MASK_SHADOW); }

// A ray's closest hit.
struct VeRtHit {
    float t;          // distance along the ray
    vec3 position;    // world
    vec3 normal;      // world, unit, facing the ray for double-sided geometry
    vec3 toRay;       // unit, back along the ray
    vec3 albedo;      // linear
    vec3 through;     // linear: the light a translucent surface (leaf) passes on from behind, 0 = none
    vec3 emissive;    // linear, intensity applied
    float roughness;
    float metallic;
    bool frontFace;   // the ray hit the triangle's front (or the geometry is double sided); veRtSeesInside says what a back face means
};

// ve::Terrain's colour at a hit (what terrain.frag blends, coarser: no height
// blend, detail noise or parallax): the vertex's splat layers, then the vertex
// colour. `splat` = the layers' weights, `layers` their indices (8 bits each).
vec3 veRtTerrainAlbedo(VeMaterial m, vec3 P, vec3 base, vec3 splat, uint layers, float t)
{
    uint table = m.textures[1];
    vec3 albedo = base * clamp(1.0 - (splat.x + splat.y + splat.z), 0.0, 1.0);
    for (int c = 0; c < 3; ++c) {
        uint row = (layers >> (8 * c)) & 0xFFu;
        if (splat[c] < 0.01) continue;
        if (table == VE_INVALID || row >= uint(textureSize(veTextures[nonuniformEXT(table)], 0).y)) {
            albedo += base * splat[c];
            continue;
        }
        vec4 t0 = texelFetch(veTextures[nonuniformEXT(table)], ivec2(0, row), 0);
        vec3 tint = texelFetch(veTextures[nonuniformEXT(table)], ivec2(1, row), 0).rgb;
        float biomeColor = texelFetch(veTextures[nonuniformEXT(table)], ivec2(2, row), 0).x;
        vec3 a = base;
        if (t0.x >= 0.0) {
            // (Rock is projected from three sides: its average will do.)
            bool rock = row == uint(m.params[2].y);
            a = veSampleLod(uint(t0.x), P.xz * t0.z, rock ? 16.0 : veRtLod(t) + 3.0).rgb;
            if (biomeColor > 0.0) {
                float average = max(veLuminance(veSampleLod(uint(t0.x), vec2(0.5), 16.0).rgb), 0.02);
                a = mix(a, base * pow(veLuminance(a) / average, 0.6), biomeColor);
            }
        }
        albedo += a * tint * splat[c];
    }
    float shore = smoothstep(0.8, 0.0, P.y - m.params[2].x);
    float rain = int(m.params[1].w) >= 0 ? frame.globalParams[int(m.params[1].w)].x * 0.8 : 0.0;
    return albedo * mix(1.0, 0.55, clamp(max(shore, rain), 0.0, 1.0));
}

// Ray flags for rays that needn't see the exact outline of leaves (veRtTrace):
// with opacity micromaps they never ask the shader, the micro-triangles along
// the outline count as solid or not as a whole. (The number is
// gl_RayFlagsForceOpacityMicromap2StateEXT, whose use would make GPUs without
// the extension reject the shader; there this returns 0.)
uint veRtRoughCutouts() { return frame.rayTracing.w > 1.5 ? 1024u : 0u; }

// Traces `dir` (unit) from `origin` up to tMax; false on a miss. `flags`: 0 or veRtRoughCutouts().
bool veRtTrace(vec3 origin, vec3 dir, float tMax, uint mask, uint flags, out VeRtHit hit)
{
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, flags, mask, origin, 0.0, dir, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT && veRtCandidateSolid(rq))
            rayQueryConfirmIntersectionEXT(rq);
    }
    hit.t = tMax;
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return false;

    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true) + rayQueryGetIntersectionGeometryIndexEXT(rq, true);
    VeRtGeometry g = veRtRecord(id);
    uvec3 tri = veRtTriangle(g, rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
    vec2 bc = rayQueryGetIntersectionBarycentricsEXT(rq, true);
    vec3 w = vec3(1.0 - bc.x - bc.y, bc.x, bc.y);
    VeRtVertices vb = VeRtVertices(g.addresses.xy);
    vec3 n = vec3(0.0);
    vec4 color = vec4(0.0);
    for (int k = 0; k < 3; ++k) {
        uint o = tri[k] * 17u;
        n += vec3(vb.v[o + 3u], vb.v[o + 4u], vb.v[o + 5u]) * w[k];
        color += vec4(vb.v[o + 12u], vb.v[o + 13u], vb.v[o + 14u], vb.v[o + 15u]) * w[k];
    }
    // Normals transform by the inverse transpose: n * mat3(worldToObject).
    n = normalize(n * mat3(rayQueryGetIntersectionWorldToObjectEXT(rq, true)));
    hit.t = rayQueryGetIntersectionTEXT(rq, true);
    hit.position = origin + dir * hit.t;
    hit.frontFace = rayQueryGetIntersectionFrontFaceEXT(rq, true) || (g.flags & VE_RT_DOUBLE_SIDED) != 0u;
    hit.normal = dot(n, dir) > 0.0 && (g.flags & VE_RT_DOUBLE_SIDED) != 0u ? -n : n;
    hit.toRay = -dir;
    hit.through = vec3(0.0);
    hit.emissive = vec3(0.0);
    hit.roughness = 0.8;
    hit.metallic = 0.0;
    if ((g.flags & VE_RT_CONSTANT) != 0u) {
        hit.albedo = g.albedo.rgb;
        return true;
    }
    VeMaterial m = materials[g.material];
    vec2 uv0 = veRtUV(vb, tri, w);
    if ((g.flags & VE_RT_TERRAIN) != 0u) {
        // (terrain.vert's vertex layout: uv.xy and tangent.w = the weights, colour.a = the layers.)
        float w2 = vb.v[tri.x * 17u + 11u] * w.x + vb.v[tri.y * 17u + 11u] * w.y + vb.v[tri.z * 17u + 11u] * w.z;
        hit.albedo = veRtTerrainAlbedo(m, hit.position, color.rgb, vec3(uv0, w2), uint(round(vb.v[tri.x * 17u + 15u])), hit.t);
        hit.roughness = 0.95;
        return true;
    }
    vec2 uv = uv0 * m.params[3].xy;
    float lod = veRtLod(hit.t);
    vec4 base = m.params[0];
    if (m.textures[0] != VE_INVALID) base *= veSampleLod(m.textures[0], uv, lod);
    base *= mix(vec4(1.0), color, m.params[3].z);
    hit.albedo = base.rgb;
    hit.roughness = m.params[1].x;
    hit.metallic = m.params[1].y;
    if ((g.flags & VE_RT_TRANSLUCENT) != 0u) { // (as veStandardTranslucency)
        vec4 tr = m.params[11];
        float t = tr.w * (1.0 - hit.metallic);
        if (m.textures[15] != VE_INVALID) t *= veSampleLod(m.textures[15], uv0, lod).r;
        t = clamp(t, 0.0, 1.0);
        hit.through = hit.albedo * tr.rgb * t;
        hit.albedo *= 1.0 - t;
    }
    vec3 e = m.params[2].rgb * m.params[2].w;
    if (any(greaterThan(e, vec3(0.0))) && m.textures[3] != VE_INVALID) e *= veSampleLod(m.textures[3], uv, lod).rgb;
    hit.emissive = e;
    return true;
}

bool veRtTrace(vec3 origin, vec3 dir, float tMax, uint mask, out VeRtHit hit)
{
    return veRtTrace(origin, dir, tMax, mask, 0u, hit);
}

// Whether a hit is the inside of something the ray started in (a back face
// right next to the origin: the origin was pushed into a wall or the
// ground): it sees nothing lit. A back face further away is shaded as if
// two-sided: a mesh with inside-out parts (low-poly trunks) shouldn't turn black.
bool veRtSeesInside(VeRtHit h) { return !h.frontFace && h.t < 0.3; }

// Light leaving a hit towards the ray's origin: directional lights with a
// shadow ray each, point lights in range (a hard shadow ray for shadowed
// ones), the ambient (the hemisphere's, or the room's: veIndoorAmbient),
// emissive. Highlights are left out, except that a metal, which has nothing
// else, spreads the lights' over the hemisphere and mirrors the ambient. A
// translucent surface also passes on the light from behind it.
vec3 veRtShadeHit(VeRtHit h)
{
    if (veRtSeesInside(h)) return vec3(0.0);
    if (!h.frontFace) h.normal = -h.normal;
    vec3 diffuse = h.albedo * (1.0 - h.metallic);
    vec3 front = diffuse + h.albedo * (h.metallic * 0.45); // (0.45: about what a rough lobe returns, averaged over the views)
    bool translucent = h.through != vec3(0.0);
    vec3 c = h.emissive;
    for (uint i = 0u; i < frame.lightCounts.x; ++i) {
        VeDirectionalLight L = lights.directional[i];
        vec3 l = -L.direction.xyz;
        float ndl = dot(h.normal, l);
        if (ndl <= 0.0 && !translucent) continue;
        float vis = L.shadow.x < 0 ? 1.0 : veRtVisible(h.position + h.normal * (ndl < 0.0 ? -0.05 : 0.05), l, 1e4);
        c += (ndl < 0.0 ? h.through : front) / VE_PI * L.color.rgb * (abs(ndl) * vis);
    }
    for (uint i = 0u; i < frame.lightCounts.y; ++i) {
        VePointLight L = lights.point[i];
        vec3 toLight = L.positionRange.xyz - h.position;
        float dist = length(toLight);
        if (dist >= L.positionRange.w || dist < 1e-3) continue;
        vec3 l = toLight / dist;
        float ndl = dot(h.normal, l);
        if (ndl <= 0.0 && !translucent) continue;
        float r = dist / L.positionRange.w;
        float window = clamp(1.0 - r * r * r * r, 0.0, 1.0);
        float atten = window * window / (dist * dist + 1.0);
        float vis = L.shadow.z != 0 ? veRtVisible(h.position + h.normal * (ndl < 0.0 ? -0.05 : 0.05), l, max(dist - 0.1, 0.0)) : 1.0;
        c += (ndl < 0.0 ? h.through : front) / VE_PI * L.color.rgb * veSpotColor(L, l) * (abs(ndl) * atten * vis);
    }
    vec3 hemi = mix(frame.ambientGround.rgb, frame.ambientSky.rgb, h.normal.y * 0.5 + 0.5);
    c += veIndoorAmbient(h.position, h.normal, hemi) * diffuse;
    if (h.metallic > 0.0) {
        vec3 R = reflect(-h.toRay, h.normal);
        c += veIndoorAmbient(h.position, R, mix(frame.ambientGround.rgb, frame.ambientSky.rgb, R.y * 0.5 + 0.5)) * h.albedo * h.metallic;
    }
    if (translucent)
        c += veIndoorAmbient(h.position, -h.normal, mix(frame.ambientSky.rgb, frame.ambientGround.rgb, h.normal.y * 0.5 + 0.5)) * h.through;
    return c;
}

// Distance to the first solid thing (with the shadow mask) between `origin`
// and origin + dir * tMax, or -1 when there is none. `cutout` says whether it
// was alpha-tested geometry (leaves, reeds), where rays a few cm apart can
// differ. `through` is the share of light that gets by (veRtVisible: 0 with a
// solid thing); below 1 with nothing solid, the first leaf's distance is returned.
float veRtOccluder(vec3 origin, vec3 dir, float tMax, out bool cutout, out float through)
{
    through = 1.0;
    float leaf = tMax;
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, gl_RayFlagsTerminateOnFirstHitEXT, VE_RT_MASK_SHADOW, origin, 0.0, dir, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        float t = veRtCandidateThrough(rq, true);
        if (t == 1.0) continue;
        through *= t;
        leaf = min(leaf, rayQueryGetIntersectionTEXT(rq, false));
        if (through < VE_RT_DARK) rayQueryConfirmIntersectionEXT(rq);
    }
    cutout = through < 1.0;
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return cutout ? leaf : -1.0;
    through = 0.0;
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true) + rayQueryGetIntersectionGeometryIndexEXT(rq, true);
    cutout = (veRtRecord(id).flags & VE_RT_ALPHA_TEST) != 0u;
    return rayQueryGetIntersectionTEXT(rq, true);
}

// A hard shadow ray that treats cutouts (leaves, reed screens) as solid: no
// alpha test, much cheaper. For soft, low-frequency terms (ambient bounce
// visibility, fog) where the detail is lost anyway.
float veRtVisibleCoarse(vec3 origin, vec3 dir, float tMax)
{
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, VE_RT_MASK_SHADOW,
                          origin, 0.0, dir, tMax);
    while (rayQueryProceedEXT(rq)) {}
    return rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

// Visibility of an area light from `origin`: the fraction of rays reaching a
// disc facing the point, around `centre` (a point for local lights;
// origin + l for directional ones, `directional` true) with radius `radius`
// (in the same units: tan of the angular radius for directional lights),
// spanned by T and B. `footprint` is a pixel's size at the point (m).
// Adaptive, so most pixels cost one ray and only penumbrae pay for more:
// - The first ray goes through the disc at 0.7 of its radius. If it gets
//   through, the point counts as lit (rays towards the sky are the expensive
//   ones; the first ray's point on the disc turns every frame, so the outer
//   half of a penumbra still darkens on average).
// - If it's blocked and the penumbra a caster that far away throws is
//   narrower than a pixel, the shadow is hard here: done.
// - Otherwise a second ray through the opposite side of the disc (a cheap
//   one that ignores alpha when solid geometry stopped the first). Both
//   blocked: shadowed. Both through the same leaf: in its shadow, lit by
//   what it lets through.
// - Otherwise the point is in a penumbra: two more rays inside the disc, and
//   the average of all four.
// The pattern turns per pixel and frame (`n0`) for temporal AA to average the
// rest, so penumbrae are smooth instead of one-ray noise.
float veRtSoftShadow(vec3 origin, vec3 centre, bool directional, vec3 T, vec3 B, float radius, float n0, float footprint)
{
    float theta = 6.2831853 * fract(n0 + fract(frame.time.z * 0.6180340));
    float lit = 0.0;
    for (int k = 0; k < 4; ++k) {
        // k 0, 1: opposite points at 0.7 of the radius; k 2, 3: at 0.35 and 0.87, turned 137 degrees apart.
        float r = k < 2 ? 0.7 : sqrt((float(k - 2) + 0.5) * 0.5);
        float phi = theta + (k < 2 ? float(k) * 3.1415927 : float(k - 2) * 2.3999632 + 0.5);
        vec3 d = centre + (T * cos(phi) + B * sin(phi)) * (r * radius) - origin;
        float len = length(d);
        vec3 dir = d / max(len, 1e-6);
        // (Local lights: stop just short of the light, so whatever holds it, e.g. a torch head, doesn't count.)
        float tMax = directional ? 1e4 : max(len - 0.05, 0.0);
        if (k > 0) {
            float v = veRtVisible(origin, dir, tMax);
            if (k == 1 && abs(v - lit) < 0.1) return 0.5 * (v + lit);
            lit += v;
            continue;
        }
        bool cutout;
        float t = veRtOccluder(origin, dir, tMax, cutout, lit);
        if (t < 0.0) return 1.0;
        // Penumbra width at the receiver from a caster at distance t.
        float w = 2.0 * radius * (directional ? t : t / max(len - t, 1e-3));
        if (w <= footprint) return lit;
        if (!cutout) {
            vec3 d1 = centre - (T * cos(phi) + B * sin(phi)) * (r * radius) - origin;
            if (veRtVisibleCoarse(origin, normalize(d1), directional ? 1e4 : max(length(d1) - 0.05, 0.0)) == 0.0) return 0.0;
            lit = 1.0;
            k = 1; // the opposite ray got through: penumbra
        }
    }
    return lit * 0.25;
}

// A pixel's size (m) at view depth `viewDepth`.
float veRtPixelFootprint(float viewDepth) { return viewDepth * 2.0 / (abs(frame.proj[1][1]) * frame.screenSize.y); }

// Directional light `i`'s ray-traced visibility at surface point P (normal N),
// soft across the sun's disc (frame.rayTracing.x = tan of its angular radius):
// penumbrae grow with distance from the caster.
float veRtDirectionalShadow(uint i, vec3 P, vec3 N, float viewDepth)
{
    vec3 l = -lights.directional[i].direction.xyz;
    vec3 T = normalize(abs(l.y) < 0.99 ? cross(l, vec3(0.0, 1.0, 0.0)) : cross(l, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(l, T);
#ifdef VE_FRAGMENT_STAGE
    float n0 = veInterleavedGradientNoise(gl_FragCoord.xy);
#else
    float n0 = fract(sin(dot(P, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
#endif
    // Offset off the surface: rays start from what was rasterised, which can
    // differ from the (coarser LOD, unmorphed terrain) acceleration structure
    // by a few cm, more far away.
    float bias = frame.rayTracing.y * (1.0 + viewDepth * 0.02);
    vec3 origin = P + N * bias + l * bias;
    return veRtSoftShadow(origin, origin + l, true, T, B, frame.rayTracing.x, n0, veRtPixelFootprint(viewDepth));
}

#ifdef VE_FRAGMENT_STAGE
// `v` of the pixel beside this one in its 2x2 block (x), below or above it (y).
#define VE_QUAD_X(v) ((v) + ((int(gl_FragCoord.x) & 1) == 0 ? 1.0 : -1.0) * dFdxFine(v))
#define VE_QUAD_Y(v) ((v) + ((int(gl_FragCoord.y) & 1) == 0 ? 1.0 : -1.0) * dFdyFine(v))

// veRtDirectionalShadow for a full-screen pass, where the pixels of each 2x2
// block can share their rays. Each asks for another part of the sun's disc; in
// a penumbra wider than the block its answer is the average with those
// neighbours that lie in the same penumbra, and only a pixel without any (a
// blade of grass) traces a second ray. Closer to the whole disc's answer than
// veRtSoftShadow's up to four rays a pixel, for little more than one.
// Call it for every pixel, also those with nothing to ask (`wanted` false:
// returns 1), outside of any branch.
float veRtDirectionalShadowShared(uint i, vec3 P, vec3 N, float viewDepth, bool wanted)
{
    vec3 l = -lights.directional[i].direction.xyz;
    vec3 T = normalize(abs(l.y) < 0.99 ? cross(l, vec3(0.0, 1.0, 0.0)) : cross(l, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(l, T);
    float radius = frame.rayTracing.x;
    // This pixel's quarter of the disc: a ring of its own, turned 90 degrees from the next; another one every frame.
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    int k = ((pixel.x & 1) + (pixel.y & 1) * 2 + int(frame.time.z)) & 3;
    float theta = 6.2831853 * fract(veInterleavedGradientNoise(vec2(pixel / 2)) + fract(frame.time.z * 0.6180340)) + float(k) * 1.5707963;
    vec3 towards = T * cos(theta) + B * sin(theta);
    float bias = frame.rayTracing.y * (1.0 + viewDepth * 0.02); // (as veRtDirectionalShadow)
    vec3 origin = P + N * bias + l * bias;
    // x what gets through, y the penumbra's width in m (1e6 = nothing in the way), z = 1 for a pixel that asked
    vec3 mine = vec3(1.0, 1e6, 0.0);
    bool cutout = false;
    if (wanted) {
        float t = veRtOccluder(origin, normalize(l + towards * (sqrt((float(k) + 0.5) * 0.25) * radius)), 1e4, cutout, mine.x);
        mine.yz = vec2(t < 0.0 ? 1e6 : min(2.0 * radius * t, 1e5), 1.0);
    }
    vec3 beside = VE_QUAD_X(mine), above = VE_QUAD_Y(mine), across = VE_QUAD_Y(beside);
    vec3 besideAt = VE_QUAD_X(P), aboveAt = VE_QUAD_Y(P), acrossAt = VE_QUAD_Y(besideAt);
    if (!wanted) return 1.0;
    if (mine.y <= veRtPixelFootprint(viewDepth)) return mine.x; // hard here
    vec3 other[3] = vec3[](beside, above, across), at[3] = vec3[](besideAt, aboveAt, acrossAt);
    float sum = mine.x, count = 1.0;
    for (int j = 0; j < 3; ++j) {
        // Seen from the sun, well inside the penumbra it or this one is in.
        vec3 away = at[j] - P;
        float along = dot(away, l), width = min(mine.y, other[j].y);
        if (other[j].z < 0.5 || dot(away, away) - along * along > width * width * 0.25 || abs(along) * radius > 0.1 * width) continue;
        sum += other[j].x;
        count += 1.0;
    }
    if (count > 1.5) return sum / count;
    if (mine.y > 5e5) return 1.0;
    // Alone: one more, through the other side of the disc.
    vec3 dir = normalize(l - towards * (sqrt((float(3 - k) + 0.5) * 0.25) * radius));
    return 0.5 * (mine.x + (cutout ? veRtVisible(origin, dir, 1e4) : veRtVisibleCoarse(origin, dir, 1e4)));
}
#endif

// Point light L's ray-traced visibility at surface point P (normal N), soft
// across its source disc (radius L.shadow.w, facing P): sharp where shadows
// touch the caster, softer away from it.
float veRtPointShadow(VePointLight L, vec3 P, vec3 N)
{
    vec3 toLight = L.positionRange.xyz - P;
    float dist = length(toLight);
    if (dist < 1e-3) return 1.0;
    vec3 l = toLight / dist;
    vec3 T = normalize(abs(l.y) < 0.99 ? cross(l, vec3(0.0, 1.0, 0.0)) : cross(l, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(l, T);
#ifdef VE_FRAGMENT_STAGE
    float n0 = veInterleavedGradientNoise(gl_FragCoord.xy + 17.0);
#else
    float n0 = fract(sin(dot(P, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
#endif
    float viewDepth = abs(dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz));
    float bias = frame.rayTracing.y * (1.0 + viewDepth * 0.02);
    vec3 origin = P + N * bias + l * bias;
    return veRtSoftShadow(origin, L.positionRange.xyz, false, T, B, intBitsToFloat(L.shadow.w), n0, veRtPixelFootprint(viewDepth));
}

#endif // VE_RAYTRACING_GLSL
