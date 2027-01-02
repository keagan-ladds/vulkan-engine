// What fire looks like by its heat: shared by the light the smoke gets
// (fluid_light.comp) and the picture (volume_march.frag).
#ifndef VFX_FLUID_LOOK_GLSL
#define VFX_FLUID_LOOK_GLSL

// Light a black body of this heat gives off per channel; 1 in red at heat 1
// (2000 K). Dull red below 0.4, orange, then yellow-white.
vec3 fluidGlow(float heat)
{
    if (heat < 0.05) return vec3(0.0);
    float kelvin = 700.0 + 1300.0 * min(heat, 1.25);
    const vec3 wave = vec3(0.610, 0.550, 0.465); // micrometres
    vec3 x = 14388.0 / wave;
    return exp(x.r / 2000.0 - x / kelvin) * pow(vec3(wave.r) / wave, vec3(5.0));
}
#endif
