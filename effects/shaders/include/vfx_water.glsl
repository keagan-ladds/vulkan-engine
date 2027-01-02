// Shared by river.frag and river_far.frag: the far look of rivers and lakes
// (ve::WaterSurface's far level), which the full shader fades into before the
// far level takes over, so the switch doesn't show.
// Needs ve_lighting.glsl and vfx.glsl first.
// Material: params[0] deep colour, params[1] shallow colour, textures[0] sky LUT.
#include "vfx_wake.glsl"

// The far look at `pos` (seen along V): body colour lit, the sky reflected
// with a fresnel term, a soft sun glint. `alpha` is how opaque it is.
// vfxWaterFarLit takes the light from the caller instead:
// `lit` is vfxWaterFarBody's colour lit as a rough surface facing up,
// for a shader that has that light already (see river.frag).
vec3 vfxWaterFarBody(VeMaterial m) { return mix(m.params[1].rgb, m.params[0].rgb, 0.7); }

vec3 vfxWaterFarLit(VeMaterial m, vec3 V, vec3 lit, out float alpha)
{
    vec3 N = vec3(0.0, 1.0, 0.0);
    float fresnel = min(0.02 + 0.98 * pow(1.0 - max(dot(N, V), 0.0), 5.0), 0.65);
    vec3 R = reflect(-V, N);
    vec3 sky = m.textures[0] != VE_INVALID ? vfxSampleSky(m.textures[0], R, VFX_SUN.xyz) : frame.ambientSky.rgb;
    // The far shore, in front of that sky (the camera probe), blurred by the ripples.
    vec4 shore = veCameraProbe(R, 0.2);
    vec3 env = sky * 0.55 * (1.0 - shore.a) + shore.rgb;
    // A wide, dim glint: far away the ripples blur the sun's reflection.
    float glint = pow(max(dot(R, VFX_SUN.xyz), 0.0), 60.0) * 0.6;
    alpha = clamp(0.8 + fresnel, 0.0, 1.0);
    return mix(lit, env + VFX_SUN_COLOR.rgb * glint * (1.0 - shore.a), fresnel);
}

vec3 vfxWaterFar(VeMaterial m, vec3 pos, vec3 V, out float alpha)
{
    VeSurface s = veDefaultSurface(pos, vec3(0, 1, 0), vfxWaterFarBody(m));
    s.roughness = 1.0;
    return vfxWaterFarLit(m, V, veEvaluateLighting(s), alpha);
}

// The surface seen from below (the camera is under it): straight up a window
// to what is above the water (Snell's window: everything over the surface
// squeezed into a cone of about 49 degrees), around it a mirror of the water
// itself, where the light can't leave (total internal reflection).
// `N` = the surface's normal (up), `V` = to the camera; `mirror` = what the
// underside reflects (the water's own lit colour). Returns how much of the
// mirror shows (0 = the open window .. 1); `glint` = the sun's sparkle
// through the window (times its colour and shadow: add it to what is seen
// through).
float vfxWaterUnderside(vec3 N, vec3 V, out float glint)
{
    float c = max(dot(-N, V), 0.0);
    float k = 1.0 - 1.33 * 1.33 * (1.0 - c * c); // > 0: the light gets out
    float F = 0.02 + 0.98 * pow(1.0 - sqrt(max(k, 0.0)), 5.0);
    F = mix(1.0, F, smoothstep(0.0, 0.08, k));
    vec3 T = refract(-V, -N, 1.33);
    glint = k > 0.0 ? pow(max(dot(T, VFX_SUN.xyz), 0.0), 240.0) * 24.0 * (1.0 - F) : 0.0;
    return F;
}

// The same for red, green and blue light apart: water bends blue more than
// red, so the window is a little wider in red and its rim is a thin rainbow
// (the spread of the refractive index is several times the real one, to
// show at a game's resolution).
vec3 vfxWaterUndersideRGB(vec3 N, vec3 V, out float glint)
{
    vec3 F = vec3(vfxWaterUnderside(N, V, glint));
    float c = max(dot(-N, V), 0.0);
    vec2 n = vec2(1.30, 1.36); // red, blue
    vec2 k = vec2(1.0) - n * n * (1.0 - c * c);
    vec2 f = vec2(0.02) + 0.98 * pow(vec2(1.0) - sqrt(max(k, vec2(0.0))), vec2(5.0));
    F.rb = mix(vec2(1.0), f, smoothstep(vec2(0.0), vec2(0.08), k));
    return F;
}

// The ripple simulation (vfx::WaterSimPass) at world xz `p`: xy = the height's
// slope (dh/dx, dh/dz), z = foam 0..1 (bubbles on the surface), w = froth
// 0..1.5 (the white water of a fresh splash). The finest cascade holding the point,
// blended into the next one over the outer 10 % of each window (and into
// nothing at the outermost one's edge), and the wakes of hulls (vfx_wake.glsl).
vec4 vfxWaterSim(vec2 p)
{
    int count = int(VFX_WATER_SIM.y + 0.5);
    vec4 acc = vec4(0.0);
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
        vec4 s = vec4((hr - hl) / (2.0 * texel), (hu - hd) / (2.0 * texel), c.b, c.a);
        acc = mix(acc, s, smoothstep(0.0, 0.1, edge));
    }
    vec4 wake = vfxWake(p); // (what hulls left behind them)
    return vec4(acc.xy + wake.xy, max(acc.z, wake.z), max(acc.w, wake.w));
}

// Caustics: the net of bright lines sunlight focused by the waves draws on
// a shallow bed. Procedural: the edges of Voronoi cells whose centres drift
// on small circles (the net changes shape as real ones do), with the domain
// warped so the lines wobble. Returns 0..1 (1 on a line), anti-aliased:
// lines keep at least ~1.5 pixels wide and fade out where a cell is only a
// few pixels across.
vec2 vfxCausticHash(vec2 p)
{
    p = vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)));
    return fract(sin(p) * 43758.5453);
}

// Distance (in cells) to the nearest cell edge at `p` (cells 1 across),
// centres moving with time `t` (Quilez, "Voronoi edges", 2012).
float vfxCausticEdge(vec2 p, float t)
{
    vec2 n = floor(p), f = fract(p);
    vec2 mg = vec2(0.0), mr = vec2(0.0);
    float md = 8.0;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            vec2 g = vec2(float(i), float(j));
            vec2 o = vfxCausticHash(n + g);
            o = 0.5 + 0.38 * sin(t * (0.6 + 0.5 * o.yx) + 6.2831 * o);
            vec2 r = g + o - f;
            float d = dot(r, r);
            if (d < md) {
                md = d;
                mr = r;
                mg = g;
            }
        }
    md = 8.0;
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
            vec2 g = mg + vec2(float(i), float(j));
            vec2 o = vfxCausticHash(n + g);
            o = 0.5 + 0.38 * sin(t * (0.6 + 0.5 * o.yx) + 6.2831 * o);
            vec2 r = g + o - f;
            if (dot(mr - r, mr - r) > 1e-5) md = min(md, dot(0.5 * (mr + r), normalize(r - mr)));
        }
    return md;
}

// How wide a line's core is (cells from its centre to where it ends), `aa` =
// cells per pixel.
float vfxCausticWidth(float aa)
{
    return max(0.03, aa * 1.5);
}

// The lines at `uv` (in cells), `aa` = cells per pixel.
float vfxCausticLines(vec2 uv, float t, float aa)
{
    // Wobble: a slow, smooth warp of the domain.
    vec2 q = uv + 0.18 * vec2(sin(uv.y * 1.9 + t * 0.7) + sin(uv.y * 0.7 - t * 0.4),
                               sin(uv.x * 1.7 - t * 0.6) + sin(uv.x * 0.8 + t * 0.5));
    float e = vfxCausticEdge(q, t);
    // Sharp core and a soft glow around it (light not quite in focus).
    float width = vfxCausticWidth(aa);
    float core = 1.0 - smoothstep(0.0, width, e);
    float glow = exp(-e * 14.0);
    // Brighter and fatter in places, dimmer in others (the waves focus
    // unevenly), drifting.
    float focus = 0.55 + 0.45 * sin(q.x * 2.3 + t * 0.9) * sin(q.y * 1.9 - t * 0.7);
    // Thin lines carry the focused light: thinner (relative to the pixel) = less.
    return (core * core * (0.03 / width) + 0.25 * glow) * (0.4 + focus) * (1.0 - smoothstep(0.08, 0.3, aa));
}

// Foam seen from above at world xz `p`, for an `amount` of it there (0 = none,
// 1 = the surface covered, more = froth: the churned, white water of a fresh
// splash). Drawn from the foam sheet `sheet` (vfx::foamSheet: a raft of
// bubbles, and for each how much foam there has to be before it shows), so
// thin foam is lone bubbles, small clusters and strands with open water
// between, and it fills in bubble by bubble as there is more. Returns how much
// of the pixel is foam, 0..1; `tilt` = the bubbles' normal (x, z; 0 = level),
// `white` = how white (1 = packed small bubbles; lower = the clear middle of
// a big bubble, which shows the water under it).
const float VFX_FOAM_TILE = 0.6; // metres across the sheet
// `dx`, `dy` = how far p moves from one pixel to the next (m).
float vfxFoam(uint sheet, vec2 p, vec2 dx, vec2 dy, float amount, out vec2 tilt, out float white)
{
    tilt = vec2(0.0);
    white = 1.0;
    if (amount <= 0.004) return 0.0;
    if (sheet == VE_INVALID) return clamp(amount, 0.0, 1.0);
    vec2 uv = p / VFX_FOAM_TILE;
    float bias = exp2(frame.jitter.z) / VFX_FOAM_TILE;
    vec4 s = veSampleGrad(sheet, uv, dx * bias, dy * bias);
    // (far away a pixel holds many bubbles: it is foam by the share of them that show)
    float lod = max(0.0, log2(max(length(dx), length(dy)) / VFX_FOAM_TILE * float(textureSize(veTextures[nonuniformEXT(sheet)], 0).x)));
    float soft = 0.03 + 0.045 * lod;
    // What lasts isn't the same in every tile: a larger, turned, blurred copy
    // of the sheet moves each tile's patches up or down.
    vec2 q = vec2(0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y) / (VFX_FOAM_TILE * 5.3) + vec2(0.37, 0.11);
    float broad = veSampleLod(sheet, q, 4.5).b;
    float needs = 1.0 - s.b + (0.5 - broad) * 0.7;
    float cover = smoothstep(needs - soft, needs + soft, amount * 1.1);
    float froth = smoothstep(0.95, 1.5, amount);
    cover = max(cover, froth);
    tilt = (s.rg * 2.0 - 1.0) * (1.0 - 0.5 * froth);
    white = mix(s.a, 1.0, froth);
    return cover;
}

// Caustic light at world xz `p` (cells `scale` m across), carried along by
// `flow` (m/s; zero for still water: two phases half a cycle apart,
// cross-faded), with each colour shifted along `split` (m: dispersion). The
// shift is never more than a fraction of a line's width, whatever is asked
// for: the colours of a real caustic overlap, so a line is white through its
// middle with a warm edge on one side and a blue one on the other, never
// three lines apart. `pixel` = how far p moves from one pixel to the next (m).
vec3 vfxCaustics(vec2 p, vec2 flow, float scale, vec2 split, float pixel)
{
    float t = frame.time.x;
    float aa = pixel / scale;
    float most = 0.22 * vfxCausticWidth(aa) * scale, asked = length(split);
    if (asked > most) split *= most / asked;
    vec3 c;
    if (dot(flow, flow) < 1e-4) {
        vec2 uv = p / scale;
        c.g = vfxCausticLines(uv, t, aa);
        if (dot(split, split) > 1e-8) {
            c.r = vfxCausticLines(uv - split / scale, t, aa);
            c.b = vfxCausticLines(uv + split / scale, t, aa);
        } else {
            c.rb = c.gg;
        }
        return c;
    }
    const float cycle = 6.0;
    float p0 = fract(t / cycle), p1 = fract(t / cycle + 0.5);
    float w = abs(1.0 - 2.0 * p0);
    vec2 a = (p - flow * (p0 * cycle)) / scale, b = (p - flow * (p1 * cycle)) / scale + vec2(3.7, 6.1);
    vec2 s = split / scale;
    bool fringes = dot(s, s) > 1e-8;
    c.g = mix(vfxCausticLines(a, t, aa), vfxCausticLines(b, t, aa), w);
    if (fringes) {
        c.r = mix(vfxCausticLines(a - s, t, aa), vfxCausticLines(b - s, t, aa), w);
        c.b = mix(vfxCausticLines(a + s, t, aa), vfxCausticLines(b + s, t, aa), w);
    } else {
        c.rb = c.gg;
    }
    return c;
}

vec3 vfxCaustics(vec2 p, vec2 flow, float scale, vec2 split) { return vfxCaustics(p, flow, scale, split, length(fwidth(p))); }
