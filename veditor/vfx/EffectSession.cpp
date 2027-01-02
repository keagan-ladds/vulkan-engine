#include "EffectSession.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Time.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/EffectVolumes.hpp>

namespace veditor {

void EffectSession::open(const std::string& path)
{
    document.open(path);
    solo = -1;
    release();
    m_after = 0.0f;
    playing = true;
}

const ve::FieldInfo* EffectSession::field(EffectDocument::Place place, const char* name) const
{
    const ve::TypeInfo* t = document.type(place);
    return t ? t->field(name) : nullptr;
}

float EffectSession::length() const
{
    const ve::FieldInfo* f = field({}, "duration");
    return std::max(f ? document.value({}, *f).get<float>() : 1.0f, 0.05f);
}

void EffectSession::restart()
{
    if (m_effect) m_effect->restart();
    m_after = 0.0f;
    playing = true;
}

void EffectSession::toggle()
{
    if (!playing && m_effect && m_effect->finished()) restart();
    else playing = !playing;
}

void EffectSession::seek(float to)
{
    make();
    if (!m_effect) return;
    to = std::clamp(to, 0.0f, 60.0f);
    m_effect->solo = solo < 0 ? -1 : document.playedIndex(solo);
    guarded([&] {
        if (to < m_effect->total()) m_effect->restart();
        m_effect->step(to - m_effect->total());
    });
    m_after = 0.0f;
}

void EffectSession::release()
{
    m_effect = nullptr;
    m_failed = ~0u;
}

/// Runs layers, which may be the game's: a mistake in one ends the preview, not the program.
void EffectSession::guarded(const std::function<void()>& fn)
{
    if (m_engine.scene().guardHook(nullptr, "effect", fn)) return;
    m_effect = nullptr;
    m_failed = document.version();
    cost = "A layer of the game's code made a mistake";
}

void EffectSession::make()
{
    if (m_effect && m_effect->path() == document.path()) return;
    m_effect = nullptr;
    if (document.path().empty() || m_failed == document.version()) return;
    m_effect = std::make_unique<vfx::EffectInstance>(m_engine.scene(), document.path(), glm::vec3(0.0f), vfx::EffectOptions{.seed = 1});
}

void EffectSession::frame()
{
    make();
    if (!m_effect) return;
    m_effect->solo = solo < 0 ? -1 : document.playedIndex(solo);
    const float dt = std::min(m_engine.time().unscaledDeltaTime, 0.1f) * speed;
    if (playing) {
        guarded([&] { m_effect->step(dt); });
        if (m_effect && m_effect->finished()) {
            m_after += dt;
            if (repeat && m_after > 0.4f) restart();
        }
    } else if (m_edited != document.version()) { // (held: what it is now like at this moment)
        const float at = m_effect->total();
        guarded([&] { m_effect->restart(); });
        if (m_effect) seek(at);
    }
    m_edited = document.version();
    if (m_effect) measure();
}

void EffectSession::measure()
{
    ve::RenderGraph& g = m_engine.renderer().graph();
    const auto* moving = g.findPass<vfx::EffectSimulationPass>();
    const auto* drawing = g.findPass<vfx::EffectSpritePass>();
    if (!moving || !drawing) return;
    float ms = moving->lastGpuTimeMs + drawing->lastGpuTimeMs;
    const auto* gas = g.findPass<vfx::EffectVolumeSimulationPass>();
    const auto* smoke = g.findPass<vfx::EffectVolumePass>();
    if (gas && smoke && smoke->pool()->shown() > 0) ms += gas->lastGpuTimeMs + smoke->lastGpuTimeMs;
    m_ms += (ms - m_ms) * 0.1f;
    cost = QString("%1 particles, %2 ms").arg(drawing->pool()->alive()).arg(double(m_ms), 0, 'f', 2);
}

} // namespace veditor
