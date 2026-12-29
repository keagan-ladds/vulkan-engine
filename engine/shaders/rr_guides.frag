#version 460
// DLSS Ray Reconstruction's guides (ve::UpscalePass), from the G-buffer:
//   diffuse  = base colour * (1 - metallic)
//   specular = F0 * A + B, the split-sum environment BRDF (Karis's analytic
//              fit) for F0 = mix(0.04, base colour, metallic), the pixel's
//              roughness and view angle: what the lighting multiplies
//              reflections by.
//   normal   = world normal, roughness in w. SceneNormal stores some
//              roughnesses negative (veGBuffer's ownFill): DLSS gets abs(w).
// Where nothing was drawn (sky): diffuse 0.5, the rest 0, as NVIDIA's
// integration guide asks. Unlit surfaces write albedo 1 (ve.glsl).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"

layout(push_constant) uniform Push {
    uint depth;  // SceneDepth
    uint normal; // SceneNormal (world normal, roughness)
    uint albedo; // SceneAlbedo (base colour, metallic)
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outDiffuse;
layout(location = 1) out vec4 outSpecular;
layout(location = 2) out vec4 outNormal;

vec2 envBrdfApprox(float roughness, float NoV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    float d = texelFetch(veTextures[nonuniformEXT(pc.depth)], p, 0).r;
    if (d <= 0.0) {
        outDiffuse = vec4(0.5, 0.5, 0.5, 1.0);
        outSpecular = vec4(0.0, 0.0, 0.0, 1.0);
        outNormal = vec4(0.0);
        return;
    }
    vec4 a = texelFetch(veTextures[nonuniformEXT(pc.albedo)], p, 0);
    vec4 n = texelFetch(veTextures[nonuniformEXT(pc.normal)], p, 0);
    vec2 uv = (vec2(p) + 0.5) * frame.screenSize.zw;
    vec3 P = veWorldFromDepth(uv, d);
    vec3 V = normalize(frame.cameraPosition.xyz - P);
    float NoV = clamp(dot(normalize(n.xyz + vec3(0.0, 1e-6, 0.0)), V), 1e-4, 1.0);
    vec3 F0 = mix(vec3(0.04), a.rgb, a.a);
    vec2 ab = envBrdfApprox(abs(n.w), NoV);
    outDiffuse = vec4(a.rgb * (1.0 - a.a), 1.0);
    outNormal = vec4(n.xyz, abs(n.w));
    outSpecular = vec4(F0 * ab.x + ab.y, 1.0);
}
