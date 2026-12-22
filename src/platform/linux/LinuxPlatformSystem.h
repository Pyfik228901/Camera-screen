#pragma once

#include "platform/IPlatformSystem.h"
#include "platform/linux/PngLoader.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

struct DBusConnection;

namespace camscreen {

// Native Linux system integration:
// - XDG Base Directory paths (~/.config/camera-screen/config.json, ~/Videos, ~/Music)
// - D-Bus StatusNotifierItem (SNI) tray icon with ARGB32 IconPixmap from assets/app_icon.png
// - Global hotkeys via XDG Desktop Portal GlobalShortcuts (Wayland) + XGrabKey fallback (X11)
// - Safe execvp xdg-open and zenity/kdialog folder browser
class LinuxPlatformSystem final : public IPlatformSystem {
public:
    LinuxPlatformSystem() = default;
    ~LinuxPlatformSystem() override;

    bool Initialize(IGraphicsBackend* gfx, PlatformCallbacks cb) override;
    void Shutdown() override;
    void Tick() override;

    void ApplyHotkeys(const HotkeyBinding& recordHk,
                      const HotkeyBinding& pauseHk,
                      const HotkeyBinding& muteHk) override;
    void UnregisterHotkeys() override;
    std::string FormatHotkey(const HotkeyBinding& hk) const override;

    bool InitTrayIcon() override;
    void SetTrayTooltip(const std::string& utf8Tooltip) override;
    void ShutdownTrayIcon() override;

    std::filesystem::path ExecutableDirectory() const override;
    std::filesystem::path DefaultConfigPath() const override;
    std::filesystem::path DefaultVideoDirectory() const override;
    std::filesystem::path DefaultMusicDirectory() const override;
    std::filesystem::path DefaultLogPath() const override;

    void OpenDirectoryInFileManager(const std::filesystem::path& dir) override;
    bool BrowseForFolder(const std::string& titleUtf8, std::string& outFolderUtf8) override;
    bool BrowseForImageFile(const std::string& titleUtf8, std::string& outFileUtf8) override;
    void PlayPcmSoundAsync(const int16_t* stereoPcm, size_t frameCount, uint32_t sampleRate) override;

    bool IsWaylandSession() const override { return m_isWayland; }
    bool IsLinux() const override { return true; }
    std::string PlatformDisplayName() const override {
        return m_isWayland ? "Linux (Wayland / Vulkan)" : "Linux (X11 / Vulkan)";
    }

private:
    void StartX11HotkeyThread(HotkeyBinding rec, HotkeyBinding pause, HotkeyBinding mute);
    void StopX11HotkeyThread();
    bool RegisterWaylandPortalHotkeys(const HotkeyBinding& rec, const HotkeyBinding& pause, const HotkeyBinding& mute);

    void DbusWorkerLoop();
    static int HandleSniMessage(DBusConnection* conn, void* msgPtr, void* userData);

    PlatformCallbacks m_cb;
    bool m_isWayland = false;

    // D-Bus StatusNotifierItem & Wayland GlobalShortcuts thread
    DBusConnection*   m_dbusConn = nullptr;
    std::thread       m_dbusThread;
    std::atomic<bool> m_dbusRunning{false};
    std::string       m_sniServiceName;
    std::string       m_portalShortcutSession;
    RgbaImage         m_trayIconRgba;
    mutable std::mutex m_tipMutex;
    std::string       m_trayTooltip = "Camera-Screen — Готов к записи";

    // X11 XGrabKey fallback thread
    std::thread       m_x11HkThread;
    std::atomic<bool> m_x11HkRunning{false};
};

} // namespace camscreen
