#include "vfx/Particles.hpp"

#include "vfx/EffectBudget.hpp"
#include "vfx/EffectLayerTools.hpp"
#include "vfx/EffectSprites.hpp"
#include "vfx/Vfx.hpp"

#include <ve/core/Engine.hpp>
#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>

#include <algorithm>
#include <cmath>
#include <random>

namespace vfx {

namespace {

constexpr uint32_t kMost = SpritePool::kSprites / 2;

/// What the GPU is told of an emitter.
GpuSprites valuesOf(const ParticleSettings& s, const glm::mat4& world, const glm::vec3& air)
{
    GpuSprites g;
    for (int i = 0; i < 3; ++i) g.rows[i] = {world[0][i], world[1][i], world[2][i], world[3][i]};
    g.ids.w = kSpritesBox;
    g.look.y = uint32_t(s.blend == ve::BlendMode::Additive ? SpriteLook::Glow : SpriteLook::Flat);
    g.look.z = uint32_t(s.stretchWithVelocity ? SpriteFacing::Motion : SpriteFacing::Camera);
    g.look.w = 1u | 1u << 8;
    g.shape = {std::max(s.spawnRadius, 0.0f), s.spawnBox};
    g.launch = glm::vec4(s.velocityRandom, 0.0f);
    // (With drag the air takes them along bit by bit; without, they have its speed from the start.)
    g.direction = glm::vec4(s.velocity + (s.drag > 0.0f ? glm::vec3(0.0f) : air), 0.0f);
    g.air = glm::vec4(s.drag > 0.0f ? air : glm::vec3(0.0f), 0.0f);
    g.life = {std::max(s.lifetimeMin, 1e-3f), std::max(s.lifetimeMax, 1e-3f), 1.0f - s.sizeRandom, 1.0f + s.sizeRandom};
    g.force = glm::vec4(s.gravity, std::max(s.drag, 0.0f));
    g.collide.x = float(s.collide ? SpriteHit::Die : SpriteHit::Through);
    g.draw = {std::abs(s.stretch), std::max(s.softness, 1e-3f), s.rotationSpeed, 1.0f};
    const float mid = std::clamp(s.midPoint, 1e-3f, 0.999f);
    g.bake(ve::Curve{{0.0f, std::abs(s.sizeStart)}, {1.0f, std::abs(s.sizeEnd)}}, 1.0f, ve::Gradient{{0.0f, s.colorStart}, {mid, s.colorMid}, {1.0f, s.colorEnd}}, glm::vec3(1.0f));
    return g;
}

} // namespace

bool ParticleEmitter::ready()
{
    const uint32_t room = std::clamp(settings.maxParticles, 1u, kMost);
    if (m_dies.size() != room) {
        m_sprites = nullptr;
        m_dies.assign(room, 0.0);
        m_born = 0;
    }
    if (!m_sprites) {
        SpritePool* pool = engine().isServer() ? nullptr : spritePool();
        m_sprites = pool ? pool->add(room) : nullptr;
        if (m_sprites) { // (its places are empty)
            static std::mt19937 seeds{std::random_device{}()};
            m_seed = uint32_t(seeds());
            m_born = 0;
            std::fill(m_dies.begin(), m_dies.end(), 0.0);
        }
    }
    return m_sprites != nullptr;
}

void ParticleEmitter::give(float dt, uint32_t births, bool scattered)
{
    const glm::vec4 wind = renderer().globalParam(SlotWind);
    const glm::vec3 air = glm::vec3(wind.x, 0.0f, wind.y) * wind.z * settings.windInfluence;
    GpuSprites g = valuesOf(settings, transform().worldMatrix(), air);
    g.ids.z = m_seed;
    // Places are filled in turn: none is taken while the one who has it lives.
    const uint32_t room = uint32_t(m_dies.size());
    uint32_t n = 0;
    for (; n < std::min(births, room); ++n) {
        double& dies = m_dies[(m_born + n) % room];
        if (dies > m_time) break;
        dies = m_time + double(launchSprite(g, m_born + n).life);
        m_last = std::max(m_last, dies);
    }
    m_born += n;
    if (!m_sprites) return;
    const auto texture = settings.texture ? settings.texture : pictureOf({}, settings.sprite == ParticleSettings::Sprite::Smoke ? SpritePicture::Smoke : SpritePicture::Soft);
    m_sprites->texture = texture;
    g.look.x = texture ? texture->index() : renderer().whiteTexture()->index();
    m_sprites->gpu = g;
    m_sprites->idle = false;
    m_sprites->step(dt, float(m_time), n, scattered);
}

void ParticleEmitter::burst(uint32_t count)
{
    ready();
    give(0.0f, count, false);
}

void ParticleEmitter::clear()
{
    if (m_sprites) m_sprites->clear();
    std::fill(m_dies.begin(), m_dies.end(), 0.0);
    m_born = 0;
    m_last = m_time;
}

uint32_t ParticleEmitter::alive() const
{
    return m_last > m_time ? uint32_t(std::count_if(m_dies.begin(), m_dies.end(), [&](double t) { return t > m_time; })) : 0u;
}

void ParticleEmitter::show(bool shown)
{
    if (m_sprites) m_sprites->idle = !shown;
}

void ParticleEmitter::update(float dt)
{
    if (!m_warm) {
        m_warm = true;
        constexpr float kStep = 0.1f;
        // (Older ones would be dead by now.)
        const float since = std::min({settings.prewarm, settings.lifetimeMax + kStep, 120.0f});
        for (float t = 0.0f; t < since; t += kStep) step(kStep);
    }
    step(dt);
}

void ParticleEmitter::step(float dt)
{
    m_time += double(dt);
    uint32_t births = 0;
    if (emitting && settings.rate > 0.0f) {
        const float away = glm::distance(transform().position(), renderer().frameData().camera.position);
        m_accumulator += dt * settings.rate * effectLimits().share(away);
        births = uint32_t(m_accumulator);
        m_accumulator -= float(births);
    }
    if (births == 0 && m_last <= m_time) { // nothing lives: its room is free for others
        m_sprites = nullptr;
        return;
    }
    ready();
    give(dt, births, true);
}

ve::Json effectOf(const ParticleEmitter& emitter)
{
    const ParticleSettings& s = emitter.settings;
    const auto list = [](const auto& v) {
        ve::Json out = ve::Json::array();
        for (int i = 0; i < int(v.length()); ++i) out.push_back(v[i]);
        return out;
    };
    const auto key = [](float at, const glm::vec4& c) { return ve::Json{at, c.r, c.g, c.b, c.a}; };
    const float speed = glm::length(s.velocity), r = glm::length(s.velocityRandom), longest = std::max(s.lifetimeMin, s.lifetimeMax);
    // The cone that holds most of the box.
    const float spread = speed > 1e-3f ? glm::degrees(std::atan2(r * 0.6f, speed)) : 180.0f;
    const float along = speed > 1e-3f ? glm::dot(glm::abs(s.velocity) / speed, s.velocityRandom) : r * 0.6f;
    const float mid = std::clamp(s.midPoint, 0.01f, 0.99f), large = std::max({s.sizeStart, s.sizeEnd, 1e-4f});
    const bool ball = glm::dot(s.spawnBox, s.spawnBox) == 0.0f && s.spawnRadius > 0.0f;
    const ve::Json fields = {{"burst", 0},
                             {"rate", s.rate},
                             {"shape", ball ? "Ball" : glm::dot(s.spawnBox, s.spawnBox) > 0.0f ? "Box" : "Point"},
                             {"shapeSize", list(ball ? glm::vec3(s.spawnRadius * 2.0f) : (s.spawnBox + s.spawnRadius * 0.6f) * 2.0f)},
                             {"life", {std::min(s.lifetimeMin, s.lifetimeMax), longest}},
                             {"direction", list(speed > 1e-3f ? s.velocity / speed : glm::vec3(0.0f, 1.0f, 0.0f))},
                             {"spread", spread},
                             {"speed", {std::max(speed - along, 0.0f), speed + along}},
                             {"weight", -s.gravity.y / 9.81f},
                             {"drag", s.drag},
                             {"look", s.blend == ve::BlendMode::Additive ? "Glow" : "Flat"},
                             {"picture", s.sprite == ParticleSettings::Sprite::Smoke ? "Smoke" : "Soft"},
                             {"size", {large * 2.0f * (1.0f - s.sizeRandom), large * 2.0f * (1.0f + s.sizeRandom)}},
                             {"sizeOverLife", {{0.0f, s.sizeStart / large}, {1.0f, s.sizeEnd / large}}},
                             {"color", {key(0.0f, s.colorStart), key(mid, s.colorMid), key(1.0f, s.colorEnd)}},
                             {"facing", s.stretchWithVelocity ? "Motion" : "Camera"},
                             {"stretch", s.stretch},
                             {"spin", glm::degrees(s.rotationSpeed)},
                             {"softness", s.softness}};
    ve::Json modules = ve::Json::array();
    if (s.windInfluence > 0.0f) modules.push_back({{"type", "Wind"}, {"enabled", true}, {"fields", {{"amount", s.windInfluence}, {"grip", s.drag > 0.0f ? 0.0f : 1.0f}}}});
    if (s.collide) modules.push_back({{"type", "Collision"}, {"enabled", true}, {"fields", {{"hit", "Die"}}}});
    const float round = std::max(longest, 1.0f);
    const ve::Json layer = {{"type", "Sprites"}, {"name", "Particles"}, {"enabled", true}, {"start", 0.0f}, {"length", round}, {"fields", fields}, {"modules", modules}};
    return {{"duration", round}, {"loop", true}, {"controls", ve::Json::array()}, {"layers", ve::Json::array({layer})}};
}

} // namespace vfx
