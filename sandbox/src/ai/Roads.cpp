#include "ai/Roads.hpp"

#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/TerrainSpline.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace savanna {

namespace {

float flatLength(const glm::vec3& a, const glm::vec3& b)
{
    return glm::length(glm::vec2(b.x - a.x, b.z - a.z));
}

// Where `q` projects onto a road's centre line: m along it and m off it (flat).
void project(const RoadNetwork::Road& r, const glm::vec3& q, float& along, float& off)
{
    off = 1e9f;
    along = 0.0f;
    for (size_t i = 0; i + 1 < r.line.size(); ++i) {
        const glm::vec2 a(r.line[i].x, r.line[i].z), b(r.line[i + 1].x, r.line[i + 1].z), p(q.x, q.z);
        const glm::vec2 ab = b - a;
        const float t = std::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        const float o = glm::length(p - (a + ab * t));
        if (o < off) off = o, along = r.along[i] + t * (r.along[i + 1] - r.along[i]);
    }
}

} // namespace

RoadNetwork RoadNetwork::gather(ve::Scene& scene, float minWidth)
{
    RoadNetwork net;
    scene.forEachActive<ve::TerrainSpline>([&](ve::TerrainSpline& road) {
        const ve::Spline* sp = road.width >= minWidth ? road.getComponent<ve::Spline>() : nullptr;
        const auto path = sp ? const_cast<ve::Spline*>(sp)->path() : nullptr;
        if (!path || path->length() < 1.0f) return;
        std::vector<glm::vec3> line;
        for (float d = 0.0f;; d = std::min(d + 2.0f, path->length())) {
            line.push_back(path->at(d).position);
            if (d >= path->length()) break;
        }
        net.add(road.name(), line, road.width);
    });
    net.link();
    return net;
}

void RoadNetwork::add(const std::string& name, const std::vector<glm::vec3>& line, float width)
{
    if (line.size() < 2) return;
    Road r;
    r.name = name;
    r.width = width;
    r.line.push_back(line.front());
    r.along.push_back(0.0f);
    for (size_t i = 1; i < line.size(); ++i) {
        const float len = flatLength(line[i - 1], line[i]);
        const int steps = std::max(1, int(std::ceil(len / 2.0f)));
        for (int k = 1; k <= steps; ++k) {
            const float t = float(k) / float(steps);
            r.line.push_back(glm::mix(line[i - 1], line[i], t));
            r.along.push_back(r.along.back() + len / float(steps));
        }
    }
    m_roads.push_back(std::move(r));
}

void RoadNetwork::link()
{
    m_junctions.clear();
    for (int a = 0; a < int(m_roads.size()); ++a)
        for (int b = a + 1; b < int(m_roads.size()); ++b) {
            const Road &ra = m_roads[size_t(a)], &rb = m_roads[size_t(b)];
            const float near = 0.5f * (ra.width + rb.width) + 2.0f;
            // Runs of a's points near b's centre line: a junction at each run's closest point.
            bool inRun = false;
            Junction best;
            float bestOff = 1e9f;
            for (size_t i = 0; i <= ra.line.size(); ++i) {
                float along = 0.0f, off = 1e9f;
                if (i < ra.line.size()) project(rb, ra.line[i], along, off);
                if (off <= near) {
                    if (!inRun || off < bestOff) best = {a, b, ra.along[i], along}, bestOff = off;
                    inRun = true;
                } else if (inRun) {
                    m_junctions.push_back(best);
                    inRun = false;
                    bestOff = 1e9f;
                }
            }
        }
}

std::optional<RoadNetwork::Place> RoadNetwork::nearest(const glm::vec3& p, float reach) const
{
    Place best;
    for (int i = 0; i < int(m_roads.size()); ++i) {
        float along = 0.0f, off = 1e9f;
        project(m_roads[size_t(i)], p, along, off);
        if (off < best.off) best = {i, along, off, pointOn(i, along)};
    }
    if (best.road < 0 || best.off > reach) return std::nullopt;
    return best;
}

glm::vec3 RoadNetwork::pointOn(int road, float along) const
{
    const Road& r = m_roads[size_t(road)];
    along = std::clamp(along, 0.0f, r.length());
    const size_t i = size_t(std::upper_bound(r.along.begin(), r.along.end(), along) - r.along.begin());
    if (i == 0) return r.line.front();
    if (i >= r.line.size()) return r.line.back();
    const float span = std::max(r.along[i] - r.along[i - 1], 1e-6f);
    return glm::mix(r.line[i - 1], r.line[i], (along - r.along[i - 1]) / span);
}

std::optional<RoadNetwork::Trip> RoadNetwork::route(const glm::vec3& from, const glm::vec3& to, float reach) const
{
    const auto s = nearest(from, reach), e = nearest(to, reach);
    if (!s || !e) return std::nullopt;

    // The graph: each road's ends, both sides of each junction, the start and the end.
    struct Node {
        int road;
        float along;
    };
    std::vector<Node> nodes;
    std::vector<std::vector<std::pair<int, float>>> edges;
    const auto addNode = [&](int road, float along) {
        nodes.push_back({road, along});
        edges.emplace_back();
        return int(nodes.size()) - 1;
    };
    const int start = addNode(s->road, s->along), end = addNode(e->road, e->along);
    for (int r = 0; r < int(m_roads.size()); ++r) {
        addNode(r, 0.0f);
        addNode(r, m_roads[size_t(r)].length());
    }
    for (const Junction& j : m_junctions) {
        const int na = addNode(j.a, j.alongA), nb = addNode(j.b, j.alongB);
        const float cost = flatLength(pointOn(j.a, j.alongA), pointOn(j.b, j.alongB));
        edges[size_t(na)].push_back({nb, cost});
        edges[size_t(nb)].push_back({na, cost});
    }
    for (int r = 0; r < int(m_roads.size()); ++r) { // along each road, node to next node
        std::vector<int> on;
        for (int n = 0; n < int(nodes.size()); ++n)
            if (nodes[size_t(n)].road == r) on.push_back(n);
        std::sort(on.begin(), on.end(), [&](int x, int y) { return nodes[size_t(x)].along < nodes[size_t(y)].along; });
        for (size_t i = 1; i < on.size(); ++i) {
            const float cost = nodes[size_t(on[i])].along - nodes[size_t(on[i - 1])].along;
            edges[size_t(on[i])].push_back({on[i - 1], cost});
            edges[size_t(on[i - 1])].push_back({on[i], cost});
        }
    }

    // Dijkstra.
    std::vector<float> dist(nodes.size(), std::numeric_limits<float>::max());
    std::vector<int> prev(nodes.size(), -1);
    using Item = std::pair<float, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    dist[size_t(start)] = 0.0f;
    open.push({0.0f, start});
    while (!open.empty()) {
        const auto [d, n] = open.top();
        open.pop();
        if (d > dist[size_t(n)]) continue;
        if (n == end) break;
        for (const auto& [m, cost] : edges[size_t(n)])
            if (d + cost < dist[size_t(m)]) {
                dist[size_t(m)] = d + cost;
                prev[size_t(m)] = n;
                open.push({d + cost, m});
            }
    }
    if (dist[size_t(end)] == std::numeric_limits<float>::max()) return std::nullopt;

    std::vector<int> chain;
    for (int n = end; n >= 0; n = prev[size_t(n)]) chain.push_back(n);
    std::reverse(chain.begin(), chain.end());

    Trip trip;
    trip.length = dist[size_t(end)];
    trip.points.push_back(pointOn(s->road, s->along));
    for (size_t i = 1; i < chain.size(); ++i) {
        const Node &a = nodes[size_t(chain[i - 1])], &b = nodes[size_t(chain[i])];
        if (a.road != b.road) { // across a junction
            trip.points.push_back(pointOn(b.road, b.along));
            continue;
        }
        const float span = b.along - a.along;
        if (std::abs(span) < 0.01f) continue;
        if (trip.roads.empty() || trip.roads.back() != a.road) trip.roads.push_back(a.road);
        const int steps = std::max(1, int(std::ceil(std::abs(span) / 3.0f)));
        for (int k = 1; k <= steps; ++k) trip.points.push_back(pointOn(a.road, a.along + span * float(k) / float(steps)));
    }
    if (trip.roads.empty()) trip.roads.push_back(s->road);
    for (int r : trip.roads) trip.names += (trip.names.empty() ? "" : " > ") + m_roads[size_t(r)].name;
    return trip;
}

} // namespace savanna
