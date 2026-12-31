#pragma once

// =============================================================================
// RayTracingSystem - the scene as acceleration structures, for hardware ray
// tracing with ray queries (part of Renderer; only when the GPU supports it,
// DeviceFeatures::rayTracing).
//
// Ray tracing works alongside the rasteriser: the frame is still rasterised,
// and shaders trace rays where that's better than a screen-space or
// shadow-map approximation:
//   - directional shadows (ve_lighting.glsl in a shader's `.rt` variant),
//   - reflections and diffuse GI + AO (vfx::ScreenSpaceReflectionsPass /
//     ScreenSpaceGIPass trace rays instead of marching the depth buffer).
// Every effect falls back to its rasterised version on other GPUs.
//
// What goes in, rebuilt every frame (RayTracingPass, first thing after skinning
// and instance culling):
//   - Bottom level (BLAS): one per Mesh (each submesh a geometry), built the
//     first time the mesh is seen, under a per-frame triangle budget, then
//     compacted. Freed when the mesh is, or after it went unused for a while
//     (terrain nodes come and go). Skinned meshes (DrawItem::deforming) get
//     one per frame in flight, refitted every frame after skinning.
//     Cutout submeshes of static meshes get opacity micromaps where the GPU has
//     them (RendererSettings::rayTracingMicromaps; rt_micromap.comp): the
//     hardware passes holes and stops at solid leaf without a shader.
//   - Top level (TLAS), one per frame in flight:
//       * instance groups (trees, rocks, static batches): a compute shader
//         (rt_instances.comp) turns every instance in the GPU instance buffer
//         into a TLAS instance, with its own LOD (rayTracingLodBias coarser
//         than the camera's, skipping LODs that can't be traced: impostors)
//         and a distance limit (rayTracingDistance);
//       * every other MeshRenderer (DrawItem; terrain nodes included),
//         written by the CPU.
//   - GpuRtGeometry records (set 0, binding 16): per submesh, the addresses
//     of its vertices and indices and its material, for hit shading and
//     alpha testing. A TLAS instance's custom index is its first record.
//
// Materials say how they look to rays with ShaderDesc::rayTracing
// (RayTracedSurface): the StandardMaterial layout, a constant albedo, the terrain's layers, or left out.
// =============================================================================

#include "ve/gfx/Resources.hpp"
#include "ve/render/GpuTypes.hpp"
#include "ve/render/PipelineHandle.hpp"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ve {

class Renderer;
class Mesh;
class Material;
struct FrameData;

/// Ray tracing counters (F1 overlay, tests, benchmarks).
struct RayTracingStats {
    uint32_t blasCount = 0;        ///< Bottom-level structures alive (static meshes).
    uint32_t blasPending = 0;      ///< Meshes waiting for their BLAS (over the per-frame budget).
    uint32_t blasBuilt = 0;        ///< BLASes built last frame.
    uint32_t blasCompacted = 0;    ///< BLASes compacted so far.
    uint32_t blasEvicted = 0;      ///< BLASes freed because their mesh went unused.
    uint32_t dynamicBlas = 0;      ///< Skinned meshes refitted last frame.
    uint64_t blasBytes = 0;        ///< Memory of every BLAS (bytes).
    uint64_t tlasBytes = 0;        ///< Memory of the TLASes, instance and scratch buffers (bytes).
    uint32_t meshInstances = 0;    ///< TLAS instances from MeshRenderers last frame.
    uint32_t groupInstanceSlots = 0; ///< TLAS slots reserved for instance groups last frame (inactive ones included).
    uint32_t geometryRecords = 0;  ///< GpuRtGeometry records last frame.
    uint64_t trianglesBuilt = 0;   ///< Triangles of the BLASes built last frame.
    uint32_t micromapMeshes = 0;   ///< Static meshes whose cutout parts have opacity micromaps.
    uint64_t micromapBytes = 0;    ///< Memory of those micromaps (bytes).
};

/// The scene's acceleration structures (see the top of this file). Engine
/// internal: Renderer::rayTracing().
class RayTracingSystem {
public:
    /// Creates the per-frame buffers and an empty TLAS per frame slot (no-op
    /// without ray tracing support).
    void init(Renderer& renderer);
    /// Destroys every acceleration structure (GPU idle).
    void shutdown();

    /// Whether the GPU can ray trace (DeviceFeatures::rayTracing).
    bool supported() const { return m_supported; }
    /// Whether ray tracing is on this frame (supported and RendererSettings::rayTracing).
    bool active() const { return m_active; }

    /// Per frame (Renderer, after instance preparation): collects this
    /// frame's instances and geometry records, decides which BLASes to build,
    /// fills frame.globals.rayTracing.
    /// @param willRecord whether record() runs this frame (RayTracingPass
    ///   enabled); if not, ray tracing is off for the frame.
    void prepare(FrameData& frame, uint32_t slot, bool willRecord);
    /// Records BLAS builds / refits / compactions, the instance-group TLAS
    /// instances and the TLAS build for `slot` (RayTracingPass).
    void record(VkCommandBuffer cmd, uint32_t slot);
    /// Writes set 0 bindings 15 (TLAS) and 16 (geometry records) of a frame
    /// slot's descriptor set (Renderer; again whenever they're reallocated).
    void writeDescriptors(VkDescriptorSet set, uint32_t slot);

    /// Whether a slot's TLAS or record buffer was reallocated since its
    /// descriptors were last written (Renderer: then call writeDescriptors).
    bool needsDescriptorWrite(uint32_t slot) const { return m_supported && m_slots[slot].descriptorsDirty; }
    /// Whether rays see `mesh` this frame (its BLAS is built, or it's skinned:
    /// `deforming`). Shadow cascades keep what they don't.
    bool traces(const Mesh* mesh, bool deforming) const;
    /// Mesh destructor: drops its BLASes.
    void forgetMesh(const Mesh* mesh);
    /// Counters of the last frame.
    const RayTracingStats& stats() const { return m_stats; }

private:
    struct AccelStruct {
        VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
        Buffer buffer;
        VkDeviceAddress address = 0;
        VkDeviceSize size = 0;
    };
    /// What a cutout submesh's opacity micromap depends on: only a material that gives the same can use it.
    struct Cutout {
        uint32_t submesh = 0;
        uint32_t texture = 0;               ///< albedo, bindless (kInvalidIndex = none)
        VkImageView image = VK_NULL_HANDLE; ///< its image (another one after a reload)
        float cutoff = 0.0f, baseAlpha = 1.0f;
        glm::vec2 uvScale{1.0f};
        bool translucent = false;           ///< lets light through: its solid parts stay the shader's to decide
        bool operator==(const Cutout&) const = default;
    };
    /// How a mesh's materials look to rays, for its BLAS and TLAS instances.
    struct Look {
        uint64_t opaque = 0;          ///< bit i: submesh i stops rays without asking a shader
        std::vector<Cutout> cutouts;  ///< alpha-tested submeshes, by index
    };
    struct Micromap {
        VkMicromapEXT handle = VK_NULL_HANDLE;
        Buffer buffer;
        uint32_t submesh = 0;
        uint32_t level = 0;           ///< subdivision level (4^level parts per triangle)
        uint32_t triangles = 0;
    };
    /// One static mesh's BLAS.
    struct Blas {
        AccelStruct as;
        bool built = false;          ///< usable (its build was recorded)
        bool compacted = false;
        int32_t querySlot = -1;      ///< frame slot whose query pool holds its compacted size
        uint32_t queryIndex = 0;
        uint64_t lastUsed = 0;       ///< frame number
        uint64_t builtFrame = 0;     ///< frame whose record() built it
        uint32_t triangles = 0;
        VkDeviceAddress vertices = 0, indices = 0; ///< geometry addresses (records)
        Look look;                   ///< the materials it was first seen with, and is built for
        std::vector<Micromap> micromaps; ///< of look.cutouts (they live as long as the BLAS)
    };
    /// A skinned mesh's BLAS, one per frame slot (refitted every frame).
    struct DynamicBlas {
        std::array<AccelStruct, 2> as{};
        std::array<bool, 2> built{};
        uint64_t lastUsed = 0;
        VkDeviceAddress vertices = 0, indices = 0;
    };
    struct Slot {
        AccelStruct tlas;
        uint32_t tlasCapacity = 0;    ///< instances
        Buffer instances;             ///< VkAccelerationStructureInstanceKHR[tlasCapacity], GPU
        Buffer cpuInstances;          ///< mapped: the CPU-written instances, copied after the group region
        uint32_t cpuCapacity = 0;
        Buffer records;               ///< mapped: GpuRtGeometry[]
        uint32_t recordCapacity = 0;
        Buffer groups;                ///< mapped: GpuRtGroup[] + chunk list (uvec2 per 64 instances)
        VkDeviceSize groupBytes = 0;
        Buffer scratch;               ///< TLAS build scratch
        Buffer blasScratch;           ///< BLAS builds / refits scratch
        VkQueryPool queries = VK_NULL_HANDLE; ///< compacted sizes of the BLASes built in this slot
        std::vector<const Mesh*> queried;     ///< which mesh each query belongs to
        bool descriptorsDirty = true;
        bool tlasBuilt = false;       ///< has been built at least once (valid to bind)
        // This frame's work, from prepare() to record():
        uint32_t groupSlots = 0, cpuCount = 0, chunkCount = 0, groupCount = 0;
        bool run = false;
    };
    /// A BLAS build or refit queued for record().
    struct BuildJob {
        const Mesh* mesh;
        bool dynamic;
        bool update;   ///< refit (dynamic BLAS built before)
    };

    AccelStruct createAccel(VkAccelerationStructureTypeKHR type, VkDeviceSize size, const char* name);
    void destroyAccel(AccelStruct& as); ///< deferred
    Buffer createScratch(VkDeviceSize size, const char* name); ///< over-allocated for alignment
    VkDeviceAddress alignedAddress(const Buffer& b) const;
    void ensureSlotCapacity(Slot& s, uint32_t instances, uint32_t cpuInstances, uint32_t records, VkDeviceSize groupBytes);
    /// How one submesh's record looks for `material`.
    GpuRtGeometry makeRecord(const Blas& blas, uint32_t submesh, const Mesh& mesh, const Material* material) const;
    /// Adds submesh `submesh`, drawn with `material` (null: the fallback), to `look`.
    void addToLook(Look& look, uint32_t submesh, const Material* material) const;
    /// The BLAS of `mesh` if built (queues it otherwise); null while pending.
    /// @param look what the BLAS is built for if this is its first use.
    const Blas* useBlas(const Mesh* mesh, const Look& look);
    /// Flags of a TLAS instance of `blas` whose materials look like `look`: where they differ from those the
    /// BLAS was built for, the shader is asked instead.
    VkGeometryInstanceFlagsKHR instanceFlags(const Blas& blas, const Look& look, size_t submeshes) const;
    /// Records the opacity micromaps of the static BLASes this frame builds.
    void buildMicromaps(VkCommandBuffer cmd);
    void destroyMicromaps(Blas& blas); ///< deferred
    void readCompactedSizes(uint32_t slot);
    void evictUnused();
    void buildEmptyTlas(Slot& s);
    /// Byte offset in the slot's groups buffer of the instance shader's
    /// counter (written group instances), after the groups and chunks.
    static VkDeviceSize counterOffset(const Slot& s);

    Renderer* m_renderer = nullptr;
    bool m_supported = false;
    bool m_active = false;
    uint32_t m_scratchAlign = 256;
    std::unordered_map<const Mesh*, Blas> m_blas;
    std::unordered_map<const Mesh*, DynamicBlas> m_dynamic;
    std::vector<const Mesh*> m_buildQueue;   ///< static meshes waiting for a BLAS (FIFO)
    std::vector<BuildJob> m_jobs;            ///< this frame's builds / refits
    std::vector<std::pair<const Mesh*, AccelStruct>> m_compactions; ///< this frame: copy into the new (smaller) structure
    std::array<Slot, 2> m_slots{};
    PipelineHandle m_instancePipeline;
    PipelineHandle m_micromapPipeline;
    // Per-frame scratch (reused).
    std::vector<GpuRtGeometry> m_records;
    std::vector<VkAccelerationStructureInstanceKHR> m_cpuInstances;
    std::vector<GpuRtGroup> m_groups;
    std::vector<glm::uvec2> m_chunks;
    Look m_look;
    uint64_t m_frame = 0;
    RayTracingStats m_stats;
};

} // namespace ve
