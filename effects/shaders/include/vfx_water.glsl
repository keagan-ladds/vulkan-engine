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

// The ripple simulation (vfx::WaterSimPass) at world xz `p`: xy = the height's
// slope (dh/dx, dh/dz), z = foam 0..1. The finest cascade holding the point,
// blended into the next one over the outer 10 % of each window (and into
// nothing at the outermost one's edge). 0 where nothing is simulated.
vec3 vfxWaterSim(vec2 p)
{
    int count = int(VFX_WATER_SIM.y + 0.5);
    vec3 acc = vec3(0.0);
    for (int i = count - 1; i >= 0; --i) {
        float tex = VFX_WATER_SIM_TEXTURES[i];
        if (tex < 0.0) continue;
        vec4 corners = i < 2 ? VFX_WATER_SIM_ORIGINS01 : VFX_WATER_SIM_ORIGINS23;
        vec2 corner = (i % 2) == 0 ? corners.xy : corners.zw;
        float size = VFX_WATER_SIM.x * float(1 << i);
        vec2 uv = (p - corner) / size;
        float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
        if (edge <= 0.0) continue;
        uint t = uint(tex + 0.5);
        float res = float(textureSize(veTextures[nonuniformEXT(t)], 0).x);
        float d = 1.0 / res, texel = size / res;
        vec4 c = veSampleLod(t, uv, 0.0);
        float hl = veSampleLod(t, uv - vec2(d, 0.0), 0.0).r, hr = veSampleLod(t, uv + vec2(d, 0.0), 0.0).r;
        float hd = veSampleLod(t, uv - vec2(0.0, d), 0.0).r, hu = veSampleLod(t, uv + vec2(0.0, d), 0.0).r;
        vec3 s = vec3((hr - hl) / (2.0 * texel), (hu - hd) / (2.0 * texel), c.b);
        acc = mix(acc, s, smoothstep(0.0, 0.1, edge));
    }
    return acc;
}

// One copy of the caustics: the texture and a turned, scaled copy of it,
// each wobbling its own way, combined with min() (the lines cross and
// break up like real ones; RiverWater.cpp's causticTexture measures this
// combination's mean for the same turn and scale).
float vfxCausticLayer(uint tex, vec2 uv, float t)
{
    vec2 a = uv + vec2(0.013, 0.021) * t;
    vec2 b = vec2(uv.x * 1.13 - uv.y * 0.42 + 0.31, uv.x * 0.42 + uv.y * 1.13 + 0.77) + vec2(-0.017, 0.009) * t;
    return min(veSample(tex, a).r, veSample(tex, b).r);
}

// Caustic light at world xz `p` (tiles of `scale` m), carried along by
// `flow` (m/s; zero for still water): two phases half a cycle apart,
// cross-faded, as the flowing ripples do. Divide by the texture's mean.
float vfxCaustics(uint tex, vec2 p, vec2 flow, float scale)
{
    float t = frame.time.x;
    if (dot(flow, flow) < 1e-4) return vfxCausticLayer(tex, p / scale, t);
    const float cycle = 4.0;
    float p0 = fract(t / cycle), p1 = fract(t / cycle + 0.5);
    float w = abs(1.0 - 2.0 * p0);
    float a = vfxCausticLayer(tex, (p - flow * (p0 * cycle)) / scale, t);
    float b = vfxCausticLayer(tex, (p - flow * (p1 * cycle)) / scale + vec2(0.37, 0.61), t);
    return mix(a, b, w);
}
