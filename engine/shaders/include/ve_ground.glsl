// How areas change the look of the ground and of what grows on it
// (Renderer::setGroundLook): burnt, glowing, frozen. Needs ve.glsl first.
#ifndef VE_GROUND_GLSL
#define VE_GROUND_GLSL

// The four areas' strengths at world xz `p` (0..1 each), their edges broken up.
vec4 veGroundAreas(vec2 p)
{
    if (frame.groundLookMap.x == VE_INVALID) return vec4(0.0);
    vec2 off = abs(p - frame.groundLookWindow.xy);
    float inside = 1.0 - smoothstep(0.42, 0.48, max(off.x, off.y) / frame.groundLookWindow.z);
    if (inside <= 0.0) return vec4(0.0);
    vec4 s = veSampleLod(frame.groundLookMap.x, p / frame.groundLookWindow.z, 0.0);
    if (s == vec4(0.0)) return s;
    float n = veValueNoise(vec3(p * 1.7, 0.0)) * 0.6 + veValueNoise(vec3(p * 5.3, 4.0)) * 0.4;
    return smoothstep(vec4(0.0), vec4(1.0), s * 1.7 - 0.7 * n * (1.0 - s * s)) * inside;
}

// `albedo` as the areas leave it.
vec3 veGroundTint(vec3 albedo, vec4 areas)
{
    for (int i = 0; i < 4; ++i) albedo = mix(albedo, frame.groundTint[i].rgb, areas[i] * frame.groundTint[i].w);
    return albedo;
}

// The light they give off at xz `p`: brighter and darker patches that come and go.
vec3 veGroundGlow(vec2 p, vec4 areas)
{
    vec3 glow = areas.x * frame.groundGlow[0].rgb + areas.y * frame.groundGlow[1].rgb + areas.z * frame.groundGlow[2].rgb + areas.w * frame.groundGlow[3].rgb;
    if (glow == vec3(0.0)) return glow;
    float n = veValueNoise(vec3(p * 3.1, frame.time.x * 0.5)) * veValueNoise(vec3(p * 11.0, frame.time.x * 0.9));
    return glow * n * n * 6.0;
}

// How high grass stands (1 = as ever).
float veGroundGrass(vec4 areas)
{
    float h = 1.0;
    for (int i = 0; i < 4; ++i) h *= mix(1.0, frame.groundGlow[i].w, areas[i]);
    return h;
}

#endif
