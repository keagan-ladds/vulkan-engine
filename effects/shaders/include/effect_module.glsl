// The frame of a module's own compute shader: see effect_sprites.glsl.
#extension GL_GOOGLE_include_directive : require
#define VE_CUSTOM_PUSH_CONSTANTS
#include "ve.glsl"
#include "effect_sprites.glsl"

layout(local_size_x = 64) in;

layout(push_constant) uniform Push {
    uvec2 sprites;
    uvec2 emitters;
    uint emitter;
    uint used;
    float dt;
    float time;
    VFX_MODULE_PARAMS
} module_;

void module(inout VfxSprite p, VfxSprites e, float dt);

void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= module_.used) return;
    VfxSprites e = VfxSpritesList(module_.emitters).e[module_.emitter];
    VfxSpriteList list = VfxSpriteList(module_.sprites);
    VfxSprite p = list.s[e.ids.x + i];
    if (p.age >= p.life) return;
    module(p, e, module_.dt);
    list.s[e.ids.x + i] = p;
}
