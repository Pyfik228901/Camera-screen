#pragma once

#include "platform/IScreenCapture.h"
#include "platform/linux/WaylandPortalCapture.h"
#include "platform/linux/X11ScreenCapture.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace camscreen {

class VulkanGraphicsBackend;

// Unified Linux IScreenCapture implementation:
// - Wayland: XDG Desktop Portal ScreenCast + PipeWire DMA-BUF (Zero-Copy GPU import into Vulkan)
// - X11:     XRandR + XComposite + MIT-SHM + XFixes cursor compositing
class LinuxScreenCapture final : public IScreenCapture {
public:
    LinuxScreenCapture() = default;
    ~LinuxScreenCapture() override;

    bool Initialize(IGraphicsBackend* gfx) override;
    void Shutdown() override;

    std::vector<MonitorInfo> EnumerateMonitors() override;
    std::vector<WindowInfo>  EnumerateWindows() override;
    uint64_t FindDiscordWindowId() override;

    bool StartMonitorCapture(uint64_t monitorId, CaptureBackendPref backendPref, bool captureCursor) override;
    bool StartWindowCapture(uint64_t windowId, bool captureCursor) override;
    bool SupportsInteractivePortal() const override { return m_isWayland; }
    bool StartInteractivePortalCapture(bool captureCursor) override;
    void StopCapture() override;
    void SetCursorEnabled(bool enabled) override;

    bool GetLatestFrame(CapturedFrameView& outFrame) const override;
    WindowCaptureStatus TargetWindowStatus() const override {
        return m_x11.IsRunning() ? m_x11.TargetWindowStatus() : WindowCaptureStatus::Ok;
    }
    bool SelectRegionOnMonitor(const MonitorInfo& monitor, CaptureRegion& outRegion) override;

    bool IsCapturing() const override;
    float CaptureFps() const override { return m_fps.load(std::memory_order_relaxed); }
    std::string ActiveBackendName() const override;
    void* NativeInteropDevice() const override { return m_vkGfx; }

private:
    void OnFrameCaptured(const CapturedFrameView& frame);

    VulkanGraphicsBackend* m_vkGfx = nullptr;
    bool m_isWayland = false;

    WaylandPortalCapture m_wayland;
    X11ScreenCapture     m_x11;

    std::vector<MonitorInfo> m_cachedMonitors;

    mutable std::mutex m_frameMutex;
    CapturedFrameView  m_latestFrame{};
    bool               m_hasFrame = false;

    std::chrono::steady_clock::time_point m_fpsStart = std::chrono::steady_clock::now();
    uint64_t m_fpsCount = 0;
    std::atomic<float> m_fps{0.0f};
};

} // namespace camscreen
