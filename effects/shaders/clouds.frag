#version 460
// Volumetric clouds, rendered at reduced resolution for speed.
// Raymarches a shell of cloud between `bottom` and `top` altitude around the
// planet (so the layer sinks to the horizon instead of ending in a flat edge)
// using a tiling 3D noise texture (R = Perlin-Worley base shape, GBA = Worley
// octaves). Sunlight is single scattering plus an octave approximation of the
// multiple scattering that makes real clouds bright and soft inside.
// Output: rgb = light scattered towards the camera, a = transmittance.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx.glsl"

layout(push_constant) uniform Push {
    vec4 layer;     // x = bottom, y = top, z = coverage 0..1, w = density
    vec4 shape;     // x = base scale (m), y = detail scale (m), z = detail strength, w = steps
    vec4 sunColor;  // rgb = sun radiance reaching the clouds, w = light steps
    vec4 ambient;   // rgb = sky ambient, w = forward scattering g
    vec2 wind;      // world XZ offset (m), animated on the CPU
    uint noiseTex;
    uint depthTex;
    uint skyLut;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

const float kPlanetRadius = 6360000.0;

// Altitude (m) of p above the planet's surface under the camera.
float altitude(vec3 p)
{
    vec3 c = vec3(frame.cameraPosition.x, -kPlanetRadius, frame.cameraPosition.z);
    return length(p - c) - kPlanetRadius;
}

float cloudDensity(vec3 p, bool detail)
{
    float h = (altitude(p) - pc.layer.x) / (pc.layer.y - pc.layer.x);
    if (h <= 0.0 || h >= 1.0) return 0.0;
    vec3 q = p + vec3(pc.wind.x, 0.0, pc.wind.y);
    // Weather map (one fetch, two unrelated channels): how much cloud this
    // part of the sky has, and how tall it grows (flat sheets .. towers).
    vec4 weather = veSample3DLod(pc.noiseTex, vec3(q.xz / (pc.shape.x * 4.0), 0.37).xzy, 0.0);
    float coverage = clamp(pc.layer.z * (0.55 + 0.9 * weather.r), 0.0, 1.0);
    float tall = mix(0.4, 1.0, smoothstep(0.25, 0.75, weather.b));
    // Vertical profile: flat rounded bases, tops that taper at the cloud's own height.
    float profile = smoothstep(0.0, 0.07, h) * smoothstep(tall, tall * 0.3, h);
    // The base noise is <= 1, so base <= 0 whenever profile <= 1 - coverage:
    // skip the shape fetch (exactly the same result).
    if (profile <= 1.0 - coverage) return 0.0;
    vec4 n = veSample3DLod(pc.noiseTex, q / pc.shape.x, 0.0);
    // Billows: the Worley octaves carve the Perlin-Worley shape.
    float billow = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
    float shape = clamp(vfxRemap(n.r, billow * 0.55 - 0.55, 1.0, 0.0, 1.0), 0.0, 1.0);
    float base = vfxRemap(shape * profile, 1.0 - coverage, 1.0, 0.0, 1.0);
    if (base <= 0.0) return 0.0;
    // Denser towards the top, thin at the base (as water condenses on the way up).
    float amount = pc.layer.w * mix(0.55, 1.15, clamp(h / tall, 0.0, 1.0));
    if (!detail) return base * amount;
    // Edges: wispy near the base (inverted noise), billowy above; two scales.
    vec3 dq = q + vec3(0.0, -frame.time.x * 4.0, 0.0);
    vec4 d = veSample3DLod(pc.noiseTex, dq / pc.shape.y, 0.0);
    vec4 f = veSample3DLod(pc.noiseTex, dq / (pc.shape.y * 0.29) + 0.37, 0.0);
    float erode = (d.g * 0.625 + d.b * 0.25 + d.a * 0.125) * 0.72 + f.g * 0.28;
    erode = mix(1.0 - erode, erode, clamp(h * 5.0, 0.0, 1.0)) * pc.shape.z;
    return clamp(vfxRemap(base, erode, 1.0, 0.0, 1.0), 0.0, 1.0) * amount;
}

// Distances along the ray (from ro, unit dir) to the sphere of radius r about
// the planet centre: x = entry, y = exit (x > y: no hit).
vec2 shellHit(vec3 ro, vec3 dir, float r)
{
    vec3 oc = vec3(0.0, ro.y + kPlanetRadius, 0.0);
    float b = dot(oc, dir);
    float disc = b * b - (dot(oc, oc) - r * r);
    if (disc < 0.0) return vec2(1.0, -1.0);
    float sq = sqrt(disc);
    return vec2(-b - sq, -b + sq);
}

void main()
{
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec3 dir = veViewRay(inUV);
    vec3 ro = frame.cameraPosition.xyz;
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    // Only sky pixels (reversed-Z: depth 0 = nothing drawn).
    if (depth > 0.0) return;
    // The stretch of the ray inside the shell (seen from below, inside or above it).
    vec2 inner = shellHit(ro, dir, kPlanetRadius + pc.layer.x);
    vec2 outer = shellHit(ro, dir, kPlanetRadius + pc.layer.y);
    if (outer.x > outer.y || outer.y <= 0.0) return;
    float t0, t1;
    if (ro.y < pc.layer.x) {
        if (dir.y <= 0.0) return; // the ground is in the way
        t0 = inner.y;
        t1 = outer.y;
    } else {
        t0 = max(outer.x, 0.0);
        t1 = inner.x <= inner.y && inner.x > 0.0 ? inner.x : outer.y;
    }
    // Aerial perspective: distant clouds fade into the sky colour (and beyond
    // ~60 km there is nothing left to march for).
    float fade = exp(-t0 * 0.00005);
    if (fade < 0.02) return;
    t1 = min(t1, t0 + 15000.0);
    if (t1 <= t0) return;

    int steps = int(pc.shape.w);
    float stepLen = (t1 - t0) / float(steps);
    float jitter = veInterleavedGradientNoise(gl_FragCoord.xy + float(int(frame.time.z) % 64) * 5.588238);
    vec3 sunDir = VFX_SUN.xyz;
    float cosTheta = dot(dir, sunDir);
    int lightSteps = int(pc.sunColor.w);
    const float sigma = 0.035; // extinction per meter at density 1
    float thickness = pc.layer.y - pc.layer.x;
    // Light-march steps grow by half each time: fine near the sample (soft
    // self-shadowing of the edges), reaching most of the layer in a few steps.
    float ls0 = thickness * 0.4 / (pow(1.5, float(lightSteps)) - 1.0);

    // Multiple scattering, approximated as octaves of the single-scattering
    // term (Wrenninge et al., "Oz: The Great and Volumetric"): each octave
    // carries less energy, sees a thinner cloud and scatters more evenly.
    const int kOctaves = 4;
    const float kEnergy = 0.55, kThin = 0.35, kEven = 0.5;
    float phases[kOctaves];
    float g = pc.ambient.w, e = 1.0;
    for (int o = 0; o < kOctaves; ++o) {
        // Dual-lobe phase: strong forward glow + some back scattering.
        phases[o] = e * mix(vfxPhaseHG(cosTheta, g), vfxPhaseHG(cosTheta, -0.25 * g / max(pc.ambient.w, 1e-3)), 0.3);
        g *= kEven;
        e *= kEnergy;
    }
    // Light from the sky (whitened: what reaches the inside has scattered
    // many times) and, on the undersides, sunlight bounced off the ground.
    vec3 skyLight = mix(pc.ambient.rgb, vec3(dot(pc.ambient.rgb, vec3(0.2126, 0.7152, 0.0722))), 0.45) * 1.25;
    vec3 groundLight = pc.sunColor.rgb * (0.012 * max(sunDir.y, 0.0)) * vec3(1.0, 0.92, 0.8);

    vec3 scattered = vec3(0.0);
    float T = 1.0;
    for (int i = 0; i < steps; ++i) {
        vec3 p = ro + dir * (t0 + (float(i) + jitter) * stepLen);
        float dens = cloudDensity(p, true);
        if (dens <= 0.001) continue;

        // Light march towards the sun to see how much light reaches p.
        float lightOD = 0.0, lt = 0.0, ls = ls0;
        for (int j = 0; j < lightSteps; ++j) {
            lightOD += cloudDensity(p + sunDir * (lt + ls * 0.5), false) * ls;
            lt += ls;
            ls *= 1.5;
        }
        float tau = lightOD * sigma, thin = 1.0, sun = 0.0;
        for (int o = 0; o < kOctaves; ++o) {
            sun += phases[o] * exp(-tau * thin);
            thin *= kThin;
        }
        // "Powder" effect: thin edges facing the viewer scatter less back (Horizon Zero Dawn).
        float powder = 1.0 - exp(-dens * sigma * 2.0 * stepLen);
        float h = clamp((altitude(p) - pc.layer.x) / thickness, 0.0, 1.0);
        vec3 light = pc.sunColor.rgb * sun * mix(1.0, powder * 2.0, 0.25)
                   + skyLight * (0.45 + 0.55 * h) + groundLight * (1.0 - h);

        float ext = dens * sigma;
        float stepT = exp(-ext * stepLen);
        scattered += T * light * (1.0 - stepT); // energy-conserving integration (albedo ~1)
        T *= stepT;
        if (T < 0.01) break;
    }

    if (T < 1.0) scattered = mix(vfxSampleSky(pc.skyLut, dir, sunDir) * (1.0 - T), scattered, fade);
    outColor = vec4(scattered, T);
}
