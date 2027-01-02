// The shape of a river's or lake's surface near the camera: what the
// tessellated surface is displaced by (river.tese), and what the underwater
// pass finds the water line on the lens with (underwater.frag), so the two
// agree. Any stage. Needs vfx.glsl first.
#ifndef VFX_WATER_HEIGHT_GLSL
#define VFX_WATER_HEIGHT_GLSL
#include "vfx_wake.glsl"

// The wind's small waves at `p` (world xz times the look's rippleScale):
// 0..1, drifting with the wind. river.frag tilts its normal by this
// pattern's slope.
float vfxWindWaves(vec2 p)
{
    float t = frame.time.x;
    vec2 w = VFX_WIND.xy * t * 0.4;
    return veValueNoise(vec3(p * 0.35 + w, t * 0.3)) * 0.6 + veValueNoise(vec3(p * 1.1 - w * 1.7, t * 0.5)) * 0.4;
}

// The ripple simulation's height (m, relative to the still surface) at world
// xz `p`: the finest cascade holding the point, blended into the next over
// the outer 10 % of each window, as vfxWaterSim does. Plus the wakes of hulls (vfx_wake.glsl).
float vfxWaterSimHeight(vec2 p)
{
    int count = int(VFX_WATER_SIM.y + 0.5);
    float acc = 0.0;
    for (int i = count - 1; i >= 0; --i) {
        float tex = VFX_WATER_SIM_TEXTURES[i];
        if (tex < 0.0) continue;
        vec4 corners = i < 2 ? VFX_WATER_SIM_ORIGINS01 : VFX_WATER_SIM_ORIGINS23;
        vec2 corner = (i % 2) == 0 ? corners.xy : corners.zw;
        float size = VFX_WATER_SIM.x * float(1 << i);
        vec2 uv = (p - corner) / size;
        float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
        if (edge <= 0.0) continue;
        acc = mix(acc, veSampleLod(uint(tex + 0.5), uv, 0.0).r, smoothstep(0.0, 0.1, edge));
    }
    return clamp(acc, -0.6, 0.6) + vfxWakeMap(p).x;
}

// How far the surface stands above (+) or below the still water at world xz
// `p` (m): the simulated ripples plus the wind's waves (`waveHeight` m from
// trough to crest, pattern frequency `rippleScale`).
float vfxWaterDisplacement(vec2 p, float rippleScale, float waveHeight)
{
    return vfxWaterSimHeight(p) + (vfxWindWaves(p * rippleScale) - 0.5) * waveHeight;
}

// How much of the displacement is applied `d` metres from the camera, where
// tessellation ends at `distance` m (1 near .. 0 from there on).
float vfxWaterDisplacementFade(float d, float distance)
{
    return 1.0 - smoothstep(0.5 * distance, 0.9 * distance, d);
}

// ---- The lens --------------------------------------------------------------
// Where the water line crosses the picture when the camera is half under.
// The lens is a dome: a sphere around the camera just beyond the near plane.
// A pixel is under water when its point on the dome is. The water's surface
// is cut by the same dome (river.frag / water.frag drop what is inside it),
// so the picture's two halves and the surface's cut edge always agree. A
// dome gives the line its bow whenever the eye is a little over or under
// the surface; and water doesn't sit level on glass: it clings a little
// higher here and lower there, slowly changing (vfxLensCling).

// The dome's radius (m): clear of the near plane out to the picture's corners.
float vfxLensRadius()
{
    float tx = 1.0 / abs(frame.proj[0][0]), ty = 1.0 / abs(frame.proj[1][1]);
    return frame.cameraPosition.w * sqrt(1.0 + tx * tx + ty * ty) * 1.25; // (vfx::UnderwaterPass::lensRadius is the same)
}

// The dome's point on the view ray through world point `p`.
vec3 vfxLensPoint(vec3 p)
{
    vec3 c = frame.cameraPosition.xyz;
    return c + normalize(p - c) * vfxLensRadius();
}

// How much higher (+) or lower the water stands on the glass than the
// surface around it (m), `u` of the way across the picture (0..1).
float vfxLensCling(float u)
{
    float t = frame.time.x;
    return vfxLensRadius() * 0.014 *
           ((veValueNoise(vec3(u * 2.6, t * 0.11, 1.7)) - 0.5) * 2.0 + (veValueNoise(vec3(u * 8.0, 4.2, t * 0.19)) - 0.5) * 0.7);
}

// Metres the dome point `lens` (picture column `u`) stands above the water
// (negative: under it). `still` = the still surface's height there (m,
// world); `displaced`: the surface is tessellated and moved by
// vfxWaterDisplacement (with these `rippleScale` and `waveHeight`).
float vfxLensAboveWater(vec3 lens, float u, float still, bool displaced, float rippleScale, float waveHeight)
{
    float h = still + vfxLensCling(u);
    if (displaced) h += vfxWaterDisplacement(lens.xz, rippleScale, waveHeight);
    return lens.y - h;
}

// For the water's own fragment shaders: whether the surface point `p`
// (still height `still`) is inside the dome, so not to be drawn. Seen from
// above it is drawn where the dome point on its view ray is over the water,
// seen from below where that point is under it.
bool vfxInsideLens(vec3 p, float u, float still, bool displaced, float rippleScale, float waveHeight)
{
    vec3 c = frame.cameraPosition.xyz;
    float R = vfxLensRadius();
    if (abs(c.y - still) > R + 0.8) return false; // (the dome is nowhere near this water)
    float above = vfxLensAboveWater(vfxLensPoint(p), u, still, displaced, rippleScale, waveHeight);
    return c.y > p.y ? above <= 0.0 : above > 0.0;
}

#endif
