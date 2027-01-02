// The Editor's picture of where a biome, a sub-biome or a plant is, drawn on
// the ground (EditorTools::spread): worked out on a worker, again after each
// change and as the camera moves on.

#include "ve/editor/Editor.hpp"

#include "ve/assets/DataAsset.hpp"
#include "ve/core/Engine.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainMaps.hpp"

#include <cmath>
#include <format>

namespace ve {

namespace {

constexpr int kSide = 384;            // pixels
constexpr float kLargest = 2048.0f;   // m: of a bigger terrain only this much around the camera

// Dark blue (a little) over green to yellow (all of it): readable whatever colours one tells apart.
glm::vec3 spreadColor(float v)
{
    constexpr glm::vec3 a{59, 50, 130}, b{33, 145, 140}, c{253, 231, 37};
    return (v < 0.5f ? glm::mix(a, b, v * 2.0f) : glm::mix(b, c, v * 2.0f - 1.0f));
}

} // namespace

struct Editor::SpreadWork {
    jobs::Handle job;
    std::string key;     // what it was made for
    glm::vec4 area{0.0f};
    std::vector<uint8_t> pixels;
    float share = 0.0f;  // of the area: how much there is
};

void Editor::updateSpread(float dt)
{
    Terrain* terrain = m_mode == Mode::Edit ? Terrain::find(m_engine->scene()) : nullptr;
    const auto& want = m_tools.spread;
    if (!terrain || !want || want->name.empty()) {
        if (terrain && m_spread) terrain->setOverlay(nullptr, {});
        m_spread.reset();
        m_spreadNext.reset();
        m_spreadStatus.clear();
        return;
    }
    const auto d = terrain->data();
    const glm::vec2 lo = d->origin, size = d->boundsMax() - lo;
    const float side = std::min(std::max(size.x, size.y), kLargest);
    glm::vec2 at = lo;
    if (const GameObject* cam = camera(); cam && side < std::max(size.x, size.y)) {
        // (Moves in quarters: not a new picture for every step.)
        const glm::vec3 eye = cam->transform().position();
        const float step = side * 0.25f;
        at = glm::clamp(glm::round((glm::vec2(eye.x, eye.z) - side * 0.5f - lo) / step) * step + lo, lo, lo + glm::max(size - side, glm::vec2(0.0f)));
    }
    const std::string key = std::format("{}|{}|{}|{}|{}|{}|{}|{}", int(want->what), want->name, terrain->id(), terrain->version(), DataAssets::generation(), at.x, at.y,
                                        reinterpret_cast<uintptr_t>(terrain->maps().get()));
    if (key != m_spreadKey) {
        m_spreadKey = key;
        m_spreadSettled = 0.0f;
    }
    m_spreadSettled += dt;
    if (m_spreadNext && m_spreadNext->job.done()) {
        m_spread = std::exchange(m_spreadNext, nullptr);
        terrain->setOverlay(Texture::create2D(m_engine->renderer(), kSide, kSide, VK_FORMAT_R8G8B8A8_SRGB, m_spread->pixels.data(), m_spread->pixels.size(), false,
                                              SamplerType::LinearClamp, "Editor: where it grows"), m_spread->area);
        m_spreadStatus = m_spread->share <= 0.0f ? "Doesn't occur in the area shown" : m_spread->share < 0.001f ? "Covers less than 0.1% of the area shown" : std::format("Covers {:.1f}% of the area shown", m_spread->share * 100.0f);
    }
    // (A changed file reaches the plants a moment later: they look four times a second.)
    if (m_spreadNext || (m_spread && m_spread->key == key) || m_spreadSettled < 0.6f || m_engine->worldEditsHeld()) return;
    const auto value = terrain->spread(want->what, want->name);
    if (!value) {
        m_spreadStatus = "This terrain doesn't use it.";
        if (m_spread) terrain->setOverlay(nullptr, {});
        m_spread.reset();
        return;
    }
    auto work = std::make_shared<SpreadWork>();
    work->key = key;
    work->area = {at, at + side};
    work->job = jobs::submit(
        [w = std::weak_ptr(work), value, at, side](const std::atomic<bool>& cancelled) {
            std::vector<uint8_t> px(size_t(kSide) * kSide * 4);
            double sum = 0.0;
            for (int y = 0; y < kSide; ++y) {
                if (cancelled.load()) return;
                for (int x = 0; x < kSide; ++x) {
                    const float v = std::clamp(value(at + (glm::vec2(float(x), float(y)) + 0.5f) * side / float(kSide)), 0.0f, 1.0f);
                    sum += double(v);
                    const glm::vec3 c = v > 0.004f ? spreadColor(v) : glm::vec3(0.0f);
                    uint8_t* o = &px[(size_t(y) * kSide + size_t(x)) * 4];
                    o[0] = uint8_t(c.r), o[1] = uint8_t(c.g), o[2] = uint8_t(c.b);
                    o[3] = uint8_t(v > 0.004f ? 165.0f + 60.0f * v : 90.0f); // (nothing here: the ground, darker)
                }
            }
            if (const auto now = w.lock()) {
                now->pixels = std::move(px);
                now->share = float(sum / (double(kSide) * kSide));
            }
        },
        jobs::Lane::Background);
    m_spreadNext = std::move(work);
    if (!m_spread) m_spreadStatus = "Calculating...";
}

} // namespace ve
