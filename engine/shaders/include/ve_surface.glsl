// =============================================================================
// ve_surface.glsl - transparent surfaces lit once per pixel (TransparentSurfacePass).
//
// A blended surface whose shading is expensive (water) is drawn in two steps:
//
//   ShaderDesc::surfaceFragment  runs for every triangle: writes what the
//       shading needs to know into two small targets, nothing else.
//           if (!veSurfaceCovers(opacity) || veSurfaceHidden()) discard;
//           outData = ...; outMaterial = veSurfaceMaterial(spare);
//   ShaderDesc::surfaceShade     runs once per pixel, over the whole screen, in
//       the transparent pass:
//           VeSurfacePixel p;
//           if (!veSurfacePixel(p)) discard;
//           ... p.data, p.material, p.position
//
// A pixel holds one surface, the last one drawn (they are drawn back to
// front, without a depth test among them), so only what covers the pixel fully
// goes that way. Where the surface fades (over another one that shows through
// it), ShaderDesc::fragment draws it as ever; in frames with the two steps it
// starts with
//
//   if (veSurfaceDrawn() && veSurfaceCovers(opacity)) discard;
//
// There are no useful screen derivatives in the second step: neighbouring
// pixels can be different surfaces. Use veSampleGrad with veFlatFootprint.
// =============================================================================
#ifndef VE_SURFACE_GLSL
#define VE_SURFACE_GLSL

#include "ve.glsl"

// Whether a surface this opaque (0..1) hides any other one under it.
bool veSurfaceCovers(float opacity) { return opacity >= 0.999; }

// ShaderDesc::fragment: the parts of this draw that cover their pixels are in the surface pass.
bool veSurfaceDrawn() { return (draw.flags & VE_DRAW_FLAG_SURFACE) != 0u; }

// ShaderDesc::surfaceFragment: something opaque is in front of this fragment.
bool veSurfaceHidden() { return gl_FragCoord.z < texelFetch(veTextures[frame.builtinTextures.x], ivec2(gl_FragCoord.xy), 0).r; }

// ShaderDesc::surfaceFragment, location 1 (8 bits a channel): the draw's material and two values 0..1.
vec4 veSurfaceMaterial(vec2 spare)
{
    return vec4(float(draw.materialIndex & 255u) / 255.0, float(draw.materialIndex >> 8) / 255.0, spare);
}

// What the surface pass stored for this pixel.
struct VeSurfacePixel {
    vec3 position;       // world
    float depth;         // as gl_FragCoord.z
    vec4 data;           // surfaceFragment's location 0 (16-bit floats)
    vec2 spare;          // veSurfaceMaterial's
    uint materialIndex;  // into materials[]
};

// ShaderDesc::surfaceShade: reads this pixel. False: no such surface here.
bool veSurfacePixel(out VeSurfacePixel p)
{
    ivec2 at = ivec2(gl_FragCoord.xy);
    p.depth = texelFetch(veTextures[uint(draw.custom.x + 0.5)], at, 0).r;
    if (p.depth <= 0.0) return false;
    p.data = texelFetch(veTextures[uint(draw.custom.y + 0.5)], at, 0);
    vec4 m = texelFetch(veTextures[uint(draw.custom.z + 0.5)], at, 0);
    p.materialIndex = uint(m.x * 255.0 + 0.5) | (uint(m.y * 255.0 + 0.5) << 8);
    p.spare = m.zw;
    p.position = veWorldFromDepth(gl_FragCoord.xy * frame.screenSize.zw, p.depth);
    return true;
}

// How far one pixel to the right (`dx`) and down (`dy`) moves over level
// ground (world x, z) at `p`, whose depth (as gl_FragCoord.z) is `depth`: what
// dFdx(p.xz), dFdy(p.xz) are on a level surface, without looking at the
// neighbouring pixels.
void veFlatFootprint(vec3 p, float depth, out vec2 dx, out vec2 dy)
{
    vec4 c = frame.viewProj * vec4(p, 1.0);
    vec2 uv = c.xy / c.w * 0.5 + 0.5;
    vec3 at = veWorldFromDepth(uv, depth);
    vec3 right = veWorldFromDepth(uv + vec2(frame.screenSize.z, 0.0), depth) - at;
    vec3 down = veWorldFromDepth(uv + vec2(0.0, frame.screenSize.w), depth) - at;
    // Slid along the view ray back onto the level plane (at most 1000 times
    // as far as it is wide: the horizon).
    vec3 ray = p - frame.cameraPosition.xyz;
    float fall = min(ray.y, -1e-3 * length(ray));
    if (ray.y > 0.0) fall = max(ray.y, 1e-3 * length(ray)); // (seen from below)
    dx = right.xz - ray.xz * (right.y / fall);
    dy = down.xz - ray.xz * (down.y / fall);
}

#endif
