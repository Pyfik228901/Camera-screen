#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace camscreen {

// Portable modifier bitmask (shared between Windows RegisterHotKey and Linux X11/Portal)
enum HotkeyMod : uint32_t {
    kModNone  = 0,
    kModAlt   = 1 << 0,
    kModCtrl  = 1 << 1,
    kModShift = 1 << 2
};

// Portable virtual key codes (intentionally aligned with ASCII A-Z / 0-9 and F1..F12)
enum PortableKey : uint32_t {
    kKeyNone = 0,
    kKeyF1   = 0x70,
    kKeyF2   = 0x71,
    kKeyF3   = 0x72,
    kKeyF4   = 0x73,
    kKeyF5   = 0x74,
    kKeyF6   = 0x75,
    kKeyF7   = 0x76,
    kKeyF8   = 0x77,
    kKeyF9   = 0x78,
    kKeyF10  = 0x79,
    kKeyF11  = 0x7A,
    kKeyF12  = 0x7B
};

enum class AppMode : int {
    Screen      = 0,
    Voice       = 1,
    DiscordCall = 2,
    Settings    = 3
};

enum class CaptureSourceType : int {
    Monitor = 0,
    Window  = 1,
    Region  = 2
};

enum class CaptureBackendPref : int {
    Primary  = 0, // Windows: WGC, Linux: Wayland Portal + PipeWire (or X11 Composite on X11)
    Fallback = 1  // Windows: DXGI Desktop Duplication, Linux: X11 SHM/Composite
};

enum class VideoCodec : int {
    H264 = 0,
    HEVC = 1
};

enum class VideoContainer : int {
    MP4 = 0,
    MKV = 1
};

enum class HwEncoderPref : int {
    Auto        = 0,
    VAAPI       = 1, // Linux AMD / Intel VA-API
    NVENC       = 2, // Linux NVIDIA CUDA/NVENC
    VulkanVideo = 3, // Linux Vulkan Video
    Software    = 4  // Fallback CPU encoder (libx264 / libx265)
};

enum class VoiceFormat : int {
    WAV  = 0,
    FLAC = 1,
    AAC  = 2,
    OGG  = 3
};

enum class ResolutionPreset : int {
    Native = 0,
    P1080  = 1,
    P1440  = 2,
    P720   = 3
};

struct HotkeyBinding {
    uint32_t modifiers = kModNone; // Bitmask of HotkeyMod
    uint32_t key       = kKeyNone; // PortableKey or 'A'..'Z' / '0'..'9'
};

struct CaptureRegion {
    int32_t x      = 100;
    int32_t y      = 100;
    int32_t width  = 1280;
    int32_t height = 720;
};

struct CropUvRect {
    float u0    = 0.0f;
    float v0    = 0.0f;
    float uSize = 1.0f;
    float vSize = 1.0f;
};

struct MonitorInfo {
    uint64_t    nativeId = 0; // HMONITOR on Windows, RandR RROutput/index on Linux
    int32_t     x = 0;
    int32_t     y = 0;
    uint32_t    width = 0;
    uint32_t    height = 0;
    bool        isPrimary = false;
    int         outputIndex = -1;
    std::string displayName; // UTF-8 display label
    std::string deviceName;  // Platform output identifier
};

struct WindowInfo {
    uint64_t    nativeId = 0; // HWND on Windows, X11 Window ID on Linux
    uint32_t    processId = 0;
    uint32_t    width = 0;
    uint32_t    height = 0;
    bool        isBrowser = false;
    bool        isMinimized = false;
    std::string title;
    std::string tabTitle;
    std::string browserName;
    std::string processName;
    std::string label;
};

enum class WindowCaptureStatus : int {
    Ok        = 0,
    Minimized = 1,
    Closed    = 2
};

enum class UiSoundPreset : int {
    SoftMechanical = 0,
    CyberGlass     = 1,
    MinimalPop     = 2,
    TactileSwitch  = 3,
    RetroSynth     = 4
};

enum class UiSoundEvent : int {
    Click       = 0,
    Toggle      = 1,
    RecordStart = 2,
    RecordStop  = 3
};

enum class BgScaleMode : int {
    Cover   = 0,
    Contain = 1,
    Stretch = 2
};

enum class ThemePreset : int {
    EmeraldGreen = 0,
    CyberCyan    = 1,
    NeonViolet   = 2,
    CrimsonRed   = 3,
    AmberGold    = 4,
    StealthMono  = 5,
    Custom       = 6
};

enum class ThemeAnimMode : int {
    Static         = 0,
    RgbHueShift    = 1,
    CustomGradient = 2,
    BreathingGlow  = 3,
    AudioReactive  = 4
};

struct RgbColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct AudioDeviceInfo {
    std::string id;
    std::string name;
    bool        isDefault = false;
};

enum class ProcessLoopbackState : int {
    Idle = 0,
    SearchingDiscord,
    ActiveProcessLoopback, // Windows Process Loopback or Linux PipeWire Discord Node capture
    OsUnsupportedFallback, // Windows 10 < 20348 fallback or PulseAudio monitor fallback
    Error
};

struct TelemetrySnapshot {
    float    gpuLoadPercent = 0.0f;
    float    cpuLoadPercent = 0.0f;
    uint64_t vramUsedMB     = 0;
    uint64_t vramBudgetMB   = 0;
};

struct GpuVideoCapabilities {
    bool        hwH264 = false;
    bool        hwHevc = false;
    bool        supportsVaapi = false;
    bool        supportsNvenc = false;
    bool        supportsVulkanVideo = false;
    bool        supportsD3D12VideoApi = false;
    std::string h264EncoderName;
    std::string hevcEncoderName;
    std::string apiSummary;
};

// Opaque cross-platform handle representing a GPU-resident captured BGRA frame.
struct CapturedFrameView {
    void*    gpuResource    = nullptr; // ID3D12Resource* (Win) or VkImage/LinuxFrameHandle* (Linux)
    uint64_t imguiTextureId = 0;       // ImTextureID for zero-copy ImGui::Image preview
    void*    syncFence      = nullptr; // ID3D12Fence* (Win) or VkSemaphore* (Linux)
    uint64_t syncFenceValue = 0;
    uint32_t width          = 0;
    uint32_t height         = 0;
    int64_t  captureTimeNs  = 0;       // Monotonic steady_clock nanoseconds
    uint64_t frameSeq       = 0;
};

// Opaque handle representing the GPU NV12 output produced by the Compute Shader converter.
struct ConvertedNv12Frame {
    void*    nativeSurface  = nullptr; // ID3D11Texture2D* (Win) or LinuxNv12Surface* (Linux)
    void*    syncFence      = nullptr; // ID3D11Fence* (Win) or VkFence/DMA-BUF fd wrapper (Linux)
    uint64_t syncFenceValue = 0;
    uint32_t width          = 0;
    uint32_t height         = 0;

    // Optional host-mapped NV12 planes (used by FFmpeg software/upload paths when DMA-BUF export is unavailable)
    const uint8_t* yPlaneData  = nullptr;
    uint32_t       yStride     = 0;
    const uint8_t* uvPlaneData = nullptr;
    uint32_t       uvStride    = 0;
    int            dmabufFd    = -1;
};

struct VideoEncoderConfig {
    std::filesystem::path outputPath;
    VideoCodec            codec            = VideoCodec::H264;
    VideoContainer        container        = VideoContainer::MP4;
    HwEncoderPref         hwPref           = HwEncoderPref::Auto;
    uint32_t              width            = 1920;
    uint32_t              height           = 1080;
    uint32_t              fps              = 60;
    uint32_t              bitrateMbps      = 14;
    int                   audioTracks      = 1; // 0, 1, or 2
    uint32_t              audioSampleRate  = 48000;
    uint16_t              audioChannels    = 2;
    int                   audioBitrateKbps = 192;
    std::string           track0Name       = "Audio";
    std::string           track1Name       = "Microphone";
};

} // namespace camscreen
