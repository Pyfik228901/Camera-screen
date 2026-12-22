#pragma once

#include "platform/Types.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace camscreen {

class IGraphicsBackend;

// Pure C++20 GPU Screen / Window / Region Capture abstraction.
// Windows: WGC + DXGI Desktop Duplication + D3D11/D3D12 NT Shared Handles.
// Linux:   Wayland XDG Desktop Portal ScreenCast + PipeWire DMA-BUF (primary) + X11 XComposite/SHM (fallback).
class IScreenCapture {
public:
    virtual ~IScreenCapture() = default;

    virtual bool Initialize(IGraphicsBackend* gfx) = 0;
    virtual void Shutdown() = 0;

    virtual std::vector<MonitorInfo> EnumerateMonitors() = 0;
    virtual std::vector<WindowInfo>  EnumerateWindows() = 0;
    virtual uint64_t FindDiscordWindowId() = 0;

    virtual bool StartMonitorCapture(uint64_t monitorId, CaptureBackendPref backendPref, bool captureCursor) = 0;
    virtual bool StartWindowCapture(uint64_t windowId, bool captureCursor) = 0;

    // Interactive OS portal picker (used on Wayland XDG Desktop Portal ScreenCast)
    virtual bool SupportsInteractivePortal() const { return false; }
    virtual bool StartInteractivePortalCapture(bool captureCursor) {
        (void)captureCursor;
        return false;
    }

    virtual void StopCapture() = 0;
    virtual void SetCursorEnabled(bool enabled) = 0;

    virtual bool GetLatestFrame(CapturedFrameView& outFrame) const = 0;
    // Thread-safe scoped access to the latest GPU frame while preventing ring reallocation races.
    virtual bool WithLatestFrame(const std::function<void(const CapturedFrameView&)>& fn) const {
        CapturedFrameView f{};
        if (!GetLatestFrame(f)) return false;
        fn(f);
        return true;
    }
    virtual WindowCaptureStatus TargetWindowStatus() const { return WindowCaptureStatus::Ok; }
    virtual void SetHoldLastFrameOnLoss(bool hold) { (void)hold; }
    virtual bool SelectRegionOnMonitor(const MonitorInfo& monitor, CaptureRegion& outRegion) = 0;

    virtual bool IsCapturing() const = 0;
    virtual float CaptureFps() const = 0;
    virtual std::string ActiveBackendName() const = 0;

    // Same-platform GPU device pointer for encoder interop (ID3D11Device* on Windows, nullptr on Linux)
    virtual void* NativeInteropDevice() const = 0;
};

} // namespace camscreen
