#include "ve/worldgen/Grid.hpp"

#include "ve/core/Jobs.hpp"

#include <cmath>
#include <stdexcept>
#include <string>

namespace ve::worldgen {

namespace {

// One pass along the rows, writing the result turned (rows become columns), so
// that doing it twice handles both directions and always reads along memory.
template <class RowFn>
Grid<float> rowsTurned(const Grid<float>& in, int outSide, const RowFn& row)
{
    // (Not square between the passes: in.side() rows of outSide samples.)
    const int rows = in.side();
    std::vector<float> lines(size_t(rows) * size_t(outSide));
    jobs::parallelFor(size_t(rows), [&](size_t z) { row(&in.values()[z * size_t(rows)], &lines[z * size_t(outSide)]); });
    std::vector<float> turned(lines.size());
    jobs::parallelFor(size_t(outSide), [&](size_t x) {
        for (size_t z = 0; z < size_t(rows); ++z) turned[x * size_t(rows) + z] = lines[z * size_t(outSide) + x];
    });
    // The second direction.
    Grid<float> out(outSide, in.extent());
    std::vector<float> lines2(size_t(outSide) * size_t(outSide));
    jobs::parallelFor(size_t(outSide), [&](size_t x) { row(&turned[x * size_t(rows)], &lines2[x * size_t(outSide)]); });
    jobs::parallelFor(size_t(outSide), [&](size_t z) {
        for (size_t x = 0; x < size_t(outSide); ++x) out[z * size_t(outSide) + x] = lines2[x * size_t(outSide) + z];
    });
    return out;
}

Grid<float> doubled(const Grid<float>& in)
{
    const int n = in.side();
    return rowsTurned(in, 2 * n - 1, [n](const float* a, float* out) {
        for (int i = 0; i < n; ++i) {
            out[2 * i] = a[i];
            if (i + 1 == n) break;
            // Halfway between two samples on the cubic through the four around it.
            const float before = i > 0 ? a[i - 1] : 2.0f * a[i] - a[i + 1], after = i + 2 < n ? a[i + 2] : 2.0f * a[i + 1] - a[i];
            out[2 * i + 1] = 0.5625f * (a[i] + a[i + 1]) - 0.0625f * (before + after);
        }
    });
}

Grid<float> halved(const Grid<float>& in)
{
    const int n = in.side(), half = (n - 1) / 2 + 1;
    return rowsTurned(in, half, [n, half](const float* a, float* out) {
        for (int i = 0; i < half; ++i) {
            const int c = 2 * i;
            out[i] = c == 0 || c == n - 1 ? a[c] : 0.5f * a[c] + 0.25f * (a[c - 1] + a[c + 1]);
        }
    });
}

} // namespace

Grid<float> resample(const Grid<float>& grid, int side)
{
    Grid<float> g = grid;
    while (g.side() < side) g = doubled(g);
    while (g.side() > side && (g.side() - 1) % 2 == 0) g = halved(g);
    if (g.side() != side)
        throw std::invalid_argument("a grid of " + std::to_string(grid.side()) + " samples can't become one of " + std::to_string(side) +
                                    " (side - 1 must differ by a power of two)");
    return g;
}

Grid<float> blur(const Grid<float>& grid, float radius)
{
    // Three box blurs come close to a round, soft one.
    const int n = grid.side(), r = int(std::lround(radius / (grid.cell() * 1.8f)));
    if (r < 1) return grid;
    Grid<float> g = grid;
    for (int pass = 0; pass < 3; ++pass)
        g = rowsTurned(g, n, [n, r](const float* a, float* out) {
            const auto value = [&](int i) { return double(a[std::clamp(i, 0, n - 1)]); };
            double sum = 0.0;
            for (int i = -r; i <= r; ++i) sum += value(i);
            for (int i = 0; i < n; ++i) {
                out[i] = float(sum / double(2 * r + 1));
                sum += value(i + r + 1) - value(i - r);
            }
        });
    return g;
}

} // namespace ve::worldgen
