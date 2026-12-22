#version 460
// Water ripple and foam simulation, one cascade, one step (vfx::WaterSimPass;
// docs/11-rivers.md section 9). State: r = surface height (m, relative to the
// still surface), g = last step's height, b = foam 0..1 (bubbles lying on the
// surface: lasts seconds), a = froth 0..1.5 (water full of air, white all
// through: lasts a fraction of a second).
//  - Scroll: the window moved by `shift` texels since the last step (whole
//    texels); what comes in starts flat.
//  - Flow: every texel reads where its water was a step ago (flow grid rg,
//    m/s), so ripples and foam drift downstream.
//  - Waves: h' = h + (h - h_prev) * damping + (c dt / dx)^2 * laplacian(h).
//    On land (flow grid b = 0) they die out quickly: shores absorb them.
//  - Impulses (the first step of a frame): under a smooth bump of its radius
//    (at least 1.5 texels, the push spread to keep the same volume) each
//    raises a bow ahead of its motion and a trough behind it (a moving body
//    shoves water forward: visible at once, not only once rings spread),
//    pushes the surface down a little (a still splash: all down), and churns
//    air in: froth, and a little foam.
//  - Foam: froth dies quickly and leaves part of itself as foam (its bubbles
//    come up and lie on the surface); where the surface moves fast (the
//    crown of a splash falling back, the first rings, a steep wake) more
//    foam forms; all of it fades, and drifts with the flow.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint state;        // previous state (sampled index)
    uint flow;         // flow grid (sampled index; VE_INVALID: still water everywhere)
    uint impulses;     // 256 x 2: row 0 = xyz position, w radius; row 1 = xy velocity, z push (m), w foam
    uint impulseCount;
    vec2 origin;       // window corner (world x, z)
    float size;        // window width (m)
    float dt;          // step (s)
    vec2 shift;        // scroll since the last step (texels)
    vec2 flowOrigin;   // flow grid corner (world x, z)
    float flowSize;    // flow grid width (m)
    float waveSpeed;   // m/s
    float damping;     // 1/s
    float foamDecay;   // 1/s
    uint flags;        // 1 reset, 2 impulses, 4 foam
    float texel;       // texel size (m)
    float frothDecay;  // 1/s
    float breakSpeed;  // m/s: the surface's up and down speed from which foam forms (0 = never)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outState;

const uint kReset = 1u, kImpulses = 2u, kFoam = 4u;

vec4 flowAt(vec2 world)
{
    if (pc.flow == VE_INVALID) return vec4(0.0, 0.0, 1.0, 0.0);
    return veSampleLod(pc.flow, (world - pc.flowOrigin) / pc.flowSize, 0.0);
}

// The last state at `uv` of this step's window (0 outside the old window).
vec4 last(vec2 uv)
{
    vec2 old = uv + pc.shift * (pc.texel / pc.size);
    if (any(lessThan(old, vec2(0.0))) || any(greaterThan(old, vec2(1.0)))) return vec4(0.0);
    return veSampleLod(pc.state, old, 0.0);
}

void main()
{
    vec2 world = pc.origin + inUV * pc.size;
    float h = 0.0, before = 0.0, foam = 0.0, froth = 0.0;
    if ((pc.flags & kReset) == 0u) {
        vec4 f = flowAt(world);
        vec2 from = inUV - f.xy * (pc.dt / pc.size);
        float d = pc.texel / pc.size;
        vec4 c = last(from);
        float lap = last(from - vec2(d, 0.0)).r + last(from + vec2(d, 0.0)).r + last(from - vec2(0.0, d)).r +
                    last(from + vec2(0.0, d)).r - 4.0 * c.r;
        float k = pc.waveSpeed * pc.dt / pc.texel;
        k = min(k * k, 0.45);
        float wet = clamp(f.z, 0.0, 1.0);
        float damp = exp(-pc.damping * (1.0 + 12.0 * (1.0 - wet)) * pc.dt);
        before = c.r;
        h = c.r + (c.r - c.g) * damp + k * lap;
        h *= exp(-0.2 * pc.dt); // (no drift: the surface settles back to rest)
        foam = c.b * exp(-pc.foamDecay * pc.dt) * mix(0.9, 1.0, wet);
        float popped = c.a * (1.0 - exp(-pc.frothDecay * pc.dt));
        froth = c.a - popped;
        if ((pc.flags & kFoam) != 0u) {
            // (unevenly: foam never forms as a neat disc)
            float uneven = veValueNoise(vec3(world * 2.6, 0.0)) * veValueNoise(vec3(world * 7.0 + 31.0, 0.0)) * 3.0;
            foam += popped * 0.3 * (0.4 + uneven);
            float rate = abs(h - c.r) / max(pc.dt, 1e-4);
            if (pc.breakSpeed > 0.0) foam += smoothstep(pc.breakSpeed, pc.breakSpeed * 2.5, rate) * 0.9 * pc.dt * wet * uneven;
        }
    }
    if ((pc.flags & kImpulses) != 0u) {
        for (uint i = 0u; i < pc.impulseCount; ++i) {
            vec4 a = texelFetch(veTextures[nonuniformEXT(pc.impulses)], ivec2(int(i), 0), 0);
            vec4 b = texelFetch(veTextures[nonuniformEXT(pc.impulses)], ivec2(int(i), 1), 0);
            float r = max(a.w, pc.texel * 1.5);
            vec2 dp = world - a.xz;
            float q = dot(dp, dp) / (r * r);
            if (q >= 1.0) continue;
            float w = (1.0 - q) * (1.0 - q);
            float spread = (a.w * a.w) / (r * r); // (the same volume when widened)
            float speed = length(b.xy);
            float ahead = speed > 0.05 ? dot(dp / r, b.xy / speed) : 0.0; // -1 behind .. 1 ahead
            float moving = clamp(speed / 1.5, 0.0, 1.0);
            // (the height, not the last one: the shape starts moving)
            h += b.z * w * spread * (0.8 * ahead * moving - mix(1.5, 0.25, moving));
            if ((pc.flags & kFoam) != 0u) {
                froth += b.w * w * 1.5;
                foam += b.w * w * 0.2;
            }
        }
    }
    outState = vec4(clamp(h, -2.0, 2.0), clamp(before, -2.0, 2.0), clamp(foam, 0.0, 1.0), clamp(froth, 0.0, 1.5));
}
