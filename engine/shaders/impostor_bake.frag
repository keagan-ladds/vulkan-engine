#version 460
// Impostor baking. Reads the StandardMaterial parameter layout (base colour,
// albedo, normal and metallic-roughness textures, normal strength, vertex
// colour weight, alpha cutoff, translucency), so bake StandardMaterial meshes.
//   albedo atlas: unlit albedo, alpha = coverage
//   normal atlas: rg = the normal in the frame camera's axes (x right, y up,
//                 *0.5+0.5; z, towards the camera, is rebuilt from them),
//                 b = roughness, a = translucency (0..1)
// Empty texels are cleared to (0.5, 0.5, 0, 0): blending them in (mips,
// bilinear filtering) scales every normal-atlas value by the coverage, which
// the impostor shader divides back out (see impostor.frag).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 centreRadius;
    vec4 right; // the frame camera's axes (object space)
    vec4 up;
    uint materialIndex;
} pc;

layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 inTangent;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;

void main()
{
    VeMaterial m = materials[pc.materialIndex];
    vec2 uv = inUV * m.params[3].xy;
    vec4 base = m.params[0] * veSampleOr(m.textures[0], uv, vec4(1.0));
    base *= mix(vec4(1.0), inColor, m.params[3].z);
    if (m.params[1].w > 0.0 && base.a < m.params[1].w) discard;

    // The shaded normal, as standard.frag makes it (normal map included).
    vec3 n = normalize(inNormal);
    if (!gl_FrontFacing) n = -n;
    if (m.textures[1] != VE_INVALID && dot(inTangent.xyz, inTangent.xyz) > 1e-8) {
        vec3 tn = veUnpackNormal(veSample(m.textures[1], uv));
        tn.xy *= m.params[1].z;
        vec3 T = normalize(inTangent.xyz - n * dot(n, inTangent.xyz));
        vec3 B = cross(n, T) * inTangent.w;
        n = normalize(mat3(T, B, n) * tn);
    }
    float roughness = m.params[1].x;
    float metallic = m.params[1].y;
    if (m.textures[2] != VE_INVALID) {
        vec4 mr = veSample(m.textures[2], uv);
        roughness *= mr.g;
        metallic *= mr.b;
    }
    // Translucency as veStandardTranslucency works it out (its colour is the impostor's, not per texel).
    float t = m.params[11].w * (1.0 - metallic);
    if (t > 0.0 && m.textures[15] != VE_INVALID) t *= veSample(m.textures[15], uv).r;

    vec2 nv = vec2(dot(n, pc.right.xyz), dot(n, pc.up.xyz));
    outAlbedo = vec4(base.rgb, 1.0);
    outNormal = vec4(nv * 0.5 + 0.5, clamp(roughness, 0.0, 1.0), clamp(t, 0.0, 1.0));
}
