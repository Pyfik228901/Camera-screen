#include "platform/windows/WinHotkeys.h"
#include "core/Logger.h"

namespace camscreen {

HotkeyManager::~HotkeyManager() {
    UnregisterAll();
}

void HotkeyManager::AttachWindow(HWND hwnd) {
    m_hwnd = hwnd;
}

void HotkeyManager::UnregisterAll() {
    if (!m_hwnd) return;
    for (int id = 1; id <= 3; ++id) {
        if (m_registered[id]) {
            UnregisterHotKey(m_hwnd, id);
            m_registered[id] = false;
        }
    }
}

bool HotkeyManager::RegisterOne(int id, const HotkeyBinding& hk) {
    if (!m_hwnd || hk.key == kKeyNone) return false;
    UINT winMods = MOD_NOREPEAT;
    if (hk.modifiers & kModAlt)   winMods |= MOD_ALT;
    if (hk.modifiers & kModCtrl)  winMods |= MOD_CONTROL;
    if (hk.modifiers & kModShift) winMods |= MOD_SHIFT;

    if (RegisterHotKey(m_hwnd, id, winMods, hk.key)) {
        m_registered[id] = true;
        return true;
    }
    CSLOG_WARN("Failed to register global hotkey id=%d (%s), err=%lu",
              id, FormatBinding(hk).c_str(), GetLastError());
    return false;
}

void HotkeyManager::ApplyBindings(const HotkeyBinding& recordHk,
                                  const HotkeyBinding& pauseHk,
                                  const HotkeyBinding& muteHk) {
    UnregisterAll();
    RegisterOne(static_cast<int>(HotkeyAction::ToggleRecord), recordHk);
    RegisterOne(static_cast<int>(HotkeyAction::TogglePause),  pauseHk);
    RegisterOne(static_cast<int>(HotkeyAction::ToggleMute),   muteHk);
}

std::string HotkeyManager::FormatBinding(const HotkeyBinding& hk) {
    if (hk.key == kKeyNone) return "Не задано";
    std::string s;
    if (hk.modifiers & kModCtrl)  s += "Ctrl+";
    if (hk.modifiers & kModAlt)   s += "Alt+";
    if (hk.modifiers & kModShift) s += "Shift+";

    if (hk.key >= kKeyF1 && hk.key <= kKeyF12) {
        s += "F" + std::to_string(hk.key - kKeyF1 + 1);
    } else if ((hk.key >= '0' && hk.key <= '9') || (hk.key >= 'A' && hk.key <= 'Z')) {
        s.push_back(static_cast<char>(hk.key));
    } else {
        UINT scan = MapVirtualKeyW(hk.key, MAPVK_VK_TO_VSC);
        wchar_t keyName[64]{};
        if (GetKeyNameTextW(static_cast<LONG>(scan << 16), keyName, 64) > 0) {
            s += WideToUtf8(keyName);
        } else {
            s += "Key#" + std::to_string(hk.key);
        }
    }
    return s;
}

} // namespace camscreen
