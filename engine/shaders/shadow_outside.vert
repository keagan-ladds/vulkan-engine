#version 460
// The part of a shadow cascade that nobody looks up (ShadowView::outside): up
// to four lines, and everything beyond each of them at the nearest depth.
// Drawn first (ShadowPass), so casters there are rejected before they are
// shaded. 24 vertices, no vertex buffer.

layout(push_constant) uniform Push {
    vec4 lines[4]; // clip space: outside where dot(xy, position) + z < 0; all 0 = no line
} pc;

void main()
{
    vec3 line = pc.lines[gl_VertexIndex / 6].xyz;
    int corner = gl_VertexIndex % 6;
    vec2 at = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
    // A quad on the line: 8 to either side along it, 8 outwards (the map is 2 x 2).
    vec2 inside = line.xy, along = vec2(-inside.y, inside.x);
    gl_Position = vec4(-line.z * inside + (along * at.x - inside * at.y) * 8.0, 0.0, 1.0);
}
