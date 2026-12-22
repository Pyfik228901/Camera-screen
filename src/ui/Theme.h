#pragma once

#include "core/Config.h"
#include <imgui.h>
#include <filesystem>

namespace camscreen {

struct EmeraldPalette {
    // Default Cyber-Eco Dark Emerald Palette ("Изумрудная классика")
    static constexpr ImVec4 BgWindow      { 0.039f, 0.067f, 0.051f, 1.00f }; // #0A110D
    static constexpr ImVec4 BgSidebar     { 0.055f, 0.094f, 0.071f, 1.00f }; // #0E1812
    static constexpr ImVec4 BgCard        { 0.067f, 0.114f, 0.086f, 1.00f }; // #111D16
    static constexpr ImVec4 BgElevated    { 0.086f, 0.149f, 0.114f, 1.00f }; // #16261D
    static constexpr ImVec4 BgInput       { 0.047f, 0.082f, 0.063f, 1.00f }; // #0C1510
    static constexpr ImVec4 Border        { 0.137f, 0.239f, 0.180f, 1.00f }; // #233D2E
    static constexpr ImVec4 BorderBright  { 0.180f, 0.322f, 0.239f, 1.00f }; // #2E523D

    static constexpr ImVec4 Accent        { 0.063f, 0.725f, 0.506f, 1.00f }; // #10B981
    static constexpr ImVec4 AccentNeon    { 0.000f, 0.902f, 0.463f, 1.00f }; // #00E676
    static constexpr ImVec4 AccentHover   { 0.204f, 0.827f, 0.600f, 1.00f }; // #34D399
    static constexpr ImVec4 AccentMuted   { 0.063f, 0.725f, 0.506f, 0.18f };

    static constexpr ImVec4 TextPrimary   { 0.910f, 0.961f, 0.925f, 1.00f }; // #E8F5EC
    static constexpr ImVec4 TextSecondary { 0.541f, 0.659f, 0.588f, 1.00f }; // #8AA896
    static constexpr ImVec4 TextDark      { 0.031f, 0.082f, 0.055f, 1.00f };

    static constexpr ImVec4 Danger        { 0.937f, 0.267f, 0.325f, 1.00f };
    static constexpr ImVec4 DangerHover   { 0.973f, 0.400f, 0.451f, 1.00f };
    static constexpr ImVec4 Amber         { 0.961f, 0.682f, 0.204f, 1.00f };
};

// Live per-frame resolved palette (supports custom colors, frosted glass alpha, and animated color flow)
struct RuntimePalette {
    ImVec4 BgWindow      = EmeraldPalette::BgWindow;
    ImVec4 BgSidebar     = EmeraldPalette::BgSidebar;
    ImVec4 BgCard        = EmeraldPalette::BgCard;
    ImVec4 BgElevated    = EmeraldPalette::BgElevated;
    ImVec4 BgInput       = EmeraldPalette::BgInput;
    ImVec4 Border        = EmeraldPalette::Border;
    ImVec4 BorderBright  = EmeraldPalette::BorderBright;

    ImVec4 Accent        = EmeraldPalette::Accent;
    ImVec4 AccentNeon    = EmeraldPalette::AccentNeon;
    ImVec4 AccentHover   = EmeraldPalette::AccentHover;
    ImVec4 AccentMuted   = EmeraldPalette::AccentMuted;

    // Zone-scoped live colors (static or animated depending on user zone toggles)
    ImVec4 ButtonAccent      = EmeraldPalette::Accent;
    ImVec4 ButtonHover       = EmeraldPalette::AccentHover;
    ImVec4 CardBorder        = EmeraldPalette::Border;
    ImVec4 TitlebarLeft      = EmeraldPalette::Accent;
    ImVec4 TitlebarRight     = EmeraldPalette::AccentNeon;
    ImVec4 VisualizerLeft    = EmeraldPalette::Accent;
    ImVec4 VisualizerRight   = EmeraldPalette::AccentNeon;

    ImVec4 TextPrimary   = EmeraldPalette::TextPrimary;
    ImVec4 TextSecondary = EmeraldPalette::TextSecondary;
    ImVec4 TextDark      = EmeraldPalette::TextDark;

    ImVec4 Danger        = EmeraldPalette::Danger;
    ImVec4 DangerHover   = EmeraldPalette::DangerHover;
    ImVec4 Amber         = EmeraldPalette::Amber;

    bool   hasCustomBg   = false;
    bool   isAnimated    = false;
    bool   animButtons   = true;
    bool   animCards     = true;
    bool   animTitlebar  = true;
    bool   animVis       = true;
    float  animPhase     = 0.0f;
};

struct UiFonts {
    ImFont* regular  = nullptr;
    ImFont* semibold = nullptr;
    ImFont* bold     = nullptr;
    ImFont* title    = nullptr;
    ImFont* mono     = nullptr;
    ImFont* monoBig  = nullptr;
};

class Theme {
public:
    static void ApplyStyle(float dpiScale);
    static bool LoadFonts(float dpiScale, const std::filesystem::path& exeDir, UiFonts& outFonts);

    static void ApplyPresetToConfig(ThemePreset preset, AppConfig& cfg);
    static const char* PresetName(ThemePreset preset);
    static ImVec4 PresetSwatch(ThemePreset preset);

    // Called every frame before ImGui widgets to drive static/animated colors + frosted glass alpha
    static void UpdateRuntime(const AppConfig& cfg, float dt, float audioLevel, bool hasBackgroundImage);
    static const RuntimePalette& Current();

    // Fast ImDrawList vertex-gradient bar (zero extra shaders, 60+ FPS)
    static void DrawGradientBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImVec4 colLeft, ImVec4 colRight);
};

} // namespace camscreen
