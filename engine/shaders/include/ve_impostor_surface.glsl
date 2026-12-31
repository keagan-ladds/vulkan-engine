// =============================================================================
// ve_impostor_surface.glsl - what an impostor shows at a pixel (fragment stage):
// impostor.frag and its depth pre-pass (impostor_prepass.frag), which must drop
// the same pixels.
// =============================================================================
#ifndef VE_IMPOSTOR_SURFACE_GLSL
#define VE_IMPOSTOR_SURFACE_GLSL

#include "ve.glsl"
#include "ve_impostor.glsl"

// The atlas blended for the view ray from `inObjCamera` through `inObjPos`
// (object space). `albedo`: rgb premultiplied by a, the coverage (below
// params[1].y nothing is there); `normal`: object space, not normalized;
// `roughTrans`: roughness and translucency, times the coverage.
void veImpostorSurface(VeMaterial m, vec3 inObjPos, vec3 inObjCamera, out vec4 albedo, out vec3 normal, out vec2 roughTrans)
{
    vec3 centre = m.params[0].xyz;
    float radius = m.params[0].w;
    float N = m.params[1].x;

    // Which frames see the object from (about) our direction?
    vec3 v = inObjCamera - centre;
    v.y = max(v.y, 0.0);
    v = length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
    ivec2 f[3];
    vec3 w;
    veImpostorFrames(v, N, f[0], f[1], f[2], w);

    // Blend the three frames, each sampled where our view ray crosses its plane.
    // The normal atlas holds values scaled by coverage (impostor_bake.frag):
    // summed with the same weights, dividing by the summed coverage undoes it.
    vec3 dir = normalize(inObjPos - inObjCamera);
    albedo = vec4(0.0);
    normal = vec3(0.0);
    roughTrans = vec2(0.0);
    for (int k = 0; k < 3; ++k) {
        bool inside;
        vec2 frameUV;
        vec2 uv = veImpostorFrameUV(f[k], N, inObjCamera, dir, centre, radius, inside, frameUV);
        // Explicit gradients, taken here in uniform control flow: implicit
        // ones are undefined inside the `inside` branch, and the atlas uv
        // jumps at frame borders (which picked blurry mips there).
        vec2 dx = dFdx(frameUV) / N, dy = dFdy(frameUV) / N;
        if (!inside) continue;
        vec4 a = veSampleGrad(m.textures[0], uv, dx, dy);
        if (a.a <= 0.0) continue; // contributes nothing below
        // Weight by alpha (premultiplied) so empty texels don't bleed their
        // background colour into the blend.
        albedo += vec4(a.rgb * a.a, a.a) * w[k];
        vec4 nt = veSampleGrad(m.textures[1], uv, dx, dy);
        vec3 fd, fr, fu;
        veImpostorFrameBasis(f[k], N, fd, fr, fu);
        normal += veImpostorNormal(nt, a.a, fd, fr, fu) * (w[k] * a.a);
        roughTrans += nt.ba * w[k];
    }
}

// The world-space normal of that surface; `rotation`: object to world.
vec3 veImpostorWorldNormal(mat3 rotation, vec3 normal) { return normalize(rotation * normalize(normal + vec3(0, 1e-4, 0))); }

#endif
