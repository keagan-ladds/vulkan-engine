#version 460
// Depth pre-pass of GrassPass (PassKind::DepthPrepass with grass_field.vert):
// depth, and the normal the grass is lit with (up) for LightVisibilityPass.
// A field is many blades deep; laid down first, only the nearest are lit.
// Drops exactly the pixels grass_card.frag drops: keep the test in step.
#include "ve.glsl"

layout(location = 3) in vec2 inUV;
layout(location = 0) out vec4 outNormal;

void main()
{
    VeMaterial m = veMaterial();
    if (m.textures[2] != VE_INVALID) {
        float a = veSample(m.textures[2], inUV).a;
        if ((a - m.params[5].y) / max(fwidth(a), 1e-4) + 0.5 < 0.5) discard;
    }
    outNormal = vec4(0.0, 1.0, 0.0, 1.0);
}
