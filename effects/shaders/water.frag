#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// Water (transparent queue). Shows several engine features at once:
//  - reads SceneDepth (frame.builtinTextures.x) to know how deep the water is
//    -> clear shallows, murky depths, foam on the shore
//  - samples the atmosphere's SkyViewLUT through the bindless table
//    (material textures[0]) for sky reflections
//  - ripples, foam and wakes (vfxWaterSim; textures[1]: the foam sheet)
//  - reacts to rain (VFX_WEATHER.y) with ripples
//  - with hardware ray tracing (its .rt variant), reflects the scene: trees,
//    huts, the far shore, fires at night (a ray per pixel, shaded from the
//    hit's material: ve_raytracing.glsl)
// Material: params[0] deep colour, params[1] shallow colour,
//           params[2] = absorption, foam, ripple scale, ripple strength.
// From below it is a mirror with a window straight up (vfxWaterUnderside).
#include "ve_lighting.glsl"
#include "vfx.glsl"
#include "vfx_water.glsl"
#include "vfx_water_height.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 0) out vec4 outColor;

float waveHeight(vec2 p)
{
    float t = frame.time.x;
    vec2 w = VFX_WIND.xy * t * 0.4;
    return veValueNoise(vec3(p * 0.35 + w, t * 0.3)) * 0.6 + veValueNoise(vec3(p * 1.1 - w * 1.7, t * 0.5)) * 0.4;
}

void main()
{
    VeMaterial m = veMaterial();
    // (inside the lens: the surface ends at the water line vfx::UnderwaterPass draws)
    if (vfxInsideLens(inWorldPos, gl_FragCoord.x * frame.screenSize.z, inWorldPos.y, false, 0.0, 0.0)) discard;
    vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);

    // Normal from the slope of a procedural height field.
    float scale = m.params[2].z;
    vec2 p = inWorldPos.xz * scale;
    float e = 0.05;
    float h0 = waveHeight(p);
    vec2 grad = vec2(waveHeight(p + vec2(e, 0)) - h0, waveHeight(p + vec2(0, e)) - h0) / e;
    float rain = VFX_WEATHER.y;
    if (rain > 0.01) {
        float rp = veValueNoise(vec3(inWorldPos.xz * 6.0, frame.time.x * 8.0));
        grad += (vec2(dFdx(rp), dFdy(rp)) * 40.0) * rain;
    }
    float strength = m.params[2].w * (1.0 + rain * 2.0);
    vec4 sim = vfxWaterSim(inWorldPos.xz); // ripples, foam and wakes, as on rivers and lakes
    vec3 N = normalize(vec3(-grad.x * strength - sim.x, 1.0, -grad.y * strength - sim.y));

    if (frame.cameraPosition.y < inWorldPos.y) {
        // From below (the camera is under the plane): a mirror of the water
        // itself, open straight up to what is above (the frame behind shows
        // through). vfx::UnderwaterPass puts the water in between.
        VeSurface us = veDefaultSurface(inWorldPos, vec3(0, 1, 0), m.params[0].rgb);
        us.roughness = 1.0;
        float sparkle;
        float mirror = vfxWaterUnderside(N, V, sparkle);
        vec3 c = veEvaluateLighting(us) * 0.85 + (sparkle > 0.0 ? VFX_SUN_COLOR.rgb * sparkle * vfxSunShadow(inWorldPos) : vec3(0.0));
        outColor = vec4(c, clamp(mirror + min(sparkle, 1.0), 0.0, 1.0));
        return;
    }

    // Water depth along the view ray: scene behind the surface minus surface.
    vec2 screenUV = gl_FragCoord.xy * frame.screenSize.zw;
    float sceneDist = veLinearDepth(veSampleLod(frame.builtinTextures.x, screenUV, 0.0).r);
    float surfaceDist = veLinearDepth(gl_FragCoord.z);
    float depth = max(sceneDist - surfaceDist, 0.0);

    // Body colour: shallow -> deep with distance travelled through the water.
    float absorb = 1.0 - exp(-depth * m.params[2].x);
    vec3 body = mix(m.params[1].rgb, m.params[0].rgb, absorb);
    vec3 black, whiteLit; // (a rough surface facing up: the water's body and the foam on it)
    veEvaluateMatte(inWorldPos, vec3(0, 1, 0), black, whiteLit);
    vec3 lit = mix(black, whiteLit, body);

    // Reflection of the sky + a sharp sun glint.
    float fresnel = min(0.02 + 0.98 * pow(1.0 - max(dot(N, V), 0.0), 5.0), 0.65);
    vec3 R = reflect(-V, N);
    R.y = abs(R.y);
    vec3 sky = m.textures[0] != VE_INVALID ? vfxSampleSky(m.textures[0], R, VFX_SUN.xyz) : frame.ambientSky.rgb;
    // The far shore and what stands around the camera, in front of that sky (the camera probe).
    vec4 shore = veCameraProbe(R, 0.08);
    vec3 env = sky * 0.55 * (1.0 - shore.a) + shore.rgb;
    float glint = pow(max(dot(R, VFX_SUN.xyz), 0.0), 900.0) * 60.0;
    // The glint is exactly 0 on almost every pixel: only look up its shadow where it isn't.
    glint *= 1.0 - shore.a; // (the sun behind the shore doesn't glint)
    vec3 reflection = env + (glint > 0.0 ? VFX_SUN_COLOR.rgb * glint * vfxSunShadow(inWorldPos) : vec3(0.0));
#ifdef VE_RAY_TRACING
    if (frame.rayTracing.w > 0.5) {
        VeRtHit hit;
        if (veRtTrace(inWorldPos + vec3(0.0, 0.02, 0.0), R, 2000.0, VE_RT_MASK_VISIBLE, hit)) {
            vec3 c = veRtShadeHit(hit);
            c *= min(1.0, 16.0 / max(veLuminance(c), 1e-4)); // (no fireflies from emissive edges)
            // Far hits fade into the sky, as the scene itself does into the haze.
            reflection = mix(c, env, 1.0 - exp(-hit.t / 900.0));
        }
    }
#endif

    // Foam where the water is very shallow.
    float foam = smoothstep(0.25, 0.0, depth) * m.params[2].y * (0.6 + 0.4 * h0);
    vec3 color = mix(lit, reflection, fresnel) + foam * frame.ambientSky.rgb * 0.8;
    // What moved through it or fell in leaves bubbles (the foam sheet), and the water under fresh ones is full of air.
    vec2 tilt = vec2(0.0);
    float white = 1.0;
    float bubbles = vfxFoam(m.textures[1], inWorldPos.xz, dFdx(inWorldPos.xz), dFdy(inWorldPos.xz), sim.z + sim.w, tilt, white);
    float aerated = clamp(sim.w * 0.8 + sim.z * 0.2, 0.0, 0.6);
    color = mix(color, mix(black, whiteLit, mix(vec3(0.6), m.params[1].rgb * 2.0, 0.45)), aerated * (1.0 - fresnel));
    bubbles = clamp(bubbles * mix(0.3, 1.0, white), 0.0, 1.0);
    vec3 domes = mix(black, whiteLit, 0.6 * mix(0.72, 1.0, white)) * (1.0 + 0.5 * dot(tilt, VFX_SUN.xz));
    color = mix(color, domes, bubbles);
    foam = max(foam, max(bubbles, aerated));
    float alpha = clamp(absorb * 0.85 + fresnel + foam, 0.0, 1.0);
    alpha *= smoothstep(0.0, 0.08, depth); // soft edge where water meets land
    outColor = vec4(color, alpha);
}
