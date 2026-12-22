#pragma once

#include "platform/Types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_stream;
struct spa_hook;

namespace camscreen {

class VulkanGraphicsBackend;

// Native Wayland Screen Capture via XDG Desktop Portal (org.freedesktop.portal.ScreenCast)
// over libdbus-1 + PipeWire video stream with Zero-Copy DMA-BUF import into Vulkan.
class WaylandPortalCapture {
public:
    using FrameReadyCallback = std::function<void(const CapturedFrameView&)>;

    WaylandPortalCapture() = default;
    ~WaylandPortalCapture();

    bool Start(VulkanGraphicsBackend* vkGfx, uint32_t sourceTypeMask, bool captureCursor, FrameReadyCallback onFrame);
    void Stop();

    bool IsRunning() const { return m_running.load(std::memory_order_acquire); }
    bool IsUsingDmaBuf() const { return m_usingDmaBuf.load(std::memory_order_relaxed); }

private:
    bool NegotiatePortalSession(uint32_t sourceTypeMask, bool captureCursor,
                                int& outPwFd, uint32_t& outNodeId);
    bool StartPipeWireStream(int pwFd, uint32_t nodeId);
    void HandlePipeWireProcess();
    void HandlePipeWireParamChanged(uint32_t id, const void* param);

    static void OnStreamProcess(void* userdata);
    static void OnStreamParamChanged(void* userdata, uint32_t id, const struct spa_pod* param);
    static void OnStreamStateChanged(void* userdata, int oldState, int state, const char* error);

    VulkanGraphicsBackend* m_vkGfx = nullptr;
    FrameReadyCallback     m_onFrame;

    std::string m_portalSessionHandle;
    int         m_pwFd = -1;
    uint32_t    m_nodeId = 0;

    pw_thread_loop* m_pwLoop = nullptr;
    pw_context*     m_pwContext = nullptr;
    pw_core*        m_pwCore = nullptr;
    pw_stream*      m_pwStream = nullptr;
    spa_hook*       m_streamHook = nullptr;

    uint32_t m_videoWidth = 0;
    uint32_t m_videoHeight = 0;
    uint32_t m_videoFormat = 0;
    uint64_t m_drmModifier = 0x00FFFFFFFFFFFFFFULL; // DRM_FORMAT_MOD_INVALID

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_usingDmaBuf{false};
};

} // namespace camscreen
