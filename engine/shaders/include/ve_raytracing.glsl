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
//   veRtVisible(o, d, tMax)        1 if nothing blocks the ray (shadow rays)
//   veRtTrace(o, d, tMax, h)       closest hit: position, normal, albedo, emissive
//   veRtShadeHit(h)                its light: sun (+ shadow ray), ambient, emissive
//
// Alpha-tested materials (StandardMaterial cutout) are tested per candidate
// hit, so leaves and fences cast the right shadows. Instances of meshes with
// no alpha-tested submesh are forced opaque (no candidate loop at all).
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

// Whether a candidate (not yet committed) triangle hit is solid: alpha-tested
// geometry samples its material's alpha (StandardMaterial layout).
bool veRtCandidateSolid(rayQueryEXT rq)
{
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false) + rayQueryGetIntersectionGeometryIndexEXT(rq, false);
    VeRtGeometry g = veRtRecord(id);
    if ((g.flags & VE_RT_SKIP) != 0u) return false;
    if ((g.flags & VE_RT_ALPHA_TEST) == 0u) return true;
    VeMaterial m = materials[g.material];
    float cutoff = m.params[1].w;
    if (cutoff <= 0.0) return true;
    uvec3 tri = veRtTriangle(g, rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(rq, false);
    vec2 uv = veRtUV(VeRtVertices(g.addresses.xy), tri, vec3(1.0 - b.x - b.y, b.x, b.y)) * m.params[3].xy;
    float alpha = m.params[0].a;
    if (m.textures[0] != VE_INVALID)
        alpha *= veSampleLod(m.textures[0], uv, min(veRtLod(rayQueryGetIntersectionTEXT(rq, false)), 3.0)).a;
    return alpha >= cutoff;
}

// 1 if nothing (with `mask`) lies between `origin` and origin + dir * tMax, else 0.
float veRtVisible(vec3 origin, vec3 dir, float tMax, uint mask)
{
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin, 0.0, dir, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT && veRtCandidateSolid(rq))
            rayQueryConfirmIntersectionEXT(rq);
    }
    return rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}
float veRtVisible(vec3 origin, vec3 dir, float tMax) { return veRtVisible(origin, dir, tMax, VE_RT_MASK_SHADOW); }

// A ray's closest hit.
struct VeRtHit {
    float t;          // distance along the ray
    vec3 position;    // world
    vec3 normal;      // world, unit, facing the ray for double-sided geometry
    vec3 albedo;      // linear
    vec3 emissive;    // linear, intensity applied
    float roughness;
    float metallic;
    bool frontFace;   // the ray hit the triangle's front (or the geometry is double sided); veRtSeesInside says what a back face means
};

// Traces `dir` (unit) from `origin` up to tMax; false on a miss.
bool veRtTrace(vec3 origin, vec3 dir, float tMax, uint mask, out VeRtHit hit)
{
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, gl_RayFlagsNoneEXT, mask, origin, 0.0, dir, tMax);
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
    hit.emissive = vec3(0.0);
    hit.roughness = 0.8;
    hit.metallic = 0.0;
    if ((g.flags & VE_RT_CONSTANT) != 0u) {
        hit.albedo = g.albedo.rgb;
        return true;
    }
    VeMaterial m = materials[g.material];
    vec2 uv = veRtUV(vb, tri, w) * m.params[3].xy;
    float lod = veRtLod(hit.t);
    vec4 base = m.params[0];
    if (m.textures[0] != VE_INVALID) base *= veSampleLod(m.textures[0], uv, lod);
    base *= mix(vec4(1.0), color, m.params[3].z);
    hit.albedo = base.rgb;
    hit.roughness = m.params[1].x;
    hit.metallic = m.params[1].y;
    vec3 e = m.params[2].rgb * m.params[2].w;
    if (any(greaterThan(e, vec3(0.0))) && m.textures[3] != VE_INVALID) e *= veSampleLod(m.textures[3], uv, lod).rgb;
    hit.emissive = e;
    return true;
}

// Light leaving a hit towards the ray's origin (diffuse only): directional
// lights with a shadow ray each, point lights in range (a hard shadow ray for
// shadowed ones), the ambient (the hemisphere's, or the room's: veIndoorAmbient), emissive.
// Whether a hit is the inside of something the ray started in (a back face
// right next to the origin: the origin was pushed into a wall or the
// ground): it sees nothing lit. A back face further away is shaded as if
// two-sided: a mesh with inside-out parts (low-poly trunks) shouldn't turn black.
bool veRtSeesInside(VeRtHit h) { return !h.frontFace && h.t < 0.3; }

vec3 veRtShadeHit(VeRtHit h)
{
    if (veRtSeesInside(h)) return vec3(0.0);
    if (!h.frontFace) h.normal = -h.normal;
    vec3 diffuse = h.albedo * (1.0 - h.metallic);
    vec3 c = h.emissive;
    for (uint i = 0u; i < frame.lightCounts.x; ++i) {
        VeDirectionalLight L = lights.directional[i];
        vec3 l = -L.direction.xyz;
        float ndl = dot(h.normal, l);
        if (ndl <= 0.0) continue;
        float vis = L.shadow.x < 0 ? 1.0 : veRtVisible(h.position + h.normal * 0.05, l, 1e4);
        c += diffuse / VE_PI * L.color.rgb * (ndl * vis);
    }
    for (uint i = 0u; i < frame.lightCounts.y; ++i) {
        VePointLight L = lights.point[i];
        vec3 toLight = L.positionRange.xyz - h.position;
        float dist = length(toLight);
        if (dist >= L.positionRange.w || dist < 1e-3) continue;
        vec3 l = toLight / dist;
        float ndl = dot(h.normal, l);
        if (ndl <= 0.0) continue;
        float r = dist / L.positionRange.w;
        float window = clamp(1.0 - r * r * r * r, 0.0, 1.0);
        float atten = window * window / (dist * dist + 1.0);
        float vis = L.shadow.z != 0 ? veRtVisible(h.position + h.normal * 0.05, l, max(dist - 0.1, 0.0)) : 1.0;
        c += diffuse / VE_PI * L.color.rgb * veSpotColor(L, l) * (ndl * atten * vis);
    }
    vec3 hemi = mix(frame.ambientGround.rgb, frame.ambientSky.rgb, h.normal.y * 0.5 + 0.5);
    return c + veIndoorAmbient(h.position, h.normal, hemi) * diffuse;
}

// Distance to the first solid thing (with the shadow mask) between `origin`
// and origin + dir * tMax, or -1 when there is none. `cutout` says whether it
// was alpha-tested geometry (leaves, reeds), where rays a few cm apart can
// differ.
float veRtOccluder(vec3 origin, vec3 dir, float tMax, out bool cutout)
{
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, veScene, gl_RayFlagsTerminateOnFirstHitEXT, VE_RT_MASK_SHADOW, origin, 0.0, dir, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT && veRtCandidateSolid(rq))
            rayQueryConfirmIntersectionEXT(rq);
    }
    cutout = false;
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return -1.0;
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
//   blocked: shadowed.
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
            lit += veRtVisible(origin, dir, tMax);
            if (k == 1 && lit == 0.0) return 0.0;
            continue;
        }
        bool cutout;
        float t = veRtOccluder(origin, dir, tMax, cutout);
        if (t < 0.0) return 1.0;
        // Penumbra width at the receiver from a caster at distance t.
        float w = 2.0 * radius * (directional ? t : t / max(len - t, 1e-3));
        if (w <= footprint) return 0.0;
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
