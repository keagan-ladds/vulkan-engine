// =============================================================================
// ve_parallax.glsl - parallax occlusion mapping: depth faked in a flat surface
// from a height map (StandardMaterial::setParallax, Decal::parallaxDepth).
//
// The view ray through a point of the surface is followed down into a height
// field that lies under the surface: the height map's 1 (white) is the surface
// itself and 0 (black) is `depth` metres below it. Where the ray meets the field
// is the point the pixel shows, so its texture coordinates are moved there: a
// hole's far wall shows through its rim, bricks hide the mortar behind them.
// Nothing moves on screen: silhouettes, depth, shadow maps and collisions stay
// those of the flat surface, so keep it to dents, holes, gaps and grooves that
// a flat surface could hold (a few centimetres for bricks, a pothole's 10-20).
//
// Everything is measured in metres along the surface, so a height map looks as
// deep whatever the UV mapping. The surface tells how its texture coordinates
// run with two world-space gradients: `gu` and `gv`, the change of u and v per
// metre moved in each direction (veParallaxGradients works them out from screen
// derivatives; a decal's are its box's rows).
//
//   VeParallaxHit hit = veParallax(heightTex, uv, gu, gv, Ng, V, depth, dx, dy);
//   uv = hit.uv;   // sample every texture of the surface here
//   veSun0SelfShadow = veParallaxShadow(heightTex, hit, gu, gv, Ng, sunDir, depth, dx, dy);
//
// The effect is all in the textures: whatever the height map draws (bricks,
// cracks, a pothole whose bottom is painted flat where a puddle stands) and
// whatever the surface's other maps put there, sampled at the moved
// coordinates (a puddle: low roughness in the mask, a flat normal, a darker
// albedo where the height map is flat).
//
// Costs 8-32 height lookups a pixel (more when seen at a low angle), and 8
// more for the self-shadow.
// =============================================================================
#ifndef VE_PARALLAX_GLSL
#define VE_PARALLAX_GLSL

#include "ve.glsl"

// Where the view ray met the height field.
struct VeParallaxHit {
    vec2 uv;       // texture coordinates of that point
    float depth;   // fraction of `depth` below the surface (0 = on it)
};

// The height map's height (R): 1 = the surface, 0 = deepest. Explicit
// gradients: the lookups run in loops, and the moved coordinates jump between
// neighbouring pixels at the field's steps, which would pick wild mip levels.
float veParallaxHeight(uint tex, vec2 uv, vec2 dx, vec2 dy)
{
    return textureGrad(veTextures[nonuniformEXT(tex)], uv, dx, dy).r;
}

// The world-space gradients of u and v along a surface (per metre), from screen
// derivatives (dFdx / dFdy of the world position and of the texture coordinates,
// taken in uniform control flow). N: the surface's normal. False where they
// can't be told (a surface seen exactly edge on, or texture coordinates that
// don't change: no relief there).
bool veParallaxGradients(vec3 dPdx, vec3 dPdy, vec2 dUVdx, vec2 dUVdy, vec3 N, out vec3 gu, out vec3 gv)
{
    // The cotangent frame (Schueler 2013): the in-plane vectors whose dot
    // products with dPdx / dPdy give the texture coordinate changes.
    vec3 px = cross(N, dPdx), py = cross(dPdy, N);
    float det = dot(N, cross(dPdx, dPdy));
    if (abs(det) < 1e-14) {
        gu = gv = vec3(0.0);
        return false;
    }
    gu = (py * dUVdx.x + px * dUVdy.x) / det;
    gv = (py * dUVdx.y + px * dUVdy.y) / det;
    return dot(gu, gu) > 0.0 || dot(gv, gv) > 0.0;
}

// How much of a relief `depth` metres deep is worth following at the world
// position `P` (0..1): all of it where it is 2.5 pixels deep or more, none
// where it is under one and moves nothing that can be seen. Multiply the depth
// and the self-shadow's strength by it; at 0 skip the lookups.
float veParallaxDetail(vec3 P, float depth)
{
    float viewDepth = max(dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz), 1e-3);
    float pixels = depth * abs(frame.proj[1][1]) * frame.screenSize.y * 0.5 / viewDepth;
    return smoothstep(1.0, 2.5, pixels);
}

// Follows the view ray into the height field.
//   tex     the height map (R, linear)
//   uv      the surface point's texture coordinates
//   gu, gv  u and v change per metre along the surface (world space)
//   N       the surface's normal, facing the viewer
//   V       unit vector from the point to the eye
//   depth   metres between the height map's 1 and 0 (> 0)
//   dx, dy  the texture coordinates' screen derivatives (mip selection)
VeParallaxHit veParallax(uint tex, vec2 uv, vec3 gu, vec3 gv, vec3 N, vec3 V, float depth, vec2 dx, vec2 dy)
{
    VeParallaxHit hit = VeParallaxHit(uv, 0.0);
    float ndv = dot(N, V);
    if (depth <= 0.0 || ndv <= 0.0) return hit;
    // The texture coordinates the ray crosses going the whole depth down. At a
    // very low angle it would cross half the texture: capped, as is usual.
    vec3 dir = -V;
    vec2 slide = vec2(dot(gu, dir), dot(gv, dir)) * (depth / max(ndv, 0.15));
    int steps = int(mix(32.0, 8.0, ndv));
    float layer = 1.0 / float(steps);

    // March down in equal layers until the ray is below the field...
    float f = 0.0, field = 1.0 - veParallaxHeight(tex, uv, dx, dy);
    float fPrev = 0.0, fieldPrev = field;
    for (int i = 0; i < steps && f < field; ++i) {
        fPrev = f;
        fieldPrev = field;
        f += layer;
        field = 1.0 - veParallaxHeight(tex, uv + slide * f, dx, dy);
    }
    // ...then put the hit where the two lines cross between the last two layers.
    if (f > 0.0) {
        float before = fieldPrev - fPrev, after = field - f; // > 0 above the field, <= 0 below
        float t = before / max(before - after, 1e-5);
        f = mix(fPrev, f, clamp(t, 0.0, 1.0));
    }
    hit.uv = uv + slide * f;
    hit.depth = f;
    return hit;
}

// How much of a light coming from `L` (unit, towards the light) reaches the hit
// point past the relief around it: 1 = all, 0 = none. Soft: a ridge just above
// the ray dims it, one well above hides it. Same parameters as veParallax.
float veParallaxShadow(uint tex, VeParallaxHit hit, vec3 gu, vec3 gv, vec3 N, vec3 L, float depth, vec2 dx, vec2 dy)
{
    float ndl = dot(N, L);
    if (hit.depth <= 0.0 || ndl <= 0.0 || depth <= 0.0) return 1.0;
    // Texture coordinates crossed per fraction of the depth climbed towards the light.
    vec2 slide = vec2(dot(gu, L), dot(gv, L)) * (depth / max(ndl, 0.15));
    const int kSteps = 8;
    float above = 0.0; // most the field rises over the ray (fraction of the depth)
    for (int i = 1; i <= kSteps; ++i) {
        float climbed = hit.depth * (float(i) / float(kSteps));
        float ray = hit.depth - climbed;
        float field = 1.0 - veParallaxHeight(tex, hit.uv + slide * climbed, dx, dy);
        above = max(above, (ray - field) * (1.0 - float(i - 1) / float(kSteps))); // nearer ridges count more
    }
    // Fully hidden behind 2 cm of ridge (or a tenth of the depth for deep relief).
    return 1.0 - clamp(above * depth / max(0.02, 0.1 * depth), 0.0, 1.0);
}

// The relief's own normal from the height map's slopes, for a surface without a
// normal map: N bent by how steeply the field rises along gu / gv.
vec3 veParallaxNormal(uint tex, vec2 uv, vec3 gu, vec3 gv, vec3 N, float depth, vec2 dx, vec2 dy)
{
    vec2 texel = 1.0 / vec2(textureSize(veTextures[nonuniformEXT(tex)], 0));
    // (Steps of a texel, or the pixel's footprint if that's wider: wider ones round
    // off a sharp step and tilt the flat ground beside it.)
    vec2 e = max(texel, max(abs(dx), abs(dy)));
    float hu = veParallaxHeight(tex, uv + vec2(e.x, 0.0), dx, dy) - veParallaxHeight(tex, uv - vec2(e.x, 0.0), dx, dy);
    float hv = veParallaxHeight(tex, uv + vec2(0.0, e.y), dx, dy) - veParallaxHeight(tex, uv - vec2(0.0, e.y), dx, dy);
    // Height in metres per unit of u / v, along the gradients' directions.
    vec3 slope = depth * (hu / (2.0 * e.x) * gu + hv / (2.0 * e.y) * gv);
    return normalize(N - (slope - N * dot(slope, N)));
}

#endif // VE_PARALLAX_GLSL
