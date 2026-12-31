#include "ve/render/ShadowSetup.hpp"
#include "ve/render/Renderer.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <vector>

namespace ve {

// The direction directional shadow maps are rendered from: the light's,
// snapped to shadowDirectionStep-degree steps of azimuth and elevation. A sun
// that moves every frame would otherwise re-rasterise every shadow edge from a
// slightly different angle each frame, and the edges' stair steps crawl
// (the whole scene seems to shimmer). Snapped, shadows stand still and move in
// small steps; lighting keeps the exact direction.
glm::vec3 ShadowSetup::shadowDirection(const glm::vec3& dir) const
{
    const float step = glm::radians(m_settings->shadowDirectionStep);
    if (step <= 0.0f) return dir;
    float elevation = std::asin(std::clamp(dir.y, -1.0f, 1.0f));
    if (std::abs(dir.y) > 0.9995f) return dir; // overhead: azimuth is meaningless
    float azimuth = std::atan2(dir.z, dir.x);
    elevation = std::round(elevation / step) * step;
    azimuth = std::round(azimuth / step) * step;
    return {std::cos(elevation) * std::cos(azimuth), std::sin(elevation), std::cos(elevation) * std::sin(azimuth)};
}

bool ShadowSetup::resting(const Kept& kept, const FrameData& frame, uint32_t interval, uint32_t turn)
{
    return kept.valid && interval > 1 && frame.frameNumber > kept.frame && frame.frameNumber - kept.frame < interval &&
           (frame.frameNumber + turn) % interval != 0;
}

namespace {

float cross2(const glm::vec2& a, const glm::vec2& b) { return a.x * b.y - a.y * b.x; }

// Four lines (xy = unit normal pointing inside, z = offset) around `points`,
// close to their convex hull: hull sides are dropped, the one that adds the
// least area first, until four are left. (xy = 0: no line, the points are flat.)
std::array<glm::vec3, 4> linesAround(std::vector<glm::vec2>& points)
{
    std::sort(points.begin(), points.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    std::vector<glm::vec2> hull(points.size() * 2); // (monotone chain, counter-clockwise)
    size_t n = 0;
    auto add = [&](const glm::vec2& p, size_t first) {
        while (n >= first + 2 && cross2(hull[n - 1] - hull[n - 2], p - hull[n - 1]) <= 1e-4f) --n;
        hull[n++] = p;
    };
    for (const glm::vec2& p : points) add(p, 0);
    const size_t upper = n - 1;
    for (size_t i = points.size() - 1; i-- > 0;) add(points[i], upper);
    hull.resize(n - 1);
    while (hull.size() > 4) {
        const size_t count = hull.size();
        float least = FLT_MAX;
        size_t drop = 0;
        glm::vec2 corner(0.0f);
        for (size_t i = 0; i < count; ++i) {
            // Side a-b goes: the sides before and after it meet beyond it.
            const glm::vec2 a = hull[i], b = hull[(i + 1) % count];
            const glm::vec2 before = a - hull[(i + count - 1) % count], after = b - hull[(i + 2) % count];
            const float turn = cross2(before, after);
            if (turn >= -1e-6f) continue; // (they don't)
            const glm::vec2 x = a + before * (cross2(b - a, after) / turn);
            const float area = std::abs(cross2(b - a, x - a));
            if (area < least) {
                least = area;
                drop = i;
                corner = x;
            }
        }
        if (least == FLT_MAX) break;
        hull[drop] = corner;
        hull.erase(hull.begin() + std::ptrdiff_t((drop + 1) % count));
    }
    std::array<glm::vec3, 4> lines{};
    if (hull.size() < 3 || hull.size() > 4) return lines;
    for (size_t i = 0; i < hull.size(); ++i) {
        const glm::vec2 a = hull[i], side = glm::normalize(hull[(i + 1) % hull.size()] - a);
        const glm::vec2 inside(-side.y, side.x);
        lines[i] = glm::vec3(inside, -glm::dot(inside, a));
    }
    return lines;
}

} // namespace

void ShadowSetup::buildCascades(FrameData& frame, float sceneTop, const glm::vec3& lightDir, uint32_t lightIndex,
                                uint32_t slot, GpuDirectionalLight& gpu)
{
    const RendererSettings& settings = *m_settings;
    const CameraData& cam = frame.camera;
    const uint32_t n = settings.cascadeCount;
    const float res = static_cast<float>(settings.directionalShadowResolution);
    const float nearP = cam.nearPlane;
    const float farP = std::min(cam.farPlane, settings.maxShadowDistance);
    const float lambda = settings.cascadeSplitLambda;
    const float casterMargin = 150.0f; // how far "behind" the cascade casters are captured

    const uint32_t baseView = slot * kMaxCascades;
    const uint32_t baseLayer = slot * n;
    const glm::vec3 up = std::abs(lightDir.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const float tanHalf = std::tan(cam.fovY * 0.5f);

    // (Rays hit surfaces outside the view, which look the cascades up too.)
    const bool viewOnly = settings.shadowViewOnly && !(m_canTrace && settings.rayTracing);
    int viewOnlyCascades = 0;

    float prevSplit = nearP;
    float prevBegin = 0.0f; // where the previous cascade's range starts (0 for the first, like the shader)
    for (uint32_t c = 0; c < n; ++c) {
        // "Practical split scheme": blend of logarithmic and uniform splits.
        const float p = static_cast<float>(c + 1) / static_cast<float>(n);
        const float logSplit = nearP * std::pow(farP / nearP, p);
        const float uniSplit = nearP + (farP - nearP) * p;
        const float split = lambda * logSplit + (1.0f - lambda) * uniSplit;

        // Corners of this slice of the camera frustum, in world space.
        glm::vec3 corners[8];
        int k = 0;
        // The shader blends the last 15% of each cascade into the next one, so
        // the next one must cover that band too (16%: a little slack).
        const float sliceStart = c == 0 ? nearP : std::max(nearP, prevSplit - (prevSplit - prevBegin) * 0.16f);
        for (float d : {sliceStart, split}) {
            const float h = tanHalf * d, w = h * cam.aspect;
            const glm::vec3 center = cam.position + cam.forward * d;
            for (float sx : {-1.0f, 1.0f}) {
                for (float sy : {-1.0f, 1.0f}) corners[k++] = center + cam.right * (w * sx) + cam.up * (h * sy);
            }
        }
        glm::vec3 centroid(0.0f);
        for (const auto& v : corners) centroid += v;
        centroid /= 8.0f;
        // A bounding *sphere* keeps the cascade size constant as the camera
        // rotates, which (with texel snapping below) stops shadow edges shimmering.
        float radius = 0.0f;
        for (const auto& v : corners) radius = std::max(radius, glm::length(v - centroid));
        // Cascades that are kept for a few frames: room for the camera to move.
        const uint32_t viewIndex = baseView + c;
        const bool far = c >= 2 && settings.shadowFarInterval > 1;
        if (far) radius *= 1.04f;
        radius = std::ceil(radius * 16.0f) / 16.0f;

        gpu.cascadeSplits[c] = split;
        prevBegin = c == 0 ? 0.0f : prevSplit;
        prevSplit = split;
        Kept& kept = m_kept[viewIndex];
        if (far && resting(kept, frame, settings.shadowFarInterval, c)) {
            bool covers = glm::dot(kept.lightDirection, lightDir) > 0.9999f; // (0.8 degrees: not another light)
            for (const glm::vec3& corner : corners) {
                const glm::vec4 at = kept.viewProj * glm::vec4(corner, 1.0f); // (orthographic: w = 1)
                covers = covers && std::abs(at.x) <= 1.0f && std::abs(at.y) <= 1.0f && at.z >= 0.0f && at.z <= 1.0f;
            }
            if (covers) {
                frame.lights->shadowViews[viewIndex] = kept.viewProj;
                gpu.cascadeTexel[c] = kept.texelSize;
                ++frame.keptShadowViews;
                continue;
            }
        }

        const glm::vec3 eye = centroid - lightDir * (radius + casterMargin);
        const glm::mat4 view = glm::lookAt(eye, centroid, up);
        glm::mat4 proj = glm::ortho(-radius, radius, -radius, radius, 0.0f, 2.0f * radius + casterMargin);

        // Texel snapping: move the projection so world origin lands exactly on a texel.
        glm::vec4 origin = proj * view * glm::vec4(0, 0, 0, 1);
        origin *= res * 0.5f;
        const glm::vec2 rounded = glm::round(glm::vec2(origin));
        const glm::vec2 offset = (rounded - glm::vec2(origin)) * (2.0f / res);
        proj[3][0] += offset.x;
        proj[3][1] += offset.y;

        const glm::mat4 vp = proj * view;
        frame.lights->shadowViews[viewIndex] = vp;
        ShadowView sv;
        sv.viewProj = vp;
        sv.texelSize = 2.0f * radius / res;
        sv.frustum = Frustum::fromMatrix(vp);
        // Directional shadow pipelines use depth clamp, so casters between the
        // sun and the cascade (beyond casterMargin, e.g. a distant mountain at
        // sunset) still land in the map at depth 0. Don't cull them by the near
        // plane.
        if (m_depthClamp) {
            // ...but only as far as a caster could still shadow this cascade:
            // going towards the sun, the ray from a receiver climbs sin(elevation)
            // per metre, so nothing further than (scene top - cascade bottom) /
            // sin(elevation) can reach down into it. With a low sun over a big
            // world this skips everything beyond the hills that matter.
            const float sinElevation = -lightDir.y;
            const float top = (sceneTop > -FLT_MAX ? sceneTop : centroid.y) + settings.shadowInstanceHeight;
            const float rise = std::max(top - (centroid.y - radius), 0.0f);
            // Near sunset that bound grows without limit, and everything towards
            // the sun is pancaked into every cascade (overdraw across whole
            // maps); shadowCasterReach caps it.
            float reach = std::max(settings.shadowCasterReach, casterMargin);
            if (sinElevation > 0.02f) reach = std::min(reach, std::max(rise / sinElevation, casterMargin));
            const glm::vec3 p0 = centroid - lightDir * (radius + reach);
            sv.frustum.planes[4] = glm::vec4(lightDir, -glm::dot(lightDir, p0));
        }
        if (viewOnly && !far && c + 1 < n) {
            // What is looked up lies in the slice, or is close to a surface
            // there: the ground that lights it (veGroundBounceVisibility: up to
            // 4.3 m away), a normal offset, the filter's texels.
            const float margin = 4.5f + 4.0f * sv.texelSize;
            std::vector<glm::vec2> seen;
            for (const glm::vec3& corner : corners) seen.emplace_back(view * glm::vec4(corner, 1.0f));
            const std::array<glm::vec3, 4> lines = linesAround(seen);
            // The view matrix's first two rows: a view space x or y as a plane in the world.
            const glm::vec4 x(view[0][0], view[1][0], view[2][0], view[3][0]), y(view[0][1], view[1][1], view[2][1], view[3][1]);
            for (size_t i = 0; i < lines.size(); ++i) {
                const glm::vec3 l = lines[i];
                if (l.x == 0.0f && l.y == 0.0f) continue;
                sv.frustum.planes[i] = l.x * x + l.y * y + glm::vec4(0.0f, 0.0f, 0.0f, l.z + margin);
                // The same line in clip space (orthographic, and as wide as it is high).
                const float scale = proj[0][0], flip = scale / proj[1][1];
                sv.outside[i] = glm::vec4(l.x, l.y * flip, (l.z + margin) * scale - l.x * proj[3][0] - l.y * flip * proj[3][1], 0.0f);
            }
            viewOnlyCascades = static_cast<int>(c) + 1;
        }
        sv.viewIndex = viewIndex;
        sv.layer = baseLayer + c;
        sv.lightIndex = lightIndex;
        sv.lightDirection = lightDir;
        sv.slice = {sliceStart, split};
        frame.shadowViews.push_back(sv);

        gpu.cascadeTexel[c] = sv.texelSize;
        kept = {true, frame.frameNumber, vp, cam.position, lightDir, sv.texelSize, 0.0f};
    }
    gpu.shadow = glm::ivec4(static_cast<int>(baseView), static_cast<int>(n), static_cast<int>(baseLayer), viewOnlyCascades);
}

void ShadowSetup::buildSkyView(FrameData& frame, float sceneTop)
{
    const RendererSettings& settings = *m_settings;
    frame.globals.skyVisibility = glm::vec4(0.0f);
    if (!settings.skyVisibility || settings.skyVisibilityStrength <= 0.0f || settings.skyVisibilityRange <= 0.0f) return;
    const CameraData& cam = frame.camera;
    const float res = static_cast<float>(settings.directionalShadowResolution);
    const float range = settings.skyVisibilityRange;
    const uint32_t layer = settings.maxShadowedDirectionalLights * settings.cascadeCount; // the layer after the cascades' (Renderer::createShadowMaps)
    auto describe = [&](float covered) {
        frame.globals.skyVisibility = glm::vec4(std::min(settings.skyVisibilityStrength, 1.0f), covered, static_cast<float>(layer),
                                                std::max(settings.skyVisibilityRadius, 0.1f));
    };
    const glm::vec3 moved = glm::abs(cam.position - m_keptSky.camera);
    const float aside = std::max(moved.x, moved.z);
    if (m_keptSky.range == range && aside < 1.0f && moved.y < 1.0f &&
        resting(m_keptSky, frame, settings.shadowFarInterval > 1 ? settings.shadowFarInterval * 2 : 1, 1)) {
        frame.lights->shadowViews[kSkyVisibilityView] = m_keptSky.viewProj;
        ++frame.keptShadowViews;
        describe(range - aside); // (what it still covers all around the camera)
        return;
    }
    // From above everything drawn (what is higher still lands in the map:
    // depth clamp) down to well below the camera.
    const float top = std::max(sceneTop > -FLT_MAX ? sceneTop + settings.shadowInstanceHeight : cam.position.y + 100.0f, cam.position.y + 20.0f);
    const float depth = top - (cam.position.y - range);
    const glm::vec3 eye(cam.position.x, top, cam.position.z);
    const glm::mat4 view = glm::lookAt(eye, eye - glm::vec3(0, 1, 0), glm::vec3(0, 0, -1));
    glm::mat4 proj = glm::ortho(-range, range, -range, range, 0.0f, depth);
    // Texel snapping (as the cascades): the map doesn't swim as the camera moves.
    glm::vec4 origin = proj * view * glm::vec4(0, 0, 0, 1);
    origin *= res * 0.5f;
    const glm::vec2 offset = (glm::round(glm::vec2(origin)) - glm::vec2(origin)) * (2.0f / res);
    proj[3][0] += offset.x;
    proj[3][1] += offset.y;

    const glm::mat4 vp = proj * view;
    frame.lights->shadowViews[kSkyVisibilityView] = vp;
    ShadowView sv;
    sv.viewProj = vp;
    sv.frustum = Frustum::fromMatrix(vp);
    if (m_depthClamp) {
        // Nothing overhead is too high to count: no near plane.
        sv.frustum.planes[4] = glm::vec4(0.0f, 0.0f, 0.0f, 1e30f);
    }
    sv.viewIndex = kSkyVisibilityView;
    sv.layer = layer;
    sv.sky = true;
    sv.texelSize = 2.0f * range / res;
    frame.shadowViews.push_back(sv);
    m_keptSky = {true, frame.frameNumber, vp, cam.position, glm::vec3(0.0f, -1.0f, 0.0f), sv.texelSize, range};
    describe(range);
}

void ShadowSetup::buildPointFaces(FrameData& frame, uint32_t lightIndex, uint32_t cube, GpuPointLight& gpu) const
{
    const glm::vec3 pos = glm::vec3(gpu.positionRange);
    const float range = gpu.positionRange.w;
    // Point light cube faces follow the directional cascades in LightBuffer::shadowViews.
    const uint32_t pointViewBase = kMaxDirectionalLights * kMaxCascades;
    const uint32_t firstView = pointViewBase + cube * 6;
    gpu.shadow = glm::ivec4(static_cast<int>(cube), static_cast<int>(firstView), 0, 0);
    // Standard cube-map face orientation (same as OpenGL; it also works
    // in Vulkan because both the projection and the lookup flip together).
    static const glm::vec3 dirs6[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const glm::vec3 ups6[6] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
    const glm::mat4 proj = glm::perspective(glm::radians(90.0f), 1.0f, 0.05f, range);
    // Spot lights: only the faces the cone reaches (a face spans 45 degrees
    // from its axis to an edge, ~55 to a corner).
    const bool spot = gpu.spot.w > -1.5f;
    const float coneAngle = spot ? std::acos(std::clamp(gpu.spot.w, -1.0f, 1.0f)) : 0.0f;
    for (uint32_t f = 0; f < 6; ++f) {
        if (spot) {
            const float axisAngle = std::acos(std::clamp(glm::dot(glm::vec3(gpu.spot), dirs6[f]), -1.0f, 1.0f));
            if (axisAngle > coneAngle + glm::radians(55.0f)) continue; // the cone can't reach this face
        }
        const glm::mat4 vp = proj * glm::lookAt(pos, pos + dirs6[f], ups6[f]);
        frame.lights->shadowViews[firstView + f] = vp;
        ShadowView sv;
        sv.viewProj = vp;
        sv.frustum = Frustum::fromMatrix(vp);
        sv.viewIndex = firstView + f;
        sv.layer = cube * 6 + f;
        sv.lightIndex = lightIndex;
        sv.point = true;
        sv.lightPosition = pos;
        sv.range = range;
        frame.shadowViews.push_back(sv);
    }
}

} // namespace ve
