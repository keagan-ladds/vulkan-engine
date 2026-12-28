// Swimming and flapping for animals drawn as GPU instances (ve::Flock), without
// a skeleton: creature.vert, creature_shadow.vert and velocity_creature.vert
// pose the mesh with it, so its shadow and motion vectors move along.
//
// The mesh looks down -Z, +Y up, at rest: a fish straight, a bird with its
// wings spread level along X. Material parameters (Flock sets them):
//   params[10].x = 1 swims, 2 flies (0: the mesh as it is)
//   swims: params[10].y = z of the nose, .z = z of the tail tip (m),
//          .w = how far the tail tip swings to either side (of the body's length)
//   flies: params[10].y = x of the shoulder, .z = x of the wrist (m),
//          .w = how far the wings swing up and down (radians)
//          params[14].x = how far the wings are raised in a glide (radians)
// Per instance (InstanceGroup::setCustom):
//   x = phase of the beat in turns (it may wrap), y = effort: 0 drifts or
//   glides .. 1 full beats, z = bend of the body in a turn (fish: how far the
//   tail tip is off to the right, of the body's length), w = brightness
#ifndef VE_CREATURE_GLSL
#define VE_CREATURE_GLSL

// Moves object-space position p, normal n and tangent t of a creature with
// material m into the pose of `custom` (see above).
void veCreaturePose(VeMaterial m, vec4 custom, inout vec3 p, inout vec3 n, inout vec3 t)
{
    vec4 c = m.params[10];
    float turn = custom.x * 6.2831853;
    if (c.x < 0.5) return;
    if (c.x < 1.5) {
        // A wave runs down the body and grows towards the tail; the head only
        // swings a little against it. Cross-sections turn with the curve.
        float len = max(c.z - c.y, 1e-3);
        float s = clamp((p.z - c.y) / len, 0.0, 1.0);
        const float waves = 6.2831853 * 0.95; // (body lengths per wave, about one)
        float grow = 0.2 - 0.825 * s + 1.625 * s * s, growSlope = -0.825 + 3.25 * s;
        float a = c.w * custom.y, w = waves * s - turn;
        float back = max(s - 0.3, 0.0);
        float off = len * (a * grow * sin(w) + custom.z * 2.04 * back * back);
        float slope = a * (growSlope * sin(w) + grow * waves * cos(w)) + custom.z * 4.08 * back;
        vec2 along = normalize(vec2(slope, 1.0)); // (x, z)
        mat2 r = mat2(along.y, -along.x, along.x, along.y); // x -> across the curve, z -> along it
        p = vec3(off + p.x * along.y, p.y, p.z - p.x * along.x);
        n.xz = r * n.xz;
        t.xz = r * t.xz;
        return;
    }
    // Wings: the arm swings at the shoulder, the hand follows late from the
    // wrist, and folds on the way up (the air is only pushed on the way down).
    float side = p.x < 0.0 ? -1.0 : 1.0;
    float r = abs(p.x) - c.y;
    float effort = custom.y;
    float heave = -0.10 * c.z * effort * sin(turn); // the body rides against the wings
    if (r > 0.0) {
        float armLength = max(c.z - c.y, 1e-3);
        const float soft = 0.25; // (of the arm: the wrist bends over a stretch, not at a line)
        float over = (r - armLength) / (soft * armLength);
        float hand = soft * armLength * (over > 8.0 ? over : log(1.0 + exp(over)));
        float arm = r - hand;
        float rising = max(cos(turn), 0.0) * effort;
        float armAngle = m.params[14].x + c.w * effort * sin(turn);
        float handAngle = m.params[14].x * 0.5 + c.w * effort * 1.2 * sin(turn - 0.9) - 0.75 * rising;
        // (feathers behind the bone follow it: only x and y turn, about the bone's own line)
        float k = clamp(hand / max(0.6 * armLength, 1e-3), 0.0, 1.0);
        float angle = mix(armAngle, handAngle, k);
        float cs = cos(angle), sn = sin(angle);
        float height = p.y;
        p.x = c.y + arm * cos(armAngle) + hand * cos(handAngle) - height * sn;
        p.y = arm * sin(armAngle) + hand * sin(handAngle) + height * cs;
        p.z += hand * 0.45 * rising; // swept back as it folds
        p.x *= side;
        n.x *= side; t.x *= side;
        n.xy = vec2(n.x * cs - n.y * sn, n.x * sn + n.y * cs);
        t.xy = vec2(t.x * cs - t.y * sn, t.x * sn + t.y * cs);
        n.x *= side; t.x *= side;
    }
    p.y += heave;
}

#endif
