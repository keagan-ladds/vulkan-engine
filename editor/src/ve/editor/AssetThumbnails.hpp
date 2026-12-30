#pragma once

// =============================================================================
// AssetThumbnails - small pictures of assets for the editor's lists
// of assets:
//   images   the image itself, shrunk to fit 128 x 128 (decoded on a worker)
//   models   the model drawn on its own (renderIconPixels; main thread)
//   prefabs  their menu icon (ui::prefabIcon)
// Other files have none. Requests are cheap: get() returns null until the
// picture is ready. Images and models are cached as PNGs in the cook cache
// (<cache>/editor-thumbnails/<asset>.png), re-made when the asset or its
// settings file is newer. At most one model or prefab is drawn per frame.
// =============================================================================

#include "ve/core/Jobs.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace ve {

class Engine;
class Texture;
struct ImagePixels;

/// Thumbnail pictures of assets, made on demand (see the top of this file).
class AssetThumbnails {
public:
    /// Longest side of a made thumbnail (pixels).
    static constexpr int kSize = 128;

    /// @param engine the running engine (renderer, assets, cook cache).
    explicit AssetThumbnails(Engine& engine) : m_engine(engine) {}
    ~AssetThumbnails();
    AssetThumbnails(const AssetThumbnails&) = delete;
    AssetThumbnails& operator=(const AssetThumbnails&) = delete;

    /// The thumbnail of `path` (an asset path) if it's ready; asks for it
    /// otherwise. Null while it's being made, and for files without one.
    std::shared_ptr<Texture> get(const std::string& path);
    /// The image's own size in pixels (0 x 0 until its thumbnail is made, or not an image).
    void sourceSize(const std::string& path, int& width, int& height) const;
    /// Finishes made thumbnails and draws at most one model or prefab. Every frame.
    void update();
    /// Forgets a thumbnail (made again on the next get(), e.g. after its settings changed).
    void forget(const std::string& path);
    /// Called with each thumbnail's pixels when it's made (main thread): for programs that
    /// don't draw with the engine. Set it before asking for any.
    std::function<void(const std::string& path, const ImagePixels& pixels)> onPixels;
    /// Models get rendered thumbnails (off: they load only when placed).
    bool modelPreviews = true;
    /// Thumbnails made so far this run (images, models, prefabs; for tests).
    uint32_t made() const { return m_made; }
    /// Requests not finished yet (decoding, queued for drawing).
    size_t pending() const;

private:
    struct Result;
    struct Entry {
        enum class State { Waiting, Decoding, Ready, None };
        State state = State::Waiting;
        std::shared_ptr<Texture> texture;
        jobs::Handle job;
        std::shared_ptr<Result> result;
        int sourceWidth = 0, sourceHeight = 0;
    };
    void finishDecode(const std::string& path, Entry& e);
    void drawOne(const std::string& path, Entry& e);

    Engine& m_engine;
    std::unordered_map<std::string, Entry> m_entries;
    std::deque<std::string> m_drawQueue; ///< models / prefabs waiting for the main thread
    uint32_t m_made = 0;
};

} // namespace ve
