#pragma once

// =============================================================================
// AssetManager - loads files from disk once and caches them by path.
//
//   auto tex   = assets().loadTexture("textures/rock.png");     // colour, data or normal: decided by the file
//   auto nrm   = assets().loadTexture("textures/rock_n.png");   // (TextureSettings.hpp: .texture file or name)
//   auto model = assets().loadModel("models/hut.gltf");
//   auto clip  = assets().loadAudio("audio/wind.wav");
//   auto mat   = assets().loadMaterial("materials/concrete.material"); // shared (MaterialAsset.hpp)
//
// Textures are shared by path: models whose glTF files point at the same
// image file (exported as "glTF Separate" into one folder tree) get one GPU
// texture between them. Images embedded in a .glb stay per model.
//
// Relative paths are searched in each search path in order (by default
// <exe dir>/assets). Absolute paths are used as-is.
//
// Cooked textures (TextureCook.hpp): loadTexture uses the GPU-ready copy in
// the cook cache (<exe dir>/cooked by default) when it is current; otherwise
// it loads the source image and, with cooking on, cooks it on a worker thread
// for the next run. A shipped build can contain only the cooked files.
// Env: VE_COOK=0 (always load the source images), VE_COOK=read (use cooked
// files, never cook), VE_COOK=sync (cook right away, before loading),
// VE_COOK_DIR=<folder> (another cache).
// =============================================================================

#include "ve/assets/TextureSettings.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/gfx/Samplers.hpp"
#include "ve/render/Material.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ve {

class Renderer;
class Texture;
class Model;
class AudioClip;
class Material;
class Shader;

/// 8-bit RGBA pixels of an image file (for building textures on the CPU).
struct ImagePixels {
    int width = 0;             ///< Pixels across.
    int height = 0;            ///< Pixels down.
    std::vector<uint8_t> rgba; ///< width * height * 4 bytes, rows top to bottom.
};
/// Writes pixels as a PNG file (debug pictures, tools). False if it can't.
bool savePng(const std::filesystem::path& file, const ImagePixels& image);

/// Loads and caches assets by path: textures, models, sounds and material
/// files, found through the search paths (`<exe>/assets` and the game's) and
/// mounted archives, using cooked copies when current (Engine::assets()).
/// Loads are cached: the same path gives the same shared object. Main thread only.
class AssetManager {
public:
    AssetManager() = default;
    ~AssetManager();
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    /// Engine: sets the renderer and the folders assets are looked up in, in order.
    void init(Renderer& renderer, std::vector<std::filesystem::path> searchPaths);
    void clear(); ///< drops the cache (assets still referenced elsewhere stay alive)

    /// Adds a folder to look assets up in (after the existing ones).
    void addSearchPath(const std::filesystem::path& path);
    /// The folders assets are looked up in, first match wins.
    const std::vector<std::filesystem::path>& searchPaths() const { return m_searchPaths; }
    /// Absolute path of an asset (first search path that has it); throws
    /// std::runtime_error if it can't be found.
    std::filesystem::path resolve(const std::filesystem::path& path) const;
    /// Whether an asset can be loaded: the file exists, or - for a cookable
    /// file (image, sound) - its cooked copy does, so a packaged game without
    /// the sources still finds its images and sounds.
    bool exists(const std::filesystem::path& path) const;
    /// How scene files refer to a file: relative to the search path that holds
    /// it ("audio/fire.wav"), or the path unchanged if it's outside them.
    std::string assetName(const std::filesystem::path& file) const;

    /// An image's 8-bit RGBA pixels on the CPU (e.g. to combine maps): the
    /// source image, or - in a packaged game, where only the cooked copy ships -
    /// the cooked copy's full-size level decoded (TextureCook.hpp).
    ImagePixels loadPixels(const std::filesystem::path& path) const;
    /// An image's average colour (linear RGB, as its smallest mip has it), kept
    /// after the first time. Main thread. Negative when it can't be read.
    glm::vec3 averageColor(const std::filesystem::path& path) const;
    /// PNG/JPG/TGA/BMP/PSD/GIF (8-bit) or HDR (float). How it's loaded (colour,
    /// data or normal map, mips, sampler...) is the file's TextureSettings:
    /// its .texture file, else its name. One texture per file.
    std::shared_ptr<Texture> loadTexture(const std::filesystem::path& path);
    /// The settings loadTexture uses for an image (defaults if it can't be found).
    TextureSettings textureSettings(const std::filesystem::path& path);
    /// Loads an already-loaded image again with its current settings (after
    /// its .texture file changed) and swaps the result into the existing
    /// Texture (Texture::swapContents), so materials using it show the change
    /// at once. False if it isn't loaded or can't be read (logged).
    bool reloadTexture(const std::filesystem::path& path);
    /// Whether loadTexture has loaded this image (and still caches it).
    bool textureLoaded(const std::filesystem::path& path);
    /// glTF 2.0 (.gltf with external/embedded buffers, or .glb): its cooked
    /// copy (.vemodel, ModelCook.hpp) when current, else the file itself,
    /// cooking it on the way (generated LODs / impostors from its `.model`
    /// settings included). One Model per file.
    std::shared_ptr<Model> loadModel(const std::filesystem::path& path);
    /// Drops a model from the cache: the next loadModel reads (and if needed
    /// cooks) it again, e.g. after its .model settings changed. Objects using
    /// the old Model keep it until they load again.
    void forgetModel(const std::filesystem::path& path);
    /// How often forgetModel was called for this model (0 = never): what was
    /// built from it is out of date when this changed.
    uint32_t modelVersion(const std::filesystem::path& path) const;
    /// WAV/MP3/FLAC/OGG. stream = decode while playing (long music) instead of up front.
    std::shared_ptr<AudioClip> loadAudio(const std::filesystem::path& path, bool stream = false);
    /// A *.material file (MaterialAsset.hpp): one shared StandardMaterial per
    /// file, updated in place when the file changes.
    std::shared_ptr<StandardMaterial> loadMaterial(const std::filesystem::path& path);

    /// glTF materials named X use "`<materialFolder>`/X.material" (or x.material)
    /// when that file exists. Empty = only materials with a "material" custom
    /// property use files. Set before loading models.
    std::string materialFolder = "materials";

    // --- Engine internal -------------------------------------------------------------
    /// The material file for a glTF material (its "material" extras property,
    /// else by name; see materialFolder), or null. Logs a missing named file.
    std::shared_ptr<StandardMaterial> materialForGltf(const std::string& name, const std::string& extrasJson);
    /// The material file materialForGltf would load for a glTF material ("" = none).
    std::string materialFileForGltf(const std::string& name, const std::string& extrasJson) const;
    /// The shader for a material file: built-in for its mode, or a custom
    /// vertex / fragment pair with that mode's state (shared per combination).
    std::shared_ptr<Shader> materialShader(StandardMaterial::Mode mode, const std::string& vertex, const std::string& fragment);
    /// Re-applies material files that changed (DataAssets reloads, editor edits). Every frame.
    void updateMaterials();

    // --- Cooking -------------------------------------------------------------------
    /// How the cook cache is used (EngineConfig::cookCache / cookOnDemand, env VE_COOK).
    struct CookOptions {
        std::filesystem::path cacheDir; ///< empty = no cooked files at all
        bool useCooked = true;          ///< load current cooked copies
        bool cookOnDemand = true;       ///< cook missing / stale ones (worker thread)
        bool synchronous = false;       ///< ...right away instead (tests, tools)
    };
    /// Engine: sets how cooked files are used (before anything loads).
    void setCooking(CookOptions options);
    /// The cooking options in effect (cooking().cacheDir: where cooked files live).
    const CookOptions& cooking() const { return m_cook; }
    /// Counters for the F1 overlay and tests: where loaded assets came from.
    struct CookStats {
        uint32_t texturesCooked = 0; ///< textures loaded from cooked files
        uint32_t texturesSource = 0; ///< textures loaded from source images
        uint32_t soundsCooked = 0;   ///< sounds playing cooked (Ogg Vorbis) files
        uint32_t soundsSource = 0;   ///< sounds playing their source files
        uint32_t modelsCooked = 0;   ///< models loaded from cooked files (.vemodel)
        uint32_t modelsSource = 0;   ///< models parsed from their glTF files
        uint32_t cooking = 0;        ///< cook jobs running or queued
        uint32_t cookedNow = 0;      ///< cooks finished this run
        uint32_t failed = 0;         ///< cooks that failed this run (logged)
    };
    /// Where loaded textures and sounds came from, and cooking progress.
    const CookStats& cookStats() const { return m_cookStats; }
    /// Collects finished cook jobs (logs them), and starts deferred ones
    /// (queueCookLater) while the job pool has room. Every frame.
    void updateCooking();

    /// What a cook job reports back (to the main thread, updateCooking()).
    struct CookJobResult {
        bool ok = false;      ///< It cooked (logged with `summary`); false: `error` is logged as a warning.
        std::string error;    ///< Why it failed.
        std::string summary;  ///< logged when it succeeded
        /// Runs on the main thread (updateCooking()) after it succeeded, e.g. to
        /// swap the cooked copy in; may be empty.
        std::function<void()> then;
    };
    /// A cook running on a worker thread: owns its inputs, never touches engine
    /// state, and returns early (ok = false) once `cancelled` is set.
    using CookWork = std::function<CookJobResult(const std::atomic<bool>& cancelled)>;
    /// Runs `work` on the job pool (Background lane) unless cooking on demand
    /// is off, or a cook named `name` is already running. Finishes on its own;
    /// updateCooking() logs it.
    void queueCook(const std::string& name, CookWork work);
    /// Like queueCook, for cooks that hold a lot of memory or need the main
    /// thread first (e.g. reading data back from the GPU): `prepare` runs on
    /// the main thread in updateCooking() once fewer than two cooks are
    /// running, and returns the work (empty: nothing to do any more).
    void queueCookLater(const std::string& name, std::function<CookWork()> prepare);

private:
    const std::filesystem::path& resolveCached(const std::filesystem::path& path); ///< resolve(), remembered
    std::string cacheKey(const std::filesystem::path& path); ///< the texture / model cache key loadTexture / loadModel use ("" = not found)
    Renderer* m_renderer = nullptr;
    std::unordered_map<std::string, std::filesystem::path> m_resolved; ///< requested -> resolved
    std::vector<std::filesystem::path> m_searchPaths;
    std::unordered_map<std::string, std::shared_ptr<Texture>> m_textures;
    std::unordered_map<std::string, std::shared_ptr<Model>> m_models;
    mutable std::unordered_map<std::string, glm::vec3> m_averages; ///< averageColor's, by path as given
    std::unordered_map<std::string, uint32_t> m_modelVersions; ///< by path as given (modelVersion)
    std::unordered_map<std::string, std::shared_ptr<AudioClip>> m_audio;
    struct LoadedMaterial {
        std::string asset; ///< its DataAssets path
        std::shared_ptr<StandardMaterial> material;
        std::shared_ptr<const nlohmann::json> applied; ///< the content last applied
    };
    std::unordered_map<std::string, LoadedMaterial> m_materials; ///< by resolved path
    std::unordered_map<std::string, std::shared_ptr<Shader>> m_materialShaders;
    uint64_t m_materialGeneration = 0;

    CookOptions m_cook;
    CookStats m_cookStats;
    struct CookJob {
        jobs::Handle handle;
        std::shared_ptr<CookJobResult> result;
    };
    std::unordered_map<std::string, CookJob> m_cookJobs; ///< by asset name
    std::unordered_set<std::string> m_reloadAfterCook;   ///< textures reloadTexture()d from their source while cooking (asset names)
    std::vector<std::pair<std::string, std::function<CookWork()>>> m_deferredCooks; ///< queueCookLater, oldest first
    bool m_warnedNoBC = false;
};

ImagePixels loadImagePixels(const std::filesystem::path& file);

/// Lower-level loaders (used by AssetManager; usable directly). An image file
/// as an RGBA8 texture (HDR: float, no mips).
/// @param srgb colour image (sRGB); false = linear data
/// @param mipmaps build the mip chain
/// @param alphaCutoff mips keep the share of texels with alpha >= this
///        (TextureSettings::alphaCutoff): -1 = auto (colour images with cut-out
///        alpha: 0.5), 0 = off. Such mips are built on the CPU.
/// @param maxSize halve the image (8-bit images) until neither side exceeds
///        this many pixels, like a cook with TextureSettings::maxSize; 0 = keep
std::shared_ptr<Texture> loadTextureFile(Renderer& renderer, const std::filesystem::path& file, bool srgb,
                                         bool mipmaps, SamplerType sampler, float alphaCutoff = -1.0f, uint32_t maxSize = 0);
/// An encoded image (PNG, JPEG...) in memory as a texture; parameters as loadTextureFile.
/// @param name shown in logs and debuggers
std::shared_ptr<Texture> loadTextureMemory(Renderer& renderer, const void* data, size_t size, bool srgb,
                                           bool mipmaps, SamplerType sampler, const std::string& name, float alphaCutoff = -1.0f);
/// With `assets`: image files go through its texture cache (shared between
/// models) and material files replace glTF materials (see materialFolder).
std::shared_ptr<Model> loadGltf(Renderer& renderer, const std::filesystem::path& file, AssetManager* assets = nullptr);

} // namespace ve
