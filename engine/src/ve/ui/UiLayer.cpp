#include "ve/ui/UiLayer.hpp"

#include "ve/debug/Debug.hpp"
#include "ve/ui/Gui.hpp"

#include "ve/core/Profiler.hpp"

#include "ve/audio/Audio.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Window.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/gfx/Pipeline.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Scene.hpp"

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <functional>

// (From the SDL backend, which has no header entry for it.)
ImGuiKey ImGui_ImplSDL2_KeyEventToImGuiKey(SDL_Keycode keycode, SDL_Scancode scancode);

namespace ve {

namespace {
VkFormat g_uiFormat = VK_FORMAT_UNDEFINED; // must outlive ImGui_ImplVulkan_Init

void checkVk(VkResult r)
{
    if (r != VK_SUCCESS) log::error("ImGui Vulkan error: {}", vk::resultToString(r));
}
} // namespace

void UiLayer::init(Engine& engine)
{
    m_engine = &engine;
    Renderer& r = engine.renderer();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // don't write imgui.ini next to the executable
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.WindowBorderSize = 0.0f;
    style.Colors[ImGuiCol_WindowBg].w = 0.85f;

    m_windowless = !engine.window().handle();
    if (!m_windowless) ImGui_ImplSDL2_InitForVulkan(engine.window().handle());

    g_uiFormat = r.swapchain().sdrFormat(); // (HDR displays: UiPass has a pipeline of its own)
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = r.device().instance();
    info.PhysicalDevice = r.device().physicalDevice();
    info.Device = r.device().handle();
    info.QueueFamily = r.device().graphicsFamily();
    info.Queue = r.device().graphicsQueue();
    info.DescriptorPoolSize = 512; // let the backend create its own pool (game UI images use it too)
    info.MinImageCount = std::max(2u, r.swapchain().minImageCount());
    info.ImageCount = std::max(info.MinImageCount, r.swapchain().imageCount());
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.UseDynamicRendering = true;
    info.PipelineRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_uiFormat;
    info.CheckVkResultFn = checkVk;
    ImGui_ImplVulkan_Init(&info);

    r.graph().addPass<UiPass>(*this);
    m_initialized = true;
}

void UiLayer::shutdown()
{
    if (!m_initialized) return;
    m_engine->renderer().device().waitIdle();
    m_engine->renderer().graph().removePass("UI");
    ui::System::get().releaseTextures();
    ImGui_ImplVulkan_Shutdown();
    if (!m_windowless) ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    m_initialized = false;
}

void UiLayer::processEvent(const SDL_Event& event)
{
    if (!m_initialized) return;
    if (m_windowless) {
        if (m_engine->window().host()) processHostedEvent(event);
        return;
    }
    if (event.type == SDL_MOUSEMOTION) { // (what the backend does with it, in interface units)
        if (SDL_GetWindowFromID(event.motion.windowID) != m_engine->window().handle()) return;
        const glm::vec2 p = fromWindow({float(event.motion.x), float(event.motion.y)});
        ImGuiIO& io = ImGui::GetIO();
        io.AddMouseSourceEvent(event.motion.which == SDL_TOUCH_MOUSEID ? ImGuiMouseSource_TouchScreen : ImGuiMouseSource_Mouse);
        io.AddMousePosEvent(p.x, p.y);
        return;
    }
    ImGui_ImplSDL2_ProcessEvent(&event);
}

void UiLayer::processHostedEvent(const SDL_Event& event)
{
    ImGuiIO& io = ImGui::GetIO();
    switch (event.type) {
    case SDL_MOUSEMOTION: {
        const glm::vec2 p = fromWindow({float(event.motion.x), float(event.motion.y)});
        io.AddMousePosEvent(p.x, p.y);
        break;
    }
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: {
        const int button = event.button.button == SDL_BUTTON_LEFT ? 0 : event.button.button == SDL_BUTTON_RIGHT ? 1 : event.button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
        if (button >= 0) io.AddMouseButtonEvent(button, event.type == SDL_MOUSEBUTTONDOWN);
        break;
    }
    case SDL_MOUSEWHEEL: io.AddMouseWheelEvent(-event.wheel.preciseX, event.wheel.preciseY); break;
    case SDL_TEXTINPUT: io.AddInputCharactersUTF8(event.text.text); break;
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        const auto mod = SDL_Keymod(event.key.keysym.mod);
        io.AddKeyEvent(ImGuiMod_Ctrl, (mod & KMOD_CTRL) != 0);
        io.AddKeyEvent(ImGuiMod_Shift, (mod & KMOD_SHIFT) != 0);
        io.AddKeyEvent(ImGuiMod_Alt, (mod & KMOD_ALT) != 0);
        io.AddKeyEvent(ImGui_ImplSDL2_KeyEventToImGuiKey(event.key.keysym.sym, event.key.keysym.scancode), event.type == SDL_KEYDOWN);
        break;
    }
    case SDL_WINDOWEVENT:
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) io.AddFocusEvent(true);
        else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) io.AddFocusEvent(false);
        else if (event.window.event == SDL_WINDOWEVENT_LEAVE) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        break;
    default: break;
    }
}

bool UiLayer::wantsKeyboard() const
{
    return m_initialized && ImGui::GetIO().WantCaptureKeyboard;
}

bool UiLayer::wantsMouse() const
{
    return m_initialized && ImGui::GetIO().WantCaptureMouse;
}

void UiLayer::applyScale()
{
    const VkExtent2D pixels = m_engine->window().drawableSize();
    float scale = std::clamp(m_wantedScale, 0.5f, 4.0f);
    if (m_wantedScale <= 0.0f) {
        // (Part of a larger interface, it keeps that one's size however small it is.)
        const float room = m_engine->window().host() ? 4.0f : std::min(float(pixels.width) / 1600.0f, float(pixels.height) / 900.0f);
        scale = m_engine->renderer().settings().headless ? 1.0f : std::min(m_engine->window().displayScale(), room);
        scale = std::max(1.0f, std::floor(scale * 4.0f + 0.001f) / 4.0f); // (steps: a new font only now and then while resizing)
    }
    if (pixels.width > 0 && pixels.height > 0) { // (minimised: keep the last)
        m_scale = scale;
        const glm::vec2 window = glm::max(m_engine->window().size(), glm::vec2(1.0f));
        m_unitsPerWindow = glm::vec2(float(pixels.width), float(pixels.height)) / (window * m_scale);
    }
    // The interface's own font, drawn at the size it has on screen.
    ImFontAtlas& fonts = *ImGui::GetIO().Fonts;
    if (fonts.Sources.empty()) fonts.AddFontDefault();
    if (fonts.Sources[0].RasterizerDensity == m_scale) return;
    log::info("UI: interface at {:.0f} % ({} x {} pixels)", m_scale * 100.0f, pixels.width, pixels.height);
    m_engine->renderer().device().waitIdle(); // (frames in flight use the old texture)
    ImGui_ImplVulkan_DestroyFontsTexture();
    fonts.Sources[0].RasterizerDensity = m_scale;
    fonts.Build();
}

void UiLayer::beginFrame()
{
    ui::System::get().applyPendingFonts(); // game UI fonts: the atlas is rebuilt before the frame
    applyScale();
    ImGui_ImplVulkan_NewFrame();
    // A headless run's window can have the keyboard focus: the platform backend would then take the real mouse.
    if (m_windowless || m_engine->renderer().settings().headless) { // the size and clock by hand
        ImGuiIO& io = ImGui::GetIO();
        const VkExtent2D size = m_engine->window().drawableSize();
        io.DisplaySize = ImVec2(float(size.width) / m_scale, float(size.height) / m_scale);
        io.DisplayFramebufferScale = ImVec2(m_scale, m_scale);
        io.DeltaTime = std::max(1e-4f, m_engine->time().unscaledDeltaTime);
    } else {
        ImGui_ImplSDL2_NewFrame();
        // The backend works in the window's units: size and mouse position again, in the interface's.
        ImGuiIO& io = ImGui::GetIO();
        const VkExtent2D size = m_engine->window().drawableSize();
        if (size.width > 0 && size.height > 0) {
            io.DisplaySize = ImVec2(float(size.width) / m_scale, float(size.height) / m_scale);
            io.DisplayFramebufferScale = ImVec2(m_scale, m_scale);
        }
        int x = 0, y = 0;
        SDL_Window* window = m_engine->window().handle();
        if (SDL_GetKeyboardFocus() == window && SDL_GetGlobalMouseState(&x, &y) == 0 && !SDL_GetRelativeMouseMode()) {
            int left = 0, top = 0;
            SDL_GetWindowPosition(window, &left, &top);
            const glm::vec2 p = fromWindow({float(x - left), float(y - top)});
            io.AddMousePosEvent(p.x, p.y);
        }
    }
    ImGui::NewFrame();
    m_rendered = false;
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) debugOverlay = !debugOverlay;
}

void UiLayer::endFrameIfNotRendered()
{
    if (!m_rendered) ImGui::EndFrame();
}

void UiLayer::drawDebugOverlay()
{
    const Time& time = m_engine->time();
    m_frameTimes[m_frameTimeIndex] = time.unscaledDeltaTime * 1000.0f;
    m_frameTimeIndex = (m_frameTimeIndex + 1) % 120;
    if (!debugOverlay) return;

    Renderer& r = m_engine->renderer();
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({380, 620}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Engine (F1)")) {
        ImGui::End();
        return;
    }

    float avg = 0.0f;
    for (float t : m_frameTimes) avg += t;
    avg /= 120.0f;
    ImGui::Text("%.1f FPS  (%.2f ms)   GPU %.2f ms", avg > 0.0f ? 1000.0f / avg : 0.0f, avg, r.gpuFrameTimeMs());
    ImGui::PlotLines("##frametimes", m_frameTimes, 120, m_frameTimeIndex, nullptr, 0.0f, 50.0f, {-1, 40});

    if (ImGui::CollapsingHeader("Stats", ImGuiTreeNodeFlags_DefaultOpen)) {
        const RenderStats& s = r.stats();
        const FrameData& f = r.frameData();
        ImGui::Text("Draw calls: %u   Shadow draws: %u", s.drawCalls, s.shadowDrawCalls);
        ImGui::Text("Triangles: %u", s.triangles);
        ImGui::Text("Visible: %u / %u submeshes", s.visibleObjects, s.totalObjects);
        const InstanceStats& is = r.instances().stats();
        ImGui::Text("Instances: %u (%u camera / %u shadow draws), %u indirect draws", is.instances, is.visibleCamera,
                    is.visibleShadow, is.drawCalls);
        ImGui::Text("Lights: %u dir, %u point, %u shadow views   Decals: %u", s.directionalLights, s.pointLights,
                    s.shadowViews, s.decals);
        ImGui::Text("Objects: %zu   Physics bodies: %u (%.2f ms)", m_engine->scene().objectCount(),
                    m_engine->physics().bodyCount(), m_engine->physics().lastStepMs);
        ImGui::Text("Camera: %.1f %.1f %.1f", f.camera.position.x, f.camera.position.y, f.camera.position.z);
    }

    if (ImGui::CollapsingHeader("CPU zones", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Main-thread VE_PROFILE scopes: smoothed average and worst of the last second.
        if (ImGui::BeginTable("##zones", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("avg ms", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableSetupColumn("max ms", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableHeadersRow();
            for (const Profiler::Zone& z : Profiler::get().zones()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Indent(float(z.depth) * 12.0f + 0.001f);
                ImGui::TextUnformatted(z.name.c_str());
                ImGui::Unindent(float(z.depth) * 12.0f + 0.001f);
                ImGui::TableNextColumn();
                ImGui::Text("%6.2f", z.avgMs);
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%6.2f", z.maxMs);
            }
            ImGui::EndTable();
        }
    }

    if (ImGui::CollapsingHeader("Settings")) {
        RendererSettings& s = r.settings();
        if (ImGui::Checkbox("VSync", &s.vsync)) r.applySettings();
        ImGui::SliderFloat("Time scale", &m_engine->time().timeScale, 0.0f, 4.0f);
        Environment& env = r.environment();
        ImGui::ColorEdit3("Ambient sky", &env.ambientSky.x);
        ImGui::ColorEdit3("Ambient ground", &env.ambientGround.x);
        ImGui::SliderFloat("Ambient intensity", &env.ambientIntensity, 0.0f, 4.0f);
    }

    if (ImGui::CollapsingHeader("Render passes", ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& pass : r.graph().passes()) {
            ImGui::PushID(pass.get());
            ImGui::Checkbox("##enabled", &pass->enabled);
            ImGui::SameLine();
            const bool open = ImGui::TreeNode(pass->name().c_str());
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 70.0f);
            ImGui::TextDisabled("%6.2f ms", pass->gpuTimeMs);
            if (open) {
                pass->onGui();
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }

    if (ImGui::CollapsingHeader("Debug draw")) {
        // ve::debug channels: engine ones (colliders, navmesh, agents) and any the game asked about.
        for (const auto& [name, on] : debug::channels()) {
            bool v = on;
            if (ImGui::Checkbox(name.c_str(), &v)) debug::setChannel(name, v);
        }
        ImGui::TextDisabled("%zu lines this frame", debug::lineCount());
        if (ImGui::Button("Clear lasting lines")) debug::clear();
    }
    if (ImGui::CollapsingHeader("Audio")) {
        if (m_engine->audio().available()) m_engine->audio().onGui();
        else ImGui::TextDisabled("No audio device");
    }
    if (ImGui::CollapsingHeader("Scene hierarchy")) {
        std::function<void(GameObject&)> node = [&](GameObject& go) {
            ImGui::PushID(&go);
            bool active = go.activeSelf();
            if (ImGui::Checkbox("##a", &active)) go.setActive(active);
            ImGui::SameLine();
            const auto& children = go.transform().children();
            const ImGuiTreeNodeFlags flags = children.empty() ? ImGuiTreeNodeFlags_Leaf : 0;
            if (ImGui::TreeNodeEx(go.name().c_str(), flags)) {
                glm::vec3 p = go.transform().localPosition();
                if (ImGui::DragFloat3("Position", &p.x, 0.1f)) go.transform().setLocalPosition(p);
                for (Transform* c : children) node(c->gameObject());
                ImGui::TreePop();
            }
            ImGui::PopID();
        };
        int shown = 0;
        for (const auto& o : m_engine->scene().objects()) {
            if (o->transform().parent() || o->isDestroyed()) continue;
            if (++shown > 400) {
                ImGui::TextDisabled("...");
                break;
            }
            node(*o);
        }
    }
    for (const auto& [title, draw] : m_sections)
        if (ImGui::CollapsingHeader(title.c_str())) draw();
    ImGui::End();
}

void UiLayer::addOverlaySection(const std::string& title, std::function<void()> draw)
{
    m_sections.emplace_back(title, std::move(draw));
}

void UiPass::declare(PassBuilder& b)
{
    b.use(renderer().backbuffer(), Access::ColorAttachment);
}

UiPass::~UiPass()
{
    const VkDevice device = renderer().device().handle();
    renderer().destroyPipeline(m_hdrPipeline);
    if (m_hdrLayout) vkDestroyPipelineLayout(device, m_hdrLayout, nullptr);
    if (m_hdrSetLayout) vkDestroyDescriptorSetLayout(device, m_hdrSetLayout, nullptr);
}

// The backend's pipeline, for the float image an HDR frame is drawn into. The layouts must match the
// backend's (it binds its descriptor sets and pushes its constants with its own).
void UiPass::createHdrPipeline()
{
    Renderer& r = renderer();
    const VkDevice device = r.device().handle();
    VkDescriptorSetLayoutBinding image{};
    image.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    image.descriptorCount = 1;
    image.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = 1;
    set.pBindings = &image;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &set, nullptr, &m_hdrSetLayout));
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float) * 4};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &m_hdrSetLayout;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &push;
    VK_CHECK(vkCreatePipelineLayout(device, &layout, nullptr, &m_hdrLayout));

    const VkVertexInputBindingDescription binding{0, sizeof(ImDrawVert), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[3] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ImDrawVert, pos)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ImDrawVert, uv)},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ImDrawVert, col)},
    };
    const VkShaderModule vs = r.loadShader("interface.vert"), fs = r.loadShader("interface.frag");
    m_hdrPipeline = PipelineBuilder()
                        .shaders(vs, fs)
                        .vertexInput({&binding, 1}, attributes)
                        .cull(CullMode::None)
                        .colorAttachment(r.backbufferFormat(), BlendMode::AlphaBlend)
                        .layout(m_hdrLayout)
                        .build(device);
    vkDestroyShaderModule(device, vs, nullptr);
    vkDestroyShaderModule(device, fs, nullptr);
}

void UiPass::execute(RenderContext& ctx)
{
    ImGui::Render();
    m_layer.m_rendered = true;
    ImDrawData* drawData = ImGui::GetDrawData();
    // Loading-screen frames draw nothing else: the UI starts from a cleared screen.
    const bool loading = renderer().loadingFrames();
    if (!loading && (!drawData || drawData->CmdListsCount == 0)) return;
    ctx.beginRendering({{renderer().backbuffer(), loading, renderer().loadingClearColor()}});
    if (!drawData || drawData->CmdListsCount == 0) {
        ctx.endRendering();
        return;
    }
    if (renderer().hdrFrame() && !m_hdrPipeline) createHdrPipeline();
    ImGui_ImplVulkan_RenderDrawData(drawData, ctx.cmd, renderer().hdrFrame() ? m_hdrPipeline : VK_NULL_HANDLE);
    ctx.endRendering();
}

} // namespace ve
