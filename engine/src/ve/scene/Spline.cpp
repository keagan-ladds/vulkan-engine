#include "ve/scene/Spline.hpp"

#include "ve/scene/Transform.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ve {

namespace {

// Centripetal Catmull-Rom (Barry-Goldman form): the curve between p1 and p2,
// with p0 / p3 as neighbours; knots spaced by sqrt(distance) so uneven point
// spacing never makes loops or cusps.
glm::vec3 catmullRom(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u)
{
    auto knot = [](const glm::vec3& a, const glm::vec3& b) { return std::max(std::sqrt(glm::length(b - a)), 1e-4f); };
    const float t0 = 0.0f, t1 = t0 + knot(p0, p1), t2 = t1 + knot(p1, p2), t3 = t2 + knot(p2, p3);
    const float t = t1 + (t2 - t1) * u;
    const glm::vec3 a1 = (t1 - t) / (t1 - t0) * p0 + (t - t0) / (t1 - t0) * p1;
    const glm::vec3 a2 = (t2 - t) / (t2 - t1) * p1 + (t - t1) / (t2 - t1) * p2;
    const glm::vec3 a3 = (t3 - t) / (t3 - t2) * p2 + (t - t2) / (t3 - t2) * p3;
    const glm::vec3 b1 = (t2 - t) / (t2 - t0) * a1 + (t - t0) / (t2 - t0) * a2;
    const glm::vec3 b2 = (t3 - t) / (t3 - t1) * a2 + (t - t1) / (t3 - t1) * a3;
    return (t2 - t) / (t2 - t1) * b1 + (t - t1) / (t2 - t1) * b2;
}


glm::vec3 rightOf(const glm::vec3& tangent)
{
    // Y up: right = tangent x up (forward -Z -> right +X).
    const glm::vec3 r(-tangent.z, 0.0f, tangent.x);
    const float l = glm::length(r);
    return l > 1e-6f ? r / l : glm::vec3(1.0f, 0.0f, 0.0f);
}

} // namespace

// --- SplinePath ------------------------------------------------------------------

SplinePath SplinePath::build(const std::vector<SplinePoint>& points, bool closed, const glm::mat4& toWorld, float step,
                             std::vector<std::string> channelNames)
{
    SplinePath path;
    path.m_closed = closed && points.size() >= 3;
    const size_t n = points.size();
    path.m_pointCount = n;
    path.m_channelNames = std::move(channelNames);
    const size_t nc = path.m_channelNames.size();
    auto pointValue = [&](size_t i, size_t c) { return c < points[i].channels.size() ? points[i].channels[c] : 1.0f; };
    path.m_pointChannels.resize(n * nc);
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < nc; ++c) path.m_pointChannels[i * nc + c] = pointValue(i, c);
    if (n == 0) return path;
    std::vector<glm::vec3> w(n);
    for (size_t i = 0; i < n; ++i) w[i] = glm::vec3(toWorld * glm::vec4(points[i].position, 1.0f));
    step = std::max(step, 0.01f);

    // A sample between control points i0 and i1, u of the way (channels interpolated like width).
    auto addSample = [&](const glm::vec3& p, size_t i0, size_t i1, float u) {
        Sample s;
        s.position = p;
        s.width = points[i0].width + (points[i1].width - points[i0].width) * u;
        if (!path.m_samples.empty()) {
            const float d = glm::length(p - path.m_samples.back().position);
            if (d < 1e-5f) return; // (duplicate points)
            s.distance = path.m_samples.back().distance + d;
        }
        path.m_samples.push_back(s);
        for (size_t c = 0; c < nc; ++c) path.m_channelValues.push_back(glm::mix(pointValue(i0, c), pointValue(i1, c), u));
    };

    if (n == 1) {
        addSample(w[0], 0, 0, 0.0f);
    } else {
        const size_t segments = path.m_closed ? n : n - 1;
        auto at = [&](long i) -> glm::vec3 {
            if (path.m_closed) return w[size_t((i % long(n) + long(n)) % long(n))];
            if (i < 0) return 2.0f * w[0] - w[1];                   // reflected end tangents
            if (i >= long(n)) return 2.0f * w[n - 1] - w[n - 2];
            return w[size_t(i)];
        };
        for (size_t s = 0; s < segments; ++s) {
            const long i = long(s);
            const glm::vec3 p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
            path.m_pointDistances.push_back(path.m_samples.empty() ? 0.0f : path.m_samples.back().distance);
            // Enough samples for the chord (curves bulge: a little extra).
            const int count = std::max(2, int(std::ceil(glm::length(p2 - p1) * 1.15f / step)));
            for (int k = 0; k < count; ++k) {
                const float u = float(k) / float(count);
                addSample(catmullRom(p0, p1, p2, p3, u), s, (s + 1) % n, u);
            }
        }
        addSample(path.m_closed ? w[0] : w[n - 1], path.m_closed ? 0 : n - 1, path.m_closed ? 0 : n - 1, 0.0f);
        if (!path.m_closed) path.m_pointDistances.push_back(path.m_samples.back().distance);
    }

    // Tangents from neighbours (closed paths wrap).
    const size_t m = path.m_samples.size();
    for (size_t i = 0; i < m; ++i) {
        size_t a = i > 0 ? i - 1 : (path.m_closed && m > 2 ? m - 2 : 0);
        size_t b = i + 1 < m ? i + 1 : (path.m_closed && m > 2 ? 1 : m - 1);
        glm::vec3 d = path.m_samples[b].position - path.m_samples[a].position;
        const float l = glm::length(d);
        path.m_samples[i].tangent = l > 1e-6f ? d / l : (i > 0 ? path.m_samples[i - 1].tangent : glm::vec3(0, 0, 1));
    }
    path.m_min = path.m_max = path.m_samples.front().position;
    path.m_maxWidth = 0.0f;
    for (const Sample& s : path.m_samples) {
        path.m_maxWidth = std::max(path.m_maxWidth, s.width);
        path.m_min = glm::min(path.m_min, s.position);
        path.m_max = glm::max(path.m_max, s.position);
    }
    path.buildGrid();
    return path;
}

void SplinePath::buildGrid()
{
    m_gridStart.clear();
    m_gridSegments.clear();
    m_gridSize = glm::ivec2(0);
    if (m_samples.size() < 2) return;
    glm::vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for (const Sample& s : m_samples) {
        lo = glm::min(lo, glm::vec2(s.position.x, s.position.z));
        hi = glm::max(hi, glm::vec2(s.position.x, s.position.z));
    }
    // (A path across tens of kilometres: larger cells rather than a huge grid.)
    while ((double(hi.x - lo.x) / m_cell + 1.0) * (double(hi.y - lo.y) / m_cell + 1.0) > double(1 << 20)) m_cell *= 2.0f;
    m_gridLo = glm::ivec2(glm::floor(lo / m_cell));
    m_gridSize = glm::ivec2(glm::floor(hi / m_cell)) - m_gridLo + 1;
    auto eachCell = [&](uint32_t i, const auto& fn) {
        const glm::vec3 a = m_samples[i].position, b = m_samples[i + 1].position;
        const int x0 = int(std::floor(std::min(a.x, b.x) / m_cell)), x1 = int(std::floor(std::max(a.x, b.x) / m_cell));
        const int z0 = int(std::floor(std::min(a.z, b.z) / m_cell)), z1 = int(std::floor(std::max(a.z, b.z) / m_cell));
        for (int x = x0; x <= x1; ++x)
            for (int z = z0; z <= z1; ++z) fn(size_t(x - m_gridLo.x) * size_t(m_gridSize.y) + size_t(z - m_gridLo.y));
    };
    // Count each cell's segments, then fill them in, in path order.
    m_gridStart.assign(size_t(m_gridSize.x) * size_t(m_gridSize.y) + 1, 0);
    const uint32_t segments = uint32_t(m_samples.size() - 1);
    for (uint32_t i = 0; i < segments; ++i) eachCell(i, [&](size_t cell) { ++m_gridStart[cell + 1]; });
    for (size_t k = 1; k < m_gridStart.size(); ++k) m_gridStart[k] += m_gridStart[k - 1];
    m_gridSegments.resize(m_gridStart.back());
    std::vector<uint32_t> next(m_gridStart.begin(), m_gridStart.end() - 1);
    for (uint32_t i = 0; i < segments; ++i) eachCell(i, [&](size_t cell) { m_gridSegments[next[cell]++] = i; });
}

size_t SplinePath::segmentAt(float distance) const
{
    if (m_pointDistances.empty()) return 0;
    auto it = std::upper_bound(m_pointDistances.begin(), m_pointDistances.end(), distance);
    const size_t i = it == m_pointDistances.begin() ? 0 : size_t(it - m_pointDistances.begin()) - 1;
    const size_t segments = m_closed ? m_pointDistances.size() : m_pointDistances.size() - 1;
    return std::min(i, segments > 0 ? segments - 1 : 0);
}

SplinePath::Sample SplinePath::at(float distance) const
{
    if (m_samples.empty()) return {};
    if (m_samples.size() == 1) return m_samples[0];
    const float len = length();
    if (m_closed && len > 0.0f) {
        distance = std::fmod(distance, len);
        if (distance < 0.0f) distance += len;
    } else {
        distance = std::clamp(distance, 0.0f, len);
    }
    auto it = std::upper_bound(m_samples.begin(), m_samples.end(), distance, [](float d, const Sample& s) { return d < s.distance; });
    const size_t i1 = std::min(size_t(it - m_samples.begin()), m_samples.size() - 1);
    const size_t i0 = i1 > 0 ? i1 - 1 : 0;
    const Sample &a = m_samples[i0], &b = m_samples[i1];
    const float span = b.distance - a.distance;
    const float u = span > 1e-6f ? (distance - a.distance) / span : 0.0f;
    Sample s;
    s.position = glm::mix(a.position, b.position, u);
    const glm::vec3 t = glm::mix(a.tangent, b.tangent, u);
    s.tangent = glm::length(t) > 1e-6f ? glm::normalize(t) : a.tangent;
    s.width = a.width + (b.width - a.width) * u;
    s.distance = distance;
    return s;
}

int SplinePath::channelIndex(const std::string& name) const
{
    for (size_t i = 0; i < m_channelNames.size(); ++i)
        if (m_channelNames[i] == name) return int(i);
    return -1;
}

float SplinePath::channel(int index, float distance) const
{
    const size_t nc = m_channelNames.size();
    if (index < 0 || size_t(index) >= nc || m_samples.empty()) return 1.0f;
    if (m_samples.size() == 1) return m_channelValues[size_t(index)];
    const float len = length();
    if (m_closed && len > 0.0f) {
        distance = std::fmod(distance, len);
        if (distance < 0.0f) distance += len;
    } else {
        distance = std::clamp(distance, 0.0f, len);
    }
    auto it = std::upper_bound(m_samples.begin(), m_samples.end(), distance, [](float d, const Sample& s) { return d < s.distance; });
    const size_t i1 = std::min(size_t(it - m_samples.begin()), m_samples.size() - 1);
    const size_t i0 = i1 > 0 ? i1 - 1 : 0;
    const float span = m_samples[i1].distance - m_samples[i0].distance;
    const float u = span > 1e-6f ? (distance - m_samples[i0].distance) / span : 0.0f;
    return glm::mix(m_channelValues[i0 * nc + size_t(index)], m_channelValues[i1 * nc + size_t(index)], u);
}

float SplinePath::pointChannel(size_t point, int index) const
{
    const size_t nc = m_channelNames.size();
    if (index < 0 || size_t(index) >= nc || point >= m_pointCount) return 1.0f;
    return m_pointChannels[point * nc + size_t(index)];
}

SplinePath::Closest SplinePath::closest(const glm::vec3& p, float maxSeparation, bool horizontal) const
{
    Closest best;
    best.separation = std::numeric_limits<float>::infinity();
    if (m_samples.empty()) return best;
    const Sample* samples = m_samples.data();
    auto consider = [&](uint32_t i) {
        const Sample &a = samples[i], &b = samples[i + 1];
        glm::vec3 ab = b.position - a.position, ap = p - a.position;
        if (horizontal) {
            ab.y = 0.0f;
            ap.y = 0.0f;
        }
        const float ll = glm::dot(ab, ab);
        const float u = ll > 1e-12f ? std::clamp(glm::dot(ap, ab) / ll, 0.0f, 1.0f) : 0.0f;
        const glm::vec3 d = ap - ab * u;
        const float sep = glm::length(d);
        if (sep >= best.separation) return;
        best.separation = sep;
        best.position = glm::mix(a.position, b.position, u);
        best.tangent = glm::normalize(glm::mix(a.tangent, b.tangent, u) + glm::vec3(1e-7f));
        best.width = a.width + (b.width - a.width) * u;
        best.distance = a.distance + (b.distance - a.distance) * u;
        best.side = glm::dot(glm::vec3(p.x - best.position.x, 0.0f, p.z - best.position.z), rightOf(best.tangent));
    };
    if (m_samples.size() == 1) {
        const glm::vec3 d = p - m_samples[0].position;
        best.separation = horizontal ? glm::length(glm::vec2(d.x, d.z)) : glm::length(d);
        static_cast<Sample&>(best) = m_samples[0];
    } else if (!std::isfinite(maxSeparation) || maxSeparation > m_cell * 64.0f) {
        for (uint32_t i = 0; i + 1 < m_samples.size(); ++i) consider(i);
    } else {
        // Asked per texel and per plant by every worker: plain pointers (a checked iterator takes a process-wide lock in
        // MSVC's debug builds).
        const uint32_t *start = m_gridStart.data(), *segments = m_gridSegments.data();
        auto cell = [&](float v) { return int(std::floor(v / m_cell)); };
        const int x0 = std::max(cell(p.x - maxSeparation) - m_gridLo.x, 0), x1 = std::min(cell(p.x + maxSeparation) - m_gridLo.x, m_gridSize.x - 1);
        const int z0 = std::max(cell(p.z - maxSeparation) - m_gridLo.y, 0), z1 = std::min(cell(p.z + maxSeparation) - m_gridLo.y, m_gridSize.y - 1);
        for (int x = x0; x <= x1; ++x)
            for (int z = z0; z <= z1; ++z) {
                const size_t k = size_t(x) * size_t(m_gridSize.y) + size_t(z);
                for (uint32_t n = start[k]; n < start[k + 1]; ++n) consider(segments[n]);
            }
    }
    if (best.separation > maxSeparation) best.separation = std::numeric_limits<float>::infinity();
    return best;
}

// --- Spline ------------------------------------------------------------------------

void Spline::setPoints(std::vector<SplinePoint> points)
{
    m_points = std::move(points);
    changed();
}

void Spline::setPoint(size_t index, const SplinePoint& point)
{
    if (index >= m_points.size()) return;
    m_points[index] = point;
    changed();
}

void Spline::insertPoint(size_t index, const SplinePoint& point)
{
    index = std::min(index, m_points.size());
    SplinePoint p = point;
    if (p.channels.empty() && !m_channels.empty() && !m_points.empty()) {
        // No channel values given: the average of the neighbours (the end point's beyond the ends).
        const size_t a = index > 0 ? index - 1 : 0, b = std::min(index, m_points.size() - 1);
        p.channels.resize(m_channels.size());
        for (size_t c = 0; c < m_channels.size(); ++c)
            p.channels[c] = 0.5f * (pointChannel(a, int(c)) + pointChannel(b, int(c)));
    }
    m_points.insert(m_points.begin() + long(index), std::move(p));
    changed();
}

void Spline::removePoint(size_t index)
{
    if (index >= m_points.size()) return;
    m_points.erase(m_points.begin() + long(index));
    changed();
}

void Spline::setClosed(bool closed)
{
    if (closed == m_closed) return;
    m_closed = closed;
    changed();
}

void Spline::reverse()
{
    std::reverse(m_points.begin(), m_points.end());
    changed();
}

int Spline::channelIndex(const std::string& name) const
{
    for (size_t i = 0; i < m_channels.size(); ++i)
        if (m_channels[i] == name) return int(i);
    return -1;
}

int Spline::addChannel(const std::string& name, float initial)
{
    if (const int i = channelIndex(name); i >= 0) return i;
    m_channels.push_back(name);
    const size_t c = m_channels.size() - 1;
    for (SplinePoint& p : m_points) {
        p.channels.resize(m_channels.size(), 1.0f);
        p.channels[c] = initial;
    }
    changed();
    return int(c);
}

float Spline::pointChannel(size_t point, int channel) const
{
    if (point >= m_points.size() || channel < 0) return 1.0f;
    const auto& v = m_points[point].channels;
    return size_t(channel) < v.size() ? v[size_t(channel)] : 1.0f;
}

void Spline::setPointChannel(size_t point, int channel, float value)
{
    if (point >= m_points.size() || channel < 0 || size_t(channel) >= m_channels.size()) return;
    auto& v = m_points[point].channels;
    if (v.size() < m_channels.size()) v.resize(m_channels.size(), 1.0f);
    if (v[size_t(channel)] == value) return;
    v[size_t(channel)] = value;
    changed();
}

uint64_t Spline::version()
{
    // A moved object moves its spline: count it as a change.
    if (m_builtMatrix != gameObject().transform().worldMatrix() && m_builtVersion == m_version) changed();
    return m_version;
}

std::shared_ptr<const SplinePath> Spline::path()
{
    const glm::mat4& world = gameObject().transform().worldMatrix();
    if (!m_path || m_builtVersion != m_version || m_builtMatrix != world) {
        if (m_builtMatrix != world && m_builtVersion == m_version) changed();
        m_path = std::make_shared<const SplinePath>(SplinePath::build(m_points, m_closed, world, 0.5f, m_channels));
        m_builtVersion = m_version;
        m_builtMatrix = world;
    }
    return m_path;
}

glm::vec3 Spline::toLocal(const glm::vec3& world) const
{
    return glm::vec3(glm::inverse(gameObject().transform().worldMatrix()) * glm::vec4(world, 1.0f));
}

glm::vec3 Spline::toWorld(const glm::vec3& local) const
{
    return glm::vec3(gameObject().transform().worldMatrix() * glm::vec4(local, 1.0f));
}

Json Spline::pointsJson() const
{
    Json a = Json::array();
    for (const SplinePoint& p : m_points) {
        Json j = Json::array({p.position.x, p.position.y, p.position.z, p.width});
        for (size_t c = 0; c < m_channels.size(); ++c) j.push_back(c < p.channels.size() ? p.channels[c] : 1.0f);
        a.push_back(std::move(j));
    }
    if (m_channels.empty()) return a;
    return Json{{"channels", m_channels}, {"points", std::move(a)}};
}

void Spline::setPointsJson(const Json& json)
{
    std::vector<std::string> names;
    const Json* list = &json;
    if (json.is_object()) {
        if (auto it = json.find("channels"); it != json.end() && it->is_array())
            for (const Json& n : *it)
                if (n.is_string()) names.push_back(n.get<std::string>());
        auto it = json.find("points");
        static const Json kEmpty = Json::array();
        list = it != json.end() ? &*it : &kEmpty;
    }
    std::vector<SplinePoint> pts;
    if (list->is_array()) {
        for (const Json& j : *list) {
            if (!j.is_array() || j.size() < 3) continue;
            SplinePoint p;
            p.position = {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
            if (j.size() > 3) p.width = j[3].get<float>();
            p.channels.assign(names.size(), 1.0f);
            for (size_t c = 0; c < names.size() && 4 + c < j.size(); ++c)
                if (j[4 + c].is_number()) p.channels[c] = j[4 + c].get<float>();
            pts.push_back(std::move(p));
        }
    }
    m_channels = std::move(names);
    setPoints(std::move(pts));
}

} // namespace ve
