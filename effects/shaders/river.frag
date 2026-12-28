#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// Rivers and lakes, near (ve::WaterSurface; docs/11-rivers.md 6.2). Like
// water.frag (depth colour, soft shores, sky / ray-traced reflections, rain),
// plus moving water:
//  - flow-mapped normals: a tiling ripple texture slid along the vertex flow,
//    twice, half a cycle apart, cross-faded so its reset never shows
//    (Vlachos, "Water Flow in Portal 2", 2010); a fine and a broad scale;
//  - foam at the shore (wider where it flows fast), at rapids and joins
//    (vertex turbulence), broken up by the texture's foam pattern;
//  - still water (lakes) drifts slowly with the wind instead;
//  - ripples and foam from things moving in the water (vfx::WaterSimPass's
//    cascades, vfxWaterSim in vfx_water.glsl).
// Material: params[0] deep colour, params[1] shallow colour,
//           params[2] = absorption, shore foam, ripple scale, ripple strength,
//           params[3] = rapids foam, flow scale (m), flow strength, far distance (m:
//           the look fades into river_far.frag's over the last 40 % before it);
//           params[4] = caustics strength, caustic cell size (m), refraction, caustic dispersion,
//           textures[0] sky view LUT, textures[1] ripples (rg normal, b foam, a height),
//           textures[2] the foam sheet (vfx::foamSheet),
//           textures[3] the scene behind (vfx::WaterRefractionPass;
//           VE_INVALID: blend over the scene instead, no refraction or caustics).
// Looking in: the bed (the copy, bent by the ripples and never by what is in
// front of the water), each colour absorbed along the path through the water
// (shallowColor's hue passes, absorption sets how fast) and replaced by the
// light the water scatters (deepColor, lit); caustics (vfxCaustics: sharp
// bright lines, optionally colour-fringed) light the sunlit bed under where
// the sun's refracted ray entered the surface; Schlick Fresnel to the
// reflection. From below (the camera under the surface): the window to the
// sky and the mirror around it (vfxWaterUnderside).
#extension GL_EXT_control_flow_attributes : require
#include "ve_lighting.glsl"
#include "vfx.glsl"
#include "vfx_water.glsl"
#include "vfx_water_height.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec3 inFlow;  // xy flow (m/s, world x, z), z phase offset
layout(location = 3) in vec4 inColor; // r turbulence, g shore, b flowing, a fade
layout(location = 4) in float inStill; // the still surface's height (m, world)
layout(location = 0) out vec4 outColor;

const float kCycle = 1.6; // seconds per flow cycle

// The ripple texture at world p (in tiles of `scale` m), slid along `flow`:
// two phases cross-faded.
vec4 flowSample(uint tex, vec2 p, vec2 flow, float phase, float scale)
{
    float t = frame.time.x / kCycle + phase;
    float p0 = fract(t), p1 = fract(t + 0.5);
    float w1 = abs(1.0 - 2.0 * p0); // layer 0 is reset (p0 = 0) when layer 1 is full
    vec2 uv = p / scale;
    vec4 a = veSample(tex, uv - flow * (p0 * kCycle) / scale);
    vec4 b = veSample(tex, uv - flow * (p1 * kCycle) / scale + vec2(0.37, 0.61));
    return mix(a, b, w1);
}

void main()
{
    VeMaterial m = veMaterial();
    // Inside the lens (the camera is at the surface): not drawn, so the
    // surface ends at the water line vfx::UnderwaterPass draws.
    if (vfxInsideLens(inWorldPos, gl_FragCoord.x * frame.screenSize.z, inStill, m.params[5].w > 1.5, m.params[2].z, m.params[6].x)) discard;
    vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
    float flowing = inColor.b;
    float turb = clamp(inColor.r * m.params[3].x, 0.0, 1.5);
    vec2 flow = mix(VFX_WIND.xy * 0.12, inFlow.xy, flowing);
    float speed = length(inFlow.xy) * flowing;

    // Normals: the flowing pattern (fine + broad), then wind ripples and rain.
    float scale = m.params[3].y;
    vec3 N = vec3(0.0, 1.0, 0.0);
    vec4 fine = vec4(0.5, 0.5, 0.0, 0.0), broad = fine;
    if (m.textures[1] != VE_INVALID) {
        fine = flowSample(m.textures[1], inWorldPos.xz, flow, inFlow.z, scale);
        broad = flowSample(m.textures[1], inWorldPos.xz, flow * 0.8, inFlow.z + 0.5, scale * 3.7);
    }
    float flowStrength = m.params[3].z * mix(0.4, 1.0, flowing) * (1.0 + 2.0 * turb);
    vec2 slope = ((fine.rg * 2.0 - 1.0) + (broad.rg * 2.0 - 1.0) * 0.6) * flowStrength;
    // Ripples from things moving in the water (vfx::WaterSimPass): the
    // normal tilts away from the simulated height's slope.
    vec4 sim = vfxWaterSim(inWorldPos.xz);
    slope -= clamp(sim.xy, vec2(-0.5), vec2(0.5));

    vec2 p = inWorldPos.xz * m.params[2].z;
    float e = 0.05;
    float h0 = vfxWindWaves(p);
    vec2 grad = vec2(vfxWindWaves(p + vec2(e, 0)) - h0, vfxWindWaves(p + vec2(0, e)) - h0) / e;
    float rain = VFX_WEATHER.y;
    if (rain > 0.01) {
        float rp = veValueNoise(vec3(inWorldPos.xz * 6.0, frame.time.x * 8.0));
        grad += (vec2(dFdx(rp), dFdy(rp)) * 40.0) * rain;
    }
    float ripple = m.params[2].w * (1.0 + rain * 2.0) * mix(1.0, 0.5, flowing);
    N = normalize(vec3(slope.x - grad.x * ripple, 1.0, slope.y - grad.y * ripple));

    // Water depth along the view ray: scene behind the surface minus surface.
    vec2 screenUV = gl_FragCoord.xy * frame.screenSize.zw;
    float sceneDist = veLinearDepth(veSampleLod(frame.builtinTextures.x, screenUV, 0.0).r);
    float surfaceDist = veLinearDepth(gl_FragCoord.z);
    float depth = max(sceneDist - surfaceDist, 0.0);

    // Body colour: shallow -> deep with distance through the water; churned
    // water is lighter.
    float absorb = 1.0 - exp(-depth * m.params[2].x);
    // (with refraction, `lit` is the light the water scatters: the deep colour)
    vec3 body = m.textures[3] != VE_INVALID ? m.params[0].rgb : mix(m.params[1].rgb, m.params[0].rgb, absorb);
    body = mix(body, m.params[1].rgb * 1.6, clamp(turb, 0.0, 1.0) * 0.35);
    // (lit further down, with everything else that needs the light here)

    // Reflection of the sky + a sharp sun glint.
    float fresnel = min(0.02 + 0.98 * pow(1.0 - max(dot(N, V), 0.0), 5.0), 0.65);
    vec3 R = reflect(-V, N);
    R.y = abs(R.y);
    vec3 sky = m.textures[0] != VE_INVALID ? vfxSampleSky(m.textures[0], R, VFX_SUN.xyz) : frame.ambientSky.rgb;
    // The far shore and what stands around the camera, in front of that sky (the camera probe).
    vec4 shore = veCameraProbe(R, 0.08);
    vec3 env = sky * 0.55 * (1.0 - shore.a) + shore.rgb;
    float glint = pow(max(dot(R, VFX_SUN.xyz), 0.0), 900.0) * 60.0;
    glint *= 1.0 - shore.a; // (the sun behind the shore doesn't glint)
    vec3 reflection = env + (glint > 0.0 ? VFX_SUN_COLOR.rgb * glint * vfxSunShadow(inWorldPos) : vec3(0.0));
#ifdef VE_RAY_TRACING
    if (frame.rayTracing.w > 0.5) {
        VeRtHit hit;
        if (veRtTrace(inWorldPos + vec3(0.0, 0.02, 0.0), R, 2000.0, VE_RT_MASK_VISIBLE, hit)) {
            vec3 c = veRtShadeHit(hit);
            c *= min(1.0, 16.0 / max(veLuminance(c), 1e-4)); // (no fireflies from emissive edges)
            reflection = mix(c, env, 1.0 - exp(-hit.t / 900.0));
        }
    }
#endif

    // Foam. Bubbles lying on the surface, from two sources: what moved
    // through the water or fell into it (the simulation's foam, and its
    // froth: the white water of a fresh splash), and the shore, where moving
    // water works against the ground (this body's shore foam: more of it the
    // faster the water; still water keeps half). Both are drawn from the
    // foam sheet (vfxFoam): a raft of bubbles that thins to clusters, strands
    // and lone bubbles. Rapids and joins keep their own broken white water.
    float pattern = mix(fine.b, broad.b, 0.35);
    float shoreAmount = smoothstep(0.3 + 0.2 * speed, 0.02, depth) * m.params[2].y * (0.5 + 0.5 * smoothstep(0.15, 1.2, speed)) *
                        (0.7 + 0.6 * pattern);
    float t = clamp(turb, 0.0, 1.0);
    float rapids = smoothstep(1.0 - 0.6 * t, 1.2 - 0.6 * t, pattern) * min(turb * 1.5, 1.0);
    float amount = max(shoreAmount, sim.z + sim.w);
    float wake = 0.0, white = 1.0;
    vec2 tilt = vec2(0.0);
    if (amount > 0.004) {
        // (carried by the flow: two phases half a cycle apart, cross-faded, as the caustics are)
        if (flowing > 0.5 && dot(flow, flow) > 1e-4) {
            const float cycle = 4.0;
            float p0 = fract(frame.time.x / cycle), p1 = fract(frame.time.x / cycle + 0.5), w1, k = abs(1.0 - 2.0 * p0);
            vec2 t1;
            float a = vfxFoam(m.textures[2], inWorldPos.xz - flow * ((p0 - 0.5) * cycle), amount, tilt, white);
            float b = vfxFoam(m.textures[2], inWorldPos.xz - flow * ((p1 - 0.5) * cycle) + vec2(0.23, 0.41), amount, t1, w1);
            wake = mix(a, b, k);
            tilt = mix(tilt, t1, k);
            white = mix(white, w1, k);
        } else {
            wake = vfxFoam(m.textures[2], inWorldPos.xz, amount, tilt, white);
        }
    }
    // Lit as what it is: matte white bubbles with their own bumps (the mirror
    // of the sky is gone where they lie), a glint of the sun on each dome,
    // and the water showing through the clear middle of the big ones.
    vec3 Nf = normalize(vec3(N.x * 0.4 + tilt.x * 1.3, 1.0, N.z * 0.4 + tilt.y * 1.3));
    float foam = clamp(wake * mix(0.3, 1.0, white) + rapids, 0.0, 1.0);

    // All the lighting, from ONE veEvaluateLighting in the program: it is by
    // far the biggest thing here (22 inlined ray queries in the .rt variant)
    // and the time a driver takes to compile grows faster than the size. With
    // four copies NVIDIA's took minutes, all of it behind the loading screen.
    // The water, the pale water under foam and the far look are the same
    // rough surface facing up and differ in albedo alone, and the light a
    // non-metal sends back is a + b * albedo: lit once black and once white,
    // it is known for any albedo. The foam has its own normal.
    vec3 upBlack = vec3(0.0), upWhite = vec3(0.0), foamColor = vec3(0.0);
    [[dont_unroll]] for (int i = 0; i < 3; ++i) {
        if (i == 2 && foam <= 0.0) break;
        VeSurface s = veDefaultSurface(inWorldPos, i == 2 ? Nf : vec3(0.0, 1.0, 0.0), i == 2 ? vec3(0.6) * mix(0.72, 1.0, white) : vec3(float(i)));
        s.roughness = 1.0;
        vec3 light = veEvaluateLighting(s);
        if (i == 0) upBlack = light;
        else if (i == 1) upWhite = light;
        else foamColor = light;
    }
    vec3 lit = mix(upBlack, upWhite, body);
    float domes = pow(max(dot(reflect(-V, Nf), VFX_SUN.xyz), 0.0), 90.0) * wake * (1.15 - white);
    if (domes > 0.001) foamColor += VFX_SUN_COLOR.rgb * domes * 2.0 * vfxSunShadow(inWorldPos);
    // Air in the water under and around fresh foam: the water itself pales.
    float aerated = clamp(sim.w * 0.8 + sim.z * 0.2, 0.0, 0.6);
    vec3 paleWater = mix(upBlack, upWhite, mix(vec3(0.6), m.params[1].rgb * 2.0, 0.45));
    lit = mix(lit, paleWater, aerated);

    vec3 color;
    float alpha;
    if (frame.cameraPosition.y < inWorldPos.y) {
        // From below: the window to the world above (the scene behind,
        // shaken by the ripples) and the mirror around it; foam is a dark
        // patch against the light. vfx::UnderwaterPass then puts the water
        // between the camera and here.
        float sparkle;
        vec3 mirrors = vfxWaterUndersideRGB(N, V, sparkle); // (per colour: the window's rim is a thin rainbow)
        float mirror = mirrors.g;
        vec3 window = frame.ambientSky.rgb;
        if (m.textures[3] != VE_INVALID) {
            vec2 ruv = clamp(screenUV + N.xz * vec2(0.08, -0.08) * m.params[4].z, vec2(0.001), vec2(0.999));
            window = veSampleLod(m.textures[3], ruv, 0.0).rgb;
        }
        if (sparkle > 0.0) window += VFX_SUN_COLOR.rgb * sparkle * vfxSunShadow(inWorldPos);
        color = mix(window, lit * 0.85, mirrors) * (1.0 - 0.45 * clamp(rapids + wake, 0.0, 1.0));
        alpha = m.textures[3] != VE_INVALID ? 1.0 : clamp(mirror, 0.15, 1.0);
        if (flowing > 0.5) alpha *= smoothstep(1.5, 4.0, 1.0 / max(fwidth(inUV.x), 1e-4));
        outColor = vec4(color, alpha * inColor.a);
        return;
    }
    if (m.textures[3] != VE_INVALID) {
        // The bed, bent by the ripples: a world offset along the normal's
        // tilt (more through deeper water), projected to the screen; never
        // onto things in front of the water.
        vec3 bendW = vec3(N.x, 0.0, N.z) * m.params[4].z * 0.35 * clamp(depth, 0.0, 2.0);
        vec4 c0 = frame.viewProj * vec4(inWorldPos, 1.0), c1 = frame.viewProj * vec4(inWorldPos + bendW, 1.0);
        vec2 ruv = screenUV + (c1.xy / c1.w - c0.xy / c0.w) * 0.5;
        float rawDepth = veSampleLod(frame.builtinTextures.x, ruv, 0.0).r;
        if (any(lessThan(ruv, vec2(0.0))) || any(greaterThan(ruv, vec2(1.0))) || veLinearDepth(rawDepth) < surfaceDist + 0.02) {
            ruv = screenUV;
            rawDepth = veSampleLod(frame.builtinTextures.x, ruv, 0.0).r;
        }
        vec3 bed = veWorldFromDepth(ruv, rawDepth);
        float path = rawDepth > 0.0 ? min(distance(bed, inWorldPos), 80.0) : 80.0; // (sky: deep)
        vec3 behind = veSampleLod(m.textures[3], ruv, 0.0).rgb;

        // Caustics: the bright net of sunlight focused by the waves, at the
        // point the sun's refracted ray into this bed point entered the
        // surface. Added light: the bed's own colour (lit) times the focused
        // sun, brightest in shallow water, gone in shade or with a low sun.
        float bedDepth = max(inWorldPos.y - bed.y, 0.0);
        float strength = m.params[4].x * smoothstep(0.02, 0.25, VFX_SUN.y) * smoothstep(0.1, 0.7, bedDepth) * exp(-bedDepth * 0.25);
        if (strength > 0.001 && rawDepth > 0.0) {
            vec3 Ld = refract(-VFX_SUN.xyz, vec3(0.0, 1.0, 0.0), 1.0 / 1.33);
            vec2 entry = bed.xz - Ld.xz * (bedDepth / max(-Ld.y, 0.2));
            // Dispersion: blue bends more than red, so their nets sit a little
            // apart along the sun's direction (exaggerated, as in photos).
            vec2 sunDir = length(VFX_SUN.xz) > 0.05 ? normalize(VFX_SUN.xz) : vec2(0.7071);
            vec2 split = sunDir * m.params[4].w * 0.06 * m.params[4].y * (0.4 + min(bedDepth, 2.0));
            vec3 lines = vfxCaustics(entry, flow * step(0.5, flowing), m.params[4].y, split);
            float sun = strength * vfxSunShadow(bed);
            behind *= (1.0 - 0.15 * sun) + sun * 2.5 * lines; // (between the lines a little darker: the light went into them)
        }

        // Through the water: each colour absorbed along the path (the
        // shallow colour's hue passes most), replaced by the scattered light.
        vec3 hue = m.params[1].rgb / max(max(m.params[1].r, m.params[1].g), max(m.params[1].b, 1e-3));
        vec3 transmit = exp(-m.params[2].x * (vec3(1.2) - 0.6 * hue) * path);
        vec3 under = mix(behind * transmit + lit * (vec3(1.0) - transmit), lit, aerated); // (aerated water is cloudy: it hides the bed)
        float F = 0.02 + 0.98 * pow(1.0 - max(dot(N, V), 0.0), 5.0);
        color = mix(mix(under, reflection, F), foamColor, foam);
        alpha = smoothstep(0.0, 0.08, depth); // soft edge where water meets land
    } else {
        color = mix(mix(lit, reflection, fresnel), foamColor, foam);
        alpha = clamp(absorb * 0.85 + fresnel + foam, 0.0, 1.0);
        alpha *= smoothstep(0.0, 0.08, depth); // soft edge where water meets land
    }
    // Far away: into the far level's look (no pop when it takes over).
    float farDistance = m.params[3].w;
    if (farDistance > 0.0) {
        float k = smoothstep(0.6 * farDistance, farDistance, length(frame.cameraPosition.xyz - inWorldPos));
        if (k > 0.0) {
            float farAlpha;
            vec3 far = vfxWaterFarLit(m, V, mix(upBlack, upWhite, vfxWaterFarBody(m)), farAlpha);
            color = mix(color, far, k);
            alpha = mix(alpha, farAlpha, k);
        }
    }
    // Rivers (u = 0..1 across) fade out below ~3 pixels wide, as far away.
    if (flowing > 0.5) alpha *= smoothstep(1.5, 4.0, 1.0 / max(fwidth(inUV.x), 1e-4));
    alpha *= inColor.a;                    // a tributary fading into its parent
    outColor = vec4(color, alpha);
}
