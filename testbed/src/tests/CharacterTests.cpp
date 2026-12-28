// Character checks beyond walking: bumping into each other, crouching under
// a low ceiling, riding a moving platform and reporting landings.

#include "TestUtil.hpp"

#include <cmath>

namespace {

using namespace tb;

/// A CharacterController with a box body to look at (feet at `feet`).
ve::CharacterController& walker(Context& ctx, const std::string& name, const glm::vec3& feet, const glm::vec4& color)
{
    ve::GameObject& o = ctx.spawn(name);
    o.transform().setPosition(feet);
    auto& cc = o.addComponent<ve::CharacterController>();
    ve::GameObject& look = box(ctx, name + " body", feet, {0.3f, 0.9f, 0.3f}, color, ve::BodyType::Static, false);
    look.setParent(&o, false);
    look.transform().setLocalPosition({0.0f, 0.9f, 0.0f});
    return cc;
}

class CharacterVsCharacter : public Test {
    ve::CharacterController* m_a = nullptr;
    ve::CharacterController* m_b = nullptr;
    void setup(Context& ctx) override
    {
        m_a = &walker(ctx, "A", {-2.0f, 0.0f, 0.0f}, {0.8f, 0.3f, 0.2f, 1.0f});
        m_b = &walker(ctx, "B", {2.0f, 0.0f, 0.0f}, {0.2f, 0.4f, 0.8f, 1.0f});
        ctx.lookAt({0.0f, 3.0f, 7.0f}, {0.0f, 1.0f, 0.0f});
    }
    void fixedUpdate(Context&, float dt) override
    {
        m_a->move({1.5f, 0.0f, 0.0f}, dt); // towards each other
        m_b->move({-1.5f, 0.0f, 0.0f}, dt);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 3.0f) return;
        const float xa = m_a->gameObject().transform().position().x, xb = m_b->gameObject().transform().position().x;
        ctx.check("they bump instead of passing", xa < xb && xb - xa > 0.6f, "A x " + fmt(xa) + ", B x " + fmt(xb));
        ctx.pass();
    }
};
TB_TEST(CharacterVsCharacter, "physics.character_vs_character", "Two characters walking into each other stop at their capsules");

class CharacterCrouch : public Test {
    ve::CharacterController* m_cc = nullptr;
    int m_phase = 0;
    float m_phaseStart = 0.0f;
    glm::vec3 m_velocity{0.0f};
    void setup(Context& ctx) override
    {
        m_cc = &walker(ctx, "Crouch", {0.0f, 0.0f, 0.0f}, {0.3f, 0.7f, 0.3f, 1.0f});
        // A slab whose underside is 1.3 m up, from z = -1.5 to -4.5.
        box(ctx, "Low ceiling", {0.0f, 1.55f, -3.0f}, {1.5f, 0.25f, 1.5f}, {0.6f, 0.6f, 0.6f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({5.0f, 2.5f, 2.0f}, {0.0f, 0.8f, -3.0f});
    }
    void fixedUpdate(Context&, float dt) override { m_cc->move(m_velocity, dt); }
    void update(Context& ctx, float) override
    {
        const float t = ctx.time() - m_phaseStart;
        const float z = m_cc->gameObject().transform().position().z;
        switch (m_phase) {
        case 0: // crouch, walk under
        {
            const bool ok = m_cc->setHeight(1.0f);
            ctx.check("crouches", ok, "height " + fmt(m_cc->height));
        }
            m_velocity = {0.0f, 0.0f, -2.0f};
            m_phase = 1;
            break;
        case 1:
            if (z > -3.0f) return;
            m_velocity = glm::vec3(0.0f);
            ctx.check("can't stand up under the ceiling", !m_cc->setHeight(1.8f) && std::abs(m_cc->height - 1.0f) < 1e-3f,
                      "z " + fmt(z) + ", height " + fmt(m_cc->height));
            m_velocity = {0.0f, 0.0f, -2.0f};
            m_phase = 2;
            break;
        case 2:
            if (z > -6.0f) return;
            m_velocity = glm::vec3(0.0f);
            ctx.check("stands up in the open", m_cc->setHeight(1.8f), "z " + fmt(z));
            m_phase = 3;
            m_phaseStart = ctx.time();
            break;
        default:
            if (t < 0.5f) return;
            ctx.check("still on the ground", m_cc->grounded(), "y " + fmt(m_cc->gameObject().transform().position().y));
            ctx.pass();
        }
    }
};
TB_TEST(CharacterCrouch, "physics.character_crouch", "A character crouches under a low ceiling, can't stand up there, then can");

class CharacterPlatform : public Test {
    ve::CharacterController* m_cc = nullptr;
    ve::GameObject* m_platform = nullptr;
    float m_t = 0.0f;
    void setup(Context& ctx) override
    {
        m_platform = &box(ctx, "Platform", {0.0f, 0.5f, 0.0f}, {1.5f, 0.1f, 1.5f}, {0.7f, 0.6f, 0.2f, 1.0f}, ve::BodyType::Kinematic);
        m_cc = &walker(ctx, "Rider", {0.0f, 0.65f, 0.0f}, {0.8f, 0.3f, 0.6f, 1.0f});
        ctx.lookAt({1.5f, 3.0f, 7.0f}, {1.5f, 0.5f, 0.0f});
    }
    void fixedUpdate(Context&, float dt) override
    {
        m_t += dt;
        // 1 m/s along +X after half a second (the rider settles first).
        if (m_t > 0.5f) m_platform->transform().setPosition({(m_t - 0.5f) * 1.0f, 0.5f, 0.0f});
        m_cc->move(glm::vec3(0.0f), dt);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 3.5f) return;
        const glm::vec3 p = m_cc->gameObject().transform().position(), q = m_platform->transform().position();
        ctx.check("rides along", std::abs(p.x - q.x) < 0.3f && p.y > 0.5f, "rider " + fmt(p) + ", platform " + fmt(q));
        ctx.check("on the platform", m_cc->grounded() && m_cc->groundObject() == m_platform);
        ctx.pass();
    }
};
TB_TEST(CharacterPlatform, "physics.character_platform", "A character standing on a moving kinematic platform rides along");

class CharacterLanding : public Test {
    ve::CharacterController* m_cc = nullptr;
    int m_landings = 0;
    float m_speed = 0.0f;
    void setup(Context& ctx) override
    {
        m_cc = &walker(ctx, "Faller", {0.0f, 5.0f, 0.0f}, {0.9f, 0.7f, 0.2f, 1.0f});
        m_cc->onLand = [this](float speed) {
            ++m_landings;
            m_speed = speed;
        };
        ctx.lookAt({0.0f, 3.0f, 8.0f}, {0.0f, 2.0f, 0.0f});
    }
    void fixedUpdate(Context&, float dt) override { m_cc->move(glm::vec3(0.0f), dt); }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 2.0f) return;
        const float expected = std::sqrt(2.0f * 9.81f * 5.0f); // ~9.9 m/s
        ctx.check("lands once", m_landings == 1, std::to_string(m_landings) + " landings");
        ctx.check("reports the impact speed of a 5 m fall", std::abs(m_speed - expected) < 0.8f,
                  fmt(m_speed) + " m/s (expected " + fmt(expected) + ")");
        ctx.pass();
    }
};
TB_TEST(CharacterLanding, "physics.character_landing", "A character falling 5 m reports one landing at ~9.9 m/s");

class CharacterPushedByWall : public Test {
    ve::CharacterController* m_cc = nullptr;
    ve::GameObject* m_wall = nullptr;
    float m_t = 0.0f;
    void setup(Context& ctx) override
    {
        m_wall = &box(ctx, "Wall", {-1.5f, 1.0f, 0.0f}, {0.2f, 1.0f, 1.5f}, {0.5f, 0.5f, 0.6f, 1.0f}, ve::BodyType::Kinematic);
        m_cc = &walker(ctx, "Pushed", {0.0f, 0.0f, 0.0f}, {0.8f, 0.3f, 0.6f, 1.0f});
        ctx.lookAt({1.0f, 3.0f, 7.0f}, {1.0f, 1.0f, 0.0f});
    }
    void fixedUpdate(Context&, float dt) override
    {
        m_t += dt;
        m_wall->transform().setPosition({-1.5f + m_t * 1.0f, 1.0f, 0.0f}); // sweeps +X at 1 m/s
        m_cc->move(glm::vec3(0.0f), dt);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 3.0f) return;
        const float x = m_cc->gameObject().transform().position().x, wall = m_wall->transform().position().x;
        // Wall face at wall + 0.2; the capsule's back at x - 0.35.
        ctx.check("pushed ahead of the wall", x - 0.35f > wall + 0.2f - 0.05f, "character x " + fmt(x) + ", wall face " + fmt(wall + 0.2f));
        ctx.pass();
    }
};
TB_TEST(CharacterPushedByWall, "physics.character_pushed", "A kinematic wall sweeping into a character pushes it along");

class CharacterStepOntoCrate : public Test {
    ve::CharacterController* m_cc = nullptr;
    void setup(Context& ctx) override
    {
        ve::GameObject& crate = box(ctx, "Crate", {0.0f, 0.15f, -2.0f}, {0.8f, 0.15f, 0.8f}, {0.7f, 0.5f, 0.3f, 1.0f});
        crate.getComponent<ve::Rigidbody>()->mass = 400.0f;
        m_cc = &walker(ctx, "Climber", {0.0f, 0.0f, 0.0f}, {0.3f, 0.6f, 0.8f, 1.0f});
        ctx.lookAt({4.0f, 2.5f, 2.0f}, {0.0f, 0.5f, -2.0f});
    }
    void fixedUpdate(Context& ctx, float dt) override
    {
        const bool walking = float(ctx.fixedSteps()) * dt < 1.2f; // walk 1.2 s, then stand on it
        m_cc->move({0.0f, 0.0f, walking ? -1.5f : 0.0f}, dt);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 2.0f) return;
        const glm::vec3 p = m_cc->gameObject().transform().position();
        ctx.check("stepped up onto the crate", p.y > 0.25f && m_cc->grounded(), "feet " + fmt(p));
        ctx.pass();
    }
};
TB_TEST(CharacterStepOntoCrate, "physics.character_step_crate", "A character walking into a low (0.3 m) dynamic crate steps up onto it");

class CharacterCollisionOff : public Test {
    ve::CharacterController* m_cc = nullptr;
    int m_phase = 0;
    float m_phaseStart = 0.0f;
    glm::vec3 m_velocity{0.0f};
    bool seen(float x) const
    {
        const auto hit = ve::GameObject::physics().raycast({x, 1.0f, 6.0f}, {0.0f, 0.0f, -1.0f}, 12.0f, nullptr, true);
        return hit && hit->gameObject == &m_cc->gameObject();
    }
    float x() const { return m_cc->gameObject().transform().position().x; }
    void setup(Context& ctx) override
    {
        m_cc = &walker(ctx, "Rider", {0.0f, 0.0f, 0.0f}, {0.8f, 0.6f, 0.2f, 1.0f});
        ctx.lookAt({0.0f, 3.0f, 8.0f}, {1.5f, 0.8f, 0.0f});
    }
    void fixedUpdate(Context&, float dt) override { m_cc->move(m_velocity, dt); }
    void update(Context& ctx, float) override
    {
        const float t = ctx.time() - m_phaseStart;
        switch (m_phase) {
        case 0:
            if (t < 0.5f) return;
            ctx.check("in the world: a ray hits it", seen(0.0f) && m_cc->collision());
            m_cc->setCollision(false);
            ctx.check("out of the world: rays pass through", !seen(0.0f) && !m_cc->collision());
            m_velocity = {2.0f, 0.0f, 0.0f};
            m_phase = 1;
            m_phaseStart = ctx.time();
            return;
        case 1:
            if (t < 1.0f) return;
            ctx.check("move() leaves it where it is", std::abs(x()) < 1e-3f, "x " + fmt(x()));
            m_cc->teleport({3.0f, 0.0f, 0.0f});
            ctx.check("teleport() still places it", std::abs(x() - 3.0f) < 1e-3f && !seen(3.0f), "x " + fmt(x()));
            m_cc->setCollision(true);
            ctx.check("back in the world where it was put: a ray hits it", seen(3.0f) && m_cc->collision());
            m_phase = 2;
            m_phaseStart = ctx.time();
            return;
        default:
            if (t < 1.0f) return;
            ctx.check("and it walks again", x() > 4.0f, "x " + fmt(x()));
            m_velocity = glm::vec3(0.0f);
            ctx.pass();
        }
    }
};
TB_TEST(CharacterCollisionOff, "physics.character_collision_off",
        "setCollision(false) takes a character out of the world (rays pass, move() does nothing), true puts it back");

} // namespace
