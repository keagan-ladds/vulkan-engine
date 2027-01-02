#version 460
// @ve-ray-tracing (also built with ray-traced directional shadows: cmake/Shaders.cmake)
// @ve-light-visibility (and with the shadows of light_visibility.frag: cmake/Shaders.cmake)
// ve::Terrain material:
//   params[0].xy = detail texture scales (near, far)
//   params[1].w  = global param slot holding wetness in .x (-1 = none; the effects' weather uses slot 1)
//   params[2].x  = water level, params[2].y = index of the rock layer (projected from three sides)
//   params[3].xy = LOD morph range (ve_terrain.glsl)
//   params[4]    = the overlay's corner x/z, 1 / its size
//   textures[2]  = overlay over the ground's colour (Terrain::setOverlay; none = VE_INVALID)
//   textures[0]  = greyscale detail noise
//   textures[1]  = splat layer table (RGBA32F, a row per layer: the biomes, then rock):
//                  texel 0 = albedo texture, surface texture (-1 = none), 1 / size, normal strength
//                  texel 1 = tint rgb, roughness without a map
//                  texel 2 = x: biome colour amount (the vertex colour carrying the albedo's brightness detail),
//                            y: relief of the albedo's alpha (m) for the parallax near the camera (0 = none)
//                  Surface textures pack normal x/y, roughness, AO.
// Each vertex blends up to three splat layers (terrain.vert); the weight left
// over shows the biome vertex colour, broken up by the detail noise.
#include "ve_lighting.glsl"
#include "ve_ground.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(location = 3) in vec3 inSplat;
layout(location = 4) flat in uint inLayers;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGBuffer; // thin G-buffer (see ve.glsl)
layout(location = 2) out vec4 outAlbedo;  // SceneAlbedo (see ve.glsl)

struct Layer {
    vec3 albedo;
    float height;  // albedo alpha: sharpens borders between layers
    vec3 bump;     // world-space normal offset
    float roughness;
    float ao;
    float micro;   // occlusion that also shadows direct light (TerrainMaterial::microShadow)
};

// Gradients are taken once up front: layers are sampled in divergent branches.
vec3 gDx, gDy;
// Where flat-projected layers are sampled: the surface point, moved by the
// parallax in main() close to the camera.
vec3 gPos;

// One planar sample of a layer's two textures (normal offset along axes t, b).
void sampleLayer(vec4 t0, vec3 base, vec2 uv, vec2 dx, vec2 dy, vec3 t, vec3 b, float w, inout Layer l)
{
    vec4 a = t0.x >= 0.0 ? veSampleGrad(uint(t0.x), uv, dx, dy) : vec4(base, 0.5);
    vec4 s = t0.y >= 0.0 ? veSampleGrad(uint(t0.y), uv, dx, dy) : vec4(0.5, 0.5, -1.0, 1.0);
    vec2 n = (s.xy * 2.0 - 1.0) * t0.w;
    l.albedo += a.rgb * w;
    l.height += a.a * w;
    l.bump += (t * n.x + b * n.y) * w;
    l.roughness += s.z * w; // -1 = no roughness map (resolved by the caller)
    l.ao += s.w * w;
}

Layer layer(uint table, uint row, bool triplanar, vec3 N, vec3 base, float dist)
{
    vec4 t0 = texelFetch(veTextures[nonuniformEXT(table)], ivec2(0, row), 0);
    vec4 t1 = texelFetch(veTextures[nonuniformEXT(table)], ivec2(1, row), 0);
    vec4 t2 = texelFetch(veTextures[nonuniformEXT(table)], ivec2(2, row), 0);
    float biomeColor = t2.x;
    Layer l = Layer(vec3(0.0), 0.0, vec3(0.0), 0.0, 0.0, 1.0);
    float k = t0.z; // repeats per metre
    // Scale ladder: the texture is always drawn at a size that shows 8-40
    // repeats between here and the camera. Further away a 5x larger, rotated
    // copy fades in, then a 25x one..., so distant ground keeps texture (a
    // gravel photo at 60 m per repeat reads as mottled, stony hills) instead
    // of thousands of repeats averaging out to a flat colour; near the camera
    // it is the texture at its real size. Two samples at most.
    float level = max(log2(max(dist * k, 1.0) / 8.0) / log2(5.0), 0.0);
    float lo = min(floor(level), 4.0);
    float blend = level >= 5.0 ? 1.0 : smoothstep(0.35, 1.0, level - lo);
    const mat2 R = mat2(0.8, 0.6, -0.6, 0.8);
    for (int i = 0; i < 2; ++i) {
        float w = i == 0 ? 1.0 - blend : blend;
        if (w <= 0.0) continue;
        float n = lo + float(i);
        float kk = k * pow(0.2, n);
        // Each level turned a further 37 degrees and shifted, so no two line up.
        mat2 rot = mat2(1.0);
        for (int j = 0; j < int(n); ++j) rot = R * rot;
        vec2 shift = vec2(0.31, 0.57) * n;
        if (triplanar) {
            // Rock: projected along each axis, weighted by how much the surface faces it.
            vec3 p = inWorldPos;
            vec3 bw = pow(abs(N), vec3(4.0));
            bw *= vec3(greaterThan(bw / (bw.x + bw.y + bw.z), vec3(0.02)));
            bw *= w / (bw.x + bw.y + bw.z);
            if (bw.x > 0.0) sampleLayer(t0, base, vec2(p.z, -p.y) * kk + shift, vec2(gDx.z, -gDx.y) * kk, vec2(gDy.z, -gDy.y) * kk, vec3(0, 0, 1), vec3(0, 1, 0), bw.x, l);
            if (bw.y > 0.0) sampleLayer(t0, base, p.xz * kk + shift, gDx.xz * kk, gDy.xz * kk, vec3(1, 0, 0), vec3(0, 0, -1), bw.y, l);
            if (bw.z > 0.0) sampleLayer(t0, base, vec2(p.x, -p.y) * kk + shift, vec2(gDx.x, -gDx.y) * kk, vec2(gDy.x, -gDy.y) * kk, vec3(1, 0, 0), vec3(0, 1, 0), bw.z, l);
        } else {
            vec3 T = normalize(vec3(1, 0, 0) - N * N.x), B = normalize(vec3(0, 0, -1) + N * N.z);
            sampleLayer(t0, base, rot * gPos.xz * kk + shift, rot * gDx.xz * kk, rot * gDy.xz * kk,
                        T * rot[0][0] - B * rot[1][0], B * rot[1][1] - T * rot[0][1], w, l); // (the uv axes in the world)
        }
    }
    if (biomeColor > 0.0 && t0.x >= 0.0) {
        // The biome's colour, lightened / darkened like the texture around its average.
        const vec3 lum = vec3(0.2126, 0.7152, 0.0722);
        float average = max(dot(veSampleLod(uint(t0.x), vec2(0.5), 16.0).rgb, lum), 0.02);
        // (softened: a texture's brightest bits are often 3x its average)
        l.albedo = mix(l.albedo, base * pow(dot(l.albedo, lum) / average, 0.6), biomeColor);
    }
    l.albedo *= t1.rgb;
    if (l.roughness < 0.0) l.roughness = t1.w;
    l.micro = mix(1.0, l.ao, t2.z);
    return l;
}

void main()
{
    VeMaterial m = veMaterial();
    vec3 N = normalize(inNormal);
    gDx = dFdx(inWorldPos);
    gDy = dFdy(inWorldPos);
    float dist = distance(inWorldPos, frame.cameraPosition.xyz);
    gPos = inWorldPos;

    // Two scales of detail noise: break up the vertex colours, and vary the
    // textured layers on a large scale (no repeats visible from afar).
    float d1 = veSample(m.textures[0], inWorldPos.xz * m.params[0].x).r;
    // The far scale itself repeats every ~20 m, which reads as a grid from a
    // kilometre away: a rotated copy 7.6x larger takes over with distance.
    const mat2 R = mat2(0.6, 0.8, -0.8, 0.6);
    float d2 = mix(veSample(m.textures[0], inWorldPos.xz * m.params[0].y).r,
                   veSample(m.textures[0], R * inWorldPos.xz * (m.params[0].y * 0.131) + 0.5).r,
                   0.35 + 0.65 * smoothstep(100.0, 600.0, dist));
    // ...and one ~50x larger again: whole hillsides a little lighter / darker and warmer / cooler.
    float d3 = veSample(m.textures[0], R * R * inWorldPos.xz * (m.params[0].y * 0.019) + 0.23).r;
    vec3 base = inColor * mix(0.78, 1.22, d1 * 0.6 + d2 * 0.4);

    // Parallax occlusion, close to the camera: the view ray is followed down
    // into the layers' heights (albedo alpha), and the flat-projected layers
    // are sampled where it lands: stones stand proud of the sand and hide what
    // is behind them. Relief fades out by 18 m (there the normal maps carry it);
    // through a long lens that distance grows with the magnification (a 23
    // degree lens shows ground 40 m away as large as a 60 degree one at 14 m).
    float zoom = max(abs(frame.proj[1][1]) * 0.57735, 1.0); // against a 60 degree field of view
    float parallax = 1.0 - smoothstep(10.0 * zoom, 18.0 * zoom, dist);
    if (parallax > 0.0 && inSplat.x + inSplat.y + inSplat.z > 0.01) {
        vec3 hTex = vec3(-1.0), hK = vec3(0.0), hDepth = vec3(0.0);
        for (int c = 0; c < 3; ++c) {
            uint row = (inLayers >> (8 * c)) & 0xFFu;
            if (row == 0xFFu || inSplat[c] < 0.01 || row == uint(m.params[2].y)) continue;
            vec4 t0 = texelFetch(veTextures[nonuniformEXT(m.textures[1])], ivec2(0, row), 0);
            float relief = texelFetch(veTextures[nonuniformEXT(m.textures[1])], ivec2(2, row), 0).y;
            if (t0.x < 0.0 || relief <= 0.0) continue;
            hTex[c] = t0.x;
            hK[c] = t0.z;
            hDepth[c] = relief * inSplat[c] * parallax;
        }
        float deepest = hDepth.x + hDepth.y + hDepth.z; // (m below the layers' highest points)
        if (deepest > 0.0005) {
            vec3 V = normalize(frame.cameraPosition.xyz - inWorldPos);
            float facing = max(dot(V, N), 0.25); // (limits the slide at grazing angles)
            vec3 slide = (N * dot(V, N) - V) / facing; // along the surface, per metre of depth
            int steps = int(mix(16.0, 6.0, facing));
            float stepDepth = deepest / float(steps);
            float depth = 0.0, ground = 0.0, before = 0.0;
            for (int i = 0; i < steps; ++i) {
                depth += stepDepth;
                vec3 p = inWorldPos + slide * depth;
                before = ground;
                ground = 0.0;
                for (int c = 0; c < 3; ++c)
                    if (hTex[c] >= 0.0)
                        ground += hDepth[c] * (1.0 - veSampleGrad(uint(hTex[c]), p.xz * hK[c], gDx.xz * hK[c], gDy.xz * hK[c]).a);
                if (depth >= ground) {
                    // Between the last two steps: where the ray crosses the height.
                    float above = before - (depth - stepDepth), below = depth - ground;
                    depth -= stepDepth * below / max(above + below, 1e-5);
                    break;
                }
            }
            gPos = inWorldPos + slide * depth;
        }
    }

    // Splat layers (weights below ~1% are skipped), then the vertex colour.
    vec3 albedo = vec3(0.0), bump = vec3(0.0);
    float roughness = 0.0, ao = 0.0, micro = 0.0;
    float rest = 1.0 - (inSplat.x + inSplat.y + inSplat.z);
    float restW = rest;
    if (rest < 0.999) {
        Layer ls[3];
        float w[3] = float[3](inSplat.x, inSplat.y, inSplat.z);
        // Height blend: a layer's high texels (stones, leaves) win near its borders.
        const float depth = 0.25;
        float top = rest * 0.5 + rest;
        for (int c = 0; c < 3; ++c) {
            uint row = (inLayers >> (8 * c)) & 0xFFu;
            if (row == 0xFFu || w[c] < 0.01) { w[c] = 0.0; continue; }
            ls[c] = layer(m.textures[1], row, row == uint(m.params[2].y), N, base, dist);
            top = max(top, ls[c].height * w[c] + w[c]);
        }
        float sum = max(rest * 0.5 + rest - (top - depth), 0.0);
        restW = sum;
        for (int c = 0; c < 3; ++c) {
            if (w[c] == 0.0) continue;
            float b = max(ls[c].height * w[c] + w[c] - (top - depth), 0.0);
            w[c] = b;
            sum += b;
        }
        float inv = 1.0 / max(sum, 1e-5);
        restW *= inv;
        vec3 macro = mix(0.85, 1.15, d2) * mix(vec3(0.9, 0.93, 0.98), vec3(1.1, 1.06, 1.0), d3);
        for (int c = 0; c < 3; ++c) {
            if (w[c] == 0.0) continue;
            float wc = w[c] * inv;
            albedo += ls[c].albedo * macro * wc;
            bump += ls[c].bump * wc;
            roughness += ls[c].roughness * wc;
            ao += ls[c].ao * wc;
            micro += ls[c].micro * wc;
        }
    }
    albedo += base * restW;
    roughness += 0.95 * restW;
    ao += mix(0.75, 1.0, d2) * restW;
    micro += restW;
    N = normalize(N + bump);

    // Wetness: near the waterline, and everywhere when it rains.
    float shore = smoothstep(0.8, 0.0, inWorldPos.y - m.params[2].x);
    float wet = clamp(max(shore, (int(m.params[1].w) >= 0 ? frame.globalParams[int(m.params[1].w)].x : 0.0) * 0.8), 0.0, 1.0);
    albedo *= mix(1.0, 0.55, wet);
    vec4 areas = veGroundAreas(inWorldPos.xz);
    albedo = veGroundTint(albedo, areas);

    VeSurface s = veDefaultSurface(inWorldPos, N, albedo);
    s.roughness = mix(roughness, 0.35, wet);
    s.ao = ao;
    s.microShadow = clamp(1.0 - micro, 0.0, 1.0);
    if (m.textures[2] != VE_INVALID) {
        vec2 uv = (inWorldPos.xz - m.params[4].xy) * m.params[4].zw;
        if (all(equal(uv, clamp(uv, 0.0, 1.0)))) {
            vec4 over = veSampleGrad(m.textures[2], uv, gDx.xz * m.params[4].zw, gDy.xz * m.params[4].zw);
            s.albedo = mix(s.albedo, over.rgb, over.a);
        }
    }
    veApplyDecals(s, normalize(inNormal), gDx, gDy, VE_DECAL_LAYERS_ALL); // puddles, tracks, scorch marks
    outColor = veIsCapture() ? veCaptureColor(vec3(0.0), inWorldPos) : vec4(veEvaluateLighting(s) + veGroundGlow(inWorldPos.xz, areas), 1.0);
    outGBuffer = veGBuffer(s.normal, s.roughness);
    outAlbedo = veGBufferAlbedo(s.albedo, s.metallic);
}
