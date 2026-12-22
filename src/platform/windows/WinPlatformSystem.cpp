#include "platform/windows/WinPlatformSystem.h"
#include "platform/windows/WinCompat.h"
#include "platform/windows/WinGraphicsBackend.h"

#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <cstring>

namespace camscreen {

WinPlatformSystem::~WinPlatformSystem() {
    Shutdown();
}

bool WinPlatformSystem::Initialize(IGraphicsBackend* gfx, PlatformCallbacks cb) {
    m_cb = std::move(cb);
    m_winGfx = dynamic_cast<WinGraphicsBackend*>(gfx);
    if (!m_winGfx) return false;

    MainWindow& win = m_winGfx->Window();
    m_hotkeys.AttachWindow(win.Handle());

    win.SetSystemCallbacks(
        [this](int hotkeyId) {
            if (m_cb.onHotkey) m_cb.onHotkey(static_cast<HotkeyAction>(hotkeyId));
        },
        [this](UINT trayEv) {
            if (trayEv == WM_LBUTTONDBLCLK) {
                if (m_cb.onTrayRestore) m_cb.onTrayRestore();
            } else if (trayEv == WM_RBUTTONUP) {
                bool isRec = false, isPaused = false, isMuted = false;
                if (m_cb.queryRecordingState) m_cb.queryRecordingState(isRec, isPaused, isMuted);
                m_tray.ShowContextMenu(isRec, isPaused, isMuted);
            }
        },
        [this](UINT cmd) {
            switch (cmd) {
                case kTrayCmdRestore: if (m_cb.onTrayRestore)      m_cb.onTrayRestore(); break;
                case kTrayCmdRecord:  if (m_cb.onTrayToggleRecord) m_cb.onTrayToggleRecord(); break;
                case kTrayCmdPause:   if (m_cb.onTrayTogglePause)  m_cb.onTrayTogglePause(); break;
                case kTrayCmdMute:    if (m_cb.onTrayToggleMute)   m_cb.onTrayToggleMute(); break;
                case kTrayCmdOpenDir: if (m_cb.onTrayOpenDir)      m_cb.onTrayOpenDir(); break;
                case kTrayCmdExit:    if (m_cb.onTrayExit)         m_cb.onTrayExit(); break;
            }
        });
    return true;
}

void WinPlatformSystem::Shutdown() {
    m_tray.Shutdown();
    m_hotkeys.UnregisterAll();
    m_winGfx = nullptr;
}

void WinPlatformSystem::ApplyHotkeys(const HotkeyBinding& recordHk,
                                     const HotkeyBinding& pauseHk,
                                     const HotkeyBinding& muteHk) {
    m_hotkeys.ApplyBindings(recordHk, pauseHk, muteHk);
}

bool WinPlatformSystem::InitTrayIcon() {
    if (!m_winGfx) return false;
    MainWindow& win = m_winGfx->Window();
    HICON icon = win.IconSmall() ? win.IconSmall() : win.IconBig();
    return m_tray.Initialize(win.Handle(), icon);
}

void WinPlatformSystem::SetTrayTooltip(const std::string& utf8Tooltip) {
    m_tray.SetTooltip(Utf8ToWide(utf8Tooltip));
}

std::filesystem::path WinPlatformSystem::ExecutableDirectory() const {
    return std::filesystem::path(GetExecutableDirectory());
}

std::filesystem::path WinPlatformSystem::DefaultConfigPath() const {
    const auto portable = ExecutableDirectory() / "config.json";
    std::error_code ec;
    if (std::filesystem::exists(portable, ec)) {
        return portable;
    }

    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) {
        std::filesystem::path roamingRoot(p);
        CoTaskMemFree(p);
        std::filesystem::path dir = roamingRoot / "Camera-Screen";
        std::filesystem::path newCfg = dir / "config.json";
        std::filesystem::create_directories(dir, ec);
        if (!ec) {
            // Soft migration from legacy VerdantCap config if present
            if (!std::filesystem::exists(newCfg, ec)) {
                std::filesystem::path legacyCfg = roamingRoot / "VerdantCap" / "config.json";
                if (std::filesystem::exists(legacyCfg, ec)) {
                    std::filesystem::copy_file(legacyCfg, newCfg,
                                               std::filesystem::copy_options::skip_existing, ec);
                }
            }
            return newCfg;
        }
    }
    return portable;
}

std::filesystem::path WinPlatformSystem::DefaultVideoDirectory() const {
    PWSTR p = nullptr;
    std::filesystem::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &p)) && p) {
        result = std::filesystem::path(p) / "Camera-Screen";
        CoTaskMemFree(p);
    } else {
        result = ExecutableDirectory() / "Recordings";
    }
    try { std::filesystem::create_directories(result); } catch (...) {}
    return result;
}

std::filesystem::path WinPlatformSystem::DefaultMusicDirectory() const {
    return DefaultVideoDirectory();
}

std::filesystem::path WinPlatformSystem::DefaultLogPath() const {
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p) {
        std::filesystem::path dir = std::filesystem::path(p) / "Camera-Screen";
        CoTaskMemFree(p);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!ec) return dir / "camera-screen.log";
    }
    return ExecutableDirectory() / "camera-screen.log";
}

void WinPlatformSystem::OpenDirectoryInFileManager(const std::filesystem::path& dir) {
    try { std::filesystem::create_directories(dir); } catch (...) {}
    HWND hwnd = m_winGfx ? m_winGfx->Window().Handle() : nullptr;
    ShellExecuteW(hwnd, L"open", dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool WinPlatformSystem::BrowseForFolder(const std::string& titleUtf8, std::string& outFolderUtf8) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    std::wstring titleW = Utf8ToWide(titleUtf8);
    dlg->SetTitle(titleW.c_str());

    HWND owner = m_winGfx ? m_winGfx->Window().Handle() : nullptr;
    if (SUCCEEDED(dlg->Show(owner))) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR pathW = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pathW)) && pathW) {
                outFolderUtf8 = WideToUtf8(pathW);
                CoTaskMemFree(pathW);
                return true;
            }
        }
    }
    return false;
}

bool WinPlatformSystem::BrowseForImageFile(const std::string& titleUtf8, std::string& outFileUtf8) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);

    static const COMDLG_FILTERSPEC kFilters[] = {
        { L"Изображения (*.png;*.jpg;*.jpeg;*.webp)", L"*.png;*.jpg;*.jpeg;*.webp" },
        { L"Все файлы (*.*)", L"*.*" }
    };
    dlg->SetFileTypes(2, kFilters);
    dlg->SetFileTypeIndex(1);

    std::wstring titleW = Utf8ToWide(titleUtf8);
    dlg->SetTitle(titleW.c_str());

    HWND owner = m_winGfx ? m_winGfx->Window().Handle() : nullptr;
    if (SUCCEEDED(dlg->Show(owner))) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR pathW = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pathW)) && pathW) {
                outFileUtf8 = WideToUtf8(pathW);
                CoTaskMemFree(pathW);
                return true;
            }
        }
    }
    return false;
}

void WinPlatformSystem::PlayPcmSoundAsync(const int16_t* stereoPcm, size_t frameCount, uint32_t sampleRate) {
    if (!stereoPcm || frameCount == 0 || sampleRate == 0) return;

    const uint32_t dataBytes = static_cast<uint32_t>(frameCount * 2 * sizeof(int16_t));
    const uint32_t riffSize  = 36u + dataBytes;
    const uint16_t audioFmt  = 1;
    const uint16_t channels  = 2;
    const uint32_t byteRate  = sampleRate * channels * 2u;
    const uint16_t blockAlign = channels * 2u;
    const uint16_t bitsPerSample = 16;

    std::lock_guard<std::mutex> lock(m_soundMutex);
    m_soundBufSlot ^= 1;
    auto& buf = m_soundWavBuf[m_soundBufSlot];
    buf.resize(44u + dataBytes);

    uint8_t* p = buf.data();
    std::memcpy(p + 0,  "RIFF", 4);
    std::memcpy(p + 4,  &riffSize, 4);
    std::memcpy(p + 8,  "WAVEfmt ", 8);
    uint32_t fmtSz = 16;
    std::memcpy(p + 16, &fmtSz, 4);
    std::memcpy(p + 20, &audioFmt, 2);
    std::memcpy(p + 22, &channels, 2);
    std::memcpy(p + 24, &sampleRate, 4);
    std::memcpy(p + 28, &byteRate, 4);
    std::memcpy(p + 32, &blockAlign, 2);
    std::memcpy(p + 34, &bitsPerSample, 2);
    std::memcpy(p + 36, "data", 4);
    std::memcpy(p + 40, &dataBytes, 4);
    std::memcpy(p + 44, stereoPcm, dataBytes);

    PlaySoundW(reinterpret_cast<LPCWSTR>(buf.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

} // namespace camscreen
