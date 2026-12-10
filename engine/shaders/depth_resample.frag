#version 460
// SceneDepth (render size) -> PostDepth (output size) while upscaling
// (ve::UpscalePass), so passes drawn over the output can depth-test.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint depth; // SceneDepth
} pc;

layout(location = 0) in vec2 inUV;

void main()
{
    gl_FragDepth = textureLod(veTextures[nonuniformEXT(pc.depth)], inUV, 0.0).r;
}
