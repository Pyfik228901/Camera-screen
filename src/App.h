#pragma once

#include "audio/AudioEngine.h"
#include "audio/ui_sounds.h"
#include "core/Config.h"
#include "encoder/RecordingSession.h"
#include "platform/IGraphicsBackend.h"
#include "platform/IPlatformSystem.h"
#include "platform/IScreenCapture.h"
#include "ui/AppUI.h"
#include "ui/Theme.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace camscreen {

struct LaunchOptions {
    bool selfTest = false;
    std::filesystem::path testOutputDir;
};

// 100% platform-neutral application orchestrator using PAL interfaces.
class Application {
public:
    Application() = default;
    ~Application();

    int Run(const LaunchOptions& opts);

private:
    bool InitImGui();
    void ShutdownImGui();
    void RebuildFontsForDpi(float newDpi);

    void RefreshCaptureTargets();
    void ApplyActiveCaptureTarget();
    void ToggleRecording();
    void TogglePause();
    void ToggleMicMute();
    void OpenOutputFolder();
    void BrowseOutputFolder();
    void BrowseBackgroundImage();
    void SyncUiSoundSettings();
    void ShowToast(const std::string& msg, bool isError = false);

    bool HandleDeviceLost();
    int  RunAutomatedSelfTest(const LaunchOptions& opts);

    AppConfig m_config;
    std::unique_ptr<IPlatformSystem>  m_platform;
    std::unique_ptr<IGraphicsBackend> m_gfx;
    std::unique_ptr<IScreenCapture>   m_capture;

    GpuVideoCapabilities m_gpuCaps;
    AudioEngine          m_audio;
    UiSoundEngine        m_uiSounds;
    RecordingSession     m_recorder;

    UiFonts m_fonts;
    AppUI   m_ui;
    bool    m_imguiReady = false;
    bool    m_pendingFontRebuild = false;
    float   m_pendingDpi = 1.0f;

    std::vector<MonitorInfo> m_monitors;
    std::vector<WindowInfo>  m_windows;
    int m_selectedWindowIdx = 0;

    std::string m_toastMsg;
    bool  m_toastError = false;
    float m_toastTimer = 0.0f;

    uint32_t m_pendingResizeW = 0;
    uint32_t m_pendingResizeH = 0;

    int   m_lastBorderR = -1;
    int   m_lastBorderG = -1;
    int   m_lastBorderB = -1;
    float m_borderUpdateAccum = 0.0f;
};

} // namespace camscreen
