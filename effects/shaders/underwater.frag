#version 460
// Under water (vfx::UnderwaterPass; docs/11-rivers.md section 15): what the
// camera sees from inside a river, lake or water plane, styled by that
// water's own look. Draws over SceneColor from a copy of it, only where the
// lens (the near plane) is under the surface:
//  - chromatic aberration: water bends blue light more than red, so the
//    colours come apart in the meniscus (a prism) and towards the edges of
//    the view under water;
//  - the water line on the lens: each pixel's point on a dome around the
//    camera against the surface there (vfx_water_height.glsl: the still
//    level, the ripples and waves the tessellated surface is moved by, and
//    the uneven way water clings to glass). The surface's own shaders cut
//    it by the same dome, so the line sits exactly where the surface ends;
//  - below it, the scene through the water: each colour absorbed along the
//    path (to the surface, if the view leaves the water first) and replaced
//    by the light the water scatters, as river.frag does looking in;
//    caustics on what is under the surface; shafts of sunlight (a march
//    through the water against the sun's shadow and a drifting pattern);
//  - at the line, the meniscus: a thin band where the water climbs the
//    lens, which bends the view hard (a squeezed image), is dark in its
//    core and carries a bright edge.
// Above the line nothing is drawn (discard): the frame stays as it was.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_lighting.glsl"
#include "vfx.glsl"
#include "vfx_water.glsl"
#include "vfx_water_height.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform Push {
    vec4 scatter;    // rgb = the light the water scatters (its deep colour), a = still surface height at the camera (m, world)
    vec4 extinction; // rgb = what the water takes from each colour per metre, a = god rays (0 = none)
    vec4 caustics;   // strength, cell size (m), dispersion, wave height (m)
    vec4 flow;       // xy = flow (m/s, world x, z), z = ripple scale, w = 1: the surface is displaced (tessellated)
    vec4 lens;       // x = meniscus half width (pixels), y = view wobble (0 = none), z = god ray steps, w = meniscus strength
    vec4 optics;     // x = chromatic aberration (0 = none)
    uint scene;      // the copy of SceneColor
    uint depth;      // SceneDepth
} pc;

// Metres the lens point of `uv` stands above the water (negative: under it).
float lensHeight(vec2 uv, out vec3 lens)
{
    lens = vfxLensPoint(veWorldFromDepth(uv, 1.0));
    return vfxLensAboveWater(lens, uv.x, pc.scatter.a, pc.flow.w > 0.5, pc.flow.z, pc.caustics.w);
}

// Thin sheets of light for the shafts at surface point `e` (world xz).
float shaftPattern(vec2 e)
{
    float t = frame.time.x;
    vec2 q = (e - pc.flow.xy * t) / max(pc.caustics.y * 4.0, 0.8);
    float a = veValueNoise(vec3(q, t * 0.35));
    float b = veValueNoise(vec3(q * 2.3 + 7.1, t * 0.5));
    float ridge = 1.0 - abs(2.0 * mix(a, b, 0.35) - 1.0);
    return smoothstep(0.6, 0.98, ridge);
}

// The picture at `uv` with its colours pulled apart by `spread` (uv): red
// from one side and blue from the other, as water does, which bends blue
// light more than red.
vec3 sceneColor(vec2 uv, vec2 spread)
{
    vec3 c = veSampleLod(pc.scene, uv, 0.0).rgb;
    vec2 pixels = spread * frame.screenSize.xy;
    if (dot(pixels, pixels) < 0.01) return c; // (less than a tenth of a pixel)
    c.r = veSampleLod(pc.scene, clamp(uv + spread, vec2(0.0), vec2(1.0)), 0.0).r;
    c.b = veSampleLod(pc.scene, clamp(uv - spread, vec2(0.0), vec2(1.0)), 0.0).b;
    return c;
}

// What the water does to the scene along `uv`'s view ray from the lens:
// caustics on what is under the surface, light taken away with distance, the
// water's own light `lit` in its place. `dir` = the ray, `path` = metres of
// water along it.
vec3 waterColor(vec2 uv, vec3 lens, vec3 lit, out vec3 dir, out float path)
{
    float raw = veSampleLod(pc.depth, uv, 0.0).r;
    vec3 cam = frame.cameraPosition.xyz;
    vec3 P = veWorldFromDepth(uv, max(raw, 1e-6));
    dir = normalize(P - cam);
    float dist = raw > 0.0 ? distance(P, lens) : 1e6;
    float surface = pc.scatter.a;
    // Where the view leaves the water (looking up).
    float exit = dir.y > 1e-4 ? max(surface - lens.y, 0.0) / dir.y : 1e9;
    bool inWater = dist <= exit;
    path = min(dist, exit);

    vec3 scene = veSampleLod(pc.scene, uv, 0.0).rgb;
    vec3 Ld = refract(-VFX_SUN.xyz, vec3(0.0, 1.0, 0.0), 1.0 / 1.33); // the sun's light in the water
    float sunUp = smoothstep(0.02, 0.25, VFX_SUN.y);

    // Caustics on what is under the surface (as river.frag draws them
    // looking in: the same net at the same place).
    if (inWater && raw > 0.0) {
        float bedDepth = max(surface - P.y, 0.0);
        float strength = pc.caustics.x * sunUp * smoothstep(0.1, 0.7, bedDepth) * exp(-bedDepth * 0.25);
        if (strength > 0.001) {
            vec2 entry = P.xz - Ld.xz * (bedDepth / max(-Ld.y, 0.2));
            vec2 sunDir = length(VFX_SUN.xz) > 0.05 ? normalize(VFX_SUN.xz) : vec2(0.7071);
            vec2 split = sunDir * pc.caustics.z * 0.06 * pc.caustics.y * (0.4 + min(bedDepth, 2.0));
            vec3 lines = vfxCaustics(entry, pc.flow.xy, pc.caustics.y, split);
            float sun = strength * vfxSunShadow(P);
            scene *= (1.0 - 0.15 * sun) + sun * 2.5 * lines;
        }
    }
    vec3 transmit = exp(-pc.extinction.rgb * path);
    return scene * transmit + lit * (vec3(1.0) - transmit);
}

// The scene along `uv`'s view ray, seen through the water from the lens.
// `spread` (uv) pulls the colours apart: red is taken from one side and blue
// from the other, as water does, which bends blue light more than red.
vec3 throughWater(vec2 uv, vec3 lens, vec2 spread)
{
    vec3 cam = frame.cameraPosition.xyz;
    float surface = pc.scatter.a;
    vec3 Ld = refract(-VFX_SUN.xyz, vec3(0.0, 1.0, 0.0), 1.0 / 1.33);
    float sunUp = smoothstep(0.02, 0.25, VFX_SUN.y);

    // The light the water scatters: its deep colour lit at the surface above
    // the camera (what river.frag shows looking in; never at the camera
    // itself, where there is no view direction), dimmer the deeper the
    // camera is.
    VeSurface s = veDefaultSurface(vec3(cam.x, max(surface, cam.y + 0.75), cam.z), vec3(0.0, 1.0, 0.0), pc.scatter.rgb);
    s.roughness = 1.0;
    float camDepth = max(surface - cam.y, 0.0);
    vec3 lit = veEvaluateLighting(s) * exp(-pc.extinction.rgb * camDepth * 0.35);

    vec3 dir;
    float path;
    vec3 color = waterColor(uv, lens, lit, dir, path);
    vec2 pixels = spread * frame.screenSize.xy;
    if (dot(pixels, pixels) > 0.01) { // (a tenth of a pixel and more)
        vec3 d;
        float p;
        color.r = waterColor(clamp(uv + spread, vec2(0.0), vec2(1.0)), lens, lit, d, p).r;
        color.b = waterColor(clamp(uv - spread, vec2(0.0), vec2(1.0)), lens, lit, d, p).b;
    }

    // Shafts of sunlight: a march through the water; each sample is lit if
    // the sun reaches it (shadows of what stands in or over the water cut
    // the shafts) through a bright part of the pattern at the surface.
    int steps = int(pc.lens.z + 0.5);
    if (pc.extinction.a > 0.001 && steps > 0 && sunUp > 0.0) {
        float mean = max(dot(pc.extinction.rgb, vec3(1.0 / 3.0)), 0.02);
        float reach = min(path, 3.5 / mean);
        float dither = veHash13(vec3(gl_FragCoord.xy, mod(frame.time.z, 64.0)));
        float acc = 0.0;
        for (int i = 0; i < steps; ++i) {
            float t = (float(i) + dither) / float(steps) * reach;
            vec3 p = lens + dir * t;
            float below = max(surface - p.y, 0.0);
            float down = below / max(-Ld.y, 0.2); // the light's own path to the sample
            vec2 entry = p.xz - Ld.xz * down;
            acc += shaftPattern(entry) * vfxSunShadow(p) * exp(-mean * (t + 0.6 * down));
        }
        // Brightest looking up the light's path (towards the sun).
        float phase = 0.25 + 2.2 * vfxPhaseHG(dot(dir, -Ld), 0.55);
        vec3 tint = VFX_SUN_COLOR.rgb * mix(vec3(1.0), pc.scatter.rgb / max(veLuminance(pc.scatter.rgb), 1e-3), 0.5);
        color += tint * (acc * reach / float(steps) * mean * phase * pc.extinction.a * sunUp * 0.2);
    }
    return color;
}

void main()
{
    vec3 lens;
    float d = lensHeight(inUV, lens);
    // The same distance in pixels: how fast the height changes from one
    // pixel to the next (never taken for less than a fifth of a pixel on
    // the dome, where the view runs along the surface).
    vec2 slope = vec2(dFdx(d), dFdy(d));
    float pixel = 2.0 * vfxLensRadius() / (abs(frame.proj[1][1]) * frame.screenSize.y);
    float px = d / max(length(slope), 0.2 * pixel);
    vec2 grad = slope;
    float width = max(pc.lens.x, 0.5);
    if (px > width + 1.0) discard; // above the water line: untouched

    // The view wobbles a little under water.
    float under = 1.0 - smoothstep(-width, 0.0, px);
    vec2 uv = inUV;
    if (pc.lens.y > 0.0) {
        float t = frame.time.x;
        uv += under * pc.lens.y * vec2(sin(inUV.y * 23.0 + t * 1.7) + sin(inUV.y * 11.0 - t * 1.1),
                                       sin(inUV.x * 19.0 + t * 1.3)) * vec2(0.5, 0.35);
        uv = clamp(uv, vec2(0.0), vec2(1.0));
    }

    // Looking through water and a flat pane (a mask, a camera's port), the
    // colours come apart towards the edges of the view: nothing at the
    // centre, most in the corners.
    vec2 centre = inUV - 0.5;
    vec2 fringe = centre * dot(centre, centre) * 0.016 * pc.optics.x;

    if (px < -width - 1.0) {
        outColor = vec4(throughWater(uv, lens, fringe), 1.0);
        return;
    }

    // The meniscus. `s` runs from -1 (its bottom edge, in the water) to 1
    // (its top edge, in the air). The band shows a squeezed image: its
    // bottom half looks further down into the water, its top half further
    // up into the air, both pulled towards the line.
    float s = clamp(px / width, -1.0, 1.0);
    vec2 n = length(grad) > 1e-5 ? normalize(grad) : vec2(0.0, -1.0); // on screen, out of the water
    float bend = sin(s * VE_PI) * (s > 0.0 ? 1.6 : 0.7) * width * pc.lens.w;
    vec2 buv = clamp(uv - n * bend * frame.screenSize.zw, vec2(0.0), vec2(1.0));
    vec3 blens;
    lensHeight(buv, blens);
    // (the band is a prism: it bends blue further than red)
    vec2 prism = n * bend * 0.5 * pc.optics.x * frame.screenSize.zw;
    vec3 above = sceneColor(buv, prism);
    vec3 below = throughWater(buv, blens, prism + fringe);
    vec3 color = mix(below, above, smoothstep(-0.25, 0.25, s));
    // Dark through its middle (the curved water throws the light
    // elsewhere): sharp against the air above, soft into the water below,
    // with the water's own colour in it; and a thin bright rim near the top
    // where the curve catches the sky.
    float core = (1.0 - smoothstep(0.55, 0.9, s)) * smoothstep(-1.0, -0.35, s);
    vec3 water = pc.scatter.rgb * (frame.ambientSky.rgb + VFX_SUN_COLOR.rgb * 0.15);
    color = mix(color, color * 0.1 + water * 0.3, min(core * 0.9 * pc.lens.w, 1.0));
    // (the rim's highlight comes apart too: red on its air side, blue on its water side)
    vec3 at = vec3(s - 0.78) + vec3(-0.09, 0.0, 0.09) * pc.optics.x;
    vec3 rim = exp(-at * at * 70.0);
    color += (frame.ambientSky.rgb * 0.9 + VFX_SUN_COLOR.rgb * 0.08 * smoothstep(0.0, 0.2, VFX_SUN.y)) * rim * 0.45 * pc.lens.w;
    // (the band's ends fade into the plain picture on each side)
    float fadeOut = 1.0 - smoothstep(width, width + 1.0, abs(px));
    vec3 plain = px > 0.0 ? veSampleLod(pc.scene, inUV, 0.0).rgb : below;
    outColor = vec4(mix(plain, color, fadeOut), 1.0);
}
