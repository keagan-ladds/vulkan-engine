#pragma once

// =============================================================================
// GPU-driven instancing.
//
// An InstanceGroup draws many copies of one mesh (with optional LODs) with
// per-instance transforms, without GameObjects and without per-object CPU
// work. Every frame a compute shader culls each instance against the camera
// and every directional shadow cascade, picks its LOD, and writes indirect
// draw commands; each pass then issues one draw per (LOD, submesh) batch.
//
//   ve::InstanceGroupDesc desc;
//   desc.lods = {{acaciaMesh, {barkAndLeaves}, 120.0f},     // LOD 0 up to 120 m
//                {acaciaLowMesh, {barkAndLeaves}}};          // LOD 1 beyond
//   desc.cullDistance = 1500.0f;
//   auto trees = renderer.createInstanceGroup(desc, /*capacity*/ 20000);
//   auto h = trees->add(transformMatrix, glm::vec4(tint, 1.0f));   // w > 0: tint vertex colour
//   trees->remove(h);                                              // e.g. tree chopped down
//
// Materials work unchanged as long as their vertex shader uses
// veModelMatrix() (all engine shaders do). Transparent materials are not
// supported in instance groups (they'd need per-instance sorting).
// =============================================================================

#include "ve/gfx/Resources.hpp"
#include "ve/render/Geometry.hpp"
#include "ve/render/GpuTypes.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/PipelineHandle.hpp"

#include <array>
#include <atomic>
#include <cfloat>
#include <memory>
#include <string>
#include <vector>

namespace ve {

class Renderer;
class Mesh;
class RenderContext;
struct FrameData;
struct CameraData;
struct DrawState;
class InstanceSystem;

/// One level of detail. Selection is by screen size if the group's first LOD
/// sets screenSize > 0, otherwise by distance.
struct InstanceLod {
    std::shared_ptr<Mesh> mesh;  ///< The LOD's mesh.
    std::vector<std::shared_ptr<Material>> materials; ///< per submesh material slot (like MeshRenderer)
    /// Screen-size mode: this LOD is used while the instance's bounding radius
    /// covers at least this fraction of half the screen height (0.1 ~ 10%).
    /// The last LOD's value is ignored.
    float screenSize = 0.0f;
    /// Distance mode: camera distance up to which this LOD is used.
    float maxDistance = FLT_MAX;
};

/// The coarser levels of one mesh, for static MeshRenderers
/// (MeshRenderer::lods): models placed in a scene get one per node that has
/// `<name>_LOD1`, `_LOD2`... siblings in its glTF file (Model::nodeRoles).
/// Selection is by screen size: how much of half the screen height the
/// mesh's bounding radius covers (0.1 ~ 10%).
struct MeshLodChain {
    /// The levels after the renderer's own mesh, nearest first (at most 3).
    /// Each one's `screenSize` is the size below which the *next* level takes
    /// over (the last one's is ignored); `maxDistance` isn't read.
    std::vector<InstanceLod> coarser;
    /// The renderer's own mesh is drawn while it is at least this big on
    /// screen (> 0); below it, `coarser[0]` is.
    float screenSize = 0.2f;
};

/// How an instance group looks and is culled (Renderer::createInstanceGroup).
struct InstanceGroupDesc {
    std::string name = "instances";  ///< Shown in stats and debug UI.
    std::vector<InstanceLod> lods; ///< 1..4, nearest first
    bool castShadows = true;       ///< directional cascades (point-light shadows skip instances)
    float cullDistance = FLT_MAX;  ///< not drawn beyond this camera distance
    float shadowDistance = FLT_MAX; ///< no shadow casting beyond this camera distance (small props: keep it short)
    /// The instances move from frame to frame (animals, debris): the group also
    /// keeps where each one was last frame, so temporal antialiasing and motion
    /// blur follow it instead of smearing it. Takes twice the room in the
    /// instance buffer, and uploads the whole group on every frame it changes in.
    bool moving = false;
};

/// Thousands of copies of one mesh (with LODs), culled and drawn on the GPU:
/// trees, rocks, grass clumps. Add instances by transform; each gets a handle.
class InstanceGroup {
public:
    /// Identifies an instance in its group (stable until removed).
    using Handle = uint32_t;
    /// An invalid handle.
    static constexpr Handle kInvalid = 0xFFFFFFFFu;

    ~InstanceGroup();
    InstanceGroup(const InstanceGroup&) = delete;
    InstanceGroup& operator=(const InstanceGroup&) = delete;

    /// Adds an instance; throws if the group is full (see capacity()).
    Handle add(const glm::mat4& transform, const glm::vec4& custom = glm::vec4(0.0f));
    /// Moves an instance (InstanceGroupDesc::moving: seen as motion since the last frame).
    void set(Handle h, const glm::mat4& transform);
    /// Puts an instance somewhere else at once: a moving group's instance then
    /// has no motion this frame (a respawned animal doesn't streak across the picture).
    void jump(Handle h, const glm::mat4& transform);
    /// Sets an instance's custom vec4 (shaders read it: tint, wind phase...).
    void setCustom(Handle h, const glm::vec4& custom);
    /// Removes an instance (its handle becomes free).
    void remove(Handle h);
    /// Removes every instance.
    void clear();
    /// An instance's transform.
    glm::mat4 transform(Handle h) const;

    /// Number of instances.
    uint32_t count() const { return static_cast<uint32_t>(m_data.size()); }
    /// Maximum number of instances (fixed when the group was created).
    uint32_t capacity() const { return m_capacity; }
    /// Hidden groups keep their instances but cull and draw nothing.
    void setHidden(bool hidden) { m_hidden = hidden; }
    /// Whether the group is hidden.
    bool hidden() const { return m_hidden; }
    /// The description it was created with.
    const InstanceGroupDesc& desc() const { return m_desc; }
    /// Where its instances are, if the owner keeps track (world AABB): views
    /// that can't see that box skip the group's draws on the CPU, and the
    /// opaque pass draws nearer groups first. Without bounds the group may be
    /// anywhere (foliage streaming over the whole world).
    void setBounds(const AABB& bounds)
    {
        m_bounds = bounds;
        m_hasBounds = true;
    }
    /// Back to "anywhere".
    void clearBounds() { m_hasBounds = false; }
    /// Whether setBounds() was given.
    bool hasBounds() const { return m_hasBounds; }
    /// The box from setBounds().
    const AABB& bounds() const { return m_bounds; }

private:
    friend class InstanceSystem;
    friend class RayTracingSystem; // reads the instance range and bounds
    InstanceGroup(InstanceSystem& system, InstanceGroupDesc desc, uint32_t capacity, uint32_t firstInstance);
    void markDirty(uint32_t slot);

    InstanceSystem* m_system;
    InstanceGroupDesc m_desc;
    uint32_t m_capacity;
    uint32_t m_firstInstance; ///< offset in the global instance buffer
    std::vector<GpuInstance> m_data;          ///< CPU mirror, [0, count)
    std::vector<uint32_t> m_handleToSlot;     ///< handle -> slot (kInvalid if free)
    std::vector<Handle> m_slotToHandle;
    std::vector<Handle> m_freeHandles;
    uint32_t m_dirtyBegin = 0, m_dirtyEnd = 0; ///< slots to upload
    /// Moving groups: the instances as last uploaded (same slots as m_data). On
    /// the GPU they follow the current ones, m_capacity further on.
    std::vector<GpuInstance> m_previous;
    bool m_settling = false; ///< moved last frame: the previous copy must catch up once more
    uint32_t roomTaken() const { return m_desc.moving ? m_capacity * 2 : m_capacity; } ///< in the instance buffer
    glm::vec4 m_localSphere{0.0f};
    bool m_inRayTracing = false; ///< in this frame's TLAS (a BLAS of one of its LODs is built; RayTracingSystem)
    AABB m_bounds;
    bool m_hasBounds = false;
    bool m_hidden = false;
    uint32_t drawnCount() const { return m_hidden ? 0u : count(); } ///< what the GPU culls
};

/// Instancing counters (F1 overlay, benchmarks).
struct InstanceStats {
    uint32_t groups = 0;  ///< Instance groups.
    uint32_t instances = 0;  ///< Instances in all groups.
    uint32_t batches = 0;  ///< (group, LOD, submesh) batches: one indirect draw each per view.
    uint32_t visibleCamera = 0; ///< instances drawn for the camera (all batches), from the GPU, 1-2 frames old
    uint32_t visibleShadow = 0; ///< instance draws in shadow cascades
    uint32_t visibleLod[4] = {}; ///< camera instance draws per LOD level (crossfading instances count twice)
    uint64_t trianglesLod[4] = {}; ///< triangles of the camera's instance draws per LOD level (each pass over them draws them again)
    uint64_t trianglesShadow = 0;  ///< triangles of the instance draws in shadow cascades
    uint32_t drawCalls = 0;     ///< indirect draws issued last frame
};

/// Engine-internal manager (owned by the Renderer).
class InstanceSystem {
public:
    /// Cull views: the camera + every possible directional shadow cascade, so
    /// shadowed lights added at runtime (applySettings) still get instances.
    static constexpr uint32_t kMaxViews = 3 + kMaxDirectionalLights * kMaxCascades; // camera, cascades, sky visibility, probe capture

    /// Allocates the instance buffers (sizes fixed for the run).
    void init(Renderer& renderer, uint32_t maxInstances, uint32_t maxVisiblePerView);
    /// Frees the GPU buffers.
    void shutdown();

    /// A new group with room for `capacity` instances (Renderer::createInstanceGroup;
    /// 0 = a group that takes no room and never holds anything).
    std::shared_ptr<InstanceGroup> createGroup(InstanceGroupDesc desc, uint32_t capacity);

    /// Per frame (Renderer): build GPU data for this frame slot, assign cull views.
    void prepare(uint32_t slot, FrameData& frame);
    /// An indirect draw whose instances a compute shader of the caller's picks
    /// (GrassPass): for this frame, from RenderPass::prepare. The shader counts
    /// into command `index` (binding 7, instanceCount starts at 0) and writes its
    /// entries, `wordsPerEntry` words each, to the visible list (binding 6) from
    /// entry firstInstance on.
    /// @param indexCount indices of the mesh drawn (from its first)
    /// @param maxInstances the most the shader can write
    /// @return the command's index (consecutive calls: consecutive), kInvalidIndex if there is no room
    uint32_t addDraw(uint32_t indexCount, uint32_t maxInstances, uint32_t wordsPerEntry);
    /// Dispatches `groups` workgroups of `pipeline` with `push` (at most
    /// kPushConstantBytes) along with this frame's instance culling.
    void addCull(VkPipeline pipeline, const void* push, uint32_t pushBytes, uint32_t groups);
    /// At least this many words of the visible list will be asked for by addDraw
    /// at some point: makes the room at once instead of growing (a GPU wait) as the view turns.
    void expectWords(uint32_t words) { m_expectedWords += words; }
    /// Per frame (Renderer), after the passes' prepare: makes room for what addDraw asked for.
    void finishPrepare();
    /// Draws command `index` of addDraw (pipeline, mesh and push constants bound).
    void drawAdded(VkCommandBuffer cmd, uint32_t index);
    /// In InstanceCullPass: upload changes, reset commands, cull.
    void recordCulling(VkCommandBuffer cmd, uint32_t slot);
    /// Occlusion: last frame's depth pyramid (HiZPass) for this frame's camera
    /// cull; `levels` = bindless indices, empty = no occlusion culling.
    void setOcclusion(const std::array<uint32_t, kHiZLevels>* levels) { m_hiz = levels ? *levels : std::array<uint32_t, kHiZLevels>{}; m_hizValid = levels != nullptr; }
    /// In draw passes: one indirect draw per batch for `cullView`.
    void draw(RenderContext& ctx, uint32_t cullView, PassKind kind, uint32_t shadowViewIndex);
    /// The same, continuing `state` (a worker thread's: DrawState::worker).
    void draw(RenderContext& ctx, uint32_t cullView, PassKind kind, uint32_t shadowViewIndex, DrawState& state);
    /// Draws the forward (camera) batches whose material passes `include`
    /// with `pipeline` instead of the material's own (it must use the default
    /// push constants and vertex layout): extra passes over some instances,
    /// e.g. the motion vectors of wind sway. DrawPush::viewIndex tells the
    /// shader how far after an instance its previous one is (0: the group doesn't move).
    /// @param cullView the view whose GPU culling results to draw (0 = camera)
    /// @param include which batches: their material, and whether the group moves (InstanceGroupDesc::moving)
    void drawWith(RenderContext& ctx, uint32_t cullView, VkPipeline pipeline, bool (*include)(const Material&, bool moving));
    /// One forward (camera) batch, for ordering it among other draws.
    struct ForwardBatch {
        uint32_t batch;        ///< for drawBatch()
        const Material* material; ///< what it is drawn with
        const Shader* shader;  ///< its material's shader (pipeline grouping)
        int queue;             ///< its shader's RenderQueue
        float distance;        ///< camera to the group's bounds (FLT_MAX: no bounds)
    };
    /// The camera's forward batches that can draw something this frame (not
    /// empty, bounds in view, pipeline ready), appended to `out`.
    void forwardBatches(const CameraData& camera, std::vector<ForwardBatch>& out) const;
    /// Draws one batch for `cullView` (state: what's bound, shared with other draws).
    void drawBatch(RenderContext& ctx, uint32_t cullView, PassKind kind, uint32_t shadowViewIndex, uint32_t batch, DrawState& state);
    /// After the frame: copy draw counts for stats; read them back when the slot comes around again.
    void recordReadback(VkCommandBuffer cmd, uint32_t slot);
    /// Reads back the draw counts recorded for `slot` (stats).
    void collectStats(uint32_t slot);

    /// Counters of the last frames.
    const InstanceStats& stats() const { return m_stats; }
    /// The biggest group createGroup can make now (instances: the largest
    /// free run in the instance buffer, RendererSettings::maxInstances in all).
    uint32_t largestFreeRun() const;
    /// Requests the pipelines its batches need for `kind` (main thread, before
    /// recording batches on workers: they only look pipelines up).
    void requestPipelines(PassKind kind);
    /// Whether every batch `draw` would draw for `kind` has its pipeline (requests the missing ones).
    bool pipelinesReady(PassKind kind);
    /// Ray-traced directional shadows this frame: the cascades then skip
    /// batches of groups that rays see (RayTracingSystem traces them instead).
    void setRayTracedShadows(bool on) { m_rayTracedShadows = on; }
    /// Whether there are no groups.
    bool empty() const { return m_groups.empty(); }

    /// Descriptor bindings for the global set.
    VkBuffer instanceBuffer() const { return m_instances.handle; }
    /// Visible instance indices written by culling.
    VkBuffer visibleBuffer() const { return m_visible.handle; }
    /// Indirect draw commands written by culling.
    VkBuffer commandBuffer() const { return m_commands.handle; }
    /// Per-frame group data.
    VkBuffer groupBuffer(uint32_t slot) const { return m_slots[slot].groups.handle; }
    /// Per-frame cull views.
    VkBuffer viewBuffer(uint32_t slot) const { return m_slots[slot].views.handle; }

    /// InstanceGroup callbacks.
    void release(InstanceGroup* group);

private:
    friend class RayTracingSystem; // walks the groups
    struct Batch {
        InstanceGroup* group;
        uint32_t lod;
        const Mesh* mesh;
        uint32_t firstIndex, indexCount;
        Material* material;
        uint32_t visibleOffset; ///< within a view's region of the visible buffer
        bool rayTraced = false; ///< its group can be ray traced (a traceable LOD); whether it is this frame: group->m_inRayTracing
    };
    struct Slot {
        Buffer groups;   ///< GpuInstanceGroup[]
        Buffer views;    ///< GpuCullView[]
        Buffer commands; ///< DrawIndexedIndirect template (instanceCount = 0)
        Buffer staging;  ///< instance uploads
        Buffer readback; ///< command copies for stats
        /// One staging -> instance buffer copy.
        struct Copy {
            VkDeviceSize src;    ///< Offset in the staging buffer.
            VkDeviceSize dst;    ///< Offset in the instance buffer.
            VkDeviceSize size;   ///< Bytes.
        };
        std::vector<Copy> uploads;
        uint32_t batchCount = 0, viewCount = 0;
        std::vector<uint8_t> batchLods; ///< LOD level of each batch (stats)
        bool hasReadback = false;
    };
    struct Range {
        uint32_t first, count;
    };

    void rebuildLayout();
    void ensureVisibleCapacity(uint32_t entries);
    uint32_t allocateRange(uint32_t count);
    void freeRange(Range range); ///< back into the sorted free list, merged with its neighbours

    Renderer* m_renderer = nullptr;
    uint32_t m_maxInstances = 0, m_maxVisiblePerView = 0;
    static constexpr uint32_t kMaxGroups = 4096;  // (static batches are split by region: many small groups)
    static constexpr uint32_t kMaxBatches = 8192;
    Buffer m_instances; ///< GpuInstance[maxInstances], device local
    Buffer m_visible;   ///< uint[m_visibleCapacity]: active views x m_visiblePerView, grown on demand
    Buffer m_commands;  ///< DrawIndexedIndirect[kMaxViews * kMaxBatches]
    uint32_t m_visibleCapacity = 0;
    Slot m_slots[2];
    std::vector<InstanceGroup*> m_groups;
    std::vector<Batch> m_batches;
    /// Batches each kind of pass draws (opaque/cutout for the camera, casters
    /// for shadows), sorted by pipeline then mesh to minimise binds.
    std::vector<uint32_t> m_forwardBatches, m_shadowBatches;
    std::vector<Range> m_freeRanges; ///< sorted by first, never two adjacent
    uint32_t m_visiblePerView = 0;
    uint32_t m_activeViews = 1;
    std::array<Frustum, kMaxViews> m_viewFrustums{}; ///< CPU copies of the cull views (whole groups skipped)
    std::atomic<uint32_t> m_drawsThisFrame{0}; ///< (draws may be recorded on several threads)
    /// A caller's culling dispatch (addCull).
    struct Cull {
        VkPipeline pipeline;
        std::array<uint8_t, kPushConstantBytes> push;
        uint32_t pushBytes, groups;
    };
    std::vector<Cull> m_culls;       ///< this frame's
    uint32_t m_slot = 0;             ///< the frame slot prepare() was last called for
    uint32_t m_addedDraws = 0;       ///< this frame's, after the batches' commands
    uint32_t m_addedWords = 0;       ///< of the visible list, after the views' regions
    uint32_t m_expectedWords = 0;    ///< see expectWords()
    std::vector<VkBufferCopy> m_copyRegions; ///< recordCulling scratch (reused every frame)
    float m_lodScale = 1.0f;
    std::array<uint32_t, kHiZLevels> m_hiz{};
    bool m_hizValid = false;
    bool m_rayTracedShadows = false;
    bool m_layoutDirty = true;
    PipelineHandle m_cullPipeline;
    InstanceStats m_stats;
};

} // namespace ve
