#pragma once

// =============================================================================
// Wildfire - fire that spreads over Savanna's grass. All of its rules are the
// game's: the engine only shows an effect over an area (vfx::AreaEffect) and
// has no idea what burns.
//
//   Fuel      how much grass grows on a square metre (the scene's GrassLayers:
//             density x height). Bare ground, roads and water stop it.
//   Spread    each burning metre may light its eight neighbours: sooner where
//             there is more to burn, down the wind and uphill. Rain holds it
//             back and, when it is heavy, puts it out.
//   After it  black ground, no grass, no berries or small shrubs. It grows back.
//   Players   standing in it burns. G sets light to what is in front of you.
//   Saving    when each metre caught fire; everything else follows from that.
//             The host works it out and sends the same to the other players.
//
// SAVANNA_FIRE=x,z lights a fire there when the level starts.
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/SaveGame.hpp>

#include <vfx/Area.hpp>

#include <glm/glm.hpp>

#include <array>
#include <functional>
#include <random>
#include <unordered_map>
#include <vector>

namespace savanna {

class Wildfire : public ve::GameObject, public ve::Saveable {
public:
    Wildfire();
    void start() override;
    void update(float dt) override;
    void onDestroy() override;
    void saveState(ve::Json& out) const override;
    void loadState(const ve::Json& in) override;
    uint64_t saveRevision() const override { return m_revision; }

    // Sets light to the grass around a place, on the host (a client asks it to).
    void light(const glm::vec3& at);
    // How strongly it burns at a place (0..1).
    float burning(const glm::vec3& at) const;
    size_t burningCells() const { return m_burning.size(); }

    static constexpr float kStep = 0.25f;       // s between two looks at the fire
    static constexpr float kBurns = 7.0f;       // s a metre of thin grass burns (thick: twice that)
    static constexpr float kGrowsFrom = 240.0f; // s until the grass begins to come back...
    static constexpr float kGrownBy = 900.0f;   // ...and is as it was
    static constexpr size_t kMost = 5000;       // metres that burn at once, at most

private:
    static constexpr int kChunk = vfx::Area::kChunk;
    struct Chunk {
        std::array<uint16_t, kChunk * kChunk> lit{}; // kStep's since the fire's clock began, + 1; 0 = it never burnt
        int count = 0;
    };
    static uint64_t key(glm::ivec2 cell);
    uint16_t& litAt(glm::ivec2 cell);
    uint16_t lit(glm::ivec2 cell) const;
    float age(uint16_t lit) const;
    float fuel(glm::ivec2 cell);
    bool ignite(glm::ivec2 cell);
    void spread();
    void show();
    void burnPlants(glm::ivec2 cell);

    std::unordered_map<uint64_t, Chunk> m_chunks;
    std::unordered_map<uint64_t, std::array<uint8_t, kChunk * kChunk>> m_fuel; // 255 = not asked yet
    std::vector<std::function<glm::vec4(glm::vec2)>> m_grass;                  // the layers' masks
    std::vector<float> m_grassHeight;
    std::vector<glm::ivec2> m_burning;
    std::vector<uint64_t> m_ageing; // chunks in the order they are looked at
    size_t m_next = 0;
    ve::ComponentRef<vfx::AreaEffect> m_front, m_burnt;
    std::mt19937 m_random{1234};
    double m_clock = 0.0; // s
    float m_wait = 0.0f, m_sinceSent = 0.0f;
    uint64_t m_revision = 1;
    bool m_changed = false, m_tried = false;
};

} // namespace savanna
