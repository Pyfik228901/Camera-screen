#pragma once

#include "platform/IPlatformSystem.h"
#include "platform/windows/WinCompat.h"
#include <string>

namespace camscreen {

class HotkeyManager {
public:
    HotkeyManager() = default;
    ~HotkeyManager();

    void AttachWindow(HWND hwnd);
    void ApplyBindings(const HotkeyBinding& recordHk,
                       const HotkeyBinding& pauseHk,
                       const HotkeyBinding& muteHk);
    void UnregisterAll();

    static std::string FormatBinding(const HotkeyBinding& hk);

private:
    bool RegisterOne(int id, const HotkeyBinding& hk);

    HWND m_hwnd = nullptr;
    bool m_registered[4]{};
};

} // namespace camscreen
