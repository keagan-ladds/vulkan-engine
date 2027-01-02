#include "EffectStage.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Input.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/DayNight.hpp>
#include <vfx/SceneEnvironment.hpp>
#include <vfx/Water.hpp>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace veditor {

namespace {

constexpr float kSide = 80.0f;      // of the ground and the water (m)
constexpr float kPoolDepth = 1.5f;  // from the water to the ground (m)
constexpr float kWallBack = 2.0f;   // from the effect to the wall (m)

float hoursOf(EffectStage::Light light)
{
    switch (light) {
    case EffectStage::Light::Day: return 10.0f;
    case EffectStage::Light::Evening: return 17.4f;
    case EffectStage::Light::Night: return 0.0f;
    }
    return 12.0f;
}

/// Plain grey with a line round each metre.
std::shared_ptr<ve::Material> gridMaterial(ve::Renderer& r, const glm::vec2& metres)
{
    constexpr uint32_t n = 128;
    std::vector<uint8_t> pixels(size_t(n) * n * 4, 255);
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
            const bool line = x == 0 || y == 0 || x == n - 1 || y == n - 1;
            for (size_t c = 0; c < 3; ++c) pixels[(size_t(y) * n + x) * 4 + c] = line ? 84 : 112;
        }
    auto m = r.createStandardMaterial();
    m->setAlbedoTexture(ve::Texture::create2D(r, n, n, VK_FORMAT_R8G8B8A8_SRGB, pixels.data(), pixels.size(), true, ve::SamplerType::LinearRepeat, "effect stage"));
    m->setUvScale(metres);
    m->setRoughness(0.95f);
    return m;
}

/// An object of the stage: the game's code and scene files have nothing to do with it.
ve::GameObject& add(ve::Scene& scene, const char* name)
{
    ve::GameObject& o = scene.spawn(name);
    o.persistent = false;
    return o;
}

} // namespace

void EffectStage::build()
{
    ve::Scene& scene = m_engine.scene();
    for (ve::ObjectRef<>* o : {&m_camera, &m_sky, &m_air, &m_floor, &m_back, &m_pool}) {
        if (ve::GameObject* old = o->get(scene)) old->destroy();
        *o = nullptr;
    }
    ve::GameObject& camera = add(scene, "Camera");
    camera.addComponent<ve::Camera>().fovDegrees = 50.0f;
    m_camera = &camera;
    auto& sky = scene.spawn<vfx::DayNightCycle>();
    sky.persistent = false;
    sky.dayLengthMinutes = 1e9f; // (it stands still)
    sky.sunPathYaw = 40.0f;
    m_sky = &sky;
    auto& air = scene.spawn<vfx::SceneEnvironment>();
    air.persistent = false;
    air.clouds = false;
    air.fog = false;
    m_air = &air;
    setLight(m_light);
    setWater(m_water);
    setWall(m_wall);
    if (m_distance <= 1.0f) resetView();
    else place();
}

void EffectStage::setLight(Light light)
{
    m_light = light;
    if (auto* sky = dynamic_cast<vfx::DayNightCycle*>(m_sky.get(m_engine.scene()))) sky->timeOfDay = hoursOf(light);
}

void EffectStage::setGround(bool on)
{
    ve::Scene& scene = m_engine.scene();
    m_ground = on;
    if (ve::GameObject* old = m_floor.get(scene)) old->destroy();
    m_floor = nullptr;
    if (!on) return;
    ve::GameObject& o = add(scene, "Ground");
    o.transform().setPosition({0.0f, m_water ? -kPoolDepth : 0.0f, 0.0f});
    ve::Renderer& r = m_engine.renderer();
    o.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::plane(kSide, kSide)), gridMaterial(r, glm::vec2(kSide)));
    o.addComponent<ve::Rigidbody>(ve::Collider::box({kSide * 0.5f, 0.5f, kSide * 0.5f}).offset({0.0f, -0.5f, 0.0f}), ve::BodyType::Static);
    m_floor = &o;
}

void EffectStage::setWall(bool on)
{
    ve::Scene& scene = m_engine.scene();
    m_wall = on;
    if (ve::GameObject* old = m_back.get(scene)) old->destroy();
    m_back = nullptr;
    if (!on) return;
    constexpr glm::vec3 size{8.0f, 4.0f, 0.3f};
    ve::GameObject& o = add(scene, "Wall");
    o.transform().setPosition({0.0f, size.y * 0.5f, -kWallBack - size.z * 0.5f});
    ve::Renderer& r = m_engine.renderer();
    o.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size)), gridMaterial(r, {size.x, size.y}));
    o.addComponent<ve::Rigidbody>(ve::Collider::box(size * 0.5f), ve::BodyType::Static);
    m_back = &o;
}

void EffectStage::setWater(bool on)
{
    ve::Scene& scene = m_engine.scene();
    m_water = on;
    if (ve::GameObject* old = m_pool.get(scene)) old->destroy();
    m_pool = nullptr;
    if (on) {
        auto& w = scene.spawn<vfx::Water>();
        w.persistent = false;
        w.size = glm::vec2(kSide);
        m_pool = &w;
    }
    setGround(m_ground); // (it lies lower under water)
}

void EffectStage::resetView()
{
    m_target = {0.0f, 1.0f, 0.0f};
    m_yaw = 0.45f;
    m_pitch = 0.22f;
    m_distance = 7.0f;
    place();
}

void EffectStage::update()
{
    const ve::Input& in = m_engine.input();
    const glm::vec2 by = in.mouseDelta();
    // (How the mouse came to where it was pressed isn't part of the drag.)
    const auto drags = [&](ve::MouseButton b) { return in.mouseDown(b) && !in.mousePressed(b); };
    if (drags(ve::MouseButton::Left) || drags(ve::MouseButton::Right)) {
        m_yaw = std::remainder(m_yaw - by.x * 0.006f, glm::two_pi<float>());
        m_pitch = std::clamp(m_pitch + by.y * 0.006f, -1.5f, 1.5f);
    } else if (drags(ve::MouseButton::Middle)) {
        if (const ve::GameObject* camera = m_camera.get(m_engine.scene())) {
            const ve::Transform& t = camera->transform();
            m_target += (t.up() * by.y - t.right() * by.x) * m_distance * 0.0013f;
        }
    }
    if (in.wheel() != 0.0f) m_distance = std::clamp(m_distance * std::pow(0.87f, in.wheel()), 0.3f, 120.0f);
    place();
}

void EffectStage::place()
{
    ve::GameObject* camera = m_camera.get(m_engine.scene());
    if (!camera) return;
    const glm::quat turn(glm::vec3(-m_pitch, m_yaw, 0.0f));
    glm::vec3 at = m_target + turn * glm::vec3(0.0f, 0.0f, m_distance);
    if (m_ground && !m_water) at.y = std::max(at.y, 0.05f); // (not from below the ground)
    camera->transform().setPosition(at);
    camera->transform().setRotation(glm::quatLookAt(glm::normalize(m_target - at), glm::abs(m_pitch) > 1.49f ? turn * glm::vec3(0, 1, 0) : glm::vec3(0, 1, 0)));
}

} // namespace veditor
