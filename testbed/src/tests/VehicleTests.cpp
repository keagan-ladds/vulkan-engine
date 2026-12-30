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

} // namespace
