#include "platform/windows/DxgiDuplicator.h"
#include "core/Logger.h"

#include <algorithm>
#include <cstring>

namespace camscreen {

using Microsoft::WRL::ComPtr;

DxgiDuplicator::~DxgiDuplicator() {
    Shutdown();
}

bool DxgiDuplicator::Initialize(ID3D11Device* device, ID3D11DeviceContext* context,
                                IDXGIAdapter* adapter, HMONITOR hMonitor) {
    Shutdown();
    if (!device || !context || !adapter) return false;
    m_device = device;
    m_context = context;

    ComPtr<IDXGIOutput> matchedOutput;
    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIOutput> out;
        if (adapter->EnumOutputs(i, &out) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_OUTPUT_DESC desc{};
        if (SUCCEEDED(out->GetDesc(&desc))) {
            if (!hMonitor || desc.Monitor == hMonitor) {
                matchedOutput = out;
                m_width = static_cast<uint32_t>(std::max<LONG>(1, desc.DesktopCoordinates.right - desc.DesktopCoordinates.left));
                m_height = static_cast<uint32_t>(std::max<LONG>(1, desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top));
                break;
            }
        }
    }

    if (!matchedOutput) {
        CSLOG_ERROR("DxgiDuplicator: Failed to locate DXGI output for monitor.");
        return false;
    }

    ComPtr<IDXGIOutput1> out1;
    HRESULT hr = matchedOutput.As(&out1);
    if (FAILED(hr)) return false;

    hr = out1->DuplicateOutput(device, &m_dupl);
    if (FAILED(hr)) {
        CSLOG_WARN("DxgiDuplicator: DuplicateOutput failed: 0x%08lX", hr);
        return false;
    }

    DXGI_OUTDUPL_DESC duplDesc{};
    m_dupl->GetDesc(&duplDesc);
    if (duplDesc.ModeDesc.Width > 0 && duplDesc.ModeDesc.Height > 0) {
        m_width = duplDesc.ModeDesc.Width;
        m_height = duplDesc.ModeDesc.Height;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = m_width;
    td.Height = m_height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &m_desktopCopy))) {
        Shutdown();
        return false;
    }

    m_hasFrame = false;
    CSLOG_INFO("DXGI Desktop Duplication initialized (%ux%u)", m_width, m_height);
    return true;
}

void DxgiDuplicator::Shutdown() {
    m_desktopCopy.Reset();
    m_dupl.Reset();
    m_cursorShapeBuf.clear();
    m_hasFrame = false;
    m_cursorVisible = false;
    m_width = 0;
    m_height = 0;
}

bool DxgiDuplicator::AcquireFrame(ID3D11Texture2D* dstTexture, uint32_t timeoutMs, bool& outAccessLost) {
    outAccessLost = false;
    if (!m_dupl || !dstTexture || !m_context) return false;

    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    ComPtr<IDXGIResource> desktopRes;
    HRESULT hr = m_dupl->AcquireNextFrame(timeoutMs, &frameInfo, &desktopRes);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        return false;
    }
    if (hr == DXGI_ERROR_ACCESS_LOST) {
        outAccessLost = true;
        return false;
    }
    if (FAILED(hr)) {
        return false;
    }

    bool updatedImage = false;
    if (frameInfo.LastPresentTime.QuadPart != 0 || !m_hasFrame) {
        ComPtr<ID3D11Texture2D> srcTex;
        if (SUCCEEDED(desktopRes.As(&srcTex))) {
            m_context->CopyResource(m_desktopCopy.Get(), srcTex.Get());
            m_hasFrame = true;
            updatedImage = true;
        }
    }

    bool updatedCursor = false;
    if (frameInfo.LastMouseUpdateTime.QuadPart != 0) {
        m_cursorPos = frameInfo.PointerPosition.Position;
        m_cursorVisible = (frameInfo.PointerPosition.Visible != FALSE);
        updatedCursor = true;

        if (frameInfo.PointerShapeBufferSize > 0) {
            m_cursorShapeBuf.resize(frameInfo.PointerShapeBufferSize);
            UINT reqSize = 0;
            if (FAILED(m_dupl->GetFramePointerShape(
                    frameInfo.PointerShapeBufferSize,
                    m_cursorShapeBuf.data(), &reqSize, &m_cursorShapeInfo))) {
                m_cursorShapeBuf.clear();
            }
        }
    }

    m_dupl->ReleaseFrame();

    if (!m_hasFrame || (!updatedImage && !updatedCursor)) {
        return false;
    }

    m_context->CopyResource(dstTexture, m_desktopCopy.Get());
    if (m_captureCursor && m_cursorVisible && !m_cursorShapeBuf.empty()) {
        CompositeCursorOnTexture(dstTexture);
    }
    return true;
}

void DxgiDuplicator::CompositeCursorOnTexture(ID3D11Texture2D* dstTexture) {
    // Only composite color 32-bit cursors directly via tiny UpdateSubresource region (typically 32x32 px)
    // to keep CPU overhead near zero while staying completely in VRAM for desktop frames.
    if (m_cursorShapeInfo.Type != DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR) {
        return;
    }
    const int cw = static_cast<int>(m_cursorShapeInfo.Width);
    const int ch = static_cast<int>(m_cursorShapeInfo.Height);
    if (cw <= 0 || ch <= 0 || cw > 128 || ch > 128) return;

    const int x0 = std::max(0, static_cast<int>(m_cursorPos.x));
    const int y0 = std::max(0, static_cast<int>(m_cursorPos.y));
    const int x1 = std::min(static_cast<int>(m_width), static_cast<int>(m_cursorPos.x) + cw);
    const int y1 = std::min(static_cast<int>(m_height), static_cast<int>(m_cursorPos.y) + ch);
    if (x0 >= x1 || y0 >= y1) return;

    const int drawW = x1 - x0;
    const int drawH = y1 - y0;
    const int srcOffX = x0 - static_cast<int>(m_cursorPos.x);
    const int srcOffY = y0 - static_cast<int>(m_cursorPos.y);

    // Copy small desktop patch under cursor -> alpha blend -> upload tiny patch
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = static_cast<UINT>(drawW);
    sd.Height = static_cast<UINT>(drawH);
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;

    ComPtr<ID3D11Texture2D> patch;
    if (FAILED(m_device->CreateTexture2D(&sd, nullptr, &patch))) return;

    D3D11_BOX srcBox{};
    srcBox.left = static_cast<UINT>(x0);
    srcBox.top = static_cast<UINT>(y0);
    srcBox.right = static_cast<UINT>(x1);
    srcBox.bottom = static_cast<UINT>(y1);
    srcBox.front = 0;
    srcBox.back = 1;
    m_context->CopySubresourceRegion(patch.Get(), 0, 0, 0, 0, dstTexture, 0, &srcBox);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_context->Map(patch.Get(), 0, D3D11_MAP_READ_WRITE, 0, &mapped))) {
        const uint32_t pitch = m_cursorShapeInfo.Pitch;
        for (int y = 0; y < drawH; ++y) {
            uint8_t* dstRow = static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
            const uint8_t* curRow = m_cursorShapeBuf.data() + static_cast<size_t>(y + srcOffY) * pitch;
            for (int x = 0; x < drawW; ++x) {
                const uint8_t* c = curRow + static_cast<size_t>(x + srcOffX) * 4;
                const uint32_t a = c[3];
                if (a == 0) continue;
                uint8_t* d = dstRow + static_cast<size_t>(x) * 4;
                if (a == 255) {
                    d[0] = c[0]; d[1] = c[1]; d[2] = c[2]; d[3] = 255;
                } else {
                    const uint32_t inv = 255 - a;
                    d[0] = static_cast<uint8_t>((c[0] * a + d[0] * inv) / 255);
                    d[1] = static_cast<uint8_t>((c[1] * a + d[1] * inv) / 255);
                    d[2] = static_cast<uint8_t>((c[2] * a + d[2] * inv) / 255);
                    d[3] = 255;
                }
            }
        }
        m_context->Unmap(patch.Get(), 0);
        m_context->CopySubresourceRegion(dstTexture, 0, static_cast<UINT>(x0), static_cast<UINT>(y0), 0, patch.Get(), 0, nullptr);
    }
}

} // namespace camscreen
