#include "vfx/EffectPieces.hpp"

#include "vfx/EffectLayerTools.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/Model.hpp>
#include <ve/core/Engine.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/world/WaterSurface.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vfx {

namespace {

// --- Things that fly ------------------------------------------------------------------

/// How a layer's pieces or points start: the particles' own way (launchSprite).
GpuSprites launchOf(const EffectInstance& e, const glm::vec3& area, const glm::vec3& offset, const glm::vec3& direction, float spread, float outwards,
                    const glm::vec2& speed, const glm::vec2& life, const glm::vec2& size, float inherit, uint32_t seed)
{
    const float s = e.options.size;
    GpuSprites g;
    const glm::mat3 turn = glm::mat3_cast(e.rotation());
    const glm::vec3 at = e.toWorld(offset);
    for (int i = 0; i < 3; ++i) g.rows[i] = {turn[0][i], turn[1][i], turn[2][i], at[i]};
    g.ids.z = seed;
    g.shape = {float(SpriteShape::Ball), glm::max(area, glm::vec3(0.0f)) * 0.5f * s};
    g.launch = {speed.x * s, speed.y * s, std::cos(glm::radians(std::clamp(spread, 0.0f, 180.0f))), std::clamp(outwards, 0.0f, 1.0f)};
    g.direction = {unit(direction, {0.0f, 1.0f, 0.0f}), inherit};
    g.life = {std::max(life.x, 0.01f), std::max(life.y, 0.01f), size.x * s, size.y * s};
    g.motion = glm::vec4(e.options.velocity, 0.0f);
    return g;
}

struct Flying {
    glm::vec3 position, before, velocity;
    float left;
    bool resting = false;
};

/// Moves one; true in the step it hits something.
bool fly(Flying& f, float dt, float gravity, float drag, float bounce, float friction, float radius, glm::vec3& normal)
{
    f.before = f.position;
    f.left -= dt;
    if (f.resting) return false;
    f.velocity = (f.velocity + glm::vec3(0.0f, -gravity * dt, 0.0f)) * std::exp(-drag * dt);
    const glm::vec3 way = f.velocity * dt;
    const float far = glm::length(way);
    if (far < 1e-6f) return false;
    const auto hit = ve::Engine::get().physics().raycast(f.position, way, far + radius);
    if (!hit) {
        f.position += way;
        return false;
    }
    normal = hit->normal;
    f.position = hit->point + normal * radius;
    const float into = glm::dot(f.velocity, normal);
    if (into < 0.0f) {
        const glm::vec3 along = f.velocity - normal * into;
        f.velocity = along * (1.0f - friction) - normal * into * bounce;
    }
    if (normal.y > 0.5f && glm::length(f.velocity) < 0.6f) {
        f.velocity = glm::vec3(0.0f);
        f.resting = true;
    }
    return true;
}

// --- Debris ---------------------------------------------------------------------------

float hashed(const glm::vec3& p, uint32_t seed)
{
    const float n = std::sin(glm::dot(glm::round(p * 512.0f), glm::vec3(12.9898f, 78.233f, 37.719f)) * 0.01f + float(seed) * 4.7f) * 43758.5453f;
    return n - std::floor(n);
}

/// A rough piece, its longest side 1 m, thinnest along y: it comes to rest on that.
ve::MeshData pieceMesh(PieceShape shape, uint32_t variant)
{
    ve::MeshData m = shape == PieceShape::Chunk ? ve::primitives::icosphere(0.5f, 1) : ve::primitives::cube(glm::vec3(1.0f));
    for (ve::Vertex& v : m.vertices) { // (the same place moves the same way, whichever triangle it belongs to)
        const glm::vec3 p = v.position, r(hashed(p, variant), hashed(p, variant + 11u), hashed(p, variant + 23u));
        switch (shape) {
        case PieceShape::Chunk: v.position = p * (0.62f + 0.38f * r.x) * glm::vec3(1.0f, 0.62f, 0.8f); break;
        case PieceShape::Splinter: v.position = (p + (r - 0.5f) * glm::vec3(0.9f, 0.9f, 0.35f)) * glm::vec3(0.13f, 0.07f, 0.8f); break;
        case PieceShape::Plate: v.position = (p + (r - 0.5f) * glm::vec3(0.6f, 2.5f, 0.6f)) * glm::vec3(0.75f, 0.05f, 0.6f); break;
        }
    }
    m.makeFlatShaded();
    m.computeTangents();
    return m;
}

int g_pieces = 0; ///< debris there is, of all effects

class DebrisRun : public EffectRun {
public:
    ~DebrisRun() override { clear(); }

    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const DebrisLayer&>(l);
        if (m_seed == 0) m_seed = uint32_t(step.effect.random() * 16777216.0f) | 1u;
        m_part = 0.0f;
        add(layer, step.effect, int(std::lround(float(std::max(layer.burst, 0)) * std::max(step.effect.options.strength, 0.0f))));
    }

    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const DebrisLayer&>(l);
        EffectInstance& e = step.effect;
        const float s = e.options.size;
        if (step.on && layer.rate > 0.0f && layer.length > 0.0f) {
            m_part += layer.rate * std::max(e.options.strength, 0.0f) * step.dt;
            add(layer, e, int(m_part));
            m_part -= std::floor(m_part);
        }
        m_age += step.dt;
        if (m_material) { // (all of them share one: they cool together)
            const glm::vec4 hot = layer.glow.at(m_age / std::max({layer.life.x, layer.life.y, 0.01f}));
            m_material->setBaseColor(glm::vec4(layer.color * e.options.tint, 1.0f));
            m_material->setRoughness(layer.roughness).setMetallic(layer.metallic).setEmissive(glm::vec3(hot) * hot.a * e.options.tint);
        }
        m_points.clear();
        for (Piece& p : m_piecesList) {
            glm::vec3 normal(0.0f, 1.0f, 0.0f);
            const bool first = p.fresh;
            p.fresh = false;
            if (fly(p.f, step.dt, 9.81f * layer.weight * s, layer.drag, layer.bounce, layer.friction, p.size * 0.2f, normal)) {
                p.spin = (p.spin * 0.5f + glm::cross(normal, p.f.velocity) / std::max(p.size, 0.02f) * 0.5f) * (p.f.resting ? 0.0f : 1.0f);
                p.normal = normal;
            }
            const float turning = glm::length(p.spin);
            if (turning > 1e-3f) p.rotation = glm::normalize(glm::angleAxis(turning * step.dt, p.spin / turning) * p.rotation);
            if (p.f.resting) { // (it lies down on its flat side)
                glm::vec3 up = p.rotation * glm::vec3(0.0f, 1.0f, 0.0f);
                if (glm::dot(up, p.normal) < 0.0f) up = -up;
                p.rotation = glm::normalize(glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::rotation(up, p.normal), 1.0f - std::exp(-12.0f * step.dt)) * p.rotation);
            }
            m_points.push_back({p.f.before, p.f.position, p.f.left > 0.0f, first});
            if (ve::GameObject* o = p.object.get()) {
                o->transform().setRotation(p.rotation);
                o->transform().setLocalScale(glm::vec3(p.scale * std::clamp(p.f.left * 2.0f, 0.0f, 1.0f)));
                o->transform().setPosition(p.f.position - p.rotation * p.middle * o->transform().localScale().x);
            }
        }
        // (Points are told apart by their place: the ends go only when all of them have.)
        for (Piece& p : m_piecesList)
            if (p.f.left <= 0.0f && p.counted) {
                p.object.drop();
                p.counted = false;
                --g_pieces;
            }
        if (std::none_of(m_piecesList.begin(), m_piecesList.end(), [](const Piece& p) { return p.counted; })) m_piecesList.clear();
    }

    bool alive() const override { return !m_piecesList.empty(); }
    void clear() override
    {
        for (const Piece& p : m_piecesList) g_pieces -= p.counted ? 1 : 0;
        m_piecesList.clear();
        m_points.clear();
    }
    const std::vector<EffectPoint>* points() const override { return &m_points; }

private:
    struct Piece {
        Flying f;
        glm::quat rotation;
        glm::vec3 spin, normal{0.0f, 1.0f, 0.0f}, middle{0.0f};
        float size, scale;
        EffectHelper object;
        bool fresh = true, counted = true;
    };

    void add(const DebrisLayer& layer, EffectInstance& e, int count)
    {
        if (count <= 0) return;
        ve::Engine& engine = ve::Engine::get();
        SpritePool* pool = spritePool();
        if (!pool) return;
        if (m_piecesList.empty()) m_age = 0.0f;
        std::shared_ptr<ve::Model> model = layer.model.empty() ? nullptr : engine.assets().loadModel(layer.model);
        if (model && model->meshes.empty()) model = nullptr;
        if (!model && (!m_material || m_texture != layer.texture)) {
            m_material = engine.renderer().createStandardMaterial();
            m_texture = layer.texture;
            if (!m_texture.empty())
                if (auto t = engine.assets().loadTexture(m_texture)) m_material->setAlbedoTexture(t);
        }
        const GpuSprites launch = launchOf(e, layer.area, layer.offset, layer.direction, layer.spread, layer.outwards, layer.speed, layer.life, layer.size, layer.inherit, m_seed);
        for (; count > 0 && g_pieces < DebrisLayer::kMost; --count) {
            const LaunchedSprite at = launchSprite(launch, m_number++);
            Piece p;
            p.f = {at.position, at.position, at.velocity, at.life};
            p.size = p.scale = std::max(at.size, 0.001f);
            const glm::vec3 axis = unit({e.random() - 0.5f, e.random() - 0.5f, e.random() - 0.5f}, {1.0f, 0.0f, 0.0f});
            p.rotation = glm::angleAxis(e.random() * 6.2831853f, axis);
            p.spin = unit({e.random() - 0.5f, e.random() - 0.5f, e.random() - 0.5f}, {0.0f, 1.0f, 0.0f}) * glm::radians(layer.spin) * e.random();
            ve::GameObject& o = p.object.make(e, "Effect debris");
            auto& drawn = o.addComponent<ve::MeshRenderer>();
            drawn.castShadows = layer.castShadows;
            if (model) {
                const size_t part = m_number % model->meshes.size();
                drawn.mesh = model->meshes[part];
                if (part < model->meshMaterials.size()) drawn.materials = model->meshMaterials[part];
                const ve::AABB box = drawn.mesh->bounds();
                const glm::vec3 wide = box.max - box.min;
                p.middle = (box.min + box.max) * 0.5f;
                p.scale = p.size / std::max({wide.x, wide.y, wide.z, 1e-4f});
            } else {
                const uint32_t variant = m_number % 4u;
                const PieceShape shape = layer.shape;
                drawn.mesh = pool->mesh("effect piece " + std::to_string(int(shape)) + "/" + std::to_string(variant), [&] { return pieceMesh(shape, variant); });
                drawn.materials = {m_material};
            }
            o.transform().setPosition(at.position);
            o.transform().setRotation(p.rotation);
            o.transform().setLocalScale(glm::vec3(p.scale));
            m_piecesList.push_back(std::move(p));
            ++g_pieces;
        }
    }

    std::vector<Piece> m_piecesList;
    std::vector<EffectPoint> m_points;
    std::shared_ptr<ve::StandardMaterial> m_material;
    std::string m_texture;
    uint32_t m_seed = 0, m_number = 0;
    float m_part = 0.0f, m_age = 0.0f;
};

// --- Trail ----------------------------------------------------------------------------

class TrailRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const TrailLayer&>(l);
        EffectInstance& e = step.effect;
        m_thrown.clear();
        m_fresh = true;
        if (layer.from == TrailSource::Thrown) {
            if (m_seed == 0) m_seed = uint32_t(e.random() * 16777216.0f) | 1u;
            const GpuSprites launch = launchOf(e, glm::vec3(0.0f), layer.offset, layer.direction, layer.spread, 0.0f, layer.speed, layer.flight, glm::vec2(0.0f), 0.0f, m_seed);
            const int count = std::clamp(layer.count, 0, 256);
            for (int i = 0; i < count; ++i) {
                const LaunchedSprite p = launchSprite(launch, m_number++);
                m_thrown.push_back({p.position, p.position, p.velocity, p.life});
            }
        }
    }

    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const TrailLayer&>(l);
        follow(layer, step);
        const bool moving = std::any_of(m_points.begin(), m_points.end(), [](const EffectPoint& p) { return p.there; });
        if (!moving) m_left -= step.dt;
        else m_left = std::max(layer.life.x, layer.life.y) + 0.001f;
        SpriteEmitter* emitter = m_sprites.get();
        if (emitter) emitter->idle = m_left < 0.0f;
        if (m_left < 0.0f || m_points.empty()) return;

        const auto count = uint32_t(m_points.size());
        const float lives = std::max({layer.life.x, layer.life.y, 0.01f}), rate = std::clamp(layer.rate, 1.0f, 240.0f);
        // (Room for more points than there are: debris keeps coming.)
        if (!m_sprites.ready(uint32_t(std::min((std::ceil(rate * lives) + 4.0f) * float(count), float(SpritePool::kSprites / 4))), step)) return;
        emitter = m_sprites.get();
        emitter->idle = false;
        if (count != m_count) emitter->clear(); // (whose is which goes by their number)
        const bool again = count != m_count;
        m_count = count;
        m_sprites.set(layer, values(layer, step, count), layer.texture, layer.picture, step);

        m_part = moving ? m_part + rate * step.dt : 0.0f;
        const auto rounds = std::min(uint32_t(m_part), std::max(emitter->room / count, 1u));
        m_part -= std::floor(m_part);
        std::vector<GpuPoint> points;
        if (rounds > 0) {
            points.reserve(count);
            m_since.resize(count, glm::vec4(0.0f));
            for (uint32_t i = 0; i < count; ++i) {
                const EffectPoint& p = m_points[i];
                points.push_back({glm::vec4(p.before, p.there ? (p.fresh || again || m_since[i].w == 0.0f ? 2.0f : 1.0f) : 0.0f), glm::vec4(p.now, 0.0f)});
                m_since[i].w = p.there ? 1.0f : 0.0f;
            }
        } else if (again) {
            m_since.assign(count, glm::vec4(0.0f));
        }
        if (emitter->born + rounds > 0) emitter->step(step.dt, step.effect.total(), rounds * count, true, std::move(points));
    }

    bool alive() const override { return m_left >= 0.0f; }
    void clear() override
    {
        if (m_sprites.get()) m_sprites.get()->clear();
        m_thrown.clear();
        m_points.clear();
        m_since.clear();
        m_left = -1.0f;
    }
    SpriteEmitter* sprites() override { return m_sprites.get(); }
    const std::vector<EffectPoint>* points() const override { return &m_points; }

private:
    /// Where the points that leave the trail went in this step.
    void follow(const TrailLayer& layer, const EffectStep& step)
    {
        EffectInstance& e = step.effect;
        if (layer.from == TrailSource::Layer) {
            const std::vector<EffectPoint>* theirs = e.points(layer.layer);
            if (!theirs || theirs == &m_points) m_points.clear();
            else if (!theirs->empty() || m_points.empty()) m_points = *theirs;
            else
                for (EffectPoint& p : m_points) p.there = false; // (they are gone, what they left isn't)
            if (!step.on && layer.length > 0.0f)
                for (EffectPoint& p : m_points) p.there = false;
        } else if (layer.from == TrailSource::Effect) {
            const glm::vec3 now = e.toWorld(layer.offset);
            m_points = {{m_fresh ? now : m_last, now, step.on, m_fresh}};
            m_last = now;
            m_fresh = false;
        } else {
            m_points.clear();
            glm::vec3 normal;
            for (Flying& f : m_thrown) {
                const bool was = f.left > 0.0f;
                if (was && fly(f, step.dt, 9.81f * layer.weight * e.options.size, layer.flightDrag, 0.0f, 1.0f, 0.02f, normal)) f.left = 0.0f;
                m_points.push_back({f.before, f.position, was, m_fresh});
            }
            m_fresh = false;
        }
    }

    static GpuSprites values(const TrailLayer& layer, const EffectStep& step, uint32_t count)
    {
        const EffectInstance& e = step.effect;
        const float s = e.options.size;
        GpuSprites g; // (its middle is the effect's: what modules turn round)
        for (int i = 0; i < 3; ++i) g.rows[i].w = e.position()[i];
        g.ids.w = kSpritesFollow | (layer.ribbon ? kSpritesRibbon : 0u);
        g.look.y = uint32_t(layer.look);
        g.look.z = uint32_t(SpriteFacing::Camera);
        g.look.w = 1u | 1u << 8;
        g.launch = {0.0f, layer.drift * s, -1.0f, 0.0f};
        g.direction = {0.0f, 1.0f, 0.0f, layer.inherit};
        g.life = {std::max(layer.life.x, 0.001f), std::max(layer.life.y, 0.001f), layer.size.x * 0.5f * s, layer.size.y * 0.5f * s};
        // (A band's joints stay side by side: each as old and as wide as the next.)
        if (layer.ribbon) g.life.x = g.life.y = std::max(g.life.x, g.life.y), g.life.z = g.life.w = 0.5f * (g.life.z + g.life.w), g.launch.y *= 0.5f;
        g.force = {0.0f, layer.rise * s, 0.0f, std::max(layer.drag, 0.0f)};
        g.draw = {0.0f, layer.softness * s, glm::radians(20.0f), layer.brightness};
        g.surface = {0.3f, std::clamp(layer.seeThrough, 0.0f, 1.0f), 0.0f, float(count)};
        g.bake(layer.sizeOverLife, 1.0f, layer.color, e.options.tint);
        return g;
    }

    EffectSprites m_sprites;
    std::vector<Flying> m_thrown;
    std::vector<EffectPoint> m_points;
    std::vector<glm::vec4> m_since; ///< w: the point left something before
    glm::vec3 m_last{0.0f};
    uint32_t m_seed = 0, m_number = 0, m_count = 0;
    float m_part = 0.0f, m_left = -1.0f;
    bool m_fresh = true;
};

// --- Shake ----------------------------------------------------------------------------

float g_shake = 1.0f;

class ShakeRun : public EffectRun {
public:
    ~ShakeRun() override { give(nullptr, glm::vec3(0.0f), glm::vec3(0.0f)); }

    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const ShakeLayer&>(l);
        m_scene = &step.effect.scene();
        ve::Camera* camera = step.on ? m_scene->mainCamera() : nullptr;
        if (!camera) return give(nullptr, glm::vec3(0.0f), glm::vec3(0.0f));
        const float s = step.effect.options.size, far = glm::distance(camera->transform().position(), step.effect.position());
        const float from = layer.distance.x * s, to = std::max(layer.distance.y * s, from + 0.01f);
        const float near = 1.0f - glm::smoothstep(from, to, far);
        const float hard = layer.strength * layer.overTime.at(step.progress()) * near * near * g_shake;
        const float t = step.time * layer.speed, k = float(step.effect.seed() & 255u);
        const auto noise = [&](float o) { return 0.6f * std::sin(t * 2.1f + o * 7.3f + k) + 0.4f * std::sin(t * 4.7f + o * 3.1f + k * 1.7f); };
        give(camera, glm::vec3(noise(0.0f), noise(1.0f), 0.3f * noise(2.0f)) * 0.06f * hard, glm::vec3(noise(3.0f), 0.7f * noise(4.0f), 0.8f * noise(5.0f)) * 0.022f * hard);
    }
    void clear() override { give(nullptr, glm::vec3(0.0f), glm::vec3(0.0f)); }

private:
    /// Puts its share on a camera, and takes the last one off the camera it was on.
    void give(ve::Camera* camera, const glm::vec3& move, const glm::vec3& turn)
    {
        if (m_scene)
            if (ve::Camera* c = m_camera.get(*m_scene)) {
                c->viewOffset -= m_move;
                c->viewTurn -= m_turn;
                if (!camera && glm::length(c->viewOffset) < 1e-5f) c->viewOffset = glm::vec3(0.0f); // (what rounding leaves)
                if (!camera && glm::length(c->viewTurn) < 1e-5f) c->viewTurn = glm::vec3(0.0f);
            }
        m_camera = camera ? ve::ComponentRef<ve::Camera>(camera) : ve::ComponentRef<ve::Camera>();
        m_move = move;
        m_turn = turn;
        if (!camera) return;
        camera->viewOffset += move;
        camera->viewTurn += turn;
    }

    ve::Scene* m_scene = nullptr;
    ve::ComponentRef<ve::Camera> m_camera;
    glm::vec3 m_move{0.0f}, m_turn{0.0f};
};

// --- Event, Effect ----------------------------------------------------------------------

class EventRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const EventLayer&>(l);
        if (step.effect.onEvent) step.effect.onEvent(layer.event.empty() ? layer.name : layer.event);
    }
    void update(const EffectLayer&, const EffectStep&) override {}
};

class SplashRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        m_next = 0.0f;
        disturb(static_cast<const SplashLayer&>(l), step);
    }
    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const SplashLayer&>(l);
        if (!step.on || layer.every <= 0.0f) return;
        for (int n = 0; step.time >= m_next && n < 8; ++n) disturb(layer, step);
    }

private:
    void disturb(const SplashLayer& layer, const EffectStep& step)
    {
        m_next += std::max(layer.every, 0.01f);
        EffectInstance& e = step.effect;
        const float s = e.options.size, turn = e.random() * 6.2831853f, far = std::sqrt(e.random()) * layer.scatter * s;
        ve::WaterSurface::ensure(e.scene()).splash(e.toWorld(layer.offset) + glm::vec3(std::cos(turn) * far, 0.0f, std::sin(turn) * far), layer.radius * s, layer.strength * s);
    }
    float m_next = 0.0f;
};

class SubEffectRun : public EffectRun {
public:
    void begin(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const SubEffectLayer&>(l);
        if (layer.effect.empty() || step.effect.depth + 1 >= SubEffectLayer::kDeepest) return;
        EffectOptions o = step.effect.options;
        o.controls.clear();
        o.seed = uint32_t(step.effect.random() * 16777216.0f) | 1u;
        m_playing.push_back(std::make_unique<EffectInstance>(step.effect.scene(), layer.effect, step.effect.toWorld(layer.offset), o));
        m_playing.back()->depth = step.effect.depth + 1;
        m_playing.back()->onEvent = step.effect.onEvent;
        m_playing.back()->owner = step.effect.owner;
    }
    void update(const EffectLayer& l, const EffectStep& step) override
    {
        const auto& layer = static_cast<const SubEffectLayer&>(l);
        for (auto& e : m_playing) {
            e->options.size = step.effect.options.size * layer.size;
            e->options.strength = step.effect.options.strength * layer.strength;
            e->options.tint = step.effect.options.tint;
            e->options.velocity = step.effect.options.velocity;
            e->moveTo(step.effect.toWorld(layer.offset), step.effect.rotation() * rotationTo(layer.direction));
            if (!step.on && e->file().loop) e->stop(); // (one that repeats lasts as long as the layer)
            e->step(step.dt);
        }
        std::erase_if(m_playing, [](const auto& e) { return e->finished(); });
    }
    bool alive() const override { return !m_playing.empty(); }
    void clear() override { m_playing.clear(); }

private:
    std::vector<std::unique_ptr<EffectInstance>> m_playing; ///< (rounds of a repeating effect can overlap)
};

} // namespace

std::unique_ptr<EffectRun> DebrisLayer::run() const { return std::make_unique<DebrisRun>(); }
std::unique_ptr<EffectRun> TrailLayer::run() const { return std::make_unique<TrailRun>(); }
std::unique_ptr<EffectRun> ShakeLayer::run() const { return std::make_unique<ShakeRun>(); }
std::unique_ptr<EffectRun> EventLayer::run() const { return std::make_unique<EventRun>(); }
std::unique_ptr<EffectRun> SplashLayer::run() const { return std::make_unique<SplashRun>(); }
std::unique_ptr<EffectRun> SubEffectLayer::run() const { return std::make_unique<SubEffectRun>(); }

void setShakeAmount(float amount) { g_shake = std::max(amount, 0.0f); }
float shakeAmount() { return g_shake; }

void registerEffectPieces()
{
    ve::TypeRegistry& r = ve::TypeRegistry::get();
    r.add<DebrisLayer>("Debris", [](ve::TypeBuilder<DebrisLayer>& t) {
        using L = DebrisLayer;
        t.category("Layers").kindOf<EffectLayer>().about("Solid pieces that fly, bounce and come to rest: chunks, splinters, plates or parts of a model.");
        t.field("burst", &L::burst).range(0.0f, 200.0f).speed(0.1f).tooltip("Pieces made at once when the layer starts.").header("Emission");
        t.field("rate", &L::rate).range(0.0f, 100.0f).speed(0.1f).label("Spawn rate").unit("/s")
            .tooltip("Pieces made each second, for the length of the layer.");
        t.field("life", &L::life).range(0.1f, 120.0f).speed(0.02f).label("Lifetime").unit("s")
            .tooltip("How long each piece stays, picked at random in this range. It then shrinks away.").fromTo();
        t.field("area", &L::area).range(0.0f, 100.0f).speed(0.01f).label("Spawn area").unit("m")
            .tooltip("Pieces start anywhere in a ball of this size from end to end.");
        t.field("offset", &L::offset).speed(0.01f).unit("m").tooltip("Middle of the spawn area, measured from the effect.");
        t.enumField("shape", &L::shape, {"Chunk", "Splinter", "Plate"}).label("Built-in shape")
            .tooltip("Chunk is stone or earth, Splinter is wood, Plate is sheet metal or glass. Not used with a model.").header("Shape");
        t.field("model", &L::model).assets(".gltf .glb").tooltip("A model instead of the built-in shape. Each piece is one of its parts.");
        t.field("size", &L::size).range(0.005f, 20.0f).speed(0.005f).unit("m").tooltip("Longest side of each piece, picked at random in this range.").fromTo();
        t.field("color", &L::color).color().tooltip("Color of the built-in shapes. A model keeps its own materials.").header("Appearance");
        t.field("texture", &L::texture).assets(".png .jpg .tga .dds").tooltip("Picture on the built-in shapes, multiplied by the color.");
        t.field("roughness", &L::roughness).range(0.0f, 1.0f).speed(0.005f).tooltip("Built-in shapes: 0 is a mirror, 1 is dull.");
        t.field("metallic", &L::metallic).range(0.0f, 1.0f).speed(0.005f).tooltip("Built-in shapes: 0 is not metal, 1 is bare metal.");
        t.field("glow", &L::glow).label("Glow over life")
            .tooltip("Light the built-in shapes give off over their life, for hot pieces that cool. Black is none.");
        t.field("castShadows", &L::castShadows).tooltip("The pieces cast shadows.");
        t.field("direction", &L::direction).speed(0.01f).tooltip("Which way the pieces fly. Y is the effect's own up.").header("Movement");
        t.field("spread", &L::spread).range(0.0f, 180.0f).speed(0.5f).unit("°")
            .tooltip("How far from the direction pieces may stray. 180 sends them every way.");
        t.field("outwards", &L::outwards).range(0.0f, 1.0f).speed(0.005f).label("Outward bias")
            .tooltip("0 follows the direction, 1 flies away from the middle of the spawn area.");
        t.field("speed", &L::speed).range(0.0f, 200.0f).speed(0.05f).label("Start speed").unit("m/s")
            .tooltip("Speed at the start, picked at random in this range.").fromTo();
        t.field("inherit", &L::inherit).range(0.0f, 1.0f).speed(0.005f).label("Inherit velocity")
            .tooltip("Share of the effect's own motion that new pieces take along. 0 is none, 1 is all of it.");
        t.field("spin", &L::spin).range(0.0f, 5000.0f).speed(5.0f).label("Spin speed").unit("°/s")
            .tooltip("Fastest turn a piece can get. Each turns at a random speed up to this.");
        t.field("weight", &L::weight).range(-2.0f, 5.0f).speed(0.01f).label("Gravity scale")
            .tooltip("1 falls like a stone, 0 floats, below 0 rises.").header("Physics");
        t.field("drag", &L::drag).range(0.0f, 20.0f).speed(0.01f).label("Air drag").unit("/s").tooltip("How quickly the air slows the pieces. 0 is no drag.");
        t.field("bounce", &L::bounce).range(0.0f, 0.95f).speed(0.005f).label("Bounciness").tooltip("Share of the speed kept when bouncing off. 0 is none.");
        t.field("friction", &L::friction).range(0.0f, 1.0f).speed(0.005f).tooltip("Share of the speed along the surface lost at each hit.");
    });
    r.add<TrailLayer>("Trail", [](ve::TypeBuilder<TrailLayer>& t) {
        using L = TrailLayer;
        bool (*const thrown)(const L&) = [](const L& l) { return l.from == TrailSource::Thrown; };
        t.category("Layers").kindOf<EffectLayer>().about("Bands or puffs left behind by what moves: thrown points, debris, the effect itself.");
        t.enumField("from", &L::from, {"Thrown", "Effect", "Layer"}).label("Left by")
            .tooltip("Thrown: points thrown out for it. Effect: the effect itself as it moves. Layer: the pieces of a Debris layer or points of another Trail.").header("Source");
        t.field("layer", &L::layer).usableIf<L>([](const L& l) { return l.from == TrailSource::Layer; }).label("Layer to follow").tooltip("Name of the Debris or Trail layer that leaves it.");
        t.field("offset", &L::offset).usableIf<L>([](const L& l) { return l.from != TrailSource::Layer; }).speed(0.01f).unit("m").tooltip("Where the trail starts, measured from the effect.");
        t.field("count", &L::count).usableIf<L>(thrown).range(0.0f, 256.0f).speed(0.1f)
            .tooltip("How many points are thrown.").header("Thrown points");
        t.field("flight", &L::flight).usableIf<L>(thrown).range(0.01f, 30.0f).speed(0.01f).label("Flight time").unit("s")
            .tooltip("How long each point flies, picked at random in this range. It ends sooner if it hits something.").fromTo();
        t.field("direction", &L::direction).usableIf<L>(thrown).speed(0.01f).tooltip("Which way the points fly. Y is the effect's own up.");
        t.field("spread", &L::spread).usableIf<L>(thrown).range(0.0f, 180.0f).speed(0.5f).unit("°")
            .tooltip("How far from the direction points may stray. 180 sends them every way.");
        t.field("speed", &L::speed).usableIf<L>(thrown).range(0.0f, 400.0f).speed(0.05f).label("Start speed").unit("m/s")
            .tooltip("Speed of the points at the start, picked at random in this range.").fromTo();
        t.field("weight", &L::weight).usableIf<L>(thrown).range(-2.0f, 5.0f).speed(0.01f).label("Gravity scale").tooltip("1 falls like a stone, 0 flies straight, below 0 rises.");
        t.field("flightDrag", &L::flightDrag).usableIf<L>(thrown).range(0.0f, 20.0f).speed(0.01f).label("Air drag").unit("/s")
            .tooltip("How quickly the air slows the points. 0 is no drag.");
        t.field("ribbon", &L::ribbon).label("Continuous band").tooltip("Draws one band along the way instead of separate puffs.").header("Shape");
        t.field("rate", &L::rate).range(1.0f, 240.0f).speed(0.2f).label("Spawn rate").unit("/s")
            .tooltip("Puffs, or joints of the band, that each point leaves a second. More joints make a smoother band.");
        t.field("life", &L::life).range(0.01f, 60.0f).speed(0.01f).label("Lifetime").unit("s")
            .tooltip("How long the puffs stay, picked at random in this range. A band uses the longer.").fromTo();
        t.field("size", &L::size).range(0.0f, 50.0f).speed(0.005f).unit("m")
            .tooltip("Width of the puffs, picked at random in this range. A band uses the middle.").fromTo();
        t.field("sizeOverLife", &L::sizeOverLife).range(0.0f, 8.0f).tooltip("Multiplies the size from birth to death.");
        t.enumField("look", &L::look, {"Glow", "Lit", "Liquid", "Flat"}).label("Shading")
            .tooltip("Glow gives light. Lit takes the scene's light. Liquid is wet and glossy. Flat keeps its color whatever the light.").header("Appearance");
        t.field("color", &L::color).label("Color over life").tooltip("Color and opacity from birth to death. Values brighter than white glow.");
        t.field("brightness", &L::brightness).range(0.0f, 1000.0f).speed(0.05f).tooltip("Multiplies the color. 1 leaves it as it is.");
        t.enumField("picture", &L::picture, stillPictures()).label("Built-in picture")
            .tooltip("What a puff shows without a texture. A band shows a cut through its middle.");
        t.field("texture", &L::texture).assets(".png .jpg .tga .dds").tooltip("A picture of your own instead. A band shows a cut through its middle.");
        t.field("seeThrough", &L::seeThrough).range(0.0f, 1.0f).speed(0.005f).label("Translucency")
            .tooltip("Lit shading only: how much light passes through. 0 is solid, 1 is thin smoke.");
        t.field("softness", &L::softness).range(0.0f, 20.0f).speed(0.005f).unit("m")
            .tooltip("Fades the trail over this distance where it cuts into surfaces. 0 leaves a hard edge.");
        t.field("drift", &L::drift).range(0.0f, 20.0f).speed(0.01f).label("Spread speed").unit("m/s")
            .tooltip("How fast the trail spreads by itself.").header("Movement");
        t.field("rise", &L::rise).range(-20.0f, 20.0f).speed(0.01f).unit("m/s²").tooltip("How strongly the trail rises. Below 0 it sinks.");
        t.field("drag", &L::drag).range(0.0f, 20.0f).speed(0.01f).label("Air drag").unit("/s")
            .tooltip("How quickly the air slows the trail's own motion. 0 is no drag.");
        t.field("inherit", &L::inherit).range(0.0f, 1.0f).speed(0.005f).label("Inherit velocity")
            .tooltip("Share of the speed of what left it that the trail takes along. 0 is none, 1 is all of it.");
    });
    r.add<ShakeLayer>("Shake", [](ve::TypeBuilder<ShakeLayer>& t) {
        using L = ShakeLayer;
        t.category("Layers").kindOf<EffectLayer>().about("The camera trembles, less the further away it is.");
        t.field("strength", &L::strength).range(0.0f, 10.0f).speed(0.01f).tooltip("How hard the camera shakes. 1 is a heavy blow close by.");
        t.field("overTime", &L::overTime).range(0.0f, 1.0f).label("Strength over time").tooltip("Multiplies the strength over the length of the layer.");
        t.field("distance", &L::distance).range(0.0f, 2000.0f).speed(0.2f).unit("m").tooltip("Full strength up to the first distance, none beyond the second.");
        t.field("speed", &L::speed).range(0.5f, 60.0f).speed(0.05f).label("Shake speed").tooltip("How fast the camera trembles. Low sways, high rattles.");
    });
    r.add<EventLayer>("Event", [](ve::TypeBuilder<EventLayer>& t) {
        t.category("Layers").kindOf<EffectLayer>().about("Tells the game's code that the effect has come to this moment.");
        t.field("event", &EventLayer::event).label("Event name").tooltip("What the game's code is told. Empty uses the layer's name.");
    });
    r.add<SplashLayer>("Splash", [](ve::TypeBuilder<SplashLayer>& t) {
        using L = SplashLayer;
        t.category("Layers").kindOf<EffectLayer>().about("Disturbs the water the effect is at: a hole, rings and froth.");
        t.field("radius", &L::radius).range(0.05f, 30.0f).speed(0.01f).unit("m").tooltip("Radius of the water that is pushed down.");
        t.field("strength", &L::strength).range(0.0f, 2.0f).speed(0.005f).label("Push depth").unit("m")
            .tooltip("How far the water is pushed down. A pebble is about 0.05, a boulder 1.");
        t.field("every", &L::every).range(0.0f, 10.0f).speed(0.01f).label("Repeat interval").unit("s")
            .tooltip("Splashes again after this time, for the length of the layer. 0 splashes once.");
        t.field("scatter", &L::scatter).range(0.0f, 50.0f).speed(0.01f).label("Scatter radius").unit("m")
            .tooltip("Each splash lands at random within this distance. 0 is always the same place.");
        t.field("offset", &L::offset).speed(0.01f).unit("m").tooltip("Where the water is hit, measured from the effect.");
    });
    r.add<SubEffectLayer>("Effect file", [](ve::TypeBuilder<SubEffectLayer>& t) {
        using L = SubEffectLayer;
        t.category("Layers").kindOf<EffectLayer>().about("Another effect file, played as part of this one.");
        t.field("effect", &L::effect).assets(".effect").tooltip("The effect file to play.");
        t.field("offset", &L::offset).speed(0.01f).unit("m").tooltip("Where it plays, measured from this effect.");
        t.field("direction", &L::direction).speed(0.01f).tooltip("Which way its up points, relative to this effect.");
        t.field("size", &L::size).range(0.01f, 100.0f).speed(0.01f).label("Scale").tooltip("Makes everything in it larger or smaller. 1 is as made.");
        t.field("strength", &L::strength).range(0.0f, 20.0f).speed(0.01f).tooltip("Multiplies its particles and light. 1 is as made.");
    });
}

} // namespace vfx
