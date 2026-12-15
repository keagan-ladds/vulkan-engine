#pragma once

// =============================================================================
// TextureCook - turns an image file into a GPU-ready KTX2 file: block
// compressed, with its whole mip chain, so loading it is "read and upload"
// (no PNG decode, no mip generation, 4-8x less GPU memory).
//
//   Color  -> BC7 sRGB   (alpha kept)          mips averaged in linear light
//   Normal -> BC5        (X, Y; Z rebuilt by veUnpackNormal)   mips renormalized
//   Data   -> BC4        greyscale images (viewed as R,R,R,1)
//             BC7 linear anything else (packed ORM, masks with colour)
//   compress = false -> RGBA8 (still with mips)
//   alphaCoverage > 0 -> each mip level's alpha is scaled to keep the image's
//             share of texels that pass that alpha test (cut-out foliage)
//
// The cooked file remembers what it was made from (key "ve.cook": cooker
// version, the settings' cookHash, the source's size, time and content hash,
// and the settings themselves), so the AssetManager can tell a stale cooked
// file from a current one and a shipped build without sources still knows
// the sampler. HDR images aren't cooked (they load as float textures).
//
// Pure CPU work with no engine state: safe on job threads and in the vecook
// command-line tool.
// =============================================================================

#include "ve/assets/Cook.hpp"
#include "ve/assets/Ktx2.hpp"
#include "ve/assets/TextureSettings.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ve {

/// Bump when the cooker's output changes: every cooked texture is redone.
constexpr uint32_t kTextureCookerVersion = 1;

/// Images the cooker handles (by extension).
bool isCookableImage(const std::filesystem::path& file);
/// Where the cooked copy of an asset lives: `<cacheDir>`/`<asset path>`.ktx2.
std::filesystem::path cookedTexturePath(const std::filesystem::path& cacheDir, const std::string& assetPath);

/// What cookTexture did.
struct TextureCookResult {
    bool ok = false;                       ///< The cooked file was written.
    std::string error;                     ///< Why not (when !ok).
    VkFormat format = VK_FORMAT_UNDEFINED; ///< The cooked pixel format.
    uint32_t width = 0;                    ///< Level 0 width in pixels (after maxSize).
    uint32_t height = 0;                   ///< Level 0 height in pixels.
    uint32_t levels = 0;                   ///< Mip levels written.
    uint64_t bytes = 0;     ///< of the cooked file's pixel data
    double milliseconds = 0;               ///< How long cooking took.
};
/// Cooks `source` into `output` (written via a temporary file, then renamed).
/// `cancelled` (optional) is polled between block rows.
TextureCookResult cookTexture(const std::filesystem::path& source, const TextureSettings& settings,
                              const std::filesystem::path& output, const std::atomic<bool>* cancelled = nullptr);

/// The mip chain the cooker makes of an 8-bit RGBA image, uncompressed: for a
/// texture loaded from its source file when GPU-made mips won't do (the
/// settings ask for alphaCoverage) and no cooked copy exists yet. The image is
/// reduced to settings.maxSize first; colour is averaged in linear light,
/// normals are renormalized, alpha coverage is kept. Pure CPU.
/// @param rgba width * height * 4 bytes, rows top to bottom.
/// @param out Receives every level as RGBA8, level 0 first, one after another.
/// @param levelOffsets Receives each level's byte offset in `out` (one entry without settings.mipmaps).
/// @param outWidth Receives level 0's width in pixels (after maxSize).
/// @param outHeight Receives level 0's height in pixels.
void buildRgbaMipChain(const uint8_t* rgba, uint32_t width, uint32_t height, const TextureSettings& settings, std::vector<uint8_t>& out,
                       std::vector<VkDeviceSize>& levelOffsets, uint32_t& outWidth, uint32_t& outHeight);

//// Block-compresses one RGBA8 image level into `format` (BC4 / BC5 / BC7,
/// sRGB or not; an uncompressed format is copied), appending to `out`. For
/// textures made at runtime that get cached (impostor atlases). Pure CPU.
/// @return false if `cancelled` was set meanwhile.
bool encodeRgbaLevel(const uint8_t* rgba, uint32_t width, uint32_t height, VkFormat format, std::vector<uint8_t>& out,
                     const std::atomic<bool>* cancelled = nullptr);

// Decodes one level of a cooked texture to 8-bit RGBA on the CPU (BC4 -> R,R,R,255;
/// BC5 -> X, Y, rebuilt Z, 255, like veUnpackNormal; BC7 / RGBA8 as stored). For
/// code that wants pixels while only the cooked copy exists (a packaged game).
bool decodeCookedTexture(const Ktx2Texture& texture, uint32_t level, uint32_t& width, uint32_t& height,
                         std::vector<uint8_t>& rgba);

/// Checks a cooked file (read with headerOnly is enough). `source` may not
/// exist (shipped builds): then only the cooker version is checked, and
/// `settingsOut` gets the settings stored in the file.
CookedState checkCookedTexture(const Ktx2Texture& cooked, const std::filesystem::path& source, const TextureSettings* settings,
                               TextureSettings* settingsOut = nullptr);

} // namespace ve
