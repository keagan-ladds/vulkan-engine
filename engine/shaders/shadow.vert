#version 460
// Default shadow-map vertex shader (directional cascades AND point cubes,
// regular AND instanced draws).
//
// Contract for custom shadow vertex shaders (ShaderDesc::shadowVertex):
//   - position the vertex with lights.shadowViews[draw.viewIndex] * worldPos
//   - write the world position to location 0 (point shadows need it)
//   - write the UV to location 1 (alpha-tested "cutout" shadows need it)
//   - use veModelMatrix() so instanced draws work
//   - write a per-triangle seed to location 2 (flat uint; translucent shadow
//     casters pick their see-through pattern from it): veShadowLayerSeed(model)
// Copy this file and add your own vertex animation (e.g. wind) in between.
#include "ve.glsl"
#include "ve_wind.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;
layout(location = 5) in vec4 inWind; // painted wind weights (ve_wind.glsl)

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec2 outUV;
layout(location = 2) flat out uint outLayerSeed;

void main()
{
    mat4 model = veModelMatrix();
    vec4 world = model * vec4(inPosition, 1.0);
    world.xyz += veWindOffset(inPosition, model, veMaterial(), inWind); // sways like standard.vert
    outWorldPos = world.xyz;
    outUV = inUV;
    outLayerSeed = veShadowLayerSeed(model);
    gl_Position = lights.shadowViews[draw.viewIndex] * world;
}
