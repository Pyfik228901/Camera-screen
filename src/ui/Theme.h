#pragma once

#include <imgui.h>
#include <filesystem>

namespace verdant {

struct EmeraldPalette {
    // Exact Cyber-Eco Dark Emerald Palette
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
};

} // namespace verdant
