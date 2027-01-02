// A project's own kinds of effect layers and modules (tools/test_editor.py, "effects").
#include <ve/ve.hpp>
#include <vfx/Effect.hpp>
#include <vfx/EffectSprites.hpp>

namespace {

/// A layer that does nothing but count.
struct TickLayer : vfx::EffectLayer {
    float each = 0.1f;
    struct Run : vfx::EffectRun {
        void update(const vfx::EffectLayer&, const vfx::EffectStep&) override {}
    };
    std::unique_ptr<vfx::EffectRun> run() const override { return std::make_unique<Run>(); }
};

/// A module with a shader of the project's own (shaders/project_lift.comp).
struct LiftModule : vfx::EffectModule {
    float speed = 3.0f;
    void apply(vfx::SpriteEmitter& s, const vfx::EffectStep&) const override { s.programs.push_back({"project_lift.comp", {glm::vec4(speed)}}); }
};

} // namespace

VE_REGISTER_TYPE(TickLayer, "Project tick")
{
    t.category("Game").kindOf<vfx::EffectLayer>();
    t.field("each", &TickLayer::each).range(0.01f, 1.0f);
}

VE_REGISTER_TYPE(LiftModule, "Project lift")
{
    t.category("Game").kindOf<vfx::EffectModule>();
    t.field("speed", &LiftModule::speed).range(0.0f, 20.0f);
}
