#version 460
// Wireframe overlay (RendererSettings::wireframe): a flat colour per line,
// blended over the lit scene. The vertex program is the material's own, so
// instancing, wind sway, skinning and impostor cards line up with the fill.
// draw.lightIndex says what drew the triangles (Renderer::drawWireframe):
// 0 = a mesh without LODs, 1..4 = instance LOD 0..3, 5 = an impostor.
#include "ve.glsl"

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outNormal; // (bound, not written: write mask 0)
layout(location = 2) out vec4 outAlbedo;

void main()
{
    const vec3 colours[6] = vec3[](vec3(0.85, 0.85, 0.85), // plain mesh
                                   vec3(0.20, 1.00, 0.25), // LOD 0
                                   vec3(1.00, 0.95, 0.15), // LOD 1
                                   vec3(1.00, 0.55, 0.10), // LOD 2
                                   vec3(1.00, 0.15, 0.10), // LOD 3
                                   vec3(1.00, 0.20, 1.00)); // impostor
    outColor = vec4(colours[min(draw.lightIndex, 5u)], 0.85);
    outNormal = vec4(0.0);
    outAlbedo = vec4(0.0);
}
