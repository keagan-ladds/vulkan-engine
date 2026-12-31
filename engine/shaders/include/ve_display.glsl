// =============================================================================
// Showing the picture on displays of any brightness (include after ve.glsl).
//
// A pass that tonemaps writes linear Rec.709 where 1 is the white of an SDR
// picture. An HDR display goes past it, up to veDisplayHeadroom():
//
//   #include "ve_display.glsl"
//   vec3 shown = myCurve(scene);                           // 0..1, as on any display
//   if (veDisplayHeadroom() > 1.0)
//       shown = veHdrHighlights(scene, shown, midGain, veDisplayHeadroom());
//   outColor = vec4(shown, 1.0);                           // 0..veDisplayHeadroom()
// =============================================================================
#ifndef VE_DISPLAY_GLSL
#define VE_DISPLAY_GLSL

// How much brighter than the picture's white the display goes this frame:
// 1 on an SDR display and in photos, 4 for 800 cd/m2 with a white of 200.
float veDisplayHeadroom() { return frame.display.x; }

// Gives a tonemapping curve made for SDR the highlights an HDR display can
// show. Colours the curve leaves below half of white stay as they are. Above
// that, the brightness it pressed together towards white comes back, bending
// softly to `headroom`; hue and saturation stay the curve's own.
//   scene    what went into the curve
//   shown    what came out (0..1)
//   midGain  the curve's output over its input at mid grey (1 = keeps it)
//   headroom veDisplayHeadroom()
vec3 veHdrHighlights(vec3 scene, vec3 shown, float midGain, float headroom)
{
    float light = max(scene.r, max(scene.g, scene.b)) * midGain;
    float bright = max(shown.r, max(shown.g, shown.b));
    float knee = 0.5 * headroom;
    float target = light < knee ? light : headroom - (headroom - knee) * exp(-(light - knee) / (headroom - knee));
    float wanted = mix(bright, max(target, bright), smoothstep(0.5, 1.0, bright));
    return shown * (wanted / max(bright, 1e-5));
}

// Light in cd/m2 -> the HDR10 signal, 0..1 (SMPTE ST 2084, "PQ").
vec3 vePqEncode(vec3 light)
{
    vec3 p = pow(clamp(light / 10000.0, 0.0, 1.0), vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), vec3(78.84375));
}

// Linear Rec.709 -> Rec.2020, HDR10's primaries.
vec3 veRec2020(vec3 c)
{
    return mat3(0.627403896, 0.069097289, 0.016391439,
                0.329283039, 0.919540395, 0.088013308,
                0.043313065, 0.011362316, 0.895595253) * c;
}

#endif
