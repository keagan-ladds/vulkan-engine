#include "Props.hpp"

#include "Player.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/audio/Audio.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/gameplay/Interaction.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>
#include <vfx/Atmosphere.hpp>
#include <vfx/Bloom.hpp>
#include <vfx/ColorGrading.hpp>
#include <vfx/ContactShadows.hpp>
#include <vfx/DepthOfField.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>
#include <vfx/ScreenSpaceGI.hpp>
#include <vfx/VolumetricFog.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <vector>

namespace savanna {

GameState& gameState()
{
    static GameState state;
    return state;
}

void notify(const std::string& text, float seconds)
{
    GameState& gs = gameState();
    gs.message = text;
    gs.messageTimer = seconds;
}

namespace {
// Live objects of one kind, by id (Campfire::all, Sunstone::remaining).
std::vector<ve::ObjectRef<Campfire>>& campfireIds()
{
    static std::vector<ve::ObjectRef<Campfire>> ids;
    return ids;
}
std::vector<ve::ObjectRef<Sunstone>>& sunstoneIds()
{
    static std::vector<ve::ObjectRef<Sunstone>> ids;
    return ids;
}
template <class T>
void forget(std::vector<ve::ObjectRef<T>>& refs, const T* object) { std::erase(refs, ve::ObjectRef<T>(object)); }
} // namespace

// -----------------------------------------------------------------------------
// Campfire
// -----------------------------------------------------------------------------

namespace {
// Weak: the objects using the material keep it alive, nothing outlives the renderer.
std::weak_ptr<ve::Material>& propMaterialSlot()
{
    static std::weak_ptr<ve::Material> material;
    return material;
}
} // namespace

void setPropMaterial(std::shared_ptr<ve::Material> material) { propMaterialSlot() = material; }

std::shared_ptr<ve::Material> propMaterial()
{
    if (auto m = propMaterialSlot().lock()) return m;
    auto mat = ve::Engine::get().renderer().createStandardMaterial();
    mat->setBaseColor(glm::vec4(1.0f)).setRoughness(0.85f).setVertexColorWeight(1.0f);
    propMaterialSlot() = mat;
    return mat;
}

// --- Reflection: these types can be created in the editor and stored in scene files.
VE_REGISTER_TYPE(Campfire, "Campfire")
{
    t.category("Savanna");
    t.field("baseIntensity", &Campfire::baseIntensity).range(0.0f, 100.0f).speed(0.2f);
}
VE_REGISTER_TYPE(Torch, "Torch")
{
    t.category("Savanna");
    t.field("intensity", &Torch::intensity).range(0.0f, 50.0f).speed(0.1f);
}
VE_REGISTER_TYPE(Sunstone, "Sunstone") { t.category("Savanna"); }
VE_REGISTER_TYPE(ReedScreen, "ReedScreen") { t.category("Savanna"); }
VE_REGISTER_TYPE(PlayerStart, "PlayerStart")
{
    t.category("Savanna");
    t.field("onGround", &PlayerStart::onGround).tooltip("stand on the terrain under the marker; off: at the marker's own height (a floor, a roof)");
}
VE_REGISTER_TYPE(SceneLook, "SceneLook")
{
    t.category("Savanna");
    t.field("gameProps", &SceneLook::gameProps).tooltip("the camp lantern and loose stones / sticks");
    t.field("hud", &SceneLook::hud);
    t.field("fogDensity", &SceneLook::fogDensity).range(0.0f, 0.1f).speed(0.0002f);
    t.field("fogHeightFalloff", &SceneLook::fogHeightFalloff).range(0.0f, 1.0f).speed(0.002f);
    t.field("fogBaseHeight", &SceneLook::fogBaseHeight);
    t.field("fogTint", &SceneLook::fogTint).color().tooltip("the haze's own colour, on top of the light it catches");
    t.field("fogDistance", &SceneLook::fogDistance).range(0.0f, 10000.0f).speed(20.0f).tooltip("how far the haze over the land still grows (m): several km for hills behind hills; 0 = 900 m");
    t.field("sunShafts", &SceneLook::sunShafts).range(0.0f, 4.0f).speed(0.01f);
    t.field("clouds", &SceneLook::clouds);
    t.field("cloudScale", &SceneLook::cloudScale).range(0.0f, 30000.0f);
    t.field("cloudDetail", &SceneLook::cloudDetail).range(-1.0f, 1.0f).speed(0.01f);
    t.field("cloudOffset", &SceneLook::cloudOffset).speed(50.0f).tooltip("moves the clouds (m): picks which ones the sky starts with");
    t.field("cloudWisps", &SceneLook::cloudWisps).range(0.0f, 1.0f).speed(0.01f).tooltip("frays the clouds' edges: 0 = crisp lumps, 1 = shreds that thin away");
    t.field("sunClearing", &SceneLook::sunClearing).range(0.0f, 30.0f).speed(0.05f).tooltip("keeps the clouds off the sun: degrees from the edge of its disc over which they draw back; 0 = clouds pass in front of it");
    t.field("haze", &SceneLook::haze).range(0.0f, 10.0f).speed(0.02f);
    t.field("multipleScattering", &SceneLook::multipleScattering).range(0.0f, 2.0f).speed(0.01f)
        .tooltip("light the air scatters more than once: 1 = a bright, milky sky, 0 = a deeper blue and less fill light from the sky");
    t.field("sunDiskSize", &SceneLook::sunDiskSize).range(0.1f, 20.0f).speed(0.05f).tooltip("the sun's disc in the sky, times its real size");
    t.field("sunDiskBrightness", &SceneLook::sunDiskBrightness).range(0.0f, 200.0f).speed(0.2f);
    t.field("bloom", &SceneLook::bloom).range(0.0f, 1.0f).speed(0.002f);
    t.field("grading", &SceneLook::grading);
    t.field("tonemapper", &SceneLook::tonemapper).range(0, 8).tooltip("0 ACES fitted, 1 ACES Hill, 2 AgX, 3 filmic, 4 Reinhard, 5 Khronos neutral, 6 none (to measure light: the frame is the scene-linear value, clipped at 1), 7 the view LUT, 8 Gran Turismo 7");
    t.field("viewLut", &SceneLook::viewLut).assets(".png").tooltip("a display transform as a table (tools/blender/view_lut.py), in place of the tonemapper");
    t.field("exposureEV", &SceneLook::exposureEV).range(-5.0f, 5.0f).speed(0.02f);
    t.field("contrast", &SceneLook::contrast).range(0.5f, 2.0f).speed(0.005f);
    t.field("saturation", &SceneLook::saturation).range(0.0f, 2.0f).speed(0.005f);
    t.field("vibrance", &SceneLook::vibrance).range(-1.0f, 1.0f).speed(0.005f);
    t.field("temperature", &SceneLook::temperature).range(-100.0f, 100.0f);
    t.field("depthOfField", &SceneLook::depthOfField);
    t.field("aperture", &SceneLook::aperture).range(0.0f, 16.0f).speed(0.02f);
    t.field("giIntensity", &SceneLook::giIntensity).range(0.0f, 4.0f).speed(0.01f);
    t.field("contactShadows", &SceneLook::contactShadows).range(0.0f, 1.0f).speed(0.01f)
        .tooltip("the sun's small shadows from the depth buffer (pebbles, grass, posts): 0 = none");
    t.field("ambient", &SceneLook::ambient).range(0.0f, 3.0f).speed(0.01f);
    t.field("groundBounce", &SceneLook::groundBounce).range(0.0f, 4.0f).speed(0.01f)
        .tooltip("sunlight the ground bounces into the fill light: 1 = physical with a sun light as bright as the sky's, 3.14 = the default");
    t.field("groundAlbedo", &SceneLook::groundAlbedo).color().tooltip("the colour of the scene's ground, for the fill light from below");
    t.field("sunTint", &SceneLook::sunTint).color().tooltip("multiplies the sun's colour on what it lights (not the sky's)");
}

std::function<void(ve::Renderer&)> SceneLook::remember(ve::Renderer& renderer)
{
    std::vector<std::function<void(ve::RenderGraph&)>> back;
    ve::RenderGraph& graph = renderer.graph();
    // One pass's members, copied now and written back later.
    const auto keep = [&]<class Pass, class... M>(std::type_identity<Pass>, M Pass::*... member) {
        if (const auto* pass = graph.findPass<Pass>())
            back.push_back([values = std::make_tuple((pass->*member)...), member...](ve::RenderGraph& g) {
                if (auto* p = g.findPass<Pass>())
                    std::apply([&](const M&... value) { ((p->*member = value), ...); }, values);
            });
    };
    using Fog = vfx::VolumetricFogPass;
    using Sky = vfx::AtmospherePass;
    using Grade = vfx::ColorGradingPass;
    using Dof = vfx::DepthOfFieldPass;
    keep(std::type_identity<Fog>{}, &Fog::density, &Fog::heightFalloff, &Fog::baseHeight, &Fog::surfaceDistance, &Fog::albedo, &Fog::sunShafts);
    keep(std::type_identity<Sky>{}, &Sky::haze, &Sky::multipleScattering, &Sky::clouds, &Sky::sunDiskSize, &Sky::sunDiskBrightness, &Sky::baseScale,
         &Sky::detailStrength, &Sky::cloudOffset, &Sky::cloudWisps, &Sky::sunClearing, &Sky::ambientScale, &Sky::groundBounce, &Sky::groundAlbedo, &Sky::sunTint);
    keep(std::type_identity<vfx::BloomPass>{}, &vfx::BloomPass::intensity);
    keep(std::type_identity<Grade>{}, &Grade::settings);
    keep(std::type_identity<Dof>{}, &Dof::aperture);
    keep(std::type_identity<vfx::ScreenSpaceGIPass>{}, &vfx::ScreenSpaceGIPass::intensity);
    keep(std::type_identity<vfx::ContactShadowsPass>{}, &vfx::ContactShadowsPass::strength);
    // (`enabled` is RenderPass's.)
    const auto* grade = graph.findPass<Grade>();
    const auto* dof = graph.findPass<Dof>();
    return [back = std::move(back), grading = grade && grade->enabled, focus = dof && dof->enabled](ve::Renderer& r) {
        for (const auto& f : back) f(r.graph());
        if (auto* p = r.graph().findPass<Grade>()) p->enabled = grading;
        if (auto* p = r.graph().findPass<Dof>()) p->enabled = focus;
    };
}

void SceneLook::apply(ve::Renderer& renderer) const
{
    ve::RenderGraph& g = renderer.graph();
    if (auto* fog = g.findPass<vfx::VolumetricFogPass>()) {
        fog->density = fogDensity;
        fog->heightFalloff = fogHeightFalloff;
        fog->baseHeight = fogBaseHeight;
        fog->surfaceDistance = fogDistance;
        fog->albedo = fogTint;
        fog->sunShafts = sunShafts;
    }
    if (auto* sky = g.findPass<vfx::AtmospherePass>()) {
        sky->haze = haze;
        sky->multipleScattering = multipleScattering;
        sky->clouds = clouds;
        sky->sunDiskSize = sunDiskSize;
        sky->sunDiskBrightness = sunDiskBrightness;
        if (cloudScale > 0.0f) sky->baseScale = cloudScale;
        if (cloudDetail >= 0.0f) sky->detailStrength = cloudDetail;
        sky->cloudOffset = cloudOffset;
        sky->cloudWisps = cloudWisps;
        sky->sunClearing = sunClearing;
        sky->ambientScale = ambient;
        sky->groundBounce = groundBounce;
        sky->groundAlbedo = groundAlbedo;
        sky->sunTint = sunTint;
    }
    if (auto* b = g.findPass<vfx::BloomPass>()) b->intensity = bloom;
    if (auto* grade = g.findPass<vfx::ColorGradingPass>()) {
        grade->enabled = grading;
        grade->settings.tonemapper = static_cast<vfx::ColorGradingSettings::Tonemapper>(std::clamp(tonemapper, 0, 8));
        grade->settings.viewLut = nullptr;
        if (!viewLut.empty()) {
            if (assets().exists(viewLut)) grade->settings.viewLut = assets().loadTexture(viewLut);
            else ve::log::warn("SceneLook: no view LUT '{}': using tonemapper {}", viewLut, tonemapper);
        }
        if (grade->settings.viewLut) grade->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::ViewLut;
        grade->settings.exposureEV = exposureEV;
        grade->settings.contrast = contrast;
        grade->settings.saturation = saturation;
        grade->settings.vibrance = vibrance;
        grade->settings.temperature = temperature;
    }
    if (auto* dof = g.findPass<vfx::DepthOfFieldPass>()) {
        dof->enabled = depthOfField;
        dof->aperture = aperture;
    }
    if (auto* gi = g.findPass<vfx::ScreenSpaceGIPass>()) gi->intensity = giIntensity;
    if (auto* contact = g.findPass<vfx::ContactShadowsPass>()) contact->strength = contactShadows;
}

const std::vector<ve::ObjectRef<Campfire>>& Campfire::all() { return campfireIds(); }

void Campfire::onDestroy() { forget(campfireIds(), this); }

void Campfire::start()
{
    tag = "fire";
    campfireIds().push_back(this); // standing in it hurts (Player)
    m_material = propMaterial();
    ve::Renderer& r = renderer();
    ve::Scene& s = scene();

    // Stone ring + crossed logs, built from primitives.
    ve::MeshData md;
    for (int i = 0; i < 10; ++i) {
        const float a = static_cast<float>(i) / 10.0f * glm::two_pi<float>();
        glm::mat4 t = glm::translate(glm::mat4(1.0f), glm::vec3(std::cos(a) * 0.9f, 0.1f, std::sin(a) * 0.9f));
        t = glm::scale(t, glm::vec3(0.28f, 0.2f, 0.24f));
        md.append(ve::primitives::icosphere(1.0f, 1), t, {0.38f, 0.36f, 0.33f, 1.0f});
    }
    for (int i = 0; i < 4; ++i) {
        const float a = static_cast<float>(i) / 4.0f * glm::pi<float>();
        glm::mat4 t = glm::translate(glm::mat4(1.0f), glm::vec3(std::cos(a) * 0.55f, 0.1f, std::sin(a) * 0.55f));
        t = glm::rotate(t, -a, glm::vec3(0, 1, 0));
        t = glm::rotate(t, glm::radians(70.0f), glm::vec3(0, 0, 1));
        md.append(ve::primitives::cylinder(0.08f, 0.07f, 1.0f, 6), t, {0.22f, 0.14f, 0.08f, 1.0f});
    }
    md.makeFlatShaded();
    addComponent<ve::MeshRenderer>(ve::Mesh::create(r, md, {}, "campfire"), m_material).isStatic = true; // never moves: batched

    // Light: the fire's glow, with cube-map shadows.
    auto& lightObj = s.spawn("FireLight");
    lightObj.setParent(this, false);
    lightObj.transform().setLocalPosition({0.0f, 0.9f, 0.0f});
    auto& light = lightObj.addComponent<ve::PointLight>();
    m_light = &light;
    light.color = {1.0f, 0.52f, 0.2f};
    light.range = 16.0f;
    light.castShadows = true;
    light.shadowBias = 0.004f;
    light.sourceRadius = 0.3f; // the flames (ray-traced shadows: soft away from the caster)

    // Flames (procedural, vfx::Fire) over a bed of glowing coals; smoke and sparks are particles.
    auto& flames = s.spawn("Flames");
    flames.setParent(this, false);
    flames.transform().setLocalPosition({0.0f, 0.1f, 0.0f});
    auto& fire = flames.addComponent<vfx::Fire>();
    m_fire = &fire;
    fire.height = 1.4f;
    fire.radius = 0.5f;
    fire.intensity = 4.0f;
    fire.layers = 4;
    fire.seed = 3;
    fire.haze = ve::env::number("SAVANNA_HAZE", fire.haze); // comparisons

    auto& smokeObj = s.spawn("Smoke");
    smokeObj.setParent(this, false);
    smokeObj.transform().setLocalPosition({0.0f, 1.2f, 0.0f});
    auto& smoke = smokeObj.addComponent<vfx::ParticleEmitter>().settings;
    smoke.rate = 6.0f;
    smoke.lifetimeMin = 4.0f;
    smoke.lifetimeMax = 7.0f;
    smoke.spawnRadius = 0.25f;
    smoke.velocity = {0.0f, 1.1f, 0.0f};
    smoke.velocityRandom = {0.2f, 0.2f, 0.2f};
    smoke.windInfluence = 0.6f;
    smoke.sizeStart = 0.4f;
    smoke.sizeEnd = 3.2f;
    smoke.colorStart = {0.25f, 0.23f, 0.22f, 0.0f};
    smoke.colorMid = {0.22f, 0.21f, 0.2f, 0.35f};
    smoke.colorEnd = {0.3f, 0.3f, 0.3f, 0.0f};
    smoke.midPoint = 0.15f;
    smoke.softness = 1.0f;
    if (const auto* particles = r.graph().findPass<vfx::ParticlePass>()) smoke.texture = particles->smokeSprite; // (a game without effects: plain quads)

    auto& sparkObj = s.spawn("Sparks");
    sparkObj.setParent(this, false);
    sparkObj.transform().setLocalPosition({0.0f, 0.4f, 0.0f});
    auto& sparks = sparkObj.addComponent<vfx::ParticleEmitter>().settings;
    sparks.rate = 10.0f;
    sparks.lifetimeMin = 0.8f;
    sparks.lifetimeMax = 1.8f;
    sparks.spawnRadius = 0.3f;
    sparks.velocity = {0.0f, 3.0f, 0.0f};
    sparks.velocityRandom = {0.8f, 1.2f, 0.8f};
    sparks.gravity = {0.0f, -0.6f, 0.0f};
    sparks.windInfluence = 0.3f;
    sparks.sizeStart = sparks.sizeEnd = 0.025f;
    sparks.colorStart = {12.0f, 5.0f, 1.0f, 1.0f};
    sparks.colorMid = {8.0f, 2.5f, 0.4f, 1.0f};
    sparks.colorEnd = {2.0f, 0.3f, 0.0f, 0.0f};
    sparks.blend = ve::BlendMode::Additive;
    sparks.stretchWithVelocity = true;
    sparks.stretch = 0.05f;

    // Crackling fire, positioned in 3D: louder as you approach, panned left/right.
    auto& audioSrc = addComponent<ve::AudioSource>(assets().loadAudio("audio/fire_loop.wav"));
    audioSrc.loop = true;
    audioSrc.playOnStart = true;
    audioSrc.volume = 0.15f;
    audioSrc.minDistance = 1.5f;
    audioSrc.maxDistance = 28.0f;
    audioSrc.occlusion = true; // muffled behind huts or terrain
}

void Campfire::update(float)
{
    ve::PointLight* light = m_light.get(scene());
    const vfx::Fire* fire = m_fire.get(scene());
    if (!light || !fire) return; // (made in start(); the editor may have deleted them)
    // The glow follows the flames: brightness and a small wobble (shadows dance).
    light->intensity = baseIntensity * fire->flicker();
    light->transform().setLocalPosition(glm::vec3(0.0f, 0.9f, 0.0f) + fire->lightJitter());
}

// -----------------------------------------------------------------------------
// Torch
// -----------------------------------------------------------------------------

void Torch::start()
{
    m_material = propMaterial();
    ve::MeshData md;
    md.append(ve::primitives::cylinder(0.05f, 0.04f, 1.9f, 6), glm::mat4(1.0f), {0.25f, 0.16f, 0.09f, 1.0f});
    md.append(ve::primitives::cylinder(0.09f, 0.11f, 0.25f, 6), glm::translate(glm::mat4(1.0f), {0, 1.85f, 0}),
              {0.12f, 0.09f, 0.07f, 1.0f});
    md.makeFlatShaded();
    addComponent<ve::MeshRenderer>(ve::Mesh::create(renderer(), md, {}, "torch"), m_material).isStatic = true;

    auto& flame = scene().spawn("TorchFlame");
    flame.setParent(this, false);
    flame.transform().setLocalPosition({0.0f, 1.97f, 0.0f});
    auto& fire = flame.addComponent<vfx::Fire>();
    m_fire = &fire;
    fire.height = 0.5f;
    fire.radius = 0.12f;
    fire.intensity = 3.5f;
    fire.layers = 3;
    fire.coals = 0.0f;
    fire.speed = 1.3f;
    fire.haze = 0.6f;
    fire.haze *= ve::env::number("SAVANNA_HAZE", 1.0f);
    // Each torch flickers differently, the same way every run (from where it stands).
    const glm::vec3 at = transform().position();
    fire.seed = uint32_t(int64_t(std::floor(at.x * 7.0f + at.z * 13.0f)) & 0x7fffffff) % 997u;
    auto& glow = scene().spawn("TorchLight");
    glow.setParent(&flame, false);
    glow.transform().setLocalPosition({0.0f, 0.2f, 0.0f});
    // A thin solid pole (static capsule standing on the ground).
    addComponent<ve::Rigidbody>(ve::Collider::capsule(0.95f, 0.07f).offset({0.0f, 1.0f, 0.0f}), ve::BodyType::Static);
    auto& light = glow.addComponent<ve::PointLight>();
    m_light = &light;
    light.color = {1.0f, 0.55f, 0.22f};
    light.range = 10.0f;
    light.castShadows = true;
    light.shadowBias = 0.006f;
    light.sourceRadius = 0.07f; // a torch head
}

void Torch::update(float)
{
    ve::PointLight* light = m_light.get(scene());
    const vfx::Fire* fire = m_fire.get(scene());
    if (!light || !fire) return; // (made in start(); the editor may have deleted them)
    light->intensity = intensity * fire->flicker();
    light->transform().setLocalPosition(glm::vec3(0.0f, 0.2f, 0.0f) + fire->lightJitter());
}

// -----------------------------------------------------------------------------
// Sunstone
// -----------------------------------------------------------------------------

int Sunstone::remaining(const ve::Scene& scene)
{
    // (The HUD asks every frame: a few ids, not a walk over every object.)
    int n = 0;
    for (const auto& stone : sunstoneIds()) n += stone.get(scene) ? 1 : 0;
    return n;
}

void Sunstone::onDestroy() { forget(sunstoneIds(), this); }

void Sunstone::start()
{
    // Shared by all stones (created once).
    static std::weak_ptr<ve::Mesh> sharedMesh;
    static std::weak_ptr<ve::Material> sharedMaterial;
    auto mesh = sharedMesh.lock();
    if (!mesh) {
        ve::MeshData data = ve::primitives::icosphere(0.22f, 0);
        data.makeFlatShaded();
        mesh = ve::Mesh::create(renderer(), data, {}, "sunstone");
        sharedMesh = mesh;
    }
    auto material = sharedMaterial.lock();
    if (!material) {
        auto m = renderer().createStandardMaterial();
        m->setBaseColor({1.0f, 0.6f, 0.25f, 1.0f}).setRoughness(0.3f).setEmissive({1.0f, 0.45f, 0.12f}, 6.0f);
        material = m;
        sharedMaterial = material;
    }
    m_sound = assets().loadAudio("audio/pickup.wav");
    sunstoneIds().push_back(this);

    m_base = transform().position();
    // No collider: the player's Interactor finds it in its view cone.
    auto& use = addComponent<ve::Interactable>();
    use.prompt = "Pick up sunstone";
    use.focusOffset = {0.0f, 0.6f, 0.0f};
    use.onUse = [this](ve::GameObject&) { collect(); };
    ve::GameObject& visual = scene().spawn("SunstoneVisual");
    m_visual = &visual;
    visual.setParent(this, false);
    visual.addComponent<ve::MeshRenderer>(mesh, material);
    auto& glow = visual.addComponent<ve::PointLight>();
    glow.color = {1.0f, 0.65f, 0.25f};
    glow.intensity = 2.5f;
    glow.range = 4.0f;
    m_t = m_base.x * 0.37f;
}

void Sunstone::update(float dt)
{
    m_t += dt;
    ve::GameObject* visual = m_visual.get(scene());
    if (!visual) return;
    visual->transform().setLocalPosition({0.0f, 0.6f + 0.15f * std::sin(m_t * 2.0f), 0.0f});
    visual->transform().setLocalRotation(glm::angleAxis(m_t * 1.2f, glm::normalize(glm::vec3(0.3f, 1.0f, 0.1f))));

}

void Sunstone::collect()
{
    if (isDestroyed()) return;
    GameState& gs = gameState();
    ++gs.collected;
    gs.inventory.add("sunstone", 1);
    gs.total = gs.collected + remaining(scene()) - 1; // this one is still in the scene until the frame ends
    notify("Sunstone collected! (" + std::to_string(gs.collected) + "/" + std::to_string(gs.total) + ")");
    if (m_sound) audio().playOneShot(*m_sound, 0.8f);
    destroy(); // deferred to the end of the frame; children (visual + light) go too
}

// -----------------------------------------------------------------------------
// ReedScreen
// -----------------------------------------------------------------------------

void ReedScreen::start()
{
    static std::weak_ptr<ve::Mesh> sharedMesh;
    static std::weak_ptr<ve::Material> sharedMaterial;
    auto mesh = sharedMesh.lock();
    if (!mesh) {
        mesh = ve::Mesh::create(renderer(), ve::primitives::quad(2.6f, 1.9f), {}, "reed screen");
        sharedMesh = mesh;
    }
    auto material = sharedMaterial.lock();
    if (!material) {
        auto m = renderer().createStandardMaterial(ve::StandardMaterial::Mode::Cutout);
        m->setAlbedoTexture(assets().loadTexture("textures/reed_screen.png"))
            .setUvScale({3.0f, 2.0f})
            .setAlphaCutoff(0.5f)
            .setRoughness(0.9f)
            .setVertexColorWeight(0.0f);
        material = m;
        sharedMaterial = material;
    }
    addComponent<ve::MeshRenderer>(mesh, material).isStatic = true;
    addComponent<ve::Rigidbody>(ve::Collider::box({1.3f, 0.95f, 0.03f}).offset({0.0f, 0.95f, 0.0f}), ve::BodyType::Static);
}

// --- Player start ----------------------------------------------------------------

glm::vec3 PlayerStart::feet(const ve::Terrain* terrain) const
{
    glm::vec3 p = transform().position();
    if (terrain) {
        const float ground = terrain->height(p.x, p.z);
        p.y = onGround ? ground : std::max(p.y, ground);
    }
    return p;
}

float PlayerStart::yaw() const
{
    return ve::math::yawOf(transform().forward());
}

EditorStart::EditorStart() : GameObject("EditorStart")
{
    runInEditor = true;
    hideInHierarchy = true;
}

void EditorStart::start()
{
    if (const auto* marker = scene().findFirst<PlayerStart>()) {
        m_feet = marker->feet(ve::Terrain::find(scene()));
        m_yaw = marker->yaw();
    }
}

void EditorStart::update(float)
{
    const ve::Editor* editor = engine().editor();
    if (!editor) return;
    if (editor->mode() == ve::Editor::Mode::Edit) {
        m_editing = true;
    } else if (m_editing && !engine().loading()) { // (a scene still opening: once it is in)
        m_editing = false;
        place(editor->mode() == ve::Editor::Mode::Play);
    }
}

void EditorStart::place(bool always)
{
    Player* player = localPlayer(scene());
    if (!player) return;
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    const glm::vec3 now = player->transform().position();
    const bool buried = terrain && now.y < terrain->height(now.x, now.z) - 1.0f;
    const auto* marker = scene().findFirst<PlayerStart>();
    if (!marker) {
        if (buried) player->startAt({now.x, terrain->height(now.x, now.z), now.z}, ve::math::yawOf(player->lookDirection()));
        return;
    }
    const glm::vec3 feet = marker->feet(terrain);
    const float yaw = marker->yaw();
    const bool moved = glm::distance(feet, m_feet) > 0.05f || std::abs(std::remainder(yaw - m_yaw, glm::two_pi<float>())) > 0.01f;
    if (!always && !moved && !buried) return;
    m_feet = feet;
    m_yaw = yaw;
    player->startAt(feet, yaw);
}

} // namespace savanna
