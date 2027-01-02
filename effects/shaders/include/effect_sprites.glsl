// =============================================================================
// effect_sprites.glsl - the particles of effect files (vfx::SpritePool), as
// every shader that touches them sees them. C++ twins: vfx/EffectSprites.hpp
// (GpuSprites, launchSprite).
//
// A module of your own (vfx::EffectModule::shader) is a compute shader:
//
//   #version 460
//   #define VFX_MODULE_PARAMS vec4 pull;                  // EffectModule::shaderParams, vec4s
//   #include "effect_module.glsl"
//   void module(inout VfxSprite p, VfxSprites e, float dt) { p.velocity += module_.pull.xyz * dt; }
// =============================================================================
#ifndef EFFECT_SPRITES_GLSL
#define EFFECT_SPRITES_GLSL
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require

struct VfxSprite {
    vec3 position; float age;   // world; seconds since it was born
    vec3 velocity; float life;  // m/s; seconds it lives (age >= life: dead)
    uint seed;                  // its own random number (the top bits: VFX_STUCK, VFX_CUT)
    float size;                 // half its width before the curve over its life (m)
    float rotation;             // radians
    float spin;                 // radians/s
};
#define VFX_STUCK 0x80000000u   // it has come to rest on something
#define VFX_CUT 0x40000000u     // a ribbon starts with it: it isn't joined to the one before

struct VfxSprites {             // one layer of one playing effect
    vec4 rows[3];               // the effect's space -> world (turned and moved, not scaled)
    uvec4 ids;                  // first sprite, how many it has room for, seed, flags
    uvec4 look;                 // texture, look (VFX_LOOK_), facing (VFX_FACE_), pictures across | down << 8
    vec4 shape;                 // kind (VFX_SHAPE_), its half size (m)
    vec4 launch;                // speed from, to (m/s), cos of the spread, how much it goes outwards (0..1)
    vec4 direction;             // the effect's space; w = share of the effect's own motion it takes along
    vec4 life;                  // seconds from, to; size from, to (m)
    vec4 force;                 // acceleration (m/s^2); w = drag (1/s)
    vec4 air;                   // what the drag pulls it towards (m/s)
    vec4 churn;                 // turbulence: strength (m/s^2), 1 / size (1/m), how fast it changes (1/s)
    vec4 vortex;                // axis * strength (1/s^2, world); w = pull towards the axis (1/s^2)
    vec4 attract;               // a point (world); w = strength (m/s^2)
    vec4 collide;               // mode (VFX_HIT_), bounce, friction, 1 = the plane is water, and all they hit
    vec4 ground;                // a plane under the effect (normal, distance), for what the camera doesn't see; w >= 1e8: none
    vec4 motion;                // the effect's velocity (m/s); w = how many of its places have ever been filled
    vec4 draw;                  // stretch (s), soft edge (m), spin at most (radians/s), brightness
    vec4 surface;               // roughness, light through it (0..1), picture speed (1/s; 0 = once over its life), points it follows (VFX_SPRITES_FOLLOW)
    vec4 sizes[8];              // size over its life, 32 steps
    vec4 colors[32];            // colour over its life
};
#define VFX_LOOK_GLOW 0u
#define VFX_LOOK_LIT 1u
#define VFX_LOOK_LIQUID 2u
#define VFX_LOOK_FLAT 3u
#define VFX_FACE_CAMERA 0u
#define VFX_FACE_MOTION 1u
#define VFX_FACE_GROUND 2u
#define VFX_FACE_TUMBLE 3u
#define VFX_FACE_UPRIGHT 4u
#define VFX_SHAPE_POINT 0u
#define VFX_SHAPE_BALL 1u
#define VFX_SHAPE_BOX 2u
#define VFX_SHAPE_DISC 3u
#define VFX_HIT_NONE 0u
#define VFX_HIT_BOUNCE 1u
#define VFX_HIT_STICK 2u
#define VFX_HIT_DIE 3u
#define VFX_SPRITES_HOLLOW 1u   // (ids.w) only on the shape's surface
#define VFX_SPRITES_FOLLOW 2u   // born along the ways of moving points, one each in turn: number n follows point n % surface.w
#define VFX_SPRITES_RIBBON 4u   // and drawn as a band from each to the one its point left before it

#define VFX_SPRITES_BOX 8u      // direction = the mean velocity, launch = how far off it at most (world); shape = a ball's radius, half a box

struct VfxPoint { vec4 from, to; }; // one step of a moving point (world); from.w: 0 = it isn't there, 1 = it is, 2 = it has just begun

struct VfxLit { uint sun, lamps, lampDirection, ambient; }; // light on a sprite (effect_cull.comp): shared-exponent colours

layout(buffer_reference, std430, buffer_reference_align = 16) buffer VfxSpriteList { VfxSprite s[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VfxSpritesList { VfxSprites e[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) buffer VfxLitList { VfxLit l[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer VfxPoints { VfxPoint p[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) buffer VfxUints { uint v[]; };

uint vfxHash(uint v)
{
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float vfxNext(inout uint s)
{
    s = vfxHash(s);
    return float(s >> 8u) * (1.0 / 16777216.0);
}

// (By reference: a copy of a layer that is indexed would be a slow one.)
float vfxSizeOverLife(VfxSpritesList list, uint emitter, float t)
{
    float x = clamp(t, 0.0, 1.0) * 31.0;
    uint i = min(uint(x), 30u);
    return mix(list.e[emitter].sizes[i >> 2u][i & 3u], list.e[emitter].sizes[(i + 1u) >> 2u][(i + 1u) & 3u], x - float(i));
}
vec4 vfxColorOverLife(VfxSpritesList list, uint emitter, float t)
{
    float x = clamp(t, 0.0, 1.0) * 31.0;
    uint i = min(uint(x), 30u);
    return mix(list.e[emitter].colors[i], list.e[emitter].colors[i + 1u], x - float(i));
}

// The place of the particle that the same point left `rounds` later (below 0: earlier) than the one at `place`.
uint vfxAlong(VfxSprites e, uint place, int rounds)
{
    uint n = uint(e.surface.w) * uint(abs(rounds)) % e.ids.y;
    return (place + (rounds < 0 ? e.ids.y - n : n)) % e.ids.y;
}
// Whether a ribbon goes from the particle `a` to `b`, which its point left next.
bool vfxJoined(VfxSprite a, VfxSprite b) { return a.age < a.life && b.age < b.life && a.age >= b.age && (b.seed & VFX_CUT) == 0u; }

vec3 vfxToWorld(VfxSprites e, vec3 v) { return vec3(dot(e.rows[0].xyz, v), dot(e.rows[1].xyz, v), dot(e.rows[2].xyz, v)); }
#endif
