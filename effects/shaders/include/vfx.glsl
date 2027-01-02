// =============================================================================
// vfx.glsl - shared definitions for the optional effects module.
//
// Global parameter convention (frame.globalParams[i]); set from C++ via
// renderer.setGlobalParam() (vfx::GlobalSlot in vfx/Vfx.hpp):
//   [0] wind:    xy = direction (world XZ, normalized), z = strength (m/s), w = gustiness
//   [1] weather: x = wetness 0..1, y = rain 0..1, z = cloud coverage 0..1, w = fog multiplier
//   [2] sun:     xyz = direction TOWARDS the sun, w = sun illuminance
//   [3] sunColor: rgb = sun colour at the ground (after atmosphere), w = unused
//   [4] water sim: corners of ripple cascades 0, 1 (world x, z, x, z)   (vfx::WaterSimPass)
//   [5] water sim: corners of cascades 2, 3
//   [6] water sim: sampled texture index of cascades 0..3 (-1 = none)
//   [7] water sim: x = inner window size (m), y = cascade count (0 = off)
//   [8] wakes: corners of the wake map's two windows (world x, z, x, z)   (vfx::WakePass)
//   [9] wakes: xy = sampled texture index of each, zw = width (m; 0 = no wakes)
//   [10..15] free for the game
// =============================================================================
#ifndef VFX_GLSL
#define VFX_GLSL

#include "ve.glsl"
#ifdef VE_RAY_TRACING
#include "ve_raytracing.glsl"
#endif

#define VFX_WIND frame.globalParams[0]
#define VFX_WEATHER frame.globalParams[1]
#define VFX_SUN frame.globalParams[2]
#define VFX_SUN_COLOR frame.globalParams[3]
#define VFX_WATER_SIM_ORIGINS01 frame.globalParams[4]
#define VFX_WATER_SIM_ORIGINS23 frame.globalParams[5]
#define VFX_WATER_SIM_TEXTURES frame.globalParams[6]
#define VFX_WATER_SIM frame.globalParams[7]
#define VFX_WAKES frame.globalParams[8]
#define VFX_WAKE_MAPS frame.globalParams[9]

// ---- Atmosphere (physically based single scattering, Earth-like) -------------
const float VFX_EARTH_RADIUS = 6360e3;
const float VFX_ATMOSPHERE_RADIUS = 6460e3;
const vec3 VFX_RAYLEIGH_SCATTER = vec3(5.802e-6, 13.558e-6, 33.1e-6);
const float VFX_RAYLEIGH_HEIGHT = 8000.0;
const float VFX_MIE_SCATTER = 3.996e-6;
const float VFX_MIE_EXTINCTION = 4.440e-6;
const float VFX_MIE_HEIGHT = 1200.0;
const vec3 VFX_OZONE_ABSORB = vec3(0.650e-6, 1.881e-6, 0.085e-6);

// Ray/sphere (centered at origin) intersection distances; x > y means miss.
vec2 vfxRaySphere(vec3 ro, vec3 rd, float radius)
{
    float b = dot(ro, rd);
    float c = dot(ro, ro) - radius * radius;
    float d = b * b - c;
    if (d < 0.0) return vec2(1e9, -1e9);
    d = sqrt(d);
    return vec2(-b - d, -b + d);
}

// Extinction coefficients at height h (meters above the ground).
vec3 vfxExtinction(float h, float mieScale)
{
    float rayleigh = exp(-h / VFX_RAYLEIGH_HEIGHT);
    float mie = exp(-h / VFX_MIE_HEIGHT) * mieScale;
    float ozone = max(0.0, 1.0 - abs(h - 25000.0) / 15000.0);
    return VFX_RAYLEIGH_SCATTER * rayleigh + VFX_MIE_EXTINCTION * mie + VFX_OZONE_ABSORB * ozone;
}

float vfxPhaseRayleigh(float c) { return 3.0 / (16.0 * VE_PI) * (1.0 + c * c); }

// Henyey-Greenstein phase: g > 0 scatters forward (bright halo around the sun).
float vfxPhaseHG(float c, float g)
{
    float g2 = g * g;
    float x = max(1.0 + g2 - 2.0 * g * c, 1e-4);
    return (1.0 - g2) / (4.0 * VE_PI * x * sqrt(x)); // x^1.5
}

// Mie phase used for the sky (Cornette-Shanks).
float vfxPhaseMie(float c, float g)
{
    float g2 = g * g;
    float k = 3.0 / (8.0 * VE_PI) * (1.0 - g2) / (2.0 + g2);
    float x = max(1.0 + g2 - 2.0 * g * c, 1e-4);
    return k * (1.0 + c * c) / (x * sqrt(x)); // x^1.5
}

// ---- Sky-view LUT lookup ----------------------------------------------------------
// The LUT stores sky radiance for every view direction: u = azimuth relative
// to the sun (0..pi), v = elevation with more resolution near the horizon.
vec2 vfxSkyLutUv(vec3 dir, vec3 sunDir)
{
    float elevation = asin(clamp(dir.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * sign(elevation) * sqrt(abs(elevation) / (VE_PI * 0.5));
    vec2 d = dir.xz;
    vec2 s = sunDir.xz;
    float az = 0.0;
    if (dot(d, d) > 1e-8 && dot(s, s) > 1e-8) az = acos(clamp(dot(normalize(d), normalize(s)), -1.0, 1.0));
    return vec2(az / VE_PI, 1.0 - v);
}

vec3 vfxSampleSky(uint lutIndex, vec3 dir, vec3 sunDir)
{
    return veSampleLod(lutIndex, vfxSkyLutUv(dir, sunDir), 0.0).rgb;
}

// ---- Shadows for volumetrics (single tap, no PCF: noise averages it out) --------
// Sun shadow at p, and which cascade covered it (-1 = beyond the shadow
// distance or no shadowed sun; the result is then 1).
float vfxSunShadowCascade(vec3 p, out int cascade)
{
    cascade = -1;
    if (frame.lightCounts.x == 0u) return 1.0;
    VeDirectionalLight L = lights.directional[0];
    if (L.shadow.x < 0) return 1.0;
    float viewDepth = dot(p - frame.cameraPosition.xyz, frame.cameraForward.xyz);
    for (int i = 0; i < L.shadow.y; ++i) {
        if (viewDepth <= L.cascadeSplits[i]) { cascade = i; break; }
    }
    if (cascade < 0) return 1.0;
    vec4 sp = lights.shadowViews[L.shadow.x + cascade] * vec4(p, 1.0);
    vec3 ndc = sp.xyz / sp.w;
    return texture(veDirShadowMap, vec4(ndc.xy * 0.5 + 0.5, float(L.shadow.z + cascade), ndc.z));
}

int vfxSunCascadeCount()
{
    return frame.lightCounts.x == 0u || lights.directional[0].shadow.x < 0 ? 0 : lights.directional[0].shadow.y;
}

// Whether the sun's shadows are ray traced this frame: the cascades then hold
// only what rays can't see (grass), so shadow lookups also need a ray
// (vfxSunRayVisible). Always false in shaders without the @ve-ray-tracing marker.
bool vfxSunRayTraced()
{
#ifdef VE_RAY_TRACING
    return frame.rayTracing.z > 0.5 && frame.lightCounts.x > 0u && lights.directional[0].shadow.x >= 0;
#else
    return false;
#endif
}

// 1 if nothing blocks the sun from p (a hard shadow ray; ray tracing variants
// only). `coarse`: cutouts (leaves, reed screens) count as solid, no alpha
// test: much cheaper, for volumes (fog) where the detail is lost anyway.
float vfxSunRayVisible(vec3 p, bool coarse)
{
#ifdef VE_RAY_TRACING
    vec3 l = -lights.directional[0].direction.xyz;
    if (coarse) return veRtVisibleCoarse(p, l, 400.0); // (far hills shading the fog: lost in its haze anyway)
    return veRtVisible(p + l * 0.05, l, 1e4);
#else
    return 1.0;
#endif
}

// Sun visibility at p: the cascades, times a shadow ray when the sun's
// shadows are ray traced (in shaders with the @ve-ray-tracing marker).
float vfxSunShadow(vec3 p)
{
    int cascade;
    float v = vfxSunShadowCascade(p, cascade);
    if (v > 0.0 && vfxSunRayTraced()) v *= vfxSunRayVisible(p, false);
    return v;
}

// How much of the sun's disc shows over the terrain from p (0..1), however far
// from the camera: vfx::TerrainShade's map `shade` over the square `rect`.
// Soft by how far the ridge is. Meshes (trees, houses, mesh mountains) aren't in it.
// `spare` is how far p stands above the shadow, in half widths of its edge (1 = the whole disc shows).
float vfxTerrainShade(uint shade, vec4 rect, vec3 p, out float spare)
{
    vec2 s = veSampleLod(shade, (p.xz - rect.xy) * rect.z, 0.0).rg;
    spare = (p.y - rect.w - s.x) / s.y;
    return smoothstep(-1.0, 1.0, spare);
}

float vfxRemap(float v, float lo, float hi, float newLo, float newHi)
{
    return newLo + (v - lo) / max(hi - lo, 1e-5) * (newHi - newLo);
}

#endif // VFX_GLSL
