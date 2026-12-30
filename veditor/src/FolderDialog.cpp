#include "FolderDialog.hpp"

#ifdef _WIN32
#include <SDL.h>
#include <SDL_syswm.h>
#include <windows.h>
#include <shobjidl.h>
#endif

namespace veditor {

#ifdef _WIN32

bool hasFolderDialog() { return true; }

std::optional<std::filesystem::path> pickFolder(SDL_Window* owner, const std::filesystem::path& start)
{
    std::optional<std::filesystem::path> picked;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, reinterpret_cast<void**>(&dialog)))) {
        dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        std::filesystem::path folder = start;
        folder.make_preferred();
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_IShellItem, reinterpret_cast<void**>(&item)))) {
            dialog->SetFolder(item);
            item->Release();
        }
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        const HWND window = owner && SDL_GetWindowWMInfo(owner, &info) ? info.info.win.window : nullptr;
        if (SUCCEEDED(dialog->Show(window)) && SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                picked = std::filesystem::path(path);
                CoTaskMemFree(path);
            }
            item->Release();
        }
        dialog->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return picked;
}

#else

bool hasFolderDialog() { return false; }
std::optional<std::filesystem::path> pickFolder(SDL_Window*, const std::filesystem::path&) { return std::nullopt; }

#endif

} // namespace veditor
