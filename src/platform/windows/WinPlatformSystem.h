#pragma once

#include "platform/IPlatformSystem.h"
#include "platform/windows/WinHotkeys.h"
#include "platform/windows/WinTrayIcon.h"
#include <mutex>
#include <vector>

namespace camscreen {

class WinGraphicsBackend;

class WinPlatformSystem final : public IPlatformSystem {
public:
    WinPlatformSystem() = default;
    ~WinPlatformSystem() override;

    bool Initialize(IGraphicsBackend* gfx, PlatformCallbacks cb) override;
    void Shutdown() override;

    void ApplyHotkeys(const HotkeyBinding& recordHk,
                      const HotkeyBinding& pauseHk,
                      const HotkeyBinding& muteHk) override;
    void UnregisterHotkeys() override { m_hotkeys.UnregisterAll(); }
    std::string FormatHotkey(const HotkeyBinding& hk) const override {
        return HotkeyManager::FormatBinding(hk);
    }

    bool InitTrayIcon() override;
    void SetTrayTooltip(const std::string& utf8Tooltip) override;
    void ShutdownTrayIcon() override { m_tray.Shutdown(); }

    std::filesystem::path ExecutableDirectory() const override;
    std::filesystem::path DefaultConfigPath() const override;
    std::filesystem::path DefaultVideoDirectory() const override;
    std::filesystem::path DefaultMusicDirectory() const override;
    std::filesystem::path DefaultLogPath() const override;

    void OpenDirectoryInFileManager(const std::filesystem::path& dir) override;
    bool BrowseForFolder(const std::string& titleUtf8, std::string& outFolderUtf8) override;
    bool BrowseForImageFile(const std::string& titleUtf8, std::string& outFileUtf8) override;
    void PlayPcmSoundAsync(const int16_t* stereoPcm, size_t frameCount, uint32_t sampleRate) override;

    bool IsWaylandSession() const override { return false; }
    bool IsLinux() const override { return false; }
    std::string PlatformDisplayName() const override { return "Windows (DirectX 12)"; }

private:
    WinGraphicsBackend* m_winGfx = nullptr;
    PlatformCallbacks   m_cb;
    HotkeyManager       m_hotkeys;
    TrayIcon            m_tray;

    std::mutex           m_soundMutex;
    std::vector<uint8_t> m_soundWavBuf[2];
    int                  m_soundBufSlot = 0;
};

} // namespace camscreen
