#pragma once

// =============================================================================
// Director - who runs in full and who off-screen (docs/19-npc-architecture.md,
// "Off-screen").
//
// Near a player, squads run in full: bodies, senses, brains. A calm squad
// further than `sleepRange` from every player goes to sleep (Squad::sleep):
// its members are hidden and stop costing anything, and the squad moves as a
// token along its route or to its order, on foot or, if its leader was
// driving, in its (hidden) vehicle. Hostile squads that meet off-screen
// settle it by strength (settle()); the losers lie dead where they met. When
// a player comes within `wakeRange`, the squad wakes round its token and
// carries on. Further still (the world streamer's range), a sleeping squad's
// members are unloaded to records, and loaded again as its token comes back.
// A squad wakes only where there is a navmesh under its token. NPCs of no
// squad sleep and wake where they stand.
//
// One is in every game: a scene may place its own, to set the ranges for a
// small map ({"type": "AI director", "fields": {"sleepRange": 75, ...}}), else
// main.cpp spawns one. With no player, nothing sleeps.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace savanna {

class Squad;

/// Decides who is simulated in full and who off-screen (see the top of this file).
class Director : public ve::GameObject {
public:
    Director() : GameObject("AI director") {}
    void update(float dt) override;

    float sleepRange = 300.0f; ///< m from the nearest player beyond which a calm squad sleeps
    float wakeRange = 220.0f;  ///< m from the nearest player within which a sleeping squad wakes (below sleepRange, so it doesn't flicker)
    /// m: hostile squads this close meet; both asleep, strength settles it; one awake, the other wakes to fight in full.
    float meetRange = 40.0f;
    float walkSpeed = 1.4f;    ///< m/s of a sleeping squad on foot
    float driveSpeed = 8.0f;   ///< m/s of a sleeping squad riding in its vehicle
    /// s since any member last perceived a threat before its squad may sleep; also how
    /// long a squad it woke stays awake at least (and one met by a squad it woke).
    float quietTime = 20.0f;
    float interval = 0.5f;     ///< s between its decisions (and token moves)
    /// m from the nearest player beyond which a sleeping squad's members are unloaded
    /// (Squad::unload); 0 = the WorldStreamer's unload distance (loadDistance x
    /// unloadFactor, at least sleepRange + 20 m), or never without a streamer.
    float unloadRange = 0.0f;
    /// m within which an unloaded squad's members are loaded again (still asleep); used
    /// with unloadRange (0 there: the WorldStreamer's loadDistance, at least wakeRange + 20 m).
    float loadRange = 0.0f;

    int sleeps = 0;  ///< squads and lone NPCs put to sleep so far (tests)
    int wakes = 0;   ///< squads and lone NPCs woken so far (tests)
    int battles = 0; ///< fights settled off-screen so far (tests)
    int unloads = 0; ///< squads unloaded so far (tests)
    int loads = 0;   ///< squads loaded again so far (tests)

    /// Settles a fight between two squads by strength, by Lanchester's square law:
    /// the stronger, of strength A against B, wins with sqrt(A^2 - B^2) left (its
    /// last members die or are wounded, Squad::takeLosses); the weaker is wiped out.
    /// Even: both are.
    static void settle(Squad& a, Squad& b);

    /// The scene's director (null if there is none).
    static Director* find(const ve::Scene& scene);

private:
    void note(const std::string& line) const;

    float m_clock = 0.0f, m_elapsed = 0.0f;
    std::vector<uint64_t> m_loners;          // NPCs of no squad it put to sleep
    std::map<uint64_t, float> m_heldUntil;   // squad -> m_clock until which it stays awake
};

} // namespace savanna
