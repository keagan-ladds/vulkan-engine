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
    t.field("deepColor", &T::deepColor).color().header("Appearance").tooltip("Color of deep water.");
    t.field("shallowColor", &T::shallowColor).color().tooltip("Color of shallow water near the shore.");
    t.field("absorption", &T::absorption).range(0.0f, 10.0f).speed(0.01f).label("Murkiness").unit("/m")
        .tooltip("How quickly the color turns from shallow to deep. Higher looks murkier.");
    t.field("refraction", &T::refraction).range(0.0f, 2.0f).speed(0.01f).tooltip("How much the bed bends when seen through the ripples. 0 turns it off.");
    t.field("underwaterFog", &T::underwaterFog).range(0.0f, 4.0f).speed(0.01f).label("Underwater murkiness").unit("×")
        .tooltip("How thick the water looks from inside, compared with above. 0.5 lets you see twice as far, 0 is clear.");
    t.field("rippleStrength", &T::rippleStrength).range(0.0f, 1.0f).speed(0.005f).header("Ripples and waves").label("Wind ripple strength")
        .tooltip("How strong the ripples made by the wind are. 0 is smooth.");
    t.field("rippleScale", &T::rippleScale).range(0.01f, 5.0f).speed(0.01f).label("Wind ripple density").tooltip("Higher makes the wind's ripples smaller and closer together.");
    t.field("flowStrength", &T::flowStrength).range(0.0f, 4.0f).speed(0.01f).label("Flow ripple strength")
        .tooltip("How strong the ripples that move with the current are. 0 is smooth.");
    t.field("flowScale", &T::flowScale).range(0.25f, 64.0f).speed(0.05f).label("Flow ripple size").unit("m")
        .tooltip("Size of one repeat of the ripples that move with the current.");
    t.field("waveHeight", &T::waveHeight).range(0.0f, 0.5f).speed(0.002f).unit("m")
        .tooltip("Height of the wind's small waves near the camera, from trough to crest. Needs water tessellation.");
    t.field("shoreFoam", &T::shoreFoam).range(0.0f, 2.0f).speed(0.01f).header("Foam")
        .tooltip("Foam where the water meets the ground. It shows mostly in fast water. 0 turns it off.");
    t.field("rapidsFoam", &T::rapidsFoam).range(0.0f, 4.0f).speed(0.01f).tooltip("Foam and rough water at rapids and where rivers join. 0 turns it off.");
    t.field("caustics", &T::caustics).range(0.0f, 3.0f).speed(0.01f).header("Sunlight")
        .tooltip("Brightness of the net of light that the waves throw on the bed. 0 turns it off.");
    t.field("causticScale", &T::causticScale).range(0.1f, 10.0f).speed(0.01f).label("Caustic size").unit("m").tooltip("Size of one cell of the net of light.");
    t.field("causticDispersion", &T::causticDispersion).range(0.0f, 1.0f).speed(0.01f).label("Caustic color fringes")
        .tooltip("Rainbow edges on the lines of light. 0 keeps them white.");
    t.field("godRays", &T::godRays).range(0.0f, 2.0f).speed(0.01f).tooltip("Strength of the shafts of sunlight seen under water. 0 turns them off.");
}

/// The TerrainWaterPaint fields, shared by River and Lake.
template <class T> void paintFields(TypeBuilder<T>& t)
{
    t.field("biome", &T::biome).choices(biomeChoices).header("Ground").label("Bank biome").tooltip("Terrain biome painted on the banks. Empty paints none.");
    t.field("biomeStrength", &T::biomeStrength).template usableIf<T>([](const T& x) { return !x.biome.empty(); }).range(0.0f, 1.0f).speed(0.01f).label("Bank biome strength")
        .tooltip("How much of the bank biome is painted, from 0 to 1.");
    t.field("biomeFalloff", &T::biomeFalloff).template usableIf<T>([](const T& x) { return !x.biome.empty(); }).range(0.0f, 500.0f).speed(0.05f).label("Bank biome width").unit("m")
        .tooltip("How far beyond the water line the bank biome reaches. It fades out over the outer half.");
    t.field("bedBiome", &T::bedBiome).choices(biomeChoices).tooltip("Terrain biome painted under the water. Empty paints none.");
    t.field("bedBiomeStrength", &T::bedBiomeStrength).template usableIf<T>([](const T& x) { return !x.bedBiome.empty(); }).range(0.0f, 1.0f).speed(0.01f).tooltip("How much of the bed biome is painted, from 0 to 1.");
    t.field("bankSubBiome", &T::bankSubBiome).choices(subBiomeChoices).label("Shore sub-biome")
        .tooltip("Sub-biome painted along the shore, such as a reed bed. Empty paints none.");
    t.field("bankSubBiomeWidth", &T::bankSubBiomeWidth).template usableIf<T>([](const T& x) { return !x.bankSubBiome.empty(); }).range(0.0f, 500.0f).speed(0.05f).label("Shore sub-biome width").unit("m")
        .tooltip("How far the shore sub-biome reaches to either side of the water line.");
    t.field("clearFoliage", &T::clearFoliage).header("Vegetation").tooltip("Keeps foliage out of the water and the shore margin.");
    t.field("clearGrass", &T::clearGrass).tooltip("Keeps grass out of the water and the shore margin, except grass that is set to grow in water.");
    t.field("shoreMargin", &T::shoreMargin).range(-50.0f, 100.0f).speed(0.05f).unit("m")
        .tooltip("How far beyond the water line plants are kept away. Below 0 lets them into the shallows.");
}

} // namespace

void registerWaterBodyTypes(TypeRegistry& r)
{
    r.add<River>("River", [](TypeBuilder<River>& t) {
        t.category("World");
        t.about("A river along a spline, from source to mouth. It carves its channel into the terrain and flows downhill.");
        t.field("width", &River::width).range(0.0f, 2000.0f).speed(0.05f).unit("m").tooltip("Width at the water line, multiplied by the width of each spline point.");
        t.field("depth", &River::depth).range(0.0f, 200.0f).speed(0.01f).unit("m")
            .tooltip("Depth in the middle of the river, multiplied by the depth of each spline point.");
        t.field("flowSpeed", &River::flowSpeed).range(0.0f, 30.0f).speed(0.01f).unit("m/s")
            .tooltip("Speed of the surface, multiplied by the speed of each spline point. 0 works it out from the depth and slope.");
        t.field("surfaceOffset", &River::surfaceOffset).range(-100.0f, 100.0f).speed(0.01f).label("Water level offset").unit("m")
            .tooltip("Raises or lowers the water level that is worked out from the ground.");
        t.field("bankFalloff", &River::bankFalloff).range(0.0f, 1000.0f).speed(0.05f).header("Banks").unit("m")
            .tooltip("Distance on each side over which the banks blend into the land, multiplied by the bank value of each spline point.");
        t.field("bankShape", &River::bankShape).range(0.1f, 16.0f).speed(0.01f).label("Channel shape")
            .tooltip("Cross-section of the river: 1 is a V, 2 is a U, 4 or more is a flat bed with steep sides.");
        t.field("freeboard", &River::freeboard).range(0.0f, 20.0f).speed(0.01f).label("Minimum bank height").unit("m")
            .tooltip("Banks are raised at least this far above the water where the land beside it is lower.");
        t.field("edgeNoise", &River::edgeNoise).range(0.0f, 100.0f).speed(0.01f).label("Shoreline roughness").unit("m")
            .tooltip("How far the shoreline wanders in and out, multiplied by the noise of each spline point. 0 is smooth.");
        t.field("edgeNoiseScale", &River::edgeNoiseScale).range(0.5f, 1000.0f).speed(0.1f).label("Shoreline wiggle length").unit("m")
            .tooltip("Length of river for each wiggle of the shoreline.");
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
        lookFields(t);
        paintFields(t);
        t.field("smoothing", &River::smoothing).range(0.0f, 5000.0f).speed(0.5f).header("Advanced", true).label("Level smoothing").unit("m")
            .tooltip("Length over which bumps in the ground are evened out for the water level.");
        t.field("edgeSeed", &River::edgeSeed).label("Shoreline seed").tooltip("Change this for a different shoreline.");
    });
    r.add<Lake>("Lake", [](TypeBuilder<Lake>& t) {
        t.category("World");
        t.about("A lake, pond or swamp. Its closed spline is the shoreline and the object's height is the water level.");
        t.field("carve", &Lake::carve).label("Dig bed")
            .tooltip("Digs the bed into the terrain. Off: only fills what the terrain already has below the water level.");
        t.field("depth", &Lake::depth).range(0.0f, 500.0f).speed(0.01f).unit("m").tooltip("Depth of the deepest water.");
        t.field("shelf", &Lake::shelf).range(0.1f, 2000.0f).speed(0.1f).label("Shelf width").unit("m")
            .tooltip("Distance from the shore to full depth. Higher makes gentler slopes.");
        t.field("bedNoise", &Lake::bedNoise).range(0.0f, 100.0f).speed(0.01f).label("Bed roughness").unit("m")
            .tooltip("Height of bumps on the bed. High values make shallows and islands, as in a swamp. 0 is smooth.");
        t.field("bedNoiseScale", &Lake::bedNoiseScale).range(0.5f, 1000.0f).speed(0.1f).label("Bed bump size").unit("m")
            .tooltip("Size of the bumps on the bed.");
        t.field("bankFalloff", &Lake::bankFalloff).range(0.0f, 1000.0f).speed(0.05f).header("Banks").unit("m")
            .tooltip("Distance over which the banks blend into the land, multiplied by the bank value of each spline point.");
        t.field("freeboard", &Lake::freeboard).range(0.0f, 20.0f).speed(0.01f).label("Minimum bank height").unit("m")
            .tooltip("Banks are raised at least this far above the water.");
        t.field("edgeNoise", &Lake::edgeNoise).range(0.0f, 100.0f).speed(0.01f).label("Shoreline roughness").unit("m")
            .tooltip("How far the shoreline wanders in and out, multiplied by the noise of each spline point. 0 is smooth.");
        t.field("edgeNoiseScale", &Lake::edgeNoiseScale).range(0.5f, 1000.0f).speed(0.1f).label("Shoreline wiggle length").unit("m")
            .tooltip("Length of shore for each wiggle.");
        lookFields(t);
        paintFields(t);
        t.field("bedSeed", &Lake::bedSeed).header("Advanced", true).tooltip("Change this for different bumps in the bed.");
        t.field("edgeSeed", &Lake::edgeSeed).label("Shoreline seed").tooltip("Change this for a different shoreline.");
    });
}

} // namespace ve
