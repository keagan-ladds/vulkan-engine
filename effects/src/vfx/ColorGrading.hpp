#pragma once

// =============================================================================
// ColorGradingPass - colour grading and tonemapping (optional; not added by
// addDefaultEffects):
//
//   auto& grade = renderer.graph().addPass<vfx::ColorGradingPass>();
//   grade.settings = vfx::ColorGradingSettings::sunBleached();   // or neutral(), or tweak fields
//   grade.settings.lut = assets.loadTexture("textures/my_grade_lut.png"); // optional; give it a
//   // my_grade_lut.png.texture: {"type": "Data", "mipmaps": false, "compress": false, "wrap": "Clamp"}
//
// Works on the HDR scene (Renderer::postColor()) after bloom/DOF (RenderStage::PostProcess, last):
// exposure (the CompositePass exposure, so day/night adaptation and lightning
// still apply) -> white balance -> colour filter -> contrast -> saturation /
// vibrance -> tonemap (ACES fitted / ACES Hill / AgX / Filmic (Hable) /
// Reinhard / Khronos Neutral / none / a view LUT / Gran Turismo 7) -> split
// toning -> lift / gamma / gain -> optional strip LUT. The built-in
// CompositePass then only adds vignette + dither. Disable this pass and the
// composite's own tonemapping comes back.
//
// LUTs: a "strip" of N slices of N x N (e.g. 1024 x 32), loaded as UNORM (not
// sRGB). Generate a neutral one with tools/generate_assets.py (lut_neutral_32.png),
// grade a screenshot + that strip in any photo editor, apply the same
// adjustments to the strip, and load it.
//
// View LUT: the whole display transform of another program as a table, in
// place of a tonemapping curve, so the engine shows a scene-linear colour as
// that program does. tools/blender/view_lut.py writes Blender's (any view
// transform and look, AgX "Medium High Contrast" by default):
//
//   grade.settings.viewLut = assets.loadTexture("textures/view_agx_mhc.png");
//   grade.settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::ViewLut;
//   grade.settings.contrast = 1.0f; // the look is in the table
//
// Gran Turismo 7 (Tonemapper::GranTurismo7): straight up to 44 % of the
// display's white, so materials show the colour they have, then a soft
// shoulder that holds the hue of bright colours (sunsets, neon, brake lights)
// before they burn out to white. Paper and licence: gt7_tonemap.glsl.
// =============================================================================

#include <ve/render/passes/FullscreenPass.hpp>

#include <glm/glm.hpp>

#include <memory>

namespace ve {
class Texture;
}

namespace vfx {

/// A colour grade: exposure, white balance, contrast, tonemapping, split toning, lift / gamma / gain, LUT.
struct ColorGradingSettings {
    /// HDR -> display curve. `ViewLut` reads the display colour from `viewLut` instead of computing a curve.
    /// `GranTurismo7` keeps mid tones as they are and the hue of bright colours, with 1.0 as the display's white;
    /// it needs no exposure of its own (mid grey stays put).
    enum class Tonemapper : int { AcesFitted, AcesHill, AgX, Filmic, Reinhard, KhronosNeutral, None, ViewLut, GranTurismo7 };

    float exposureEV = 0.0f;   ///< on top of CompositePass::exposure
    float temperature = 0.0f;  ///< -100 (cool) .. 100 (warm)
    float tint = 0.0f;         ///< -100 (green) .. 100 (magenta)
    glm::vec3 colorFilter{1.0f};  ///< Multiplies the colour (linear).
    float contrast = 1.0f;     ///< log contrast around mid grey
    float saturation = 1.0f;   ///< 1 = unchanged, 0 = grey.
    float vibrance = 0.0f;     ///< -1..1, affects muted colours most
    Tonemapper tonemapper = Tonemapper::GranTurismo7; ///< The tonemapping curve.
    float whitePoint = 6.0f;   ///< Filmic / Reinhard: input level that maps to white
    /// For Tonemapper::ViewLut: a display transform as a table (a strip image of N slices of N x N, loaded as
    /// data like `lut`). Red runs along a slice, green down it and blue picks the slice, each axis the log2 of the
    /// scene-linear value from kViewLutMinStop to kViewLutMaxStop; a texel is the display colour, sRGB encoded.
    /// tools/blender/view_lut.py writes one for a Blender view transform and look: colours then come out as in
    /// Blender, to within a level of 255 at 48 texels an axis. Null (or not a strip) with Tonemapper::ViewLut:
    /// the AgX curve is used instead.
    std::shared_ptr<ve::Texture> viewLut;
    static constexpr float kViewLutMinStop = -12.5f; ///< log2 of the scene-linear value at a view LUT's first texel (1.0 is stop 0)
    static constexpr float kViewLutMaxStop = 5.5f;   ///< ... and at its last: 45 times diffuse white
    /// Display-space (after tonemapping):
    glm::vec3 shadowsTint{1.0f};     ///< Multiplies the darker tones.
    glm::vec3 highlightsTint{1.0f};  ///< Multiplies the brighter tones.
    float splitBalance = 0.0f; ///< -1..1: where shadows end and highlights begin
    glm::vec3 lift{0.0f};      ///< raises blacks (per channel)
    glm::vec3 gamma{1.0f};     ///< mid-tones (>1 brighter)
    glm::vec3 gain{1.0f};      ///< scales whites
    std::shared_ptr<ve::Texture> lut;  ///< Optional 3D look-up texture applied last (a strip image, e.g. lut_neutral_32.png).
    float lutContribution = 1.0f;      ///< How much of the LUT is applied (0..1).

    static ColorGradingSettings neutral() { return {}; } ///< No grade: the Gran Turismo 7 curve alone (the defaults).
    /// Sun-bleached heat (a starting point for hot, dusty settings): warm white balance, golden highlights,
    /// olive/teal shadows with hazy lifted blacks, punchy contrast, slightly
    /// tamed saturation and a 2008-era filmic shoulder.
    static ColorGradingSettings sunBleached();
};

/// Grades and tonemaps the HDR scene (replacing CompositePass's built-in tonemapping while enabled).
class ColorGradingPass : public ve::FullscreenPass {
public:
    ColorGradingPass();
    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void onGui() override;

    ColorGradingSettings settings = ColorGradingSettings::neutral(); ///< Change any time.

private:
    ve::TextureId m_output = ve::kNoTexture;
    int m_preset = 0;
};

} // namespace vfx
