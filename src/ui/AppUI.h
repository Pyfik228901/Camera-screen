#pragma once

#include "audio/AudioEngine.h"
#include "core/Config.h"
#include "encoder/RecordingSession.h"
#include "platform/IGraphicsBackend.h"
#include "platform/IPlatformSystem.h"
#include "platform/IScreenCapture.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <functional>
#include <string>
#include <vector>

namespace camscreen {

struct UiActionCallbacks {
    std::function<void()> onMinimize;
    std::function<void()> onHideToTray;
    std::function<void()> onToggleMaximize;
    std::function<void()> onClose;

    std::function<void()> onStartStopRecord;
    std::function<void()> onTogglePause;
    std::function<void()> onOpenOutputFolder;
    std::function<void()> onBrowseOutputFolder;

    std::function<void()> onRefreshCaptureTargets;
    std::function<void()> onCaptureTargetChanged;
    std::function<void()> onPortalSelectSource;
    std::function<void()> onSelectScreenRegion;
    std::function<void()> onAudioConfigChanged;
    std::function<void()> onHotkeysChanged;
    std::function<void()> onModeChanged;

    // UI Sound Engine callbacks
    std::function<void(UiSoundEvent)>                 onPlayUiSound;
    std::function<void(UiSoundPreset, UiSoundEvent)>  onPreviewUiSound;
    std::function<void()>                             onUiSoundConfigChanged;

    // Custom Background & Theme callbacks
    std::function<void()>      onBrowseBackgroundImage;
    std::function<void()>      onClearBackgroundImage;
    std::function<void(float)> onBackgroundBlurChanged;
    std::function<void()>      onAppearanceConfigChanged;
    std::function<void()>      onResetAppearance;
};

struct UiRenderContext {
    AppConfig*                   config = nullptr;
    const UiFonts*               fonts = nullptr;
    float                        dpiScale = 1.0f;
    bool                         isMaximized = false;

    const IGraphicsBackend*      gfx = nullptr;
    const IPlatformSystem*       platform = nullptr;
    const GpuVideoCapabilities*  gpuCaps = nullptr;
    const TelemetrySnapshot*     telemetry = nullptr;
    const IScreenCapture*        capture = nullptr;
    const AudioEngine*           audio = nullptr;
    const RecordingStats*        recStats = nullptr;

    const std::vector<MonitorInfo>* monitors = nullptr;
    const std::vector<WindowInfo>*  windows = nullptr;
    int*                         selectedWindowIdx = nullptr;

    std::string                  toastMessage;
    bool                         toastIsError = false;
    float                        toastAlpha = 0.0f;
};

class AppUI {
public:
    void Render(UiRenderContext& ctx, const UiActionCallbacks& cb);

    int TitlebarHeightPx(float dpiScale) const;
    int TitlebarRightButtonsWidthPx(float dpiScale) const;

    void SetSettingsTab(int tabIdx) { m_settingsTab = tabIdx; }

private:
    void RenderCustomBackground(UiRenderContext& ctx, ImVec2 vpPos, ImVec2 vpSize);
    void RenderTitlebar(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height);
    void RenderSidebar(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height);
    void RenderBottomDock(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height);

    void RenderScreenView(UiRenderContext& ctx, const UiActionCallbacks& cb);
    void RenderVoiceView(UiRenderContext& ctx, const UiActionCallbacks& cb);
    void RenderDiscordView(UiRenderContext& ctx, const UiActionCallbacks& cb);
    void RenderSettingsView(UiRenderContext& ctx, const UiActionCallbacks& cb);
    void RenderSettingsGeneralTab(UiRenderContext& ctx, const UiActionCallbacks& cb, float availW, float availH);
    void RenderSettingsSoundsTab(UiRenderContext& ctx, const UiActionCallbacks& cb, float availW, float availH);
    void RenderSettingsAppearanceTab(UiRenderContext& ctx, const UiActionCallbacks& cb, float availW, float availH);

    void RenderPreviewCanvas(UiRenderContext& ctx, float width, float height, bool showRegionBox, bool showBrowserCrop);
    void RenderMixerStrip(const char* id, const char* title, VectorIcon icon, VectorIcon mutedIcon,
                          bool* enabled, bool showEnableCheck, float* volume, bool* muted,
                          const AudioMeterState& meter, bool showGate, float gateDb,
                          float width, float dpiScale, const std::function<void()>& onChanged,
                          const std::function<void(UiSoundEvent)>& onSound, int maxVolPct = 150);

    void HandleHotkeyCapture(AppConfig& cfg, const UiActionCallbacks& cb);

    AppMode m_lastMode = AppMode::Screen;
    float   m_viewTransition = 1.0f;
    int     m_rebindingHotkeySlot = -1;
    int     m_settingsTab = 0; // 0 = Запись и система, 1 = Звуки интерфейса, 2 = Внешний вид и темы
    float   m_pulseClock = 0.0f;
    char    m_windowSearchBuf[128]{};
};

} // namespace camscreen
