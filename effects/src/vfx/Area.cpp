#include "vfx/Area.hpp"

#include "vfx/Effect.hpp"
#include "vfx/EffectLayers.hpp"

#include <ve/core/Engine.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/FrameData.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>

namespace vfx {

namespace {

constexpr float kUnknown = -1e30f;
constexpr float kSquare = 10.0f; ///< m: a place for lights and volumes stands for the ground around it
constexpr float kSpotsReach = 160.0f; ///< m
constexpr int kLooksAtOnce = 400;

/// Particles at some distance: so many times larger, and that much fewer squared.
struct RingRange {
    float from, to, coarse, share;
};
constexpr RingRange kRings[] = {{0.0f, 45.0f, 1.0f, 0.5f}, {45.0f, 140.0f, 2.0f, 0.3f}, {140.0f, 1e9f, 4.5f, 0.2f}};

} // namespace

// --- Area -----------------------------------------------------------------------------

float Area::get(glm::ivec2 cell) const
{
    const auto at = m_chunks.find(key(chunkOf(cell)));
    return at == m_chunks.end() ? 0.0f : float(at->second.cell[size_t((cell.y & 15) * kChunk + (cell.x & 15))]) / 255.0f;
}

void Area::set(glm::ivec2 cell, float strength)
{
    const auto value = uint8_t(std::lround(std::clamp(strength, 0.0f, 1.0f) * 255.0f));
    const uint64_t k = key(chunkOf(cell));
    auto at = m_chunks.find(k);
    if (at == m_chunks.end()) {
        if (value == 0) return;
        at = m_chunks.emplace(k, Chunk{}).first;
    }
    Chunk& c = at->second;
    uint8_t& now = c.cell[size_t((cell.y & 15) * kChunk + (cell.x & 15))];
    if (now == value) return;
    const int more = int(value != 0) - int(now != 0);
    now = value;
    c.version = ++m_version;
    c.count += more;
    m_cells = size_t(std::ptrdiff_t(m_cells) + more);
    if (c.count == 0) m_chunks.erase(at);
}

void Area::fill(glm::vec2 centre, float radius, float strength)
{
    const glm::ivec2 lo = glm::ivec2(glm::floor(centre - radius)), hi = glm::ivec2(glm::ceil(centre + radius));
    for (int z = lo.y; z <= hi.y; ++z)
        for (int x = lo.x; x <= hi.x; ++x)
            if (glm::distance(glm::vec2(float(x), float(z)) + 0.5f, centre) <= radius) set({x, z}, strength);
}

void Area::clear()
{
    m_chunks.clear();
    m_cells = 0;
    ++m_version;
}

// --- AreaEffect -----------------------------------------------------------------------

struct AreaEffect::Ring {
    EffectSpread spread;
    std::unique_ptr<EffectInstance> instance;
};

AreaEffect::AreaEffect() = default;
AreaEffect::~AreaEffect() = default;

void AreaEffect::onDestroy()
{
    m_rings.clear();
    m_spots.clear();
}

float AreaEffect::groundAt(glm::ivec2 cell)
{
    auto [at, fresh] = m_heights.try_emplace(Area::key(Area::chunkOf(cell)));
    if (fresh) at->second.fill(kUnknown);
    float& h = at->second[size_t((cell.y & 15) * Area::kChunk + (cell.x & 15))];
    if (h != kUnknown) return h;
    const float x = float(cell.x) + 0.5f, z = float(cell.y) + 0.5f;
    ve::Scene& scene = gameObject().scene();
    if (const ve::Terrain* terrain = ve::Terrain::find(scene); terrain && terrain->data()) return h = terrain->height(x, z);
    if (m_looks <= 0) return transform().position().y; // (next time)
    --m_looks;
    ve::QueryFilter still;
    still.dynamics = false;
    const float top = transform().position().y + 60.0f;
    const auto hit = ve::Engine::get().physics().raycast({x, top, z}, {0.0f, -1.0f, 0.0f}, 200.0f, still);
    return h = hit ? hit->point.y : transform().position().y;
}

/// Sorts the cells into the rings they are seen in, and finds the places for the other layers.
void AreaEffect::gather(const glm::vec3& eye)
{
    for (auto& ring : m_rings) ring->spread.places.clear();
    struct Square {
        float sum = 0.0f;
        glm::vec3 middle{0.0f};
    };
    std::map<std::pair<int, int>, Square> squares;
    area.forEach([&](glm::ivec2 cell, float strength) {
        const glm::vec2 to = glm::vec2(cell) + 0.5f - glm::vec2(eye.x, eye.z);
        const float far = glm::length(to);
        if (far > distance) return;
        const float y = groundAt(cell);
        for (size_t i = 0; i < m_rings.size(); ++i) {
            // (one ring fades into the next)
            const RingRange& r = kRings[i];
            float share = std::min(r.to, distance) < 1e8f ? std::clamp((r.to * 1.15f - far) / (r.to * 0.3f), 0.0f, 1.0f) : 1.0f;
            if (i > 0) share = std::min(share, std::clamp((far - r.from * 0.85f) / (r.from * 0.3f), 0.0f, 1.0f));
            if (share > 0.0f) m_rings[i]->spread.add({float(cell.x), y, float(cell.y)}, strength * share / (spacing * spacing));
        }
        if (far < kSpotsReach) {
            Square& s = squares[{int(std::floor(float(cell.x) / kSquare)), int(std::floor(float(cell.y) / kSquare))}];
            s.sum += strength;
            s.middle += glm::vec3(float(cell.x) + 0.5f, y, float(cell.y) + 0.5f) * strength;
        }
    });

    // The strongest and nearest squares; one that plays already gives way only to a much better one.
    struct Candidate {
        float worth;
        glm::ivec2 square;
        float sum;
        glm::vec3 at;
    };
    std::vector<Candidate> best;
    for (const auto& [k, s] : squares) {
        const glm::ivec2 square{k.first, k.second};
        const glm::vec3 at = s.middle / std::max(s.sum, 1e-5f);
        const bool plays = std::any_of(m_spots.begin(), m_spots.end(), [&](const Spot& p) { return p.wanted && p.square == square; });
        best.push_back({std::min(s.sum, 30.0f) / (12.0f + glm::distance(at, eye)) * (plays ? 1.6f : 1.0f), square, s.sum, at});
    }
    const size_t count = std::min(best.size(), size_t(std::clamp(spots, 0, 32)));
    std::partial_sort(best.begin(), best.begin() + std::ptrdiff_t(count), best.end(), [](const Candidate& a, const Candidate& b) { return a.worth > b.worth; });
    for (Spot& p : m_spots) p.wanted = false;
    for (size_t i = 0; i < count; ++i) {
        const auto it = std::find_if(m_spots.begin(), m_spots.end(), [&](const Spot& p) { return p.square == best[i].square && !(p.instance && p.instance->stopped()); });
        Spot* spot = it == m_spots.end() ? nullptr : &*it;
        if (!spot) {
            spot = &m_spots.emplace_back();
            spot->square = best[i].square;
            spot->at = best[i].at;
            EffectOptions o;
            o.strength = 0.0f;
            spot->instance = std::make_unique<EffectInstance>(gameObject().scene(), effect, spot->at, o);
            spot->instance->part = EffectPart::Rest;
            spot->instance->owner = &gameObject();
        }
        spot->wanted = true;
        spot->at = best[i].at;
        spot->instance->options.strength = std::min(best[i].sum / (kSquare * kSquare * 0.3f), 1.5f);
    }
}

void AreaEffect::show(float dt)
{
    const auto t0 = std::chrono::steady_clock::now();
    if (effect != m_playing || (area.empty() && m_rings.empty())) {
        m_rings.clear();
        m_spots.clear();
        m_playing = effect;
        if (area.empty()) return;
    }
    if (effect.empty()) return;
    const auto file = EffectFile::get(effect);
    size_t kinds = 0; // (layers that share the particles)
    for (const auto& layer : file->layers) kinds += layer->enabled && dynamic_cast<const SpritesLayer*>(layer.get()) ? 1 : 0;
    if (m_rings.empty()) {
        for (size_t i = 0; i < std::size(kRings); ++i) {
            auto ring = std::make_unique<Ring>();
            ring->instance = std::make_unique<EffectInstance>(gameObject().scene(), effect, transform().position());
            ring->instance->part = EffectPart::Particles;
            ring->instance->spread = &ring->spread;
            m_rings.push_back(std::move(ring));
        }
        m_wait = 0.0f;
    }
    for (size_t i = 0; i < m_rings.size(); ++i) {
        m_rings[i]->spread.coarse = kRings[i].coarse;
        m_rings[i]->spread.most = uint32_t(float(std::clamp(most, 16, 100000)) * kRings[i].share / float(std::max<size_t>(kinds, 1)));
    }
    m_wait -= dt;
    if (m_wait <= 0.0f) {
        m_wait = 0.15f;
        m_looks = kLooksAtOnce;
        const ve::Camera* camera = gameObject().scene().mainCamera();
        gather(camera ? camera->transform().position() : transform().position());
    }
    for (auto& ring : m_rings) ring->instance->step(dt);
    for (Spot& p : m_spots) {
        if (!p.wanted) p.instance->stop();
        p.instance->moveTo(glm::mix(p.instance->position(), p.at, std::min(dt * 1.5f, 1.0f)), {1.0f, 0.0f, 0.0f, 0.0f});
        p.instance->step(dt);
    }
    std::erase_if(m_spots, [](const Spot& p) { return p.instance->stopped() && p.instance->finished(); });
    // All gone, and the last particle too.
    if (area.empty() && m_spots.empty()) {
        m_tail += dt;
        if (m_tail > 20.0f) m_rings.clear(), m_heights.clear();
    } else m_tail = 0.0f;
    m_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void AreaEffect::lateUpdate(float dt)
{
    if (ve::Engine::get().isServer()) return;
    show(dt);
}

void AreaEffect::previewInEditor(float dt)
{
    if (tryRadius <= 0.0f) {
        if (m_tried > 0.0f) area.clear();
        m_tried = 0.0f;
        show(dt);
        return;
    }
    m_tried = tryGrow > 0.0f && m_tried >= tryRadius ? m_tried + tryGrow * dt : tryRadius;
    if (m_tried > std::max(60.0f, tryRadius * 2.0f)) m_tried = tryRadius;
    const glm::vec3 p = transform().position();
    // (Only what changed: each change is sent to the graphics card.)
    std::vector<glm::ivec2> gone;
    const auto inside = [&](glm::ivec2 cell) {
        const float d = glm::distance(glm::vec2(cell) + 0.5f, glm::vec2(p.x, p.z));
        return d <= m_tried && (tryBand <= 0.0f || d >= m_tried - tryBand);
    };
    area.forEach([&](glm::ivec2 cell, float) { if (!inside(cell)) gone.push_back(cell); });
    for (const glm::ivec2 cell : gone) area.set(cell, 0.0f);
    const int reach = int(std::ceil(m_tried)) + 1;
    const glm::ivec2 middle = Area::cellAt(p);
    for (int z = -reach; z <= reach; ++z)
        for (int x = -reach; x <= reach; ++x)
            if (const glm::ivec2 cell = middle + glm::ivec2(x, z); inside(cell)) area.set(cell, 1.0f);
    show(dt);
}

// --- GroundLookPass -------------------------------------------------------------------

GroundLookPass::GroundLookPass() : RenderPass("Ground look", ve::RenderStage::Shadow, -100) {}

GroundLookPass::~GroundLookPass()
{
    renderer().setGroundLook({});
    if (m_upload[0].handle) m_upload.destroy(renderer().device());
}

void GroundLookPass::prepare(ve::FrameData& frame)
{
    m_copies.clear();
    std::vector<const AreaEffect*> shown;
    if (frame.scene && enabled)
        frame.scene->forEachActive<AreaEffect>([&](AreaEffect& a) {
            if (a.changesGround() && !a.area.empty() && shown.size() < size_t(kAreas)) shown.push_back(&a);
        });
    // (An area that has just gone leaves the map as it is: nobody reads its channel.)
    ve::Renderer::GroundLook look;
    if (shown.empty()) {
        renderer().setGroundLook(look);
        look.write(frame.globals);
        return;
    }
    ve::Device& d = renderer().device();
    constexpr size_t kBytes = size_t(Area::kChunk) * Area::kChunk * 4;
    if (m_map == ve::kNoTexture) {
        m_map = graph().createTexture("GroundLook", {.format = VK_FORMAT_R8G8B8A8_UNORM, .width = kTexels, .height = kTexels, .sampler = ve::SamplerType::LinearRepeat});
        for (ve::Buffer& b : m_upload.buffers) b = d.createBuffer(kBytes * kMostCopies, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, ve::MemoryUsage::CpuToGpu, "ground look upload");
        m_slots.resize(size_t(kSlots) * kSlots);
    }
    // Which area has which channel: it keeps it as long as it is shown.
    std::array<const AreaEffect*, kAreas> areas{};
    for (const AreaEffect* a : shown)
        for (int i = 0; i < kAreas; ++i)
            if (m_who[size_t(i)] == a->gameObject().id()) areas[size_t(i)] = a;
    bool changed = m_behind;
    for (const AreaEffect* a : shown) {
        if (std::find(areas.begin(), areas.end(), a) != areas.end()) continue;
        for (int i = 0; i < kAreas; ++i)
            if (!areas[size_t(i)]) {
                areas[size_t(i)] = a;
                m_who[size_t(i)] = a->gameObject().id();
                changed = true;
                for (Slot& s : m_slots) s.version[i] = ~0u;
                break;
            }
    }
    const glm::ivec2 middle = Area::chunkOf(Area::cellAt(frame.camera.position));
    changed |= middle != m_middle;
    m_middle = middle;
    for (int i = 0; i < kAreas; ++i) {
        const uint32_t v = areas[size_t(i)] ? areas[size_t(i)]->area.version() : 0;
        changed |= v != m_seen[size_t(i)];
        m_seen[size_t(i)] = v;
    }
    m_slot = FrameBuffers::slot(renderer());
    if (changed) {
        m_behind = false;
        auto* bytes = static_cast<uint8_t*>(m_upload[m_slot].mapped);
        for (int z = middle.y - kSlots / 2; z < middle.y + kSlots / 2; ++z)
            for (int x = middle.x - kSlots / 2; x < middle.x + kSlots / 2; ++x) {
                const glm::ivec2 chunk{x, z}, slotAt{x & (kSlots - 1), z & (kSlots - 1)};
                Slot& slot = m_slots[size_t(slotAt.y) * kSlots + size_t(slotAt.x)];
                std::array<const Area::Chunk*, kAreas> have{};
                bool same = slot.chunk == chunk;
                for (int i = 0; i < kAreas; ++i) {
                    if (!areas[size_t(i)]) continue;
                    const auto& chunks = areas[size_t(i)]->area.m_chunks;
                    const auto at = chunks.find(Area::key(chunk));
                    have[size_t(i)] = at == chunks.end() ? nullptr : &at->second;
                    same &= slot.version[i] == (have[size_t(i)] ? have[size_t(i)]->version : 0u);
                }
                if (same) continue;
                if (m_copies.size() >= size_t(kMostCopies)) {
                    m_behind = true;
                    continue;
                }
                uint8_t* out = bytes + m_copies.size() * kBytes;
                for (int i = 0; i < kAreas; ++i) {
                    for (int c = 0; c < Area::kChunk * Area::kChunk; ++c) out[c * 4 + i] = have[size_t(i)] ? have[size_t(i)]->cell[size_t(c)] : uint8_t(0);
                    slot.version[i] = have[size_t(i)] ? have[size_t(i)]->version : 0u;
                }
                slot.chunk = chunk;
                VkBufferImageCopy copy{};
                copy.bufferOffset = m_copies.size() * kBytes;
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageOffset = {slotAt.x * Area::kChunk, slotAt.y * Area::kChunk, 0};
                copy.imageExtent = {uint32_t(Area::kChunk), uint32_t(Area::kChunk), 1};
                m_copies.push_back(copy);
            }
    }
    look.texture = graph().sampled(m_map);
    look.size = float(kTexels);
    look.middle = (glm::vec2(middle)) * float(Area::kChunk);
    for (int i = 0; i < kAreas; ++i)
        if (const AreaEffect* a = areas[size_t(i)]) look.looks[size_t(i)] = {glm::clamp(a->tint, 0.0f, 1e3f), glm::vec4(glm::max(a->glow, glm::vec3(0.0f)), std::clamp(a->grass, 0.0f, 2.0f))};
    renderer().setGroundLook(look);
    look.write(frame.globals);
}

void GroundLookPass::declare(ve::PassBuilder& b)
{
    if (!m_copies.empty()) b.use(m_map, ve::Access::TransferDst);
}

void GroundLookPass::execute(ve::RenderContext& ctx)
{
    if (m_copies.empty()) return;
    vkCmdCopyBufferToImage(ctx.cmd, m_upload[m_slot].handle, ctx.graph->get(m_map).image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(m_copies.size()), m_copies.data());
    ctx.graph->transition(ctx.cmd, m_map, ve::Access::Sampled);
}

void registerArea()
{
    ve::TypeRegistry::get().add<AreaEffect>("AreaEffect", [](ve::TypeBuilder<AreaEffect>& t) {
        using A = AreaEffect;
        t.category("Effects").about("Plays an effect over a stretch of ground that changes its shape: a fire front, gas, frost. The game sets the area.");
        t.field("effect", &A::effect).assets(".effect")
            .tooltip("A looping effect whose particles start all over the area. Empty changes only the look of the ground.");
        t.field("spacing", &A::spacing).range(0.25f, 20.0f).speed(0.02f).unit("m")
            .tooltip("Each square with sides this long gets as many particles as the effect file says. Smaller is denser.");
        t.field("spots", &A::spots).range(0.0f, 16.0f).speed(0.05f).label("Light and sound spots")
            .tooltip("Most places where the effect's lights, volumes and sounds play. The strongest places near the camera are used.");
        t.field("most", &A::most).range(100.0f, 60000.0f).speed(50.0f).label("Particle limit").tooltip("Most particles over the whole area at once.");
        t.field("distance", &A::distance).range(10.0f, 2000.0f).speed(1.0f).label("Draw distance").unit("m")
            .tooltip("No particles are shown further from the camera than this.");
        t.field("tint", &A::tint).color().label("Ground tint")
            .tooltip("Color the ground and grass take on. Its opacity is how much of it, 0 is none.").header("Ground");
        t.field("glow", &A::glow).color().label("Ground glow").tooltip("Light the ground gives off where the area is strongest. Black is none.");
        t.field("grass", &A::grass).range(0.0f, 2.0f).speed(0.005f).label("Grass height")
            .tooltip("Height of the grass where the area is strongest. 1 is unchanged, 0 is none.");
        t.field("tryRadius", &A::tryRadius).range(0.0f, 100.0f).speed(0.05f).label("Radius").unit("m")
            .tooltip("Shows the effect on a circle in the editor only. The game sets the real area. 0 turns it off.").header("Editor preview");
        t.field("tryGrow", &A::tryGrow).range(0.0f, 20.0f).speed(0.01f).label("Growth speed").unit("m/s")
            .tooltip("How fast the preview circle grows before it starts over. 0 keeps its size.");
        t.field("tryBand", &A::tryBand).range(0.0f, 50.0f).speed(0.02f).label("Rim width").unit("m")
            .tooltip("Fills only the rim of the preview circle, this wide. 0 fills all of it.");
    });
}

} // namespace vfx
