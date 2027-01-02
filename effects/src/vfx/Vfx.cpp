#include "vfx/Fire.hpp"
#include "vfx/Vfx.hpp"
#include <ve/scene/Reflection.hpp>
#include "vfx/Weather.hpp"
#include "vfx/Water.hpp"
#include "vfx/RiverWater.hpp"
#include "vfx/DayNight.hpp"

#include "vfx/Area.hpp"
#include "vfx/Atmosphere.hpp"
#include "vfx/Bloom.hpp"
#include "vfx/ColorGrading.hpp"
#include "vfx/ContactShadows.hpp"
#include "vfx/DepthOfField.hpp"
#include "vfx/EffectBudget.hpp"
#include "vfx/EffectLayers.hpp"
#include "vfx/EffectPlayer.hpp"
#include "vfx/EffectVolumes.hpp"
#include "vfx/Particles.hpp"
#include "vfx/SceneEnvironment.hpp"
#include "vfx/ScreenSpaceGI.hpp"
#include "vfx/ScreenSpaceReflections.hpp"
#include "vfx/VolumetricFog.hpp"
#include "vfx/Underwater.hpp"
#include "vfx/Wake.hpp"
#include "vfx/WaterSim.hpp"

#include <ve/app/GameProject.hpp>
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
ve::FieldRef choice(ve::TypeBuilder<ParticleEmitter>& t, const char* name, E ParticleSettings::*member, const std::vector<std::string>& names)
{
    return t.property(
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
    registerWake();
    registerArea();
    registerGeneratedData(); // (a cook that registers the types also cooks the clouds' data)
    ve::TypeRegistry& r = ve::TypeRegistry::get();
    // Rivers and lakes are drawn with the effects' water shader.
    ve::WaterSurface::setMaterialFactory(&riverWaterMaterial);

    r.add<Fire>("Fire", [](ve::TypeBuilder<Fire>& t) {
        t.category("Effects").about("Flames, glowing coals and the shimmer of heat. Add a light, smoke and sparks separately.");
        t.field("height", &Fire::height).range(0.01f, 20.0f).speed(0.01f).unit("m").tooltip("Height of the flames from base to tips.").header("Shape");
        t.field("radius", &Fire::radius).range(0.01f, 10.0f).speed(0.01f).unit("m").tooltip("Radius of the fire at its base.");
        t.field("layers", &Fire::layers).range(1, 8).label("Flame density").tooltip("How dense the flames are. More looks fuller and costs more.");
        t.field("intensity", &Fire::intensity).range(0.0f, 100.0f).speed(0.05f).label("Brightness")
            .tooltip("Brightness of the hottest part of the flames. The coals follow it.").header("Appearance");
        t.field("temperature", &Fire::temperature).range(0.3f, 2.0f).speed(0.01f).tooltip("Color of the fire. Below 1 is redder, above 1 is whiter.");
        t.field("coals", &Fire::coals).range(0.0f, 4.0f).speed(0.01f).label("Coal brightness")
            .tooltip("Brightness of the bed of embers. 0 is none, for torches and candles.");
        t.field("haze", &Fire::haze).range(0.0f, 4.0f).speed(0.01f).label("Heat shimmer")
            .tooltip("How much the hot air above the flames bends the view. 0 is none.");
        t.field("speed", &Fire::speed).range(0.0f, 5.0f).speed(0.01f).label("Animation speed")
            .tooltip("How fast the fire moves. 1 is normal, 0 stands still.").header("Movement");
        t.field("windInfluence", &Fire::windInfluence).range(0.0f, 4.0f).speed(0.01f).tooltip("How far the wind bends the flames. 0 ignores it.");
    });
    r.add<ParticleEmitter>("ParticleEmitter", [](ve::TypeBuilder<ParticleEmitter>& t) {
        using S = ParticleSettings;
        t.category("Effects").about("A single stream of particles from the object. For anything made of several parts, use an effect file.");
        t.field("emitting", &ParticleEmitter::emitting).label("Emit particles")
            .tooltip("Makes new particles. When turned off, the ones there are live on to their end.");
        setting(t, "rate", &S::rate).range(0.0f, 5000.0f).label("Spawn rate").unit("/s").tooltip("Particles made each second.");
        setting(t, "lifetimeMin", &S::lifetimeMin).range(0.01f, 120.0f).label("Shortest lifetime").unit("s")
            .tooltip("Each particle lives for a random time between the shortest and the longest.");
        setting(t, "lifetimeMax", &S::lifetimeMax).range(0.01f, 120.0f).label("Longest lifetime").unit("s")
            .tooltip("Each particle lives for a random time between the shortest and the longest.");
        setting(t, "spawnBox", &S::spawnBox).unit("m")
            .tooltip("Particles start anywhere in this box. Half its size from the middle to each side.").header("Shape");
        setting(t, "spawnRadius", &S::spawnRadius).range(0.0f, 100.0f).unit("m")
            .tooltip("Adds a random distance up to this to the place in the box. With no box it is a ball.");
        setting(t, "sizeStart", &S::sizeStart).range(0.0f, 100.0f).label("Start size").unit("m")
            .tooltip("Half the width of a particle at birth.").header("Appearance");
        setting(t, "sizeEnd", &S::sizeEnd).range(0.0f, 100.0f).label("End size").unit("m").tooltip("Half the width of a particle when it dies.");
        setting(t, "sizeRandom", &S::sizeRandom).range(0.0f, 1.0f).label("Size variation")
            .tooltip("How much the size differs between particles. 0 is all alike, 0.3 is up to 30% larger or smaller.");
        choice(t, "sprite", &S::sprite, {"Soft", "Smoke"}).label("Picture").tooltip("What each particle looks like: a soft circle or a puff of smoke.");
        setting(t, "softness", &S::softness).range(0.0f, 10.0f).unit("m").tooltip("Fades particles over this distance where they cut into surfaces.");
        setting(t, "stretchWithVelocity", &S::stretchWithVelocity).label("Stretch with motion")
            .tooltip("Draws particles as streaks along their flight, for rain and sparks.");
        setting(t, "stretch", &S::stretch).range(0.0f, 1.0f).label("Motion stretch").unit("s")
            .tooltip("Streaks are as long as the way flown in this time. Needs Stretch with motion.");
        setting(t, "colorStart", &S::colorStart).color().label("Start color")
            .tooltip("Color and opacity at birth. Values brighter than white glow.").header("Color");
        setting(t, "colorMid", &S::colorMid).color().label("Middle color").tooltip("Color and opacity at the middle point.");
        setting(t, "colorEnd", &S::colorEnd).color().label("End color").tooltip("Color and opacity at death. An opacity of 0 fades particles out.");
        setting(t, "midPoint", &S::midPoint).range(0.0f, 1.0f).label("Middle point").tooltip("When the middle color is reached. 0 is birth, 1 is death.");
        setting(t, "velocity", &S::velocity).label("Start velocity").unit("m/s")
            .tooltip("Speed along the world's axes at birth. Turning the object doesn't change it.").header("Movement");
        setting(t, "velocityRandom", &S::velocityRandom).label("Velocity variation").unit("m/s")
            .tooltip("Random speed added to or taken from the start velocity along each axis.");
        setting(t, "gravity", &S::gravity).unit("m/s²").tooltip("Constant pull along the world's axes. Earth's gravity is -9.81 along Y.");
        setting(t, "drag", &S::drag).range(0.0f, 20.0f).label("Air drag").unit("/s").tooltip("How quickly the air slows the particles. 0 is no drag.");
        setting(t, "windInfluence", &S::windInfluence).range(0.0f, 2.0f)
            .tooltip("How much the wind carries the particles. 0 ignores it, 1 is all of it. With air drag they are drawn into it bit by bit.");
        setting(t, "collide", &S::collide).label("Die on contact").tooltip("Particles disappear where they hit something, so rain stops at roofs.");
        setting(t, "rotationSpeed", &S::rotationSpeed).range(0.0f, 20.0f).label("Spin speed").radians().unit("°/s")
            .tooltip("Fastest turn a particle can get. Each turns at a random speed up to this, either way.");
        setting(t, "prewarm", &S::prewarm).range(0.0f, 120.0f).unit("s")
            .tooltip("Time it has already been running when the scene starts, so a chimney's smoke is there at once.").header("Advanced", true);
        setting(t, "maxParticles", &S::maxParticles).range(1.0f, 65536.0f).label("Particle limit")
            .tooltip("Most particles alive at once. No more are made at the limit. Changing it removes the ones there are.");
    });
    registerEffectLayers();
    registerEffectPlayer();
    r.add<SceneEnvironment>("SceneEnvironment", [](ve::TypeBuilder<SceneEnvironment>& t) {
        using E = SceneEnvironment;
        const char* weather = "A Weather object in the scene sets this instead.";
        t.category("Environment").about("The scene's own sky, clouds, fog and picture. One per scene: only the first counts.");
        t.field("skyBrightness", &E::skyBrightness).range(0.0f, 50.0f).speed(0.05f).tooltip("How bright the sky is.").header("Sky");
        t.field("haze", &E::haze).range(0.0f, 10.0f).speed(0.02f)
            .tooltip(std::string("Dust in the air. More gives a whiter horizon and a wider glow round the sun. ") + weather);
        t.field("sunTint", &E::sunTint).color()
            .tooltip("Color of the sunlight on clouds, fog and ground. With a day-night cycle it tints the sunlight on everything.");
        t.field("sunSize", &E::sunSize).range(0.1f, 20.0f).speed(0.05f).tooltip("Size of the sun's disc in the sky. 1 is its real size.");
        t.field("stars", &E::stars).range(0.0f, 10.0f).speed(0.02f).label("Star brightness").tooltip("Brightness of the stars at night. 0 is none.");
        t.field("ambient", &E::ambient).range(0.0f, 5.0f).speed(0.01f).label("Sky light")
            .tooltip("Multiplies the soft light the sky gives to everything, shadows included.").header("Ambient light");
        t.field("nightAmbient", &E::nightAmbient).color().label("Night light").tooltip("The least ambient light there is, so that nights are not black.");
        t.field("groundColor", &E::groundColor).color().tooltip("Average color of the land, for the light it throws back up.");
        t.field("clouds", &E::clouds).label("Show clouds").tooltip("Draws clouds. Off is a clear sky.").header("Clouds");
        t.field("cloudCover", &E::cloudCover).range(0.0f, 1.0f).speed(0.005f)
            .tooltip(std::string("How much of the sky is covered. 0 is clear, 1 is overcast. ") + weather);
        t.field("cloudDensity", &E::cloudDensity).range(0.0f, 5.0f).speed(0.01f).tooltip(std::string("How solid the clouds look. ") + weather);
        t.field("storms", &E::storms).range(0.0f, 1.0f).speed(0.005f).label("Storm clouds")
            .tooltip(std::string("Thunderstorm towers in the sky. 0 is none, 0.2 is a few on the horizon. ") + weather);
        t.field("cloudSize", &E::cloudSize).range(500.0f, 50000.0f).speed(20.0f).unit("m")
            .tooltip("Distance after which the cloud pattern repeats. Smaller gives more and smaller clouds.");
        t.field("cloudWisps", &E::cloudWisps).range(0.0f, 1.0f).speed(0.005f)
            .tooltip("How frayed the edges are. 0 is crisp lumps, 1 is shreds that thin away.");
        t.field("cloudWind", &E::cloudWind).alongGround().unit("m/s").tooltip("How fast the clouds drift along X and Z.");
        t.field("cloudBottom", &E::cloudBottom).range(100.0f, 10000.0f).speed(10.0f).unit("m")
            .tooltip("Lowest height of the cloud layer.").header("Cloud height");
        t.field("cloudTop", &E::cloudTop).range(200.0f, 15000.0f).speed(10.0f).unit("m")
            .tooltip("Highest height of the cloud layer. Kept at least 50 m above the bottom.");
        t.field("fog", &E::fog).label("Show fog").tooltip("Draws fog and haze over the land.").header("Fog");
        t.field("fogDensity", &E::fogDensity).range(0.0f, 1.0f).speed(0.0002f).unit("/m")
            .tooltip("0.004 is a clear day's haze, 0.02 is misty, 0.1 leaves a few dozen meters of sight. A Weather object multiplies it.");
        t.field("fogColor", &E::fogColor).color().tooltip("The fog's own color, on top of the light it catches.");
        t.field("fogHeight", &E::fogHeight).speed(0.1f).unit("m").tooltip("Height in the world where the fog is densest. It thins out above.");
        t.field("fogFalloff", &E::fogFalloff).range(0.0001f, 2.0f).speed(0.001f).label("Height falloff").unit("/m")
            .tooltip("How quickly the fog thins with height. Small is a deep layer, large is a sheet on the ground.");
        t.field("fogDistance", &E::fogDistance).range(0.0f, 20000.0f).speed(20.0f).label("Haze distance").unit("m")
            .tooltip("How far away the haze over the land still grows. Use several kilometers for hills behind hills. 0 uses 900 m.");
        t.field("fogPatchiness", &E::fogPatchiness).range(0.0f, 1.0f).speed(0.005f).label("Patchiness")
            .tooltip("0 is even fog, 1 is drifting patches.").header("Fog patches");
        t.field("fogWind", &E::fogWind).alongGround().label("Drift speed").unit("m/s").tooltip("How fast the patches drift along X and Z.");
        t.field("fogAmbient", &E::fogAmbient).range(0.0f, 5.0f).speed(0.01f).label("Sky light in fog")
            .tooltip("How much of the sky's light the fog catches. Higher is brighter fog.").header("Fog lighting");
        t.field("sunShafts", &E::sunShafts).range(0.0f, 5.0f).speed(0.01f)
            .tooltip("How much of the sun's light the fog catches, seen as shafts between trees. 0 is none.");
        t.field("lampGlow", &E::lampGlow).range(0.0f, 10.0f).speed(0.02f).tooltip("Strength of the glow around lamps in the fog. 0 is none.");
        t.field("exposure", &E::exposure).range(-8.0f, 8.0f).speed(0.02f).unit("stops")
            .tooltip("Makes the picture brighter or darker. Each stop doubles or halves it, 0 leaves it as it is.").header("Picture");
        t.field("contrast", &E::contrast).range(0.5f, 2.0f).speed(0.005f).tooltip("Difference between dark and bright. 1 leaves it as it is.");
        t.field("saturation", &E::saturation).range(0.0f, 2.0f).speed(0.005f).tooltip("Strength of the colors. 0 is gray, 1 leaves them as they are.");
        t.field("tint", &E::tint).color().tooltip("Multiplies the colors of the whole picture. White leaves them as they are.");
        t.field("temperature", &E::temperature).range(-100.0f, 100.0f).speed(0.5f).label("Color temperature")
            .tooltip("Below 0 is cooler, above 0 is warmer. Needs the project's \"Color grading\" pass.");
        t.enumField("tonemapper", &E::tonemapper, {"ACES fitted", "ACES Hill", "AgX", "Filmic", "Reinhard", "Khronos neutral", "None", "View LUT", "Gran Turismo 7"})
            .label("Tone mapping").tooltip("How bright colors are fitted to the display. Needs the project's \"Color grading\" pass.");
        t.field("vignette", &E::vignette).range(0.0f, 1.0f).speed(0.005f).tooltip("Darkens the corners of the picture. 0 is none.");
        t.field("bloom", &E::bloom).range(0.0f, 1.0f).speed(0.002f).label("Bloom strength")
            .tooltip("Strength of the glow around bright things. 0 is none.").header("Bloom");
        t.field("bloomThreshold", &E::bloomThreshold).range(0.0f, 20.0f).speed(0.02f)
            .tooltip("How bright something must be before it glows. Lower makes more things glow.");
    });
    r.add<Weather>("Weather", [](ve::TypeBuilder<Weather>& t) {
        t.category("Environment").about("Blends between kinds of weather: clouds, fog, wind, rain, lightning and their sounds.");
        t.enumField("startWeather", &Weather::startWeather, {"Clear", "Hazy", "Overcast", "Rain", "Thunderstorm"})
            .tooltip("The weather when the scene starts. The editor shows it too.");
        t.field("windDirection", &Weather::windDirection).alongGround()
            .tooltip("Where the wind blows to, along X and Z. Only the direction counts: the weather sets the speed.");
        t.field("coverageScale", &Weather::coverageScale).range(0.0f, 2.0f).speed(0.01f).label("Cloud amount")
            .tooltip("Multiplies the cloud cover of every weather. 0.5 is half as many clouds, 1 is as the weather has it.");
        t.field("storms", &Weather::storms).range(0.0f, 1.0f).speed(0.01f).label("Storm clouds")
            .tooltip("Thunderstorm towers added to the sky in every weather. 0 adds none, 0.2 is a few on the horizon.");
        t.field("lightning", &Weather::lightning).label("Lightning flashes")
            .tooltip("Lights up the picture with random flashes during thunderstorms.").header("Lightning");
        t.field("lightningInterval", &Weather::lightningInterval).range(1.0f, 120.0f).label("Flash interval").unit("s")
            .tooltip("Average time between flashes in a full thunderstorm.");
        t.field("lightningStrength", &Weather::lightningStrength).range(0.0f, 10.0f).label("Flash brightness")
            .tooltip("How much a flash brightens the picture. 0 is not at all.");
        t.field("rainSound", &Weather::rainSound).tooltip("A loop of steady rain. Without a storm sound it plays in thunderstorms too.").header("Sound");
        t.field("rainVolume", &Weather::rainVolume).range(0.0f, 2.0f).speed(0.01f).tooltip("Volume of the rain sound in full rain.");
        t.field("stormSound", &Weather::stormSound).tooltip("A loop of heavy rain and thunder, for thunderstorms.");
        t.field("stormVolume", &Weather::stormVolume).range(0.0f, 2.0f).speed(0.01f).tooltip("Volume of the storm sound in a full thunderstorm.");
        t.field("stormBackground", &Weather::stormBackground).range(0.0f, 1.0f).speed(0.01f).label("Distant storm volume")
            .tooltip("The storm sound never gets quieter than this, in any weather. 0 is silent outside storms.");
        t.field("windSound", &Weather::windSound).tooltip("A loop of wind. It gets louder as the wind gets stronger.");
        t.field("windVolume", &Weather::windVolume).range(0.0f, 2.0f).speed(0.01f)
            .tooltip("Volume of the wind sound in the wind of rainy weather. Stronger wind is louder.");
        t.onChanged([](Weather& w) { w.setWeather(w.startWeather, 1.0f); });
    });
    r.add<DayNightCycle>("DayNightCycle", [](ve::TypeBuilder<DayNightCycle>& t) {
        t.category("Environment").title("Day-night cycle").about("Moves the sun and moon across the sky and lights the scene to match the time of day.");
        t.field("timeOfDay", &DayNightCycle::timeOfDay).range(0.0f, 24.0f).unit("h")
            .tooltip("The time when the scene starts. 6 is sunrise, 12 is noon, 18 is sunset.");
        t.field("dayLengthMinutes", &DayNightCycle::dayLengthMinutes).range(0.1f, 600.0f).label("Day length").unit("min")
            .tooltip("Real time that a full day and night take.");
        t.field("sunPathYaw", &DayNightCycle::sunPathYaw).range(-180.0f, 180.0f).speed(1.0f).label("Sun path rotation").unit("°")
            .tooltip("Turns the path of the sun and moon round the scene. At 0 the sun rises along +X and sets along -X.");
        t.field("sunIntensity", &DayNightCycle::sunIntensity).range(0.0f, 20.0f).label("Sun brightness")
            .tooltip("Brightness of the sunlight at noon. It dims towards the horizon and in bad weather.").header("Light");
        t.field("moonIntensity", &DayNightCycle::moonIntensity).range(0.0f, 2.0f).speed(0.005f).label("Moon brightness")
            .tooltip("Brightness of the moonlight. It dims in bad weather.");
        t.field("nightExposure", &DayNightCycle::nightExposure).range(0.5f, 5.0f).speed(0.01f)
            .tooltip("Brightens the picture at night, as eyes get used to the dark. 1 leaves nights as dark as they are.");
        t.field("advanceInEditor", &DayNightCycle::advanceInEditor).label("Run in editor")
            .tooltip("Time also passes in the editor while the game isn't playing.").header("Advanced", true);
        t.field("timeKeys", &DayNightCycle::timeKeys).label("Use time keys")
            .tooltip("In the game, hold T to run time forward and G to run it back. For testing.");
    });
    r.add<Water>("Water", [](ve::TypeBuilder<Water>& t) {
        t.category("Environment").about("A flat sheet of water at the object's height: a pond, a lake, the sea.");
        t.field("size", &Water::size).alongGround().range(1.0f, 100000.0f).unit("m").tooltip("Size along X and Z, with the object in the middle.");
        t.field("shallowColor", &Water::shallowColor).color().tooltip("Color of shallow water near the shore.").header("Appearance");
        t.field("deepColor", &Water::deepColor).color().tooltip("Color of deep water.");
        t.field("absorption", &Water::absorption).range(0.0f, 10.0f).speed(0.01f).unit("/m")
            .tooltip("How quickly the color goes from shallow to deep. Higher is murkier water.");
        t.field("shoreFoam", &Water::shoreFoam).range(0.0f, 2.0f).speed(0.01f).tooltip("Foam where the water is very shallow. 0 is none.");
        t.field("rippleScale", &Water::rippleScale).range(0.01f, 5.0f).speed(0.01f).label("Ripple density")
            .tooltip("How close together the ripples are. Higher makes smaller ripples.").header("Ripples");
        t.field("rippleStrength", &Water::rippleStrength).range(0.0f, 1.0f).speed(0.005f)
            .tooltip("How rough the surface looks. 0 is smooth. Rain makes it rougher.");
        t.field("underwaterFog", &Water::underwaterFog).range(0.0f, 4.0f).speed(0.01f).label("Murkiness")
            .tooltip("How thick the water looks from inside. Multiplies Absorption: 0.5 lets you see twice as far, 0 is clear.").header("Under water");
        t.field("caustics", &Water::caustics).range(0.0f, 3.0f).speed(0.01f).tooltip("Bright lines of focused sunlight on things in the water. 0 is none.");
        t.field("godRays", &Water::godRays).range(0.0f, 2.0f).speed(0.01f).label("Sun shafts")
            .tooltip("Shafts of sunlight seen from inside the water. 0 is none.");
        t.onChanged([](Water& w) { w.rebuild(); });
    });
}

const std::vector<ProjectPass>& projectPasses()
{
    static const std::vector<ProjectPass> all = {
        {"Volumetric fog", "Fog and haze with sun shafts. How much is up to each scene.", true},
        {"Bloom", "Glow around bright things.", true},
        {"Effect particles", "Sparks, smoke, rain, flames: the particles of every EffectPlayer, ParticleEmitter and Fire.", true},
        {"Effect volumes", "Simulated smoke and fire of effect files.", true},
        {"Fire", "Glowing coals and the shimmer of heat: every Fire.", true},
        {"Water simulation", "Ripples and foam on rivers and lakes.", true},
        {"Underwater", "The view from inside the water.", true},
        {"Contact shadows", "The sun's small shadows where things touch the ground.", false},
        {"Screen-space GI", "Light bounced between surfaces, and darker corners. Traces rays on GPUs that can.", false},
        {"Screen-space reflections", "Reflections on smooth surfaces. Traces rays on GPUs that can.", false},
        {"Depth of field", "Blurs what is out of focus. Focuses on the middle of the screen unless code says otherwise.", false},
        {"Color grading", "How bright colors are fitted to the display, and the color temperature.", false},
    };
    return all;
}

void addProjectEffects(ve::Renderer& renderer, const ve::GameProject& project)
{
    ve::RenderGraph& g = renderer.graph();
    if (!project.effects) {
        registerTypes(); // (scenes may hold their objects either way)
        return;
    }
    if (!g.findPass<AtmospherePass>()) addDefaultEffects(renderer);
    for (const auto& [name, on] : project.passes) {
        ve::RenderPass* pass = g.findPass(name);
        if (!pass && on) {
            if (name == "Contact shadows") pass = &g.addPass<ContactShadowsPass>();
            else if (name == "Screen-space GI") pass = &g.addPass<ScreenSpaceGIPass>();
            else if (name == "Screen-space reflections") pass = &g.addPass<ScreenSpaceReflectionsPass>();
            else if (name == "Depth of field") pass = &g.addPass<DepthOfFieldPass>();
            else if (name == "Color grading") pass = &g.addPass<ColorGradingPass>();
        }
        if (pass) pass->enabled = on;
    }
}

Effects addDefaultEffects(ve::Renderer& renderer)
{
    registerTypes();
    ve::RenderGraph& g = renderer.graph();
    Effects fx;
    fx.atmosphere = &g.addPass<AtmospherePass>();
    fx.fog = &g.addPass<VolumetricFogPass>();
    fx.fire = &g.addPass<FirePass>();
    fx.budget = &g.addPass<EffectBudgetPass>();
    fx.sprites = &g.addPass<EffectSpritePass>();
    fx.volumes = &g.addPass<EffectVolumePass>();
    fx.bloom = &g.addPass<BloomPass>();
    fx.waterSim = &g.addPass<WaterSimPass>();
    g.addPass<WakePass>();
    g.addPass<GroundLookPass>();
    g.addPass<WaterRefractionPass>();
    fx.underwater = &g.addPass<UnderwaterPass>();
    listenForEffects();
    renderer.setGlobalParam(SlotWind, glm::vec4(0.8f, 0.6f, 3.0f, 1.0f));
    renderer.setGlobalParam(SlotWeather, glm::vec4(0.0f, 0.0f, 0.4f, 1.0f));
    return fx;
}

} // namespace vfx
