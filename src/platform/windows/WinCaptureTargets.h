#pragma once

#include "platform/Types.h"
#include "platform/windows/WinCompat.h"
#include <vector>

namespace camscreen {

class CaptureTargets {
public:
    static std::vector<MonitorInfo> EnumerateMonitors(IDXGIAdapter* adapter = nullptr);
    static std::vector<WindowInfo>  EnumerateWindows(HWND excludeOwnHwnd = nullptr);
    static HWND FindDiscordWindow();
};

} // namespace camscreen
