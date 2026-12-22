#version 460
// One face of a blurred copy of a reflection probe's cube
// (ReflectionProbePass; docs/24-reflection-probes.md): the source cube
// averaged over a cone around each texel's direction, weighted towards its
// middle. Each copy is made from the one before, so the cones add up.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "ve_probes.glsl"

layout(push_constant) uniform Push {
    uint source; // cube array (bindless)
    uint slot;   // the probe's cube in it
    uint face;
    uint taps;
    float radius; // tangent of the cone's half angle
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main()
{
    vec3 D = veCubeFaceDirection(pc.face, inUV);
    vec3 T = normalize(cross(D, abs(D.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(D, T);
    vec4 sum = vec4(0.0);
    float weight = 0.0;
    for (uint i = 0u; i < pc.taps; ++i) {
        // (a sunflower of taps: even over the cone's disc)
        float r = sqrt((float(i) + 0.5) / float(pc.taps));
        float a = float(i) * 2.39996323;
        vec3 dir = D + (T * cos(a) + B * sin(a)) * (r * pc.radius);
        float w = exp(-2.5 * r * r);
        sum += w * min(textureLod(veTexturesCubeArray[nonuniformEXT(pc.source)], vec4(dir, float(pc.slot)), 0.0), vec4(64.0));
        weight += w;
    }
    outColor = sum / weight; // (rgb: light times cover, a: cover)
}
