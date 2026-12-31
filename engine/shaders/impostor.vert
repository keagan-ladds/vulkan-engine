#version 460
// Octahedral impostor: a camera-facing card in the plane through the object's
// centre, drawn as a strip of rows fitted to what the blended frames can show
// (veImpostorStripVertex; the full square around the bounding sphere without
// an outline). The fragment shader reconstructs the object from the atlas.
// Material: params[0] = object-space centre (xyz) + radius (w),
//           params[1] = frames per side, alpha cutoff, frame resolution (px),
//                       outline mip levels (0 = no outline),
//           textures[0] = albedo atlas, textures[1] = normal atlas,
//           textures[2] = outline (see ve_impostor.glsl).
#define VE_IMPOSTOR_STRIP
#include "ve.glsl"
#include "ve_impostor.glsl"

layout(location = 2) in vec2 inUV;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outObjPos;          // this pixel's point on the card, object space
layout(location = 2) flat out vec3 outObjCamera;  // camera position, object space
layout(location = 3) flat out mat3 outRotation;   // object -> world rotation (normals)
layout(location = 6) flat out vec4 outTint;
layout(location = 7) flat out float outLodFade;

invariant gl_Position; // (the depth pre-pass and the forward pass agree to the bit)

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
    // Seen from the camera, or from a reflection probe's point (veIsCapture).
    bool capture = veIsCapture();
    vec3 eye = capture ? frame.probeCapture.xyz : frame.cameraPosition.xyz;
    vec3 objCamera = transpose(rot) * (eye - pos) / scale;

    // Camera right/up/forward from the view matrix (a probe's face: the card faces its point).
    vec3 right = vec3(frame.view[0][0], frame.view[1][0], frame.view[2][0]);
    vec3 up = vec3(frame.view[0][1], frame.view[1][1], frame.view[2][1]);
    vec3 forward = -vec3(frame.view[0][2], frame.view[1][2], frame.view[2][2]);
    if (capture) {
        forward = normalize(centre - eye + vec3(1e-4, 0.0, 0.0));
        right = normalize(cross(forward, vec3(0.0, 1.0, 0.0)) + vec3(1e-5, 0.0, 0.0));
        up = cross(right, forward);
    }

    // The frames impostor.frag blends (the same for every pixel of this instance).
    vec3 v = objCamera - m.params[0].xyz;
    v.y = max(v.y, 0.0);
    v = length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
    ivec2 f[3];
    vec3 w;
    veImpostorFrames(v, N, f[0], f[1], f[2], w);

    // The coarsest mip the fragments may sample: frame texels per screen pixel
    // at the centre's depth, plus up to ~25 % for the frame planes' tilt and
    // depth across the object (their mip is rounded up: trilinear reads it).
    int outlineMips = int(m.params[1].w);
    int mip = 0;
    if (outlineMips > 0) {
        float depth = max(dot(centre - eye, forward), 1e-3);
        // World size of a pixel there (a probe's face: 90 degrees over 64 texels).
        float pixel = capture ? depth / 32.0 : 2.0 * depth / (abs(frame.proj[1][1]) * frame.screenSize.y);
        float lod = log2(max(m.params[1].z * pixel / (2.0 * radius), 1e-6));
        mip = clamp(int(ceil(lod + 0.35)), 0, outlineMips - 1);
    }
    int band, side, top;
    veImpostorStripCorner(inUV, band, side, top);
    mat3 toObject = transpose(rot);
    vec2 c = veImpostorStripVertex(outlineMips > 0 ? m.textures[2] : 0xFFFFFFFFu, mip, N, f, w, band, side, top,
                                   toObject * right, toObject * up, toObject * forward,
                                   (objCamera - m.params[0].xyz) / m.params[0].w, false);
    vec3 world = centre + (right * c.x + up * c.y) * radius;

    outWorldPos = world;
    outObjPos = transpose(rot) * (world - pos) / scale;
    outObjCamera = objCamera;
    outRotation = rot;
    outTint = veInstanceCustom();
    outLodFade = veInstanceLodFade();
    gl_Position = veViewProj() * vec4(world, 1.0);
}
