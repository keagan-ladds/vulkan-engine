#version 460
// One hull's wake at one place of the wake map: r = height (m), g = froth, b = foam, as the ripple simulation's.
//  - The V: waves along both arms, |side| = behind * tan(angle). Their crests stand still as the hull sees it, so a wave
//    of length l runs at the angle whose cosine is its own speed by the hull's.
//  - Across, between the arms, the longer waves that follow a slow hull.
//  - Foam: the water the hull has churned, a strip as wide as it is and slowly wider; the arms break near the hull.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(location = 0) in vec4 inWave;
layout(location = 1) in vec3 inSide;
layout(location = 2) flat in vec4 inHull;
layout(location = 3) flat in float inLasts;
layout(location = 0) out vec4 outMap;

void main()
{
    const float g = 9.81, tau = 6.2831853;
    float behind = inWave.x, age = inWave.y, v = max(inWave.z, 0.1), tangent = inWave.w;
    float hull = inHull.x, width = inHull.y, y = abs(inSide.x);
    vec2 at = inSide.yz;
    float froude = v / sqrt(g * hull);
    float going = smoothstep(0.08, 0.45, froude);

    // The arms.
    float l = max(min(2.0 * tau * v * v / (3.0 * g), hull), 0.25);
    float c = min(sqrt(g * l / tau) / v, 1.0), s = sqrt(1.0 - c * c);
    float k = tau / l;
    float arm = y - width * 0.3 - behind * tangent;
    float across = l * 0.55 + behind * 0.035;
    float near = 1.0 / sqrt(1.0 + behind / (5.0 * hull));
    float fade = exp(-2.2 * age / inLasts) * (1.0 - smoothstep(0.8, 1.0, age / inLasts));
    float high = inHull.z * width * 0.1 * going * near * fade;
    float uneven = 0.7 + 0.6 * veValueNoise(vec3(at / (l * 1.7), 3.0));
    float crest = cos(k * (behind * c - (y - width * 0.3) * s));
    float h = high * uneven * exp(-arm * arm / (across * across)) * crest;
    // Behind a slow hull.
    float slow = 1.0 - smoothstep(0.5, 0.9, froude);
    h += high * 0.45 * slow * (1.0 - smoothstep(0.6, 1.0, y / (behind * tangent + width))) * cos(g / (v * v) * behind);
    h *= smoothstep(0.0, hull * 0.15, behind);

    // Foam.
    float old = clamp(age / inLasts, 0.0, 1.0);
    float strip = width * (0.42 + 0.5 * (1.0 - exp(-age / 5.0)));
    float n = veValueNoise(vec3(at * 1.9, 0.0)) * 0.55 + veValueNoise(vec3(at * 0.6, 7.0)) * 0.45;
    float inside = smoothstep(1.0, 0.55, (y / strip) + (n - 0.5) * 0.7);
    float edge = 0.8 + 0.3 * smoothstep(0.25, 0.8, y / strip);
    float churned = smoothstep(hull * 0.75, hull * 1.0, behind) * smoothstep(0.15, 0.6, froude) * inHull.w;
    float foam = churned * inside * edge * (0.45 + 0.9 * n) * pow(1.0 - old, 1.4);
    float froth = churned * inside * (0.5 + n) * 1.1 * exp(-age / 1.3);
    // (the arms' crests break, close to the hull)
    float breaks = inHull.w * smoothstep(0.4, 1.0, froude) * exp(-behind / (3.5 * hull)) * smoothstep(0.05, 0.7, crest) * exp(-3.0 * arm * arm / (across * across));
    foam += breaks * (0.3 + 0.9 * n);
    outMap = vec4(h, froth + breaks * 0.35 * n, foam, 1.0);
}
