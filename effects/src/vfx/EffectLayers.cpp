#include "vfx/EffectLayers.hpp"

#include "vfx/EffectBudget.hpp"
#include "vfx/EffectLayerTools.hpp"
#include "vfx/Vfx.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Decals.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace vfx {

const std::vector<std::string> kPictureNames = {"Soft", "Smoke", "Spark", "Ring", "Leaf", "Splat", "Burn", "Flame"};
std::vector<std::string> stillPictures() { return {kPictureNames.begin(), kPictureNames.end() - 1}; }

SpritePool* spritePool()
{
    const EffectSpritePass* pass = ve::Engine::get().renderer().graph().findPass<EffectSpritePass>();
    return pass ? pass->pool().get() : nullptr;
}

std::shared_ptr<ve::Texture> pictureOf(const std::string& file, SpritePicture picture)
{
    if (!file.empty())
        if (auto t = ve::Engine::get().assets().loadTexture(file)) return t;
    SpritePool* p = spritePool();
    return p ? p->picture(picture) : nullptr;
}

glm::vec3 unit(const glm::vec3& v, const glm::vec3& otherwise)
{
    const float len = glm::length(v);
    return len > 1e-6f ? v / len : otherwise;
}

float between(EffectInstance& e, const glm::vec2& range) { return glm::mix(range.x, range.y, e.random()); }

ve::GameObject& EffectHelper::make(EffectInstance& e, const char* name)
{
    drop();
    ve::GameObject& o = e.scene().spawn();
    o.setName(name);
    o.hideInHierarchy = true;
    o.runInEditor = true;
    m_scene = &e.scene();
    m_object = &o;
    return o;
}

ve::GameObject* EffectHelper::get() const { return m_scene ? m_object.get(*m_scene) : nullptr; }

void EffectHelper::drop()
{
    if (ve::GameObject* o = get()) o->destroy();
    m_object.reset();
}

bool EffectSprites::ready(uint32_t need, const EffectStep& step)
{
    if (m_emitter && need <= m_emitter->room && need * 4 + 256 > m_emitter->room) return true;
    SpritePool* p = spritePool();
    m_emitter = nullptr; // (its room may be just what is needed)
    m_emitter = p ? p->add(need) : nullptr;
    if (m_emitter) m_seed = uint32_t(step.effect.random() * 16777216.0f);
    return m_emitter != nullptr;
}

void EffectSprites::set(const EffectLayer& layer, const GpuSprites& values, const std::string& texture, SpritePicture picture, const EffectStep& step)
{
    if (m_file != texture || m_picture != picture || !m_emitter->texture) {
        m_file = texture;
        m_picture = picture;
        m_emitter->texture = pictureOf(m_file, m_picture);
    }
    m_emitter->gpu = values;
    m_emitter->gpu.ids.z = m_seed;
    const bool own = SpriteLook(values.look.y) == SpriteLook::Liquid && texture.empty();
    m_emitter->gpu.look.x = own || !m_emitter->texture ? ve::kInvalidIndex : m_emitter->texture->index();
    m_emitter->programs.clear();
    EffectStep with = step;
    with.sprites = m_emitter.get();
    for (const auto& module : layer.modules)
        if (module->enabled) module->apply(*m_emitter, with);
    if (m_emitter->gpu.collide.x != 0.0f) ground(step);
}

/// The plane under the effect: what is hit where the camera doesn't look.
void EffectSprites::ground(const EffectStep& step)
{
    m_look -= step.dt;
    const glm::vec3 at = step.effect.position();
    if (m_look <= 0.0f || glm::distance(at, m_lookedAt) > 0.5f) {
        m_look = 0.5f;
        m_lookedAt = at;
        m_ground = {0.0f, 1.0f, 0.0f, 1e9f};
        m_onWater = false;
        if (m_emitter->gpu.collide.w > 0.5f) {
            if (const ve::WaterSample w = ve::waterAt(step.effect.scene(), at.x, at.z); w.wet) {
                m_ground.w = w.surface;
                m_onWater = true;
            }
        }
        ve::QueryFilter still;
        still.dynamics = false;
        if (const auto hit = m_onWater ? std::nullopt : ve::Engine::get().physics().raycast(at + glm::vec3(0.0f, 0.3f, 0.0f), {0.0f, -1.0f, 0.0f}, 30.0f, still))
            if (hit->normal.y > 0.3f) m_ground = {hit->normal, glm::dot(hit->normal, hit->point)};
    }
    m_emitter->gpu.ground = m_ground;
    m_emitter->gpu.collide.w = m_onWater ? 1.0f : 0.0f;
}

namespace {

// --- Sprites ------------------------------------------------------------------------

class SpritesRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const SpritesLayer&>(l);
        if (!ready(layer, step)) return;
        set(layer, step);
        m_emitter->idle = false;
        m_part = 0.0f;
        const auto births = uint32_t(std::lround(float(std::max(layer.burst, 0)) * times(layer, step)));
        if (births > 0) give(step, 0.0f, births, false);
        if (births > 0) m_left = std::max(m_left, std::max(layer.life.x, layer.life.y));
    }

    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const SpritesLayer&>(l);
        // (A step more than they live: the GPU's sums may come out a hair shorter.)
        const bool over = !step.on && m_left < -kHair;
        m_left -= step.dt;
        if (m_emitter) m_emitter->idle = over;
        if (!m_emitter || over) return;
        if (!ready(layer, step)) return;
        set(layer, step);
        uint32_t births = 0;
        if (step.on && layer.rate > 0.0f && layer.length > 0.0f) {
            const float dt = std::min(step.dt, std::max(layer.length - (step.time - step.dt), 0.0f));
            m_part += layer.rate * times(layer, step) * dt;
            births = uint32_t(m_part);
            m_part -= float(births);
            if (births > 0) m_left = std::max(m_left, std::max(layer.life.x, layer.life.y));
        }
        if (m_emitter->born + births > 0) give(step, step.dt, births, true);
    }

    bool alive() const override { return m_emitter && m_left >= -kHair; }
    void clear() override
    {
        if (m_emitter) m_emitter->clear();
        m_left = 0.0f;
    }
    SpriteEmitter* sprites() override { return m_emitter; }

private:
    static constexpr float kHair = 1e-3f;

    bool ready(const SpritesLayer& layer, const EffectStep& step)
    {
        const bool is = m_sprites.ready(step.effect.spread ? std::max(step.effect.spread->most, 1u) : layer.most(step.effect), step);
        m_emitter = m_sprites.get();
        return is;
    }
    void set(const SpritesLayer& layer, const EffectStep& step)
    {
        GpuSprites g = layer.values(step);
        if (const EffectSpread* spread = step.effect.spread) {
            g.life.z *= spread->coarse;
            g.life.w *= spread->coarse;
            g.ids.w |= kSpritesFollow;
            g.direction.w = 0.0f;
        }
        m_sprites.set(layer, g, layer.texture, layer.picture, step);
    }
    /// How many times the particles the file says.
    static float times(const SpritesLayer& layer, const EffectStep& step)
    {
        const float away = glm::distance(step.effect.position(), ve::Engine::get().renderer().frameData().camera.position);
        const EffectSpread* spread = step.effect.spread;
        const float strength = std::max(step.effect.options.strength, 0.0f) * effectLimits().share(spread ? 60.0f : away);
        if (!spread) return strength;
        const float once = std::max(float(layer.most(step.effect)) - 1.0f, 1.0f);
        return std::min(strength * spread->total() / (spread->coarse * spread->coarse), float(spread->most) / once);
    }
    /// The GPU's share of a step.
    void give(const EffectStep& step, float dt, uint32_t births, bool scattered)
    {
        std::vector<GpuPoint> at;
        if (const EffectSpread* spread = step.effect.spread) {
            births = spread->places.empty() ? 0u : std::min({births, spread->most, 1024u});
            at.reserve(births);
            for (uint32_t i = 0; i < births; ++i) { // each somewhere on a square metre, likelier where the area is stronger
                const float pick = step.effect.random() * spread->total();
                const auto it = std::lower_bound(spread->places.begin(), spread->places.end(), pick, [](const glm::vec4& p, float v) { return p.w < v; });
                const glm::vec4 p((it == spread->places.end() ? std::prev(it) : it)->x + step.effect.random(),
                                  (it == spread->places.end() ? std::prev(it) : it)->y,
                                  (it == spread->places.end() ? std::prev(it) : it)->z + step.effect.random(), 1.0f);
                at.push_back({p, p});
            }
            m_emitter->gpu.surface.w = float(births);
        }
        m_emitter->step(dt, step.effect.total(), births, scattered, std::move(at));
    }

    EffectSprites m_sprites;
    SpriteEmitter* m_emitter = nullptr; ///< m_sprites'
    float m_part = 0.0f; ///< of the next particle
    float m_left = 0.0f; ///< seconds until the last one is dead
};

// --- Volume -------------------------------------------------------------------------

class VolumeRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const VolumeLayer&>(l);
        m_loop = loops(layer, step);
        m_plain.reset();
        if (!effectLimits().live && (layer.reacts || layer.quality > VolumeQuality::Normal)) { // (too much goes on: it plays a recording)
            m_plain.emplace(layer);
            m_plain->reacts = false;
            m_plain->quality = VolumeQuality::Normal;
        }
        if (m_loop && m_volume && !m_volume->idle) return; // (the next round: it just burns on)
        if (!m_volume) {
            const auto* pass = ve::Engine::get().renderer().graph().findPass<EffectVolumePass>();
            if (pass) m_volume = pass->pool()->add();
        }
        if (!m_volume) return;
        m_volume->restart();
        m_volume->idle = false;
        m_turn = layer.reacts || layer.shape == VolumeShape::Box ? 0.0f : step.effect.random() * 6.2831853f;
        m_left = 0.0f;
        m_fed = 0.0f;
        m_gone = false;
        m_at = step.effect.position();
    }

    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const VolumeLayer& layer = m_plain ? *m_plain : static_cast<const VolumeLayer&>(l);
        if (!m_volume || m_gone) return;
        EffectInstance& e = step.effect;
        VolumeEmitter& v = *m_volume;
        VolumeRecipe recipe = layer.recipe(m_loop);
        if (v.age > 0.0f && !(recipe == v.recipe)) { // (an edit)
            v.restart();
            m_fed = m_left = 0.0f;
        }
        v.recipe = recipe;
        v.live = layer.reacts || layer.quality > VolumeQuality::Normal;

        const bool on = step.on;
        if (on) m_left = 0.0f;
        else m_left += step.dt;
        const float lasts = std::max(layer.lasts, 0.05f);
        // A repeating recording can't burn out: it fades. What is simulated stops being fed, and thins out at its end.
        const float end = m_loop && !v.live ? std::min(lasts, 2.0f) : lasts;
        v.presence = std::clamp((end - m_left) / (m_loop && !v.live ? end : end * 0.35f), 0.0f, 1.0f);
        if (m_left > end) {
            m_gone = true;
            v.idle = true;
            return;
        }
        const glm::vec3 ahead = e.rotation() * glm::vec3(0.0f, 0.0f, 1.0f);
        v.yaw = m_turn + (glm::length(glm::vec2(ahead.x, ahead.z)) > 0.05f ? std::atan2(ahead.x, ahead.z) : 0.0f);
        v.size = std::max(e.options.size, 0.01f);
        v.position = e.position() + e.rotation() * glm::vec3(layer.offset.x, 0.0f, layer.offset.z) * v.size;
        if (!layer.onGround) v.position.y += (layer.offset.y - layer.height * 0.5f) * v.size;
        v.color = layer.color;
        v.brightness = layer.brightness * std::min(e.options.strength, 2.0f);
        v.flame = layer.flameColor * e.options.tint;
        v.detail = layer.detail;
        v.lampLight = layer.lampLight;
        v.lamps = e.lamps();

        VolumeEmitter::Step s{};
        s.dt = step.dt;
        s.time = m_fed;
        s.amount = on ? recipe.feedAt(m_fed) * std::min(e.options.strength, 1.0f) : 0.0f;
        m_fed += step.dt;
        if (v.live) {
            const float c = std::cos(v.yaw), n = std::sin(v.yaw);
            const auto local = [&](const glm::vec3& w) { return glm::vec3(c * w.x - n * w.z, w.y, n * w.x + c * w.z) / v.size; };
            s.shift = local(v.position - m_at);
            const glm::vec4 wind = ve::Engine::get().renderer().globalParam(SlotWind);
            s.wind = glm::vec4(local(glm::vec3(wind.x, 0.0f, wind.y) * wind.z * layer.wind), layer.reacts && layer.wind != 0.0f ? 0.6f : 0.0f);
        }
        m_at = v.position;
        v.step(s);
    }

    bool alive() const override { return m_volume && !m_gone; }
    void clear() override
    {
        if (m_volume) {
            m_volume->restart();
            m_volume->idle = true;
        }
        m_gone = true;
    }

private:
    static bool loops(const VolumeLayer& layer, const EffectStep& step)
    {
        const EffectFile& f = step.effect.file();
        return f.loop && layer.length > 0.0f && layer.length >= f.duration - 0.02f;
    }

    std::shared_ptr<VolumeEmitter> m_volume;
    std::optional<VolumeLayer> m_plain; ///< the layer as it plays instead, when live smoke would cost too much
    glm::vec3 m_at{0.0f};
    float m_turn = 0.0f, m_left = 0.0f, m_fed = 0.0f;
    bool m_loop = false, m_gone = false;
};

// --- Light --------------------------------------------------------------------------

class LightRun : public EffectRun {
public:
    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const LightLayer&>(l);
        const EffectOptions& o = step.effect.options;
        // (A layer without a length would be dark before anyone saw it.)
        const float bright = step.on ? layer.brightness * layer.brightnessOverTime.at(step.progress()) * o.strength : 0.0f;
        m_shines = bright > 0.0f;
        if (!m_shines) {
            m_light.drop();
            return;
        }
        ve::GameObject* lamp = m_light.get();
        if (!lamp) {
            lamp = &m_light.make(step.effect, "Effect light");
            lamp->addComponent<ve::PointLight>();
        }
        auto& light = *lamp->getComponent<ve::PointLight>();
        const float t = step.effect.total() * layer.flickerSpeed + float(step.effect.seed() & 1023u);
        const float noise = 0.5f + 0.25f * (std::sin(t * 6.28f) + std::sin(t * 3.73f + 1.3f)) * (0.6f + 0.4f * std::sin(t * 1.17f));
        const glm::vec4 c = layer.color.at(step.progress());
        light.color = glm::vec3(c) * c.a * o.tint;
        light.intensity = bright * (1.0f - std::clamp(layer.flicker, 0.0f, 1.0f) * noise);
        light.range = std::max(layer.range * o.size, 0.01f);
        light.castShadows = layer.castShadows;
        lamp->transform().setPosition(step.effect.toWorld(layer.offset));
        m_lamp = {step.effect.toWorld(layer.offset), light.color * light.intensity, light.range};
    }
    const EffectLamp* lamp() const override { return m_shines ? &m_lamp : nullptr; }

private:
    EffectHelper m_light;
    EffectLamp m_lamp;
    bool m_shines = false;
};

// --- Mark ---------------------------------------------------------------------------

ve::Decal decalOf(const std::shared_ptr<ve::Texture>& texture, const glm::vec4& color, float roughness, bool characters)
{
    ve::Decal d;
    d.albedoTexture = texture;
    d.color = color;
    d.roughness = roughness;
    d.roughnessOpacity = 1.0f;
    d.layers = characters ? ve::kDecalLayerWorld | ve::kDecalLayerCharacters : ve::kDecalLayerWorld;
    return d;
}

/// Sticks a decal to what it is on, if that can move.
void stick(ve::DecalSystem::Handle decal, const ve::RaycastHit& hit)
{
    if (hit.gameObject && hit.body && hit.body->type != ve::BodyType::Static)
        ve::Engine::get().renderer().decals().follow(decal, hit.gameObject->id(), hit.gameObject->transform().worldMatrix());
}

class MarkRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const MarkLayer&>(l);
        EffectInstance& e = step.effect;
        m_decal = ve::DecalSystem::kNone;
        const glm::vec3 way = e.rotation() * unit(layer.direction, {0.0f, -1.0f, 0.0f});
        const float back = 0.1f * e.options.size;
        ve::QueryFilter all;
        all.characters = layer.onCharacters;
        const auto hit = ve::Engine::get().physics().raycast(e.position() - way * back, way, layer.distance * e.options.size + back, all);
        if (!hit) return;
        m_point = hit->point;
        m_normal = hit->normal;
        m_size = between(e, layer.size) * e.options.size;
        m_spin = e.random() * 6.2831853f;
        m_texture = pictureOf(layer.texture, layer.picture);
        m_normals = layer.normalTexture.empty() ? nullptr : ve::Engine::get().assets().loadTexture(layer.normalTexture);
        const float stays = layer.stays > 0.0f ? layer.stays + layer.length : 0.0f;
        m_decal = ve::Engine::get().renderer().decals().spawn(look(layer, step), box(layer, 0.0f), stays, layer.fade);
        m_all.push_back(m_decal);
        m_moves = hit->gameObject && hit->body && hit->body->type != ve::BodyType::Static;
        stick(m_decal, *hit);
    }

    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const MarkLayer&>(l);
        if (m_decal == ve::DecalSystem::kNone || !step.on || (layer.sizeOverTime.constant() && layer.color.constant())) return;
        ve::DecalSystem& decals = ve::Engine::get().renderer().decals();
        decals.setLook(m_decal, look(layer, step));
        if (!m_moves) decals.setTransform(m_decal, box(layer, step.progress()));
    }

    void clear() override
    {
        for (const auto d : m_all) ve::Engine::get().renderer().decals().remove(d);
        m_all.clear();
    }

private:
    ve::Decal look(const MarkLayer& layer, const EffectStep& step) const
    {
        const float t = layer.length > 0.0f ? step.progress() : 0.0f;
        ve::Decal d = decalOf(m_texture, layer.color.at(t) * glm::vec4(step.effect.options.tint, 1.0f), layer.roughness, layer.onCharacters);
        d.normalTexture = m_normals;
        return d;
    }
    glm::mat4 box(const MarkLayer& layer, float t) const
    {
        const float s = std::max(m_size * layer.sizeOverTime.at(t), 1e-3f);
        return ve::DecalSystem::onSurface(m_point, m_normal, glm::vec2(s), std::clamp(s * 0.5f, 0.05f, 1.0f), m_spin);
    }

    ve::DecalSystem::Handle m_decal = ve::DecalSystem::kNone;
    std::vector<ve::DecalSystem::Handle> m_all;
    std::shared_ptr<ve::Texture> m_texture, m_normals;
    glm::vec3 m_point{0.0f}, m_normal{0.0f, 1.0f, 0.0f};
    float m_size = 1.0f, m_spin = 0.0f;
    bool m_moves = false;
};

// --- Sound --------------------------------------------------------------------------

class SoundRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const SoundLayer&>(l);
        EffectInstance& e = step.effect;
        std::vector<std::string> files;
        ve::FieldList list;
        list.separators = ";";
        for (const ve::FieldItem& item : ve::splitFieldItems(list, layer.clips)) files.push_back(item.name);
        const float pick = e.random(), pitch = between(e, layer.pitch);
        if (files.empty()) return;
        const auto clip = ve::Engine::get().assets().loadAudio(files[std::min(size_t(pick * float(files.size())), files.size() - 1)]);
        if (!clip) return;
        if (!layer.loop) {
            ve::OneShotSettings s;
            s.volume = layer.volume;
            s.position = e.position();
            s.pitch = pitch;
            s.bus = layer.bus;
            s.minDistance = std::max(layer.distance.x, 0.01f);
            s.maxDistance = std::max(layer.distance.y, s.minDistance + 0.01f);
            ve::Engine::get().audio().playOneShot(*clip, s);
            return;
        }
        ve::GameObject* o = m_source.get();
        const bool there = o != nullptr;
        if (!there) o = &m_source.make(e, "Effect sound");
        o->transform().setPosition(e.position());
        auto& source = there ? *o->getComponent<ve::AudioSource>() : o->addComponent<ve::AudioSource>();
        if (there && source.clip == clip && source.isPlaying()) return; // (the next round: it just goes on)
        source.clip = clip;
        source.volume = layer.volume;
        source.pitch = pitch;
        source.loop = true;
        source.minDistance = std::max(layer.distance.x, 0.01f);
        source.maxDistance = std::max(layer.distance.y, source.minDistance + 0.01f);
        source.bus = layer.bus;
        source.play();
    }

    void update(const EffectLayer&, const EffectStep& step) override
    {
        if (!step.on) m_source.drop();
        else if (ve::GameObject* o = m_source.get()) o->transform().setPosition(step.effect.position());
    }

private:
    EffectHelper m_source;
};

// --- Stains -------------------------------------------------------------------------

/// Follows some of the layer's particles on the CPU, the way the GPU moves them, to where they land.
class StainsRun : public EffectRun {
public:
    explicit StainsRun(const StainsModule& module) : m_type(module.type) {}

    void begin(const EffectLayer&, const EffectStep&) override { m_made = 0; }

    void update(const EffectLayer& layer, const EffectStep& step) override
    {
        const StainsModule* module = nullptr;
        for (const auto& m : layer.modules)
            if (m->type == m_type) module = static_cast<const StainsModule*>(m.get());
        if (!module || !step.sprites) return;
        const SpriteEmitter& sprites = *step.sprites;
        if (sprites.born < m_seen) m_seen = 0; // (it started over)
        const float share = std::clamp(module->share, 0.0f, 1.0f);
        for (; m_seen < sprites.born && m_made < module->most; ++m_seen) {
            // (every so many of them, so that a small burst has its share too)
            if (std::floor(float(m_seen % 10000u) * share + 0.999f) == std::floor(float(m_seen % 10000u + 1u) * share + 0.999f)) continue;
            const LaunchedSprite p = launchSprite(sprites.gpu, m_seen);
            m_drops.push_back({p.position, p.velocity, p.life});
            ++m_made;
        }
        m_seen = sprites.born;
        const GpuSprites& g = sprites.gpu;
        const glm::vec3 force(g.force), air(g.air);
        const float keep = std::exp(-g.force.w * step.dt);
        ve::QueryFilter all;
        all.characters = module->onCharacters;
        std::erase_if(m_drops, [&](Drop& d) {
            d.left -= step.dt;
            const glm::vec3 before = d.position;
            d.velocity = glm::mix(air, d.velocity + force * step.dt, keep);
            d.position += d.velocity * step.dt;
            const float far = glm::distance(before, d.position);
            if (far > 1e-5f)
                if (const auto hit = ve::Engine::get().physics().raycast(before, d.position - before, far, all)) {
                    land(*module, step.effect, d.velocity, *hit);
                    return true;
                }
            return d.left <= 0.0f;
        });
    }

    bool alive() const override { return !m_drops.empty(); }
    void clear() override
    {
        for (const auto d : m_all) ve::Engine::get().renderer().decals().remove(d);
        m_all.clear();
        m_drops.clear();
        m_seen = 0;
        m_made = 0;
    }

private:
    struct Drop {
        glm::vec3 position, velocity;
        float left;
    };

    void land(const StainsModule& module, EffectInstance& e, const glm::vec3& velocity, const ve::RaycastHit& hit)
    {
        const float wide = between(e, module.size) * e.options.size;
        // Flat in: a long one, along the way it came.
        const float into = std::abs(glm::dot(glm::normalize(velocity), hit.normal));
        const float longer = std::clamp(1.0f / std::max(into, 0.2f), 1.0f, 4.0f);
        glm::mat4 box = ve::DecalSystem::onSurface(hit.point, hit.normal, {wide, wide * longer}, std::clamp(wide, 0.05f, 0.5f));
        const glm::vec3 along = velocity - hit.normal * glm::dot(velocity, hit.normal);
        float spin = e.random() * 6.2831853f;
        if (longer > 1.15f) spin = std::atan2(-glm::dot(along, glm::normalize(glm::vec3(box[0]))), glm::dot(along, glm::normalize(glm::vec3(box[1]))));
        box = ve::DecalSystem::onSurface(hit.point, hit.normal, {wide, wide * longer}, std::clamp(wide, 0.05f, 0.5f), spin);
        ve::DecalSystem& decals = ve::Engine::get().renderer().decals();
        const auto decal = decals.spawn(decalOf(pictureOf(module.texture, module.picture), module.color * glm::vec4(e.options.tint, 1.0f), module.roughness, module.onCharacters),
                                        box, module.stays, module.fade);
        m_all.push_back(decal);
        stick(decal, hit);
    }

    std::string m_type;
    std::vector<Drop> m_drops;
    std::vector<ve::DecalSystem::Handle> m_all;
    uint32_t m_seen = 0; ///< particles looked at
    int m_made = 0;      ///< drops followed this round
};

} // namespace

// -----------------------------------------------------------------------------
// Layers
// -----------------------------------------------------------------------------

std::unique_ptr<EffectRun> SpritesLayer::run() const { return std::make_unique<SpritesRun>(); }
std::unique_ptr<EffectRun> VolumeLayer::run() const { return std::make_unique<VolumeRun>(); }
std::unique_ptr<EffectRun> LightLayer::run() const { return std::make_unique<LightRun>(); }
std::unique_ptr<EffectRun> MarkLayer::run() const { return std::make_unique<MarkRun>(); }
std::unique_ptr<EffectRun> SoundLayer::run() const { return std::make_unique<SoundRun>(); }

uint32_t SpritesLayer::most(const EffectInstance& effect) const
{
    const float lives = std::max(std::max(life.x, life.y), 0.01f);
    float n = float(std::max(burst, 0));
    if (rate > 0.0f) n += rate * std::min(length, lives + 0.1f);
    if (effect.file().loop) { // rounds that overlap
        const float round = effect.file().duration;
        n = std::min(n * (std::floor(lives / round) + 2.0f), float(std::max(burst, 0)) * (std::floor(lives / round) + 2.0f) + rate * (lives + 0.1f));
    }
    return uint32_t(std::clamp(std::ceil(n * std::max(effect.options.strength, 0.0f)) + 1.0f, 1.0f, float(SpritePool::kSprites / 2)));
}

VolumeRecipe VolumeLayer::recipe(bool loop) const
{
    VolumeRecipe r;
    constexpr int kCells[] = {32, 64, 96, 128};
    r.cells = kCells[std::clamp(int(quality), 0, 3)];
    r.width = std::max(width, 0.05f);
    r.tall = std::clamp(int(std::lround(std::max(height, 0.0f) / r.width * 8.0f)), 4, 16) * r.cells / 8;
    if (r.cells == 32) r.tall = r.tall / 8 * 8;
    r.feeds = std::max(length, 1.0f / 30.0f);
    r.total = r.feeds + std::max(lasts, 0.05f);
    r.loop = loop;
    if (loop) r.feeds = r.total = 0.0f;
    for (size_t i = 0; i < r.amount.size(); ++i) r.amount[i] = std::clamp(amountOverTime.at(float(i) / float(r.amount.size() - 1)), 0.0f, 1.0f);
    GpuFluid& f = r.fluid;
    f.source = glm::vec4(glm::max(sourceSize, glm::vec3(0.0f)) * 0.5f, onGround ? offset.y : height * 0.5f);
    f.launch = {float(shape), outwards, upwards, 0.618f};
    f.feed = {0.0f, fuel, heat, smoke};
    f.motion = {rise, swirl, 0.15f, smokeWeight};
    f.burning = {burnRate, swell, flameHeat, soot};
    f.fading = {cooling, smokeFade, thickness, 0.0f};
    f.shift.w = onGround ? 1.0f : 0.0f;
    return r;
}

GpuSprites SpritesLayer::values(const EffectStep& step) const
{
    const EffectInstance& e = step.effect;
    const float s = e.options.size;
    GpuSprites g;
    const glm::mat3 turn = glm::mat3_cast(e.rotation());
    const glm::vec3 at = e.toWorld(offset);
    for (int i = 0; i < 3; ++i) g.rows[i] = {turn[0][i], turn[1][i], turn[2][i], at[i]};
    g.ids.w = hollow ? 1u : 0u;
    g.look.y = uint32_t(look);
    g.look.z = uint32_t(facing);
    g.look.w = texture.empty() ? (picture == SpritePicture::Flame ? kFlameSheet | kFlameSheet << 8 : 1u | 1u << 8) : uint32_t(std::clamp(sheet.x, 1, 64)) | uint32_t(std::clamp(sheet.y, 1, 64)) << 8;
    g.shape = {float(shape), glm::max(shapeSize, glm::vec3(0.0f)) * 0.5f * s};
    g.launch = {speed.x * s, speed.y * s, std::cos(glm::radians(std::clamp(spread, 0.0f, 180.0f))), std::clamp(outwards, 0.0f, 1.0f)};
    g.direction = {unit(direction, {0.0f, 1.0f, 0.0f}), inherit};
    g.life = {std::max(life.x, 0.001f), std::max(life.y, 0.001f), size.x * 0.5f * s, size.y * 0.5f * s};
    g.force = {0.0f, -9.81f * weight * s, 0.0f, std::max(drag, 0.0f)};
    g.motion = glm::vec4(e.options.velocity, 0.0f);
    g.draw = {stretch, softness * s, glm::radians(spin), brightness};
    g.surface = {roughness, std::clamp(seeThrough, 0.0f, 1.0f), picturesPerSecond, 0.0f};
    g.bake(sizeOverLife, 1.0f, color, e.options.tint);
    return g;
}

// -----------------------------------------------------------------------------
// Modules
// -----------------------------------------------------------------------------

void WindModule::apply(SpriteEmitter& sprites, const EffectStep&) const
{
    const glm::vec4 wind = ve::Engine::get().renderer().globalParam(SlotWind);
    sprites.gpu.air += glm::vec4(wind.x, 0.0f, wind.y, 0.0f) * wind.z * amount;
    sprites.gpu.force.w += std::max(grip, 0.0f);
}

void TurbulenceModule::apply(SpriteEmitter& sprites, const EffectStep& step) const
{
    const float s = step.effect.options.size;
    sprites.gpu.churn = {strength * s, 1.0f / std::max(size * s, 0.01f), change, 0.0f};
}

void CollisionModule::apply(SpriteEmitter& sprites, const EffectStep&) const
{
    sprites.gpu.collide = {float(hit), std::clamp(bounce, 0.0f, 1.0f), std::clamp(friction, 0.0f, 1.0f), water ? 1.0f : 0.0f};
}

void VortexModule::apply(SpriteEmitter& sprites, const EffectStep& step) const
{
    sprites.gpu.vortex = {step.effect.rotation() * unit(axis, {0.0f, 1.0f, 0.0f}) * strength, pull};
}

void AttractModule::apply(SpriteEmitter& sprites, const EffectStep& step) const
{
    sprites.gpu.attract = {step.effect.toWorld(point), strength * step.effect.options.size};
}

void StainsModule::apply(SpriteEmitter&, const EffectStep&) const {}
std::unique_ptr<EffectRun> StainsModule::run() const { return std::make_unique<StainsRun>(*this); }

// -----------------------------------------------------------------------------
// Registration
// -----------------------------------------------------------------------------

namespace {
template <class T>
void sheetField(ve::TypeBuilder<T>& t, const char* name, glm::ivec2 T::*member)
{
    t.property(
         name, ve::FieldKind::Vec2, [member](const T& o) { return ve::Json::array({(o.*member).x, (o.*member).y}); },
         [member](T& o, const ve::Json& j) {
             const glm::vec2 v = ve::detail::vecFromJson(j, glm::vec2(o.*member));
             o.*member = glm::ivec2(glm::round(v));
         })
        .range(1.0f, 64.0f).speed(0.05f).label("Frame grid").tooltip("How many frames the texture holds, across and down. They play one after the other. 1 and 1 is a still picture.");
}
} // namespace

void registerEffectLayers()
{
    registerEffectPieces();
    ve::TypeRegistry& r = ve::TypeRegistry::get();
    r.add<EffectFile>("Effect", [](ve::TypeBuilder<EffectFile>& t) {
        t.category("Effects").asset({.extension = ".effect", .title = "Effect", .folder = "effects", .badge = "VFX", .color = {0.98f, 0.62f, 0.30f},
                                     .about = "Sparks, smoke, light, marks and sound that play together.", .component = "EffectPlayer", .field = "effect"});
        t.about("Sparks, smoke, light, marks and sound that play together.");
        t.field("duration", &EffectFile::duration).range(0.05f, 600.0f).speed(0.02f).unit("s").tooltip("Time until the effect repeats or ends.");
        t.field("loop", &EffectFile::loop).tooltip("Repeats until it is stopped: a fire, a leak, a fountain.");
    });
    r.add<SpritesLayer>("Sprites", [](ve::TypeBuilder<SpritesLayer>& t) {
        using L = SpritesLayer;
        t.category("Layers").kindOf<EffectLayer>().about("Many small pictures that fly: sparks, smoke, dust, drops, leaves.");
        t.field("burst", &L::burst).range(0.0f, 20000.0f).speed(0.5f).tooltip("Particles made at once when the layer starts.").header("Emission");
        t.field("rate", &L::rate).range(0.0f, 20000.0f).speed(0.5f).label("Spawn rate").unit("/s")
            .tooltip("Particles made each second, for the length of the layer.");
        t.field("life", &L::life).range(0.01f, 120.0f).speed(0.01f).label("Lifetime").unit("s")
            .tooltip("How long each particle lives, picked at random in this range.").fromTo();
        t.enumField("shape", &L::shape, {"Point", "Ball", "Box", "Disc"}).tooltip("The space the particles start in.").header("Spawn area");
        t.field("shapeSize", &L::shapeSize).range(0.0f, 1000.0f).speed(0.01f).unit("m").tooltip("Size of the shape from end to end.").usableIf<L>([](const L& l) { return l.shape != SpriteShape::Point; });
        t.field("hollow", &L::hollow).label("Surface only").tooltip("Particles start on the surface of the shape, not inside it.").usableIf<L>([](const L& l) { return l.shape != SpriteShape::Point; });
        t.field("offset", &L::offset).speed(0.01f).unit("m").tooltip("Middle of the shape, measured from the effect.");
        t.enumField("look", &L::look, {"Glow", "Lit", "Liquid", "Flat"}).label("Shading")
            .tooltip("Glow gives light. Lit takes the scene's light. Liquid is wet, glossy drops. Flat keeps its color whatever the light.").header("Appearance");
        t.field("color", &L::color).label("Color over life").tooltip("Color and opacity from birth to death. Values brighter than white glow.");
        t.field("brightness", &L::brightness).range(0.0f, 1000.0f).speed(0.05f).tooltip("Multiplies the color. 1 leaves it as it is.");
        t.field("seeThrough", &L::seeThrough).usableIf<L>([](const L& l) { return l.look == SpriteLook::Lit; }).range(0.0f, 1.0f).speed(0.005f).label("Translucency")
            .tooltip("How much light passes through, with Lit shading. 0 is solid, 1 is thin smoke.");
        t.field("roughness", &L::roughness).usableIf<L>([](const L& l) { return l.look == SpriteLook::Liquid; }).range(0.0f, 1.0f).speed(0.005f).tooltip("How dull liquid drops are. 0 is a mirror, 1 is dull.");
        t.field("softness", &L::softness).range(0.0f, 20.0f).speed(0.005f).unit("m")
            .tooltip("Fades particles over this distance where they cut into surfaces. 0 leaves a hard edge.");
        t.enumField("picture", &L::picture, kPictureNames).label("Built-in picture")
            .tooltip("What each particle shows without a texture. Liquid shading draws its own drops.").header("Picture");
        t.field("texture", &L::texture).assets(".png .jpg .tga .dds").tooltip("A picture of your own instead. Its opacity is the shape.");
        sheetField(t, "sheet", &L::sheet);
        t.field("picturesPerSecond", &L::picturesPerSecond).range(0.0f, 120.0f).speed(0.1f).label("Frame rate").unit("fps")
            .tooltip("How fast the frames of an animated picture play. 0 plays them once over the particle's life.");
        t.field("size", &L::size).range(0.0f, 200.0f).speed(0.005f).unit("m")
            .tooltip("Width of each particle, picked at random in this range.").fromTo().header("Size and facing");
        t.field("sizeOverLife", &L::sizeOverLife).range(0.0f, 4.0f).tooltip("Multiplies the size from birth to death.");
        t.enumField("facing", &L::facing, {"Camera", "Motion", "Ground", "Tumbling", "Upright"})
            .tooltip("Camera faces the viewer. Motion stretches along the flight. Ground lies flat, like a ring. Tumbling turns over, like a leaf. Upright stands, like a flame.");
        t.field("stretch", &L::stretch).range(0.0f, 2.0f).speed(0.002f).label("Motion stretch").unit("s")
            .tooltip("Motion facing: as long as the way flown in this time. Upright facing: how far it leans with its motion.");
        t.field("spin", &L::spin).range(0.0f, 2000.0f).speed(1.0f).label("Spin speed").unit("°/s")
            .tooltip("Fastest turn a particle can get. Each turns at a random speed up to this, either way.");
        t.field("direction", &L::direction).speed(0.01f)
            .tooltip("Which way the particles fly. Y is the effect's own up: away from the wall it hits.").header("Movement");
        t.field("spread", &L::spread).range(0.0f, 180.0f).speed(0.5f).unit("°")
            .tooltip("How far from the direction particles may stray. 180 sends them every way.");
        t.field("outwards", &L::outwards).range(0.0f, 1.0f).speed(0.005f).label("Outward bias")
            .tooltip("0 follows the direction, 1 flies away from the middle of the shape.");
        t.field("speed", &L::speed).range(-200.0f, 400.0f).speed(0.05f).label("Start speed").unit("m/s")
            .tooltip("Speed at birth, picked at random in this range.").fromTo();
        t.field("weight", &L::weight).range(-5.0f, 5.0f).speed(0.01f).label("Gravity scale").tooltip("1 falls like a stone, 0 floats, below 0 rises.");
        t.field("drag", &L::drag).range(0.0f, 50.0f).speed(0.02f).label("Air drag").unit("/s")
            .tooltip("How quickly the air slows the particles. 0 is no drag.");
        t.field("inherit", &L::inherit).range(0.0f, 1.0f).speed(0.005f).label("Inherit velocity")
            .tooltip("Share of the effect's own motion that new particles take along. 0 is none, 1 is all of it.");
    });
    r.add<VolumeLayer>("Volume", [](ve::TypeBuilder<VolumeLayer>& t) {
        using L = VolumeLayer;
        t.category("Layers").kindOf<EffectLayer>().about("Simulated smoke and fire in a box: fireballs, flames, smoke columns, gas.");
        t.enumField("shape", &L::shape, {"Ball", "Box", "Disc"}).tooltip("Shape of the source the smoke and fire come out of.").header("Source");
        t.field("sourceSize", &L::sourceSize).range(0.0f, 200.0f).speed(0.02f).unit("m").tooltip("Size of the source from end to end.");
        t.field("offset", &L::offset).speed(0.01f).unit("m").tooltip("Middle of the source, measured from the effect.");
        t.field("fuel", &L::fuel).range(0.0f, 1.0f).speed(0.005f).tooltip("How much comes out that can burn. More gives flames that last.");
        t.field("heat", &L::heat).range(0.0f, 1.5f).speed(0.005f).tooltip("How hot it comes out. 0 is cold, 1 is alight. Fuel burns only where it is hot.");
        t.field("smoke", &L::smoke).range(0.0f, 2.0f).speed(0.005f).tooltip("Smoke, steam or dust that comes out as it is, without burning.");
        t.field("amountOverTime", &L::amountOverTime).range(0.0f, 1.0f)
            .tooltip("How much the source gives over the length of the layer. A looping effect stays at the middle of the curve.");
        t.field("width", &L::width).range(0.1f, 300.0f).speed(0.05f).unit("m")
            .tooltip("Width of the box the smoke may fill. A large box for a small source looks coarse.").header("Simulation box");
        t.field("height", &L::height).range(0.1f, 600.0f).speed(0.05f).unit("m").tooltip("Height of the box. Works from half to twice its width.");
        t.field("onGround", &L::onGround).label("Solid floor").tooltip("The floor of the box stops the smoke. Turn it off for effects in mid-air.");
        t.enumField("quality", &L::quality, {"Coarse", "Normal", "Fine", "Very fine"})
            .tooltip("Detail of the simulation. Fine and Very fine are simulated each time instead of recorded once, so they cost more.");
        t.field("color", &L::color).color().label("Smoke color").tooltip("Color of the smoke.").header("Appearance");
        t.field("thickness", &L::thickness).range(0.0f, 100.0f).speed(0.02f).label("Density")
            .tooltip("How dense the smoke looks. Higher hides more of what is behind it.");
        t.field("detail", &L::detail).range(0.0f, 1.0f).speed(0.005f).label("Fine detail")
            .tooltip("Strength of the small billows drawn on top of the simulation. 0 is none.");
        t.field("flameColor", &L::flameColor).color().label("Flame tint").tooltip("Multiplies the color the flames get from their heat.");
        t.field("brightness", &L::brightness).range(0.0f, 200.0f).speed(0.05f).label("Flame brightness").tooltip("How brightly the flames glow.");
        t.field("lampLight", &L::lampLight).range(0.0f, 10.0f).speed(0.01f).label("Light from layers")
            .tooltip("How much this effect's Light layers light the smoke. 0 is not at all, 1 is as much as other things. Shows best in pale smoke.");
        t.field("outwards", &L::outwards).range(0.0f, 200.0f).speed(0.05f).label("Outward speed").unit("m/s")
            .tooltip("How fast it is thrown out from the source.").header("Movement");
        t.field("upwards", &L::upwards).range(-50.0f, 200.0f).speed(0.05f).label("Upward speed").unit("m/s")
            .tooltip("How fast it is thrown up. Below 0 throws it down.");
        t.field("rise", &L::rise).range(-20.0f, 60.0f).speed(0.05f).label("Heat lift").unit("m/s²").tooltip("How strongly heat lifts it.");
        t.field("smokeWeight", &L::smokeWeight).range(-20.0f, 20.0f).speed(0.02f).unit("m/s²").tooltip("How strongly smoke sinks. Below 0 it rises by itself.");
        t.field("swirl", &L::swirl).range(0.0f, 4.0f).speed(0.005f).tooltip("How much it churns and curls.");
        t.field("reacts", &L::reacts).label("React to wind")
            .tooltip("It takes the wind and trails behind a moving effect. Simulated each time instead of recorded once, so it costs more.");
        t.field("wind", &L::wind).range(0.0f, 4.0f).speed(0.01f).label("Wind influence")
            .tooltip("How much of the wind it takes. 1 is all of it. Needs React to wind.");
        t.field("lasts", &L::lasts).range(0.05f, 60.0f).speed(0.02f).label("Fade-out time").unit("s")
            .tooltip("Time until everything is gone once the source has stopped.").header("Burning");
        t.field("burnRate", &L::burnRate).range(0.1f, 50.0f).speed(0.02f).unit("/s").tooltip("How fast the fuel burns. Low gives long flames.");
        t.field("swell", &L::swell).range(0.0f, 20.0f).speed(0.02f).label("Expansion").tooltip("How much it swells as it burns.");
        t.field("flameHeat", &L::flameHeat).range(0.0f, 3.0f).speed(0.005f).tooltip("How hot the flames get: dull red, then orange, then white.");
        t.field("cooling", &L::cooling).range(0.0f, 10.0f).speed(0.005f).unit("/s").tooltip("How quickly flames cool into smoke.");
        t.field("soot", &L::soot).range(0.0f, 4.0f).speed(0.005f).tooltip("How much smoke the flames leave.");
        t.field("smokeFade", &L::smokeFade).range(0.0f, 10.0f).speed(0.005f).label("Smoke fading").unit("/s").tooltip("How quickly smoke thins out.");
    });
    r.add<LightLayer>("Light", [](ve::TypeBuilder<LightLayer>& t) {
        using L = LightLayer;
        t.category("Layers").kindOf<EffectLayer>().about("A lamp that shines for a moment or as long as the effect: a flash, the glow of a fire.");
        t.field("color", &L::color).label("Color over time").tooltip("Color of the light over the length of the layer.").header("Light");
        t.field("brightness", &L::brightness).range(0.0f, 10000.0f).speed(0.2f).tooltip("Brightness of the light, on the same scale as a point light.");
        t.field("brightnessOverTime", &L::brightnessOverTime).range(0.0f, 1.0f).tooltip("Multiplies the brightness over the length of the layer.");
        t.field("range", &L::range).range(0.1f, 200.0f).speed(0.05f).unit("m").tooltip("How far the light reaches.");
        t.field("offset", &L::offset).speed(0.01f).unit("m").tooltip("Place of the light, measured from the effect.");
        t.field("castShadows", &L::castShadows).tooltip("Objects in the light cast shadows. Costs more.");
        t.field("flicker", &L::flicker).range(0.0f, 1.0f).speed(0.005f).label("Flicker strength")
            .tooltip("0 is steady, 1 goes out at times.").header("Flicker");
        t.field("flickerSpeed", &L::flickerSpeed).range(0.0f, 60.0f).speed(0.05f).label("Flicker rate").unit("/s").tooltip("Flickers each second.");
    });
    r.add<MarkLayer>("Mark", [](ve::TypeBuilder<MarkLayer>& t) {
        using L = MarkLayer;
        t.category("Layers").kindOf<EffectLayer>().about("Something that stays on the surface the effect hits: a bullet hole, a scorch mark, a puddle.");
        t.field("direction", &L::direction).speed(0.01f).tooltip("Which way to look for a surface. Y is the effect's own up.").header("Surface");
        t.field("distance", &L::distance).range(0.0f, 100.0f).speed(0.02f).label("Search distance").unit("m")
            .tooltip("How far away the surface may be. Beyond it there is no mark.");
        t.field("onCharacters", &L::onCharacters).label("Mark characters").tooltip("The mark also shows on characters.");
        t.enumField("picture", &L::picture, stillPictures()).label("Built-in picture")
            .tooltip("What the mark looks like without a texture.").header("Appearance");
        t.field("texture", &L::texture).assets(".png .jpg .tga .dds").tooltip("A picture of your own instead. Its opacity is the shape.");
        t.field("normalTexture", &L::normalTexture).assets(".png .jpg .tga .dds").label("Normal map").tooltip("Gives the mark bumps and dents. Empty is flat.");
        t.field("color", &L::color).label("Color over time").tooltip("Color and opacity over the length of the layer. It then stays at the last one.");
        t.field("roughness", &L::roughness).range(0.0f, 1.0f).speed(0.005f).tooltip("0 is wet, 1 is dull.");
        t.field("size", &L::size).range(0.0f, 100.0f).speed(0.01f).unit("m")
            .tooltip("Width of the mark, picked at random in this range.").fromTo().header("Size");
        t.field("sizeOverTime", &L::sizeOverTime).range(0.0f, 1.0f).tooltip("Multiplies the size over the length of the layer, for a puddle that grows.");
        t.field("stays", &L::stays).range(0.0f, 3600.0f).speed(0.5f).label("Lifetime").unit("s")
            .tooltip("Time after the layer's end until the mark starts to fade. 0 keeps it until there are too many marks.").header("Fading");
        t.field("fade", &L::fade).range(0.0f, 600.0f).speed(0.1f).label("Fade time").unit("s").tooltip("How long the mark takes to fade away.");
    });
    r.add<SoundLayer>("Sound", [](ve::TypeBuilder<SoundLayer>& t) {
        using L = SoundLayer;
        t.category("Layers").kindOf<EffectLayer>().about("A sound: one of several at random, or one that goes on for the length of the layer.");
        t.field("clips", &L::clips).assetList(".wav .mp3 .ogg .flac").label("Sounds")
            .tooltip("Sound files. One is picked at random each time.").header("Playback");
        t.field("volume", &L::volume).range(0.0f, 4.0f).speed(0.01f).tooltip("1 is as loud as the file.");
        t.field("pitch", &L::pitch).range(0.1f, 4.0f).speed(0.005f)
            .tooltip("Picked at random in this range. 1 is as recorded, 2 is an octave higher.").fromTo();
        t.field("loop", &L::loop).tooltip("Goes on for the length of the layer instead of playing once.");
        t.field("distance", &L::distance).range(0.1f, 5000.0f).speed(0.5f).label("Hearing distance").unit("m")
            .tooltip("At its loudest up to the first distance, not heard beyond the second.").header("Mixing");
        t.field("bus", &L::bus).label("Sound group").tooltip("The group of sounds it belongs to, whose volume can be changed together.");
    });
    r.add<WindModule>("Wind", [](ve::TypeBuilder<WindModule>& t) {
        t.category("Modules").kindOf<EffectModule>().about("The scene's wind carries the particles.");
        t.field("amount", &WindModule::amount).range(-2.0f, 4.0f).speed(0.01f).label("Wind influence")
            .tooltip("Speed the particles end up at. 1 is as fast as the wind, below 0 is against it.");
        t.field("grip", &WindModule::grip).range(0.0f, 20.0f).speed(0.02f).label("Response").unit("/s")
            .tooltip("How quickly the particles take up the wind's speed. It adds to their air drag.");
    });
    r.add<TurbulenceModule>("Turbulence", [](ve::TypeBuilder<TurbulenceModule>& t) {
        t.category("Modules").kindOf<EffectModule>().about("Swirls in the air push the particles about.");
        t.field("strength", &TurbulenceModule::strength).range(0.0f, 500.0f).speed(0.05f).unit("m/s²").tooltip("How hard the swirls push.");
        t.field("size", &TurbulenceModule::size).range(0.02f, 100.0f).speed(0.01f).label("Swirl size").unit("m")
            .tooltip("Width of the swirls. Small ones jitter, large ones sway.");
        t.field("change", &TurbulenceModule::change).range(0.0f, 20.0f).speed(0.01f).label("Change rate").unit("/s")
            .tooltip("How quickly the swirls change. 0 keeps them as they are.");
    });
    r.add<CollisionModule>("Collision", [](ve::TypeBuilder<CollisionModule>& t) {
        t.category("Modules").kindOf<EffectModule>().about("The particles hit what the camera sees and the ground under the effect.");
        t.enumField("hit", &CollisionModule::hit, {"Through", "Bounce", "Stick", "Die"}).label("On contact")
            .tooltip("What a particle does when it hits something.");
        t.field("bounce", &CollisionModule::bounce).range(0.0f, 1.0f).speed(0.005f).label("Bounciness")
            .tooltip("Share of the speed kept when bouncing off. 0 is none, 1 is all of it.");
        t.field("friction", &CollisionModule::friction).range(0.0f, 1.0f).speed(0.005f).tooltip("Share of the speed along the surface lost at each hit.");
        t.field("water", &CollisionModule::water).label("Land on water")
            .tooltip("Over water only its surface stops the particles, nothing else. For drops that fall back in.");
    });
    r.add<VortexModule>("Vortex", [](ve::TypeBuilder<VortexModule>& t) {
        t.category("Modules").kindOf<EffectModule>().about("The particles turn round a line through the effect.");
        t.field("axis", &VortexModule::axis).speed(0.01f).tooltip("Direction of the line the particles turn round. Y is the effect's own up.");
        t.field("strength", &VortexModule::strength).range(-500.0f, 500.0f).speed(0.1f).unit("/s²")
            .tooltip("How hard particles are pushed round the line. Below 0 turns them the other way.");
        t.field("pull", &VortexModule::pull).range(-500.0f, 500.0f).speed(0.1f).label("Inward pull").unit("/s²")
            .tooltip("How hard particles are pulled towards the line, below 0 pushed away. Does nothing while Strength is 0.");
    });
    r.add<AttractModule>("Attract", [](ve::TypeBuilder<AttractModule>& t) {
        t.category("Modules").kindOf<EffectModule>().about("A point pulls the particles in or pushes them away.");
        t.field("point", &AttractModule::point).speed(0.01f).unit("m").tooltip("The point that pulls, measured from the effect.");
        t.field("strength", &AttractModule::strength).range(-500.0f, 500.0f).speed(0.1f).unit("m/s²")
            .tooltip("How hard the point pulls. Below 0 it pushes away.");
    });
    r.add<StainsModule>("Stains", [](ve::TypeBuilder<StainsModule>& t) {
        using M = StainsModule;
        t.category("Modules").kindOf<EffectModule>().about("Some particles leave a mark where they land: drops of liquid, soot, mud.");
        t.field("share", &M::share).range(0.0f, 1.0f).speed(0.005f).label("Share of particles")
            .tooltip("How many of the particles leave a mark where they land. 1 is all of them.");
        t.field("most", &M::most).range(0.0f, 200.0f).speed(0.1f).label("Stain limit").tooltip("Most stains it leaves each time the effect plays.");
        t.field("onCharacters", &M::onCharacters).label("Mark characters").tooltip("Particles also land on characters and mark them.");
        t.enumField("picture", &M::picture, stillPictures()).label("Built-in picture")
            .tooltip("What a stain looks like without a texture.").header("Appearance");
        t.field("texture", &M::texture).assets(".png .jpg .tga .dds").tooltip("A picture of your own instead. Its opacity is the shape.");
        t.field("size", &M::size).range(0.0f, 20.0f).speed(0.005f).unit("m")
            .tooltip("Width of each stain, picked at random in this range. Particles that land at a slant leave a longer one.").fromTo();
        t.field("color", &M::color).color().tooltip("Color and opacity of the stains.");
        t.field("roughness", &M::roughness).range(0.0f, 1.0f).speed(0.005f).tooltip("0 is wet, 1 is dull.");
        t.field("stays", &M::stays).range(0.0f, 3600.0f).speed(0.5f).label("Lifetime").unit("s")
            .tooltip("Time until a stain starts to fade. 0 keeps it until there are too many marks.").header("Fading");
        t.field("fade", &M::fade).range(0.0f, 600.0f).speed(0.1f).label("Fade time").unit("s").tooltip("How long a stain takes to fade away.");
    });
}

} // namespace vfx
