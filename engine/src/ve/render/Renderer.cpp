#include "ve/render/Renderer.hpp"
#include "ve/render/ShaderHotReload.hpp"

#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/core/Time.hpp"
#include "ve/core/Window.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Texture.hpp"
#include "ve/render/passes/BuiltinPasses.hpp"
#include "ve/render/passes/DebugLinePass.hpp"

#include <algorithm>
#include <array>
#include <atomic>

#include <chrono>
#include <cstddef>
#include <cstring>
#include <initializer_list>

namespace ve {

namespace {

// Writes consecutive bindings of a set-0 copy: buffers or images (one each).
void writeDescriptors(VkDevice dev, VkDescriptorSet set, uint32_t firstBinding, VkDescriptorType type,
                      std::initializer_list<VkDescriptorBufferInfo> buffers,
                      std::initializer_list<VkDescriptorImageInfo> images = {})
{
    std::array<VkWriteDescriptorSet, 8> writes{};
    uint32_t n = 0;
    for (const VkDescriptorBufferInfo& b : buffers) {
        writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, firstBinding + n, 0, 1, type, nullptr, &b};
        ++n;
    }
    for (const VkDescriptorImageInfo& img : images) {
        writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, firstBinding + n, 0, 1, type, &img};
        ++n;
    }
    vkUpdateDescriptorSets(dev, n, writes.data(), 0, nullptr);
}

} // namespace

Renderer::~Renderer()
{
    shutdown();
}

// -----------------------------------------------------------------------------
// Init / shutdown
// -----------------------------------------------------------------------------

void Renderer::init(Window& window, const RendererSettings& settings, bool validation,
                    std::vector<std::filesystem::path> shaderDirectories)
{
    m_window = &window;
    m_settings = settings;
    m_shaderDirs = std::move(shaderDirectories);

    // What the vendor upscalers need on the device (nothing without their SDKs / runtimes).
    Device::OptionalExtensions optional = Dlss::requiredExtensions();
    Device::OptionalExtensions xess = Xess::requiredExtensions(executableDirectory());
    optional.instance.insert(optional.instance.end(), xess.instance.begin(), xess.instance.end());
    optional.device.insert(optional.device.end(), xess.device.begin(), xess.device.end());
    optional.beforeDeviceCreate = [ngx = optional.beforeDeviceCreate, intel = xess.beforeDeviceCreate](
                                      VkInstance instance, VkPhysicalDevice gpu, std::vector<std::string>& extensions, void** features) {
        if (ngx) ngx(instance, gpu, extensions, features);
        if (intel) intel(instance, gpu, extensions, features);
    };
    optional.instance.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME); // HDR surfaces (createSwapchain)
    optional.device.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    optional.rayTracing = m_settings.rayTracing; // off at startup: not even enabled on the device
    m_device.init(window, validation, optional);
    m_latency.init(m_device);
    m_device.beforeWaitIdle = [this] { m_presenter.drain(); };
    m_dlss = std::make_unique<Dlss>();
    m_fsr = std::make_unique<Fsr>();
    m_xess = std::make_unique<Xess>();
    m_samplers.init(m_device);
    m_bindless.init(m_device);
    createSwapchain(window.drawableSize());

    m_materials.resize(kMaxMaterials);
    m_lights = std::make_unique<LightBuffer>();
    m_frame.lights = m_lights.get();
    m_decalBuffer = std::make_unique<DecalBuffer>();
    m_frame.decals = m_decalBuffer.get();

    createGlobalLayout();
    createFrameSlots();

    m_graph = std::make_unique<RenderGraph>(*this);
    m_graph->resize(m_swapchain.extent());
    m_sceneColor = m_graph->createTexture("SceneColor", {.format = kSceneColorFormat});
    m_sceneDepth = m_graph->createTexture("SceneDepth", {.format = kDepthFormat, .sampler = SamplerType::NearestClamp});
    m_sceneNormal = m_graph->createTexture("SceneNormal", {.format = kSceneNormalFormat, .sampler = SamplerType::NearestClamp});
    m_sceneAlbedo = m_graph->createTexture("SceneAlbedo", {.format = kSceneAlbedoFormat, .sampler = SamplerType::NearestClamp});
    m_display = m_graph->importTexture("Backbuffer");
    updateHdrBackbuffer();
    if (m_settings.headless) {
        createHeadlessTarget();
        log::info("Renderer: headless (offscreen, nothing presented)");
    }
    m_capture.init(m_device, m_swapchain, *m_graph, m_settings.headless); // reads VE_CAPTURE*
    m_shadowSetup.init(m_settings, m_device.features().depthClamp, m_device.features().rayTracing);
    createShadowMaps();
    writeShadowDescriptors();

    createDefaults();
    m_instances = std::make_unique<InstanceSystem>();
    m_instances->init(*this, m_settings.maxInstances, m_settings.maxVisibleInstancesPerView);
    writeInstanceDescriptors();
    m_staticBatcher.init(*this);
    m_skinning = std::make_unique<SkinningSystem>();
    m_skinning->init(*this, m_settings.maxSkinnedVertices, m_settings.maxSkinJoints);
    for (uint32_t slot = 0; slot < Device::kFramesInFlight; ++slot) {
        writeDescriptors(m_device.handle(), m_slots[slot].set, 10, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                         {{m_skinning->restBuffer(), 0, VK_WHOLE_SIZE},
                          {m_skinning->weightBuffer(), 0, VK_WHOLE_SIZE},
                          {m_skinning->matrixBuffer(slot), 0, VK_WHOLE_SIZE},
                          {m_skinning->outputBuffer(), 0, VK_WHOLE_SIZE}});
    }
    m_rayTracing = std::make_unique<RayTracingSystem>();
    m_rayTracing->init(*this);
    for (uint32_t slot = 0; slot < Device::kFramesInFlight; ++slot) m_rayTracing->writeDescriptors(m_slots[slot].set, slot);
    createDefaultPasses();
    m_hotReload = std::make_unique<ShaderHotReload>(m_shaderDirs);
    m_hotReload->onCompile = [this](const std::string& name, bool started, bool ok, float ms, const std::string& output) {
        const uint32_t pending = uint32_t(m_hotReload->compiling());
        if (started) m_compileEvents.emit({CompileEvent::Type::Started, CompileEvent::What::Shader, name, 0.0f, pending, {}});
        else m_compileEvents.emit({ok ? CompileEvent::Type::Finished : CompileEvent::Type::Failed, CompileEvent::What::Shader, name, ms, pending, ok ? std::string() : output});
    };
    m_initialized = true;
}

void Renderer::shutdown()
{
    if (!m_initialized) return;
    finishPipelineJobs(true); // (jobs use the device)
    m_cacheSave.wait();
    m_device.waitIdle();
    m_presenter.stop();
    m_device.beforeWaitIdle = nullptr;
    m_latency.shutdown();
    if (m_dlss) m_dlss->shutdown();
    if (m_fsr) m_fsr->shutdown();
    if (m_xess) m_xess->shutdown();

    // Release everything that defers its destruction through the device first.
    // Freed bindless slots normally get re-pointed at the white texture; it is
    // about to be destroyed itself, so stop doing that.
    m_bindless.setFallback(VK_NULL_HANDLE, VK_NULL_HANDLE);
    m_graph.reset();
    m_staticBatcher.clear(); // (its instance groups)
    m_decals.clear();        // (their textures)
    if (m_instances) m_instances->shutdown();
    if (m_skinning) m_skinning->shutdown();
    if (m_rayTracing) m_rayTracing->shutdown();
    m_fallbackMaterial.reset();
    m_builtinShaders = {};
    m_white.reset();
    m_black.reset();
    m_flatNormal.reset();
    // Run all deferred deletions now, while the bindless set etc. still exist.
    m_device.flushDeletions();

    VkDevice dev = m_device.handle();
    for (FrameSlot& s : m_slots) {
        m_device.destroyBuffer(s.globals);
        m_device.destroyBuffer(s.lights);
        m_device.destroyBuffer(s.materials);
        m_device.destroyBuffer(s.decals);
        if (s.timestamps) vkDestroyQueryPool(dev, s.timestamps, nullptr);
        vkDestroyFence(dev, s.inFlight, nullptr);
        vkDestroySemaphore(dev, s.imageAvailable, nullptr);
        vkDestroyCommandPool(dev, s.pool, nullptr);
        for (VkCommandPool p : s.workerPools) vkDestroyCommandPool(dev, p, nullptr);
    }
    vkDestroyPipelineLayout(dev, m_pipelineLayout, nullptr);
    vkDestroyDescriptorPool(dev, m_globalPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_globalSetLayout, nullptr);
    if (m_headlessTarget.handle) m_device.destroyImage(m_headlessTarget);
    m_capture.shutdown();
    m_swapchain.destroy(m_device);
    m_bindless.shutdown();
    m_samplers.shutdown(m_device);
    m_device.shutdown(); // flushes all deferred deletions
    m_initialized = false;
}

void Renderer::createGlobalLayout()
{
    VkDevice dev = m_device.handle();

    // set 0: per-frame data shared by every shader (see ve.glsl).
    VkDescriptorSetLayoutBinding b[18]{};
    b[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    b[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    b[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    b[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL, nullptr};
    b[4] = {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL, nullptr};
    // GPU instancing: instances, visible lists, indirect commands, groups, cull views.
    for (uint32_t i = 5; i < 10; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    // GPU skinning: rest vertices, weights, joint matrices, skinned output (see Skinning.hpp).
    for (uint32_t i = 10; i < 14; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    // Decals (DecalBuffer).
    b[14] = {14, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    // Hardware ray tracing (RayTracingSystem, ve_raytracing.glsl): the scene's
    // TLAS and its geometry records. Only on GPUs that support it (the
    // descriptor type needs the extension); other shaders never declare them.
    const bool rt = m_device.features().rayTracing;
    b[15] = {15, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_ALL, nullptr};
    b[16] = {16, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    // The directional shadow maps once more, read as plain depths (veDirShadowDepth:
    // binding 3 only compares). Last in the list, after the two that not every GPU has.
    b[rt ? 17 : 15] = {17, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL, nullptr};
    VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layoutInfo.bindingCount = rt ? 18 : 16;
    layoutInfo.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr, &m_globalSetLayout));

    const uint32_t n = Device::kFramesInFlight;
    VkDescriptorPoolSize sizes[4] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, n},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 13 * n},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * n},
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, n},
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = n;
    poolInfo.poolSizeCount = rt ? 4 : 3;
    poolInfo.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_globalPool));

    // The single pipeline layout used by every pipeline in the engine:
    // set 0 = globals, set 1 = bindless, kPushConstantBytes (128) of push constants.
    VkDescriptorSetLayout sets[2] = {m_globalSetLayout, m_bindless.layout()};
    VkPushConstantRange push{VK_SHADER_STAGE_ALL, 0, kPushConstantBytes};
    VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plInfo.setLayoutCount = 2;
    plInfo.pSetLayouts = sets;
    plInfo.pushConstantRangeCount = 1;
    plInfo.pPushConstantRanges = &push;
    VK_CHECK(vkCreatePipelineLayout(dev, &plInfo, nullptr, &m_pipelineLayout));
}

void Renderer::createFrameSlots()
{
    VkDevice dev = m_device.handle();
    for (FrameSlot& s : m_slots) {
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = m_device.graphicsFamily();
        VK_CHECK(vkCreateCommandPool(dev, &poolInfo, nullptr, &s.pool));
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = s.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(dev, &alloc, &s.cmd));

        VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(dev, &semInfo, nullptr, &s.imageAvailable));
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(dev, &fenceInfo, nullptr, &s.inFlight));

        if (m_device.properties().limits.timestampComputeAndGraphics) {
            VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            q.queryType = VK_QUERY_TYPE_TIMESTAMP;
            q.queryCount = kMaxTimestamps;
            VK_CHECK(vkCreateQueryPool(dev, &q, nullptr, &s.timestamps));
            m_timestampPeriodNs = m_device.properties().limits.timestampPeriod;
        }

        s.globals = m_device.createBuffer(sizeof(FrameGlobals), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                          MemoryUsage::CpuToGpu, "FrameGlobals");
        s.lights = m_device.createBuffer(sizeof(LightBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                         MemoryUsage::CpuToGpu, "LightBuffer");
        s.materials = m_device.createBuffer(sizeof(GpuMaterial) * kMaxMaterials, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                            MemoryUsage::CpuToGpu, "MaterialBuffer");
        s.decals = m_device.createBuffer(sizeof(DecalBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                         MemoryUsage::CpuToGpu, "DecalBuffer");

        VkDescriptorSetAllocateInfo setAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        setAlloc.descriptorPool = m_globalPool;
        setAlloc.descriptorSetCount = 1;
        setAlloc.pSetLayouts = &m_globalSetLayout;
        VK_CHECK(vkAllocateDescriptorSets(dev, &setAlloc, &s.set));

        writeDescriptors(dev, s.set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{s.globals.handle, 0, VK_WHOLE_SIZE}});
        writeDescriptors(dev, s.set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                         {{s.lights.handle, 0, VK_WHOLE_SIZE}, {s.materials.handle, 0, VK_WHOLE_SIZE}});
        writeDescriptors(dev, s.set, 14, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{s.decals.handle, 0, VK_WHOLE_SIZE}});
    }
}

void Renderer::createShadowMaps()
{
    m_settings.maxShadowedDirectionalLights = std::min(m_settings.maxShadowedDirectionalLights, kMaxDirectionalLights);
    m_settings.cascadeCount = std::clamp(m_settings.cascadeCount, 1u, kMaxCascades);
    const uint32_t dirViews = kMaxDirectionalLights * kMaxCascades;
    m_settings.maxShadowedPointLights = std::min(m_settings.maxShadowedPointLights, (kMaxShadowViews - dirViews - 2) / 6); // (- 2: kSkyVisibilityView, kProbeCaptureView)

    GraphTextureDesc dir;
    dir.format = kShadowFormat;
    dir.width = dir.height = m_settings.directionalShadowResolution;
    // (+ 1: the sky visibility map, ShadowSetup::buildSkyView)
    dir.layers = m_settings.maxShadowedDirectionalLights * m_settings.cascadeCount + 1;
    dir.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    dir.perLayerViews = true;

    GraphTextureDesc point;
    point.format = kShadowFormat;
    point.width = point.height = m_settings.pointShadowResolution;
    point.layers = 6 * std::max(1u, m_settings.maxShadowedPointLights);
    point.viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    point.perLayerViews = true;

    if (m_dirShadowMap == kNoTexture) {
        m_dirShadowMap = m_graph->createTexture("DirShadowMap", dir);
        m_pointShadowMap = m_graph->createTexture("PointShadowMap", point);
    } else {
        m_graph->recreateTexture(m_dirShadowMap, dir);
        m_graph->recreateTexture(m_pointShadowMap, point);
    }
    m_shadowSetup.forget();
    // Clear to "far" and make them sampleable even before the first shadow pass.
    m_graph->initializeDepth(m_dirShadowMap, 1.0f);
    m_graph->initializeDepth(m_pointShadowMap, 1.0f);
}

void Renderer::writeShadowDescriptors()
{
    VkSampler cmp = m_samplers.get(SamplerType::ShadowCompare);
    VkSampler plain = m_samplers.get(SamplerType::NearestClamp); // (not every GPU filters depth formats)
    for (FrameSlot& s : m_slots) {
        writeDescriptors(m_device.handle(), s.set, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {},
                         {{cmp, m_graph->get(m_dirShadowMap).image.view, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL},
                          {cmp, m_graph->get(m_pointShadowMap).image.view, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL}});
        writeDescriptors(m_device.handle(), s.set, 17, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {},
                         {{plain, m_graph->get(m_dirShadowMap).image.view, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL}});
    }
}

void Renderer::writeInstanceDescriptors()
{
    for (uint32_t slot = 0; slot < Device::kFramesInFlight; ++slot) {
        writeDescriptors(m_device.handle(), m_slots[slot].set, 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                         {{m_instances->instanceBuffer(), 0, VK_WHOLE_SIZE},
                          {m_instances->visibleBuffer(), 0, VK_WHOLE_SIZE},
                          {m_instances->commandBuffer(), 0, VK_WHOLE_SIZE},
                          {m_instances->groupBuffer(slot), 0, VK_WHOLE_SIZE},
                          {m_instances->viewBuffer(slot), 0, VK_WHOLE_SIZE}});
    }
}

std::shared_ptr<InstanceGroup> Renderer::createInstanceGroup(InstanceGroupDesc desc, uint32_t capacity)
{
    return m_instances->createGroup(std::move(desc), capacity);
}

uint32_t Renderer::instanceRoom() const
{
    return m_instances->largestFreeRun();
}

uint32_t Renderer::reclaimInstanceRoom()
{
    m_device.waitIdle();
    m_device.flushDeletions();
    return m_instances->largestFreeRun();
}

void Renderer::createDefaults()
{
    m_white = Texture::solid(*this, 255, 255, 255, 255, true, "white");
    m_black = Texture::solid(*this, 0, 0, 0, 255, true, "black");
    m_flatNormal = Texture::solid(*this, 128, 128, 255, 255, false, "flatNormal");
    m_bindless.setFallback(m_white->image().view, m_samplers.get(SamplerType::LinearRepeat));

    ShaderDesc standard;
    standard.name = "Standard";
    standard.depthFragment = "depth_prepass.frag";
    standard.probeCapture = true; // (the opaque variants below: reflection probes see them)
    m_builtinShaders[size_t(BuiltinShader::Standard)] = createShader(standard);

    ShaderDesc cutout = standard;
    cutout.name = "StandardCutout";
    cutout.cull = CullMode::None;
    cutout.queue = RenderQueue::AlphaTest;
    cutout.shadowFragment = "shadow_cutout.frag"; // shadows with holes (leaves, fences)
    cutout.shadowPointFragment = "shadow_point_cutout.frag";
    m_builtinShaders[size_t(BuiltinShader::StandardCutout)] = createShader(cutout);

    ShaderDesc transparent = standard;
    transparent.name = "StandardTransparent";
    transparent.blend = BlendMode::AlphaBlend;
    transparent.depthWrite = false;
    transparent.castShadows = false;
    transparent.queue = RenderQueue::Transparent;
    m_builtinShaders[size_t(BuiltinShader::StandardTransparent)] = createShader(transparent);

    // Blended onto the ground, with the opaque scene (StandardMaterial::Mode::Ground).
    ShaderDesc ground = transparent;
    ground.name = "StandardGround";
    ground.queue = RenderQueue::Ground;
    ground.rayTracing = RayTracedSurface::None;
    ground.depthBias = 1.0f; // (a mesh decal may lie exactly in the surface)
    m_builtinShaders[size_t(BuiltinShader::StandardGround)] = createShader(ground);

    ShaderDesc unlit = standard;
    unlit.name = "Unlit";
    unlit.fragment = "unlit.frag";
    unlit.depthFragment.clear();
    unlit.probeCapture = false;
    unlit.castShadows = false;
    m_builtinShaders[size_t(BuiltinShader::Unlit)] = createShader(unlit);

    ShaderDesc impostor = standard;
    impostor.name = "Impostor";
    impostor.vertex = "impostor.vert";
    impostor.fragment = "impostor.frag";
    impostor.depthFragment = "impostor_prepass.frag";
    impostor.probeCapture = true; // (impostor.vert turns the card to the probe's point in a capture)
    impostor.shadowVertex = "impostor_shadow.vert";
    impostor.shadowFragment = "impostor_shadow.frag";
    impostor.cull = CullMode::None;
    impostor.queue = RenderQueue::AlphaTest;
    // Rays see the tree's real mesh (another LOD), never the billboard.
    impostor.rayTracing = RayTracedSurface::None;
    m_builtinShaders[size_t(BuiltinShader::Impostor)] = createShader(impostor);

    m_fallbackMaterial = createStandardMaterial();
    m_fallbackMaterial->setBaseColor({0.8f, 0.8f, 0.8f, 1.0f});
}

void Renderer::createDefaultPasses()
{
    m_graph->addPass<SkinningPass>();
    m_graph->addPass<InstanceCullPass>();
    m_graph->addPass<RayTracingPass>();
    m_graph->addPass<ShadowPass>();
    m_probePass = &m_graph->addPass<ReflectionProbePass>();
    m_graph->addPass<DepthPrepass>();
    m_graph->addPass<LightVisibilityPass>();
    m_graph->addPass<OpaquePass>();
    m_graph->addPass<OpaqueColorPass>();
    m_graph->addPass<TransparentPass>();
    m_graph->addPass<HiZPass>();
    m_graph->addPass<VelocityPass>();
    m_taaPass = &m_graph->addPass<TemporalAAPass>();
    m_graph->addPass<UpscalePass>();
    m_graph->addPass<CompositePass>();
    m_graph->addPass<HudlessPass>();
    m_graph->addPass<DisplayEncodePass>();
    m_graph->addPass<FrameGenerationPass>();
    m_graph->addPass<DebugLinePass>(); // ve::debug lines over the finished image
}

void Renderer::applySettings()
{
    m_device.waitIdle();
    createShadowMaps();
    writeShadowDescriptors();
    ++m_contentEpoch;
    m_swapchainDirty = true; // picks up vsync changes
}

void Renderer::createHeadlessTarget()
{
    m_headlessTarget = m_device.createImage({.format = displayFormat(),
                                             .extent = {m_swapchain.extent().width, m_swapchain.extent().height, 1},
                                             .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                             .debugName = "headless backbuffer"});
}

VkFormat Renderer::displayFormat() const
{
    if (!m_hdr) return m_swapchain.sdrFormat();
    return m_settings.headless ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : m_swapchain.format();
}

void Renderer::createSwapchain(VkExtent2D size)
{
    m_hdrAsked = m_settings.hdrOutput;
    m_hdrDisplay = {};
    // (A view inside another program's window is mixed with that program's own SDR picture.)
    bool want = m_hdrAsked && !m_settings.headless && !m_window->host();
    if (want) {
        m_hdrDisplay = queryHdrDisplay(*m_window);
        if (m_hdrDisplay.known && !m_hdrDisplay.on) want = false;
    }
    m_swapchain.create(m_device, size, m_settings.vsync, want);
    m_hdr = m_hdrAsked && (m_settings.headless || m_swapchain.hdr());
    m_hdrToldPeak = 0.0f;
    if (m_hdrAsked) log::info("Renderer: HDR: {}", hdrStatus());
}

void Renderer::updateHdrBackbuffer()
{
    GraphTextureDesc desc{.format = kSceneColorFormat, .outputSized = true, .sampler = SamplerType::NearestClamp};
    if (!m_hdr) {
        if (m_hdrBackbuffer == kNoTexture) return;
        desc.width = desc.height = 1; // (the graph keeps its textures: one that takes no room)
    }
    if (m_hdrBackbuffer == kNoTexture) m_hdrBackbuffer = m_graph->createTexture("HdrBackbuffer", desc);
    else if (m_hdr != (m_graph->get(m_hdrBackbuffer).desc.width == 0)) m_graph->recreateTexture(m_hdrBackbuffer, desc);
}

float Renderer::hdrPeak() const
{
    float peak = m_settings.hdrPeak;
    if (peak <= 0.0f) peak = m_hdrDisplay.peak >= 200.0f ? m_hdrDisplay.peak : 1000.0f;
    return std::clamp(peak, 200.0f, 10000.0f);
}

std::string Renderer::hdrStatus() const
{
    if (!m_hdrAsked) return "off";
    if (m_hdr) return std::format("{}, up to {:.0f} cd/m2", hdrLinear() ? "scRGB" : "HDR10", hdrPeak());
    if (m_window->host()) return "not in this view, the picture is SDR";
    if (m_hdrDisplay.known && !m_hdrDisplay.on) return "the display isn't in HDR mode, the picture is SDR";
    return "the display offers none, the picture is SDR";
}

void Renderer::onFocus()
{
    if (!m_hdrAsked || m_settings.headless || m_window->host()) return;
    const HdrDisplay now = queryHdrDisplay(*m_window);
    if (now.known && now.on != m_hdr) m_swapchainDirty = true;
}

bool Renderer::recreateSwapchain()
{
    const VkExtent2D size = m_window->drawableSize();
    if (size.width == 0 || size.height == 0) return false;
    m_device.waitIdle();
    m_latency.swapchainGone();
    m_swapchain.destroy(m_device);
    createSwapchain(size);
    updateHdrBackbuffer();
    m_presenter.takeOutOfDate(); // (it was about the old one)
    m_graph->resize(m_swapchain.extent());
    if (m_headlessTarget.handle) {
        m_device.destroyImage(m_headlessTarget);
        createHeadlessTarget();
    }
    m_swapchainDirty = false;
    return true;
}

// -----------------------------------------------------------------------------
// Resources
// -----------------------------------------------------------------------------

std::shared_ptr<Shader> Renderer::createShader(const ShaderDesc& desc)
{
    auto shader = std::make_shared<Shader>(*this, desc);
    std::erase_if(m_shaders, [](const std::weak_ptr<Shader>& w) { return w.expired(); });
    m_shaders.push_back(shader);
    // Compile what it will need now (behind a loading screen, usually), not
    // when it's first drawn.
    if (m_settings.asyncPipelines) shader->prewarm();
    return shader;
}

// -----------------------------------------------------------------------------
// Pipeline compiles
// -----------------------------------------------------------------------------

// One mesh pipeline being built on the job pool. The job writes only
// pipeline / error / milliseconds; the main thread reads them once
// handle.done(), and alone touches owner (null once the shader no longer
// wants the result: it's destroyed then).
struct PipelineJob {
    Shader* owner = nullptr;
    PassKind kind = PassKind::Forward;
    std::string name;
    jobs::Handle handle;
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::string error;
    float milliseconds = 0.0f;
    std::atomic<bool> started{false};              // (set by the job: queueing isn't compiling)
    std::chrono::steady_clock::time_point seenAt{}; // main thread: when it first saw `started`
    bool warned = false;                           // main thread: said that it is slow
};

// A compile running longer than this is named in the log: loading waits for it.
constexpr float kSlowCompileSeconds = 10.0f;
// The pipeline cache is written to disk after a compile longer than this,
// not only at shutdown: a run that is killed must not cost it again.
constexpr float kSaveCompileMs = 1000.0f;

namespace {
const char* passKindName(PassKind k)
{
    switch (k) {
    case PassKind::Forward: return "Forward";
    case PassKind::ShadowDirectional: return "Shadow";
    case PassKind::ShadowPoint: return "Point shadow";
    case PassKind::Wireframe: return "Wireframe";
    case PassKind::Capture: return "Probe capture";
    case PassKind::DepthPrepass: return "Depth pre-pass";
    case PassKind::ForwardAfterPrepass: return "Forward after pre-pass";
    case PassKind::Surface: return "Surface";
    case PassKind::SurfaceShade: return "Surface shading";
    default: return "?";
    }
}
} // namespace

void Renderer::requestPipeline(Shader& shader, PassKind kind)
{
    const size_t k = static_cast<size_t>(kind);
    const ShaderDesc& d = shader.desc();
    std::string name = (d.name.empty() || d.name == "unnamed" ? d.fragment : d.name) + " (" + passKindName(kind) + ")";
    auto build = [this, desc = d, kind](std::string& error) {
        try {
            return buildMeshPipeline(desc, kind);
        } catch (const std::exception& e) {
            error = e.what();
            return VkPipeline(VK_NULL_HANDLE);
        }
    };
    m_compileEvents.emit({CompileEvent::Type::Started, CompileEvent::What::Pipeline, name, 0.0f, uint32_t(m_pipelineJobs.size() + 1), {}});

    if (!m_settings.asyncPipelines) {
        const auto t0 = std::chrono::steady_clock::now();
        std::string error;
        shader.m_pipelines[k] = build(error);
        shader.m_failed[k] = !shader.m_pipelines[k];
        ++m_pipelinesCompiled;
        const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!error.empty()) log::error("Pipeline {}: {}", name, error);
        m_compileEvents.emit({error.empty() ? CompileEvent::Type::Finished : CompileEvent::Type::Failed, CompileEvent::What::Pipeline,
                              name, ms, uint32_t(m_pipelineJobs.size()), error});
        return;
    }
    auto job = std::make_shared<PipelineJob>();
    job->owner = &shader;
    job->kind = kind;
    job->name = std::move(name);
    // (vkCreateGraphicsPipelines and the pipeline cache are thread-safe; the
    // renderer waits for these jobs before it shuts down.)
    job->handle = jobs::submit([job = job.get(), build](const std::atomic<bool>&) {
        const auto t0 = std::chrono::steady_clock::now();
        job->started = true;
        job->pipeline = build(job->error);
        job->milliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    });
    shader.m_jobs[k] = job;
    m_pipelineJobs.push_back(std::move(job));
}

void Renderer::detachPipelineJobs(Shader& shader)
{
    for (auto& job : shader.m_jobs) {
        if (job) job->owner = nullptr;
        job.reset();
    }
}

void Renderer::finishPipelineJobs(bool wait)
{
    for (size_t i = 0; i < m_pipelineJobs.size();) {
        std::shared_ptr<PipelineJob> job = m_pipelineJobs[i];
        if (!wait && !job->handle.done()) {
            if (job->started && !job->warned) {
                const auto now = std::chrono::steady_clock::now();
                if (job->seenAt == std::chrono::steady_clock::time_point{}) job->seenAt = now;
                if (std::chrono::duration<float>(now - job->seenAt).count() >= kSlowCompileSeconds) {
                    job->warned = true;
                    log::warn("Pipeline {}: the GPU driver is still compiling it after {:.0f} s (loading waits for it)", job->name, kSlowCompileSeconds);
                }
            }
            ++i;
            continue;
        }
        job->handle.wait();
        m_pipelineJobs.erase(m_pipelineJobs.begin() + ptrdiff_t(i));
        if (!job->pipeline && job->error.empty()) job->error = "not built (the job pool shut down)";
        if (Shader* s = job->owner) {
            const size_t k = static_cast<size_t>(job->kind);
            s->m_jobs[k].reset();
            s->m_pipelines[k] = job->pipeline;
            s->m_failed[k] = !job->pipeline;
        } else if (job->pipeline) {
            destroyPipeline(job->pipeline); // (its shader changed or went away meanwhile)
        }
        ++m_pipelinesCompiled;
        if (job->warned) log::info("Pipeline {}: compiled in {:.1f} s", job->name, job->milliseconds / 1000.0f);
        m_unsavedCompileMs = std::max(m_unsavedCompileMs, job->milliseconds);
        if (!job->error.empty()) log::error("Pipeline {}: {}", job->name, job->error);
        m_compileEvents.emit({job->error.empty() ? CompileEvent::Type::Finished : CompileEvent::Type::Failed, CompileEvent::What::Pipeline,
                              job->name, job->milliseconds, uint32_t(m_pipelineJobs.size()), job->error});
    }
    // All built: keep the slow ones. (wait: shutting down or a test; Device::shutdown saves.)
    if (!wait && m_pipelineJobs.empty() && m_unsavedCompileMs >= kSaveCompileMs && m_cacheSave.done()) {
        m_unsavedCompileMs = 0.0f;
        m_cacheSave = jobs::submit([this](const std::atomic<bool>&) { m_device.savePipelineCache(); }, jobs::Lane::Background);
    }
}

void Renderer::waitForPipelines()
{
    finishPipelineJobs(true);
}

CompileStatus Renderer::compileStatus() const
{
    CompileStatus s;
    s.pipelinesPending = uint32_t(m_pipelineJobs.size());
    s.shadersPending = m_hotReload ? uint32_t(m_hotReload->compiling()) : 0u;
    s.pipelinesCompiled = m_pipelinesCompiled;
    return s;
}

std::shared_ptr<Material> Renderer::createMaterial(std::shared_ptr<Shader> shader)
{
    return std::make_shared<Material>(*this, std::move(shader));
}

std::shared_ptr<StandardMaterial> Renderer::createStandardMaterial(StandardMaterial::Mode mode)
{
    return std::make_shared<StandardMaterial>(*this, mode);
}

void Renderer::setGlobalParam(uint32_t index, const glm::vec4& value)
{
    if (index < kGlobalParamCount) m_globalParams[index] = value;
}

glm::vec4 Renderer::globalParam(uint32_t index) const
{
    return index < kGlobalParamCount ? m_globalParams[index] : glm::vec4(0.0f);
}

std::filesystem::path Renderer::findShader(const std::string& name) const
{
    // GPUs with ray tracing use a shader's ray-tracing variant where there is
    // one (`// @ve-ray-tracing` sources: cmake/Shaders.cmake).
    if (m_device.features().rayTracing) {
        for (const auto& dir : m_shaderDirs) {
            auto p = dir / (name + ".rt.spv");
            if (vfs::exists(p)) return p;
        }
    }
    for (const auto& dir : m_shaderDirs) {
        auto p = dir / (name + ".spv");
        if (vfs::exists(p)) return p; // (disk, or a packaged game's archive)
    }
    throw std::runtime_error("Shader not found: " + name + ".spv");
}

bool Renderer::hasShader(const std::string& name) const
{
    return std::any_of(m_shaderDirs.begin(), m_shaderDirs.end(), [&](const auto& dir) { return vfs::exists(dir / (name + ".spv")); });
}

VkShaderModule Renderer::loadShader(const std::string& name)
{
    return loadShaderModule(m_device.handle(), findShader(name));
}

VkPipeline Renderer::buildMeshPipeline(const ShaderDesc& desc, PassKind kind)
{
    VkDevice dev = m_device.handle();
    const auto binding = Vertex::binding();
    const auto attributes = Vertex::attributes();
    // ShaderDesc::depthBias = 1: more than what two meshes in one plane differ
    // by after their own transforms, hundreds of metres from the origin.
    constexpr float kSurfaceDepthBias = 200.0f, kSurfaceSlopeBias = 2.0f;

    PipelineBuilder b;
    b.layout(m_pipelineLayout);

    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE, tesc = VK_NULL_HANDLE, tese = VK_NULL_HANDLE;
    // Tessellated shaders (colour and wireframe passes; where the device can).
    auto addTessellation = [&] {
        if (desc.tessControl.empty() || desc.tessEvaluation.empty() || !m_device.features().tessellation) return;
        tesc = loadShader(desc.tessControl);
        tese = loadShader(desc.tessEvaluation);
        b.tessellation(tesc, tese);
    };
    if (kind == PassKind::Forward || kind == PassKind::ForwardAfterPrepass) {
        vert = loadShader(desc.vertex);
        frag = loadShader(kind == PassKind::Forward ? desc.fragment : desc.fragment + ".lv");
        const bool wire = desc.wireframe && m_device.features().fillModeNonSolid;
        // Reversed-Z: closer = larger depth, so the test is GREATER_OR_EQUAL.
        b.shaders(vert, frag);
        addTessellation();
        b.vertexInput({&binding, 1}, attributes)
            .cull(desc.cull)
            .polygonMode(wire ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL)
            .colorAttachment(kSceneColorFormat, desc.blend)
            // Opaque shaders also write the thin G-buffer; blended ones leave it alone.
            .colorAttachment(kSceneNormalFormat, BlendMode::Opaque, desc.queue < RenderQueue::Transparent && desc.blend == BlendMode::Opaque)
            .colorAttachment(kSceneAlbedoFormat, BlendMode::Opaque, desc.queue < RenderQueue::Transparent && desc.blend == BlendMode::Opaque)
            .depthAttachment(kDepthFormat)
            .depthTest(desc.depthTest, desc.depthWrite && kind == PassKind::Forward, VK_COMPARE_OP_GREATER_OR_EQUAL)
            .depthBias(kSurfaceDepthBias * desc.depthBias, kSurfaceSlopeBias * desc.depthBias);
    } else if (kind == PassKind::DepthPrepass) {
        vert = loadShader(desc.vertex);
        frag = loadShader(desc.depthFragment);
        b.shaders(vert, frag)
            .vertexInput({&binding, 1}, attributes)
            .cull(desc.cull)
            .colorAttachment(kSceneNormalFormat)
            .depthAttachment(kDepthFormat)
            .depthTest(true, true, VK_COMPARE_OP_GREATER_OR_EQUAL);
    } else if (kind == PassKind::Surface) {
        // The last one drawn stays, as when they are blended one over the
        // other (a river through a lake: two surfaces at one height, which a
        // depth test would mix pixel by pixel). surfaceFragment itself drops
        // what is behind the opaque scene. The depth is there to be read.
        vert = loadShader(desc.vertex);
        frag = loadShader(desc.surfaceFragment);
        b.shaders(vert, frag);
        addTessellation();
        b.vertexInput({&binding, 1}, attributes)
            .cull(desc.cull)
            .colorAttachment(kSurfaceDataFormat)
            .colorAttachment(kSurfaceMaterialFormat)
            .depthAttachment(kDepthFormat)
            .depthTest(true, true, VK_COMPARE_OP_ALWAYS);
    } else if (kind == PassKind::SurfaceShade) {
        // One triangle over the screen, within the transparent pass's rendering.
        vert = loadShader("fullscreen.vert");
        frag = loadShader(desc.surfaceShade);
        b.shaders(vert, frag)
            .cull(CullMode::None)
            .colorAttachment(kSceneColorFormat, desc.blend)
            .colorAttachment(kSceneNormalFormat, BlendMode::Opaque, false)
            .colorAttachment(kSceneAlbedoFormat, BlendMode::Opaque, false)
            .depthAttachment(kDepthFormat)
            .depthTest(false, false, VK_COMPARE_OP_ALWAYS);
    } else if (kind == PassKind::Capture) {
        // A reflection probe's cube face: the forward programs, drawn from
        // the probe's view (veViewProj) into its own small targets. The cube
        // faces' matrices have no Y flip, so the winding is the other way
        // round; standard depth, as the shadow maps.
        vert = loadShader(desc.vertex);
        frag = loadShader(desc.fragment);
        b.shaders(vert, frag)
            .vertexInput({&binding, 1}, attributes)
            .cull(desc.cull, VK_FRONT_FACE_CLOCKWISE)
            .colorAttachment(kSceneColorFormat, BlendMode::Opaque)
            .colorAttachment(kSceneNormalFormat, BlendMode::Opaque)
            .colorAttachment(kSceneAlbedoFormat, BlendMode::Opaque)
            .depthAttachment(kShadowFormat)
            .depthTest(true, true, VK_COMPARE_OP_LESS_OR_EQUAL);
    } else if (kind == PassKind::Wireframe) {
        // The shader's own vertex program (instancing, wind, impostor cards)
        // with a flat line colour, blended over SceneColor. Depth is tested,
        // never written; the depth bias set in drawWireframe pulls the lines
        // in front of the surface they were filled with (reversed-Z: + = nearer).
        vert = loadShader(desc.vertex);
        frag = loadShader("wireframe.frag");
        b.shaders(vert, frag);
        addTessellation();
        b.vertexInput({&binding, 1}, attributes)
            .cull(CullMode::None)
            .polygonMode(VK_POLYGON_MODE_LINE)
            .colorAttachment(kSceneColorFormat, BlendMode::AlphaBlend)
            .colorAttachment(kSceneNormalFormat, BlendMode::Opaque, false)
            .colorAttachment(kSceneAlbedoFormat, BlendMode::Opaque, false)
            .depthAttachment(kDepthFormat)
            .depthTest(true, false, VK_COMPARE_OP_GREATER_OR_EQUAL)
            .dynamicDepthBias(true);
    } else {
        // Shadow maps use standard depth (LESS). No culling: thin geometry
        // (leaves, open meshes) must still cast shadows from both sides.
        vert = loadShader(desc.shadowVertex);
        if (kind == PassKind::ShadowPoint) frag = loadShader(desc.shadowPointFragment);
        else if (!desc.shadowFragment.empty()) frag = loadShader(desc.shadowFragment); // e.g. alpha cutout
        b.shaders(vert, frag)
            .vertexInput({&binding, 1}, attributes)
            .cull(CullMode::None)
            .depthAttachment(kShadowFormat)
            .depthTest(true, true, VK_COMPARE_OP_LESS_OR_EQUAL)
            .dynamicDepthBias(true)
            .depthClamp(kind == PassKind::ShadowDirectional && m_device.features().depthClamp);
    }
    VkPipeline pipeline = b.build(dev);
    vkDestroyShaderModule(dev, vert, nullptr);
    if (frag) vkDestroyShaderModule(dev, frag, nullptr);
    if (tesc) vkDestroyShaderModule(dev, tesc, nullptr);
    if (tese) vkDestroyShaderModule(dev, tese, nullptr);
    return pipeline;
}

PipelineHandle::operator VkPipeline() const
{
    return m_renderer ? m_renderer->pipeline(*this) : VK_NULL_HANDLE;
}

VkPipeline Renderer::pipeline(const PipelineHandle& h) const
{
    return h.m_id != 0 && h.m_id <= m_rawPipelines.size() ? m_rawPipelines[h.m_id - 1].pipeline : VK_NULL_HANDLE;
}

PipelineHandle Renderer::createFullscreenPipeline(const FullscreenPipelineDesc& desc)
{
    return addRawPipeline({buildFullscreenPipeline(desc), false, desc, {}});
}

PipelineHandle Renderer::createComputePipeline(const std::string& shaderName)
{
    return addRawPipeline({buildComputePipeline(shaderName), true, {}, shaderName});
}

PipelineHandle Renderer::addRawPipeline(RawPipeline raw)
{
    PipelineHandle h;
    h.m_renderer = this;
    if (!m_freeRawPipelines.empty()) {
        h.m_id = m_freeRawPipelines.back();
        m_freeRawPipelines.pop_back();
        m_rawPipelines[h.m_id - 1] = std::move(raw);
    } else {
        m_rawPipelines.push_back(std::move(raw));
        h.m_id = static_cast<uint32_t>(m_rawPipelines.size());
    }
    return h;
}

void Renderer::destroyPipeline(PipelineHandle& h)
{
    if (h.m_renderer == this && h.m_id != 0 && h.m_id <= m_rawPipelines.size()) {
        RawPipeline& raw = m_rawPipelines[h.m_id - 1];
        destroyPipeline(raw.pipeline);
        raw = RawPipeline{};
        m_freeRawPipelines.push_back(h.m_id);
    }
    h = PipelineHandle{};
}

void Renderer::reloadShaders(const std::vector<std::string>& changed)
{
    // A ray-tracing variant ("standard.frag.rt") stands for its shader.
    std::vector<std::string> names = changed;
    for (const std::string& n : changed)
        if (n.size() > 3 && n.compare(n.size() - 3, 3, ".rt") == 0) names.push_back(n.substr(0, n.size() - 3));
    // ...and so does a light-visibility variant ("standard.frag.lv", "standard.frag.lv.rt").
    for (size_t i = 0, count = names.size(); i < count; ++i)
        if (const std::string n = names[i]; n.size() > 3 && n.compare(n.size() - 3, 3, ".lv") == 0) names.push_back(n.substr(0, n.size() - 3));
    auto has = [&](const std::string& n) { return !n.empty() && std::find(names.begin(), names.end(), n) != names.end(); };
    uint32_t rebuilt = 0;
    for (RawPipeline& raw : m_rawPipelines) {
        if (!raw.pipeline) continue;
        const bool hit = raw.compute ? has(raw.computeShader) : has(raw.fullscreen.fragment) || has(raw.fullscreen.vertex);
        if (!hit) continue;
        try {
            VkPipeline fresh = raw.compute ? buildComputePipeline(raw.computeShader) : buildFullscreenPipeline(raw.fullscreen);
            destroyPipeline(raw.pipeline);
            raw.pipeline = fresh;
            ++rebuilt;
        } catch (const std::exception& e) {
            log::error("Shader hot-reload: keeping the old pipeline: {}", e.what());
        }
    }
    for (const auto& w : m_shaders) {
        const auto shader = w.lock();
        if (!shader) continue;
        const ShaderDesc& d = shader->desc();
        if (has(d.vertex) || has(d.fragment) || has(d.tessControl) || has(d.tessEvaluation) || has("wireframe.frag") || has(d.shadowVertex) || has(d.shadowFragment) || has(d.shadowPointFragment) ||
            has(d.depthFragment) || has(d.surfaceFragment) || has(d.surfaceShade)) {
            shader->invalidate(); // rebuilt on next use
            ++rebuilt;
        }
    }
    ++m_contentEpoch;
    log::info("Shader hot-reload: {} pipeline(s) rebuilt", rebuilt);
}

VkPipeline Renderer::buildFullscreenPipeline(const FullscreenPipelineDesc& desc)
{
    VkDevice dev = m_device.handle();
    VkShaderModule vert = loadShader(desc.vertex);
    VkShaderModule frag = desc.fragment.empty() ? VK_NULL_HANDLE : loadShader(desc.fragment);
    PipelineBuilder b;
    b.shaders(vert, frag).layout(m_pipelineLayout).cull(CullMode::None);
    for (VkFormat f : desc.colorFormats) b.colorAttachment(f, desc.blend);
    if (desc.depthFormat != VK_FORMAT_UNDEFINED) {
        b.depthAttachment(desc.depthFormat).depthTest(true, desc.depthWrite, desc.depthCompare);
    }
    VkPipeline p = b.build(dev);
    vkDestroyShaderModule(dev, vert, nullptr);
    if (frag) vkDestroyShaderModule(dev, frag, nullptr);
    return p;
}

VkPipeline Renderer::buildComputePipeline(const std::string& shaderName)
{
    VkShaderModule module = loadShader(shaderName);
    VkPipeline p = ve::createComputePipeline(m_device.handle(), module, m_pipelineLayout);
    vkDestroyShaderModule(m_device.handle(), module, nullptr);
    return p;
}

void Renderer::destroyPipeline(VkPipeline pipeline)
{
    if (!pipeline) return;
    Device* device = &m_device;
    m_device.deferDestroy([device, pipeline] { vkDestroyPipeline(device->handle(), pipeline, nullptr); });
}

uint32_t Renderer::allocateMaterialSlot()
{
    if (!m_freeMaterials.empty()) {
        const uint32_t i = m_freeMaterials.back();
        m_freeMaterials.pop_back();
        return i;
    }
    if (m_materialHighWater >= kMaxMaterials) throw std::runtime_error("Too many materials");
    return m_materialHighWater++;
}

void Renderer::freeMaterialSlot(uint32_t index)
{
    // In-flight frames may still read this slot: recycle it later.
    m_device.deferDestroy([this, index] { m_freeMaterials.push_back(index); });
}

void Renderer::uploadMaterialsNow()
{
    // Both frame slots are rewritten, including one the GPU may still be
    // reading: wait for it first (load-time path: impostor baking).
    m_device.waitIdle();
    for (FrameSlot& s : m_slots) {
        std::memcpy(s.materials.mapped, m_materials.data(), sizeof(GpuMaterial) * m_materialHighWater);
    }
}

void Renderer::bindGlobalSets(VkCommandBuffer cmd)
{
    const FrameSlot& slot = m_slots[m_frameNumber % Device::kFramesInFlight];
    VkDescriptorSet sets[2] = {slot.set, m_bindless.set()};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 2, sets, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipelineLayout, 0, 2, sets, 0, nullptr);
}

// -----------------------------------------------------------------------------
// Drawing
// -----------------------------------------------------------------------------

VkCommandBuffer Renderer::beginSecondary(uint32_t frameSlot, uint32_t index)
{
    FrameSlot& slot = m_slots[frameSlot];
    VkDevice dev = m_device.handle();
    while (slot.workerPools.size() <= index) {
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = m_device.graphicsFamily();
        VkCommandPool pool = VK_NULL_HANDLE;
        VK_CHECK(vkCreateCommandPool(dev, &poolInfo, nullptr, &pool));
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        alloc.commandBufferCount = 1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VK_CHECK(vkAllocateCommandBuffers(dev, &alloc, &cb));
        slot.workerPools.push_back(pool);
        slot.workerCmds.push_back(cb);
    }
    VkCommandBuffer cb = slot.workerCmds[index];
    VkCommandBufferInheritanceInfo inherit{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    begin.pInheritanceInfo = &inherit;
    VK_CHECK(vkBeginCommandBuffer(cb, &begin));
    return cb;
}

void Renderer::addDrawStats(const RenderStats& s)
{
    m_frame.stats.drawCalls += s.drawCalls;
    m_frame.stats.shadowDrawCalls += s.shadowDrawCalls;
    m_frame.stats.triangles += s.triangles;
}

bool Renderer::parallelRecording() const
{
    static const bool envOff = [] {
        const char* e = std::getenv("VE_PARALLEL_RECORDING");
        return e && e[0] == '0';
    }();
    return m_settings.parallelRecording && !envOff;
}

void Renderer::drawItems(RenderContext& ctx, const std::vector<uint32_t>& indices, PassKind kind,
                         uint32_t viewIndex, uint32_t lightIndex, uint32_t flags)
{
    DrawState state;
    for (uint32_t idx : indices) drawItem(ctx, m_frame.items[idx], kind, viewIndex, lightIndex, flags, state);
}

void Renderer::drawItem(RenderContext& ctx, const DrawItem& item, PassKind kind, uint32_t viewIndex, uint32_t lightIndex,
                        uint32_t flags, DrawState& state)
{
    VkCommandBuffer cmd = ctx.cmd;
    const bool shadow = isShadowPass(kind);
    Shader& shader = item.material->shader();
    if (shadow && (!shader.desc().castShadows || !item.castShadows)) return;
    if (kind == PassKind::Capture && !capturable(shader.desc())) return;

    VkPipeline p = state.worker ? shader.readyPipeline(kind) : shader.pipeline(kind);
    if (!p) return; // (still compiling)
    if (p != state.pipeline) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
        state.pipeline = p;
    }
    if (item.mesh != state.mesh) {
        item.mesh->bind(cmd);
        state.mesh = item.mesh;
    }
    DrawPush push{};
    push.model = item.world;
    push.materialIndex = item.material->gpuIndex();
    push.viewIndex = viewIndex;
    push.lightIndex = lightIndex;
    push.flags = flags;
    vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_ALL, 0, sizeof(DrawPush), &push);
    vkCmdDrawIndexed(cmd, item.submesh->indexCount, 1, item.submesh->firstIndex, 0, 0);

    if (kind == PassKind::Wireframe || kind == PassKind::DepthPrepass || kind == PassKind::Surface) return; // (a second look at the same draws, or a debug overlay: not in the stats)
    RenderStats& stats = state.stats ? *state.stats : m_frame.stats;
    if (shadow) ++stats.shadowDrawCalls;
    else ++stats.drawCalls;
    stats.triangles += item.submesh->indexCount / 3;
}

namespace {
// Distance bands for the opaque order: 0 within 8 m, then doubling (8-16, 16-32...).
int distanceBand(float d)
{
    if (d < 8.0f) return 0;
    if (d >= 1e20f) return 1000; // anywhere (instance groups without bounds): after everything placed
    return std::min(30, int(std::log2(d / 8.0f)) + 1);
}

// Whether a material's surface can go through the depth pre-pass. Not where
// what it discards isn't what depth_prepass.frag works out: an alpha test on
// texture coordinates that parallax moves, or vertex opacity in the shaders
// that don't have it (their vertex alpha is occlusion).
bool materialPrepassable(const Material& m)
{
    const ShaderDesc& d = m.shader().desc();
    if (!prepassable(d)) return false;
    if (d.depthFragment != "depth_prepass.frag") return true; // (its own program, its own parameters)
    if (m.vector(1).w <= 0.0f) return true; // no alpha test
    if (m.vector(StandardMaterial::kGlassParam).z > 0.0f) return false;
    return d.fragment == "standard.frag" || m.vector(3).z <= 0.0f;
}
} // namespace

void Renderer::sortOpaque(bool prepass)
{
    // (Both pipelines or neither: until they are compiled the draw takes the plain forward one.)
    auto inPrepass = [&](const Material& m) {
        if (!prepass || !materialPrepassable(m)) return false;
        const VkPipeline depth = m.shader().pipeline(PassKind::DepthPrepass), shade = m.shader().pipeline(PassKind::ForwardAfterPrepass);
        return depth != VK_NULL_HANDLE && shade != VK_NULL_HANDLE;
    };
    std::vector<OpaqueDraw>& order = m_opaqueOrder;
    order.clear();
    for (uint32_t idx : m_frame.opaque) {
        const DrawItem& it = m_frame.items[idx];
        const Shader* shader = &it.material->shader();
        order.push_back({int(shader->desc().queue), distanceBand(it.distance), shader, it.distance, idx, false, inPrepass(*it.material)});
    }
    m_forwardScratch.clear();
    m_instances->forwardBatches(m_frame.camera, m_forwardScratch);
    for (const InstanceSystem::ForwardBatch& b : m_forwardScratch)
        order.push_back({b.queue, distanceBand(b.distance), b.shader, b.distance, b.batch, true, inPrepass(*b.material)});
    // Queue, then near bands first, then pipeline (fewer binds), then nearest first.
    std::sort(order.begin(), order.end(), [](const OpaqueDraw& a, const OpaqueDraw& b) {
        if (a.queue != b.queue) return a.queue < b.queue;
        if (a.band != b.band) return a.band < b.band;
        if (a.shader != b.shader) return a.shader < b.shader;
        return a.distance < b.distance;
    });
}

void Renderer::drawDepthPrepass(RenderContext& ctx)
{
    sortOpaque(true);
    m_prepassFrame = m_frame.frameNumber;
    DrawState state;
    for (const OpaqueDraw& d : m_opaqueOrder) {
        if (!d.prepass) continue;
        if (d.batch) m_instances->drawBatch(ctx, /*camera view*/ 0, PassKind::DepthPrepass, 0, d.index, state);
        else drawItem(ctx, m_frame.items[d.index], PassKind::DepthPrepass, 0, 0, 0, state);
    }
    for (ShadowCaster* caster : m_shadowCasters) caster->drawDepthPrepass(ctx);
}

void Renderer::drawOpaque(RenderContext& ctx)
{
    if (!depthPrepassDrawn()) sortOpaque(false);
    DrawState state;
    for (const OpaqueDraw& d : m_opaqueOrder) {
        const PassKind kind = d.prepass ? PassKind::ForwardAfterPrepass : PassKind::Forward;
        if (d.batch) m_instances->drawBatch(ctx, /*camera view*/ 0, kind, 0, d.index, state);
        else drawItem(ctx, m_frame.items[d.index], kind, 0, 0, 0, state);
    }
}

bool Renderer::wireframeActive() const
{
    return m_settings.wireframe && m_device.features().fillModeNonSolid;
}

void Renderer::drawWireframe(RenderContext& ctx)
{
    if (!wireframeActive()) return;
    // The same draws as drawOpaque (m_opaqueOrder, sorted there this frame),
    // as lines. Pipelines compile on first use, so lines appear a few frames
    // after the overlay is switched on.
    const Shader* impostor = m_builtinShaders[size_t(BuiltinShader::Impostor)].get();
    // Dynamic state: every wireframe pipeline takes it from here.
    vkCmdSetDepthBias(ctx.cmd, kWireframeDepthBias, 0.0f, kWireframeSlopeBias);
    DrawState state;
    for (const OpaqueDraw& d : m_opaqueOrder) {
        if (d.batch) {
            m_instances->drawBatch(ctx, 0, PassKind::Wireframe, 0, d.index, state);
        } else {
            const DrawItem& item = m_frame.items[d.index];
            const uint32_t colour = &item.material->shader() == impostor ? kWireframeImpostor : kWireframeMesh;
            drawItem(ctx, item, PassKind::Wireframe, 0, colour, 0, state);
        }
    }
}

// -----------------------------------------------------------------------------
// Frame
// -----------------------------------------------------------------------------

VkExtent2D Renderer::outputExtent() const
{
    if (m_capture.photoRendering()) {
        const Image& photo = m_capture.photoTarget();
        return {photo.extent.width, photo.extent.height};
    }
    return m_swapchain.extent();
}

VkExtent2D Renderer::renderExtent() const
{
    return m_graph->renderExtent();
}

bool Renderer::temporalAAActive() const
{
    if (!m_taaPass || !m_taaPass->enabled) return false;
    return m_activeUpscaler == ActiveUpscaler::Temporal || (m_settings.temporalAA && m_activeUpscaler == ActiveUpscaler::None);
}

VendorUpscaler* Renderer::vendorUpscaler(Upscaler upscaler)
{
    switch (upscaler) {
    case Upscaler::Dlss: return m_dlss.get();
    case Upscaler::Fsr: return m_fsr.get();
    case Upscaler::Xess: return m_xess.get();
    default: return nullptr;
    }
}

VendorUpscaler* Renderer::activeVendorUpscaler()
{
    switch (m_activeUpscaler) {
    case ActiveUpscaler::Dlss: return m_dlss.get();
    case ActiveUpscaler::Fsr: return m_fsr.get();
    case ActiveUpscaler::Xess: return m_xess.get();
    default: return nullptr;
    }
}

void Renderer::beginInput()
{
    if (!m_initialized) return;
    LowLatency mode = m_settings.lowLatency;
    if (m_generatedFrames > 0 && mode == LowLatency::Off) mode = LowLatency::On; // (frame generation adds a delay of its own)
    const VkFence last = m_frameNumber > 0 ? m_slots[(m_frameNumber - 1) % Device::kFramesInFlight].inFlight : VK_NULL_HANDLE;
    m_latency.frameStart(m_settings.headless ? VK_NULL_HANDLE : m_swapchain.handle(), mode, last, m_frameNumber + 1);
}

void Renderer::beginFrameGeneration(bool photo)
{
    uint32_t count = photo || m_loadingFrames ? 0 : m_settings.frameGeneration;
    if (count > 0 && !(FramePresenter::supported(m_device) && startUpscaler(Upscaler::Dlss))) count = 0;
    count = std::min({count, m_dlss->maxGeneratedFrames(), FramePresenter::kMaxGenerated});
    if (hdrLinear()) count = 0; // (it takes HDR10 only)
    if (count > 0) {
        if (!m_presenter.ready(m_swapchain, displayFormat(), count, !m_settings.headless)) {
            m_device.waitIdle();
            m_presenter.start(m_device, m_swapchain, m_latency, displayFormat(), count, !m_settings.headless);
            log::info("Renderer: frame generation on, {} frames between two", count);
        }
        m_frameImages = &m_presenter.acquire();
    } else {
        if (m_generatedFrames > 0) {
            m_device.waitIdle(); // (the swapchain is this thread's again)
            if (!photo && !m_loadingFrames && m_settings.frameGeneration == 0) { // switched off: free its memory
                m_presenter.stop();
                m_dlss->releaseFrameGeneration();
            }
        }
        m_frameImages = nullptr;
    }
    m_generatedFrames = count;
}

bool Renderer::render(Scene& scene, const Time& time)
{
    if (!m_initialized) return false;
    const VkExtent2D size = m_window->drawableSize();
    if (size.width == 0 || size.height == 0) return false;
    if (m_presenter.takeOutOfDate()) m_swapchainDirty = true;
    if (m_settings.hdrOutput != m_hdrAsked) m_swapchainDirty = true;
    if (m_swapchainDirty && !recreateSwapchain()) return false;
    if (m_hdr && m_hdrToldPeak != hdrPeak()) {
        m_hdrToldPeak = hdrPeak();
        std::lock_guard lock(m_latency.swapchainMutex()); // (the presenting thread uses it too)
        m_swapchain.setPeak(m_device, m_hdrToldPeak);
    }
    if (m_hotReload) {
        if (auto changed = m_hotReload->poll(); !changed.empty()) reloadShaders(changed);
    }
    finishPipelineJobs(false);

    const bool photo = m_capture.beginFrame(); // starts a requested photo capture
    m_hdrFrame = m_hdr && !photo;
    const bool offscreen = m_settings.headless || photo; // nothing to acquire or present
    const uint32_t slotIndex = static_cast<uint32_t>(m_frameNumber % Device::kFramesInFlight);
    FrameSlot& slot = m_slots[slotIndex];

    uint32_t imageIndex = 0;
    beginFrameGeneration(photo);
    if (!acquireFrame(slot, slotIndex, offscreen, imageIndex)) return false;
    prepareFrame(scene, time, slot, slotIndex, photo);
    m_latency.mark(LatencyControl::Marker::SimulationEnd, m_frameNumber + 1);
    m_latency.mark(LatencyControl::Marker::SubmitStart, m_frameNumber + 1);
    recordFrame(slot, slotIndex, imageIndex, photo, offscreen);
    submitFrame(slot, imageIndex, offscreen);

    m_prevViewProj = m_frame.camera.viewProjNoJitter;
    ++m_frameNumber;
    return true;
}

// Waits until the slot's previous frame is done on the GPU, then acquires the
// swapchain image to draw into (none when offscreen). False: skip this frame.
bool Renderer::acquireFrame(FrameSlot& slot, uint32_t slotIndex, bool offscreen, uint32_t& imageIndex)
{
    VkDevice dev = m_device.handle();
    const auto waitStart = std::chrono::steady_clock::now();
    VK_CHECK(vkWaitForFences(dev, 1, &slot.inFlight, VK_TRUE, UINT64_MAX));
    m_lastFenceWaitMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
    m_device.collectGarbage(m_frameNumber);
    m_instances->collectStats(slotIndex);
    readGpuTimings(slot);

    if (!offscreen && !m_frameImages) {
        const VkResult acquire = vkAcquireNextImageKHR(dev, m_swapchain.handle(), UINT64_MAX, slot.imageAvailable,
                                                       VK_NULL_HANDLE, &imageIndex);
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            m_swapchainDirty = true;
            return false;
        }
        if (acquire == VK_SUBOPTIMAL_KHR) m_swapchainDirty = true;
        else VK_CHECK(acquire);
    }
    VK_CHECK(vkResetFences(dev, 1, &slot.inFlight));
    return true;
}

// This slot's previous frame is finished: read back its pass timings.
void Renderer::readGpuTimings(FrameSlot& slot)
{
    if (!slot.timestamps || !slot.timestampsWritten || slot.timedPasses.empty()) return;
    std::vector<uint64_t>& ts = m_timestampScratch;
    ts.resize(std::min<size_t>(slot.timedPasses.size() * 2, kMaxTimestamps));
    if (vkGetQueryPoolResults(m_device.handle(), slot.timestamps, 0, static_cast<uint32_t>(ts.size()),
                              ts.size() * sizeof(uint64_t), ts.data(), sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        m_graph->applyTimings(ts, slot.timedPasses, m_timestampPeriodNs);
        const float total = static_cast<float>(ts.back() - ts.front()) * m_timestampPeriodNs * 1e-6f;
        m_lastGpuFrameMs = total;
        m_gpuFrameMs = m_gpuFrameMs * 0.9f + total * 0.1f;
    }
}

// CPU side: gather, cull, let passes prepare, upload the frame's buffers.
void Renderer::prepareFrame(Scene& scene, const Time& time, FrameSlot& slot, uint32_t slotIndex, bool photo)
{
    m_frame.scene = &scene;
    m_frame.deltaTime = time.deltaTime;
    m_frame.time = time.time;
    m_frame.frameNumber = m_frameNumber;
    updateUpscaling(photo);
    updateJitter(photo);
    m_graph->maxStage = photo || (m_capture.leavesOutInterface() && !m_loadingFrames) ? int(RenderStage::Overlay) : (1 << 30);
    m_graph->loadingFrame = m_loadingFrames;
    m_skinning->beginFrame(slotIndex);
    {
        VE_PROFILE("Gather scene");
        gatherScene(scene);
        fillGlobals(time);
    }
    {
        VE_PROFILE("Instances");
        m_instances->prepare(slotIndex, m_frame); // also assigns ShadowView::cullView
    }
    {
        VE_PROFILE("Ray tracing");
        // (The pass that builds the structures must run this frame, or nothing may trace.)
        const auto* rtPass = m_graph->findPass<RayTracingPass>();
        m_rayTracing->prepare(m_frame, slotIndex, rtPass && rtPass->enabled); // also sets m_frame.globals.rayTracing
        if (m_rayTracing->needsDescriptorWrite(slotIndex)) m_rayTracing->writeDescriptors(slot.set, slotIndex);
        m_instances->setRayTracedShadows(rayTracedShadowsActive());
    }
    {
        VE_PROFILE("Pass prepare");
        uint32_t shadowed = 0;
        for (uint32_t i = 0; i < m_frame.globals.lightCounts.x; ++i)
            if (m_lights->directional[i].shadow.x >= 0) shadowed = i + 1; // (LightVisibilityPass stores lights 0 and 1)
        const RenderPass* depthPass = m_graph->findPass<DepthPrepass>();
        const RenderPass* visibilityPass = m_graph->findPass<LightVisibilityPass>();
        m_prepassActive = m_settings.depthPrepass && shadowed <= 2 && !m_loadingFrames && depthPass && depthPass->enabled &&
                          visibilityPass && visibilityPass->enabled;
        m_graph->prepare(m_frame);
        m_instances->finishPrepare(); // (room for the draws passes added)
    }
    uploadFrameData(slot, slotIndex);
}

bool Renderer::startUpscaler(Upscaler which)
{
    VendorUpscaler* vendor = vendorUpscaler(which);
    if (!vendor) return false;
    const uint32_t bit = 1u << uint32_t(which);
    if (!(m_vendorTried & bit)) { // vendor runtimes start on first use
        m_vendorTried |= bit;
        if (!vendor->init(m_device, m_settings, executableDirectory())) {
            if (m_settings.upscaler == Upscaler::Auto) log::info("Renderer: {}", vendor->status());
            else log::warn("Renderer: {}; upscaling with temporal AA instead", vendor->status());
        }
    }
    return vendor->available();
}

Upscaler Renderer::chosenUpscaler()
{
    if (m_settings.upscaler != Upscaler::Auto) return m_settings.upscaler;
    if (m_autoUpscaler == Upscaler::Auto) {
        const uint32_t maker = m_device.properties().vendorID;
        // (Each runs best on its maker's GPUs, and DLSS on no other; FSR and XeSS run anywhere.)
        std::vector<Upscaler> order;
        if (maker == 0x10DE) order = {Upscaler::Dlss, Upscaler::Fsr, Upscaler::Xess};
        else if (maker == 0x8086) order = {Upscaler::Xess, Upscaler::Fsr};
        else order = {Upscaler::Fsr, Upscaler::Xess};
        m_autoUpscaler = Upscaler::Temporal;
        for (Upscaler u : order)
            if (startUpscaler(u)) {
                m_autoUpscaler = u;
                break;
            }
        log::info("Renderer: automatic upscaler: {}", m_autoUpscaler == Upscaler::Temporal ? "temporal AA" : vendorUpscaler(m_autoUpscaler)->name());
    }
    return m_autoUpscaler;
}

// Picks this frame's upscaler (RendererSettings::upscaler; none in photos, the
// Temporal fallback where DLSS is unavailable) and the render size, and resizes
// the graph's scene textures when it changed.
void Renderer::updateUpscaling(bool photo)
{
    const VkExtent2D out = outputExtent();
    auto scaled = [&](float scale) {
        scale = std::clamp(scale, 0.33f, 1.0f);
        return VkExtent2D{std::max(1u, uint32_t(std::lround(float(out.width) * scale))),
                          std::max(1u, uint32_t(std::lround(float(out.height) * scale)))};
    };
    ActiveUpscaler mode = ActiveUpscaler::None;
    VkExtent2D render = out;
    const Upscaler chosen = photo ? Upscaler::None : chosenUpscaler();
    if (chosen == Upscaler::Temporal) {
        mode = ActiveUpscaler::Temporal;
        // (Auto: the user chose a quality mode, not a scale.)
        render = scaled(m_settings.upscaler == Upscaler::Auto ? VendorUpscaler::defaultScale(m_settings.upscaleQuality) : m_settings.renderScale);
    } else if (VendorUpscaler* vendor = vendorUpscaler(chosen)) {
        if (startUpscaler(chosen)) {
            mode = chosen == Upscaler::Dlss  ? ActiveUpscaler::Dlss
                   : chosen == Upscaler::Fsr ? ActiveUpscaler::Fsr
                                             : ActiveUpscaler::Xess;
            render = vendor->renderExtent(out, m_settings.upscaleQuality);
        } else {
            mode = ActiveUpscaler::Temporal;
            render = scaled(VendorUpscaler::defaultScale(m_settings.upscaleQuality));
        }
    }
    const bool vendorMode = mode == ActiveUpscaler::Dlss || mode == ActiveUpscaler::Fsr || mode == ActiveUpscaler::Xess;
    const bool upscaling = vendorMode || render.width != out.width || render.height != out.height;
    if (upscaling && m_postColor == kNoTexture) {
        m_postColor = m_graph->createTexture("PostColor", {.format = kSceneColorFormat, .outputSized = true, .storage = true});
        m_postDepth = m_graph->createTexture("PostDepth", {.format = kDepthFormat, .outputSized = true,
                                                           .sampler = SamplerType::NearestClamp});
    }
    const VkExtent2D curRender = m_graph->renderExtent(), curOut = m_graph->screenExtent();
    if (curRender.width != render.width || curRender.height != render.height || curOut.width != out.width ||
        curOut.height != out.height) {
        m_device.waitIdle();
        m_graph->resize(out, render);
    }
    m_activeUpscaler = mode;
    m_upscaling = upscaling;
    m_rayReconstruction = mode == ActiveUpscaler::Dlss && m_settings.dlssRayReconstruction &&
                          m_dlss->supportsRayReconstruction() && m_rayTracing && m_rayTracing->active();
    // Textures as sharp as at the output size (rendering smaller would pick blurrier mips).
    m_textureLodBias = render.width < out.width ? std::log2(float(render.width) / float(out.width)) : 0.0f;
    // DLSS and FSR gather more detail than the pixels they output hold, given textures that have it.
    if (mode == ActiveUpscaler::Dlss || mode == ActiveUpscaler::Fsr) m_textureLodBias += std::clamp(m_settings.upscaleTextureBias, -1.5f, 0.0f);
}

// Sub-pixel camera offset: photo samples, or TAA's / DLSS's Halton positions
// (8 per output pixel's worth of render pixels: more while upscaling).
void Renderer::updateJitter(bool photo)
{
    // Halton (2, 3): evenly spread sub-pixel offsets for any sample count.
    auto halton = [](uint32_t i, uint32_t base) {
        float f = 1.0f, r = 0.0f;
        for (; i > 0; i /= base) {
            f /= float(base);
            r += f * float(i % base);
        }
        return r;
    };
    m_jitter = glm::vec2(0.0f);
    if (const uint32_t sample = photo ? m_capture.photoSample() : 0; sample > 0) { // 0 = photo warm-up
        m_jitter = glm::vec2(halton(sample, 2), halton(sample, 3)) - 0.5f;
    } else if (temporalAAActive() || m_activeUpscaler >= ActiveUpscaler::Dlss) { // no jitter without the resolve (TAA or a vendor upscaler)
        const VkExtent2D out = outputExtent(), render = renderExtent();
        const float ratio = float(out.width) / float(std::max(1u, render.width));
        const uint32_t phases = std::clamp(uint32_t(std::lround(8.0f * ratio * ratio)), 8u, 128u);
        const uint32_t k = uint32_t(m_frameNumber % phases) + 1u;
        m_jitter = glm::vec2(halton(k, 2), halton(k, 3)) - 0.5f;
    }
}

// Camera, draw items, lights and shadow views (SceneGatherer, ShadowSetup),
// then the point lights and decals binned into clusters (LightClusterer).
void Renderer::gatherScene(Scene& scene)
{
    SceneGatherer::Inputs in;
    in.extent = renderExtent();
    in.outputExtent = outputExtent();
    in.jitter = m_jitter;
    in.skinning = m_skinning.get();
    in.fallbackMaterial = m_fallbackMaterial.get();
    in.settings = &m_settings;
    in.shadows = &m_shadowSetup;
    in.statics = &m_staticBatcher;
    in.decals = &m_decals;
    in.parallel = parallelRecording();
    // (As RayTracingSystem::prepare will decide later this frame.)
    const auto* rtPass = m_graph->findPass<RayTracingPass>();
    in.rayTracedShadows = m_rayTracing && m_rayTracing->supported() && m_settings.rayTracing && m_settings.rayTracedShadows &&
                          rtPass && rtPass->enabled;
    const uint32_t pointLights = m_sceneGatherer.gather(scene, in, m_frame);
    if (m_probePass) // (may add a view to cull instances for)
        m_probePass->schedule(m_frame, [&scene](const ReflectionProbeBox& box) { return SceneGatherer::probeSurroundings(scene, box); });
    m_lightClusterer.build(m_frame.camera, *m_lights, pointLights, m_settings.clusteredLights);
    m_lightClusterer.buildDecals(m_frame.camera, *m_decalBuffer, m_frame.decalBoxes);
}

void Renderer::fillGlobals(const Time& time)
{
    const CameraData& cam = m_frame.camera;
    FrameGlobals& g = m_frame.globals;
    const VkExtent2D ext = renderExtent();
    g.view = cam.view;
    g.proj = cam.proj;
    g.viewProj = cam.viewProj;
    g.invView = glm::inverse(cam.view);
    g.invProj = glm::inverse(cam.proj);
    g.invViewProj = glm::inverse(cam.viewProj);
    // Unjittered: reprojection (TAA, temporal accumulators) maps to where a
    // point was, not to last frame's jittered sample of it.
    g.prevViewProj = m_frameNumber == 0 ? cam.viewProjNoJitter : m_prevViewProj;
    // How far the image moved: adding j to proj[2] moves NDC by -j * proj[2][3]
    // (= -j, as clip.w = -z), so content shifts by minus the jitter.
    g.jitter = glm::vec4(-m_jitter.x / float(ext.width), -m_jitter.y / float(ext.height), m_textureLodBias, 0.0f);
    const VkExtent2D out = outputExtent();
    g.outputSize = glm::vec4(float(out.width), float(out.height), 1.0f / float(out.width), 1.0f / float(out.height));
    g.cameraPosition = glm::vec4(cam.position, cam.nearPlane);
    g.cameraForward = glm::vec4(cam.forward, cam.farPlane);
    g.screenSize = glm::vec4(float(ext.width), float(ext.height), 1.0f / float(ext.width), 1.0f / float(ext.height));
    g.time = glm::vec4(time.time, time.deltaTime, float(m_frameNumber % 100000), time.realTime);
    g.ambientSky = glm::vec4(m_environment.ambientSky * m_environment.ambientIntensity, m_environment.skyEnvironmentAzimuth);
    g.ambientGround = glm::vec4(m_environment.ambientGround * m_environment.ambientIntensity,
                                m_environment.groundSunFraction);
    // Flags: 1 = cascade debug colours, 2 = veSampleGrad filters anisotropically
    // itself (software rasterisers), 4 = translucency off (veStandardTranslucency).
    g.lightCounts.w = (m_settings.debugCascades ? 1u : 0u) |
                      (m_settings.softwareAnisotropy && m_device.features().softwareRasterizer ? 2u : 0u) |
                      (m_settings.translucency ? 0u : 4u);
    g.shadowParams = glm::vec4(m_settings.shadowNormalBias, m_settings.shadowPcfRadius,
                               float(m_settings.directionalShadowResolution), float(m_settings.pointShadowResolution));
    g.builtinTextures = glm::uvec4(m_graph->sampled(m_sceneDepth), m_graph->sampled(m_sceneColor),
                                   m_graph->sampled(m_sceneNormal), m_environment.skyEnvironmentTexture);
    for (uint32_t i = 0; i < kGlobalParamCount; ++i) g.globalParams[i] = m_globalParams[i];
    for (int i = 0; i < 3; ++i) g.sunFilter[i] = m_sunFilter.rows[i];
    g.sunFilterMap.x = m_sunFilter.texture;
    m_groundLook.write(g);
    const float sceneWhite = std::clamp(m_settings.hdrSceneWhite, 80.0f, 500.0f);
    const float interfaceWhite = std::clamp(m_settings.hdrInterfaceWhite, 80.0f, 500.0f);
    g.display = m_hdrFrame ? glm::vec4(std::max(hdrPeak() / sceneWhite, 1.0f), sceneWhite / interfaceWhite, 1.0f, 0.0f)
                           : glm::vec4(1.0f, 1.0f, 0.0f, 0.0f);
}

void Renderer::GroundLook::write(FrameGlobals& g) const
{
    for (size_t i = 0; i < looks.size(); ++i) {
        g.groundTint[i] = looks[i].tint;
        g.groundGlow[i] = looks[i].glow;
    }
    g.groundLookWindow = glm::vec4(middle, size, 0.0f);
    g.groundLookMap.x = texture;
}

void Renderer::uploadFrameData(FrameSlot& slot, uint32_t slotIndex)
{
    std::memcpy(slot.globals.mapped, &m_frame.globals, sizeof(FrameGlobals));
    // The light buffer up to the used part of the cluster light lists.
    std::memcpy(slot.lights.mapped, m_lights.get(),
                offsetof(LightBuffer, clusterLights) + m_lightClusterer.usedWords() * sizeof(uint32_t));
    // Decals: header + clusters + the used decals, then the used index words.
    const DecalBuffer& db = *m_decalBuffer;
    auto* decalBytes = static_cast<unsigned char*>(slot.decals.mapped);
    std::memcpy(decalBytes, &db, offsetof(DecalBuffer, decals) + db.info.x * sizeof(GpuDecal));
    std::memcpy(decalBytes + offsetof(DecalBuffer, clusterDecals), db.clusterDecals,
                m_lightClusterer.usedDecalWords() * sizeof(uint32_t));
    // Only the materials that changed since this slot's buffer last got them.
    std::vector<std::pair<uint32_t, uint32_t>> materialRuns; // usually empty: no allocation
    m_materialDirty.take(slotIndex, materialRuns);
    for (const auto& [first, count] : materialRuns) {
        std::memcpy(static_cast<GpuMaterial*>(slot.materials.mapped) + first, &m_materials[first], sizeof(GpuMaterial) * count);
    }
}

void Renderer::recordFrame(FrameSlot& slot, uint32_t slotIndex, uint32_t imageIndex, bool photo, bool offscreen)
{
    VK_CHECK(vkResetCommandPool(m_device.handle(), slot.pool, 0));
    for (VkCommandPool p : slot.workerPools) VK_CHECK(vkResetCommandPool(m_device.handle(), p, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(slot.cmd, &begin));
    // Buffer uploads queued since the last flush (meshes, terrain nodes, skinning...) land first.
    m_device.flushUploads(slot.cmd);

    // The swapchain image's previous contents are irrelevant (UNDEFINED). Its
    // first use must wait for the acquire semaphore, which the submit below
    // waits on at COLOR_ATTACHMENT_OUTPUT, so the barrier chains from that stage.
    const bool headless = m_settings.headless;
    if (photo) {
        const Image& target = m_capture.photoTarget();
        m_graph->setImported(m_display, target.handle, target.view, target.format,
                             {target.extent.width, target.extent.height},
                             {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE});
    } else if (m_frameImages) {
        const Image& target = m_frameImages->rendered;
        m_graph->setImported(m_display, target.handle, target.view, target.format, {target.extent.width, target.extent.height},
                             {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE});
    } else if (headless) {
        m_graph->setImported(m_display, m_headlessTarget.handle, m_headlessTarget.view, m_headlessTarget.format,
                             {m_headlessTarget.extent.width, m_headlessTarget.extent.height},
                             {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE});
    } else {
        m_graph->setImported(m_display, m_swapchain.image(imageIndex), m_swapchain.view(imageIndex),
                             m_swapchain.format(), m_swapchain.extent(),
                             {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE});
    }

    if (slot.timestamps) vkCmdResetQueryPool(slot.cmd, slot.timestamps, 0, kMaxTimestamps);
    m_graph->setTimestampPool(slot.timestamps, kMaxTimestamps);

    RenderContext ctx;
    ctx.cmd = slot.cmd;
    ctx.renderer = this;
    ctx.graph = m_graph.get();
    ctx.frame = &m_frame;
    ctx.frameSlot = slotIndex;
    {
        VE_PROFILE("Record commands");
        m_graph->execute(ctx);
    }
    slot.timedPasses = m_graph->lastTimed();
    m_instances->recordReadback(slot.cmd, slotIndex);
    slot.timestampsWritten = slot.timestamps != VK_NULL_HANDLE;
    const bool readsWindow = !offscreen && !m_frameImages && m_capture.frameWanted() && m_swapchain.readable();
    m_graph->transition(slot.cmd, m_display, offscreen || m_frameImages || readsWindow ? Access::TransferSrc : Access::Present);
    if (m_frameImages && headless) { // the target captures read
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vk::imageBarrier(slot.cmd, m_headlessTarget.handle, range, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = m_headlessTarget.extent;
        vkCmdCopyImage(slot.cmd, m_frameImages->rendered.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_headlessTarget.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        vk::imageBarrier(slot.cmd, m_headlessTarget.handle, range, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    // Read the finished frame back: photo accumulation, a headless capture, or a frame somebody wants.
    FrameCapture::Source source;
    const auto from = [](const Image& image) { return FrameCapture::Source{image.handle, {image.extent.width, image.extent.height}, image.format}; };
    if (headless) source = from(m_headlessTarget);
    else if (m_frameImages) source = from(m_frameImages->rendered);
    else if (readsWindow) source = {m_swapchain.image(imageIndex), m_swapchain.extent(), m_swapchain.format()};
    m_capture.recordReadback(slot.cmd, headless, source, m_loadingFrames, std::clamp(m_settings.hdrSceneWhite, 80.0f, 500.0f));
    if (readsWindow) m_graph->transition(slot.cmd, m_display, Access::Present);
    VK_CHECK(vkEndCommandBuffer(slot.cmd));
}

void Renderer::submitFrame(FrameSlot& slot, uint32_t imageIndex, bool offscreen)
{
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = slot.imageAvailable;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    const bool direct = !offscreen && !m_frameImages; // into the swapchain, presented here
    const VkSemaphore finished = !direct ? VK_NULL_HANDLE : m_swapchain.renderFinished(imageIndex);
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = finished;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    if (m_frameImages) {
        signal.semaphore = m_presenter.timeline();
        signal.value = m_presenter.nextValue();
    }
    VkCommandBufferSubmitInfo cmdInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmdInfo.commandBuffer = slot.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = direct ? 1 : 0;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmdInfo;
    submit.signalSemaphoreInfoCount = direct || m_frameImages ? 1 : 0;
    submit.pSignalSemaphoreInfos = &signal;
    VkLatencySubmissionPresentIdNV latencyId{VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV};
    latencyId.presentID = m_frameNumber + 1;
    if (m_latency.active()) submit.pNext = &latencyId;
    const auto submitStart = std::chrono::steady_clock::now();
    VK_CHECK(vkQueueSubmit2(m_device.graphicsQueue(), 1, &submit, slot.inFlight));
    m_lastSubmitMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - submitStart).count();
    m_latency.mark(LatencyControl::Marker::SubmitEnd, m_frameNumber + 1);
    if (m_frameImages) {
        const auto* pass = m_graph->findPass<FrameGenerationPass>();
        m_presenter.submit(*m_frameImages, pass && pass->enabled ? pass->made() : 0, m_frameNumber + 1);
    }
    // Photo sample / headless capture: wait for this frame and read it.
    m_capture.endFrame(slot.inFlight, m_frameNumber);
    if (!direct) return;

    const VkSwapchainKHR sc = m_swapchain.handle();
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &finished;
    present.swapchainCount = 1;
    present.pSwapchains = &sc;
    present.pImageIndices = &imageIndex;
    VkPresentIdKHR id{VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
    id.swapchainCount = 1;
    id.pPresentIds = &latencyId.presentID;
    if (m_latency.active()) present.pNext = &id;
    m_latency.mark(LatencyControl::Marker::PresentStart, m_frameNumber + 1);
    ++m_presentedFrames;
    const auto presentStart = std::chrono::steady_clock::now();
    const VkResult pres = vkQueuePresentKHR(m_device.graphicsQueue(), &present);
    m_latency.mark(LatencyControl::Marker::PresentEnd, m_frameNumber + 1);
    m_lastSubmitMs += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - presentStart).count();
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) m_swapchainDirty = true;
    else VK_CHECK(pres);
}

} // namespace ve
