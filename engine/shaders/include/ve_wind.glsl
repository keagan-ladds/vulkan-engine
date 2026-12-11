// Wind sway for meshes (trees, bushes, reeds, flags on poles), used by
// standard.vert and shadow.vert so shadows sway with what casts them.
// Material params[10] (StandardMaterial::setWind):
//   x = sway: metres the mesh moves at `height` per m/s of wind (0 = off)
//   y = flutter: metres of fast small shaking per m/s at `height` (leaves)
//   z = height (m) where the sway is x; it grows with (h / height)^2 below
//       and above it, h = height above the object's origin (<= 0: 10 m)
//   w = which frame.globalParams slot holds the wind (xy direction, z m/s,
//       w gustiness 0..1; the effects module's SlotWind = 0)
// Bending keeps the base (y <= 0 in object space) still; each object gets
// its own phase from its position, so a forest doesn't move in lockstep.
#ifndef VE_WIND_GLSL
#define VE_WIND_GLSL

// The world-space offset of a vertex at object-space `local` of an object
// with matrix `model`, for material `m`, at time `t` (seconds; frame.time.x
// now, frame.time.x - frame.time.y last frame: motion vectors).
vec3 veWindOffsetAt(vec3 local, mat4 model, VeMaterial m, float t)
{
    vec4 p = m.params[10];
    if (p.x <= 0.0 && p.y <= 0.0) return vec3(0.0);
    vec4 wind = frame.globalParams[clamp(int(p.w), 0, 7)];
    float strength = wind.z;
    if (strength <= 0.0) return vec3(0.0);
    vec2 dir = length(wind.xy) > 1e-4 ? normalize(wind.xy) : vec2(1.0, 0.0);

    float refHeight = p.z > 0.0 ? p.z : 10.0;
    float h = max(local.y, 0.0) * length(model[1].xyz); // world-scaled height above the origin
    float f = h / refHeight;
    float bend = f * f;
    float phase = dot(model[3].xz, vec2(0.37, 0.71));
    // Slow sway around a lean (never back past upright), stronger in gusts.
    float gust = 1.0 + wind.w * 0.5 * sin(t * 0.43 + phase * 0.5);
    float sway = p.x * strength * bend * (0.75 + 0.25 * sin(t * 1.3 + phase)) * gust;
    vec3 offset = vec3(dir.x, 0.0, dir.y) * sway;
    // Bending shortens the height a little (an arc, not a shear).
    offset.y -= sway * sway / max(2.0 * h, 0.2);
    // Flutter: quick, small, out of phase per vertex (leaves), growing with height.
    if (p.y > 0.0) {
        vec3 w = (model * vec4(local, 1.0)).xyz;
        float fl = p.y * strength * f * sin(t * 6.5 + dot(w, vec3(1.7, 2.3, 1.1)));
        offset += vec3(fl * dir.y, fl * 0.5, -fl * dir.x);
    }
    return offset;
}

// The offset now (standard.vert, shadow.vert).
vec3 veWindOffset(vec3 local, mat4 model, VeMaterial m)
{
    return veWindOffsetAt(local, model, m, frame.time.x);
}

#endif
