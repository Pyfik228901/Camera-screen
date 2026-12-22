#include "platform/windows/RegionOverlay.h"

#include <algorithm>
#include <cstdio>

namespace camscreen {

namespace {

struct OverlayState {
    RECT monitorBounds{};
    POINT startPt{};
    POINT currPt{};
    bool dragging = false;
    bool confirmed = false;
    bool done = false;
    CaptureRegion result{};
};

RECT NormalizedRect(POINT a, POINT b) {
    RECT r{};
    r.left   = std::min(a.x, b.x);
    r.top    = std::min(a.y, b.y);
    r.right  = std::max(a.x, b.x);
    r.bottom = std::max(a.y, b.y);
    return r;
}

LRESULT CALLBACK RegionOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<OverlayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && st) {
                st->confirmed = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_RBUTTONDOWN:
            if (st) {
                st->confirmed = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            if (st) {
                st->dragging = true;
                st->startPt.x = static_cast<short>(LOWORD(lParam));
                st->startPt.y = static_cast<short>(HIWORD(lParam));
                st->currPt = st->startPt;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_MOUSEMOVE:
            if (st && st->dragging) {
                st->currPt.x = static_cast<short>(LOWORD(lParam));
                st->currPt.y = static_cast<short>(HIWORD(lParam));
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (st && st->dragging) {
                st->dragging = false;
                ReleaseCapture();
                st->currPt.x = static_cast<short>(LOWORD(lParam));
                st->currPt.y = static_cast<short>(HIWORD(lParam));
                RECT r = NormalizedRect(st->startPt, st->currPt);
                int w = (r.right - r.left) & ~1;
                int h = (r.bottom - r.top) & ~1;
                if (w >= 64 && h >= 64) {
                    st->result.x = std::max(0, static_cast<int>(r.left));
                    st->result.y = std::max(0, static_cast<int>(r.top));
                    st->result.width = w;
                    st->result.height = h;
                    st->confirmed = true;
                }
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT client{};
            GetClientRect(hwnd, &client);

            // Double-buffered GDI paint to prevent flicker
            HDC memDc = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
            HGDIOBJ oldBmp = SelectObject(memDc, bmp);

            HBRUSH bgBrush = CreateSolidBrush(RGB(10, 17, 13));
            FillRect(memDc, &client, bgBrush);
            DeleteObject(bgBrush);

            SetBkMode(memDc, TRANSPARENT);
            SetTextColor(memDc, RGB(232, 245, 236));

            if (st && st->dragging) {
                RECT sel = NormalizedRect(st->startPt, st->currPt);
                HBRUSH innerBrush = CreateSolidBrush(RGB(22, 46, 34));
                FillRect(memDc, &sel, innerBrush);
                DeleteObject(innerBrush);

                HPEN pen = CreatePen(PS_SOLID, 2, RGB(16, 185, 129));
                HGDIOBJ oldPen = SelectObject(memDc, pen);
                HGDIOBJ oldBr = SelectObject(memDc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(memDc, sel.left, sel.top, sel.right, sel.bottom);
                SelectObject(memDc, oldBr);
                SelectObject(memDc, oldPen);
                DeleteObject(pen);

                wchar_t dimBuf[64];
                std::swprintf(dimBuf, _countof(dimBuf), L"%ld × %ld px",
                              sel.right - sel.left, sel.bottom - sel.top);
                TextOutW(memDc, sel.left + 8, std::max<LONG>(8, sel.top - 24), dimBuf, static_cast<int>(wcslen(dimBuf)));
            } else {
                const wchar_t* hint = L"Выделите область экрана левой кнопкой мыши (ESC — отмена)";
                RECT textRc = client;
                DrawTextW(memDc, hint, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            BitBlt(hdc, 0, 0, client.right, client.bottom, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(memDc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            if (st) st->done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool RegionOverlay::SelectRegionOnMonitor(HINSTANCE hInstance,
                                          HWND ownerHwnd,
                                          const RECT& monitorBounds,
                                          CaptureRegion& outRegion) {
    static const wchar_t* kClassName = L"CameraScreenRegionOverlay";
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = RegionOverlayWndProc;
        wc.hInstance = hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
        registered = true;
    }

    OverlayState st{};
    st.monitorBounds = monitorBounds;

    const int w = std::max<int>(1, monitorBounds.right - monitorBounds.left);
    const int h = std::max<int>(1, monitorBounds.bottom - monitorBounds.top);

    bool ownerWasVisible = ownerHwnd && IsWindowVisible(ownerHwnd);
    if (ownerWasVisible) {
        ShowWindow(ownerHwnd, SW_HIDE);
        Sleep(80);
    }

    HWND overlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        kClassName, L"",
        WS_POPUP | WS_VISIBLE,
        monitorBounds.left, monitorBounds.top, w, h,
        nullptr, nullptr, hInstance, &st);

    if (overlay) {
        SetLayeredWindowAttributes(overlay, 0, 145, LWA_ALPHA);
        SetForegroundWindow(overlay);
        SetFocus(overlay);

        MSG msg{};
        while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (ownerWasVisible) {
        ShowWindow(ownerHwnd, SW_SHOW);
        SetForegroundWindow(ownerHwnd);
    }

    if (st.confirmed) {
        outRegion = st.result;
        return true;
    }
    return false;
}

} // namespace camscreen
