#pragma once

// =============================================================================
// Renderer - turns a Scene into pixels.
//
// Owns the GPU (Device), swapchain, bindless table, samplers, the global
// descriptor set + pipeline layout shared by all shaders, per-frame buffers,
// built-in shaders and the RenderGraph. Each frame (render()):
//
//   1. acquire: wait for the frame slot, acquire a swapchain image
//   2. prepare: gather camera / draw items / lights from the scene, cull,
//      sort (SceneGatherer; static renderers are batched once into instance
//      groups by StaticBatcher), shadow cascades + cube faces (ShadowSetup),
//      light + decal clusters (LightClusterer); let passes prepare(), upload
//      FrameGlobals/LightBuffer/DecalBuffer/MaterialBuffer
//   3. record the RenderGraph (FrameCapture reads the image back if asked)
//   4. submit, present
//
// The per-frame CPU work lives in those focused parts (members of Renderer);
// Renderer itself keeps the frame loop, the pipeline / material / shader
// registries and the GPU objects shared by every pass.
//
// See docs/01-architecture.md §5 for the full picture.
// =============================================================================

#include "ve/gfx/Bindless.hpp"
#include "ve/gfx/Device.hpp"
#include "ve/gfx/Samplers.hpp"
#include "ve/gfx/Swapchain.hpp"
#include "ve/render/Decals.hpp"
#include "ve/render/Dlss.hpp"
#include "ve/render/Fsr.hpp"
#include "ve/render/Xess.hpp"
#include "ve/render/FrameCapture.hpp"
#include "ve/render/FrameData.hpp"
#include "ve/render/FramePresenter.hpp"
#include "ve/render/Instancing.hpp"
#include "ve/render/Latency.hpp"
#include "ve/render/LightClusterer.hpp"
#include "ve/render/RayTracing.hpp"
#include "ve/render/ReflectionProbes.hpp"
#include "ve/render/SceneGatherer.hpp"
#include "ve/render/ShadowSetup.hpp"
#include "ve/render/StaticBatcher.hpp"
#include "ve/render/Skinning.hpp"
#include "ve/render/Material.hpp"
#include "ve/core/Event.hpp"
#include "ve/core/HdrDisplay.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/render/PipelineHandle.hpp"
#include "ve/render/ShaderHotReload.hpp"
#include "ve/render/RenderGraph.hpp"
#include "ve/render/RendererSettings.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <vector>

namespace ve {

/// One shader or pipeline compile starting or ending (Renderer::compileEvents()).
struct CompileEvent {
    /// Started, finished, or failed (see `error`).
    enum class Type { Started, Finished, Failed };
    /// A pipeline (driver compile of a shader for one pass kind) or a shader (GLSL recompiled by hot-reload).
    enum class What { Pipeline, Shader };
    Type type = Type::Started;  ///< See Type.
    What what = What::Pipeline;  ///< See What.
    std::string name;          ///< "standard.frag (Forward)", "bloom_up.frag"
    float milliseconds = 0.0f; ///< Finished / Failed: how long it took
    uint32_t pending = 0;      ///< compiles of this kind still running after this event
    std::string error;         ///< Failed
};

/// Compiles in progress (Renderer::compileStatus()), e.g. for a "Compiling shaders" note.
struct CompileStatus {
    uint32_t pipelinesPending = 0;  ///< Pipelines being built in the background.
    uint32_t shadersPending = 0;    ///< hot-reload GLSL compiles
    uint64_t pipelinesCompiled = 0; ///< since start
    /// Whether anything is compiling.
    bool busy() const { return pipelinesPending + shadersPending > 0; }
};


class Mesh;

/// What a run of draw calls has bound so far (pipeline, mesh buffers), so
/// draws recorded by different code (items, instance batches) skip rebinding.
struct DrawState {
    VkPipeline pipeline = VK_NULL_HANDLE; ///< Bound graphics pipeline.
    const Mesh* mesh = nullptr;           ///< Mesh whose vertex / index buffers are bound.
    /// Recording on a worker thread: pipelines are only looked up (never
    /// requested), and the draw counters go to `stats` (merged later).
    bool worker = false;
    RenderStats* stats = nullptr; ///< where draw counts go (null: the frame's)
};

class Renderer;
class Window;
class Scene;
class Texture;
class TemporalAAPass;
class Mesh;
struct Time;


/// Hemispherical ambient light. Effects (e.g. vfx::AtmospherePass) usually
/// drive this each frame from the sky.
struct Environment {
    glm::vec3 ambientSky{0.35f, 0.42f, 0.55f};  ///< Light from above (linear RGB).
    glm::vec3 ambientGround{0.18f, 0.15f, 0.12f};  ///< Light from below (linear RGB).
    float ambientIntensity = 1.0f;  ///< Multiplies both.
    /// Fraction of ambientGround that is sunlight bounced off the ground. Shaders
    /// scale that part by sun visibility (veAmbientGround), so objects don't get
    /// a warm "sunlit ground" glow once the sun is behind terrain.
    float groundSunFraction = 0.0f;
    /// Bindless index of the sky environment map, or kInvalidIndex (the
    /// default) for none: ambient light is then the two flat colours above.
    /// With one, shaders (veAmbient) take the light from above from it instead
    /// of ambientSky, by direction: diffuse light follows the surface normal,
    /// reflections follow the mirror direction and blur with roughness, so
    /// metal and smooth surfaces mirror a bright horizon and a dark zenith.
    /// The texture is a 2D atlas of kSkyEnvironmentLevels equal bands stacked
    /// top to bottom, sharpest first (band i is prefiltered for roughness
    /// i / (kSkyEnvironmentLevels - 1); the last one is the diffuse light). In
    /// a band, u = azimuth away from skyEnvironmentAzimuth (0 at u = 0, 180
    /// degrees at u = 1; the sky is taken to be the same on both sides of it)
    /// and v = elevation (zenith at the top of the band, horizon at the
    /// bottom). Texels are linear RGB radiance, already multiplied by
    /// ambientIntensity. vfx::AtmospherePass renders and sets it every frame.
    uint32_t skyEnvironmentTexture = 0xFFFFFFFFu;
    /// Compass direction the sky environment map's u = 0 faces (the sun's):
    /// radians, atan2(z, x) of the horizontal direction.
    float skyEnvironmentAzimuth = 0.0f;
};

/// Number of roughness bands in Environment::skyEnvironmentTexture (VE_SKY_ENV_LEVELS in ve.glsl).
constexpr uint32_t kSkyEnvironmentLevels = 6;

/// The renderer's own shaders (Renderer::builtinShader).
enum class BuiltinShader { Standard, StandardCutout, StandardTransparent, Unlit, Impostor, StandardGround, Count };

/// Something that draws its own geometry into the directional shadow cascades
/// (e.g. GrassPass). ShadowPass calls drawShadow() for every directional
/// cascade while that cascade's depth target is bound, after the scene's
/// meshes and instances. Register with Renderer::addShadowCaster.
class ShadowCaster {
public:
    virtual ~ShadowCaster() = default;
    /// Draws this caster's geometry into one cascade (its depth target is bound).
    virtual void drawShadow(RenderContext& ctx, const ShadowView& view) = 0;
    /// Draws its geometry into the depth pre-pass (SceneNormal and SceneDepth
    /// are bound; see PassKind::DepthPrepass), if it takes part. The default does not.
    virtual void drawDepthPrepass(RenderContext& ctx) { (void)ctx; }
};

/// The Vulkan renderer: device, swapchain, render graph, materials and
/// shaders, instancing, shadows, decals, frame capture. Engine::renderer();
/// main thread only. Rendering itself is RenderPasses on graph().
class Renderer {
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    /// Engine: creates the device, swapchain, built-in shaders and passes.
    void init(Window& window, const RendererSettings& settings, bool validation,
              std::vector<std::filesystem::path> shaderDirectories);
    /// Engine: waits for the GPU and destroys everything.
    void shutdown();

    /// Renders one frame of `scene` (returns false if nothing was drawn, e.g. minimized).
    bool render(Scene& scene, const Time& time);
    /// The window was resized: the swapchain is recreated next frame.
    void onResize() { m_swapchainDirty = true; }
    /// The window got the keyboard again: the player may have switched the
    /// system's HDR on or off meanwhile, which the picture then follows.
    void onFocus();

    // --- Access ---------------------------------------------------------------
    /// The Vulkan device (queues, memory, deferred destruction).
    Device& device() { return m_device; }
    /// The bindless descriptor tables (textures, buffers by index).
    Bindless& bindless() { return m_bindless; }
    /// The shared samplers.
    const Samplers& samplers() const { return m_samplers; }
    /// The render graph: add or find passes, create textures.
    RenderGraph& graph() { return *m_graph; }
    /// The swapchain (images, format, extent).
    const Swapchain& swapchain() const { return m_swapchain; }
    /// The pipeline layout every pipeline uses (bindless sets + push constants).
    VkPipelineLayout pipelineLayout() const { return m_pipelineLayout; }
    /// This frame's gathered data (camera, lights, draw items).
    const FrameData& frameData() const { return m_frame; }
    /// Draw counts of the last frame.
    const RenderStats& stats() const { return m_frame.stats; }
    /// GPU time per frame in ms (smoothed).
    float gpuFrameTimeMs() const { return m_gpuFrameMs; }
    float lastGpuFrameTimeMs() const { return m_lastGpuFrameMs; } ///< raw, latest read back
    float lastFenceWaitMs() const { return m_lastFenceWaitMs; }  ///< CPU time spent waiting for the GPU in render()
    float lastSubmitMs() const { return m_lastSubmitMs; }        ///< CPU time inside queue submit + present (driver)
    /// Bumped whenever cached GPU content may be stale (shadow maps recreated,
    /// shaders hot-reloaded). Passes that keep results across frames compare it.
    uint64_t contentEpoch() const { return m_contentEpoch; }
    /// The window it presents to.
    Window& window() { return *m_window; }

    /// The renderer's options (change, then applySettings() for shadows / vsync).
    RendererSettings& settings() { return m_settings; }
    /// Call after changing shadow counts/resolutions/vsync in settings().
    void applySettings();

    /// The ambient light (effects usually drive it from the sky).
    Environment& environment() { return m_environment; }
    /// Free-form vec4 globals visible to every shader as frame.globalParams[i].
    void setGlobalParam(uint32_t index, const glm::vec4& value);
    /// A value set with setGlobalParam.
    glm::vec4 globalParam(uint32_t index) const;
    /// Something that thins the sun's light (directional light 0) on its way to what is behind it: smoke. Every
    /// surface takes it into account (veSunFilter in ve_lighting.glsl).
    struct SunFilter {
        /// A map across the sun's light (bindless index, kInvalidIndex = none): r = optical depth, g = metres along the
        /// light where the middle of what thins it is, b = half its depth (m). It must be readable by shaders the
        /// whole frame.
        uint32_t texture = 0xFFFFFFFFu;
        glm::vec4 rows[3]{}; ///< World position (xyz, 1) to its u, its v, and metres along the light.
    };
    /// Sets what thins the sun's light, from the next frame on.
    void setSunFilter(const SunFilter& filter) { m_sunFilter = filter; }

    /// How stretches of ground look different from the rest (burnt, glowing, frozen): up to four areas, each with a
    /// strength per place. The terrain's and grass's shaders apply it (ve_ground.glsl).
    struct GroundLook {
        /// The strengths (bindless index, kInvalidIndex = none): one area per channel, 1 m a texel, the world wrapped
        /// around it. It must be readable by shaders the whole frame.
        uint32_t texture = 0xFFFFFFFFu;
        float size = 0.0f;       ///< Width of the map (m).
        glm::vec2 middle{0.0f};  ///< World x, z around which it holds; nothing further off than half its width.
        /// What one area does where its strength is 1.
        struct Look {
            glm::vec4 tint{0.0f};                   ///< The colour the ground takes on (linear), and how much of it (w).
            glm::vec4 glow{0.0f, 0.0f, 0.0f, 1.0f}; ///< Light it gives off (linear); w = how high grass stands there (1 = as ever).
        };
        std::array<Look, 4> looks{}; ///< By channel.
        /// Puts it into a frame that is being prepared.
        void write(FrameGlobals& globals) const;
    };
    /// Sets how the ground looks, from the next frame on.
    void setGroundLook(const GroundLook& look) { m_groundLook = look; }

    // --- Formats used by the built-in targets ----------------------------------
    /// Format of the HDR scene colour target.
    static constexpr VkFormat kSceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    /// Thin G-buffer written by opaque geometry: xyz = world normal, w = roughness
    /// (all zero where nothing was drawn). Used by screen-space effects (SSR, SSGI).
    static constexpr VkFormat kSceneNormalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    /// Third G-buffer target written by opaque geometry: rgb = base colour
    /// (sRGB-encoded in memory, linear when sampled), a = metallic (all zero
    /// where nothing was drawn). DLSS Ray Reconstruction builds its diffuse /
    /// specular albedo guides from it.
    static constexpr VkFormat kSceneAlbedoFormat = VK_FORMAT_R8G8B8A8_SRGB;
    /// Format of what a ShaderDesc::surfaceFragment writes to location 0 (its own data).
    static constexpr VkFormat kSurfaceDataFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    /// Format of what a ShaderDesc::surfaceFragment writes to location 1 (veSurfaceMaterial).
    static constexpr VkFormat kSurfaceMaterialFormat = VK_FORMAT_R8G8B8A8_UNORM;
    /// Format of the scene depth (reversed Z: 1 = near).
    static constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
    /// Format of the shadow maps.
    static constexpr VkFormat kShadowFormat = VK_FORMAT_D32_SFLOAT;

    // --- Resources ----------------------------------------------------------------
    /// A shader (pipeline state + GLSL programs) to make materials with; its pipelines start compiling now (async).
    std::shared_ptr<Shader> createShader(const ShaderDesc& desc);
    /// One of the renderer's built-in shaders.
    std::shared_ptr<Shader> builtinShader(BuiltinShader which) const { return m_builtinShaders[size_t(which)]; }
    /// A material using `shader` (its parameters in the global material buffer).
    std::shared_ptr<Material> createMaterial(std::shared_ptr<Shader> shader);
    /// GPU skinning of SkinnedMeshRenderers.
    SkinningSystem& skinning() { return *m_skinning; }
    /// Hardware ray tracing: the scene's acceleration structures (see RayTracing.hpp).
    RayTracingSystem& rayTracing() { return *m_rayTracing; }
    /// Whether directional shadows are ray traced this frame (GPU support,
    /// RendererSettings::rayTracing and rayTracedShadows).
    bool rayTracedShadowsActive() const
    {
        return m_rayTracing && m_rayTracing->active() && m_settings.rayTracedShadows;
    }
    /// Loading screens (Engine::beginLoading): frames draw only the UI over a
    /// cleared screen, plus the passes with runsWhileLoading.
    void setLoadingFrames(bool on, const glm::vec4& clearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f))
    {
        m_loadingFrames = on;
        m_loadingClear = clearColor;
    }
    /// Whether loading-screen frames are on.
    bool loadingFrames() const { return m_loadingFrames; }
    /// The loading screen's clear colour.
    const glm::vec4& loadingClearColor() const { return m_loadingClear; }
    /// Thousands of copies of a mesh, culled and drawn on the GPU (see Instancing.hpp).
    std::shared_ptr<InstanceGroup> createInstanceGroup(InstanceGroupDesc desc, uint32_t capacity);
    /// The biggest capacity createInstanceGroup can give a group now
    /// (instances; it throws beyond this). Systems that size their groups
    /// themselves (foliage) shrink to fit instead of failing.
    uint32_t instanceRoom() const;
    /// instanceRoom() after giving back the space of groups destroyed in the
    /// last frames (their release waits for the GPU: replacing big groups
    /// briefly needs room for both). Waits for the GPU to go idle: call it
    /// only between frames, when instanceRoom() is short.
    uint32_t reclaimInstanceRoom();
    /// The GPU instancing system (instance groups, culling).
    InstanceSystem& instances() { return *m_instances; }
    /// Static MeshRenderers batched into instance groups (RendererSettings::staticBatching).
    StaticBatcher& staticBatcher() { return m_staticBatcher; }
    /// Fire-and-forget decals (bullet holes, footprints): see Decals.hpp.
    /// Placed decals are DecalProjector components.
    DecalSystem& decals() { return m_decals; }
    /// Registers something that draws into the directional shadow cascades.
    void addShadowCaster(ShadowCaster* caster) { m_shadowCasters.push_back(caster); }
    /// Unregisters a shadow caster.
    void removeShadowCaster(ShadowCaster* caster) { std::erase(m_shadowCasters, caster); }
    /// Every registered shadow caster.
    const std::vector<ShadowCaster*>& shadowCasters() const { return m_shadowCasters; }
    /// The material used when a mesh has none (plain light grey standard material).
    Material* fallbackMaterial() const { return m_fallbackMaterial.get(); }
    /// A material with the standard PBR shader for `mode` (opaque, cutout, transparent).
    std::shared_ptr<StandardMaterial> createStandardMaterial(StandardMaterial::Mode mode = StandardMaterial::Mode::Opaque);
    /// A 1x1 white texture (multiplies to no change).
    const std::shared_ptr<Texture>& whiteTexture() const { return m_white; }
    /// A 1x1 black texture.
    const std::shared_ptr<Texture>& blackTexture() const { return m_black; }
    /// A 1x1 flat normal map.
    const std::shared_ptr<Texture>& flatNormalTexture() const { return m_flatNormal; }

    /// Finds `<name>.spv` in the shader directories and creates a module.
    /// The caller destroys it (vkDestroyShaderModule) after building pipelines.
    VkShaderModule loadShader(const std::string& name);
    /// The `.spv` file for a shader name in the shader directories; throws if missing.
    std::filesystem::path findShader(const std::string& name) const;
    /// Whether the shader directories have `<name>.spv` (e.g. "grass.frag.lv": is there a light-visibility variant).
    bool hasShader(const std::string& name) const;

    /// Builds a pipeline that draws a full-screen triangle with `fragment`
    /// (uses the built-in fullscreen.vert). Optional depth test against a
    /// read-only depth attachment (e.g. sky drawn only where depth == far).
    struct FullscreenPipelineDesc {
        std::string fragment;  ///< Fragment shader name ("bloom_down.frag"); empty = depth only.
        std::vector<VkFormat> colorFormats;  ///< Formats of the colour attachments it writes.
        BlendMode blend = BlendMode::Opaque;  ///< Blending of the colour attachments.
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;  ///< Depth attachment format (UNDEFINED = none).
        VkCompareOp depthCompare = VK_COMPARE_OP_ALWAYS;  ///< Depth test against that attachment.
        bool depthWrite = false;  ///< Also write depth to it (else read only).
        std::string vertex = "fullscreen.vert";  ///< Vertex shader (no vertex buffer): for a pass that covers only part of its target.
    };
    /// A full-screen pipeline (see FullscreenPipelineDesc); rebuilt on shader hot-reload.
    PipelineHandle createFullscreenPipeline(const FullscreenPipelineDesc& desc);
    /// Compute pipeline using the global layout.
    PipelineHandle createComputePipeline(const std::string& shaderName);
    /// Destroys a pipeline once the GPU is done with it.
    void destroyPipeline(VkPipeline pipeline);
    void destroyPipeline(PipelineHandle& pipeline); ///< also resets the handle
    /// The current VkPipeline behind a handle (null if destroyed).
    VkPipeline pipeline(const PipelineHandle& h) const;

    /// Rebuilds every pipeline that uses one of these shaders (e.g.
    /// "bloom_up.frag"); called by the shader hot-reload watcher. Pipelines
    /// whose rebuild fails keep the old version.
    void reloadShaders(const std::vector<std::string>& names);
    /// The shader hot-reload watcher (null when off).
    ShaderHotReload* shaderHotReload() { return m_hotReload.get(); }

    /// Draws `items[indices]` with each material's pipeline for `kind`.
    /// Used by the built-in passes; handy for custom geometry passes too.
    void drawItems(RenderContext& ctx, const std::vector<uint32_t>& indices, PassKind kind,
                   uint32_t viewIndex = 0, uint32_t lightIndex = 0, uint32_t flags = 0);
    /// Draws one item (skipped if it doesn't belong in `kind`, e.g. a non-caster in a shadow pass).
    /// @param state what's bound so far (shared across a run of draws).
    void drawItem(RenderContext& ctx, const DrawItem& item, PassKind kind, uint32_t viewIndex, uint32_t lightIndex, uint32_t flags,
                  DrawState& state);
    /// A secondary command buffer for recording part of a pass on another
    /// thread, begun (one-time submit, may contain whole rendering instances).
    /// `index` picks its command pool: never record two buffers with the
    /// same index at the same time. Valid until this frame slot comes round
    /// again; run it from the pass with vkCmdExecuteCommands.
    VkCommandBuffer beginSecondary(uint32_t frameSlot, uint32_t index);
    /// Adds draw counts recorded on worker threads to this frame's stats.
    void addDrawStats(const RenderStats& s);
    /// Whether passes may record in parallel (RendererSettings::parallelRecording, VE_PARALLEL_RECORDING=0 turns it off).
    bool parallelRecording() const;
    /// The opaque pass's draws: the camera's opaque items and the instance
    /// batches merged in one order: render queue, then nearest first in
    /// distance bands (8, 16, 32 m...), then by pipeline within a band. Near
    /// buildings (static batches) and near terrain occlude what's behind them
    /// whichever path draws them.
    void drawOpaque(RenderContext& ctx);
    /// The depth pre-pass's draws (RendererSettings::depthPrepass): drawOpaque's,
    /// nearest first, of the materials that can take part, depth only. Call it
    /// before drawOpaque in a frame; drawOpaque then shades those over this depth.
    void drawDepthPrepass(RenderContext& ctx);
    /// Whether drawDepthPrepass ran this frame: SceneDepth is already cleared and filled.
    bool depthPrepassDrawn() const { return m_prepassFrame == m_frame.frameNumber; }
    /// Whether this frame has a depth pre-pass and with it LightVisibilityPass:
    /// RendererSettings::depthPrepass, unless more than two directional lights
    /// cast shadows (it stores two). Known before the passes are declared.
    bool depthPrepassActive() const { return m_prepassActive; }
    /// The wireframe overlay is on (RendererSettings::wireframe) and the GPU
    /// can draw lines from triangles (fillModeNonSolid).
    bool wireframeActive() const;
    /// Draws drawOpaque's draws again as lines over them (PassKind::Wireframe,
    /// wireframe.frag), within the same rendering. Call right after
    /// drawOpaque; nothing when !wireframeActive().
    void drawWireframe(RenderContext& ctx);

    // --- Engine internal ------------------------------------------------------------
    /// Builds a material shader's pipeline for one pass kind (thread-safe; requestPipeline schedules it).
    VkPipeline buildMeshPipeline(const ShaderDesc& desc, PassKind kind);

    // ---- Compiles (for "compiling shaders..." UI) ----
    /// Pipelines: a shader's first use per pass kind, built by the driver
    /// (async: RendererSettings::asyncPipelines). Shaders: GLSL recompiled by
    /// shader hot-reload (development builds).
    CompileStatus compileStatus() const;
    /// Started / Finished / Failed per compile, on the main thread (async ones
    /// finish at the start of a later frame).
    Event<const CompileEvent&>& compileEvents() { return m_compileEvents; }
    /// Blocks until every pipeline compile in flight is done (screenshots, tests).
    void waitForPipelines();
    /// (Shader's side: starts building one of its pipelines; drops its jobs.)
    void requestPipeline(Shader& shader, PassKind kind);
    /// Drops a shader's in-flight pipeline jobs (their results are destroyed when done).
    void detachPipelineJobs(Shader& shader);
    /// Material: reserves a slot in the global material buffer.
    uint32_t allocateMaterialSlot();
    /// Material: frees its slot.
    void freeMaterialSlot(uint32_t index);
    /// A material slot's GPU data (writing it doesn't mark it for upload: use Material::data()).
    GpuMaterial& materialData(uint32_t index) { return m_materials[index]; }
    /// Marks a material slot for upload.
    void markMaterialDirty(uint32_t index) { m_materialDirty.mark(index); }
    /// Binds the global descriptor sets (frame data, bindless) for a command buffer.
    void bindGlobalSets(VkCommandBuffer cmd);
    /// Copies all material parameters to the GPU now (normally done per frame);
    /// for GPU work at load time that reads materials, e.g. impostor baking.
    void uploadMaterialsNow();
    /// Frames rendered so far.
    uint64_t frameNumber() const { return m_frameNumber; }
    /// Headless only: write the next rendered frame to a PNG (tests / CI).
    /// Env: VE_CAPTURE=out.png [VE_CAPTURE_FRAME=N, default 150].
    void requestCapture(const std::string& pngPath) { m_capture.requestCapture(pngPath); }

    using FramePixels = ve::FramePixels; ///< see FrameCapture.hpp
    /// Gives the next frame that is drawn to `done`, as the window shows it and at its size, in the
    /// middle of the frame loop (don't draw or destroy anything there). Waits for the GPU once.
    /// Frames of a loading screen or a photo aren't meant; nothing comes while the window is minimized.
    /// A second request before the first is served replaces it.
    /// @param interface with what lies over the scene: the game's own interface, the editor's gizmo
    void readFrame(std::function<void(FramePixels)> done, bool interface = true) { m_capture.requestFrame(std::move(done), interface); }

    // --- Photo capture -------------------------------------------------------------
    /// Renders the next frames offscreen at width x height (0 = the window's
    /// size), moving the camera by a sub-pixel amount each frame and averaging
    /// `samples` frames (in linear colour, after `warmupFrames` that let temporal
    /// effects settle), then writes a PNG. Anti-aliases edges and converges the
    /// noisy effects (fog, clouds, SSGI). The UI (RenderStage::Overlay) is left
    /// out. Each frame waits for the GPU and the window isn't updated meanwhile.
    using PhotoCaptureSettings = ve::PhotoCaptureSettings; ///< see FrameCapture.hpp
    /// Starts a photo capture (see above).
    void beginPhotoCapture(const PhotoCaptureSettings& settings) { m_capture.beginPhoto(settings); }
    /// Whether a photo capture is running.
    bool photoCaptureActive() const { return m_capture.photoActive(); }
    /// Progress of the photo capture (0..1).
    float photoCaptureProgress() const { return m_capture.photoProgress(); }
    const std::string& lastPhotoPath() const { return m_capture.lastPhotoPath(); } ///< empty until one was written
    /// The output size: the window, or a photo being captured. Post-processing,
    /// the backbuffer and the UI work at it.
    VkExtent2D outputExtent() const;
    /// The size the scene is rendered at: outputExtent() scaled down while
    /// upscaling (RendererSettings::upscaler), otherwise the same.
    VkExtent2D renderExtent() const;

    // --- Upscaling (RendererSettings::upscaler) ---------------------------------------
    /// What resolves / upscales the scene this frame.
    enum class ActiveUpscaler {
        None,     ///< Nothing (temporalAA may still resolve at native size).
        Temporal, ///< TemporalAAPass, at renderScale (or a vendor upscaler's fallback scale).
        Dlss,     ///< DLSS Super Resolution (UpscalePass).
        Fsr,      ///< AMD FSR (UpscalePass).
        Xess,     ///< Intel XeSS (UpscalePass).
    };
    /// What upscales this frame (RendererSettings::upscaler, after fallbacks:
    /// photos and an unavailable vendor upscaler change it).
    ActiveUpscaler activeUpscaler() const { return m_activeUpscaler; }
    /// RendererSettings::upscaler, with Upscaler::Auto resolved to the one it
    /// stands for here (Dlss, Fsr, Xess or, when none of them runs, Temporal). Looks for
    /// them the first time it's asked with Auto on.
    Upscaler chosenUpscaler();
    /// The vendor upscaler (DLSS, FSR, XeSS) running this frame, or nullptr
    /// (none selected, or it fell back to temporal AA).
    VendorUpscaler* activeVendorUpscaler();
    /// Whether post-processing reads a separate output-sized image this frame
    /// (the scene is rendered smaller, or a vendor upscaler writes the result): see postColor().
    bool upscaling() const { return m_upscaling; }
    /// Whether temporal AA resolves this frame (RendererSettings::temporalAA, or
    /// the Temporal upscaler); the camera jitters while it or a vendor upscaler runs.
    bool temporalAAActive() const;
    /// Whether DLSS Ray Reconstruction runs this frame (DLSS active,
    /// RendererSettings::dlssRayReconstruction, supported here, and ray tracing
    /// on). Ray-traced effects then hand it their raw signal instead of
    /// accumulating it themselves.
    bool rayReconstructionActive() const { return m_rayReconstruction; }
    /// The HDR scene at the output size for post-processing passes (DOF,
    /// bloom, grading, composite): PostColor while upscaling(), else SceneColor.
    TextureId postColor() const { return m_upscaling ? m_postColor : m_sceneColor; }
    /// Depth matching postColor() for passes drawn over the output (debug
    /// lines): SceneDepth resampled to the output size while upscaling().
    TextureId outputDepth() const { return m_upscaling ? m_postDepth : m_sceneDepth; }
    /// Frames DLSS makes up between the last rendered frame and this one: RendererSettings::frameGeneration, cut to
    /// what the GPU can; 0 where it can't, while loading and in photos.
    uint32_t generatedFrames() const { return m_generatedFrames; }
    /// The images this frame is drawn into while generatedFrames() > 0 (its generated frames too), else nullptr.
    const FramePresenter::Frame* frameImages() const { return m_frameImages; }
    /// Frames shown on the window since the start, generated ones included.
    uint64_t presentedFrames() const { return m_presentedFrames + m_presenter.presented(); }
    /// Call before a frame reads its input (the Engine does): with
    /// RendererSettings::lowLatency it waits until the frame should start.
    void beginInput();
    /// Low latency's state (NVIDIA Reflex).
    const LatencyControl& latency() const { return m_latency; }
    /// The DLSS wrapper (Dlss::status() says whether it's usable and why not).
    Dlss& dlss() { return *m_dlss; }
    /// The AMD FSR wrapper (Fsr::status() says whether it's usable and why not).
    Fsr& fsr() { return *m_fsr; }
    /// The Intel XeSS wrapper (Xess::status() says whether it's usable and why not).
    Xess& xess() { return *m_xess; }
    /// The wrapper for `upscaler` (Dlss, Fsr or Xess), or nullptr for None / Temporal / Auto (see chosenUpscaler()).
    VendorUpscaler* vendorUpscaler(Upscaler upscaler);

    /// Built-in graph textures.
    TextureId sceneColor() const { return m_sceneColor; }
    /// The scene depth target (reversed Z).
    TextureId sceneDepth() const { return m_sceneDepth; }
    /// The thin G-buffer (world normal + roughness).
    TextureId sceneNormal() const { return m_sceneNormal; }
    /// The albedo G-buffer target (base colour + metallic; kSceneAlbedoFormat).
    TextureId sceneAlbedo() const { return m_sceneAlbedo; }
    /// The directional shadow map array (one layer per cascade).
    TextureId dirShadowMap() const { return m_dirShadowMap; }
    /// The point-light shadow cube array.
    TextureId pointShadowMap() const { return m_pointShadowMap; }
    /// What the finished picture and the interface are drawn into this frame
    /// (format: backbufferFormat()): the image that goes to the display, or
    /// on an HDR display a float image that DisplayEncodePass turns into it.
    /// Either way colours are linear Rec.709, and 1 is the interface's white.
    TextureId backbuffer() const { return m_hdrFrame ? m_hdrBackbuffer : m_display; }
    /// backbuffer()'s format this frame. It changes when HDR is switched on or
    /// off and in photos: a pass that draws there needs a pipeline for each.
    VkFormat backbufferFormat() const { return m_hdrFrame ? kSceneColorFormat : m_swapchain.sdrFormat(); }
    /// The image that goes to the display this frame, in its encoding (after DisplayEncodePass on an HDR display).
    TextureId displayTarget() const { return m_display; }

    // --- High dynamic range (RendererSettings::hdrOutput) ---------------------------
    /// Whether frames go out in HDR now: asked for, and the display shows it.
    /// (Headless: as if there were such a display.) Up to date after a frame.
    bool hdrActive() const { return m_hdr; }
    /// hdrActive(), and this frame isn't one of a photo.
    bool hdrFrame() const { return m_hdrFrame; }
    /// The brightest the display gets as the picture is made for it, in cd/m²
    /// (RendererSettings::hdrPeak, or the system's word).
    float hdrPeak() const;
    /// One line for people: what HDR does now, or why it doesn't run.
    std::string hdrStatus() const;
    /// Whether an HDR frame leaves as scRGB (linear, 1 = 80 cd/m²) instead of HDR10.
    bool hdrLinear() const { return m_hdr && !m_settings.headless && m_swapchain.colorSpace() == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT; }

private:
    struct FrameSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        VkFence inFlight = VK_NULL_HANDLE;
        Buffer globals;   ///< FrameGlobals (UBO)
        Buffer lights;    ///< LightBuffer (SSBO)
        Buffer materials; ///< GpuMaterial[kMaxMaterials] (SSBO)
        Buffer decals;    ///< DecalBuffer (SSBO)
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkQueryPool timestamps = VK_NULL_HANDLE;   ///< GPU pass timing
        std::vector<RenderPass*> timedPasses;      ///< which pass each query pair belongs to
        bool timestampsWritten = false;
        std::vector<VkCommandPool> workerPools;    ///< beginSecondary: one pool (and buffer) per index
        std::vector<VkCommandBuffer> workerCmds;
    };
    static constexpr uint32_t kMaxTimestamps = 128;
    float m_timestampPeriodNs = 0.0f;
    std::vector<uint64_t> m_timestampScratch; ///< readback of one slot's queries (reused)

    void createGlobalLayout();
    void createFrameSlots();
    void createShadowMaps();
    void writeShadowDescriptors();
    friend class InstanceSystem; // rewrites its descriptors when the visible list grows
    void writeInstanceDescriptors();
    void createDefaults();
    void createDefaultPasses();
    void createHeadlessTarget(); ///< headless: the image frames are drawn into, the window's size
    bool recreateSwapchain();
    void createSwapchain(VkExtent2D size); ///< with HDR if it's asked for and there (m_hdr)
    void updateHdrBackbuffer();            ///< makes or frees it after m_hdr changed (GPU idle)
    VkFormat displayFormat() const;        ///< of what goes to the display (not in photos)

    /// The steps of render(), in order.
    bool acquireFrame(FrameSlot& slot, uint32_t slotIndex, bool offscreen, uint32_t& imageIndex);
    void readGpuTimings(FrameSlot& slot);
    void prepareFrame(Scene& scene, const Time& time, FrameSlot& slot, uint32_t slotIndex, bool photo);
    void recordFrame(FrameSlot& slot, uint32_t slotIndex, uint32_t imageIndex, bool photo, bool offscreen);
    void submitFrame(FrameSlot& slot, uint32_t imageIndex, bool offscreen);

    void updateUpscaling(bool photo);
    void updateJitter(bool photo);
    void gatherScene(Scene& scene);
    void fillGlobals(const Time& time);
    void uploadFrameData(FrameSlot& slot, uint32_t slotIndex);
    VkPipeline buildFullscreenPipeline(const FullscreenPipelineDesc& desc);
    VkPipeline buildComputePipeline(const std::string& shaderName);

    struct RawPipeline {
        VkPipeline pipeline = VK_NULL_HANDLE;
        bool compute = false;
        FullscreenPipelineDesc fullscreen;
        std::string computeShader;
    };
    PipelineHandle addRawPipeline(RawPipeline raw); ///< reuses a free handle id
    std::vector<RawPipeline> m_rawPipelines; ///< PipelineHandle id - 1
    std::vector<uint32_t> m_freeRawPipelines;
    std::vector<std::weak_ptr<Shader>> m_shaders; ///< for hot-reload
    std::unique_ptr<ShaderHotReload> m_hotReload;
    void finishPipelineJobs(bool wait); ///< (start of each frame: hands finished pipelines to their shaders)
    std::vector<std::shared_ptr<PipelineJob>> m_pipelineJobs;
    float m_unsavedCompileMs = 0.0f; ///< the longest compile the pipeline cache on disk doesn't have yet
    jobs::Handle m_cacheSave;        ///< writing the pipeline cache to disk
    Event<const CompileEvent&> m_compileEvents;
    uint64_t m_pipelinesCompiled = 0;

    Window* m_window = nullptr;
    RendererSettings m_settings;
    Environment m_environment;
    std::array<glm::vec4, kGlobalParamCount> m_globalParams{};
    SunFilter m_sunFilter;
    GroundLook m_groundLook;
    std::vector<std::filesystem::path> m_shaderDirs;

    Device m_device;
    Swapchain m_swapchain;
    Samplers m_samplers;
    Bindless m_bindless;
    bool m_initialized = false;
    bool m_swapchainDirty = false;

    VkDescriptorSetLayout m_globalSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_globalPool = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    std::array<FrameSlot, Device::kFramesInFlight> m_slots{};
    uint64_t m_frameNumber = 0;

    std::unique_ptr<RenderGraph> m_graph;
    TextureId m_sceneColor = kNoTexture;
    TextureId m_sceneDepth = kNoTexture;
    TextureId m_sceneNormal = kNoTexture;
    TextureId m_sceneAlbedo = kNoTexture;
    bool m_rayReconstruction = false; ///< (updateUpscaling)
    Image m_headlessTarget; ///< headless: stands in for the swapchain image
    glm::vec2 m_jitter{0.0f}; ///< sub-pixel camera offset this frame (pixels)
    bool m_loadingFrames = false;
    glm::vec4 m_loadingClear{0.0f, 0.0f, 0.0f, 1.0f};
    TextureId m_dirShadowMap = kNoTexture;
    TextureId m_pointShadowMap = kNoTexture;
    TextureId m_display = kNoTexture;       ///< the graph's "Backbuffer": what goes to the display
    TextureId m_hdrBackbuffer = kNoTexture; ///< backbuffer() in HDR frames (made when HDR is first on)
    bool m_hdr = false;                     ///< hdrActive()
    bool m_hdrFrame = false;                ///< hdrFrame()
    bool m_hdrAsked = false;                ///< RendererSettings::hdrOutput the swapchain was made for
    float m_hdrToldPeak = 0.0f;             ///< the peak the display was told (Swapchain::setPeak)
    HdrDisplay m_hdrDisplay;                ///< the window's, when the swapchain was made (HDR asked for)

    std::vector<GpuMaterial> m_materials; ///< CPU copy; changed slots are uploaded per frame
    std::vector<uint32_t> m_freeMaterials;
    uint32_t m_materialHighWater = 0;
    MaterialDirtySet m_materialDirty;             ///< changed slots not yet in every frame slot's buffer

    std::unique_ptr<SkinningSystem> m_skinning;
    std::unique_ptr<RayTracingSystem> m_rayTracing;
    std::unique_ptr<LightBuffer> m_lights; ///< ~110 KB, heap allocated (only the used part is uploaded)
    std::unique_ptr<DecalBuffer> m_decalBuffer; ///< ~210 KB, likewise
    DecalSystem m_decals;
    /// The per-frame parts (see the header comment).
    ReflectionProbePass* m_probePass = nullptr; ///< the graph's reflection probe pass (schedule() while gathering)
    SceneGatherer m_sceneGatherer;
    StaticBatcher m_staticBatcher;
    ShadowSetup m_shadowSetup;
    LightClusterer m_lightClusterer;
    FrameCapture m_capture;
    TemporalAAPass* m_taaPass = nullptr;  ///< the camera only jitters while it runs
    std::unique_ptr<Dlss> m_dlss;
    std::unique_ptr<Fsr> m_fsr;
    std::unique_ptr<Xess> m_xess;
    uint32_t m_vendorTried = 0;           ///< bit per Upscaler value: its init was attempted (once, on first use)
    ActiveUpscaler m_activeUpscaler = ActiveUpscaler::None;
    bool m_upscaling = false;
    Upscaler m_autoUpscaler = Upscaler::Auto; ///< what Upscaler::Auto stands for (Auto = not looked for yet)
    /// Starts a vendor upscaler on first use; whether it runs here.
    bool startUpscaler(Upscaler which);
    FramePresenter m_presenter;
    LatencyControl m_latency;
    uint32_t m_generatedFrames = 0;
    FramePresenter::Frame* m_frameImages = nullptr;
    uint64_t m_presentedFrames = 0; ///< (without the presenter's)
    /// Decides generatedFrames() and gets the images for them.
    void beginFrameGeneration(bool photo);
    float m_textureLodBias = 0.0f;        ///< FrameGlobals::jitter.z
    TextureId m_postColor = kNoTexture;   ///< output-sized HDR (created on the first upscaled frame)
    TextureId m_postDepth = kNoTexture;   ///< output-sized depth (likewise)
    FrameData m_frame;
    glm::mat4 m_prevViewProj{1.0f};
    float m_gpuFrameMs = 0.0f;
    float m_lastGpuFrameMs = 0.0f;
    float m_lastFenceWaitMs = 0.0f;
    float m_lastSubmitMs = 0.0f;
    uint64_t m_contentEpoch = 1;

    std::array<std::shared_ptr<Shader>, size_t(BuiltinShader::Count)> m_builtinShaders;
    std::shared_ptr<Texture> m_white, m_black, m_flatNormal;
    std::shared_ptr<StandardMaterial> m_fallbackMaterial; ///< used when a MeshRenderer has no material
    std::unique_ptr<InstanceSystem> m_instances;
    /// drawOpaque scratch: one entry per item / instance batch, sorted (reused every frame).
    struct OpaqueDraw {
        int queue;
        int band;
        const Shader* shader;
        float distance;
        uint32_t index; ///< item index, or instance batch
        bool batch;
        bool prepass; ///< its depth is laid down by drawDepthPrepass
    };
    /// Fills m_opaqueOrder for this frame; `prepass` marks the draws that can take part in the pre-pass.
    void sortOpaque(bool prepass);
    std::vector<OpaqueDraw> m_opaqueOrder;
    bool m_prepassActive = false;
    uint64_t m_prepassFrame = ~0ull; ///< frame drawDepthPrepass last ran in
    std::vector<InstanceSystem::ForwardBatch> m_forwardScratch;
    std::vector<ShadowCaster*> m_shadowCasters;
};

} // namespace ve
