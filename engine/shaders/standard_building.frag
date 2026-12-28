#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
// =============================================================================
// standard_building.frag - buildings from shared textures: a tiling (or trim
// sheet) surface that has come off in places and shows a second one under it,
// with vertex-painted dirt, wear and wetness. Many houses share the textures;
// what makes each its own is its paint (4 bytes a vertex) and its decals.
//
//   {
//     "version": 1,
//     "fragmentShader": "standard_building.frag",
//     "albedo": "...", "normal": "...", "metallicRoughness": "...", "occlusion": "...",  // the surface: plaster, a trim sheet
//     "height": "textures/brick_height.png",            // relief of what is under it (1 = its face, 0 = deepest)
//     "parallaxDepth": 0.035,                           // m from the surface down to that map's 0
//     "parallaxShadow": 1.0,
//     "textures": [
//       {"slot": 5, "path": "textures/brick_albedo.jpg"},   // under the surface; none = the surface never comes off
//       {"slot": 6, "path": "textures/brick_normal.jpg"},   // optional
//       {"slot": 7, "path": "textures/brick_orm.jpg", "srgb": false},    // optional: occlusion, roughness, metallic
//       {"slot": 8, "path": "textures/wear_mask.png", "srgb": false}     // optional: R breakup, G slow variation
//     ],
//     "params": [
//       {"slot": 4, "value": [1, 1, 1, 0.8]},           // strengths: dirt, wear, wet, mask breakup
//       {"slot": 5, "value": [0.18, 0.14, 0.1, 0.95]},  // dirt colour (linear), dirt roughness
//       {"slot": 6, "value": [1, 1, 0.02, 1]},          // under: UV scale xy, surface thickness (m), normal strength
//       {"slot": 7, "value": [0.5, 6, 0.65, 0.2]},      // mask UV scale, edge sharpness, wet darkening, wet roughness
//       {"slot": 8, "value": [0.15, 0.11, 0, 0]}        // slow variation: strength, repeats per metre
//     ]
//   }
//
// Vertex colour = the paint, as in standard_painted.frag: R dirt, G wear, B
// wetness, A baked ambient occlusion (1 = open). 0 = clean: fill the colour
// attribute with black before painting (a mesh without colours is all paint).
//
// Texture coordinates: the mesh's one UV set, best laid out in metres. The
// surface is tiled by uvScale, the layer under it by params[6].xy, the mask by
// params[7].x, all straight from the mesh's UVs: one sample a texture, where
// standard_painted.frag's world-space overlays take up to three.
//
// Relief. Where the surface has come off, the view ray is followed down past
// its broken edge (params[6].z thick) onto the layer below and into that
// layer's own height map. The edge hides and shades what lies behind it. Pixels
// where nothing is worn, or whose relief would be under a pixel deep, skip all
// of it, and those with the surface whole never read the layer below.
//
// params 0-3, 10, 12 and textures 0-4, 14 are StandardMaterial's, except that
// the parallax depth (params[12].z) counts from the surface to the bottom of
// the lower layer's relief, and the vertex colour never tints. Translucency,
// retro-reflection and glass are standard.frag's only.
// =============================================================================
#include "ve_lighting.glsl"
#include "ve_parallax.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in vec4 inColor;
layout(location = 5) flat in float inLodFade;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer; // thin G-buffer (see ve.glsl)
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

// What the relief needs to know, in the mesh's own texture coordinates.
struct Wall {
    uint mask, height;     // textures (VE_INVALID = none)
    float maskScale;       // repeats of the mask per UV unit
    vec2 underScale;       // repeats of the lower layer per UV unit
    float wear;            // painted wear here (0..1)
    float breakup, sharp;  // how the mask breaks it up
    float thickness;       // of the surface, as a fraction of the whole depth
    vec2 dx, dy;           // screen derivatives of the mesh's UVs (LOD bias applied)
};

// Painted amount -> mask with broken-up edges: where the mask texture is high
// the paint "arrives" first. 0 stays 0 and 1 stays 1.
float paintMask(float painted, float grunge, float breakup, float sharpness)
{
    float t = painted * (1.0 + breakup) - breakup * (1.0 - grunge);
    return clamp((t - 0.5) * sharpness + 0.5, 0.0, 1.0);
}

// How far the surface has come off at a point: 0 = whole, 1 = gone.
float wallOpen(Wall w, vec2 uv)
{
    float grunge = w.mask != VE_INVALID ? veSampleGrad(w.mask, uv * w.maskScale, w.dx * w.maskScale, w.dy * w.maskScale).r : 0.5;
    return paintMask(w.wear, grunge, w.breakup, w.sharp);
}

// Depth below the surface at a point, as a fraction of the whole depth.
float wallDepth(Wall w, vec2 uv)
{
    float open = wallOpen(w, uv);
    if (open <= 0.0) return 0.0;
    float relief = w.height != VE_INVALID ? 1.0 - veParallaxHeight(w.height, uv * w.underScale, w.dx * w.underScale, w.dy * w.underScale) : 0.0;
    return open * (w.thickness + (1.0 - w.thickness) * relief);
}

void main()
{
    // Derivatives (decals, texture LODs): here, before any discard.
    vec3 dPdx = dFdx(inWorldPos), dPdy = dFdy(inWorldPos);
    vec2 duvdx = dFdx(inUV), duvdy = dFdy(inUV);
    veLodDither(inLodFade);
    VeMaterial m = veMaterial();
    float bias = exp2(frame.jitter.z); // (veSample's LOD bias: sharper while upscaling)
    vec2 uv = inUV;

    vec3 Ng = dot(inNormal, inNormal) > 1e-12 ? normalize(inNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) Ng = -Ng;

    // ---- Where the surface has come off, and what the ray meets there --------------
    vec4 strength = m.params[4];
    vec3 painted = clamp(inColor.rgb, 0.0, 1.0);
    Wall w;
    w.mask = m.textures[8];
    w.height = m.textures[14];
    w.maskScale = m.params[7].x > 0.0 ? m.params[7].x : 0.5;
    w.underScale = vec2(m.params[6].x > 0.0 ? m.params[6].x : 1.0, m.params[6].y > 0.0 ? m.params[6].y : 1.0);
    w.wear = painted.g * strength.y;
    w.breakup = w.mask != VE_INVALID ? clamp(strength.w, 0.0, 1.0) : 0.0;
    w.sharp = m.params[7].y > 0.0 ? max(m.params[7].y, 1.0) : 3.0;
    w.dx = duvdx * bias;
    w.dy = duvdy * bias;
    float open = 0.0;           // 0 = the surface, 1 = the layer below
    vec3 edgeTilt = vec3(0.0);  // how the broken edge bends the normal
    if (w.wear > 0.0 && m.textures[5] != VE_INVALID) {
        float depth = m.params[12].z;
        float detail = depth > 0.0 && !veIsCapture() ? veParallaxDetail(inWorldPos, depth) : 0.0;
        w.thickness = depth > 0.0 ? clamp(m.params[6].z / depth, 0.0, 1.0) : 1.0;
        depth *= detail;
        vec3 gu, gv;
        if (depth > 0.0 && veParallaxGradients(dPdx, dPdy, duvdx, duvdy, Ng, gu, gv)) {
            // As veParallax, through the broken surface and the layer below in one field.
            vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
            float ndv = dot(Ng, V);
            float f = 0.0, field = wallDepth(w, uv);
            if (field > 0.0 && ndv > 0.0) {
                vec2 slide = -vec2(dot(gu, V), dot(gv, V)) * (depth / max(ndv, 0.15));
                int steps = int(mix(24.0, 8.0, ndv));
                float layer = 1.0 / float(steps), fPrev = 0.0, fieldPrev = field;
                for (int i = 0; i < steps && f < field; ++i) {
                    fPrev = f;
                    fieldPrev = field;
                    f += layer;
                    field = wallDepth(w, uv + slide * f);
                }
                float before = fieldPrev - fPrev, after = field - f;
                f = mix(fPrev, f, clamp(before / max(before - after, 1e-5), 0.0, 1.0));
                uv += slide * f;
                // The relief shades itself from the sun.
                vec3 L = -lights.directional[0].direction.xyz;
                float ndl = dot(Ng, L);
                float shade = m.params[12].w * detail;
                if (shade > 0.0 && frame.lightCounts.x > 0u && ndl > 0.0 && f > 0.0) {
                    vec2 up = vec2(dot(gu, L), dot(gv, L)) * (depth / max(ndl, 0.15));
                    const int kSteps = 6;
                    float above = 0.0;
                    for (int i = 1; i <= kSteps; ++i) {
                        float t = float(i) / float(kSteps);
                        above = max(above, (f * (1.0 - t) - wallDepth(w, uv + up * f * t)) * (1.0 - float(i - 1) / float(kSteps)));
                    }
                    // Fully hidden behind a centimetre of ridge.
                    veSun0SelfShadow = 1.0 - shade * clamp(above * depth / 0.01, 0.0, 1.0);
                }
            }
            open = wallOpen(w, uv);
            if (open > 0.0 && open < 1.0) { // the edge itself: its slope
                vec2 e = max(vec2(0.001), max(abs(duvdx), abs(duvdy)));
                float hu = wallOpen(w, uv - vec2(e.x, 0.0)) - wallOpen(w, uv + vec2(e.x, 0.0));
                float hv = wallOpen(w, uv - vec2(0.0, e.y)) - wallOpen(w, uv + vec2(0.0, e.y));
                vec3 slope = w.thickness * depth * (hu / (2.0 * e.x) * gu + hv / (2.0 * e.y) * gv);
                edgeTilt = slope / max(1.0, length(slope));
            }
        } else {
            open = wallOpen(w, uv);
        }
    }
    // The broken edge is the surface's own material down to half its depth.
    float under = smoothstep(0.35, 0.65, open);

    // ---- The two surfaces ------------------------------------------------------------
    vec3 T = inTangent.xyz - Ng * dot(Ng, inTangent.xyz);
    T = dot(T, T) > 1e-10 ? normalize(T) : normalize(cross(Ng, abs(Ng.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    mat3 tbn = mat3(T, cross(Ng, T) * inTangent.w, Ng);
    vec4 base = m.params[0];
    vec3 tn = vec3(0.0, 0.0, 1.0);
    vec3 orm = vec3(1.0, m.params[1].x, m.params[1].y);
    if (under < 1.0) {
        vec2 s = m.params[3].xy, suv = uv * s, sx = w.dx * s, sy = w.dy * s;
        if (m.textures[0] != VE_INVALID) base *= veSampleGrad(m.textures[0], suv, sx, sy);
        if (m.textures[1] != VE_INVALID) {
            tn = veUnpackNormal(veSampleGrad(m.textures[1], suv, sx, sy));
            tn.xy *= m.params[1].z;
        }
        if (m.textures[2] != VE_INVALID) orm.yz *= veSampleGrad(m.textures[2], suv, sx, sy).gb;
        if (m.textures[4] != VE_INVALID) orm.x = veSampleGrad(m.textures[4], suv, sx, sy).r;
    }
    float cutoff = m.params[1].w;
    if (cutoff > 0.0 && base.a < cutoff) discard;
    if (under > 0.0) {
        vec2 s = w.underScale, suv = uv * s, sx = w.dx * s, sy = w.dy * s;
        vec3 un = vec3(0.0, 0.0, 1.0);
        if (m.textures[6] != VE_INVALID) {
            un = veUnpackNormal(veSampleGrad(m.textures[6], suv, sx, sy));
            un.xy *= m.params[6].w > 0.0 ? m.params[6].w : 1.0;
        }
        vec3 uorm = m.textures[7] != VE_INVALID ? veSampleGrad(m.textures[7], suv, sx, sy).rgb : vec3(1.0, 0.9, 0.0);
        base.rgb = mix(base.rgb, veSampleGrad(m.textures[5], suv, sx, sy).rgb, under);
        tn = mix(tn, un, under);
        orm = mix(orm, uorm, under);
    }

    VeSurface s;
    s.position = inWorldPos;
    s.normal = normalize(normalize(tbn * tn) - edgeTilt);
    s.albedo = base.rgb;
    s.roughness = orm.y;
    s.metallic = orm.z;
    s.ao = orm.x * clamp(inColor.a, 0.0, 1.0); // (alpha: baked per vertex)
    s.microShadow = 0.0;
    s.emissive = m.params[2].rgb * m.params[2].w;
    if (m.textures[3] != VE_INVALID) s.emissive *= veSampleGrad(m.textures[3], uv * m.params[3].xy, w.dx * m.params[3].xy, w.dy * m.params[3].xy).rgb;

    // ---- Slow variation, so the tiling doesn't show, then dirt, then water -------------
    if (m.params[8].x > 0.0 && w.mask != VE_INVALID) {
        // (World space, along the wall: two houses side by side differ.)
        float k = m.params[8].y > 0.0 ? m.params[8].y : 0.11;
        vec3 P = inWorldPos * k, Px = dPdx * k, Py = dPdy * k, A = abs(Ng);
        float g = A.y > max(A.x, A.z) ? veSampleGrad(w.mask, P.xz, Px.xz, Py.xz).g
                                      : veSampleGrad(w.mask, vec2(P.x + P.z, P.y), vec2(Px.x + Px.z, Px.y), vec2(Py.x + Py.z, Py.y)).g;
        s.albedo *= 1.0 + m.params[8].x * (2.0 * g - 1.0);
    }
    if (painted.r * strength.x + painted.b * strength.z > 0.0) {
        float grunge = w.mask != VE_INVALID ? veSampleGrad(w.mask, uv * w.maskScale, w.dx * w.maskScale, w.dy * w.maskScale).r : 0.5;
        float dirt = clamp(paintMask(painted.r, 1.0 - grunge, w.breakup, min(w.sharp, 2.0)) * strength.x, 0.0, 1.0);
        vec4 dp = m.params[5] == vec4(0.0) ? vec4(0.16, 0.12, 0.09, 0.95) : m.params[5];
        s.albedo = mix(s.albedo, dp.rgb, dirt);
        s.roughness = mix(s.roughness, dp.w, dirt);
        s.metallic *= 1.0 - dirt;
        s.ao *= mix(1.0, 0.85, dirt);
        float wet = clamp(painted.b * (1.0 + w.breakup) - w.breakup * grunge, 0.0, 1.0) * strength.z;
        s.albedo *= 1.0 - clamp(m.params[7].z, 0.0, 1.0) * mix(0.4, 1.0, s.roughness) * wet;
        s.roughness = mix(s.roughness, m.params[7].w, wet);
        s.normal = normalize(mix(s.normal, Ng, wet * 0.8)); // a film of water fills the bumps
    }

    // Decals (cracks, bullet holes, posters) on top of the paint.
    veApplyDecals(s, Ng, dPdx, dPdy, ~floatBitsToUint(m.params[3].w));

    vec3 color = veEvaluateLighting(s);
    outColor = veIsCapture() ? veCaptureColor(s.emissive, inWorldPos) : vec4(color, base.a);
    outGBuffer = veGBuffer(s.normal, s.roughness);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
