#pragma once

#include "platform/windows/WinCompat.h"
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace camscreen {

// Low-latency GPU monitor capture via DXGI Desktop Duplication API (IDXGIOutputDuplication).
// Copies frames directly in GPU VRAM with optional software pointer compositing.
class DxgiDuplicator {
public:
    DxgiDuplicator() = default;
    ~DxgiDuplicator();

    bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context,
                    IDXGIAdapter* adapter, HMONITOR hMonitor);
    void Shutdown();

    void SetCursorEnabled(bool enabled) { m_captureCursor = enabled; }

    // Acquires next frame (timeoutMs) and copies GPU texture into dstTexture (must be BGRA, matching size).
    // Returns true if a new frame was copied; outAccessLost is set true if desktop mode changed.
    bool AcquireFrame(ID3D11Texture2D* dstTexture, uint32_t timeoutMs, bool& outAccessLost);

    uint32_t Width()  const { return m_width; }
    uint32_t Height() const { return m_height; }
    bool IsInitialized() const { return m_dupl != nullptr; }

private:
    void CompositeCursorOnTexture(ID3D11Texture2D* dstTexture);

    ID3D11Device*        m_device  = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> m_dupl;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>        m_desktopCopy; // Keeps latest desktop frame for cursor redraw

    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool     m_captureCursor = true;
    bool     m_hasFrame = false;

    // Cached hardware cursor shape & position
    std::vector<uint8_t> m_cursorShapeBuf;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO m_cursorShapeInfo{};
    POINT m_cursorPos{};
    bool  m_cursorVisible = false;
};

} // namespace camscreen
