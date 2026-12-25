// The haze in front of something drawn after the fog (flames, particles).
//
// vfx::VolumetricFogPass hazes each pixel as far as the solid surface behind it. What is see-through and stands well in
// front of that surface would get all of its haze: smoke 300 m off would vanish in front of hills 5 km off, and show
// again over the sky. Such things are drawn after the fog and take only the haze up to themselves:
//
//     vec4 fog = vfxFogInFront(pc.fogTex, pc.fog, screenUV, gl_FragCoord.z);
//     colour = colour * fog.a + fog.rgb;   // alpha blended
//     colour = colour * fog.a;             // additive (the scene behind already has the light of the haze)
//
// `fogTex` and `fog` come from vfx::VolumetricFogPass::front().
#ifndef VFX_FOG_GLSL
#define VFX_FOG_GLSL
#include "vfx.glsl"

// Integral of the height profile exp(-max(h, 0) * k) from 0 to h.
float vfxFogHeightIntegral(float h, float k)
{
    return h <= 0.0 || k < 1e-6 ? h : (1.0 - exp(-h * k)) / k;
}

// rgb = light the haze between the camera and the point at `depth` (as in gl_FragCoord.z) adds, a = what it lets through.
// fog: x = density at base height, y = height falloff, z = base height, w = how far off the haze still grows (m).
vec4 vfxFogInFront(uint fogTex, vec4 fog, vec2 uv, float depth)
{
    if (fogTex == VE_INVALID) return vec4(0.0, 0.0, 0.0, 1.0);
    vec3 ro = frame.cameraPosition.xyz;
    vec3 p = veWorldFromDepth(uv, max(depth, 1e-7));
    float dist = length(p - ro);
    float h0 = ro.y - fog.z, h1 = p.y - fog.z;
    float thickness = abs(h1 - h0) > 1.0 ? (vfxFogHeightIntegral(h1, fog.y) - vfxFogHeightIntegral(h0, fog.y)) / (h1 - h0)
                                         : exp(-max(0.5 * (h0 + h1), 0.0) * fog.y);
    float T = exp(-fog.x * VFX_WEATHER.w * thickness * min(dist, fog.w)); // (the noise averages to 1)
    // The light along the whole ray, by the share of the haze that lies in front.
    vec4 whole = veSampleLod(fogTex, uv, 0.0);
    return vec4(whole.rgb * min((1.0 - T) / max(1.0 - whole.a, 1e-3), 1.0), T);
}
#endif
