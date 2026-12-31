// Editor: the data file being edited (.biome, .foliage, .grass, .material).
// Edits go to the shared DataAssets copy at once (the terrain, foliage and
// grass rebuild from it within a quarter second, materials update in place);
// saveAsset() writes the file. See Editor.hpp.

#include "ve/assets/DataAsset.hpp"
#include "ve/editor/Editor.hpp"

#include <filesystem>

namespace ve {

namespace {

using AssetKind = AssetDocument::Kind;

std::string stem(const std::string& path)
{
    return std::filesystem::path(path).stem().string();
}

} // namespace

void Editor::openAsset(const std::string& path, bool keepHistory)
{
    ++m_assetRequests;
    if (path == m_asset.path()) return;
    if (keepHistory && !m_asset.path().empty()) m_assetHistory.push_back(m_asset.path());
    else if (!keepHistory) m_assetHistory.clear();
    m_asset.open(path);
}

void Editor::previousAsset()
{
    if (m_assetHistory.empty()) return;
    m_asset.open(m_assetHistory.back());
    m_assetHistory.pop_back();
}

bool Editor::saveAsset(const std::string& path)
{
    const bool ok = DataAssets::save(path);
    showStatus(ok ? "Saved " + path : "Can't write " + path);
    return ok;
}

bool Editor::createAsset(const std::string& path) { return createAsset(path, AssetDocument::defaults(AssetDocument::kindOf(path), stem(path))); }

bool Editor::createAsset(const std::string& path, const Json& content)
{
    const AssetKind kind = AssetDocument::kindOf(path);
    const bool ok = kind != AssetKind::None && !DataAssets::exists(path) && DataAssets::create(path, content);
    if (ok) m_browserScanAge = 1e9f; // list it
    showStatus(ok ? "Created " + path : "Can't make " + path);
    return ok;
}

} // namespace ve
