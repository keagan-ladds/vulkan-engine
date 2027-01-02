#version 460
// The wake map (vfx::WakePass): a strip along each hull's path, one quad from a point to the next, seen from above.
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

struct VfxWakePoint {
    vec4 place; // x, z, direction x, z
    vec4 wave;  // metres behind the bow, age (s), speed (m/s), tangent of the V's angle
    vec4 hull;  // length, width (m), waves, foam
    vec4 more;  // seconds the foam lasts, joined to the next, half the width drawn (m)
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VfxWakePoints { VfxWakePoint p[]; };

layout(push_constant) uniform Push {
    VfxWakePoints points;
    vec2 corner; // the window's (world x, z)
    float size;  // m
    float texel; // m
} pc;

layout(location = 0) out vec4 outWave;       // behind, age, speed, tangent
layout(location = 1) out vec3 outSide;       // metres to the side of the path; world x, z
layout(location = 2) flat out vec4 outHull;
layout(location = 3) flat out float outLasts;

void main()
{
    VfxWakePoint a = pc.points.p[gl_InstanceIndex];
    const vec2 corners[6] = vec2[](vec2(0, -1), vec2(1, -1), vec2(1, 1), vec2(0, -1), vec2(1, 1), vec2(0, 1));
    vec2 c = corners[gl_VertexIndex];
    gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
    outHull = a.hull;
    outLasts = a.more.x;
    outWave = vec4(0.0);
    outSide = vec3(0.0);
    if (a.more.y < 0.5) return; // (a path ends here)
    VfxWakePoint p = c.x > 0.5 ? pc.points.p[gl_InstanceIndex + 1] : a;
    float side = c.y * p.more.z;
    vec2 at = p.place.xy + vec2(-p.place.w, p.place.z) * side;
    outWave = p.wave;
    outSide = vec3(side, at);
    gl_Position = vec4((at - pc.corner) / pc.size * 2.0 - 1.0, 0.0, 1.0);
}
