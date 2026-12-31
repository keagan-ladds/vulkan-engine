#include "ve/core/HdrDisplay.hpp"

#include "ve/core/Window.hpp"

#ifdef _WIN32
#include <windows.h>

#include <dxgi1_6.h>

#include <SDL.h>
#include <SDL_syswm.h>
#endif

namespace ve {

#ifdef _WIN32
HdrDisplay queryHdrDisplay(const Window& window)
{
    HdrDisplay result;
    if (!window.handle()) return result;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window.handle(), &info) || info.subsystem != SDL_SYSWM_WINDOWS) return result;
    const HMONITOR monitor = MonitorFromWindow(info.info.win.window, MONITOR_DEFAULTTONEAREST);

    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return result;
    // (On laptops the display may belong to another GPU than the one that draws.)
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; !result.known && factory->EnumAdapters1(a, &adapter) == S_OK; ++a) {
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; !result.known && adapter->EnumOutputs(o, &output) == S_OK; ++o) {
            IDXGIOutput6* output6 = nullptr;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6)))) {
                if (SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor) {
                    result.known = true;
                    result.on = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    result.peak = desc.MaxLuminance;
                }
                output6->Release();
            }
            output->Release();
        }
        adapter->Release();
    }
    factory->Release();
    return result;
}
#else
HdrDisplay queryHdrDisplay(const Window&)
{
    return {};
}
#endif

} // namespace ve
