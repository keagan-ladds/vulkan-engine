#version 460
// Draws the smoke and fire of a fluid volume (vfx::FluidVolumePass): a ray per
// pixel, at reduced resolution, through the simulation's box. Empty space is
// stepped over by the coarse glow grid (its alpha).
// Outputs: 0 = light (rgb) and how much of the scene shows through (a),
//          1 = how far off the smoke is (m along the ray, weighted by what shows), and
//              the scene's depth this texel stopped at (m).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx.glsl"
#include "fluid_look.glsl"

layout(push_constant) uniform Push {
    vec4 box;     // lowest corner (world), width (m)
    uint matter;  // smoke, heat, fuel (fluid.glsl)
    uint shade;   // smoke towards the sun and the sky (optical depth)
    uint glow;    // the fire's light in the smoke; a = 0 where empty
    uint noise;
    uint depthTex;
    uint steps;   // at most this many lit samples
    float cell;   // metres
    float rise;   // how far the detail has drifted up (m)
    vec4 look;    // extinction (1/m), brightness, detail (0..1), seed
    vec4 albedo;  // smoke colour; a = forward scattering (0..1)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outDistance;

void main()
{
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec3 ro = frame.cameraPosition.xyz;
    vec3 rd = veViewRay(inUV);
    float forward = dot(rd, frame.cameraForward.xyz);
    float sceneDepth = depth > 0.0 ? veLinearDepth(depth) : 60000.0;
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    outDistance = vec2(0.0, sceneDepth);

    vec3 inv = 1.0 / (rd + vec3(equal(rd, vec3(0.0))) * 1e-6);
    vec3 a = (pc.box.xyz - ro) * inv, b = (pc.box.xyz + pc.box.w - ro) * inv;
    vec3 lo = min(a, b), hi = max(a, b);
    float t = max(max(lo.x, max(lo.y, lo.z)), 0.0);
    float end = min(min(hi.x, min(hi.y, hi.z)), sceneDepth / max(forward, 1e-3));
    if (t >= end) return;

    bool lit = frame.lightCounts.x > 0u;
    vec3 sunDir = lit ? -lights.directional[0].direction.xyz : vec3(0.0, 1.0, 0.0);
    vec3 sun = lit ? lights.directional[0].color.rgb : vec3(0.0);
    float mu = dot(rd, sunDir);
    // Light scattered once, twice, more often: each weaker, wider and reaching deeper.
    float g = pc.albedo.a;
    vec3 phase = vec3(mix(vfxPhaseHG(mu, -0.2), vfxPhaseHG(mu, g), 0.7), vfxPhaseHG(mu, g * 0.4) * 0.7, 0.6 / (4.0 * VE_PI)) * 2.5;
    vec3 sky = frame.ambientSky.rgb, ground = frame.ambientGround.rgb;

    // (A cell-long step near the camera; further off as long as a pixel is wide.)
    float stride = max(pc.cell * 0.9, t * 0.0015);
    float jitter = fract(veInterleavedGradientNoise(gl_FragCoord.xy) + frame.time.z * 0.61803399);
    t += stride * jitter;
    float through = 1.0, farness = 0.0, weight = 0.0;
    float sunSeen = -1.0;
    vec3 light = vec3(0.0);
    uint used = 0u;
    for (int i = 0; i < 400 && t < end && used < pc.steps; ++i) {
        vec3 p = ro + rd * t;
        vec3 uvw = (p - pc.box.xyz) / pc.box.w;
        vec4 glow = textureLod(veTextures3D[pc.glow], uvw, 0.0);
        if (glow.a < 2e-3) { // nothing within half a coarse cell
            t += pc.cell * 2.0;
            continue;
        }
        ++used;
        // Detail finer than the grid: small billows push the surface about, and
        // eat into the thin edges of smoke and flame.
        vec4 m;
        if (pc.look.z > 0.0) {
            vec3 q = (p - vec3(0.0, pc.rise, 0.0)) * 0.21 + pc.look.w;
            vec3 n0 = textureLod(veTextures3D[pc.noise], q, 0.0).gba;
            vec3 n1 = textureLod(veTextures3D[pc.noise], q * 3.3 + 0.37, 0.0).gba;
            m = textureLod(veTextures3D[pc.matter], uvw + ((n0 - 0.5) * 7.0 + (n1.yzx - 0.5) * 4.0) * pc.look.z * pc.cell / pc.box.w, 0.0);
            float fine = dot(n0, vec3(0.5, 0.3, 0.2)) * 0.6 + dot(n1, vec3(0.5, 0.3, 0.2)) * 0.4;
            float eat = pc.look.z * clamp(1.35 - 1.7 * fine, 0.0, 1.0);
            m.x = max(m.x - eat * 1.1 * (1.0 - smoothstep(0.5, 1.6, m.x)), 0.0);
            m.y = max(m.y - eat * 0.6, 0.0) * (1.0 + pc.look.z * 0.25);
        } else {
            m = textureLod(veTextures3D[pc.matter], uvw, 0.0);
        }
        float density = (m.x + min(m.z + m.y * 0.35, 0.6)) * pc.look.x; // flame is see-through-ish by itself
        if (density > 1e-3) {
            if (sunSeen < 0.0) {
                int cascade;
                sunSeen = vfxSunShadowCascade(p, cascade);
            }
            vec2 tau = textureLod(veTextures3D[pc.shade], uvw, 0.0).xy;
            vec3 direct = sun * sunSeen * dot(phase, exp(-tau.x * vec3(1.0, 0.35, 0.1)));
            vec3 around = (sky * (0.25 + 0.75 * exp(-tau.y * 0.4)) + ground * 0.25) * 0.35;
            vec3 colour = pc.albedo.rgb * (direct + around + glow.rgb) + fluidGlow(m.y) * pc.look.y;
            float pass = exp(-density * stride);
            light += through * (1.0 - pass) * colour;
            farness += through * (1.0 - pass) * t;
            weight += through * (1.0 - pass);
            through *= pass;
            if (through < 0.01) { through = 0.0; break; }
        }
        t += stride;
    }
    if (weight <= 0.0) return;
    outColor = vec4(light, through);
    outDistance.x = farness / weight;
}
