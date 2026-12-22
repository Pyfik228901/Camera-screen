#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace camscreen {

inline std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

inline bool EndsWithIgnoreCase(std::string_view str, std::string_view suffix) {
    if (suffix.size() > str.size()) return false;
    const size_t offset = str.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(str[offset + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

inline bool DetectBrowserWindow(std::string_view processName,
                                std::string_view windowTitle,
                                std::string& outBrowserName,
                                std::string& outTabTitle) {
    outBrowserName.clear();
    outTabTitle = std::string(windowTitle);

    const std::string procLow = ToLowerAscii(processName);
    const std::string titleLow = ToLowerAscii(windowTitle);

    struct BrowserDef {
        const char* procToken;
        const char* displayName;
        const char* suffixes[4];
    };

    static constexpr std::array<BrowserDef, 8> kBrowsers = {{
        { "chrome",   "Chrome",         { " - Google Chrome", " — Google Chrome", " - Chromium", nullptr } },
        { "msedge",   "Edge",           { " - Microsoft Edge", " - Microsoft\xE2\x80\x8B Edge", " — Microsoft Edge", nullptr } },
        { "firefox",  "Firefox",        { " — Mozilla Firefox", " - Mozilla Firefox", " — Firefox Developer Edition", " — Firefox" } },
        { "brave",    "Brave",          { " - Brave", " — Brave", nullptr, nullptr } },
        { "opera",    "Opera",          { " - Opera", " — Opera", " - Opera GX", nullptr } },
        { "yandex",   "Яндекс Браузер", { " — Яндекс Браузер", " - Яндекс Браузер", " — Yandex Browser", " - Yandex" } },
        { "browser",  "Яндекс Браузер", { " — Яндекс Браузер", " - Яндекс Браузер", " — Yandex", nullptr } },
        { "vivaldi",  "Vivaldi",        { " - Vivaldi", " — Vivaldi", nullptr, nullptr } }
    }};

    for (const auto& b : kBrowsers) {
        bool matched = false;
        if (std::string_view(b.procToken) == "browser") {
            // Yandex Browser executable on Windows is "browser.exe"
            matched = (procLow == "browser.exe" || procLow == "browser") &&
                      (titleLow.find("yandex") != std::string::npos ||
                       windowTitle.find("Яндекс") != std::string_view::npos);
        } else {
            matched = (procLow.find(b.procToken) != std::string::npos);
        }

        if (!matched) continue;

        outBrowserName = b.displayName;
        for (const char* suf : b.suffixes) {
            if (!suf) break;
            std::string_view sv(suf);
            if (windowTitle.size() > sv.size() && EndsWithIgnoreCase(windowTitle, sv)) {
                outTabTitle = std::string(windowTitle.substr(0, windowTitle.size() - sv.size()));
                // Edge often appends " and N more pages - Profile" before " - Microsoft Edge"
                const size_t morePos = outTabTitle.rfind(" - Work");
                if (morePos != std::string::npos && morePos > 0) {
                    outTabTitle.resize(morePos);
                }
                break;
            }
        }
        return true;
    }

    // Fallback detection by window title suffix if process name is hidden/sandboxed
    for (const auto& b : kBrowsers) {
        for (const char* suf : b.suffixes) {
            if (!suf) break;
            std::string_view sv(suf);
            if (windowTitle.size() > sv.size() && EndsWithIgnoreCase(windowTitle, sv)) {
                outBrowserName = b.displayName;
                outTabTitle = std::string(windowTitle.substr(0, windowTitle.size() - sv.size()));
                return true;
            }
        }
    }

    return false;
}

} // namespace camscreen
