// =============================================================================
// The tone mapping operator of Gran Turismo 7, for SDR and HDR displays:
//
//   #include "gt7_tonemap.glsl"
//   vec3 shown = gt7Tonemap(sceneLinear);            // linear 0..1
//   vec3 shown = gt7Tonemap(sceneLinear, headroom);  // linear 0..headroom, the display's
//                                                    // peak over the picture's white
//
// Published by K. Yasutomi, K. Suzuki and H. Uchimura (Polyphony Digital):
// "Driving Toward Reality: Physically Based Tone Mapping and Perceptual
// Fidelity in Gran Turismo 7", SIGGRAPH 2025. What it does:
//
//  - Works in light, not in "0..1": a value stands for cd/m2, and the curve is
//    straight (a colour shows as it is) between a short toe and a shoulder that
//    ends at the display's peak.
//  - Maps each channel through that curve, as other operators do. That alone
//    bends bright colours towards yellow, cyan and magenta, so 60 % of the
//    result is a second version with the brightness of the first and the hue and
//    chroma of the scene (in ICtCp, a space where hue holds as brightness
//    changes).
//  - Lets that second version lose its colour as its light nears the display's
//    peak, so a flame or the sun still burns out to white.
//
// Scene-linear 1.0 is the picture's white here (GT7_WHITE), so mid grey stays
// where the engine's other tonemappers leave it and a scene keeps its exposure.
// In the paper 1.0 is 100 cd/m2: the same curve, 1.3 stops of exposure apart.
//
// The method and its constants are from the authors' sample code:
//
// MIT License
//
// Copyright (c) 2025 Polyphony Digital Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
// =============================================================================
#ifndef GT7_TONEMAP_GLSL
#define GT7_TONEMAP_GLSL

const float GT7_REFERENCE = 100.0;            // cd/m2 of the value 1 inside the operator
const float GT7_WHITE = 250.0 / GT7_REFERENCE; // the picture's white, an SDR display's peak: 250 cd/m2, the paper's figure
const float GT7_MID = 0.538;                  // the toe blends into the straight part up to here
const float GT7_TOE = 1.28;                   // the toe's power (1 = no toe)
const float GT7_LINEAR = 0.444;               // the straight part ends at this share of the peak
const float GT7_SHOULDER = 0.25;              // how softly the shoulder bends
const float GT7_HUE_BLEND = 0.6;              // share of the version that keeps the scene's hue
const float GT7_FADE_START = 0.98, GT7_FADE_END = 1.16; // where that version turns white (ICtCp intensity over the peak's)

// Linear Rec.709 <-> Rec.2020 (columns).
const mat3 GT7_709_TO_2020 = mat3(0.627403896, 0.069097289, 0.016391439,
                                  0.329283039, 0.919540395, 0.088013308,
                                  0.043313065, 0.011362316, 0.895595253);
const mat3 GT7_2020_TO_709 = mat3(1.660491002, -0.124550475, -0.018150763,
                                  -0.587641138, 1.132899897, -0.100578898,
                                  -0.072849864, -0.008349422, 1.118729661);

// ITU-R BT.2100: Rec.2020 -> LMS -> PQ -> ICtCp and back (columns).
const mat3 GT7_2020_TO_LMS = mat3(1688.0, 683.0, 99.0, 2146.0, 2951.0, 309.0, 262.0, 462.0, 3688.0) / 4096.0;
const mat3 GT7_LMS_TO_2020 = mat3(3.4366066943, -0.7913295556, -0.0259498997,
                                  -2.5064521187, 1.9836004518, -0.0989137147,
                                  0.0698454243, -0.1922708962, 1.1248636144);
const mat3 GT7_LMS_TO_ICTCP = mat3(2048.0, 6610.0, 17933.0, 2048.0, -13613.0, -17390.0, 0.0, 7003.0, -543.0) / 4096.0;
const mat3 GT7_ICTCP_TO_LMS = mat3(1.0, 1.0, 1.0,
                                   0.008609037, -0.008609037, 0.5600313357,
                                   0.111029625, -0.111029625, -0.320627175);

// SMPTE ST 2084 (PQ): light over 10000 cd/m2 <-> signal.
const float PQ_M1 = 0.1593017578125, PQ_M2 = 78.84375, PQ_C1 = 0.8359375, PQ_C2 = 18.8515625, PQ_C3 = 18.6875;
vec3 gt7PqEncode(vec3 light)
{
    vec3 p = pow(max(light, 0.0), vec3(PQ_M1));
    return pow((PQ_C1 + PQ_C2 * p) / (1.0 + PQ_C3 * p), vec3(PQ_M2));
}
vec3 gt7PqDecode(vec3 signal)
{
    vec3 p = pow(clamp(signal, 0.0, 1.0), vec3(1.0 / PQ_M2));
    return pow(max(p - PQ_C1, 0.0) / (PQ_C2 - PQ_C3 * p), vec3(1.0 / PQ_M1));
}

const float GT7_TO_PQ = GT7_REFERENCE / 10000.0;
vec3 gt7ToIctcp(vec3 c) { return GT7_LMS_TO_ICTCP * gt7PqEncode(GT7_2020_TO_LMS * c * GT7_TO_PQ); }
vec3 gt7FromIctcp(vec3 c) { return GT7_LMS_TO_2020 * gt7PqDecode(GT7_ICTCP_TO_LMS * c) / GT7_TO_PQ; }

// The curve, a channel at a time: toe, straight part, exponential shoulder up to `peak`.
vec3 gt7Curve(vec3 x, float peak)
{
    const float k = (GT7_LINEAR - 1.0) / (GT7_SHOULDER - 1.0);
    vec3 low = mix(GT7_MID * pow(x / GT7_MID, vec3(GT7_TOE)), x, smoothstep(0.0, GT7_MID, x));
    vec3 high = peak * (GT7_LINEAR + k * (1.0 - exp((GT7_LINEAR - x / peak) / k)));
    return mix(low, high, step(GT7_LINEAR * peak, x));
}

// Scene-linear Rec.709 (1 = the picture's white) -> linear display colour, 0..headroom.
vec3 gt7Tonemap(vec3 color, float headroom)
{
    float peak = GT7_WHITE * headroom;
    // (a cap well past white: the sun's disc may be infinite in a half float)
    vec3 c = GT7_709_TO_2020 * clamp(color, 0.0, 10000.0) * GT7_WHITE;
    vec3 perChannel = gt7Curve(c, peak);

    vec3 scene = gt7ToIctcp(c);
    float white = gt7PqEncode(vec3(peak * GT7_TO_PQ)).x; // the ICtCp intensity of the display's peak
    float chroma = 1.0 - smoothstep(GT7_FADE_START, GT7_FADE_END, scene.x / white);
    vec3 keepsHue = gt7FromIctcp(vec3(gt7ToIctcp(perChannel).x, scene.yz * chroma));

    vec3 shown = min(mix(perChannel, keepsHue, GT7_HUE_BLEND), vec3(peak)) / GT7_WHITE;
    return clamp(GT7_2020_TO_709 * shown, 0.0, headroom);
}
vec3 gt7Tonemap(vec3 color) { return gt7Tonemap(color, 1.0); }

#endif
