#version 460
// Icon baking (ve/ui/IconBaker: PartsRenderer): triangle edges in one colour.
// With icon_material.vert or icon_impostor.vert, whose push constants both
// have a colour here (the sun's when they are filled).
layout(push_constant) uniform Push {
    layout(offset = 96) vec4 color;
} pc;

layout(location = 0) out vec4 outColor;

void main()
{
    outColor = vec4(pc.color.rgb, 1.0);
}
