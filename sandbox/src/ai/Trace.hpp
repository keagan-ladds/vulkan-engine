#pragma once

// =============================================================================
// AiTrace - records what the NPCs do, for watching it back as a top-down
// video (tools/ai_replay.py; docs/19-npc-architecture.md, "Watching it").
//
// SAVANNA_AI_TRACE=<file> spawns one with the level. It writes JSON lines:
//   - first a map: which cells of a 160 m square around the first Site (or the
//     player) are walkable navmesh, so buildings and fences show as gaps
//     (SAVANNA_AI_TRACE_AREA=x0,z0,x1,z1 picks the square, in world metres),
//     every spline (roads, patrol routes), and the Director's sleep, wake and
//     meet ranges;
//   - then a frame every `interval` s of game time: every NPC (name, faction,
//     position, facing, goal, health, dead, in a vehicle, in cover), every vehicle
//     with seats, every Site and its alarm, every squad asleep off-screen (its
//     token: position, heading, members, strength, riding, unloaded; Director.hpp), the
//     players, the
//     shots fired since the last frame, and the log lines (Npc::log, the same
//     as SAVANNA_AI_LOG, and the Director's).
// SAVANNA_AI_TRACE_SECONDS=<s> quits the game after that much game time.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace savanna {

/// Writes the NPC trace (see the top of this file).
class AiTrace : public ve::GameObject {
public:
    /// Records into `path` (created or overwritten).
    explicit AiTrace(const std::string& path);
    ~AiTrace() override;

    float interval = 0.1f; ///< s of game time between frames
    float seconds = 0.0f;  ///< quits the game after this much game time (0 = never)

    void update(float dt) override;

    /// Adds a log line to the next frame (Npc::log calls it; no-op without a trace).
    static void note(const std::string& line);

private:
    bool writeMap();

    std::ofstream m_out;
    float m_time = 0.0f, m_untilFrame = 0.0f;
    bool m_mapped = false;
    float m_mapWait = 0.0f;
    std::map<uint64_t, int> m_shots;  ///< weapon owner -> shots already recorded
    std::vector<std::string> m_notes; ///< log lines since the last frame
    static AiTrace* s_instance;
};

} // namespace savanna
