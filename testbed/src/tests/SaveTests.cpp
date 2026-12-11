// Save games keep physics motion: a body saved mid-flight continues on the
// same path after loading (velocity and spin restored), a sleeping body stays
// asleep, and Rigidbody::setAwake before creation starts a body asleep.

#include "TestUtil.hpp"

#include <ve/scene/SaveGame.hpp>
#include <ve/scene/Scene.hpp>

#include <cmath>

namespace {

using namespace tb;

class SaveMotion : public Test {
    ve::Rigidbody* m_shot = nullptr;   ///< thrown, spinning
    ve::Rigidbody* m_crate = nullptr;  ///< resting on the ground
    ve::Rigidbody* m_hang = nullptr;   ///< created asleep in mid-air
    ve::Json m_save;
    int m_stage = 0;
    int m_flown = 0;                   ///< physics steps since the save / the load
    glm::vec3 m_at[2]{};               ///< where the shot was kFlight steps after the save / the load
    glm::vec3 m_spinAtSave{0.0f};
    static constexpr int kFlight = 12; ///< steps flown after the save, both times

    void setup(Context& ctx) override
    {
        ve::GameObject& shot = box(ctx, "Shot", {0.0f, 4.0f, 0.0f}, glm::vec3(0.2f), {0.9f, 0.3f, 0.2f, 1.0f});
        ve::GameObject& crate = box(ctx, "Crate", {-3.0f, 0.5f, 0.0f}, glm::vec3(0.5f), {0.7f, 0.5f, 0.3f, 1.0f});
        ve::GameObject& hang = box(ctx, "Hang", {3.0f, 2.0f, 0.0f}, glm::vec3(0.3f), {0.3f, 0.5f, 0.9f, 1.0f});
        shot.persistent = crate.persistent = true; // (saves record moved level objects)
        m_shot = shot.getComponent<ve::Rigidbody>();
        m_crate = crate.getComponent<ve::Rigidbody>();
        m_hang = hang.getComponent<ve::Rigidbody>();
        m_shot->setLinearVelocity({3.0f, 8.0f, 0.0f});
        m_shot->setAngularVelocity({0.0f, 0.0f, 6.0f}); // (before start(): applied at creation)
        m_hang->setAwake(false);
        ctx.lookAt({0.0f, 4.0f, 12.0f}, {0.0f, 3.0f, 0.0f});
    }
    void fixedUpdate(Context&, float) override
    {
        // (Runs before each step: m_flown steps have run since the save / load. Frames run
        // one or two steps, so this, not update(), sees exactly kFlight.)
        if (m_stage == 0) return;
        if (m_flown == kFlight) m_at[m_stage - 1] = m_shot->simulatedPosition();
        ++m_flown;
    }
    void update(Context& ctx, float) override
    {
        const int steps = ctx.fixedSteps();
        switch (m_stage) {
        case 0: // let the crate settle and the shot climb
            if (steps < 10 || m_crate->isAwake()) {
                if (ctx.time() > 8.0f) ctx.fail("the crate never went to sleep");
                return;
            }
            ctx.check("spin given before creation applied", std::abs(m_shot->angularVelocity().z) > 4.0f, fmt(m_shot->angularVelocity()));
            m_save = ve::save::capture(ctx.root().scene());
            ctx.check("the save records motion", m_save.contains("motion") && m_save["motion"].size() == 2,
                      m_save.value("motion", ve::Json::object()).dump());
            m_spinAtSave = m_shot->angularVelocity();
            m_flown = 0;
            m_stage = 1;
            return;
        case 1: // fly on, then note where it got to
            if (m_flown <= kFlight) return;
            m_crate->addImpulse({0.0f, 0.0f, 0.1f}); // wake the crate: loading must put it back to sleep
            ve::save::apply(ctx.root().scene(), m_save);
            ctx.check("loaded: spin restored", glm::length(m_shot->angularVelocity() - m_spinAtSave) < 0.05f,
                      fmt(m_shot->angularVelocity()) + " vs " + fmt(m_spinAtSave));
            m_flown = 0;
            m_stage = 2;
            return;
        default: // the same flight again from the loaded state
            if (m_flown <= kFlight) return;
            ctx.check("loaded mid-flight: same path as before", glm::distance(m_at[1], m_at[0]) < 0.005f,
                      fmt(m_at[1]) + " vs " + fmt(m_at[0]) + " after " + std::to_string(kFlight) + " steps");
            ctx.check("loaded asleep: the crate stays asleep", !m_crate->isAwake());
            const float hangY = m_hang->transform().position().y;
            ctx.check("created asleep: hangs where it was made", !m_hang->isAwake() && std::abs(hangY - 2.0f) < 1e-3f, "y " + fmt(hangY));
            ctx.pass();
        }
    }
};
TB_TEST(SaveMotion, "physics.save_motion", "A body saved mid-flight follows the same path after loading; sleeping bodies stay asleep");

} // namespace
