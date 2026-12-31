#include "ve/world/WaterBody.hpp"

#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/Transform.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ve {

namespace {

const glm::vec4 kEmpty(1e30f, 1e30f, -1e30f, -1e30f);

/// The spline's bounds grown by `r` metres (empty without a path).
glm::vec4 grownBounds(Spline* s, float r)
{
    if (!s) return kEmpty;
    const auto path = s->path();
    if (path->empty()) return kEmpty;
    return {path->boundsMin().x - r, path->boundsMin().z - r, path->boundsMax().x + r, path->boundsMax().z + r};
}

/// The largest value of channel `name` over the spline's points (1 without it).
float maxChannel(const Spline& s, const char* name)
{
    const int c = s.channelIndex(name);
    float m = 1.0f;
    for (size_t i = 0; i < s.points().size(); ++i) m = std::max(m, s.pointChannel(i, c));
    return m;
}

/// How far beyond the water line its painting reaches (m).
float paintReach(const TerrainWaterPaint& p)
{
    return std::max({p.biome.empty() ? 0.0f : p.biomeFalloff, p.bankSubBiome.empty() ? 0.0f : p.bankSubBiomeWidth + 2.0f,
                     p.clearFoliage || p.clearGrass ? p.shoreMargin + 1.0f : 0.0f});
}

/// The WaterLook fields (drawing only: the terrain ignores them).
const char* const kLookFields[] = {"deepColor", "shallowColor", "absorption", "shoreFoam", "rapidsFoam",
                                   "flowScale", "flowStrength", "rippleScale", "rippleStrength",
                                   "caustics", "causticScale", "causticDispersion", "refraction",
                                   "waveHeight", "underwaterFog", "godRays"};

std::string fieldsState(const char* type, const void* object)
{
    const TypeInfo* t = TypeRegistry::get().find(type);
    if (!t) return {};
    auto j = SceneSerializer::serializeFields(*t, object);
    eraseWaterLookFields(j);
    return j.dump();
}

} // namespace

void eraseWaterLookFields(Json& fields)
{
    if (fields.is_object())
        for (const char* f : kLookFields) fields.erase(f);
}

// --- River -------------------------------------------------------------------------

River::River() : GameObject("River")
{
    runInEditor = true;
}

void River::start()
{
    if (!getComponent<Spline>()) {
        auto& s = addComponent<Spline>();
        s.persistent = persistent;
    }
    spline();
    WaterSurface::ensure(scene());
}

Spline* River::spline()
{
    Spline* s = getComponent<Spline>();
    if (!s) return nullptr;
    for (const char* c : {"depth", "bank", "noise", "speed"}) s->addChannel(c, 1.0f);
    s->addChannel("lock", 0.0f);
    return s;
}

std::string River::terrainState()
{
    Spline* s = spline();
    return std::to_string(s ? s->version() : 0) + (activeInHierarchy() ? "+" : "-") + fieldsState("River", this);
}

glm::vec4 River::bounds()
{
    Spline* s = spline();
    if (!s) return kEmpty;
    const float half = 0.5f * std::max(width, 0.0f) * (s->path()->empty() ? 1.0f : s->path()->maxWidth());
    return grownBounds(s, half + std::max(edgeNoise, 0.0f) * maxChannel(*s, "noise") +
                              std::max(std::max(bankFalloff, 0.01f) * maxChannel(*s, "bank"), paintReach(*this)) + 4.0f);
}

// --- Lake --------------------------------------------------------------------------

Lake::Lake() : GameObject("Lake")
{
    runInEditor = true;
}

void Lake::start()
{
    if (!getComponent<Spline>()) {
        auto& s = addComponent<Spline>();
        s.persistent = persistent;
    }
    spline();
    WaterSurface::ensure(scene());
}

Spline* Lake::spline()
{
    Spline* s = getComponent<Spline>();
    if (!s) return nullptr;
    if (!s->closed()) s->setClosed(true); // (a shoreline is always a loop)
    for (const char* c : {"bank", "noise"}) s->addChannel(c, 1.0f);
    return s;
}

float Lake::level() const
{
    return transform().position().y;
}

std::string Lake::terrainState()
{
    Spline* s = spline();
    return std::to_string(s ? s->version() : 0) + (activeInHierarchy() ? "+" : "-") + std::to_string(level()) + fieldsState("Lake", this);
}

glm::vec4 Lake::bounds()
{
    Spline* s = spline();
    if (!s) return kEmpty;
    const float out = std::max(edgeNoise, 0.0f) * maxChannel(*s, "noise") +
                      std::max(std::max(bankFalloff, 0.01f) * maxChannel(*s, "bank"), paintReach(*this));
    return grownBounds(s, out + 4.0f);
}

// --- Joins and profiles -----------------------------------------------------------

WaterJoin findWaterJoin(Scene& scene, const River& self, glm::vec3 p, float slack)
{
    WaterJoin out;
    // A lake around p (its shoreline as a polygon: crossings of a ray along +x).
    scene.forEachActive<Lake>([&](Lake& lake) {
        Spline* s = out.body ? nullptr : lake.spline();
        if (!s || s->path()->empty()) return;
        const auto path = s->path();
        if (p.x < path->boundsMin().x || p.x > path->boundsMax().x || p.z < path->boundsMin().z || p.z > path->boundsMax().z) return;
        const auto& smp = path->samples();
        bool inside = false;
        for (size_t i = 0, j = smp.size() - 1; i < smp.size(); j = i++) {
            const glm::vec3 a = smp[i].position, b = smp[j].position;
            if ((a.z > p.z) != (b.z > p.z) && p.x < a.x + (p.z - a.z) / (b.z - a.z) * (b.x - a.x)) inside = !inside;
        }
        if (inside) {
            out.body = &lake;
            out.point = p;
        }
    });
    if (out.body) return out;
    // Else the nearest river centre line within its half width (+ slack).
    float best = std::numeric_limits<float>::infinity();
    scene.forEachActive<River>([&](River& river) {
        if (&river == &self) return;
        Spline* s = river.spline();
        if (!s || s->path()->empty()) return;
        const auto path = s->path();
        const float reach = 0.5f * std::max(river.width, 0.0f) * path->maxWidth() + slack;
        const SplinePath::Closest c = path->closest(p, reach, true);
        if (!std::isfinite(c.separation) || c.separation > 0.5f * river.width * c.width + slack || c.separation >= best) return;
        best = c.separation;
        out.body = &river;
        out.point = path->at(c.distance).position;
    });
    return out;
}

RiverProfileView riverProfileView(const TerrainData& td, uint64_t riverId, float deepCut)
{
    RiverProfileView v;
    const int index = td.riverIndex(riverId);
    if (index < 0) return v;
    const size_t i = size_t(index);
    const SplinePath& path = *td.riverPath(i);
    v.surface = td.riverProfile(i);
    v.step = td.riverProfileStep(i);
    const size_t n = v.surface.size();
    v.ground.resize(n);
    v.bed.resize(n);
    v.speed.resize(n);
    v.grade.resize(n);
    const int span = std::max(1, int(std::lround(5.0f / std::max(v.step, 0.01f))));
    for (size_t k = 0; k < n; ++k) {
        const float d = std::min(v.distance(k), path.length());
        const glm::vec3 c = path.at(d).position;
        v.ground[k] = td.groundBeforeWater({c.x, c.z});
        v.bed[k] = td.groundBeforeRoads({c.x, c.z});
        v.speed[k] = td.riverSpeed(i, d);
        const size_t a = size_t(std::max(0, int(k) - span)), b = std::min(n - 1, k + size_t(span));
        v.grade[k] = b > a ? std::max(v.surface[a] - v.surface[b], 0.0f) / (float(b - a) * v.step) : 0.0f;
    }
    // Locks: the height each asks for and the water there.
    const int lockCh = path.channelIndex("lock");
    for (size_t p = 0; lockCh >= 0 && p < path.pointCount(); ++p) {
        if (path.pointChannel(p, lockCh) < 0.5f) continue;
        RiverProfileView::Lock l;
        l.point = p;
        l.distance = path.pointDistance(p);
        l.wanted = path.at(l.distance).position.y;
        l.held = td.riverSurface(i, l.distance);
        v.locks.push_back(l);
    }
    // Deep cuts: runs where the ground stands deepCut or more above the water.
    for (size_t k = 0; k < n; ++k) {
        const float above = v.ground[k] - v.surface[k];
        if (above < deepCut) continue;
        if (v.cuts.empty() || v.cuts.back().to < v.distance(k) - v.step * 1.5f) v.cuts.push_back({v.distance(k), v.distance(k), 0.0f});
        v.cuts.back().to = v.distance(k);
        v.cuts.back().depth = std::max(v.cuts.back().depth, above);
    }
    return v;
}

// --- Reflection --------------------------------------------------------------------

namespace {

/// The WaterLook fields, shared by River and Lake.
template <class T> void lookFields(TypeBuilder<T>& t)
{
    t.field("deepColor", &T::deepColor).color();
    t.field("shallowColor", &T::shallowColor).color();
    t.field("absorption", &T::absorption).range(0.0f, 10.0f).speed(0.01f).tooltip("how quickly shallow turns to deep (per m)");
    t.field("shoreFoam", &T::shoreFoam).range(0.0f, 2.0f).speed(0.01f).tooltip("foam where the water meets the ground (0 = none; shows mostly where the water is fast)");
    t.field("rapidsFoam", &T::rapidsFoam).range(0.0f, 4.0f).speed(0.01f).tooltip("foam and rough water at rapids and joins");
    t.field("flowScale", &T::flowScale).range(0.25f, 64.0f).speed(0.05f).tooltip("size of the flowing ripples (m per repeat)");
    t.field("flowStrength", &T::flowStrength).range(0.0f, 4.0f).speed(0.01f).tooltip("how strong the flowing ripples are");
    t.field("rippleScale", &T::rippleScale).range(0.01f, 5.0f).speed(0.01f).tooltip("wind ripples: larger = smaller ripples");
    t.field("rippleStrength", &T::rippleStrength).range(0.0f, 1.0f).speed(0.005f).tooltip("wind ripples' strength");
    t.field("caustics", &T::caustics).range(0.0f, 3.0f).speed(0.01f).tooltip("bright lines of focused sunlight on the bed (0 = none)");
    t.field("causticScale", &T::causticScale).range(0.1f, 10.0f).speed(0.01f).tooltip("size of a caustic cell (m across)");
    t.field("causticDispersion", &T::causticDispersion).range(0.0f, 1.0f).speed(0.01f).tooltip("rainbow fringes on the caustic lines (0 = white)");
    t.field("refraction", &T::refraction).range(0.0f, 2.0f).speed(0.01f).tooltip("how much the bed seen through the water bends");
    t.field("waveHeight", &T::waveHeight).range(0.0f, 0.5f).speed(0.002f).tooltip("height of the wind's small waves near the camera (m; needs tessellation)");
    t.field("underwaterFog", &T::underwaterFog).range(0.0f, 4.0f).speed(0.01f).tooltip("under water: how thick the water looks from inside (x absorption)");
    t.field("godRays", &T::godRays).range(0.0f, 2.0f).speed(0.01f).tooltip("under water: shafts of sunlight (0 = none)");
}

/// The TerrainWaterPaint fields, shared by River and Lake.
template <class T> void paintFields(TypeBuilder<T>& t)
{
    t.field("biome", &T::biome).choices(biomeChoices).tooltip("a Terrain biome painted on the banks, out to biomeFalloff (empty = none)");
    t.field("biomeStrength", &T::biomeStrength).range(0.0f, 1.0f).speed(0.01f);
    t.field("biomeFalloff", &T::biomeFalloff).range(0.0f, 500.0f).speed(0.05f).tooltip("beyond the water line (m)");
    t.field("bedBiome", &T::bedBiome).choices(biomeChoices).tooltip("a Terrain biome painted under the water (empty = none)");
    t.field("bedBiomeStrength", &T::bedBiomeStrength).range(0.0f, 1.0f).speed(0.01f);
    t.field("bankSubBiome", &T::bankSubBiome).choices(subBiomeChoices).tooltip("a Terrain sub-biome laid along the shore (empty = none)");
    t.field("bankSubBiomeWidth", &T::bankSubBiomeWidth).range(0.0f, 500.0f).speed(0.05f).tooltip("either side of the water line (m)");
    t.field("clearFoliage", &T::clearFoliage).tooltip("no foliage in the water or within shoreMargin");
    t.field("clearGrass", &T::clearGrass).tooltip("no grass in the water (except inWater grass layers) or within shoreMargin");
    t.field("shoreMargin", &T::shoreMargin).range(-50.0f, 100.0f).speed(0.05f).tooltip("vegetation kept this far beyond the water line (m)");
}

} // namespace

void registerWaterBodyTypes(TypeRegistry& r)
{
    r.add<River>("River", [](TypeBuilder<River>& t) {
        t.category("World");
        t.field("width", &River::width).range(0.0f, 2000.0f).speed(0.05f).tooltip("wet width at the water line (m), x each point's width");
        t.field("depth", &River::depth).range(0.0f, 200.0f).speed(0.01f).tooltip("water depth at the centre (m), x each point's depth");
        t.field("bankFalloff", &River::bankFalloff).range(0.0f, 1000.0f).speed(0.05f)
            .tooltip("the banks blend back into the land over this, each side (m), x each point's bank");
        t.field("bankShape", &River::bankShape).range(0.1f, 16.0f).speed(0.01f).tooltip("cross-section: 1 = V, 2 = U, 4+ = flat bed, steep sides");
        t.field("edgeNoise", &River::edgeNoise).range(0.0f, 100.0f).speed(0.01f).tooltip("how far the shorelines wander (m), x each point's noise");
        t.field("edgeNoiseScale", &River::edgeNoiseScale).range(0.5f, 1000.0f).speed(0.1f).tooltip("metres along the river per wiggle");
        t.field("edgeSeed", &River::edgeSeed).tooltip("another value: another shoreline");
        t.field("freeboard", &River::freeboard).range(0.0f, 20.0f).speed(0.01f)
            .tooltip("banks at least this far above the water where the land beside is lower (m)");
        t.field("flowSpeed", &River::flowSpeed).range(0.0f, 30.0f).speed(0.01f).tooltip("surface speed (m/s), x each point's speed; 0 = from depth and slope");
        t.field("smoothing", &River::smoothing).range(0.0f, 5000.0f).speed(0.5f).tooltip("the water surface follows the ground smoothed over this (m)");
        t.field("surfaceOffset", &River::surfaceOffset).range(-100.0f, 100.0f).speed(0.01f).tooltip("raises / lowers the computed water surface (m)");
        // Joins (set by snapping an end in the editor; shown and cleared in its spline tools).
        auto ref = [&](const char* name, ObjectRef<> River::*member) {
            t.property(
                 name, FieldKind::String,
                 [member](const River& rv) { return Json((rv.*member).id() ? SceneSerializer::idToString((rv.*member).id()) : std::string()); },
                 [member](River& rv, const Json& j) {
                     if (j.is_string()) rv.*member = ObjectRef<>(SceneSerializer::idFromString(j.get<std::string>()));
                 })
                .hidden();
        };
        ref("joinsInto", &River::joinsInto);
        ref("branchesFrom", &River::branchesFrom);
        paintFields(t);
        lookFields(t);
    });
    r.add<Lake>("Lake", [](TypeBuilder<Lake>& t) {
        t.category("World");
        t.field("carve", &Lake::carve).tooltip("dig the bed; off: only fill what the terrain has below the level (the object's height)");
        t.field("depth", &Lake::depth).range(0.0f, 500.0f).speed(0.01f).tooltip("deepest water (m)");
        t.field("shelf", &Lake::shelf).range(0.1f, 2000.0f).speed(0.1f).tooltip("distance from the shore to full depth (m)");
        t.field("bedNoise", &Lake::bedNoise).range(0.0f, 100.0f).speed(0.01f).tooltip("bumps on the bed (m): shallows, islands (swamps)");
        t.field("bedNoiseScale", &Lake::bedNoiseScale).range(0.5f, 1000.0f).speed(0.1f).tooltip("size of the bumps (m)");
        t.field("bedSeed", &Lake::bedSeed);
        t.field("bankFalloff", &Lake::bankFalloff).range(0.0f, 1000.0f).speed(0.05f).tooltip("the banks blend into the land over this (m), x each point's bank");
        t.field("edgeNoise", &Lake::edgeNoise).range(0.0f, 100.0f).speed(0.01f).tooltip("how far the shoreline wanders (m), x each point's noise");
        t.field("edgeNoiseScale", &Lake::edgeNoiseScale).range(0.5f, 1000.0f).speed(0.1f).tooltip("metres of shore per wiggle");
        t.field("edgeSeed", &Lake::edgeSeed);
        t.field("freeboard", &Lake::freeboard).range(0.0f, 20.0f).speed(0.01f).tooltip("banks at least this far above the water (m)");
        paintFields(t);
        lookFields(t);
    });
}

} // namespace ve
