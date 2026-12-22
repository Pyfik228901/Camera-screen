#include "ui/AppUI.h"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace verdant {

namespace {

ImU32 ColU32(const ImVec4& c, float alpha = 1.0f) {
    ImVec4 v = c;
    v.w = std::clamp(v.w * alpha, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(v);
}

void FormatDuration(double sec, char* outBuf, size_t bufSize) {
    if (sec < 0.0) sec = 0.0;
    uint64_t total = static_cast<uint64_t>(sec);
    uint64_t hrs = total / 3600;
    uint64_t mins = (total % 3600) / 60;
    uint64_t secs = total % 60;
    std::snprintf(outBuf, bufSize, "%02llu:%02llu:%02llu",
                  static_cast<unsigned long long>(hrs),
                  static_cast<unsigned long long>(mins),
                  static_cast<unsigned long long>(secs));
}

void DrawStatusPill(ImDrawList* dl, ImVec2 pos, const char* text, ImVec4 dotCol, ImVec4 bgCol,
                    ImFont* font, float dpiScale, float* outWidth = nullptr) {
    ImGui::PushFont(font);
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImGui::PopFont();

    const float padX = 11.0f * dpiScale;
    const float h = 26.0f * dpiScale;
    const float dotR = 3.5f * dpiScale;
    const float w = padX * 2.0f + dotR * 2.0f + 7.0f * dpiScale + ts.x;
    const float r = h * 0.5f;

    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ColU32(bgCol), r);
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), ColU32(EmeraldPalette::Border), r, 0, 1.0f);
    dl->AddCircleFilled(ImVec2(pos.x + padX + dotR, pos.y + h * 0.5f), dotR, ColU32(dotCol), 14);
    dl->AddText(font, font->FontSize,
                ImVec2(pos.x + padX + dotR * 2.0f + 7.0f * dpiScale, pos.y + (h - ts.y) * 0.5f),
                ColU32(EmeraldPalette::TextPrimary), text);

    if (outWidth) *outWidth = w;
}

} // namespace

int AppUI::TitlebarHeightPx(float dpiScale) const {
    return static_cast<int>(std::round(46.0f * dpiScale));
}

int AppUI::TitlebarRightButtonsWidthPx(float dpiScale) const {
    return static_cast<int>(std::round(176.0f * dpiScale));
}

void AppUI::Render(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    if (!ctx.config || !ctx.fonts) return;

    const float dpi = ctx.dpiScale;
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    m_pulseClock += dt;

    if (ctx.config->activeMode != m_lastMode) {
        m_lastMode = ctx.config->activeMode;
        m_viewTransition = 0.0f;
    }
    if (m_viewTransition < 1.0f) {
        m_viewTransition = std::min(1.0f, m_viewTransition + dt * 7.5f);
    }

    HandleHotkeyCapture(*ctx.config, cb);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);

    ImGuiWindowFlags rootFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::Begin("##VerdantCapRoot", nullptr, rootFlags);
    ImGui::PopStyleVar(2);

    const float winW = vp->Size.x;
    const float winH = vp->Size.y;
    const float titleH = static_cast<float>(TitlebarHeightPx(dpi));
    const float dockH  = std::round(74.0f * dpi);
    const float sideW  = std::round(std::clamp(winW * 0.185f, 196.0f * dpi, 236.0f * dpi));
    const float bodyH  = std::max(120.0f, winH - titleH - dockH);

    RenderTitlebar(ctx, cb, winW, titleH);

    ImGui::SetCursorPos(ImVec2(0, titleH));
    RenderSidebar(ctx, cb, sideW, bodyH);

    ImGui::SetCursorPos(ImVec2(sideW, titleH));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgWindow);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(18.0f * dpi), std::round(14.0f * dpi)));
    ImGui::BeginChild("##Workspace", ImVec2(winW - sideW, bodyH), false, ImGuiWindowFlags_None);

    const float ease = 1.0f - (1.0f - m_viewTransition) * (1.0f - m_viewTransition);
    const float slideOff = (1.0f - ease) * 10.0f * dpi;
    if (slideOff > 0.25f) {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + slideOff);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(0.25f + 0.75f * ease, 0.25f, 1.0f));

    switch (ctx.config->activeMode) {
        case AppMode::Screen:      RenderScreenView(ctx, cb); break;
        case AppMode::Voice:       RenderVoiceView(ctx, cb); break;
        case AppMode::DiscordCall: RenderDiscordView(ctx, cb); break;
        case AppMode::Settings:    RenderSettingsView(ctx, cb); break;
    }

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(0, titleH + bodyH));
    RenderBottomDock(ctx, cb, winW, dockH);

    ImGui::GetForegroundDrawList()->AddRect(
        vp->Pos, ImVec2(vp->Pos.x + winW, vp->Pos.y + winH),
        ColU32(EmeraldPalette::Border), 0.0f, 0, 1.0f);

    ImGui::End();
}

void AppUI::RenderTitlebar(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height) {
    const float dpi = ctx.dpiScale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgSidebar);
    ImGui::BeginChild("##Titlebar", ImVec2(width, height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetWindowPos();

    dl->AddLine(ImVec2(p0.x, p0.y + height - 1.0f), ImVec2(p0.x + width, p0.y + height - 1.0f),
                ColU32(EmeraldPalette::Border), 1.0f);

    float curX = p0.x + 14.0f * dpi;
    const float iconSz = 24.0f * dpi;
    const float iconY = p0.y + (height - iconSz) * 0.5f;
    const uint64_t appIconTex = ctx.gfx ? ctx.gfx->AppIconTextureId() : 0;
    if (appIconTex != 0) {
        ImTextureID tid = static_cast<ImTextureID>(appIconTex);
        dl->AddImage(tid, ImVec2(curX, iconY), ImVec2(curX + iconSz, iconY + iconSz));
        curX += iconSz + 10.0f * dpi;
    }

    ImGui::PushFont(ctx.fonts->bold);
    ImVec2 titleSz = ImGui::CalcTextSize("VerdantCap");
    dl->AddText(ctx.fonts->bold, ctx.fonts->bold->FontSize,
                ImVec2(curX, p0.y + (height - titleSz.y) * 0.5f),
                ColU32(EmeraldPalette::TextPrimary), "VerdantCap");
    ImGui::PopFont();
    curX += titleSz.x + 14.0f * dpi;

    const bool isRec    = ctx.recStats && ctx.recStats->isRecording;
    const bool isPaused = ctx.recStats && ctx.recStats->isPaused;
    if (isRec) {
        const float pulse = 0.5f + 0.5f * std::sin(m_pulseClock * 5.2f);
        ImVec4 dotCol = isPaused ? EmeraldPalette::Amber : EmeraldPalette::AccentNeon;
        dotCol.w = isPaused ? 1.0f : (0.45f + 0.55f * pulse);
        float pillW = 0.0f;
        DrawStatusPill(dl, ImVec2(curX, p0.y + (height - 26.0f * dpi) * 0.5f),
                       isPaused ? "ПАУЗА" : "ИДЁТ ЗАПИСЬ",
                       dotCol, ImVec4(0.063f, 0.725f, 0.506f, 0.18f),
                       ctx.fonts->semibold, dpi, &pillW);
        curX += pillW + 10.0f * dpi;
    }

    if (ctx.telemetry) {
        char teleBuf[96];
        const float fps = isRec && ctx.recStats->encodedFps > 0.1f
            ? ctx.recStats->encodedFps
            : (ctx.capture ? ctx.capture->CaptureFps() : 0.0f);
        std::snprintf(teleBuf, sizeof(teleBuf), "GPU %.0f%%  |  %.0f FPS",
                      ctx.telemetry->gpuLoadPercent, fps);
        DrawStatusPill(dl, ImVec2(curX, p0.y + (height - 26.0f * dpi) * 0.5f),
                       teleBuf, EmeraldPalette::Accent, EmeraldPalette::BgCard,
                       ctx.fonts->mono, dpi);
    }

    const float btnSz = 32.0f * dpi;
    const float gap = 6.0f * dpi;
    const float rightStart = width - (btnSz * 4.0f + gap * 3.0f + 12.0f * dpi);
    const float btnY = (height - btnSz) * 0.5f;

    ImGui::SetCursorPos(ImVec2(rightStart, btnY));
    if (UiWidgets::IconButton("##BtnMin", VectorIcon::Minimize, btnSz,
                              EmeraldPalette::TextSecondary, EmeraldPalette::BgElevated, dpi, "Свернуть")) {
        if (cb.onMinimize) cb.onMinimize();
    }
    ImGui::SameLine(0, gap);
    if (UiWidgets::IconButton("##BtnTray", VectorIcon::TrayDown, btnSz,
                              EmeraldPalette::TextSecondary, EmeraldPalette::BgElevated, dpi, "Свернуть в трей")) {
        if (cb.onHideToTray) cb.onHideToTray();
    }
    ImGui::SameLine(0, gap);
    if (UiWidgets::IconButton("##BtnMax", VectorIcon::Maximize, btnSz,
                              EmeraldPalette::TextSecondary, EmeraldPalette::BgElevated, dpi,
                              ctx.isMaximized ? "Восстановить" : "Развернуть")) {
        if (cb.onToggleMaximize) cb.onToggleMaximize();
    }
    ImGui::SameLine(0, gap);
    if (UiWidgets::IconButton("##BtnClose", VectorIcon::Close, btnSz,
                              EmeraldPalette::TextSecondary, EmeraldPalette::Danger, dpi, "Закрыть")) {
        if (cb.onClose) cb.onClose();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void AppUI::RenderSidebar(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height) {
    const float dpi = ctx.dpiScale;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgSidebar);
    ImGui::BeginChild("##Sidebar", ImVec2(width, height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 sp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(sp.x + width - 1.0f, sp.y), ImVec2(sp.x + width - 1.0f, sp.y + height),
                ColU32(EmeraldPalette::Border), 1.0f);

    const float pad = 12.0f * dpi;
    const float btnW = width - pad * 2.0f;
    const float btnH = 44.0f * dpi;

    ImGui::SetCursorPos(ImVec2(pad, 14.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::PushFont(ctx.fonts->semibold);
    ImGui::TextUnformatted("РЕЖИМЫ");
    ImGui::PopFont();
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    auto modeTab = [&](const char* id, const char* label, VectorIcon icon, AppMode mode) {
        ImGui::SetCursorPosX(pad);
        ImGui::PushFont(ctx.fonts->semibold);
        const bool isActive = (ctx.config->activeMode == mode);
        if (UiWidgets::NavModeButton(id, label, icon, isActive, btnW, btnH, dpi)) {
            if (!locked || mode == AppMode::Settings) {
                if (ctx.config->activeMode != mode) {
                    ctx.config->activeMode = mode;
                    if (cb.onModeChanged) cb.onModeChanged();
                }
            }
        }
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    };

    modeTab("##ModeScreen",  "Экран",          VectorIcon::Monitor,    AppMode::Screen);
    modeTab("##ModeVoice",   "Голос",          VectorIcon::Mic,        AppMode::Voice);
    modeTab("##ModeDiscord", "Звонок Discord", VectorIcon::Headphones, AppMode::DiscordCall);

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::SetCursorPosX(pad);
    dl->AddLine(ImVec2(sp.x + pad, ImGui::GetCursorScreenPos().y),
                ImVec2(sp.x + width - pad, ImGui::GetCursorScreenPos().y),
                ColU32(EmeraldPalette::Border), 1.0f);
    ImGui::Dummy(ImVec2(0, 10.0f * dpi));

    modeTab("##ModeSettings", "Настройки", VectorIcon::Settings, AppMode::Settings);

    const float cardH = 128.0f * dpi;
    if (height > cardH + 260.0f * dpi) {
        ImGui::SetCursorPos(ImVec2(pad, height - cardH - pad));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * dpi, 10.0f * dpi));
        ImGui::BeginChild("##GpuTeleCard", ImVec2(btnW, cardH), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        std::string apiHeader = "ГРАФИКА " + (ctx.gfx ? ctx.gfx->GraphicsApiName() : std::string("GPU"));
        ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::AccentHover);
        ImGui::PushFont(ctx.fonts->semibold);
        ImGui::TextUnformatted(apiHeader.c_str());
        ImGui::PopFont();
        ImGui::PopStyleColor();

        const std::string gpuName = ctx.gfx ? ctx.gfx->AdapterName() : "GPU";
        ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextPrimary);
        ImGui::TextUnformatted(gpuName.c_str());
        ImGui::PopStyleColor();

        if (ctx.telemetry) {
            ImGui::Dummy(ImVec2(0, 4.0f * dpi));
            ImGui::PushFont(ctx.fonts->mono);
            ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
            ImGui::Text("GPU: %4.0f%%  CPU: %3.0f%%",
                        ctx.telemetry->gpuLoadPercent, ctx.telemetry->cpuLoadPercent);
            ImGui::Text("VRAM: %llu МБ", static_cast<unsigned long long>(ctx.telemetry->vramUsedMB));
            ImGui::PopStyleColor();
            ImGui::PopFont();

            const float barW = ImGui::GetContentRegionAvail().x;
            const float barH = 6.0f * dpi;
            ImVec2 bp = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(barW, barH));
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            cdl->AddRectFilled(bp, ImVec2(bp.x + barW, bp.y + barH), ColU32(EmeraldPalette::BgInput), barH * 0.5f);
            float fillW = barW * std::clamp(ctx.telemetry->gpuLoadPercent / 100.0f, 0.0f, 1.0f);
            if (fillW > 1.0f) {
                cdl->AddRectFilled(bp, ImVec2(bp.x + fillW, bp.y + barH),
                                   ColU32(EmeraldPalette::Accent), barH * 0.5f);
            }
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void AppUI::RenderPreviewCanvas(UiRenderContext& ctx, float width, float height, bool showRegionBox) {
    const float dpi = ctx.dpiScale;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rad = 14.0f * dpi;
    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), ColU32(EmeraldPalette::BgInput), rad);

    CapturedFrameView frame{};
    bool hasFrame = ctx.capture && ctx.capture->GetLatestFrame(frame) &&
                    frame.imguiTextureId != 0 && frame.width > 0 && frame.height > 0;

    if (hasFrame) {
        const float pad = 6.0f * dpi;
        const float availW = std::max(10.0f, width - pad * 2.0f);
        const float availH = std::max(10.0f, height - pad * 2.0f);
        const float srcAspect = static_cast<float>(frame.width) / static_cast<float>(frame.height);
        const float dstAspect = availW / availH;

        float drawW = availW;
        float drawH = availH;
        if (srcAspect > dstAspect) drawH = availW / srcAspect;
        else                       drawW = availH * srcAspect;

        ImVec2 imgMin(pos.x + (width - drawW) * 0.5f, pos.y + (height - drawH) * 0.5f);
        ImVec2 imgMax(imgMin.x + drawW, imgMin.y + drawH);

        ImTextureID tid = static_cast<ImTextureID>(frame.imguiTextureId);
        dl->AddImageRounded(tid, imgMin, imgMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f * dpi);

        if (showRegionBox && ctx.config) {
            const auto& r = ctx.config->region;
            const float rx0 = imgMin.x + (static_cast<float>(r.x) / static_cast<float>(frame.width)) * drawW;
            const float ry0 = imgMin.y + (static_cast<float>(r.y) / static_cast<float>(frame.height)) * drawH;
            const float rx1 = std::min(imgMax.x, rx0 + (static_cast<float>(r.width) / static_cast<float>(frame.width)) * drawW);
            const float ry1 = std::min(imgMax.y, ry0 + (static_cast<float>(r.height) / static_cast<float>(frame.height)) * drawH);

            ImU32 dim = IM_COL32(6, 12, 9, 130);
            dl->AddRectFilled(imgMin, ImVec2(imgMax.x, ry0), dim);
            dl->AddRectFilled(ImVec2(imgMin.x, ry1), imgMax, dim);
            dl->AddRectFilled(ImVec2(imgMin.x, ry0), ImVec2(rx0, ry1), dim);
            dl->AddRectFilled(ImVec2(rx1, ry0), ImVec2(imgMax.x, ry1), dim);
            dl->AddRect(ImVec2(rx0, ry0), ImVec2(rx1, ry1), ColU32(EmeraldPalette::AccentNeon), 0.0f, 0, 2.0f * dpi);
        }

        char badge[128];
        std::snprintf(badge, sizeof(badge), "%ux%u  |  %s",
                      frame.width, frame.height,
                      ctx.capture->ActiveBackendName().c_str());
        DrawStatusPill(dl, ImVec2(pos.x + 12.0f * dpi, pos.y + height - 36.0f * dpi),
                       badge, EmeraldPalette::Accent, ImVec4(0.039f, 0.067f, 0.051f, 0.86f),
                       ctx.fonts->mono, dpi);
    } else {
        const char* msg = (ctx.capture && ctx.capture->SupportsInteractivePortal())
            ? "Нажмите «Выбрать источник (Portal)» для захвата экрана на Wayland"
            : "Предпросмотр источника недоступен";
        ImVec2 ts = ImGui::CalcTextSize(msg);
        UiWidgets::DrawIcon(dl, VectorIcon::Monitor,
                            ImVec2(pos.x + width * 0.5f, pos.y + height * 0.5f - 18.0f * dpi),
                            34.0f * dpi, ColU32(EmeraldPalette::BorderBright), 2.0f * dpi);
        dl->AddText(ImVec2(pos.x + (width - ts.x) * 0.5f, pos.y + height * 0.5f + 12.0f * dpi),
                    ColU32(EmeraldPalette::TextSecondary), msg);
    }

    dl->AddRect(pos, ImVec2(pos.x + width, pos.y + height), ColU32(EmeraldPalette::Border), rad, 0, 1.0f);
}

void AppUI::RenderMixerStrip(const char* id, const char* title, VectorIcon icon, VectorIcon mutedIcon,
                             bool* enabled, bool showEnableCheck, float* volume, bool* muted,
                             const AudioMeterState& meter, bool showGate, float gateDb,
                             float width, float dpiScale, const std::function<void()>& onChanged) {
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * dpiScale, 9.0f * dpiScale));
    const float cardH = 102.0f * dpiScale;
    ImGui::BeginChild("##Strip", ImVec2(width, cardH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (showEnableCheck && enabled) {
        if (ImGui::Checkbox("##En", enabled)) {
            if (onChanged) onChanged();
        }
        ImGui::SameLine(0, 6.0f * dpiScale);
    }

    const float muteSz = 24.0f * dpiScale;
    const bool isMuted = (muted && *muted) || (showEnableCheck && enabled && !*enabled);
    if (UiWidgets::IconButton("##Mute", isMuted ? mutedIcon : icon, muteSz,
                              isMuted ? EmeraldPalette::Danger : EmeraldPalette::AccentHover,
                              EmeraldPalette::BgElevated, dpiScale,
                              isMuted ? "Включить канал" : "Заглушить канал")) {
        if (muted) *muted = !(*muted);
        if (onChanged) onChanged();
    }

    ImGui::SameLine(0, 8.0f * dpiScale);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(title);

    char dbBuf[24];
    if (isMuted || meter.rmsDb <= -90.0f) std::snprintf(dbBuf, sizeof(dbBuf), "-inf дБ");
    else                                  std::snprintf(dbBuf, sizeof(dbBuf), "%+.0f дБ", meter.rmsDb);
    const float dbW = ImGui::CalcTextSize(dbBuf).x;
    ImGui::SameLine(std::max(10.0f, ImGui::GetWindowContentRegionMax().x - dbW));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted(dbBuf);
    ImGui::PopStyleColor();

    const float innerW = ImGui::GetContentRegionAvail().x;
    UiWidgets::DrawVuMeter("##Vu", meter.rmsDb, meter.peakHoldDb, isMuted,
                           showGate, gateDb, innerW, 8.0f * dpiScale, dpiScale);

    ImGui::SetNextItemWidth(innerW);
    int pct = static_cast<int>(std::lround((*volume) * 100.0f));
    if (ImGui::SliderInt("##Vol", &pct, 0, 150, "%d%%")) {
        *volume = static_cast<float>(pct) / 100.0f;
        if (onChanged) onChanged();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::PopID();
}

void AppUI::RenderScreenView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;
    const bool isWaylandPortal = ctx.capture && ctx.capture->SupportsInteractivePortal() &&
                                 cfg.captureBackend == CaptureBackendPref::Primary;

    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    const float topBarH = 58.0f * dpi;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * dpi, 10.0f * dpi));
    ImGui::BeginChild("##ScreenSourceBar", ImVec2(availW, topBarH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::BeginDisabled(locked);
    int srcType = static_cast<int>(cfg.captureSource);
    const char* srcLabels[3] = { "Монитор", "Окно", "Область" };
    ImGui::BeginGroup();
    ImGui::BeginChild("##SrcPills", ImVec2(264.0f * dpi, 36.0f * dpi), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (UiWidgets::SegmentedPills("##SrcSeg", &srcType, srcLabels, 3, 34.0f * dpi, dpi)) {
        cfg.captureSource = static_cast<CaptureSourceType>(srcType);
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
    }
    ImGui::EndChild();
    ImGui::EndGroup();

    ImGui::SameLine(0, 12.0f * dpi);

    if (isWaylandPortal) {
        if (UiWidgets::CapsuleButton("##PortalPick", "Выбрать источник (Portal)", VectorIcon::Monitor,
                                     ImVec2(250.0f * dpi, 34.0f * dpi),
                                     EmeraldPalette::BgElevated, EmeraldPalette::Accent,
                                     EmeraldPalette::TextPrimary, dpi)) {
            if (cb.onPortalSelectSource) cb.onPortalSelectSource();
        }
    } else {
        const float rightControlsW = (cfg.captureSource == CaptureSourceType::Region ? 275.0f : 145.0f) * dpi;
        const float comboW = std::max(140.0f * dpi, ImGui::GetContentRegionAvail().x - rightControlsW);
        ImGui::SetNextItemWidth(comboW);

        if (cfg.captureSource == CaptureSourceType::Monitor || cfg.captureSource == CaptureSourceType::Region) {
            std::string previewLabel = "Нет мониторов";
            if (ctx.monitors && !ctx.monitors->empty()) {
                int idx = std::clamp(cfg.monitorIndex, 0, static_cast<int>(ctx.monitors->size()) - 1);
                previewLabel = (*ctx.monitors)[idx].displayName;
            }
            if (ImGui::BeginCombo("##MonCombo", previewLabel.c_str())) {
                if (ctx.monitors) {
                    for (int i = 0; i < static_cast<int>(ctx.monitors->size()); ++i) {
                        bool sel = (cfg.monitorIndex == i);
                        if (ImGui::Selectable((*ctx.monitors)[i].displayName.c_str(), sel)) {
                            cfg.monitorIndex = i;
                            if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
                        }
                        if (sel) ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            std::string previewLabel = "Выберите окно...";
            if (ctx.windows && !ctx.windows->empty() && ctx.selectedWindowIdx) {
                int idx = std::clamp(*ctx.selectedWindowIdx, 0, static_cast<int>(ctx.windows->size()) - 1);
                previewLabel = (*ctx.windows)[idx].label;
            }
            if (ImGui::BeginCombo("##WinCombo", previewLabel.c_str())) {
                if (ctx.windows) {
                    for (int i = 0; i < static_cast<int>(ctx.windows->size()); ++i) {
                        bool sel = (ctx.selectedWindowIdx && *ctx.selectedWindowIdx == i);
                        if (ImGui::Selectable((*ctx.windows)[i].label.c_str(), sel)) {
                            if (ctx.selectedWindowIdx) *ctx.selectedWindowIdx = i;
                            if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
                        }
                        if (sel) ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        }

        ImGui::SameLine(0, 8.0f * dpi);
        if (UiWidgets::IconButton("##RefTargets", VectorIcon::Refresh, 32.0f * dpi,
                                  EmeraldPalette::TextSecondary, EmeraldPalette::BgElevated, dpi, "Обновить список")) {
            if (cb.onRefreshCaptureTargets) cb.onRefreshCaptureTargets();
        }
    }

    if (cfg.captureSource == CaptureSourceType::Region) {
        ImGui::SameLine(0, 8.0f * dpi);
        if (UiWidgets::CapsuleButton("##PickRegion", "Выделить", VectorIcon::Region,
                                     ImVec2(122.0f * dpi, 32.0f * dpi),
                                     EmeraldPalette::BgElevated, EmeraldPalette::Accent,
                                     EmeraldPalette::TextPrimary, dpi)) {
            if (cb.onSelectScreenRegion) cb.onSelectScreenRegion();
        }
    }
    ImGui::EndDisabled();

    ImGui::SameLine(0, 12.0f * dpi);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Курсор");
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6.0f * dpi);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f * dpi);
    if (UiWidgets::CapsuleToggle("##CursorTgl", &cfg.captureCursor, dpi)) {
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0, 2.0f * dpi));

    const float itemSp = ImGui::GetStyle().ItemSpacing.y;
    const float mixerH = 102.0f * dpi;
    const float previewH = std::max(150.0f * dpi, availH - topBarH - mixerH - (6.0f * dpi + itemSp * 4.0f));
    RenderPreviewCanvas(ctx, availW, previewH, cfg.captureSource == CaptureSourceType::Region);

    ImGui::Dummy(ImVec2(0, 2.0f * dpi));

    const float gap = 10.0f * dpi;
    const float stripW = (availW - gap * 2.0f) / 3.0f;
    AudioMeterState sysM = ctx.audio ? ctx.audio->GetSystemMeter() : AudioMeterState{};
    AudioMeterState micM = ctx.audio ? ctx.audio->GetMicMeter() : AudioMeterState{};
    AudioMeterState disM = ctx.audio ? ctx.audio->GetDiscordMeter() : AudioMeterState{};

    RenderMixerStrip("Sys", "Системный звук", VectorIcon::Speaker, VectorIcon::SpeakerMuted,
                     &cfg.recordSystemAudio, true, &cfg.systemVolume, &cfg.systemMuted,
                     sysM, false, -60.0f, stripW, dpi, cb.onAudioConfigChanged);
    ImGui::SameLine(0, gap);
    RenderMixerStrip("Mic", "Микрофон", VectorIcon::Mic, VectorIcon::MicMuted,
                     &cfg.recordMicAudio, true, &cfg.micVolume, &cfg.micMuted,
                     micM, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb, stripW, dpi, cb.onAudioConfigChanged);
    ImGui::SameLine(0, gap);
    RenderMixerStrip("Disc", "Звук Discord", VectorIcon::Headphones, VectorIcon::SpeakerMuted,
                     &cfg.recordDiscordAudio, true, &cfg.discordVolume, &cfg.discordMuted,
                     disM, false, -60.0f, stripW, dpi, cb.onAudioConfigChanged);
}

void AppUI::RenderVoiceView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    AudioMeterState micM = ctx.audio ? ctx.audio->GetMicMeter() : AudioMeterState{};
    std::array<float, AudioChannelProcessor::kWaveformBins> wave{};
    if (ctx.audio) ctx.audio->CopyMicWaveform(wave);

    const float itemSp = ImGui::GetStyle().ItemSpacing.y;
    const float controlsH = 264.0f * dpi;
    const float waveCardH = std::max(170.0f * dpi, availH - controlsH - (12.0f * dpi + itemSp * 2.0f));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##VoiceWaveCard", ImVec2(availW, waveCardH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Монитор сигнала микрофона");
    ImGui::PopFont();

    ImGui::SameLine();
    char dbText[64];
    std::snprintf(dbText, sizeof(dbText), "RMS %.1f дБ  |  Пик %.1f дБ",
                  std::max(-96.0f, micM.rmsDb), std::max(-96.0f, micM.peakHoldDb));
    ImGui::PushFont(ctx.fonts->mono);
    float rightW = ImGui::CalcTextSize(dbText).x;
    ImGui::SetCursorPosX(std::max(220.0f * dpi, ImGui::GetWindowContentRegionMax().x - rightW));
    ImGui::PushStyleColor(ImGuiCol_Text, micM.clipping ? EmeraldPalette::Danger : EmeraldPalette::AccentHover);
    ImGui::TextUnformatted(dbText);
    ImGui::PopStyleColor();
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    const float plotW = ImGui::GetContentRegionAvail().x;
    const float plotH = std::max(90.0f * dpi, ImGui::GetContentRegionAvail().y - 26.0f * dpi);
    UiWidgets::DrawWaveform("##MicWave", wave.data(), wave.size(),
                            EmeraldPalette::Accent, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb,
                            ImVec2(plotW, plotH), dpi,
                            cfg.noiseGateEnabled
                                ? (micM.gateOpen ? "ШУМОПОДАВИТЕЛЬ: СИГНАЛ ПРОХОДИТ" : "ШУМОПОДАВИТЕЛЬ: ПОРОГ ЗАКРЫТ")
                                : "ПРЯМОЙ СИГНАЛ (48 кГц СТЕРЕО)");

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    UiWidgets::DrawVuMeter("##VoiceVu", micM.rmsDb, micM.peakHoldDb, cfg.micMuted,
                           cfg.noiseGateEnabled, cfg.noiseGateThresholdDb,
                           plotW, 10.0f * dpi, dpi);

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    const float gap = 12.0f * dpi;
    const float colW = (availW - gap) * 0.5f;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##VoiceInputCard", ImVec2(colW, controlsH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Источник и формат записи");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Микрофон");
    ImGui::PopStyleColor();

    auto mics = ctx.audio ? ctx.audio->GetMicDevices() : std::vector<AudioDeviceInfo>{};
    std::string activeMicLabel = "По умолчанию (система)";
    for (const auto& m : mics) {
        if (!cfg.micDeviceId.empty() && m.id == cfg.micDeviceId) {
            activeMicLabel = m.name;
            break;
        }
    }

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::BeginCombo("##VoiceMicSel", activeMicLabel.c_str())) {
        if (ImGui::Selectable("По умолчанию (система)", cfg.micDeviceId.empty())) {
            cfg.micDeviceId.clear();
            if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
        }
        for (const auto& m : mics) {
            bool sel = (cfg.micDeviceId == m.id);
            std::string lbl = m.isDefault ? (m.name + " (По умолчанию)") : m.name;
            if (ImGui::Selectable(lbl.c_str(), sel)) {
                cfg.micDeviceId = m.id;
                if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
            }
        }
        ImGui::EndCombo();
    }

    ImGui::Dummy(ImVec2(0, 10.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Формат сохранения");
    ImGui::PopStyleColor();

    ImGui::BeginDisabled(locked);
    const bool isLinux = ctx.platform && ctx.platform->IsLinux();
    int fmtIdx = static_cast<int>(cfg.voiceFormat);
    if (isLinux) {
        const char* fmtLabels[4] = { "WAV", "FLAC", "AAC", "OGG" };
        if (UiWidgets::SegmentedPills("##VoiceFmtSeg", &fmtIdx, fmtLabels, 4, 36.0f * dpi, dpi)) {
            cfg.voiceFormat = static_cast<VoiceFormat>(fmtIdx);
        }
    } else {
        fmtIdx = std::clamp(fmtIdx, 0, 2);
        const char* fmtLabels[3] = { "WAV (PCM)", "FLAC (Без потерь)", "AAC (.m4a)" };
        if (UiWidgets::SegmentedPills("##VoiceFmtSeg", &fmtIdx, fmtLabels, 3, 36.0f * dpi, dpi)) {
            cfg.voiceFormat = static_cast<VoiceFormat>(fmtIdx);
        }
    }

    if (cfg.voiceFormat == VoiceFormat::AAC || cfg.voiceFormat == VoiceFormat::OGG) {
        ImGui::Dummy(ImVec2(0, 6.0f * dpi));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::SliderInt("##AudioKbps", &cfg.audioBitrateKbps, 96, isLinux ? 320 : 192, "Битрейт аудио: %d кбит/с");
    }
    ImGui::EndDisabled();

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0, gap);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##VoiceDspCard", ImVec2(colW, controlsH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Обработка в реальном времени");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::Text("Усиление (Gain): %+.1f дБ", cfg.micGainDb);
    ImGui::PopStyleColor();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderFloat("##MicGain", &cfg.micGainDb, -24.0f, 24.0f, "")) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Порог шума (Noise Gate): %.0f дБ", cfg.noiseGateThresholdDb);
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##GateTgl", &cfg.noiseGateEnabled, dpi)) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::BeginDisabled(!cfg.noiseGateEnabled);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderFloat("##GateThresh", &cfg.noiseGateThresholdDb, -60.0f, -10.0f, "")) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Отключить микрофон (Mute)");
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##VoiceMuteTgl", &cfg.micMuted, dpi)) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void AppUI::RenderDiscordView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    const float topCardH = 116.0f * dpi;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 12.0f * dpi));
    ImGui::BeginChild("##DiscordTopCard", ImVec2(availW, topCardH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ProcessLoopbackState dState = ctx.audio ? ctx.audio->DiscordState() : ProcessLoopbackState::Idle;
    std::string dStatus = ctx.audio ? ctx.audio->DiscordStatusText() : "Ожидание Discord...";
    ImVec4 stDot = EmeraldPalette::TextSecondary;
    if (dState == ProcessLoopbackState::ActiveProcessLoopback)      stDot = EmeraldPalette::AccentNeon;
    else if (dState == ProcessLoopbackState::OsUnsupportedFallback) stDot = EmeraldPalette::Amber;
    else if (dState == ProcessLoopbackState::Error)                 stDot = EmeraldPalette::Danger;

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Захват звонка Discord");
    ImGui::PopFont();

    ImGui::SameLine(0, 14.0f * dpi);
    ImVec2 pillPos = ImGui::GetCursorScreenPos();
    pillPos.y -= 3.0f * dpi;
    DrawStatusPill(ImGui::GetWindowDrawList(), pillPos, dStatus.c_str(), stDot,
                   EmeraldPalette::BgInput, ctx.fonts->semibold, dpi);

    ImGui::SameLine();
    const float vidBlockW = 248.0f * dpi;
    ImGui::SetCursorPosX(std::max(420.0f * dpi, ImGui::GetWindowContentRegionMax().x - vidBlockW));
    ImGui::BeginDisabled(locked);
    ImGui::TextUnformatted("Видео окна Discord");
    ImGui::SameLine(0, 10.0f * dpi);
    if (UiWidgets::CapsuleToggle("##DiscVidTgl", &cfg.discordCaptureVideo, dpi)) {
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 10.0f * dpi));

    ImGui::BeginDisabled(locked);
    int trackMode = cfg.discordMultitrack ? 1 : 0;
    const char* trackLabels[2] = {
        "Сведение в одну дорожку (Discord + Микрофон)",
        "Мультитрек (раздельные дорожки: Discord и Микрофон)"
    };
    if (UiWidgets::SegmentedPills("##DiscTrackSeg", &trackMode, trackLabels, 2, 36.0f * dpi, dpi)) {
        cfg.discordMultitrack = (trackMode == 1);
    }
    ImGui::EndDisabled();

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    const float itemSp = ImGui::GetStyle().ItemSpacing.y;
    const float mixerH = 102.0f * dpi;
    const float midH = std::max(150.0f * dpi, availH - topCardH - mixerH - (16.0f * dpi + itemSp * 4.0f));

    if (cfg.discordCaptureVideo) {
        RenderPreviewCanvas(ctx, availW, midH, false);
    } else {
        std::array<float, AudioChannelProcessor::kWaveformBins> discWave{}, micWave{};
        if (ctx.audio) {
            ctx.audio->CopyDiscordWaveform(discWave);
            ctx.audio->CopyMicWaveform(micWave);
        }

        const bool isLinux = ctx.platform && ctx.platform->IsLinux();
        const float waveGap = 8.0f * dpi;
        const float halfH = std::max(64.0f * dpi, (midH - waveGap - itemSp) * 0.5f);
        UiWidgets::DrawWaveform("##DiscCallWave", discWave.data(), discWave.size(),
                                EmeraldPalette::AccentNeon, false, -60.0f,
                                ImVec2(availW, halfH), dpi,
                                isLinux ? "ДОРОЖКА 1 — СОБЕСЕДНИКИ DISCORD (PIPEWIRE GRAPH)"
                                        : "ДОРОЖКА 1 — СОБЕСЕДНИКИ DISCORD (PROCESS LOOPBACK)");
        ImGui::Dummy(ImVec2(0, 2.0f * dpi));
        UiWidgets::DrawWaveform("##DiscMicWave", micWave.data(), micWave.size(),
                                EmeraldPalette::Accent, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb,
                                ImVec2(availW, halfH), dpi, "ДОРОЖКА 2 — ВАШ МИКРОФОН");
    }

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    const float gap = 12.0f * dpi;
    const float stripW = (availW - gap) * 0.5f;
    AudioMeterState disM = ctx.audio ? ctx.audio->GetDiscordMeter() : AudioMeterState{};
    AudioMeterState micM = ctx.audio ? ctx.audio->GetMicMeter() : AudioMeterState{};

    RenderMixerStrip("CallDisc", "Собеседники (Discord)", VectorIcon::Headphones, VectorIcon::SpeakerMuted,
                     nullptr, false, &cfg.discordVolume, &cfg.discordMuted,
                     disM, false, -60.0f, stripW, dpi, cb.onAudioConfigChanged);
    ImGui::SameLine(0, gap);
    RenderMixerStrip("CallMic", "Ваш микрофон", VectorIcon::Mic, VectorIcon::MicMuted,
                     nullptr, false, &cfg.micVolume, &cfg.micMuted,
                     micM, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb, stripW, dpi, cb.onAudioConfigChanged);
}

void AppUI::RenderSettingsView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked  = ctx.recStats && ctx.recStats->isRecording;
    const bool isLinux = ctx.platform && ctx.platform->IsLinux();
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;
    const float gap = 14.0f * dpi;
    const float colW = (availW - gap) * 0.5f;
    const float cardH = std::max(460.0f * dpi, availH - 2.0f * dpi);

    ImGui::BeginDisabled(locked);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##SetVideoCard", ImVec2(colW, cardH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Видео и аппаратное ускорение");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Видеокодек (GPU)");
    ImGui::PopStyleColor();
    int codecIdx = static_cast<int>(cfg.videoCodec);
    const char* codecs[2] = { "H.264 (AVC)", "HEVC (H.265)" };
    if (UiWidgets::SegmentedPills("##SetCodec", &codecIdx, codecs, 2, 34.0f * dpi, dpi)) {
        cfg.videoCodec = static_cast<VideoCodec>(codecIdx);
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Контейнер");
    ImGui::PopStyleColor();
    int contIdx = static_cast<int>(cfg.videoContainer);
    const char* conts[2] = { ".MP4", ".MKV (Matroska)" };
    if (UiWidgets::SegmentedPills("##SetCont", &contIdx, conts, 2, 34.0f * dpi, dpi)) {
        cfg.videoContainer = static_cast<VideoContainer>(contIdx);
    }

    if (isLinux) {
        ImGui::Dummy(ImVec2(0, 8.0f * dpi));
        ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
        ImGui::TextUnformatted("Аппаратный энкодер (Linux GPU)");
        ImGui::PopStyleColor();
        int hwIdx = static_cast<int>(cfg.hwEncoderPref);
        const char* hwLabels[5] = { "Автоопределение", "VA-API (AMD/Intel)", "NVENC (NVIDIA)", "Vulkan Video", "CPU (x264/x265)" };
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::Combo("##SetHwPref", &hwIdx, hwLabels, 5)) {
            cfg.hwEncoderPref = static_cast<HwEncoderPref>(hwIdx);
        }
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Разрешение вывода");
    ImGui::PopStyleColor();
    int resIdx = static_cast<int>(cfg.resolutionPreset);
    const char* resLabels[4] = { "Исходное", "1920×1080 (Full HD)", "2560×1440 (2K)", "1280×720 (HD)" };
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::Combo("##SetRes", &resIdx, resLabels, 4)) {
        cfg.resolutionPreset = static_cast<ResolutionPreset>(resIdx);
    }

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Частота кадров (FPS)");
    ImGui::PopStyleColor();
    int fpsIdx = (cfg.targetFps <= 30) ? 0 : (cfg.targetFps <= 60 ? 1 : 2);
    const char* fpsLabels[3] = { "30 FPS", "60 FPS", "120 FPS" };
    if (UiWidgets::SegmentedPills("##SetFps", &fpsIdx, fpsLabels, 3, 32.0f * dpi, dpi)) {
        cfg.targetFps = (fpsIdx == 0) ? 30 : (fpsIdx == 1 ? 60 : 120);
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::SliderInt("##SetBitrate", &cfg.videoBitrateMbps, 2, 50, "Битрейт видео: %d Мбит/с");

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Способ захвата экрана");
    ImGui::PopStyleColor();
    int capBack = static_cast<int>(cfg.captureBackend);
    const char* backWin[2]   = { "Windows Graphics Capture", "DXGI Desktop Duplication" };
    const char* backLinux[2] = { "Wayland Portal + PipeWire", "X11 MIT-SHM / XComposite" };
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::Combo("##SetCapBack", &capBack, isLinux ? backLinux : backWin, 2)) {
        cfg.captureBackend = static_cast<CaptureBackendPref>(capBack);
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
    }

    if (ctx.gpuCaps) {
        ImGui::Dummy(ImVec2(0, 6.0f * dpi));
        ImGui::PushFont(ctx.fonts->mono);
        ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::AccentHover);
        ImGui::TextWrapped("Кодировщик: %s | %s",
                           ctx.gpuCaps->h264EncoderName.c_str(),
                           ctx.gpuCaps->apiSummary.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0, gap);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##SetSysCard", ImVec2(colW, cardH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Сохранение и горячие клавиши");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Папка для видеозаписей");
    ImGui::PopStyleColor();

    char pathBuf[512]{};
    std::snprintf(pathBuf, sizeof(pathBuf), "%s", cfg.outputDirectory.c_str());
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 102.0f * dpi);
    if (ImGui::InputText("##OutPath", pathBuf, sizeof(pathBuf))) {
        cfg.outputDirectory = pathBuf;
    }
    ImGui::SameLine(0, 8.0f * dpi);
    if (ImGui::Button("Выбрать", ImVec2(94.0f * dpi, 0))) {
        if (cb.onBrowseOutputFolder) cb.onBrowseOutputFolder();
    }

    ImGui::Dummy(ImVec2(0, 12.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
    ImGui::TextUnformatted("Глобальные горячие клавиши (нажмите для изменения)");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    auto hotkeyRow = [&](const char* label, const HotkeyBinding& hk, int slot) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 150.0f * dpi);
        std::string btnTxt = (m_rebindingHotkeySlot == slot)
            ? "Нажмите клавишу..."
            : (ctx.platform ? ctx.platform->FormatHotkey(hk) : "F9");
        ImGui::PushID(slot);
        ImGui::PushFont(ctx.fonts->mono);
        if (ImGui::Button(btnTxt.c_str(), ImVec2(150.0f * dpi, 30.0f * dpi))) {
            m_rebindingHotkeySlot = (m_rebindingHotkeySlot == slot) ? -1 : slot;
        }
        ImGui::PopFont();
        ImGui::PopID();
    };

    hotkeyRow("Начать / Остановить запись", cfg.hotkeyRecord, 0);
    hotkeyRow("Пауза / Продолжить",         cfg.hotkeyPause,  1);
    hotkeyRow("Микрофон (Вкл / Выкл)",      cfg.hotkeyMute,   2);

    ImGui::Dummy(ImVec2(0, 14.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Сворачивать в трей при закрытии окна");
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    UiWidgets::CapsuleToggle("##TrayCloseTgl", &cfg.minimizeToTrayOnClose, dpi);

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(isLinux ? "Резервный Loopback при отсутствии PipeWire"
                                   : "Резервный Loopback для Discord (Win10 < 20348)");
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##DiscFallbackTgl", &cfg.discordAllowFallback, dpi)) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    if (ctx.platform) {
        ImGui::Dummy(ImVec2(0, 10.0f * dpi));
        ImGui::PushFont(ctx.fonts->mono);
        ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
        ImGui::Text("Платформа: %s", ctx.platform->PlatformDisplayName().c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::EndDisabled();
}

void AppUI::RenderBottomDock(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height) {
    const float dpi = ctx.dpiScale;
    const bool isRec    = ctx.recStats && ctx.recStats->isRecording;
    const bool isPaused = ctx.recStats && ctx.recStats->isPaused;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, EmeraldPalette::BgSidebar);
    ImGui::BeginChild("##BottomDock", ImVec2(width, height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 dp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(dp.x, dp.y), ImVec2(dp.x + width, dp.y), ColU32(EmeraldPalette::Border), 1.0f);

    const float padX = 18.0f * dpi;
    const float btnH = 44.0f * dpi;
    const float btnY = (height - btnH) * 0.5f;

    const float pulse = isRec && !isPaused ? (0.5f + 0.5f * std::sin(m_pulseClock * 5.2f)) : 0.0f;
    ImGui::SetCursorPos(ImVec2(padX, btnY));
    ImGui::PushFont(ctx.fonts->bold);
    if (UiWidgets::CapsuleButton("##RecMainBtn",
                                 isRec ? "Остановить" : "Начать запись",
                                 isRec ? VectorIcon::StopSquare : VectorIcon::RecordDot,
                                 ImVec2(178.0f * dpi, btnH),
                                 isRec ? EmeraldPalette::Danger : EmeraldPalette::Accent,
                                 isRec ? EmeraldPalette::DangerHover : EmeraldPalette::AccentHover,
                                 isRec ? EmeraldPalette::TextPrimary : EmeraldPalette::TextDark,
                                 dpi, pulse)) {
        if (cb.onStartStopRecord) cb.onStartStopRecord();
    }
    ImGui::PopFont();

    ImGui::SameLine(0, 10.0f * dpi);
    ImGui::BeginDisabled(!isRec);
    ImGui::PushFont(ctx.fonts->semibold);
    if (UiWidgets::CapsuleButton("##PauseBtn",
                                 isPaused ? "Продолжить" : "Пауза",
                                 isPaused ? VectorIcon::PlayTriangle : VectorIcon::PauseBars,
                                 ImVec2(138.0f * dpi, btnH),
                                 isPaused ? EmeraldPalette::Amber : EmeraldPalette::BgElevated,
                                 isPaused ? EmeraldPalette::Amber : EmeraldPalette::BorderBright,
                                 isPaused ? EmeraldPalette::TextDark : EmeraldPalette::TextPrimary,
                                 dpi)) {
        if (cb.onTogglePause) cb.onTogglePause();
    }
    ImGui::PopFont();
    ImGui::EndDisabled();

    char timerBuf[32];
    FormatDuration(ctx.recStats ? ctx.recStats->elapsedSec : 0.0, timerBuf, sizeof(timerBuf));

    ImGui::SameLine(0, 22.0f * dpi);
    ImGui::PushFont(ctx.fonts->monoBig);
    ImVec2 timerSz = ImGui::CalcTextSize(timerBuf);
    ImGui::SetCursorPosY((height - timerSz.y) * 0.5f);
    ImGui::PushStyleColor(ImGuiCol_Text, isRec ? EmeraldPalette::AccentNeon : EmeraldPalette::TextPrimary);
    ImGui::TextUnformatted(timerBuf);
    ImGui::PopStyleColor();
    ImGui::PopFont();

    if (isRec && ctx.recStats) {
        ImGui::SameLine(0, 16.0f * dpi);
        char statsBuf[96];
        if (ctx.recStats->encodedFps > 0.1f) {
            std::snprintf(statsBuf, sizeof(statsBuf), "%.1f FPS  |  %.1f Мбит/с",
                          ctx.recStats->encodedFps, ctx.recStats->bitrateMbps);
        } else {
            std::snprintf(statsBuf, sizeof(statsBuf), "%.2f Мбит/с  |  %.1f МБ",
                          ctx.recStats->bitrateMbps,
                          static_cast<double>(ctx.recStats->bytesWritten) / (1024.0 * 1024.0));
        }
        ImGui::PushFont(ctx.fonts->mono);
        ImVec2 stSz = ImGui::CalcTextSize(statsBuf);
        ImGui::SetCursorPosY((height - stSz.y) * 0.5f);
        ImGui::PushStyleColor(ImGuiCol_Text, EmeraldPalette::TextSecondary);
        ImGui::TextUnformatted(statsBuf);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    } else if (ctx.toastAlpha > 0.02f && !ctx.toastMessage.empty()) {
        ImGui::SameLine(0, 16.0f * dpi);
        ImVec2 tSz = ImGui::CalcTextSize(ctx.toastMessage.c_str());
        ImGui::SetCursorPosY((height - tSz.y) * 0.5f);
        ImVec4 tc = ctx.toastIsError ? EmeraldPalette::Danger : EmeraldPalette::AccentHover;
        tc.w = ctx.toastAlpha;
        ImGui::PushStyleColor(ImGuiCol_Text, tc);
        ImGui::TextUnformatted(ctx.toastMessage.c_str());
        ImGui::PopStyleColor();
    }

    const float folderBtnW = 166.0f * dpi;
    ImGui::SetCursorPos(ImVec2(width - folderBtnW - padX, btnY));
    ImGui::PushFont(ctx.fonts->semibold);
    if (UiWidgets::CapsuleButton("##OpenDirBtn", "Папка записей", VectorIcon::Folder,
                                 ImVec2(folderBtnW, btnH),
                                 EmeraldPalette::BgElevated, EmeraldPalette::BorderBright,
                                 EmeraldPalette::TextPrimary, dpi)) {
        if (cb.onOpenOutputFolder) cb.onOpenOutputFolder();
    }
    ImGui::PopFont();

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void AppUI::HandleHotkeyCapture(AppConfig& cfg, const UiActionCallbacks& cb) {
    if (m_rebindingHotkeySlot < 0) return;

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        m_rebindingHotkeySlot = -1;
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    uint32_t mods = kModNone;
    if (io.KeyCtrl)  mods |= kModCtrl;
    if (io.KeyAlt)   mods |= kModAlt;
    if (io.KeyShift) mods |= kModShift;

    auto commit = [&](uint32_t key) {
        HotkeyBinding hk{ mods, key };
        if (m_rebindingHotkeySlot == 0)      cfg.hotkeyRecord = hk;
        else if (m_rebindingHotkeySlot == 1) cfg.hotkeyPause  = hk;
        else if (m_rebindingHotkeySlot == 2) cfg.hotkeyMute   = hk;
        m_rebindingHotkeySlot = -1;
        if (cb.onHotkeysChanged) cb.onHotkeysChanged();
    };

    for (int f = 0; f < 12; ++f) {
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_F1 + f), false)) {
            commit(kKeyF1 + static_cast<uint32_t>(f));
            return;
        }
    }
    if (mods != kModNone) {
        for (int a = 0; a < 26; ++a) {
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_A + a), false)) {
                commit(static_cast<uint32_t>('A' + a));
                return;
            }
        }
    }
}

} // namespace verdant
