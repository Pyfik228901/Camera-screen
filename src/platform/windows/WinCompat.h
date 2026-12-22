#pragma once

// Windows platform compatibility layer supporting both MSVC (Windows SDK 10.0.20348+)
// and MinGW-W64 UCRT toolchains with exact official Microsoft ABI definitions.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <unknwn.h>
#include <inspectable.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <cstring>
#include <string>
#include <string_view>

// Windows 11 rounded corner DWM attributes (safe fallback on older SDKs)
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif

constexpr DWORD kVerdantDwmCornerRound = 2;

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

// Process-Specific WASAPI Loopback definitions (Windows 10 build 20348 / Windows 11+)
#if defined(__has_include)
#if __has_include(<audioclientactivationparams.h>)
#include <audioclientactivationparams.h>
#define VERDANT_HAS_SDK_PROCESS_LOOPBACK 1
#endif
#endif

#ifndef VERDANT_HAS_SDK_PROCESS_LOOPBACK
#ifndef VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK
#define VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK L"VAD\\Process_Loopback"
#endif

typedef enum PROCESS_LOOPBACK_MODE {
    PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE = 0,
    PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE = 1
} PROCESS_LOOPBACK_MODE;

typedef struct AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS {
    DWORD TargetProcessId;
    PROCESS_LOOPBACK_MODE ProcessLoopbackMode;
} AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS;

typedef enum AUDIOCLIENT_ACTIVATION_TYPE {
    AUDIOCLIENT_ACTIVATION_TYPE_DEFAULT          = 0,
    AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK = 1
} AUDIOCLIENT_ACTIVATION_TYPE;

typedef struct AUDIOCLIENT_ACTIVATION_PARAMS {
    AUDIOCLIENT_ACTIVATION_TYPE ActivationType;
    union {
        AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS ProcessLoopbackParams;
    };
} AUDIOCLIENT_ACTIVATION_PARAMS;
#endif

// WinRT Direct3D11 DXGI Interface Access (official Microsoft interop COM interface)
#if defined(__has_include)
#if __has_include(<windows.graphics.directx.direct3d11.interop.h>)
#include <windows.graphics.directx.direct3d11.interop.h>
#define VERDANT_HAS_SDK_D3D11_INTEROP 1
#endif
#endif

#ifndef VERDANT_HAS_SDK_D3D11_INTEROP
namespace Windows::Graphics::DirectX::Direct3D11 {

// {A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1}
MIDL_INTERFACE("A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1")
IDirect3DDxgiInterfaceAccess : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, void** p) = 0;
};

} // namespace Windows::Graphics::DirectX::Direct3D11

#ifdef __MINGW32__
__CRT_UUID_DECL(Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess,
                0xA9B3D012, 0x3DF2, 0x4EE3, 0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1)
#endif
#endif

// Helper to resolve CreateDirect3D11DeviceFromDXGIDevice dynamically from d3d11.dll
inline HRESULT VerdantCreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice* dxgiDevice, IInspectable** graphicsDevice) {
    using Fn = HRESULT(WINAPI*)(IDXGIDevice*, IInspectable**);
    static Fn fn = []() -> Fn {
        HMODULE mod = GetModuleHandleW(L"d3d11.dll");
        if (!mod) mod = LoadLibraryW(L"d3d11.dll");
        if (!mod) return nullptr;
        FARPROC raw = GetProcAddress(mod, "CreateDirect3D11DeviceFromDXGIDevice");
        Fn typed = nullptr;
        std::memcpy(&typed, &raw, sizeof(typed));
        return typed;
    }();
    if (!fn) return E_NOTIMPL;
    return fn(dxgiDevice, graphicsDevice);
}

// Helper for UTF-8 <-> UTF-16 conversions (safe, bounds-checked)

namespace verdant {

inline std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

inline std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::wstring GetExecutableDirectory() {
    wchar_t path[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L".";
    std::wstring s(path, len);
    size_t pos = s.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? s.substr(0, pos) : L".";
}

} // namespace verdant
