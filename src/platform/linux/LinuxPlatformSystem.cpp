#include "platform/linux/LinuxPlatformSystem.h"
#include "core/Logger.h"

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <dbus/dbus.h>
#ifdef CAMERASCREEN_HAS_PULSEAUDIO
#include <pulse/simple.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace camscreen {

namespace {

std::filesystem::path ResolveXdgUserDir(const char* xdgKey, const char* fallbackSubdir) {
    const char* home = std::getenv("HOME");
    std::filesystem::path homePath = home ? std::filesystem::path(home) : std::filesystem::current_path();

    std::filesystem::path userDirsFile = homePath / ".config" / "user-dirs.dirs";
    std::ifstream ifs(userDirsFile);
    std::string line;
    const std::string prefix = std::string(xdgKey) + "=";
    while (std::getline(ifs, line)) {
        if (line.rfind(prefix, 0) == 0) {
            std::string val = line.substr(prefix.size());
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            if (val.rfind("$HOME/", 0) == 0) {
                return homePath / val.substr(6);
            }
            if (!val.empty() && val.front() == '/') {
                return std::filesystem::path(val);
            }
        }
    }
    return homePath / fallbackSubdir;
}

KeySym PortableKeyToXKeySym(uint32_t key) {
    if (key >= kKeyF1 && key <= kKeyF12) {
        return XK_F1 + (key - kKeyF1);
    }
    if (key >= 'A' && key <= 'Z') {
        return XK_a + (key - 'A');
    }
    if (key >= '0' && key <= '9') {
        return XK_0 + (key - '0');
    }
    return NoSymbol;
}

std::string PortableHotkeyToPortalTrigger(const HotkeyBinding& hk) {
    if (hk.key == kKeyNone) return {};
    std::string s;
    if (hk.modifiers & kModCtrl)  s += "CTRL+";
    if (hk.modifiers & kModAlt)   s += "ALT+";
    if (hk.modifiers & kModShift) s += "SHIFT+";
    if (hk.key >= kKeyF1 && hk.key <= kKeyF12) {
        s += "F" + std::to_string(hk.key - kKeyF1 + 1);
    } else if ((hk.key >= 'A' && hk.key <= 'Z') || (hk.key >= '0' && hk.key <= '9')) {
        s.push_back(static_cast<char>(hk.key));
    }
    return s;
}

void AppendVariantString(DBusMessageIter* iter, const char* val) {
    DBusMessageIter var{};
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(iter, &var);
}

void AppendIconPixmapVariant(DBusMessageIter* iter, const RgbaImage& img) {
    DBusMessageIter var{}, arr{}, st{}, bytes{};
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a(iiay)", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    if (img.width > 0 && img.height > 0 && !img.pixels.empty()) {
        // StatusNotifierItem expects network-byte-order (big-endian) ARGB32 pixels
        std::vector<uint8_t> argb(img.pixels.size());
        for (size_t i = 0; i < img.pixels.size(); i += 4) {
            argb[i + 0] = img.pixels[i + 3]; // A
            argb[i + 1] = img.pixels[i + 0]; // R
            argb[i + 2] = img.pixels[i + 1]; // G
            argb[i + 3] = img.pixels[i + 2]; // B
        }
        dbus_int32_t w = static_cast<dbus_int32_t>(img.width);
        dbus_int32_t h = static_cast<dbus_int32_t>(img.height);
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &st);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &w);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &h);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &bytes);
        const uint8_t* ptr = argb.data();
        dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &ptr, static_cast<int>(argb.size()));
        dbus_message_iter_close_container(&st, &bytes);
        dbus_message_iter_close_container(&arr, &st);
    }
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(iter, &var);
}

} // namespace

LinuxPlatformSystem::~LinuxPlatformSystem() {
    Shutdown();
}

bool LinuxPlatformSystem::Initialize(IGraphicsBackend*, PlatformCallbacks cb) {
    m_cb = std::move(cb);
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    const char* st = std::getenv("XDG_SESSION_TYPE");
    m_isWayland = (wd && wd[0] != '\0') || (st && std::strcmp(st, "wayland") == 0);

    const auto icon1 = ExecutableDirectory() / "assets" / "app_icon.png";
    const auto icon2 = ExecutableDirectory().parent_path() / "assets" / "app_icon.png";
    const auto icon3 = std::filesystem::path("/usr/share/camera-screen/assets/app_icon.png");
    if (!LoadPngRgba(icon1, m_trayIconRgba) && !LoadPngRgba(icon2, m_trayIconRgba)) {
        LoadPngRgba(icon3, m_trayIconRgba);
    }
    return true;
}

void LinuxPlatformSystem::Shutdown() {
    UnregisterHotkeys();
    ShutdownTrayIcon();
}

void LinuxPlatformSystem::Tick() {}

std::filesystem::path LinuxPlatformSystem::ExecutableDirectory() const {
    char buf[4096]{};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        return std::filesystem::path(buf).parent_path();
    }
    return std::filesystem::current_path();
}

std::filesystem::path LinuxPlatformSystem::DefaultConfigPath() const {
    const char* xdgCfg = std::getenv("XDG_CONFIG_HOME");
    std::filesystem::path base;
    if (xdgCfg && xdgCfg[0] != '\0') {
        base = std::filesystem::path(xdgCfg);
    } else {
        const char* home = std::getenv("HOME");
        base = (home ? std::filesystem::path(home) : std::filesystem::current_path()) / ".config";
    }
    std::filesystem::path dir = base / "Camera-Screen";
    std::filesystem::path newCfg = dir / "config.json";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (!std::filesystem::exists(newCfg, ec)) {
        const std::filesystem::path legacy1 = base / "verdantcap" / "config.json";
        const std::filesystem::path legacy2 = base / "camera-screen" / "config.json";
        if (std::filesystem::exists(legacy1, ec)) {
            std::filesystem::copy_file(legacy1, newCfg, std::filesystem::copy_options::skip_existing, ec);
        } else if (std::filesystem::exists(legacy2, ec)) {
            std::filesystem::copy_file(legacy2, newCfg, std::filesystem::copy_options::skip_existing, ec);
        }
    }
    return newCfg;
}

std::filesystem::path LinuxPlatformSystem::DefaultVideoDirectory() const {
    auto dir = ResolveXdgUserDir("XDG_VIDEOS_DIR", "Videos") / "Camera-Screen";
    try { std::filesystem::create_directories(dir); } catch (...) {}
    return dir;
}

std::filesystem::path LinuxPlatformSystem::DefaultMusicDirectory() const {
    auto dir = ResolveXdgUserDir("XDG_MUSIC_DIR", "Music") / "Camera-Screen";
    try { std::filesystem::create_directories(dir); } catch (...) {}
    return dir;
}

std::filesystem::path LinuxPlatformSystem::DefaultLogPath() const {
    const char* xdgState = std::getenv("XDG_STATE_HOME");
    std::filesystem::path base;
    if (xdgState && xdgState[0] != '\0') {
        base = std::filesystem::path(xdgState);
    } else {
        const char* home = std::getenv("HOME");
        base = (home ? std::filesystem::path(home) : std::filesystem::current_path()) / ".local" / "state";
    }
    return base / "camera-screen" / "camera-screen.log";
}

std::string LinuxPlatformSystem::FormatHotkey(const HotkeyBinding& hk) const {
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
        s += "Key#" + std::to_string(hk.key);
    }
    return s;
}

void LinuxPlatformSystem::ApplyHotkeys(const HotkeyBinding& recordHk,
                                       const HotkeyBinding& pauseHk,
                                       const HotkeyBinding& muteHk) {
    UnregisterHotkeys();
    if (m_isWayland) {
        if (RegisterWaylandPortalHotkeys(recordHk, pauseHk, muteHk)) {
            return;
        }
        CSLOG_INFO("Wayland GlobalShortcuts portal unavailable; attempting XWayland/X11 hotkey fallback.");
    }
    StartX11HotkeyThread(recordHk, pauseHk, muteHk);
}

void LinuxPlatformSystem::UnregisterHotkeys() {
    StopX11HotkeyThread();
}

void LinuxPlatformSystem::StartX11HotkeyThread(HotkeyBinding rec, HotkeyBinding pause, HotkeyBinding mute) {
    StopX11HotkeyThread();
    m_x11HkRunning.store(true, std::memory_order_release);

    m_x11HkThread = std::thread([this, rec, pause, mute]() {
        Display* dpy = XOpenDisplay(nullptr);
        if (!dpy) return;
        Window root = DefaultRootWindow(dpy);

        struct GrabSpec { HotkeyAction action; KeyCode code; unsigned int mods; };
        std::vector<GrabSpec> specs;

        auto registerBinding = [&](HotkeyAction act, const HotkeyBinding& hk) {
            KeySym sym = PortableKeyToXKeySym(hk.key);
            if (sym == NoSymbol) return;
            KeyCode kc = XKeysymToKeycode(dpy, sym);
            if (kc == 0) return;
            unsigned int mods = 0;
            if (hk.modifiers & kModCtrl)  mods |= ControlMask;
            if (hk.modifiers & kModAlt)   mods |= Mod1Mask;
            if (hk.modifiers & kModShift) mods |= ShiftMask;

            // Grab with all NumLock/CapsLock combinations so keys always trigger reliably
            const unsigned int extraMasks[4] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
            for (unsigned int em : extraMasks) {
                XGrabKey(dpy, kc, mods | em, root, True, GrabModeAsync, GrabModeAsync);
            }
            specs.push_back({ act, kc, mods });
        };

        registerBinding(HotkeyAction::ToggleRecord, rec);
        registerBinding(HotkeyAction::TogglePause,  pause);
        registerBinding(HotkeyAction::ToggleMute,   mute);
        XSelectInput(dpy, root, KeyPressMask);
        XFlush(dpy);

        while (m_x11HkRunning.load(std::memory_order_acquire)) {
            while (XPending(dpy) > 0) {
                XEvent ev{};
                XNextEvent(dpy, &ev);
                if (ev.type == KeyPress) {
                    const unsigned int cleanState = ev.xkey.state & (ControlMask | Mod1Mask | ShiftMask);
                    for (const auto& s : specs) {
                        if (ev.xkey.keycode == s.code && cleanState == s.mods) {
                            if (m_cb.onHotkey) m_cb.onHotkey(s.action);
                            break;
                        }
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        XUngrabKey(dpy, AnyKey, AnyModifier, root);
        XCloseDisplay(dpy);
    });
}

void LinuxPlatformSystem::StopX11HotkeyThread() {
    m_x11HkRunning.store(false, std::memory_order_release);
    if (m_x11HkThread.joinable()) m_x11HkThread.join();
}

bool LinuxPlatformSystem::RegisterWaylandPortalHotkeys(const HotkeyBinding& rec,
                                                       const HotkeyBinding& pause,
                                                       const HotkeyBinding& mute) {
    if (!m_dbusConn) return false;

    DBusError err;
    dbus_error_init(&err);

    // Subscribe to org.freedesktop.portal.GlobalShortcuts::Activated signals
    dbus_bus_add_match(m_dbusConn,
                       "type='signal',interface='org.freedesktop.portal.GlobalShortcuts',member='Activated'",
                       &err);
    if (dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        return false;
    }

    // Create GlobalShortcuts portal session
    DBusMessage* msg = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.GlobalShortcuts", "CreateSession");
    if (!msg) return false;

    const std::string tok = "vc_hk_" + std::to_string(getpid());
    DBusMessageIter args{}, dict{}, entry{}, var{};
    dbus_message_iter_init_append(msg, &args);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
    const char* k = "session_handle_token";
    const char* v = tok.c_str();
    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(&dict, &entry);
    dbus_message_iter_close_container(&args, &dict);

    DBusMessage* reply = dbus_connection_send_with_reply_and_block(m_dbusConn, msg, 2000, &err);
    dbus_message_unref(msg);
    if (!reply || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        if (reply) dbus_message_unref(reply);
        return false;
    }
    dbus_message_unref(reply);

    const char* uniqueName = dbus_bus_get_unique_name(m_dbusConn);
    std::string sender = uniqueName ? uniqueName : "";
    if (!sender.empty() && sender[0] == ':') sender.erase(0, 1);
    for (char& ch : sender) if (ch == '.') ch = '_';
    m_portalShortcutSession = "/org/freedesktop/portal/desktop/session/" + sender + "/" + tok;

    // Bind shortcuts (record, pause, mute)
    DBusMessage* bindMsg = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.GlobalShortcuts", "BindShortcuts");
    if (bindMsg) {
        const char* sh = m_portalShortcutSession.c_str();
        const char* parent = "";
        DBusMessageIter bArgs{}, scArr{}, optDict{};
        dbus_message_iter_init_append(bindMsg, &bArgs);
        dbus_message_iter_append_basic(&bArgs, DBUS_TYPE_OBJECT_PATH, &sh);
        dbus_message_iter_open_container(&bArgs, DBUS_TYPE_ARRAY, "(sa{sv})", &scArr);

        auto addShortcut = [&](const char* id, const char* desc, const HotkeyBinding& hk) {
            DBusMessageIter st{}, d{}, e{}, vv{};
            dbus_message_iter_open_container(&scArr, DBUS_TYPE_STRUCT, nullptr, &st);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &id);
            dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &d);

            const char* dk = "description";
            dbus_message_iter_open_container(&d, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
            dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &dk);
            dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, "s", &vv);
            dbus_message_iter_append_basic(&vv, DBUS_TYPE_STRING, &desc);
            dbus_message_iter_close_container(&e, &vv);
            dbus_message_iter_close_container(&d, &e);

            std::string trig = PortableHotkeyToPortalTrigger(hk);
            if (!trig.empty()) {
                const char* tk = "preferred_trigger";
                const char* tv = trig.c_str();
                dbus_message_iter_open_container(&d, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
                dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &tk);
                dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, "s", &vv);
                dbus_message_iter_append_basic(&vv, DBUS_TYPE_STRING, &tv);
                dbus_message_iter_close_container(&e, &vv);
                dbus_message_iter_close_container(&d, &e);
            }
            dbus_message_iter_close_container(&st, &d);
            dbus_message_iter_close_container(&scArr, &st);
        };

        addShortcut("toggle_record", "Начать / Остановить запись Camera-Screen", rec);
        addShortcut("toggle_pause",  "Пауза / Продолжить запись Camera-Screen", pause);
        addShortcut("toggle_mute",   "Микрофон Вкл / Выкл Camera-Screen", mute);

        dbus_message_iter_close_container(&bArgs, &scArr);
        dbus_message_iter_append_basic(&bArgs, DBUS_TYPE_STRING, &parent);
        dbus_message_iter_open_container(&bArgs, DBUS_TYPE_ARRAY, "{sv}", &optDict);
        dbus_message_iter_close_container(&bArgs, &optDict);

        dbus_connection_send(m_dbusConn, bindMsg, nullptr);
        dbus_connection_flush(m_dbusConn);
        dbus_message_unref(bindMsg);
    }
    return true;
}

int LinuxPlatformSystem::HandleSniMessage(DBusConnection* conn, void* msgPtr, void* userData) {
    auto* self = static_cast<LinuxPlatformSystem*>(userData);
    auto* msg  = static_cast<DBusMessage*>(msgPtr);
    if (!self || !msg) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

    // Handle Wayland GlobalShortcuts::Activated signal
    if (dbus_message_is_signal(msg, "org.freedesktop.portal.GlobalShortcuts", "Activated")) {
        const char* sessPath = nullptr;
        const char* shortcutId = nullptr;
        DBusError err;
        dbus_error_init(&err);
        if (dbus_message_get_args(msg, &err, DBUS_TYPE_OBJECT_PATH, &sessPath,
                                  DBUS_TYPE_STRING, &shortcutId, DBUS_TYPE_INVALID) && shortcutId) {
            if (self->m_cb.onHotkey) {
                if (std::strcmp(shortcutId, "toggle_record") == 0)      self->m_cb.onHotkey(HotkeyAction::ToggleRecord);
                else if (std::strcmp(shortcutId, "toggle_pause") == 0)  self->m_cb.onHotkey(HotkeyAction::TogglePause);
                else if (std::strcmp(shortcutId, "toggle_mute") == 0)   self->m_cb.onHotkey(HotkeyAction::ToggleMute);
            }
        }
        dbus_error_free(&err);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    // Handle org.kde.StatusNotifierItem methods & properties
    if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "Activate") ||
        dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "SecondaryActivate")) {
        if (self->m_cb.onTrayRestore) self->m_cb.onTrayRestore();
        DBusMessage* reply = dbus_message_new_method_return(msg);
        if (reply) { dbus_connection_send(conn, reply, nullptr); dbus_message_unref(reply); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        const char* iface = nullptr;
        const char* prop  = nullptr;
        DBusError err;
        dbus_error_init(&err);
        if (dbus_message_get_args(msg, &err, DBUS_TYPE_STRING, &iface,
                                  DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID) && prop) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter iter{};
            dbus_message_iter_init_append(reply, &iter);

            if (std::strcmp(prop, "Id") == 0)            AppendVariantString(&iter, "camera-screen");
            else if (std::strcmp(prop, "Category") == 0) AppendVariantString(&iter, "ApplicationStatus");
            else if (std::strcmp(prop, "Status") == 0)   AppendVariantString(&iter, "Active");
            else if (std::strcmp(prop, "Title") == 0)    AppendVariantString(&iter, "Camera-Screen");
            else if (std::strcmp(prop, "IconName") == 0) AppendVariantString(&iter, "camera-screen");
            else if (std::strcmp(prop, "IconPixmap") == 0) AppendIconPixmapVariant(&iter, self->m_trayIconRgba);
            else if (std::strcmp(prop, "ItemIsMenu") == 0) {
                DBusMessageIter v{};
                dbus_bool_t b = FALSE;
                dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "b", &v);
                dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &b);
                dbus_message_iter_close_container(&iter, &v);
            } else if (std::strcmp(prop, "ToolTip") == 0) {
                std::string tip;
                { std::lock_guard<std::mutex> l(self->m_tipMutex); tip = self->m_trayTooltip; }
                DBusMessageIter v{}, st{}, pixArr{};
                const char* emptyStr = "";
                const char* titleStr = "Camera-Screen";
                const char* bodyStr  = tip.c_str();
                dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &v);
                dbus_message_iter_open_container(&v, DBUS_TYPE_STRUCT, nullptr, &st);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &emptyStr);
                dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "(iiay)", &pixArr);
                dbus_message_iter_close_container(&st, &pixArr);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &titleStr);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &bodyStr);
                dbus_message_iter_close_container(&v, &st);
                dbus_message_iter_close_container(&iter, &v);
            } else {
                AppendVariantString(&iter, "");
            }

            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            dbus_error_free(&err);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        dbus_error_free(&err);
    }

    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

bool LinuxPlatformSystem::InitTrayIcon() {
    ShutdownTrayIcon();

    DBusError err;
    dbus_error_init(&err);
    m_dbusConn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!m_dbusConn || dbus_error_is_set(&err)) {
        CSLOG_WARN("Linux tray (StatusNotifierItem): session D-Bus unavailable.");
        dbus_error_free(&err);
        return false;
    }

    m_sniServiceName = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
    dbus_bus_request_name(m_dbusConn, m_sniServiceName.c_str(), DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);

    dbus_connection_add_filter(
        m_dbusConn,
        [](DBusConnection* c, DBusMessage* m, void* ud) -> DBusHandlerResult {
            return static_cast<DBusHandlerResult>(HandleSniMessage(c, m, ud));
        },
        this, nullptr);

    DBusMessage* regMsg = dbus_message_new_method_call(
        "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem");
    if (regMsg) {
        const char* svc = m_sniServiceName.c_str();
        dbus_message_append_args(regMsg, DBUS_TYPE_STRING, &svc, DBUS_TYPE_INVALID);
        dbus_connection_send(m_dbusConn, regMsg, nullptr);
        dbus_connection_flush(m_dbusConn);
        dbus_message_unref(regMsg);
    }

    m_dbusRunning.store(true, std::memory_order_release);
    m_dbusThread = std::thread(&LinuxPlatformSystem::DbusWorkerLoop, this);
    CSLOG_INFO("Linux StatusNotifierItem tray registered (%s).", m_sniServiceName.c_str());
    return true;
}

void LinuxPlatformSystem::DbusWorkerLoop() {
    while (m_dbusRunning.load(std::memory_order_acquire) && m_dbusConn) {
        dbus_connection_read_write_dispatch(m_dbusConn, 100);
    }
}

void LinuxPlatformSystem::SetTrayTooltip(const std::string& utf8Tooltip) {
    {
        std::lock_guard<std::mutex> l(m_tipMutex);
        m_trayTooltip = utf8Tooltip;
    }
    if (m_dbusConn) {
        DBusMessage* sig = dbus_message_new_signal("/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewToolTip");
        if (sig) {
            dbus_connection_send(m_dbusConn, sig, nullptr);
            dbus_connection_flush(m_dbusConn);
            dbus_message_unref(sig);
        }
    }
}

void LinuxPlatformSystem::ShutdownTrayIcon() {
    m_dbusRunning.store(false, std::memory_order_release);
    if (m_dbusThread.joinable()) m_dbusThread.join();
    if (m_dbusConn) {
        dbus_connection_close(m_dbusConn);
        dbus_connection_unref(m_dbusConn);
        m_dbusConn = nullptr;
    }
}

void LinuxPlatformSystem::OpenDirectoryInFileManager(const std::filesystem::path& dir) {
    try { std::filesystem::create_directories(dir); } catch (...) {}
    std::string target = dir.string();
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        const char* argv[] = { "xdg-open", target.c_str(), nullptr };
        execvp("xdg-open", const_cast<char* const*>(argv));
        _exit(127);
    }
}

bool LinuxPlatformSystem::BrowseForFolder(const std::string& titleUtf8, std::string& outFolderUtf8) {
    // Use zenity or kdialog safely via pipe + fork/execvp (no shell expansion)
    int pipefd[2]{-1, -1};
    if (pipe(pipefd) != 0) return false;

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        const char* zenArgs[] = { "zenity", "--file-selection", "--directory", "--title", titleUtf8.c_str(), nullptr };
        execvp("zenity", const_cast<char* const*>(zenArgs));
        const char* kdeArgs[] = { "kdialog", "--getexistingdirectory", ".", "--title", titleUtf8.c_str(), nullptr };
        execvp("kdialog", const_cast<char* const*>(kdeArgs));
        _exit(127);
    }

    close(pipefd[1]);
    std::string output;
    char buf[512];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        output.append(buf, static_cast<size_t>(n));
    }
    close(pipefd[0]);

    int status = 0;
    if (pid > 0) waitpid(pid, &status, 0);
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.pop_back();
    }
    if (!output.empty() && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        outFolderUtf8 = output;
        return true;
    }
    return false;
}

bool LinuxPlatformSystem::BrowseForImageFile(const std::string& titleUtf8, std::string& outFileUtf8) {
    int pipefd[2]{-1, -1};
    if (pipe(pipefd) != 0) return false;

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        const char* zenArgs[] = {
            "zenity", "--file-selection", "--title", titleUtf8.c_str(),
            "--file-filter=Images | *.png *.jpg *.jpeg *.webp *.PNG *.JPG *.JPEG *.WEBP",
            nullptr
        };
        execvp("zenity", const_cast<char* const*>(zenArgs));
        const char* kdeArgs[] = {
            "kdialog", "--getopenfilename", ".", "*.png *.jpg *.jpeg *.webp|Images",
            "--title", titleUtf8.c_str(), nullptr
        };
        execvp("kdialog", const_cast<char* const*>(kdeArgs));
        _exit(127);
    }

    close(pipefd[1]);
    std::string output;
    char buf[512];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        output.append(buf, static_cast<size_t>(n));
    }
    close(pipefd[0]);

    int status = 0;
    if (pid > 0) waitpid(pid, &status, 0);
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.pop_back();
    }
    if (!output.empty() && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        outFileUtf8 = output;
        return true;
    }
    return false;
}

void LinuxPlatformSystem::PlayPcmSoundAsync(const int16_t* stereoPcm, size_t frameCount, uint32_t sampleRate) {
#ifdef CAMERASCREEN_HAS_PULSEAUDIO
    if (!stereoPcm || frameCount == 0 || sampleRate == 0) return;
    std::vector<int16_t> copy(stereoPcm, stereoPcm + frameCount * 2);
    std::thread([samples = std::move(copy), sampleRate]() {
        pa_sample_spec ss{};
        ss.format   = PA_SAMPLE_S16LE;
        ss.rate     = sampleRate;
        ss.channels = 2;
        int err = 0;
        pa_simple* pa = pa_simple_new(nullptr, "Camera-Screen", PA_STREAM_PLAYBACK,
                                      nullptr, "UI Sound", &ss, nullptr, nullptr, &err);
        if (pa) {
            pa_simple_write(pa, samples.data(), samples.size() * sizeof(int16_t), &err);
            pa_simple_drain(pa, &err);
            pa_simple_free(pa);
        }
    }).detach();
#else
    (void)stereoPcm;
    (void)frameCount;
    (void)sampleRate;
#endif
}

} // namespace camscreen
