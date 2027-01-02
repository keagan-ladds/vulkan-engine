#version 460
// Icon baking (ve/ui/IconBaker): an impostor's card as the game draws it
// (impostor.vert: a strip fitted to its outline), in object space, facing the
// camera through the object's centre.
#define VE_CUSTOM_PUSH_CONSTANTS
#define VE_IMPOSTOR_STRIP
#include "ve.glsl"
#include "ve_impostor.glsl"

layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 eye;       // the camera in object space; w = the size of a pixel one unit away
    vec4 sunDir;    // object space; w = material index (bits)
    vec4 sunColor;
    vec4 sky;       // rgb; w = ground brightness relative to the sky
} pc;

layout(location = 2) in vec2 inUV;

layout(location = 0) out vec3 outObjPos;

void main()
{
    VeMaterial m = materials[floatBitsToUint(pc.sunDir.w)];
    vec3 centre = m.params[0].xyz;
    float radius = m.params[0].w;
    float N = m.params[1].x;
    vec3 eye = pc.eye.xyz - centre;
    vec3 forward = normalize(-eye);
    vec3 right = abs(forward.y) < 0.9999 ? normalize(cross(forward, vec3(0.0, 1.0, 0.0))) : vec3(1.0, 0.0, 0.0);
    vec3 up = cross(right, forward);

    vec3 v = vec3(eye.x, max(eye.y, 0.0), eye.z);
    v = length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
    ivec2 f[3];
    vec3 w;
    veImpostorFrames(v, N, f[0], f[1], f[2], w);

    int outlineMips = int(m.params[1].w);
    int mip = 0;
    if (outlineMips > 0) {
        float lod = log2(max(m.params[1].z * pc.eye.w * length(eye) / (2.0 * radius), 1e-6));
        mip = clamp(int(ceil(lod + 0.35)), 0, outlineMips - 1);
    }
    int band, side, top;
    veImpostorStripCorner(inUV, band, side, top);
    vec2 c = veImpostorStripVertex(outlineMips > 0 ? m.textures[2] : 0xFFFFFFFFu, mip, N, f, w, band, side, top, right, up, forward,
                                   eye / radius, false);
    outObjPos = centre + (right * c.x + up * c.y) * radius;
    gl_Position = pc.mvp * vec4(outObjPos, 1.0);
}
