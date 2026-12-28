#version 460
// Volumetric clouds, rendered at reduced resolution for speed.
// Raymarches a shell of cloud between `bottom` and `top` altitude around the
// planet (so the layer sinks to the horizon instead of ending in a flat edge)
// using a tiling 3D noise texture (R = Perlin-Worley base shape, GBA = Worley
// octaves). Sunlight is single scattering plus an octave approximation of the
// multiple scattering that makes real clouds bright and soft inside.
// On top of that layer stand the storm cells (cumulonimbus): towers from the
// layer's base to `storm.y` with anvils, laid out by the storm map (a cooked
// 2D texture of distances to tower and anvil outlines, so the ray steps over
// the empty sky between them) and marched separately.
// Output: rgb = light scattered towards the camera, a = transmittance.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx.glsl"

layout(push_constant) uniform Push {
    vec4 layer;     // x = bottom, y = top, z = coverage 0..1, w = density
    vec4 shape;     // x = base scale (m), y = detail scale (m), z = detail strength, w = steps
    vec4 sunColor;  // rgb = sun radiance reaching the clouds, w = light steps
    vec4 ambient;   // rgb = sky ambient, w = forward scattering g
    vec4 storm;     // x = storm cells 0..1 (0 = none), y = their top (m), z = metres per storm map tile, w = most samples per ray
    vec2 wind;      // world XZ offset (m), animated on the CPU
    vec2 stormOffset; // the same for the storm map
    uint noiseTex;
    uint depthTex;
    uint skyLut;
    uint stormTex;
    float wisps;    // 0 = the crisp lumps of cumulus .. 1 = frayed, thinning edges
    float clearFrom; // angle from the sun's middle (radians) up to which there is no cloud ..
    float clearTo;   // .. and from which the layer is whole again (0 = no clearing)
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

// The cloud layer's share of its coverage along this pixel's ray: below 1 in the clearing around the sun.
float gOpen = 1.0;

float cloudDensity(vec3 p, bool detail)
{
    float h = (altitude(p) - pc.layer.x) / (pc.layer.y - pc.layer.x);
    if (h <= 0.0 || h >= 1.0) return 0.0;
    vec3 q = p + vec3(pc.wind.x, 0.0, pc.wind.y);
    // Weather map (one fetch, two unrelated channels): how much cloud this
    // part of the sky has, and how tall it grows (flat sheets .. towers).
    vec4 weather = veSample3DLod(pc.noiseTex, vec3(q.xz / (pc.shape.x * 4.0), 0.37).xzy, 0.0);
    // (Towards an overcast sky the clouds are carved less and less: a deck, not a field of cumulus.
    // What the carving takes from a field is given back as coverage, so `coverage` stays about the
    // share of the sky that is cloud.)
    float deck = smoothstep(0.5, 0.95, pc.layer.z);
    float coverage = clamp(pc.layer.z * mix(1.6, 1.0, deck) * (0.55 + 0.9 * weather.r), 0.0, 1.0) * gOpen;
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
    // Cauliflower: the surface is carved deep between round lumps (the Worley octaves of the shape
    // noise, about a kilometre and half a kilometre across), which the light march sees too: the lumps
    // shade each other. A cloud is water all the way to that surface: the density is full a little way
    // in, not a fog that thickens towards the middle, which would blur every lump of its outline.
    const float kCrisp = 7.0;
    float carve = pc.shape.z / 0.35 * mix(1.0, 0.12, deck);
    float erode = clamp(0.5 - (n.b * 0.65 + n.a * 0.35 - 0.45) * 1.5, 0.0, 0.75);
    if (!detail) return clamp((base - erode * carve) * kCrisp, 0.0, 1.0) * amount;
    // Their bumps, from the detail noise at two scales, rising slowly; near the base the noise is
    // turned over, which leaves wisps instead.
    vec3 dq = q + vec3(0.0, -frame.time.x * 4.0, 0.0);
    vec4 d = veSample3DLod(pc.noiseTex, dq / pc.shape.y, 0.0);
    vec4 f = veSample3DLod(pc.noiseTex, dq / (pc.shape.y * 0.29) + 0.37, 0.0);
    float bumps = (d.g * 0.625 + d.b * 0.25 + d.a * 0.125) * 0.9 + f.g * 0.1;
    erode -= (mix(1.0 - bumps, bumps, clamp(h * 5.0, 0.0, 1.0)) - 0.5) * 0.75;
    float body = base - erode * carve;
    if (pc.wisps > 0.0) {
        // Drying out: the air eats into the edges in shreds drawn out along the wind, finer than the
        // bumps, and what is left there thins out instead of ending. The middles stay whole.
        vec2 along = vec2(0.9285, 0.3714), at = vec2(dot(dq.xz, along), dot(dq.xz, vec2(-along.y, along.x)));
        vec3 sq = vec3(at.x * 0.4, dq.y, at.y);
        vec4 s = veSample3DLod(pc.noiseTex, sq / (pc.shape.y * 0.62) + 0.71, 0.0);
        vec4 z = veSample3DLod(pc.noiseTex, sq / (pc.shape.y * 0.17) + 0.13, 0.0);
        float shreds = (s.g * 0.5 + s.b * 0.3 + z.g * 0.35 + z.b * 0.15) / 1.3;
        body -= pc.wisps * (1.0 - smoothstep(0.0, 0.45, body)) * smoothstep(0.3, 0.75, shreds) * 0.3;
        return clamp(body * mix(kCrisp, 2.4, pc.wisps), 0.0, 1.0) * amount;
    }
    return clamp(body * kCrisp, 0.0, 1.0) * amount;
}

// ---- Storm cells (cumulonimbus) ------------------------------------------------
// The storm map (vfx/Noise.hpp, generateStormMap), two layers of a volume. First:
// r, g = distance to the nearest tower's / anvil's outline (0.5 on it, more
// inside), b = how high the cloud stands there, a = its cell's order (the cells below
// `storm.x` stand in the sky). Second: r = the level at which an anvil's edge
// arrives (the anvils spread from their middles as `storm.x` rises).
const float kStormTowerRange = 0.125; // Noise.hpp: kStormTowerRange
const float kStormAnvilRange = 0.25;  // Noise.hpp: kStormAnvilRange
const float kStormOrderSpan = 0.85;   // Noise.hpp: kStormOrderSpan
const float kStormAnvilSpread = 10.0 / 3.0; // Noise.hpp: kStormAnvilSpread
const float kStormArrivalMax = 1.25;  // Noise.hpp: kStormArrivalMax
const float kStormTopMax = 1.25;      // Noise.hpp: kStormTopMax
const float kStormBulge = 6000.0;     // the most the noise below moves a surface outwards (m)
const float kStormSigma = 0.02;       // extinction per meter at density 1
const float kStormShadow = 0.03;      // the same for the light inside the cloud: deep shade between the lumps

// x = distance (m, negative inside) from the map position uv to the anvils' outline at the current
// storms level; g = the map's anvil channel there. y = how thick (m) the anvil is there, of at most
// `band`: thin at its edge, and around the tower that carries it it comes down to meet the tower,
// which flares into it like a trumpet rather than carrying a flat lid. `ragged` moves the edge (m).
vec2 stormAnvil(vec2 uv, float g, float ragged, float band)
{
    float sd = (0.5 - g) * 2.0 * kStormAnvilRange * pc.storm.z;
    if (sd >= kStormBulge) return vec2(sd, 0.0);
    vec2 more = veSample3DLod(pc.stormTex, vec3(uv, 0.75), 0.0).rg;
    sd = max(sd, (more.r * kStormArrivalMax - pc.storm.x) * kStormAnvilSpread * pc.storm.z);
    float flare = 1.0 - smoothstep(-2500.0, 4000.0, (0.5 - more.g) * 2.0 * kStormTowerRange * pc.storm.z);
    float thick = clamp(-(sd + ragged) * 0.14, 350.0, band) + flare * flare * band * 1.0 * clamp(-sd / 9000.0, 0.0, 1.0);
    return vec2(sd + ragged, thick);
}

// Density of the storm cells at p. Where it is 0, `gap` gets a distance (m) a
// ray that climbs or sinks `climb` metres per metre can go on without meeting
// cloud (its next step). `soft` > 0 is a sample towards the light: the towers
// alone (stormShade has the anvils), their surface blurred over `soft` metres,
// which is how far apart those samples are.
float stormDensity(vec3 p, float soft, float climb, out float gap)
{
    bool detail = soft <= 0.0;
    float alt = altitude(p);
    float base = pc.layer.x, depth = pc.storm.y - base;
    vec3 q = p + vec3(pc.stormOffset.x, 0.0, pc.stormOffset.y);
    vec2 uv = q.xz / pc.storm.z;
    vec4 m = veSample3DLod(pc.stormTex, vec3(uv, 0.25), 0.0);
    float sdTower = (0.5 - m.r) * 2.0 * kStormTowerRange * pc.storm.z;
    float sdAnvil = detail ? (0.5 - m.g) * 2.0 * kStormAnvilRange * pc.storm.z : 1e9;
    // A cell grows as the storms pass its order: narrow turrets first, their full height a little before
    // the anvil starts to spread.
    float grow = clamp((pc.storm.x - m.a * kStormOrderSpan) / (1.0 - kStormOrderSpan), 0.0, 1.0);
    float topAlt = base + depth * 0.96;     // the anvils' (they all flatten under the same lid)
    float band = depth * 0.15;              // the anvil is at most this thick away from its tower
    float top = base + depth * m.b * kStormTopMax * mix(0.4, 1.0, min(grow / 0.7, 1.0)); // the cloud's top here
    sdTower += (1.0 - grow) * 3000.0;       // (a young cell is a narrow turret, not a low slab)
    // (The top's height changes a few metres per metre along the ground, at the edge of a turret: a
    // ray above it may only come that much closer.)
    const float kStormSlope = 3.6;
    float clear = max(alt - (base + depth * 1.3), base - alt) / climb;
    float gapTower = grow <= 0.0 ? max(sdTower, 600.0)
                                 : max(max(sdTower - kStormBulge - soft, (alt - top - 2500.0) / kStormSlope), clear);
    float gapAnvil = max(sdAnvil - kStormBulge, max(topAlt - band * 2.3 - 1400.0 - alt, alt - topAlt - 400.0) / climb);
    gap = min(gapTower, gapAnvil);
    if (gap > 0.0) return 0.0;

    vec3 nq = q + vec3(0.0, -frame.time.x * 5.0, 0.0);
    vec4 n = veSample3DLod(pc.noiseTex, nq / 6500.0, 0.0);
    float billow = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
    float bulge = clamp((billow - 0.45) * 3600.0, -350.0, 2000.0);
    if (detail) {
        vec4 d = veSample3DLod(pc.noiseTex, nq / 2100.0 + 0.41, 0.0);
        bulge += (d.g * 0.625 + d.b * 0.25 + d.a * 0.125 - 0.5) * 900.0;
    }
    float density = 0.0;
    gap = gapTower;
    if (gapTower <= 0.0) {
        // The towers: the map's outline up to the map's height, which gives every turret its own dome.
        // (Big swells and shelves on the way up, from a stretch of the noise as large as the tower: no
        // two towers are the same drum.)
        float rise = smoothstep(0.0, 0.3, (alt - base) / depth);
        float swell = veSample3DLod(pc.noiseTex, vec3(q.x / 31000.0, alt / 14000.0, q.z / 31000.0) + 0.61, 0.0).r;
        float lean = veSample3DLod(pc.noiseTex, vec3(q.x / 11000.0, alt / 6000.0, q.z / 11000.0) + 0.17, 0.0).r;
        // Cauliflower: Worley billows at two scales swell the surface (more than they pinch it: the tower
        // stays whole), rising slowly. Away from the tower they fade, so no lumps hang in the air beside it.
        float side = sdTower + ((swell - 0.5) * 4000.0 + (lean - 0.5) * 2200.0) * rise;
        side -= bulge * (1.0 - 0.75 * smoothstep(400.0, 2200.0, side));
        float tower = max(side, (alt - top - bulge) / kStormSlope);
        density = clamp((soft * 0.5 - tower) / (280.0 + soft), 0.0, 1.0) * step(base, alt);
        // Next to a surface the gap is what is left to it, over how fast the terms above can change.
        gap = max(tower / 3.0, clear);
    }

    // The anvil: a sheet of ice under the top of the layer, thick against the tower and thin at its rim,
    // which frays into fibres along its drift.
    if (gapAnvil <= 0.0) {
        float streak = veSample3DLod(pc.noiseTex, vec3(q.x / 26000.0, alt / 5200.0, q.z / 9000.0), 0.0).r;
        float fibre = veSample3DLod(pc.noiseTex, vec3(q.x / 9000.0, 0.23, q.z / 2400.0) + 0.23, 0.0).r;
        vec2 anvil = stormAnvil(uv, m.g, -(streak - 0.5) * 4200.0 - (fibre - 0.5) * 2200.0 - bulge * 0.15, band);
        float rim = anvil.x;
        // (Its underside hangs in lumps where it is thick, against the tower.)
        float below = topAlt - anvil.y - bulge * (0.1 + 0.5 * clamp((anvil.y - band) / band, 0.0, 1.0));
        float above = topAlt + (streak - 0.5) * 300.0;
        float inside = min((alt - below) / 250.0, (above - alt) / 200.0);
        float body = clamp(-rim / 6000.0, 0.0, 1.0);
        density = max(density, clamp(inside, 0.0, 1.0) * body * sqrt(body) * (0.25 + 0.75 * fibre) * 0.7);
        gap = min(gap, max(rim / 3.0, max(below - alt, alt - above) / climb));
    } else {
        gap = min(gap, gapAnvil);
    }
    gap = max(gap, 0.0);
    return density;
}

// How much anvil lies between p and the sun (optical depth, in metres of density 1): one look at the
// map where the ray to the sun passes the anvils' height, so their shade is even and has soft edges
// (the coarse samples of the light march would step over the sheet or count it twice).
float stormShade(vec3 p, vec3 sunDir)
{
    float alt = altitude(p);
    float base = pc.layer.x, depth = pc.storm.y - base;
    float topAlt = base + depth * 0.96, band = depth * 0.15;
    if (alt >= topAlt) return 0.0;
    float rise = max(sunDir.y, 0.1);
    vec3 q = p + sunDir * (max(topAlt - band * 0.5 - alt, 0.0) / rise) + vec3(pc.stormOffset.x, 0.0, pc.stormOffset.y);
    vec2 uv = q.xz / pc.storm.z;
    float streak = veSample3DLod(pc.noiseTex, vec3(q.x / 26000.0, 0.5, q.z / 9000.0), 0.0).r;
    vec2 anvil = stormAnvil(uv, veSample3DLod(pc.stormTex, vec3(uv, 0.25), 0.0).g, -(streak - 0.5) * 4200.0, band);
    float body = clamp(-anvil.x / 6000.0, 0.0, 1.0);
    return min(anvil.y, topAlt - alt) / rise * body * sqrt(body) * 0.16;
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

// The ray's stretch (x = from, y = to; x >= y: none) between the altitudes `bottom` and `top`,
// seen from below, inside or above them.
vec2 shellSpan(vec3 ro, vec3 dir, float bottom, float top)
{
    vec2 inner = shellHit(ro, dir, kPlanetRadius + bottom);
    vec2 outer = shellHit(ro, dir, kPlanetRadius + top);
    if (outer.x > outer.y || outer.y <= 0.0) return vec2(0.0);
    if (ro.y < bottom) {
        if (dir.y <= 0.0) return vec2(0.0); // the ground is in the way
        return vec2(inner.y, outer.y);
    }
    return vec2(max(outer.x, 0.0), inner.x <= inner.y && inner.x > 0.0 ? inner.x : outer.y);
}

void main()
{
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec3 dir = veViewRay(inUV);
    vec3 ro = frame.cameraPosition.xyz;
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    // Only sky pixels (reversed-Z: depth 0 = nothing drawn).
    if (depth > 0.0) return;

    float jitter = veInterleavedGradientNoise(gl_FragCoord.xy + float(int(frame.time.z) % 64) * 5.588238);
    vec3 sunDir = VFX_SUN.xyz;
    float cosTheta = dot(dir, sunDir);
    // The clearing takes coverage away, not opacity: the clouds draw back from the sun with the crisp,
    // uneven edges they have elsewhere.
    if (pc.clearTo > 0.0) gOpen = smoothstep(pc.clearFrom, pc.clearTo, atan(length(cross(dir, sunDir)), cosTheta));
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

    // ---- The cloud layer ----
    vec3 scattered = vec3(0.0);
    float T = 1.0, layerAt = 1e9;
    vec2 span = shellSpan(ro, dir, pc.layer.x, pc.layer.y);
    // Aerial perspective: distant clouds fade into the sky colour (and beyond
    // ~60 km there is nothing left to march for).
    float fade = exp(-span.x * 0.00005);
    span.y = min(span.y, span.x + 15000.0);
    if (span.y > span.x && fade >= 0.02 && gOpen > 0.0) {
        // Coarse steps through clear air (the shape alone: cheap), fine ones inside a cloud: the billows
        // of its edge are a few hundred metres across, and steps longer than that would average them
        // into a smooth blob.
        int steps = int(pc.shape.w), lit = 0;
        float coarse = min((span.y - span.x) / float(steps), 450.0);
        float reached = 0.0, weight = 0.0;
        float t = span.x + jitter * coarse, done = span.x, miss = 0.0;
        bool inside = false;
        for (int i = 0; i < steps * 5 && lit < steps && t < span.y; ++i) {
            vec3 p = ro + dir * t;
            float stepLen = max(90.0, t * 0.005);
            if (!inside) {
                if (cloudDensity(p, false) <= 0.0) {
                    t += coarse;
                    continue;
                }
                // Found one: back to where the clear air was last seen, and in fine steps from there.
                t = max(t - coarse, done) + stepLen * fract(jitter + float(i) * 0.618);
                inside = true;
                miss = 0.0;
                continue;
            }
            float dens = cloudDensity(p, true);
            t += stepLen;
            done = t;
            if (dens <= 0.001) {
                miss += stepLen;
                if (miss > coarse) inside = false;
                continue;
            }
            miss = 0.0;
            ++lit;
            float at = t - stepLen;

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
                       + skyLight * (0.3 + 0.7 * h) + groundLight * (1.0 - h);

            float ext = dens * sigma;
            float stepT = exp(-ext * stepLen);
            scattered += T * light * (1.0 - stepT); // energy-conserving integration (albedo ~1)
            reached += T * (1.0 - stepT) * at;
            weight += T * (1.0 - stepT);
            T *= stepT;
            if (T < 0.01) break;
        }
        if (weight > 0.0) layerAt = reached / weight;
    }
    vec3 sky = vec3(0.0);
    if (T < 1.0 || pc.storm.x > 0.0) sky = vfxSampleSky(pc.skyLut, dir, sunDir);
    if (T < 1.0) scattered = mix(sky * (1.0 - T), scattered, fade);

    // ---- The storm cells ----
    // Sphere-traced through the storm map's distances, then in steps about a pixel long: these clouds are
    // surfaces at the distances they are seen from (tens of kilometres), and a fine step keeps their
    // outline crisp.
    if (pc.storm.x > 0.0) {
        vec2 reach = shellSpan(ro, dir, pc.layer.x, pc.layer.x + (pc.storm.y - pc.layer.x) * 1.3);
        reach.y = min(reach.y, 170000.0);
        vec3 stormScattered = vec3(0.0);
        float stormT = 1.0, reached = 0.0, weight = 0.0;
        // (Steps through clear air cost a fraction of a lit sample: a ray may take four times as many,
        // or the ones that pass close by a tower for a long way would end short of the cloud behind it.)
        int steps = int(pc.storm.w), lit = 0;
        float t = reach.x + jitter * max(70.0, reach.x * 0.006);
        for (int i = 0; i < steps * 4 && lit < steps && t < reach.y; ++i) {
            vec3 p = ro + dir * t;
            float stepLen = max(70.0, t * 0.006);
            float gap;
            float dens = stormDensity(p, 0.0, max(abs(dir.y), 0.03), gap);
            if (dens <= 0.001) {
                // (A different fraction of the gap for every pixel and frame: the map's distances come in
                // steps, and whole steps would arrive at the surface in bands.)
                t += max(gap, stepLen) * (0.7 + 0.3 * fract(jitter + float(i) * 0.618));
                continue;
            }
            // Towards the sun: steps that more than double, from the lumps next to p to the far side of
            // the tower (a short reach would let the sun in through every gap between two lumps).
            ++lit;
            float lightOD = 0.0, lt = 0.0, ls = 110.0, lightGap;
            for (int j = 0; j < 7; ++j) {
                lightOD += stormDensity(p + sunDir * (lt + ls * 0.5), ls, 1.0, lightGap) * ls;
                lt += ls;
                ls *= 1.85;
            }
            float shade = stormShade(p, sunDir);
            float tau = (lightOD + shade) * kStormShadow, thin = 1.0, sun = 0.0;
            for (int o = 0; o < kOctaves; ++o) {
                sun += phases[o] * exp(-tau * thin);
                thin *= kThin;
            }
            float alt = altitude(p);
            float h = clamp((alt - pc.layer.x) / (pc.storm.y - pc.layer.x), 0.0, 1.0);
            // The sky's light: little of it under the cloud (the base of a storm is dark: light reaches
            // it only from the sides) and in the folds between the lumps (what is overhead hides the sky).
            float overhead = max(stormDensity(p + vec3(0.0, 550.0, 0.0), 700.0, 1.0, lightGap), 1.0 - exp(-shade * 0.015));
            vec3 light = pc.sunColor.rgb * sun
                       + mix(skyLight, vec3(dot(skyLight, vec3(0.2126, 0.7152, 0.0722))), 0.65) * mix(0.16, 0.6, smoothstep(0.0, 0.4, h)) * mix(1.0, 0.5, overhead)
                       + groundLight * (1.0 - h) * (1.0 - h);
            // The air in between, densest near the ground: a far tower's foot sinks into the haze while its
            // top stays clear.
            float air = max(alt - ro.y, 100.0) / 2200.0;
            light = mix(sky, light, exp(-t * 0.000015 * (1.0 - exp(-air)) / air));

            float stepT = exp(-dens * kStormSigma * stepLen);
            stormScattered += stormT * light * (1.0 - stepT);
            reached += stormT * (1.0 - stepT) * t;
            weight += stormT * (1.0 - stepT);
            stormT *= stepT;
            if (stormT < 0.01) break;
            t += stepLen;
        }
        // Whichever is nearer along this ray covers the other.
        if (weight > 0.0) {
            scattered = reached / weight < layerAt ? stormScattered + stormT * scattered : scattered + T * stormScattered;
            T *= stormT;
        }
    }
    outColor = vec4(scattered, T);
}
