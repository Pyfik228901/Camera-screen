#include "ui/Theme.h"
#include "core/Logger.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace verdant {

namespace {

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

} // namespace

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

    auto& c = s.Colors;
    c[ImGuiCol_Text]                 = EmeraldPalette::TextPrimary;
    c[ImGuiCol_TextDisabled]         = EmeraldPalette::TextSecondary;
    c[ImGuiCol_WindowBg]             = EmeraldPalette::BgWindow;
    c[ImGuiCol_ChildBg]              = EmeraldPalette::BgCard;
    c[ImGuiCol_PopupBg]              = EmeraldPalette::BgElevated;
    c[ImGuiCol_Border]               = EmeraldPalette::Border;
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);

    c[ImGuiCol_FrameBg]              = EmeraldPalette::BgInput;
    c[ImGuiCol_FrameBgHovered]       = EmeraldPalette::BgElevated;
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.110f, 0.200f, 0.149f, 1.0f);

    c[ImGuiCol_TitleBg]              = EmeraldPalette::BgWindow;
    c[ImGuiCol_TitleBgActive]        = EmeraldPalette::BgWindow;
    c[ImGuiCol_TitleBgCollapsed]     = EmeraldPalette::BgWindow;
    c[ImGuiCol_MenuBarBg]            = EmeraldPalette::BgSidebar;

    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.039f, 0.067f, 0.051f, 0.45f);
    c[ImGuiCol_ScrollbarGrab]        = EmeraldPalette::Border;
    c[ImGuiCol_ScrollbarGrabHovered] = EmeraldPalette::BorderBright;
    c[ImGuiCol_ScrollbarGrabActive]  = EmeraldPalette::Accent;

    c[ImGuiCol_CheckMark]            = EmeraldPalette::AccentNeon;
    c[ImGuiCol_SliderGrab]           = EmeraldPalette::Accent;
    c[ImGuiCol_SliderGrabActive]     = EmeraldPalette::AccentNeon;

    c[ImGuiCol_Button]               = EmeraldPalette::BgElevated;
    c[ImGuiCol_ButtonHovered]        = ImVec4(0.125f, 0.227f, 0.173f, 1.0f);
    c[ImGuiCol_ButtonActive]         = ImVec4(0.063f, 0.420f, 0.294f, 1.0f);

    c[ImGuiCol_Header]               = EmeraldPalette::AccentMuted;
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.063f, 0.725f, 0.506f, 0.30f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.063f, 0.725f, 0.506f, 0.45f);

    c[ImGuiCol_Separator]            = EmeraldPalette::Border;
    c[ImGuiCol_SeparatorHovered]     = EmeraldPalette::Accent;
    c[ImGuiCol_SeparatorActive]      = EmeraldPalette::AccentNeon;

    c[ImGuiCol_PlotLines]            = EmeraldPalette::Accent;
    c[ImGuiCol_PlotLinesHovered]     = EmeraldPalette::AccentNeon;
    c[ImGuiCol_PlotHistogram]        = EmeraldPalette::Accent;
    c[ImGuiCol_PlotHistogramHovered] = EmeraldPalette::AccentHover;
    c[ImGuiCol_TextSelectedBg]       = ImVec4(0.063f, 0.725f, 0.506f, 0.35f);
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
    const auto usrShare = std::filesystem::path("/usr/share/verdantcap/assets/fonts");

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
    VLOG_INFO("Loaded Cyrillic fonts (DPI=%.2f, UI=%s, Mono=%s)",
              dpiScale, regPath.empty() ? "default" : "OK", monoPath.empty() ? "default" : "OK");
    return built;
}

} // namespace verdant
