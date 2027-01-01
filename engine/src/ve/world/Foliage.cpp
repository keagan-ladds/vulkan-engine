#include "ve/world/WorldStreamer.hpp"
#include "ve/world/Foliage.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/ui/UiLayer.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/Noise.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <numbers>

namespace ve {

namespace {

constexpr float kSectorSize = 256.0f;   // far lists: world-aligned sectors (as the cook's)
constexpr float kSectorReach = 362.0f;  // a sector's diagonal (m)

// Near groups: with a far list, the loaded cells are the cull (a cell kept
// past viewDistance by the unload margin hides its far instances, so it must
// draw); without one, viewDistance.
float nearCull(const FoliageRules& d)
{
    return d.farDistance > d.viewDistance ? FLT_MAX : d.viewDistance;
}

using noise::hash4;
float unit(uint32_t h) { return noise::unitFloat(h); }

// Smooth 2D value noise in [0,1], 2 octaves. Not noise::fbm: its lattice uses
// hash4 (placement must stay identical to earlier versions).
float clusterNoise(glm::vec2 p, uint32_t seed)
{
    auto lattice = [&](int x, int z) { return unit(hash4(seed, 0x51ED27u, uint32_t(x), uint32_t(z))); };
    auto octave = [&](glm::vec2 q) {
        const glm::vec2 i = glm::floor(q);
        glm::vec2 f = q - i;
        f = f * f * (3.0f - 2.0f * f);
        const int x = int(i.x), z = int(i.y);
        return glm::mix(glm::mix(lattice(x, z), lattice(x + 1, z), f.x),
                        glm::mix(lattice(x, z + 1), lattice(x + 1, z + 1), f.x), f.y);
    };
    return octave(p) * 0.67f + octave(p * 2.03f + 17.0f) * 0.33f;
}

} // namespace

FoliageSystem::FoliageSystem(FoliageWorld world, FoliageSettings settings)
    : GameObject("Foliage"), m_world(std::move(world)), m_settings(settings)
{
    if (!m_world.height) throw std::runtime_error("FoliageWorld::height is required");
    if (!m_world.normal) {
        auto height = m_world.height;
        m_world.normal = [height](glm::vec2 p) {
            const float e = 0.5f;
            const float dx = height(p + glm::vec2(e, 0)) - height(p - glm::vec2(e, 0));
            const float dz = height(p + glm::vec2(0, e)) - height(p - glm::vec2(0, e));
            return glm::normalize(glm::vec3(-dx, 2.0f * e, -dz));
        };
    }
}

FoliageSystem::~FoliageSystem()
{
    stopWorkers(); // they read this system: wait for the running ones (a cell each)
    for (auto& [key, cell] : m_cells) destroyBodies(cell);
}

uint32_t FoliageSystem::addLayer(FoliageLayer layer)
{
    if (layer.variants.empty()) throw std::runtime_error("FoliageLayer '" + layer.name + "' has no variants");
    if (layer.spacing <= 0.0f) throw std::runtime_error("FoliageLayer::spacing must be > 0");
    for (const auto& a : layer.avoid) {
        if (a.layer >= m_layers.size()) throw std::runtime_error("FoliageLayer::avoid must name an earlier layer");
    }
    if (layer.seed == 0) layer.seed = 0x9E3779B9u * static_cast<uint32_t>(m_layers.size() + 1);
    // Groups first: if they can't be created (instance buffer full), nothing
    // half-built is left in m_layers.
    LayerData data{std::move(layer), {}, 0};
    ensureGroups(data);
    m_layers.push_back(std::move(data));
    m_rescan = true;
    return static_cast<uint32_t>(m_layers.size() - 1);
}

float FoliageExclusionShape::distance(glm::vec2 p) const
{
    if (path) {
        // Far from the path's bounds: a cheap lower bound is enough (callers
        // only care about the inside and a falloff of a few metres).
        constexpr float kNear = 32.0f;
        const float reach = halfWidth * path->maxWidth();
        const glm::vec2 lo(path->boundsMin().x, path->boundsMin().z), hi(path->boundsMax().x, path->boundsMax().z);
        const float outside = glm::length(glm::max(glm::max(lo - p, p - hi), glm::vec2(0.0f)));
        if (outside > reach + kNear) return outside - reach;
        if (lanes > 0) {
            // Wheel tracks: the nearest lane's edge (ragged), measured across the path.
            const float outer = laneOffset(lanes - 1, lanes, laneSpacing) + halfWidth + std::abs(edgeNoise);
            const float laneOutside = outside - outer;
            if (laneOutside > kNear) return laneOutside;
            const auto c = path->closest({p.x, 0.0f, p.y}, outer + kNear, true);
            if (!std::isfinite(c.separation)) return kNear;
            float best = FLT_MAX;
            for (int i = 0; i < lanes; ++i) {
                const float across = c.side - laneOffset(i, lanes, laneSpacing);
                const int edge = 2 * i + (across > 0.0f ? 1 : 0);
                const float half = std::max(halfWidth + edgeNoise * laneEdge(c.distance, edge, edgeSeed), 0.0f);
                best = std::min(best, std::abs(across) - half);
            }
            // Past an open path's ends: the distance beyond them too (elsewhere
            // separation and side differ only by the tangent's smoothing).
            const bool atEnd = !path->closed() && (c.distance <= 1e-3f || c.distance >= path->length() - 1e-3f);
            return atEnd ? std::max(best, std::sqrt(std::max(c.separation * c.separation - c.side * c.side, 0.0f))) : best;
        }
        const auto c = path->closest({p.x, 0.0f, p.y}, reach + kNear, true);
        return std::isfinite(c.separation) ? c.separation - halfWidth * c.width : kNear;
    }
    if (!box) return glm::length(p - center) - radius;
    const glm::vec2 d = p - center;
    const float c = std::cos(yaw), s = std::sin(yaw);
    // Into the box's frame (yaw turns local x towards -z, like a Transform rotation about Y).
    const glm::vec2 local(d.x * c - d.y * s, d.x * s + d.y * c);
    const glm::vec2 q = glm::abs(local) - halfExtents;
    return glm::length(glm::max(q, glm::vec2(0.0f))) + std::min(std::max(q.x, q.y), 0.0f);
}

glm::vec4 FoliageExclusionShape::bounds() const
{
    if (path) {
        const float r = lanes > 0 ? laneOffset(lanes - 1, lanes, laneSpacing) + halfWidth + std::abs(edgeNoise) : halfWidth * path->maxWidth();
        return {path->boundsMin().x - r, path->boundsMin().z - r, path->boundsMax().x + r, path->boundsMax().z + r};
    }
    const float r = box ? glm::length(halfExtents) : radius;
    return {center.x - r, center.y - r, center.x + r, center.y + r};
}

float FoliageExclusionShape::laneEdge(float along, int edge, uint32_t seed)
{
    // Two octaves along the edge: wanders over a metre or two, with a little grit.
    const float n = noise::fbm({along * 0.9f, float(edge) * 7.31f + 0.5f}, 3, 811u + seed * 92821u);
    return std::clamp((n - 0.5f) * 3.0f, -1.0f, 1.0f); // (fbm stays near 0.5: stretched to use the range)
}

void FoliageSystem::addExclusion(glm::vec2 center, float radius)
{
    FoliageExclusionShape e;
    e.center = center;
    e.radius = radius;
    addExclusion(e);
}

void FoliageSystem::addExclusion(const FoliageExclusionShape& shape)
{
    stopWorkers();
    m_exclusions.push_back(shape);
    hashExclusions();
}

void FoliageSystem::setExclusions(std::vector<FoliageExclusionShape> shapes, glm::vec4 area)
{
    stopWorkers(); // they read the exclusions
    m_exclusions = std::move(shapes);
    hashExclusions();
    replaceCells(area);
}

std::shared_ptr<InstanceGroup> FoliageSystem::makeGroup(const LayerData& layer, const InstanceGroupDesc& g, uint32_t wanted)
{
    // The shared instance buffer (RendererSettings::maxInstances) may not hold
    // what a dense layer asks for: take half of what's left rather than fail
    // (and leave the other half for the layers and props still to come). The
    // layer then fills up early, which its own "is full" warning reports.
    uint32_t room = renderer().instanceRoom();
    // Groups just replaced (an edited type) give their room back a few frames late.
    if (wanted + wanted / 4 > room) room = renderer().reclaimInstanceRoom();
    uint32_t capacity = wanted;
    if (wanted + wanted / 4 > room) {
        capacity = room / 2; // (0 when there's none: a group that shows nothing)
        log::warn("Foliage layer '{}' ({}): wants {} instances but the instance buffer has room for {}; using {}. "
                  "Raise RendererSettings::maxInstances, or lower the type's density or maxInstances",
                  layer.desc.name, g.name, wanted, room, capacity);
    }
    return renderer().createInstanceGroup(g, capacity);
}

void FoliageSystem::ensureGroups(LayerData& layer)
{
    const FoliageLayer& d = layer.desc;
    uint32_t capacity = d.maxInstances;
    if (capacity == 0) {
        // Everything in the loaded disc at full density, capped.
        const float r = d.viewDistance * m_settings.unloadMargin + m_settings.cellSize * 1.5f;
        const double area = std::numbers::pi * double(r) * double(r);
        const double perCell = std::clamp(double(d.probability), 0.0, 1.0) / (double(d.spacing) * d.spacing);
        capacity = static_cast<uint32_t>(std::min(area * perCell, 60000.0));
    }
    const uint32_t perVariant = capacity / uint32_t(d.variants.size()) + capacity / uint32_t(d.variants.size()) / 4 + 64;
    layer.capacity = perVariant;
    layer.groups.assign(1 + d.states.size(), {});
    for (const auto& chain : d.variants) {
        InstanceGroupDesc g;
        g.name = d.name;
        g.lods = chain;
        g.castShadows = d.castShadows;
        g.cullDistance = nearCull(d);
        g.shadowDistance = d.shadowDistance;
        layer.groups[0].push_back(makeGroup(layer, g, perVariant));
    }
    if (d.farDistance <= d.viewDistance) return;
    uint32_t far = d.farMaxInstances;
    if (far == 0) {
        // The ring between the near cells and the far edge (+ a sector's reach), at full density, capped.
        const double r0 = d.viewDistance * 0.75, r1 = d.farDistance * m_settings.unloadMargin + kSectorReach;
        const double perArea = std::clamp(double(d.probability), 0.0, 1.0) / (double(d.spacing) * d.spacing);
        far = static_cast<uint32_t>(std::min(std::numbers::pi * (r1 * r1 - r0 * r0) * perArea, 60000.0));
    }
    const uint32_t farPerVariant = far / uint32_t(d.variants.size()) + far / uint32_t(d.variants.size()) / 4 + 64;
    for (const auto& chain : d.variants) {
        InstanceGroupDesc g;
        g.name = d.name + " (far)";
        InstanceLod last = chain.back();
        last.screenSize = 0.0f;
        last.maxDistance = FLT_MAX;
        g.lods = {last};
        g.castShadows = d.castShadows && d.shadowDistance > d.viewDistance;
        g.cullDistance = d.farDistance;
        g.shadowDistance = d.shadowDistance;
        layer.farGroups.push_back(makeGroup(layer, g, farPerVariant));
    }
}

InstanceGroup* FoliageSystem::groupFor(LayerData& layer, uint32_t state, uint32_t variant, int* index)
{
    *index = -1;
    if (state == kFoliageRemoved || state >= layer.groups.size()) return nullptr;
    const auto& chains = state == 0 ? layer.desc.variants : layer.desc.states[state - 1].variants;
    if (chains.empty()) return nullptr; // an invisible state
    auto& groups = layer.groups[state];
    if (groups.empty()) {
        // Extra states' groups appear when first needed (most never are).
        const uint32_t cap = std::max(layer.capacity / 4, 256u);
        for (const auto& chain : chains) {
            InstanceGroupDesc g;
            g.name = layer.desc.name + " (" + layer.desc.states[state - 1].name + ")";
            g.lods = chain;
            g.castShadows = layer.desc.castShadows;
            g.cullDistance = nearCull(layer.desc);
            g.shadowDistance = layer.desc.shadowDistance;
            groups.push_back(makeGroup(layer, g, cap));
        }
    }
    *index = int(variant % groups.size());
    return groups[size_t(*index)].get();
}

const std::vector<Collider>& FoliageSystem::collidersFor(const LayerData& layer, uint32_t state) const
{
    static const std::vector<Collider> none;
    if (state == 0) return layer.desc.colliders;
    if (state == kFoliageRemoved || state > layer.desc.states.size()) return none;
    return layer.desc.states[state - 1].colliders;
}

uint64_t FoliageSystem::cellKey(uint32_t layer, int cx, int cz)
{
    // Same packing as an instance id (layer, 24-bit x, 24-bit z), with cell coordinates.
    return FoliageInstanceId{layer, cx, cz}.packed();
}

// -----------------------------------------------------------------------------
// Placement (pure functions of the layer seed and grid position)
// -----------------------------------------------------------------------------

namespace {

float clusterChance(const FoliageLayer& L, glm::vec2 p)
{
    const float n = clusterNoise(p * L.clusterFrequency, L.seed);
    const float edge = 1.0f - L.clusterCoverage;
    const float t = std::clamp((n - edge + 0.08f) / 0.16f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

std::function<float(glm::vec2)> FoliageSystem::expected(uint32_t layerIndex) const
{
    if (layerIndex >= m_layers.size()) return {};
    FoliageLayer rules; // (without the meshes and callbacks: those stay on the main thread)
    static_cast<FoliageRules&>(rules) = m_layers[layerIndex].desc;
    rules.density = m_layers[layerIndex].desc.density;
    return [L = std::move(rules), layerIndex, world = m_world, areas = m_areas, exclusions = m_exclusions](glm::vec2 p) {
        if (p.x < world.boundsMin.x || p.y < world.boundsMin.y || p.x > world.boundsMax.x || p.y > world.boundsMax.y) return 0.0f;
        float v = 1.0f;
        for (const FoliageDensityArea& a : areas) v *= a.factor(layerIndex, p);
        if (v <= 0.0f) return 0.0f;
        for (const FoliageExclusionShape& e : exclusions)
            if (e.distance(p) < 0.0f) return 0.0f;
        const float h = world.height(p);
        const glm::vec3 n = world.normal(p);
        if (h < L.minHeight || h > L.maxHeight || 1.0f - n.y > L.maxSlope) return 0.0f;
        if (L.clusterFrequency > 0.0f) v *= clusterChance(L, p);
        if (L.density && v > 0.0f) v *= L.density(FoliageSample{p, h, n});
        return std::clamp(v, 0.0f, 1.0f);
    };
}

bool FoliageSystem::candidate(uint32_t layerIndex, int gx, int gz, Candidate* out) const
{
    const FoliageLayer& L = m_layers[layerIndex].desc;
    auto rnd = [&](uint32_t k) { return unit(hash4(L.seed, uint32_t(gx), uint32_t(gz), k)); };

    const glm::vec2 p = (glm::vec2(float(gx), float(gz)) + 0.5f +
                         (glm::vec2(rnd(1), rnd(2)) - 0.5f) * L.jitter) * L.spacing;
    // Rule overrides by hand (FoliageDensityArea): < 1 thins, > 1 raises the keep chances.
    float areaFactor = 1.0f;
    for (const FoliageDensityArea& a : m_areas) areaFactor *= a.factor(layerIndex, p);
    const float boost = std::max(areaFactor, 1.0f);
    if (rnd(0) >= std::min(L.probability * boost, 1.0f)) return false;
    if (areaFactor < 1.0f && rnd(9) >= areaFactor) return false;
    if (p.x < m_world.boundsMin.x || p.y < m_world.boundsMin.y || p.x > m_world.boundsMax.x || p.y > m_world.boundsMax.y)
        return false;
    for (const FoliageExclusionShape& e : m_exclusions)
        if (e.distance(p) < 0.0f) return false;
    if (L.clusterFrequency > 0.0f) {
        if (rnd(3) >= clusterChance(L, p)) return false;
    }
    const float h = m_world.height(p);
    if (h < L.minHeight || h > L.maxHeight) return false;
    const glm::vec3 n = m_world.normal(p);
    if (1.0f - n.y > L.maxSlope) return false;
    if (L.density && rnd(4) >= std::min(L.density(FoliageSample{p, h, n}) * boost, 1.0f)) return false;

    for (const auto& a : L.avoid) {
        const float s = m_layers[a.layer].desc.spacing;
        const int reach = int(std::ceil(a.radius / s)) + 1;
        const int ox = int(std::floor(p.x / s)), oz = int(std::floor(p.y / s));
        for (int z = oz - reach; z <= oz + reach; ++z) {
            for (int x = ox - reach; x <= ox + reach; ++x) {
                // Cheap pre-check on the jittered position before evaluating the rules.
                const FoliageLayer& A = m_layers[a.layer].desc;
                auto ar = [&](uint32_t k) { return unit(hash4(A.seed, uint32_t(x), uint32_t(z), k)); };
                const glm::vec2 q = (glm::vec2(float(x), float(z)) + 0.5f + (glm::vec2(ar(1), ar(2)) - 0.5f) * A.jitter) * s;
                if (glm::dot(q - p, q - p) >= a.radius * a.radius) continue;
                if (candidate(a.layer, x, z, nullptr)) return false;
            }
        }
    }

    if (out) {
        out->p = p;
        out->h = h;
        out->n = n;
        out->variant = hash4(L.seed, uint32_t(gx), uint32_t(gz), 5) % uint32_t(L.variants.size());
        out->scale = glm::mix(L.minScale, L.maxScale, rnd(6));
        out->yaw = rnd(7) * 2.0f * std::numbers::pi_v<float>;
        out->tint = 1.0f + (rnd(8) * 2.0f - 1.0f) * L.tint;
    }
    return true;
}

std::vector<FoliageSystem::Instance> FoliageSystem::generate(uint32_t layerIndex, int cx, int cz) const
{
    const FoliageLayer& L = m_layers[layerIndex].desc;
    const float cs = m_settings.cellSize;
    // Grid points whose (unjittered) square starts inside this cell belong to it.
    const int gx0 = int(std::ceil(float(cx) * cs / L.spacing)), gx1 = int(std::ceil(float(cx + 1) * cs / L.spacing));
    const int gz0 = int(std::ceil(float(cz) * cs / L.spacing)), gz1 = int(std::ceil(float(cz + 1) * cs / L.spacing));
    std::vector<Instance> out;
    Instance inst;
    for (int gz = gz0; gz < gz1; ++gz)
        for (int gx = gx0; gx < gx1; ++gx)
            if (makeInstance(layerIndex, gx, gz, &inst)) out.push_back(inst);
    return out;
}

bool FoliageSystem::makeInstance(uint32_t layerIndex, int gx, int gz, Instance* out) const
{
    const FoliageLayer& L = m_layers[layerIndex].desc;
    Candidate c;
    if (!candidate(layerIndex, gx, gz, &c)) return false;
    glm::quat rot = glm::angleAxis(c.yaw, glm::vec3(0, 1, 0));
    if (L.alignToNormal > 0.0f) {
        const glm::vec3 up = glm::normalize(glm::mix(glm::vec3(0, 1, 0), c.n, L.alignToNormal));
        rot = glm::rotation(glm::vec3(0, 1, 0), up) * rot;
    }
    *out = {gx, gz, c.variant, glm::vec3(c.p.x, c.h - L.sink * c.scale, c.p.y), rot, c.scale,
            glm::vec4(c.tint, c.tint * (1.0f + (c.tint - 1.0f) * 0.3f), c.tint, 1.0f)};
    return true;
}

int FoliageSystem::cellOf(uint32_t layer, int g) const
{
    // generate() gives cell c the squares ceil(c * cs / s) .. ceil((c + 1) * cs / s) - 1.
    const float cs = m_settings.cellSize, s = m_layers[layer].desc.spacing;
    int c = int(std::floor(float(g) * s / cs));
    while (int(std::ceil(float(c) * cs / s)) > g) --c;
    while (int(std::ceil(float(c + 1) * cs / s)) <= g) ++c;
    return c;
}

std::vector<glm::vec3> FoliageSystem::query(uint32_t layer, glm::vec2 p, float radius) const
{
    std::vector<glm::vec3> out;
    if (layer >= m_layers.size()) return out;
    const float s = m_layers[layer].desc.spacing;
    const int reach = int(std::ceil(radius / s)) + 1;
    const int ox = int(std::floor(p.x / s)), oz = int(std::floor(p.y / s));
    Candidate c;
    for (int z = oz - reach; z <= oz + reach; ++z) {
        for (int x = ox - reach; x <= ox + reach; ++x) {
            if (candidate(layer, x, z, &c) && glm::length(c.p - p) <= radius && !m_removed.count(FoliageInstanceId{layer, x, z}.packed()))
                out.emplace_back(c.p.x, c.h, c.p.y);
        }
    }
    for (const auto& [key, added] : m_added) {
        Instance inst;
        const FoliageInstanceId id = FoliageInstanceId::unpack(key);
        if (id.layer == layer && addedInstance(id, &inst) && glm::length(glm::vec2(inst.position.x, inst.position.z) - p) <= radius)
            out.push_back(inst.position);
    }
    return out;
}

// -----------------------------------------------------------------------------
// Streaming
// -----------------------------------------------------------------------------

float FoliageSystem::cellDistance(int cx, int cz, glm::vec2 p) const
{
    const float cs = m_settings.cellSize;
    const glm::vec2 lo(float(cx) * cs, float(cz) * cs);
    const glm::vec2 d = glm::max(glm::max(lo - p, p - (lo + cs)), glm::vec2(0.0f));
    return glm::length(d);
}

glm::ivec4 FoliageSystem::cellRange(int x0, int z0, int x1, int z1) const
{
    // Clamp to the cells that overlap the world bounds (huge view distances stay cheap).
    const float cs = m_settings.cellSize;
    const glm::vec2 lo = glm::max(m_world.boundsMin, glm::vec2(-1e8f)) / cs;
    const glm::vec2 hi = glm::min(m_world.boundsMax, glm::vec2(1e8f)) / cs;
    return {std::max(x0, int(std::floor(lo.x)) - 1), std::max(z0, int(std::floor(lo.y)) - 1),
            std::min(x1, int(std::floor(hi.x)) + 1), std::min(z1, int(std::floor(hi.y)) + 1)};
}

bool FoliageSystem::cellInBounds(int cx, int cz) const
{
    const float cs = m_settings.cellSize;
    const glm::vec2 lo(float(cx) * cs, float(cz) * cs);
    return lo.x <= m_world.boundsMax.x && lo.y <= m_world.boundsMax.y && lo.x + cs >= m_world.boundsMin.x &&
           lo.y + cs >= m_world.boundsMin.y;
}

glm::vec3 FoliageSystem::viewerPosition() const
{
    if (Camera* cam = scene().mainCamera()) return cam->transform().position();
    return glm::vec3(0.0f);
}

glm::vec3 FoliageSystem::focusPosition(const glm::vec3& viewer) const
{
    const GameObject* focus = colliderFocus.get(scene());
    return focus ? focus->transform().position() : viewer;
}

void FoliageSystem::refresh(FoliageWorld world, const std::vector<std::function<float(const FoliageSample&)>>& densities,
                            glm::vec4 area)
{
    // The jobs read the world and the layers' callbacks: stop them while they change
    // (update() starts new ones).
    stopWorkers();
    m_world = std::move(world);
    for (size_t i = 0; i < m_layers.size(); ++i)
        if (i < densities.size() && densities[i]) m_layers[i].desc.density = densities[i];
    replaceCells(area);
}

void FoliageSystem::stopWorkers()
{
    {
        std::lock_guard lock(m_mutex);
        m_quit = true;
    }
    // Queued drains never start; running ones see m_quit after their current cell.
    m_drains.cancelAndWait();
    if (m_cookJob.valid()) {
        m_cookJob.cancel();
        m_cookJob.wait();
        m_cookJob = {};
        m_cookOrder.clear(); // (the next update() starts the cook over: inputs may have changed)
    }
    m_quit = false;
    m_jobs.clear();
    m_results.clear();
}

void FoliageSystem::replaceCells(glm::vec4 area)
{
    if (area.x <= area.z && area.y <= area.w) { // (re-placed: their cooks are due, wherever the camera is)
        const glm::ivec4 r = sectorRange();
        auto sec = [&](float v, int lo, int hi) { return int(std::clamp(std::floor(v / kSectorSize), float(lo), float(hi))); };
        for (int z = sec(area.y, r.y, r.w); z <= sec(area.w, r.y, r.w); ++z)
            for (int x = sec(area.x, r.x, r.z); x <= sec(area.z, r.x, r.z); ++x) m_cookDirty.insert({x, z});
    }
    float margin = 0.0f; // placement looks this far around (spacing, avoid distances)
    for (const LayerData& layer : m_layers) {
        const FoliageLayer& L = layer.desc;
        float reach = L.spacing;
        for (const auto& a : L.avoid) reach = std::max(reach, a.radius + m_layers[a.layer].desc.spacing);
        margin = std::max(margin, reach);
    }
    // Cells near the area are placed again; so are queued ones (their jobs are gone).
    const float cs = m_settings.cellSize;
    for (auto it = m_cells.begin(); it != m_cells.end();) {
        Cell& c = it->second;
        const glm::vec2 lo(float(c.cx) * cs, float(c.cz) * cs);
        const bool near = lo.x - margin <= area.z && lo.x + cs + margin >= area.x && lo.y - margin <= area.w && lo.y + cs + margin >= area.y;
        if (near || c.state == CellState::Queued) {
            const Cell gone = {c.layer, c.cx, c.cz, 0};
            unload(c);
            it = m_cells.erase(it);
            setFarCell(gone.layer, gone.cx, gone.cz, false);
        } else {
            ++it;
        }
    }
    // Far lists over the area are placed again too (and queued ones: their jobs are gone).
    for (auto it = m_far.begin(); it != m_far.end();) {
        FarSector& f = it->second;
        const glm::vec2 lo(float(f.sx) * kSectorSize, float(f.sz) * kSectorSize);
        const bool near = lo.x - margin <= area.z && lo.x + kSectorSize + margin >= area.x && lo.y - margin <= area.w &&
                          lo.y + kSectorSize + margin >= area.y;
        if (near || f.state == CellState::Queued) {
            unloadFar(f);
            it = m_far.erase(it);
        } else {
            ++it;
        }
    }
    m_rescan = true;
}

float FoliageSystem::streamProgress() const
{
    if (m_scanViewer.x > 1e29f) return 0.0f; // not scanned yet
    size_t done = 0, total = 0;
    const float ready = m_settings.readyDistance;
    for (const auto& [key, cell] : m_cells) {
        if (ready > 0.0f && cellDistance(cell.cx, cell.cz, m_scanViewer) > ready) continue;
        ++total;
        done += cell.state == CellState::Loaded ? 1 : 0;
    }
    return total == 0 ? 1.0f : float(done) / float(total);
}

void FoliageSystem::drain(const std::atomic<bool>& cancelled)
{
    for (;;) {
        Job job;
        {
            std::lock_guard lock(m_mutex);
            if (m_quit || cancelled || m_jobs.empty()) return;
            // Nearest job first: update() keeps m_jobs sorted farthest-first.
            job = m_jobs.back();
            m_jobs.pop_back();
        }
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<FarRange> ranges;
        std::vector<Instance> instances = job.far ? farInstances(job.layer, job.cx, job.cz, &ranges) : cellInstances(job.layer, job.cx, job.cz);
        const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
        {
            std::lock_guard lock(m_mutex);
            m_results.push_back({job.key, job.ticket, std::move(instances), ms, job.far, std::move(ranges)});
        }
        // Other systems' jobs are waiting: give the worker back (update() submits again).
        if (jobs::yieldSuggested()) return;
    }
}

size_t FoliageSystem::applyInstances(Cell& cell, size_t budget)
{
    size_t added = 0;
    cell.slots.resize(cell.instances.size());
    while (cell.applied < cell.instances.size() && added < budget) {
        const size_t i = cell.applied++;
        const Instance& inst = cell.instances[i];
        // The game may have changed this instance (felled, harvested): re-apply it.
        const auto it = m_overrides.find(FoliageInstanceId{cell.layer, inst.gx, inst.gz}.packed());
        cell.slots[i].state = it != m_overrides.end() ? it->second : 0u;
        showInstance(cell, i);
        ++added;
    }
    if (cell.applied == cell.instances.size() && cell.state != CellState::Loaded) {
        cell.state = CellState::Loaded;
        setFarCell(cell.layer, cell.cx, cell.cz, true); // drawn near now: its far instances hide
    }
    return added;
}

// -----------------------------------------------------------------------------
// Far lists (FoliageRules::farDistance)
// -----------------------------------------------------------------------------

float FoliageSystem::sectorDistance(int sx, int sz, glm::vec2 p, bool farthest) const
{
    const glm::vec2 lo(float(sx) * kSectorSize, float(sz) * kSectorSize), hi = lo + kSectorSize;
    if (farthest) return glm::length(glm::max(glm::abs(p - lo), glm::abs(p - hi)));
    return glm::length(glm::max(glm::max(lo - p, p - hi), glm::vec2(0.0f)));
}

std::vector<FoliageSystem::Instance> FoliageSystem::farInstances(uint32_t layer, int sx, int sz, std::vector<FarRange>* ranges) const
{
    // The sector's cells, as the cook groups them (cooked: read; else placed).
    std::vector<Instance> out;
    const glm::ivec4 cells = sectorCells(sx, sz);
    for (int cz = cells.y; cz <= cells.w; ++cz) {
        for (int cx = cells.x; cx <= cells.z; ++cx) {
            if (!cellInBounds(cx, cz)) continue;
            std::vector<Instance> in = cellInstances(layer, cx, cz);
            if (in.empty()) continue;
            ranges->push_back({cx, cz, uint32_t(out.size()), uint32_t(out.size() + in.size())});
            out.insert(out.end(), in.begin(), in.end());
        }
    }
    return out;
}

FoliageSystem::FarSector* FoliageSystem::farSectorOf(uint32_t layer, int cx, int cz)
{
    if (m_far.empty()) return nullptr;
    // A cell belongs to the sector holding its centre (sectorCells).
    const float cs = m_settings.cellSize;
    const int sx = int(std::floor((float(cx) + 0.5f) * cs / kSectorSize)), sz = int(std::floor((float(cz) + 0.5f) * cs / kSectorSize));
    const auto it = m_far.find(cellKey(layer, sx, sz));
    return it != m_far.end() ? &it->second : nullptr;
}

bool FoliageSystem::nearCovers(uint32_t layer, int cx, int cz) const
{
    const auto it = m_cells.find(cellKey(layer, cx, cz));
    return it != m_cells.end() && it->second.state == CellState::Loaded;
}

void FoliageSystem::showFar(FarSector& far, size_t i)
{
    if (far.handles[i] != InstanceGroup::kInvalid) return;
    const Instance& inst = far.instances[i];
    // Changed instances (chopped, removed...) aren't drawn far.
    if (m_overrides.count(FoliageInstanceId{far.layer, inst.gx, inst.gz}.packed())) return;
    LayerData& layer = m_layers[far.layer];
    const int index = int(inst.variant % layer.farGroups.size());
    InstanceGroup& g = *layer.farGroups[size_t(index)];
    if (g.count() >= g.capacity()) {
        ++m_stats.dropped;
        if (layer.farWarned++ == 0)
            log::warn("Foliage layer '{}': far list full ({} per variant); raise farMaxInstances", layer.desc.name, g.capacity());
        return;
    }
    const glm::mat4 m = glm::translate(glm::mat4(1.0f), inst.position) * glm::mat4_cast(inst.rotation) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(inst.scale));
    far.handles[i] = g.add(m, inst.custom);
    far.groups[i] = index;
}

void FoliageSystem::hideFar(FarSector& far, size_t i)
{
    if (far.handles[i] == InstanceGroup::kInvalid) return;
    m_layers[far.layer].farGroups[size_t(far.groups[i])]->remove(far.handles[i]);
    far.handles[i] = InstanceGroup::kInvalid;
    far.groups[i] = -1;
}

void FoliageSystem::setFarCell(uint32_t layer, int cx, int cz, bool covered)
{
    FarSector* far = farSectorOf(layer, cx, cz);
    if (!far) return;
    for (size_t r = 0; r < far->appliedRanges; ++r) {
        const FarRange& range = far->ranges[r];
        if (range.cx != cx || range.cz != cz) continue;
        for (uint32_t i = range.begin; i < range.end; ++i) {
            if (covered) hideFar(*far, i);
            else showFar(*far, i);
        }
        return;
    }
}

size_t FoliageSystem::applyFar(FarSector& far, size_t budget)
{
    size_t added = 0;
    far.handles.resize(far.instances.size(), InstanceGroup::kInvalid);
    far.groups.resize(far.instances.size(), -1);
    while (far.appliedRanges < far.ranges.size() && added < budget) {
        const FarRange& range = far.ranges[far.appliedRanges++];
        if (nearCovers(far.layer, range.cx, range.cz)) continue; // drawn near
        for (uint32_t i = range.begin; i < range.end; ++i) showFar(far, i);
        added += range.end - range.begin;
    }
    if (far.appliedRanges == far.ranges.size()) far.state = CellState::Loaded;
    return added;
}

glm::uvec2 FoliageSystem::farListErrors() const
{
    glm::uvec2 errors(0u);
    for (const auto& [key, far] : m_far) {
        if (far.state != CellState::Loaded) continue;
        for (const FarRange& range : far.ranges) {
            const bool covered = nearCovers(far.layer, range.cx, range.cz);
            for (uint32_t i = range.begin; i < range.end; ++i) {
                const bool drawn = far.handles[i] != InstanceGroup::kInvalid;
                const Instance& inst = far.instances[i];
                const bool changed = m_overrides.count(FoliageInstanceId{far.layer, inst.gx, inst.gz}.packed()) != 0;
                if (covered && drawn) ++errors.x;
                if (!covered && !drawn && !changed) ++errors.y;
            }
        }
    }
    return errors;
}

void FoliageSystem::unloadFar(FarSector& far)
{
    for (size_t i = 0; i < far.handles.size(); ++i) hideFar(far, i);
}

void FoliageSystem::updateFar(glm::vec2 viewer, std::vector<Job>& newJobs, bool& unloaded)
{
    // A layer's far lists cover the sectors reaching into [viewDistance, farDistance]:
    // sectors wholly inside the near cells' disc aren't needed (and go).
    for (auto it = m_far.begin(); it != m_far.end();) {
        const FarSector& f = it->second;
        const FoliageLayer& L = m_layers[f.layer].desc;
        if (sectorDistance(f.sx, f.sz, viewer) > L.farDistance * m_settings.unloadMargin ||
            sectorDistance(f.sx, f.sz, viewer, true) < L.viewDistance * 0.7f) {
            unloadFar(it->second);
            it = m_far.erase(it);
            unloaded = true;
        } else {
            ++it;
        }
    }
    const glm::ivec4 bounds = sectorRange();
    for (uint32_t li = 0; li < m_layers.size(); ++li) {
        const FoliageLayer& L = m_layers[li].desc;
        if (L.farDistance <= L.viewDistance || m_layers[li].farGroups.empty()) continue;
        const int r = int(std::ceil(L.farDistance / kSectorSize)) + 1;
        const int vx = int(std::floor(viewer.x / kSectorSize)), vz = int(std::floor(viewer.y / kSectorSize));
        for (int sz = std::max(vz - r, bounds.y); sz <= std::min(vz + r, bounds.w); ++sz) {
            for (int sx = std::max(vx - r, bounds.x); sx <= std::min(vx + r, bounds.z); ++sx) {
                if (sectorDistance(sx, sz, viewer) > L.farDistance || sectorDistance(sx, sz, viewer, true) < L.viewDistance * 0.8f) continue;
                const uint64_t key = cellKey(li, sx, sz);
                if (m_far.count(key)) continue;
                const uint32_t ticket = m_nextTicket++;
                m_far.emplace(key, FarSector{li, sx, sz, ticket});
                newJobs.push_back({key, ticket, li, sx, sz, 0.0f, true});
            }
        }
    }
}

void FoliageSystem::showInstance(Cell& cell, size_t i)
{
    LayerData& layer = m_layers[cell.layer];
    Slot& slot = cell.slots[i];
    if (slot.group >= 0 || slot.promoted) return;
    const Instance& inst = cell.instances[i];
    int index;
    InstanceGroup* g = groupFor(layer, slot.state, inst.variant, &index);
    if (!g) return; // removed / invisible state
    if (g->count() >= g->capacity()) {
        ++m_stats.dropped;
        if (layer.capacityWarned++ == 0)
            log::warn("Foliage layer '{}' is full ({} per variant); raise FoliageLayer::maxInstances", layer.desc.name,
                      g->capacity());
        return;
    }
    const glm::mat4 m = glm::translate(glm::mat4(1.0f), inst.position) * glm::mat4_cast(inst.rotation) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(inst.scale));
    slot.group = index;
    slot.handle = g->add(m, inst.custom);
}

void FoliageSystem::hideInstance(Cell& cell, size_t i)
{
    Slot& slot = cell.slots[i];
    if (slot.group < 0) return;
    m_layers[cell.layer].groups[slot.state][size_t(slot.group)]->remove(slot.handle);
    slot.group = -1;
    slot.handle = InstanceGroup::kInvalid;
}

void FoliageSystem::createBody(Cell& cell, size_t i)
{
    Slot& slot = cell.slots[i];
    if (slot.hasBody || slot.promoted) return;
    const Instance& inst = cell.instances[i];
    const auto& colliders = collidersFor(m_layers[cell.layer], slot.state);
    if (colliders.empty()) return;
    const Collider& c = colliders[colliders.size() == 1 ? 0 : inst.variant % colliders.size()];
    slot.body = physics().createStaticBody(c, inst.position, inst.rotation, glm::vec3(inst.scale),
                                           m_layers[cell.layer].desc.colliderUserValue, m_layers[cell.layer].desc.colliderSurface);
    slot.hasBody = true;
    ++cell.bodies;
}

void FoliageSystem::destroyBody(Cell& cell, size_t i)
{
    Slot& slot = cell.slots[i];
    if (!slot.hasBody) return;
    physics().destroyStaticBody(slot.body);
    slot.hasBody = false;
    --cell.bodies;
}

void FoliageSystem::destroyBodies(Cell& cell)
{
    for (size_t i = 0; i < cell.slots.size(); ++i) destroyBody(cell, i);
    cell.bodiesCreated = 0;
}

void FoliageSystem::unload(Cell& cell)
{
    for (size_t i = 0; i < cell.slots.size(); ++i) {
        if (cell.slots[i].promoted) demote(cell, i);
        hideInstance(cell, i);
    }
    destroyBodies(cell);
}

void FoliageSystem::preload(const glm::vec3& viewer)
{
    if (m_released) return;
    const glm::vec2 v(viewer.x, viewer.z);
    const glm::vec3 focus = focusPosition(viewer);
    const auto t0 = std::chrono::steady_clock::now();
    size_t count = 0;
    // The missing cells, in order; generated in parallel (placement is a pure
    // function of the cell), then added here in that same order.
    std::vector<Cell> cells;
    for (uint32_t li = 0; li < m_layers.size(); ++li) {
        const FoliageLayer& L = m_layers[li].desc;
        const float cs = m_settings.cellSize;
        const int r = int(std::ceil(L.viewDistance / cs)) + 1;
        const int vx = int(std::floor(v.x / cs)), vz = int(std::floor(v.y / cs));
        const glm::ivec4 range = cellRange(vx - r, vz - r, vx + r, vz + r);
        for (int cz = range.y; cz <= range.w; ++cz) {
            for (int cx = range.x; cx <= range.z; ++cx) {
                if (cellDistance(cx, cz, v) > L.viewDistance || !cellInBounds(cx, cz)) continue;
                if (m_cells.count(cellKey(li, cx, cz))) continue;
                cells.push_back(Cell{li, cx, cz, m_nextTicket++});
            }
        }
    }
    jobs::parallelFor(cells.size(), [&](size_t i) { cells[i].instances = cellInstances(cells[i].layer, cells[i].cx, cells[i].cz); });
    for (Cell& cell : cells) {
        const FoliageLayer& L = m_layers[cell.layer].desc;
        applyInstances(cell, SIZE_MAX);
        count += cell.instances.size();
        if (cellDistance(cell.cx, cell.cz, glm::vec2(focus.x, focus.z)) < L.colliderDistance) {
            cell.wantBodies = true;
        }
        const uint64_t key = cellKey(cell.layer, cell.cx, cell.cz);
        m_cells.emplace(key, std::move(cell));
    }
    // Colliders without a budget too.
    for (auto& [key, cell] : m_cells) {
        if (!cell.wantBodies) continue;
        for (size_t i = 0; i < cell.instances.size(); ++i) createBody(cell, i);
        cell.bodiesCreated = cell.instances.size();
    }
    m_rescan = true; // the next update() walks the (new) cell set
    std::string perLayer;
    for (const auto& layer : m_layers) {
        uint32_t n = 0;
        for (const auto& g : layer.groups[0]) n += g->count();
        perLayer += std::format("{}{} {}", perLayer.empty() ? "" : ", ", n, layer.desc.name);
    }
    log::info("Foliage preload: {} instances in {} cells ({}), {:.0f} ms", count, m_cells.size(), perLayer,
              std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void FoliageSystem::releaseInstances()
{
    stopWorkers();
    for (auto& [key, cell] : m_cells) destroyBodies(cell);
    m_cells.clear();
    m_far.clear();
    for (LayerData& layer : m_layers) {
        layer.groups.clear();
        layer.farGroups.clear();
    }
    m_released = true;
}

void FoliageSystem::update(float dt)
{
    if (m_released) return;
    VE_PROFILE("Foliage streaming");
    updateCooking(dt);
    const glm::vec3 viewer3 = viewerPosition();
    const glm::vec2 viewer(viewer3.x, viewer3.z);
    const glm::vec3 focus3 = focusPosition(viewer3);
    const glm::vec2 focus(focus3.x, focus3.z);
    const float cs = m_settings.cellSize;

    // 1-2 only when the viewer moved (a quarter cell) or the cell set changed.
    const bool rescan = m_rescan || glm::distance(viewer, m_scanViewer) > cs * 0.25f;
    if (rescan) {
        m_scanViewer = viewer;
        m_rescan = false;
    }
    bool unloaded = false;

    // 1. Unload cells that fell behind (or cancel their jobs: the ticket goes stale).
    for (auto it = rescan ? m_cells.begin() : m_cells.end(); it != m_cells.end();) {
        const FoliageLayer& L = m_layers[it->second.layer].desc;
        if (cellDistance(it->second.cx, it->second.cz, viewer) > L.viewDistance * m_settings.unloadMargin) {
            const Cell gone = {it->second.layer, it->second.cx, it->second.cz, 0};
            unload(it->second);
            it = m_cells.erase(it);
            setFarCell(gone.layer, gone.cx, gone.cz, false); // drawn far again
            unloaded = true;
        } else {
            ++it;
        }
    }

    // 2. Request cells that came into range.
    std::vector<Job> newJobs;
    for (uint32_t li = 0; li < (rescan ? m_layers.size() : 0); ++li) {
        const FoliageLayer& L = m_layers[li].desc;
        const int r = int(std::ceil(L.viewDistance / cs)) + 1;
        const int vx = int(std::floor(viewer.x / cs)), vz = int(std::floor(viewer.y / cs));
        const glm::ivec4 range = cellRange(vx - r, vz - r, vx + r, vz + r);
        for (int cz = range.y; cz <= range.w; ++cz) {
            for (int cx = range.x; cx <= range.z; ++cx) {
                if (cellDistance(cx, cz, viewer) > L.viewDistance || !cellInBounds(cx, cz)) continue;
                const uint64_t key = cellKey(li, cx, cz);
                if (m_cells.count(key)) continue;
                const uint32_t ticket = m_nextTicket++;
                m_cells.emplace(key, Cell{li, cx, cz, ticket});
                newJobs.push_back({key, ticket, li, cx, cz, 0.0f});
            }
        }
    }
    if (rescan) updateFar(viewer, newJobs, unloaded);

    // 3. Hand jobs to the worker, take its results.
    std::vector<Result> results;
    {
        std::lock_guard lock(m_mutex);
        // Drop queued jobs whose cell was unloaded meanwhile.
        if (unloaded) {
            std::erase_if(m_jobs, [&](const Job& j) {
                if (j.far) {
                    auto it = m_far.find(j.key);
                    return it == m_far.end() || it->second.ticket != j.ticket;
                }
                auto it = m_cells.find(j.key);
                return it == m_cells.end() || it->second.ticket != j.ticket;
            });
        }
        m_jobs.insert(m_jobs.end(), newJobs.begin(), newJobs.end());
        // Keep the queue sorted farthest-first, so workers just pop the nearest
        // from the back. Re-sorted only when jobs arrive or the viewer moved.
        if (rescan || !newJobs.empty()) {
            // (Far lists after every near cell: those are what's close.)
            for (Job& j : m_jobs) j.distance = j.far ? 1e7f + sectorDistance(j.cx, j.cz, viewer) : cellDistance(j.cx, j.cz, viewer);
            std::sort(m_jobs.begin(), m_jobs.end(), [](const Job& a, const Job& b) { return a.distance > b.distance; });
        }
        results.swap(m_results);
        m_stats.pending = static_cast<uint32_t>(m_jobs.size());
    }
    // Placement is independent per cell: up to one drain per pool worker.
    // (A drain that just found the queue empty may still count as active:
    // the next frame tops up again.)
    if (m_stats.pending > 0) {
        m_drains.topUp(std::min<size_t>(jobs::workerCount(), m_stats.pending), [this](const std::atomic<bool>& c) { drain(c); });
    }
    for (Result& r : results) {
        if (r.far) {
            auto it = m_far.find(r.key);
            if (it == m_far.end() || it->second.ticket != r.ticket) continue; // stale
            it->second.instances = std::move(r.instances);
            it->second.ranges = std::move(r.ranges);
            it->second.state = CellState::Ready;
            m_readyWaiting = true;
            continue;
        }
        m_stats.generateMs = m_stats.generateMs * 0.95f + r.ms * 0.05f;
        auto it = m_cells.find(r.key);
        if (it == m_cells.end() || it->second.ticket != r.ticket) continue; // stale
        it->second.instances = std::move(r.instances);
        it->second.state = CellState::Ready;
        m_readyWaiting = true;
    }

    // 4. Add ready instances to the GPU groups (budgeted, nearest first).
    std::vector<Cell*> ready;
    if (m_readyWaiting) {
        for (auto& [key, cell] : m_cells) {
            if (cell.state == CellState::Ready) ready.push_back(&cell);
        }
    }
    std::sort(ready.begin(), ready.end(), [&](const Cell* a, const Cell* b) {
        return cellDistance(a->cx, a->cz, viewer) < cellDistance(b->cx, b->cz, viewer);
    });
    size_t budget = m_settings.instancesPerFrame;
    for (Cell* cell : ready) {
        if (budget == 0) break;
        budget -= applyInstances(*cell, budget);
    }
    const bool applied = budget < m_settings.instancesPerFrame;
    bool farWaiting = false;
    if (m_readyWaiting) {
        // Then far lists (what's left of the budget), nearest first.
        std::vector<FarSector*> farReady;
        for (auto& [key, far] : m_far)
            if (far.state == CellState::Ready) farReady.push_back(&far);
        std::sort(farReady.begin(), farReady.end(), [&](const FarSector* a, const FarSector* b) {
            return sectorDistance(a->sx, a->sz, viewer) < sectorDistance(b->sx, b->sz, viewer);
        });
        for (FarSector* far : farReady) {
            if (budget == 0) break;
            budget -= std::min(budget, applyFar(*far, budget));
        }
        farWaiting = !farReady.empty() && budget == 0;
    }
    m_readyWaiting = (!ready.empty() && budget == 0) || farWaiting;
    if (rescan || applied || farWaiting || m_stats.farPending) {
        m_stats.farSectors = static_cast<uint32_t>(m_far.size());
        m_stats.farPending = static_cast<uint32_t>(
            std::count_if(m_far.begin(), m_far.end(), [](const auto& f) { return f.second.state != CellState::Loaded; }));
        uint32_t far = 0;
        for (const LayerData& layer : m_layers)
            for (const auto& g : layer.farGroups) far += g->count();
        m_stats.farInstances = far;
    }
    updatePromotion(focus);

    // 5. Colliders near the focus (budgeted); dropped with some hysteresis.
    //    Only when the focus moved, instances arrived/left or bodies are still owed.
    if (!(rescan || unloaded || applied || m_bodiesWaiting || glm::distance(focus, m_scanFocus) > 1.0f)) return;
    m_scanFocus = focus;
    size_t bodyBudget = m_settings.bodiesPerFrame;
    uint32_t instances = 0, bodies = 0;
    for (auto& [key, cell] : m_cells) {
        instances += static_cast<uint32_t>(cell.applied);
        const FoliageLayer& L = m_layers[cell.layer].desc;
        if ((L.colliders.empty() && L.states.empty()) || cell.state != CellState::Loaded) continue;
        const float d = cellDistance(cell.cx, cell.cz, focus);
        if (d < L.colliderDistance) cell.wantBodies = true;
        else if (d > L.colliderDistance * 1.25f + 8.0f) cell.wantBodies = false;

        if (!cell.wantBodies) {
            if (cell.bodiesCreated) destroyBodies(cell);
        } else {
            while (cell.bodiesCreated < cell.instances.size() && bodyBudget > 0) {
                createBody(cell, cell.bodiesCreated++);
                --bodyBudget;
            }
        }
        bodies += cell.bodies;
    }
    m_bodiesWaiting = bodyBudget == 0;
    m_stats.cells = static_cast<uint32_t>(m_cells.size());
    m_stats.instances = instances;
    m_stats.bodies = bodies;
}

// -----------------------------------------------------------------------------
// Cooked cells (FoliageCook.hpp)
// -----------------------------------------------------------------------------

namespace {
constexpr float kSector = 256.0f; // (terrain_cook::kSectorSize: world-aligned here)

glm::vec4 tintColor(float tint) { return glm::vec4(tint, tint * (1.0f + (tint - 1.0f) * 0.3f), tint, 1.0f); }

uint64_t hashOf(const void* data, size_t size, uint64_t h) { return terrain_cook::hashBytes(data, size, h); }
template <class T>
uint64_t hashOf(const T& v, uint64_t h)
{
    return terrain_cook::hashBytes(&v, sizeof(T), h);
}
} // namespace

uint64_t FoliageExclusionShape::hash() const
{
    uint64_t h = hashOf(center, 0x9E37u);
    h = hashOf(radius, h);
    h = hashOf(uint8_t(box), h);
    h = hashOf(halfExtents, h);
    h = hashOf(yaw, h);
    h = hashOf(halfWidth, h);
    if (lanes > 0) {
        h = hashOf(lanes, h);
        h = hashOf(laneSpacing, h);
        h = hashOf(edgeNoise, h);
        h = hashOf(edgeSeed, h);
    }
    if (path && !path->empty()) {
        // The corridor's centre line, sampled (the path has no stable serial form here).
        const float len = path->length();
        h = hashOf(len, h);
        for (float d = 0.0f; d <= len + 0.5f; d += 1.0f) {
            const SplinePath::Sample q = path->at(std::min(d, len));
            h = hashOf(q.position, h);
            h = hashOf(q.width, h);
        }
    }
    return h;
}

void FoliageSystem::hashExclusions()
{
    m_exclusionHashes.clear();
    for (const FoliageExclusionShape& e : m_exclusions) m_exclusionHashes.push_back({e.bounds(), e.hash()});
}

float FoliageDensityArea::factor(uint32_t layer, glm::vec2 p) const
{
    if (layer >= factors.size() || factors[layer] == 1.0f) return 1.0f;
    const float f = std::max(factors[layer], 0.0f);
    const glm::vec4 b = shape.bounds();
    const float pad = std::max(falloff, 0.0f);
    if (p.x < b.x - pad || p.x > b.z + pad || p.y < b.y - pad || p.y > b.w + pad) return 1.0f;
    const float d = shape.distance(p);
    if (d <= 0.0f) return f;
    if (d >= pad) return 1.0f;
    const float t = 1.0f - d / pad;
    return glm::mix(1.0f, f, t * t * (3.0f - 2.0f * t));
}

uint64_t FoliageDensityArea::hash() const
{
    uint64_t h = hashOf(shape.hash(), hashOf(falloff, 0xDE45u));
    return factors.empty() ? h : hashOf(factors.data(), factors.size() * sizeof(float), h);
}

void FoliageSystem::setAreas(std::vector<FoliageDensityArea> areas, glm::vec4 area)
{
    stopWorkers(); // they read the areas
    m_areas = std::move(areas);
    m_areaHashes.clear();
    for (const FoliageDensityArea& a : m_areas) {
        const glm::vec4 b = a.shape.bounds();
        const float pad = std::max(a.falloff, 0.0f);
        m_areaHashes.push_back({{b.x - pad, b.y - pad, b.z + pad, b.w + pad}, a.hash()});
    }
    replaceCells(area);
}

FoliageInstanceId FoliageSystem::additionId(const FoliageAddition& a) const
{
    const float s = a.layer < m_layers.size() ? m_layers[a.layer].desc.spacing / 16.0f : 1.0f;
    const int fx = std::clamp(int(std::floor(a.position.x / s)), -kAdditionReach, kAdditionReach);
    const int fz = std::clamp(int(std::floor(a.position.y / s)), -kAdditionReach, kAdditionReach);
    return {a.layer, fx, kAdditionBand + fz};
}

glm::ivec2 FoliageSystem::cellOfId(FoliageInstanceId id) const
{
    if (!isAddition(id)) return {cellOf(id.layer, id.gx), cellOf(id.layer, id.gz)};
    // An addition's cell comes from its id (the fine grid), so lookups by id find it.
    const float s = m_layers[id.layer].desc.spacing / 16.0f, cs = m_settings.cellSize;
    return {int(std::floor((float(id.gx) + 0.5f) * s / cs)), int(std::floor((float(id.gz - kAdditionBand) + 0.5f) * s / cs))};
}

bool FoliageSystem::addedInstance(FoliageInstanceId id, Instance* out) const
{
    const auto it = m_added.find(id.packed());
    if (it == m_added.end()) return false;
    if (out) {
        *out = it->second;
        // On the ground as it is now (like placed instances).
        const FoliageLayer& L = m_layers[id.layer].desc;
        const glm::vec2 p(out->position.x, out->position.z);
        out->position.y = m_world.height(p) - L.sink * out->scale;
        if (L.alignToNormal > 0.0f) {
            const glm::vec3 up = glm::normalize(glm::mix(glm::vec3(0, 1, 0), m_world.normal(p), L.alignToNormal));
            out->rotation = glm::rotation(glm::vec3(0, 1, 0), up) * out->rotation;
        }
    }
    return true;
}

void FoliageSystem::applyEdits(uint32_t layer, int cx, int cz, std::vector<Instance>& instances) const
{
    if (!m_removed.empty())
        std::erase_if(instances, [&](const Instance& i) { return m_removed.count(FoliageInstanceId{layer, i.gx, i.gz}.packed()) != 0; });
    const auto it = m_addedByCell.find(cellKey(layer, cx, cz));
    if (it == m_addedByCell.end()) return;
    Instance inst;
    for (uint64_t id : it->second)
        if (addedInstance(FoliageInstanceId::unpack(id), &inst)) instances.push_back(inst);
}

std::vector<FoliageInstanceInfo> FoliageSystem::instancesNear(uint32_t layer, glm::vec2 p, float radius) const
{
    std::vector<FoliageInstanceInfo> out;
    if (layer >= m_layers.size()) return out;
    const float s = m_layers[layer].desc.spacing;
    const int reach = int(std::ceil(radius / s)) + 1;
    const int ox = int(std::floor(p.x / s)), oz = int(std::floor(p.y / s));
    Instance inst;
    auto add = [&](FoliageInstanceId id) {
        if (glm::length(glm::vec2(inst.position.x, inst.position.z) - p) <= radius)
            out.push_back({id, inst.position, inst.rotation, inst.scale, inst.variant, state(id)});
    };
    for (int z = oz - reach; z <= oz + reach; ++z)
        for (int x = ox - reach; x <= ox + reach; ++x) {
            const FoliageInstanceId id{layer, x, z};
            if (!m_removed.count(id.packed()) && makeInstance(layer, x, z, &inst)) add(id);
        }
    for (const auto& [key, added] : m_added) {
        const FoliageInstanceId id = FoliageInstanceId::unpack(key);
        if (id.layer == layer && addedInstance(id, &inst)) add(id);
    }
    return out;
}

void FoliageSystem::replaceAround(const std::vector<glm::vec2>& points)
{
    for (const glm::vec2& p : points) replaceCells({p.x - 1.0f, p.y - 1.0f, p.x + 1.0f, p.y + 1.0f});
}

void FoliageSystem::setEdits(std::vector<uint64_t> removed, std::vector<FoliageAddition> added)
{
    if (removed == m_removedList && added == m_addedList) return;
    stopWorkers(); // they read the edits
    // Where something changed: removals / additions in one list and not the other.
    std::vector<glm::vec2> changed;
    std::unordered_set<uint64_t> oldRemoved(m_removedList.begin(), m_removedList.end()), newRemoved(removed.begin(), removed.end());
    Instance inst;
    for (uint64_t id : removed)
        if (!oldRemoved.count(id) && makeInstance(FoliageInstanceId::unpack(id).layer, FoliageInstanceId::unpack(id).gx, FoliageInstanceId::unpack(id).gz, &inst))
            changed.emplace_back(inst.position.x, inst.position.z);
    for (uint64_t id : m_removedList)
        if (!newRemoved.count(id) && makeInstance(FoliageInstanceId::unpack(id).layer, FoliageInstanceId::unpack(id).gx, FoliageInstanceId::unpack(id).gz, &inst))
            changed.emplace_back(inst.position.x, inst.position.z);
    for (const FoliageAddition& a : added)
        if (std::find(m_addedList.begin(), m_addedList.end(), a) == m_addedList.end()) changed.push_back(a.position);
    for (const FoliageAddition& a : m_addedList)
        if (std::find(added.begin(), added.end(), a) == added.end()) changed.push_back(a.position);

    m_removedList = std::move(removed);
    m_addedList = std::move(added);
    m_removed = std::unordered_set<uint64_t>(m_removedList.begin(), m_removedList.end());
    m_added.clear();
    m_addedByCell.clear();
    for (const FoliageAddition& a : m_addedList) {
        if (a.layer >= m_layers.size()) continue;
        const FoliageLayer& L = m_layers[a.layer].desc;
        const FoliageInstanceId id = additionId(a);
        const glm::ivec2 c = cellOfId(id);
        Instance i;
        i.gx = id.gx;
        i.gz = id.gz;
        i.variant = a.variant % uint32_t(std::max<size_t>(L.variants.size(), 1));
        i.position = {a.position.x, 0.0f, a.position.y};
        i.rotation = glm::angleAxis(a.yaw, glm::vec3(0, 1, 0));
        i.scale = a.scale;
        i.custom = tintColor(1.0f);
        if (m_added.emplace(id.packed(), i).second) m_addedByCell[cellKey(a.layer, c.x, c.y)].push_back(id.packed());
    }
    replaceAround(changed);
}

void FoliageSystem::setCooking(FoliageCooking cooking)
{
    // Layers that avoid others are placed from those too: fold their hashes in.
    std::vector<uint64_t>& h = cooking.layerHashes;
    h.resize(m_layers.size(), 0);
    for (size_t l = 0; l < m_layers.size(); ++l) {
        if (h[l] == 0) continue;
        uint64_t e = hashOf(h[l], hashOf(m_settings.cellSize, 0x5EEDu));
        e = hashOf(m_world.boundsMin, hashOf(m_world.boundsMax, e));
        for (const auto& a : m_layers[l].desc.avoid) {
            if (a.layer >= l || h[a.layer] == 0) { // (can't happen: avoid refers to earlier layers)
                e = 0;
                break;
            }
            e = hashOf(h[a.layer], hashOf(a.radius, e));
        }
        h[l] = e;
    }
    auto shared = std::make_shared<const FoliageCooking>(std::move(cooking));
    if (m_cookJob.valid()) {
        m_cookJob.cancel();
        m_cookJob.wait();
        m_cookJob = {};
    }
    m_cookOrder.clear();
    std::lock_guard lock(m_cookMutex);
    m_cooking = std::move(shared);
}

std::shared_ptr<const FoliageCooking> FoliageSystem::cooking() const
{
    std::lock_guard lock(m_cookMutex);
    return m_cooking;
}

uint64_t FoliageSystem::cellStamp(const FoliageCooking& c, uint32_t layer, int cx, int cz) const
{
    if (!c.cache || !c.groundStamp || layer >= c.layerHashes.size() || c.layerHashes[layer] == 0) return 0;
    const FoliageLayer& L = m_layers[layer].desc;
    // Placement looks this far past the cell: jitter, avoided layers' candidates, slopes.
    float reach = 2.0f * L.spacing;
    for (const auto& a : L.avoid) reach = std::max(reach, a.radius + 2.0f * m_layers[a.layer].desc.spacing);
    reach += 2.0f;
    const float cs = m_settings.cellSize;
    const glm::vec4 area(float(cx) * cs - reach, float(cz) * cs - reach, float(cx + 1) * cs + reach, float(cz + 1) * cs + reach);
    const uint64_t ground = c.groundStamp(area);
    if (ground == 0) return 0;
    uint64_t h = hashOf(c.layerHashes[layer], hashOf(foliage_cook::kVersion, 0xF011u));
    h = hashOf(cx, hashOf(cz, h));
    h = hashOf(ground, h);
    // Exclusions reaching the area, in a stable order.
    std::vector<uint64_t> ex;
    for (const auto& [b, eh] : m_exclusionHashes)
        if (b.x <= area.z && b.z >= area.x && b.y <= area.w && b.w >= area.y) ex.push_back(eh);
    std::sort(ex.begin(), ex.end());
    if (!ex.empty()) h = hashOf(ex.data(), ex.size() * sizeof(uint64_t), h);
    // Rule-override areas reaching it (placement reads them too).
    std::vector<uint64_t> ar;
    for (const auto& [b, ah] : m_areaHashes)
        if (b.x <= area.z && b.z >= area.x && b.y <= area.w && b.w >= area.y) ar.push_back(ah);
    std::sort(ar.begin(), ar.end());
    if (!ar.empty()) h = hashOf(ar.data(), ar.size() * sizeof(uint64_t), hashOf(0xA2EAu, h));
    return h == 0 ? 1 : h;
}

glm::ivec4 FoliageSystem::sectorCells(int sx, int sz) const
{
    // Cell c belongs to the sector holding its centre: floor((c + 0.5) * cs / 256) == s.
    const float cs = m_settings.cellSize;
    auto first = [&](int sec) { return int(std::ceil(float(sec) * kSector / cs - 0.5f)); };
    return {first(sx), first(sz), first(sx + 1) - 1, first(sz + 1) - 1};
}

glm::ivec4 FoliageSystem::sectorRange() const
{
    const glm::vec2 lo = glm::max(m_world.boundsMin, glm::vec2(-1e7f)), hi = glm::min(m_world.boundsMax, glm::vec2(1e7f));
    return {int(std::floor(lo.x / kSector)), int(std::floor(lo.y / kSector)), int(std::floor(hi.x / kSector)),
            int(std::floor(hi.y / kSector))};
}

std::vector<FoliageSystem::Instance> FoliageSystem::cellInstances(uint32_t layer, int cx, int cz) const
{
    const auto c = cooking();
    if (c && c->read) {
        if (const uint64_t stamp = cellStamp(*c, layer, cx, cz)) {
            const float cs = m_settings.cellSize;
            const int sx = int(std::floor((float(cx) + 0.5f) * cs / kSector)), sz = int(std::floor((float(cz) + 0.5f) * cs / kSector));
            if (const auto sector = c->cache->get(sx, sz)) {
                const foliage_cook::Cell* cell = sector->find(c->layerHashes[layer], cx, cz);
                if (cell && cell->stamp == stamp) {
                    std::vector<Instance> out;
                    out.reserve(cell->instances.size());
                    const FoliageLayer& L = m_layers[layer].desc;
                    const uint32_t variants = uint32_t(std::max<size_t>(L.variants.size(), 1));
                    for (const foliage_cook::Instance& i : cell->instances) {
                        // The decisions are cooked (which, where, how); the height is the
                        // ground's now (as makeInstance places it): a sector this snapshot
                        // reads live instead of cooked (or the other way) differs by its
                        // samples' rounding, and an instance must sit on the ground it's drawn on.
                        glm::vec3 p = i.position;
                        p.y = m_world.height({p.x, p.z}) - L.sink * i.scale;
                        out.push_back({i.gx, i.gz, i.variant % variants, p, i.rotation, i.scale, tintColor(i.tint)});
                    }
                    ++m_cellsCooked;
                    applyEdits(layer, cx, cz, out);
                    return out;
                }
            }
        }
    }
    ++m_cellsGenerated;
    std::vector<Instance> out = generate(layer, cx, cz);
    applyEdits(layer, cx, cz, out);
    return out;
}

bool FoliageSystem::sectorCurrent(int sx, int sz) const
{
    const auto c = cooking();
    if (!c || !c->cache) return false;
    const auto sector = c->cache->get(sx, sz);
    const glm::ivec4 r = sectorCells(sx, sz);
    for (uint32_t l = 0; l < m_layers.size(); ++l)
        for (int cz = r.y; cz <= r.w; ++cz)
            for (int cx = r.x; cx <= r.z; ++cx) {
                if (!cellInBounds(cx, cz)) continue;
                const uint64_t stamp = cellStamp(*c, l, cx, cz);
                if (stamp == 0) continue; // (not cooked)
                const foliage_cook::Cell* cell = sector ? sector->find(c->layerHashes[l], cx, cz) : nullptr;
                if (!cell || cell->stamp != stamp) return false;
            }
    return true;
}

bool FoliageSystem::cookSector(int sx, int sz, std::string* error) const
{
    const auto c = cooking();
    if (!c || !c->cache) {
        if (error) *error = "no cooking set up";
        return false;
    }
    const auto old = c->cache->get(sx, sz);
    foliage_cook::Sector sector;
    const glm::ivec4 r = sectorCells(sx, sz);
    bool changed = !old;
    for (uint32_t l = 0; l < m_layers.size(); ++l)
        for (int cz = r.y; cz <= r.w; ++cz)
            for (int cx = r.x; cx <= r.z; ++cx) {
                if (!cellInBounds(cx, cz)) continue;
                const uint64_t stamp = cellStamp(*c, l, cx, cz);
                if (stamp == 0) continue;
                const uint64_t layerKey = c->layerHashes[l];
                if (const foliage_cook::Cell* kept = old ? old->find(layerKey, cx, cz) : nullptr; kept && kept->stamp == stamp) {
                    sector.cells.push_back(*kept);
                    continue;
                }
                changed = true;
                foliage_cook::Cell cell{layerKey, cx, cz, stamp, {}};
                for (const Instance& i : generate(l, cx, cz))
                    cell.instances.push_back({i.gx, i.gz, i.variant, i.position, i.rotation, i.scale, i.custom.x});
                sector.cells.push_back(std::move(cell));
            }
    if (!changed && old && old->cells.size() == sector.cells.size()) return true; // (already current)
    return c->cache->put(sx, sz, std::move(sector), error);
}

int FoliageSystem::cookSectors(bool force, std::string* error)
{
    stopWorkers();
    const glm::ivec4 r = sectorRange();
    std::vector<glm::ivec2> todo;
    for (int z = r.y; z <= r.w; ++z)
        for (int x = r.x; x <= r.z; ++x)
            if (force || !sectorCurrent(x, z)) todo.push_back({x, z});
    if (force)
        if (const auto c = cooking(); c && c->cache)
            for (glm::ivec2 s : todo) std::filesystem::remove(c->cache->file(s.x, s.y)); // (the cache may hold them: recooked anyway)
    std::atomic<bool> failed{false};
    std::mutex errorLock;
    jobs::parallelFor(todo.size(), [&](size_t i) {
        std::string e;
        if (!cookSector(todo[i].x, todo[i].y, &e)) {
            failed = true;
            std::lock_guard lock(errorLock);
            if (error) *error = e;
        }
    });
    m_rescan = true;
    return failed ? -1 : int(todo.size());
}

size_t FoliageSystem::cellsDifferingFromLive(std::vector<std::string>* layers) const
{
    std::vector<const Cell*> cells;
    for (const auto& [key, cell] : m_cells)
        if (cell.state != CellState::Queued) cells.push_back(&cell);
    std::atomic<size_t> differ{0};
    jobs::parallelFor(cells.size(), [&](size_t k) {
        const Cell& cell = *cells[k];
        std::vector<Instance> live = generate(cell.layer, cell.cx, cell.cz);
        applyEdits(cell.layer, cell.cx, cell.cz, live);
        bool same = live.size() == cell.instances.size();
        std::string how;
        for (size_t i = 0; same && i < live.size(); ++i) {
            const Instance &a = live[i], &b = cell.instances[i];
            same = a.gx == b.gx && a.gz == b.gz && a.variant == b.variant && a.position == b.position && a.rotation == b.rotation &&
                   a.scale == b.scale && a.custom == b.custom;
            if (!same)
                how = a.gx != b.gx || a.gz != b.gz ? "another instance"
                      : a.position.x != b.position.x || a.position.z != b.position.z ? "moved"
                      : a.position.y != b.position.y ? "height " + std::to_string(b.position.y - a.position.y)
                      : a.rotation != b.rotation ? "turned"
                      : "variant / scale / tint";
        }
        if (!same) {
            ++differ;
            if (layers) {
                std::lock_guard lock(m_cookMutex);
                const std::string name = m_layers[cell.layer].desc.name + "@" + std::to_string(cell.cx) + "," + std::to_string(cell.cz) + ":" +
                                         std::to_string(cell.instances.size()) + "/" + std::to_string(live.size()) + (how.empty() ? "" : " " + how);
                if (layers->size() < 24) layers->push_back(name);
            }
        }
    });
    return differ.load();
}

void FoliageSystem::updateCooking(float dt)
{
    m_sinceCookCheck += dt;
    m_stats.cellsFromCooked = m_cellsCooked.load();
    m_stats.cellsGenerated = m_cellsGenerated.load();
    m_stats.sectorsCooked = m_cookWritten->load();
    if (m_sinceCookCheck < 1.0f) return;
    m_sinceCookCheck = 0.0f;
    const auto c = cooking();
    if (!c || !c->cache || !c->background) return;
    if (m_cookJob.valid() && !m_cookJob.done()) return;
    {
        // Streaming comes first: cook only while no cells are waiting.
        std::lock_guard lock(m_mutex);
        if (!m_jobs.empty()) return;
    }
    // A big world being edited (sector files): only around the camera, plus
    // the sectors edits re-placed (docs/08-world-streaming.md, phase 8).
    const WorldCookScope scope = WorldStreamer::cookScope(scene());
    if (m_cookOrder.empty() || scope.limited || m_cookScoped) {
        // Every sector, nearest the viewer first; the job skips current ones.
        m_cookOrder.clear();
        m_cookScoped = scope.limited;
        const glm::ivec4 r = sectorRange();
        for (int z = r.y; z <= r.w; ++z)
            for (int x = r.x; x <= r.z; ++x) {
                const bool dirty = m_cookDirty.count({x, z}) != 0;
                if (!dirty && !scope.contains(glm::vec4(float(x), float(z), float(x + 1), float(z + 1)) * kSectorSize)) continue;
                if (scope.limited && sectorCurrent(x, z)) {
                    m_cookDirty.erase({x, z});
                    continue;
                }
                m_cookOrder.push_back({x, z});
            }
        const glm::vec3 v3 = viewerPosition();
        const glm::vec2 v(v3.x, v3.z);
        auto dist = [&](glm::ivec2 s) { return glm::length((glm::vec2(s) + 0.5f) * kSector - v); };
        std::sort(m_cookOrder.begin(), m_cookOrder.end(), [&](glm::ivec2 a, glm::ivec2 b) { return dist(a) < dist(b); });
        m_cookNext = std::make_shared<std::atomic<size_t>>(0);
    }
    if (m_cookNext->load() >= m_cookOrder.size()) return; // all current
    // One job at a time, about 50 ms of work each (it reads this system: stopWorkers() waits for it).
    m_cookJob = jobs::submit(
        [this, next = m_cookNext, written = m_cookWritten](const std::atomic<bool>& cancelled) {
            const auto t0 = std::chrono::steady_clock::now();
            while (!cancelled && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(50)) {
                const size_t i = next->fetch_add(1);
                if (i >= m_cookOrder.size()) return;
                const glm::ivec2 s = m_cookOrder[i];
                if (sectorCurrent(s.x, s.y)) continue;
                std::string error;
                if (cookSector(s.x, s.y, &error)) ++*written;
                else log::warnOnce("Foliage: can't write a cooked sector: " + error);
            }
        },
        jobs::Lane::Background);
}

// -----------------------------------------------------------------------------
// Interaction: per-instance state and promotion to GameObjects
// -----------------------------------------------------------------------------

std::optional<FoliageInstanceInfo> FoliageSystem::instance(FoliageInstanceId id) const
{
    Instance inst{};
    if (!id.valid() || id.layer >= m_layers.size()) return std::nullopt;
    if (isAddition(id) ? !addedInstance(id, &inst) : (m_removed.count(id.packed()) || !makeInstance(id.layer, id.gx, id.gz, &inst)))
        return std::nullopt;
    return FoliageInstanceInfo{id, inst.position, inst.rotation, inst.scale, inst.variant, state(id)};
}

std::optional<FoliageInstanceInfo> FoliageSystem::nearest(uint32_t layer, glm::vec2 p, float radius) const
{
    if (layer >= m_layers.size()) return std::nullopt;
    const float s = m_layers[layer].desc.spacing;
    const int reach = int(std::ceil(radius / s)) + 1;
    const int ox = int(std::floor(p.x / s)), oz = int(std::floor(p.y / s));
    std::optional<FoliageInstanceInfo> best;
    float bestDist = radius;
    Instance inst;
    for (int z = oz - reach; z <= oz + reach; ++z) {
        for (int x = ox - reach; x <= ox + reach; ++x) {
            if (!makeInstance(layer, x, z, &inst)) continue;
            const float d = glm::length(glm::vec2(inst.position.x, inst.position.z) - p);
            if (d > bestDist) continue;
            const FoliageInstanceId id{layer, x, z};
            if (state(id) == kFoliageRemoved || m_removed.count(id.packed())) continue;
            bestDist = d;
            best = FoliageInstanceInfo{id, inst.position, inst.rotation, inst.scale, inst.variant, state(id)};
        }
    }
    // Additions nearby (their cells around p).
    const float cs = m_settings.cellSize;
    const int cr = int(std::ceil(radius / cs));
    const int pcx = int(std::floor(p.x / cs)), pcz = int(std::floor(p.y / cs));
    for (int cz = pcz - cr - 1; cz <= pcz + cr + 1 && !m_added.empty(); ++cz)
        for (int cx = pcx - cr - 1; cx <= pcx + cr + 1; ++cx) {
            const auto it = m_addedByCell.find(cellKey(layer, cx, cz));
            if (it == m_addedByCell.end()) continue;
            for (uint64_t key : it->second) {
                const FoliageInstanceId id = FoliageInstanceId::unpack(key);
                if (!addedInstance(id, &inst)) continue;
                const float d = glm::length(glm::vec2(inst.position.x, inst.position.z) - p);
                if (d > bestDist || state(id) == kFoliageRemoved) continue;
                bestDist = d;
                best = FoliageInstanceInfo{id, inst.position, inst.rotation, inst.scale, inst.variant, state(id)};
            }
        }
    return best;
}

uint32_t FoliageSystem::state(FoliageInstanceId id) const
{
    const auto it = m_overrides.find(id.packed());
    return it == m_overrides.end() ? 0u : it->second;
}

int FoliageSystem::stateIndex(uint32_t layer, const std::string& name) const
{
    if (layer >= m_layers.size()) return -1;
    if (name.empty()) return 0;
    const auto& states = m_layers[layer].desc.states;
    for (size_t i = 0; i < states.size(); ++i)
        if (states[i].name == name) return int(i + 1);
    return -1;
}

const std::string& FoliageSystem::stateName(uint32_t layer, uint32_t state) const
{
    static const std::string none, removed = "Removed";
    if (state == kFoliageRemoved) return removed;
    if (layer >= m_layers.size() || state == 0 || state > m_layers[layer].desc.states.size()) return none;
    return m_layers[layer].desc.states[state - 1].name;
}

FoliageSystem::Cell* FoliageSystem::loadedCell(FoliageInstanceId id, size_t* index)
{
    if (!id.valid() || id.layer >= m_layers.size()) return nullptr;
    const glm::ivec2 c = cellOfId(id);
    auto it = m_cells.find(cellKey(id.layer, c.x, c.y));
    if (it == m_cells.end()) return nullptr;
    Cell& cell = it->second;
    for (size_t i = 0; i < cell.applied; ++i) {
        if (cell.instances[i].gx == id.gx && cell.instances[i].gz == id.gz) {
            *index = i;
            return &cell;
        }
    }
    return nullptr;
}

bool FoliageSystem::isLoaded(FoliageInstanceId id) const
{
    size_t index = 0;
    return const_cast<FoliageSystem*>(this)->loadedCell(id, &index) != nullptr; // (only looks)
}

void FoliageSystem::setState(FoliageInstanceId id, uint32_t newState)
{
    if (!id.valid() || id.layer >= m_layers.size()) return;
    if (newState != kFoliageRemoved && newState > m_layers[id.layer].desc.states.size()) {
        log::warnOnce("Foliage layer '" + m_layers[id.layer].desc.name + "': no state " + std::to_string(newState));
        return;
    }
    const auto prev = m_overrides.find(id.packed());
    const uint32_t oldState = prev != m_overrides.end() ? prev->second : 0;
    if (newState == 0) m_overrides.erase(id.packed());
    else m_overrides[id.packed()] = newState;
    if (oldState != newState) ++m_overrideRevision;
    if (oldState != newState && !m_stateListeners.empty()) {
        Instance inst;
        if (isAddition(id) ? addedInstance(id, &inst) : makeInstance(id.layer, id.gx, id.gz, &inst)) {
            const auto listeners = m_stateListeners; // a listener may remove itself
            for (const auto& [lid, fn] : listeners) fn(id, inst.position);
        }
    }

    // Its far copy, if a far list has it: changed instances aren't drawn far.
    if (FarSector* far = farSectorOf(id.layer, cellOfId(id).x, cellOfId(id).y)) {
        const int cx = cellOfId(id).x, cz = cellOfId(id).y;
        for (size_t r = 0; r < far->appliedRanges; ++r) {
            const FarRange& range = far->ranges[r];
            if (range.cx != cx || range.cz != cz) continue;
            for (uint32_t k = range.begin; k < range.end; ++k) {
                if (far->instances[k].gx != id.gx || far->instances[k].gz != id.gz) continue;
                if (newState != 0) hideFar(*far, k);
                else if (!nearCovers(id.layer, cx, cz)) showFar(*far, k);
            }
            break;
        }
    }

    size_t i;
    Cell* cell = loadedCell(id, &i);
    if (!cell || cell->slots[i].state == newState) return;
    // A promoted instance is handed back (its object goes) and promoted again
    // next frame with the new state if the player is still close.
    if (cell->slots[i].promoted) demote(*cell, i);
    hideInstance(*cell, i);
    destroyBody(*cell, i);
    cell->slots[i].state = newState;
    showInstance(*cell, i);
    if (cell->wantBodies && i < cell->bodiesCreated) createBody(*cell, i);
}

void FoliageSystem::forEachCollider(glm::vec4 area, const std::function<void(const Collider&, const glm::mat4&)>& fn) const
{
    for (uint32_t l = 0; l < m_layers.size(); ++l) {
        const LayerData& layer = m_layers[l];
        if (layer.desc.colliders.empty() && layer.desc.states.empty()) continue;
        const float sp = layer.desc.spacing;
        // Instances stay inside their grid square: one square of margin is plenty.
        const int x0 = int(std::floor(area.x / sp)) - 1, z0 = int(std::floor(area.y / sp)) - 1;
        const int x1 = int(std::floor(area.z / sp)) + 1, z1 = int(std::floor(area.w / sp)) + 1;
        Instance inst;
        for (int gz = z0; gz <= z1; ++gz) {
            for (int gx = x0; gx <= x1; ++gx) {
                const FoliageInstanceId id{l, gx, gz};
                const auto o = m_overrides.find(id.packed());
                const uint32_t st = o != m_overrides.end() ? o->second : 0;
                const auto& colliders = collidersFor(layer, st);
                if (colliders.empty() || m_removed.count(id.packed()) || !makeInstance(l, gx, gz, &inst)) continue;
                if (inst.position.x < area.x || inst.position.x > area.z || inst.position.z < area.y || inst.position.z > area.w) continue;
                const Collider& c = colliders[colliders.size() == 1 ? 0 : inst.variant % colliders.size()];
                const glm::mat4 m = glm::translate(glm::mat4(1.0f), inst.position) * glm::mat4_cast(inst.rotation) *
                                    glm::scale(glm::mat4(1.0f), glm::vec3(inst.scale));
                fn(c, m);
            }
        }
    }
    // Additions in the area.
    for (const auto& [key, added] : m_added) {
        const FoliageInstanceId id = FoliageInstanceId::unpack(key);
        const auto o = m_overrides.find(key);
        const auto& colliders = collidersFor(m_layers[id.layer], o != m_overrides.end() ? o->second : 0);
        Instance inst;
        if (colliders.empty() || !addedInstance(id, &inst)) continue;
        if (inst.position.x < area.x || inst.position.x > area.z || inst.position.z < area.y || inst.position.z > area.w) continue;
        const Collider& c = colliders[colliders.size() == 1 ? 0 : inst.variant % colliders.size()];
        fn(c, glm::translate(glm::mat4(1.0f), inst.position) * glm::mat4_cast(inst.rotation) * glm::scale(glm::mat4(1.0f), glm::vec3(inst.scale)));
    }
}

uint32_t FoliageSystem::addStateListener(StateListener fn)
{
    m_stateListeners.emplace_back(m_nextListener, std::move(fn));
    return m_nextListener++;
}

void FoliageSystem::removeStateListener(uint32_t id)
{
    std::erase_if(m_stateListeners, [id](const auto& l) { return l.first == id; });
}

std::vector<std::pair<uint64_t, uint32_t>> FoliageSystem::overrides() const
{
    return {m_overrides.begin(), m_overrides.end()};
}

void FoliageSystem::setOverrides(const std::vector<std::pair<uint64_t, uint32_t>>& states)
{
    // To exactly the given changes: instances not in the list go back to the
    // generated world. Only instances whose state differs are touched.
    std::unordered_map<uint64_t, uint32_t> wanted;
    wanted.reserve(states.size());
    for (const auto& [k, st] : states) wanted[k] = st;
    std::vector<uint64_t> back;
    for (const auto& [k, st] : m_overrides)
        if (!wanted.count(k)) back.push_back(k);
    for (uint64_t k : back) setState(FoliageInstanceId::unpack(k), 0);
    for (const auto& [k, st] : wanted)
        if (state(FoliageInstanceId::unpack(k)) != st) setState(FoliageInstanceId::unpack(k), st);
}

GameObject* FoliageSystem::promoted(FoliageInstanceId id) const
{
    size_t i;
    Cell* cell = const_cast<FoliageSystem*>(this)->loadedCell(id, &i);
    return cell && cell->slots[i].promoted ? scene().findById(cell->slots[i].promoted) : nullptr;
}

void FoliageSystem::promote(Cell& cell, size_t i)
{
    LayerData& layer = m_layers[cell.layer];
    Slot& slot = cell.slots[i];
    if (slot.promoted || slot.state == kFoliageRemoved) return;
    const Instance& inst = cell.instances[i];
    const FoliageInstanceInfo info{{cell.layer, inst.gx, inst.gz}, inst.position, inst.rotation, inst.scale, inst.variant, slot.state};
    GameObject* obj = layer.desc.promote ? layer.desc.promote(scene(), info) : &scene().spawn(layer.desc.name);
    if (!obj) return;
    obj->transform().setPosition(inst.position);
    obj->transform().setRotation(inst.rotation);
    obj->transform().setLocalScale(glm::vec3(inst.scale));
    auto& link = obj->addComponent<FoliageLink>();
    link.info = info;
    link.m_system = id();
    // Unless the game's object brings its own, it looks and collides like the instance.
    if (!obj->getComponent<MeshRenderer>()) {
        int index;
        if (groupFor(layer, slot.state, inst.variant, &index)) {
            const auto& chains = slot.state == 0 ? layer.desc.variants : layer.desc.states[slot.state - 1].variants;
            const InstanceLod& lod0 = chains[inst.variant % chains.size()].front();
            obj->addComponent<MeshRenderer>(lod0.mesh, lod0.materials);
        }
    }
    const auto& colliders = collidersFor(layer, slot.state);
    if (!colliders.empty() && !obj->getComponent<Rigidbody>()) {
        auto& rb = obj->addComponent<Rigidbody>(colliders[colliders.size() == 1 ? 0 : inst.variant % colliders.size()],
                                                BodyType::Static);
        (void)rb;
    }
    hideInstance(cell, i);
    destroyBody(cell, i);
    slot.promoted = obj->id();
    m_promoted.push_back(info.id);
}

void FoliageSystem::demote(Cell& cell, size_t i)
{
    Slot& slot = cell.slots[i];
    if (!slot.promoted) return;
    if (GameObject* obj = scene().findById(slot.promoted)) obj->destroy();
    slot.promoted = 0;
    const Instance& inst = cell.instances[i];
    std::erase(m_promoted, FoliageInstanceId{cell.layer, inst.gx, inst.gz});
    showInstance(cell, i);
    if (cell.wantBodies && i < cell.bodiesCreated) createBody(cell, i);
}

void FoliageSystem::updatePromotion(glm::vec2 focus)
{
    // Hand back what's out of reach (25 % hysteresis) or whose object is gone.
    for (size_t k = 0; k < m_promoted.size();) {
        const FoliageInstanceId id = m_promoted[k];
        size_t i;
        Cell* cell = loadedCell(id, &i);
        const float far = m_layers[id.layer].desc.promoteDistance * 1.25f + 1.0f;
        if (!cell) {
            m_promoted.erase(m_promoted.begin() + ptrdiff_t(k));
            continue;
        }
        const Instance& inst = cell->instances[i];
        const bool gone = !scene().findById(cell->slots[i].promoted);
        if (gone || glm::length(glm::vec2(inst.position.x, inst.position.z) - focus) > far) {
            demote(*cell, i); // erases m_promoted[k]
            continue;
        }
        ++k;
    }
    // Promote what came close.
    const float cs = m_settings.cellSize;
    for (uint32_t li = 0; li < m_layers.size(); ++li) {
        const float r = m_layers[li].desc.promoteDistance;
        if (r <= 0.0f) continue;
        const int x0 = int(std::floor((focus.x - r) / cs)), x1 = int(std::floor((focus.x + r) / cs));
        const int z0 = int(std::floor((focus.y - r) / cs)), z1 = int(std::floor((focus.y + r) / cs));
        for (int cz = z0; cz <= z1; ++cz) {
            for (int cx = x0; cx <= x1; ++cx) {
                auto it = m_cells.find(cellKey(li, cx, cz));
                if (it == m_cells.end() || it->second.state != CellState::Loaded) continue;
                Cell& cell = it->second;
                for (size_t i = 0; i < cell.instances.size(); ++i) {
                    const Instance& inst = cell.instances[i];
                    if (!cell.slots[i].promoted && glm::length(glm::vec2(inst.position.x, inst.position.z) - focus) < r)
                        promote(cell, i);
                }
            }
        }
    }
}

void FoliageSystem::onDestroy()
{
    for (FoliageInstanceId id : m_promoted) {
        if (GameObject* obj = promoted(id)) obj->destroy();
    }
    m_promoted.clear();
}

// -----------------------------------------------------------------------------
// FoliageLink
// -----------------------------------------------------------------------------

FoliageSystem* FoliageLink::system() const
{
    return dynamic_cast<FoliageSystem*>(gameObject().scene().findById(m_system));
}

void FoliageLink::setState(uint32_t state)
{
    if (FoliageSystem* s = system()) s->setState(info.id, state);
}

void FoliageLink::setState(const std::string& name)
{
    FoliageSystem* s = system();
    if (!s) return;
    const int index = s->stateIndex(info.id.layer, name);
    if (index < 0) log::warnOnce("FoliageLink: no foliage state '" + name + "'");
    else s->setState(info.id, uint32_t(index));
}

std::string FoliageLink::stateName() const
{
    const FoliageSystem* s = system();
    return s ? s->stateName(info.id.layer, s->state(info.id)) : std::string();
}

void FoliageSystem::onGui()
{
    // Shown with the engine's debug overlay (F1), in its own window.
    if (!engine().ui().debugOverlay) return;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 430.0f, 60.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Foliage")) {
        ImGui::End();
        return;
    }
    ImGui::Text("Cells: %u (%u pending), %.2f ms per cell", m_stats.cells, m_stats.pending, m_stats.generateMs);
    ImGui::Text("Instances: %u, static bodies: %u, dropped: %u", m_stats.instances, m_stats.bodies, m_stats.dropped);
    if (!m_far.empty()) ImGui::Text("Far lists: %u sectors, %u instances", m_stats.farSectors, m_stats.farInstances);
    for (auto& layer : m_layers) {
        uint32_t n = 0, cap = 0;
        for (auto& states : layer.groups) {
            for (auto& g : states) {
                n += g->count();
                cap += g->capacity();
            }
        }
        if (layer.farGroups.empty()) {
            ImGui::Text("  %-10s %6u / %6u  (view %.0f m)", layer.desc.name.c_str(), n, cap, layer.desc.viewDistance);
        } else {
            uint32_t fn = 0;
            for (auto& g : layer.farGroups) fn += g->count();
            ImGui::Text("  %-10s %6u / %6u  (view %.0f m, far %u to %.0f m)", layer.desc.name.c_str(), n, cap, layer.desc.viewDistance,
                        fn, layer.desc.farDistance);
        }
    }
    ImGui::End();
}

} // namespace ve
