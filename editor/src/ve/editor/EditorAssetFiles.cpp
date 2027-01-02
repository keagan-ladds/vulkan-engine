// Editor: the asset files. The list of them (scanned on a worker), adding them
// to the scene by type, what is known about their cooked copies, and their cook
// settings (textures: .texture, models: .model, sounds: .audio). See Editor.hpp.

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/Cook.hpp"
#include "ve/assets/Cookers.hpp"
#include "ve/audio/Audio.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Window.hpp"
#include "ve/core/Log.hpp"
#include "ve/editor/Editor.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"

#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

namespace ve {

using namespace editor_internal;
namespace fs = std::filesystem;

namespace {

/// The material names of a glTF (.gltf, or a .glb's JSON chunk): a model's material slots.
std::vector<std::string> gltfMaterialNames(const fs::path& file)
{
    std::vector<std::string> names;
    std::ifstream in(file, std::ios::binary);
    if (!in) return names;
    std::string text;
    if (lowerExtension(file.string()) == ".glb") {
        uint32_t header[5] = {};
        in.read(reinterpret_cast<char*>(header), sizeof(header)); // magic, version, length, chunk length, chunk type
        if (!in || header[0] != 0x46546C67u || header[4] != 0x4E4F534Au) return names;
        text.resize(header[3]);
        in.read(text.data(), std::streamsize(text.size()));
    } else {
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    try {
        const Json j = Json::parse(text);
        if (j.contains("materials"))
            for (const Json& m : j["materials"]) names.push_back(m.value("name", std::string()));
    } catch (const std::exception&) {
        names.clear();
    }
    names.erase(std::remove(names.begin(), names.end(), std::string()), names.end());
    return names;
}

bool writeSettingsFile(const fs::path& file, const Json& content, std::string& error)
{
    const std::string text = content.dump(2) + "\n";
    return writeFileReplacing(file, text.data(), text.size(), &error);
}

std::string folderOf(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string leafOf(const std::string& folder)
{
    const size_t slash = folder.rfind('/');
    return slash == std::string::npos ? folder : folder.substr(slash + 1);
}

} // namespace

// -----------------------------------------------------------------------------
// Kinds of assets
// -----------------------------------------------------------------------------

namespace {

// By the extension alone, without the registered types (which only the main thread may ask for): those are Other.
AssetType builtInTypeOf(const std::string& path)
{
    const std::string ext = lowerExtension(path);
    if (ext == ".gltf" || ext == ".glb") return AssetType::Model;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" || ext == ".r16" || ext == ".raw")
        return AssetType::Texture;
    if (ext == ".prefab") return AssetType::Prefab;
    if (ext == ".material") return AssetType::Material;
    if (ext == ".biome") return AssetType::Biome;
    if (ext == ".subbiome") return AssetType::SubBiome;
    if (ext == ".foliage") return AssetType::Foliage;
    if (ext == ".grass") return AssetType::Grass;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac") return AssetType::Audio;
    if (ext == ".json") return path.rfind("scenes/", 0) == 0 ? AssetType::Scene : AssetType::Data;
    return AssetType::Other;
}

} // namespace

AssetType assetTypeOf(const std::string& path)
{
    const AssetType type = builtInTypeOf(path);
    return type == AssetType::Other && TypeRegistry::get().ofAsset(path) ? AssetType::Custom : type;
}

AssetKind assetKindOf(const std::string& path)
{
    const AssetType type = assetTypeOf(path);
    if (type == AssetType::Custom) {
        const AssetTypeInfo& a = TypeRegistry::get().ofAsset(path)->asset;
        const glm::uvec3 c(glm::clamp(a.color, 0.0f, 1.0f) * 255.0f + 0.5f);
        return {a.title, a.badge, 0xff000000u | c.b << 16 | c.g << 8 | c.r};
    }
    std::string title = assetTypeName(type); // ("Textures" -> "Texture")
    if (type != AssetType::Grass && title.ends_with('s')) title.pop_back();
    return {title, assetTypeBadge(type), assetTypeColor(type)};
}

// A short tag drawn on an asset's tile ("MDL").
const char* assetTypeBadge(AssetType t)
{
    static const char* kBadges[] = {"MDL", "IMG", "PFB", "MAT", "BIO", "SUB", "FOL", "GRS", "SND", "AST", "SCN", "DAT", "?"};
    return kBadges[int(t)];
}

// The type's name for menus and the filter ("Models").
const char* assetTypeName(AssetType t)
{
    static const char* kNames[] = {"Models", "Textures", "Prefabs", "Materials", "Biomes", "Sub-biomes", "Foliage", "Grass", "Sounds", "Other kinds", "Scenes", "Data", "Other"};
    return kNames[int(t)];
}

// The type's colour (tiles, badges), as ImGui's packed ABGR.
uint32_t assetTypeColor(AssetType t)
{
    static const uint32_t kColors[] = {0xff4fb0e8u, 0xff6ad16au, 0xffe8a34fu, 0xffd46ad4u, 0xff50c8a0u, 0xff70b8c0u, 0xff3fa05au,
                                       0xff7fd8b0u, 0xffe07a9au, 0xffd89ab0u, 0xff58d8f0u, 0xffb0b0b0u, 0xff909090u};
    return kColors[int(t)];
}

// -----------------------------------------------------------------------------
// Placing assets
// -----------------------------------------------------------------------------

bool Editor::canPlace(const std::string& path)
{
    switch (assetTypeOf(path)) {
    case AssetType::Model:
    case AssetType::Prefab:
    case AssetType::Audio:
    case AssetType::Texture: return true;
    case AssetType::Custom: {
        const TypeInfo* type = TypeRegistry::get().ofAsset(path);
        return type && !type->asset.component.empty();
    }
    default: return false;
    }
}

GameObject* Editor::placeAsset(const std::string& path, const glm::vec3& p)
{
    const std::string name = fs::path(path).stem().string();
    const Json position = {p.x, p.y, p.z};
    GameObject* made = nullptr;
    switch (assetTypeOf(path)) {
    case AssetType::Model:
        made = createObject({{"type", "GameObject"}, {"name", name}, {"position", position},
                             {"components", Json::array({{{"type", "ModelInstance"}, {"fields", {{"path", path}, {"staticColliders", true}}}}})}},
                            nullptr, "Add " + name);
        break;
    case AssetType::Prefab:
        if (!prefab::load(path)) {
            m_status = failureText("load " + path, "the prefab is missing or damaged");
            m_statusTime = 3.0f;
            return nullptr;
        }
        made = createObject({{"prefab", path}, {"position", position}}, nullptr, "Add " + name);
        break;
    case AssetType::Audio:
        made = createObject({{"type", "GameObject"}, {"name", name}, {"position", position},
                             {"components", Json::array({{{"type", "AudioSource"}, {"fields", {{"clip", path}}}}})}},
                            nullptr, "Add " + name);
        break;
    case AssetType::Texture: {
        // A decal projecting it straight down (like Create > Decal).
        const float h = 0.70710678f;
        made = createObject({{"type", "GameObject"}, {"name", name}, {"position", position}, {"rotation", {-h, 0.0f, 0.0f, h}},
                             {"scale", {2.0f, 2.0f, 1.0f}},
                             {"components", Json::array({{{"type", "DecalProjector"}, {"fields", {{"albedo", path}}}}})}},
                            nullptr, "Add decal " + name);
        break;
    }
    case AssetType::Custom: {
        const TypeInfo* type = TypeRegistry::get().ofAsset(path);
        if (!type || type->asset.component.empty()) return nullptr;
        made = createObject({{"type", "GameObject"}, {"name", name}, {"position", position},
                             {"components", Json::array({{{"type", type->asset.component}, {"fields", {{type->asset.field, path}}}}})}},
                            nullptr, "Add " + name);
        break;
    }
    default: return nullptr;
    }
    if (made) select(made);
    return made;
}

void Editor::openOrPlaceAsset(const std::string& path)
{
    switch (assetTypeOf(path)) {
    case AssetType::Model:
    case AssetType::Prefab:
    case AssetType::Audio: {
        const ImGuiIO& io = ImGui::GetIO();
        const ViewProjector view = ViewProjector::from(m_engine->renderer().frameData().camera, {io.DisplaySize.x, io.DisplaySize.y});
        glm::vec3 p = view.eye + glm::vec3(0.0f, -1.0f, 0.0f);
        if (auto g = groundUnder(view, view.size * 0.5f)) p = *g;
        else {
            glm::vec3 o, d;
            view.ray(view.size * 0.5f, o, d);
            p = o + d * 8.0f;
        }
        placeAsset(path, p);
        break;
    }
    case AssetType::Scene: confirmUnsaved([this, path] { openScene(path); }); break;
    case AssetType::Material:
    case AssetType::Biome:
    case AssetType::SubBiome:
    case AssetType::Foliage:
    case AssetType::Grass:
    case AssetType::Custom: openAsset(path); break;
    default: browseTo(path); break;
    }
}

glm::vec3 Editor::pointUnder(glm::vec2 pixel) const
{
    const VkExtent2D size = m_engine->window().drawableSize();
    const ViewProjector view = ViewProjector::from(m_engine->renderer().frameData().camera, {float(size.width), float(size.height)});
    if (const auto ground = groundUnder(view, pixel)) return *ground;
    glm::vec3 o, d;
    view.ray(pixel, o, d);
    return o + d * 8.0f;
}

void Editor::drawDropPoint()
{
    if (!m_dropPoint) return;
    const ImGuiIO& io = ImGui::GetIO();
    DebugDraw dd(ImGui::GetForegroundDrawList(), ViewProjector::from(m_engine->renderer().frameData().camera, {io.DisplaySize.x, io.DisplaySize.y}));
    dd.circle(*m_dropPoint, glm::vec3(0.0f, 1.0f, 0.0f), 0.5f, IM_COL32(255, 220, 80, 255));
    dd.line(*m_dropPoint, *m_dropPoint + glm::vec3(0.0f, 1.0f, 0.0f), IM_COL32(255, 220, 80, 255));
}

// -----------------------------------------------------------------------------
// The list of asset files
// -----------------------------------------------------------------------------

// Walking the asset folders takes a quarter of a second or more, so a worker does
// it: the job owns everything it touches, and the last list stays until
// updateAssetList() takes the new one.
void Editor::scanBrowser()
{
    if (m_browserScan) {
        m_browserScanAgain = true; // it may have passed what changed: again when it's done
        return;
    }
    m_browserScanAge = 0.0f;
    m_browserScanAgain = false;
    m_browserScan = std::make_shared<BrowserScan>();
    m_browserScanJob = jobs::submit(
        [roots = m_engine->assets().searchPaths(), scan = m_browserScan](const std::atomic<bool>& cancelled) {
            readAssetFolders(roots, *scan, cancelled);
        },
        jobs::Lane::Background);
}

void Editor::updateAssetList()
{
    m_thumbnails->update();
    if (!m_browserScan && (m_browserScanAgain || (m_assetListsShown && m_browserScanAge > 5.0f))) scanBrowser();
    m_assetListsShown = false;
    if (!m_browserScan || !m_browserScanJob.done()) return;
    if (m_browserScan->complete) { // (else it failed or was cancelled: the last list stays)
        for (AssetFile& f : m_browserScan->entries)
            if (f.type == AssetType::Other) f.type = assetTypeOf(f.path); // (the worker can't ask for the registered types)
        const auto same = [](const AssetFile& a, const AssetFile& b) { return a.path == b.path && a.bytes == b.bytes && a.type == b.type; };
        if (m_browserFolders != m_browserScan->folders || !std::equal(m_browserEntries.begin(), m_browserEntries.end(), m_browserScan->entries.begin(), m_browserScan->entries.end(), same))
            ++m_assetListVersion;
        m_browserEntries = std::move(m_browserScan->entries);
        m_browserFolders = std::move(m_browserScan->folders);
        m_assetLists.clear();
    }
    m_browserScan.reset();
    m_browserScanJob = {};
}

void Editor::readAssetFolders(const std::vector<std::filesystem::path>& roots, BrowserScan& out, const std::atomic<bool>& cancelled)
{
    std::set<std::string> seen, folders{""};
    for (const auto& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (cancelled) return;
            if (ec) break;
            // (lexically: fs::relative asks the disk about every folder on the way, for every file)
            const std::string rel = it->path().lexically_relative(root).generic_string();
            if (rel.empty()) continue;
            if (it->is_directory(ec)) {
                if (rel[0] == '.' || leafOf(rel)[0] == '.') it.disable_recursion_pending();
                else folders.insert(rel);
                continue;
            }
            if (!it->is_regular_file(ec) || hiddenAssetFile(rel) || !seen.insert(rel).second) continue;
            AssetFile e;
            e.path = rel;
            e.folder = folderOf(rel);
            e.name = it->path().filename().string();
            e.type = builtInTypeOf(rel);
            e.bytes = uint64_t(it->file_size(ec));
            out.entries.push_back(std::move(e));
        }
    }
    std::sort(out.entries.begin(), out.entries.end(), [](const AssetFile& a, const AssetFile& b) { return a.path < b.path; });
    out.folders.assign(folders.begin(), folders.end());
    out.complete = true;
}

bool Editor::assetBrowserLists(const std::string& path) const
{
    return std::any_of(m_browserEntries.begin(), m_browserEntries.end(), [&](const AssetFile& e) { return e.path == path; });
}

void Editor::browseTo(const std::string& path)
{
    m_browserSelected = path;
    ++m_browseRequests;
}

// -----------------------------------------------------------------------------
// What is known about a file
// -----------------------------------------------------------------------------

std::vector<std::string> Editor::materialSlots(const std::string& modelPath) const
{
    try {
        return gltfMaterialNames(m_engine->assets().resolve(modelPath));
    } catch (const std::exception&) {
        return {};
    }
}

std::string Editor::cookedState(const std::string& path) const
{
    fs::path source;
    try {
        source = m_engine->assets().resolve(path);
    } catch (const std::exception&) {
        return {};
    }
    const Cooker* c = cookerFor(source);
    if (!c) return {};
    const fs::path& cacheDir = m_engine->assets().cooking().cacheDir;
    if (cacheDir.empty()) return "Processing is off. The original file is used.";
    const bool onDemand = m_engine->assets().cooking().cookOnDemand;
    switch (c->check(c->cookedPath(cacheDir, path), source)) {
    case CookedState::Current: return "Ready";
    case CookedState::Stale: return onDemand ? "Out of date. Updates on next load." : "Out of date. Updates when the assets are processed.";
    case CookedState::Unusable: return onDemand ? "Not processed yet. Happens on first load." : "Not processed yet. The original file is used.";
    }
    return {};
}

// -----------------------------------------------------------------------------
// Saving settings
// -----------------------------------------------------------------------------

bool Editor::saveTextureSettings(const std::string& imagePath, const TextureSettings& settings)
{
    std::string error;
    fs::path file;
    try {
        file = TextureSettings::settingsFile(m_engine->assets().resolve(imagePath));
    } catch (const std::exception& e) {
        error = e.what();
    }
    const bool ok = !file.empty() && writeSettingsFile(file, settings.toJson(), error);
    if (ok) {
        m_engine->assets().reloadTexture(imagePath);
        if (m_thumbnails) m_thumbnails->forget(imagePath);
    }
    m_status = ok ? "Saved the import settings of " + imagePath : failureText("save the import settings of " + imagePath, error);
    m_statusTime = 3.0f;
    return ok;
}

bool Editor::saveModelSettings(const std::string& modelPath, const ModelSettings& settings, bool cookNow)
{
    std::string error;
    fs::path source, file;
    try {
        source = m_engine->assets().resolve(modelPath);
        file = ModelSettings::settingsFile(source);
    } catch (const std::exception& e) {
        error = e.what();
    }
    bool ok = !file.empty() && writeSettingsFile(file, settings.toJson(), error);
    if (ok) {
        m_engine->assets().forgetModel(modelPath);
        if (m_thumbnails) m_thumbnails->forget(modelPath);
        m_status = "Saved the import settings. Plants update now, other objects when they load next.";
    }
    if (!ok) m_status = failureText("save the import settings of " + modelPath, error);
    if (ok && cookNow) {
        const fs::path& cacheDir = m_engine->assets().cooking().cacheDir;
        const Cooker* c = cookerFor(source);
        if (cacheDir.empty() || !c) {
            m_status = "Saved the import settings. Processing is off in this project, so the original file is used.";
        } else {
            const Cooker::Result r = c->cook(source, c->cookedPath(cacheDir, modelPath), nullptr);
            ok = r.ok;
            m_status = r.ok ? "Processed " + modelPath : failureText("process " + modelPath, r.error);
            log::info("Editor: {} {}", m_status, r.summary);
        }
    }
    m_statusTime = 4.0f;
    return ok;
}

bool Editor::saveAudioSettings(const std::string& soundPath, const AudioSettings& settings)
{
    std::string error;
    fs::path file;
    try {
        file = AudioSettings::settingsFile(m_engine->assets().resolve(soundPath));
    } catch (const std::exception& e) {
        error = e.what();
    }
    const bool ok = !file.empty() && writeSettingsFile(file, settings.toJson(), error);
    m_status = ok ? "Saved the import settings. They apply the next time the sound is processed." : failureText("save the import settings of " + soundPath, error);
    m_statusTime = 3.0f;
    return ok;
}

bool Editor::resetAssetSettings(const std::string& path)
{
    fs::path source;
    try {
        source = m_engine->assets().resolve(path);
    } catch (const std::exception&) {
        return false;
    }
    fs::path file;
    switch (assetTypeOf(path)) {
    case AssetType::Texture: file = TextureSettings::settingsFile(source); break;
    case AssetType::Model: file = ModelSettings::settingsFile(source); break;
    case AssetType::Audio: file = AudioSettings::settingsFile(source); break;
    default: return false;
    }
    std::error_code ec;
    if (!fs::remove(file, ec)) return false;
    if (assetTypeOf(path) == AssetType::Texture) m_engine->assets().reloadTexture(path);
    if (assetTypeOf(path) == AssetType::Model) m_engine->assets().forgetModel(path);
    if (m_thumbnails) m_thumbnails->forget(path);
    m_status = "Back to the default import settings for " + path;
    m_statusTime = 3.0f;
    return true;
}

} // namespace ve
