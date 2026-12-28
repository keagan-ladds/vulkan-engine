#version 460
// @ve-ray-tracing (shadow rays where shadows are ray traced: cmake/Shaders.cmake)
// LightVisibilityPass, first step, at half size: sky visibility and the ground
// bounce's visibility of one pixel in every 2x2: by turns, as on a chessboard,
// the nearest and the farthest, so a post in front of a wall and the wall
// behind it both have a texel close by. Both terms change slowly over a
// surface; light_visibility.frag spreads them over its pixels.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve_visibility_terms.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outSoft; // xyz = veSoftVisibility, w = which pixel (k / 3)

void main()
{
    outSoft = vec4(1.0);
    ivec2 texel = ivec2(gl_FragCoord.xy);
    float way = ((texel.x ^ texel.y) & 1) == 0 ? 1.0 : -1.0;
    int kept = 0;
    float depth = 0.0;
    for (int k = 0; k < 4; ++k) {
        float d = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.x)], veSoftPixel(texel, k), 0).r;
        if (d > 0.0 && (depth <= 0.0 || d * way > depth * way)) { // (not the sky, if there is anything else)
            depth = d;
            kept = k;
        }
    }
    outSoft.w = float(kept) / 3.0;
    ivec2 pixel = veSoftPixel(texel, kept);
    vec4 g = texelFetch(veTextures[nonuniformEXT(frame.builtinTextures.z)], pixel, 0);
    if (depth <= 0.0 || g.w <= 0.0) return;
    outSoft.xyz = veSoftVisibility(vePixelWorld(pixel, depth), normalize(g.xyz));
}
