#pragma once

// Choosing one of many: a list with a search box.

#include <QString>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace veditor {

class FieldHost;

/// One thing to choose.
struct Choice {
    QString text;  ///< What is shown and searched.
    QString group; ///< Shown dimmed after it, and searched ("" = nothing).
};

/// Asks for one of `choices` (waits for the answer).
/// @param current the text selected at first
/// @return its index, or nothing if it was cancelled
std::optional<int> pick(QWidget* parent, const QString& title, const std::vector<Choice>& choices, const QString& current = {});
/// Asks for an asset file.
/// @param extensions which ones (".png .jpg"; "" = every file)
/// @param under only in this folder of the assets ("scenes/"; "" = all)
/// @return its asset path, or nothing if it was cancelled
std::optional<std::string> pickAsset(QWidget* parent, FieldHost& host, const QString& title, const std::string& extensions, const std::string& current = {}, const std::string& under = {});
/// Asks where to save a file in a project's assets (waits for the answer).
/// @param assets the project's assets folder
/// @param suggested an asset path to start from
/// @param folder the folder of the assets it has to be in, "prefabs"; "" = any
/// @param extension what it ends in, ".prefab"
/// @return its asset path, "" = cancelled
std::string askAssetFile(QWidget* parent, const std::filesystem::path& assets, const QString& title, const std::string& suggested, const std::string& folder, const std::string& extension);

} // namespace veditor
