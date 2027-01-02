// =============================================================================
// ve_grass_light.glsl - what GrassPass fragment shaders share (fragment stage).
// =============================================================================
#ifndef VE_GRASS_LIGHT_GLSL
#define VE_GRASS_LIGHT_GLSL

#include "ve_lighting.glsl"
#include "ve_ground.glsl"

// Whether the field's shadows are in the sun's shadow map at `worldPos` (1), not (0) or fading out (between).
float veGrassShadowMapped(VeMaterial m, VeDirectionalLight L, vec3 worldPos)
{
    float mapped = 0.0;
    float reach = m.params[5].w;
    if (reach > 0.0 && L.shadow.x >= 0) {
        float viewDepth = dot(worldPos - frame.cameraPosition.xyz, frame.cameraForward.xyz);
        int c = veCascadeIndex(L, viewDepth);
        if (c >= 0) {
            // (As veCascadedShadow reads the map: a cascade blends into the next over its last part, the last one fades out.)
            float fine = m.params[6].w;
            float next = c + 1 < L.shadow.y && L.cascadeTexel[c + 1] <= fine ? 1.0 : 0.0;
            float begin = c > 0 ? L.cascadeSplits[c - 1] : 0.0;
            float end = L.cascadeSplits[c];
            float t = clamp((viewDepth - (end - (end - begin) * 0.15)) / max((end - begin) * 0.15, 1e-4), 0.0, 1.0);
            mapped = mix(L.cascadeTexel[c] <= fine ? 1.0 : 0.0, next, t * t * (3.0 - 2.0 * t));
            mapped *= 1.0 - smoothstep(0.8 * reach, reach, distance(worldPos.xz, frame.cameraPosition.xz));
        }
    }
    return mapped;
}

// A field's own shade (GrassDesc::selfShade), as a value for
// VeSurface::microShadow. Grass is drawn into the sun's cascades near the
// camera only (GrassDesc::shadowDistance, and no cascade coarser than
// shadowMaxTexel). Further out every clump would stand in full sun from foot
// to tip, and a field reads as a flat, bright sheet. There a clump is taken to
// stand among its neighbours as a stone stands in a pit: its tip sees the
// whole sky, its foot a cone that narrows with `shade` (inShade from
// grass_field.vert: selfShade x the field's density at the clump), and a sun
// lower than the cone's rim is hidden (veMicroShadow). So the shade deepens
// towards the foot, in dense patches and as the sun sinks, and is gone at noon.
// It also depends on where the field is seen from: with the sun behind the
// viewer the lit sides are what shows, across the sun's direction and against
// it the shaded ones.
// Returns 0 where the clump's real shadows are in the shadow map.
// `tip`: 0 at the root .. 1 at the tip. `worldPos`: the fragment.
float veGrassSelfShade(VeMaterial m, float shade, float tip, vec3 worldPos)
{
    if (shade <= 0.0 || frame.lightCounts.x == 0u) return 0.0;
    VeDirectionalLight L = lights.directional[0];
    float mapped = veGrassShadowMapped(m, L, worldPos);
    vec3 toViewer = normalize(frame.cameraPosition.xyz - worldPos);
    float seen = clamp(1.0 - dot(toViewer, -L.direction.xyz), 0.0, 1.0);
    return shade * seen * (1.0 - mapped) * (1.0 - clamp(tip, 0.0, 1.0));
}

// What the sun adds to veEvaluateLighting's result for grass, which lights it
// as if it faced the sky:
// - GrassDesc::bladeLight (params[9].y): blades stand upright, so a level sun
//   that barely lights the ground strikes them square. A blade is a thin
//   ribbon: it reflects the sun to the side it shines on and lets it through,
//   yellower, to the other. `face` is the ribbon's normal (its sign doesn't
//   matter) and `faceKnown` how far to trust it; for the rest the mean over
//   ribbons facing every way is taken (the closed form below). The light
//   reaches a point through the field in front of it: the lower the sun, the
//   longer that way (Beer-Lambert), so tips glow over a dark foot.
// - GrassDesc::backlight (params[9].x): the glow around the sun's direction.
// `s`, `sunShadow`: as given to and returned by veEvaluateLighting (< 0: not taken yet).
vec3 veGrassSun(VeMaterial m, VeSurface s, vec3 face, float faceKnown, float tip, float shade, float sunShadow)
{
    if (frame.lightCounts.x == 0u) return vec3(0.0);
    VeDirectionalLight L = lights.directional[0];
    vec3 l = -L.direction.xyz;
    vec3 V = normalize(frame.cameraPosition.xyz - s.position);
    float back = pow(clamp(-dot(V, l), 0.0, 1.0), 6.0);
    float blades = l.y > -0.05 ? m.params[9].y : 0.0;
    if (back <= 0.0 && blades <= 0.0) return vec3(0.0);
    if (sunShadow < 0.0) {
        float viewDepth = dot(s.position - frame.cameraPosition.xyz, frame.cameraForward.xyz);
        sunShadow = veDirectionalShadow(0u, s.position, s.normal, viewDepth);
    }
    if (sunShadow <= 0.0) return vec3(0.0);
    float skyward = veMicroShadow(s.microShadow, l.y);
    vec3 color = s.albedo * (back * tip * 0.12 * m.params[9].x * skyward);
    if (blades > 0.0) {
        float level = sqrt(max(1.0 - l.y * l.y, 0.0)); // how square the sun is to an upright blade
        // Ribbons of every heading, seen from V: what of the sun they reflect and what they let through to us.
        float cosine = clamp(dot(normalize(l.xz + vec2(1e-5, 0.0)), normalize(V.xz + vec2(1e-5, 0.0))), -1.0, 1.0);
        float angle = acos(cosine), sine = sqrt(1.0 - cosine * cosine);
        vec2 lit = vec2(sine + (VE_PI - angle) * cosine, sine - angle * cosine) * (0.25 * level); // x reflected, y through
        // This ribbon. (Only its upright share: what a drooping blade turns to the sky was lit as ground.)
        float upright = abs(dot(face.xz, l.xz));
        lit = mix(lit, dot(face, l) * dot(face, V) >= 0.0 ? vec2(upright, 0.0) : vec2(0.0, upright), faceKnown);
        vec3 through = s.albedo * mix(vec3(1.0), s.albedo / max(max(s.albedo.r, s.albedo.g), max(s.albedo.b, 1e-3)), 0.6);
        float way = (1.0 - clamp(tip, 0.0, 1.0)) * shade * (1.0 - veGrassShadowMapped(m, L, s.position));
        float reaches = exp(-0.35 * way / max(l.y, 0.03));
        // (The share that was lit as ground goes, the more the lower the sun: it isn't counted twice.)
        color += blades / VE_PI * ((s.albedo * lit.x + through * lit.y) * reaches - s.albedo * (0.9 * max(l.y, 0.0) * (1.0 - max(l.y, 0.0)) * skyward));
    }
    return L.color.rgb * sunShadow * color;
}

#endif
