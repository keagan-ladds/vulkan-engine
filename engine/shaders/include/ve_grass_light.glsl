// =============================================================================
// ve_grass_light.glsl - what GrassPass fragment shaders share (fragment stage).
// =============================================================================
#ifndef VE_GRASS_LIGHT_GLSL
#define VE_GRASS_LIGHT_GLSL

#include "ve_lighting.glsl"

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
    float mapped = 0.0; // 1 = the field's shadows are in the map here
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
    vec3 toViewer = normalize(frame.cameraPosition.xyz - worldPos);
    float seen = clamp(1.0 - dot(toViewer, -L.direction.xyz), 0.0, 1.0);
    return shade * seen * (1.0 - mapped) * (1.0 - clamp(tip, 0.0, 1.0));
}

#endif
