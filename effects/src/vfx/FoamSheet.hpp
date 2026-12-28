#pragma once
// =============================================================================
// FoamSheet - the picture of foam the water shaders draw with
// (docs/11-rivers.md section 16).
//
// Foam is bubbles: a raft of them packed side by side, big ones clear domes
// with a bright rim, the small ones between them white. A sheet is one
// tileable square of such a raft, with for every texel how much foam there
// has to be before it shows. Thin foam shows only the texels that last
// longest (lone bubbles, small clusters, strands); as foam builds up the rest
// fills in, the small bubbles between the big ones last.
// =============================================================================

#include <cstdint>
#include <vector>

namespace vfx {

/// A tileable foam sheet, `size` x `size` texels (a power of two, 256 or
/// more), tightly packed RGBA8, linear:
///  - r, g = the bubbles' surface normal (x, y of the sheet; 0.5 = flat),
///  - b = how lasting the texel's foam is: it shows where the amount of foam
///    (0..1) is over 1 - b,
///  - a = how white it is (1 = packed small bubbles and rims; lower = the
///    clear middle of a big bubble, which shows the water under it).
/// Made for a tile about 0.6 m across (bubbles 2 mm to 2.5 cm). The same
/// sheet every time (no random seed).
std::vector<uint8_t> foamSheet(int size);

inline constexpr int kFoamSheetSize = 1024; ///< Texels across the sheet the water draws with.
/// The sheet's name in the cook cache (ve::loadGeneratedData; vfx::registerGeneratedData registers it).
inline constexpr const char* kFoamSheetName = "foam_sheet_v1_1024";

} // namespace vfx
