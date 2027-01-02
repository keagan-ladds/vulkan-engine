#pragma once

// =============================================================================
// Wake - what a hull leaves behind it on the water (docs/31-effect-files.md, 2).
//
//   WaterWake   on the hull's object: remembers where the bow went, and how
//               fast. Spray comes from an effect file, stronger with speed.
//   WakePass    draws those paths into the wake map: two square windows of
//               the water around the camera (128 m, 768 m), height and foam
//               per texel. The water shaders add it to the ripple simulation
//               (vfxWaterSim, vfx_water_height.glsl), so rivers, lakes and the
//               sea all show it. Nothing is simulated: a wave is where the
//               path's age says it is, as far off as the map reaches, and the
//               map is drawn anew each frame.
//
// The V: a displacement hull's waves stay within 19.47 degrees of its path at
// any speed (Kelvin); a hull fast for its length leaves a narrower one
// (Rabaud and Moisy, 2013). wakeAngle() gives both.
// =============================================================================

#include "vfx/InstancedDraw.hpp"

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace vfx {

class EffectPlayer;

/// The angle between a hull's path and the edge of its wake's V (radians).
/// @param speed through the water (m/s)
/// @param length of the hull at the water line (m)
float wakeAngle(float speed, float length);

/// A hull that leaves a wake: waves in a V, churned foam, spray. It looks along its object's -Z.
class WaterWake : public ve::Component {
public:
    float length = 6.0f;      ///< The hull's, at the water line (m): how long its waves are and how wide the V is.
    float width = 2.2f;       ///< The hull's, at the water line (m): how wide the foam is and how high the waves are.
    glm::vec3 offset{0.0f};   ///< From the object to the hull's middle at the water line (m, local).
    float waves = 1.0f;       ///< Height of the waves, as a factor.
    float foam = 1.0f;        ///< How much foam (0 = none).
    float lasts = 20.0f;      ///< Seconds until the foam is gone.
    std::string spray;        ///< Effect file that repeats, played at the bow while it is fast enough ("" = none).
    float sprayFrom = 3.0f;   ///< Speed through the water (m/s) at which the spray begins...
    float sprayFull = 11.0f;  ///< ...and at which it has its full strength.

    void lateUpdate(float dt) override;
    void onDestroy() override;

    /// Whether the hull is in water.
    bool afloat() const { return m_afloat; }
    /// Its speed through the water (m/s).
    float speed() const { return m_speed; }

    /// A place the bow has been.
    struct Point {
        glm::vec2 place{0.0f};     ///< World x, z; drifts with the river.
        glm::vec2 direction{0.0f}; ///< Where the hull went (length 1).
        glm::vec2 flow{0.0f};      ///< The river's (m/s).
        float speed = 0.0f;        ///< Through the water (m/s).
        float age = 0.0f;          ///< Seconds since.
        bool joined = false;       ///< The wake goes on from the point before it.
    };
    /// Where it has been, oldest first.
    const std::vector<Point>& path() const { return m_path; }
    /// The bow now, the path's end (WakePass).
    const Point& bow() const { return m_bow; }

    static constexpr size_t kMostPoints = 160; ///< Points of a path at most.

private:
    std::vector<Point> m_path;
    Point m_bow;
    glm::vec3 m_last{0.0f};
    bool m_tracked = false, m_afloat = false;
    float m_speed = 0.0f;
    ve::ComponentRef<EffectPlayer> m_spray;
};

/// Draws the wakes near the camera into the wake map (see the top of this file). addDefaultEffects adds it.
class WakePass : public ve::RenderPass {
public:
    WakePass();
    ~WakePass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    static constexpr int kWindows = 2;             ///< Windows of the map, one in the other.
    static constexpr int kTexels = 1024;           ///< Texels across each.
    static constexpr uint32_t kMostPoints = 4096;  ///< Path points drawn at once, the nearest hulls' first.

    /// Path points drawn in the last frame.
    uint32_t points() const { return m_points; }
    /// A window's texture (height, froth, foam; kNoTexture before the first wake) and where it lies.
    struct Window {
        ve::TextureId texture = ve::kNoTexture; ///< RGBA16F.
        glm::vec2 corner{0.0f};                 ///< World x, z of its corner.
        float size = 0.0f;                      ///< Width (m).
    };
    /// Window `index` (0 = the fine one).
    const Window& window(int index) const { return m_windows[size_t(index)]; }

private:
    std::array<Window, kWindows> m_windows{};
    FrameBuffers m_buffers;
    ve::PipelineHandle m_pipeline;
    uint32_t m_points = 0, m_slot = 0;
};

/// Registers WaterWake (registerTypes() calls it).
void registerWake();

} // namespace vfx
