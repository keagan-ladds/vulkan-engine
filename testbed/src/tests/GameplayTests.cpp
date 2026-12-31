// What games build on: using what someone looks at, and placing pieces that snap together.

#include "TestUtil.hpp"

#include <ve/gameplay/Interaction.hpp>
#include <ve/gameplay/Placement.hpp>

#include <cmath>
#include <string>

namespace {

using namespace tb;

class LookAndUse : public Test {
    ve::Interactor* m_user = nullptr;
    ve::Interactable* m_door = nullptr;
    int m_uses = 0, m_focused = 0, m_lost = 0;
    void setup(Context& ctx) override
    {
        m_door = &box(ctx, "Door", {0.0f, 1.5f, -2.5f}, {0.5f, 1.0f, 0.1f}, {0.5f, 0.35f, 0.2f, 1.0f}, ve::BodyType::Static).addComponent<ve::Interactable>();
        m_door->prompt = "Open";
        m_door->onUse = [this](ve::GameObject& user) { m_uses += &user == &m_user->gameObject(); };
        m_door->onFocus = [this](bool on) { ++(on ? m_focused : m_lost); };
        ve::GameObject& flower = ctx.spawn("Flower"); // (no collider: found by the cone)
        flower.transform().setPosition({2.0f, 1.5f, 0.2f});
        flower.addComponent<ve::Interactable>().prompt = "Pick";
        ve::GameObject& far = box(ctx, "Far", {0.0f, 1.5f, 6.0f}, glm::vec3(0.5f), {0.5f, 0.35f, 0.2f, 1.0f}, ve::BodyType::Static);
        far.addComponent<ve::Interactable>();
        m_user = &ctx.spawn("User").addComponent<ve::Interactor>();
        m_user->useMainCamera = false;
        m_user->action = "";
    }
    void update(Context& ctx, float) override
    {
        const glm::vec3 eye(0.0f, 1.5f, 0.0f);
        const int f = ctx.frame();
        m_user->setView(eye, f < 5 ? glm::vec3(0, 0, -1) : f < 10 ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1));
        if (f == 4) {
            ctx.check("what is looked at is in focus", m_user->focus() == m_door && m_user->prompt() == "Open" && m_focused == 1, m_user->prompt());
            ctx.check("using it tells it who", m_user->interact() && m_uses == 1);
        } else if (f == 9) {
            ctx.check("something small without a collider is found too", m_user->prompt() == "Pick" && m_lost == 1, m_user->prompt());
        } else if (f == 14) {
            ctx.check("what is out of reach isn't", !m_user->focus() && !m_user->interact());
            ctx.pass();
        }
    }
};
TB_TEST(LookAndUse, "gameplay.interactor", "Interactor: focus by looking (ray, then cone), its prompt, using it, reach");

class SnapTogether : public Test {
    ve::GameObject* m_wall = nullptr;
    ve::GameObject& wall(Context& ctx, glm::vec3 at)
    {
        ve::GameObject& o = box(ctx, "Wall", at, {1.0f, 1.0f, 0.1f}, {0.7f, 0.6f, 0.5f, 1.0f}, ve::BodyType::Static);
        for (float x : {-1.0f, 1.0f}) o.addComponent<ve::SnapPoint>().offset = {x, 0.0f, 0.0f};
        return o;
    }
    void setup(Context& ctx) override { m_wall = &wall(ctx, {0.0f, 1.0f, 0.0f}); }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 3) return;
        namespace p = ve::placement;
        ve::Scene& scene = ctx.root().scene();
        const glm::quat none(1.0f, 0.0f, 0.0f, 0.0f);
        const auto points = p::snapPointsOf(*m_wall);
        ctx.check("a piece's points", points.size() == 2);
        const auto next = p::findSnap(scene, points, none, {2.3f, 1.2f, 0.2f}, 0.75f);
        ctx.check("a second wall goes against the end of the first", next && glm::distance(next->position, glm::vec3(2.0f, 1.0f, 0.0f)) < 1e-3f, next ? fmt(next->position) : "no snap");
        ctx.check("too far away it doesn't snap", !p::findSnap(scene, points, none, {5.0f, 1.0f, 0.0f}, 0.75f));
        const std::vector<p::OrientedBox> volume{{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.1f}, none}};
        ctx.check("it fits beside the wall, not into it", p::fits(ve::GameObject::physics(), volume, {2.0f, 1.0f, 0.0f}, none) &&
                                                               !p::fits(ve::GameObject::physics(), volume, {0.5f, 1.0f, 0.0f}, none));
        ctx.check("grids", glm::distance(p::snapToGrid({1.3f, 0.4f, -0.8f}, {1.0f, 0.0f, 0.5f}), glm::vec3(1.0f, 0.4f, -1.0f)) < 1e-4f &&
                               std::abs(p::snapAngle(glm::radians(50.0f), glm::radians(45.0f)) - glm::radians(45.0f)) < 1e-4f);
        ctx.pass();
    }
};
TB_TEST(SnapTogether, "gameplay.placement", "Placing pieces: snap points, what fits, grids");

} // namespace
