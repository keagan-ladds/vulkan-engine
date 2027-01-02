#pragma once

// =============================================================================
// EffectStage - what an effect is looked at in while it is edited: a ground with
// a grid of metres, a sky, and if wanted a wall and water. Made by the program
// each time; there is no file of it, and nothing of it is ever saved.
//
// The mouse moves the camera round the effect: a drag turns it, the middle
// button pushes it aside, the wheel comes closer.
// =============================================================================

#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

namespace ve {
class Engine;
class GameObject;
} // namespace ve

namespace veditor {

/// The surroundings of the effect being edited, and the camera.
class EffectStage {
public:
    /// The time of day.
    enum class Light { Day, Evening, Night };

    /// @param engine the running engine, whose scene is the stage's alone
    explicit EffectStage(ve::Engine& engine) : m_engine(engine) {}

    /// Makes everything, in place of what there was. Also after the game's code was loaded, which clears the scene.
    void build();
    /// Follows the mouse. Every frame, after the engine's.
    void update();

    Light light() const { return m_light; } ///< The time of day.
    void setLight(Light light);             ///< Changes it.
    bool ground() const { return m_ground; } ///< Whether there is a ground at the effect's feet.
    void setGround(bool on);                 ///< Puts it there or takes it away.
    bool wall() const { return m_wall; }     ///< Whether a wall stands behind the effect.
    void setWall(bool on);                   ///< Puts it there or takes it away.
    bool water() const { return m_water; }   ///< Whether the effect is on water; the ground is then below it.
    void setWater(bool on);                  ///< Changes that.

    /// The camera back to where it starts.
    void resetView();
    /// How far the camera is from what it looks at (m).
    float distance() const { return m_distance; }

private:
    void place(); ///< the camera

    ve::Engine& m_engine;
    Light m_light = Light::Day;
    bool m_ground = true, m_wall = false, m_water = false;
    ve::ObjectRef<> m_camera, m_sky, m_floor, m_back, m_pool, m_air;
    glm::vec3 m_target{0.0f};
    float m_yaw = 0.0f, m_pitch = 0.0f, m_distance = 1.0f; ///< radians, radians, m
};

} // namespace veditor
