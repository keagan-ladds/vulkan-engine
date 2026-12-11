#include "ve/core/DynamicLibrary.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ve {

bool DynamicLibrary::open(const std::filesystem::path& file)
{
    close();
#ifdef _WIN32
    m_handle = reinterpret_cast<void*>(LoadLibraryW(file.wstring().c_str()));
    if (!m_handle) m_error = "can't load " + file.string() + " (error " + std::to_string(GetLastError()) + ")";
#else
    m_handle = dlopen(file.string().c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m_handle) {
        const char* e = dlerror();
        m_error = e ? e : "can't load " + file.string();
    }
#endif
    return m_handle != nullptr;
}

bool DynamicLibrary::openNextTo(const std::filesystem::path& dir, const std::string& name)
{
    std::error_code ec;
    if (!dir.empty() && std::filesystem::exists(dir / name, ec) && open(dir / name)) return true;
    return open(name);
}

void DynamicLibrary::close()
{
    if (!m_handle) return;
#ifdef _WIN32
    FreeLibrary(reinterpret_cast<HMODULE>(m_handle));
#else
    dlclose(m_handle);
#endif
    m_handle = nullptr;
}

void* DynamicLibrary::symbol(const char* name) const
{
    if (!m_handle) return nullptr;
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(m_handle), name));
#else
    return dlsym(m_handle, name);
#endif
}

} // namespace ve
