#pragma once

// DynamicLibrary - loads a shared library (.dll / .so) at runtime and looks up
// its functions, for optional vendor runtimes the engine works without (AMD
// FSR, Intel XeSS): a missing library is a status, not a link error.

#include <filesystem>
#include <string>

namespace ve {

/// A shared library loaded with LoadLibrary / dlopen; unloaded on destruction.
class DynamicLibrary {
public:
    DynamicLibrary() = default;
    ~DynamicLibrary() { close(); }
    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;

    /// Loads `file` (a full path, or a bare name the system searches for).
    /// False (error() says why) if it can't be loaded; any library loaded
    /// before is closed first.
    bool open(const std::filesystem::path& file);
    /// Tries `dir`/`name` first, then the bare name (system search path).
    bool openNextTo(const std::filesystem::path& dir, const std::string& name);
    /// Unloads the library (nothing if none is loaded).
    void close();
    /// Whether a library is loaded.
    bool loaded() const { return m_handle != nullptr; }
    /// The address of exported `name`, or nullptr.
    void* symbol(const char* name) const;
    /// symbol() cast to a function pointer type `F`.
    template <class F>
    F function(const char* name) const
    {
        return reinterpret_cast<F>(symbol(name));
    }
    /// Why the last open() failed.
    const std::string& error() const { return m_error; }

private:
    void* m_handle = nullptr;
    std::string m_error;
};

} // namespace ve
