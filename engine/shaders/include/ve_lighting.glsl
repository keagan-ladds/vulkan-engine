// =============================================================================
// ve_lighting.glsl - PBR lighting + shadow sampling for material shaders.
//
//   VeSurface s = veDefaultSurface(position, normal, albedo);  s.roughness = ...; ...
//   vec3 color = veEvaluateLighting(s);
//
// Lighting model: Cook-Torrance GGX specular + Lambert diffuse for every
// directional and point light, with shadows, plus hemispherical ambient
// (frame.ambientSky / ambientGround) and emissive.
// =============================================================================
#ifndef VE_LIGHTING_GLSL
#define VE_LIGHTING_GLSL

#include "ve.glsl"
#include "ve_indoors.glsl"
#ifdef VE_RAY_TRACING
#include "ve_raytracing.glsl"
#endif

struct VeSurface {
    vec3 position;  // world
    vec3 normal;    // world, normalized
    vec3 albedo;    // linear
    float roughness;
    float metallic;
    float ao;
    // How shut in the point is for direct light too (veMicroShadow): the pits
    // of a ground texture under a low sun. 0 = not at all (the default);
    // usually (1 - ao) times a material's strength setting.
    float microShadow;
    vec3 emissive;  // linear, already multiplied by intensity
};

VeSurface veDefaultSurface(vec3 position, vec3 normal, vec3 albedo)
{
    VeSurface s;
    s.position = position;
    s.normal = normal;
    s.albedo = albedo;
    s.roughness = 0.8;
    s.metallic = 0.0;
    s.ao = 1.0;
    s.microShadow = 0.0;
    s.emissive = vec3(0.0);
    return s;
}

// Small shadows out of an occlusion map ("micro-shadowing": Chan 2018, in the
// form Filament uses). `shut` (VeSurface::microShadow: 1 - occlusion) is read
// as the cone of sky a point down in a pit still sees; a light lower than the
// cone's rim is hidden, one well inside it shines in unhindered. `ndl`: the
// cosine between the surface normal and the light. Returns the share of the
// light that arrives (1 for shut = 0).
float veMicroShadow(float shut, float ndl)
{
    if (shut <= 0.001) return 1.0; // (also what rounding leaves of a blend of layers without any)
    float lit = clamp(ndl * inversesqrt(shut), 0.0, 1.0);
    return lit * lit;
}

// ---- Light visibility worked out beforehand -------------------------------------
//
// LightVisibilityPass (light_visibility.frag) finds the shadows of directional
// lights 0 and 1 and of the first four lamps that cast shadows, the sky visibility and the ground bounce's visibility of
// every pixel once, right after the depth pre-pass. A shader's `.lv` variant
// (marker comment `// @ve-light-visibility`, cmake/Shaders.cmake; defines
// VE_LIGHT_VISIBILITY) reads them where the plain one computes them, and does
// not contain that code at all: it is most of the lighting's cost, and paid
// for every triangle that touches a pixel otherwise.
// A material shader is that variant only where the pre-pass laid down the very
// surface being shaded. A pass that lights what is on screen again is drawn
// twice, once with each program (FullscreenPass: lightVisibility): what has no
// pre-pass (a game's own shaders) has nothing stored. Each program skips the
// pixels veVisibilityAt says are the other's.
#ifdef VE_LIGHT_VISIBILITY
vec2 veVisibilityUV = vec2(-1.0); // (-1: the pixel being shaded)

vec4 veVisibilityStored(uint tex)
{
    // (Looked up as the pass looked up SceneDepth: at half size `uv` lies on the edge between two pixels.)
    return veVisibilityUV.x >= 0.0 ? veSampleLod(tex, veVisibilityUV, 0.0)
                                   : texelFetch(veTextures[nonuniformEXT(tex)], ivec2(gl_FragCoord.xy), 0);
}
vec4 veVisibilitySky() { return veVisibilityStored(frame.lightVisibility.y); }
#endif

// Light the surface at `depth` (SceneDepth) at `uv` from here on, if this is
// the program to do it: false where the other one lights the pixel.
bool veVisibilityAt(vec2 uv, float depth)
{
    bool stored = frame.lightVisibility.z != VE_INVALID &&
                  abs(veSampleLod(frame.lightVisibility.z, uv, 0.0).r - depth) <= 1e-3 * depth;
#ifdef VE_LIGHT_VISIBILITY
    veVisibilityUV = uv;
    return stored;
#else
    return !stored;
#endif
}

// ---- Shadows -------------------------------------------------------------------

// Which cascade a point at `viewDepth` falls in (or -1 if beyond the last).
int veCascadeIndex(VeDirectionalLight L, float viewDepth)
{
    for (int c = 0; c < L.shadow.y; ++c) {
        if (viewDepth <= L.cascadeSplits[c]) return c;
    }
    return -1;
}

// PCF visibility of `P` in cascade `c` of directional light `L`.
float veSampleCascade(VeDirectionalLight L, int c, vec3 P, vec3 N)
{
    // Normal-offset bias: sample from slightly above the surface, scaled by
    // the size of a shadow texel in this cascade. Kills acne on slopes.
    vec3 offsetP = P + N * L.cascadeTexel[c] * frame.shadowParams.x;
    vec4 sp = lights.shadowViews[L.shadow.x + c] * vec4(offsetP, 1.0);
    vec3 ndc = sp.xyz / sp.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    if (ndc.z >= 1.0) return 1.0;
    float layer = float(L.shadow.z + c);

    // 3x3 PCF; each tap is itself a bilinear 2x2 comparison in hardware.
    // With the default 1-texel spacing the 9 taps weigh the texels around the
    // sample as [1-f, 1, 1, f] per axis (f = sub-texel position), which 2x2
    // bilinear taps reproduce exactly when each is placed at the weighted
    // centre of its texel pair (Castano's "optimized PCF"): same result,
    // 4 fetches instead of 9.
    if (frame.shadowParams.y == 1.0) {
        float size = frame.shadowParams.z;
        vec2 s = uv * size - 0.5;
        vec2 base = floor(s);
        vec2 f = s - base;
        vec2 wA = 2.0 - f, wB = 1.0 + f;              // weights of texel pairs (base-1, base) and (base+1, base+2)
        vec2 uA = (base - 0.5 + 1.0 / wA) / size;     // weighted centre of each pair
        vec2 uB = (base + 1.5 + f / wB) / size;
        float sum = wA.x * wA.y * texture(veDirShadowMap, vec4(uA.x, uA.y, layer, ndc.z))
                  + wB.x * wA.y * texture(veDirShadowMap, vec4(uB.x, uA.y, layer, ndc.z))
                  + wA.x * wB.y * texture(veDirShadowMap, vec4(uA.x, uB.y, layer, ndc.z))
                  + wB.x * wB.y * texture(veDirShadowMap, vec4(uB.x, uB.y, layer, ndc.z));
        return sum / 9.0;
    }
    vec2 texel = vec2(frame.shadowParams.y / frame.shadowParams.z);
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            sum += texture(veDirShadowMap, vec4(uv + vec2(x, y) * texel, layer, ndc.z));
        }
    }
    return sum / 9.0;
}

// Visibility (0 = fully shadowed, 1 = lit) of directional light `i` from its
// shadow cascades.
float veCascadedShadow(uint i, vec3 P, vec3 N, float viewDepth)
{
    VeDirectionalLight L = lights.directional[i];
    if (L.shadow.x < 0) return 1.0;
    int c = veCascadeIndex(L, viewDepth);
    if (c < 0) return 1.0;
    float shadow = veSampleCascade(L, c, P, N);

    // Blend into the next cascade over the last part of this one, so the
    // resolution change doesn't show as a seam (only pixels in the band pay
    // for the second lookup).
    if (c + 1 < L.shadow.y) {
        float begin = c > 0 ? L.cascadeSplits[c - 1] : 0.0;
        float end = L.cascadeSplits[c];
        float band = (end - begin) * 0.15;
        float t = clamp((viewDepth - (end - band)) / max(band, 1e-4), 0.0, 1.0);
        if (t > 0.0) shadow = mix(shadow, veSampleCascade(L, c + 1, P, N), t * t * (3.0 - 2.0 * t));
    }

    // Fade out at the very end of the shadow distance instead of a hard edge.
    float last = L.cascadeSplits[L.shadow.y - 1];
    float fade = clamp((last - viewDepth) / (last * 0.1), 0.0, 1.0);
    return mix(1.0, shadow, fade);
}

// Visibility (0 = fully shadowed, 1 = lit) of directional light `i`. In a
// shader's ray-tracing variant (VE_RAY_TRACING) with ray-traced shadows on, a
// ray towards the light; the cascades then only hold what isn't in the
// acceleration structure (grass), so both are combined.
float veDirectionalShadow(uint i, vec3 P, vec3 N, float viewDepth)
{
#ifdef VE_LIGHT_VISIBILITY
    return i < 2u ? veVisibilityStored(frame.lightVisibility.x)[i] : 1.0;
#else
#ifdef VE_RAY_TRACING
    if (frame.rayTracing.z > 0.5 && lights.directional[i].shadow.x >= 0) {
        float raster = veCascadedShadow(i, P, N, viewDepth);
        if (raster <= 0.0) return 0.0;
        return raster * veRtDirectionalShadow(i, P, N, viewDepth);
    }
#endif
    return veCascadedShadow(i, P, N, viewDepth);
#endif
}

// Visibility of point light `i`.
float vePointShadow(uint i, vec3 P, vec3 N)
{
#ifdef VE_LIGHT_VISIBILITY
    if (lights.point[i].color.w > 0.0) return veVisibilityStored(frame.lightVisibility.w)[int(lights.point[i].color.w) - 1];
#endif
    VePointLight L = lights.point[i];
#ifdef VE_RAY_TRACING
    if (L.shadow.z != 0) return frame.rayTracing.w > 0.5 ? veRtPointShadow(L, P, N) : 1.0;
#endif
    if (L.shadow.x < 0) return 1.0;
    vec3 lightPos = L.positionRange.xyz;
    float range = L.positionRange.w;
    float dist = length(P - lightPos);
    // World size of one cube-map texel at this distance (90 degree faces).
    float texelWorld = 2.0 * dist / frame.shadowParams.w;
    vec3 toP = (P + N * texelWorld * 1.5) - lightPos;
    float ref = length(toP) / range - L.params.x;

    // 4 taps around the lookup direction.
    vec3 dir = normalize(toP);
    vec3 up = abs(dir.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0);
    vec3 t = normalize(cross(up, dir));
    vec3 b = cross(dir, t);
    float r = 1.5 * texelWorld / max(dist, 1e-3);
    float layer = float(L.shadow.x);
    float sum = texture(vePointShadowMap, vec4(dir + (t + b) * r, layer), ref);
    sum += texture(vePointShadowMap, vec4(dir + (t - b) * r, layer), ref);
    sum += texture(vePointShadowMap, vec4(dir + (-t + b) * r, layer), ref);
    sum += texture(vePointShadowMap, vec4(dir + (-t - b) * r, layer), ref);
    return sum * 0.25;
}

// ---- BRDF ----------------------------------------------------------------------

float veDistributionGGX(float NdotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (VE_PI * d * d);
}

float veGeometrySmith(float NdotV, float NdotL, float roughness)
{
    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    float gv = NdotV / (NdotV * (1.0 - k) + k);
    float gl = NdotL / (NdotL * (1.0 - k) + k);
    return gv * gl;
}

// The colour a thin clear film `nm` nanometres thick gives a reflection seen at
// cosTheta (1 = straight on): light off its two faces cancels for some
// wavelengths and adds up for others. About 1 on average.
vec3 veThinFilm(float cosTheta, float nm)
{
    const float n = 1.45; // (soap, guanine and chitin films, oil: 1.4 .. 1.8)
    float inside = sqrt(1.0 - (1.0 - cosTheta * cosTheta) / (n * n));
    return 1.0 - cos(12.566371 * n * nm * inside / vec3(610.0, 549.0, 468.0));
}

vec3 veFresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

// How much of a surface's diffuse light and of its specular light veBRDF and
// veAmbient return (1 = all of it). A shader that composites the two halves
// differently sets them before it calls veEvaluateLighting: glass, whose
// transparency thins its body but not its reflection (standard.frag).
float veDiffuseWeight = 1.0;
float veSpecularWeight = 1.0;
// How much of directional light 0 (the sun) the surface's own relief lets
// through (1 = all): parallax occlusion's self-shadow (ve_parallax.glsl,
// veParallaxShadow). Set before veEvaluateLighting; it multiplies that light's
// shadow, as the shadow map's would.
float veSun0SelfShadow = 1.0;

// Radiance reflected towards V from a light arriving from direction L.
vec3 veBRDF(VeSurface s, vec3 V, vec3 L, vec3 radiance)
{
    vec3 N = s.normal;
    vec3 H = normalize(V + L);
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) return vec3(0.0);
    float NdotV = max(dot(N, V), 1e-4);
    float NdotH = max(dot(N, H), 0.0);
    float rough = clamp(s.roughness, 0.045, 1.0);

    vec3 F0 = mix(vec3(0.04), s.albedo, s.metallic);
    vec3 F = veFresnelSchlick(max(dot(H, V), 0.0), F0);
    float D = veDistributionGGX(NdotH, rough);
    float G = veGeometrySmith(NdotV, NdotL, rough);
    vec3 specular = D * G * F / (4.0 * NdotV * NdotL + 1e-4);
    vec3 kd = (1.0 - F) * (1.0 - s.metallic);
    return (kd * s.albedo * (veDiffuseWeight / VE_PI) + specular * veSpecularWeight) * radiance * NdotL;
}

// Smooth inverse-square falloff that reaches exactly zero at `range`.
float vePointAttenuation(float dist, float range)
{
    float r = dist / range;
    float window = clamp(1.0 - r * r * r * r, 0.0, 1.0);
    return window * window / (dist * dist + 1.0);
}

// Whether nothing is above `p` (1) or something is (0) in the top-down depth
// map (`view` and `layer` as veSkyVisibility has them). With an explicit
// level of detail, so it may be called from a branch.
float veSkyTap(mat4 view, float layer, vec3 p)
{
    vec4 sp = view * vec4(p, 1.0);
    return textureGrad(veDirShadowMap, vec4(sp.xy * 0.5 + 0.5, layer, sp.z), vec2(0.0), vec2(0.0));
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

// The sun's visibility at `p`, a point in the air that
// veGroundBounceVisibility asks about.
float veBounceSun(vec3 p)
{
    float viewDepth = dot(p - frame.cameraPosition.xyz, frame.cameraForward.xyz);
#if defined(VE_RAY_TRACING) && defined(VE_FRAGMENT_STAGE)
    // Ray traced: the cascades (grass) times a cheap hard ray that only looks
    // 150 m out. This term is soft anyway.
    if (frame.rayTracing.z > 0.5 && lights.directional[0].shadow.x >= 0) {
        float v = veCascadedShadow(0u, p, vec3(0.0, 1.0, 0.0), viewDepth);
        if (v > 0.0) v *= veRtVisibleCoarse(p, -lights.directional[0].direction.xyz, 150.0);
        return v;
    }
#endif
    return veDirectionalShadow(0u, p, vec3(0.0, 1.0, 0.0), viewDepth);
}

// Sun visibility of the ground a surface receives bounce light from.
// frame.ambientGround.w = fraction of the ground ambient that is sunlit-ground
// bounce (set by whoever drives the ambient, e.g. vfx::AtmospherePass); that
// part must vanish where the sun is hidden (behind terrain at sunset).
//
// Bounce comes from an area of ground, not one point, so this averages four
// shadow lookups on a 1.5 m ring centred 2.5 m out along the normal's
// horizontal part (so a face turned away from the sun isn't "shadowed" by its
// own object), 1.5 m above the surface point, or above the ground there if
// that lies lower (veTopHeight): the gable of a house is above the house's
// own shadow, and 1.5 m over a point up there the sun always shines, while
// the ground that would light it lies in that shadow.
// - The height keeps small props out of it: with the sun above the horizon a
//   crate or rock shorter than ~1.5 m can't shadow a point above its top, so
//   it no longer prints a crisp, cube-shaped patch of missing bounce (sky
//   only, so blue) on a wall beside it. Huts, trees, cliffs and terrain are
//   taller, so their shade (the case this is for) still removes the bounce.
// - Four taps soften what's left into a gradient instead of a hard copy of
//   the occluder's outline.
// - Only the horizontal part of the normal is used, so faces turned down (the
//   bevel under a crate) don't sample underground, where the terrain always
//   hides the sun (that gave a blue rim along every bottom edge).
//
// `covered` says how much the surface point is under a roof (1; 0 in the open
// or where that is not known: veOpenAbove). There, 1.5 m up is the wrong place
// to ask wherever the tap is under the roof as well: near a ceiling it is
// above the roof, in full sun (a bright band under every ceiling of a closed
// room), and under a veranda it is in the eave's shadow while the sun lies on
// the floor below, which is what lights the wall. Such a tap asks at two
// heights below the cover instead and takes the better one: 1.5 m up and level
// with the surface where the cover is higher than both, level and 1.2 m lower
// where it is not. (Two, because the lower one may be under the floor.) A
// closed room so gets none of the bounce and a veranda all of it. What the
// top-down map cannot show is a wall: taps past the far wall of a room under
// 3.6 m across, or level with the low side of a sloping ceiling, count as in
// the open, so such a room needs an ambient probe (ve::AmbientProbe).
float veGroundBounceVisibility(VeSurface s, float covered)
{
    if (frame.lightCounts.x == 0u || frame.ambientGround.w <= 0.0) return 1.0;
#ifdef VE_LIGHT_VISIBILITY
    return veVisibilitySky().z;
#else
    vec2 h = s.normal.xz;
    float len = length(h);
    vec2 dir = len > 1e-3 ? h / len : vec2(1.0, 0.0);
    vec2 side = vec2(-dir.y, dir.x);
    vec2 centre = len > 1e-3 ? dir * 2.5 : vec2(0.0);
    // Ring taps at 45 degrees to the normal: two nearer the surface, two further out.
    const vec2 ring[4] = vec2[](vec2(1.06, 1.06), vec2(1.06, -1.06), vec2(-1.06, 1.06), vec2(-1.06, -1.06));
    int first = 0, count = 4;
#if defined(VE_RAY_TRACING) && defined(VE_FRAGMENT_STAGE)
    // Ray traced: one of the four taps per pixel (which one changes across
    // neighbouring pixels and every frame; temporal AA averages them).
    if (frame.rayTracing.z > 0.5 && lights.directional[0].shadow.x >= 0) {
        first = int(fract(veInterleavedGradientNoise(gl_FragCoord.xy) + frame.time.z * 0.25) * 4.0) & 3;
        count = 1;
    }
#endif
    mat4 view = lights.shadowViews[VE_SKY_VISIBILITY_VIEW];
    float layer = frame.skyVisibility.z;
    float sum = 0.0;
    for (int k = first; k < first + count; ++k) {
        vec2 o = centre + dir * ring[k].x + side * ring[k].y;
        vec3 high = s.position + vec3(o.x, 1.5, o.y);
        vec3 level = s.position + s.normal * 0.12 + vec3(o.x, 0.1, o.y);
        float under = covered > 0.0 ? covered * (1.0 - veSkyTap(view, layer, level)) : 0.0;
        bool tall = under > 0.0 && veSkyTap(view, layer, high) < 0.5;
        // In the open: 1.5 m over the ground, where that is below the surface point.
        vec3 open = high;
        if (!tall) open.y = min(high.y, veTopHeight(view, layer, high, s.position.y) + 1.5);
        float v = under < 1.0 || tall ? veBounceSun(open) : 0.0;
        // (Lowered, the place may be in the shadow of something thin overhead, a
        // roof's edge or a branch, that leaves the ground under it in the sun: a
        // second place 0.8 m over the ground, still above the grass, decides then.)
        if (open.y < high.y - 0.25 && under < 1.0 && v < 1.0) v = max(v, veBounceSun(open - vec3(0.0, 0.7, 0.0)));
        if (under > 0.0) {
            float low = tall ? v : veBounceSun(level - vec3(0.0, 1.2, 0.0));
            v = mix(v, max(low, veBounceSun(level)), under);
        }
        sum += v;
    }
    return sum / float(count);
#endif
}

// Whether nothing is straight above `p` (1) or a roof, a ledge or a canopy
// is (0), from the top-down depth map around the camera (the one
// veSkyVisibility reads, RendererSettings::skyVisibility). `known` returns how
// far inside that map `p` lies: 0 where there is no map (off, or beyond its
// range), and the answer is then 1.
float veOpenAbove(vec3 p, out float known)
{
    known = 0.0;
    if (frame.skyVisibility.x <= 0.0) return 1.0;
    vec2 centre = abs(p.xz - frame.cameraPosition.xz);
    float edge = frame.skyVisibility.y - max(centre.x, centre.y);
    if (edge <= 0.0) return 1.0;
    known = smoothstep(0.0, 4.0, edge);
#ifdef VE_LIGHT_VISIBILITY
    return 1.0; // (only veGroundBounceVisibility asks, and what it needs is stored)
#endif
    vec4 sp = lights.shadowViews[VE_SKY_VISIBILITY_VIEW] * vec4(p, 1.0);
    return mix(1.0, texture(veDirShadowMap, vec4(sp.xy * 0.5 + 0.5, frame.skyVisibility.z, sp.z)), known);
}

// Ground ambient colour with the sunlit-bounce part scaled by visibility
// (veGroundBounceVisibility, which is told whether the surface is under a
// roof: veOpenAbove reads that off the top-down depth map).
//
// Where there is no such map (it is off, or the surface is beyond its range)
// a roof cannot be told from open sky, and a shut-in surface (s.ao well below
// 1: the inside of a building with baked occlusion) gets none of the bounce
// instead: the probe 1.5 m over the point can be above the roof there. Inside
// the map occlusion only dims the bounce as it dims the rest of the ambient
// light (veAmbient): a drum's ribs, a rock's pits, the top of a wall under a
// veranda or the prop next to it do not shut a surface in.
// (Grass is lit as if it faced up, so the ground's bounce is next to nothing
// of its light either way.)
vec3 veAmbientGround(VeSurface s)
{
    float known;
    float open = veOpenAbove(s.position + s.normal * 0.12 + vec3(0.0, 0.1, 0.0), known);
    float visible = veGroundBounceVisibility(s, 1.0 - open) * mix(smoothstep(0.7, 0.95, s.ao), 1.0, known);
    return frame.ambientGround.rgb * (1.0 - frame.ambientGround.w * (1.0 - visible));
}

// How much of the sky a point sees (0 = covered, 1 = open), from the top-down
// depth map around the camera (RendererSettings::skyVisibility): whether
// something is overhead, straight up and along a cone of directions about 35
// degrees off the horizon... so light falls off towards the back of a shelter
// and under a wide roof.
//
// A wall with something straight above it is worked out another way, because
// the cone's taps rise through a roof that is low over them and then count as
// open: the top of a wall under a veranda roof, which sees none of the sky,
// kept 80 % of it, more than the foot of the same wall. A wall sees the sky
// under the roof's edge. With the edge D ahead of the point and c above its
// level, c / sqrt(c*c + D*D) of the sky's light still falls on it (exact for
// a long straight edge), so:
// - D: steps along the normal at the point's level, each twice as far as the
//   last (0.1 to 1.6 times the radius), to where the map is open, and one more
//   tap that halves the bracket. No open tap: the edge is taken to be 1.5
//   times as far as was looked.
// - c: steps up just inside that edge (6 cm to 6 m), to where the roof is
//   passed, and one more tap likewise.
// - The steps are dithered per pixel and frame like the spiral, which stays
//   level here; what it finds open to the sides counts where that is more
//   (the end of a roof), less under a roof within half a metre of the point.
// That is about 20 taps instead of 9 for such a wall; floors, open walls and
// everything else keep the cone.
// 1 where there is no map (off, or beyond its range).
//
// `mirrored` returns the same for what a mirror at the point shows along R (a
// unit vector away from the surface): on such a wall, whether R passes under
// the roof's edge (1) or meets the roof (0), which is what a window pane under
// a veranda needs to show the bright horizon and not a dimmed average of the
// sky; everywhere else the value returned.
float veSkyVisibility(vec3 P, vec3 N, vec3 R, out float mirrored)
{
    mirrored = 1.0;
    if (frame.skyVisibility.x <= 0.0) return 1.0;
#ifdef VE_LIGHT_VISIBILITY
    vec4 stored = veVisibilitySky();
    mirrored = stored.y;
    return stored.x;
#else
    float radius = frame.skyVisibility.w;
    vec3 base = P + N * 0.12;
    vec2 centre = abs(base.xz - frame.cameraPosition.xz);
    float edge = frame.skyVisibility.y - radius - max(centre.x, centre.y);
    if (edge <= 0.0) return 1.0;
    mat4 view = lights.shadowViews[VE_SKY_VISIBILITY_VIEW];
    float layer = frame.skyVisibility.z;
    vec3 origin = base + vec3(0.0, 0.1, 0.0);
    // Straight up...
    float up = veSkyTap(view, layer, origin);
    float open = up * 2.0;
    // ...and 8 directions outwards (a spiral, turned per pixel and frame so
    // TAA blends the pattern away), each as high as the cone is there (level
    // for a wall with something above it). Taps that would land behind the
    // surface are mirrored to its open side.
    float level = length(N.xz);
    float wall = smoothstep(0.3, 0.7, level);
    float cone = 0.7 * mix(1.0, up, wall);
    float phase = float(int(frame.time.z) % 8) * 5.588238;
    float turn = veInterleavedGradientNoise(gl_FragCoord.xy + phase) * 6.2831853;
    vec2 side = N.xz;
    for (int i = 0; i < 8; ++i) {
        float r = radius * sqrt((float(i) + 0.5) / 8.0);
        float a = turn + float(i) * 2.3999632;
        vec2 o = vec2(cos(a), sin(a)) * r;
        o -= side * (2.0 * min(dot(o, side), 0.0));
        open += veSkyTap(view, layer, origin + vec3(o.x, r * cone, o.y));
    }
    float visible = open / 10.0;
    mirrored = visible;
    float covered = (1.0 - up) * wall;
    if (covered > 0.0) {
        vec3 ahead = vec3(N.x, 0.0, N.z) / level;
        // The roof's edge ahead.
        float first = 0.1 * radius * exp2(veInterleavedGradientNoise(gl_FragCoord.yx + vec2(17.0, 59.0) + phase));
        float inside = 0.0, dist = -1.0, d = first;
        for (int k = 0; k < 4 && dist < 0.0; ++k) {
            if (veSkyTap(view, layer, origin + ahead * d) > 0.5) {
                float mid = sqrt(max(inside, 0.5 * first) * d);
                if (veSkyTap(view, layer, origin + ahead * mid) > 0.5) {
                    dist = sqrt(max(inside, 0.1) * mid);
                } else {
                    inside = mid;
                    dist = sqrt(mid * d);
                }
            } else {
                inside = d;
                d *= 2.0;
            }
        }
        // How far the roof is above the point's level just inside that edge
        // (over the point itself where no edge was found).
        vec3 under = origin + ahead * (dist > 0.0 ? inside : 0.0);
        float lowest = 0.06 * pow(2.5, veInterleavedGradientNoise(gl_FragCoord.xy + vec2(83.0, 29.0) + phase));
        float below = 0.0, height = -1.0, h = lowest;
        for (int m = 0; m < 5 && height < 0.0; ++m) {
            if (veSkyTap(view, layer, under + vec3(0.0, h, 0.0)) > 0.5) {
                float mid = sqrt(max(below, 0.4 * lowest) * h);
                height = veSkyTap(view, layer, under + vec3(0.0, mid, 0.0)) > 0.5 ? sqrt(max(below, 0.02) * mid) : sqrt(mid * h);
            } else {
                below = h;
                h *= 2.5;
            }
        }
        if (height < 0.0) height = below * 1.3;
        if (dist < 0.0) dist = inside * 1.5;
        float strip = height * inversesqrt(height * height + dist * dist);
        // R has risen this much by the time it is out at the edge.
        float rise = R.y * dist / max(dot(R, ahead), 1e-3);
        mirrored = mix(visible, 1.0 - smoothstep(0.75 * height, 1.25 * height, rise), covered);
        visible = mix(visible, max(strip, visible * min(height * 2.0, 1.0)), covered);
    }
    float known = smoothstep(0.0, 4.0, edge);
    mirrored = mix(1.0, mirrored, known);
    return mix(1.0, visible, known);
#endif
}

float veSkyVisibility(vec3 P, vec3 N)
{
    float mirrored;
    return veSkyVisibility(P, N, N, mirrored);
}

// The camera probe (ReflectionProbeSettings::cameraProbe) along `R`, blurred
// for `roughness`: rgb = the light of what is around the camera that way
// times a = how much of that way it covers (0 everywhere without one). No
// box: it is what the camera's surroundings look like, right for things far
// off and roughly right for things near the camera. Add the sky for the
// rest:  env = sky * (1 - c.a) + c.rgb.
vec4 veCameraProbe(vec3 R, float roughness)
{
    vec4 cam = frame.cameraProbe;
    if (cam.w <= 0.0) return vec4(0.0);
    vec4 c = veProbeCube(uint(cam.y + 0.5), R, roughness);
    if (cam.z < 1.0) c = mix(veProbeCube(uint(cam.x + 0.5), R, roughness), c, cam.z); // (the newer cube fading in)
    return c;
}

// How much a surface at `P` reflects the camera probe: all of it near the
// camera, none beyond its range (ReflectionProbeSettings::cameraProbeRange).
float veCameraProbeWeight(vec3 P)
{
    float range = frame.cameraProbe.w;
    if (range <= 0.0) return 0.0;
    return 1.0 - smoothstep(0.5 * range, range, distance(P, frame.cameraPosition.xyz));
}

// How much of the light around a surface it reflects: F0 * x + y (Karis'
// analytic approximation of the split-sum environment BRDF).
vec2 veEnvironmentBRDF(float roughness, float NdotV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

// The fill light a surface sends to V, in two parts: per unit of diffuse
// albedo, and mirrored (which only a metal's albedo changes). Neither has the
// surface's occlusion in it yet. See veAmbient.
void veAmbientParts(VeSurface s, vec3 V, out vec3 perAlbedo, out vec3 mirrored)
{
    vec3 N = s.normal;
    vec3 ground = veAmbientGround(s);
    vec3 probe;
    float inside = veAmbientProbe(s.position, N, probe);
    // Outdoors, what is overhead takes the sky's light away (the ground's
    // bounce stays): from the surface as a whole, and from what mirrors in
    // it, which a smooth surface sees along R alone and a rough one as widely
    // as it sees the sky.
    vec3 R = reflect(-V, N);
    float sky = 1.0, skyMirrored = 1.0;
    if (inside < 1.0) {
        sky = mix(1.0, veSkyVisibility(s.position, N, R, skyMirrored), frame.skyVisibility.x);
        skyMirrored = mix(mix(1.0, skyMirrored, frame.skyVisibility.x), sky, s.roughness);
    }
    vec3 hemi = mix(ground, veSkyEnvironment(N, 1.0) * sky, N.y * 0.5 + 0.5);
    // A little more from above than from below, so shapes still read.
    hemi = mix(hemi, probe * (0.85 + 0.15 * N.y), inside);
    // In a room with a reflection probe, the light its walls and windows give.
    vec3 roomLight;
    float lit = veProbeLight(s.position, N, roomLight);
    hemi = mix(hemi, roomLight, lit);
    vec3 F0 = mix(vec3(0.04), s.albedo, s.metallic);
    float NdotV = max(dot(N, V), 1e-4);
    vec2 AB = veEnvironmentBRDF(s.roughness, NdotV);
    // The reflection sees the sky above the horizon and the ground below it;
    // a rough surface's wide lobe sees some of both near the horizon, a
    // smooth one's narrow lobe (about roughness squared across) a sharp line.
    float blur = clamp(2.0 * s.roughness * s.roughness, 0.02, 1.0);
    vec3 envSpec = mix(ground, veSkyEnvironment(R, s.roughness) * skyMirrored, smoothstep(-blur, blur, R.y));
    envSpec = mix(envSpec, probe, inside);
    // What stands around the camera, in front of that sky (the camera probe).
    float nearCamera = veCameraProbeWeight(s.position);
    if (nearCamera > 0.0) {
        // Towards the ground only as far as the point is in the open: the lit ground around the camera is not what
        // a joist under a deck or a leaf in a crown has below it (they keep the ambient ground).
        float seen = mix(skyMirrored, 1.0, smoothstep(-blur, blur, R.y));
        vec4 around = veCameraProbe(R, s.roughness) * (nearCamera * seen);
        envSpec = envSpec * (1.0 - around.a) + around.rgb;
    }
    // A reflection probe's cube of the room, where one's box holds the point:
    // the room, and the open sky through its windows.
    if (frame.reflectionProbeInfo.x > 0u) {
        vec4 room;
        float held = veReflectionProbes(s.position, N, R, s.roughness, room);
        if (held > 0.0) {
            vec3 open = mix(ground, veSkyEnvironment(R, s.roughness), smoothstep(-blur, blur, R.y));
            envSpec = mix(envSpec, open * (1.0 - room.a) + room.rgb, held);
        }
    }
    perAlbedo = hemi * veDiffuseWeight;
    mirrored = envSpec * (F0 * AB.x + AB.y) * veSpecularWeight;
}

vec3 veAmbient(VeSurface s, vec3 V)
{
    vec3 perAlbedo, mirrored;
    veAmbientParts(s, V, perAlbedo, mirrored);
    return (perAlbedo * s.albedo * (1.0 - s.metallic) + mirrored) * s.ao;
}

// The point lights that can reach a point (its light cluster), for shaders
// with their own lighting loop:
//   VeLightList list = veLightList(P, viewDepth);
//   for (uint k = 0u; k < list.count; ++k) {
//       VePointLight L = lights.point[veLightAt(list, k)];
//       ...
//   }
// Off screen, or if the clusters overflowed, the list is every point light.
struct VeLightList {
    uint first, count;
    bool clustered;
#ifdef VE_LIGHT_VISIBILITY
    bool stored;  // `lamps` holds shadows (veLampSlot)
    uint next;    // the slot of the next lamp that has one
    uvec4 lamps;
#endif
};

// The shadows of the ray-traced lamps after the first four, once per pixel
// (light_visibility_lamps.frag, frame.lampVisibility): VE_LAMP_SLOTS of them, in
// the order of the pixel's light list, three bits each. A ray-traced shadow is
// one of 0, 1/4 ... 1 (four rays), so that is all of it (light through leaves
// is rounded to one of them at random). The last channel also
// says which cluster the list is of, so that every reader walks the same one.
// Four whole numbers under 2^24, which floats hold exactly.
// (A lamp's shadow map is not worth a slot: looking it up costs less than this.)
#define VE_LAMP_SLOTS 28u
#define VE_NO_LAMP_SLOT 0xFFFFFFFFu
#define VE_NO_CLUSTER 0xFFFu // every lamp is on the list

VeLightList veLightListOf(uint cluster)
{
    VeLightList list;
    list.clustered = cluster != VE_NO_CLUSTER;
    uint v = list.clustered ? lights.clusters[cluster] : 0u;
    list.first = v >> 9;
    list.count = list.clustered ? v & 0x1FFu : frame.lightCounts.y;
#ifdef VE_LIGHT_VISIBILITY
    list.stored = false;
    list.next = 0u;
    list.lamps = uvec4(0u);
#endif
    return list;
}

// The light cluster of a point on screen (uv, view depth).
uint veLightCluster(vec2 uv, float viewDepth)
{
    if (lights.clusterParams.z == 0.0 || frame.lightCounts.y == 0u || any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
        return VE_NO_CLUSTER;
    ivec3 c = ivec3(int(uv.x * VE_CLUSTER_X), int(uv.y * VE_CLUSTER_Y),
                    clamp(int(floor(log(max(viewDepth, 1e-3)) * lights.clusterParams.x + lights.clusterParams.y)), 0, VE_CLUSTER_Z - 1));
    return uint((c.z * VE_CLUSTER_Y + c.y) * VE_CLUSTER_X + c.x);
}

VeLightList veLightList(vec3 P, float viewDepth)
{
#ifdef VE_LIGHT_VISIBILITY
    if (frame.lampVisibility.x != VE_INVALID) {
        uvec4 lamps = uvec4(veVisibilityStored(frame.lampVisibility.x));
        VeLightList list = veLightListOf(lamps.w & 0xFFFu);
        list.stored = true;
        list.lamps = uvec4(lamps.xyz, lamps.w >> 12);
        return list;
    }
#endif
    vec4 clip = frame.viewProj * vec4(P, 1.0);
    vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    return veLightListOf(clip.w <= 0.0 ? VE_NO_CLUSTER : veLightCluster(uv, viewDepth));
}

VeLightList veLightList(vec3 P) { return veLightList(P, dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz)); }

uint veLightAt(VeLightList list, uint k)
{
    if (!list.clustered) return k;
    uint i = list.first + k;
    return (lights.clusterLights[i >> 2] >> (8u * (i & 3u))) & 0xFFu;
}

// Whether a lamp's shadow takes a slot in what light_visibility_lamps.frag stores.
bool veTakesLampSlot(VePointLight L) { return L.shadow.z != 0 && L.color.w == 0.0; }

// A lamp's slot, for vePointShadow below. Ask for every lamp of the list, in
// order and before skipping any (the slots are counted along the way).
uint veLampSlot(inout VeLightList list, VePointLight L)
{
#ifdef VE_LIGHT_VISIBILITY
    if (list.stored && veTakesLampSlot(L)) return list.next++;
#endif
    return VE_NO_LAMP_SLOT;
}

// vePointShadow of a lamp on a light list, read where it was worked out before.
float vePointShadow(VeLightList list, uint slot, uint i, vec3 P, vec3 N)
{
#ifdef VE_LIGHT_VISIBILITY
    if (slot < VE_LAMP_SLOTS) return float((list.lamps[slot >> 3] >> (3u * (slot & 7u))) & 7u) * 0.25;
#endif
    return vePointShadow(i, P, N);
}

// `sun0Shadow` returns the shadow of directional light 0 at the surface if it
// was computed (the light faces the surface), or -1, so shaders that add their
// own sun terms (grass translucency) don't sample the shadow map twice.
// `ambient` returns the part of the result that is fill light (veAmbient: the
// sky, the ground's bounce, probes); the rest comes straight from the lights
// or is the surface's own glow.
// ---- Retro-reflection (road signs, number plates, safety tape) --------------
//
// Retro-reflective sheeting sends light straight back towards where it came
// from: bright when the light is next to the eye (a torch, headlights, the sun
// behind you), ordinary from anywhere else. The lobe is a Gaussian in the
// observation angle (between the light and the eye, seen from the surface)
// whose width is veRetroSpread; its peak is veRetroGain times what a white
// matte surface would send, times the albedo. Microprismatic sheeting splits
// colour in the lobe's halo: veRetroRainbow mixes a hue that turns with the
// observation and entrance angles (plus veRetroPhase, per pixel, so a mask
// can give each prism cell its own) into it, the core staying white.
//
// Cheap: it rides in veEvaluateLighting's light loops (each light's shadow,
// fall-off and cone reused) and costs nothing while veRetroGain is 0. Set the
// globals before veEvaluateLighting (standard.frag:
// StandardMaterial::setRetroReflection).
float veRetroGain = 0.0;     // peak, x a white matte surface (0 = off)
float veRetroSpread = 0.0;   // 1 - cos(the lobe's width): the angle where it is down to 1/e
float veRetroRainbow = 0.0;  // 0..1: how much of the halo's colour is split
float veRetroPhase = 0.0;    // hue offset (turns): the mask's per-cell variation

// The light retro-reflected towards V from a light arriving from l (ndl =
// dot(N, l) > 0) with `radiance` (shadowed and attenuated).
vec3 veRetroReflection(VeSurface s, vec3 V, vec3 l, float ndl, vec3 radiance)
{
    float x = (1.0 - dot(V, l)) / max(veRetroSpread, 1e-6); // (observation angle / width)^2
    if (x > 7.0) return vec3(0.0);                           // (exp(-7): under a thousandth)
    vec3 tint = vec3(1.0);
    if (veRetroRainbow > 0.0) {
        float a = sqrt(x);
        float hue = veRetroPhase + 0.3 * a + 0.4 * (1.0 - ndl);
        vec3 spectrum = 1.0 + cos(6.2831853 * (hue + vec3(0.0, 0.6667, 0.3333))); // (its channels sum to 3)
        tint = mix(vec3(1.0), spectrum, veRetroRainbow * smoothstep(0.2, 1.2, a));
    }
    // (Sheeting returns less at grazing entrance: ndl once more.)
    return s.albedo * radiance * tint * (ndl * ndl * veRetroGain * exp(-x) / VE_PI);
}

vec3 veEvaluateLighting(VeSurface s, out float sun0Shadow, out vec3 ambient)
{
    // A reflection probe's face: not lit here (the probe lights its texels
    // itself, later and again as the day goes on).
    if (veIsCapture()) {
        sun0Shadow = -1.0;
        ambient = vec3(0.0);
        return s.emissive;
    }
    vec3 V = normalize(frame.cameraPosition.xyz - s.position);
    float viewDepth = dot(s.position - frame.cameraPosition.xyz, frame.cameraForward.xyz);
    vec3 color = vec3(0.0);
    sun0Shadow = -1.0;

    for (uint i = 0; i < frame.lightCounts.x; ++i) {
        VeDirectionalLight L = lights.directional[i];
        vec3 l = -L.direction.xyz;
        float ndl = dot(s.normal, l);
        if (ndl <= 0.0) continue;
        float shadow = veDirectionalShadow(i, s.position, s.normal, viewDepth);
        if (i == 0u) shadow *= veSun0SelfShadow;
        if (i == 0u) sun0Shadow = shadow;
        vec3 radiance = L.color.rgb * (shadow * veMicroShadow(s.microShadow, ndl));
        color += veBRDF(s, V, l, radiance);
        if (veRetroGain > 0.0) color += veRetroReflection(s, V, l, ndl, radiance);
    }
    // Point lights: only those listed in this point's cluster (all of them
    // if the clusters overflowed or the point is off screen).
    VeLightList list = veLightList(s.position, viewDepth);
    for (uint k = 0; k < list.count; ++k) {
        uint i = veLightAt(list, k);
        VePointLight L = lights.point[i];
        uint slot = veLampSlot(list, L);
        vec3 toLight = L.positionRange.xyz - s.position;
        float dist = length(toLight);
        if (dist >= L.positionRange.w) continue;
        vec3 l = toLight / dist;
        float ndl = dot(s.normal, l);
        if (ndl <= 0.0) continue;
        vec3 cone = veSpotColor(L, l);
        if (all(lessThanEqual(cone, vec3(0.0)))) continue;
        float shadow = vePointShadow(list, slot, i, s.position, s.normal) * veMicroShadow(s.microShadow, ndl);
        vec3 radiance = L.color.rgb * cone * (vePointAttenuation(dist, L.positionRange.w) * shadow);
        color += veBRDF(s, V, l, radiance);
        if (veRetroGain > 0.0) color += veRetroReflection(s, V, l, ndl, radiance);
    }
    ambient = veAmbient(s, V);
    color += ambient + s.emissive;

    // Debug: tint by cascade of the first shadowed directional light.
    if ((frame.lightCounts.w & 1u) != 0u && frame.lightCounts.x > 0u) {
        int c = veCascadeIndex(lights.directional[0], viewDepth);
        const vec3 tints[4] = vec3[4](vec3(1, 0.3, 0.3), vec3(0.3, 1, 0.3), vec3(0.3, 0.3, 1), vec3(1, 1, 0.3));
        if (c >= 0) {
            color *= tints[c];
            ambient *= tints[c];
        }
    }
    return color;
}

vec3 veEvaluateLighting(VeSurface s, out float sun0Shadow)
{
    vec3 ambient;
    return veEvaluateLighting(s, sun0Shadow, ambient);
}

vec3 veEvaluateLighting(VeSurface s)
{
    float sun0Shadow;
    return veEvaluateLighting(s, sun0Shadow);
}

// A rough, non-metal surface at `P` facing `N`, lit for every albedo at once:
// what it sends back is a + b * albedo, so
//
//   vec3 black, white;
//   veEvaluateMatte(P, N, black, white);
//   vec3 lit = mix(black, white, albedo);   // as veEvaluateLighting, roughness 1
//
// For a shader that needs the same light on several colours (water, the pale
// water under foam): shadows and sky are looked up once for all of them.
void veEvaluateMatte(vec3 P, vec3 N, out vec3 black, out vec3 white)
{
    VeSurface s = veDefaultSurface(P, N, vec3(0.0)), w = veDefaultSurface(P, N, vec3(1.0));
    s.roughness = w.roughness = 1.0;
    vec3 V = normalize(frame.cameraPosition.xyz - P);
    float viewDepth = dot(P - frame.cameraPosition.xyz, frame.cameraForward.xyz);
    black = white = vec3(0.0);
    for (uint i = 0; i < frame.lightCounts.x; ++i) {
        VeDirectionalLight L = lights.directional[i];
        vec3 l = -L.direction.xyz;
        if (dot(N, l) <= 0.0) continue;
        float shadow = veDirectionalShadow(i, P, N, viewDepth);
        if (i == 0u) shadow *= veSun0SelfShadow;
        vec3 radiance = L.color.rgb * shadow;
        black += veBRDF(s, V, l, radiance);
        white += veBRDF(w, V, l, radiance);
    }
    VeLightList list = veLightList(P, viewDepth);
    for (uint k = 0; k < list.count; ++k) {
        uint i = veLightAt(list, k);
        VePointLight L = lights.point[i];
        uint slot = veLampSlot(list, L);
        vec3 toLight = L.positionRange.xyz - P;
        float dist = length(toLight);
        if (dist >= L.positionRange.w) continue;
        vec3 l = toLight / dist;
        if (dot(N, l) <= 0.0) continue;
        vec3 cone = veSpotColor(L, l);
        if (all(lessThanEqual(cone, vec3(0.0)))) continue;
        vec3 radiance = L.color.rgb * cone * (vePointAttenuation(dist, L.positionRange.w) * vePointShadow(list, slot, i, P, N));
        black += veBRDF(s, V, l, radiance);
        white += veBRDF(w, V, l, radiance);
    }
    vec3 perAlbedo, mirrored;
    veAmbientParts(s, V, perAlbedo, mirrored);
    black += mirrored;
    white += mirrored + perAlbedo;
}

// How much of its light a pixel sends back, per channel (0..1), read off the
// pixel itself: for passes that run after the forward pass and need a
// surface's albedo, which the thin G-buffer (normal + roughness) doesn't
// hold. `lit` is the pixel's colour as the forward pass lit it, before fog;
// the result is that over what a white surface in its place would show.
// For a matte surface that is its albedo (times its ambient occlusion where
// only ambient light reaches it, and lower still, towards the sky's blue,
// under a roof where that occlusion keeps the ground's bounce off:
// veAmbientGround); a metal gives its reflection's strength, a lamp or a
// flame 1.
//
//   vec4 g = SceneNormal at the pixel, P = veWorldFromDepth(uv, depth)
//   vec3 albedo = veLitReflectance(P, normalize(g.xyz), g.w, SceneColor at the pixel);
//
// `ambientShare` returns how much of the pixel's light is fill light (0..1):
// 1 in the shade, next to 0 on a sunlit wall or a lamp's glass. It is what
// occlusion found after the forward pass may take away (ssgi.frag): the sun
// and the lamps have shadows of their own.
//
// Costs one veEvaluateLighting: in a pass that reads the shadow maps
// (FullscreenPass: samplesShadows), and marked `// @ve-ray-tracing` so the
// white surface is shadowed as the pixel was.
vec3 veLitReflectance(vec3 position, vec3 normal, float roughness, vec3 lit, out float ambientShare)
{
    VeSurface s = veDefaultSurface(position, normal, vec3(1.0));
    s.roughness = roughness;
    float sun0Shadow;
    vec3 ambient;
    vec3 white = veEvaluateLighting(s, sun0Shadow, ambient);
    vec3 reflectance = clamp(lit / max(white, vec3(1e-5)), 0.0, 1.0);
    ambientShare = clamp(veLuminance(reflectance * ambient) / max(veLuminance(lit), 1e-5), 0.0, 1.0);
    return reflectance;
}

vec3 veLitReflectance(vec3 position, vec3 normal, float roughness, vec3 lit)
{
    float ambientShare;
    return veLitReflectance(position, normal, roughness, lit, ambientShare);
}

// ---- Translucency (thin surfaces: leaves, paper, cloth, lampshades) -----------
//
// Light reaching the BACK of the surface passes through and leaves the front
// evenly in every direction: Blender's Translucent BSDF (Lambert around -N).
// `transmittance` is the colour that gets through (StandardMaterial: albedo x
// translucency colour x amount). The lights a surface's front doesn't face
// are exactly the ones this sums, so with veEvaluateLighting each light is
// still shadow-tested once. Ambient: the hemisphere behind the surface.
vec3 veTranslucentLighting(VeSurface s, vec3 transmittance)
{
    vec3 back = -s.normal;
    float viewDepth = dot(s.position - frame.cameraPosition.xyz, frame.cameraForward.xyz);
    vec3 light = vec3(0.0);
    for (uint i = 0; i < frame.lightCounts.x; ++i) {
        VeDirectionalLight L = lights.directional[i];
        vec3 l = -L.direction.xyz;
        float ndl = dot(back, l);
        if (ndl <= 0.0) continue;
        // (Normal offset towards the light: the surface's own back side.)
        light += L.color.rgb * (ndl * veDirectionalShadow(i, s.position, back, viewDepth));
    }
    VeLightList list = veLightList(s.position, viewDepth);
    for (uint k = 0; k < list.count; ++k) {
        uint i = veLightAt(list, k);
        VePointLight L = lights.point[i];
        uint slot = veLampSlot(list, L);
        vec3 toLight = L.positionRange.xyz - s.position;
        float dist = length(toLight);
        if (dist >= L.positionRange.w) continue;
        vec3 l = toLight / dist;
        float ndl = dot(back, l);
        if (ndl <= 0.0) continue;
        vec3 cone = veSpotColor(L, l);
        if (all(lessThanEqual(cone, vec3(0.0)))) continue;
        light += L.color.rgb * cone * (ndl * vePointAttenuation(dist, L.positionRange.w) * vePointShadow(list, slot, i, s.position, back));
    }
    vec3 ambient = veIndoorAmbient(s.position, back, mix(veAmbientGround(s), frame.ambientSky.rgb, back.y * 0.5 + 0.5)) * s.ao;
    return transmittance * (light / VE_PI + ambient);
}

// StandardMaterial's translucency (params[11]: rgb colour, w amount;
// textures[15]: R map) for shaders with its layout. Moves the share that
// passes through out of s.albedo (the front reflects less) and returns the
// transmittance for veTranslucentLighting (zero when the material has none).
//   vec3 t = veStandardTranslucency(m, uv, s);
//   vec3 color = veEvaluateLighting(s);
//   if (t != vec3(0.0)) color += veTranslucentLighting(s, t);
vec3 veStandardTranslucency(VeMaterial m, vec2 uv, inout VeSurface s)
{
    vec4 tr = m.params[11];
    if (tr.w <= 0.0 || (frame.lightCounts.w & 4u) != 0u) return vec3(0.0); // flag 4: RendererSettings::translucency off
    float t = tr.w * (1.0 - s.metallic);
    if (m.textures[15] != VE_INVALID) t *= veSample(m.textures[15], uv).r;
    t = clamp(t, 0.0, 1.0);
    vec3 transmittance = s.albedo * tr.rgb * t;
    s.albedo *= 1.0 - t;
    return transmittance;
}

// Decals (veApplyDecals) need VeSurface, so they come last.
#ifdef VE_FRAGMENT_STAGE
#include "ve_decals.glsl"
#endif

#endif // VE_LIGHTING_GLSL
