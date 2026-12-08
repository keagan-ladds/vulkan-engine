#version 460
// Rivers and lakes, far (ve::WaterSurface's far level; docs/11-rivers.md 8):
// body colour, the sky's fresnel reflection and a soft sun glint. No depth
// read, no flow, no ray tracing: a few ALU ops per pixel. A river narrower
// than a few pixels fades out instead of flickering.
// Material: as river.frag (params[0] deep colour, params[1] shallow colour,
// textures[0] sky view LUT).
#include "ve_lighting.glsl"
#include "vfx.glsl"
#include "vfx_water.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec3 inFlow;
layout(location = 3) in vec4 inColor; // r turbulence, g shore, b flowing, a fade
layout(location = 0) out vec4 outColor;

void main()
{
    VeMaterial m = veMaterial();
    vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
    float alpha;
    vec3 color = vfxWaterFar(m, inWorldPos, V, alpha);
    // Rivers (u = 0..1 across): fade out below ~3 pixels wide.
    if (inColor.b > 0.5) alpha *= smoothstep(1.5, 4.0, 1.0 / max(fwidth(inUV.x), 1e-4));
    outColor = vec4(color, alpha * inColor.a);
}
