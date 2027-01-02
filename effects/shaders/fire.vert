#version 460
// What a fire has besides its flames: the horizontal bed of coals (fire.frag),
// or the heat-haze sheet above them (fire_haze.frag).
#include "ve.glsl"

layout(location = 0) in vec4 inBaseHeight; // xyz base, w height
layout(location = 1) in vec4 inShape;      // radius, intensity, seed, kind (1 coals, 2 haze)
layout(location = 2) in vec4 inLean;       // xz tip lean (m), temperature
layout(location = 3) in vec4 inAnim;       // time

layout(location = 0) out vec2 outUV;
layout(location = 1) flat out vec4 outShape;
layout(location = 2) flat out vec4 outParams; // temperature, time
layout(location = 3) out float outViewDepth;

void main()
{
    const vec2 corners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[gl_VertexIndex];
    vec3 base = inBaseHeight.xyz;
    float height = inBaseHeight.w, radius = inShape.x;
    vec3 world;
    if (inShape.w < 1.5) {
        world = base + vec3(c.x * radius, 0.03, c.y * radius);
        outUV = c;
    } else {
        // Heat haze: one camera-facing sheet over the flames, rising downwind.
        vec3 toCam = frame.cameraPosition.xyz - base;
        toCam.y = 0.0;
        vec3 f = dot(toCam, toCam) > 1e-6 ? normalize(toCam) : vec3(0, 0, 1);
        vec3 right = vec3(f.z, 0.0, -f.x);
        float y01 = c.y * 0.5 + 0.5;
        float halfWidth = radius * 2.2;
        world = base + right * (c.x * halfWidth) + vec3(0.0, mix(0.3, 3.0, y01) * height, 0.0) +
                vec3(inLean.x, 0.0, inLean.y) * (0.3 + y01 * 1.5) + f * radius * 0.3; // a little in front of the flames
        outUV = vec2(c.x, y01);
    }
    outShape = inShape;
    outParams = vec4(inLean.z, inAnim.x, 0.0, 0.0);
    vec4 view = frame.view * vec4(world, 1.0);
    outViewDepth = -view.z;
    gl_Position = frame.proj * view;
}
