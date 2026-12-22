#pragma once

#include "platform/Types.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace camscreen {

struct AppConfig {
    // Active UI mode
    AppMode activeMode = AppMode::Screen;

    // Screen capture
    CaptureSourceType  captureSource  = CaptureSourceType::Monitor;
    CaptureBackendPref captureBackend = CaptureBackendPref::Primary;
    int monitorIndex = 0;
    bool captureCursor = true;
    CaptureRegion region{};

    // Browser / Window tab capture options
    bool cropBrowserHeader     = false;
    int  browserCropTop        = 88;
    int  browserCropBottom     = 0;
    int  browserCropLeft       = 0;
    int  browserCropRight      = 0;
    bool recordWindowAudioOnly = false;
    uint32_t activeWindowPid   = 0; // Runtime PID of selected window/browser (not persisted)
    std::string activeWindowProcessName; // Runtime process name for Linux PipeWire matching

    // Screen audio routing
    bool recordSystemAudio  = true;
    bool recordMicAudio     = true;
    bool recordDiscordAudio = false;

    // Audio devices & mixer
    std::string micDeviceId;    // Empty = system default
    std::string renderDeviceId; // Empty = system default
    float micVolume     = 1.0f;
    float systemVolume  = 0.85f;
    float discordVolume = 1.0f;
    bool  micMuted      = false;
    bool  systemMuted   = false;
    bool  discordMuted  = false;

    // Voice DSP
    float micGainDb                 = 0.0f;   // -24 .. +24 dB
    bool  noiseSuppressionEnabled   = true;   // Real-time spectral noise suppression (On / Off)
    float noiseSuppressionStrength  = 0.75f;  // 0.0 .. 1.0
    bool  whisperSuppressionEnabled = true;   // Suppress quiet whispers, breath & faint background speech
    bool  noiseGateEnabled          = true;
    float noiseGateThresholdDb      = -42.0f; // -60 .. -10 dB
    VoiceFormat voiceFormat         = VoiceFormat::WAV;
    int audioBitrateKbps            = 192;    // 96 .. 320

    // Discord Call mode
    bool  discordMultitrack    = true;  // true = separate tracks, false = mixed single track
    bool  discordCaptureVideo  = false; // Optional capture of Discord window
    bool  discordAllowFallback = true;  // Fallback to system loopback if process capture unavailable
    float discordGainDb        = 8.0f;  // -12 .. +24 dB boost for quiet Discord peers
    bool  discordAutoBoost     = true;  // Real-time voice leveler / AGC for Discord peers

    // Video encoding
    VideoCodec       videoCodec       = VideoCodec::H264;
    VideoContainer   videoContainer   = VideoContainer::MP4;
    HwEncoderPref    hwEncoderPref    = HwEncoderPref::Auto;
    ResolutionPreset resolutionPreset = ResolutionPreset::Native;
    int targetFps        = 60;
    int videoBitrateMbps = 14;

    // Output directories (videos and audio; audio defaults to outputDirectory if audioDirectory is empty)
    std::string outputDirectory;
    std::string audioDirectory;

    // Window & tray behavior
    int  windowWidth  = 1240;
    int  windowHeight = 780;
    bool minimizeToTrayOnClose = false;

    // Portable global hotkeys
    HotkeyBinding hotkeyRecord { kModNone, kKeyF9  };
    HotkeyBinding hotkeyPause  { kModNone, kKeyF10 };
    HotkeyBinding hotkeyMute   { kModNone, kKeyF8  };

    // UI Sound Engine
    bool          uiSoundsEnabled = true;
    float         uiSoundsVolume  = 0.55f; // 0.0 .. 1.0
    UiSoundPreset uiSoundPreset   = UiSoundPreset::SoftMechanical;

    // Custom Background
    std::string bgImagePath;
    BgScaleMode bgScaleMode   = BgScaleMode::Cover;
    float       bgDimming     = 0.45f; // 0.0 .. 0.90
    float       bgCardOpacity = 0.88f; // 0.25 .. 1.0
    float       bgBlurAmount  = 0.0f;  // 0.0 .. 1.0

    // Theme Colors & Animated Theme Engine
    ThemePreset   themePreset   = ThemePreset::EmeraldGreen;
    RgbColor      accentPrimary   { 16.0f / 255.0f, 185.0f / 255.0f, 129.0f / 255.0f };
    RgbColor      accentSecondary {  0.0f / 255.0f, 230.0f / 255.0f, 118.0f / 255.0f };
    RgbColor      panelColor      { 17.0f / 255.0f,  29.0f / 255.0f,  22.0f / 255.0f };
    RgbColor      textColor       {232.0f / 255.0f, 245.0f / 255.0f, 236.0f / 255.0f };
    ThemeAnimMode themeAnimMode       = ThemeAnimMode::Static;
    float         themeAnimSpeed      = 1.0f; // 0.1 .. 3.0
    float         themeAnimSaturation = 1.0f; // 0.2 .. 1.5
    float         themeAnimBrightness = 1.0f; // 0.5 .. 1.4
    RgbColor      gradColor1 { 16.0f / 255.0f, 185.0f / 255.0f, 129.0f / 255.0f };
    RgbColor      gradColor2 {  6.0f / 255.0f, 182.0f / 255.0f, 212.0f / 255.0f };
    RgbColor      gradColor3 {139.0f / 255.0f,  92.0f / 255.0f, 246.0f / 255.0f };
    bool          gradUse3Colors = false;
    bool          animZoneButtons     = true;
    bool          animZoneCardBorders = true;
    bool          animZoneTitlebar    = true;
    bool          animZoneVisualizer  = true;

    void ResetAppearanceDefaults();
    bool Load(const std::filesystem::path& path,
              const std::string& defaultVideoDir,
              const std::string& defaultAudioDir);
    bool Save(const std::filesystem::path& path) const;
    void Sanitize(const std::string& defaultVideoDir, const std::string& defaultAudioDir);
};

} // namespace camscreen
