// What the world is built on, checked on its numbers (nothing is drawn).

#include "TestUtil.hpp"

#include <ve/scene/Spline.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace {

using namespace tb;

/// SplinePath::closest looks only in the grid cells near the point: it must find what a search of the whole path finds
/// (an unlimited distance searches it all), for points beside the path, past its ends and off its grid.
class SplineClosest : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        int asked = 0, wrong = 0, found = 0;
        for (const bool closed : {false, true}) {
            const std::vector<ve::SplinePoint> points{{{-310.0f, 4.0f, 95.0f}}, {{-120.0f, 9.0f, -40.0f}}, {{15.0f, 2.0f, 30.0f}}, {{33.0f, 2.0f, 210.0f}}, {{260.0f, 7.0f, 180.0f}}};
            const ve::SplinePath path = ve::SplinePath::build(points, closed, glm::mat4(1.0f), 2.0f);
            for (float x = -420.0f; x <= 420.0f; x += 7.3f)
                for (float z = -200.0f; z <= 360.0f; z += 7.9f)
                    for (const float reach : {5.0f, 40.0f}) {
                        const auto near = path.closest({x, 0.0f, z}, reach), whole = path.closest({x, 0.0f, z}, INFINITY);
                        const bool within = whole.separation <= reach;
                        ++asked;
                        if (within) ++found;
                        if (within != std::isfinite(near.separation) ||
                            (within && (std::abs(near.separation - whole.separation) > 1e-4f || std::abs(near.distance - whole.distance) > 0.01f)))
                            ++wrong;
                    }
        }
        ctx.check("the grid finds what the whole path does", wrong == 0 && found > 100,
                  std::to_string(wrong) + " of " + std::to_string(asked) + " differ (" + std::to_string(found) + " in reach)");
        ctx.pass();
    }
};
TB_TEST(SplineClosest, "world.spline_closest", "SplinePath::closest: the grid's answer is the whole path's");

} // namespace
