#include "vfx/Fire.hpp"
#include "vfx/Vfx.hpp"
#include <ve/scene/Reflection.hpp>
#include "vfx/Weather.hpp"
#include "vfx/Water.hpp"
#include "vfx/RiverWater.hpp"
#include "vfx/DayNight.hpp"

#include "vfx/Atmosphere.hpp"
#include "vfx/Bloom.hpp"
#include "vfx/Particles.hpp"
#include "vfx/VolumetricFog.hpp"
#include "vfx/Underwater.hpp"
#include "vfx/WaterSim.hpp"

#include <ve/render/Renderer.hpp>

namespace vfx {

namespace {
// A field of an emitter's `settings`.
template <class M>
ve::FieldRef setting(ve::TypeBuilder<ParticleEmitter>& t, const char* name, M ParticleSettings::*member)
{
    constexpr bool vector = std::is_same_v<M, glm::vec3> || std::is_same_v<M, glm::vec4>;
    const ve::FieldKind kind = std::is_same_v<M, bool>        ? ve::FieldKind::Bool
                               : std::is_same_v<M, uint32_t>  ? ve::FieldKind::Int
                               : std::is_same_v<M, glm::vec3> ? ve::FieldKind::Vec3
                               : std::is_same_v<M, glm::vec4> ? ve::FieldKind::Vec4
                                                              : ve::FieldKind::Float;
    return t.property(
        name, kind,
        [member](const ParticleEmitter& e) {
            if constexpr (vector) return ve::detail::vecToJson(e.settings.*member);
            else return ve::Json(e.settings.*member);
        },
        [member](ParticleEmitter& e, const ve::Json& j) {
            if constexpr (vector) e.settings.*member = ve::detail::vecFromJson(j, e.settings.*member);
            else if (ve::detail::jsonHolds<M>(j)) e.settings.*member = j.get<M>();
        });
}

// An enum of an emitter's `settings`: its number, or its name.
template <class E>
void choice(ve::TypeBuilder<ParticleEmitter>& t, const char* name, E ParticleSettings::*member, const std::vector<std::string>& names)
{
    t.property(
        name, ve::FieldKind::Enum, [member](const ParticleEmitter& e) { return ve::Json(int(e.settings.*member)); },
        [member, names](ParticleEmitter& e, const ve::Json& j) {
            if (j.is_number()) e.settings.*member = E(std::clamp(j.get<int>(), 0, int(names.size()) - 1));
            for (size_t i = 0; j.is_string() && i < names.size(); ++i)
                if (names[i] == j.get<std::string>()) e.settings.*member = E(int(i));
        }).enumNames(names);
}
} // namespace

void registerTypes()
{
    static bool done = false;
    if (done) return;
    done = true;
    registerGeneratedData(); // (a cook that registers the types also cooks the clouds' data)
    ve::TypeRegistry& r = ve::TypeRegistry::get();
    // Rivers and lakes are drawn with the effects' water shader.
    ve::WaterSurface::setMaterialFactory(&riverWaterMaterial);

    r.add<Fire>("Fire", [](ve::TypeBuilder<Fire>& t) {
        t.category("Effects");
        t.field("height", &Fire::height).range(0.01f, 20.0f).speed(0.01f);
        t.field("radius", &Fire::radius).range(0.01f, 10.0f).speed(0.01f);
        t.field("intensity", &Fire::intensity).range(0.0f, 100.0f).speed(0.05f);
        t.field("temperature", &Fire::temperature).range(0.3f, 2.0f).speed(0.01f);
        t.field("speed", &Fire::speed).range(0.0f, 5.0f).speed(0.01f);
        t.field("layers", &Fire::layers).range(1, 8);
        t.field("coals", &Fire::coals).range(0.0f, 4.0f).speed(0.01f);
        t.field("windInfluence", &Fire::windInfluence).range(0.0f, 4.0f).speed(0.01f);
        t.field("haze", &Fire::haze).range(0.0f, 4.0f).speed(0.01f);
    });
    r.add<ParticleEmitter>("ParticleEmitter", [](ve::TypeBuilder<ParticleEmitter>& t) {
        using S = ParticleSettings;
        t.category("Effects");
        t.field("emitting", &ParticleEmitter::emitting);
        setting(t, "rate", &S::rate).range(0.0f, 5000.0f).tooltip("particles per second");
        setting(t, "maxParticles", &S::maxParticles).range(1.0f, 32768.0f);
        setting(t, "prewarm", &S::prewarm).range(0.0f, 120.0f).tooltip("seconds it has been running when the scene starts");
        setting(t, "lifetimeMin", &S::lifetimeMin).range(0.01f, 120.0f);
        setting(t, "lifetimeMax", &S::lifetimeMax).range(0.01f, 120.0f);
        setting(t, "spawnBox", &S::spawnBox);
        setting(t, "spawnRadius", &S::spawnRadius).range(0.0f, 100.0f);
        setting(t, "velocity", &S::velocity);
        setting(t, "velocityRandom", &S::velocityRandom);
        setting(t, "gravity", &S::gravity);
        setting(t, "drag", &S::drag).range(0.0f, 20.0f);
        setting(t, "windInfluence", &S::windInfluence).range(0.0f, 2.0f);
        setting(t, "collide", &S::collide);
        setting(t, "collisionDistance", &S::collisionDistance).range(0.0f, 500.0f);
        setting(t, "sizeStart", &S::sizeStart).range(0.0f, 100.0f);
        setting(t, "sizeEnd", &S::sizeEnd).range(0.0f, 100.0f);
        setting(t, "sizeRandom", &S::sizeRandom).range(0.0f, 1.0f);
        setting(t, "colorStart", &S::colorStart).color();
        setting(t, "colorMid", &S::colorMid).color();
        setting(t, "colorEnd", &S::colorEnd).color();
        setting(t, "midPoint", &S::midPoint).range(0.0f, 1.0f);
        setting(t, "rotationSpeed", &S::rotationSpeed).range(0.0f, 20.0f);
        setting(t, "softness", &S::softness).range(0.0f, 10.0f);
        setting(t, "stretchWithVelocity", &S::stretchWithVelocity);
        setting(t, "stretch", &S::stretch).range(0.0f, 1.0f);
        choice(t, "sprite", &S::sprite, {"Soft", "Smoke"});
    });
    r.add<Weather>("Weather", [](ve::TypeBuilder<Weather>& t) {
        t.category("Environment");
        t.enumField("startWeather", &Weather::startWeather, {"Clear", "Hazy", "Overcast", "Rain", "Thunderstorm"});
        t.field("windDirection", &Weather::windDirection);
        t.field("coverageScale", &Weather::coverageScale).range(0.0f, 2.0f).speed(0.01f)
            .tooltip("multiplier on every preset's cloud coverage: this scene's own amount of cloud");
        t.field("storms", &Weather::storms).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("thunderstorm cells (cumulonimbus) in the sky in every weather, added to the preset's: 0.2 = a few towers on the horizon");
        t.field("rainSound", &Weather::rainSound);
        t.field("stormSound", &Weather::stormSound);
        t.field("windSound", &Weather::windSound);
        t.field("rainVolume", &Weather::rainVolume).range(0.0f, 2.0f).speed(0.01f);
        t.field("stormVolume", &Weather::stormVolume).range(0.0f, 2.0f).speed(0.01f);
        t.field("windVolume", &Weather::windVolume).range(0.0f, 2.0f).speed(0.01f);
        t.field("stormBackground", &Weather::stormBackground).range(0.0f, 1.0f).speed(0.01f);
        t.field("lightning", &Weather::lightning);
        t.field("lightningInterval", &Weather::lightningInterval).range(1.0f, 120.0f);
        t.field("lightningStrength", &Weather::lightningStrength).range(0.0f, 10.0f);
        t.onChanged([](Weather& w) { w.setWeather(w.startWeather, 1.0f); });
    });
    r.add<DayNightCycle>("DayNightCycle", [](ve::TypeBuilder<DayNightCycle>& t) {
        t.category("Environment");
        t.field("timeOfDay", &DayNightCycle::timeOfDay).range(0.0f, 24.0f);
        t.field("sunPathYaw", &DayNightCycle::sunPathYaw).range(-180.0f, 180.0f).speed(1.0f).tooltip("turns the path of the sun and moon round the scene (degrees): where the sun rises and sets");
        t.field("dayLengthMinutes", &DayNightCycle::dayLengthMinutes).range(0.1f, 600.0f);
        t.field("sunIntensity", &DayNightCycle::sunIntensity).range(0.0f, 20.0f);
        t.field("moonIntensity", &DayNightCycle::moonIntensity).range(0.0f, 2.0f).speed(0.005f);
        t.field("nightExposure", &DayNightCycle::nightExposure).range(0.5f, 5.0f).speed(0.01f);
        t.field("advanceInEditor", &DayNightCycle::advanceInEditor);
        t.field("timeKeys", &DayNightCycle::timeKeys).tooltip("T / G fast-forward / rewind time");
    });
    r.add<Water>("Water", [](ve::TypeBuilder<Water>& t) {
        t.category("Environment");
        t.field("size", &Water::size).range(1.0f, 100000.0f);
        t.field("deepColor", &Water::deepColor).color();
        t.field("shallowColor", &Water::shallowColor).color();
        t.field("absorption", &Water::absorption).range(0.0f, 10.0f).speed(0.01f);
        t.field("shoreFoam", &Water::shoreFoam).range(0.0f, 2.0f).speed(0.01f);
        t.field("rippleScale", &Water::rippleScale).range(0.01f, 5.0f).speed(0.01f);
        t.field("rippleStrength", &Water::rippleStrength).range(0.0f, 1.0f).speed(0.005f);
        t.field("underwaterFog", &Water::underwaterFog).range(0.0f, 4.0f).speed(0.01f).tooltip("under water: how thick the water looks from inside (x absorption)");
        t.field("caustics", &Water::caustics).range(0.0f, 3.0f).speed(0.01f).tooltip("under water: bright lines of focused sunlight (0 = none)");
        t.field("godRays", &Water::godRays).range(0.0f, 2.0f).speed(0.01f).tooltip("under water: shafts of sunlight (0 = none)");
        t.onChanged([](Water& w) { w.rebuild(); });
    });
}

Effects addDefaultEffects(ve::Renderer& renderer)
{
    registerTypes();
    ve::RenderGraph& g = renderer.graph();
    Effects fx;
    fx.atmosphere = &g.addPass<AtmospherePass>();
    fx.fog = &g.addPass<VolumetricFogPass>();
    fx.fire = &g.addPass<FirePass>();
    fx.particles = &g.addPass<ParticlePass>();
    fx.bloom = &g.addPass<BloomPass>();
    fx.waterSim = &g.addPass<WaterSimPass>();
    g.addPass<WaterRefractionPass>();
    fx.underwater = &g.addPass<UnderwaterPass>();
    renderer.setGlobalParam(SlotWind, glm::vec4(0.8f, 0.6f, 3.0f, 1.0f));
    renderer.setGlobalParam(SlotWeather, glm::vec4(0.0f, 0.0f, 0.4f, 1.0f));
    return fx;
}

} // namespace vfx
