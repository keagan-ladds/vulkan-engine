#include "vfx/Wake.hpp"

#include "vfx/EffectPlayer.hpp"
#include "vfx/Vfx.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/world/WaterSurface.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace vfx {

namespace {

constexpr float kGravity = 9.81f;
constexpr float kSlowest = 0.6f; ///< m/s: below it a hull leaves no wake
constexpr std::array<float, WakePass::kWindows> kSizes{128.0f, 768.0f};

struct GpuWakePoint { // VfxWakePoint in water_wake.vert
    glm::vec4 place;  ///< x, z, direction x, z
    glm::vec4 wave;   ///< metres behind the bow, age, speed, tangent of the V's angle
    glm::vec4 hull;   ///< length, width, waves, foam
    glm::vec4 more;   ///< seconds the foam lasts, joined to the next, half width drawn, 0
};
static_assert(sizeof(GpuWakePoint) == 64);

struct Push { // water_wake.vert
    VkDeviceAddress points;
    glm::vec2 corner;
    float size;
    float texel;
};

} // namespace

float wakeAngle(float speed, float length)
{
    // The longest waves a hull makes are about as long as itself; where the steady pattern of waves no longer than that
    // has its edge (Rabaud and Moisy, Phys. Rev. Lett. 110, 2013).
    constexpr float pi = 3.14159265f;
    const float froude2 = speed * speed / (kGravity * std::max(length, 0.1f));
    const float kelvin = std::asin(1.0f / 3.0f);
    if (froude2 * 4.0f * pi <= 3.0f) return kelvin; // (where the two meet)
    return std::min(kelvin, std::atan(std::sqrt(2.0f * pi * froude2 - 1.0f) / (4.0f * pi * froude2 - 1.0f)));
}

// --- WaterWake ------------------------------------------------------------------------

void WaterWake::lateUpdate(float dt)
{
    for (Point& p : m_path) {
        p.age += dt;
        p.place += p.flow * dt;
    }
    std::erase_if(m_path, [&](const Point& p) { return p.age > lasts; });
    if (dt <= 0.0f) return;

    ve::Scene& scene = gameObject().scene();
    const glm::vec3 middle = transform().transformPoint(offset);
    glm::vec3 velocity = m_tracked ? (middle - m_last) / dt : glm::vec3(0.0f);
    const bool jumped = glm::length(velocity) > 100.0f; // (put somewhere else)
    if (jumped) velocity = glm::vec3(0.0f);
    m_last = middle;
    m_tracked = true;

    const ve::WaterSample water = ve::waterAt(scene, middle.x, middle.z);
    m_afloat = water.wet && std::abs(middle.y - water.surface) < std::max(0.5f, width * 0.5f);
    const glm::vec2 through = glm::vec2(velocity.x, velocity.z) - water.flow;
    m_speed = m_afloat ? glm::length(through) : 0.0f;
    const bool going = m_speed > kSlowest && !jumped;

    if (going) {
        const glm::vec2 direction = through / m_speed;
        const glm::vec2 bow = glm::vec2(middle.x, middle.z) + direction * (length * 0.5f);
        const Point* last = m_path.empty() ? nullptr : &m_path.back();
        const bool on = m_bow.joined && last;
        const float step = std::max({0.3f, length * 0.12f, m_speed * lasts / float(kMostPoints - 8)});
        m_bow = {bow, direction, water.flow, m_speed, 0.0f, true};
        if (!on || glm::distance(last->place, bow) >= step) {
            Point p = m_bow;
            p.joined = on;
            m_path.push_back(p);
            if (m_path.size() > kMostPoints) m_path.erase(m_path.begin());
        }
        // The water close to the hull is the ripple simulation's.
        ve::WaterSurface& surface = ve::WaterSurface::ensure(scene);
        ve::WaterImpulse i;
        i.radius = width * 0.45f;
        i.velocity = through;
        i.push = waves * 0.12f * std::min(m_speed, 6.0f) * dt;
        i.foam = foam * std::clamp(m_speed * 0.2f - 0.2f, 0.0f, 1.0f) * std::min(dt * 1.5f, 1.0f);
        i.position = {bow.x - direction.x * width * 0.5f, water.surface, bow.y - direction.y * width * 0.5f};
        surface.disturb(i);
    } else {
        m_bow.joined = false;
    }

    // Spray.
    const float full = std::max(sprayFull, sprayFrom + 0.1f);
    const float amount = spray.empty() || !going ? 0.0f : std::clamp((m_speed - sprayFrom) / (full - sprayFrom), 0.0f, 1.0f);
    EffectPlayer* player = m_spray.get(scene);
    if (amount > 0.0f && !player) {
        PlayOptions o;
        o.follow = &gameObject();
        o.size = width / 2.2f;
        player = play(spray, middle, o);
        m_spray = player;
    }
    if (player) {
        if (amount <= 0.0f) {
            player->stop();
            m_spray = nullptr;
        } else {
            // (at the bow, level, looking the way the hull goes)
            const glm::vec3 at(m_bow.place.x, water.surface, m_bow.place.y);
            player->transform().setPosition(at);
            player->transform().setRotation(glm::angleAxis(std::atan2(-m_bow.direction.x, -m_bow.direction.y), glm::vec3(0.0f, 1.0f, 0.0f)));
            player->strength = 0.15f + 0.85f * amount;
        }
    }
}

void WaterWake::onDestroy()
{
    if (EffectPlayer* player = m_spray.get(gameObject().scene())) player->stop();
}

// --- WakePass -------------------------------------------------------------------------

WakePass::WakePass() : RenderPass("Wakes", ve::RenderStage::AfterOpaque, -99) {}

WakePass::~WakePass()
{
    renderer().destroyPipeline(m_pipeline);
    if (m_buffers[0].handle) m_buffers.destroy(renderer().device());
}

void WakePass::setup(ve::RenderGraph&)
{
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "water_wake.frag",
                                                      .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT},
                                                      .blend = ve::BlendMode::Additive,
                                                      .vertex = "water_wake.vert"});
}

void WakePass::prepare(ve::FrameData& frame)
{
    m_points = 0;
    glm::vec4& corners = frame.globals.globalParams[SlotWakes];
    glm::vec4& maps = frame.globals.globalParams[SlotWakeMaps];
    corners = maps = glm::vec4(0.0f);
    if (!frame.scene) return;

    const glm::vec2 cam(frame.camera.position.x, frame.camera.position.z);
    std::vector<std::pair<float, const WaterWake*>> wakes;
    frame.scene->forEachActive<WaterWake>([&](WaterWake& w) {
        if (w.path().empty()) return;
        float nearest = 1e9f;
        for (const WaterWake::Point& p : w.path()) nearest = std::min(nearest, glm::distance(p.place, cam));
        if (nearest < kSizes.back()) wakes.emplace_back(nearest, &w);
    });
    if (wakes.empty()) return;
    std::sort(wakes.begin(), wakes.end());

    ve::RenderGraph& g = graph();
    if (m_windows[0].texture == ve::kNoTexture) {
        for (int i = 0; i < kWindows; ++i)
            m_windows[size_t(i)].texture = g.createTexture("WakeMap" + std::to_string(i), {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .width = kTexels, .height = kTexels});
        for (ve::Buffer& b : m_buffers.buffers)
            b = renderer().device().createBuffer(kMostPoints * sizeof(GpuWakePoint), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                 ve::MemoryUsage::CpuToGpu, "wake points");
    }
    m_slot = FrameBuffers::slot(renderer());
    auto* out = static_cast<GpuWakePoint*>(m_buffers[m_slot].mapped);
    for (const auto& [distance, w] : wakes) {
        const auto add = [&](const WaterWake::Point& p, bool joined) {
            const float behind = p.age * p.speed, angle = std::tan(wakeAngle(p.speed, w->length));
            const float wave = std::min(12.566f * p.speed * p.speed / (3.0f * kGravity), w->length);
            const float half = w->width + behind * angle * 1.15f + wave * 1.5f;
            *out++ = {glm::vec4(p.place, p.direction), {behind, p.age, p.speed, angle}, {w->length, w->width, w->waves, w->foam},
                      {std::max(w->lasts, 0.1f), joined ? 1.0f : 0.0f, half, 0.0f}};
            ++m_points;
        };
        const std::vector<WaterWake::Point>& path = w->path();
        if (m_points + path.size() + 1 > kMostPoints) break;
        for (size_t i = 0; i < path.size(); ++i) add(path[i], i + 1 < path.size() ? path[i + 1].joined : w->bow().joined);
        add(w->bow(), false);
    }
    if (m_points == 0) return;

    glm::vec2 forward(frame.camera.forward.x, frame.camera.forward.z);
    forward = glm::length(forward) > 1e-4f ? glm::normalize(forward) : glm::vec2(0.0f);
    for (int i = 0; i < kWindows; ++i) {
        Window& w = m_windows[size_t(i)];
        w.size = kSizes[size_t(i)];
        const float texel = w.size / float(kTexels);
        w.corner = glm::floor((cam + forward * (w.size * 0.3f)) / texel) * texel - w.size * 0.5f;
        corners[i * 2] = w.corner.x;
        corners[i * 2 + 1] = w.corner.y;
        maps[i] = float(g.sampled(w.texture));
        maps[i + 2] = w.size;
    }
}

void WakePass::declare(ve::PassBuilder& b)
{
    if (m_points == 0) return;
    for (const Window& w : m_windows) b.use(w.texture, ve::Access::ColorAttachment);
}

void WakePass::execute(ve::RenderContext& ctx)
{
    if (m_points == 0) return;
    for (const Window& w : m_windows) {
        ctx.beginRendering({{w.texture, true}});
        ctx.bindPipeline(m_pipeline);
        ctx.push(Push{renderer().device().bufferAddress(m_buffers[m_slot].handle), w.corner, w.size, w.size / float(kTexels)});
        vkCmdDraw(ctx.cmd, 6, m_points, 0, 0);
        ctx.endRendering();
        ctx.graph->transition(ctx.cmd, w.texture, ve::Access::Sampled);
    }
}

void WakePass::onGui()
{
    ImGui::Text("%u path points, GPU %.2f ms", m_points, gpuTimeMs);
}

void registerWake()
{
    ve::TypeRegistry::get().add<WaterWake>("WaterWake", [](ve::TypeBuilder<WaterWake>& t) {
        using W = WaterWake;
        t.category("Effects").about("The waves, foam and spray a boat leaves as it moves through water. The object's bow points along -Z.");
        t.field("length", &W::length).range(0.2f, 400.0f).speed(0.05f).unit("m")
            .tooltip("Length of the hull at the water line. Longer hulls make longer waves.").header("Hull");
        t.field("width", &W::width).range(0.1f, 80.0f).speed(0.02f).unit("m")
            .tooltip("Width of the hull at the water line. Wider hulls make higher waves and a wider band of foam.");
        t.field("offset", &W::offset).speed(0.01f).unit("m").tooltip("Middle of the hull at the water line, measured from the object.");
        t.field("waves", &W::waves).range(0.0f, 4.0f).speed(0.01f).label("Wave height")
            .tooltip("Multiplies the height of the waves. 0 is none.").header("Wake");
        t.field("foam", &W::foam).range(0.0f, 2.0f).speed(0.01f).tooltip("How much foam the hull leaves. 0 is none.");
        t.field("lasts", &W::lasts).range(1.0f, 60.0f).speed(0.1f).label("Foam lifetime").unit("s").tooltip("Time until the foam is gone.");
        t.field("spray", &W::spray).assets(".effect").label("Spray effect")
            .tooltip("A looping effect played at the bow, stronger with speed. Empty is none.").header("Spray");
        t.field("sprayFrom", &W::sprayFrom).range(0.0f, 60.0f).speed(0.05f).label("Spray starts at").unit("m/s")
            .tooltip("Speed through the water at which the spray begins.");
        t.field("sprayFull", &W::sprayFull).range(0.1f, 80.0f).speed(0.05f).label("Full spray at").unit("m/s")
            .tooltip("Speed through the water at which the spray has its full strength.");
    });
}

} // namespace vfx
