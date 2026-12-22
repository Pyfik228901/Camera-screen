#pragma once

#include "platform/Types.h"
#include <filesystem>
#include <functional>
#include <string>

namespace camscreen {

class IGraphicsBackend;

enum class HotkeyAction : int {
    ToggleRecord = 1,
    TogglePause  = 2,
    ToggleMute   = 3
};

struct PlatformCallbacks {
    std::function<void(HotkeyAction action)> onHotkey;
    std::function<void()>                    onTrayRestore;
    std::function<void()>                    onTrayToggleRecord;
    std::function<void()>                    onTrayTogglePause;
    std::function<void()>                    onTrayToggleMute;
    std::function<void()>                    onTrayOpenDir;
    std::function<void()>                    onTrayExit;
    std::function<void(bool& isRecording, bool& isPaused, bool& isMicMuted)> queryRecordingState;
};

// Pure C++20 OS integration abstraction: global hotkeys, system tray, XDG/Windows paths,
// file manager launch, and native folder selection dialog.
class IPlatformSystem {
public:
    virtual ~IPlatformSystem() = default;

    virtual bool Initialize(IGraphicsBackend* gfx, PlatformCallbacks cb) = 0;
    virtual void Shutdown() = 0;
    virtual void Tick() {} // Optional periodic event pump (e.g. Linux D-Bus dispatch)

    // Global hotkeys
    virtual void ApplyHotkeys(const HotkeyBinding& recordHk,
                              const HotkeyBinding& pauseHk,
                              const HotkeyBinding& muteHk) = 0;
    virtual void UnregisterHotkeys() = 0;
    virtual std::string FormatHotkey(const HotkeyBinding& hk) const = 0;

    // System tray
    virtual bool InitTrayIcon() = 0;
    virtual void SetTrayTooltip(const std::string& utf8Tooltip) = 0;
    virtual void ShutdownTrayIcon() = 0;

    // Standard platform paths
    virtual std::filesystem::path ExecutableDirectory() const = 0;
    virtual std::filesystem::path DefaultConfigPath() const = 0;
    virtual std::filesystem::path DefaultVideoDirectory() const = 0;
    virtual std::filesystem::path DefaultMusicDirectory() const = 0;
    virtual std::filesystem::path DefaultLogPath() const = 0;

    // Desktop integration helpers
    virtual void OpenDirectoryInFileManager(const std::filesystem::path& dir) = 0;
    virtual bool BrowseForFolder(const std::string& titleUtf8, std::string& outFolderUtf8) = 0;
    virtual bool BrowseForImageFile(const std::string& titleUtf8, std::string& outFileUtf8) = 0;

    // Low-latency non-blocking PCM audio playback for UI sound engine
    virtual void PlayPcmSoundAsync(const int16_t* stereoPcm, size_t frameCount, uint32_t sampleRate) = 0;

    // Platform info
    virtual bool IsWaylandSession() const = 0;
    virtual bool IsLinux() const = 0;
    virtual std::string PlatformDisplayName() const = 0;
};

} // namespace camscreen
