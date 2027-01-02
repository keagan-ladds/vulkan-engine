#pragma once

// =============================================================================
// RenderGraph - an ordered list of RenderPasses with automatic image barriers.
//
// Why: Vulkan requires explicit layout transitions and memory barriers
// between passes ("the fog pass reads SceneDepth that the opaque pass
// wrote"). Writing those by hand for every combination is error prone. Here
// each pass *declares* how it uses each texture this frame, and the graph
// emits the right vkCmdPipelineBarrier2 before running it.
//
// Usage from a game/effect:
//
//   class MyPostPass : public ve::RenderPass {
//   public:
//       MyPostPass() : RenderPass("MyPost", RenderStage::PostProcess) {}
//       void setup(RenderGraph& g) override { m_temp = g.createTexture("MyTemp", {...}); }
//       void declare(PassBuilder& b) override {
//           b.use(b.graph().texture("SceneColor"), Access::Sampled);
//           b.use(m_temp, Access::ColorAttachment);
//       }
//       void execute(RenderContext& ctx) override { ... }
//   };
//   renderer.graph().addPass<MyPostPass>();
//
// Deliberate simplifications: passes run in (stage, order) order; no pass
// culling, no memory aliasing, single queue.
// =============================================================================

#include "ve/gfx/Resources.hpp"
#include "ve/gfx/Samplers.hpp"
#include "ve/render/FrameData.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ve {

class Renderer;
class RenderGraph;

using TextureId = uint32_t;
constexpr TextureId kNoTexture = 0xFFFFFFFFu;

enum class RenderStage : int {
    Shadow = 100,
    Opaque = 200,
    Sky = 300,
    AfterOpaque = 400,
    Transparent = 500,
    PostProcess = 600,
    Composite = 700,
    Overlay = 800,
};

enum class Access {
    ColorAttachment, ///< render target (read + write)
    DepthAttachment, ///< depth test + write
    DepthRead,       ///< depth test without writes; can be sampled at the same time
    Sampled,         ///< texture() in fragment/compute shaders
    StorageRead,     ///< imageLoad in compute/fragment
    StorageWrite,    ///< imageStore
    StorageReadWrite,
    TransferSrc,
    TransferDst,
    Present,
};

/// How to create a graph texture (RenderGraph::createTexture).
struct GraphTextureDesc {
    VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;  ///< Pixel format.
    /// Size: if width/height are 0 the texture is screen-relative, scaled by
    /// `scale` (0.5 = half resolution) and recreated on resize.
    float scale = 1.0f;
    /// Screen-relative to the output size (after upscaling: post-processing,
    /// the backbuffer) instead of the render size (the scene, before it;
    /// RendererSettings::upscaler). The same when nothing upscales.
    bool outputSized = false;
    uint32_t width = 0;  ///< Fixed width in pixels (0 = screen-relative, see above).
    uint32_t height = 0;  ///< Fixed height in pixels (0 = screen-relative).
    /// Depth in texels of a 3D texture (0 = not 3D). Needs `width` and `height`; the view type is 3D then, and the
    /// texture is filled by compute shaders (`storage`, ve_storage.glsl) or copies, never as a render target.
    uint32_t depth = 0;
    uint32_t layers = 1;  ///< Array layers (shadow cascades, cube faces x lights).
    uint32_t mips = 1;  ///< Mip levels.
    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;  ///< View type (2D, 2D array, cube array...).
    bool perLayerViews = false; ///< one 2D view per layer (to render into layers)
    bool storage = false;       ///< allow imageLoad/imageStore (format must support it)
    VkImageUsageFlags extraUsage = 0;  ///< Extra usage flags on top of what the accesses need.
    SamplerType sampler = SamplerType::LinearClamp;  ///< Sampler used for its bindless sampled index.
};

/// Where an image is in the barrier sense: layout, last stage and access (the graph tracks it).
struct ResourceState {
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;  ///< Current image layout.
    VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_NONE;  ///< Pipeline stage of the last use.
    VkAccessFlags2 access = VK_ACCESS_2_NONE;  ///< Memory access of the last use.
};

/// A texture owned (or imported) by the graph.
struct GraphTexture {
    std::string name;  ///< Its name (RenderGraph::texture finds it).
    GraphTextureDesc desc;  ///< How it was created.
    Image image;  ///< The Vulkan image, view and memory.
    VkExtent2D extent{};  ///< Current size in pixels (a 3D texture's depth: image.extent.depth).
    uint32_t sampledIndex = 0xFFFFFFFFu; ///< bindless texture index (sample in any shader)
    uint32_t storageIndex = 0xFFFFFFFFu; ///< bindless storage image index (if desc.storage)
    ResourceState state;  ///< Barrier tracking state.
    uint64_t owner = 0; ///< Engine: the pass that made it, or the start of the game module that did (0 = the program itself).
    bool imported = false;  ///< An external image (swapchain) set each frame with setImported.
};

/// Collects a pass's declared texture uses (RenderPass::declare).
class PassBuilder {
public:
    /// Made by the graph for each pass.
    PassBuilder(RenderGraph& graph) : m_graph(graph) {}
    /// Declares that this pass uses `texture` this way this frame (the graph inserts barriers).
    void use(TextureId texture, Access access);
    /// The graph (to look textures up by name).
    RenderGraph& graph() { return m_graph; }

    /// One declared use.
    struct Usage {
        TextureId texture;  ///< Which texture.
        Access access;  ///< How it's used.
    };
    std::vector<Usage> usages;  ///< Everything declared, in order.

private:
    RenderGraph& m_graph;
};

/// A colour attachment for RenderContext::beginRendering.
struct ColorTarget {
    TextureId texture = kNoTexture;  ///< The texture to render into.
    bool clear = false;  ///< Clear it first (else load what's there).
    glm::vec4 clearValue{0.0f};  ///< Clear colour.
    int layer = -1; ///< -1 = whole image view, otherwise per-layer view
};

/// A depth attachment for RenderContext::beginRendering.
struct DepthTarget {
    TextureId texture = kNoTexture;  ///< The depth texture.
    bool clear = false;  ///< Clear it first (else load what's there).
    float clearValue = 0.0f;  ///< Clear depth (0 = far with the reversed Z scene depth; 1 for shadow maps).
    int layer = -1;  ///< -1 = whole image view, otherwise per-layer view.
    bool readOnly = false; ///< must match Access::DepthRead
};

/// Handed to RenderPass::execute(). Owns nothing; just convenience helpers.
class RenderContext {
public:
    VkCommandBuffer cmd = VK_NULL_HANDLE;  ///< The command buffer being recorded.
    Renderer* renderer = nullptr;  ///< The renderer.
    RenderGraph* graph = nullptr;  ///< The graph.
    FrameData* frame = nullptr;  ///< This frame's data (camera, lights, items).
    uint32_t frameSlot = 0;  ///< Index of the frame-in-flight slot (per-frame buffers).

    /// Begins dynamic rendering and sets viewport/scissor to the target size.
    void beginRendering(std::initializer_list<ColorTarget> colors, const DepthTarget& depth = {});
    /// Ends dynamic rendering.
    void endRendering();
    /// Sets viewport and scissor to `extent`.
    void setViewport(VkExtent2D extent);
    /// Binds a pipeline.
    void bindPipeline(VkPipeline pipeline, VkPipelineBindPoint point = VK_PIPELINE_BIND_POINT_GRAPHICS);
    /// Sets the push constants (with the shared pipeline layout).
    void pushConstants(const void* data, uint32_t size);
    template <class T>
    /// Sets the push constants from a struct.
    void push(const T& data)
    {
        static_assert(sizeof(T) <= kPushConstantBytes, "push constants are limited to 128 bytes");
        pushConstants(&data, sizeof(T));
    }
    void drawFullscreen(); ///< 3-vertex triangle, see fullscreen.vert

    /// A whole full-screen draw: begin rendering into `colors`, bind, push, draw, end.
    ///   ctx.fullscreen({{m_output}}, m_pipeline, MyPush{...});
    template <class T>
    void fullscreen(std::initializer_list<ColorTarget> colors, VkPipeline pipeline, const T& pushData)
    {
        beginRendering(colors);
        bindPipeline(pipeline);
        push(pushData);
        drawFullscreen();
        endRendering();
    }
};

/// A step of the frame (shadows, opaque, sky, post effects, UI): declares
/// which textures it uses, then records commands. Subclass it and add it
/// with RenderGraph::addPass (see the top of this file).
class RenderPass {
public:
    /// @param name identifies the pass (findPass, F1 overlay, timings).
    /// @param stage when in the frame it runs.
    /// @param order order among passes of the same stage (lower first).
    RenderPass(std::string name, RenderStage stage, int order = 0);
    virtual ~RenderPass() = default;

    /// Called once when added to the graph: create textures and pipelines here.
    virtual void setup(RenderGraph&) {}
    /// CPU work before GPU buffers are uploaded; may modify frame.globals.
    virtual void prepare(FrameData&) {}
    /// Declare texture usage for this frame.
    virtual void declare(PassBuilder& builder) = 0;
    /// Record commands.
    virtual void execute(RenderContext& ctx) = 0;
    /// Screen-relative textures were recreated (bindless indices stay the same).
    virtual void onResize(RenderGraph&) {}
    /// Debug UI (inside an ImGui tree node in the F1 overlay).
    virtual void onGui() {}

    /// The pass's name.
    const std::string& name() const { return m_name; }
    /// When in the frame it runs.
    RenderStage stage() const { return m_stage; }
    /// Order within its stage.
    int order() const { return m_order; }
    bool enabled = true;  ///< Disabled passes are skipped (F1 overlay toggles).
    /// Also runs on loading-screen frames (Renderer::setLoadingFrames), which
    /// otherwise only draw the UI: work the world's streaming relies on
    /// (instance uploads) and the UI itself.
    bool runsWhileLoading = false;
    /// Also runs in frames that leave out later stages (RenderGraph::maxStage): what brings the picture to the display.
    bool finishesPicture = false;
    float gpuTimeMs = 0.0f;     ///< measured with GPU timestamps, smoothed (shown in the F1 overlay)
    float lastGpuTimeMs = 0.0f; ///< the latest raw measurement (benchmarks)

protected:
    /// The renderer (valid once added to a graph).
    Renderer& renderer() const { return *m_renderer; }
    /// The graph it belongs to.
    RenderGraph& graph() const { return *m_graph; }

private:
    friend class RenderGraph;
    std::string m_name;
    RenderStage m_stage;
    int m_order;
    uint64_t m_sequence = 0;
    Renderer* m_renderer = nullptr;
    RenderGraph* m_graph = nullptr;
};

/// The frame's passes and textures, ordered by stage, with automatic barriers. Renderer::graph().
class RenderGraph {
public:
    /// Made by the renderer.
    explicit RenderGraph(Renderer& renderer);
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    // --- Textures ----------------------------------------------------------
    /// Creates a texture owned by the graph (screen-relative ones follow the window size). It outlives the pass
    /// that made it; once that pass is removed, a texture made under the same name replaces it and keeps its id, so
    /// a pass can be removed and added again.
    /// @throws std::runtime_error if the name is taken
    TextureId createTexture(const std::string& name, const GraphTextureDesc& desc);
    /// Recreate a fixed-size texture with a new description (e.g. shadow settings changed).
    void recreateTexture(TextureId id, const GraphTextureDesc& desc);
    TextureId importTexture(const std::string& name); ///< external image, set each frame
    /// Engine: points an imported texture at an external image for this frame.
    void setImported(TextureId id, VkImage image, VkImageView view, VkFormat format, VkExtent2D extent,
                     const ResourceState& state);
    TextureId texture(const std::string& name) const; ///< kNoTexture if missing
    /// A texture by id.
    GraphTexture& get(TextureId id) { return m_textures[id]; }
    /// A texture by id.
    const GraphTexture& get(TextureId id) const { return m_textures[id]; }
    /// Bindless index to sample `id` with in shaders (veSample(index, uv)).
    uint32_t sampled(TextureId id) const { return m_textures[id].sampledIndex; }
    /// Clears an image once and leaves it READ_ONLY (so it can be sampled before being rendered).
    void initializeDepth(TextureId id, float clearValue);

    // --- Passes ------------------------------------------------------------
    template <class T, class... Args>
    /// Creates a pass of type T, adds it (setup() runs) and returns it.
    T& addPass(Args&&... args)
    {
        auto pass = std::make_unique<T>(std::forward<Args>(args)...);
        T& ref = *pass;
        addPassImpl(std::move(pass));
        return ref;
    }
    /// Removes (and destroys) the pass with this name.
    void removePass(const std::string& name);
    /// Removes (and destroys) this pass.
    void removePass(const RenderPass& pass);
    /// The pass with this name, or null.
    RenderPass* findPass(const std::string& name) const;
    template <class T>
    /// The first pass of type T, or null.
    T* findPass() const
    {
        for (const auto& p : m_passes) {
            if (auto* t = dynamic_cast<T*>(p.get())) return t;
        }
        return nullptr;
    }
    /// Every pass, in execution order.
    const std::vector<std::unique_ptr<RenderPass>>& passes() const { return m_passes; }

    // --- Engine internal -----------------------------------------------------
    /// Engine: the window or the render resolution changed (screen-relative
    /// textures are recreated). `renderExtent` is the scene's size before
    /// upscaling ({0, 0} = the same as the output).
    void resize(VkExtent2D outputExtent, VkExtent2D renderExtent = {0, 0});
    /// The output size in pixels (window / photo; post-processing works at it).
    VkExtent2D screenExtent() const { return m_screenExtent; }
    /// The scene's render size in pixels (smaller than screenExtent() while upscaling).
    VkExtent2D renderExtent() const { return m_renderExtent; }
    /// Runs every enabled pass's prepare().
    void prepare(FrameData& frame);
    /// Declares, barriers and executes every enabled pass.
    void execute(RenderContext& ctx);
    /// GPU timing: if a query pool is set, execute() writes a timestamp pair
    /// around every pass (2 queries per pass, starting at query 0).
    void setTimestampPool(VkQueryPool pool, uint32_t capacity) { m_queryPool = pool; m_queryCapacity = capacity; }
    /// Called by the renderer with the resolved timings of a previous frame.
    void applyTimings(const std::vector<uint64_t>& timestamps, const std::vector<RenderPass*>& order, float periodNs);
    /// Passes that got a timestamp pair in the last execute(), in query order
    /// (pair i = queries 2i, 2i+1; never more than the pool's capacity).
    const std::vector<RenderPass*>& lastTimed() const { return m_timed; }
    /// Passes at this stage or later are skipped (photos and frames read without the interface leave it out), except those with finishesPicture.
    int maxStage = 1 << 30;
    /// Loading-screen frames: only passes with runsWhileLoading.
    bool loadingFrame = false;
    /// Transitions a texture outside of any pass (e.g. backbuffer -> present).
    void transition(VkCommandBuffer cmd, TextureId id, Access access);
    /// Removes every pass.
    void clearPasses();
    /// Engine: game code starts (true) or has started (false). What it makes meanwhile outside its passes belongs to
    /// it: the next start may make textures of the same names again (a reload).
    void setModuleStarting(bool starting);

private:
    void addPassImpl(std::unique_ptr<RenderPass> pass);
    void createImage(GraphTexture& tex);
    void destroyImage(GraphTexture& tex, bool deferred);
    VkExtent2D resolveExtent(const GraphTextureDesc& desc) const;

    Renderer& m_renderer;
    std::vector<GraphTexture> m_textures;
    std::unordered_map<std::string, TextureId> m_byName;
    std::vector<std::unique_ptr<RenderPass>> m_passes;
    bool ownerExists(uint64_t owner) const;

    uint64_t m_sequence = 1; ///< next number for a pass or a module's start
    uint64_t m_creator = 0;  ///< whose code runs: the owner of the textures made now
    uint64_t m_module = 0;   ///< the latest start of a game module
    VkExtent2D m_screenExtent{1, 1};
    VkExtent2D m_renderExtent{1, 1};
    std::vector<VkImageMemoryBarrier2> m_barriers; ///< scratch
    VkQueryPool m_queryPool = VK_NULL_HANDLE;
    uint32_t m_queryCapacity = 0;
    std::vector<RenderPass*> m_timed; ///< passes timed this frame, in query order
};

} // namespace ve
