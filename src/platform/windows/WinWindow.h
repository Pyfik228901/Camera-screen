#pragma once

#include "platform/windows/WinCompat.h"
#include <cstdint>
#include <functional>

namespace camscreen {

struct WindowCallbacks {
    std::function<void(uint32_t width, uint32_t height)> onResize;
    std::function<void(float newDpiScale)>               onDpiChanged;
    std::function<void(int hotkeyId)>                    onHotkey;
    std::function<void(UINT trayEvent)>                  onTrayEvent;
    std::function<void(UINT trayCommand)>                onTrayCommand;
    std::function<bool()>                                onCloseRequested; // return true to allow close, false to minimize to tray
};

// Native borderless Windows desktop window with Aero Snap, 8-edge resizing, DWM shadow,
// Windows 11 rounded corners, Per-Monitor V2 DPI scaling, and embedded app icon.
class MainWindow {
public:
    MainWindow() = default;
    ~MainWindow();

    bool Create(HINSTANCE hInstance, int width, int height, const wchar_t* title, WindowCallbacks callbacks);
    void Destroy();

    bool PollMessages(bool& outQuit);

    void Show();
    void HideToTray();
    void Minimize();
    void ToggleMaximize();
    bool IsMaximized() const;
    bool IsMinimized() const;

    // Defines the draggable titlebar band in client pixels, excluding interactive buttons on the right
    void SetTitlebarDragMetrics(int heightPx, int rightButtonsWidthPx);
    void SetBorderColor(uint8_t r, uint8_t g, uint8_t b);
    void SetSystemCallbacks(std::function<void(int)> onHotkey,
                            std::function<void(UINT)> onTrayEvent,
                            std::function<void(UINT)> onTrayCommand) {
        m_cb.onHotkey = std::move(onHotkey);
        m_cb.onTrayEvent = std::move(onTrayEvent);
        m_cb.onTrayCommand = std::move(onTrayCommand);
    }

    HWND      Handle()     const { return m_hwnd; }
    HINSTANCE Instance()   const { return m_hInstance; }
    HICON     IconBig()    const { return m_iconBig; }
    HICON     IconSmall()  const { return m_iconSmall; }
    uint32_t  Width()      const { return m_width; }
    uint32_t  Height()     const { return m_height; }
    float     DpiScale()   const { return m_dpiScale; }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInstance = nullptr;
    HWND      m_hwnd      = nullptr;
    HICON     m_iconBig   = nullptr;
    HICON     m_iconSmall = nullptr;
    HBRUSH    m_bgBrush   = nullptr;

    uint32_t  m_width  = 1240;
    uint32_t  m_height = 780;
    float     m_dpiScale = 1.0f;

    int m_titlebarHeightPx = 44;
    int m_titlebarRightButtonsPx = 190;

    WindowCallbacks m_cb;
};

} // namespace camscreen
