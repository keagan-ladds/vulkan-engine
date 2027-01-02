// =============================================================================
// ve.glsl - the shared shader interface. #include "ve.glsl" in every shader.
//
// Declares everything bound by the engine (see docs/01-architecture.md §5.1):
//   frame.*            per-frame globals (camera, time, ambient, globalParams...)
//   lights.*           directional + point lights, shadow view matrices
//   materials[]        all material parameter blocks
//   veDirShadowMap     directional cascades (sampler2DArrayShadow); veDirShadowDepth: the same as plain depths
//   vePointShadowMap   point light cubes (samplerCubeArrayShadow)
//   veTextures[]       bindless textures (+ veTextures3D[] / veTexturesCube[] aliases)
//   decals.*           this frame's decals + their clusters (functions: ve_decals.glsl)
//   draw.*             default per-draw push constants (unless VE_CUSTOM_PUSH_CONSTANTS)
//
// !!! Keep in sync with engine/src/ve/render/GpuTypes.hpp !!!
// =============================================================================
#ifndef VE_GLSL
#define VE_GLSL

#extension GL_EXT_nonuniform_qualifier : require

#define VE_MAX_DIRECTIONAL_LIGHTS 4
#define VE_MAX_POINT_LIGHTS 256
#define VE_MAX_GRASS_BENDERS 8
#define VE_MAX_SHADOW_VIEWS 128
#define VE_SKY_VISIBILITY_VIEW (VE_MAX_SHADOW_VIEWS - 1) // lights.shadowViews index of the sky visibility map (veSkyVisibility)
#define VE_CLUSTER_X 16
#define VE_CLUSTER_Y 9
#define VE_CLUSTER_Z 24
#define VE_CLUSTER_INDEX_CAPACITY 65536
#define VE_MAX_DECALS 1024
#define VE_DECAL_INDEX_CAPACITY 32768
#define VE_INVALID 0xFFFFFFFFu
#define VE_DRAW_FLAG_POINT_SHADOW 1u
#define VE_DRAW_FLAG_INSTANCED 2u
#define VE_DRAW_FLAG_CAPTURE 4u // a reflection probe's cube face is drawn (veIsCapture)
#define VE_DRAW_FLAG_SURFACE 8u // the surface pass has what covers its pixels (ve_surface.glsl)
#define VE_PI 3.14159265359
#define VE_MAX_AMBIENT_PROBES 16
#define VE_MAX_REFLECTION_PROBES 16
#define VE_PROBE_BLUR_LEVELS 4 // blurred copies of a reflection probe's cube (roughness 0.25, 0.5, 0.75, 1)
#define VE_SKY_ENV_LEVELS 6 // roughness bands in the sky environment map (kSkyEnvironmentLevels)

// A reflection box (ve::ReflectionProbe; veReflectionProbes in ve_lighting.glsl).
struct VeReflectionProbe {
    vec4 rows[3];      // world (x, y, z, 1) -> the box's axes, metres from its centre
    vec4 halfExtents;  // xyz = half size (m), w = fade distance (m)
    vec4 capture;      // xyz = where its cube was captured from (world), w = its cube in the probe cube arrays
    vec4 params;       // x = brightness, y = share of the fill light it gives (0..1), z = how far it has faded in (0..1)
};

// An interior ambient box (ve::AmbientProbe; veAmbientProbe in ve_lighting.glsl).
struct VeAmbientProbe {
    vec4 rows[3];      // world (x, y, z, 1) -> the box's axes, metres from its centre
    vec4 halfExtents;  // xyz = half size (m), w = fade distance (m)
    vec4 planes[2];    // pitched top: planes in the box's axes (inside where dot(plane, (p, 1)) < 0)
    vec4 color;        // rgb = multiplier on the outdoor ambient
};

layout(set = 0, binding = 0, std140) uniform VeFrameGlobals {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    mat4 invView;
    mat4 invProj;
    mat4 invViewProj;
    mat4 prevViewProj;
    vec4 cameraPosition;   // xyz, w = near
    vec4 cameraForward;    // xyz, w = far
    vec4 screenSize;       // render size: w, h, 1/w, 1/h (the scene, before upscaling)
    vec4 time;             // time, dt, frame, realTime
    vec4 ambientSky;       // rgb, w = azimuth of the sky environment map's u = 0 (radians, atan2(z, x))
    vec4 ambientGround;    // rgb, w = sunlit-bounce fraction (scaled by sun visibility: veAmbientGround)
    uvec4 lightCounts;     // dir, point, cascades, flags (1 = tint by shadow cascade, 2 = veSampleGrad filters anisotropically itself)
    vec4 shadowParams;     // normal bias (texels), pcf radius (texels), dir res, point res
    uvec4 builtinTextures; // SceneDepth, SceneColor, SceneNormal, sky environment map (VE_INVALID = none; veSkyEnvironment)
    vec4 globalParams[16];
    vec4 jitter;           // xy = how far the sub-pixel camera jitter moved the image, in UV units (TAA, photo mode), z = material texture LOD bias
    vec4 outputSize;       // output size (post-processing, backbuffer): w, h, 1/w, 1/h
    vec4 grassBenders[VE_MAX_GRASS_BENDERS]; // xyz = position (feet), w = radius (0 = unused)
    vec4 rayTracing;       // x = tan(sun angular radius), y = ray origin offset (m), z = 1: ray-traced dir shadows, w = 1: TLAS valid
    uvec4 ambientProbeInfo; // x = ambient probes in use
    vec4 skyVisibility;    // top-down depth map (veSkyVisibility): x = strength (0 = none), y = half side (m), z = veDirShadowMap layer, w = search radius (m)
    VeAmbientProbe ambientProbes[VE_MAX_AMBIENT_PROBES]; // nearest the camera first
    uvec4 reflectionProbeInfo; // x = reflection probes in use, y = cube array of their lit cubes (veTexturesCubeArray)
    uvec4 reflectionProbeBlur; // cube arrays of their blurred cubes (roughness 0.25, 0.5, 0.75, 1)
    vec4 probeCapture;         // xyz = the point a probe's face is captured from (veIsCapture draws)
    VeReflectionProbe reflectionProbes[VE_MAX_REFLECTION_PROBES]; // with a lit cube, nearest the camera first
    vec4 cameraProbe;          // the probe that follows the camera (veCameraProbe): x = older cube, y = newer cube, z = share of the newer, w = range in metres (0 = none)
    uvec4 lightVisibility;     // LightVisibilityPass's textures: sun (x), sky and bounce (y), their depth (z), the first four lamps that cast shadows (w)
    uvec4 lampVisibility;      // x = its texture of the other ray-traced lamps' shadows (VE_INVALID = none this frame: veLampSlot in ve_lighting.glsl), y = indices of the first four (8 bits each), z = how many
    vec4 display;              // x = how many times brighter than white the display goes (1 = SDR; ve_display.glsl), y = scene white / interface white, z = 1: HDR display
    vec4 sunFilter[3];         // what thins the sun's light on its way (smoke): world position (xyz, 1) -> the map's u, v, metres along the light (veSunFilter)
    vec4 groundTint[4];        // what areas do to the ground's look (veGroundLook): rgb = a colour, w = how much of it
    vec4 groundGlow[4];        // rgb = light it gives off, w = how high grass stands
    vec4 groundLookWindow;     // xy = the middle of the map (world x, z), z = its width (m)
    uvec4 groundLookMap;       // x = the map (VE_INVALID = none): one area's strength per channel, 1 m a texel, wrapped around
    uvec4 sunFilterMap;        // x = the map (VE_INVALID = none): optical depth, where along the light its middle is, half its depth (m)
} frame;

struct VeDirectionalLight {
    vec4 direction;     // direction the light travels
    vec4 color;         // rgb * intensity
    ivec4 shadow;       // first view, cascade count, first layer, how many of the first cascades are empty (all in shadow) outside the view
    vec4 cascadeSplits; // view depth at the end of each cascade
    vec4 cascadeTexel;  // world size of a shadow texel per cascade
};

struct VePointLight {
    vec4 positionRange;
    vec4 color;         // rgb * intensity, w = 1 to 4: the first four that cast shadows (channel in LightVisibilityPass's texture, from 1), else 0
    ivec4 shadow;       // cube index (-1 none), first view (without a cube: 1 = casts shadows but has no map), z = 1: ray-traced shadows, w = source radius (float bits)
    vec4 params;        // x = shadow bias, y = spot: 1 / (cos inner - cos outer), z = cookie texture (-1 none), w = chromatic aberration
    vec4 spot;          // spot lights: xyz = direction it shines, w = cos(outer angle); point lights: w = -2
    vec4 spotBasis;     // spot lights: xyz = the light's right axis, w = 1 / tan(outer angle)
};

layout(set = 0, binding = 1, std430) readonly buffer VeLightBuffer {
    VeDirectionalLight directional[VE_MAX_DIRECTIONAL_LIGHTS];
    VePointLight point[VE_MAX_POINT_LIGHTS];
    mat4 shadowViews[VE_MAX_SHADOW_VIEWS];
    vec4 clusterParams;  // depth slice = log(view depth) * x + y; z = 1 if valid
    uint clusters[VE_CLUSTER_X * VE_CLUSTER_Y * VE_CLUSTER_Z]; // first << 9 | count
    uint clusterLights[VE_CLUSTER_INDEX_CAPACITY / 4];         // 8-bit point light indices
} lights;

struct VeMaterial {
    vec4 params[16];
    uint textures[16];
};

layout(set = 0, binding = 2, std430) readonly buffer VeMaterialBuffer {
    VeMaterial materials[];
};

// Decals: oriented boxes projecting colour / normal / roughness / metallic
// onto surfaces (ve::DecalProjector, ve::DecalSystem). Binned into the light
// cluster grid; material shaders apply them with veApplyDecals (ve_decals.glsl).
struct VeDecal {
    vec4 rows[3];   // world -> decal space (box -0.5..0.5), row-major affine
    vec4 color;     // rgb linear colour, a = opacity
    vec4 opacity;   // per channel: albedo, normal, roughness, metallic
    vec4 params;    // roughness, metallic, normal strength, flatten
    vec4 fade;      // cos(angle fade start), cos(angle fade end), depth fade, blend (0 normal, 1 multiply)
    uvec4 textures; // albedo, normal, mask (G rough, B metal, A opacity), layer mask
    vec4 parallax;  // x = parallax depth (m, 0 = off), y = self-shadow, w = height texture (uint bits)
};

layout(set = 0, binding = 14, std430) readonly buffer VeDecalBuffer {
    uvec4 info;         // x = count, y = 1 if clusters are valid
    vec4 clusterParams; // depth slice = log(view depth) * x + y
    uint clusters[VE_CLUSTER_X * VE_CLUSTER_Y * VE_CLUSTER_Z]; // first << 16 | count
    VeDecal list[VE_MAX_DECALS];
    uint clusterDecals[VE_DECAL_INDEX_CAPACITY / 2];           // 16-bit decal indices
} decals;

layout(set = 0, binding = 3) uniform sampler2DArrayShadow veDirShadowMap;
layout(set = 0, binding = 4) uniform samplerCubeArrayShadow vePointShadowMap;
// veDirShadowMap's layers as plain depths (nearest texel, no comparison): for
// what needs the depth itself, like the height of the ground in the top-down
// layer (veTopHeight in ve_indoors.glsl).
layout(set = 0, binding = 17) uniform sampler2DArray veDirShadowDepth;

// Bindless textures. The same descriptor array is visible through several
// sampler types; use the one that matches the texture you stored.
layout(set = 1, binding = 1) uniform sampler2D veTextures[];
layout(set = 1, binding = 1) uniform sampler3D veTextures3D[];
layout(set = 1, binding = 1) uniform samplerCube veTexturesCube[];
layout(set = 1, binding = 1) uniform samplerCubeArray veTexturesCubeArray[];

// 4x4 ordered (Bayer) dither threshold for pixel p, in (0, 1): every 4x4
// block holds all 16 values (k + 0.5) / 16. Arithmetic, no lookup table:
// the index is the bit-interleave of (x ^ y) and y, bits reversed.
float veBayer4(ivec2 p)
{
    uint x = uint(p.x) & 3u, y = uint(p.y) & 3u, b = x ^ y;
    uint v = ((b & 1u) << 3) | ((y & 1u) << 2) | (b & 2u) | ((y & 2u) >> 1);
    return (float(v) + 0.5) / 16.0;
}

#ifndef VE_CUSTOM_PUSH_CONSTANTS
layout(push_constant) uniform VeDrawPush {
    mat4 model;
    uint materialIndex;
    uint viewIndex;
    uint lightIndex;
    uint flags;
    vec4 custom;
} draw;

VeMaterial veMaterial() { return materials[draw.materialIndex]; }

// A reflection probe's cube face is being drawn (PassKind::Capture), not the
// camera's view: the vertex program takes its matrix from veViewProj(), and
// the fragment program writes veCaptureColor() to location 0 instead of lit
// colour (the probe is lit later, from the base colour and normal the other
// two outputs give it).
bool veIsCapture() { return (draw.flags & VE_DRAW_FLAG_CAPTURE) != 0u; }

#ifdef VE_VERTEX_STAGE
// ---- GPU instancing ------------------------------------------------------------
// Instanced draws (InstanceGroup) get their transform from the instance
// buffer: the cull shader wrote the visible instance indices, and
// gl_InstanceIndex (offset by the indirect command's firstInstance) picks one.
// Use veModelMatrix() instead of draw.model in every mesh vertex shader so it
// works for both regular and instanced draws.
struct VeInstance {
    vec4 rows[3];
    vec4 custom;
};
layout(set = 0, binding = 5, std430) readonly buffer VeInstanceBuffer { VeInstance veInstances[]; };
layout(set = 0, binding = 6, std430) readonly buffer VeVisibleBuffer { uint veVisibleInstances[]; };

bool veIsInstanced() { return (draw.flags & VE_DRAW_FLAG_INSTANCED) != 0u; }

// Visible entries pack the instance index (bits 0-22) with LOD crossfade data.
uint veVisibleEntry() { return veVisibleInstances[gl_InstanceIndex]; }
uint veInstanceIndex() { return veVisibleEntry() & 0x7FFFFFu; }

mat4 veModelMatrix()
{
    if (!veIsInstanced()) return draw.model;
    VeInstance inst = veInstances[veInstanceIndex()];
    return transpose(mat4(inst.rows[0], inst.rows[1], inst.rows[2], vec4(0.0, 0.0, 0.0, 1.0)));
}

// Per-instance custom data (InstanceGroup::add(..., custom)); zero for regular draws.
vec4 veInstanceCustom()
{
    return veIsInstanced() ? veInstances[veInstanceIndex()].custom : vec4(0.0);
}

// Last frame's transform and custom data, in the velocity pass only: a moving
// group (InstanceGroupDesc::moving) keeps them draw.viewIndex instances further
// on (0: the group doesn't move, so they are this frame's).
mat4 vePreviousModelMatrix()
{
    if (!veIsInstanced()) return draw.model;
    VeInstance inst = veInstances[veInstanceIndex() + draw.viewIndex];
    return transpose(mat4(inst.rows[0], inst.rows[1], inst.rows[2], vec4(0.0, 0.0, 0.0, 1.0)));
}
vec4 vePreviousInstanceCustom()
{
    return veIsInstanced() ? veInstances[veInstanceIndex() + draw.viewIndex].custom : vec4(0.0);
}

// LOD crossfade value for this instance copy: 0 = fully visible,
// > 0 = incoming LOD (keeps a `fade` fraction of pixels), < 0 = outgoing LOD.
// Pass it to the fragment shader in a `flat` varying and call veLodDither().
float veInstanceLodFade()
{
    if (!veIsInstanced()) return 0.0;
    uint e = veVisibleEntry();
    uint q = (e >> 23) & 0xFFu;
    if (q == 0u) return 0.0;
    float f = float(q) / 255.0;
    return (e >> 31) != 0u ? f : -f;
}

// The view-projection matrix of what is being drawn: the camera's, or a
// reflection probe's cube face. Use it for gl_Position in a mesh vertex
// shader whose ShaderDesc sets probeCapture.
mat4 veViewProj()
{
    if (veIsCapture()) return lights.shadowViews[draw.viewIndex];
    return frame.viewProj;
}
#endif // VE_VERTEX_STAGE

#ifdef VE_FRAGMENT_STAGE
// Location 0 of a probe capture (veIsCapture): rgb = the light the surface
// emits by itself, a = its distance from the capture point (m).
vec4 veCaptureColor(vec3 emissive, vec3 worldPosition)
{
    return vec4(emissive, distance(worldPosition, frame.probeCapture.xyz));
}
#endif

#ifdef VE_FRAGMENT_STAGE
// ---- Thin G-buffer --------------------------------------------------------------
// Opaque mesh shaders render to three targets: location 0 = lit colour,
// location 1 = SceneNormal, location 2 = SceneAlbedo. Declare
//     layout(location = 1) out vec4 outGBuffer;
//     layout(location = 2) out vec4 outAlbedo;
// and write  outGBuffer = veGBuffer(worldNormal, roughness);
//            outAlbedo = veGBufferAlbedo(albedo, metallic);
// Screen-space effects (SSR, SSGI) read the normals; DLSS Ray Reconstruction
// builds its albedo guides from SceneAlbedo. Shaders that don't write them
// leave undefined values there (those pixels then look wrong in SSR/SSGI, and
// Ray Reconstruction smears them).
//
// `ownFill`: the surface brings the occlusion of its fill light with it
// (baked into its mesh: StandardMaterial::setVertexOcclusion). Its roughness
// is stored negative, and the passes that add bounce light and occlusion after
// the forward pass (SSGI, ray-traced GI) leave the pixel as it is, as they
// leave one whose w is 0. Readers of the roughness take abs(w).
vec4 veGBuffer(vec3 worldNormal, float roughness, bool ownFill)
{
    float r = clamp(roughness, 0.02, 1.0);
    return vec4(normalize(worldNormal), ownFill ? -r : r);
}

vec4 veGBuffer(vec3 worldNormal, float roughness)
{
    return veGBuffer(worldNormal, roughness, false);
}
// The surface's base colour (linear, as lit; after decals) and metallic.
// Unlit and emissive-only surfaces write albedo 1 (their colour isn't lit).
vec4 veGBufferAlbedo(vec3 albedo, float metallic)
{
    return vec4(clamp(albedo, 0.0, 1.0), clamp(metallic, 0.0, 1.0));
}

// LOD crossfade: the outgoing and incoming LOD copies discard complementary
// pixels of a 4x4 ordered dither, so together they cover the surface exactly
// once while the mix shifts smoothly from one LOD to the other.
void veLodDither(float fade)
{
    if (fade == 0.0) return;
    float d = veBayer4(ivec2(gl_FragCoord.xy));
    if (fade > 0.0 ? d >= fade : d < -fade) discard;
}
#endif
#else
bool veIsCapture() { return false; } // (full-screen and compute programs never draw a probe's face)
#endif

// ---- Helpers -----------------------------------------------------------------

// Material sampling: fragment shaders add the frame's LOD bias (negative
// while upscaling, so textures keep the output resolution's sharpness).
#ifdef VE_FRAGMENT_STAGE
vec4 veSample(uint index, vec2 uv) { return texture(veTextures[nonuniformEXT(index)], uv, frame.jitter.z); }
#else
vec4 veSample(uint index, vec2 uv) { return texture(veTextures[nonuniformEXT(index)], uv); }
#endif
vec4 veSampleLod(uint index, vec2 uv, float lod) { return textureLod(veTextures[nonuniformEXT(index)], uv, lod); }
// A lookup with explicit gradients (for code that samples inside branches).
// A GPU's sampler filters it anisotropically; a software rasteriser (lavapipe)
// picks the mip level by the longer gradient instead, which blurs a surface
// seen at a low angle by up to three mip levels. There (frame flag 2:
// RendererSettings::softwareAnisotropy) the longer gradient is shared out over
// up to 8 taps here, as the sampler's 8x anisotropy does.
vec4 veSampleGrad(uint index, vec2 uv, vec2 dx, vec2 dy)
{
    if ((frame.lightCounts.w & 2u) != 0u) {
        float lx = dot(dx, dx), ly = dot(dy, dy);
        float longer = max(lx, ly), shorter = min(lx, ly);
        if (longer > shorter * 2.25) { // stretched more than 1.5 : 1
            vec2 major = lx >= ly ? dx : dy;
            vec2 minor = lx >= ly ? dy : dx;
            float taps = min(ceil(sqrt(longer / max(shorter, longer / 64.0))), 8.0);
            vec2 share = major / taps;
            vec4 sum = vec4(0.0);
            for (float i = 0.5; i < taps; i += 1.0)
                sum += textureGrad(veTextures[nonuniformEXT(index)], uv + major * (i / taps - 0.5), share, minor);
            return sum / taps;
        }
    }
    return textureGrad(veTextures[nonuniformEXT(index)], uv, dx, dy);
}
vec4 veSample3D(uint index, vec3 uvw) { return texture(veTextures3D[nonuniformEXT(index)], uvw); }
vec4 veSample3DLod(uint index, vec3 uvw, float lod) { return textureLod(veTextures3D[nonuniformEXT(index)], uvw, lod); }

// How much of point light L reaches a point in direction `l` (unit, from the
// point towards the light), per colour channel: 1 for point lights. For spot
// lights the soft cone, times the cookie mask (if any) projected across it,
// and with chromatic aberration each channel's pattern is scaled about the
// axis (red wider, blue narrower) so edges and rings get coloured fringes.
vec3 veSpotColor(VePointLight L, vec3 l)
{
    if (L.spot.w < -1.5) return vec3(1.0);
    vec3 d = -l;
    float c = dot(d, L.spot.xyz);
    float ca = L.params.w;
    vec3 shrink = vec3(1.0); // per channel: angles / cookie coordinates are multiplied by this
    vec3 cone;
    if (ca > 0.0) {
        shrink = 1.0 / vec3(1.0 + ca, 1.0, 1.0 - ca);
        vec3 a = min(acos(clamp(c, -1.0, 1.0)) * shrink, vec3(3.14159265));
        vec3 t = clamp((cos(a) - L.spot.w) * L.params.y, 0.0, 1.0);
        cone = t * t;
    } else {
        float t = clamp((c - L.spot.w) * L.params.y, 0.0, 1.0);
        cone = vec3(t * t);
    }
    if (L.params.z >= 0.0 && c > 1e-3 && any(greaterThan(cone, vec3(0.0)))) {
        // Where the ray from the light crosses its image plane: -1..1 across
        // the outer cone's circle; image up = the light's up.
        vec3 R = L.spotBasis.xyz;
        vec3 U = cross(R, L.spot.xyz);
        vec2 p = vec2(dot(d, R), -dot(d, U)) / c * L.spotBasis.w;
        uint tex = uint(L.params.z);
        // Level 0: called from lighting loops (no derivatives there); keep cookies small (256 px).
        if (ca > 0.0) {
            cone.r *= veSampleLod(tex, clamp(0.5 + 0.5 * p * shrink.r, 0.0, 1.0), 0.0).r;
            cone.g *= veSampleLod(tex, clamp(0.5 + 0.5 * p, 0.0, 1.0), 0.0).g;
            cone.b *= veSampleLod(tex, clamp(0.5 + 0.5 * p * shrink.b, 0.0, 1.0), 0.0).b;
        } else {
            cone *= veSampleLod(tex, clamp(0.5 + 0.5 * p, 0.0, 1.0), 0.0).rgb;
        }
    }
    return cone;
}

// veSpotColor averaged to one number, for lighting loops that work in grey:
// the cone and the cookie's pattern, without the colour fringes.
float veSpotFactor(VePointLight L, vec3 l)
{
    return dot(veSpotColor(L, l), vec3(1.0 / 3.0));
}

// Tangent-space normal from a normal-map sample. Uses only X and Y and
// rebuilds Z: cooked normal maps are BC5 (two channels, B reads 0), and for
// uncooked RGB maps it gives the same result.
vec3 veUnpackNormal(vec4 texel)
{
    vec2 xy = texel.xy * 2.0 - 1.0;
    return vec3(xy, sqrt(clamp(1.0 - dot(xy, xy), 0.0, 1.0)));
}

// Samples `index` if valid, otherwise returns `fallback`.
vec4 veSampleOr(uint index, vec2 uv, vec4 fallback)
{
    return index == VE_INVALID ? fallback : veSample(index, uv);
}

#ifdef VE_FRAGMENT_STAGE
// StandardMaterial alpha test (cutout shadow casters): discards when
// params[0].a * albedo alpha is below the params[1].w cutoff (0 = off);
// albedo UVs are scaled by params[3].xy.
void veStandardCutout(VeMaterial m, vec2 uv)
{
    float alpha = m.params[0].a * veSampleOr(m.textures[0], uv * m.params[3].xy, vec4(1.0)).a;
    if (m.params[1].w > 0.0 && alpha < m.params[1].w) discard;
}

// StandardMaterial translucency in shadow maps: a translucent surface (leaf)
// lets through its shadow the share of light its lit back shows
// (veStandardTranslucency): luminance(albedo x translucency colour) x amount
// x translucency map. Shadow maps hold depth only, so it is coverage: that
// share of the surface's shadow texels is discarded at random, which the
// shadow filter (PCF) averages into partial light. `seed` (veShadowLayerSeed,
// per triangle and object) makes each layer's pattern independent, so two
// stacked leaves pass about t x t. The light isn't tinted. Off with
// RendererSettings::translucency. `albedo` = the albedo texture's colour at
// `uv` (white without one), `dx` and `dy` = uv's derivatives: a canopy fills a
// near cascade many times over, so the map is only read for the few texels
// that it can still decide about.
void veStandardShadowTransmission(VeMaterial m, vec3 albedo, vec2 uv, vec2 dx, vec2 dy, uint seed)
{
    vec4 tr = m.params[11];
    if (tr.w <= 0.0 || (frame.lightCounts.w & 4u) != 0u) return; // flag 4: RendererSettings::translucency off
    float t = tr.w * (1.0 - m.params[1].y) * dot(m.params[0].rgb * albedo * tr.rgb, vec3(0.2126, 0.7152, 0.0722));
    uvec3 v = uvec3(uvec2(gl_FragCoord.xy), seed) * uvec3(1664525u, 1013904223u, 2654435769u);
    uint h = (v.x ^ v.y ^ v.z) * 0x2c1b3c6du;
    h ^= h >> 15u; h *= 0x297a2d39u; h ^= h >> 12u;
    float r = float(h >> 8u) * (1.0 / 16777216.0);
    if (r >= t) return; // (the map only takes away)
    if (m.textures[15] != VE_INVALID && r >= t * veSampleGrad(m.textures[15], uv, dx, dy).r) return;
    discard;
}

// The same, looking the albedo up itself.
void veStandardShadowTransmission(VeMaterial m, vec2 uv, uint seed)
{
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    veStandardShadowTransmission(m, veSampleOr(m.textures[0], uv * m.params[3].xy, vec4(1.0)).rgb, uv, dx, dy, seed);
}

// veStandardCutout and veStandardShadowTransmission for a shadow caster, with one lookup of the albedo texture.
void veStandardShadowCaster(VeMaterial m, vec2 uv, uint seed)
{
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    vec4 albedo = veSampleOr(m.textures[0], uv * m.params[3].xy, vec4(1.0));
    if (m.params[1].w > 0.0 && m.params[0].a * albedo.a < m.params[1].w) discard;
    veStandardShadowTransmission(m, albedo.rgb, uv, dx, dy, seed);
}
#endif

#ifdef VE_VERTEX_STAGE
// Per-triangle seed for veStandardShadowTransmission (shadow vertex shaders
// write it flat to location 2; the triangle's provoking vertex decides).
// Mixes the vertex and the object's position (`model`), so separate objects
// sharing a mesh get their own patterns, and keep them: an instance's index
// changes with what else is in view, and shadows would flicker with it.
uint veShadowLayerSeed(mat4 model)
{
    uvec3 p = floatBitsToUint(model[3].xyz);
    uint h = uint(gl_VertexIndex) * 747796405u + 2891336453u;
    h ^= p.x * 1664525u ^ p.y * 22695477u ^ p.z * 134775813u;
    h ^= h >> 15u; h *= 0x2c1b3c6du; h ^= h >> 12u; h *= 0x297a2d39u; h ^= h >> 15u;
    return h;
}
#endif

// World position from a screen UV (0..1, top-left origin) and a depth buffer value.
vec3 veWorldFromDepth(vec2 uv, float depth)
{
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = frame.invViewProj * clip;
    return world.xyz / world.w;
}

// Distance along the view direction for a (reversed-Z) depth value.
float veLinearDepth(float depth)
{
    vec4 v = frame.invProj * vec4(0.0, 0.0, depth, 1.0);
    return -v.z / v.w;
}

// World-space view ray through a screen UV.
vec3 veViewRay(vec2 uv)
{
    return normalize(veWorldFromDepth(uv, 0.5) - frame.cameraPosition.xyz);
}

float veLuminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// Cheap per-pixel noise in [0,1) (Jimenez interleaved gradient noise), handy to dither raymarches.
float veInterleavedGradientNoise(vec2 pixel)
{
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Two numbers in 0..1 for this frame, for rays that need a new pair every frame
// (add them to a per-pixel offset, fract). The R2 sequence: any run of frames
// covers the unit square evenly, so an average over frames converges. Never
// derive the second number from the first: the pairs then lie on one line, and
// the average keeps a fixed error per pixel however long it runs.
vec2 veFrameNoise2()
{
    uint n = uint(frame.time.z);
    return vec2(n * uvec2(3242174889u, 2447445414u)) / 4294967296.0; // (integers: exact at any frame)
}

// Hash functions (Dave Hoskins).
float veHash12(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float veHash13(vec3 p3)
{
    p3 = fract(p3 * 0.1031);
    p3 += dot(p3, p3.zyx + 31.32);
    return fract((p3.x + p3.y) * p3.z);
}

// Smooth value noise.
float veValueNoise(vec3 p)
{
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = veHash13(i), n100 = veHash13(i + vec3(1, 0, 0));
    float n010 = veHash13(i + vec3(0, 1, 0)), n110 = veHash13(i + vec3(1, 1, 0));
    float n001 = veHash13(i + vec3(0, 0, 1)), n101 = veHash13(i + vec3(1, 0, 1));
    float n011 = veHash13(i + vec3(0, 1, 1)), n111 = veHash13(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z);
}

#endif // VE_GLSL
