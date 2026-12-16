#version 460
// Impostor shadow caster: the card faces the light (built from the shadow
// view-projection rows), as a strip fitted to the nearest frame's outline
// (the one impostor_shadow.frag alpha-tests, at mip 0).
#define VE_IMPOSTOR_STRIP
#include "ve.glsl"
#include "ve_impostor.glsl"

layout(location = 2) in vec2 inUV;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec2 outUV;
layout(location = 2) out vec3 outObjPos;
layout(location = 3) flat out vec3 outObjDir; // light travel direction, object space

void main()
{
    VeMaterial m = veMaterial();
    mat4 model = veModelMatrix();
    float scale = length(model[0].xyz);
    mat3 rot = mat3(model) / scale;
    vec3 pos = model[3].xyz;
    vec3 centre = (model * vec4(m.params[0].xyz, 1.0)).xyz;
    float radius = m.params[0].w * scale;
    float N = m.params[1].x;

    mat4 vp = lights.shadowViews[draw.viewIndex];
    vec3 right = normalize(vec3(vp[0][0], vp[1][0], vp[2][0]));
    vec3 up = normalize(vec3(vp[0][1], vp[1][1], vp[2][1]));
    vec3 forward = normalize(vec3(vp[0][2], vp[1][2], vp[2][2]));
    mat3 toObject = transpose(rot);
    vec3 objDir = toObject * forward;

    // The frame impostor_shadow.frag reads: the nearest to the light.
    vec3 v = -objDir;
    v.y = max(v.y, 0.0);
    v = length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
    ivec2 f[3];
    vec3 w;
    veImpostorFrames(v, N, f[0], f[1], f[2], w);
    f[0] = w.x >= w.y && w.x >= w.z ? f[0] : (w.y >= w.z ? f[1] : f[2]);
    w = vec3(1.0, 0.0, 0.0);

    int band, side, top;
    veImpostorStripCorner(inUV, band, side, top);
    vec2 c = veImpostorStripVertex(m.params[1].w > 0.0 ? m.textures[2] : 0xFFFFFFFFu, 0, N, f, w, band, side, top,
                                   toObject * right, toObject * up, objDir, vec3(0.0), true);
    vec3 world = centre + (right * c.x + up * c.y) * radius;

    outWorldPos = world;
    outUV = vec2(0.5 + 0.5 * c.x, 0.5 - 0.5 * c.y);
    outObjPos = toObject * (world - pos) / scale;
    outObjDir = objDir;
    gl_Position = vp * vec4(world, 1.0);
}
