#pragma once

// Choosing one of many: a list with a search box.

#include <QString>

#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace ve {
class Editor;
}

namespace veditor {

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
std::optional<std::string> pickAsset(QWidget* parent, ve::Editor& editor, const QString& title, const std::string& extensions, const std::string& current = {}, const std::string& under = {});

} // namespace veditor
