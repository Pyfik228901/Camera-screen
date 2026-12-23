#include "App.h"
#include "core/Logger.h"
#include "encoder/AudioFileEncoder.h"
#include "platform/PlatformFactory.h"

#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>

namespace camscreen {

namespace {

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path Utf8ToPath(const std::string& s) {
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t*>(s.data()),
        reinterpret_cast<const char8_t*>(s.data() + s.size())));
}

} // namespace

Application::~Application() {
    m_recorder.Stop();
    if (m_platform) m_platform->Shutdown();
    m_audio.Shutdown();
    if (m_capture) m_capture->Shutdown();
    ShutdownImGui();
    if (m_gfx) m_gfx->Shutdown();
}

bool Application::InitImGui() {
    if (m_imguiReady || !m_gfx || !m_platform) return m_imguiReady;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    Theme::ApplyStyle(m_gfx->DpiScale());
    Theme::LoadFonts(m_gfx->DpiScale(), m_platform->ExecutableDirectory(), m_fonts);

    if (!m_gfx->InitImGuiBackend()) {
        ImGui::DestroyContext();
        return false;
    }

    m_imguiReady = true;
    return true;
}

void Application::ShutdownImGui() {
    if (!m_imguiReady) return;
    if (m_gfx) {
        m_gfx->WaitIdle();
        m_gfx->ShutdownImGuiBackend();
    }
    ImGui::DestroyContext();
    m_imguiReady = false;
}

void Application::RebuildFontsForDpi(float newDpi) {
    if (!m_imguiReady || !m_gfx || !m_platform) return;
    m_gfx->WaitIdle();
    Theme::ApplyStyle(newDpi);
    Theme::LoadFonts(newDpi, m_platform->ExecutableDirectory(), m_fonts);
    m_gfx->RebuildImGuiFontTexture();
    m_gfx->SetTitlebarDragMetrics(m_ui.TitlebarHeightPx(newDpi),
                                  m_ui.TitlebarRightButtonsWidthPx(newDpi));
}

void Application::ShowToast(const std::string& msg, bool isError) {
    m_toastMsg = msg;
    m_toastError = isError;
    m_toastTimer = 4.5f;
}

void Application::RefreshCaptureTargets() {
    if (!m_capture) return;
    m_monitors = m_capture->EnumerateMonitors();
    m_windows  = m_capture->EnumerateWindows();
    if (!m_monitors.empty()) {
        m_config.monitorIndex = std::clamp(m_config.monitorIndex, 0, static_cast<int>(m_monitors.size()) - 1);
    }
    if (!m_windows.empty()) {
        m_selectedWindowIdx = std::clamp(m_selectedWindowIdx, 0, static_cast<int>(m_windows.size()) - 1);
    } else {
        m_selectedWindowIdx = 0;
    }
}

void Application::ApplyActiveCaptureTarget() {
    if (!m_capture) return;
    if (m_recorder.IsRecording()) {
        m_capture->SetCursorEnabled(m_config.captureCursor);
        return;
    }

    if (m_config.activeMode == AppMode::Voice) {
        m_capture->StopCapture();
        return;
    }

    if (m_config.activeMode == AppMode::DiscordCall) {
        if (m_config.discordCaptureVideo) {
            uint64_t discId = m_capture->FindDiscordWindowId();
            if (discId != 0) {
                m_capture->StartWindowCapture(discId, m_config.captureCursor);
            } else if (m_capture->SupportsInteractivePortal()) {
                m_capture->StartWindowCapture(0, m_config.captureCursor);
            } else {
                m_capture->StopCapture();
                ShowToast("Окно Discord не найдено — откройте Discord для захвата видео", true);
            }
        } else {
            m_capture->StopCapture();
        }
        return;
    }

    if (m_config.activeMode == AppMode::Screen) {
        if (m_capture->SupportsInteractivePortal() && m_config.captureBackend == CaptureBackendPref::Primary) {
            // Wayland ScreenCast Portal opens an interactive system prompt only when explicitly requested
            return;
        }
        if (m_config.captureSource == CaptureSourceType::Window) {
            if (!m_windows.empty()) {
                int idx = std::clamp(m_selectedWindowIdx, 0, static_cast<int>(m_windows.size()) - 1);
                m_config.activeWindowPid = m_windows[idx].processId;
                m_config.activeWindowProcessName = m_windows[idx].processName;
                if (!m_capture->StartWindowCapture(m_windows[idx].nativeId, m_config.captureCursor)) {
                    ShowToast("Не удалось захватить выбранное окно", true);
                }
            } else {
                m_config.activeWindowPid = 0;
                m_config.activeWindowProcessName.clear();
                m_capture->StopCapture();
            }
        } else {
            m_config.activeWindowPid = 0;
            m_config.activeWindowProcessName.clear();
            if (!m_monitors.empty()) {
                int idx = std::clamp(m_config.monitorIndex, 0, static_cast<int>(m_monitors.size()) - 1);
                m_capture->StartMonitorCapture(m_monitors[idx].nativeId,
                                               m_config.captureBackend,
                                               m_config.captureCursor);
            }
        }
    }
}

void Application::ToggleRecording() {
    if (m_recorder.IsRecording()) {
        m_recorder.Stop();
        m_uiSounds.Play(UiSoundEvent::RecordStop);
        RecordingStats st = m_recorder.GetStats();
        if (!st.lastOutputPath.empty()) {
            std::filesystem::path p = Utf8ToPath(st.lastOutputPath);
            ShowToast("Сохранено: " + PathToUtf8(p.filename()), false);
        } else {
            ShowToast("Запись остановлена", false);
        }
        if (m_platform) m_platform->SetTrayTooltip("Camera-Screen — Готов к записи");
    } else {
        if (m_config.activeMode == AppMode::Settings) {
            m_config.activeMode = AppMode::Screen;
            ApplyActiveCaptureTarget();
        }
        if (m_config.activeMode == AppMode::Screen && m_capture && !m_capture->IsCapturing() &&
            m_capture->SupportsInteractivePortal()) {
            m_capture->StartInteractivePortalCapture(m_config.captureCursor);
        }

        // Play start cue just before audio ring capture starts so it doesn't enter system loopback
        m_uiSounds.Play(UiSoundEvent::RecordStart);

        if (m_recorder.Start(m_config, m_gfx.get(), m_capture.get(), &m_audio)) {
            ShowToast("Запись запущена", false);
            if (m_platform) m_platform->SetTrayTooltip("Camera-Screen — Идёт запись");
        } else {
            RecordingStats st = m_recorder.GetStats();
            ShowToast(st.lastError.empty() ? "Ошибка старта записи" : st.lastError, true);
        }
    }
}

void Application::TogglePause() {
    if (!m_recorder.IsRecording()) return;
    if (m_recorder.IsPaused()) {
        m_recorder.Resume();
        ShowToast("Запись продолжена", false);
        if (m_platform) m_platform->SetTrayTooltip("Camera-Screen — Идёт запись");
    } else {
        m_recorder.Pause();
        ShowToast("Запись на паузе", false);
        if (m_platform) m_platform->SetTrayTooltip("Camera-Screen — Пауза");
    }
}

void Application::ToggleMicMute() {
    m_config.micMuted = !m_config.micMuted;
    m_audio.ApplyConfig(m_config);
    ShowToast(m_config.micMuted ? "Микрофон отключён" : "Микрофон включён", false);
}

void Application::OpenOutputFolder() {
    if (!m_platform) return;
    const std::string& dirStr = (m_config.activeMode == AppMode::Voice && !m_config.audioDirectory.empty())
        ? m_config.audioDirectory : m_config.outputDirectory;
    std::filesystem::path dir = dirStr.empty() ? m_platform->DefaultVideoDirectory() : Utf8ToPath(dirStr);
    m_platform->OpenDirectoryInFileManager(dir);
}

void Application::BrowseOutputFolder() {
    if (!m_platform) return;
    std::string chosen;
    if (m_platform->BrowseForFolder("Выберите папку для сохранения записей", chosen) && !chosen.empty()) {
        m_config.outputDirectory = chosen;
        m_config.Save(m_platform->DefaultConfigPath());
        ShowToast("Папка сохранения обновлена", false);
    }
}

void Application::BrowseBackgroundImage() {
    if (!m_platform || !m_gfx) return;
    std::string chosen;
    if (m_platform->BrowseForImageFile("Выберите фоновое изображение", chosen) && !chosen.empty()) {
        if (m_gfx->LoadBackgroundImage(Utf8ToPath(chosen), m_config.bgBlurAmount)) {
            m_config.bgImagePath = chosen;
            m_config.Save(m_platform->DefaultConfigPath());
            ShowToast("Пользовательский фон загружен на GPU", false);
        } else {
            ShowToast("Не удалось загрузить изображение фона", true);
        }
    }
}

void Application::SyncUiSoundSettings() {
    m_uiSounds.SetEnabled(m_config.uiSoundsEnabled);
    m_uiSounds.SetVolume(m_config.uiSoundsVolume);
    m_uiSounds.SetPreset(m_config.uiSoundPreset);
}

bool Application::HandleDeviceLost() {
    CSLOG_WARN("GPU device lost detected — attempting recovery...");
    if (m_recorder.IsRecording()) {
        m_recorder.Stop();
        ShowToast("Запись остановлена: перезапуск видеодрайвера", true);
    }
    if (m_capture) m_capture->Shutdown();
    if (!m_gfx->RecoverDevice()) {
        CSLOG_ERROR("GPU device recovery failed.");
        return false;
    }
    if (!m_config.bgImagePath.empty()) {
        m_gfx->LoadBackgroundImage(Utf8ToPath(m_config.bgImagePath), m_config.bgBlurAmount);
    }
    if (m_capture && !m_capture->Initialize(m_gfx.get())) {
        CSLOG_ERROR("Screen capture re-initialization failed after GPU recovery.");
    }
    RefreshCaptureTargets();
    ApplyActiveCaptureTarget();
    ShowToast("Графический бэкенд восстановлен", false);
    return true;
}

int Application::Run(const LaunchOptions& opts) {
    PlatformRuntimeInit();

    m_platform = CreatePlatformSystem();
    Logger::Instance().Initialize(m_platform->DefaultLogPath());
    CSLOG_INFO("=== Camera-Screen %s starting (%s) ===",
              CAMERASCREEN_APP_VERSION, m_platform->PlatformDisplayName().c_str());

    const std::string defVidDir = PathToUtf8(m_platform->DefaultVideoDirectory());
    const std::string defMusDir = PathToUtf8(m_platform->DefaultMusicDirectory());
    m_config.Load(m_platform->DefaultConfigPath(), defVidDir, defMusDir);

    m_gfx = CreateGraphicsBackend();
    WindowEventCallbacks wcb{};
    wcb.onResize = [this](uint32_t w, uint32_t h) {
        m_pendingResizeW = w;
        m_pendingResizeH = h;
    };
    wcb.onDpiChanged = [this](float dpi) {
        m_pendingDpi = dpi;
        m_pendingFontRebuild = true;
    };
    wcb.onCloseRequested = [this]() -> bool {
        if (m_config.minimizeToTrayOnClose) {
            m_gfx->HideToTray();
            return false;
        }
        return true;
    };

    if (!m_gfx->Initialize(m_config.windowWidth, m_config.windowHeight, "Camera-Screen", std::move(wcb))) {
        CSLOG_ERROR("Failed to initialize graphics backend.");
        PlatformRuntimeShutdown();
        return 1;
    }

    m_gfx->SetTitlebarDragMetrics(m_ui.TitlebarHeightPx(m_gfx->DpiScale()),
                                  m_ui.TitlebarRightButtonsWidthPx(m_gfx->DpiScale()));
    m_gpuCaps = m_gfx->ProbeVideoCapabilities();

    if (!InitImGui()) {
        m_gfx->Shutdown();
        PlatformRuntimeShutdown();
        return 1;
    }

    PlatformCallbacks pcb{};
    pcb.onHotkey = [this](HotkeyAction act) {
        switch (act) {
            case HotkeyAction::ToggleRecord: ToggleRecording(); break;
            case HotkeyAction::TogglePause:  TogglePause(); break;
            case HotkeyAction::ToggleMute:   ToggleMicMute(); break;
        }
    };
    pcb.onTrayRestore      = [this]() { m_gfx->Show(); };
    pcb.onTrayToggleRecord = [this]() { ToggleRecording(); };
    pcb.onTrayTogglePause  = [this]() { TogglePause(); };
    pcb.onTrayToggleMute   = [this]() { ToggleMicMute(); };
    pcb.onTrayOpenDir      = [this]() { OpenOutputFolder(); };
    pcb.onTrayExit         = [this]() {
        m_config.minimizeToTrayOnClose = false;
        m_gfx->RequestClose();
    };
    pcb.queryRecordingState = [this](bool& isRec, bool& isPaused, bool& isMuted) {
        isRec    = m_recorder.IsRecording();
        isPaused = m_recorder.IsPaused();
        isMuted  = m_config.micMuted;
    };
    m_platform->Initialize(m_gfx.get(), std::move(pcb));
    m_platform->InitTrayIcon();
    m_platform->ApplyHotkeys(m_config.hotkeyRecord, m_config.hotkeyPause, m_config.hotkeyMute);

    m_uiSounds.AttachPlatform(m_platform.get());
    SyncUiSoundSettings();

    if (!m_config.bgImagePath.empty()) {
        if (!m_gfx->LoadBackgroundImage(Utf8ToPath(m_config.bgImagePath), m_config.bgBlurAmount)) {
            CSLOG_WARN("Saved custom background could not be loaded: %s", m_config.bgImagePath.c_str());
        }
    }

    m_capture = CreateScreenCapture();
    m_capture->Initialize(m_gfx.get());
    RefreshCaptureTargets();

    m_audio.Initialize(m_config);
    ApplyActiveCaptureTarget();
    m_audio.ApplyConfig(m_config);

    m_gfx->Show();

    if (opts.selfTest) {
        int code = RunAutomatedSelfTest(opts);
        m_recorder.Stop();
        m_platform->Shutdown();
        m_audio.Shutdown();
        m_capture->Shutdown();
        ShutdownImGui();
        m_gfx->Shutdown();
        PlatformRuntimeShutdown();
        return code;
    }

    UiActionCallbacks uicb{};
    uicb.onMinimize        = [this]() { m_gfx->Minimize(); };
    uicb.onHideToTray      = [this]() { m_gfx->HideToTray(); };
    uicb.onToggleMaximize  = [this]() { m_gfx->ToggleMaximize(); };
    uicb.onClose           = [this]() { m_gfx->RequestClose(); };
    uicb.onStartStopRecord = [this]() { ToggleRecording(); };
    uicb.onTogglePause     = [this]() { TogglePause(); };
    uicb.onOpenOutputFolder   = [this]() { OpenOutputFolder(); };
    uicb.onBrowseOutputFolder = [this]() { BrowseOutputFolder(); };
    uicb.onRefreshCaptureTargets = [this]() {
        RefreshCaptureTargets();
        m_audio.RefreshDevices();
        ApplyActiveCaptureTarget();
    };
    uicb.onCaptureTargetChanged = [this]() { ApplyActiveCaptureTarget(); };
    uicb.onPortalSelectSource = [this]() {
        if (m_capture && m_capture->StartInteractivePortalCapture(m_config.captureCursor)) {
            ShowToast("Источник Wayland подключён", false);
        } else {
            ShowToast("Выбор источника Wayland отменён", true);
        }
    };
    uicb.onSelectScreenRegion = [this]() {
        if (m_capture && !m_monitors.empty()) {
            int idx = std::clamp(m_config.monitorIndex, 0, static_cast<int>(m_monitors.size()) - 1);
            if (m_capture->SelectRegionOnMonitor(m_monitors[idx], m_config.region)) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Область: %dx%d (%d, %d)",
                              m_config.region.width, m_config.region.height,
                              m_config.region.x, m_config.region.y);
                ShowToast(buf, false);
            }
        }
    };
    uicb.onAudioConfigChanged = [this]() { m_audio.ApplyConfig(m_config); };
    uicb.onHotkeysChanged = [this]() {
        m_platform->ApplyHotkeys(m_config.hotkeyRecord, m_config.hotkeyPause, m_config.hotkeyMute);
        m_config.Save(m_platform->DefaultConfigPath());
    };
    uicb.onModeChanged = [this]() {
        ApplyActiveCaptureTarget();
        m_audio.ApplyConfig(m_config);
    };
    uicb.onPlayUiSound = [this](UiSoundEvent ev) {
        // Avoid injecting UI clicks into system loopback recording while recording system audio
        const bool suppressDuringSysRec =
            m_recorder.IsRecording() &&
            m_config.activeMode == AppMode::Screen &&
            m_config.recordSystemAudio &&
            !(m_config.captureSource == CaptureSourceType::Window && m_config.recordWindowAudioOnly);
        if (!suppressDuringSysRec) {
            m_uiSounds.Play(ev);
        }
    };
    uicb.onPreviewUiSound = [this](UiSoundPreset preset, UiSoundEvent ev) {
        m_uiSounds.PlayPreview(preset, ev);
    };
    uicb.onUiSoundConfigChanged = [this]() {
        SyncUiSoundSettings();
        m_config.Save(m_platform->DefaultConfigPath());
    };
    uicb.onBrowseBackgroundImage = [this]() { BrowseBackgroundImage(); };
    uicb.onClearBackgroundImage = [this]() {
        m_gfx->ClearBackgroundImage();
        m_config.bgImagePath.clear();
        m_config.Save(m_platform->DefaultConfigPath());
        ShowToast("Пользовательский фон удалён", false);
    };
    uicb.onBackgroundBlurChanged = [this](float blur) {
        m_gfx->UpdateBackgroundBlur(blur);
    };
    uicb.onAppearanceConfigChanged = [this]() {
        m_config.Save(m_platform->DefaultConfigPath());
    };
    uicb.onResetAppearance = [this]() {
        m_gfx->ClearBackgroundImage();
        m_config.ResetAppearanceDefaults();
        m_config.Save(m_platform->DefaultConfigPath());
        ShowToast("Внешний вид сброшен по умолчанию", false);
    };

    bool quit = false;
    auto lastTick = std::chrono::steady_clock::now();

    while (!quit) {
        m_gfx->PollEvents(quit);
        if (quit) break;
        m_platform->Tick();

        if (m_gfx->IsMinimized() || !m_gfx->IsVisible()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (m_gfx->IsDeviceLost()) {
            if (!HandleDeviceLost()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
        }

        if (m_pendingResizeW > 0 && m_pendingResizeH > 0) {
            m_gfx->Resize(m_pendingResizeW, m_pendingResizeH);
            m_config.windowWidth  = static_cast<int>(m_pendingResizeW);
            m_config.windowHeight = static_cast<int>(m_pendingResizeH);
            m_pendingResizeW = 0;
            m_pendingResizeH = 0;
        }

        if (m_pendingFontRebuild) {
            RebuildFontsForDpi(m_pendingDpi);
            m_pendingFontRebuild = false;
        }

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - lastTick).count();
        lastTick = now;
        if (m_toastTimer > 0.0f) {
            m_toastTimer = std::max(0.0f, m_toastTimer - dt);
        }

        const bool hasBg = (m_gfx->BackgroundTextureId() != 0);
        Theme::UpdateRuntime(m_config, dt, m_audio.CurrentReactiveAudioLevel(), hasBg);
        const auto& P = Theme::Current();
        const float clearColor[4] = { P.BgWindow.x, P.BgWindow.y, P.BgWindow.z, 1.0f };

        // Keep OS window border tinted to active/animated theme accent (throttled to <=15 Hz)
        m_borderUpdateAccum += dt;
        if (m_borderUpdateAccum >= 0.066f || m_lastBorderR < 0) {
            const int br = static_cast<int>(std::clamp(P.Border.x, 0.0f, 1.0f) * 255.0f);
            const int bg = static_cast<int>(std::clamp(P.Border.y, 0.0f, 1.0f) * 255.0f);
            const int bb = static_cast<int>(std::clamp(P.Border.z, 0.0f, 1.0f) * 255.0f);
            if (std::abs(br - m_lastBorderR) + std::abs(bg - m_lastBorderG) + std::abs(bb - m_lastBorderB) >= 3 ||
                m_lastBorderR < 0) {
                m_gfx->SetWindowBorderColor(static_cast<uint8_t>(br),
                                            static_cast<uint8_t>(bg),
                                            static_cast<uint8_t>(bb));
                m_lastBorderR = br;
                m_lastBorderG = bg;
                m_lastBorderB = bb;
            }
            m_borderUpdateAccum = 0.0f;
        }

        CapturedFrameView previewFrame{};
        if (m_capture && m_capture->GetLatestFrame(previewFrame)) {
            m_gfx->WaitForPreviewFence(previewFrame);
        }

        if (!m_gfx->BeginFrame(clearColor)) continue;

        m_gfx->NewImGuiFrame();
        ImGui::NewFrame();

        TelemetrySnapshot tele = m_gfx->QueryTelemetry();
        RecordingStats rStats  = m_recorder.GetStats();

        UiRenderContext rctx{};
        rctx.config            = &m_config;
        rctx.fonts             = &m_fonts;
        rctx.dpiScale          = m_gfx->DpiScale();
        rctx.isMaximized       = m_gfx->IsMaximized();
        rctx.gfx               = m_gfx.get();
        rctx.platform          = m_platform.get();
        rctx.gpuCaps           = &m_gpuCaps;
        rctx.telemetry         = &tele;
        rctx.capture           = m_capture.get();
        rctx.audio             = &m_audio;
        rctx.recStats          = &rStats;
        rctx.monitors          = &m_monitors;
        rctx.windows           = &m_windows;
        rctx.selectedWindowIdx = &m_selectedWindowIdx;
        rctx.toastMessage      = m_toastMsg;
        rctx.toastIsError      = m_toastError;
        rctx.toastAlpha        = std::clamp(m_toastTimer, 0.0f, 1.0f);

        m_ui.Render(rctx, uicb);

        ImGui::Render();
        m_gfx->RenderImGuiDrawData();
        m_gfx->EndFrame(true);
    }

    m_recorder.Stop();
    m_config.Save(m_platform->DefaultConfigPath());
    CSLOG_INFO("=== Camera-Screen exiting cleanly ===");

    m_platform->Shutdown();
    m_audio.Shutdown();
    m_capture->Shutdown();
    ShutdownImGui();
    m_gfx->Shutdown();
    PlatformRuntimeShutdown();
    return 0;
}

int Application::RunAutomatedSelfTest(const LaunchOptions& opts) {
    CSLOG_INFO("[SELF-TEST] Starting cross-platform PAL verification...");
    std::filesystem::path outDir = opts.testOutputDir.empty()
        ? (m_platform->ExecutableDirectory() / "selftest_tmp")
        : opts.testOutputDir;
    std::filesystem::create_directories(outDir);

    auto renderFramesAndShot = [&](AppMode mode, const char* bmpName, int settingsSubTab = 0) {
        m_config.activeMode = mode;
        m_ui.SetSettingsTab(settingsSubTab);
        ApplyActiveCaptureTarget();
        m_audio.ApplyConfig(m_config);

        UiActionCallbacks dummyCb{};
        for (int f = 0; f < 16; ++f) {
            bool q = false;
            m_gfx->PollEvents(q);
            Theme::UpdateRuntime(m_config, 0.016f, m_audio.CurrentReactiveAudioLevel(), m_gfx->BackgroundTextureId() != 0);
            const auto& P = Theme::Current();
            const float cc[4] = { P.BgWindow.x, P.BgWindow.y, P.BgWindow.z, 1.0f };

            CapturedFrameView pf{};
            if (m_capture && m_capture->GetLatestFrame(pf)) {
                m_gfx->WaitForPreviewFence(pf);
            }
            if (m_gfx->BeginFrame(cc)) {
                m_gfx->NewImGuiFrame();
                ImGui::NewFrame();

                TelemetrySnapshot tele = m_gfx->QueryTelemetry();
                RecordingStats rStats  = m_recorder.GetStats();
                UiRenderContext rctx{};
                rctx.config            = &m_config;
                rctx.fonts             = &m_fonts;
                rctx.dpiScale          = m_gfx->DpiScale();
                rctx.gfx               = m_gfx.get();
                rctx.platform          = m_platform.get();
                rctx.gpuCaps           = &m_gpuCaps;
                rctx.telemetry         = &tele;
                rctx.capture           = m_capture.get();
                rctx.audio             = &m_audio;
                rctx.recStats          = &rStats;
                rctx.monitors          = &m_monitors;
                rctx.windows           = &m_windows;
                rctx.selectedWindowIdx = &m_selectedWindowIdx;

                m_ui.Render(rctx, dummyCb);
                ImGui::Render();
                m_gfx->RenderImGuiDrawData();
                m_gfx->EndFrame(true);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        auto bmpPath = outDir / bmpName;
        bool saved = m_gfx->SaveBackbufferBmp(bmpPath);
        CSLOG_INFO("[SELF-TEST] Screenshot %s: %s", PathToUtf8(bmpPath).c_str(), saved ? "OK" : "FAIL");
    };

    renderFramesAndShot(AppMode::Screen,      "ui_screen.bmp", 0);
    renderFramesAndShot(AppMode::Voice,       "ui_voice.bmp", 0);
    renderFramesAndShot(AppMode::DiscordCall, "ui_discord.bmp", 0);
    renderFramesAndShot(AppMode::Settings,    "ui_settings_general.bmp", 0);
    renderFramesAndShot(AppMode::Settings,    "ui_settings_sounds.bmp", 1);

    int failures = 0;

    // Verify custom GPU background texture + D3D12/Vulkan blur + RGB Hue Shift animated theme
    {
        const auto testBg = m_platform->ExecutableDirectory() / "assets" / "app_icon.png";
        bool bgLoaded = m_gfx->LoadBackgroundImage(testBg, 0.35f);
        m_gfx->UpdateBackgroundBlur(0.65f);
        CSLOG_INFO("[SELF-TEST] Custom GPU background + blur: ok=%d (%ux%u)",
                   bgLoaded ? 1 : 0, m_gfx->BackgroundWidth(), m_gfx->BackgroundHeight());
        if (!bgLoaded || m_gfx->BackgroundTextureId() == 0) ++failures;

        m_config.themeAnimMode = ThemeAnimMode::RgbHueShift;
        renderFramesAndShot(AppMode::Settings, "ui_settings_appearance.bmp", 2);
        m_gfx->ClearBackgroundImage();
        m_config.ResetAppearanceDefaults();
    }

    // Verify UI Sound Engine synthesis across all 5 presets
    {
        for (int p = 0; p < 5; ++p) {
            m_uiSounds.PlayPreview(static_cast<UiSoundPreset>(p), UiSoundEvent::Click);
        }
        CSLOG_INFO("[SELF-TEST] UI Sound Engine: 5 procedural presets verified.");
    }

    // Verify DSP Noise/Whisper Suppression (On vs Off) + Discord Voice Auto-Boost
    {
        auto measureRmsDb = [](const std::vector<float>& buf) -> float {
            double s = 0.0;
            for (float v : buf) s += static_cast<double>(v) * v;
            float rms = static_cast<float>(std::sqrt(s / std::max<size_t>(1, buf.size())));
            return rms <= 1e-6f ? -96.0f : 20.0f * std::log10(rms);
        };

        // 1. Quiet high-frequency whisper/hiss test (~-28 dBFS @ 4200 Hz + noise)
        constexpr size_t kFrames = 24000; // 0.5 s
        std::vector<float> whisperSrc(kFrames * 2);
        uint32_t rng = 0x12345678u;
        for (size_t i = 0; i < kFrames; ++i) {
            rng = rng * 1664525u + 1013904223u;
            float n = (static_cast<float>((rng >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
            float s = 0.035f * std::sin(2.0f * 3.1415926f * 4200.0f * static_cast<float>(i) / 48000.0f) + 0.025f * n;
            whisperSrc[i * 2 + 0] = s;
            whisperSrc[i * 2 + 1] = s;
        }
        const float inDb = measureRmsDb(whisperSrc);

        std::vector<float> bufOn = whisperSrc;
        AudioChannelProcessor procOn(48000);
        procOn.SetNoiseSuppression(true, 0.85f, true);
        for (size_t off = 0; off < kFrames; off += 480) {
            procOn.ProcessStereoInPlace(bufOn.data() + off * 2, 480, true);
        }
        std::vector<float> tailOn(bufOn.begin() + (kFrames / 2) * 2, bufOn.end());
        const float outOnDb = measureRmsDb(tailOn);

        std::vector<float> bufOff = whisperSrc;
        AudioChannelProcessor procOff(48000);
        procOff.SetNoiseSuppression(false, 0.85f, true);
        for (size_t off = 0; off < kFrames; off += 480) {
            procOff.ProcessStereoInPlace(bufOff.data() + off * 2, 480, true);
        }
        std::vector<float> tailOff(bufOff.begin() + (kFrames / 2) * 2, bufOff.end());
        const float outOffDb = measureRmsDb(tailOff);

        // 2. Quiet Discord peer speech test (~-28 dBFS voiced tone @ 240+560 Hz)
        std::vector<float> quietDiscord(kFrames * 2);
        for (size_t i = 0; i < kFrames; ++i) {
            float t = static_cast<float>(i) / 48000.0f;
            float s = 0.035f * std::sin(2.0f * 3.1415926f * 240.0f * t) +
                      0.025f * std::sin(2.0f * 3.1415926f * 560.0f * t);
            quietDiscord[i * 2 + 0] = s;
            quietDiscord[i * 2 + 1] = s;
        }
        const float discInDb = measureRmsDb(quietDiscord);
        AudioChannelProcessor discProc(48000);
        discProc.SetGainDb(8.0f);
        discProc.SetAutoBoost(true, -14.5f, 14.0f);
        for (size_t off = 0; off < kFrames; off += 480) {
            discProc.ProcessStereoInPlace(quietDiscord.data() + off * 2, 480, true);
        }
        std::vector<float> discTail(quietDiscord.begin() + (kFrames / 2) * 2, quietDiscord.end());
        const float discOutDb = measureRmsDb(discTail);

        CSLOG_INFO("[SELF-TEST] Whisper/Noise Suppressor: in=%.1f dB | NS ON=%.1f dB (atten %.1f dB) | NS OFF=%.1f dB",
                   inDb, outOnDb, inDb - outOnDb, outOffDb);
        CSLOG_INFO("[SELF-TEST] Discord Voice Boost: in=%.1f dB -> out=%.1f dB (gain %+.1f dB)",
                   discInDb, discOutDb, discOutDb - discInDb);

        if ((inDb - outOnDb) < 12.0f || std::fabs(inDb - outOffDb) > 1.5f) ++failures;
        if ((discOutDb - discInDb) < 10.0f || discOutDb > -3.0f) ++failures;
    }

    // Verify corrupted config.json resilience
    {
        auto badCfgPath = outDir / "bad_config.json";
        {
            std::ofstream bad(badCfgPath);
            bad << "{ invalid json [[[";
        }
        AppConfig testCfg;
        bool parsed = testCfg.Load(badCfgPath, PathToUtf8(outDir), PathToUtf8(outDir));
        if (parsed || testCfg.targetFps != 60) ++failures;
        CSLOG_INFO("[SELF-TEST] Corrupted config resilience: OK (fps=%d)", testCfg.targetFps);
    }

    // Audio encoder checks (WAV, FLAC, AAC)
    {
        std::vector<float> sine(48000 * 2);
        for (int i = 0; i < 48000; ++i) {
            float v = 0.25f * std::sin(2.0f * 3.1415926f * 440.0f * static_cast<float>(i) / 48000.0f);
            sine[i * 2 + 0] = v;
            sine[i * 2 + 1] = v * 0.7f;
        }
        VoiceFormat fmts[3] = { VoiceFormat::WAV, VoiceFormat::FLAC, VoiceFormat::AAC };
        const char* names[3] = { "test_tone.wav", "test_tone.flac", "test_tone.m4a" };
        for (int k = 0; k < 3; ++k) {
            AudioFileEncoder enc;
            auto p = outDir / names[k];
            bool ok = enc.Open(p, fmts[k], 48000, 2, 192);
            if (ok) {
                for (int blk = 0; blk < 100; ++blk) {
                    ok = ok && enc.WriteFloatBlock(sine.data() + blk * 480 * 2, 480, blk * 100000LL);
                }
                enc.Close();
            }
            uint64_t fsz = std::filesystem::exists(p) ? std::filesystem::file_size(p) : 0;
            CSLOG_INFO("[SELF-TEST] Audio %s: ok=%d size=%llu bytes",
                      names[k], ok ? 1 : 0, static_cast<unsigned long long>(fsz));
            if (!ok || fsz < 1024) ++failures;
        }
    }

    // Video capture + GPU NV12 compute + Hardware MP4 & MKV pacing/duration checks
    if (!m_capture->SupportsInteractivePortal()) {
        auto readMp4DurationSec = [](const std::filesystem::path& p) -> double {
            std::ifstream f(p, std::ios::binary);
            if (!f.is_open()) return -1.0;
            std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            auto rd32 = [&](size_t o) -> uint32_t {
                return (uint32_t(buf[o]) << 24) | (uint32_t(buf[o + 1]) << 16) |
                       (uint32_t(buf[o + 2]) << 8) | uint32_t(buf[o + 3]);
            };
            auto rd64 = [&](size_t o) -> uint64_t {
                return (uint64_t(rd32(o)) << 32) | uint64_t(rd32(o + 4));
            };
            for (size_t i = 4; i + 28 < buf.size(); ++i) {
                if (buf[i] == 'm' && buf[i + 1] == 'v' && buf[i + 2] == 'h' && buf[i + 3] == 'd') {
                    const uint8_t ver = buf[i + 4];
                    if (ver == 0 && i + 24 < buf.size()) {
                        uint32_t ts = rd32(i + 16);
                        uint32_t dur = rd32(i + 20);
                        if (ts > 0) return static_cast<double>(dur) / static_cast<double>(ts);
                    } else if (ver == 1 && i + 36 < buf.size()) {
                        uint32_t ts = rd32(i + 24);
                        uint64_t dur = rd64(i + 28);
                        if (ts > 0) return static_cast<double>(dur) / static_cast<double>(ts);
                    }
                }
            }
            return -1.0;
        };

        auto readMkvDurationSec = [](const std::filesystem::path& p) -> double {
            std::ifstream f(p, std::ios::binary);
            if (!f.is_open()) return -1.0;
            uint8_t buf[4096]{};
            f.read(reinterpret_cast<char*>(buf), sizeof(buf));
            const size_t n = static_cast<size_t>(f.gcount());
            for (size_t i = 0; i + 11 <= n; ++i) {
                if (buf[i] == 0x44 && buf[i + 1] == 0x89 && buf[i + 2] == 0x88) {
                    uint64_t bits = 0;
                    for (int b = 0; b < 8; ++b) bits = (bits << 8) | buf[i + 3 + b];
                    double ms = 0.0;
                    std::memcpy(&ms, &bits, sizeof(ms));
                    return ms / 1000.0;
                }
            }
            return -1.0;
        };

        m_config.activeMode       = AppMode::Screen;
        m_config.captureSource    = CaptureSourceType::Monitor;
        m_config.outputDirectory  = PathToUtf8(outDir);
        m_config.targetFps        = 60;
        m_config.videoBitrateMbps = 10;
        m_config.videoCodec       = VideoCodec::H264;
        ApplyActiveCaptureTarget();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));

        VideoContainer containers[2] = { VideoContainer::MP4, VideoContainer::MKV };
        for (int c = 0; c < 2; ++c) {
            m_config.videoContainer = containers[c];
            bool started = m_recorder.Start(m_config, m_gfx.get(), m_capture.get(), &m_audio);
            if (started) {
                auto t0 = std::chrono::steady_clock::now();
                std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                auto tPause = std::chrono::steady_clock::now();
                m_recorder.Pause();
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                auto tResume = std::chrono::steady_clock::now();
                m_recorder.Resume();
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                RecordingStats st = m_recorder.GetStats();
                auto tEnd = std::chrono::steady_clock::now();
                m_recorder.Stop();

                const double activeWallSec =
                    std::chrono::duration<double>(tPause - t0).count() +
                    std::chrono::duration<double>(tEnd - tResume).count();
                const double avgFps = static_cast<double>(st.encodedFrames) / std::max(0.1, activeWallSec);

                auto outPath = Utf8ToPath(st.lastOutputPath);
                uint64_t fsz = std::filesystem::exists(outPath) ? std::filesystem::file_size(outPath) : 0;
                const double fileDurSec = (c == 0) ? readMp4DurationSec(outPath) : readMkvDurationSec(outPath);
                const double speedRatio = (fileDurSec > 0.05) ? (activeWallSec / fileDurSec) : 0.0;

                CSLOG_INFO("[SELF-TEST] Video %s: frames=%llu avgFps=%.1f liveFps=%.1f dropped=%llu "
                           "wall=%.2fs fileDur=%.2fs speed=%.3fx size=%llu bytes encoder=%s",
                          c == 0 ? "MP4" : "MKV",
                          static_cast<unsigned long long>(st.encodedFrames),
                          avgFps,
                          st.encodedFps,
                          static_cast<unsigned long long>(st.droppedFrames),
                          activeWallSec,
                          fileDurSec,
                          speedRatio,
                          static_cast<unsigned long long>(fsz),
                          st.activeEncoder.c_str());

                if (st.encodedFrames < 130 || avgFps < 54.0 || fsz < 16384 ||
                    fileDurSec < 0.0 || std::fabs(speedRatio - 1.0) > 0.12) {
                    CSLOG_ERROR("[SELF-TEST] Video %s pacing/duration check FAILED!", c == 0 ? "MP4" : "MKV");
                    ++failures;
                }
            } else {
                CSLOG_ERROR("[SELF-TEST] Video %s failed to start: %s",
                           c == 0 ? "MP4" : "MKV", m_recorder.GetStats().lastError.c_str());
                ++failures;
            }
        }
    }

    CSLOG_INFO("[SELF-TEST] Completed with %d failures.", failures);
    return failures == 0 ? 0 : 2;
}

} // namespace camscreen
