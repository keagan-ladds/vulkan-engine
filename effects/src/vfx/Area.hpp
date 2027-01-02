#pragma once

// =============================================================================
// Area - effects over a stretch of ground that changes its shape: a fire
// front, gas, frost, a spell (docs/31-effect-files.md, 2).
//
//   Area        how strong something is on each square metre of ground (0..1),
//               kept only where it isn't 0. Whoever owns it fills it; what the
//               strength means, how it spreads and ends, is the game's.
//   AreaEffect  on an object: shows its area. An effect file's particles are
//               born all over it, more of them where it is stronger, larger and
//               fewer further off; its other layers (lights, volumes, sounds)
//               play at the strongest places near the camera. And it changes
//               how the ground looks: a tint, a glow, how high grass stands.
//
//   auto& fire = object.addComponent<vfx::AreaEffect>();
//   fire.effect = "effects/ground_fire.effect";
//   fire.area.set(vfx::Area::cellAt(position), 1.0f);
// =============================================================================

#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "vfx/InstancedDraw.hpp"

namespace vfx {

class EffectInstance;
struct EffectSpread;

/// Strengths (0..1) over the ground, one per square metre (see the top of this file). Steps of 1/255.
class Area {
public:
    static constexpr int kChunk = 16; ///< Cells along a chunk, the piece it is kept in.

    /// The cell a point of the world is in.
    static glm::ivec2 cellAt(const glm::vec3& position) { return {int(std::floor(position.x)), int(std::floor(position.z))}; }

    /// A cell's strength (0 where nothing was set).
    float get(glm::ivec2 cell) const;
    /// Sets a cell's strength; 0 forgets it.
    void set(glm::ivec2 cell, float strength);
    /// Sets every cell whose middle is within `radius` (m) of a point (world x, z).
    void fill(glm::vec2 centre, float radius, float strength);
    /// Sets everything to 0.
    void clear();

    bool empty() const { return m_cells == 0; }   ///< It is 0 everywhere.
    size_t cells() const { return m_cells; }      ///< Cells that aren't 0.
    size_t chunks() const { return m_chunks.size(); } ///< Chunks it keeps (kChunk x kChunk cells each).
    uint32_t version() const { return m_version; } ///< Goes up with every change.

    /// Calls `f(glm::ivec2 cell, float strength)` for every cell that isn't 0. It may not change the area.
    template <class F>
    void forEach(F&& f) const
    {
        for (const auto& [key, chunk] : m_chunks)
            for (int i = 0; i < kChunk * kChunk; ++i)
                if (chunk.cell[size_t(i)]) f(corner(key) + glm::ivec2(i % kChunk, i / kChunk), float(chunk.cell[size_t(i)]) / 255.0f);
    }

private:
    friend class GroundLookPass;
    friend class AreaEffect;
    struct Chunk {
        std::array<uint8_t, kChunk * kChunk> cell{};
        int count = 0;        ///< that aren't 0
        uint32_t version = 0; ///< m_version when it last changed
    };
    static uint64_t key(glm::ivec2 chunk) { return uint64_t(uint32_t(chunk.x)) << 32 | uint32_t(chunk.y); }
    static glm::ivec2 corner(uint64_t key) { return glm::ivec2(int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key))) * kChunk; }
    static glm::ivec2 chunkOf(glm::ivec2 cell) { return {cell.x >> 4, cell.y >> 4}; }

    std::unordered_map<uint64_t, Chunk> m_chunks;
    size_t m_cells = 0;
    uint32_t m_version = 1;
};

/// Shows an area (see the top of this file). Nothing of it is saved with a scene but its settings: the area is the game's.
class AreaEffect : public ve::Component {
public:
    Area area;                    ///< Where it is, and how strong. Change it any time.

    std::string effect;           ///< Effect file that repeats ("" = only the ground's look).
    float spacing = 2.0f;         ///< Each so many metres along and across have as many particles as the file says.
    int most = 9000;              ///< Particles at most, all of it together.
    int spots = 6;                ///< Places at most where the layers that aren't particles play: lights, volumes, sounds.
    float distance = 400.0f;      ///< No particles further off than this (m).

    glm::vec4 tint{0.0f};         ///< The colour the ground and grass take on (linear), and how much of it (w, 0..1).
    glm::vec3 glow{0.0f};         ///< Light the ground gives off where it is strongest (linear, may be above 1).
    float grass = 1.0f;           ///< How high grass stands where it is strongest (1 = as ever, 0 = none).

    /// In the editor only: a circle of this radius (m) round the object, to see it on. 0 = none.
    float tryRadius = 0.0f;
    float tryGrow = 0.0f;         ///< In the editor only: the circle grows by so much (m/s), and starts over at 60 m.
    float tryBand = 0.0f;         ///< In the editor only: just the circle's rim, this wide (m); 0 = all of it.

    AreaEffect();
    ~AreaEffect() override;
    void lateUpdate(float dt) override;
    void onDestroy() override;
    /// Shows it on the circle to try it on while the editor has the game paused. Engine internal.
    /// @param dt real seconds since the last frame
    void previewInEditor(float dt);

    /// Whether it changes how the ground looks.
    bool changesGround() const { return tint.w > 0.0f || grass != 1.0f || glow != glm::vec3(0.0f); }
    /// Lights, volumes and sounds play at so many places now.
    int playing() const { return int(m_spots.size()); }
    /// What the last update cost (CPU ms).
    float cpuMs() const { return m_ms; }

private:
    struct Ring; ///< Particles at some distance: one instance of the effect.
    struct Spot {
        glm::ivec2 square{0};
        glm::vec3 at{0.0f};
        bool wanted = true;
        std::unique_ptr<EffectInstance> instance;
    };
    void show(float dt);
    void gather(const glm::vec3& eye);
    float groundAt(glm::ivec2 cell);

    std::vector<std::unique_ptr<Ring>> m_rings;
    std::vector<Spot> m_spots;
    std::unordered_map<uint64_t, std::array<float, Area::kChunk * Area::kChunk>> m_heights; ///< the ground's, as far as it was asked for
    std::minstd_rand m_random{7};
    std::string m_playing;
    float m_tail = 0.0f; ///< seconds since the area has been empty
    float m_wait = 0.0f, m_tried = 0.0f, m_ms = 0.0f;
    int m_looks = 0; ///< raycasts left in this update
};

/// Keeps the map the ground and grass shaders read of every AreaEffect that changes how the ground looks: 1 m a texel,
/// 1024 m across around the camera, at most four areas at once (the first ones). addDefaultEffects adds it.
class GroundLookPass : public ve::RenderPass {
public:
    GroundLookPass();
    ~GroundLookPass() override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;

    static constexpr int kTexels = 1024;  ///< Across the map (1 m each).
    static constexpr int kAreas = 4;      ///< At once.
    /// Chunks sent to the graphics card in the last frame.
    size_t sent() const { return m_copies.size(); }

private:
    static constexpr int kSlots = kTexels / Area::kChunk;
    static constexpr int kMostCopies = 512; ///< a frame
    ve::TextureId m_map = ve::kNoTexture;
    FrameBuffers m_upload;
    std::vector<VkBufferImageCopy> m_copies;
    struct Slot {
        glm::ivec2 chunk{INT32_MAX};
        uint32_t version[kAreas]{};
    };
    std::vector<Slot> m_slots;
    std::array<uint64_t, kAreas> m_who{};
    std::array<uint32_t, kAreas> m_seen{};
    glm::ivec2 m_middle{INT32_MAX};
    uint32_t m_slot = 0;
    bool m_behind = false; ///< not all of it fit into the last frame
};

/// Registers AreaEffect (registerTypes() calls it).
void registerArea();

} // namespace vfx
