#pragma once

// =============================================================================
// Grid - a square field of values over the world (docs/28-world-builder.md).
//
// Samples sit on the corners of the cells, so a side has 2^k + 1 of them and
// grids of different resolutions share their corner samples: 8192 m is 1025
// samples at 8 m and 4097 at 2 m. The first row is the lowest z, the first
// column the lowest x, as in Terrain::heightmap. The world is centred on 0, 0.
//
//   Grid<float> ground(1025, 8192.0f);          // 8 m cells
//   ground.at(x, z) = 12.0f;
//   float h = ground.sample({-310.0f, 95.0f});  // world metres, bilinear
//   Grid<float> fine = resample(ground, 4097);  // 2 m cells, same samples kept
// =============================================================================

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace ve::worldgen {

/// A square field of `side` x `side` values over `extent` x `extent` metres.
template <class T>
class Grid {
public:
    Grid() = default;
    /// @param side samples along each side (at least 2)
    /// @param extent length of a side in metres
    /// @param value every sample's first value
    Grid(int side, float extent, T value = T{}) : m_side(side), m_extent(extent), m_values(size_t(side) * size_t(side), value) {}

    int side() const { return m_side; }                          ///< Samples along each side.
    float extent() const { return m_extent; }                    ///< Length of a side (m).
    float cell() const { return m_extent / float(m_side - 1); }  ///< Distance between neighbouring samples (m).
    bool empty() const { return m_values.empty(); }              ///< Whether it has no samples.
    size_t count() const { return m_values.size(); }             ///< Samples in all (side x side).

    T& at(int x, int z) { return m_values[index(x, z)]; }              ///< The sample in column x, row z.
    const T& at(int x, int z) const { return m_values[index(x, z)]; }  ///< The sample in column x, row z.
    T& operator[](size_t i) { return m_values[i]; }                    ///< The i-th sample, row by row.
    const T& operator[](size_t i) const { return m_values[i]; }        ///< The i-th sample, row by row.
    size_t index(int x, int z) const { return size_t(z) * size_t(m_side) + size_t(x); } ///< Where column x, row z is in operator[].
    std::vector<T>& values() { return m_values; }              ///< Every sample, row by row.
    const std::vector<T>& values() const { return m_values; }  ///< Every sample, row by row.

    /// Where the sample in column x, row z lies in the world (x, z in metres; 0, 0 is the middle).
    glm::vec2 position(int x, int z) const { return glm::vec2(float(x), float(z)) * cell() - 0.5f * m_extent; }

    /// The value at a world position (m), bilinear; outside, the nearest edge's.
    float sample(glm::vec2 p) const
    {
        const glm::vec2 g = glm::clamp((p + 0.5f * m_extent) / cell(), glm::vec2(0.0f), glm::vec2(float(m_side - 1)));
        const int x = std::min(int(g.x), m_side - 2), z = std::min(int(g.y), m_side - 2);
        const glm::vec2 f = g - glm::vec2(float(x), float(z));
        return glm::mix(glm::mix(float(at(x, z)), float(at(x + 1, z)), f.x), glm::mix(float(at(x, z + 1)), float(at(x + 1, z + 1)), f.x), f.y);
    }

private:
    int m_side = 0;
    float m_extent = 0.0f;
    std::vector<T> m_values;
};

/// The field at another resolution. Finer: a smooth curve through the samples,
/// which all keep their values. Coarser: each sample is the average around it.
/// Goes in steps of two, so (side - 1) must be the old one times or divided by
/// a power of two; throws std::invalid_argument otherwise.
Grid<float> resample(const Grid<float>& grid, int side);

/// The field averaged over about `radius` metres (a soft, round blur; 0 = unchanged).
Grid<float> blur(const Grid<float>& grid, float radius);

} // namespace ve::worldgen
