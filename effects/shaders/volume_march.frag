#version 460
// Draws smoke and fire volumes (vfx::EffectVolumePass): one ray per pixel, at
// reduced resolution, through the boxes of all of them, so those that overlap
// blend as they should. Empty space is stepped over by the coarse light grid (its alpha).
// Outputs: 0 = light (rgb) and how much of the scene shows through (a),
//          1 = how far off the smoke is (m along the ray, weighted by what shows), and
//              the scene's depth this texel stopped at (m).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx.glsl"
#include "fluid_look.glsl"
#include "effect_volumes.glsl"

layout(push_constant) uniform Push {
    uvec2 volumes; // address (VfxVolumeList)
    uint count;    // nearest first
    uint depthTex;
    uint steps;    // at most this many lit samples
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outDistance;

const int kMost = 8; // boxes one ray can go through

float mu;                // towards the sun along the ray
vec3 sunLight, skyLight;
vec3 groundLight;

// Light scattered once, twice, more often: each weaker, wider and reaching deeper.
vec3 phaseOf(float g)
{
    return vec3(mix(vfxPhaseHG(mu, -0.2), vfxPhaseHG(mu, g), 0.7), vfxPhaseHG(mu, g * 0.4) * 0.7, 0.6 / (4.0 * VE_PI)) * 2.5;
}

// Density (1/m) at p (the box's metres) and the light from there times it.
// sunSeen: below 0 until it is known (once for each box: the scene's shadow, at the smoke's face).
float sampleVolume(VfxVolume v, vec3 p, vec3 uvw, vec3 glow, vec3 phase, vec3 world, inout float sunSeen, out vec3 light)
{
    light = vec3(0.0);
    vec4 m;
    if (v.look.z > 0.0) {
        // Detail finer than the grid: small billows push the surface about, and
        // eat into the thin edges of smoke and flame.
        vec3 q = (p - vec3(0.0, v.flame.a, 0.0)) * (1.68 / v.box.x) + v.look.w;
        vec3 n0 = textureLod(veTextures3D[nonuniformEXT(v.tex.w)], q, 0.0).gba;
        vec3 n1 = textureLod(veTextures3D[nonuniformEXT(v.tex.w)], q * 3.3 + 0.37, 0.0).gba;
        vec3 off = ((n0 - 0.5) * 7.0 + (n1.yzx - 0.5) * 4.0) * v.look.z * v.box.z / vec3(v.box.x * 2.0, v.box.y, v.box.x * 2.0);
        m = textureLod(veTextures3D[nonuniformEXT(v.tex.x)], uvw + off, 0.0);
        float fine = dot(n0, vec3(0.5, 0.3, 0.2)) * 0.6 + dot(n1, vec3(0.5, 0.3, 0.2)) * 0.4;
        float eat = v.look.z * clamp(1.35 - 1.7 * fine, 0.0, 1.0);
        m.x = max(m.x - eat * 1.1 * (1.0 - smoothstep(0.5, 1.6, m.x)), 0.0);
        m.y = max(m.y - eat * 0.6, 0.0) * (1.0 + v.look.z * 0.25);
    } else {
        m = textureLod(veTextures3D[nonuniformEXT(v.tex.x)], uvw, 0.0);
    }
    float density = (m.x + min(m.z + m.y * 0.35, 0.6)) * v.look.x; // flame is see-through-ish by itself
    if (density <= 1e-3) return 0.0;
    if (sunSeen < 0.0) {
        int cascade;
        sunSeen = vfxSunShadowCascade(world, cascade);
    }
    vec2 tau = textureLod(veTextures3D[nonuniformEXT(v.tex.y)], uvw, 0.0).xy;
    vec3 direct = sunLight * sunSeen * dot(phase, exp(-tau.x * vec3(1.0, 0.35, 0.1)));
    vec3 around = (skyLight * (0.25 + 0.75 * exp(-tau.y * 0.4)) + groundLight * 0.25) * 0.35;
    if (v.more.x != VE_INVALID) glow += textureLod(veTextures3D[nonuniformEXT(v.more.x)], uvw, 0.0).rgb;
    light = density * (v.albedo.rgb * (direct + around + glow) + fluidGlow(m.y) * v.flame.rgb * v.look.y);
    return density;
}

// What was met so far along the ray.
vec3 light = vec3(0.0);
float through = 1.0, farness = 0.0, weight = 0.0;
void pass_(float density, vec3 scattered, float stride, float t)
{
    if (density <= 0.0) return;
    float p = exp(-density * stride), got = through * (1.0 - p);
    light += got * scattered / density;
    farness += got * t;
    weight += got;
    through *= p;
}

void main()
{
    float depth = veSampleLod(pc.depthTex, inUV, 0.0).r;
    vec3 ro = frame.cameraPosition.xyz;
    vec3 rd = veViewRay(inUV);
    float sceneDepth = depth > 0.0 ? veLinearDepth(depth) : 60000.0;
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    outDistance = vec2(0.0, sceneDepth);
    float far = sceneDepth / max(dot(rd, frame.cameraForward.xyz), 1e-3);

    VfxVolumeList list = VfxVolumeList(pc.volumes);
    int hits = 0;
    uint which[kMost];
    vec2 span[kMost];
    for (uint i = 0u; i < pc.count && hits < kMost; ++i) {
        VfxVolume v = list.v[i];
        vec2 s = vfxBoxHit(v, vfxToBox(v, ro, 1.0), vfxToBox(v, rd, 0.0));
        s = vec2(max(s.x, 0.0), min(s.y, far));
        if (s.x >= s.y) continue;
        which[hits] = i;
        span[hits] = s;
        ++hits;
    }
    if (hits == 0) return;

    bool lit = frame.lightCounts.x > 0u;
    mu = dot(rd, lit ? -lights.directional[0].direction.xyz : vec3(0.0, 1.0, 0.0));
    sunLight = lit ? lights.directional[0].color.rgb : vec3(0.0);
    skyLight = frame.ambientSky.rgb;
    groundLight = frame.ambientGround.rgb;
    float jitter = fract(veInterleavedGradientNoise(gl_FragCoord.xy) + frame.time.z * 0.61803399);

    // (A cell-long step near the camera; further off as long as a pixel is wide; longer
    // once there is little left to see.)
#define STRIDE(cell) (max((cell) * 0.9, t * 0.0015) * (1.0 + 1.5 * (1.0 - through)))
    if (hits == 1) { // nearly all of them: the same as below, without its bookkeeping
        VfxVolume v = list.v[which[0]];
        vec3 o = vfxToBox(v, ro, 1.0), d = vfxToBox(v, rd, 0.0), phase = phaseOf(v.albedo.a);
        float cell = v.box.z * v.box.w, t = span[0].x, end = span[0].y, sunSeen = -1.0;
        t += STRIDE(cell) * jitter;
        uint used = 0u;
        for (int i = 0; i < 400 && t < end && used < pc.steps; ++i) {
            vec3 p = o + d * t, uvw = vfxBoxUvw(v, p), scattered;
            vec4 glow = textureLod(veTextures3D[nonuniformEXT(v.tex.z)], uvw, 0.0);
            if (glow.a < 2e-3) { t += cell * 2.0; continue; } // nothing within half a coarse cell
            ++used;
            float stride = STRIDE(cell), density = sampleVolume(v, p, uvw, glow.rgb, phase, ro + rd * t, sunSeen, scattered);
            pass_(density, scattered, stride, t);
            if (through < 0.01) { through = 0.0; break; }
            t += stride;
        }
    } else {
        float sunSeen[kMost], t = 1e9, end = 0.0;
        for (int h = 0; h < hits; ++h) {
            sunSeen[h] = -1.0;
            t = min(t, span[h].x);
            end = max(end, span[h].y);
        }
        uint used = 0u;
        bool first = true;
        for (int i = 0; i < 400 && t < end && used < pc.steps; ++i) {
            // How far to go from here: as fine as the finest box it is in, or on to the next box.
            float stride = 1e9, next = 1e9;
            uint here = 0u;
            vec3 glows[kMost];
            for (int h = 0; h < hits; ++h) {
                if (t < span[h].x) { next = min(next, span[h].x); continue; }
                if (t >= span[h].y) continue;
                VfxVolume v = list.v[which[h]];
                vec4 glow = textureLod(veTextures3D[nonuniformEXT(v.tex.z)], vfxBoxUvw(v, vfxToBox(v, ro + rd * t, 1.0)), 0.0);
                glows[h] = glow.rgb;
                float cell = v.box.z * v.box.w;
                if (glow.a >= 2e-3) here |= 1u << h;
                stride = min(stride, glow.a >= 2e-3 ? STRIDE(cell) : cell * 2.0);
            }
            if (stride > 1e8) { t = next; first = true; continue; } // between two boxes
            if (first) { t += stride * jitter; first = false; continue; }
            if (here != 0u) {
                ++used;
                vec3 scattered = vec3(0.0);
                float density = 0.0;
                for (int h = 0; h < hits; ++h) {
                    if ((here & (1u << h)) == 0u) continue;
                    VfxVolume v = list.v[which[h]];
                    vec3 world = ro + rd * t, p = vfxToBox(v, world, 1.0), one;
                    density += sampleVolume(v, p, vfxBoxUvw(v, p), glows[h], phaseOf(v.albedo.a), world, sunSeen[h], one);
                    scattered += one;
                }
                pass_(density, scattered, stride, t);
                if (through < 0.01) { through = 0.0; break; }
            }
            t += stride;
        }
    }
    if (weight <= 0.0) return;
    outColor = vec4(light, through);
    outDistance.x = farness / weight;
}
