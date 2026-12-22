#pragma once

#include "platform/IGraphicsBackend.h"
#include "platform/windows/ColorConverter.h"
#include "platform/windows/D3D12Context.h"
#include "platform/windows/WinSystemMetrics.h"
#include "platform/windows/WinWindow.h"

namespace camscreen {

class WinGraphicsBackend final : public IGraphicsBackend {
public:
    WinGraphicsBackend() = default;
    ~WinGraphicsBackend() override;

    bool Initialize(int width, int height, const std::string& titleUtf8, WindowEventCallbacks cb) override;
    void Shutdown() override;

    bool PollEvents(bool& outQuit) override { return m_window.PollMessages(outQuit); }
    void Show() override { m_window.Show(); }
    void HideToTray() override { m_window.HideToTray(); }
    void Minimize() override { m_window.Minimize(); }
    void ToggleMaximize() override { m_window.ToggleMaximize(); }
    void RequestClose() override { if (m_window.Handle()) PostMessageW(m_window.Handle(), WM_CLOSE, 0, 0); }
    bool IsMaximized() const override { return m_window.IsMaximized(); }
    bool IsMinimized() const override { return m_window.IsMinimized(); }
    bool IsVisible() const override { return m_window.Handle() && IsWindowVisible(m_window.Handle()) != FALSE; }
    uint32_t Width() const override { return m_window.Width(); }
    uint32_t Height() const override { return m_window.Height(); }
    float DpiScale() const override { return m_window.DpiScale(); }
    void SetTitlebarDragMetrics(int heightPx, int rightButtonsWidthPx) override {
        m_window.SetTitlebarDragMetrics(heightPx, rightButtonsWidthPx);
    }
    void* NativeWindowHandle() const override { return m_window.Handle(); }

    bool InitImGuiBackend() override;
    void ShutdownImGuiBackend() override;
    void NewImGuiFrame() override;
    void RebuildImGuiFontTexture() override;

    bool Resize(uint32_t width, uint32_t height) override { return m_d3d12.Resize(width, height); }
    void WaitForPreviewFence(const CapturedFrameView& frame) override;
    bool BeginFrame(const float clearColor[4]) override { return m_d3d12.BeginFrame(clearColor); }
    void RenderImGuiDrawData() override;
    bool EndFrame(bool vsync) override { return m_d3d12.EndFrame(vsync); }
    void WaitIdle() override { m_d3d12.WaitForGpu(); }

    bool IsDeviceLost() const override { return m_d3d12.IsDeviceLost(); }
    bool RecoverDevice() override;

    uint64_t AppIconTextureId() const override;

    bool LoadBackgroundImage(const std::filesystem::path& path, float blurAmount) override {
        return m_d3d12.LoadBackgroundImage(path, blurAmount);
    }
    void UpdateBackgroundBlur(float blurAmount) override {
        m_d3d12.UpdateBackgroundBlur(blurAmount);
    }
    void ClearBackgroundImage() override {
        m_d3d12.ClearBackgroundImage();
    }
    uint64_t BackgroundTextureId() const override {
        auto srv = m_d3d12.GetBackgroundSrv();
        return srv.IsValid() ? static_cast<uint64_t>(srv.gpu.ptr) : 0;
    }
    uint32_t BackgroundWidth()  const override { return m_d3d12.BackgroundWidth(); }
    uint32_t BackgroundHeight() const override { return m_d3d12.BackgroundHeight(); }
    void SetWindowBorderColor(uint8_t r, uint8_t g, uint8_t b) override {
        m_window.SetBorderColor(r, g, b);
    }

    bool InitColorConverter(uint32_t dstWidth, uint32_t dstHeight, void* interopDevice) override;
    bool ConvertFrameToNv12(const CapturedFrameView& srcFrame,
                            const CropUvRect& crop,
                            ConvertedNv12Frame& outNv12) override;
    void ShutdownColorConverter() override { m_converter.Shutdown(); }

    std::string AdapterName() const override { return m_d3d12.AdapterName(); }
    std::string GraphicsApiName() const override { return "DirectX 12"; }
    GpuVideoCapabilities ProbeVideoCapabilities() override;
    TelemetrySnapshot QueryTelemetry() const override { return m_metrics.GetSnapshot(); }
    bool SaveBackbufferBmp(const std::filesystem::path& path) override {
        return m_d3d12.SaveBackbufferBmp(path.wstring());
    }

    void* NativeContext() override { return &m_d3d12; }
    MainWindow& Window() { return m_window; }

private:
    MainWindow     m_window;
    D3D12Context   m_d3d12;
    ColorConverter m_converter;
    SystemMetrics  m_metrics;
    bool           m_imguiInit = false;
};

} // namespace camscreen
