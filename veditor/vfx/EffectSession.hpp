#pragma once

// The effect being edited, and how it plays on the stage: both panels (EffectPanels.hpp) work on this.

#include "EffectDocument.hpp"

#include <vfx/Effect.hpp>

#include <QString>

#include <algorithm>
#include <memory>

namespace ve {
class Engine;
}

namespace veditor {

/// The open effect file and the one instance of it that plays, where the stage has its middle.
class EffectSession {
public:
    explicit EffectSession(ve::Engine& engine) : m_engine(engine) {}

    EffectDocument document; ///< The file.
    bool playing = true;  ///< Time passes.
    bool repeat = true;   ///< One that ends begins again.
    float speed = 1.0f;   ///< 1 = as in the game.
    int solo = -1;        ///< Only this layer is shown, -1 = all.
    QString cost;         ///< What it takes, for people.

    /// Opens another effect and plays it from the beginning; "" = none.
    void open(const std::string& path);
    /// Seconds into the effect.
    float time() const { return m_effect ? m_effect->total() : 0.0f; }
    /// Seconds until it repeats or nothing more begins.
    float length() const;
    /// A field of something in the file, null if there is none of that name.
    const ve::FieldInfo* field(EffectDocument::Place place, const char* name) const;
    /// From the beginning.
    void restart();
    /// Plays on or holds it; one that is over starts again.
    void toggle();
    /// Shows it as it is at a time (s): everything up to there is played again.
    void seek(float to);
    /// The one that plays; null without a file, or after a mistake in it.
    vfx::EffectInstance* effect() const { return m_effect.get(); }
    /// Ends the one that plays: before the game's code is replaced, or the engine ends. frame() makes another.
    void release();
    /// Lets it play on. Every frame.
    void frame();

private:
    void guarded(const std::function<void()>& fn);
    void make();
    void measure();

    ve::Engine& m_engine;
    std::unique_ptr<vfx::EffectInstance> m_effect;
    float m_after = 0.0f, m_ms = 0.0f;
    uint32_t m_edited = 0, m_failed = ~0u; ///< document versions
};

} // namespace veditor
