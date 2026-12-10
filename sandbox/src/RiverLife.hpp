#pragma once

// =============================================================================
// Things in Savanna's rivers (docs/11-rivers.md section 9, the game's side):
// barrels drifting down the Swamp river. Each is a dynamic body with
// ve::Buoyancy (it floats and the flow carries it) and a ve::WaterDisturber
// (it leaves ripples and a little foam). When one reaches the swamp, or gets
// stuck on a bank for a while, it goes back to the top of the river.
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace savanna {

// Spawns and recycles the drifting barrels (see the top of this file).
class DriftingBarrels : public ve::GameObject {
public:
    DriftingBarrels() : GameObject("Drifting barrels") {}
    void update(float dt) override;

    std::string river = "Swamp river"; // the River they drift down (by name)
    int count = 3;                     // barrels in the river at once
    float startAlong = 120.0f;         // where they are put in (m along the river from its source)
    float spacing = 45.0f;             // apart at the start (m along the river)

    // The barrels (autotest: one should move downstream).
    const std::vector<ve::ObjectRef<>>& barrels() const { return m_barrels; }

private:
    void putIn(ve::GameObject& barrel, int index);
    std::vector<ve::ObjectRef<>> m_barrels;
    std::vector<float> m_stuck; // seconds each has barely moved
    bool m_spawned = false;
};

// SAVANNA_WADER=x,z: a disturber walking circles (4 m across, 1.5 m/s) around
// world x, z at the ground: its wake and foam for screenshots (with
// SAVANNA_POSE), with nobody at the controls.
class WakeTest : public ve::GameObject {
public:
    explicit WakeTest(glm::vec2 centre) : GameObject("Wake test"), m_centre(centre) {}
    void start() override;
    void update(float dt) override;

private:
    glm::vec2 m_centre;
    float m_angle = 0.0f;
};

} // namespace savanna
