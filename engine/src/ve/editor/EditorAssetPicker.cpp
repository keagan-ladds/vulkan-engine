// Editor: asset fields and the pickers. An asset field (assetField) shows a
// path as a button: clicking it opens the asset picker (a searchable list of
// the matching assets with thumbnails), dropping an asset from the browser on
// it sets it, and × clears it. The inspector draws every reflected field that
// names asset files (FieldRef::assets / assetList) this way. The save picker
// replaces typing a path for "Save scene as", "Save as prefab" and new assets.
// See Editor.hpp.

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/editor/Editor.hpp"
#include "ve/editor/EditorInternal.hpp"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace ve {

using namespace editor_internal;
namespace fs = std::filesystem;

namespace {

std::string folderPart(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string filePart(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/// The end of a label's visible part (before "##").
const char* visibleEnd(const char* label)
{
    const char* hash = std::strstr(label, "##");
    return hash ? hash : label + std::strlen(label);
}

/// The dragged asset if it's being dropped on the last item and matches `filter`.
const char* acceptAssetDrop(const std::string& filter)
{
    const char* dropped = nullptr;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::GetDragDropPayload(); p && p->IsDataType("VE_ASSET") &&
            matchesExtensions(static_cast<const char*>(p->Data), filter)) {
            if (const ImGuiPayload* d = ImGui::AcceptDragDropPayload("VE_ASSET")) dropped = static_cast<const char*>(d->Data);
        }
        ImGui::EndDragDropTarget();
    }
    return dropped;
}

} // namespace

void Editor::pickAsset(const std::string& title, const std::string& filter, const std::string& current,
                       std::function<void(const std::string&)> onPick)
{
    m_picker.request = true;
    m_picker.field = 0;
    m_picker.title = title;
    m_picker.filter = filter;
    m_picker.current = current;
    m_picker.onPick = std::move(onPick);
    m_picker.search[0] = 0;
    m_picker.focusSearch = true;
    m_picker.hovered.clear();
}

void Editor::pickSavePath(const std::string& title, const std::string& extension, const std::string& defaultPath,
                          std::function<void(const std::string&)> onPick)
{
    m_savePicker.request = true;
    m_savePicker.title = title;
    m_savePicker.extension = extension;
    m_savePicker.folder = folderPart(defaultPath);
    std::snprintf(m_savePicker.name, sizeof(m_savePicker.name), "%s", filePart(defaultPath).c_str());
    m_savePicker.onPick = std::move(onPick);
    m_savePicker.mustBeNew = false;
}

/// Takes the picker's result for the item whose ImGui id is `id`, if it has one.
static bool takePickerResult(bool& ready, uint32_t resultFor, uint32_t id, const std::string& result, std::string& out)
{
    if (!ready || resultFor != id) return false;
    ready = false;
    out = result;
    return true;
}

bool Editor::assetField(const char* label, std::string& value, const std::string& filter)
{
    bool changed = false;
    ImGui::PushID(label);
    const ImGuiID id = ImGui::GetID("##pick");
    std::string picked;
    if (takePickerResult(m_picker.ready, m_picker.resultFor, id, m_picker.result, picked) && picked != value) {
        value = picked;
        changed = true;
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    const float h = ImGui::GetFrameHeight();
    const float width = ImGui::CalcItemWidth();
    // [thumb][ value ......... ][×] label
    const ImVec2 thumbPos = ImGui::GetCursorScreenPos();
    drawAssetThumb(value.empty() ? std::string() : value, h);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    const float buttonW = std::max(20.0f, width - h - style.ItemInnerSpacing.x * 2.0f - h);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    const std::string shown = value.empty() ? std::string("(none)") : value;
    const bool clicked = ImGui::Button((shown + "##pick").c_str(), ImVec2(buttonW, 0.0f));
    ImGui::PopStyleVar();
    if (ImGui::IsItemHovered() && !value.empty() && !ImGui::GetDragDropPayload()) {
        ImGui::BeginTooltip();
        drawAssetThumb(value, 128.0f);
        ImGui::TextUnformatted(value.c_str());
        ImGui::TextDisabled("Click: choose another; drop an asset here to set it");
        ImGui::EndTooltip();
    }
    if (ImGui::BeginPopupContextItem("##ctx")) {
        if (!value.empty() && ImGui::MenuItem("Show in asset browser")) browseTo(value);
        if (!value.empty() && ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(value.c_str());
        if (ImGui::MenuItem("Paste path")) {
            if (const char* clip = ImGui::GetClipboardText(); clip && *clip && std::string(clip) != value) {
                value = clip;
                changed = true;
            }
        }
        ImGui::EndPopup();
    }
    if (const char* dropped = acceptAssetDrop(filter); dropped && value != dropped) {
        value = dropped;
        changed = true;
    }
    if (clicked) {
        pickAsset(std::string("Choose ") + label, filter, value, nullptr);
        m_picker.field = id;
    }
    (void)thumbPos;
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::BeginDisabled(value.empty());
    if (ImGui::Button("x##clear", ImVec2(h, 0.0f))) {
        value.clear();
        changed = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Clear");
    ImGui::EndDisabled();
    const char* end = visibleEnd(label);
    if (end != label) {
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::TextUnformatted(label, end);
    }
    ImGui::PopID();
    return changed;
}

bool Editor::assetListField(const char* label, std::string& value, const std::string& filter)
{
    bool changed = false;
    std::vector<std::string> items = splitAssetList(value);
    ImGui::PushID(label);
    const char* end = visibleEnd(label);
    ImGui::TextUnformatted(label, end);
    ImGui::SameLine();
    ImGui::TextDisabled("(%zu)", items.size());
    ImGui::Indent(8.0f);
    int remove = -1;
    for (size_t i = 0; i < items.size(); ++i) {
        ImGui::PushID(int(i));
        std::string item = items[i];
        if (assetField("##item", item, filter)) {
            if (item.empty()) remove = int(i);
            else items[i] = item;
            changed = true;
        }
        ImGui::PopID();
    }
    if (remove >= 0) items.erase(items.begin() + remove);
    // "+ Add": picks one more (or takes a dropped asset).
    const ImGuiID addId = ImGui::GetID("##add");
    std::string added;
    if (takePickerResult(m_picker.ready, m_picker.resultFor, addId, m_picker.result, added) && !added.empty()) {
        items.push_back(added);
        changed = true;
    }
    if (ImGui::Button("+ Add##add")) {
        pickAsset(std::string("Add to ") + std::string(label, end), filter, "", nullptr);
        m_picker.field = addId;
    }
    if (const char* dropped = acceptAssetDrop(filter)) {
        items.emplace_back(dropped);
        changed = true;
    }
    ImGui::Unindent(8.0f);
    ImGui::PopID();
    if (changed) value = joinAssetList(items);
    return changed;
}

void Editor::drawAssetPicker()
{
    Picker& p = m_picker;
    if (p.request) {
        p.request = false;
        p.open = true;
        ImGui::OpenPopup("###assetPicker");
    }
    if (!p.open) return;
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowSize(ImVec2(std::min(760.0f, io.DisplaySize.x - 40.0f), std::min(520.0f, io.DisplaySize.y - 60.0f)),
                             ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool keep = true;
    if (!ImGui::BeginPopupModal((p.title + "###assetPicker").c_str(), &keep)) {
        p.open = false;
        return;
    }
    std::string chosen;
    bool done = false;
    if (p.focusSearch) {
        ImGui::SetKeyboardFocusHere();
        p.focusSearch = false;
    }
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputTextWithHint("##search", "Search...", p.search, sizeof(p.search));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", p.filter.empty() ? "any file" : p.filter.c_str());

    std::vector<std::string> matches;
    for (const std::string& a : listAssets(p.filter))
        if (matchesQuery(a, p.search)) matches.push_back(a);
    const float previewW = 220.0f;
    const float listH = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 4.0f;
    ImGui::BeginChild("##list", ImVec2(ImGui::GetContentRegionAvail().x - previewW - 8.0f, listH), true);
    const float row = 40.0f;
    if (ImGui::Selectable("(none)", p.current.empty(), ImGuiSelectableFlags_AllowDoubleClick)) {
        p.current.clear();
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) done = true;
    }
    ImGuiListClipper clipper;
    clipper.Begin(int(matches.size()), row + ImGui::GetStyle().ItemSpacing.y);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const std::string& a = matches[size_t(i)];
            ImGui::PushID(a.c_str());
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##row", a == p.current, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, row))) {
                p.current = a;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) done = true;
            }
            if (ImGui::IsItemHovered()) p.hovered = a;
            assetDragSource(a);
            const ImVec2 after = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(at);
            drawAssetThumb(a, row);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted(filePart(a).c_str());
            ImGui::TextDisabled("%s", folderPart(a).empty() ? "/" : folderPart(a).c_str());
            ImGui::EndGroup();
            ImGui::SetCursorScreenPos(after);
            ImGui::PopID();
        }
    }
    clipper.End();
    if (matches.empty()) noAssetsText("No " + p.filter + " assets match");
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##preview", ImVec2(0.0f, listH), true);
    const std::string& shown = p.current.empty() ? p.hovered : p.current;
    if (!shown.empty()) {
        drawAssetThumb(shown, previewW - 20.0f);
        ImGui::TextWrapped("%s", shown.c_str());
        int w = 0, h = 0;
        if (m_thumbnails) m_thumbnails->sourceSize(shown, w, h);
        if (w > 0) ImGui::TextDisabled("%d x %d px", w, h);
    } else {
        ImGui::TextDisabled("Nothing chosen");
    }
    ImGui::EndChild();

    if (ImGui::Button("Select", ImVec2(100.0f, 0.0f)) || (ImGui::IsKeyPressed(ImGuiKey_Enter) && !p.current.empty() && matchesQuery(p.current, p.search)))
        done = true;
    // Enter with one match picks it.
    if (!done && ImGui::IsKeyPressed(ImGuiKey_Enter) && matches.size() == 1) {
        p.current = matches[0];
        done = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) keep = false;
    ImGui::SameLine();
    ImGui::TextDisabled("%zu asset(s)   double-click picks", matches.size());
    if (done) {
        chosen = p.current;
        if (p.field != 0) {
            p.ready = true;
            p.resultFor = p.field;
            p.result = chosen;
        } else if (p.onPick) {
            auto onPick = std::move(p.onPick);
            p.onPick = nullptr;
            onPick(chosen);
        }
        keep = false;
    }
    if (!keep) {
        p.open = false;
        p.onPick = nullptr;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void Editor::drawSavePicker()
{
    SavePicker& s = m_savePicker;
    if (s.request) {
        s.request = false;
        s.open = true;
        if (m_browserFolders.empty()) scanBrowser();
        ImGui::OpenPopup("###savePicker");
    }
    if (!s.open) return;
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowSize(ImVec2(std::min(620.0f, io.DisplaySize.x - 40.0f), std::min(440.0f, io.DisplaySize.y - 60.0f)),
                             ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool keep = true;
    if (!ImGui::BeginPopupModal((s.title + "###savePicker").c_str(), &keep)) {
        s.open = false;
        return;
    }
    const float listH = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3.0f - 8.0f;
    // Folders.
    ImGui::BeginChild("##folders", ImVec2(220.0f, listH), true);
    if (m_browserFolders.empty()) noAssetsText({});
    for (const std::string& f : m_browserFolders) {
        const int depth = f.empty() ? 0 : int(std::count(f.begin(), f.end(), '/')) + 1;
        ImGui::Indent(float(depth) * 10.0f + 0.01f);
        if (ImGui::Selectable(((f.empty() ? std::string("assets") : filePart(f)) + "##" + f).c_str(), f == s.folder)) s.folder = f;
        ImGui::Unindent(float(depth) * 10.0f + 0.01f);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    // The folder's files of this kind (click: take its name, to overwrite it).
    ImGui::BeginChild("##files", ImVec2(0.0f, listH), true);
    const std::vector<std::string> existing = listAssets(s.extension);
    int shown = 0;
    for (const std::string& a : existing) {
        if (folderPart(a) != s.folder) continue;
        ++shown;
        if (ImGui::Selectable(filePart(a).c_str(), filePart(a) == s.name))
            std::snprintf(s.name, sizeof(s.name), "%s", filePart(a).c_str());
    }
    if (shown == 0) noAssetsText("No " + s.extension + " files here");
    ImGui::EndChild();

    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputTextWithHint("##name", "file name", s.name, sizeof(s.name), ImGuiInputTextFlags_EnterReturnsTrue);
    // The full path, with the extension added when missing.
    std::string name = s.name;
    while (!name.empty() && (name.back() == ' ' || name.back() == '/')) name.pop_back();
    if (!name.empty() && !s.extension.empty() && lowerExtension(name) != s.extension) name += s.extension;
    const std::string path = name.empty() ? std::string() : (s.folder.empty() ? name : s.folder + "/" + name);
    const bool bad = name.empty() || name.find("..") != std::string::npos || name.front() == '/' || name.find('\\') != std::string::npos;
    // (asked of the disk: the list may be some seconds old, and this guards against overwriting)
    const auto& roots = m_engine->assets().searchPaths();
    const bool exists = !bad && std::any_of(roots.begin(), roots.end(), [&](const std::filesystem::path& root) {
        std::error_code ec;
        return std::filesystem::exists(root / path, ec);
    });
    if (bad) ImGui::TextDisabled("Type a file name");
    else if (exists && s.mustBeNew) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s already exists", path.c_str());
    else if (exists) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s exists: saving replaces it", path.c_str());
    else ImGui::TextDisabled("Saves %s", path.c_str());

    const bool refused = bad || (exists && s.mustBeNew);
    ImGui::BeginDisabled(refused);
    const bool save = ImGui::Button(s.mustBeNew ? "Create" : "Save", ImVec2(100.0f, 0.0f)) || (enter && !refused);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) keep = false;
    if (save && !refused) {
        auto onPick = std::move(s.onPick);
        s.onPick = nullptr;
        keep = false;
        if (onPick) onPick(path);
        m_browserScanAge = 1e9f; // list the new file
    }
    if (!keep) {
        s.open = false;
        s.onPick = nullptr;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace ve
