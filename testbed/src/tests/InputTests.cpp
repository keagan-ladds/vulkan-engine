// Input: a gamepad driven from code, actions and axes bound to it, bindings kept as JSON.

#include "TestUtil.hpp"

#include <ve/core/Input.hpp>

#include <string>

namespace {

using namespace tb;

class Gamepad : public Test {
    int m_pressed = 0;
    void setup(Context& ctx) override
    {
        ve::Input& in = ve::GameObject::input();
        in.bindAction("TestbedJump", ve::Key::Space);
        in.bindAction("TestbedJump", ve::GamepadButton::Y);
        in.bindAxis("TestbedWalk", ve::GamepadAxis::LeftY, -1.0f);
        if (!in.attachVirtualGamepad()) return ctx.fail("SDL has no virtual gamepads here");
        in.setVirtualGamepadAxis(ve::GamepadAxis::LeftY, -1.0f);
        in.setVirtualGamepadButton(ve::GamepadButton::Y, true);
    }
    ~Gamepad() override
    {
        ve::Input& in = ve::GameObject::input();
        in.clearAction("TestbedJump");
        in.clearAxis("TestbedWalk");
    }
    void update(Context& ctx, float) override
    {
        ve::Input& in = ve::GameObject::input();
        m_pressed += in.actionPressed("TestbedJump");
        if (ctx.frame() == 10) {
            ctx.check("connected", in.gamepadConnected(), in.gamepadName());
            ctx.check("a stick drives its axis", std::abs(in.axisValue("TestbedWalk") - 1.0f) < 0.01f, fmt(in.axisValue("TestbedWalk"), 2));
            ctx.check("a held button is down, pressed once", in.actionDown("TestbedJump") && m_pressed == 1, std::to_string(m_pressed));
            in.setVirtualGamepadAxis(ve::GamepadAxis::LeftY, 0.1f); // (inside the dead zone)
            in.setVirtualGamepadButton(ve::GamepadButton::Y, false);
        }
        if (ctx.frame() < 20) return;
        ctx.check("let go, and the dead zone", !in.actionDown("TestbedJump") && in.axisValue("TestbedWalk") == 0.0f);
        const ve::Json saved = in.saveBindings();
        in.clearAction("TestbedJump");
        const bool cleared = in.bindingNames("TestbedJump").empty();
        in.loadBindings(saved);
        ctx.check("bindings come back from JSON", cleared && in.bindingNames("TestbedJump").size() == 2, in.bindingText("TestbedJump"));
        ctx.pass();
    }
};
TB_TEST(Gamepad, "core.gamepad", "A gamepad's sticks and buttons drive axes and actions; bindings are saved and loaded");

} // namespace
