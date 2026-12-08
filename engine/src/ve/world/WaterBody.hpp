#pragma once

// =============================================================================
// River and Lake - bodies of water drawn with a spline (docs/11-rivers.md).
//
//   Create > Water > River / Stream / Lake / Pond / Swamp in the editor, or:
//   auto& river = scene.spawn<ve::River>();
//   auto& s = river.addComponent<ve::Spline>();       // source -> mouth
//   s.setPoints({...});
//   river.width = 12.0f;  river.depth = 2.0f;
//   s.setPointChannel(3, s.channelIndex("depth"), 0.2f); // a ford at point 3
//
// The Terrain applies them after its generator, stamps and brush edits and
// before roads: a river carves its channel below a water surface that
// follows the smoothed ground along it and never rises downstream; a lake
// digs its bed inside its closed shoreline (or only fills what's there). The
// banks blend back into the land. Moving a point re-shapes only the land
// around the water (and the rivers it meets), like a road.
//
// Per-point values are the spline's width factor and its channels (factors
// of the fields here): "depth", "bank" (falloff), "noise" (edge noise),
// "speed", and for rivers "lock" (1 = the water surface is this point's own
// height: a weir, a level to hold). Joins: a river ends at the height of the
// water it flows into and starts at the height of the water it leaves. Those
// are joinsInto / branchesFrom when set (the editor sets them when you drag
// an end onto other water), else found by position: the river or lake its
// last / first point is in.
//
// Query the water anywhere with Terrain::water(x, z) (depth, surface, flow).
// The WaterSurface draws them (WaterLook: colour, foam, ripples).
// =============================================================================

#include "ve/scene/GameObject.hpp"
#include "ve/scene/ObjectRef.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/WaterSurface.hpp"

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace ve {

class Scene;
class Spline;
class TerrainData;
class TypeRegistry;

/// A river along the Spline on this object, drawn from source to mouth (see
/// the top of this file). The shape fields are TerrainRiverShape's, the
/// look WaterLook's.
class River : public GameObject, public TerrainRiverShape, public WaterLook {
public:
    River();
    void start() override;
    /// The spline with this river's channels ("depth", "bank", "noise", "speed", "lock") added; null if none.
    Spline* spline();
    /// Something the Terrain compares to notice edits: the spline's version and the shape fields (not the look).
    std::string terrainState();
    /// The world-space area the river affects (x0, z0, x1, z1), or an empty one (x0 > x1).
    glm::vec4 bounds();

    /// The River or Lake this river's mouth flows into (empty: whatever water
    /// its last point is in). Set by snapping its last point in the editor.
    ObjectRef<> joinsInto;
    /// The River or Lake this river leaves, a fork or delta arm (empty:
    /// whatever water its first point is in). Set by snapping its first point.
    ObjectRef<> branchesFrom;
};

/// A lake, pond or swamp: the closed Spline on this object is the shoreline,
/// the object's height the water level (see the top of this file). The shape
/// fields are TerrainLakeShape's, the look WaterLook's.
class Lake : public GameObject, public TerrainLakeShape, public WaterLook {
public:
    Lake();
    void start() override;
    /// The spline (closed, with the "bank" and "noise" channels added); null if none.
    Spline* spline();
    /// The water level (m, world): the object's height.
    float level() const;
    /// Something the Terrain compares to notice edits: the spline's version, the level and the shape fields (not the look).
    std::string terrainState();
    /// The world-space area the lake affects (x0, z0, x1, z1), or an empty one (x0 > x1).
    glm::vec4 bounds();
};

/// Where a river's end would join other water (findWaterJoin).
struct WaterJoin {
    GameObject* body = nullptr; ///< The River or Lake it joins; null = none.
    /// Where the end goes: on the other river's centre line, or where it is (in a lake).
    glm::vec3 point{0.0f};
};

/// The water a river end at world point `p` joins (the editor's snapping):
/// a lake whose shoreline is around p, else the river whose centre line is
/// nearest p, within its wet half width plus `slack` metres. `self` is skipped.
WaterJoin findWaterJoin(Scene& scene, const River& self, glm::vec3 p, float slack);

/// A river unrolled along its length from a terrain snapshot (the editor's
/// profile window; tests). Entries are every `step` metres from the source.
struct RiverProfileView {
    float step = 0.0f;          ///< Metres between entries (0: the river isn't in the snapshot).
    std::vector<float> ground;  ///< Ground on the centre line before carving (generator and brush edits; m, world).
    std::vector<float> surface; ///< The solved water surface (m, world).
    std::vector<float> bed;     ///< The carved bed on the centre line (before roads; m, world).
    std::vector<float> speed;   ///< Surface speed on the centre line (m/s).
    /// How steeply the surface falls over the 10 m around the entry (m per m);
    /// above kRapidsGrade the surface draws rapids.
    std::vector<float> grade;
    static constexpr float kRapidsGrade = 0.012f; ///< Grade where rapids start (the water shader's foam starts here).
    /// A locked point ("lock" channel on).
    struct Lock {
        size_t point = 0;      ///< Spline point index.
        float distance = 0.0f; ///< Metres from the source.
        float wanted = 0.0f;   ///< The point's own height: the level it asks for (m, world).
        float held = 0.0f;     ///< The water there after the solve (m, world): differs when clamped.
        /// Whether the solve couldn't hold it (a lock upstream is lower, or the water it joins is higher).
        bool clamped() const { return std::abs(wanted - held) > 0.05f; }
    };
    std::vector<Lock> locks; ///< Every locked point, source to mouth.
    /// A stretch where the ground before carving stands more than `deepCut`
    /// above the water: the river cuts a gorge through a rise.
    struct Cut {
        float from = 0.0f, to = 0.0f; ///< Metres from the source.
        float depth = 0.0f;           ///< Deepest ground above the water there (m).
    };
    std::vector<Cut> cuts; ///< Deep cuts, source to mouth.
    /// Metres from the source of entry `i`.
    float distance(size_t i) const { return float(i) * step; }
};

/// River `riverId`'s profile in snapshot `td` (empty, step 0, when it isn't there).
/// @param deepCut ground this far above the water (m) or more counts as a deep cut
RiverProfileView riverProfileView(const TerrainData& td, uint64_t riverId, float deepCut = 4.0f);

/// Removes the WaterLook fields (colours, foam, ripples: drawing only) from a
/// River's or Lake's serialized fields, leaving what shapes the terrain.
void eraseWaterLookFields(Json& fields);

/// Registers River and Lake with reflection (the Engine does at startup).
void registerWaterBodyTypes(TypeRegistry& r);

} // namespace ve
