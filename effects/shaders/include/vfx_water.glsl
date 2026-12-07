// Shared by river.frag and river_far.frag: the far look of rivers and lakes
// (ve::WaterSurface's far level), which the full shader fades into before the
// far level takes over, so the switch doesn't show.
// Needs ve_lighting.glsl and vfx.glsl first.
// Material: params[0] deep colour, params[1] shallow colour, textures[0] sky LUT.

// The far look at `pos` (seen along V): body colour lit, the sky reflected
// with a fresnel term, a soft sun glint. `alpha` is how opaque it is.
vec3 vfxWaterFar(VeMaterial m, vec3 pos, vec3 V, out float alpha)
{
    vec3 body = mix(m.params[1].rgb, m.params[0].rgb, 0.7);
    VeSurface s = veDefaultSurface(pos, vec3(0, 1, 0), body);
    s.roughness = 1.0;
    vec3 lit = veEvaluateLighting(s);
    vec3 N = vec3(0.0, 1.0, 0.0);
    float fresnel = min(0.02 + 0.98 * pow(1.0 - max(dot(N, V), 0.0), 5.0), 0.65);
    vec3 R = reflect(-V, N);
    vec3 sky = m.textures[0] != VE_INVALID ? vfxSampleSky(m.textures[0], R, VFX_SUN.xyz) : frame.ambientSky.rgb;
    // A wide, dim glint: far away the ripples blur the sun's reflection.
    float glint = pow(max(dot(R, VFX_SUN.xyz), 0.0), 60.0) * 0.6;
    alpha = clamp(0.8 + fresnel, 0.0, 1.0);
    return mix(lit, sky * 0.55 + VFX_SUN_COLOR.rgb * glint, fresnel);
}
