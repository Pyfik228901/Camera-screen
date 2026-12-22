#pragma once

#include "platform/windows/WinCompat.h"
#include <shellapi.h>
#include <string>
#include <functional>

namespace camscreen {

constexpr UINT WM_CAMERASCREEN_TRAY = WM_APP + 42;

enum TrayCommand : UINT {
    kTrayCmdRestore = 1001,
    kTrayCmdRecord  = 1002,
    kTrayCmdPause   = 1003,
    kTrayCmdMute    = 1004,
    kTrayCmdOpenDir = 1005,
    kTrayCmdExit    = 1006
};

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    bool Initialize(HWND hwnd, HICON icon);
    void Shutdown();

    void SetTooltip(const std::wstring& tip);
    void ShowContextMenu(bool isRecording, bool isPaused, bool isMicMuted);

private:
    HWND m_hwnd = nullptr;
    NOTIFYICONDATAW m_nid{};
    bool m_added = false;
};

} // namespace camscreen
