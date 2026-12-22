#pragma once

#include "platform/Types.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace verdant {

struct AppConfig {
    // Active UI mode
    AppMode activeMode = AppMode::Screen;

    // Screen capture
    CaptureSourceType  captureSource  = CaptureSourceType::Monitor;
    CaptureBackendPref captureBackend = CaptureBackendPref::Primary;
    int monitorIndex = 0;
    bool captureCursor = true;
    CaptureRegion region{};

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
    float micGainDb            = 0.0f;   // -24 .. +24 dB
    bool  noiseGateEnabled     = true;
    float noiseGateThresholdDb = -42.0f; // -60 .. -10 dB
    VoiceFormat voiceFormat    = VoiceFormat::WAV;
    int audioBitrateKbps       = 192;    // 96 .. 320

    // Discord Call mode
    bool discordMultitrack    = true;  // true = separate tracks, false = mixed single track
    bool discordCaptureVideo  = false; // Optional capture of Discord window
    bool discordAllowFallback = true;  // Fallback to system loopback if process capture unavailable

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

    bool Load(const std::filesystem::path& path,
              const std::string& defaultVideoDir,
              const std::string& defaultAudioDir);
    bool Save(const std::filesystem::path& path) const;
    void Sanitize(const std::string& defaultVideoDir, const std::string& defaultAudioDir);
};

} // namespace verdant
