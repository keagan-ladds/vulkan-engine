#version 460
// Depth pre-pass of impostors (PassKind::DepthPrepass with impostor.vert):
// distant trees stand many cards deep, and only the nearest is lit. Writes the
// normal for LightVisibilityPass. Drops exactly the pixels impostor.frag
// drops: keep the tests in step.
#include "ve_impostor_surface.glsl"

layout(location = 1) in vec3 inObjPos;
layout(location = 2) flat in vec3 inObjCamera;
layout(location = 3) flat in mat3 inRotation;
layout(location = 7) flat in float inLodFade;

layout(location = 0) out vec4 outNormal; // w = 1 (2: light passes through)

void main()
{
    VeMaterial m = veMaterial();
    vec4 albedo;
    vec3 normal;
    vec2 roughTrans;
    veImpostorSurface(m, inObjPos, inObjCamera, albedo, normal, roughTrans);
    veLodDither(inLodFade);
    if (albedo.a < m.params[1].y) discard;
    outNormal = vec4(veImpostorWorldNormal(inRotation, normal), roughTrans.y > 0.0 ? 2.0 : 1.0);
}
