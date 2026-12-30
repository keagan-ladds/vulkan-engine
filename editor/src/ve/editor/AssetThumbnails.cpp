#include "ve/editor/AssetThumbnails.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/Model.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"
#include "ve/ui/IconBaker.hpp"
#include "ve/ui/PrefabIcon.hpp"

#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace ve {

namespace fs = std::filesystem;

namespace {

std::string lowerExtension(const std::string& path)
{
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

bool isImage(const std::string& ext)
{
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

fs::file_time_type timeOf(const fs::path& file)
{
    std::error_code ec;
    const auto t = fs::last_write_time(file, ec);
    return ec ? fs::file_time_type::min() : t;
}

/// The cached thumbnail when it's newer than the asset and its settings file ("" = none / stale).
fs::path freshCache(const fs::path& cached, const fs::path& source, const char* settingsExt)
{
    std::error_code ec;
    if (cached.empty() || !fs::exists(cached, ec)) return {};
    const auto t = timeOf(cached);
    if (t < timeOf(source)) return {};
    const fs::path settings = source.string() + settingsExt;
    if (fs::exists(settings, ec) && t < timeOf(settings)) return {};
    return cached;
}

/// Box-filters `src` down so neither side exceeds `size` (smaller images stay as they are).
ImagePixels shrink(const ImagePixels& src, int size)
{
    if (src.width <= size && src.height <= size) return src;
    const float scale = float(size) / float(std::max(src.width, src.height));
    ImagePixels dst;
    dst.width = std::max(1, int(float(src.width) * scale));
    dst.height = std::max(1, int(float(src.height) * scale));
    dst.rgba.resize(size_t(dst.width) * size_t(dst.height) * 4);
    for (int y = 0; y < dst.height; ++y) {
        const int y0 = y * src.height / dst.height, y1 = std::max(y0 + 1, (y + 1) * src.height / dst.height);
        for (int x = 0; x < dst.width; ++x) {
            const int x0 = x * src.width / dst.width, x1 = std::max(x0 + 1, (x + 1) * src.width / dst.width);
            uint32_t sum[4] = {};
            for (int sy = y0; sy < y1; ++sy)
                for (int sx = x0; sx < x1; ++sx)
                    for (int c = 0; c < 4; ++c) sum[c] += src.rgba[(size_t(sy) * size_t(src.width) + size_t(sx)) * 4 + size_t(c)];
            const uint32_t n = uint32_t((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 4; ++c) dst.rgba[(size_t(y) * size_t(dst.width) + size_t(x)) * 4 + size_t(c)] = uint8_t(sum[c] / n);
        }
    }
    return dst;
}

/// The parts of a model as an icon draws them (marker nodes left out).
void collectParts(const Model& model, int node, const glm::mat4& parent, std::vector<ui::IconPart>& parts)
{
    const ModelNode& n = model.nodes[size_t(node)];
    for (const char* marker : {"SNAP_", "BOX_", "EXCL_"})
        if (n.name.rfind(marker, 0) == 0) return;
    const glm::mat4 world = parent * n.local;
    if (n.mesh >= 0 && size_t(n.mesh) < model.meshes.size() && model.meshes[size_t(n.mesh)]) {
        ui::IconPart part;
        part.mesh = model.meshes[size_t(n.mesh)];
        if (size_t(n.mesh) < model.meshMaterials.size()) part.materials = model.meshMaterials[size_t(n.mesh)];
        part.transform = world;
        parts.push_back(std::move(part));
    }
    for (int c : n.children) collectParts(model, c, world, parts);
}

} // namespace

struct AssetThumbnails::Result {
    ImagePixels pixels;
    int sourceWidth = 0, sourceHeight = 0;
    bool ok = false;
};

AssetThumbnails::~AssetThumbnails()
{
    for (auto& [path, e] : m_entries) e.job.cancel();
}

size_t AssetThumbnails::pending() const
{
    size_t n = m_drawQueue.size();
    for (const auto& [path, e] : m_entries) n += e.state == Entry::State::Decoding;
    return n;
}

std::shared_ptr<Texture> AssetThumbnails::get(const std::string& path)
{
    auto [it, added] = m_entries.try_emplace(path);
    Entry& e = it->second;
    if (!added) return e.texture;
    const std::string ext = lowerExtension(path);
    if (ext == ".prefab" || ((ext == ".gltf" || ext == ".glb") && modelPreviews)) {
        m_drawQueue.push_back(path);
        return nullptr;
    }
    if (!isImage(ext)) {
        e.state = Entry::State::None;
        return nullptr;
    }
    fs::path source;
    try {
        source = m_engine.assets().resolve(path);
    } catch (const std::exception&) {
        e.state = Entry::State::None;
        return nullptr;
    }
    const fs::path& cacheDir = m_engine.assets().cooking().cacheDir;
    const fs::path cached = cacheDir.empty() ? fs::path() : cacheDir / "editor-thumbnails" / (path + ".png");
    auto result = std::make_shared<Result>();
    e.result = result;
    e.state = Entry::State::Decoding;
    e.job = jobs::submit(
        [source, cached, result](const std::atomic<bool>& cancelled) {
            if (cancelled) return;
            int w = 0, h = 0, comp = 0;
            if (stbi_info(source.string().c_str(), &w, &h, &comp)) {
                result->sourceWidth = w;
                result->sourceHeight = h;
            }
            if (const fs::path fresh = freshCache(cached, source, ".texture"); !fresh.empty()) {
                try {
                    result->pixels = loadImagePixels(fresh);
                } catch (const std::exception&) {
                    result->pixels = {};
                }
                result->ok = result->pixels.width > 0;
                if (result->ok) return;
            }
            try {
                result->pixels = shrink(loadImagePixels(source), kSize);
                result->ok = result->pixels.width > 0;
            } catch (const std::exception&) {
                result->ok = false;
            }
            if (result->ok && !cached.empty()) {
                std::error_code ec;
                fs::create_directories(cached.parent_path(), ec);
                savePng(cached, result->pixels);
            }
        },
        jobs::Lane::Background);
    return nullptr;
}

void AssetThumbnails::sourceSize(const std::string& path, int& width, int& height) const
{
    auto it = m_entries.find(path);
    width = it == m_entries.end() ? 0 : it->second.sourceWidth;
    height = it == m_entries.end() ? 0 : it->second.sourceHeight;
}

void AssetThumbnails::forget(const std::string& path)
{
    auto it = m_entries.find(path);
    if (it == m_entries.end()) return;
    it->second.job.cancel();
    m_entries.erase(it);
    m_drawQueue.erase(std::remove(m_drawQueue.begin(), m_drawQueue.end(), path), m_drawQueue.end());
    // A stale disk copy is re-made (its asset or settings file is newer); a
    // settings change that kept the file times (rare) is caught by deleting it.
    const fs::path& cacheDir = m_engine.assets().cooking().cacheDir;
    if (!cacheDir.empty()) {
        std::error_code ec;
        fs::remove(cacheDir / "editor-thumbnails" / (path + ".png"), ec);
    }
}

void AssetThumbnails::finishDecode(const std::string& path, Entry& e)
{
    const Result& r = *e.result;
    e.sourceWidth = r.sourceWidth;
    e.sourceHeight = r.sourceHeight;
    if (!r.ok) {
        e.state = Entry::State::None;
    } else {
        e.texture = Texture::create2D(m_engine.renderer(), uint32_t(r.pixels.width), uint32_t(r.pixels.height), VK_FORMAT_R8G8B8A8_SRGB,
                                      r.pixels.rgba.data(), r.pixels.rgba.size(), false, SamplerType::LinearClamp, "thumb:" + path);
        e.state = Entry::State::Ready;
        ++m_made;
        if (onPixels) onPixels(path, r.pixels);
    }
    e.result.reset();
}

void AssetThumbnails::drawOne(const std::string& path, Entry& e)
{
    e.state = Entry::State::None;
    if (lowerExtension(path) == ".prefab") {
        ImagePixels pixels;
        if (onPixels && ui::prefabIconPixels(path, pixels)) onPixels(path, pixels);
        if ((e.texture = ui::prefabIcon(path))) e.state = Entry::State::Ready;
    } else {
        fs::path source;
        try {
            source = m_engine.assets().resolve(path);
        } catch (const std::exception&) {
            return;
        }
        const fs::path& cacheDir = m_engine.assets().cooking().cacheDir;
        const fs::path cached = cacheDir.empty() ? fs::path() : cacheDir / "editor-thumbnails" / (path + ".png");
        ImagePixels pixels;
        if (const fs::path fresh = freshCache(cached, source, ".model"); !fresh.empty()) {
            try {
                pixels = loadImagePixels(fresh);
            } catch (const std::exception&) {
                pixels = {};
            }
        }
        if (pixels.width == 0) {
            try {
                const std::shared_ptr<Model> model = m_engine.assets().loadModel(path);
                std::vector<ui::IconPart> parts;
                for (int root : model->roots) collectParts(*model, root, glm::mat4(1.0f), parts);
                if (parts.empty()) return;
                pixels.rgba = ui::renderIconPixels(m_engine.renderer(), parts, uint32_t(kSize));
                pixels.width = pixels.height = kSize;
            } catch (const std::exception& ex) {
                log::warn("Thumbnail of {}: {}", path, ex.what());
                return;
            }
            if (pixels.rgba.size() != size_t(kSize) * kSize * 4) return;
            if (!cached.empty()) {
                std::error_code ec;
                fs::create_directories(cached.parent_path(), ec);
                savePng(cached, pixels);
            }
        }
        e.texture = Texture::create2D(m_engine.renderer(), uint32_t(pixels.width), uint32_t(pixels.height), VK_FORMAT_R8G8B8A8_SRGB,
                                      pixels.rgba.data(), pixels.rgba.size(), false, SamplerType::LinearClamp, "thumb:" + path);
        e.state = Entry::State::Ready;
        if (onPixels) onPixels(path, pixels);
    }
    if (e.state == Entry::State::Ready) ++m_made;
}

void AssetThumbnails::update()
{
    for (auto& [path, e] : m_entries)
        if (e.state == Entry::State::Decoding && e.job.done()) finishDecode(path, e);
    // One model or prefab per frame: drawing them waits for the GPU.
    while (!m_drawQueue.empty()) {
        const std::string path = m_drawQueue.front();
        m_drawQueue.pop_front();
        auto it = m_entries.find(path);
        if (it == m_entries.end() || it->second.state != Entry::State::Waiting) continue;
        drawOne(path, it->second);
        break;
    }
}

} // namespace ve
