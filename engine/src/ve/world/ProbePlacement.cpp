#include "ve/world/ProbePlacement.hpp"

#include "ve/core/Engine.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace ve {

namespace {

constexpr float kClear = 0.2f;    ///< nothing may be this near a capture point (m)
constexpr float kLeast = 1.2f;    ///< a floor with less room above it than this gets no probe (m)
constexpr int kMostFloors = 16;   ///< in one column

/// The grid object's frame without its scale: rays and boxes are in metres.
struct Frame {
    glm::vec3 origin;
    glm::mat3 axes;
    glm::vec3 point(const glm::vec3& p) const { return origin + axes * p; }
    glm::vec3 local(const glm::vec3& p) const { return glm::transpose(axes) * (p - origin); }
};

Frame frameOf(const Transform& t)
{
    const glm::mat4& m = t.worldMatrix();
    Frame f{glm::vec3(m[3]), glm::mat3(1.0f)};
    for (int a = 0; a < 3; ++a) {
        const float length = glm::length(glm::vec3(m[a]));
        if (length > 1e-6f) f.axes[a] = glm::vec3(m[a]) / length;
    }
    return f;
}

QueryFilter staticsOnly()
{
    QueryFilter f;
    f.dynamics = false; // (a probe is of the place, not of what stands about in it)
    return f;
}

float volume(const glm::vec3& v) { return v.x * v.y * v.z; }

} // namespace

std::vector<ReflectionProbeGrid::Placement> ReflectionProbeGrid::plan() const
{
    std::vector<Placement> out;
    const PhysicsWorld& world = Engine::get().physics();
    const Frame frame = frameOf(transform());
    const QueryFilter filter = staticsOnly();
    const glm::vec3 half = glm::abs(size) * 0.5f;
    const float step = std::max(spacing, 1.0f);
    const float eye = std::max(height, 0.3f);

    // Distance to the first thing along a local direction, at most `most`.
    auto cast = [&](const glm::vec3& from, const glm::vec3& direction, float most) {
        const auto hit = world.raycast(frame.point(from), frame.axes * direction, most, filter);
        return hit ? hit->distance : most;
    };
    auto open = [&](const glm::vec3& p) { return world.overlapSphere(frame.point(p), kClear, filter).empty(); };

    // Boxes placed by hand: what lies in them has its probe.
    struct Hand {
        glm::mat4 toBox;
        glm::vec3 half;
    };
    std::vector<Hand> byHand;
    gameObject().scene().forEach<ReflectionProbe>([&](ReflectionProbe& p) {
        const Transform* parent = p.transform().parent();
        if (parent == &transform() && p.gameObject().name() == kProbeName) return;
        if (!p.isActive()) return;
        glm::mat4 toBox = glm::inverse(p.transform().worldMatrix());
        toBox[3] -= glm::vec4(p.offset, 0.0f);
        byHand.push_back({toBox, glm::abs(p.size) * 0.5f});
    });
    auto handled = [&](const glm::vec3& local) {
        const glm::vec4 at(frame.point(local), 1.0f);
        return std::any_of(byHand.begin(), byHand.end(), [&](const Hand& h) {
            return glm::all(glm::lessThanEqual(glm::abs(glm::vec3(h.toBox * at)), h.half));
        });
    };

    const glm::ivec2 columns = glm::max(glm::ivec2(glm::ceil(glm::vec2(half.x, half.z) * 2.0f / step)), glm::ivec2(1));
    const glm::vec2 pitch = glm::vec2(half.x, half.z) * 2.0f / glm::vec2(columns);
    for (int cz = 0; cz < columns.y; ++cz)
        for (int cx = 0; cx < columns.x; ++cx) {
            const glm::vec2 at = -glm::vec2(half.x, half.z) + (glm::vec2(float(cx), float(cz)) + 0.5f) * pitch;
            float top = half.y;
            for (int floor = 0; floor < kMostFloors && top > -half.y; ++floor) {
                // The next surface down. (Below it: on past its thickness, to the storey under it.)
                const auto ground = world.raycast(frame.point({at.x, top, at.y}), -frame.axes[1], top + half.y, filter);
                if (!ground) break;
                const float y = top - ground->distance;
                top = y - 0.35f;
                if (glm::dot(ground->normal, frame.axes[1]) < 0.7f) continue;

                // A place to stand: eye height, or the middle of what room there is.
                const float room = cast({at.x, y + 0.05f, at.y}, {0, 1, 0}, step + eye) + 0.05f;
                if (room < kLeast) continue;
                glm::vec3 p(at.x, y + std::min(eye, std::max(room * 0.5f, room - 1.0f)), at.y);
                if (!open(p)) {
                    bool found = false;
                    for (const glm::vec2& d : {glm::vec2(1, 0), glm::vec2(-1, 0), glm::vec2(0, 1), glm::vec2(0, -1)}) {
                        const glm::vec3 beside = p + glm::vec3(d.x, 0.0f, d.y) * step * 0.2f;
                        if (!open(beside)) continue;
                        p = beside;
                        found = true;
                        break;
                    }
                    if (!found) continue;
                }
                if (handled(p)) continue;

                // Is it a place that has surroundings? Twelve directions around, eight steeply up.
                int hits = 0;
                constexpr int kAround = 12, kUp = 8;
                for (int i = 0; i < kAround + kUp; ++i) {
                    const bool up = i >= kAround;
                    const float turn = up ? float(i - kAround) / float(kUp) : float(i) / float(kAround);
                    const float angle = (turn + 0.03f) * 6.2831853f, rise = up ? 0.87f : 0.1f;
                    const float flat = std::sqrt(1.0f - rise * rise);
                    hits += cast(p, {std::cos(angle) * flat, rise, std::sin(angle) * flat}, step) < step ? 1 : 0;
                }
                if (float(hits) < enclosure * float(kAround + kUp)) continue;

                // Its box: along each axis the middle one of five rays, so
                // neither a chair nor a doorway decides where the wall is.
                glm::vec3 low(0.0f), high(0.0f);
                auto fit = [&] {
                    for (int axis = 0; axis < 3; ++axis)
                        for (const float side : {-1.0f, 1.0f}) {
                            glm::vec3 direction(0.0f);
                            direction[axis] = side;
                            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
                            std::array<float, 5> reach{};
                            for (int k = 0; k < 5; ++k) {
                                glm::vec3 from = p;
                                if (k == 1 || k == 2) from[u] += k == 1 ? 0.5f : -0.5f;
                                if (k == 3 || k == 4) from[v] += k == 3 ? 0.5f : -0.5f;
                                // (Not from behind a wall that is nearer than that.)
                                if (k > 0 && cast(p, glm::normalize(from - p), 0.5f) < 0.5f) from = p;
                                reach[size_t(k)] = cast(from, direction, step);
                            }
                            std::sort(reach.begin(), reach.end());
                            (side < 0.0f ? low : high)[axis] = std::max(std::ceil(reach[2] * 20.0f) / 20.0f, kClear);
                        }
                };
                fit();
                // Again from the middle of that, which reaches walls a point
                // near one end of the room did not.
                const glm::vec3 middle = p + glm::vec3(high.x - low.x, 0.0f, high.z - low.z) * 0.5f;
                if (glm::distance(middle, p) > 0.1f && open(middle) && !handled(middle) &&
                    cast(p, glm::normalize(middle - p), glm::distance(middle, p)) >= glm::distance(middle, p)) {
                    p = middle;
                    fit();
                }
                Placement probe;
                probe.capture = p;
                probe.center = p + (high - low) * 0.5f;
                probe.size = high + low;

                // Another view of a room that has one already?
                const glm::vec3 a0 = probe.center - probe.size * 0.5f, a1 = probe.center + probe.size * 0.5f;
                const bool repeats = std::any_of(out.begin(), out.end(), [&](const Placement& o) {
                    const glm::vec3 shared = glm::max(glm::min(a1, o.center + o.size * 0.5f) - glm::max(a0, o.center - o.size * 0.5f), glm::vec3(0.0f));
                    return volume(shared) > 0.6f * std::min(volume(probe.size), volume(o.size));
                });
                if (!repeats) out.push_back(probe);
            }
        }
    return out;
}

int ReflectionProbeGrid::clear()
{
    std::vector<GameObject*> placed;
    for (Transform* child : transform().children())
        if (GameObject& o = child->gameObject(); !o.isDestroyed() && o.name() == kProbeName && o.getComponent<ReflectionProbe>()) placed.push_back(&o);
    for (GameObject* o : placed) o->destroy();
    return int(placed.size());
}

int ReflectionProbeGrid::place()
{
    const std::vector<Placement> probes = plan();
    clear();
    const Frame frame = frameOf(transform());
    glm::quat rotation = glm::quat_cast(frame.axes);
    for (const Placement& p : probes) {
        GameObject& o = gameObject().scene().spawn(kProbeName);
        o.transform().setPosition(frame.point(p.center));
        o.transform().setRotation(rotation);
        o.setParent(&gameObject()); // (keeps its place)
        const glm::mat4& m = o.transform().worldMatrix();
        const glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
        auto& probe = o.addComponent<ReflectionProbe>();
        probe.size = p.size / scale;
        probe.captureOffset = (p.capture - p.center) / scale;
        probe.persistent = o.persistent = gameObject().persistent;
    }
    return int(probes.size());
}

void registerProbePlacementTypes(TypeRegistry& r)
{
    r.add<ReflectionProbeGrid>("ReflectionProbeGrid", [](TypeBuilder<ReflectionProbeGrid>& t) {
        t.category("Rendering");
        t.about("Places reflection probes by itself over an area: in rooms, alleys and other enclosed places.");
        t.field("size", &ReflectionProbeGrid::size).tooltip("Area that gets probes, centered on the object, in meters along its own axes.");
        t.field("spacing", &ReflectionProbeGrid::spacing).range(1.0f, 30.0f).speed(0.05f).unit("m")
            .tooltip("Distance between the places that are checked. It is also the furthest a probe's box reaches from its capture point.");
        t.field("height", &ReflectionProbeGrid::height).range(0.3f, 5.0f).speed(0.01f).label("Capture height").unit("m")
            .tooltip("How far above the floor the probes capture their reflections.");
        t.field("enclosure", &ReflectionProbeGrid::enclosure).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much must surround a place for it to get a probe. 0 places them everywhere, 1 only in sealed rooms.");
    });
}

} // namespace ve
