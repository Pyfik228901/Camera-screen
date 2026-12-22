#pragma once

#include "platform/Types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace camscreen {

class VulkanGraphicsBackend;

// Native X11 Screen/Window Capture fallback using XRandR, XComposite, MIT-SHM (XShmGetImage),
// and XFixes (live cursor compositing toggle).
class X11ScreenCapture {
public:
    using FrameReadyCallback = std::function<void(const CapturedFrameView&)>;

    X11ScreenCapture() = default;
    ~X11ScreenCapture();

    static std::vector<MonitorInfo> EnumerateMonitors();
    static std::vector<WindowInfo>  EnumerateWindows();
    static uint64_t FindDiscordWindowId();

    bool StartMonitor(VulkanGraphicsBackend* vkGfx, const MonitorInfo& mon, bool captureCursor, FrameReadyCallback cb);
    bool StartWindow(VulkanGraphicsBackend* vkGfx, uint64_t x11WindowId, bool captureCursor, FrameReadyCallback cb);
    void Stop();

    void SetCursorEnabled(bool enabled) { m_captureCursor.store(enabled, std::memory_order_relaxed); }
    bool IsRunning() const { return m_running.load(std::memory_order_acquire); }
    WindowCaptureStatus TargetWindowStatus() const { return m_windowStatus.load(std::memory_order_acquire); }

private:
    void CaptureLoop(bool isWindow, int32_t x, int32_t y, uint32_t w, uint32_t h, uint64_t targetWin);

    VulkanGraphicsBackend* m_vkGfx = nullptr;
    FrameReadyCallback     m_onFrame;

    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_captureCursor{true};
    std::atomic<WindowCaptureStatus> m_windowStatus{WindowCaptureStatus::Ok};
};

} // namespace camscreen
