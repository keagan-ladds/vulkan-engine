#include "ve/world/FlockSim.hpp"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

namespace ve {

namespace {

constexpr float kKeepHeading = 0.9f;     // how much of the cruising speed goes into the common heading when a fish hardly swims
constexpr float kLongestStep = 1.0f / 30.0f; ///< (s) longer ones are split
constexpr float kMostCaughtUp = 0.2f;        ///< (s) in one step() call
constexpr size_t kNeighbours = 7;            ///< the nearest ones an animal minds (as starlings do)

glm::ivec3 cellAt(const glm::vec3& p, float size) { return glm::ivec3(glm::floor(p / size)); }

uint32_t hashCell(const glm::ivec3& c)
{
    return uint32_t(c.x) * 73856093u ^ uint32_t(c.y) * 19349663u ^ uint32_t(c.z) * 83492791u;
}

glm::vec3 limited(const glm::vec3& v, float longest)
{
    const float l = glm::length(v);
    return l > longest ? v * (longest / l) : v;
}

glm::vec3 normalizedOr(const glm::vec3& v, const glm::vec3& otherwise)
{
    const float l = glm::length(v);
    return l > 1e-5f ? v / l : otherwise;
}

/// Moves `value` towards `target`, `rate` of the way per second.
float eased(float value, float target, float rate, float dt) { return value + (target - value) * (1.0f - std::exp(-rate * dt)); }

} // namespace

glm::vec2 FlockSim::limits(const FlockSurroundings& s) const
{
    if (settings.habitat == FlockHabitat::Water) {
        const float low = s.low + settings.height.x, high = s.high - settings.height.y;
        const float middle = 0.5f * (s.low + s.high);
        return low < high ? glm::vec2(low, high) : glm::vec2(middle); // (too shallow for both: half way)
    }
    // Birds keep their height over the route, and never less than half of it over the ground.
    const float ground = s.low + 0.5f * std::max(settings.height.x, 1.0f);
    const float low = std::max(m_goal.y + settings.height.x, ground);
    return {low, std::max(m_goal.y + settings.height.y, low + 0.5f)};
}

void FlockSim::reset(uint32_t count, uint32_t seed, glm::vec2 scaleRange)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    m_time = unit(rng) * 100.0f;
    m_direction = 1.0f;
    const bool closed = route && route->closed();
    const float end = !route ? 0.0f : routeTo > routeFrom ? std::min(routeTo, route->length()) : route->length();
    m_along = settings.routeSpeed > 0.0f || closed ? routeFrom : 0.5f * (routeFrom + end);
    m_goalVelocity = glm::vec3(0.0f);
    if (route && !route->empty()) m_goal = route->at(m_along).position;
    glm::vec3 forward(0.0f, 0.0f, -1.0f);
    if (route && !route->empty()) forward = normalizedOr(route->at(m_along).tangent * glm::vec3(1.0f, 0.0f, 1.0f), forward);

    m_boids.assign(count, {});
    m_plans.resize(count);
    // Room for all of them at the distance they keep.
    const float cloud = std::max(settings.spread * 0.7f, 0.6f * settings.spacing * std::cbrt(float(count)));
    for (Boid& b : m_boids) {
        b.level = unit(rng);
        b.temper = unit(rng);
        b.scale = glm::mix(scaleRange.x, scaleRange.y, unit(rng));
        b.phase = unit(rng);
        b.timer = unit(rng) * 6.0f;
        // Somewhere open near the goal: try closer and closer to it.
        glm::vec3 p = m_goal;
        float radius = cloud;
        for (int attempt = 0; attempt < 8; ++attempt, radius *= 0.7f) {
            const float a = unit(rng) * glm::two_pi<float>(), r = std::sqrt(unit(rng)) * radius;
            p = m_goal + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
            const FlockSurroundings s = around(p);
            if (s.open && (settings.habitat == FlockHabitat::Air || s.high - s.low > settings.height.x + settings.height.y)) break;
        }
        if (surroundings || settings.habitat == FlockHabitat::Air) {
            const glm::vec2 y = limits(around(p));
            p.y = glm::mix(y.x, y.y, b.level);
        } else {
            p.y += (b.level - 0.5f) * cloud;
        }
        b.position = p;
        b.velocity = glm::angleAxis((unit(rng) - 0.5f) * 0.8f, glm::vec3(0.0f, 1.0f, 0.0f)) * forward * settings.cruiseSpeed;
        b.rotation = glm::quatLookAt(glm::normalize(b.velocity), glm::vec3(0.0f, 1.0f, 0.0f));
    }
}

glm::vec3 FlockSim::centre() const
{
    if (m_boids.empty()) return m_goal;
    glm::vec3 sum(0.0f);
    for (const Boid& b : m_boids) sum += b.position;
    return sum / float(m_boids.size());
}

void FlockSim::startle(const glm::vec3& from, float radius)
{
    for (Boid& b : m_boids) {
        const float d = glm::length(b.position - from);
        if (d >= radius) continue;
        b.fear = std::max(b.fear, 1.0f - 0.5f * d / radius);
        b.escape = normalizedOr((b.position - from) * glm::vec3(1.0f, 0.4f, 1.0f), normalizedOr(b.velocity, {0.0f, 0.0f, -1.0f}));
        if (settings.habitat == FlockHabitat::Air) b.escape = glm::normalize(b.escape + glm::vec3(0.0f, 0.8f, 0.0f)); // (up and away)
    }
}

void FlockSim::step(float dt, std::span<const FlockAlarm> alarms)
{
    if (dt <= 0.0f || m_boids.empty()) return;
    dt = std::min(dt, kMostCaughtUp);
    const int steps = std::max(1, int(std::ceil(dt / kLongestStep - 1e-3f)));
    for (int i = 0; i < steps; ++i) substep(dt / float(steps), alarms);
}

void FlockSim::moveGoal(float dt)
{
    if (!route || route->empty()) return;
    const float length = route->length();
    const float from = route->closed() ? 0.0f : std::clamp(routeFrom, 0.0f, length);
    const float to = route->closed() || routeTo <= from ? length : std::min(routeTo, length);
    m_along += settings.routeSpeed * m_direction * dt;
    if (route->closed()) {
        m_along = std::fmod(m_along + length, length);
    } else if (m_along > to || m_along < from) {
        m_direction = m_along > to ? -1.0f : 1.0f;
        m_along = std::clamp(m_along, from, to);
    }
    const SplinePath::Sample s = route->at(m_along);
    m_goal = s.position;
    m_goalVelocity = s.tangent * (settings.routeSpeed * m_direction);
}

void FlockSim::sortIntoCells()
{
    // Counting sort by cell hash: m_order[m_cellStart[h] .. m_cellStart[h + 1]) are the animals in cells of hash h.
    const size_t n = m_boids.size();
    size_t buckets = 16;
    while (buckets < n * 2) buckets *= 2;
    m_cellStart.assign(buckets + 1, 0);
    m_cellOf.resize(n);
    m_order.resize(n);
    for (size_t i = 0; i < n; ++i) {
        m_cellOf[i] = hashCell(cellAt(m_boids[i].position, settings.sight)) & uint32_t(buckets - 1);
        ++m_cellStart[m_cellOf[i] + 1];
    }
    for (size_t h = 0; h < buckets; ++h) m_cellStart[h + 1] += m_cellStart[h];
    for (size_t i = n; i-- > 0;) m_order[--m_cellStart[m_cellOf[i] + 1]] = uint32_t(i);
    // (now m_cellStart[h + 1] is where h begins: shift it back)
    for (size_t h = 0; h < buckets; ++h) m_cellStart[h] = m_cellStart[h + 1];
    m_cellStart[buckets] = uint32_t(n);
}

FlockSim::Plan FlockSim::plan(size_t index, std::span<const FlockAlarm> alarms) const
{
    const Boid& b = m_boids[index];
    const bool water = settings.habitat == FlockHabitat::Water;
    const glm::vec3 heading = normalizedOr(b.velocity, {0.0f, 0.0f, -1.0f});

    // --- Its nearest neighbours ------------------------------------------------------
    struct Near {
        float d2 = 1e30f;
        uint32_t index = 0;
    };
    std::array<Near, kNeighbours> near;
    size_t found = 0;
    const uint32_t mask = uint32_t(m_cellStart.size() - 2);
    const glm::ivec3 cell = cellAt(b.position, settings.sight);
    std::array<uint32_t, 27> seen; // (two cells can share a hash: look into it once)
    size_t seenCount = 0;
    for (int k = 0; k < 27; ++k) {
        const uint32_t h = hashCell(cell + glm::ivec3(k % 3 - 1, k / 3 % 3 - 1, k / 9 - 1)) & mask;
        if (std::find(seen.begin(), seen.begin() + long(seenCount), h) != seen.begin() + long(seenCount)) continue;
        seen[seenCount++] = h;
        for (uint32_t at = m_cellStart[h]; at < m_cellStart[h + 1]; ++at) {
            const uint32_t j = m_order[at];
            if (j == index) continue;
            const glm::vec3 d = m_boids[j].position - b.position;
            const float d2 = glm::dot(d, d);
            if (d2 > settings.sight * settings.sight) continue;
            if (found == kNeighbours && d2 >= near[found - 1].d2) continue;
            size_t slot = found < kNeighbours ? found++ : found - 1;
            for (; slot > 0 && near[slot - 1].d2 > d2; --slot) near[slot] = near[slot - 1];
            near[slot] = {d2, j};
        }
    }

    // --- The three rules -------------------------------------------------------------
    Plan out;
    out.fear = b.fear;
    out.escape = b.escape;
    glm::vec3 apart(0.0f), middle(0.0f), theirs(0.0f);
    for (size_t k = 0; k < found; ++k) {
        const Boid& o = m_boids[near[k].index];
        const float d = std::sqrt(near[k].d2);
        const float room = settings.spacing * 0.5f * (b.scale + o.scale);
        const glm::vec3 away = d > 1e-4f ? (b.position - o.position) / d : glm::vec3(b.temper - 0.5f, 0.1f, o.temper - 0.5f);
        if (d < room) apart += away * (1.0f - d / room) * 2.0f;
        middle += o.position;
        theirs += o.velocity;
        // Fright spreads from one to the next.
        if (o.fear > 0.5f && o.fear * 0.88f > out.fear) {
            out.fear = o.fear * 0.88f;
            out.escape = o.escape;
        }
    }
    glm::vec3 pull = limited(apart, 2.0f) * settings.separation;
    if (found > 0) {
        middle /= float(found);
        theirs /= float(found);
        pull += limited((middle - b.position) / settings.sight, 1.0f) * settings.cohesion;
        // (what it would do by itself against what they do. Not its own velocity: chasing that it swings to and fro.)
        const glm::vec3 alone = route ? m_goalVelocity - (water ? b.drift : glm::vec3(0.0f)) : heading * settings.cruiseSpeed;
        pull += limited((theirs - alone) / settings.cruiseSpeed, 1.0f) * (0.5f * settings.alignment);
    }

    // --- Its own way: two slow waves nobody else has ----------------------------------
    const float t = m_time * (0.5f + 0.4f * b.temper) + b.temper * 61.0f;
    const float slow = water ? 1.0f : 0.35f;
    const float yaw = 2.2f * std::sin(t * 0.7f * slow) + 1.3f * std::sin(t * 1.9f * slow + b.level * 9.0f);
    pull += (glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f)) * (heading * glm::vec3(1.0f, 0.2f, 1.0f))) * settings.wander;

    // --- The route -------------------------------------------------------------------
    const glm::vec3 toGoal = (m_goal - b.position) * glm::vec3(1.0f, 0.0f, 1.0f);
    const float far = glm::length(toGoal) / std::max(settings.spread, 0.01f);
    if (route) pull += normalizedOr(toGoal, glm::vec3(0.0f)) * (glm::smoothstep(0.4f, 1.4f, far) + std::min(std::max(far - 1.4f, 0.0f) * 0.5f, 2.0f));

    // --- Up and down: towards the height it likes, off the bed and the surface ---------
    const FlockSurroundings here = around(b.position);
    if (surroundings || !water) {
        glm::vec2 y = limits(here);
        if (!water) // (they climb slowly: a hill counts from four seconds away)
            for (const float seconds : {2.0f, 4.0f}) y = glm::max(y, limits(around(b.position + b.velocity * seconds)));
        const float range = std::max(y.y - y.x, 0.05f);
        const float likes = glm::mix(y.x, y.y, 0.1f + 0.8f * b.level);
        pull.y *= water ? 0.5f : 0.3f;
        pull.y += std::clamp((likes - b.position.y) / range, -1.5f, 1.5f) * (water ? 0.5f : 0.6f);
    }

    // --- Fear -----------------------------------------------------------------------
    for (const FlockAlarm& a : alarms) {
        const float reach = settings.fleeDistance * a.size;
        const glm::vec3 from = b.position - a.position;
        const float d = glm::length(from);
        if (reach <= 0.0f || d >= reach) continue;
        const float scare = std::min(1.0f, 1.6f * (1.0f - d / reach));
        if (scare < out.fear && glm::dot(out.escape, from) > 0.0f) continue;
        out.fear = std::max(scare, out.fear);
        // Away, each a little to its own side: the shoal opens around what comes.
        const glm::vec3 away = normalizedOr(from * glm::vec3(1.0f, water ? 0.4f : 0.6f, 1.0f), heading);
        out.escape = glm::angleAxis((b.temper - 0.5f) * 1.4f, glm::vec3(0.0f, 1.0f, 0.0f)) * away;
        if (!water) out.escape = glm::normalize(out.escape + glm::vec3(0.0f, 0.8f, 0.0f));
    }

    // The way over the ground it wants, then what it takes through the moving water.
    glm::vec3 want = (route ? m_goalVelocity : heading * settings.cruiseSpeed) + limited(pull, 2.5f) * settings.cruiseSpeed;
    const float bold = glm::smoothstep(0.0f, 0.6f, out.fear);
    want = glm::mix(want, out.escape * settings.burstSpeed * (0.75f + 0.25f * b.temper) + pull * settings.cruiseSpeed * 0.5f, bold);

    // --- Banks, shallows and hills ahead: turn back to the middle of the route ---------
    const float look = std::max(settings.bodyLength, glm::length(b.velocity) * (water ? 0.6f : 1.5f));
    const glm::vec3 ahead = b.position + heading * look;
    const FlockSurroundings there = around(ahead);
    const bool blocked = !there.open || (water && there.high - there.low < settings.height.x + settings.height.y + 0.05f);
    if (blocked) {
        glm::vec3 back = route ? m_goal : b.position - heading;
        if (route) {
            const SplinePath::Closest c = route->closest(b.position, 40.0f);
            if (std::isfinite(c.separation)) back = route->at(c.distance + look * m_direction).position;
        }
        want = normalizedOr((back - b.position) * glm::vec3(1.0f, 0.0f, 1.0f), -heading) * std::max(glm::length(want), settings.cruiseSpeed);
    }
    if (water) want -= glm::vec3(here.flow.x, 0.0f, here.flow.y) * 0.7f; // (slower below than at the surface)
    // Swimming slowly (drifting along, resting) it would turn to every small tug: it keeps heading as the others do,
    // the way they are going, and only slows down or slips aside.
    out.heading = want;
    if (water) {
        out.idle = std::clamp(1.0f - glm::length(want) / settings.cruiseSpeed, 0.0f, 1.0f);
        const glm::vec3 others = normalizedOr(theirs * glm::vec3(1.0f, 0.3f, 1.0f), heading);
        out.heading += normalizedOr(others + (route ? normalizedOr(m_goalVelocity, glm::vec3(0.0f)) : glm::vec3(0.0f)), heading) * (settings.cruiseSpeed * kKeepHeading * out.idle);
    }
    out.velocity = want;
    return out;
}

void FlockSim::move(Boid& b, const Plan& plan, float dt) const
{
    const bool water = settings.habitat == FlockHabitat::Water;
    b.fear = std::max(plan.fear - dt / std::max(settings.calmTime, 0.1f), 0.0f);
    b.escape = plan.escape;
    const float bold = glm::smoothstep(0.0f, 0.5f, b.fear);

    // --- Speed and heading: a body turns and speeds up only so fast --------------------
    const float slowest = settings.cruiseSpeed * (water ? 0.08f : 0.7f);
    const float fastest = glm::mix(settings.cruiseSpeed * (water ? 2.0f : 1.35f), settings.burstSpeed, bold);
    const glm::vec3 heading = normalizedOr(b.velocity, {0.0f, 0.0f, -1.0f});
    glm::vec3 wish = normalizedOr(plan.heading, heading);
    // No steeper than its kind goes.
    const float steepest = std::sin(glm::radians(glm::mix(water ? 25.0f : 20.0f, water ? 55.0f : 35.0f, bold)));
    if (std::abs(wish.y) > steepest) {
        const glm::vec3 flat = normalizedOr(glm::vec3(wish.x, 0.0f, wish.z), glm::vec3(heading.x, 0.0f, heading.z));
        wish = glm::normalize(flat * std::sqrt(1.0f - steepest * steepest) + glm::vec3(0.0f, std::copysign(steepest, wish.y), 0.0f));
    }
    const float speed = glm::length(b.velocity);
    const float wanted = std::clamp(glm::mix(glm::length(plan.velocity), glm::dot(plan.velocity, heading), plan.idle), slowest, fastest);
    const float quick = water ? glm::mix(1.5f, 9.0f, bold) : glm::mix(0.6f, 2.0f, bold); // (per second)
    const float newSpeed = eased(speed, wanted, quick, dt);

    const float most = glm::radians(settings.turnRate) * glm::mix(1.0f, water ? 3.0f : 1.5f, bold);
    // Round and up apart: turning back it swings round level, never over the top.
    const float pitch = std::asin(std::clamp(heading.y, -1.0f, 1.0f)), wishPitch = std::asin(std::clamp(wish.y, -1.0f, 1.0f));
    const float course = std::atan2(heading.x, heading.z);
    glm::vec2 left(std::remainder(std::atan2(wish.x, wish.z) - course, 2.0f * glm::pi<float>()), wishPitch - pitch);
    if (std::abs(left.x) > 2.8f) left.x = std::copysign(left.x, b.temper < 0.5f ? 1.0f : -1.0f); // (straight behind: each has its side)
    // (ease into the last few degrees: 4 times the angle per second)
    const float ease = std::min(glm::mix(4.0f, 12.0f, bold) * dt, 1.0f);
    const float yaw = std::clamp(left.x * ease, -most * dt, most * dt), climb = pitch + std::clamp(left.y * ease, -most * dt, most * dt);
    const glm::vec3 direction(std::sin(course + yaw) * std::cos(climb), std::sin(climb), std::cos(course + yaw) * std::cos(climb));
    b.yawRate = eased(b.yawRate, yaw / dt, water ? 8.0f : 2.5f, dt);
    b.velocity = direction * newSpeed;

    // --- Move, staying in the water or over the ground ---------------------------------
    const FlockSurroundings here = around(b.position);
    b.drift = water ? glm::vec3(here.flow.x, 0.0f, here.flow.y) * 0.7f : glm::vec3(0.0f);
    b.drift += (plan.velocity - direction * glm::dot(plan.velocity, direction)) * (0.6f * plan.idle);
    glm::vec3 next = b.position + (b.velocity + b.drift) * dt;
    FlockSurroundings there = around(next);
    if (!there.open) {
        // It would be on land: stay, unless it is there already (the terrain changed).
        next = here.open || !route ? b.position : route->closest(b.position, 1000.0f).position;
        there = around(next);
    }
    if (surroundings || !water) {
        const glm::vec2 y = limits(there);
        const float bounded = std::clamp(next.y, y.x, y.y);
        if (water) {
            next.y = eased(next.y, bounded, 6.0f, dt);
            const float girth = 0.12f * settings.bodyLength * b.scale; // (never through the bed or out of the water)
            if (there.high - there.low > 2.0f * girth) next.y = std::clamp(next.y, there.low + girth, there.high - girth);
        } else {
            next.y = std::max(eased(next.y, bounded, 0.25f, dt), there.low + 1.0f);
        }
    }
    b.position = next;

    // --- The body ------------------------------------------------------------------
    b.timer -= dt;
    float bank = 0.0f;
    if (water) {
        // Beats follow the speed; a turn curves the body into it and tips it over a little.
        const float pace = newSpeed / std::max(settings.cruiseSpeed, 0.01f);
        b.phase += settings.beatRate * std::clamp(std::pow(pace, 0.8f), 0.35f, 5.0f) / b.scale * dt;
        const float hurry = std::max(wanted - speed, 0.0f) / std::max(settings.cruiseSpeed, 0.01f);
        b.effort = eased(b.effort, std::clamp(0.3f + 0.35f * pace + 0.5f * hurry, 0.3f, 1.0f), 6.0f, dt);
        b.bend = eased(b.bend, std::clamp(-b.yawRate * 0.12f, -0.28f, 0.28f), 10.0f, dt);
        bank = std::clamp(-b.yawRate * 0.12f, -0.6f, 0.6f);
        // Now and then one rolls on its side for a moment and its flank flashes in the light.
        if (b.timer < 0.0f) bank += (b.level < 0.5f ? -0.9f : 0.9f) * std::sin(glm::pi<float>() * std::min(-b.timer / 0.6f, 1.0f));
        if (b.timer < -0.6f) b.timer = 5.0f + 14.0f * std::fmod(b.temper * 7.13f + m_time * 0.37f, 1.0f);
        b.bank = eased(b.bank, bank, 9.0f, dt);
    } else {
        // Bouts of flapping and gliding; always flapping when it climbs or hurries.
        if (b.timer < 0.0f) {
            b.gliding = !b.gliding;
            const float bout = 1.2f + 2.5f * std::fmod(b.temper * 5.77f + m_time * 0.31f, 1.0f);
            b.timer = b.gliding ? bout * settings.glide * 2.0f : bout * (1.0f - settings.glide) * 2.0f;
        }
        const bool works = !b.gliding || direction.y > 0.06f || b.fear > 0.05f || settings.glide <= 0.0f;
        b.effort = eased(b.effort, works ? std::clamp(0.72f + 1.5f * direction.y + 0.4f * b.fear, 0.4f, 1.0f) : 0.0f, works ? 5.0f : 3.0f, dt);
        // (a glide holds the wings at the end of the beat: the phase runs on while they still move)
        b.phase += settings.beatRate * (0.92f + 0.16f * b.temper) * (1.0f + 0.4f * b.fear) / std::sqrt(b.scale) * dt;
        bank = std::clamp(-std::atan(newSpeed * b.yawRate / 9.81f), -0.95f, 0.95f);
        b.bank = eased(b.bank, bank, 4.0f, dt);
    }
    b.phase -= std::floor(b.phase);
    const glm::vec3 up = std::abs(direction.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    b.rotation = glm::quatLookAt(direction, up) * glm::angleAxis(-b.bank, glm::vec3(0.0f, 0.0f, 1.0f));
}

void FlockSim::substep(float dt, std::span<const FlockAlarm> alarms)
{
    m_time += dt;
    moveGoal(dt);
    sortIntoCells();
    // Plan from where everyone was, then move everyone: the order doesn't matter.
    for (size_t i = 0; i < m_boids.size(); ++i) m_plans[i] = plan(i, alarms);
    for (size_t i = 0; i < m_boids.size(); ++i) move(m_boids[i], m_plans[i], dt);
}

} // namespace ve
