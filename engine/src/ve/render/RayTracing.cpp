#include "ve/render/RayTracing.hpp"

#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/render/FrameData.hpp"
#include "ve/render/Instancing.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace ve {

namespace {

constexpr uint32_t kMaxQueriesPerFrame = 512;   ///< BLAS compactions started per frame at most
constexpr uint64_t kEvictAfterFrames = 600;     ///< unused BLASes are freed after this many frames
constexpr uint32_t kMaskShadow = 1u, kMaskVisible = 2u; ///< ve_raytracing.glsl VE_RT_MASK_*

struct InstancePush {
    glm::uvec2 groups;
    glm::uvec2 chunks;
    glm::uvec2 out;
    float lodScale;
    float lodBias;
    glm::vec4 camera;
    glm::uvec2 counter; ///< address of the uint the shader counts written instances with
    uint32_t outBase;   ///< first TLAS instance for groups (after the mesh instances)
    uint32_t pad = 0;
};
static_assert(sizeof(InstancePush) == 64);

// rt_micromap.comp
struct MicromapPush {
    glm::uvec2 vertices;
    glm::uvec2 indices;
    glm::uvec2 out;
    glm::vec2 uvScale;
    uint32_t firstIndex;
    uint32_t words;
    uint32_t level;
    uint32_t texture;
    float cutoff;
    float baseAlpha;
    uint32_t solid;
    uint32_t pad = 0;
};
static_assert(sizeof(MicromapPush) == 64);

constexpr uint32_t kMaxMicroTriangles = 1u << 20; ///< per submesh: finer splitting is given up beyond this
constexpr uint32_t kMinMicromapLevel = 2, kMaxMicromapLevel = 5;

glm::uvec2 split(VkDeviceAddress a) { return {uint32_t(a & 0xFFFFFFFFu), uint32_t(a >> 32)}; }

VkTransformMatrixKHR toTransform(const glm::mat4& m)
{
    VkTransformMatrixKHR t{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) t.matrix[r][c] = m[c][r];
    return t;
}

// The triangles geometry of one submesh.
VkAccelerationStructureGeometryKHR triangleGeometry(VkDeviceAddress vertices, VkDeviceAddress indices, uint32_t vertexCount, bool opaque)
{
    VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    // OPAQUE where the submesh's material is solid: a tree's trunk stops a ray in hardware, only its leaves are
    // asked about. (Instances with other materials override it: RayTracingSystem::instanceFlags.)
    // One candidate per triangle and ray: what a leaf lets through is multiplied
    // up along a shadow ray, and must not count twice.
    g.flags = opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
    auto& t = g.geometry.triangles;
    t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    t.vertexData.deviceAddress = vertices;
    t.vertexStride = sizeof(Vertex);
    t.maxVertex = vertexCount > 0 ? vertexCount - 1 : 0;
    t.indexType = VK_INDEX_TYPE_UINT32;
    t.indexData.deviceAddress = indices;
    return g;
}

} // namespace

// -----------------------------------------------------------------------------
// Setup
// -----------------------------------------------------------------------------

void RayTracingSystem::init(Renderer& renderer)
{
    m_renderer = &renderer;
    m_supported = renderer.device().features().rayTracing;
    if (!m_supported) return;
    m_scratchAlign = std::max(renderer.device().features().asScratchAlignment, 1u);
    m_instancePipeline = renderer.createComputePipeline("rt_instances.comp");
    if (renderer.device().features().opacityMicromaps) m_micromapPipeline = renderer.createComputePipeline("rt_micromap.comp");
    VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    q.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    q.queryCount = kMaxQueriesPerFrame;
    for (Slot& s : m_slots) {
        VK_CHECK(vkCreateQueryPool(renderer.device().handle(), &q, nullptr, &s.queries));
        ensureSlotCapacity(s, 1024, 256, 4096, 64 * 1024);
        buildEmptyTlas(s);
    }
}

void RayTracingSystem::shutdown()
{
    if (!m_renderer || !m_supported) return;
    Device& d = m_renderer->device();
    m_renderer->destroyPipeline(m_instancePipeline);
    m_renderer->destroyPipeline(m_micromapPipeline);
    auto destroyNow = [&](AccelStruct& as) {
        if (as.handle) d.rt().destroyAccelerationStructure(d.handle(), as.handle, nullptr);
        if (as.buffer.handle) d.destroyBuffer(as.buffer);
        as = {};
    };
    for (auto& [mesh, b] : m_blas) {
        destroyNow(b.as);
        for (Micromap& m : b.micromaps) {
            d.rt().destroyMicromap(d.handle(), m.handle, nullptr);
            d.destroyBuffer(m.buffer);
        }
    }
    for (auto& [mesh, b] : m_dynamic)
        for (AccelStruct& as : b.as) destroyNow(as);
    for (auto& [mesh, as] : m_compactions) destroyNow(as);
    m_blas.clear();
    m_dynamic.clear();
    m_compactions.clear();
    m_buildQueue.clear();
    for (Slot& s : m_slots) {
        destroyNow(s.tlas);
        for (Buffer* b : {&s.instances, &s.cpuInstances, &s.records, &s.groups, &s.scratch, &s.blasScratch})
            if (b->handle) d.destroyBuffer(*b);
        if (s.queries) vkDestroyQueryPool(d.handle(), s.queries, nullptr);
        s = Slot{};
    }
    m_supported = m_active = false;
}

RayTracingSystem::AccelStruct RayTracingSystem::createAccel(VkAccelerationStructureTypeKHR type, VkDeviceSize size,
                                                           const char* name)
{
    Device& d = m_renderer->device();
    AccelStruct as;
    as.size = size;
    as.buffer = d.createBuffer(size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                               MemoryUsage::GpuOnly, name);
    VkAccelerationStructureCreateInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    info.buffer = as.buffer.handle;
    info.size = size;
    info.type = type;
    VK_CHECK(d.rt().createAccelerationStructure(d.handle(), &info, nullptr, &as.handle));
    VkAccelerationStructureDeviceAddressInfoKHR addr{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addr.accelerationStructure = as.handle;
    as.address = d.rt().getDeviceAddress(d.handle(), &addr);
    return as;
}

void RayTracingSystem::destroyAccel(AccelStruct& as)
{
    if (!as.handle) return;
    Device* d = &m_renderer->device();
    // The GPU may still trace it (frames in flight): destroy later.
    d->deferDestroy([d, handle = as.handle, buffer = as.buffer]() mutable {
        d->rt().destroyAccelerationStructure(d->handle(), handle, nullptr);
        d->destroyBuffer(buffer);
    });
    as = {};
}

Buffer RayTracingSystem::createScratch(VkDeviceSize size, const char* name)
{
    return m_renderer->device().createBuffer(size + m_scratchAlign,
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             MemoryUsage::GpuOnly, name);
}

VkDeviceAddress RayTracingSystem::alignedAddress(const Buffer& b) const
{
    const VkDeviceAddress a = m_renderer->device().bufferAddress(b.handle);
    return (a + m_scratchAlign - 1) / m_scratchAlign * m_scratchAlign;
}

// Grows a slot's buffers (never shrinks them); a new TLAS means new descriptors.
void RayTracingSystem::ensureSlotCapacity(Slot& s, uint32_t instances, uint32_t cpuInstances, uint32_t records,
                                          VkDeviceSize groupBytes)
{
    Device& d = m_renderer->device();
    auto grow = [](uint32_t need, uint32_t have) { return std::max(need + need / 2, have * 2); };
    if (instances > s.tlasCapacity) {
        const uint32_t cap = grow(instances, s.tlasCapacity);
        if (s.instances.handle) {
            Buffer old = s.instances;
            d.deferDestroy([&d, old]() mutable { d.destroyBuffer(old); });
        }
        s.instances = d.createBuffer(VkDeviceSize(cap) * sizeof(VkAccelerationStructureInstanceKHR),
                                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                         VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     MemoryUsage::GpuOnly, "TLAS instances");
        // Size the TLAS and its scratch for the new capacity.
        VkAccelerationStructureGeometryKHR geo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = 1;
        info.pGeometries = &geo;
        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        d.rt().getBuildSizes(d.handle(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &cap, &sizes);
        destroyAccel(s.tlas);
        s.tlas = createAccel(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, sizes.accelerationStructureSize, "TLAS");
        if (s.scratch.handle) {
            Buffer old = s.scratch;
            d.deferDestroy([&d, old]() mutable { d.destroyBuffer(old); });
        }
        s.scratch = createScratch(sizes.buildScratchSize, "TLAS scratch");
        s.tlasCapacity = cap;
        s.tlasBuilt = false;
        s.descriptorsDirty = true;
    }
    auto growMapped = [&](Buffer& b, uint32_t& capacity, uint32_t need, VkDeviceSize stride, VkBufferUsageFlags usage,
                          const char* name, bool descriptor) {
        if (need <= capacity) return;
        const uint32_t cap = grow(need, capacity);
        if (b.handle) {
            Buffer old = b;
            d.deferDestroy([&d, old]() mutable { d.destroyBuffer(old); });
        }
        b = d.createBuffer(VkDeviceSize(cap) * stride, usage, MemoryUsage::CpuToGpu, name);
        capacity = cap;
        if (descriptor) s.descriptorsDirty = true;
    };
    growMapped(s.cpuInstances, s.cpuCapacity, cpuInstances, sizeof(VkAccelerationStructureInstanceKHR),
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "TLAS CPU instances", false);
    growMapped(s.records, s.recordCapacity, records, sizeof(GpuRtGeometry), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
               "RT geometry records", true);
    if (groupBytes > s.groupBytes) {
        const VkDeviceSize cap = std::max(groupBytes + groupBytes / 2, s.groupBytes * 2);
        if (s.groups.handle) {
            Buffer old = s.groups;
            d.deferDestroy([&d, old]() mutable { d.destroyBuffer(old); });
        }
        s.groups = d.createBuffer(cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                  MemoryUsage::CpuToGpu, "RT groups");
        s.groupBytes = cap;
    }
}

VkDeviceSize RayTracingSystem::counterOffset(const Slot& s)
{
    return VkDeviceSize(s.groupCount) * sizeof(GpuRtGroup) + VkDeviceSize(s.chunkCount) * sizeof(glm::uvec2);
}

// A TLAS must be built before it's bound; an empty one stands in until the
// first real build (shaders don't trace before that: frame.rayTracing.w = 0).
void RayTracingSystem::buildEmptyTlas(Slot& s)
{
    Device& d = m_renderer->device();
    const VkDeviceAddress scratch = alignedAddress(s.scratch);
    const VkDeviceAddress instances = d.bufferAddress(s.instances.handle);
    d.immediateSubmit([&](VkCommandBuffer cmd) {
        VkAccelerationStructureGeometryKHR geo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        geo.geometry.instances.data.deviceAddress = instances;
        VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.dstAccelerationStructure = s.tlas.handle;
        info.geometryCount = 1;
        info.pGeometries = &geo;
        info.scratchData.deviceAddress = scratch;
        VkAccelerationStructureBuildRangeInfoKHR range{};
        const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
        d.rt().cmdBuild(cmd, 1, &info, &ranges);
    });
    s.tlasBuilt = true;
}

void RayTracingSystem::writeDescriptors(VkDescriptorSet set, uint32_t slot)
{
    if (!m_supported) return;
    Slot& s = m_slots[slot];
    VkWriteDescriptorSetAccelerationStructureKHR asInfo{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    asInfo.accelerationStructureCount = 1;
    asInfo.pAccelerationStructures = &s.tlas.handle;
    VkDescriptorBufferInfo records{s.records.handle, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[2]{};
    w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[0].pNext = &asInfo;
    w[0].dstSet = set;
    w[0].dstBinding = 15;
    w[0].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[1].dstSet = set;
    w[1].dstBinding = 16;
    w[1].descriptorCount = 1;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[1].pBufferInfo = &records;
    vkUpdateDescriptorSets(m_renderer->device().handle(), 2, w, 0, nullptr);
    s.descriptorsDirty = false;
}

void RayTracingSystem::forgetMesh(const Mesh* mesh)
{
    if (!m_supported) return;
    if (auto it = m_blas.find(mesh); it != m_blas.end()) {
        destroyAccel(it->second.as);
        destroyMicromaps(it->second);
        m_blas.erase(it);
    }
    if (auto it = m_dynamic.find(mesh); it != m_dynamic.end()) {
        for (AccelStruct& as : it->second.as) destroyAccel(as);
        m_dynamic.erase(it);
    }
    std::erase(m_buildQueue, mesh);
    for (auto& [m, as] : m_compactions)
        if (m == mesh) destroyAccel(as);
    std::erase_if(m_compactions, [&](const auto& c) { return c.first == mesh; });
    for (Slot& s : m_slots)
        for (const Mesh*& q : s.queried)
            if (q == mesh) q = nullptr;
}

// -----------------------------------------------------------------------------
// Per frame: CPU side
// -----------------------------------------------------------------------------

bool RayTracingSystem::traces(const Mesh* mesh, bool deforming) const
{
    if (!m_active) return false;
    if (deforming) return true; // refitted every frame
    const auto it = m_blas.find(mesh);
    // (Built during this frame's record(): not in this frame's TLAS yet.)
    return it != m_blas.end() && it->second.built && it->second.builtFrame < m_frame;
}

void RayTracingSystem::addToLook(Look& look, uint32_t submesh, const Material* material) const
{
    if (submesh >= 64) return; // (never opaque: asked about)
    if (!material) material = m_renderer->fallbackMaterial();
    const ShaderDesc& sd = material->shader().desc();
    if (sd.rayTracing == RayTracedSurface::None || sd.queue >= RenderQueue::Transparent) return;
    bool alphaTest = false, translucent = false;
    if (sd.rayTracing == RayTracedSurface::Standard) {
        const auto& params = m_renderer->materialData(material->gpuIndex()).params;
        alphaTest = params[1].w > 0.0f;
        translucent = params[11].w > 0.0f && m_renderer->settings().translucency;
        if (alphaTest) {
            const auto& texture = material->texture(0);
            look.cutouts.push_back({submesh, material->textureIndex(0), texture ? texture->image().view : VK_NULL_HANDLE,
                                    params[1].w, params[0].a, glm::vec2(params[3]), translucent});
        }
    }
    if (!alphaTest && !translucent) look.opaque |= 1ull << submesh;
}

VkGeometryInstanceFlagsKHR RayTracingSystem::instanceFlags(const Blas& blas, const Look& look, size_t submeshes) const
{
    VkGeometryInstanceFlagsKHR flags = 0;
    if (!blas.micromaps.empty() && (blas.look.cutouts != look.cutouts || !m_renderer->settings().rayTracingMicromaps))
        flags |= VK_GEOMETRY_INSTANCE_DISABLE_OPACITY_MICROMAPS_BIT_EXT;
    const uint64_t all = submeshes >= 64 ? ~0ull : (1ull << submeshes) - 1;
    if (submeshes <= 64 && (look.opaque & all) == all) return flags | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
    if ((blas.look.opaque & ~look.opaque) != 0) flags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
    return flags;
}

const RayTracingSystem::Blas* RayTracingSystem::useBlas(const Mesh* mesh, const Look& look)
{
    auto [it, inserted] = m_blas.try_emplace(mesh);
    Blas& b = it->second;
    b.lastUsed = m_frame;
    if (inserted) {
        b.look = look;
        m_buildQueue.push_back(mesh);
    }
    return b.built ? &b : nullptr;
}

GpuRtGeometry RayTracingSystem::makeRecord(const Blas& blas, uint32_t submesh, const Mesh& mesh,
                                           const Material* material) const
{
    GpuRtGeometry r{};
    const glm::uvec2 v = split(blas.vertices), i = split(blas.indices);
    r.addresses = glm::uvec4(v.x, v.y, i.x, i.y);
    const auto& subs = mesh.submeshes();
    r.firstIndex = subs[submesh].firstIndex;
    r.indexCount = subs[submesh].indexCount;
    if (!material) material = m_renderer->fallbackMaterial();
    r.material = material->gpuIndex();
    const ShaderDesc& sd = material->shader().desc();
    if (sd.cull == CullMode::None) r.flags |= kRtGeometryDoubleSided;
    if (sd.rayTracing == RayTracedSurface::None || sd.queue >= RenderQueue::Transparent) {
        r.flags |= kRtGeometrySkip;
    } else if (sd.rayTracing == RayTracedSurface::Constant) {
        r.flags |= kRtGeometryConstant;
        r.albedo = glm::vec4(sd.rayTracingAlbedo, 1.0f);
    } else if (sd.rayTracing == RayTracedSurface::Terrain) {
        r.flags |= kRtGeometryTerrain;
    } else {
        const auto& params = m_renderer->materialData(material->gpuIndex()).params;
        if (params[1].w > 0.0f) r.flags |= kRtGeometryAlphaTest; // StandardMaterial alpha cutoff
        if (params[11].w > 0.0f && m_renderer->settings().translucency) r.flags |= kRtGeometryTranslucent;
    }
    return r;
}

void RayTracingSystem::readCompactedSizes(uint32_t slot)
{
    Slot& s = m_slots[slot];
    if (s.queried.empty()) return;
    std::vector<VkDeviceSize> sizes(s.queried.size());
    const VkResult res = vkGetQueryPoolResults(m_renderer->device().handle(), s.queries, 0, uint32_t(sizes.size()),
                                               sizes.size() * sizeof(VkDeviceSize), sizes.data(), sizeof(VkDeviceSize),
                                               VK_QUERY_RESULT_64_BIT);
    if (res == VK_SUCCESS) {
        for (size_t i = 0; i < s.queried.size(); ++i) {
            const Mesh* mesh = s.queried[i];
            auto it = mesh ? m_blas.find(mesh) : m_blas.end();
            if (it == m_blas.end() || it->second.compacted || sizes[i] == 0) continue;
            Blas& b = it->second;
            b.querySlot = -1;
            if (sizes[i] >= b.as.size) { // nothing to gain
                b.compacted = true;
                continue;
            }
            m_compactions.emplace_back(mesh, createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes[i], "BLAS (compacted)"));
        }
    } else {
        // Not available (shouldn't happen after the slot's fence): try building again later.
        for (const Mesh* mesh : s.queried)
            if (auto it = mesh ? m_blas.find(mesh) : m_blas.end(); it != m_blas.end()) it->second.querySlot = -1;
    }
    s.queried.clear();
}

void RayTracingSystem::evictUnused()
{
    // Every few seconds: BLASes whose mesh nobody drew for a while (terrain
    // nodes far away, unloaded sectors) go; they're rebuilt if needed again.
    if (m_frame % 120 != 0) return;
    for (auto it = m_blas.begin(); it != m_blas.end();) {
        Blas& b = it->second;
        const bool inCompaction = std::any_of(m_compactions.begin(), m_compactions.end(), [&](const auto& c) { return c.first == it->first; });
        if (b.lastUsed + kEvictAfterFrames < m_frame && b.querySlot < 0 && !inCompaction) {
            destroyAccel(b.as);
            destroyMicromaps(b);
            std::erase(m_buildQueue, it->first);
            it = m_blas.erase(it);
            ++m_stats.blasEvicted;
        } else {
            ++it;
        }
    }
    for (auto it = m_dynamic.begin(); it != m_dynamic.end();) {
        if (it->second.lastUsed + kEvictAfterFrames < m_frame) {
            for (AccelStruct& as : it->second.as) destroyAccel(as);
            it = m_dynamic.erase(it);
        } else {
            ++it;
        }
    }
}

void RayTracingSystem::prepare(FrameData& frame, uint32_t slot, bool willRecord)
{
    frame.globals.rayTracing = glm::vec4(0.0f);
    Slot& s = m_slots[slot];
    s.run = false;
    if (!m_supported) return;
    VE_PROFILE("Ray tracing prepare");
    const RendererSettings& rs = m_renderer->settings();
    m_active = rs.rayTracing && willRecord;
    m_frame = frame.frameNumber;
    readCompactedSizes(slot); // this slot's fence has passed: its queries are done
    if (!m_active) return;

    const uint32_t evicted = m_stats.blasEvicted, compacted = m_stats.blasCompacted;
    m_stats = {};
    m_stats.blasEvicted = evicted;
    m_stats.blasCompacted = compacted;
    m_records.clear();
    m_cpuInstances.clear();
    m_groups.clear();
    m_chunks.clear();
    m_jobs.clear();
    evictUnused();

    // --- Instance groups: one GpuRtGroup each, records per LOD -------------------
    InstanceSystem& is = m_renderer->instances();
    uint32_t groupSlots = 0;
    for (InstanceGroup* g : is.m_groups) {
        g->m_inRayTracing = false;
        if (g->hidden() || g->count() == 0) continue;
        const InstanceGroupDesc& desc = g->desc();
        GpuRtGroup gpu{};
        gpu.localSphere = g->m_localSphere;
        gpu.firstInstance = g->m_firstInstance;
        gpu.count = g->count();
        gpu.lodCount = static_cast<uint32_t>(std::min<size_t>(desc.lods.size(), 4));
        const bool screenSize = desc.lods[0].screenSize > 0.0f;
        const uint32_t mask = kMaskVisible | (desc.castShadows ? kMaskShadow : 0u);
        gpu.flags = (screenSize ? 2u : 0u) | (mask << 8);
        gpu.maxDistance = std::min(rs.rayTracingDistance, desc.cullDistance);
        gpu.lodBias = rs.rayTracingLodBias;
        bool any = false;
        for (uint32_t l = 0; l < gpu.lodCount; ++l) {
            const InstanceLod& lod = desc.lods[l];
            gpu.lodDistances[l] = screenSize ? lod.screenSize
                                             : (lod.maxDistance >= FLT_MAX ? 0.0f : 1.0f / std::max(lod.maxDistance, 1e-3f));
            // LODs drawn with a shader rays can't see (impostors) get no BLAS.
            bool traceable = false;
            for (const auto& m : lod.materials)
                if (m && m->shader().desc().rayTracing != RayTracedSurface::None &&
                    m->shader().desc().queue < RenderQueue::Transparent) traceable = true;
            if (!traceable || !lod.mesh) continue;
            const auto& subs = lod.mesh->submeshes();
            auto materialOf = [&](uint32_t sm) -> const Material* {
                const uint32_t slotIndex = subs[sm].materialSlot;
                return slotIndex < lod.materials.size() ? lod.materials[slotIndex].get() : nullptr;
            };
            m_look.opaque = 0;
            m_look.cutouts.clear();
            for (uint32_t sm = 0; sm < subs.size(); ++sm) addToLook(m_look, sm, materialOf(sm));
            const Blas* blas = useBlas(lod.mesh.get(), m_look);
            if (!blas) continue;
            gpu.geometry[l] = static_cast<uint32_t>(m_records.size());
            for (uint32_t sm = 0; sm < subs.size(); ++sm) m_records.push_back(makeRecord(*blas, sm, *lod.mesh, materialOf(sm)));
            const glm::uvec2 a = split(blas->as.address);
            gpu.blasLo[l] = a.x;
            gpu.blasHi[l] = a.y;
            gpu.instanceFlags |= (instanceFlags(*blas, m_look, subs.size()) & 0xFFu) << (8 * l);
            any = true;
        }
        if (!any) continue; // impostor-only far groups, BLASes pending: the cascades keep them
        g->m_inRayTracing = true;
        const uint32_t gi = static_cast<uint32_t>(m_groups.size());
        for (uint32_t c = 0; c < gpu.count; c += 64) m_chunks.emplace_back(gi, c);
        groupSlots += gpu.count;
        m_groups.push_back(gpu);
    }

    // --- MeshRenderers (terrain nodes, skinned meshes, unbatched objects) ------
    // Items are submeshes; a renderer's are next to each other and share the
    // mesh and world matrix, so each run becomes one TLAS instance.
    const auto& items = frame.items;
    for (size_t i = 0; i < items.size();) {
        const DrawItem& first = items[i];
        size_t end = i + 1;
        while (end < items.size() && items[end].mesh == first.mesh && items[end].owner == first.owner &&
               items[end].world == first.world && !items[end].instanced)
            ++end;
        const size_t begin = i;
        i = end;
        if (first.instanced || !first.mesh || first.mesh->indexCount() == 0) continue; // batched statics: groups have them
        const Mesh* mesh = first.mesh;
        VkDeviceAddress blasAddress = 0;
        VkDeviceAddress vtx = 0, idx = 0;
        const auto& subs = mesh->submeshes();
        // Submeshes not drawn this frame (no item) are left out of rays: not solid.
        m_look.opaque = 0;
        m_look.cutouts.clear();
        for (size_t k = begin; k < end; ++k) {
            const auto sm = static_cast<size_t>(items[k].submesh - subs.data());
            if (sm < subs.size()) addToLook(m_look, static_cast<uint32_t>(sm), items[k].material);
        }
        std::sort(m_look.cutouts.begin(), m_look.cutouts.end(), [](const Cutout& a, const Cutout& b) { return a.submesh < b.submesh; });
        VkGeometryInstanceFlagsKHR flags = 0;
        if (first.deforming) {
            DynamicBlas& d = m_dynamic[mesh];
            d.lastUsed = m_frame;
            if (!d.vertices) {
                d.vertices = m_renderer->device().bufferAddress(mesh->vertexBuffer()) + mesh->vertexOffset();
                d.indices = m_renderer->device().bufferAddress(mesh->indexBuffer());
            }
            m_jobs.push_back({mesh, true, d.built[slot]});
            vtx = d.vertices;
            idx = d.indices;
            blasAddress = 1; // patched in record() once the slot's BLAS exists
            flags = instanceFlags({}, m_look, subs.size()); // (built without opaque submeshes)
        } else {
            const Blas* b = useBlas(mesh, m_look);
            if (!b) continue;
            flags = instanceFlags(*b, m_look, subs.size());
            blasAddress = b->as.address;
            vtx = b->vertices;
            idx = b->indices;
        }
        // Records for every submesh (geometry i = submesh i); submeshes not
        // drawn this frame take the first item's material.
        const uint32_t base = static_cast<uint32_t>(m_records.size());
        Blas tmp;
        tmp.vertices = vtx;
        tmp.indices = idx;
        bool any = false;
        for (uint32_t sm = 0; sm < subs.size(); ++sm) m_records.push_back(makeRecord(tmp, sm, *mesh, first.material));
        for (size_t k = begin; k < end; ++k) {
            const auto sm = static_cast<uint32_t>(items[k].submesh - subs.data());
            if (sm >= subs.size()) continue;
            m_records[base + sm] = makeRecord(tmp, sm, *mesh, items[k].material);
            any = any || (m_records[base + sm].flags & kRtGeometrySkip) == 0;
        }
        if (!any) {
            m_records.resize(base);
            continue;
        }
        // Submeshes not drawn this frame (no item) are left out of rays.
        for (uint32_t sm = 0; sm < subs.size(); ++sm) {
            bool drawn = false;
            for (size_t k = begin; k < end && !drawn; ++k) drawn = items[k].submesh == &subs[sm];
            if (!drawn) m_records[base + sm].flags |= kRtGeometrySkip;
        }
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform = toTransform(first.world);
        inst.instanceCustomIndex = base & 0xFFFFFFu;
        inst.mask = kMaskVisible | (first.castShadows ? kMaskShadow : 0u);
        inst.instanceShaderBindingTableRecordOffset = 0;
        // (No TRIANGLE_FLIP_FACING: with the engine's projection, ray tracing's
        // front faces are the rasteriser's; the flip made every hit a back face.)
        inst.flags = flags;
        inst.accelerationStructureReference = blasAddress;
        m_cpuInstances.push_back(inst);
        // Dynamic: remember which mesh it is (record() fills in the address).
        if (first.deforming) m_cpuInstances.back().accelerationStructureReference = reinterpret_cast<uint64_t>(mesh) | 1ull << 63;
    }

    // --- Static BLAS builds this frame (FIFO, triangle budget) -----------------
    const uint64_t budget = m_renderer->loadingFrames() ? UINT64_MAX : rs.rayTracingBuildBudget;
    uint64_t tris = 0;
    size_t taken = 0;
    for (; taken < m_buildQueue.size(); ++taken) {
        const Mesh* mesh = m_buildQueue[taken];
        const uint64_t t = mesh->indexCount() / 3;
        if (tris > 0 && tris + t > budget) break;
        if (std::count_if(m_jobs.begin(), m_jobs.end(), [](const BuildJob& j) { return !j.dynamic; }) >= int(kMaxQueriesPerFrame)) break;
        tris += t;
        m_jobs.push_back({mesh, false, false});
    }
    m_buildQueue.erase(m_buildQueue.begin(), m_buildQueue.begin() + static_cast<std::ptrdiff_t>(taken));
    m_stats.blasPending = static_cast<uint32_t>(m_buildQueue.size());
    m_stats.trianglesBuilt = tris;

    // --- Upload this frame's data -------------------------------------------------
    s.groupSlots = groupSlots;
    s.cpuCount = static_cast<uint32_t>(m_cpuInstances.size());
    s.groupCount = static_cast<uint32_t>(m_groups.size());
    s.chunkCount = static_cast<uint32_t>(m_chunks.size());
    // (+16: the instance shader's counter, after the chunks.)
    const VkDeviceSize groupBytes = m_groups.size() * sizeof(GpuRtGroup) + m_chunks.size() * sizeof(glm::uvec2) + 16;
    ensureSlotCapacity(s, std::max(groupSlots + s.cpuCount, 1u), std::max(s.cpuCount, 1u),
                       std::max(static_cast<uint32_t>(m_records.size()), 1u), groupBytes);
    if (!m_records.empty()) std::memcpy(s.records.mapped, m_records.data(), m_records.size() * sizeof(GpuRtGeometry));
    if (!m_cpuInstances.empty())
        std::memcpy(s.cpuInstances.mapped, m_cpuInstances.data(), m_cpuInstances.size() * sizeof(VkAccelerationStructureInstanceKHR));
    if (!m_groups.empty()) {
        std::memcpy(s.groups.mapped, m_groups.data(), m_groups.size() * sizeof(GpuRtGroup));
        std::memcpy(static_cast<char*>(s.groups.mapped) + m_groups.size() * sizeof(GpuRtGroup), m_chunks.data(),
                    m_chunks.size() * sizeof(glm::uvec2));
        const uint32_t zero = 0;
        std::memcpy(static_cast<char*>(s.groups.mapped) + counterOffset(s), &zero, sizeof(zero));
    }
    m_stats.blasCount = static_cast<uint32_t>(m_blas.size());
    for (const auto& [mesh, b] : m_blas) {
        m_stats.blasBytes += b.as.size;
        m_stats.micromapMeshes += b.micromaps.empty() ? 0u : 1u;
        for (const Micromap& m : b.micromaps) m_stats.micromapBytes += m.buffer.size;
    }
    for (const auto& [mesh, b] : m_dynamic) m_stats.blasBytes += b.as[0].size + b.as[1].size;
    m_stats.meshInstances = s.cpuCount;
    m_stats.groupInstanceSlots = groupSlots;
    m_stats.geometryRecords = static_cast<uint32_t>(m_records.size());
    m_stats.tlasBytes = 0;
    for (const Slot& sl : m_slots)
        m_stats.tlasBytes += sl.tlas.size + sl.instances.size + sl.scratch.size + sl.blasScratch.size + sl.cpuInstances.size +
                             sl.records.size + sl.groups.size;
    s.run = true;

    const float sunRadius = glm::radians(std::max(rs.sunAngularDiameter, 0.0f)) * 0.5f;
    frame.globals.rayTracing = glm::vec4(std::tan(sunRadius), 0.03f, rs.rayTracedShadows ? 1.0f : 0.0f,
                                         m_renderer->device().features().opacityMicromaps && rs.rayTracingMicromaps ? 2.0f : 1.0f);
}

// -----------------------------------------------------------------------------
// Per frame: GPU side
// -----------------------------------------------------------------------------

void RayTracingSystem::destroyMicromaps(Blas& blas)
{
    Device* d = &m_renderer->device();
    for (Micromap& m : blas.micromaps)
        d->deferDestroy([d, m]() mutable {
            d->rt().destroyMicromap(d->handle(), m.handle, nullptr);
            d->destroyBuffer(m.buffer);
        });
    blas.micromaps.clear();
}

void RayTracingSystem::buildMicromaps(VkCommandBuffer cmd)
{
    Device& d = m_renderer->device();
    const VkPipeline pipeline = m_renderer->pipeline(m_micromapPipeline);
    if (!pipeline || !d.features().opacityMicromaps || !m_renderer->settings().rayTracingMicromaps) return;
    const RayTracingFunctions& rt = d.rt();
    struct Bake {
        Blas* blas;
        const Cutout* cutout;
        uint32_t firstIndex, triangles, level;
        VkDeviceSize data, entries, scratch; ///< offsets into the shared buffers
        Micromap micromap;
    };
    auto align = [](VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; };
    std::vector<Bake> bakes;
    std::vector<VkMicromapUsageEXT> usages;
    VkDeviceSize dataBytes = 0, entryBytes = 0, scratchBytes = 0;
    for (const BuildJob& j : m_jobs) {
        if (j.dynamic) continue;
        Blas& b = m_blas[j.mesh];
        b.vertices = d.bufferAddress(j.mesh->vertexBuffer()) + j.mesh->vertexOffset();
        b.indices = d.bufferAddress(j.mesh->indexBuffer());
        for (const Cutout& cutout : b.look.cutouts) {
            const Submesh& sm = j.mesh->submeshes()[cutout.submesh];
            const uint32_t triangles = sm.indexCount / 3;
            if (triangles == 0 || (triangles << (2 * kMinMicromapLevel)) > 4 * kMaxMicroTriangles) continue; // dense: holes aren't inside triangles
            uint32_t level = kMinMicromapLevel;
            while (level < kMaxMicromapLevel && (uint64_t(triangles) << (2 * (level + 1))) <= kMaxMicroTriangles) ++level;
            bakes.push_back({&b, &cutout, sm.firstIndex, triangles, level, dataBytes, entryBytes, 0, {}});
            usages.push_back({triangles, level, VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT});
            dataBytes = align(dataBytes + (VkDeviceSize(triangles) << (2 * (level - 1))), 256); // (4^level parts of 2 bits)
            entryBytes = align(entryBytes + triangles * sizeof(VkMicromapTriangleEXT), 256);
        }
    }
    if (bakes.empty()) return;

    // (+256: the builds want their inputs at multiples of 256.)
    Buffer data = d.createBuffer(dataBytes + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                                      VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT, MemoryUsage::GpuOnly, "micromap data");
    Buffer entries = d.createBuffer(entryBytes + 256, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT,
                                    MemoryUsage::CpuToGpu, "micromap triangles");
    const VkDeviceAddress dataBase = align(d.bufferAddress(data.handle), 256);
    const VkDeviceAddress entryRaw = d.bufferAddress(entries.handle), entryBase = align(entryRaw, 256);
    auto* entryMemory = static_cast<char*>(entries.mapped) + (entryBase - entryRaw);

    m_renderer->bindGlobalSets(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    std::vector<VkMicromapBuildInfoEXT> infos;
    for (size_t k = 0; k < bakes.size(); ++k) {
        Bake& b = bakes[k];
        MicromapPush push{};
        push.vertices = split(b.blas->vertices);
        push.indices = split(b.blas->indices);
        push.out = split(dataBase + b.data);
        push.uvScale = b.cutout->uvScale;
        push.firstIndex = b.firstIndex;
        push.words = b.triangles << (2 * (b.level - 2));
        push.level = b.level;
        push.texture = b.cutout->texture;
        push.cutoff = b.cutout->cutoff;
        push.baseAlpha = b.cutout->baseAlpha;
        push.solid = b.cutout->translucent ? 3u : 1u;
        vkCmdPushConstants(cmd, m_renderer->pipelineLayout(), VK_SHADER_STAGE_ALL, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, (push.words + 63) / 64, 1, 1);
        for (uint32_t t = 0; t < b.triangles; ++t) {
            const VkMicromapTriangleEXT entry{t << (2 * (b.level - 1)), static_cast<uint16_t>(b.level),
                                              static_cast<uint16_t>(VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT)};
            std::memcpy(entryMemory + b.entries + t * sizeof(entry), &entry, sizeof(entry));
        }

        VkMicromapBuildInfoEXT info{VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT};
        info.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
        info.flags = VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT;
        info.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
        info.usageCountsCount = 1;
        info.pUsageCounts = &usages[k];
        info.data.deviceAddress = dataBase + b.data;
        info.triangleArray.deviceAddress = entryBase + b.entries;
        info.triangleArrayStride = sizeof(VkMicromapTriangleEXT);
        VkMicromapBuildSizesInfoEXT sizes{VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT};
        rt.getMicromapSizes(d.handle(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &sizes);
        Micromap& m = b.micromap;
        m.submesh = b.cutout->submesh;
        m.level = b.level;
        m.triangles = b.triangles;
        m.buffer = d.createBuffer(std::max<VkDeviceSize>(sizes.micromapSize, 1), VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                  MemoryUsage::GpuOnly, "micromap");
        VkMicromapCreateInfoEXT create{VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT};
        create.buffer = m.buffer.handle;
        create.size = sizes.micromapSize;
        create.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
        VK_CHECK(rt.createMicromap(d.handle(), &create, nullptr, &m.handle));
        info.dstMicromap = m.handle;
        b.scratch = scratchBytes;
        scratchBytes = align(scratchBytes + sizes.buildScratchSize, m_scratchAlign);
        infos.push_back(info);
    }
    Buffer scratch = createScratch(std::max<VkDeviceSize>(scratchBytes, 1), "micromap scratch");
    for (size_t k = 0; k < bakes.size(); ++k) {
        infos[k].scratchData.deviceAddress = alignedAddress(scratch) + bakes[k].scratch;
        bakes[k].blas->micromaps.push_back(bakes[k].micromap);
    }
    vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT,
                      VK_ACCESS_2_SHADER_READ_BIT);
    rt.cmdBuildMicromaps(cmd, static_cast<uint32_t>(infos.size()), infos.data());
    vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
                      VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
    d.deferDestroy([&d, data, entries, scratch]() mutable {
        d.destroyBuffer(data);
        d.destroyBuffer(entries);
        d.destroyBuffer(scratch);
    });
}

void RayTracingSystem::record(VkCommandBuffer cmd, uint32_t slot)
{
    Slot& s = m_slots[slot];
    if (!m_supported || !s.run) return;
    Device& d = m_renderer->device();
    const RayTracingFunctions& rt = d.rt();

    // Skinned vertices (compute), instance uploads (transfer) -> builds and the
    // instance shader; earlier builds (other frames) -> compaction copies.
    vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                               VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                      VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                      VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);

    buildMicromaps(cmd);

    // --- 1. BLAS builds (new static meshes) and refits (skinned) -------------------
    std::vector<VkAccelerationStructureGeometryKHR> geometries;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
    std::vector<VkAccelerationStructureTrianglesOpacityMicromapEXT> micromaps; // (stable: chained to the geometries)
    std::vector<VkMicromapUsageEXT> usages;
    std::vector<size_t> firstGeometry;
    std::vector<VkDeviceSize> scratchOffsets;
    std::vector<const Mesh*> builtStatic;
    VkDeviceSize scratchTotal = 0;
    size_t geoCount = 0;
    for (const BuildJob& j : m_jobs) geoCount += j.mesh->submeshes().size();
    geometries.reserve(geoCount);
    ranges.reserve(geoCount);
    micromaps.reserve(geoCount);
    usages.reserve(geoCount);
    uint32_t dynamicCount = 0;
    for (const BuildJob& j : m_jobs) {
        const Mesh& mesh = *j.mesh;
        VkDeviceAddress vtx, idx;
        uint64_t opaque = 0;
        const Blas* blas = nullptr; // (static)
        if (j.dynamic) {
            DynamicBlas& db = m_dynamic[j.mesh];
            vtx = db.vertices;
            idx = db.indices;
        } else {
            Blas& b = m_blas[j.mesh];
            b.vertices = d.bufferAddress(mesh.vertexBuffer()) + mesh.vertexOffset();
            b.indices = d.bufferAddress(mesh.indexBuffer());
            opaque = b.look.opaque;
            blas = &b;
            vtx = b.vertices;
            idx = b.indices;
        }
        firstGeometry.push_back(geometries.size());
        std::vector<uint32_t> prims;
        for (const Submesh& sm : mesh.submeshes()) {
            geometries.push_back(triangleGeometry(vtx, idx, mesh.vertexCount(), prims.size() < 64 && ((opaque >> prims.size()) & 1) != 0));
            for (const Micromap& m : blas ? blas->micromaps : std::vector<Micromap>{}) {
                if (m.submesh != prims.size()) continue;
                usages.push_back({m.triangles, m.level, VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT});
                VkAccelerationStructureTrianglesOpacityMicromapEXT o{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT};
                o.indexType = VK_INDEX_TYPE_NONE_KHR; // triangle i has the micromap's i-th entry
                o.usageCountsCount = 1;
                o.pUsageCounts = &usages.back();
                o.micromap = m.handle;
                micromaps.push_back(o);
                geometries.back().geometry.triangles.pNext = &micromaps.back();
            }
            ranges.push_back({sm.indexCount / 3, sm.firstIndex * uint32_t(sizeof(uint32_t)), 0, 0});
            prims.push_back(sm.indexCount / 3);
        }
        VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = j.dynamic ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                               : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
        if (blas && !blas->micromaps.empty()) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DISABLE_OPACITY_MICROMAPS_BIT_EXT;
        info.mode = j.update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = static_cast<uint32_t>(prims.size());
        info.pGeometries = geometries.data() + firstGeometry.back();
        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        rt.getBuildSizes(d.handle(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, prims.data(), &sizes);
        if (j.dynamic) {
            DynamicBlas& db = m_dynamic[j.mesh];
            if (!db.as[slot].handle) db.as[slot] = createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes.accelerationStructureSize, "BLAS (skinned)");
            info.srcAccelerationStructure = j.update ? db.as[slot].handle : VK_NULL_HANDLE;
            info.dstAccelerationStructure = db.as[slot].handle;
            db.built[slot] = true;
            ++dynamicCount;
        } else {
            Blas& b = m_blas[j.mesh];
            b.as = createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes.accelerationStructureSize, "BLAS");
            b.triangles = 0;
            for (uint32_t p : prims) b.triangles += p;
            info.dstAccelerationStructure = b.as.handle;
            builtStatic.push_back(j.mesh);
        }
        scratchOffsets.push_back(scratchTotal);
        scratchTotal += (j.update ? sizes.updateScratchSize : sizes.buildScratchSize) + m_scratchAlign;
        scratchTotal = (scratchTotal + m_scratchAlign - 1) / m_scratchAlign * m_scratchAlign;
        infos.push_back(info);
    }
    // Pointers into `geometries` are only stable now that it's complete.
    for (size_t k = 0; k < infos.size(); ++k) infos[k].pGeometries = geometries.data() + firstGeometry[k];
    if (!infos.empty()) {
        if (!s.blasScratch.handle || s.blasScratch.size < scratchTotal + m_scratchAlign) {
            if (s.blasScratch.handle) {
                Buffer old = s.blasScratch;
                d.deferDestroy([&d, old]() mutable { d.destroyBuffer(old); });
            }
            s.blasScratch = createScratch(scratchTotal + scratchTotal / 2, "BLAS scratch");
        }
        const VkDeviceAddress base = alignedAddress(s.blasScratch);
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> rangePtrs;
        for (size_t k = 0; k < infos.size(); ++k) {
            infos[k].scratchData.deviceAddress = base + scratchOffsets[k];
            rangePtrs.push_back(ranges.data() + firstGeometry[k]);
        }
        rt.cmdBuild(cmd, static_cast<uint32_t>(infos.size()), infos.data(), rangePtrs.data());
        for (const Mesh* m : builtStatic) {
            m_blas[m].built = true;
            m_blas[m].builtFrame = m_frame;
        }
    }
    m_stats.blasBuilt = static_cast<uint32_t>(builtStatic.size());
    m_stats.dynamicBlas = dynamicCount;

    // --- 2. Compactions whose sizes came back: copy, swap, free the original --------
    for (auto& [mesh, compact] : m_compactions) {
        auto it = m_blas.find(mesh);
        if (it == m_blas.end()) {
            destroyAccel(compact);
            continue;
        }
        VkCopyAccelerationStructureInfoKHR copy{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
        copy.src = it->second.as.handle;
        copy.dst = compact.handle;
        copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
        rt.cmdCopy(cmd, &copy);
        destroyAccel(it->second.as);
        it->second.as = compact;
        it->second.compacted = true;
        ++m_stats.blasCompacted;
    }
    m_compactions.clear();

    // --- 3. TLAS instances: the CPU ones first, then a zeroed region for groups ----
    // Every active instance comes before every inactive (zero) one: Mesa's
    // lavapipe (25.2) encodes only the first "active count" leaves of a TLAS,
    // so with gaps a third of the instance leaves were garbage (BLAS pointers
    // into nowhere: crashes in its traversal). Skinned meshes whose BLAS
    // doesn't exist yet are dropped here; the instance shader appends group
    // instances after these.
    const VkDeviceSize instSize = sizeof(VkAccelerationStructureInstanceKHR);
    // BLAS addresses may have changed (compaction) since prepare(): patch the CPU instances.
    auto* cpu = static_cast<VkAccelerationStructureInstanceKHR*>(s.cpuInstances.mapped);
    uint32_t cpuActive = 0;
    for (uint32_t k = 0; k < s.cpuCount; ++k) {
        VkAccelerationStructureInstanceKHR inst = cpu[k];
        uint64_t& ref = inst.accelerationStructureReference;
        if (ref & (1ull << 63)) { // skinned: this slot's BLAS
            const Mesh* mesh = reinterpret_cast<const Mesh*>(ref & ~(1ull << 63));
            auto it = m_dynamic.find(mesh);
            ref = it != m_dynamic.end() && it->second.built[slot] ? it->second.as[slot].address : 0;
        }
        if (ref != 0) cpu[cpuActive++] = inst;
    }
    // (Instances prepared before a compaction still point at the original
    // BLAS; it stays alive until this frame is done: deferred destruction.)
    if (cpuActive > 0) {
        const VkBufferCopy region{0, 0, VkDeviceSize(cpuActive) * instSize};
        vkCmdCopyBuffer(cmd, s.cpuInstances.handle, s.instances.handle, 1, &region);
    }
    if (s.groupSlots > 0)
        vkCmdFillBuffer(cmd, s.instances.handle, VkDeviceSize(cpuActive) * instSize, VkDeviceSize(s.groupSlots) * instSize, 0);
    vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                      VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);

    // --- 4. Instance groups -> TLAS instances (compute) ------------------------------
    if (s.chunkCount > 0) {
        if (VkPipeline p = m_renderer->pipeline(m_instancePipeline)) {
            const FrameData& f = m_renderer->frameData();
            InstancePush push{};
            const VkDeviceAddress groups = d.bufferAddress(s.groups.handle);
            push.groups = split(groups);
            push.chunks = split(groups + s.groupCount * sizeof(GpuRtGroup));
            push.out = split(d.bufferAddress(s.instances.handle));
            push.lodScale = 1.0f / std::tan(f.camera.fovY * 0.5f);
            push.lodBias = m_renderer->settings().lodBias;
            push.camera = glm::vec4(f.camera.position, 0.0f);
            push.counter = split(groups + counterOffset(s));
            push.outBase = cpuActive;
            m_renderer->bindGlobalSets(cmd);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
            vkCmdPushConstants(cmd, m_renderer->pipelineLayout(), VK_SHADER_STAGE_ALL, 0, sizeof(push), &push);
            vkCmdDispatch(cmd, s.chunkCount, 1, 1);
        }
    }
    vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                      VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                      VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                      VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);

    // --- 5. TLAS build --------------------------------------------------------------
    VkAccelerationStructureGeometryKHR geo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geo.geometry.instances.data.deviceAddress = d.bufferAddress(s.instances.handle);
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.dstAccelerationStructure = s.tlas.handle;
    info.geometryCount = 1;
    info.pGeometries = &geo;
    info.scratchData.deviceAddress = alignedAddress(s.scratch);
    VkAccelerationStructureBuildRangeInfoKHR range{cpuActive + s.groupSlots, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* rangePtr = &range;
    rt.cmdBuild(cmd, 1, &info, &rangePtr);
    s.tlasBuilt = true;

    // Every shader stage may trace it from here on.
    vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);

    // --- 6. Compacted sizes of the BLASes built this frame (read next time round) ----
    if (!builtStatic.empty()) {
        vkCmdResetQueryPool(cmd, s.queries, 0, kMaxQueriesPerFrame);
        std::vector<VkAccelerationStructureKHR> handles;
        for (const Mesh* m : builtStatic) {
            Blas& b = m_blas[m];
            b.querySlot = static_cast<int32_t>(slot);
            b.queryIndex = static_cast<uint32_t>(handles.size());
            handles.push_back(b.as.handle);
        }
        rt.cmdWriteProperties(cmd, static_cast<uint32_t>(handles.size()), handles.data(),
                              VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, s.queries, 0);
        s.queried = builtStatic;
    }
}

} // namespace ve
