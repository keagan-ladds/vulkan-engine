#ifndef VE_PROBES_GLSL
#define VE_PROBES_GLSL
// Reflection probe cubes (ReflectionProbes.hpp): which way a texel of a face
// looks. The passes that light and blur the cubes draw one face at a time.

// The direction of the texel at `uv` (0..1, as fullscreen.vert gives it) of
// cube face `face` (+X, -X, +Y, -Y, +Z, -Z): the inverse of the matrices the
// faces are captured with (ReflectionProbePass::schedule).
vec3 veCubeFaceDirection(uint face, vec2 uv)
{
    const vec3 dirs[6] = vec3[6](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
    const vec3 ups[6] = vec3[6](vec3(0, -1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1), vec3(0, -1, 0), vec3(0, -1, 0));
    vec3 f = dirs[face];
    vec3 s = normalize(cross(f, ups[face]));
    vec3 u = cross(s, f);
    vec2 ndc = uv * 2.0 - 1.0;
    return normalize(f + s * ndc.x + u * ndc.y);
}

#endif // VE_PROBES_GLSL
