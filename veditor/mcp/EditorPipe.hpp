#pragma once

// The connection of vemcp to a running editor: a local pipe with one JSON object a line (../src/AgentLink.hpp).

#include <functional>
#include <memory>
#include <string>

namespace veditor {

/// One connection. Lines are read on a thread of its own.
class EditorPipe {
public:
    EditorPipe(); ///< Closed until open().
    ~EditorPipe(); ///< Closes it, and waits for its thread.
    EditorPipe(const EditorPipe&) = delete;
    EditorPipe& operator=(const EditorPipe&) = delete;

    /// Connects; false if nobody has such a pipe, or it belongs to another user.
    /// @param path what agentPipePath() gave
    /// @param onLine called on the reading thread for each line, without its end
    /// @param onClosed called there once, when the other side is gone; not after close()
    bool open(const std::string& path, std::function<void(std::string)> onLine, std::function<void()> onClosed);
    /// Writes a line; false if the other side is gone. Any thread.
    bool send(const std::string& line);
    /// Ends it. Not from onLine or onClosed.
    void close();

private:
    struct System;
    std::unique_ptr<System> m_system;
};

} // namespace veditor
