// =============================================================================
// ve_impostor.glsl - shared math for octahedral impostors (baking + rendering).
//
// An impostor atlas holds N x N "frames": pictures of the object taken from
// directions spread over the upper hemisphere. Frame (i, j) looks FROM
// direction hemiOctDecode((i, j) / (N - 1)) towards the object's centre with an
// orthographic camera that exactly frames its bounding sphere.
// !!! Must match Impostor.cpp (the C++ baker uses the same conventions). !!!
// =============================================================================
#ifndef VE_IMPOSTOR_GLSL
#define VE_IMPOSTOR_GLSL

// Hemi-octahedral mapping: unit direction with y >= 0  <->  [0,1]^2.
vec2 veHemiOctEncode(vec3 d)
{
    d /= abs(d.x) + abs(d.y) + abs(d.z);
    return vec2(d.x + d.z, d.x - d.z) * 0.5 + 0.5;
}

vec3 veHemiOctDecode(vec2 uv)
{
    vec2 f = uv * 2.0 - 1.0;
    vec3 d = vec3((f.x + f.y) * 0.5, 0.0, (f.x - f.y) * 0.5);
    d.y = 1.0 - abs(d.x) - abs(d.z);
    return normalize(d);
}

// Camera basis of the frame that looks from direction `d` (right, up).
void veImpostorBasis(vec3 d, out vec3 right, out vec3 up)
{
    right = abs(d.y) < 0.999 ? normalize(cross(vec3(0.0, 1.0, 0.0), d)) : vec3(1.0, 0.0, 0.0);
    up = cross(d, right);
}

// Frame `frame`'s view direction (towards the camera) and camera axes, object space.
void veImpostorFrameBasis(ivec2 frame, float N, out vec3 d, out vec3 right, out vec3 up)
{
    d = veHemiOctDecode(vec2(frame) / (N - 1.0));
    veImpostorBasis(d, right, up);
}

// The normal-atlas texel `texel` of frame (d, right, up) back in object space
// (see impostor_bake.frag): rg hold x / y in the frame's axes scaled by the
// coverage `coverage` (blended with empty texels), z faces the frame camera.
vec3 veImpostorNormal(vec4 texel, float coverage, vec3 d, vec3 right, vec3 up)
{
    vec2 xy = (texel.xy * 2.0 - 1.0) / max(coverage, 1e-4);
    float len2 = dot(xy, xy);
    if (len2 > 1.0) xy *= inversesqrt(len2);
    float z = sqrt(max(1.0 - dot(xy, xy), 0.0));
    return right * xy.x + up * xy.y + d * z;
}

// Atlas UV where the ray (o + t * dir) hits frame `frame` (integer grid coords),
// in object space; `inside` is false if it misses the frame. `frameUV` is the
// unclamped position within the frame (0..1 inside): it varies smoothly across
// the screen, so its derivatives / N are the right texture gradients (the
// atlas UV jumps at frame borders).
vec2 veImpostorFrameUV(ivec2 frame, float N, vec3 o, vec3 dir, vec3 centre, float radius, out bool inside,
                       out vec2 frameUV)
{
    vec3 d = veHemiOctDecode(vec2(frame) / (N - 1.0));
    vec3 right, up;
    veImpostorBasis(d, right, up);
    float denom = dot(dir, d);
    float t = abs(denom) > 1e-5 ? dot(centre - o, d) / denom : 0.0;
    vec3 local = o + dir * t - centre;
    vec2 uv = 0.5 + 0.5 * vec2(dot(local, right), dot(local, up)) / radius;
    inside = all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
    frameUV = uv;
    return (vec2(frame) + clamp(uv, 0.0, 1.0)) / N;
}

vec2 veImpostorFrameUV(ivec2 frame, float N, vec3 o, vec3 dir, vec3 centre, float radius, out bool inside)
{
    vec2 frameUV;
    return veImpostorFrameUV(frame, N, o, dir, centre, radius, inside, frameUV);
}

// The three frames around view direction `v` (object space, y clamped >= 0)
// with barycentric weights.
void veImpostorFrames(vec3 v, float N, out ivec2 f0, out ivec2 f1, out ivec2 f2, out vec3 w)
{
    vec2 g = veHemiOctEncode(v) * (N - 1.0);
    vec2 base = floor(g);
    vec2 t = g - base;
    ivec2 b = ivec2(base);
    int maxIndex = int(N) - 1;
    if (t.x + t.y < 1.0) {
        f0 = b;
        f1 = b + ivec2(1, 0);
        f2 = b + ivec2(0, 1);
        w = vec3(1.0 - t.x - t.y, t.x, t.y);
    } else {
        f0 = b + ivec2(1, 1);
        f1 = b + ivec2(1, 0);
        f2 = b + ivec2(0, 1);
        w = vec3(t.x + t.y - 1.0, 1.0 - t.y, 1.0 - t.x);
    }
    f0 = clamp(f0, ivec2(0), ivec2(maxIndex));
    f1 = clamp(f1, ivec2(0), ivec2(maxIndex));
    f2 = clamp(f2, ivec2(0), ivec2(maxIndex));
}

// ---- Tight cards (strips) --------------------------------------------------------
// Instead of the whole square around the bounding sphere, an impostor is drawn
// as a strip of VE_IMPOSTOR_STRIP_BANDS rows, each only as wide as what the
// blended frames can show there (most of the square is empty around a tree).
//
// The outline texture (material textures[2], RGBA8, Impostor.cpp) says where
// each frame can be opaque: one column per frame (j * N + i), and per mip level
// m (cumulative: mips 0..m) a block of VE_IMPOSTOR_OUTLINE_TEXELS rows:
//   row 0: (ymin, ymax, xmin, xmax), the frame-uv box (empty: ymin > ymax);
//   rows 1..: two bands each, (xmin, xmax) of band 2k and 2k + 1, the bands
//   splitting [ymin, ymax] into VE_IMPOSTOR_OUTLINE_BANDS equal rows.
// Texels that can't pass the alpha test at that mip (with bilinear filtering)
// are left out, so the strip covers every pixel the full card would keep.
// !!! The constants and layout must match Impostor.cpp. !!!
#define VE_IMPOSTOR_STRIP_BANDS 8
#define VE_IMPOSTOR_OUTLINE_BANDS 8
#define VE_IMPOSTOR_OUTLINE_TEXELS (1 + VE_IMPOSTOR_OUTLINE_BANDS / 2)

#ifdef VE_IMPOSTOR_STRIP
// Projects points of one frame's plane onto the card plane: perspective from
// the camera, or orthographic along the card's normal (shadow maps).
struct VeImpostorProjector {
    vec3 q0, qx, qy; // card (right, up, forward) components of the frame point at uv 0, and per unit of u / v
    vec3 eye;        // the camera's (right, up, forward) components, relative to the centre (units of radius)
    bool ortho;
};

VeImpostorProjector veImpostorProjector(vec3 frameRight, vec3 frameUp, vec3 cardRight, vec3 cardUp, vec3 cardForward,
                                        vec3 eye, bool ortho)
{
    VeImpostorProjector p;
    mat3 card = transpose(mat3(cardRight, cardUp, cardForward)); // object -> card components
    p.qx = card * frameRight * 2.0;
    p.qy = card * frameUp * 2.0;
    p.q0 = -0.5 * (p.qx + p.qy);
    p.eye = card * eye;
    p.ortho = ortho;
    return p;
}

// Card coordinates (units of radius) of the frame point at frame uv `uv`.
vec2 veImpostorProject(VeImpostorProjector p, vec2 uv)
{
    vec3 q = p.q0 + p.qx * uv.x + p.qy * uv.y;
    if (p.ortho) return q.xy;
    // Where the ray from the eye through q crosses the card plane (forward = 0).
    float t = -p.eye.z / max(q.z - p.eye.z, 1e-4);
    return p.eye.xy + (q.xy - p.eye.xy) * t;
}

// The card-coordinate box of the frame-uv rectangle lo..hi (a perspective
// projection of a rectangle stays convex: its corners bound it).
void veImpostorProjectBox(VeImpostorProjector p, vec2 lo, vec2 hi, out vec2 bmin, out vec2 bmax)
{
    vec2 a = veImpostorProject(p, lo), b = veImpostorProject(p, vec2(hi.x, lo.y));
    vec2 c = veImpostorProject(p, hi), d = veImpostorProject(p, vec2(lo.x, hi.y));
    bmin = min(min(a, b), min(c, d));
    bmax = max(max(a, b), max(c, d));
}

// One strip vertex in card coordinates (units of radius; the full card is
// -1..1): row `band` (0 = bottom), `side` 0 = left / 1 = right, `top` 0 = the
// row's bottom edge / 1 = its top. `frames` / `weights`: the frames blended
// (weight 0 = unused); `card*` the card's axes and `eye` the camera relative
// to the centre (units of radius), all in object space; `mip`: the coarsest
// atlas mip the fragments may sample. Without an outline (`outline` invalid)
// or with the camera too close for the projection, the full card.
vec2 veImpostorStripVertex(uint outline, int mip, float N, ivec2 frames[3], vec3 weights, int band, int side, int top,
                           vec3 cardRight, vec3 cardUp, vec3 cardForward, vec3 eye, bool ortho)
{
    vec2 full = vec2(side == 0 ? -1.0 : 1.0, -1.0 + 2.0 * float(band + top) / float(VE_IMPOSTOR_STRIP_BANDS));
    if (outline == 0xFFFFFFFFu || (!ortho && dot(eye, cardForward) > -2.0)) return full;
    int row0 = mip * VE_IMPOSTOR_OUTLINE_TEXELS;
    VeImpostorProjector proj[3];
    vec4 box[3];
    // The strip's height: the frames' boxes, projected.
    vec2 lo = vec2(1e9), hi = vec2(-1e9);
    for (int k = 0; k < 3; ++k) {
        box[k] = vec4(1.0, 0.0, 1.0, 0.0);
        if (weights[k] <= 0.0) continue;
        box[k] = texelFetch(veTextures[nonuniformEXT(outline)], ivec2(frames[k].y * int(N) + frames[k].x, row0), 0);
        if (box[k].x > box[k].y) continue; // nothing in this frame
        vec3 d, r, u;
        veImpostorFrameBasis(frames[k], N, d, r, u);
        proj[k] = veImpostorProjector(r, u, cardRight, cardUp, cardForward, eye, ortho);
        vec2 bmin, bmax;
        veImpostorProjectBox(proj[k], box[k].zx, box[k].wy, bmin, bmax);
        lo = min(lo, bmin);
        hi = max(hi, bmax);
    }
    if (lo.y > hi.y) return vec2(0.0); // nothing at all: every vertex in one point
    float v0 = mix(lo.y, hi.y, float(band) / float(VE_IMPOSTOR_STRIP_BANDS));
    float v1 = mix(lo.y, hi.y, float(band + 1) / float(VE_IMPOSTOR_STRIP_BANDS));
    // The row's width: every frame band whose projection reaches into it.
    float umin = 1e9, umax = -1e9;
    for (int k = 0; k < 3; ++k) {
        if (weights[k] <= 0.0 || box[k].x > box[k].y) continue;
        int column = frames[k].y * int(N) + frames[k].x;
        for (int b = 0; b < VE_IMPOSTOR_OUTLINE_BANDS; b += 2) {
            vec4 xs = texelFetch(veTextures[nonuniformEXT(outline)], ivec2(column, row0 + 1 + b / 2), 0);
            for (int h = 0; h < 2; ++h) {
                vec2 x = h == 0 ? xs.xy : xs.zw;
                if (x.x > x.y) continue; // an empty band
                float y0 = mix(box[k].x, box[k].y, float(b + h) / float(VE_IMPOSTOR_OUTLINE_BANDS));
                float y1 = mix(box[k].x, box[k].y, float(b + h + 1) / float(VE_IMPOSTOR_OUTLINE_BANDS));
                vec2 bmin, bmax;
                veImpostorProjectBox(proj[k], vec2(x.x, y0), vec2(x.y, y1), bmin, bmax);
                if (bmin.y <= v1 && bmax.y >= v0) {
                    umin = min(umin, bmin.x);
                    umax = max(umax, bmax.x);
                }
            }
        }
    }
    if (umin > umax) return vec2(lo.x, v0); // an empty row: no area
    return vec2(side == 0 ? umin : umax, top == 0 ? v0 : v1);
}

// The strip vertex's row, side and top from its mesh uv (Impostor.cpp:
// uv.x = side + 2 * top, uv.y = row).
void veImpostorStripCorner(vec2 uv, out int band, out int side, out int top)
{
    int corner = int(round(uv.x));
    band = int(round(uv.y));
    side = corner & 1;
    top = corner >> 1;
}
#endif // VE_IMPOSTOR_STRIP

#endif // VE_IMPOSTOR_GLSL
