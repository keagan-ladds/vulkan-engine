#pragma once

// =============================================================================
// Roads - the road network drivers plan on (docs/19-npc-architecture.md,
// "Movement").
//
// Every ve::TerrainSpline at least `minWidth` wide is a road. Roads meet where
// their centre lines come within half their widths (plus 2 m) of each other:
// an end of one on the side of another (a T), or two crossing (an X). A trip
// is the shortest way over the network from the road point nearest the start
// to the one nearest the end (Dijkstra; a few dozen nodes), sampled every 3 m.
//
//   RoadNetwork net = RoadNetwork::gather(scene, 3.0f);
//   if (auto trip = net.route(from, to, 25.0f)) drive(trip->points);
//
// planRoadPath (Driving.hpp) adds the navmesh onto the network and off it.
// =============================================================================

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

namespace ve {
class Scene;
}

namespace savanna {

/// The roads of a scene, joined where they meet (see the top of this file).
class RoadNetwork {
public:
    /// A point on the network.
    struct Place {
        int road = -1;          ///< index into roads()
        float along = 0.0f;     ///< m from the road's first point
        float off = 1e9f;       ///< flat m from the centre line to the point it was found for
        glm::vec3 point{0.0f};  ///< the centre-line point
    };
    /// A trip over the network.
    struct Trip {
        std::vector<glm::vec3> points; ///< centre-line points from the start's road point to the end's, 3 m or less apart
        std::vector<int> roads;        ///< the roads it uses, in order (indices into roads())
        float length = 0.0f;           ///< m along the network
        std::string names;             ///< the roads' names, " > " between ("Road > Garage track")
    };
    /// One road: its centre line sampled every 2 m or less.
    struct Road {
        std::string name;              ///< the TerrainSpline's object name (or as added)
        float width = 0.0f;            ///< m
        std::vector<glm::vec3> line;   ///< centre-line points
        std::vector<float> along;      ///< m from the first point, one per line point
        float length() const { return along.empty() ? 0.0f : along.back(); } ///< m
    };
    /// Where two roads meet.
    struct Junction {
        int a = -1, b = -1;            ///< the roads
        float alongA = 0.0f, alongB = 0.0f; ///< m along each to the meeting points
    };

    /// The scene's TerrainSplines at least `minWidth` m wide, joined.
    static RoadNetwork gather(ve::Scene& scene, float minWidth);

    /// Adds a road from its centre line (world points, any spacing: sampled every 2 m)
    /// and width (m). Call link() once all are in.
    void add(const std::string& name, const std::vector<glm::vec3>& line, float width);
    /// Finds the junctions (see the top of this file). gather() calls it.
    void link();

    /// The roads.
    const std::vector<Road>& roads() const { return m_roads; }
    /// The junctions link() found.
    const std::vector<Junction>& junctions() const { return m_junctions; }
    /// The centre-line point nearest `p` (flat) on any road; nullopt if none is
    /// within `reach` m.
    std::optional<Place> nearest(const glm::vec3& p, float reach) const;
    /// The point `along` m down road `road` (clamped to its ends).
    glm::vec3 pointOn(int road, float along) const;
    /// The shortest trip over the network from the road point nearest `from` to
    /// the one nearest `to`, both within `reach` m of a road; nullopt if either
    /// isn't or the two aren't connected.
    std::optional<Trip> route(const glm::vec3& from, const glm::vec3& to, float reach) const;

private:
    std::vector<Road> m_roads;
    std::vector<Junction> m_junctions;
};

} // namespace savanna
