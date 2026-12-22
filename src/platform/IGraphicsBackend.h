#pragma once

#include "platform/Types.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace camscreen {

struct WindowEventCallbacks {
    std::function<void(uint32_t width, uint32_t height)> onResize;
    std::function<void(float newDpiScale)>               onDpiChanged;
    std::function<bool()>                                onCloseRequested; // false -> minimize to tray
};

// Pure C++20 Graphics + Window + ImGui + GPU Compute Color Converter abstraction.
// Windows implementation: DirectX 12 + Win32 borderless window + HLSL Compute Shader.
// Linux implementation:   Vulkan + GLFW3 (Wayland/X11) + GLSL/SPIR-V Compute Shader + DMA-BUF import.
class IGraphicsBackend {
public:
    virtual ~IGraphicsBackend() = default;

    // Window & GPU initialization
    virtual bool Initialize(int width, int height, const std::string& titleUtf8, WindowEventCallbacks cb) = 0;
    virtual void Shutdown() = 0;

    // Window management
    virtual bool PollEvents(bool& outQuit) = 0;
    virtual void Show() = 0;
    virtual void HideToTray() = 0;
    virtual void Minimize() = 0;
    virtual void ToggleMaximize() = 0;
    virtual void RequestClose() = 0;
    virtual bool IsMaximized() const = 0;
    virtual bool IsMinimized() const = 0;
    virtual bool IsVisible() const = 0;
    virtual uint32_t Width() const = 0;
    virtual uint32_t Height() const = 0;
    virtual float DpiScale() const = 0;
    virtual void SetTitlebarDragMetrics(int heightPx, int rightButtonsWidthPx) = 0;
    virtual void* NativeWindowHandle() const = 0; // HWND (Win) / GLFWwindow* (Linux)

    // ImGui backend lifecycle
    virtual bool InitImGuiBackend() = 0;
    virtual void ShutdownImGuiBackend() = 0;
    virtual void NewImGuiFrame() = 0;
    virtual void RebuildImGuiFontTexture() = 0;

    // Frame rendering & GPU synchronization
    virtual bool Resize(uint32_t width, uint32_t height) = 0;
    virtual void WaitForPreviewFence(const CapturedFrameView& frame) = 0;
    virtual bool BeginFrame(const float clearColor[4]) = 0;
    virtual void RenderImGuiDrawData() = 0;
    virtual bool EndFrame(bool vsync) = 0;
    virtual void WaitIdle() = 0;

    // Device recovery (DXGI_ERROR_DEVICE_REMOVED / VK_ERROR_DEVICE_LOST)
    virtual bool IsDeviceLost() const = 0;
    virtual bool RecoverDevice() = 0;

    // Embedded app icon texture for custom titlebar
    virtual uint64_t AppIconTextureId() const = 0;

    // Custom user background image uploaded directly to GPU texture with optional GPU blur (0.0..1.0)
    virtual bool LoadBackgroundImage(const std::filesystem::path& path, float blurAmount) = 0;
    virtual void UpdateBackgroundBlur(float blurAmount) = 0;
    virtual void ClearBackgroundImage() = 0;
    virtual uint64_t BackgroundTextureId() const = 0;
    virtual uint32_t BackgroundWidth() const = 0;
    virtual uint32_t BackgroundHeight() const = 0;
    virtual void SetWindowBorderColor(uint8_t r, uint8_t g, uint8_t b) {
        (void)r; (void)g; (void)b;
    }

    // GPU Compute Shader BGRA/RGBA -> NV12 color conversion + scaling + cropping
    virtual bool InitColorConverter(uint32_t dstWidth, uint32_t dstHeight, void* interopDevice) = 0;
    virtual bool ConvertFrameToNv12(const CapturedFrameView& srcFrame,
                                    const CropUvRect& crop,
                                    ConvertedNv12Frame& outNv12) = 0;
    virtual void ShutdownColorConverter() = 0;

    // GPU adapter info, encoder probe, live telemetry, and backbuffer capture
    virtual std::string AdapterName() const = 0;
    virtual std::string GraphicsApiName() const = 0; // "DirectX 12" or "Vulkan"
    virtual GpuVideoCapabilities ProbeVideoCapabilities() = 0;
    virtual TelemetrySnapshot QueryTelemetry() const = 0;
    virtual bool SaveBackbufferBmp(const std::filesystem::path& path) = 0;

    // Native context escape hatch for same-platform interop (D3D12Context* on Win, VulkanContext* on Linux)
    virtual void* NativeContext() = 0;
};

} // namespace camscreen
