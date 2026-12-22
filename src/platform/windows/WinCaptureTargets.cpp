#include "platform/windows/WinCaptureTargets.h"
#include "core/BrowserDetect.h"

#include <psapi.h>
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace camscreen {

namespace {

struct MonitorEnumCtx {
    std::vector<MonitorInfo> monitors;
};

BOOL CALLBACK EnumMonitorProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam) {
    auto* ctx = reinterpret_cast<MonitorEnumCtx*>(lParam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        return TRUE;
    }

    MonitorInfo info;
    info.nativeId   = reinterpret_cast<uintptr_t>(hMon);
    info.x          = mi.rcMonitor.left;
    info.y          = mi.rcMonitor.top;
    info.width      = static_cast<uint32_t>(std::max<LONG>(1, mi.rcMonitor.right - mi.rcMonitor.left));
    info.height     = static_cast<uint32_t>(std::max<LONG>(1, mi.rcMonitor.bottom - mi.rcMonitor.top));
    info.isPrimary  = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    info.deviceName = WideToUtf8(mi.szDevice);

    ctx->monitors.push_back(std::move(info));
    return TRUE;
}

std::string QueryProcessBaseName(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t path[MAX_PATH]{};
    DWORD len = MAX_PATH;
    std::string out;
    if (QueryFullProcessImageNameW(proc, 0, path, &len) && len > 0) {
        std::wstring ws(path, len);
        size_t pos = ws.find_last_of(L"\\/");
        out = WideToUtf8((pos != std::wstring::npos) ? ws.substr(pos + 1) : ws);
    }
    CloseHandle(proc);
    return out;
}

bool IsWindowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != 0;
    }
    return false;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

struct WindowEnumCtx {
    HWND excludeHwnd = nullptr;
    DWORD ownPid = 0;
    std::vector<WindowInfo> windows;
};

BOOL CALLBACK EnumWindowProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<WindowEnumCtx*>(lParam);
    if (hwnd == ctx->excludeHwnd) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return TRUE;
    if (IsWindowCloaked(hwnd)) return TRUE;

    int titleLen = GetWindowTextLengthW(hwnd);
    if (titleLen <= 0) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->ownPid) return TRUE;

    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return TRUE;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 64 || h < 64) return TRUE;

    std::wstring titleW(static_cast<size_t>(titleLen) + 1, L'\0');
    GetWindowTextW(hwnd, titleW.data(), titleLen + 1);
    titleW.resize(static_cast<size_t>(titleLen));

    WindowInfo info;
    info.nativeId    = reinterpret_cast<uintptr_t>(hwnd);
    info.processId   = static_cast<uint32_t>(pid);
    info.width       = static_cast<uint32_t>(w);
    info.height      = static_cast<uint32_t>(h);
    info.title       = WideToUtf8(titleW);
    info.processName = QueryProcessBaseName(pid);

    if (info.processName == "TextInputHost.exe" ||
        (info.processName == "ApplicationFrameHost.exe" && info.title.empty())) {
        return TRUE;
    }

    info.isBrowser = DetectBrowserWindow(info.processName, info.title, info.browserName, info.tabTitle);
    if (info.isBrowser) {
        info.label = "[" + info.browserName + "] " + info.tabTitle;
    } else {
        info.label = info.processName.empty() ? info.title : ("[" + info.processName + "] " + info.title);
    }
    ctx->windows.push_back(std::move(info));
    return TRUE;
}

} // namespace

std::vector<MonitorInfo> CaptureTargets::EnumerateMonitors(IDXGIAdapter* adapter) {
    MonitorEnumCtx ctx;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorProc, reinterpret_cast<LPARAM>(&ctx));

    std::stable_sort(ctx.monitors.begin(), ctx.monitors.end(),
                     [](const MonitorInfo& a, const MonitorInfo& b) {
                         return a.isPrimary && !b.isPrimary;
                     });

    for (size_t i = 0; i < ctx.monitors.size(); ++i) {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "Дисплей %zu — %ux%u%s",
                      i + 1, ctx.monitors[i].width, ctx.monitors[i].height,
                      ctx.monitors[i].isPrimary ? " (Основной)" : "");
        ctx.monitors[i].displayName = buf;
    }

    if (adapter) {
        for (UINT idx = 0; ; ++idx) {
            IDXGIOutput* out = nullptr;
            if (adapter->EnumOutputs(idx, &out) == DXGI_ERROR_NOT_FOUND) break;
            if (!out) break;
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(out->GetDesc(&desc))) {
                const uint64_t monId = reinterpret_cast<uintptr_t>(desc.Monitor);
                const std::string devUtf8 = WideToUtf8(desc.DeviceName);
                for (auto& mon : ctx.monitors) {
                    if (mon.nativeId == monId || mon.deviceName == devUtf8) {
                        mon.outputIndex = static_cast<int>(idx);
                    }
                }
            }
            out->Release();
        }
    }

    return ctx.monitors;
}

std::vector<WindowInfo> CaptureTargets::EnumerateWindows(HWND excludeOwnHwnd) {
    WindowEnumCtx ctx;
    ctx.excludeHwnd = excludeOwnHwnd;
    ctx.ownPid = GetCurrentProcessId();
    EnumWindows(EnumWindowProc, reinterpret_cast<LPARAM>(&ctx));
    // Place browser windows first so users can immediately pick a tab
    std::stable_sort(ctx.windows.begin(), ctx.windows.end(),
                     [](const WindowInfo& a, const WindowInfo& b) {
                         return a.isBrowser && !b.isBrowser;
                     });
    return ctx.windows;
}

HWND CaptureTargets::FindDiscordWindow() {
    auto windows = EnumerateWindows(nullptr);
    for (const auto& w : windows) {
        if (EqualsIgnoreCase(w.processName, "Discord.exe") ||
            EqualsIgnoreCase(w.processName, "DiscordPTB.exe") ||
            EqualsIgnoreCase(w.processName, "DiscordCanary.exe")) {
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(w.nativeId));
        }
    }
    return nullptr;
}

} // namespace camscreen
