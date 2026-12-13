#version 460
// Sky environment map (ve::Environment::skyEnvironmentTexture): the sky-view
// LUT blurred for a row of roughnesses, so lit surfaces can look up the sky
// light arriving around a direction with one or two texture reads
// (veSkyEnvironment in ve_lighting.glsl). The target is an atlas of
// VE_SKY_ENV_LEVELS bands stacked top to bottom; in each, u = azimuth away
// from the sun (0..180 degrees) and v = elevation (zenith at the top, horizon
// at the bottom). Band i holds the sky convolved with the GGX lobe of
// roughness i / (levels - 1); the last band is the cosine-weighted (diffuse)
// light instead. Only the sky is in it: no sun disc (the sun is a light), no
// clouds, and nothing below the horizon (samples that dip under it are
// mirrored back up; shaders mix the ground's light in themselves).
#define VE_CUSTOM_PUSH_CONSTANTS
#include "vfx.glsl"

layout(push_constant) uniform Push {
    vec4 scale;  // rgb = multiplier on the LUT's radiance
    vec4 add;    // rgb = added to every texel (night sky)
    vec4 size;   // x = texels across, y = texels per band
    uint skyLut;
} pc;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// The LUT is stored relative to the sun's azimuth: any sun direction on +x works here.
const vec3 kSun = vec3(1.0, 0.0, 0.0);

vec3 sky(vec3 d)
{
    d.y = abs(d.y);
    return vfxSampleSky(pc.skyLut, d, kSun);
}

vec2 hammersley(uint i, uint n)
{
    return vec2((float(i) + 0.5) / float(n), float(bitfieldReverse(i)) * 2.3283064365386963e-10);
}

void main()
{
    float band = inUV.y * float(VE_SKY_ENV_LEVELS);
    float level = min(floor(band), float(VE_SKY_ENV_LEVELS - 1));
    // Texel centres span the whole range: the first row is the zenith, the last the horizon.
    float t = clamp((fract(band) * pc.size.y - 0.5) / (pc.size.y - 1.0), 0.0, 1.0);
    float s = clamp((inUV.x * pc.size.x - 0.5) / (pc.size.x - 1.0), 0.0, 1.0);
    float elevation = (1.0 - t) * VE_PI * 0.5;
    float azimuth = s * VE_PI;
    vec3 N = vec3(cos(elevation) * cos(azimuth), sin(elevation), cos(elevation) * sin(azimuth));

    vec3 sum = vec3(0.0);
    if (level < 0.5) {
        sum = sky(N);
    } else {
        vec3 up = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 T = normalize(cross(up, N));
        vec3 B = cross(N, T);
        bool diffuse = level > float(VE_SKY_ENV_LEVELS) - 1.5;
        float roughness = level / float(VE_SKY_ENV_LEVELS - 1);
        float a = roughness * roughness;
        const uint COUNT = 48u;
        float weight = 0.0;
        for (uint i = 0u; i < COUNT; ++i) {
            vec2 xi = hammersley(i, COUNT);
            float phi = 2.0 * VE_PI * xi.x;
            if (diffuse) {
                // Cosine-weighted directions around N.
                float r = sqrt(xi.y);
                vec3 L = T * (r * cos(phi)) + B * (r * sin(phi)) + N * sqrt(1.0 - xi.y);
                sum += sky(L);
                weight += 1.0;
            } else {
                // GGX half vectors around N (viewed along N), weighted by N.L.
                float cosH = sqrt((1.0 - xi.y) / (1.0 + (a * a - 1.0) * xi.y));
                float sinH = sqrt(max(1.0 - cosH * cosH, 0.0));
                vec3 H = T * (sinH * cos(phi)) + B * (sinH * sin(phi)) + N * cosH;
                vec3 L = reflect(-N, H);
                float NdotL = dot(N, L);
                if (NdotL > 0.0) {
                    sum += sky(L) * NdotL;
                    weight += NdotL;
                }
            }
        }
        sum /= max(weight, 1e-4);
    }
    outColor = vec4(sum * pc.scale.rgb + pc.add.rgb, 1.0);
}
