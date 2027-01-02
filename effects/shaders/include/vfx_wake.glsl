// The wake map (vfx::WakePass): what hulls leave behind them on the water.
// Needs vfx.glsl first.
#ifndef VFX_WAKE_GLSL
#define VFX_WAKE_GLSL

// At world xz `p`: x = height (m, over the still surface), y = froth, z = foam. 0 where there is none.
vec3 vfxWakeMap(vec2 p)
{
    vec3 acc = vec3(0.0);
    for (int i = 1; i >= 0; --i) {
        float size = VFX_WAKE_MAPS[i + 2];
        if (size <= 0.0) return acc;
        vec2 uv = (p - (i == 0 ? VFX_WAKES.xy : VFX_WAKES.zw)) / size;
        float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
        if (edge > 0.0) acc = mix(acc, veSampleLod(uint(VFX_WAKE_MAPS[i] + 0.5), uv, 0.0).rgb, smoothstep(0.0, 0.1, edge));
    }
    return acc;
}

// The same as the ripple simulation gives it (vfxWaterSim): the height's slope, foam, froth.
vec4 vfxWake(vec2 p)
{
    if (VFX_WAKE_MAPS.z <= 0.0) return vec4(0.0);
    vec3 here = vfxWakeMap(p);
    const float d = 0.25;
    return vec4((vfxWakeMap(p + vec2(d, 0.0)).x - vfxWakeMap(p - vec2(d, 0.0)).x) / (2.0 * d),
                (vfxWakeMap(p + vec2(0.0, d)).x - vfxWakeMap(p - vec2(0.0, d)).x) / (2.0 * d), min(here.z, 1.0), min(here.y, 1.5));
}

#endif
