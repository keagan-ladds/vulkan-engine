#include "ve/world/WaterBody.hpp"

#include "ve/scene/Reflection.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/Transform.hpp"

#include <algorithm>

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

std::string fieldsState(const char* type, const void* object)
{
    const TypeInfo* t = TypeRegistry::get().find(type);
    return t ? SceneSerializer::serializeFields(*t, object).dump() : std::string();
}

} // namespace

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
                              std::max(bankFalloff, 0.01f) * maxChannel(*s, "bank") + 4.0f);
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
    const float out = std::max(edgeNoise, 0.0f) * maxChannel(*s, "noise") + std::max(bankFalloff, 0.01f) * maxChannel(*s, "bank");
    return grownBounds(s, out + 4.0f);
}

// --- Reflection --------------------------------------------------------------------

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
    });
}

} // namespace ve
