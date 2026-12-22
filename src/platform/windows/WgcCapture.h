#pragma once

#include "platform/windows/WinCompat.h"
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <memory>

namespace camscreen {

// Pure COM/WinRT ABI Windows Graphics Capture backend (compatible with both MSVC and MinGW-W64).
// WinRT headers are isolated inside WgcCapture.cpp via PIMPL for clean, fast compilation.
class WgcCapture {
public:
    WgcCapture();
    ~WgcCapture();

    bool StartMonitor(ID3D11Device* d3d11Device, HMONITOR hMonitor, bool captureCursor);
    bool StartWindow(ID3D11Device* d3d11Device, HWND targetHwnd, bool captureCursor);
    void Stop();

    void SetCursorEnabled(bool enabled);

    bool TryAcquireFrame(uint32_t timeoutMs,
                         Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTexture,
                         uint32_t& outWidth,
                         uint32_t& outHeight);

    uint32_t Width()  const;
    uint32_t Height() const;
    bool IsActive()   const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace camscreen
