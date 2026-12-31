#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (drops only what depth_prepass.frag drops: lit once per pixel, with stored shadows)
// =============================================================================
// masonry.frag - a wall of hand-made blocks (mud brick, rough stone) with a
// coat of render (mud or lime plaster) that has partly fallen off it.
//
// The blocks are computed, not textured: courses in running bond, each block
// a little different in size, colour and tilt, ragged at its edges, set in
// joints. So a wall never repeats, joints stay sharp however close the camera
// comes, and the pieces of a modular kit continue each other: the pattern is
// laid out in WORLD space (along the wall and up), not in the mesh's UVs.
// The same wall with more or less render on it is one parameter.
//
// Use it from a material file with standard.vert:
//
//   {
//     "version": 1,
//     "fragmentShader": "masonry.frag",
//     "albedo": "textures/kit/mud_albedo.jpg",     // the blocks' surface (tinted by params[5])
//     "normal": "textures/kit/mud_normal.jpg",     // its grain
//     "textures": [{"slot": 7, "path": "textures/kit/render_albedo.jpg"}],   // the render's surface (optional)
//     "params": [
//       {"slot": 4, "value": [0.5, 0.25, 0.022, 0.014]},
//       {"slot": 5, "value": [1, 1, 1, 0.5]},
//       {"slot": 6, "value": [0.3, 0.2, 0.13, 0.95]},
//       {"slot": 7, "value": [0.8, 0.72, 0.6, 0.35]},
//       {"slot": 8, "value": [0.3, 0.16, 0.09, 1]},
//       {"slot": 9, "value": [0.5, 0.012, 0.5, 0.9]}
//     ]
//   }
//
// Vertex colour (as standard_painted.frag, so the same models work with both):
//   R = dirt (dust thrown up from the ground), G = wear (render knocked off:
//   the blocks show), A = baked ambient occlusion. A mesh without colours
//   reads as white: fill the attribute with (0, 0, 0, 1).
//
// Parameter layout (params 0-3 = StandardMaterial's; of those only the base
// colour factor, roughness, normal strength and the decal layers are used):
//   params[4]   = x block length, y course height, z joint width, w relief depth (all m; zero: 0.5, 0.25, 0.022, 0.014)
//   params[5]   = block tint rgb, w = how much blocks differ from one another (0..1)
//   params[6]   = joint colour rgb (linear), w = joint roughness
//   params[7]   = render tint rgb, w = cover: how much of the wall the render still hides (0 = bare blocks, 1 = all)
//   params[8]   = dirt colour rgb (linear), w = dirt strength
//   params[9]   = x texture repeats per metre (0 = 0.5), y render thickness (m), z how ragged block edges are (0..1),
//                 w render roughness
//   textures[0] = block surface albedo, textures[1] = its normal map (both optional)
//   textures[7] = render albedo (optional)
// =============================================================================
#include "ve_lighting.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in vec4 inColor;
layout(location = 5) flat in float inLodFade;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer; // thin G-buffer (see ve.glsl)
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

float hash12(vec2 p)
{
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

vec2 hash22(vec2 p)
{
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.xx + q.yz) * q.zy);
}

float valueNoise(vec2 p)
{
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1.0, 0.0)), f.x), mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), f.x), f.y);
}

float fbm(vec2 p)
{
    return 0.5 * valueNoise(p) + 0.3 * valueNoise(p * 2.13 + 7.1) + 0.2 * valueNoise(p * 4.71 + 3.7);
}

struct Wall {
    vec4 block;   // length, course height, joint width, relief depth
    float ragged;
    float cover;  // render: 0 none .. 1 all (after wear)
    float thickness;
};

// The wall at p (metres along it, metres up): how far out its surface stands
// (m), and what is there: face = 1 on a block's face falling to 0 in the
// joints, render = 1 where the coat is still on, id = the block.
float surface(Wall w, vec2 p, out float face, out float render, out vec2 id)
{
    float row = floor(p.y / w.block.y);
    // Running bond, each course shifted a little more or less than half a block.
    float shift = 0.5 * mod(row, 2.0) + (hash12(vec2(row, 7.0)) - 0.5) * 0.3;
    vec2 q = vec2(p.x / w.block.x + shift, p.y / w.block.y);
    id = floor(q);
    vec2 h = hash22(id);
    vec2 f = (fract(q) - 0.5) * w.block.xy;
    vec2 halfSize = 0.5 * w.block.xy - w.block.z * (0.5 + 0.7 * h);
    float r = 0.35 * w.block.y * (0.25 + 0.5 * h.x); // corners worn round
    vec2 d = abs(f) - halfSize + r;
    float sd = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
    sd += (valueNoise(p * 23.0) - 0.5) * 0.02 * w.ragged + (valueNoise(p * 61.0) - 0.5) * 0.008 * w.ragged;
    float bevel = 0.6 * w.block.z + 0.004;
    face = 1.0 - smoothstep(-bevel, 0.0, sd);
    // Blocks aren't laid flush: each stands a little proud or back, and leans.
    float height = w.block.w * face * (0.75 + 0.5 * h.y) + face * dot(f, (h - 0.5) * 0.02);
    height += (valueNoise(p * 9.0) - 0.5) * 0.004; // the face itself is lumpy

    render = 0.0;
    if (w.cover > 0.001) {
        // The coat came off in patches, from the edges of the patches inwards;
        // it holds on longest in the joints.
        float n = fbm(p * 0.55 + 11.0) * 0.75 + fbm(p * 2.3) * 0.2 + valueNoise(p * 17.0) * 0.05;
        render = smoothstep(-0.012, 0.012, w.cover - n + (1.0 - face) * 0.035);
        float coat = w.block.w + w.thickness + (valueNoise(p * 3.1) - 0.5) * 0.006;
        height = mix(height, coat, render);
    }
    return height;
}

void main()
{
    vec3 dPdx = dFdx(inWorldPos), dPdy = dFdy(inWorldPos);
    veLodDither(inLodFade);
    VeMaterial m = veMaterial();

    vec3 Ng = dot(inNormal, inNormal) > 1e-12 ? normalize(inNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) Ng = -Ng;

    // The wall's own axes: along it and up (flat tops: x and z).
    vec3 T, B;
    if (abs(Ng.y) > 0.75) {
        T = vec3(1.0, 0.0, 0.0);
        B = vec3(0.0, 0.0, 1.0);
    } else {
        T = normalize(cross(vec3(0.0, 1.0, 0.0), Ng));
        B = vec3(0.0, 1.0, 0.0);
    }
    vec2 p = vec2(dot(inWorldPos, T), dot(inWorldPos, B));
    vec2 px = vec2(dot(dPdx, T), dot(dPdx, B)), py = vec2(dot(dPdy, T), dot(dPdy, B));
    float footprint = max(length(px), length(py)); // metres a pixel covers

    Wall w;
    w.block = m.params[4] == vec4(0.0) ? vec4(0.5, 0.25, 0.022, 0.014) : m.params[4];
    w.ragged = m.params[9].z;
    w.thickness = m.params[9].y;
    vec3 painted = clamp(inColor.rgb, 0.0, 1.0);
    w.cover = clamp(m.params[7].w * (1.0 - 1.4 * painted.g), 0.0, 1.0);

    float face, render;
    vec2 id;
    float h0 = surface(w, p, face, render, id);
    // Far away a pixel covers several joints: fade the relief and the joints'
    // colour to the wall's average instead of letting them shimmer.
    float detail = 1.0 - smoothstep(0.25 * w.block.z + 0.004, 0.6 * w.block.y, footprint);

    // Shading normal: the slope of the surface, by differences a pixel (at least 1.5 mm) apart.
    float e = max(footprint, 0.0015);
    float fa, ra;
    vec2 ia;
    float hu = surface(w, p + vec2(e, 0.0), fa, ra, ia);
    float hv = surface(w, p + vec2(0.0, e), fa, ra, ia);
    vec2 slope = vec2(hu - h0, hv - h0) / e * detail;
    slope = clamp(slope, vec2(-2.5), vec2(2.5));

    float scale = m.params[9].x > 0.0 ? m.params[9].x : 0.5;
    vec2 uv = p * scale, uvx = px * scale, uvy = py * scale;
    vec3 grain = vec3(0.0, 0.0, 1.0);
    if (m.textures[1] != VE_INVALID) {
        grain = veUnpackNormal(veSampleGrad(m.textures[1], uv, uvx, uvy));
        grain.xy *= m.params[1].z * mix(1.0, 0.5, render);
    }
    // (B runs up the wall and the image's V runs down it: the map's +Y is -B's slope.)
    vec3 N = normalize(Ng * grain.z + T * (grain.x - slope.x) + B * (-grain.y - slope.y));

    // ---- Colour -----------------------------------------------------------------
    vec2 hv2 = hash22(id + 31.0);
    vec4 tint = m.params[5];
    vec3 block = m.params[0].rgb * tint.rgb;
    if (m.textures[0] != VE_INVALID) block *= veSampleGrad(m.textures[0], uv, uvx, uvy).rgb;
    // Each block from another batch of mud: lighter or darker, redder or yellower.
    vec3 batch = vec3(1.0 + 0.16 * (hv2.y - 0.5), 1.0, 1.0 - 0.3 * (hv2.y - 0.5)) * (1.0 + 0.7 * (hv2.x - 0.5));
    block *= mix(vec3(1.0), batch, tint.w * detail);
    vec4 joint = m.params[6] == vec4(0.0) ? vec4(0.3, 0.2, 0.13, 0.95) : m.params[6];
    float jointMask = (1.0 - face) * detail;
    vec3 albedo = mix(block, joint.rgb, jointMask);
    float roughness = mix(m.params[1].x, joint.w, jointMask);
    float ao = mix(1.0, 0.6, jointMask) * mix(0.88, 1.0, smoothstep(0.0, 1.0, face));

    if (render > 0.0) {
        vec3 coat = m.params[7].rgb;
        if (m.textures[7] != VE_INVALID) coat *= veSampleGrad(m.textures[7], uv, uvx, uvy).rgb;
        // Stained in long vertical runs, darker where it is about to go.
        coat *= mix(0.82, 1.0, valueNoise(vec2(p.x * 3.0, p.y * 0.35))) * mix(0.8, 1.0, smoothstep(0.0, 0.25, w.cover - fbm(p * 0.55 + 11.0) * 0.75));
        albedo = mix(albedo, coat, render);
        roughness = mix(roughness, m.params[9].w > 0.0 ? m.params[9].w : 0.9, render);
        ao = mix(ao, 1.0, render);
    }
    // Dust from the ground, heaviest in the joints and hollows.
    vec4 dirtP = m.params[8];
    float dirt = clamp(painted.r * (1.25 + 0.5 * (1.0 - face)) - 0.3 * valueNoise(p * 5.0), 0.0, 1.0) * dirtP.w;
    albedo = mix(albedo, dirtP.rgb, dirt);
    roughness = mix(roughness, 0.95, dirt);

    VeSurface s = veDefaultSurface(inWorldPos, N, albedo);
    s.roughness = clamp(roughness, 0.05, 1.0);
    s.metallic = 0.0;
    s.ao = ao * clamp(inColor.a, 0.0, 1.0);
    s.emissive = vec3(0.0);

    veApplyDecals(s, Ng, dPdx, dPdy, ~floatBitsToUint(m.params[3].w));
    outColor = vec4(veEvaluateLighting(s), 1.0);
    outGBuffer = veGBuffer(s.normal, s.roughness);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
