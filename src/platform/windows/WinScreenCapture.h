#pragma once

#include "platform/IScreenCapture.h"
#include "platform/windows/D3D12Context.h"
#include "platform/windows/DxgiDuplicator.h"
#include "platform/windows/WgcCapture.h"
#include "platform/windows/WinCaptureTargets.h"

#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace camscreen {

class WinScreenCapture final : public IScreenCapture {
public:
    WinScreenCapture() = default;
    ~WinScreenCapture() override;

    bool Initialize(IGraphicsBackend* gfx) override;
    void Shutdown() override;

    std::vector<MonitorInfo> EnumerateMonitors() override;
    std::vector<WindowInfo>  EnumerateWindows() override;
    uint64_t FindDiscordWindowId() override;

    bool StartMonitorCapture(uint64_t monitorId, CaptureBackendPref backendPref, bool captureCursor) override;
    bool StartWindowCapture(uint64_t windowId, bool captureCursor) override;
    void StopCapture() override;
    void SetCursorEnabled(bool enabled) override;

    bool GetLatestFrame(CapturedFrameView& outFrame) const override;
    bool WithLatestFrame(const std::function<void(const CapturedFrameView&)>& fn) const override;
    WindowCaptureStatus TargetWindowStatus() const override {
        return m_windowStatus.load(std::memory_order_acquire);
    }
    void SetHoldLastFrameOnLoss(bool hold) override {
        m_holdLastFrameOnLoss.store(hold, std::memory_order_release);
    }
    bool SelectRegionOnMonitor(const MonitorInfo& monitor, CaptureRegion& outRegion) override;

    bool IsCapturing() const override { return m_running.load(std::memory_order_acquire); }
    float CaptureFps() const override { return m_captureFps.load(std::memory_order_relaxed); }
    std::string ActiveBackendName() const override;
    void* NativeInteropDevice() const override { return m_d3d11Device.Get(); }

    ID3D11Device*         D3D11Device()   const { return m_d3d11Device.Get(); }
    ID3D11DeviceContext*  D3D11Context()  const { return m_d3d11Context.Get(); }
    ID3D11DeviceContext4* D3D11Context4() const { return m_d3d11Context4.Get(); }

private:
    bool CreateD3D11DeviceOnAdapter(IDXGIAdapter* adapter);
    bool EnsureSharedRing(uint32_t width, uint32_t height);
    void ReleaseSharedRing();
    void CaptureLoop();

    IGraphicsBackend* m_gfx = nullptr;
    D3D12Context*     m_d3d12 = nullptr;

    Microsoft::WRL::ComPtr<ID3D11Device>         m_d3d11Device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext>  m_d3d11Context;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext4> m_d3d11Context4;

    Microsoft::WRL::ComPtr<ID3D12Fence> m_d3d12Fence;
    Microsoft::WRL::ComPtr<ID3D11Fence> m_d3d11Fence;
    uint64_t m_nextFenceVal = 1;

    struct SharedSlot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> d3d11Tex;
        Microsoft::WRL::ComPtr<ID3D12Resource>  d3d12Tex;
        DescriptorHandle srv{};
        uint64_t fenceValue = 0;
        int64_t  captureTimeNs = 0;
        uint64_t frameSeq = 0;
    };
    static constexpr int kRingSize = 3;
    SharedSlot m_ring[kRingSize]{};
    uint32_t m_ringWidth = 0;
    uint32_t m_ringHeight = 0;
    int m_latestSlot = -1;
    uint64_t m_frameCounter = 0;

    mutable std::mutex m_slotMutex;
    mutable std::mutex m_backendMutex;

    enum class ActiveMode { None, MonitorWgc, MonitorDxgi, WindowWgc };
    ActiveMode m_mode = ActiveMode::None;
    HMONITOR   m_targetMonitor = nullptr;
    HWND       m_targetWindow = nullptr;
    bool       m_captureCursor = true;

    WgcCapture     m_wgc;
    DxgiDuplicator m_dupl;

    std::thread m_thread;
    std::atomic<bool>  m_running{false};
    std::atomic<float> m_captureFps{0.0f};
    std::atomic<WindowCaptureStatus> m_windowStatus{WindowCaptureStatus::Ok};
    std::atomic<bool>  m_holdLastFrameOnLoss{false};
};

} // namespace camscreen
