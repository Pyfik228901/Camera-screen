#include "ui/AppUI.h"
#include "audio/ui_sounds.h"

#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace camscreen {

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

bool ContainsCaseInsensitive(const std::string& hay, const char* needle) {
    if (!needle || needle[0] == '\0') return true;
    std::string n(needle);
    auto it = std::search(hay.begin(), hay.end(), n.begin(), n.end(),
                          [](char a, char b) {
                              return std::tolower(static_cast<unsigned char>(a)) ==
                                     std::tolower(static_cast<unsigned char>(b));
                          });
    return it != hay.end();
}

void DrawStatusPill(ImDrawList* dl, ImVec2 pos, const char* text, ImVec4 dotCol, ImVec4 bgCol,
                    ImFont* font, float dpiScale, float* outWidth = nullptr) {
    const auto& P = Theme::Current();
    ImGui::PushFont(font);
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImGui::PopFont();

    const float padX = 11.0f * dpiScale;
    const float h = 26.0f * dpiScale;
    const float dotR = 3.5f * dpiScale;
    const float w = padX * 2.0f + dotR * 2.0f + 7.0f * dpiScale + ts.x;
    const float r = h * 0.5f;

    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ColU32(bgCol), r);
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), ColU32(P.CardBorder), r, 0, 1.0f);
    dl->AddCircleFilled(ImVec2(pos.x + padX + dotR, pos.y + h * 0.5f), dotR, ColU32(dotCol), 14);
    dl->AddText(font, font->FontSize,
                ImVec2(pos.x + padX + dotR * 2.0f + 7.0f * dpiScale, pos.y + (h - ts.y) * 0.5f),
                ColU32(P.TextPrimary), text);

    if (outWidth) *outWidth = w;
}

void PlayClick(const UiActionCallbacks& cb, UiSoundEvent ev = UiSoundEvent::Click) {
    if (cb.onPlayUiSound) cb.onPlayUiSound(ev);
}

} // namespace

int AppUI::TitlebarHeightPx(float dpiScale) const {
    return static_cast<int>(std::round(46.0f * dpiScale));
}

int AppUI::TitlebarRightButtonsWidthPx(float dpiScale) const {
    return static_cast<int>(std::round(176.0f * dpiScale));
}

void AppUI::RenderCustomBackground(UiRenderContext& ctx, ImVec2 vpPos, ImVec2 vpSize) {
    if (!ctx.gfx || !ctx.config) return;
    const uint64_t bgTex = ctx.gfx->BackgroundTextureId();
    const uint32_t bgW   = ctx.gfx->BackgroundWidth();
    const uint32_t bgH   = ctx.gfx->BackgroundHeight();
    if (bgTex == 0 || bgW == 0 || bgH == 0 || vpSize.x <= 1.0f || vpSize.y <= 1.0f) return;

    ImDrawList* bgDl = ImGui::GetBackgroundDrawList();
    ImVec2 p0 = vpPos;
    ImVec2 p1(vpPos.x + vpSize.x, vpPos.y + vpSize.y);
    ImVec2 uv0(0.0f, 0.0f);
    ImVec2 uv1(1.0f, 1.0f);

    const float imgAspect = static_cast<float>(bgW) / static_cast<float>(bgH);
    const float winAspect = vpSize.x / vpSize.y;

    switch (ctx.config->bgScaleMode) {
        case BgScaleMode::Cover: {
            if (imgAspect > winAspect) {
                const float visibleW = winAspect / imgAspect;
                const float margin = (1.0f - visibleW) * 0.5f;
                uv0.x = margin;
                uv1.x = 1.0f - margin;
            } else {
                const float visibleH = imgAspect / winAspect;
                const float margin = (1.0f - visibleH) * 0.5f;
                uv0.y = margin;
                uv1.y = 1.0f - margin;
            }
            break;
        }
        case BgScaleMode::Contain: {
            float drawW = vpSize.x;
            float drawH = vpSize.y;
            if (imgAspect > winAspect) drawH = vpSize.x / imgAspect;
            else                       drawW = vpSize.y * imgAspect;
            p0.x = vpPos.x + (vpSize.x - drawW) * 0.5f;
            p0.y = vpPos.y + (vpSize.y - drawH) * 0.5f;
            p1.x = p0.x + drawW;
            p1.y = p0.y + drawH;
            break;
        }
        case BgScaleMode::Stretch:
            break;
    }

    bgDl->AddImage(static_cast<ImTextureID>(bgTex), p0, p1, uv0, uv1, IM_COL32_WHITE);

    const float dim = std::clamp(ctx.config->bgDimming, 0.0f, 0.90f);
    if (dim > 0.005f) {
        const auto& P = Theme::Current();
        bgDl->AddRectFilled(vpPos, ImVec2(vpPos.x + vpSize.x, vpPos.y + vpSize.y),
                            ColU32(ImVec4(P.BgWindow.x, P.BgWindow.y, P.BgWindow.z, 1.0f), dim));
    }
}

void AppUI::Render(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    if (!ctx.config || !ctx.fonts) return;

    const auto& P = Theme::Current();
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
    RenderCustomBackground(ctx, vp->Pos, vp->Size);

    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);

    ImGuiWindowFlags rootFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::Begin("##Camera-ScreenRoot", nullptr, rootFlags);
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
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.hasCustomBg ? ImVec4(0, 0, 0, 0) : P.BgWindow);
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
        ColU32(P.CardBorder), 0.0f, 0, 1.0f);

    ImGui::End();
}

void AppUI::RenderTitlebar(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgSidebar);
    ImGui::BeginChild("##Titlebar", ImVec2(width, height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetWindowPos();

    // Accent / animated gradient strip along top edge of titlebar
    if (P.animTitlebar) {
        Theme::DrawGradientBar(dl, p0, ImVec2(p0.x + width, p0.y + std::max(2.0f, 2.5f * dpi)),
                               P.TitlebarLeft, P.TitlebarRight);
    }
    dl->AddLine(ImVec2(p0.x, p0.y + height - 1.0f), ImVec2(p0.x + width, p0.y + height - 1.0f),
                ColU32(P.CardBorder), 1.0f);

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
    ImVec2 titleSz = ImGui::CalcTextSize("Camera-Screen");
    dl->AddText(ctx.fonts->bold, ctx.fonts->bold->FontSize,
                ImVec2(curX, p0.y + (height - titleSz.y) * 0.5f),
                ColU32(P.TextPrimary), "Camera-Screen");
    ImGui::PopFont();
    curX += titleSz.x + 14.0f * dpi;

    const bool isRec    = ctx.recStats && ctx.recStats->isRecording;
    const bool isPaused = ctx.recStats && ctx.recStats->isPaused;
    if (isRec) {
        const float pulse = 0.5f + 0.5f * std::sin(m_pulseClock * 5.2f);
        ImVec4 dotCol = isPaused ? P.Amber : P.AccentNeon;
        dotCol.w = isPaused ? 1.0f : (0.45f + 0.55f * pulse);
        float pillW = 0.0f;
        DrawStatusPill(dl, ImVec2(curX, p0.y + (height - 26.0f * dpi) * 0.5f),
                       isPaused ? "ПАУЗА" : "ИДЁТ ЗАПИСЬ",
                       dotCol, P.AccentMuted,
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
                       teleBuf, P.Accent, P.BgCard,
                       ctx.fonts->mono, dpi);
    }

    const float btnSz = 32.0f * dpi;
    const float gap = 6.0f * dpi;
    const float rightStart = width - (btnSz * 4.0f + gap * 3.0f + 12.0f * dpi);
    const float btnY = (height - btnSz) * 0.5f;

    ImGui::SetCursorPos(ImVec2(rightStart, btnY));
    if (UiWidgets::IconButton("##BtnMin", VectorIcon::Minimize, btnSz,
                              P.TextSecondary, P.BgElevated, dpi, "Свернуть")) {
        PlayClick(cb);
        if (cb.onMinimize) cb.onMinimize();
    }
    ImGui::SameLine(0, gap);
    if (UiWidgets::IconButton("##BtnTray", VectorIcon::TrayDown, btnSz,
                              P.TextSecondary, P.BgElevated, dpi, "Свернуть в трей")) {
        PlayClick(cb);
        if (cb.onHideToTray) cb.onHideToTray();
    }
    ImGui::SameLine(0, gap);
    if (UiWidgets::IconButton("##BtnMax", VectorIcon::Maximize, btnSz,
                              P.TextSecondary, P.BgElevated, dpi,
                              ctx.isMaximized ? "Восстановить" : "Развернуть")) {
        PlayClick(cb);
        if (cb.onToggleMaximize) cb.onToggleMaximize();
    }
    ImGui::SameLine(0, gap);
    if (UiWidgets::IconButton("##BtnClose", VectorIcon::Close, btnSz,
                              P.TextSecondary, P.Danger, dpi, "Закрыть")) {
        PlayClick(cb);
        if (cb.onClose) cb.onClose();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void AppUI::RenderSidebar(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgSidebar);
    ImGui::BeginChild("##Sidebar", ImVec2(width, height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 sp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(sp.x + width - 1.0f, sp.y), ImVec2(sp.x + width - 1.0f, sp.y + height),
                ColU32(P.CardBorder), 1.0f);

    const float pad = 12.0f * dpi;
    const float btnW = width - pad * 2.0f;
    const float btnH = 44.0f * dpi;

    ImGui::SetCursorPos(ImVec2(pad, 14.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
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
            PlayClick(cb);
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
                ColU32(P.Border), 1.0f);
    ImGui::Dummy(ImVec2(0, 10.0f * dpi));

    modeTab("##ModeSettings", "Настройки", VectorIcon::Settings, AppMode::Settings);

    const float cardH = 128.0f * dpi;
    if (height > cardH + 260.0f * dpi) {
        ImGui::SetCursorPos(ImVec2(pad, height - cardH - pad));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * dpi, 10.0f * dpi));
        ImGui::BeginChild("##GpuTeleCard", ImVec2(btnW, cardH), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        std::string apiHeader = "ГРАФИКА " + (ctx.gfx ? ctx.gfx->GraphicsApiName() : std::string("GPU"));
        ImGui::PushStyleColor(ImGuiCol_Text, P.AccentHover);
        ImGui::PushFont(ctx.fonts->semibold);
        ImGui::TextUnformatted(apiHeader.c_str());
        ImGui::PopFont();
        ImGui::PopStyleColor();

        const std::string gpuName = ctx.gfx ? ctx.gfx->AdapterName() : "GPU";
        ImGui::PushStyleColor(ImGuiCol_Text, P.TextPrimary);
        ImGui::TextUnformatted(gpuName.c_str());
        ImGui::PopStyleColor();

        if (ctx.telemetry) {
            ImGui::Dummy(ImVec2(0, 4.0f * dpi));
            ImGui::PushFont(ctx.fonts->mono);
            ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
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
            cdl->AddRectFilled(bp, ImVec2(bp.x + barW, bp.y + barH), ColU32(P.BgInput), barH * 0.5f);
            float fillW = barW * std::clamp(ctx.telemetry->gpuLoadPercent / 100.0f, 0.0f, 1.0f);
            if (fillW > 1.0f) {
                Theme::DrawGradientBar(cdl, bp, ImVec2(bp.x + fillW, bp.y + barH), P.Accent, P.AccentNeon);
            }
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void AppUI::RenderPreviewCanvas(UiRenderContext& ctx, float width, float height,
                                bool showRegionBox, bool showBrowserCrop) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rad = 14.0f * dpi;
    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), ColU32(P.BgInput), rad);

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
            dl->AddRect(ImVec2(rx0, ry0), ImVec2(rx1, ry1), ColU32(P.AccentNeon), 0.0f, 0, 2.0f * dpi);
        } else if (showBrowserCrop && ctx.config && ctx.config->cropBrowserHeader) {
            const float lFrac = std::clamp(static_cast<float>(ctx.config->browserCropLeft)   / static_cast<float>(frame.width),  0.0f, 0.45f);
            const float rFrac = std::clamp(static_cast<float>(ctx.config->browserCropRight)  / static_cast<float>(frame.width),  0.0f, 0.45f);
            const float tFrac = std::clamp(static_cast<float>(ctx.config->browserCropTop)    / static_cast<float>(frame.height), 0.0f, 0.45f);
            const float bFrac = std::clamp(static_cast<float>(ctx.config->browserCropBottom) / static_cast<float>(frame.height), 0.0f, 0.45f);

            const float rx0 = imgMin.x + lFrac * drawW;
            const float ry0 = imgMin.y + tFrac * drawH;
            const float rx1 = imgMax.x - rFrac * drawW;
            const float ry1 = imgMax.y - bFrac * drawH;
            if (rx1 > rx0 + 8.0f && ry1 > ry0 + 8.0f) {
                ImU32 dim = IM_COL32(6, 12, 9, 150);
                dl->AddRectFilled(imgMin, ImVec2(imgMax.x, ry0), dim);
                dl->AddRectFilled(ImVec2(imgMin.x, ry1), imgMax, dim);
                dl->AddRectFilled(ImVec2(imgMin.x, ry0), ImVec2(rx0, ry1), dim);
                dl->AddRectFilled(ImVec2(rx1, ry0), ImVec2(imgMax.x, ry1), dim);
                dl->AddRect(ImVec2(rx0, ry0), ImVec2(rx1, ry1), ColU32(P.AccentNeon), 0.0f, 0, 2.0f * dpi);
            }
        }

        const WindowCaptureStatus wst = ctx.capture ? ctx.capture->TargetWindowStatus() : WindowCaptureStatus::Ok;
        if (wst != WindowCaptureStatus::Ok) {
            const char* warnTxt = (wst == WindowCaptureStatus::Minimized)
                ? "Окно свёрнуто — удержание последнего кадра"
                : "Окно закрыто — удержание последнего кадра";
            DrawStatusPill(dl, ImVec2(pos.x + 12.0f * dpi, pos.y + 12.0f * dpi),
                           warnTxt, P.Amber, ImVec4(0.05f, 0.05f, 0.05f, 0.88f),
                           ctx.fonts->semibold, dpi);
        }

        char badge[128];
        std::snprintf(badge, sizeof(badge), "%ux%u  |  %s",
                      frame.width, frame.height,
                      ctx.capture->ActiveBackendName().c_str());
        DrawStatusPill(dl, ImVec2(pos.x + 12.0f * dpi, pos.y + height - 36.0f * dpi),
                       badge, P.Accent, ImVec4(P.BgWindow.x, P.BgWindow.y, P.BgWindow.z, 0.88f),
                       ctx.fonts->mono, dpi);
    } else {
        const char* msg = (ctx.capture && ctx.capture->SupportsInteractivePortal())
            ? "Нажмите «Выбрать источник (Portal)» для захвата экрана на Wayland"
            : "Предпросмотр источника недоступен";
        ImVec2 ts = ImGui::CalcTextSize(msg);
        UiWidgets::DrawIcon(dl, VectorIcon::Monitor,
                            ImVec2(pos.x + width * 0.5f, pos.y + height * 0.5f - 18.0f * dpi),
                            34.0f * dpi, ColU32(P.BorderBright), 2.0f * dpi);
        dl->AddText(ImVec2(pos.x + (width - ts.x) * 0.5f, pos.y + height * 0.5f + 12.0f * dpi),
                    ColU32(P.TextSecondary), msg);
    }

    dl->AddRect(pos, ImVec2(pos.x + width, pos.y + height), ColU32(P.CardBorder), rad, 0, 1.0f);
}

void AppUI::RenderMixerStrip(const char* id, const char* title, VectorIcon icon, VectorIcon mutedIcon,
                             bool* enabled, bool showEnableCheck, float* volume, bool* muted,
                             const AudioMeterState& meter, bool showGate, float gateDb,
                             float width, float dpiScale, const std::function<void()>& onChanged,
                             const std::function<void(UiSoundEvent)>& onSound, int maxVolPct) {
    const auto& P = Theme::Current();
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * dpiScale, 9.0f * dpiScale));
    const float cardH = 102.0f * dpiScale;
    ImGui::BeginChild("##Strip", ImVec2(width, cardH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (showEnableCheck && enabled) {
        if (ImGui::Checkbox("##En", enabled)) {
            if (onSound) onSound(UiSoundEvent::Toggle);
            if (onChanged) onChanged();
        }
        ImGui::SameLine(0, 6.0f * dpiScale);
    }

    const float muteSz = 24.0f * dpiScale;
    const bool isMuted = (muted && *muted) || (showEnableCheck && enabled && !*enabled);
    if (UiWidgets::IconButton("##Mute", isMuted ? mutedIcon : icon, muteSz,
                              isMuted ? P.Danger : P.AccentHover,
                              P.BgElevated, dpiScale,
                              isMuted ? "Включить канал" : "Заглушить канал")) {
        if (muted) *muted = !(*muted);
        if (onSound) onSound(UiSoundEvent::Toggle);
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
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted(dbBuf);
    ImGui::PopStyleColor();

    const float innerW = ImGui::GetContentRegionAvail().x;
    UiWidgets::DrawVuMeter("##Vu", meter.rmsDb, meter.peakHoldDb, isMuted,
                           showGate, gateDb, innerW, 8.0f * dpiScale, dpiScale);

    ImGui::SetNextItemWidth(innerW);
    int pct = static_cast<int>(std::lround((*volume) * 100.0f));
    if (ImGui::SliderInt("##Vol", &pct, 0, maxVolPct, "%d%%")) {
        *volume = static_cast<float>(pct) / 100.0f;
        if (onChanged) onChanged();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::PopID();
}

void AppUI::RenderScreenView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;
    const bool isWaylandPortal = ctx.capture && ctx.capture->SupportsInteractivePortal() &&
                                 cfg.captureBackend == CaptureBackendPref::Primary;
    const bool isWindowMode = (cfg.captureSource == CaptureSourceType::Window);

    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    const float topBarH = 58.0f * dpi;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * dpi, 10.0f * dpi));
    ImGui::BeginChild("##ScreenSourceBar", ImVec2(availW, topBarH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::BeginDisabled(locked);
    int srcType = static_cast<int>(cfg.captureSource);
    const char* srcLabels[3] = { "Монитор", "Окно / Вкладка", "Область" };
    ImGui::BeginGroup();
    ImGui::BeginChild("##SrcPills", ImVec2(310.0f * dpi, 36.0f * dpi), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (UiWidgets::SegmentedPills("##SrcSeg", &srcType, srcLabels, 3, 34.0f * dpi, dpi)) {
        PlayClick(cb);
        cfg.captureSource = static_cast<CaptureSourceType>(srcType);
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
        if (cb.onAudioConfigChanged)   cb.onAudioConfigChanged();
    }
    ImGui::EndChild();
    ImGui::EndGroup();

    ImGui::SameLine(0, 12.0f * dpi);

    if (isWaylandPortal) {
        if (UiWidgets::CapsuleButton("##PortalPick", "Выбрать источник (Portal)", VectorIcon::Monitor,
                                     ImVec2(250.0f * dpi, 34.0f * dpi),
                                     P.BgElevated, P.ButtonAccent, P.TextPrimary, dpi)) {
            PlayClick(cb);
            if (cb.onPortalSelectSource) cb.onPortalSelectSource();
        }
    } else {
        const float rightControlsW = (cfg.captureSource == CaptureSourceType::Region ? 395.0f : 265.0f) * dpi;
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
                            PlayClick(cb);
                            cfg.monitorIndex = i;
                            if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
                        }
                        if (sel) ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            std::string previewLabel = "Выберите окно или вкладку...";
            if (ctx.windows && !ctx.windows->empty() && ctx.selectedWindowIdx) {
                int idx = std::clamp(*ctx.selectedWindowIdx, 0, static_cast<int>(ctx.windows->size()) - 1);
                previewLabel = (*ctx.windows)[idx].label;
            }
            if (ImGui::BeginCombo("##WinCombo", previewLabel.c_str(), ImGuiComboFlags_HeightLarge)) {
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                ImGui::InputTextWithHint("##WinSearch", "Поиск окна или вкладки браузера...",
                                         m_windowSearchBuf, sizeof(m_windowSearchBuf));
                ImGui::Separator();

                if (ctx.windows) {
                    bool anyShown = false;
                    for (int i = 0; i < static_cast<int>(ctx.windows->size()); ++i) {
                        const auto& w = (*ctx.windows)[i];
                        if (!ContainsCaseInsensitive(w.label, m_windowSearchBuf) &&
                            !ContainsCaseInsensitive(w.processName, m_windowSearchBuf) &&
                            !ContainsCaseInsensitive(w.title, m_windowSearchBuf)) {
                            continue;
                        }
                        anyShown = true;
                        bool sel = (ctx.selectedWindowIdx && *ctx.selectedWindowIdx == i);
                        ImGui::PushID(i);
                        if (w.isBrowser) {
                            ImGui::PushStyleColor(ImGuiCol_Text, P.AccentNeon);
                        }
                        std::string itemLabel = w.isBrowser
                            ? ("● [" + w.browserName + "] " + w.tabTitle + "  (" + std::to_string(w.width) + "x" + std::to_string(w.height) + ")")
                            : (w.label + "  (" + std::to_string(w.width) + "x" + std::to_string(w.height) + ")");
                        if (ImGui::Selectable(itemLabel.c_str(), sel)) {
                            PlayClick(cb);
                            if (ctx.selectedWindowIdx) *ctx.selectedWindowIdx = i;
                            if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
                            if (cb.onAudioConfigChanged)   cb.onAudioConfigChanged();
                        }
                        if (w.isBrowser) ImGui::PopStyleColor();
                        if (sel) ImGui::SetItemDefaultFocus();
                        ImGui::PopID();
                    }
                    if (!anyShown) {
                        ImGui::TextDisabled("Совпадений не найдено");
                    }
                }
                ImGui::EndCombo();
            }
        }

        ImGui::SameLine(0, 8.0f * dpi);
        if (UiWidgets::IconButton("##RefTargets", VectorIcon::Refresh, 32.0f * dpi,
                                  P.TextSecondary, P.BgElevated, dpi, "Обновить список окон и мониторов")) {
            PlayClick(cb);
            if (cb.onRefreshCaptureTargets) cb.onRefreshCaptureTargets();
        }
    }

    if (cfg.captureSource == CaptureSourceType::Region) {
        ImGui::SameLine(0, 8.0f * dpi);
        if (UiWidgets::CapsuleButton("##PickRegion", "Выделить", VectorIcon::Region,
                                     ImVec2(122.0f * dpi, 32.0f * dpi),
                                     P.BgElevated, P.ButtonAccent, P.TextPrimary, dpi)) {
            PlayClick(cb);
            if (cb.onSelectScreenRegion) cb.onSelectScreenRegion();
        }
    }
    ImGui::EndDisabled();

    ImGui::SameLine(0, 10.0f * dpi);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Курсор");
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6.0f * dpi);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f * dpi);
    if (UiWidgets::CapsuleToggle("##CursorTgl", &cfg.captureCursor, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
    }

    ImGui::SameLine(0, 10.0f * dpi);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 4.0f * dpi);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, cfg.noiseSuppressionEnabled ? P.AccentHover : P.TextSecondary);
    ImGui::TextUnformatted("Шумодав");
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6.0f * dpi);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f * dpi);
    if (UiWidgets::CapsuleToggle("##ScreenNsTgl", &cfg.noiseSuppressionEnabled, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // Smart Browser Tab / Window Options Bar
    float tabBarH = 0.0f;
    if (isWindowMode && !isWaylandPortal) {
        tabBarH = cfg.cropBrowserHeader ? 86.0f * dpi : 46.0f * dpi;
        ImGui::Dummy(ImVec2(0, 2.0f * dpi));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * dpi, 8.0f * dpi));
        ImGui::BeginChild("##BrowserTabBar", ImVec2(availW, tabBarH), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        ImGui::BeginDisabled(locked);
        if (ImGui::Checkbox("Обрезать шапку браузера (только область вкладки)", &cfg.cropBrowserHeader)) {
            PlayClick(cb, UiSoundEvent::Toggle);
        }
        ImGui::SameLine(0, 20.0f * dpi);
        if (ImGui::Checkbox("Записывать звук только этой программы/браузера", &cfg.recordWindowAudioOnly)) {
            PlayClick(cb, UiSoundEvent::Toggle);
            if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
        }

        if (cfg.cropBrowserHeader) {
            ImGui::Dummy(ImVec2(0, 2.0f * dpi));
            const float spinW = 92.0f * dpi;
            ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Отступы (px):");
            ImGui::PopStyleColor();

            ImGui::SameLine(0, 8.0f * dpi);
            ImGui::SetNextItemWidth(spinW);
            ImGui::DragInt("Верх##CropT", &cfg.browserCropTop, 1.0f, 0, 320, "%d");
            ImGui::SameLine(0, 8.0f * dpi);
            ImGui::SetNextItemWidth(spinW);
            ImGui::DragInt("Низ##CropB", &cfg.browserCropBottom, 1.0f, 0, 320, "%d");
            ImGui::SameLine(0, 8.0f * dpi);
            ImGui::SetNextItemWidth(spinW);
            ImGui::DragInt("Слева##CropL", &cfg.browserCropLeft, 1.0f, 0, 320, "%d");
            ImGui::SameLine(0, 8.0f * dpi);
            ImGui::SetNextItemWidth(spinW);
            ImGui::DragInt("Справа##CropR", &cfg.browserCropRight, 1.0f, 0, 320, "%d");

            ImGui::SameLine(0, 12.0f * dpi);
            if (ImGui::SmallButton("Chrome/Edge (88px)")) { PlayClick(cb); cfg.browserCropTop = 88; cfg.browserCropBottom = 0; cfg.browserCropLeft = 0; cfg.browserCropRight = 0; }
            ImGui::SameLine(0, 6.0f * dpi);
            if (ImGui::SmallButton("Firefox (84px)")) { PlayClick(cb); cfg.browserCropTop = 84; cfg.browserCropBottom = 0; cfg.browserCropLeft = 0; cfg.browserCropRight = 0; }
            ImGui::SameLine(0, 6.0f * dpi);
            if (ImGui::SmallButton("Сброс")) { PlayClick(cb); cfg.browserCropTop = 0; cfg.browserCropBottom = 0; cfg.browserCropLeft = 0; cfg.browserCropRight = 0; }
        }
        ImGui::EndDisabled();

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    ImGui::Dummy(ImVec2(0, 2.0f * dpi));

    const float itemSp = ImGui::GetStyle().ItemSpacing.y;
    const float mixerH = 102.0f * dpi;
    const float extraBar = (tabBarH > 0.0f) ? (tabBarH + itemSp * 2.0f + 2.0f * dpi) : 0.0f;
    const float previewH = std::max(140.0f * dpi, availH - topBarH - extraBar - mixerH - (6.0f * dpi + itemSp * 4.0f));
    RenderPreviewCanvas(ctx, availW, previewH,
                        cfg.captureSource == CaptureSourceType::Region,
                        isWindowMode && cfg.cropBrowserHeader);

    ImGui::Dummy(ImVec2(0, 2.0f * dpi));

    const float gap = 10.0f * dpi;
    const float stripW = (availW - gap * 2.0f) / 3.0f;
    AudioMeterState sysM = ctx.audio ? ctx.audio->GetSystemMeter() : AudioMeterState{};
    AudioMeterState micM = ctx.audio ? ctx.audio->GetMicMeter() : AudioMeterState{};
    AudioMeterState disM = ctx.audio ? ctx.audio->GetDiscordMeter() : AudioMeterState{};

    const bool winAudioIsolated = isWindowMode && cfg.recordWindowAudioOnly && cfg.activeWindowPid != 0;
    bool dummyTrue = true;

    RenderMixerStrip("Sys", winAudioIsolated ? "Системный (выкл. — изоляция)" : "Системный звук",
                     VectorIcon::Speaker, VectorIcon::SpeakerMuted,
                     &cfg.recordSystemAudio, !winAudioIsolated, &cfg.systemVolume, &cfg.systemMuted,
                     sysM, false, -60.0f, stripW, dpi, cb.onAudioConfigChanged, cb.onPlayUiSound);
    ImGui::SameLine(0, gap);
    RenderMixerStrip("Mic", "Микрофон", VectorIcon::Mic, VectorIcon::MicMuted,
                     &cfg.recordMicAudio, true, &cfg.micVolume, &cfg.micMuted,
                     micM, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb, stripW, dpi,
                     cb.onAudioConfigChanged, cb.onPlayUiSound);
    ImGui::SameLine(0, gap);
    RenderMixerStrip("Disc", winAudioIsolated ? "Звук окна / браузера" : "Звук Discord",
                     VectorIcon::Headphones, VectorIcon::SpeakerMuted,
                     winAudioIsolated ? &dummyTrue : &cfg.recordDiscordAudio, !winAudioIsolated,
                     &cfg.discordVolume, &cfg.discordMuted,
                     disM, false, -60.0f, stripW, dpi, cb.onAudioConfigChanged, cb.onPlayUiSound, 250);
}

void AppUI::RenderVoiceView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    AudioMeterState micM = ctx.audio ? ctx.audio->GetMicMeter() : AudioMeterState{};
    std::array<float, AudioChannelProcessor::kWaveformBins> wave{};
    if (ctx.audio) ctx.audio->CopyMicWaveform(wave);

    const float itemSp = ImGui::GetStyle().ItemSpacing.y;
    const float controlsH = 294.0f * dpi;
    const float waveCardH = std::max(150.0f * dpi, availH - controlsH - (12.0f * dpi + itemSp * 2.0f));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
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
    ImGui::PushStyleColor(ImGuiCol_Text, micM.clipping ? P.Danger : P.AccentHover);
    ImGui::TextUnformatted(dbText);
    ImGui::PopStyleColor();
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    const float plotW = ImGui::GetContentRegionAvail().x;
    const float plotH = std::max(90.0f * dpi, ImGui::GetContentRegionAvail().y - 26.0f * dpi);
    const char* waveLabel = "ПРЯМОЙ СИГНАЛ (ШУМОПОДАВЛЕНИЕ ВЫКЛ)";
    if (cfg.noiseSuppressionEnabled && cfg.whisperSuppressionEnabled) {
        waveLabel = "ШУМОПОДАВЛЕНИЕ + АНТИ-ШЁПОТ АКТИВНЫ (48 кГц)";
    } else if (cfg.noiseSuppressionEnabled) {
        waveLabel = "СПЕКТРАЛЬНОЕ ШУМОПОДАВЛЕНИЕ АКТИВНО (48 кГц)";
    } else if (cfg.noiseGateEnabled) {
        waveLabel = micM.gateOpen ? "NOISE GATE: СИГНАЛ ПРОХОДИТ" : "NOISE GATE: ПОРОГ ЗАКРЫТ";
    }
    UiWidgets::DrawWaveform("##MicWave", wave.data(), wave.size(),
                            P.VisualizerLeft, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb,
                            ImVec2(plotW, plotH), dpi, waveLabel);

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

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##VoiceInputCard", ImVec2(colW, controlsH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Источник и формат записи");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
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
            PlayClick(cb);
            cfg.micDeviceId.clear();
            if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
        }
        for (const auto& m : mics) {
            bool sel = (cfg.micDeviceId == m.id);
            std::string lbl = m.isDefault ? (m.name + " (По умолчанию)") : m.name;
            if (ImGui::Selectable(lbl.c_str(), sel)) {
                PlayClick(cb);
                cfg.micDeviceId = m.id;
                if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
            }
        }
        ImGui::EndCombo();
    }

    ImGui::Dummy(ImVec2(0, 10.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Формат сохранения");
    ImGui::PopStyleColor();

    ImGui::BeginDisabled(locked);
    const bool isLinux = ctx.platform && ctx.platform->IsLinux();
    int fmtIdx = static_cast<int>(cfg.voiceFormat);
    if (isLinux) {
        const char* fmtLabels[4] = { "WAV", "FLAC", "AAC", "OGG" };
        if (UiWidgets::SegmentedPills("##VoiceFmtSeg", &fmtIdx, fmtLabels, 4, 36.0f * dpi, dpi)) {
            PlayClick(cb);
            cfg.voiceFormat = static_cast<VoiceFormat>(fmtIdx);
        }
    } else {
        fmtIdx = std::clamp(fmtIdx, 0, 2);
        const char* fmtLabels[3] = { "WAV (PCM)", "FLAC (Без потерь)", "AAC (.m4a)" };
        if (UiWidgets::SegmentedPills("##VoiceFmtSeg", &fmtIdx, fmtLabels, 3, 36.0f * dpi, dpi)) {
            PlayClick(cb);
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

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##VoiceDspCard", ImVec2(colW, controlsH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Шумоподавление и обработка голоса");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Шумоподавление (Вкл / Выкл)");
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##VoiceNsTgl", &cfg.noiseSuppressionEnabled, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::BeginDisabled(!cfg.noiseSuppressionEnabled);
    int nsPct = static_cast<int>(std::lround(cfg.noiseSuppressionStrength * 100.0f));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderInt("##VoiceNsStr", &nsPct, 0, 100, "Сила шумоподавления: %d%%")) {
        cfg.noiseSuppressionStrength = static_cast<float>(nsPct) / 100.0f;
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    if (ImGui::Checkbox("Убирать лишний шёпот, дыхание и фоновую речь", &cfg.whisperSuppressionEnabled)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::Text("Усиление микрофона (Gain): %+.1f дБ", cfg.micGainDb);
    ImGui::PopStyleColor();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderFloat("##MicGain", &cfg.micGainDb, -24.0f, 24.0f, "")) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Порог шума (Noise Gate): %.0f дБ", cfg.noiseGateThresholdDb);
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##GateTgl", &cfg.noiseGateEnabled, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::BeginDisabled(!cfg.noiseGateEnabled);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderFloat("##GateThresh", &cfg.noiseGateThresholdDb, -60.0f, -10.0f, "")) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 2.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Отключить микрофон (Mute)");
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##VoiceMuteTgl", &cfg.micMuted, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void AppUI::RenderDiscordView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked = ctx.recStats && ctx.recStats->isRecording;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    const float topCardH = 156.0f * dpi;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 12.0f * dpi));
    ImGui::BeginChild("##DiscordTopCard", ImVec2(availW, topCardH), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ProcessLoopbackState dState = ctx.audio ? ctx.audio->DiscordState() : ProcessLoopbackState::Idle;
    std::string dStatus = ctx.audio ? ctx.audio->DiscordStatusText() : "Ожидание Discord...";
    ImVec4 stDot = P.TextSecondary;
    if (dState == ProcessLoopbackState::ActiveProcessLoopback)      stDot = P.AccentNeon;
    else if (dState == ProcessLoopbackState::OsUnsupportedFallback) stDot = P.Amber;
    else if (dState == ProcessLoopbackState::Error)                 stDot = P.Danger;

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Захват звонка Discord");
    ImGui::PopFont();

    ImGui::SameLine(0, 14.0f * dpi);
    ImVec2 pillPos = ImGui::GetCursorScreenPos();
    pillPos.y -= 3.0f * dpi;
    DrawStatusPill(ImGui::GetWindowDrawList(), pillPos, dStatus.c_str(), stDot,
                   P.BgInput, ctx.fonts->semibold, dpi);

    ImGui::SameLine();
    const float vidBlockW = 248.0f * dpi;
    ImGui::SetCursorPosX(std::max(420.0f * dpi, ImGui::GetWindowContentRegionMax().x - vidBlockW));
    ImGui::BeginDisabled(locked);
    ImGui::TextUnformatted("Видео окна Discord");
    ImGui::SameLine(0, 10.0f * dpi);
    if (UiWidgets::CapsuleToggle("##DiscVidTgl", &cfg.discordCaptureVideo, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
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
    if (UiWidgets::SegmentedPills("##DiscTrackSeg", &trackMode, trackLabels, 2, 34.0f * dpi, dpi)) {
        PlayClick(cb);
        cfg.discordMultitrack = (trackMode == 1);
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::SetNextItemWidth(220.0f * dpi);
    if (ImGui::SliderFloat("##DiscGain", &cfg.discordGainDb, -12.0f, 24.0f, "Усиление собеседников: %+.0f дБ")) {
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    ImGui::SameLine(0, 14.0f * dpi);
    if (ImGui::Checkbox("Автоусиление собеседников", &cfg.discordAutoBoost)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    ImGui::SameLine(0, 18.0f * dpi);
    if (ImGui::Checkbox("Шумодав микрофона", &cfg.noiseSuppressionEnabled)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }
    ImGui::SameLine(0, 12.0f * dpi);
    ImGui::BeginDisabled(!cfg.noiseSuppressionEnabled);
    if (ImGui::Checkbox("Убирать шёпот", &cfg.whisperSuppressionEnabled)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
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
        RenderPreviewCanvas(ctx, availW, midH, false, false);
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
                                P.VisualizerRight, false, -60.0f,
                                ImVec2(availW, halfH), dpi,
                                isLinux ? "ДОРОЖКА 1 — СОБЕСЕДНИКИ DISCORD (PIPEWIRE GRAPH)"
                                        : "ДОРОЖКА 1 — СОБЕСЕДНИКИ DISCORD (PROCESS LOOPBACK)");
        ImGui::Dummy(ImVec2(0, 2.0f * dpi));
        UiWidgets::DrawWaveform("##DiscMicWave", micWave.data(), micWave.size(),
                                P.VisualizerLeft, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb,
                                ImVec2(availW, halfH), dpi, "ДОРОЖКА 2 — ВАШ МИКРОФОН");
    }

    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    const float gap = 12.0f * dpi;
    const float stripW = (availW - gap) * 0.5f;
    AudioMeterState disM = ctx.audio ? ctx.audio->GetDiscordMeter() : AudioMeterState{};
    AudioMeterState micM = ctx.audio ? ctx.audio->GetMicMeter() : AudioMeterState{};

    RenderMixerStrip("CallDisc", "Собеседники (Discord)", VectorIcon::Headphones, VectorIcon::SpeakerMuted,
                     nullptr, false, &cfg.discordVolume, &cfg.discordMuted,
                     disM, false, -60.0f, stripW, dpi, cb.onAudioConfigChanged, cb.onPlayUiSound, 250);
    ImGui::SameLine(0, gap);
    RenderMixerStrip("CallMic", "Ваш микрофон", VectorIcon::Mic, VectorIcon::MicMuted,
                     nullptr, false, &cfg.micVolume, &cfg.micMuted,
                     micM, cfg.noiseGateEnabled, cfg.noiseGateThresholdDb, stripW, dpi,
                     cb.onAudioConfigChanged, cb.onPlayUiSound);
}

void AppUI::RenderSettingsView(UiRenderContext& ctx, const UiActionCallbacks& cb) {
    const float dpi = ctx.dpiScale;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    const char* tabLabels[3] = {
        "Запись и система",
        "Звуки интерфейса",
        "Внешний вид и темы"
    };
    const float tabBarH = 38.0f * dpi;
    if (UiWidgets::SegmentedPills("##SettingsSubTabs", &m_settingsTab, tabLabels, 3, tabBarH, dpi)) {
        PlayClick(cb);
    }
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));

    const float subH = std::max(360.0f * dpi, availH - tabBarH - 18.0f * dpi);
    if (m_settingsTab == 0) {
        RenderSettingsGeneralTab(ctx, cb, availW, subH);
    } else if (m_settingsTab == 1) {
        RenderSettingsSoundsTab(ctx, cb, availW, subH);
    } else {
        RenderSettingsAppearanceTab(ctx, cb, availW, subH);
    }
}

void AppUI::RenderSettingsGeneralTab(UiRenderContext& ctx, const UiActionCallbacks& cb, float availW, float availH) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const bool locked  = ctx.recStats && ctx.recStats->isRecording;
    const bool isLinux = ctx.platform && ctx.platform->IsLinux();
    const float gap = 14.0f * dpi;
    const float colW = (availW - gap) * 0.5f;

    ImGui::BeginDisabled(locked);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##SetVideoCard", ImVec2(colW, availH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Видео и аппаратное ускорение");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Видеокодек (GPU)");
    ImGui::PopStyleColor();
    int codecIdx = static_cast<int>(cfg.videoCodec);
    const char* codecs[2] = { "H.264 (AVC)", "HEVC (H.265)" };
    if (UiWidgets::SegmentedPills("##SetCodec", &codecIdx, codecs, 2, 34.0f * dpi, dpi)) {
        PlayClick(cb);
        cfg.videoCodec = static_cast<VideoCodec>(codecIdx);
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Контейнер");
    ImGui::PopStyleColor();
    int contIdx = static_cast<int>(cfg.videoContainer);
    const char* conts[2] = { ".MP4", ".MKV (Matroska)" };
    if (UiWidgets::SegmentedPills("##SetCont", &contIdx, conts, 2, 34.0f * dpi, dpi)) {
        PlayClick(cb);
        cfg.videoContainer = static_cast<VideoContainer>(contIdx);
    }

    if (isLinux) {
        ImGui::Dummy(ImVec2(0, 8.0f * dpi));
        ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
        ImGui::TextUnformatted("Аппаратный энкодер (Linux GPU)");
        ImGui::PopStyleColor();
        int hwIdx = static_cast<int>(cfg.hwEncoderPref);
        const char* hwLabels[5] = { "Автоопределение", "VA-API (AMD/Intel)", "NVENC (NVIDIA)", "Vulkan Video", "CPU (x264/x265)" };
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::Combo("##SetHwPref", &hwIdx, hwLabels, 5)) {
            PlayClick(cb);
            cfg.hwEncoderPref = static_cast<HwEncoderPref>(hwIdx);
        }
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Разрешение вывода");
    ImGui::PopStyleColor();
    int resIdx = static_cast<int>(cfg.resolutionPreset);
    const char* resLabels[4] = { "Исходное", "1920×1080 (Full HD)", "2560×1440 (2K)", "1280×720 (HD)" };
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::Combo("##SetRes", &resIdx, resLabels, 4)) {
        PlayClick(cb);
        cfg.resolutionPreset = static_cast<ResolutionPreset>(resIdx);
    }

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Частота кадров (FPS)");
    ImGui::PopStyleColor();
    int fpsIdx = (cfg.targetFps <= 30) ? 0 : (cfg.targetFps <= 60 ? 1 : 2);
    const char* fpsLabels[3] = { "30 FPS", "60 FPS", "120 FPS" };
    if (UiWidgets::SegmentedPills("##SetFps", &fpsIdx, fpsLabels, 3, 32.0f * dpi, dpi)) {
        PlayClick(cb);
        cfg.targetFps = (fpsIdx == 0) ? 30 : (fpsIdx == 1 ? 60 : 120);
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::SliderInt("##SetBitrate", &cfg.videoBitrateMbps, 2, 50, "Битрейт видео: %d Мбит/с");

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Способ захвата экрана");
    ImGui::PopStyleColor();
    int capBack = static_cast<int>(cfg.captureBackend);
    const char* backWin[2]   = { "Windows Graphics Capture", "DXGI Desktop Duplication" };
    const char* backLinux[2] = { "Wayland Portal + PipeWire", "X11 MIT-SHM / XComposite" };
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::Combo("##SetCapBack", &capBack, isLinux ? backLinux : backWin, 2)) {
        PlayClick(cb);
        cfg.captureBackend = static_cast<CaptureBackendPref>(capBack);
        if (cb.onCaptureTargetChanged) cb.onCaptureTargetChanged();
    }

    if (ctx.gpuCaps) {
        ImGui::Dummy(ImVec2(0, 6.0f * dpi));
        ImGui::PushFont(ctx.fonts->mono);
        ImGui::PushStyleColor(ImGuiCol_Text, P.AccentHover);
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

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##SetSysCard", ImVec2(colW, availH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Сохранение и горячие клавиши");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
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
        PlayClick(cb);
        if (cb.onBrowseOutputFolder) cb.onBrowseOutputFolder();
    }

    ImGui::Dummy(ImVec2(0, 12.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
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
            PlayClick(cb);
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
    if (UiWidgets::CapsuleToggle("##TrayCloseTgl", &cfg.minimizeToTrayOnClose, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
    }

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(isLinux ? "Резервный Loopback при отсутствии PipeWire"
                                   : "Резервный Loopback для Discord (Win10 < 20348)");
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 46.0f * dpi);
    if (UiWidgets::CapsuleToggle("##DiscFallbackTgl", &cfg.discordAllowFallback, dpi)) {
        PlayClick(cb, UiSoundEvent::Toggle);
        if (cb.onAudioConfigChanged) cb.onAudioConfigChanged();
    }

    if (ctx.platform) {
        ImGui::Dummy(ImVec2(0, 10.0f * dpi));
        ImGui::PushFont(ctx.fonts->mono);
        ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
        ImGui::Text("Платформа: %s  |  Camera-Screen %s",
                    ctx.platform->PlatformDisplayName().c_str(), CAMERASCREEN_APP_VERSION);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::EndDisabled();
}

void AppUI::RenderSettingsSoundsTab(UiRenderContext& ctx, const UiActionCallbacks& cb, float availW, float availH) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * dpi, 16.0f * dpi));
    ImGui::BeginChild("##SetSoundsCard", ImVec2(availW, availH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Звуки интерфейса (UI Sound Engine)");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 4.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextWrapped("Лёгкий процедурный синтезатор PCM с минимальной задержкой. Звуки интерфейса не попадают в запись голоса и изолированный захват Discord / браузера.");
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(ctx.fonts->semibold);
    ImGui::TextUnformatted("Звуки нажатий (Вкл / Выкл)");
    ImGui::PopFont();
    ImGui::SameLine(300.0f * dpi);
    if (UiWidgets::CapsuleToggle("##UiSndEnable", &cfg.uiSoundsEnabled, dpi)) {
        if (cb.onUiSoundConfigChanged) cb.onUiSoundConfigChanged();
        if (cfg.uiSoundsEnabled && cb.onPreviewUiSound) {
            cb.onPreviewUiSound(cfg.uiSoundPreset, UiSoundEvent::Toggle);
        }
    }

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    int volPct = static_cast<int>(std::lround(cfg.uiSoundsVolume * 100.0f));
    ImGui::SetNextItemWidth(std::min(460.0f * dpi, availW - 40.0f * dpi));
    if (ImGui::SliderInt("##UiSndVol", &volPct, 0, 100, "Громкость звуков интерфейса: %d%%")) {
        cfg.uiSoundsVolume = static_cast<float>(volPct) / 100.0f;
        if (cb.onUiSoundConfigChanged) cb.onUiSoundConfigChanged();
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Выберите пресет звука клика:");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    for (int i = 0; i < 5; ++i) {
        const auto preset = static_cast<UiSoundPreset>(i);
        const bool selected = (cfg.uiSoundPreset == preset);
        ImGui::PushID(i);

        ImGui::PushStyleColor(ImGuiCol_Button, selected ? P.ButtonAccent : P.BgElevated);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selected ? P.ButtonHover : P.BorderBright);
        ImGui::PushStyleColor(ImGuiCol_Text, selected ? P.TextDark : P.TextPrimary);
        if (ImGui::Button(UiSoundEngine::PresetDisplayName(preset), ImVec2(std::min(380.0f * dpi, availW - 180.0f * dpi), 31.0f * dpi))) {
            cfg.uiSoundPreset = preset;
            if (cb.onUiSoundConfigChanged) cb.onUiSoundConfigChanged();
            if (cb.onPreviewUiSound) cb.onPreviewUiSound(preset, UiSoundEvent::Click);
        }
        ImGui::PopStyleColor(3);

        ImGui::SameLine(0, 10.0f * dpi);
        if (ImGui::Button("Прослушать", ImVec2(120.0f * dpi, 31.0f * dpi))) {
            if (cb.onPreviewUiSound) cb.onPreviewUiSound(preset, UiSoundEvent::Click);
        }
        ImGui::PopID();
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Проверка акцентов событий для активного пресета:");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));

    if (ImGui::Button("Клик", ImVec2(110.0f * dpi, 32.0f * dpi))) {
        if (cb.onPreviewUiSound) cb.onPreviewUiSound(cfg.uiSoundPreset, UiSoundEvent::Click);
    }
    ImGui::SameLine(0, 8.0f * dpi);
    if (ImGui::Button("Тумблер", ImVec2(110.0f * dpi, 32.0f * dpi))) {
        if (cb.onPreviewUiSound) cb.onPreviewUiSound(cfg.uiSoundPreset, UiSoundEvent::Toggle);
    }
    ImGui::SameLine(0, 8.0f * dpi);
    if (ImGui::Button("Старт записи", ImVec2(130.0f * dpi, 32.0f * dpi))) {
        if (cb.onPreviewUiSound) cb.onPreviewUiSound(cfg.uiSoundPreset, UiSoundEvent::RecordStart);
    }
    ImGui::SameLine(0, 8.0f * dpi);
    if (ImGui::Button("Стоп записи", ImVec2(130.0f * dpi, 32.0f * dpi))) {
        if (cb.onPreviewUiSound) cb.onPreviewUiSound(cfg.uiSoundPreset, UiSoundEvent::RecordStop);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void AppUI::RenderSettingsAppearanceTab(UiRenderContext& ctx, const UiActionCallbacks& cb, float availW, float availH) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    AppConfig& cfg = *ctx.config;
    const float gap = 14.0f * dpi;
    const float colW = (availW - gap) * 0.5f;

    // LEFT COLUMN: Custom Background + Color Presets & Manual Pickers
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##AppearLeft", ImVec2(colW, availH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Пользовательский фон (GPU)");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));

    if (ImGui::Button("Выбрать фон (.png / .jpg / .webp)", ImVec2(240.0f * dpi, 34.0f * dpi))) {
        PlayClick(cb);
        if (cb.onBrowseBackgroundImage) cb.onBrowseBackgroundImage();
    }
    ImGui::SameLine(0, 8.0f * dpi);
    ImGui::BeginDisabled(cfg.bgImagePath.empty());
    if (ImGui::Button("Убрать фон", ImVec2(115.0f * dpi, 34.0f * dpi))) {
        PlayClick(cb);
        if (cb.onClearBackgroundImage) cb.onClearBackgroundImage();
    }
    ImGui::EndDisabled();

    if (!cfg.bgImagePath.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, P.AccentHover);
        ImGui::PushFont(ctx.fonts->mono);
        std::filesystem::path bp(std::u8string(reinterpret_cast<const char8_t*>(cfg.bgImagePath.data()),
                                               reinterpret_cast<const char8_t*>(cfg.bgImagePath.data() + cfg.bgImagePath.size())));
        auto fnU8 = bp.filename().u8string();
        std::string fnStr(reinterpret_cast<const char*>(fnU8.data()), fnU8.size());
        ImGui::Text("Активный фон: %s", fnStr.c_str());
        ImGui::PopFont();
        ImGui::PopStyleColor();
    }

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    int scaleIdx = static_cast<int>(cfg.bgScaleMode);
    const char* scaleLabels[3] = { "Заполнить", "Вместить", "Растянуть" };
    if (UiWidgets::SegmentedPills("##BgScaleSeg", &scaleIdx, scaleLabels, 3, 30.0f * dpi, dpi)) {
        PlayClick(cb);
        cfg.bgScaleMode = static_cast<BgScaleMode>(scaleIdx);
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }

    ImGui::Dummy(ImVec2(0, 6.0f * dpi));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    int dimPct = static_cast<int>(std::lround(cfg.bgDimming * 100.0f));
    if (ImGui::SliderInt("##BgDim", &dimPct, 0, 90, "Затемнение фона: %d%%")) {
        cfg.bgDimming = static_cast<float>(dimPct) / 100.0f;
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    int opPct = static_cast<int>(std::lround(cfg.bgCardOpacity * 100.0f));
    if (ImGui::SliderInt("##BgCardOp", &opPct, 25, 100, "Прозрачность карточек (стекло): %d%%")) {
        cfg.bgCardOpacity = static_cast<float>(opPct) / 100.0f;
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    int blurPct = static_cast<int>(std::lround(cfg.bgBlurAmount * 100.0f));
    if (ImGui::SliderInt("##BgBlur", &blurPct, 0, 100, "Размытие фона (GPU Blur): %d%%")) {
        cfg.bgBlurAmount = static_cast<float>(blurPct) / 100.0f;
        if (cb.onBackgroundBlurChanged) cb.onBackgroundBlurChanged(cfg.bgBlurAmount);
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }

    ImGui::Dummy(ImVec2(0, 10.0f * dpi));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 8.0f * dpi));

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Цветовая схема");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));

    const float chipGap = 6.0f * dpi;
    const float chipW = (ImGui::GetContentRegionAvail().x - chipGap * 2.0f) / 3.0f;
    for (int i = 0; i < 6; ++i) {
        if (i % 3 != 0) ImGui::SameLine(0, chipGap);
        const auto pr = static_cast<ThemePreset>(i);
        const bool active = (cfg.themePreset == pr);
        ImVec4 sw = Theme::PresetSwatch(pr);
        ImGui::PushID(100 + i);
        ImGui::PushStyleColor(ImGuiCol_Button, active ? sw : P.BgElevated);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, sw);
        ImGui::PushStyleColor(ImGuiCol_Text, active ? P.TextDark : P.TextPrimary);
        if (ImGui::Button(Theme::PresetName(pr), ImVec2(chipW, 30.0f * dpi))) {
            PlayClick(cb);
            Theme::ApplyPresetToConfig(pr, cfg);
            if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
        }
        ImGui::PopStyleColor(3);
        ImGui::PopID();
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    auto colorPickerRow = [&](const char* label, RgbColor& c) {
        float col[3] = { c.r, c.g, c.b };
        if (ImGui::ColorEdit3(label, col, ImGuiColorEditFlags_NoInputs)) {
            c = { col[0], col[1], col[2] };
            cfg.themePreset = ThemePreset::Custom;
            if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
        }
    };
    colorPickerRow("Основной акцент", cfg.accentPrimary);
    ImGui::SameLine(colW * 0.50f);
    colorPickerRow("Доп. акцент", cfg.accentSecondary);
    colorPickerRow("Цвет панелей", cfg.panelColor);
    ImGui::SameLine(colW * 0.50f);
    colorPickerRow("Оттенок текста", cfg.textColor);

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0, gap);

    // RIGHT COLUMN: Dynamic Animated Theme Engine
    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * dpi, 14.0f * dpi));
    ImGui::BeginChild("##AppearRight", ImVec2(colW, availH), true);

    ImGui::PushFont(ctx.fonts->bold);
    ImGui::TextUnformatted("Динамическое переливание цветов");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 6.0f * dpi));

    // Live gradient preview bar
    {
        const float barW = ImGui::GetContentRegionAvail().x;
        const float barH = 14.0f * dpi;
        ImVec2 bp = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(barW, barH));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        Theme::DrawGradientBar(dl, bp, ImVec2(bp.x + barW, bp.y + barH), P.Accent, P.AccentNeon);
        dl->AddRect(bp, ImVec2(bp.x + barW, bp.y + barH), ColU32(P.CardBorder), 4.0f * dpi, 0, 1.0f);
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Режим анимации оттенков");
    ImGui::PopStyleColor();

    int animIdx = static_cast<int>(cfg.themeAnimMode);
    const char* animModes[5] = {
        "Статический",
        "Радужный перелив (RGB Hue Shift)",
        "Перелив своих цветов (Gradient Flow)",
        "Дыхание (Breathing Glow)",
        "Аудио-реактивный (Audio Reactive)"
    };
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::Combo("##ThemeAnimMode", &animIdx, animModes, 5)) {
        PlayClick(cb);
        cfg.themeAnimMode = static_cast<ThemeAnimMode>(animIdx);
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }

    if (cfg.themeAnimMode == ThemeAnimMode::CustomGradient) {
        ImGui::Dummy(ImVec2(0, 6.0f * dpi));
        if (ImGui::Checkbox("Использовать 3 цвета в градиенте", &cfg.gradUse3Colors)) {
            PlayClick(cb, UiSoundEvent::Toggle);
            if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
        }
        auto gradPick = [&](const char* lbl, RgbColor& c) {
            float v[3] = { c.r, c.g, c.b };
            if (ImGui::ColorEdit3(lbl, v, ImGuiColorEditFlags_NoInputs)) {
                c = { v[0], v[1], v[2] };
                if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
            }
        };
        gradPick("Цвет 1", cfg.gradColor1);
        ImGui::SameLine(0, 14.0f * dpi);
        gradPick("Цвет 2", cfg.gradColor2);
        if (cfg.gradUse3Colors) {
            ImGui::SameLine(0, 14.0f * dpi);
            gradPick("Цвет 3", cfg.gradColor3);
        }
    }

    ImGui::Dummy(ImVec2(0, 8.0f * dpi));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderFloat("##AnimSpeed", &cfg.themeAnimSpeed, 0.1f, 3.0f, "Скорость перелива: %.2fx")) {
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    int satPct = static_cast<int>(std::lround(cfg.themeAnimSaturation * 100.0f));
    if (ImGui::SliderInt("##AnimSat", &satPct, 20, 150, "Насыщенность: %d%%")) {
        cfg.themeAnimSaturation = static_cast<float>(satPct) / 100.0f;
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    int briPct = static_cast<int>(std::lround(cfg.themeAnimBrightness * 100.0f));
    if (ImGui::SliderInt("##AnimBri", &briPct, 50, 140, "Яркость: %d%%")) {
        cfg.themeAnimBrightness = static_cast<float>(briPct) / 100.0f;
        if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
    }

    ImGui::Dummy(ImVec2(0, 10.0f * dpi));
    ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
    ImGui::TextUnformatted("Зоны применения анимации и градиентов:");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 4.0f * dpi));

    auto zoneCheck = [&](const char* lbl, bool& flag) {
        if (ImGui::Checkbox(lbl, &flag)) {
            PlayClick(cb, UiSoundEvent::Toggle);
            if (cb.onAppearanceConfigChanged) cb.onAppearanceConfigChanged();
        }
    };
    zoneCheck("Кнопки и переключатели", cfg.animZoneButtons);
    zoneCheck("Обводки карточек",       cfg.animZoneCardBorders);
    zoneCheck("Полоска заголовка",      cfg.animZoneTitlebar);
    zoneCheck("Визуализатор звука",     cfg.animZoneVisualizer);

    ImGui::Dummy(ImVec2(0, 12.0f * dpi));
    if (ImGui::Button("Сбросить внешний вид по умолчанию", ImVec2(ImGui::GetContentRegionAvail().x, 36.0f * dpi))) {
        PlayClick(cb);
        if (cb.onResetAppearance) cb.onResetAppearance();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void AppUI::RenderBottomDock(UiRenderContext& ctx, const UiActionCallbacks& cb, float width, float height) {
    const auto& P = Theme::Current();
    const float dpi = ctx.dpiScale;
    const bool isRec    = ctx.recStats && ctx.recStats->isRecording;
    const bool isPaused = ctx.recStats && ctx.recStats->isPaused;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, P.BgSidebar);
    ImGui::BeginChild("##BottomDock", ImVec2(width, height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 dp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(dp.x, dp.y), ImVec2(dp.x + width, dp.y), ColU32(P.CardBorder), 1.0f);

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
                                 isRec ? P.Danger : P.ButtonAccent,
                                 isRec ? P.DangerHover : P.ButtonHover,
                                 isRec ? P.TextPrimary : P.TextDark,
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
                                 isPaused ? P.Amber : P.BgElevated,
                                 isPaused ? P.Amber : P.BorderBright,
                                 isPaused ? P.TextDark : P.TextPrimary,
                                 dpi)) {
        PlayClick(cb);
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
    ImGui::PushStyleColor(ImGuiCol_Text, isRec ? P.AccentNeon : P.TextPrimary);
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
        ImGui::PushStyleColor(ImGuiCol_Text, P.TextSecondary);
        ImGui::TextUnformatted(statsBuf);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    } else if (ctx.toastAlpha > 0.02f && !ctx.toastMessage.empty()) {
        ImGui::SameLine(0, 16.0f * dpi);
        ImVec2 tSz = ImGui::CalcTextSize(ctx.toastMessage.c_str());
        ImGui::SetCursorPosY((height - tSz.y) * 0.5f);
        ImVec4 tc = ctx.toastIsError ? P.Danger : P.AccentHover;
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
                                 P.BgElevated, P.BorderBright, P.TextPrimary, dpi)) {
        PlayClick(cb);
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
        PlayClick(cb, UiSoundEvent::Toggle);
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

} // namespace camscreen
