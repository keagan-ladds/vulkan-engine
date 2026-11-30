#pragma once

// SAVANNA_STREAMTEST=1: a quick scripted check of world streaming
// (ve::WorldStreamer, docs/08-world-streaming.md phase 4), then quit:
//   1. at the start the three remote outposts are streamed out (records);
//   2. walking to one loads it (the same ids), its door is opened;
//   3. walking away unloads it (the door's state kept in its record);
//   4. the game is saved while it's out, and loaded (the level rebuilt):
//      it's still out, and coming back finds the door open;
//   5. destroyed by gameplay, it doesn't come back.
// Lines start with "[streamtest]"; a failed check says NO.

#include <ve/scene/GameObject.hpp>

#include <string>

namespace savanna {

class StreamTest : public ve::GameObject {
public:
    StreamTest() : GameObject("StreamTest") {}
    void update(float dt) override;

private:
    void log(const std::string& line);
    void walkTo(float x, float z); // the player (the streaming focus) and the camera
    static inline int s_step = 0;  // (survives the level reload of step 4)
    float m_t = 0.0f;
};

} // namespace savanna
