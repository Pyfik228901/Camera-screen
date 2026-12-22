#include "ui/Theme.h"
#include "core/Logger.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace camscreen {

namespace {

RuntimePalette g_palette{};
float g_animClock = 0.0f;
float g_smoothAudio = 0.0f;

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

ImVec4 MakeCol(const RgbColor& c, float a = 1.0f) {
    return ImVec4(std::clamp(c.r, 0.0f, 1.0f),
                  std::clamp(c.g, 0.0f, 1.0f),
                  std::clamp(c.b, 0.0f, 1.0f),
                  std::clamp(a, 0.0f, 1.0f));
}

ImVec4 LerpCol(const ImVec4& a, const ImVec4& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return ImVec4(a.x + (b.x - a.x) * t,
                  a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t,
                  a.w + (b.w - a.w) * t);
}

ImVec4 ScaleRgb(const ImVec4& c, float mul, float alphaOverride = -1.0f) {
    return ImVec4(std::clamp(c.x * mul, 0.0f, 1.0f),
                  std::clamp(c.y * mul, 0.0f, 1.0f),
                  std::clamp(c.z * mul, 0.0f, 1.0f),
                  alphaOverride >= 0.0f ? std::clamp(alphaOverride, 0.0f, 1.0f) : c.w);
}

ImVec4 AdjustHsv(const ImVec4& rgb, float hueShift, float satMul, float valMul) {
    float h = 0.0f, s = 0.0f, v = 0.0f;
    ImGui::ColorConvertRGBtoHSV(rgb.x, rgb.y, rgb.z, h, s, v);
    h = std::fmod(h + hueShift, 1.0f);
    if (h < 0.0f) h += 1.0f;
    s = std::clamp(s * satMul, 0.0f, 1.0f);
    v = std::clamp(v * valMul, 0.0f, 1.0f);
    float r = 0.0f, g = 0.0f, b = 0.0f;
    ImGui::ColorConvertHSVtoRGB(h, s, v, r, g, b);
    return ImVec4(r, g, b, rgb.w);
}

ImVec4 SampleCustomGradient(const AppConfig& cfg, float phase01) {
    phase01 = phase01 - std::floor(phase01);
    const ImVec4 c1 = MakeCol(cfg.gradColor1);
    const ImVec4 c2 = MakeCol(cfg.gradColor2);
    if (!cfg.gradUse3Colors) {
        // Ping-pong smooth cosine wave between color 1 and color 2
        const float w = 0.5f - 0.5f * std::cos(phase01 * 6.2831853f);
        return LerpCol(c1, c2, w);
    }
    const ImVec4 c3 = MakeCol(cfg.gradColor3);
    const float seg = phase01 * 3.0f;
    if (seg < 1.0f) return LerpCol(c1, c2, seg);
    if (seg < 2.0f) return LerpCol(c2, c3, seg - 1.0f);
    return LerpCol(c3, c1, seg - 2.0f);
}

void SyncImGuiColors(const RuntimePalette& P) {
    auto& c = ImGui::GetStyle().Colors;
    c[ImGuiCol_Text]                 = P.TextPrimary;
    c[ImGuiCol_TextDisabled]         = P.TextSecondary;
    c[ImGuiCol_WindowBg]             = P.hasCustomBg ? ImVec4(0, 0, 0, 0) : P.BgWindow;
    c[ImGuiCol_ChildBg]              = P.BgCard;
    c[ImGuiCol_PopupBg]              = ImVec4(P.BgElevated.x, P.BgElevated.y, P.BgElevated.z, 0.97f);
    c[ImGuiCol_Border]               = P.CardBorder;
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);

    c[ImGuiCol_FrameBg]              = P.BgInput;
    c[ImGuiCol_FrameBgHovered]       = P.BgElevated;
    c[ImGuiCol_FrameBgActive]        = LerpCol(P.BgElevated, P.Accent, 0.24f);

    c[ImGuiCol_TitleBg]              = P.BgWindow;
    c[ImGuiCol_TitleBgActive]        = P.BgWindow;
    c[ImGuiCol_TitleBgCollapsed]     = P.BgWindow;
    c[ImGuiCol_MenuBarBg]            = P.BgSidebar;

    c[ImGuiCol_ScrollbarBg]          = ImVec4(P.BgWindow.x, P.BgWindow.y, P.BgWindow.z, 0.40f);
    c[ImGuiCol_ScrollbarGrab]        = P.Border;
    c[ImGuiCol_ScrollbarGrabHovered] = P.BorderBright;
    c[ImGuiCol_ScrollbarGrabActive]  = P.Accent;

    c[ImGuiCol_CheckMark]            = P.AccentNeon;
    c[ImGuiCol_SliderGrab]           = P.ButtonAccent;
    c[ImGuiCol_SliderGrabActive]     = P.AccentNeon;

    c[ImGuiCol_Button]               = P.BgElevated;
    c[ImGuiCol_ButtonHovered]        = LerpCol(P.BgElevated, P.ButtonAccent, 0.30f);
    c[ImGuiCol_ButtonActive]         = LerpCol(P.BgElevated, P.ButtonAccent, 0.55f);

    c[ImGuiCol_Header]               = ImVec4(P.Accent.x, P.Accent.y, P.Accent.z, 0.22f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(P.Accent.x, P.Accent.y, P.Accent.z, 0.34f);
    c[ImGuiCol_HeaderActive]         = ImVec4(P.Accent.x, P.Accent.y, P.Accent.z, 0.48f);

    c[ImGuiCol_Separator]            = P.Border;
    c[ImGuiCol_SeparatorHovered]     = P.Accent;
    c[ImGuiCol_SeparatorActive]      = P.AccentNeon;

    c[ImGuiCol_PlotLines]            = P.VisualizerLeft;
    c[ImGuiCol_PlotLinesHovered]     = P.VisualizerRight;
    c[ImGuiCol_PlotHistogram]        = P.VisualizerLeft;
    c[ImGuiCol_PlotHistogramHovered] = P.VisualizerRight;
    c[ImGuiCol_TextSelectedBg]       = ImVec4(P.Accent.x, P.Accent.y, P.Accent.z, 0.35f);
}

} // namespace

const RuntimePalette& Theme::Current() {
    return g_palette;
}

const char* Theme::PresetName(ThemePreset preset) {
    switch (preset) {
        case ThemePreset::EmeraldGreen: return "Изумрудная классика";
        case ThemePreset::CyberCyan:    return "Cyber Cyan";
        case ThemePreset::NeonViolet:   return "Neon Violet";
        case ThemePreset::CrimsonRed:   return "Crimson Red";
        case ThemePreset::AmberGold:    return "Amber Gold";
        case ThemePreset::StealthMono:  return "Stealth Mono";
        case ThemePreset::Custom:       return "Пользовательская";
    }
    return "Изумрудная классика";
}

ImVec4 Theme::PresetSwatch(ThemePreset preset) {
    switch (preset) {
        case ThemePreset::EmeraldGreen: return ImVec4(16/255.f, 185/255.f, 129/255.f, 1.f);
        case ThemePreset::CyberCyan:    return ImVec4( 6/255.f, 182/255.f, 212/255.f, 1.f);
        case ThemePreset::NeonViolet:   return ImVec4(139/255.f, 92/255.f, 246/255.f, 1.f);
        case ThemePreset::CrimsonRed:   return ImVec4(239/255.f, 68/255.f,  68/255.f, 1.f);
        case ThemePreset::AmberGold:    return ImVec4(245/255.f, 158/255.f, 11/255.f, 1.f);
        case ThemePreset::StealthMono:  return ImVec4(156/255.f, 163/255.f, 175/255.f, 1.f);
        case ThemePreset::Custom:       return g_palette.Accent;
    }
    return EmeraldPalette::Accent;
}

void Theme::ApplyPresetToConfig(ThemePreset preset, AppConfig& cfg) {
    cfg.themePreset = preset;
    switch (preset) {
        case ThemePreset::EmeraldGreen:
            cfg.accentPrimary   = { 16/255.f, 185/255.f, 129/255.f };
            cfg.accentSecondary = {  0/255.f, 230/255.f, 118/255.f };
            cfg.panelColor      = { 17/255.f,  29/255.f,  22/255.f };
            cfg.textColor       = {232/255.f, 245/255.f, 236/255.f };
            break;
        case ThemePreset::CyberCyan:
            cfg.accentPrimary   = {  6/255.f, 182/255.f, 212/255.f };
            cfg.accentSecondary = { 34/255.f, 211/255.f, 238/255.f };
            cfg.panelColor      = { 15/255.f,  28/255.f,  36/255.f };
            cfg.textColor       = {230/255.f, 247/255.f, 250/255.f };
            break;
        case ThemePreset::NeonViolet:
            cfg.accentPrimary   = {139/255.f,  92/255.f, 246/255.f };
            cfg.accentSecondary = {192/255.f, 132/255.f, 252/255.f };
            cfg.panelColor      = { 24/255.f,  18/255.f,  38/255.f };
            cfg.textColor       = {241/255.f, 236/255.f, 250/255.f };
            break;
        case ThemePreset::CrimsonRed:
            cfg.accentPrimary   = {239/255.f,  68/255.f,  68/255.f };
            cfg.accentSecondary = {251/255.f, 113/255.f, 133/255.f };
            cfg.panelColor      = { 34/255.f,  18/255.f,  22/255.f };
            cfg.textColor       = {250/255.f, 236/255.f, 238/255.f };
            break;
        case ThemePreset::AmberGold:
            cfg.accentPrimary   = {245/255.f, 158/255.f,  11/255.f };
            cfg.accentSecondary = {252/255.f, 211/255.f,  77/255.f };
            cfg.panelColor      = { 33/255.f,  26/255.f,  14/255.f };
            cfg.textColor       = {250/255.f, 244/255.f, 230/255.f };
            break;
        case ThemePreset::StealthMono:
            cfg.accentPrimary   = {156/255.f, 163/255.f, 175/255.f };
            cfg.accentSecondary = {229/255.f, 231/255.f, 235/255.f };
            cfg.panelColor      = { 22/255.f,  24/255.f,  26/255.f };
            cfg.textColor       = {243/255.f, 244/255.f, 246/255.f };
            break;
        case ThemePreset::Custom:
            break;
    }
}

void Theme::UpdateRuntime(const AppConfig& cfg, float dt, float audioLevel, bool hasBackgroundImage) {
    dt = std::clamp(dt, 0.0f, 0.05f);
    g_animClock += dt * cfg.themeAnimSpeed;
    if (g_animClock > 10000.0f) g_animClock = std::fmod(g_animClock, 100.0f);

    // Smooth audio envelope (fast attack, smooth release) for Audio-Reactive mode
    const float audioClamp = std::clamp(audioLevel, 0.0f, 1.0f);
    const float k = (audioClamp > g_smoothAudio) ? (1.0f - std::exp(-24.0f * dt))
                                                 : (1.0f - std::exp(-6.5f * dt));
    g_smoothAudio += (audioClamp - g_smoothAudio) * k;

    RuntimePalette P{};
    P.hasCustomBg  = hasBackgroundImage;
    P.isAnimated   = (cfg.themeAnimMode != ThemeAnimMode::Static);
    P.animButtons  = cfg.animZoneButtons;
    P.animCards    = cfg.animZoneCardBorders;
    P.animTitlebar = cfg.animZoneTitlebar;
    P.animVis      = cfg.animZoneVisualizer;
    P.animPhase    = g_animClock;

    const ImVec4 basePanel   = MakeCol(cfg.panelColor);
    const ImVec4 baseText    = MakeCol(cfg.textColor);
    const ImVec4 staticAcc1  = MakeCol(cfg.accentPrimary);
    const ImVec4 staticAcc2  = MakeCol(cfg.accentSecondary);

    const float cardAlpha    = hasBackgroundImage ? std::clamp(cfg.bgCardOpacity, 0.25f, 1.0f) : 1.0f;
    const float sidebarAlpha = hasBackgroundImage ? std::clamp(cfg.bgCardOpacity * 0.92f, 0.28f, 0.96f) : 1.0f;
    const float inputAlpha   = hasBackgroundImage ? std::clamp(cfg.bgCardOpacity * 0.85f, 0.30f, 0.95f) : 1.0f;

    P.BgWindow     = ScaleRgb(basePanel, 0.58f, hasBackgroundImage ? 0.0f : 1.0f);
    P.BgSidebar    = ScaleRgb(basePanel, 0.82f, sidebarAlpha);
    P.BgCard       = ImVec4(basePanel.x, basePanel.y, basePanel.z, cardAlpha);
    P.BgElevated   = ScaleRgb(basePanel, 1.32f, std::min(1.0f, cardAlpha + 0.06f));
    P.BgInput      = ScaleRgb(basePanel, 0.72f, inputAlpha);
    P.Border       = ScaleRgb(basePanel, 2.05f, 0.95f);
    P.BorderBright = ScaleRgb(basePanel, 2.75f, 0.98f);

    P.TextPrimary   = baseText;
    P.TextSecondary = LerpCol(baseText, basePanel, 0.42f);
    P.TextSecondary.w = 1.0f;
    P.TextDark      = ScaleRgb(basePanel, 0.45f, 1.0f);

    ImVec4 animAcc1 = staticAcc1;
    ImVec4 animAcc2 = staticAcc2;

    switch (cfg.themeAnimMode) {
        case ThemeAnimMode::Static:
            animAcc1 = AdjustHsv(staticAcc1, 0.0f, cfg.themeAnimSaturation, cfg.themeAnimBrightness);
            animAcc2 = AdjustHsv(staticAcc2, 0.0f, cfg.themeAnimSaturation, cfg.themeAnimBrightness);
            break;
        case ThemeAnimMode::RgbHueShift: {
            const float hue1 = std::fmod(g_animClock * 0.14f, 1.0f);
            const float hue2 = std::fmod(hue1 + 0.14f, 1.0f);
            float r1, g1, b1, r2, g2, b2;
            const float sat = std::clamp(0.82f * cfg.themeAnimSaturation, 0.15f, 1.0f);
            const float val = std::clamp(0.88f * cfg.themeAnimBrightness, 0.35f, 1.0f);
            ImGui::ColorConvertHSVtoRGB(hue1, sat, val, r1, g1, b1);
            ImGui::ColorConvertHSVtoRGB(hue2, sat, std::min(1.0f, val * 1.12f), r2, g2, b2);
            animAcc1 = ImVec4(r1, g1, b1, 1.0f);
            animAcc2 = ImVec4(r2, g2, b2, 1.0f);
            break;
        }
        case ThemeAnimMode::CustomGradient: {
            const float ph1 = g_animClock * 0.18f;
            const float ph2 = ph1 + 0.25f;
            animAcc1 = AdjustHsv(SampleCustomGradient(cfg, ph1), 0.0f, cfg.themeAnimSaturation, cfg.themeAnimBrightness);
            animAcc2 = AdjustHsv(SampleCustomGradient(cfg, ph2), 0.0f, cfg.themeAnimSaturation, cfg.themeAnimBrightness);
            break;
        }
        case ThemeAnimMode::BreathingGlow: {
            const float breath = 0.5f + 0.5f * std::sin(g_animClock * 2.2f);
            const float vMul = cfg.themeAnimBrightness * (0.72f + 0.42f * breath);
            const float sMul = cfg.themeAnimSaturation * (0.88f + 0.22f * breath);
            animAcc1 = AdjustHsv(staticAcc1, 0.0f, sMul, vMul);
            animAcc2 = AdjustHsv(staticAcc2, 0.0f, sMul, std::min(1.45f, vMul * 1.1f));
            break;
        }
        case ThemeAnimMode::AudioReactive: {
            const float energy = g_smoothAudio;
            const float vMul = cfg.themeAnimBrightness * (0.68f + 0.62f * energy);
            const float sMul = cfg.themeAnimSaturation * (0.78f + 0.45f * energy);
            const float hOff = 0.08f * energy;
            animAcc1 = AdjustHsv(staticAcc1, hOff, sMul, vMul);
            animAcc2 = AdjustHsv(staticAcc2, hOff * 1.5f, sMul, std::min(1.5f, vMul * 1.15f));
            break;
        }
    }

    P.Accent      = animAcc1;
    P.AccentNeon  = animAcc2;
    P.AccentHover = LerpCol(animAcc1, ImVec4(1, 1, 1, 1), 0.22f);
    P.AccentMuted = ImVec4(animAcc1.x, animAcc1.y, animAcc1.z, 0.20f);

    // Apply zone scoping cleanly
    P.ButtonAccent    = cfg.animZoneButtons     ? animAcc1 : staticAcc1;
    P.ButtonHover     = cfg.animZoneButtons     ? P.AccentHover : LerpCol(staticAcc1, ImVec4(1, 1, 1, 1), 0.22f);
    P.CardBorder      = cfg.animZoneCardBorders
        ? LerpCol(P.Border, animAcc1, P.isAnimated ? (0.34f + (cfg.themeAnimMode == ThemeAnimMode::AudioReactive ? 0.40f * g_smoothAudio : 0.14f)) : 0.18f)
        : P.Border;
    P.TitlebarLeft    = cfg.animZoneTitlebar    ? animAcc1 : staticAcc1;
    P.TitlebarRight   = cfg.animZoneTitlebar    ? animAcc2 : staticAcc2;
    P.VisualizerLeft  = cfg.animZoneVisualizer  ? animAcc1 : staticAcc1;
    P.VisualizerRight = cfg.animZoneVisualizer  ? animAcc2 : staticAcc2;

    g_palette = P;
    if (ImGui::GetCurrentContext()) {
        SyncImGuiColors(g_palette);
    }
}

void Theme::DrawGradientBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImVec4 colLeft, ImVec4 colRight) {
    if (!dl || p1.x <= p0.x || p1.y <= p0.y) return;
    const ImU32 cL = ImGui::ColorConvertFloat4ToU32(colLeft);
    const ImU32 cR = ImGui::ColorConvertFloat4ToU32(colRight);
    dl->AddRectFilledMultiColor(p0, p1, cL, cR, cR, cL);
}

void Theme::ApplyStyle(float dpiScale) {
    dpiScale = std::clamp(dpiScale, 1.0f, 2.5f);

    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle{};

    s.WindowRounding    = 0.0f;
    s.ChildRounding     = std::round(14.0f * dpiScale);
    s.FrameRounding     = std::round(12.0f * dpiScale);
    s.PopupRounding     = std::round(14.0f * dpiScale);
    s.ScrollbarRounding = std::round(12.0f * dpiScale);
    s.GrabRounding      = std::round(12.0f * dpiScale);
    s.TabRounding       = std::round(12.0f * dpiScale);

    s.WindowBorderSize  = 0.0f;
    s.ChildBorderSize   = 1.0f;
    s.PopupBorderSize   = 1.0f;
    s.FrameBorderSize   = 1.0f;

    s.WindowPadding     = ImVec2(std::round(14.0f * dpiScale), std::round(14.0f * dpiScale));
    s.FramePadding      = ImVec2(std::round(12.0f * dpiScale), std::round(7.0f * dpiScale));
    s.ItemSpacing       = ImVec2(std::round(10.0f * dpiScale), std::round(8.0f * dpiScale));
    s.ItemInnerSpacing  = ImVec2(std::round(8.0f * dpiScale), std::round(6.0f * dpiScale));
    s.ScrollbarSize     = std::round(10.0f * dpiScale);
    s.GrabMinSize       = std::round(14.0f * dpiScale);

    SyncImGuiColors(g_palette);
}

bool Theme::LoadFonts(float dpiScale, const std::filesystem::path& exeDir, UiFonts& outFonts) {
    dpiScale = std::clamp(dpiScale, 1.0f, 2.5f);
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    auto findFirstExisting = [&](const std::vector<std::filesystem::path>& candidates) -> std::string {
        for (const auto& p : candidates) {
            std::error_code ec;
            if (std::filesystem::exists(p, ec)) {
                return PathToUtf8(p);
            }
        }
        return {};
    };

    const auto bundled = exeDir / "assets" / "fonts";
    const auto parentBundled = exeDir.parent_path() / "assets" / "fonts";
    const auto usrShare = std::filesystem::path("/usr/share/camera-screen/assets/fonts");

    const std::string regPath = findFirstExisting({
        bundled / "Inter-Regular.ttf",
        parentBundled / "Inter-Regular.ttf",
        usrShare / "Inter-Regular.ttf",
#ifdef _WIN32
        "C:/Windows/Fonts/bahnschrift.ttf",
#else
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
    });

    const std::string semiPath = findFirstExisting({
        bundled / "Inter-SemiBold.ttf",
        parentBundled / "Inter-SemiBold.ttf",
        usrShare / "Inter-SemiBold.ttf",
    });

    const std::string boldPath = findFirstExisting({
        bundled / "Inter-Bold.ttf",
        parentBundled / "Inter-Bold.ttf",
        usrShare / "Inter-Bold.ttf",
#ifndef _WIN32
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
#endif
    });

    const std::string monoPath = findFirstExisting({
        bundled / "JetBrainsMono-Medium.ttf",
        parentBundled / "JetBrainsMono-Medium.ttf",
        usrShare / "JetBrainsMono-Medium.ttf",
#ifdef _WIN32
        "C:/Windows/Fonts/CascadiaMono.ttf",
#else
        "/usr/share/fonts/TTF/JetBrainsMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
#endif
    });

    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = true;

    static const ImWchar kRanges[] = {
        0x0020, 0x00FF,
        0x0400, 0x052F,
        0x2010, 0x205E,
        0x2190, 0x21FF,
        0x2DE0, 0x2DFF,
        0xA640, 0xA69F,
        0,
    };

    const float szReg   = std::round(15.0f * dpiScale);
    const float szSemi  = std::round(15.5f * dpiScale);
    const float szBold  = std::round(17.5f * dpiScale);
    const float szTitle = std::round(21.0f * dpiScale);
    const float szMono  = std::round(14.0f * dpiScale);
    const float szBigM  = std::round(24.0f * dpiScale);

    auto loadOrDefault = [&](const std::string& path, float size) -> ImFont* {
        if (!path.empty()) {
            ImFont* f = io.Fonts->AddFontFromFileTTF(path.c_str(), size, &cfg, kRanges);
            if (f) return f;
        }
        return io.Fonts->AddFontDefault();
    };

    outFonts.regular  = loadOrDefault(regPath, szReg);
    outFonts.semibold = loadOrDefault(semiPath.empty() ? regPath : semiPath, szSemi);
    outFonts.bold     = loadOrDefault(boldPath.empty() ? regPath : boldPath, szBold);
    outFonts.title    = loadOrDefault(boldPath.empty() ? regPath : boldPath, szTitle);
    outFonts.mono     = loadOrDefault(monoPath.empty() ? regPath : monoPath, szMono);
    outFonts.monoBig  = loadOrDefault(monoPath.empty() ? regPath : monoPath, szBigM);

    io.FontDefault = outFonts.regular;
    bool built = io.Fonts->Build();
    CSLOG_INFO("Loaded Cyrillic fonts (DPI=%.2f, UI=%s, Mono=%s)",
               dpiScale, regPath.empty() ? "default" : "OK", monoPath.empty() ? "default" : "OK");
    return built;
}

} // namespace camscreen
