#version 460
// Depth pre-pass of the standard shader family (PassKind::DepthPrepass, drawn
// with the material's own vertex program): lays down the depth of what the
// forward pass will show, so that pass shades each pixel once, and the
// geometric normal for LightVisibilityPass.
//
// It must drop exactly the pixels standard.frag, standard_painted.frag and
// standard_building.frag drop (LOD crossfade, alpha test): a pixel kept here
// and dropped there would show the background. Keep the tests in step.
#include "ve.glsl"

layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) flat in float inLodFade;

layout(location = 0) out vec4 outNormal; // for LightVisibilityPass: the geometric normal, w = 1 (2: light passes through)

void main()
{
    VeMaterial m = veMaterial();
    veLodDither(inLodFade);
    float cutoff = m.params[1].w;
    if (cutoff > 0.0) {
        float alpha = m.params[0].a * veSampleOr(m.textures[0], inUV * m.params[3].xy, vec4(1.0)).a;
        // standard.frag's vertex opacity (not where the alpha is occlusion: params[12].y).
        if (m.params[12].y <= 0.0) alpha *= mix(1.0, inColor.a, m.params[3].z);
        if (alpha < cutoff) discard;
    }
    vec3 N = dot(inNormal, inNormal) > 1e-12 ? normalize(inNormal) : vec3(0.0, 1.0, 0.0);
    outNormal = vec4(gl_FrontFacing ? N : -N, m.params[11].w > 0.0 ? 2.0 : 1.0);
}
