#pragma once

// One effect editor for each project: a second one started for the same project
// gives its file to the first and ends. They meet in the project's .ve/effect-editor.

#include <QLockFile>

#include <filesystem>
#include <optional>
#include <string>

namespace veditor {

/// This program's claim to be the project's effect editor, as long as it exists.
class OneWindow {
public:
    /// @param folder where the editors of one project meet; made if it isn't there
    explicit OneWindow(const std::filesystem::path& folder);
    /// Whether this is the project's effect editor; false if another one is open.
    bool first() const { return m_first; }
    /// Asks the other one to open an effect and come to the front.
    /// @param effect an asset path; "" = only come to the front
    void pass(const std::string& effect);
    /// What another one asked for since the last call, if it did.
    std::optional<std::string> take();

private:
    std::filesystem::path m_wish;
    QLockFile m_lock;
    bool m_first;
};

} // namespace veditor
