#pragma once

#include <imgui.h>
#include <array>
#include <cstdint>

namespace camscreen {

enum class VectorIcon {
    Monitor,
    Window,
    Region,
    Mic,
    MicMuted,
    Headphones,
    Settings,
    Speaker,
    SpeakerMuted,
    RecordDot,
    StopSquare,
    PauseBars,
    PlayTriangle,
    Folder,
    Refresh,
    Cursor,
    Multitrack,
    Minimize,
    TrayDown,
    Maximize,
    Close
};

// Crisp procedural geometric vector icons + emerald cyber-eco custom widgets.
class UiWidgets {
public:
    static void DrawIcon(ImDrawList* dl, VectorIcon icon, ImVec2 center, float size, ImU32 color, float thickness = 1.75f);

    static bool CapsuleToggle(const char* id, bool* value, float dpiScale);

    static bool CapsuleButton(const char* id, const char* label, VectorIcon icon,
                              ImVec2 size, ImVec4 fillCol, ImVec4 hoverCol, ImVec4 textCol,
                              float dpiScale, float glowPulse = 0.0f);

    static bool IconButton(const char* id, VectorIcon icon, float boxSize,
                           ImVec4 iconCol, ImVec4 hoverBg, float dpiScale, const char* tooltip = nullptr);

    static bool NavModeButton(const char* id, const char* label, VectorIcon icon,
                              bool active, float width, float height, float dpiScale);

    // Segmented capsule pill bar (returns true if selection changed)
    static bool SegmentedPills(const char* id, int* currentIdx, const char* const* labels,
                               int count, float height, float dpiScale);

    // Horizontal VU meter with smooth peak hold and optional Noise Gate threshold indicator
    static void DrawVuMeter(const char* id, float rmsDb, float peakHoldDb,
                            bool muted, bool showGateLine, float gateThreshDb,
                            float width, float height, float dpiScale);

    // High-FPS mirrored studio waveform visualizer
    static void DrawWaveform(const char* id, const float* bins, size_t count,
                             ImVec4 waveColor, bool showGateLine, float gateThreshDb,
                             ImVec2 size, float dpiScale, const char* cornerLabel = nullptr);
};

} // namespace camscreen
