// Vehicle checks: a four-wheeled car settles on its suspension, drives,
// brakes and steers (ve::Vehicle on Jolt's vehicle constraint).

#include "TestUtil.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/scene/Prefab.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>

#include <cmath>

namespace {

using namespace tb;

/// A 1200 kg car at `position`, facing -Z, with four wheel visuals.
ve::GameObject& makeCar(Context& ctx, const glm::vec3& position)
{
    ve::GameObject& car = box(ctx, "Car", position, {0.7f, 0.3f, 2.1f}, {0.85f, 0.2f, 0.15f, 1.0f});
    auto* rb = car.getComponent<ve::Rigidbody>();
    rb->mass = 1200.0f;
    rb->centerOfMassOffset = {0.0f, -0.4f, 0.0f};
    car.addComponent<ve::Vehicle>();

    ve::Renderer& r = ve::GameObject::renderer();
    auto tyre = r.createStandardMaterial();
    tyre->setBaseColor({0.08f, 0.08f, 0.08f, 1.0f}).setRoughness(0.9f);
    auto wheelMesh = ve::Mesh::create(r, ve::primitives::cylinder(0.35f, 0.35f, 0.25f, 16));
    for (const char* name : {"WheelFL", "WheelFR", "WheelRL", "WheelRR"}) {
        ve::GameObject& w = ctx.spawn(name);
        w.setParent(&car, false);
        // The visual's axle is the wheel object's X; the cylinder's is its Y.
        ve::GameObject& tyreObj = ctx.spawn("Tyre");
        tyreObj.setParent(&w, false);
        tyreObj.transform().setLocalRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 0, 1)));
        tyreObj.addComponent<ve::MeshRenderer>(wheelMesh, tyre);
    }
    return car;
}

class VehicleDrive : public Test {
    ve::GameObject* m_car = nullptr;
    ve::Vehicle* m_vehicle = nullptr;
    float m_topSpeed = 0.0f;
    float m_brakeStart = -1.0f;
    void setup(Context& ctx) override
    {
        m_car = &makeCar(ctx, {0.0f, 1.2f, 0.0f});
        m_vehicle = m_car->getComponent<ve::Vehicle>();
        ctx.lookAt({8.0f, 4.0f, 6.0f}, {0.0f, 0.5f, -6.0f});
    }
    float timeout() const override { return 15.0f; }
    void update(Context& ctx, float) override
    {
        const float t = ctx.time();
        if (t < 1.5f) return; // settle on the suspension
        if (m_vehicle->throttle == 0.0f && m_brakeStart < 0.0f) {
            int grounded = 0;
            for (int i = 0; i < m_vehicle->wheelCount(); ++i) grounded += m_vehicle->wheelGrounded(i) ? 1 : 0;
            const float y = m_car->transform().position().y;
            ctx.check("four wheels, all on the ground", m_vehicle->wheelCount() == 4 && grounded == 4,
                      std::to_string(grounded) + " of " + std::to_string(m_vehicle->wheelCount()));
            ctx.check("rides on its suspension", y > 0.45f && y < 0.8f, "chassis centre y " + fmt(y));
            const ve::GameObject* visual = findBelow(*m_car, "WheelRL");
            // The visual sits where the tyre touches the ground: centre = radius up.
            const float wy = visual ? y + visual->transform().localPosition().y : 99.0f;
            ctx.check("wheel visual on the ground", std::abs(wy - 0.35f) < 0.05f, "WheelRL centre y " + fmt(wy));
            m_vehicle->throttle = 1.0f;
            return;
        }
        if (m_brakeStart < 0.0f) {
            m_topSpeed = std::max(m_topSpeed, m_vehicle->forwardSpeed());
            if (t < 5.5f) return;
            const glm::vec3 p = m_car->transform().position();
            ctx.check("accelerates forwards", m_topSpeed > 6.0f, "speed " + fmt(m_topSpeed) + " m/s, gear " + std::to_string(m_vehicle->gear()) +
                                                                      ", " + fmt(m_vehicle->engineRpm()) + " rpm");
            ctx.check("shifts up (wheels not spinning)", m_vehicle->gear() >= 2, "gear " + std::to_string(m_vehicle->gear()));
            ctx.check("drives straight along -Z", p.z < -10.0f && std::abs(p.x) < 0.5f, "position " + fmt(p));
            m_vehicle->throttle = 0.0f;
            m_vehicle->brake = 1.0f;
            m_brakeStart = t;
            return;
        }
        if (t - m_brakeStart < 3.0f) return;
        const float v = std::abs(m_vehicle->forwardSpeed());
        ctx.check("brakes to a stop", v < 0.3f, "speed " + fmt(v) + " m/s");
        ctx.pass();
    }
};
TB_TEST(VehicleDrive, "physics.vehicle_drive", "A car settles on its suspension, accelerates, drives straight and brakes");

class VehicleSteer : public Test {
    ve::GameObject* m_car = nullptr;
    ve::Vehicle* m_vehicle = nullptr;
    void setup(Context& ctx) override
    {
        m_car = &makeCar(ctx, {0.0f, 1.2f, 0.0f});
        m_vehicle = m_car->getComponent<ve::Vehicle>();
        ctx.lookAt({0.0f, 18.0f, 6.0f}, {3.0f, 0.0f, -6.0f});
    }
    void update(Context& ctx, float) override
    {
        const float t = ctx.time();
        if (t < 1.0f) return;
        m_vehicle->throttle = 0.6f;
        m_vehicle->steering = t < 1.5f ? 0.0f : 1.0f; // full right
        const glm::vec3 at = m_car->transform().position();
        ctx.lookAt(at + glm::vec3(-5.0f, 3.5f, 5.0f), at); // follow it
        if (t < 5.0f) return;
        const glm::vec3 p = m_car->transform().position();
        const glm::vec3 fwd = m_car->transform().rotation() * glm::vec3(0, 0, -1);
        const float heading = glm::degrees(std::atan2(fwd.x, -fwd.z)); // 0 = -Z, + = towards +X (right)
        ctx.screenshot("turn");
        ctx.check("turns right", p.x > 2.0f && heading > 30.0f, "position " + fmt(p) + ", heading " + fmt(heading) + " deg");
        const glm::vec3 up = m_car->transform().rotation() * glm::vec3(0, 1, 0);
        ctx.check("stays upright", up.y > 0.9f, "up.y " + fmt(up.y));
        ctx.pass();
    }
};
TB_TEST(VehicleSteer, "physics.vehicle_steer", "A car steering full right turns right and stays upright");

/// The outpost's jeep as the sandbox ships it (sandbox/assets/prefabs/militia/jeep.prefab: Rigidbody, Vehicle,
/// the body and wheel models) on the flat test ground: it settles on its springs, accelerates, turns the way the
/// sandbox's driver does at speed (about half a g) without rolling, and brakes. Its DriveSeat is a sandbox
/// component the testbed doesn't know: loading skips it with a warning. (The sandbox's `SAVANNA_AUTOTEST=vehicle`
/// suite covers getting in and out.)
class JeepPrefab : public Test {
    ve::GameObject* m_jeep = nullptr;
    ve::Vehicle* m_vehicle = nullptr;
    int m_phase = 0;   // 0 settle, 1 throttle, 2 turn, 3 brake
    float m_from = 0.0f, m_heading = 0.0f, m_maxLean = 0.0f, m_speed = 0.0f;
    float heading() const
    {
        const glm::vec3 f = m_jeep->transform().rotation() * glm::vec3(0, 0, -1);
        return glm::degrees(std::atan2(f.x, -f.z)); // 0 = -Z, + = right
    }
    float lean() const
    {
        const glm::vec3 up = m_jeep->transform().rotation() * glm::vec3(0, 1, 0);
        return glm::degrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
    }
    void setup(Context& ctx) override
    {
        ve::AssetManager& assets = ve::GameObject::assets();
        const std::filesystem::path sandbox = TB_SANDBOX_ASSETS;
        const auto& paths = assets.searchPaths();
        if (std::find(paths.begin(), paths.end(), sandbox) == paths.end()) assets.addSearchPath(sandbox);
        m_jeep = ve::prefab::instantiate(ctx.root().scene(), "prefabs/militia/jeep.prefab", {0.0f, 0.3f, 0.0f});
        if (m_jeep) m_jeep->setParent(&ctx.root(), true);
        m_vehicle = m_jeep ? m_jeep->getComponent<ve::Vehicle>() : nullptr;
        ctx.lookAt({7.0f, 3.0f, 6.0f}, {0.0f, 0.6f, 0.0f});
    }
    float timeout() const override { return 20.0f; }
    void update(Context& ctx, float) override
    {
        if (!m_vehicle) {
            ctx.fail("prefabs/militia/jeep.prefab did not load with a Vehicle");
            return;
        }
        const float t = ctx.time();
        const glm::vec3 p = m_jeep->transform().position();
        if (m_phase > 0) ctx.lookAt(p + glm::vec3(-6.0f, 3.0f, 6.0f), p);
        if (m_phase == 0 && t >= 2.0f) {
            int grounded = 0;
            for (int i = 0; i < m_vehicle->wheelCount(); ++i) grounded += m_vehicle->wheelGrounded(i) ? 1 : 0;
            ctx.check("four wheels, all on the ground", m_vehicle->wheelCount() == 4 && grounded == 4,
                      std::to_string(grounded) + " of " + std::to_string(m_vehicle->wheelCount()));
            // The prefab's origin is the tyres' bottom (the model's y 0): it should rest on the ground at y 0.
            ctx.check("rests on its tyres", std::abs(p.y) < 0.08f, "origin y " + fmt(p.y));
            ctx.check("wheel models attached", findBelow(*m_jeep, "WheelFL") && findBelow(*m_jeep, "WheelRR"));
            ctx.screenshot("parked");
            m_vehicle->throttle = 1.0f;
            m_from = t;
            m_phase = 1;
        } else if (m_phase == 1 && t - m_from >= 3.0f) {
            m_speed = m_vehicle->forwardSpeed();
            ctx.check("accelerates", m_speed > 8.0f && -p.z > 10.0f, fmt(m_speed) + " m/s, " + fmt(-p.z) + " m ahead");
            ctx.check("drives straight", std::abs(p.x) < 0.5f, "x " + fmt(p.x));
            // The sandbox's driver: no more lock than corners at 5 m/s^2 (Player::drive).
            const float wheelbase = std::abs(m_vehicle->rearAxle - m_vehicle->frontAxle);
            const float grip = std::atan(5.0f * wheelbase / (m_speed * m_speed));
            m_vehicle->throttle = 0.4f;
            m_vehicle->steering = std::min(1.0f, grip / glm::radians(m_vehicle->maxSteerAngle));
            m_heading = heading();
            m_from = t;
            m_phase = 2;
        } else if (m_phase == 2) {
            m_maxLean = std::max(m_maxLean, lean());
            if (t - m_from < 2.5f) return;
            ctx.screenshot("turn");
            ctx.check("turns right", heading() - m_heading > 20.0f,
                      fmt(heading() - m_heading) + " deg at steering " + fmt(m_vehicle->steering));
            ctx.check("stays upright in a half-g turn", m_maxLean < 10.0f, "most lean " + fmt(m_maxLean) + " deg");
            m_vehicle->steering = 0.0f;
            m_vehicle->throttle = 0.0f;
            m_vehicle->brake = 1.0f;
            m_speed = m_vehicle->forwardSpeed();
            m_from = t;
            m_phase = 3;
        } else if (m_phase == 3 && (std::abs(m_vehicle->forwardSpeed()) < 0.3f || t - m_from > 4.0f)) {
            ctx.check("brakes to a stop", t - m_from < 3.5f, "from " + fmt(m_speed) + " m/s in " + fmt(t - m_from) + " s");
            ctx.pass();
        }
    }
};
TB_TEST(JeepPrefab, "physics.jeep_prefab", "The sandbox's jeep prefab settles, accelerates, takes a half-g turn upright and brakes");

} // namespace
