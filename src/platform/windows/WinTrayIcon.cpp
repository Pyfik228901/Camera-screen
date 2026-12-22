#include "platform/windows/WinTrayIcon.h"
#include "core/Logger.h"
#include <cwchar>

namespace camscreen {

TrayIcon::~TrayIcon() {
    Shutdown();
}

bool TrayIcon::Initialize(HWND hwnd, HICON icon) {
    Shutdown();
    m_hwnd = hwnd;

    ZeroMemory(&m_nid, sizeof(m_nid));
    m_nid.cbSize = sizeof(NOTIFYICONDATAW);
    m_nid.hWnd = hwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    m_nid.uCallbackMessage = WM_CAMERASCREEN_TRAY;
    m_nid.hIcon = icon;
    std::wcsncpy(m_nid.szTip, L"Camera-Screen — Готов к записи", _countof(m_nid.szTip) - 1);

    m_added = Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE;
    if (!m_added) {
        CSLOG_WARN("Shell_NotifyIconW(NIM_ADD) failed (err=%lu, icon=%p).", GetLastError(), static_cast<void*>(icon));
    }
    return m_added;
}

void TrayIcon::Shutdown() {
    if (m_added) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_added = false;
    }
}

void TrayIcon::SetTooltip(const std::wstring& tip) {
    if (!m_added) return;
    ZeroMemory(m_nid.szTip, sizeof(m_nid.szTip));
    std::wcsncpy(m_nid.szTip, tip.c_str(), _countof(m_nid.szTip) - 1);
    m_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &m_nid);
}

void TrayIcon::ShowContextMenu(bool isRecording, bool isPaused, bool isMicMuted) {
    if (!m_hwnd) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kTrayCmdRestore, L"Показать Camera-Screen");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdRecord,
                isRecording ? L"Остановить запись" : L"Начать запись");
    if (isRecording) {
        AppendMenuW(menu, MF_STRING, kTrayCmdPause,
                    isPaused ? L"Продолжить запись" : L"Пауза");
    }
    AppendMenuW(menu, MF_STRING | (isMicMuted ? MF_CHECKED : 0), kTrayCmdMute,
                isMicMuted ? L"Включить микрофон" : L"Отключить микрофон");
    AppendMenuW(menu, MF_STRING, kTrayCmdOpenDir, L"Открыть папку записей");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdExit, L"Выход");

    SetForegroundWindow(m_hwnd);
    POINT pt{};
    GetCursorPos(&pt);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

} // namespace camscreen
