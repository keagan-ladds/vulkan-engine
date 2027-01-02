#include "vfx/EffectSprites.hpp"

#include "vfx/Area.hpp"

#include "vfx/EffectPlayer.hpp"
#include "vfx/EffectVolumes.hpp"
#include "vfx/Fire.hpp"
#include "vfx/Noise.hpp"
#include "vfx/Particles.hpp"
#include "vfx/VolumetricFog.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Time.hpp>
#include <ve/render/FrameData.hpp>
#include <ve/render/Texture.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vfx {

namespace {

// --- effect_sprites.glsl -----------------------------------------------------------

constexpr uint32_t kBins = 65536, kBlocks = 256;
constexpr VkDeviceSize kSpriteBytes = 48, kLitBytes = 16;

uint32_t hashOf(uint32_t v)
{
    const uint32_t s = v * 747796405u + 2891336453u;
    const uint32_t w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float next(uint32_t& s)
{
    s = hashOf(s);
    return float(s >> 8u) * (1.0f / 16777216.0f);
}

struct SimulatePush {
    VkDeviceAddress sprites, emitters;
    uint32_t emitter, used, born, births;
    float dt, time;
    uint32_t scattered, depth;
    VkDeviceAddress points;
};
struct ProgramPush {
    VkDeviceAddress sprites, emitters;
    uint32_t emitter, used;
    float dt, time;
    std::array<glm::vec4, 4> params;
};
struct CullPush {
    VkDeviceAddress sprites, emitters, lit, counts, found, bins;
    uint32_t emitter, used, room;
};
struct SortPush {
    VkDeviceAddress counts, found, bins, order;
    uint32_t mode, room;
};
struct DrawPush {
    VkDeviceAddress sprites, emitters, lit, order;
    glm::vec4 fog;
    uint32_t fogTex, depth, smoke, smokeDistance;
};

/// What effect_cull.comp and effect_sort.comp count in.
struct Counts {
    VkDrawIndirectCommand draw{6, 0, 0, 0};
    VkDispatchIndirectCommand scatter{0, 1, 1};
    uint32_t pad = 0;
    uint32_t alive = 0;
};

void computeBarrier(VkCommandBuffer cmd)
{
    ve::vk::memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
}

// --- Built-in pictures ---------------------------------------------------------------

/// A picture from a function of the place (-1..1 both ways, y up): shade and opacity.
template <class Fn>
std::vector<uint8_t> paint(uint32_t size, Fn&& at)
{
    std::vector<uint8_t> px(size_t(size) * size * 4);
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x) {
            const glm::vec2 p((float(x) + 0.5f) / float(size) * 2.0f - 1.0f, 1.0f - (float(y) + 0.5f) / float(size) * 2.0f);
            const glm::vec2 v = glm::clamp(at(p), 0.0f, 1.0f);
            uint8_t* o = &px[(size_t(y) * size + x) * 4];
            o[0] = o[1] = o[2] = uint8_t(v.x * 255.0f + 0.5f);
            o[3] = uint8_t(v.y * 255.0f + 0.5f);
        }
    return px;
}

/// Smooth noise round a circle.
float around(float angle, uint32_t seed, int waves)
{
    float n = 0.0f;
    uint32_t s = seed;
    for (int i = 1; i <= waves; ++i) n += std::sin(angle * float(i + 1) + next(s) * 6.28f) * (next(s) * 0.7f + 0.3f) / std::sqrt(float(i));
    return n;
}

std::vector<uint8_t> splat(uint32_t size)
{
    struct Drop {
        glm::vec2 at;
        float radius, longer, angle;
    };
    std::vector<Drop> drops;
    uint32_t s = 77;
    for (int i = 0; i < 70; ++i) {
        const float a = next(s) * 6.2831853f, r = 0.42f + 0.5f * std::sqrt(next(s));
        drops.push_back({glm::vec2(std::cos(a), std::sin(a)) * r, 0.008f + 0.045f * next(s) * next(s), 1.0f + 2.2f * next(s), a});
    }
    return paint(size, [&](glm::vec2 p) {
        const float angle = std::atan2(p.y, p.x), r = glm::length(p);
        float edge = 0.36f + 0.05f * around(angle, 5, 9);
        edge += 0.28f * std::pow(std::max(around(angle, 21, 14) * 0.35f, 0.0f), 2.0f); // (fingers)
        float d = (edge - r) * 18.0f;
        for (const Drop& o : drops) {
            const glm::vec2 q = p - o.at, along(std::cos(o.angle), std::sin(o.angle));
            const float u = glm::dot(q, along) / o.longer, v = q.x * along.y - q.y * along.x;
            d = std::max(d, (o.radius - std::sqrt(u * u + v * v)) * 60.0f);
        }
        return glm::vec2(1.0f - 0.25f * std::clamp(1.0f - d * 0.5f, 0.0f, 1.0f), d);
    });
}

std::vector<uint8_t> burn(uint32_t size)
{
    return paint(size, [](glm::vec2 p) {
        const float angle = std::atan2(p.y, p.x), r = glm::length(p);
        const float rays = 0.5f + 0.16f * around(angle, 9, 24);
        const float core = std::exp(-r * r * 9.0f), outer = std::clamp((rays + 0.28f - r) * 2.2f, 0.0f, 1.0f) * std::clamp((1.0f - r) * 4.0f, 0.0f, 1.0f);
        return glm::vec2(0.5f + 0.5f * (1.0f - core), std::max(core, outer * 0.75f));
    });
}

/// Smooth noise (0..1) that repeats every `period` cells upwards.
float flameNoise(glm::vec2 p, int period, uint32_t seed)
{
    const glm::vec2 cell = glm::floor(p), f = p - cell, s = f * f * (3.0f - 2.0f * f);
    const auto at = [&](int x, int y) {
        const int up = ((int(cell.y) + y) % period + period) % period;
        return float(hashOf(uint32_t(int(cell.x) + x + 64) * 7919u + uint32_t(up) * 104729u + seed * 31u) >> 8u) * (1.0f / 16777216.0f);
    };
    return glm::mix(glm::mix(at(0, 0), at(1, 0), s.x), glm::mix(at(0, 1), at(1, 1), s.x), s.y);
}

/// A tongue of fire, kFlameSheet squared times: noise that rises through it eats its edge away and bends it. It repeats.
std::vector<uint8_t> flame(uint32_t size)
{
    const float frames = float(kFlameSheet * kFlameSheet);
    return paint(size, [&](glm::vec2 whole) {
        const glm::vec2 sheet = glm::vec2(whole.x + 1.0f, 1.0f - whole.y) * 0.5f * float(kFlameSheet), cell = glm::floor(sheet);
        const glm::vec2 p((sheet.x - cell.x) * 2.0f - 1.0f, 1.0f - (sheet.y - cell.y)); // y: 0 at its foot, 1 at the top
        const float time = (cell.y * float(kFlameSheet) + cell.x) / frames;
        const float bend = (flameNoise({0.5f, p.y * 2.0f - time * 4.0f}, 4, 1) - 0.5f) * 1.1f * p.y + (flameNoise({p.x * 2.0f, p.y * 5.0f - time * 12.0f}, 12, 2) - 0.5f) * 0.35f * std::sqrt(p.y);
        const float x = p.x + bend;
        const float half = 0.62f * std::pow(std::max(1.0f - p.y, 0.0f), 0.75f) * (0.55f + 0.45f * std::min(p.y * 5.0f, 1.0f));
        const float rough = 0.6f * flameNoise({x * 3.5f, p.y * 3.0f - time * 8.0f}, 8, 3) + 0.4f * flameNoise({x * 8.0f, p.y * 6.0f - time * 20.0f}, 20, 4);
        const float in = (half - std::abs(x)) / 0.4f - (rough - 0.22f) * (0.35f + 1.5f * p.y);
        const float edge = std::clamp((1.0f - std::abs(p.x)) * 8.0f, 0.0f, 1.0f) * std::clamp((1.0f - p.y) * 10.0f, 0.0f, 1.0f) * std::clamp(p.y * 9.0f, 0.0f, 1.0f);
        const float body = std::clamp(in * 1.6f, 0.0f, 1.0f);
        return glm::vec2(0.3f + 0.7f * body * (1.0f - 0.4f * p.y), body * body * (3.0f - 2.0f * body) * edge);
    });
}

} // namespace

// -----------------------------------------------------------------------------
// GpuSprites
// -----------------------------------------------------------------------------

void GpuSprites::bake(const ve::Curve& size, float scale, const ve::Gradient& color, const glm::vec3& tint)
{
    for (int i = 0; i < 32; ++i) {
        const float t = float(i) / 31.0f;
        sizes[i / 4][i % 4] = std::max(size.at(t) * scale, 0.0f);
        colors[i] = color.at(t) * glm::vec4(tint, 1.0f);
    }
}

LaunchedSprite launchSprite(const GpuSprites& e, uint32_t number)
{
    uint32_t s = hashOf(number ^ hashOf(e.ids.z));
    LaunchedSprite p;
    p.life = std::max(glm::mix(e.life.x, e.life.y, next(s)), 1e-3f);
    p.size = glm::mix(e.life.z, e.life.w, next(s));
    const float rx = next(s), ry = next(s), rz = next(s);
    const auto kind = SpriteShape(uint32_t(e.shape.x));
    const bool hollow = (e.ids.w & kSpritesHollow) != 0;
    glm::vec3 at(0.0f);
    if (kind == SpriteShape::Ball) {
        const float h = rx * 2.0f - 1.0f, a = ry * 6.2831853f, w = std::sqrt(std::max(1.0f - h * h, 0.0f));
        at = glm::vec3(std::cos(a) * w, h, std::sin(a) * w) * (hollow ? 1.0f : std::pow(rz, 1.0f / 3.0f));
    } else if (kind == SpriteShape::Box) {
        at = glm::vec3(rx, ry, rz) * 2.0f - 1.0f;
    } else if (kind == SpriteShape::Disc) {
        const float a = ry * 6.2831853f, w = hollow ? 1.0f : std::sqrt(rx);
        at = {std::cos(a) * w, rz * 2.0f - 1.0f, std::sin(a) * w};
    }
    const auto toWorld = [&](const glm::vec3& v) {
        return glm::vec3(glm::dot(glm::vec3(e.rows[0]), v), glm::dot(glm::vec3(e.rows[1]), v), glm::dot(glm::vec3(e.rows[2]), v));
    };
    const glm::vec3 origin(e.rows[0].w, e.rows[1].w, e.rows[2].w);
    if ((e.ids.w & kSpritesBox) != 0) {
        const float h = next(s) * 2.0f - 1.0f, a = next(s) * 6.2831853f, w = std::sqrt(std::max(1.0f - h * h, 0.0f)), far = e.shape.x * std::cbrt(next(s));
        p.position = toWorld((glm::vec3(rx, ry, rz) * 2.0f - 1.0f) * glm::vec3(e.shape.y, e.shape.z, e.shape.w) + glm::vec3(std::cos(a) * w, h, std::sin(a) * w) * far) + origin;
        const float vx = next(s), vy = next(s), vz = next(s);
        p.velocity = glm::vec3(e.direction) + (glm::vec3(vx, vy, vz) * 2.0f - 1.0f) * glm::vec3(e.launch);
        return p;
    }
    const glm::vec3 local = at * glm::vec3(e.shape.y, e.shape.z, e.shape.w);
    const glm::vec3 d(e.direction);
    const float c = glm::mix(1.0f, e.launch.z, next(s)), turn = next(s) * 6.2831853f, sn = std::sqrt(std::max(1.0f - c * c, 0.0f));
    const glm::vec3 side = glm::normalize(std::abs(d.y) < 0.9f ? glm::vec3(d.z, 0.0f, -d.x) : glm::vec3(0.0f, -d.z, d.y));
    glm::vec3 go = d * c + (side * std::cos(turn) + glm::cross(d, side) * std::sin(turn)) * sn;
    const glm::vec3 outwards = kind == SpriteShape::Disc ? glm::vec3(at.x, 0.0f, at.z) : at;
    const float far = glm::length(outwards);
    if (far > 1e-4f) go = glm::mix(go, outwards / far, e.launch.w);
    p.velocity = toWorld(go) * glm::mix(e.launch.x, e.launch.y, next(s)) + glm::vec3(e.motion) * e.direction.w;
    p.position = toWorld(local) + origin;
    return p;
}

// -----------------------------------------------------------------------------
// SpritePool
// -----------------------------------------------------------------------------

namespace {

/// A built-in picture's pixels (RGBA8).
/// @param size set to its width and height
std::vector<uint8_t> paintPicture(SpritePicture which, uint32_t& size)
{
    size = 128;
    std::vector<uint8_t> px;
    switch (which) {
    case SpritePicture::Soft: px = generateSoftSprite(size); break;
    case SpritePicture::Smoke: px = generateSmokeSprite(size); break;
    case SpritePicture::Spark:
        px = paint(size, [](glm::vec2 p) {
            const float r = glm::length(p);
            return glm::vec2(1.0f, std::exp(-r * r * 14.0f) * 1.3f * std::clamp((1.0f - r) * 4.0f, 0.0f, 1.0f));
        });
        break;
    case SpritePicture::Ring:
        px = paint(size, [](glm::vec2 p) {
            const float d = (glm::length(p) - 0.82f) / (glm::length(p) < 0.82f ? 0.22f : 0.07f);
            return glm::vec2(1.0f, std::exp(-d * d * 2.0f));
        });
        break;
    case SpritePicture::Leaf:
        px = paint(size, [](glm::vec2 p) {
            const float y = (p.y + 0.15f) / 0.8f, half = 0.42f * std::pow(std::max(1.0f - y * y, 0.0f), 0.8f) * (1.0f - 0.25f * y);
            const float vein = std::min(std::abs(p.x) * 30.0f, std::abs(std::fmod(std::abs(p.y * 5.0f - std::abs(p.x) * 4.0f + 10.0f), 1.0f) - 0.5f) * 8.0f + 0.3f);
            const float stem = p.y < -0.6f && p.y > -0.98f ? (0.035f - std::abs(p.x)) * 40.0f : 0.0f;
            return glm::vec2(0.72f + 0.28f * std::min(vein, 1.0f), std::max((half - std::abs(p.x)) * 30.0f, stem));
        });
        break;
    case SpritePicture::Splat: px = splat(size = 256); break;
    case SpritePicture::Burn: px = burn(size = 256); break;
    case SpritePicture::Flame: px = flame(size = 96 * kFlameSheet); break;
    }
    return px;
}

} // namespace

void SpriteEmitter::step(float dt, float time, uint32_t births, bool scattered, std::vector<GpuPoint> points)
{
    births = std::min(births, room);
    if (steps.size() >= 4096) steps.clear(); // (nothing has been drawn for a minute: don't hoard)
    steps.push_back({dt, time, born, births, scattered, std::move(points)});
    born += births;
}

void SpriteEmitter::clear()
{
    steps.clear();
    born = 0;
}

SpritePool::SpritePool(ve::Renderer& renderer) : m_renderer(renderer)
{
    // Painting takes up to 65 ms each: on other threads, so that the first effect doesn't stall the game.
    for (size_t i = 0; i < m_painted.size(); ++i) {
        m_painted[i].out = std::make_shared<Painted::Out>();
        m_painted[i].job = ve::jobs::submit([out = m_painted[i].out, which = SpritePicture(i)](const std::atomic<bool>&) { out->pixels = paintPicture(which, out->size); });
    }
}

SpritePool::~SpritePool()
{
    ve::Device* d = &m_renderer.device();
    const auto drop = [d](ve::Buffer& b) { d->deferDestroy([d, b]() mutable { d->destroyBuffer(b); }); };
    for (ve::Buffer* b : {&m_sprites, &m_lit, &m_counts, &m_found, &m_bins, &m_order}) drop(*b);
    for (auto* set : {&m_values, &m_points, &m_readback})
        for (ve::Buffer& b : *set) drop(b);
}

void SpritePool::create()
{
    ve::Device& d = m_renderer.device();
    constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    m_sprites = d.createBuffer(kSprites * kSpriteBytes, kStorage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, ve::MemoryUsage::GpuOnly, "effect sprites");
    m_lit = d.createBuffer(kSprites * kLitBytes, kStorage, ve::MemoryUsage::GpuOnly, "effect sprite light");
    m_counts = d.createBuffer(sizeof(Counts), kStorage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              ve::MemoryUsage::GpuOnly, "effect sprite counts");
    m_found = d.createBuffer(VkDeviceSize(kSprites) * 8, kStorage, ve::MemoryUsage::GpuOnly, "effect sprites in view");
    m_order = d.createBuffer(VkDeviceSize(kSprites) * 4, kStorage, ve::MemoryUsage::GpuOnly, "effect sprites in order");
    m_bins = d.createBuffer(VkDeviceSize(kBins + kBlocks) * 4, kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, ve::MemoryUsage::GpuOnly, "effect sprite bins");
    for (ve::Buffer& b : m_values) b = d.createBuffer(kEmitters * sizeof(GpuSprites), kStorage, ve::MemoryUsage::CpuToGpu, "effect layers");
    for (ve::Buffer& b : m_points) b = d.createBuffer(kPoints * sizeof(GpuPoint), kStorage, ve::MemoryUsage::CpuToGpu, "effect points");
    for (ve::Buffer& b : m_readback) {
        b = d.createBuffer(sizeof(Counts), VK_BUFFER_USAGE_TRANSFER_DST_BIT, ve::MemoryUsage::GpuToCpu, "effect sprite counts readback");
        std::memset(b.mapped, 0, sizeof(Counts));
    }
}

uint64_t SpritePool::memory() const
{
    uint64_t sum = 0;
    for (const ve::Buffer* b : {&m_sprites, &m_lit, &m_counts, &m_found, &m_bins, &m_order, &m_values[0], &m_values[1], &m_points[0], &m_points[1]}) sum += b->handle ? b->size : 0;
    return sum;
}

uint32_t SpritePool::reserved() const
{
    uint32_t sum = 0;
    for (const auto& w : m_emitters)
        if (const auto e = w.lock()) sum += e->room;
    return sum;
}

std::shared_ptr<SpriteEmitter> SpritePool::add(uint32_t sprites)
{
    sprites = std::clamp(sprites, 1u, kSprites);
    std::erase_if(m_emitters, [](const auto& w) { return w.expired(); });
    // (Kept in the order of their places: the first gap that is big enough.)
    uint32_t at = 0;
    auto before = m_emitters.begin();
    for (; before != m_emitters.end(); ++before) {
        const auto e = before->lock();
        if (e->first - at >= sprites) break;
        at = e->first + e->room;
    }
    if (kSprites - at < sprites || m_emitters.size() >= kEmitters) {
        if (!m_full) ve::log::warn("Effects: too many particles at once ({} set aside); some layers don't show", reserved());
        m_full = true;
        return nullptr;
    }
    auto e = std::make_shared<SpriteEmitter>();
    e->first = at;
    e->room = sprites;
    m_emitters.insert(before, e);
    return e;
}

std::shared_ptr<ve::Mesh> SpritePool::mesh(const std::string& name, const std::function<ve::MeshData()>& make)
{
    std::shared_ptr<ve::Mesh>& m = m_meshes[name];
    if (!m) m = ve::Mesh::create(m_renderer, make(), {}, name);
    return m;
}

std::shared_ptr<ve::Texture> SpritePool::picture(SpritePicture which)
{
    auto& t = m_pictures[size_t(which)];
    if (t) return t;
    Painted& p = m_painted[size_t(which)];
    p.job.wait();
    if (p.out->pixels.empty()) p.out->pixels = paintPicture(which, p.out->size); // (the pool of jobs is shut)
    t = ve::Texture::create2D(m_renderer, p.out->size, p.out->size, VK_FORMAT_R8G8B8A8_UNORM, p.out->pixels.data(), p.out->pixels.size(), true, ve::SamplerType::LinearClamp, "effect picture");
    p = {};
    return t;
}

void SpritePool::tend()
{
    // (Each takes a few ms to upload: one a frame from the start, not all with the first effect.)
    for (size_t i = 0; i < m_pictures.size(); ++i)
        if (!m_pictures[i] && m_painted[i].job.done()) {
            picture(SpritePicture(i));
            break;
        }
    ve::Engine& engine = ve::Engine::get();
    ve::Scene& scene = engine.scene();
    scene.forEach<EffectPlayer>([](EffectPlayer& p) { p.show(p.isActive()); });
    scene.forEach<ParticleEmitter>([](ParticleEmitter& p) { p.show(p.isActive()); });
    scene.forEach<Fire>([](Fire& f) { f.show(f.isActive()); });
    // (A paused game doesn't update its components: what repeats goes on in the editor all the same.)
    if (!engine.editorPaused()) return;
    const float dt = engine.time().unscaledDeltaTime;
    const auto preview = [&]<class T>(const char* what, T*) {
        scene.forEachActive<T>([&](T& c) { scene.guardHook(&c.gameObject(), what, [&] { c.previewInEditor(dt); }); });
    };
    preview("effect", static_cast<EffectPlayer*>(nullptr));
    preview("area effect", static_cast<AreaEffect*>(nullptr));
    preview("particles", static_cast<ParticleEmitter*>(nullptr));
    preview("fire", static_cast<Fire*>(nullptr));
}

void SpritePool::gather()
{
    m_slot = FrameBuffers::slot(m_renderer);
    m_jobs.clear();
    m_held[m_slot].clear();
    std::erase_if(m_emitters, [](const auto& w) { return w.expired(); });
    if (m_sprites.handle) {
        Counts c;
        std::memcpy(&c, m_readback[m_slot].mapped, sizeof(c));
        m_alive = c.alive;
        m_drawn = c.draw.instanceCount;
    }
    if (m_emitters.empty()) {
        m_full = false;
        if (m_sprites.handle) std::memset(m_readback[m_slot].mapped, 0, sizeof(Counts));
        return;
    }
    if (!m_sprites.handle) create();
    auto* out = static_cast<GpuSprites*>(m_values[m_slot].mapped);
    for (const auto& w : m_emitters) {
        const auto e = w.lock();
        if (e->born == 0 || e->idle) {
            e->steps.clear();
            continue;
        }
        GpuSprites g = e->gpu;
        g.ids.x = e->first;
        g.ids.y = e->room;
        g.motion.w = float(std::min(e->born, e->room));
        out[m_jobs.size()] = g;
        m_jobs.push_back({std::min(e->born, e->room), std::move(e->steps), e->programs});
        e->steps.clear();
        if (e->texture) m_held[m_slot].push_back(e->texture);
    }
}

// -----------------------------------------------------------------------------
// EffectSimulationPass
// -----------------------------------------------------------------------------

EffectSimulationPass::EffectSimulationPass(std::shared_ptr<SpritePool> pool)
    : RenderPass("Effect simulation", ve::RenderStage::AfterOpaque, 91), m_pool(std::move(pool))
{
}

EffectSimulationPass::~EffectSimulationPass()
{
    renderer().destroyPipeline(m_simulate);
    for (auto& [name, pipeline] : m_programs) renderer().destroyPipeline(pipeline);
}

void EffectSimulationPass::setup(ve::RenderGraph&) { m_simulate = renderer().createComputePipeline("effect_simulate.comp"); }

void EffectSimulationPass::prepare(ve::FrameData&)
{
    m_pool->tend();
    m_pool->gather();
    for (const SpritePool::Job& job : m_pool->m_jobs)
        for (const SpriteProgram& p : job.programs) {
            if (std::any_of(m_programs.begin(), m_programs.end(), [&](const auto& k) { return k.first == p.shader; })) continue;
            ve::PipelineHandle pipeline;
            try {
                pipeline = renderer().createComputePipeline(p.shader);
            } catch (const std::exception& e) {
                ve::log::error("Effects: the module shader {} can't be used: {}", p.shader, e.what());
            }
            m_programs.emplace_back(p.shader, std::move(pipeline));
        }
}

void EffectSimulationPass::declare(ve::PassBuilder& b)
{
    if (m_pool->m_jobs.empty()) return;
    b.use(renderer().sceneDepth(), ve::Access::Sampled);
    b.use(renderer().dirShadowMap(), ve::Access::Sampled); // (the map of what lies highest: roofs)
}

void EffectSimulationPass::execute(ve::RenderContext& ctx)
{
    const auto& jobs = m_pool->m_jobs;
    size_t steps = 0;
    for (const SpritePool::Job& j : jobs) steps = std::max(steps, j.steps.size());
    if (steps == 0) return;
    ve::Device& d = renderer().device();
    const VkDeviceAddress sprites = d.bufferAddress(m_pool->m_sprites.handle), values = d.bufferAddress(m_pool->m_values[m_pool->m_slot].handle);
    const uint32_t depth = graph().sampled(renderer().sceneDepth());
    const VkDeviceAddress points = d.bufferAddress(m_pool->m_points[m_pool->m_slot].handle);
    auto* const pointsOut = static_cast<GpuPoint*>(m_pool->m_points[m_pool->m_slot].mapped);
    size_t pointsUsed = 0;
    // The last frame drew and lit what is written now.
    ve::vk::memoryBarrier(ctx.cmd, VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    // Layers don't touch each other's particles: each step of all of them goes side by side.
    for (size_t k = 0; k < steps; ++k) {
        ctx.bindPipeline(m_simulate, VK_PIPELINE_BIND_POINT_COMPUTE);
        size_t programs = 0;
        for (uint32_t i = 0; i < jobs.size(); ++i) {
            if (k >= jobs[i].steps.size()) continue;
            const SpriteEmitter::Step& s = jobs[i].steps[k];
            const uint32_t used = std::min(s.born + s.births, jobs[i].used);
            if (used == 0) continue;
            VkDeviceAddress follows = 0;
            uint32_t births = s.births;
            if (!s.points.empty() && births > 0) {
                if (pointsUsed + s.points.size() <= SpritePool::kPoints) {
                    std::copy(s.points.begin(), s.points.end(), pointsOut + pointsUsed);
                    follows = points + pointsUsed * sizeof(GpuPoint);
                    pointsUsed += s.points.size();
                } else {
                    births = 0; // (after a very long pause: these are left out)
                }
            }
            ctx.push(SimulatePush{sprites, values, i, used, s.born, births, s.dt, s.time, s.scattered ? 1u : 0u, depth, follows});
            vkCmdDispatch(ctx.cmd, (used + 63) / 64, 1, 1);
            programs = std::max(programs, jobs[i].programs.size());
        }
        computeBarrier(ctx.cmd);
        for (size_t m = 0; m < programs; ++m) {
            for (uint32_t i = 0; i < jobs.size(); ++i) {
                if (k >= jobs[i].steps.size() || m >= jobs[i].programs.size()) continue;
                const SpriteProgram& p = jobs[i].programs[m];
                const auto at = std::find_if(m_programs.begin(), m_programs.end(), [&](const auto& x) { return x.first == p.shader; });
                if (at == m_programs.end() || !at->second) continue;
                const SpriteEmitter::Step& s = jobs[i].steps[k];
                const uint32_t used = std::min(s.born + s.births, jobs[i].used);
                ctx.bindPipeline(at->second, VK_PIPELINE_BIND_POINT_COMPUTE);
                ctx.push(ProgramPush{sprites, values, i, used, s.dt, s.time, p.params});
                vkCmdDispatch(ctx.cmd, (used + 63) / 64, 1, 1);
            }
            computeBarrier(ctx.cmd);
        }
    }
}

// -----------------------------------------------------------------------------
// EffectSpritePass
// -----------------------------------------------------------------------------

EffectSpritePass::EffectSpritePass() : RenderPass("Effect particles", ve::RenderStage::Transparent, 54) {} // (after the fog and the other particles)

EffectSpritePass::~EffectSpritePass()
{
    for (ve::PipelineHandle* p : {&m_cull, &m_sort, &m_draw}) renderer().destroyPipeline(*p);
}

void EffectSpritePass::setup(ve::RenderGraph& g)
{
    ve::Renderer& r = renderer();
    m_pool = std::make_shared<SpritePool>(r);
    g.addPass<EffectSimulationPass>(m_pool);
    m_cull = r.createComputePipeline("effect_cull.comp");
    m_sort = r.createComputePipeline("effect_sort.comp");
    m_draw = r.createFullscreenPipeline({.fragment = "effect_sprite.frag",
                                         .colorFormats = {ve::Renderer::kSceneColorFormat},
                                         .blend = ve::BlendMode::Premultiplied,
                                         .depthFormat = ve::Renderer::kDepthFormat,
                                         .depthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL,
                                         .vertex = "effect_sprite.vert"});
}

void EffectSpritePass::declare(ve::PassBuilder& b)
{
    if (m_pool->m_jobs.empty()) return;
    ve::Renderer& r = renderer();
    b.use(r.sceneColor(), ve::Access::ColorAttachment);
    b.use(r.sceneDepth(), ve::Access::DepthRead);
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(r.dirShadowMap(), ve::Access::Sampled);
    if (const auto smoke = EffectVolumePass::front(graph()); smoke.color != ve::kNoTexture) {
        b.use(smoke.color, ve::Access::Sampled);
        b.use(smoke.distance, ve::Access::Sampled);
    }
}

void EffectSpritePass::execute(ve::RenderContext& ctx)
{
    const SpritePool& pool = *m_pool;
    if (pool.m_jobs.empty()) return;
    ve::Device& d = renderer().device();
    const VkDeviceAddress sprites = d.bufferAddress(pool.m_sprites.handle), values = d.bufferAddress(pool.m_values[pool.m_slot].handle),
                          lit = d.bufferAddress(pool.m_lit.handle), counts = d.bufferAddress(pool.m_counts.handle),
                          found = d.bufferAddress(pool.m_found.handle), bins = d.bufferAddress(pool.m_bins.handle),
                          order = d.bufferAddress(pool.m_order.handle);
    // Empty bins and counts.
    ve::vk::memoryBarrier(ctx.cmd, VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    vkCmdFillBuffer(ctx.cmd, pool.m_bins.handle, 0, VK_WHOLE_SIZE, 0);
    const Counts zero;
    vkCmdUpdateBuffer(ctx.cmd, pool.m_counts.handle, 0, sizeof(zero), &zero);
    ve::vk::memoryBarrier(ctx.cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    ctx.bindPipeline(m_cull, VK_PIPELINE_BIND_POINT_COMPUTE);
    for (uint32_t i = 0; i < pool.m_jobs.size(); ++i) {
        ctx.push(CullPush{sprites, values, lit, counts, found, bins, i, pool.m_jobs[i].used, SpritePool::kSprites});
        vkCmdDispatch(ctx.cmd, (pool.m_jobs[i].used + 63) / 64, 1, 1);
    }
    computeBarrier(ctx.cmd);
    ctx.bindPipeline(m_sort, VK_PIPELINE_BIND_POINT_COMPUTE);
    const auto sort = [&](uint32_t mode, uint32_t groups) {
        ctx.push(SortPush{counts, found, bins, order, mode, SpritePool::kSprites});
        if (groups > 0) vkCmdDispatch(ctx.cmd, groups, 1, 1);
        else vkCmdDispatchIndirect(ctx.cmd, pool.m_counts.handle, offsetof(Counts, scatter));
    };
    sort(4, 1);
    sort(0, kBlocks);
    computeBarrier(ctx.cmd);
    sort(1, 1);
    computeBarrier(ctx.cmd);
    sort(2, kBlocks);
    computeBarrier(ctx.cmd);
    sort(3, 0);
    ve::vk::memoryBarrier(ctx.cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                          VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkBufferCopy all{0, 0, sizeof(Counts)};
    vkCmdCopyBuffer(ctx.cmd, pool.m_counts.handle, pool.m_readback[pool.m_slot].handle, 1, &all);

    ve::DepthTarget depth;
    depth.texture = renderer().sceneDepth();
    depth.readOnly = true;
    ctx.beginRendering({{renderer().sceneColor()}}, depth);
    ctx.bindPipeline(m_draw);
    const FogFront fog = VolumetricFogPass::front(graph());
    const auto smoke = EffectVolumePass::front(graph());
    ctx.push(DrawPush{sprites, values, lit, order, fog.height, fog.texture, graph().sampled(renderer().sceneDepth()),
                      smoke.color != ve::kNoTexture ? graph().sampled(smoke.color) : ve::kInvalidIndex,
                      smoke.color != ve::kNoTexture ? graph().sampled(smoke.distance) : ve::kInvalidIndex});
    vkCmdDrawIndirect(ctx.cmd, pool.m_counts.handle, 0, 1, sizeof(VkDrawIndirectCommand));
    ctx.endRendering();
}

void EffectSpritePass::onGui()
{
    ImGui::Text("Particles: %u alive, %u in view", m_pool->alive(), m_pool->drawn());
    ImGui::Text("Room set aside: %u of %u", m_pool->reserved(), SpritePool::kSprites);
    ImGui::TextDisabled("%.1f MB. Their motion is its own pass: Effect simulation", double(m_pool->memory()) / 1e6);
}

} // namespace vfx
