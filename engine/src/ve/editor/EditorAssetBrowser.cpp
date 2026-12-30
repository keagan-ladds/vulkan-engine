// Editor: the asset browser (View > Asset browser). Folders on the left, the
// assets of the open folder (or every match of the search) as tiles with
// thumbnails in the middle, the selected asset's details on the right: its
// size, its cooked copy, and its cook settings (textures: .texture, models:
// .model, sounds: .audio), edited and saved here. Assets go into the scene by
// double-click, "Add to scene" or dragging them onto the viewport; dragging
// one onto an asset field in the inspector sets it. See Editor.hpp.

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/Cook.hpp"
#include "ve/assets/Cookers.hpp"
#include "ve/audio/Audio.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/editor/Editor.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/ui/Gui.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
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

std::string humanBytes(uint64_t bytes)
{
    char buf[32];
    if (bytes >= 1024ull * 1024ull) std::snprintf(buf, sizeof(buf), "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024ull) std::snprintf(buf, sizeof(buf), "%.0f KB", double(bytes) / 1024.0);
    else std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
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

/// Draws a combo over `names`; true when `value` changed.
bool comboOf(const char* label, int& value, std::initializer_list<const char*> names)
{
    const int n = int(names.size());
    const char* const* items = names.begin();
    bool changed = false;
    if (ImGui::BeginCombo(label, value >= 0 && value < n ? items[value] : "?")) {
        for (int i = 0; i < n; ++i)
            if (ImGui::Selectable(items[i], i == value)) {
                value = i;
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

} // namespace

// -----------------------------------------------------------------------------
// Placing assets
// -----------------------------------------------------------------------------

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
            m_status = "Can't load prefab " + path;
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
    case AssetType::Foliage:
    case AssetType::Grass: openAsset(path); break;
    default: browseTo(path); break;
    }
}

void Editor::assetDragSource(const std::string& path)
{
    if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) return;
    ImGui::SetDragDropPayload("VE_ASSET", path.c_str(), path.size() + 1);
    drawAssetThumb(path, 48.0f);
    ImGui::SameLine();
    ImGui::TextUnformatted(path.c_str());
    const AssetType t = assetTypeOf(path);
    if (t == AssetType::Model || t == AssetType::Prefab || t == AssetType::Audio || t == AssetType::Texture)
        ImGui::TextDisabled("Drop on the scene to add it, or on a matching field");
    else
        ImGui::TextDisabled("Drop on a matching field");
    m_dragAsset = path;
    ImGui::EndDragDropSource();
}

void Editor::handleAssetDrop()
{
    if (m_dragAsset.empty()) return;
    const ImGuiIO& io = ImGui::GetIO();
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || ImGui::IsAnyItemHovered();
    const ViewProjector view = ViewProjector::from(m_engine->renderer().frameData().camera, {io.DisplaySize.x, io.DisplaySize.y});
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
    const AssetType t = assetTypeOf(m_dragAsset);
    const bool placeable = t == AssetType::Model || t == AssetType::Prefab || t == AssetType::Audio || t == AssetType::Texture;
    std::optional<glm::vec3> at;
    if (placeable && !overUi) {
        at = groundUnder(view, mouse);
        if (!at) {
            glm::vec3 o, d;
            view.ray(mouse, o, d);
            at = o + d * 8.0f;
        }
        // Where it will land.
        DebugDraw dd(ImGui::GetForegroundDrawList(), view);
        dd.circle(*at, glm::vec3(0.0f, 1.0f, 0.0f), 0.5f, IM_COL32(255, 220, 80, 255));
        dd.line(*at, *at + glm::vec3(0.0f, 1.0f, 0.0f), IM_COL32(255, 220, 80, 255));
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if (at) placeAsset(m_dragAsset, *at);
        m_dragAsset.clear();
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_dragAsset.clear();
    }
}

// -----------------------------------------------------------------------------
// The browser window
// -----------------------------------------------------------------------------

// Walking the asset folders takes a quarter of a second or more, so a worker does
// it: the job owns everything it touches, and the browser shows the last list
// until updateBrowserScan() takes the new one.
void Editor::scanBrowser()
{
    if (m_browserScan) {
        m_browserScanAge = 1e9f; // it may have passed what changed: again when it's done
        return;
    }
    m_browserScanAge = 0.0f;
    m_browserScan = std::make_shared<BrowserScan>();
    m_browserScanJob = jobs::submit(
        [roots = m_engine->assets().searchPaths(), scan = m_browserScan](const std::atomic<bool>& cancelled) {
            readAssetFolders(roots, *scan, cancelled);
        },
        jobs::Lane::Background);
}

void Editor::updateBrowserScan()
{
    if (!m_browserScan || !m_browserScanJob.done()) return;
    if (m_browserScan->complete) { // (else it failed or was cancelled: the last list stays)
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
            BrowserEntry e;
            e.path = rel;
            e.folder = folderOf(rel);
            e.name = it->path().filename().string();
            e.type = assetTypeOf(rel);
            e.bytes = uint64_t(it->file_size(ec));
            out.entries.push_back(std::move(e));
        }
    }
    std::sort(out.entries.begin(), out.entries.end(), [](const BrowserEntry& a, const BrowserEntry& b) { return a.path < b.path; });
    out.folders.assign(folders.begin(), folders.end());
    out.complete = true;
}

bool Editor::assetBrowserLists(const std::string& path) const
{
    return std::any_of(m_browserEntries.begin(), m_browserEntries.end(), [&](const BrowserEntry& e) { return e.path == path; });
}

void Editor::browseTo(const std::string& path)
{
    m_browserSelected = path;
    if (!path.empty()) {
        m_browserFolder = folderOf(path);
        m_browserOpen = true;
    }
    loadBrowserSettings();
}

void Editor::drawAssetThumb(const std::string& path, float size)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const AssetType t = assetTypeOf(path);
    std::shared_ptr<Texture> tex = m_thumbnails ? m_thumbnails->get(path) : nullptr;
    void* id = tex ? ui::System::get().textureId(tex) : nullptr;
    if (id) {
        // Fit, keeping its shape; a checkerboard shows transparency.
        const float w = float(tex->width()), h = float(tex->height());
        const float s = size / std::max(w, h);
        const ImVec2 a(p.x + (size - w * s) * 0.5f, p.y + (size - h * s) * 0.5f), b(a.x + w * s, a.y + h * s);
        list->AddRectFilled(a, b, IM_COL32(60, 60, 60, 255));
        const float cell = std::max(4.0f, size / 8.0f);
        for (float y = a.y; y < b.y; y += cell)
            for (float x = a.x + (int((y - a.y) / cell) % 2 ? cell : 0.0f); x < b.x; x += cell * 2.0f)
                list->AddRectFilled({x, y}, {std::min(x + cell, b.x), std::min(y + cell, b.y)}, IM_COL32(85, 85, 85, 255));
        list->AddImage(ImTextureID(id), a, b);
    } else {
        const uint32_t c = assetTypeColor(t);
        list->AddRectFilled(p, {p.x + size, p.y + size}, (c & 0x00ffffffu) | 0x40000000u, 6.0f);
        list->AddRect(p, {p.x + size, p.y + size}, c, 6.0f, 0, 1.5f);
        const char* badge = assetTypeBadge(t);
        const ImVec2 ts = ImGui::CalcTextSize(badge);
        list->AddText({p.x + (size - ts.x) * 0.5f, p.y + (size - ts.y) * 0.5f}, c, badge);
    }
    ImGui::Dummy({size, size});
}

void Editor::drawAssetBrowser()
{
    if (!m_thumbnails) m_thumbnails = std::make_unique<AssetThumbnails>(*m_engine);
    m_thumbnails->update();
    // The pickers and menus list from the same scan (listAssets), the browser open or not.
    updateBrowserScan();
    if (m_browserScanAge > 5.0f && !m_browserScan && (m_browserOpen || m_assetListsShown)) scanBrowser();
    m_assetListsShown = false;
    if (!m_browserOpen) return;
    const ImGuiIO& io = ImGui::GetIO();

    const float height = 280.0f;
    ImGui::SetNextWindowPos(ImVec2(kHierarchyWidth, io.DisplaySize.y - height), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(std::max(400.0f, io.DisplaySize.x - kHierarchyWidth - kInspectorWidth), height), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Assets###assetBrowser", &m_browserOpen)) {
        ImGui::End();
        return;
    }
    // Toolbar: search, type, tile size.
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##search", "Search all assets...", m_browserSearch, sizeof(m_browserSearch));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::BeginCombo("##type", m_browserType < 0 ? "All types" : assetTypeName(AssetType(m_browserType)))) {
        if (ImGui::Selectable("All types", m_browserType < 0)) m_browserType = -1;
        for (int t = 0; t <= int(AssetType::Other); ++t)
            if (ImGui::Selectable(assetTypeName(AssetType(t)), t == m_browserType)) m_browserType = t;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::SliderFloat("##size", &m_browserThumb, 40.0f, 128.0f, "tiles %.0f");
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) scanBrowser();
    ImGui::SameLine();
    ImGui::Checkbox("Model previews", &m_thumbnails->modelPreviews);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw models for their thumbnails (loads each model once; off: a badge)");
    ImGui::SameLine();
    ImGui::TextDisabled("%zu assets", m_browserEntries.size());

    const float detailsWidth = 300.0f, foldersWidth = 170.0f;
    ImGui::BeginChild("##folders", ImVec2(foldersWidth, 0.0f), true);
    drawBrowserFolders();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##grid", ImVec2(std::max(100.0f, ImGui::GetContentRegionAvail().x - detailsWidth - 8.0f), 0.0f), true);
    drawBrowserGrid();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##details", ImVec2(0.0f, 0.0f), true);
    drawBrowserDetails();
    ImGui::EndChild();
    ImGui::End();
}

void Editor::drawBrowserFolders()
{
    // A tree of the folders (m_browserFolders is sorted: parents come before their children).
    std::function<void(const std::string&)> node = [&](const std::string& folder) {
        std::vector<std::string> children;
        for (const std::string& f : m_browserFolders)
            if (!f.empty() && folderOf(f) == folder) children.push_back(f);
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
        if (folder == m_browserFolder) flags |= ImGuiTreeNodeFlags_Selected;
        if (folder.empty() || m_browserFolder.rfind(folder + "/", 0) == 0) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        const bool open = ImGui::TreeNodeEx(folder.empty() ? "assets" : (folder + "##f").c_str(), flags, "%s",
                                            folder.empty() ? "assets" : leafOf(folder).c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            m_browserFolder = folder;
            m_browserSearch[0] = 0;
        }
        if (open) {
            for (const std::string& c : children) node(c);
            ImGui::TreePop();
        }
    };
    node("");
}

void Editor::drawBrowserGrid()
{
    const std::string query = m_browserSearch;
    // What to show: the folder's subfolders and files, or every match of the search.
    std::vector<std::string> subfolders;
    std::vector<const BrowserEntry*> files;
    if (query.empty()) {
        for (const std::string& f : m_browserFolders)
            if (!f.empty() && folderOf(f) == m_browserFolder) subfolders.push_back(f);
    }
    for (const BrowserEntry& e : m_browserEntries) {
        if (m_browserType >= 0 && int(e.type) != m_browserType) continue;
        if (query.empty() ? e.folder != m_browserFolder : !matchesQuery(e.path, query)) continue;
        files.push_back(&e);
    }
    // Breadcrumb.
    if (query.empty()) {
        if (ImGui::SmallButton("assets")) m_browserFolder.clear();
        std::string acc;
        size_t start = 0;
        while (start < m_browserFolder.size()) {
            const size_t slash = m_browserFolder.find('/', start);
            const std::string part = m_browserFolder.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            acc += (acc.empty() ? "" : "/") + part;
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::TextDisabled("/");
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::SmallButton((part + "##crumb" + acc).c_str())) m_browserFolder = acc;
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
    } else {
        ImGui::TextDisabled("%zu match(es) for \"%s\"", files.size(), query.c_str());
    }
    ImGui::Separator();

    const float size = m_browserThumb;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float tileW = size + 12.0f, tileH = size + ImGui::GetTextLineHeight() + 10.0f;
    const int columns = std::max(1, int((ImGui::GetContentRegionAvail().x + style.ItemSpacing.x) / (tileW + style.ItemSpacing.x)));
    const int count = int(subfolders.size() + files.size());
    const int rows = (count + columns - 1) / columns;
    std::string enterFolder;
    ImGuiListClipper clipper;
    clipper.Begin(rows, tileH + style.ItemSpacing.y);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int col = 0; col < columns; ++col) {
                const int i = row * columns + col;
                if (i >= count) break;
                if (col > 0) ImGui::SameLine();
                const bool isFolder = i < int(subfolders.size());
                const std::string path = isFolder ? subfolders[size_t(i)] : files[size_t(i) - subfolders.size()]->path;
                const std::string label = isFolder ? leafOf(path) : fs::path(path).filename().string();
                ImGui::PushID(path.c_str());
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const bool selected = !isFolder && path == m_browserSelected;
                ImGui::InvisibleButton("##tile", {tileW, tileH});
                const bool hovered = ImGui::IsItemHovered();
                ImDrawList* list = ImGui::GetWindowDrawList();
                if (selected || hovered)
                    list->AddRectFilled(p, {p.x + tileW, p.y + tileH}, selected ? IM_COL32(60, 100, 160, 200) : IM_COL32(255, 255, 255, 25), 4.0f);
                if (isFolder) {
                    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) enterFolder = path;
                    if (ImGui::IsItemClicked()) enterFolder = path;
                    const ImVec2 a(p.x + 6.0f + size * 0.1f, p.y + 6.0f + size * 0.25f), b(p.x + 6.0f + size * 0.9f, p.y + 6.0f + size * 0.85f);
                    list->AddRectFilled({a.x, a.y - size * 0.1f}, {a.x + size * 0.35f, a.y + 2.0f}, IM_COL32(200, 170, 90, 255), 3.0f);
                    list->AddRectFilled(a, b, IM_COL32(225, 190, 100, 255), 3.0f);
                } else {
                    if (ImGui::IsItemClicked()) browseTo(path);
                    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) openOrPlaceAsset(path);
                    assetDragSource(path);
                    if (ImGui::BeginPopupContextItem("##ctx")) {
                        assetContextMenu(path);
                        ImGui::EndPopup();
                    }
                    if (hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) ImGui::SetTooltip("%s", path.c_str());
                    ImGui::SetCursorScreenPos({p.x + 6.0f, p.y + 4.0f});
                    drawAssetThumb(path, size);
                }
                const ImVec4 clip(p.x + 2.0f, p.y, p.x + tileW - 2.0f, p.y + tileH);
                const ImVec2 ts = ImGui::CalcTextSize(label.c_str());
                list->AddText(nullptr, 0.0f, {p.x + std::max(2.0f, (tileW - ts.x) * 0.5f), p.y + size + 8.0f}, ImGui::GetColorU32(ImGuiCol_Text),
                              label.c_str(), nullptr, 0.0f, &clip);
                ImGui::SetCursorScreenPos(p);
                ImGui::Dummy({tileW, tileH});
                ImGui::PopID();
            }
        }
    }
    clipper.End();
    if (count == 0) ImGui::TextDisabled(query.empty() ? "(empty folder)" : "Nothing matches");
    if (!enterFolder.empty()) m_browserFolder = enterFolder;
}

void Editor::assetContextMenu(const std::string& path)
{
    const AssetType t = assetTypeOf(path);
    if (t == AssetType::Model || t == AssetType::Prefab || t == AssetType::Audio || t == AssetType::Texture) {
        if (ImGui::MenuItem(t == AssetType::Texture ? "Add to scene as a decal" : "Add to scene")) openOrPlaceAsset(path);
    }
    if (t == AssetType::Scene && ImGui::MenuItem("Open scene")) confirmUnsaved([this, path] { openScene(path); });
    if ((t == AssetType::Material || t == AssetType::Biome || t == AssetType::Foliage || t == AssetType::Grass) && ImGui::MenuItem("Edit"))
        openAsset(path);
    if (ImGui::MenuItem("Show in browser")) browseTo(path);
    if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(path.c_str());
}

// -----------------------------------------------------------------------------
// Details and cook settings
// -----------------------------------------------------------------------------

void Editor::loadBrowserSettings()
{
    m_browserSettingsOf = m_browserSelected;
    m_browserDirty = false;
    m_browserHasSettings = false;
    m_browserSlots.clear();
    m_browserCookState.clear();
    if (m_browserSelected.empty()) return;
    fs::path source;
    try {
        source = m_engine->assets().resolve(m_browserSelected);
    } catch (const std::exception&) {
        return;
    }
    std::error_code ec;
    switch (assetTypeOf(m_browserSelected)) {
    case AssetType::Texture:
        m_browserTexture = TextureSettings::forImage(source);
        m_browserHasSettings = fs::exists(TextureSettings::settingsFile(source), ec);
        break;
    case AssetType::Model:
        m_browserModel = ModelSettings::forModel(source);
        m_browserHasSettings = fs::exists(ModelSettings::settingsFile(source), ec);
        m_browserSlots = gltfMaterialNames(source);
        break;
    case AssetType::Audio:
        m_browserAudio = AudioSettings::forFile(source);
        m_browserHasSettings = fs::exists(AudioSettings::settingsFile(source), ec);
        break;
    default: break;
    }
    // The cooked copy (reads its header and may hash the source: on select / save only).
    const fs::path& cacheDir = m_engine->assets().cooking().cacheDir;
    if (const Cooker* c = cookerFor(source)) {
        if (cacheDir.empty()) {
            m_browserCookState = "Cooking off (no cook cache): the source is used";
        } else {
            const bool onDemand = m_engine->assets().cooking().cookOnDemand;
            switch (c->check(c->cookedPath(cacheDir, m_browserSelected), source)) {
            case CookedState::Current: m_browserCookState = "Cooked copy: current"; break;
            case CookedState::Stale:
                m_browserCookState = onDemand ? "Cooked copy: stale (made again on the next load)" : "Cooked copy: stale (vecook remakes it)";
                break;
            case CookedState::Unusable:
                m_browserCookState = onDemand ? "Not cooked yet (cooked on the next load)" : "Not cooked (vecook cooks it; the source is used)";
                break;
            }
        }
    }
}

void Editor::drawBrowserDetails()
{
    if (m_browserSelected.empty()) {
        ImGui::TextDisabled("Select an asset to see it here.");
        ImGui::TextDisabled("Double-click: add it / open it.");
        ImGui::TextDisabled("Drag: onto the scene or a field.");
        return;
    }
    if (m_browserSettingsOf != m_browserSelected) loadBrowserSettings();
    const std::string& path = m_browserSelected;
    const AssetType t = assetTypeOf(path);
    drawAssetThumb(path, 96.0f);
    assetDragSource(path);
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextWrapped("%s", fs::path(path).filename().string().c_str());
    ImGui::TextDisabled("%s", assetTypeName(t));
    for (const BrowserEntry& e : m_browserEntries)
        if (e.path == path) ImGui::TextDisabled("%s", humanBytes(e.bytes).c_str());
    int w = 0, h = 0;
    if (m_thumbnails) m_thumbnails->sourceSize(path, w, h);
    if (w > 0) ImGui::TextDisabled("%d x %d px", w, h);
    ImGui::EndGroup();
    ImGui::TextDisabled("%s", path.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy the path");
    if (ImGui::IsItemClicked()) ImGui::SetClipboardText(path.c_str());

    switch (t) {
    case AssetType::Model:
    case AssetType::Prefab:
    case AssetType::Audio:
        if (ImGui::Button("Add to scene")) openOrPlaceAsset(path);
        break;
    case AssetType::Texture:
        if (ImGui::Button("Add as decal")) {
            const ImGuiIO& io = ImGui::GetIO();
            const ViewProjector view = ViewProjector::from(m_engine->renderer().frameData().camera, {io.DisplaySize.x, io.DisplaySize.y});
            if (auto g = groundUnder(view, view.size * 0.5f)) placeAsset(path, *g);
        }
        break;
    case AssetType::Scene:
        if (ImGui::Button("Open scene")) confirmUnsaved([this, path] { openScene(path); });
        break;
    case AssetType::Material:
    case AssetType::Biome:
    case AssetType::Foliage:
    case AssetType::Grass:
        if (ImGui::Button("Edit")) openAsset(path);
        break;
    default: break;
    }
    if (t == AssetType::Audio) {
        ImGui::SameLine();
        if (ImGui::Button("Play")) {
            try {
                if (auto clip = m_engine->assets().loadAudio(path)) m_engine->audio().playOneShot(*clip);
            } catch (const std::exception& e) {
                m_status = e.what();
                m_statusTime = 3.0f;
            }
        }
    }
    if (!m_browserCookState.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", m_browserCookState.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::PushItemWidth(-110.0f);
    switch (t) {
    case AssetType::Texture: drawTextureSettings(); break;
    case AssetType::Model: drawModelSettings(); break;
    case AssetType::Audio: drawAudioSettings(); break;
    default: break;
    }
    ImGui::PopItemWidth();
}

void Editor::drawTextureSettings()
{
    ImGui::SeparatorText("Texture settings");
    TextureSettings& s = m_browserTexture;
    if (!m_browserHasSettings) {
        fs::path source;
        try {
            source = m_engine->assets().resolve(m_browserSelected);
        } catch (const std::exception&) {
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("No .texture file yet: defaults, type %s from the file name", toString(TextureSettings::typeFromName(source)));
        ImGui::PopTextWrapPos();
    }
    bool changed = false;
    int type = int(s.type);
    if (comboOf("Type", type, {"Color (sRGB)", "Data (linear)", "Normal map"})) {
        s.type = TextureType(type);
        changed = true;
    }
    changed |= ImGui::Checkbox("Mipmaps", &s.mipmaps);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Compress", &s.compress);
    static const uint32_t kSizes[] = {0, 64, 128, 256, 512, 1024, 2048, 4096, 8192};
    char sizeLabel[32];
    std::snprintf(sizeLabel, sizeof(sizeLabel), s.maxSize ? "%u px" : "keep", s.maxSize);
    if (ImGui::BeginCombo("Max size", sizeLabel)) {
        for (uint32_t v : kSizes) {
            char l[32];
            std::snprintf(l, sizeof(l), v ? "%u px" : "keep", v);
            if (ImGui::Selectable(l, v == s.maxSize)) {
                s.maxSize = v;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    int cutMode = s.alphaCutoff < 0.0f ? 0 : s.alphaCutoff == 0.0f ? 1 : 2;
    if (comboOf("Alpha mips", cutMode, {"auto", "plain average", "keep coverage"})) {
        s.alphaCutoff = cutMode == 0 ? -1.0f : cutMode == 1 ? 0.0f : 0.5f;
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("keep coverage: mips keep the share of texels above the cutoff, so cut-out leaves don't thin out far away");
    if (cutMode == 2) changed |= ImGui::SliderFloat("Cutoff", &s.alphaCutoff, 0.01f, 1.0f, "%.2f");
    int filter = int(s.filter), wrap = int(s.wrap);
    if (comboOf("Filter", filter, {"Linear", "Nearest (pixel art)"})) {
        s.filter = TextureFilter(filter);
        changed = true;
    }
    if (comboOf("Wrap", wrap, {"Repeat", "Clamp"})) {
        s.wrap = TextureWrap(wrap);
        changed = true;
    }
    m_browserDirty |= changed;
    ImGui::BeginDisabled(!m_browserDirty);
    if (ImGui::Button("Apply")) saveTextureSettings(m_browserSelected, s);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Writes %s.texture and reloads the texture everywhere it's used", fs::path(m_browserSelected).filename().string().c_str());
    ImGui::SameLine();
    if (ImGui::Button("Revert")) loadBrowserSettings();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_browserHasSettings);
    if (ImGui::Button("Defaults")) resetAssetSettings(m_browserSelected);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Deletes the .texture file (settings from the name)");
    ImGui::EndDisabled();
}

void Editor::drawModelSettings()
{
    ImGui::SeparatorText("Model settings");
    ModelSettings& s = m_browserModel;
    bool changed = false;
    changed |= ImGui::SliderInt("Auto LODs", &s.autoLods, 0, 3);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Simplified levels added to meshes that have a single level");
    ImGui::BeginDisabled(s.autoLods == 0);
    changed |= ImGui::SliderFloat("LOD ratio", &s.lodRatio, 0.05f, 0.9f, "%.2f");
    changed |= ImGui::SliderFloat("LOD error", &s.lodMaxError, 0.001f, 0.5f, "%.3f");
    changed |= ImGui::Checkbox("Faceted (low poly)", &s.lodFaceted);
    ImGui::EndDisabled();
    changed |= ImGui::Checkbox("Impostor (far billboard)", &s.impostor);
    if (s.impostor) {
        int frames = int(s.impostorFrames), res = int(s.impostorResolution);
        if (ImGui::SliderInt("Views per side", &frames, 4, 24)) {
            s.impostorFrames = uint32_t(frames);
            changed = true;
        }
        int resIndex = res <= 64 ? 0 : res <= 128 ? 1 : 2;
        if (comboOf("Pixels per view", resIndex, {"64", "128", "256"})) {
            s.impostorResolution = uint32_t(64 << resIndex);
            changed = true;
        }
        changed |= ImGui::SliderFloat("Alpha cutoff", &s.impostorAlphaCutoff, 0.05f, 0.95f, "%.2f");
        changed |= ImGui::ColorEdit3("Background", &s.impostorBackground.x);
    }
    if (!m_browserSlots.empty()) {
        ImGui::SeparatorText("Material files per slot");
        for (const std::string& slot : m_browserSlots) {
            std::string value;
            if (auto it = s.materials.find(slot); it != s.materials.end()) value = it->second;
            ImGui::PushID(slot.c_str());
            if (assetField(slot.c_str(), value, ".material")) {
                if (value.empty()) s.materials.erase(slot);
                else s.materials[slot] = value;
                changed = true;
            }
            ImGui::PopID();
        }
    }
    m_browserDirty |= changed;
    ImGui::BeginDisabled(!m_browserDirty);
    if (ImGui::Button("Save")) saveModelSettings(m_browserSelected, s, false);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Writes the .model file; objects placed or loaded from now on use it (it cooks on the next load)");
    ImGui::SameLine();
    if (ImGui::Button("Save + cook now")) saveModelSettings(m_browserSelected, s, true);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Also cooks it right away (LODs, impostor: can take a while)");
    ImGui::SameLine();
    if (ImGui::Button("Revert")) loadBrowserSettings();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_browserHasSettings);
    if (ImGui::Button("Defaults")) resetAssetSettings(m_browserSelected);
    ImGui::EndDisabled();
}

void Editor::drawAudioSettings()
{
    ImGui::SeparatorText("Sound settings");
    AudioSettings& s = m_browserAudio;
    bool changed = ImGui::Checkbox("Compress (Ogg Vorbis)", &s.compress);
    ImGui::BeginDisabled(!s.compress);
    changed |= ImGui::SliderFloat("Quality", &s.quality, -0.1f, 1.0f, "%.2f");
    ImGui::EndDisabled();
    changed |= ImGui::Checkbox("Mono", &s.mono);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Positional sounds don't need stereo");
    static const uint32_t kRates[] = {0, 22050, 32000, 44100, 48000};
    char rate[24];
    std::snprintf(rate, sizeof(rate), s.sampleRate ? "%u Hz" : "keep", s.sampleRate);
    if (ImGui::BeginCombo("Sample rate", rate)) {
        for (uint32_t r : kRates) {
            char l[24];
            std::snprintf(l, sizeof(l), r ? "%u Hz" : "keep", r);
            if (ImGui::Selectable(l, r == s.sampleRate)) {
                s.sampleRate = r;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    m_browserDirty |= changed;
    ImGui::BeginDisabled(!m_browserDirty);
    if (ImGui::Button("Save")) saveAudioSettings(m_browserSelected, s);
    ImGui::SameLine();
    if (ImGui::Button("Revert")) loadBrowserSettings();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_browserHasSettings);
    if (ImGui::Button("Defaults")) resetAssetSettings(m_browserSelected);
    ImGui::EndDisabled();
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
    m_status = ok ? "Saved " + file.filename().string() : "Can't save texture settings: " + error;
    m_statusTime = 3.0f;
    if (imagePath == m_browserSelected) loadBrowserSettings();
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
        m_status = "Saved " + file.filename().string() + " (used when the model loads next)";
    }
    if (ok && cookNow) {
        const fs::path& cacheDir = m_engine->assets().cooking().cacheDir;
        const Cooker* c = cookerFor(source);
        if (cacheDir.empty() || !c) {
            m_status = "Saved; nothing to cook (no cook cache)";
        } else {
            const Cooker::Result r = c->cook(source, c->cookedPath(cacheDir, modelPath), nullptr);
            ok = r.ok;
            m_status = r.ok ? "Cooked " + modelPath + ": " + r.summary : "Cooking " + modelPath + " failed: " + r.error;
            log::info("Editor: {}", m_status);
        }
    }
    if (!ok && m_status.rfind("Cooking", 0) != 0) m_status = "Can't save model settings: " + error;
    m_statusTime = 4.0f;
    if (modelPath == m_browserSelected) loadBrowserSettings();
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
    m_status = ok ? "Saved " + file.filename().string() + " (used by its next cook)" : "Can't save sound settings: " + error;
    m_statusTime = 3.0f;
    if (soundPath == m_browserSelected) loadBrowserSettings();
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
    m_status = "Removed " + file.filename().string() + " (default settings)";
    m_statusTime = 3.0f;
    if (path == m_browserSelected) loadBrowserSettings();
    return true;
}

} // namespace ve
