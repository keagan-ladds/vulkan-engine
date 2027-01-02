#pragma once

// =============================================================================
// GpuTypes - C++ mirrors of the GPU-side structures declared in
// engine/shaders/include/ve.glsl.
//
// !!! Keep this file and ve.glsl in sync. !!!
// Every struct here is made of 16-byte aligned members (vec4/mat4/uvec4) so
// that the C++ layout matches both std140 (uniform buffers) and std430
// (storage buffers) without any padding surprises.
// =============================================================================

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>

namespace ve {

constexpr uint32_t kMaxDirectionalLights = 4;
constexpr uint32_t kMaxPointLights = 256;
constexpr uint32_t kHiZLevels = 10; ///< depth pyramid 512x256 .. 1x1 (occlusion culling)
constexpr uint32_t kMaxGrassBenders = 8; ///< objects pushing grass aside (ve::GrassBender), nearest to the camera
/// Clustered point lights: the view frustum is split into a grid of clusters
/// (screen tiles x logarithmic depth slices), each listing the lights that reach it.
constexpr uint32_t kClusterX = 16, kClusterY = 9, kClusterZ = 24;
constexpr uint32_t kClusterCount = kClusterX * kClusterY * kClusterZ;
constexpr uint32_t kClusterIndexCapacity = 65536; ///< light indices (8 bits each, 4 per uint)
constexpr uint32_t kMaxCascades = 4;
constexpr uint32_t kMaxShadowViews = 128; ///< directional cascades + 6 per shadowed point light + the sky visibility view
constexpr uint32_t kSkyVisibilityView = kMaxShadowViews - 1; ///< LightBuffer::shadowViews index of the top-down sky visibility map
constexpr uint32_t kProbeCaptureView = kMaxShadowViews - 2; ///< LightBuffer::shadowViews index of the reflection probe cube face captured this frame
constexpr uint32_t kMaxMaterials = 4096;
constexpr uint32_t kGlobalParamCount = 16;
constexpr uint32_t kInvalidIndex = 0xFFFFFFFFu;
/// Decals (DecalProjector, DecalSystem): the nearest kMaxDecals in view are
/// binned into the same clusters as the point lights (16-bit indices, 2 per uint).
constexpr uint32_t kMaxDecals = 1024;
constexpr uint32_t kDecalIndexCapacity = 32768;

constexpr uint32_t kMaxAmbientProbes = 16; ///< AmbientProbe boxes shaders see at once (the nearest to the camera).

/// An AmbientProbe as shaders see it (FrameGlobals::ambientProbes).
struct GpuAmbientProbe {
    glm::vec4 rows[3];      ///< World position (x, y, z, 1) to the box's own axes, in metres from its centre (rows of a 3x4 matrix).
    glm::vec4 halfExtents;  ///< xyz = half the box's size along those axes (m), w = fade distance (m).
    glm::vec4 planes[2];    ///< The pitched top: two planes in the box's axes (xyz = outward normal, w = offset; a point is inside where dot(plane, (p, 1)) < 0).
    glm::vec4 color;        ///< rgb = multiplier on the outdoor ambient (tint x intensity), w unused.
};

constexpr uint32_t kMaxReflectionProbes = 16;      ///< ReflectionProbe boxes shaders see at once (the nearest to the camera).
/// Cubes in the probe cube arrays: one per ReflectionProbe box, and two the
/// camera probe alternates between (ReflectionProbeSettings::cameraProbe).
constexpr uint32_t kProbeCubeSlots = kMaxReflectionProbes + 2;
constexpr uint32_t kReflectionProbeBlurLevels = 4; ///< Blurred copies of a probe's cube, for roughness 0.25, 0.5, 0.75 and 1.

/// A ReflectionProbe as shaders see it (FrameGlobals::reflectionProbes).
struct GpuReflectionProbe {
    glm::vec4 rows[3];     ///< World position (x, y, z, 1) to the box's own axes, in metres from its centre (rows of a 3x4 matrix).
    glm::vec4 halfExtents; ///< xyz = half the box's size along those axes (m), w = fade distance (m).
    glm::vec4 capture;     ///< xyz = where its cube was captured from (world), w = its cube in the probe cube arrays.
    glm::vec4 params;      ///< x = brightness multiplier, y = share of the fill light it gives (0..1), z = how far it has faded in (0..1); w unused.
};

/// set 0, binding 0 (uniform buffer)
struct FrameGlobals {
    glm::mat4 view;  ///< World to view.
    glm::mat4 proj;  ///< View to clip (reversed Z, Y flipped).
    glm::mat4 viewProj;  ///< World to clip (jittered).
    glm::mat4 invView;  ///< View to world.
    glm::mat4 invProj;  ///< Clip to view.
    glm::mat4 invViewProj;  ///< Clip to world (reconstruct positions from depth).
    glm::mat4 prevViewProj;  ///< Last frame's world to clip (motion vectors, TAA).
    glm::vec4 cameraPosition; ///< xyz, w = near plane
    glm::vec4 cameraForward;  ///< xyz, w = far plane
    glm::vec4 screenSize;     ///< the scene's render size: width, height, 1/width, 1/height (smaller than outputSize while upscaling)
    glm::vec4 time;           ///< x = time, y = delta time, z = frame index, w = real time
    glm::vec4 ambientSky;     ///< rgb (pre-multiplied by intensity), w = Environment::skyEnvironmentAzimuth
    glm::vec4 ambientGround;  ///< rgb, w = sunlit-bounce fraction (Environment::groundSunFraction)
    glm::uvec4 lightCounts;   ///< x = directional, y = point, z = cascade count, w = flags: 1 = tint by shadow cascade (debug), 2 = veSampleGrad filters anisotropically itself (RendererSettings::softwareAnisotropy), 4 = translucency off (RendererSettings::translucency)
    glm::vec4 shadowParams;   ///< x = normal bias (texels), y = PCF radius (texels), z = dir shadow map size, w = point shadow map size
    glm::uvec4 builtinTextures; ///< x = SceneDepth, y = SceneColor, z = SceneNormal (bindless indices), w = Environment::skyEnvironmentTexture (kInvalidIndex = none)
    glm::vec4 globalParams[kGlobalParamCount]; ///< free-form game/effect globals (see vfx.glsl for the effects convention)
    /// xy = how far this frame's sub-pixel camera jitter moved the image, in
    /// UV units (TAA, photo mode); z = texture LOD bias for material sampling
    /// (negative while upscaling: textures stay as sharp as at the output size); w unused.
    glm::vec4 jitter;
    glm::vec4 outputSize; ///< output (post-processing, backbuffer) size: width, height, 1/width, 1/height
    glm::vec4 grassBenders[kMaxGrassBenders]; ///< xyz = position (feet), w = radius (0 = unused); see ve::GrassBender
    /// Hardware ray tracing (RayTracingSystem): x = tan of the sun's angular
    /// radius (soft shadows; 0 = hard), y = ray origin offset (m), z = 1 if
    /// directional shadows are ray traced this frame, w = 1 if the scene's
    /// acceleration structure (set 0, binding 15) is valid for effects to trace
    /// (0 = no), 2 if its opacity micromaps are in use as well.
    glm::vec4 rayTracing;
    glm::uvec4 ambientProbeInfo; ///< x = number of ambientProbes in use; yzw unused
    /// The top-down sky visibility map (RendererSettings::skyVisibility): x =
    /// strength (0 = none this frame), y = half the side it covers (m), z =
    /// its layer in the directional shadow maps, w = search radius (m). Its
    /// matrix is LightBuffer::shadowViews[kSkyVisibilityView].
    glm::vec4 skyVisibility;
    GpuAmbientProbe ambientProbes[kMaxAmbientProbes]; ///< Interior ambient boxes (ve::AmbientProbe), nearest the camera first.
    /// Reflection probes: x = number of reflectionProbes in use, y = the cube
    /// array of their lit cubes (bindless index; roughness 0).
    glm::uvec4 reflectionProbeInfo;
    glm::uvec4 reflectionProbeBlur; ///< The cube arrays of their blurred cubes (bindless indices; roughness 0.25, 0.5, 0.75, 1).
    glm::vec4 probeCapture;         ///< xyz = the point the probe face of this frame is captured from (PassKind::Capture draws).
    GpuReflectionProbe reflectionProbes[kMaxReflectionProbes]; ///< Reflection boxes (ve::ReflectionProbe) with a lit cube, nearest the camera first.
    /// The probe that follows the camera (veCameraProbe): x = its older cube
    /// and y = its newer one (slots in the probe cube arrays), z = share of
    /// the newer (0..1, while it fades in), w = metres from the camera over
    /// which surfaces reflect it (0 = there is none).
    glm::vec4 cameraProbe{0.0f};
    /// LightVisibilityPass's textures (bindless indices): x = directional
    /// lights 0 and 1, y = sky and ground bounce, z = the depth they belong to,
    /// w = the first four point lights that cast shadows. Drawn in frames with Renderer::depthPrepassActive(),
    /// ~0 in others.
    glm::uvec4 lightVisibility{~0u};
    /// x = LightVisibilityPass's texture (bindless index) of the shadows of
    /// the ray-traced point lights after the first four, ~0 in frames without
    /// one; y = the first four that cast shadows (point light indices, 8 bits
    /// each, the first lowest), z = how many of those there are (0 to 4); w unused.
    glm::uvec4 lampVisibility{~0u, 0u, 0u, 0u};
    /// The display: x = how many times brighter than the scene's white it goes
    /// (1 = SDR, and in photos), y = the scene's white over the interface's
    /// (the backbuffer holds multiples of the latter), z = 1 on an HDR display
    /// (DisplayEncodePass follows), 0 on others; w unused.
    glm::vec4 display{1.0f, 1.0f, 0.0f, 0.0f};
    /// What thins the sun's light on its way (Renderer::setSunFilter): world position (xyz, 1) to the map's u (x), v (y)
    /// and metres along the light (z), one row each.
    glm::vec4 sunFilter[3]{};
    glm::vec4 groundTint[4]{}; ///< What areas do to the ground's look (Renderer::setGroundLook): rgb = a colour, w = how much of it.
    glm::vec4 groundGlow[4]{}; ///< rgb = the light it gives off, w = how high grass stands (1 = as ever).
    glm::vec4 groundLookWindow{0.0f}; ///< xy = the middle of its map (world x, z), z = its width (m), w unused.
    glm::uvec4 groundLookMap{~0u}; ///< x = its map (bindless index; a strength per channel), ~0 = none; yzw unused.
    glm::uvec4 sunFilterMap{~0u}; ///< x = its map (bindless index), ~0 = none; yzw unused.
};

/// A directional light as shaders see it (LightBuffer).
struct GpuDirectionalLight {
    glm::vec4 direction;     ///< xyz = direction the light travels (normalized), w unused
    glm::vec4 color;         ///< rgb = colour * intensity, w unused
    glm::ivec4 shadow;       ///< x = first shadow view index (-1 = no shadow), y = cascade count, z = first layer in DirShadowMap, w = how many of the first cascades hold only what the view can look up (RendererSettings::shadowViewOnly)
    glm::vec4 cascadeSplits; ///< far distance (view depth) of each cascade
    glm::vec4 cascadeTexel;  ///< world-space size of one shadow texel, per cascade (for normal-offset bias)
};

/// A point light as shaders see it (LightBuffer).
struct GpuPointLight {
    glm::vec4 positionRange; ///< xyz = position, w = range
    glm::vec4 color;         ///< rgb = colour * intensity, w = 1 to 4 for the first four lamps in view that cast shadows (their channel in LightVisibilityPass's texture, from 1), else 0
    glm::ivec4 shadow;       ///< x = cube index in PointShadowMap (-1 = none), y = first shadow view index (without a cube: 1 = the light casts shadows but has no map), z = 1: ray-traced shadows, w = their source radius (float bits, m)
    glm::vec4 params;        ///< x = shadow bias, y = spot: 1 / (cos inner - cos outer), z = cookie texture index (-1 = none), w = chromatic aberration (0 = off)
    glm::vec4 spot;          ///< spot lights: xyz = direction it shines, w = cos(outer angle); point lights: w = -2
    glm::vec4 spotBasis;     ///< spot lights: xyz = the light's right axis (cookie orientation), w = 1 / tan(outer angle)
};
static_assert(sizeof(GpuPointLight) == 96);

/// set 0, binding 1 (storage buffer)
struct LightBuffer {
    GpuDirectionalLight directional[kMaxDirectionalLights];  ///< Directional lights (lightCounts.x used).
    GpuPointLight point[kMaxPointLights];  ///< Point lights (lightCounts.y used).
    glm::mat4 shadowViews[kMaxShadowViews]; ///< view-projection matrices used to render/sample shadows
    /// x, y = depth slice = log(view depth) * x + y; z = 1 if the clusters are valid
    /// (0 = shaders loop over every point light), w unused
    glm::vec4 clusterParams;
    uint32_t clusters[kClusterCount];                       ///< first index << 9 | light count
    uint32_t clusterLights[kClusterIndexCapacity / 4];      ///< point light indices, 8 bits each
};

/// One decal: an oriented box that projects its textures onto whatever
/// surface lies inside it, along its local -Z (see ve_decals.glsl). 144 bytes.
struct GpuDecal {
    glm::vec4 rows[3];   ///< world -> decal space (the box is -0.5..0.5 on each axis), row-major affine
    glm::vec4 color;     ///< rgb = linear colour, a = opacity (distance / lifetime fade included)
    glm::vec4 opacity;   ///< per channel: x = albedo, y = normal, z = roughness, w = metallic
    glm::vec4 params;    ///< x = roughness, y = metallic, z = normal strength, w = flatten (smooths the surface's own bumps)
    glm::vec4 fade;      ///< x = cos(angle fade start), y = cos(angle fade end), z = depth fade (fraction of half the box), w = blend (0 normal, 1 multiply)
    glm::uvec4 textures; ///< x = albedo (rgba), y = normal, z = mask (G = roughness, B = metallic, A = opacity), w = layer mask
    glm::vec4 parallax;  ///< x = parallax depth (m, 0 = off), y = self-shadow 0..1, z unused, w = height texture (bindless index, uint bits)
};
static_assert(sizeof(GpuDecal) == 144);

/// set 0, binding 14 (storage buffer). Only the used parts are uploaded.
struct DecalBuffer {
    glm::uvec4 info;         ///< x = decal count, y = 1 if the clusters are valid (0 = every pixel tests every decal)
    glm::vec4 clusterParams; ///< depth slice = log(view depth) * x + y (same grid as the light clusters)
    uint32_t clusters[kClusterCount];                 ///< first index << 16 | decal count
    GpuDecal decals[kMaxDecals];                      ///< sorted: later decals are drawn over earlier ones
    uint32_t clusterDecals[kDecalIndexCapacity / 2];  ///< decal indices, 16 bits each
};
static_assert(offsetof(DecalBuffer, decals) % 16 == 0);

/// set 0, binding 2 (storage buffer, array). 320 bytes per material.
/// The meaning of params/textures is defined by each shader; see
/// StandardMaterial for the built-in layout.
constexpr uint32_t kMaterialParamCount = 16;   ///< vec4 parameters per material
constexpr uint32_t kMaterialTextureCount = 16; ///< bindless texture slots per material
/// One material's GPU data (veMaterial() in shaders).
struct GpuMaterial {
    glm::vec4 params[kMaterialParamCount];  ///< Shader-defined vec4 parameters (Material::setVector).
    uint32_t textures[kMaterialTextureCount];  ///< Bindless texture indices (Material::setTexture).
};
static_assert(sizeof(GpuMaterial) == 320);

/// Size of the push-constant range of the shared pipeline layout: the minimum
/// every Vulkan device guarantees (maxPushConstantsSize >= 128).
constexpr uint32_t kPushConstantBytes = 128;

/// Default push-constant block for mesh draws (96 of the 128 available bytes).
struct DrawPush {
    glm::mat4 model;  ///< Object to world.
    uint32_t materialIndex;  ///< Index into the material buffer.
    uint32_t viewIndex;  ///< shadow passes: index into LightBuffer.shadowViews
    uint32_t lightIndex; ///< point shadow pass: index of the point light
    uint32_t flags;      ///< VE_DRAW_FLAG_* (see ve.glsl)
    glm::vec4 custom;    ///< free for custom shaders
};
static_assert(sizeof(DrawPush) <= kPushConstantBytes);

constexpr uint32_t kDrawFlagPointShadow = 1u << 0;
constexpr uint32_t kDrawFlagInstanced = 1u << 1; ///< model matrix comes from the instance buffer
constexpr uint32_t kDrawFlagCapture = 1u << 2;   ///< a reflection probe's face: the view is LightBuffer::shadowViews[viewIndex]
constexpr uint32_t kDrawFlagSurface = 1u << 3;   ///< the surface pass has what covers its pixels (ShaderDesc::surfaceFragment)

// Wireframe overlay (PassKind::Wireframe): DrawPush::lightIndex picks the line
// colour in wireframe.frag.
constexpr uint32_t kWireframeMesh = 0;     ///< A mesh without LODs (white).
constexpr uint32_t kWireframeLod0 = 1;     ///< Instance LOD n is kWireframeLod0 + n (green, yellow, orange, red).
constexpr uint32_t kWireframeImpostor = 5; ///< An impostor card (magenta).
/// Depth bias pulling the lines in front of their own fill (reversed-Z, so
/// positive = nearer): constant (in depth units) and slope factor.
constexpr float kWireframeDepthBias = 2.0f;
constexpr float kWireframeSlopeBias = 1.5f; ///< Slope-scaled part of the wireframe depth bias.

// ---- GPU-driven instancing (see render/Instancing.hpp, instance_cull.comp) ----

/// One instance (set 0, binding 5). 64 bytes.
struct GpuInstance {
    glm::vec4 rows[3]; ///< affine transform, row-major (= transposed mat3x4)
    glm::vec4 custom;  ///< free per-instance data; standard.vert: if w > 0, rgb tints the vertex colour
};
static_assert(sizeof(GpuInstance) == 64);

/// One InstanceGroup as the cull shader sees it (binding 8). 96 bytes.
struct GpuInstanceGroup {
    glm::vec4 localSphere;    ///< bounding sphere of LOD 0 in mesh space (xyz centre, w radius)
    glm::vec4 lodDistances;   ///< max camera distance of LOD i
    glm::uvec4 lodBatchStart; ///< first draw batch of LOD i
    glm::uvec4 lodBatchCount; ///< number of batches (= submeshes) of LOD i
    uint32_t firstInstance;   ///< into the instance buffer
    uint32_t count;  ///< Instances in the group.
    uint32_t lodCount;  ///< LODs used (1..4).
    uint32_t flags;           ///< bit 0: casts shadows
    float cullDistance;  ///< Not drawn beyond this camera distance.
    float shadowDistance; ///< no shadow casting beyond this camera distance
    uint32_t pad[2];  ///< (Padding to 96 bytes.)
};
static_assert(sizeof(GpuInstanceGroup) == 96);

/// A view to cull against (binding 9): view 0 = camera, then directional shadow cascades.
struct GpuCullView {
    glm::vec4 planes[6];  ///< Frustum planes (xyz normal, w distance), pointing inwards.
    glm::vec4 position; ///< xyz camera position (LOD distances use view 0), w = min bounding radius drawn (shadow texel size)
};

/// Matches VkDrawIndexedIndirectCommand (20 bytes) - written by the cull shader.
struct DrawIndexedIndirect {
    uint32_t indexCount;  ///< Indices per instance.
    uint32_t instanceCount;  ///< Instances to draw (written by culling).
    uint32_t firstIndex;  ///< First index in the index buffer.
    int32_t vertexOffset;  ///< Added to each index.
    uint32_t firstInstance;  ///< First entry in the visible-instance list.
};
static_assert(sizeof(DrawIndexedIndirect) == 20);

// ---- Hardware ray tracing (see render/RayTracing.hpp, ve_raytracing.glsl) ----

constexpr uint32_t kRtGeometryAlphaTest = 1u << 0;  ///< GpuRtGeometry::flags: StandardMaterial alpha cutoff (params[1].w) applies
constexpr uint32_t kRtGeometryConstant = 1u << 1;   ///< GpuRtGeometry::flags: albedo is GpuRtGeometry::albedo, not the material's
constexpr uint32_t kRtGeometryDoubleSided = 1u << 2; ///< GpuRtGeometry::flags: back faces shade like front faces
constexpr uint32_t kRtGeometrySkip = 1u << 3;       ///< GpuRtGeometry::flags: rays pass through (transparent, RayTracedSurface::None, not drawn)
constexpr uint32_t kRtGeometryTranslucent = 1u << 4; ///< GpuRtGeometry::flags: StandardMaterial translucency (params[11]): shadow rays get a share of the light through
constexpr uint32_t kRtGeometryTerrain = 1u << 5;    ///< GpuRtGeometry::flags: ve::Terrain's vertex layout and splat layers (RayTracedSurface::Terrain)

/// What hit shading knows about one submesh in the scene's acceleration
/// structure (set 0, binding 16). A TLAS instance's custom index is the
/// record of its first submesh; geometry i of its BLAS is record + i. 48 bytes.
struct GpuRtGeometry {
    glm::uvec4 addresses; ///< xy = vertex buffer address (lo, hi) of vertex 0, zw = index buffer address (lo, hi)
    uint32_t firstIndex;  ///< First index of the submesh in the index buffer.
    uint32_t material;    ///< Index into the material buffer.
    uint32_t flags;       ///< kRtGeometry* bits.
    uint32_t indexCount;  ///< The submesh's index count (3 per triangle); shaders clamp primitives to it.
    glm::vec4 albedo;     ///< kRtGeometryConstant: rgb = linear albedo; otherwise unused
};
static_assert(sizeof(GpuRtGeometry) == 48);

/// One instance group as rt_instances.comp sees it (which BLAS each LOD uses). 112 bytes.
struct GpuRtGroup {
    glm::vec4 localSphere;    ///< bounding sphere of LOD 0 in mesh space (xyz centre, w radius)
    glm::vec4 lodDistances;   ///< LOD thresholds, same metric as GpuInstanceGroup
    glm::uvec4 blasLo;        ///< per LOD: BLAS device address low bits (0 with blasHi 0 = no BLAS: skip that LOD)
    glm::uvec4 blasHi;        ///< per LOD: high bits
    glm::uvec4 geometry;      ///< per LOD: first GpuRtGeometry record
    uint32_t firstInstance;   ///< into the instance buffer
    uint32_t count;           ///< instances in the group
    uint32_t lodCount;        ///< LODs (1..4)
    uint32_t flags;           ///< bit 1: screen-size LOD metric; bits 8-15: TLAS instance mask
    float maxDistance;        ///< instances further from the camera are left out
    uint32_t lodBias;         ///< LODs coarser than the camera would use
    uint32_t instanceFlags;   ///< 8 bits per LOD: the VkGeometryInstanceFlagsKHR of its TLAS instances
    uint32_t pad0;            ///< (Padding.)
};
static_assert(sizeof(GpuRtGroup) == 112);

} // namespace ve
