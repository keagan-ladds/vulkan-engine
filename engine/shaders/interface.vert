#version 460
// Dear ImGui's triangles, as its Vulkan backend draws them, for the pipeline
// UiPass uses on HDR displays (the backend's own has the SDR format built in).
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec4 inColor;

layout(push_constant) uniform Push {
    vec2 scale;
    vec2 translate;
} pc;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outUV;

void main()
{
    outColor = inColor;
    outUV = inUV;
    gl_Position = vec4(inPosition * pc.scale + pc.translate, 0.0, 1.0);
}
