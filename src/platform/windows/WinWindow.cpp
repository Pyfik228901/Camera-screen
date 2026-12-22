#include "platform/windows/WinWindow.h"
#include "platform/windows/WinTrayIcon.h"
#include "resource.h"

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <windowsx.h>
#undef IsMaximized
#undef IsMinimized
#include <algorithm>
#include <cstring>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace camscreen {

namespace {

float QueryWindowDpiScale(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static auto fn = []() -> GetDpiForWindowFn {
        FARPROC raw = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
        GetDpiForWindowFn typed = nullptr;
        std::memcpy(&typed, &raw, sizeof(typed));
        return typed;
    }();
    if (fn && hwnd) {
        UINT dpi = fn(hwnd);
        if (dpi >= 96) return static_cast<float>(dpi) / 96.0f;
    }
    HDC hdc = GetDC(hwnd);
    float scale = 1.0f;
    if (hdc) {
        scale = static_cast<float>(GetDeviceCaps(hdc, LOGPIXELSX)) / 96.0f;
        ReleaseDC(hwnd, hdc);
    }
    return std::clamp(scale, 1.0f, 2.5f);
}

} // namespace

MainWindow::~MainWindow() {
    Destroy();
}

bool MainWindow::Create(HINSTANCE hInstance, int width, int height, const wchar_t* title, WindowCallbacks callbacks) {
    m_hInstance = hInstance;
    m_cb = std::move(callbacks);

    // Enable Per-Monitor V2 DPI awareness if not already set by manifest
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (FARPROC raw = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")) {
        SetDpiCtxFn fn = nullptr;
        std::memcpy(&fn, &raw, sizeof(fn));
        if (fn) fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }

    m_iconBig = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                              GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    m_iconSmall = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &MainWindow::StaticWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = m_iconBig;
    wc.hIconSm = m_iconSmall;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    m_bgBrush = CreateSolidBrush(RGB(10, 17, 13));
    wc.hbrBackground = m_bgBrush;
    wc.lpszClassName = L"CameraScreenMainWindowClass";
    RegisterClassExW(&wc);

    // Center window on primary monitor work area
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int waW = workArea.right - workArea.left;
    const int waH = workArea.bottom - workArea.top;
    const int w = std::clamp(width, 920, std::max(920, waW - 40));
    const int h = std::clamp(height, 620, std::max(620, waH - 40));
    const int posX = workArea.left + (waW - w) / 2;
    const int posY = workArea.top + (waH - h) / 2;

    // Borderless resizable style supporting native Aero Snap & minimize/maximize
    DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        title,
        style,
        posX, posY, w, h,
        nullptr, nullptr, hInstance, this);

    if (!m_hwnd) return false;

    if (m_iconBig)   SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(m_iconBig));
    if (m_iconSmall) SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(m_iconSmall));

    // Apply dark mode, crisp emerald DWM frame shadow, and Windows 11 rounded corners
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    DWORD cornerPref = kCsDwmCornerRound;
    DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    COLORREF borderCol = RGB(35, 61, 46); // #233D2E
    DwmSetWindowAttribute(m_hwnd, DWMWA_BORDER_COLOR, &borderCol, sizeof(borderCol));

    MARGINS shadowMargins{0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(m_hwnd, &shadowMargins);

    m_dpiScale = QueryWindowDpiScale(m_hwnd);
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    m_width = static_cast<uint32_t>(std::max<LONG>(1, rc.right - rc.left));
    m_height = static_cast<uint32_t>(std::max<LONG>(1, rc.bottom - rc.top));

    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    return true;
}

void MainWindow::Destroy() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_iconBig) {
        DestroyIcon(m_iconBig);
        m_iconBig = nullptr;
    }
    if (m_iconSmall) {
        DestroyIcon(m_iconSmall);
        m_iconSmall = nullptr;
    }
    if (m_bgBrush) {
        DeleteObject(m_bgBrush);
        m_bgBrush = nullptr;
    }
}

bool MainWindow::PollMessages(bool& outQuit) {
    outQuit = false;
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            outQuit = true;
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

void MainWindow::Show() {
    if (!m_hwnd) return;
    ShowWindow(m_hwnd, IsIconic(m_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(m_hwnd);
}

void MainWindow::HideToTray() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

void MainWindow::Minimize() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_MINIMIZE);
}

void MainWindow::ToggleMaximize() {
    if (!m_hwnd) return;
    ShowWindow(m_hwnd, IsMaximized() ? SW_RESTORE : SW_MAXIMIZE);
}

bool MainWindow::IsMaximized() const {
    return m_hwnd && (IsZoomed(m_hwnd) != FALSE);
}

bool MainWindow::IsMinimized() const {
    return m_hwnd && (IsIconic(m_hwnd) != FALSE);
}

void MainWindow::SetTitlebarDragMetrics(int heightPx, int rightButtonsWidthPx) {
    m_titlebarHeightPx = heightPx;
    m_titlebarRightButtonsPx = rightButtonsWidthPx;
}

void MainWindow::SetBorderColor(uint8_t r, uint8_t g, uint8_t b) {
    if (!m_hwnd) return;
    COLORREF col = RGB(r, g, b);
    DwmSetWindowAttribute(m_hwnd, DWMWA_BORDER_COLOR, &col, sizeof(col));
}

LRESULT CALLBACK MainWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->WndProc(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
        return TRUE;
    }

    switch (msg) {
        case WM_NCCALCSIZE: {
            if (wParam == TRUE) {
                if (IsZoomed(hwnd)) {
                    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(hMon, &mi)) {
                        params->rgrc[0] = mi.rcWork;
                    }
                }
                return 0; // Remove standard Windows titlebar & thick non-client frame
            }
            break;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = static_cast<LONG>(920.0f * m_dpiScale);
            mmi->ptMinTrackSize.y = static_cast<LONG>(620.0f * m_dpiScale);
            return 0;
        }
        case WM_NCHITTEST: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            RECT wr{};
            GetWindowRect(hwnd, &wr);

            const int border = static_cast<int>(7.0f * m_dpiScale);
            if (!IsZoomed(hwnd)) {
                const bool left   = pt.x < wr.left + border;
                const bool right  = pt.x >= wr.right - border;
                const bool top    = pt.y < wr.top + border;
                const bool bottom = pt.y >= wr.bottom - border;
                if (top && left)     return HTTOPLEFT;
                if (top && right)    return HTTOPRIGHT;
                if (bottom && left)  return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left)            return HTLEFT;
                if (right)           return HTRIGHT;
                if (top)             return HTTOP;
                if (bottom)          return HTBOTTOM;
            }

            // Custom titlebar drag zone (yields right-side control buttons to ImGui)
            if (pt.y >= wr.top && pt.y < wr.top + m_titlebarHeightPx &&
                pt.x < wr.right - m_titlebarRightButtonsPx) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_SIZE: {
            if (wParam != SIZE_MINIMIZED) {
                m_width = static_cast<uint32_t>(std::max<int>(1, LOWORD(lParam)));
                m_height = static_cast<uint32_t>(std::max<int>(1, HIWORD(lParam)));
                if (m_cb.onResize) {
                    m_cb.onResize(m_width, m_height);
                }
            }
            return 0;
        }
        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wParam);
            m_dpiScale = std::clamp(static_cast<float>(newDpi) / 96.0f, 1.0f, 2.5f);
            if (auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
                SetWindowPos(hwnd, nullptr,
                             suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (m_cb.onDpiChanged) {
                m_cb.onDpiChanged(m_dpiScale);
            }
            return 0;
        }
        case WM_HOTKEY: {
            if (m_cb.onHotkey) {
                m_cb.onHotkey(static_cast<int>(wParam));
            }
            return 0;
        }
        case WM_CAMERASCREEN_TRAY: {
            if (m_cb.onTrayEvent) {
                m_cb.onTrayEvent(static_cast<UINT>(lParam));
            }
            return 0;
        }
        case WM_COMMAND: {
            const UINT cmd = LOWORD(wParam);
            if (cmd >= kTrayCmdRestore && cmd <= kTrayCmdExit && m_cb.onTrayCommand) {
                m_cb.onTrayCommand(cmd);
                return 0;
            }
            break;
        }
        case WM_CLOSE: {
            if (m_cb.onCloseRequested && !m_cb.onCloseRequested()) {
                return 0; // Minimized to tray instead of closing
            }
            DestroyWindow(hwnd);
            return 0;
        }
        case WM_DESTROY: {
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace camscreen
