#version 460
// The height up to which the terrain shades the air from the sun, for every
// spot of a square around the camera (vfx::TerrainShade): marches a height map
// towards the sun. The highest lines from the sun's lower and upper edge over
// any ground on the way are where the shadow's edge begins and ends.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx.glsl"

layout(push_constant) uniform Push {
    vec4 sun;     // xyz towards the sun, w = angular radius of its disc
    vec4 area;    // x = side of the square (m), y = the highest ground in it (m, like the map's heights)
    uint heights; // height map (R16F, metres above the square's lowest ground)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec2 outShade; // shadow height (as the map's heights), half the width of its edge (m)

const int HEIGHTS = 256; // the height map's side

void main()
{
    float across = length(pc.sun.xz);
    outShade = vec2(-1000.0, 1.0);
    if (across < 1e-3) return; // overhead
    vec2 dir = pc.sun.xz / across;
    float slope = pc.sun.y / across; // how much the way to the sun climbs per metre
    float spread = tan(pc.sun.w);    // ... and how much the light from the disc's edges spreads
    float stepUv = 1.5 / float(HEIGHTS);
    float stepM = stepUv * pc.area.x;
    // Below `dark` none of the disc shows, above `lit` all of it. Each is the highest over all the ground on the way, on
    // its own: the edge then changes smoothly where a far ridge (a wide edge) takes over from ground close by.
    float dark = -1000.0, lit = -1000.0;
    for (int i = 1; i < HEIGHTS; ++i) {
        vec2 uv = inUV + dir * (stepUv * float(i));
        float s = stepM * float(i);
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        if (slope > spread && pc.area.y - s * (slope - spread) < dark) break; // nothing further out reaches as high
        float h = veSampleLod(pc.heights, uv, 0.0).r - s * slope;
        dark = max(dark, h - s * spread);
        lit = max(lit, h + s * spread);
    }
    outShade = vec2(0.5 * (dark + lit), max(0.5 * (lit - dark), 1.0));
}
