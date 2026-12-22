#include "platform/linux/LinuxScreenCapture.h"
#include "core/Logger.h"
#include "platform/linux/VulkanGraphicsBackend.h"

#include <cstdlib>
#include <cstring>

namespace camscreen {

LinuxScreenCapture::~LinuxScreenCapture() {
    Shutdown();
}

bool LinuxScreenCapture::Initialize(IGraphicsBackend* gfx) {
    Shutdown();
    m_vkGfx = dynamic_cast<VulkanGraphicsBackend*>(gfx);
    if (!m_vkGfx) return false;

    const char* waylandDisp = std::getenv("WAYLAND_DISPLAY");
    const char* sessType    = std::getenv("XDG_SESSION_TYPE");
    m_isWayland = (waylandDisp && waylandDisp[0] != '\0') ||
                  (sessType && std::strcmp(sessType, "wayland") == 0);

    CSLOG_INFO("LinuxScreenCapture initialized (session=%s)", m_isWayland ? "Wayland" : "X11");
    return true;
}

void LinuxScreenCapture::Shutdown() {
    StopCapture();
    if (m_vkGfx) m_vkGfx->ReleasePreviewResources();
    m_vkGfx = nullptr;
}

std::vector<MonitorInfo> LinuxScreenCapture::EnumerateMonitors() {
    if (!m_isWayland) {
        m_cachedMonitors = X11ScreenCapture::EnumerateMonitors();
        return m_cachedMonitors;
    }

    // On Wayland, compositor security delegates exact monitor selection to XDG ScreenCast Portal
    MonitorInfo portalMon{};
    portalMon.nativeId    = 1;
    portalMon.width       = 1920;
    portalMon.height      = 1080;
    portalMon.isPrimary   = true;
    portalMon.outputIndex = 0;
    portalMon.displayName = "Wayland Portal ScreenCast (выбор источника ОС)";
    m_cachedMonitors = { portalMon };
    return m_cachedMonitors;
}

std::vector<WindowInfo> LinuxScreenCapture::EnumerateWindows() {
    if (!m_isWayland) {
        return X11ScreenCapture::EnumerateWindows();
    }
    return {};
}

uint64_t LinuxScreenCapture::FindDiscordWindowId() {
    if (!m_isWayland) {
        return X11ScreenCapture::FindDiscordWindowId();
    }
    return 0;
}

void LinuxScreenCapture::OnFrameCaptured(const CapturedFrameView& frame) {
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_latestFrame = frame;
        m_hasFrame = true;
    }
    ++m_fpsCount;
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - m_fpsStart).count();
    if (dt >= 0.5) {
        m_fps.store(static_cast<float>(static_cast<double>(m_fpsCount) / dt), std::memory_order_relaxed);
        m_fpsCount = 0;
        m_fpsStart = now;
    }
}

bool LinuxScreenCapture::StartMonitorCapture(uint64_t monitorId, CaptureBackendPref backendPref, bool captureCursor) {
    StopCapture();
    if (m_isWayland && backendPref == CaptureBackendPref::Primary) {
        return m_wayland.Start(m_vkGfx, 1u /* Monitor */, captureCursor,
                               [this](const CapturedFrameView& f) { OnFrameCaptured(f); });
    }

    auto mons = X11ScreenCapture::EnumerateMonitors();
    if (mons.empty()) return false;
    MonitorInfo chosen = mons.front();
    for (const auto& m : mons) {
        if (m.nativeId == monitorId) { chosen = m; break; }
    }
    return m_x11.StartMonitor(m_vkGfx, chosen, captureCursor,
                              [this](const CapturedFrameView& f) { OnFrameCaptured(f); });
}

bool LinuxScreenCapture::StartWindowCapture(uint64_t windowId, bool captureCursor) {
    StopCapture();
    if (m_isWayland) {
        return m_wayland.Start(m_vkGfx, 2u /* Window */, captureCursor,
                               [this](const CapturedFrameView& f) { OnFrameCaptured(f); });
    }
    return m_x11.StartWindow(m_vkGfx, windowId, captureCursor,
                             [this](const CapturedFrameView& f) { OnFrameCaptured(f); });
}

bool LinuxScreenCapture::StartInteractivePortalCapture(bool captureCursor) {
    StopCapture();
    return m_wayland.Start(m_vkGfx, 3u /* Monitor | Window */, captureCursor,
                           [this](const CapturedFrameView& f) { OnFrameCaptured(f); });
}

void LinuxScreenCapture::StopCapture() {
    m_wayland.Stop();
    m_x11.Stop();
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_hasFrame = false;
    }
    m_fps.store(0.0f, std::memory_order_relaxed);
}

void LinuxScreenCapture::SetCursorEnabled(bool enabled) {
    m_x11.SetCursorEnabled(enabled);
}

bool LinuxScreenCapture::GetLatestFrame(CapturedFrameView& outFrame) const {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (!m_hasFrame) return false;
    outFrame = m_latestFrame;
    return true;
}

bool LinuxScreenCapture::SelectRegionOnMonitor(const MonitorInfo& monitor, CaptureRegion& outRegion) {
    // Centered default region fallback (user can also adjust exact crop coordinates in Region mode)
    outRegion.width  = std::max<int32_t>(320, static_cast<int32_t>(monitor.width * 2 / 3) & ~1);
    outRegion.height = std::max<int32_t>(240, static_cast<int32_t>(monitor.height * 2 / 3) & ~1);
    outRegion.x      = std::max<int32_t>(0, (static_cast<int32_t>(monitor.width) - outRegion.width) / 2);
    outRegion.y      = std::max<int32_t>(0, (static_cast<int32_t>(monitor.height) - outRegion.height) / 2);
    return true;
}

bool LinuxScreenCapture::IsCapturing() const {
    return m_wayland.IsRunning() || m_x11.IsRunning();
}

std::string LinuxScreenCapture::ActiveBackendName() const {
    if (m_wayland.IsRunning()) {
        return m_wayland.IsUsingDmaBuf() ? "PipeWire DMA-BUF (Wayland)" : "PipeWire SHM (Wayland)";
    }
    if (m_x11.IsRunning()) {
        return "X11 MIT-SHM";
    }
    return "Не активно";
}

} // namespace camscreen
