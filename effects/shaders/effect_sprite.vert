#version 460
// One particle of an effect file: six corners from gl_VertexIndex, the rest from its buffers.
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "effect_sprites.glsl"

layout(push_constant) uniform Push {
    uvec2 sprites;
    uvec2 emitters;
    uvec2 lit;
    uvec2 order;
    // (the rest is effect_sprite.frag's)
} pc;

layout(location = 0) out vec2 outCorner;            // -1..1 across it
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec3 outPosition;
layout(location = 3) out flat uint outEmitter;
layout(location = 4) out flat uint outSprite;
layout(location = 5) out flat vec3 outRight;        // its axes (world); their cross product faces the viewer
layout(location = 6) out flat vec3 outUp;
layout(location = 7) out flat vec2 outAge;          // seconds, share of its life
layout(location = 8) out flat uint outSeed;

mat3 tumbled(uint seed, float angle)
{
    uint s = seed;
    float h = vfxNext(s) * 2.0 - 1.0, a = vfxNext(s) * 6.2831853, w = sqrt(1.0 - h * h);
    vec3 k = vec3(cos(a) * w, h, sin(a) * w);
    float c = cos(angle), n = sin(angle);
    mat3 cross_ = mat3(0.0, k.z, -k.y, -k.z, 0.0, k.x, k.y, -k.x, 0.0);
    return mat3(c) + n * cross_ + (1.0 - c) * outerProduct(k, k);
}

// A band from where the point was to where it left this one, as wide at either end as the next piece begins.
void ribbon(VfxSprites e, VfxSprite p, uint emitter, uint at, vec2 c)
{
    VfxSpriteList list = VfxSpriteList(pc.sprites);
    uint place = at - e.ids.x, filled = uint(e.motion.w), ahead = vfxAlong(e, place, 1);
    VfxSprite a = list.s[e.ids.x + vfxAlong(e, place, -1)], end = c.y < 0.0 ? a : p;
    vec3 along = p.position - a.position;
    if (c.y < 0.0) {
        VfxSprite before = list.s[e.ids.x + vfxAlong(e, place, -2)];
        if (vfxJoined(before, a)) along = p.position - before.position;
    } else if (ahead < filled) {
        VfxSprite after = list.s[e.ids.x + ahead];
        if (vfxJoined(p, after)) along = after.position - a.position;
    }
    float t = end.age / end.life, size = end.size * vfxSizeOverLife(VfxSpritesList(pc.emitters), emitter, t);
    vec3 toCamera = normalize(frame.cameraPosition.xyz - end.position);
    vec3 right = cross(along, toCamera);
    float len = length(right);
    right = len > 1e-6 ? right / len : vec3(frame.view[0][0], frame.view[1][0], frame.view[2][0]);
    vec3 world = end.position + right * (c.x * size);
    outCorner = vec2(c.x, 0.0);
    outColor = vfxColorOverLife(VfxSpritesList(pc.emitters), emitter, t);
    outPosition = world;
    outEmitter = emitter;
    outSprite = at;
    outRight = right;
    outUp = cross(toCamera, right);
    outAge = vec2(end.age, t);
    outSeed = p.seed & ~(VFX_STUCK | VFX_CUT);
    gl_Position = frame.viewProj * vec4(world, 1.0);
}

void main()
{
    const vec2 corners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[gl_VertexIndex];
    uint entry = VfxUints(pc.order).v[gl_InstanceIndex];
    uint at = entry & 0x3FFFFu, emitter = entry >> 18;
    VfxSprite p = VfxSpriteList(pc.sprites).s[at];
    VfxSprites e = VfxSpritesList(pc.emitters).e[emitter];
    if ((e.ids.w & VFX_SPRITES_RIBBON) != 0u) {
        ribbon(e, p, emitter, at, c);
        return;
    }
    float t = p.age / p.life;
    float size = p.size * vfxSizeOverLife(VfxSpritesList(pc.emitters), emitter, t);

    vec3 right = vec3(frame.view[0][0], frame.view[1][0], frame.view[2][0]);
    vec3 up = vec3(frame.view[0][1], frame.view[1][1], frame.view[2][1]);
    vec3 toCamera = normalize(frame.cameraPosition.xyz - p.position);
    float along = size;
    if (e.look.z == VFX_FACE_MOTION) {
        vec3 streak = p.velocity * e.draw.x;
        float len = length(streak);
        if (len > 1e-4) {
            up = streak / len;
            right = cross(up, toCamera);
            float seen = length(right); // (coming straight at the eye it is as short as it is wide)
            right = seen > 1e-3 ? right / seen : normalize(cross(up, abs(up.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0)));
            along = size + 0.5 * len;
        }
    } else if (e.look.z == VFX_FACE_UPRIGHT) {
        // It stands on its place, and leans the way it moves.
        up = normalize(vec3(0.0, 1.0, 0.0) + vec3(p.velocity.x, 0.0, p.velocity.z) * e.draw.x);
        right = cross(up, toCamera);
        float seen = length(right);
        right = seen > 1e-3 ? right / seen : vec3(1.0, 0.0, 0.0);
        if ((p.seed & 1u) != 0u) c.x = -c.x; // (half of them mirrored: below, the picture stays as it is)
        p.position += up * size;
    } else if (e.look.z == VFX_FACE_TUMBLE) {
        mat3 m = tumbled(p.seed & ~(VFX_STUCK | VFX_CUT), p.rotation);
        right = m[0];
        up = m[1];
    } else {
        if (e.look.z == VFX_FACE_GROUND) {
            vec3 n = vfxToWorld(e, vec3(0, 1, 0));
            right = normalize(abs(n.y) < 0.9 ? cross(vec3(0, 1, 0), n) : cross(n, vec3(0, 0, 1)));
            up = cross(n, right);
        }
        float s = sin(p.rotation), co = cos(p.rotation);
        vec3 r = right * co + up * s;
        up = up * co - right * s;
        right = r;
    }
    vec3 world = p.position + right * (c.x * size) + up * (c.y * along);
    outCorner = corners[gl_VertexIndex];
    outColor = vfxColorOverLife(VfxSpritesList(pc.emitters), emitter, t);
    outPosition = world;
    outEmitter = emitter;
    outSprite = at;
    outRight = right;
    outUp = up;
    outAge = vec2(p.age, t);
    outSeed = p.seed & ~(VFX_STUCK | VFX_CUT);
    gl_Position = frame.viewProj * vec4(world, 1.0);
}
