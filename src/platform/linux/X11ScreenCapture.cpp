#include "platform/linux/X11ScreenCapture.h"
#include "core/BrowserDetect.h"
#include "core/Logger.h"
#include "platform/linux/VulkanGraphicsBackend.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <sys/ipc.h>
#include <sys/shm.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string_view>

namespace camscreen {

namespace {

std::string ReadProcComm(uint32_t pid) {
    if (pid == 0) return {};
    std::ifstream ifs("/proc/" + std::to_string(pid) + "/comm");
    std::string line;
    std::getline(ifs, line);
    return line;
}

bool ContainsCaseInsensitive(std::string_view hay, std::string_view needle) {
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                          [](char a, char b) {
                              return std::tolower(static_cast<unsigned char>(a)) ==
                                     std::tolower(static_cast<unsigned char>(b));
                          });
    return it != hay.end();
}

void CompositeXFixesCursor(Display* dpy, uint8_t* bgra, uint32_t w, uint32_t h,
                           uint32_t stride, int32_t capX, int32_t capY) {
    XFixesCursorImage* cur = XFixesGetCursorImage(dpy);
    if (!cur || !cur->pixels) {
        if (cur) XFree(cur);
        return;
    }

    const int32_t cx = cur->x - cur->xhot - capX;
    const int32_t cy = cur->y - cur->yhot - capY;
    for (int32_t row = 0; row < static_cast<int32_t>(cur->height); ++row) {
        const int32_t dy = cy + row;
        if (dy < 0 || dy >= static_cast<int32_t>(h)) continue;
        uint8_t* dstRow = bgra + static_cast<size_t>(dy) * stride;
        for (int32_t col = 0; col < static_cast<int32_t>(cur->width); ++col) {
            const int32_t dx = cx + col;
            if (dx < 0 || dx >= static_cast<int32_t>(w)) continue;
            const unsigned long px = cur->pixels[row * cur->width + col];
            const uint32_t a = (px >> 24) & 0xFF;
            if (a == 0) continue;
            const uint32_t r = (px >> 16) & 0xFF;
            const uint32_t g = (px >> 8)  & 0xFF;
            const uint32_t b = (px)       & 0xFF;
            uint8_t* dst = dstRow + static_cast<size_t>(dx) * 4;
            if (a == 255) {
                dst[0] = static_cast<uint8_t>(b);
                dst[1] = static_cast<uint8_t>(g);
                dst[2] = static_cast<uint8_t>(r);
                dst[3] = 255;
            } else {
                const uint32_t inv = 255 - a;
                // XFixes pixels are premultiplied ARGB
                dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255, b + (dst[0] * inv) / 255));
                dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255, g + (dst[1] * inv) / 255));
                dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255, r + (dst[2] * inv) / 255));
                dst[3] = 255;
            }
        }
    }
    XFree(cur);
}

} // namespace

X11ScreenCapture::~X11ScreenCapture() {
    Stop();
}

std::vector<MonitorInfo> X11ScreenCapture::EnumerateMonitors() {
    std::vector<MonitorInfo> out;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return out;

    Window root = DefaultRootWindow(dpy);
    XRRScreenResources* res = XRRGetScreenResourcesCurrent(dpy, root);
    if (res) {
        RROutput primary = XRRGetOutputPrimary(dpy, root);
        int idx = 0;
        for (int i = 0; i < res->noutput; ++i) {
            XRROutputInfo* oi = XRRGetOutputInfo(dpy, res, res->outputs[i]);
            if (oi && oi->connection == RR_Connected && oi->crtc != None) {
                XRRCrtcInfo* ci = XRRGetCrtcInfo(dpy, res, oi->crtc);
                if (ci && ci->width > 0 && ci->height > 0) {
                    MonitorInfo m{};
                    m.nativeId   = static_cast<uint64_t>(res->outputs[i]);
                    m.x          = ci->x;
                    m.y          = ci->y;
                    m.width      = ci->width;
                    m.height     = ci->height;
                    m.isPrimary  = (res->outputs[i] == primary) || (idx == 0);
                    m.outputIndex = idx;
                    m.deviceName = oi->name ? oi->name : ("Display" + std::to_string(idx + 1));
                    char buf[192];
                    std::snprintf(buf, sizeof(buf), "Дисплей %d (%s) — %ux%u%s",
                                  idx + 1, m.deviceName.c_str(), m.width, m.height,
                                  m.isPrimary ? " (Основной)" : "");
                    m.displayName = buf;
                    out.push_back(std::move(m));
                    ++idx;
                }
                if (ci) XRRFreeCrtcInfo(ci);
            }
            if (oi) XRRFreeOutputInfo(oi);
        }
        XRRFreeScreenResources(res);
    }

    if (out.empty()) {
        int scr = DefaultScreen(dpy);
        MonitorInfo m{};
        m.nativeId    = static_cast<uint64_t>(root);
        m.width       = static_cast<uint32_t>(DisplayWidth(dpy, scr));
        m.height      = static_cast<uint32_t>(DisplayHeight(dpy, scr));
        m.isPrimary   = true;
        m.outputIndex = 0;
        m.displayName = "Дисплей 1 — " + std::to_string(m.width) + "x" + std::to_string(m.height);
        out.push_back(std::move(m));
    }

    XCloseDisplay(dpy);
    return out;
}

std::vector<WindowInfo> X11ScreenCapture::EnumerateWindows() {
    std::vector<WindowInfo> out;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return out;

    Atom clientListAtom = XInternAtom(dpy, "_NET_CLIENT_LIST", True);
    Atom wmNameAtom     = XInternAtom(dpy, "_NET_WM_NAME", True);
    Atom wmPidAtom      = XInternAtom(dpy, "_NET_WM_PID", True);
    Atom utf8Atom       = XInternAtom(dpy, "UTF8_STRING", True);

    Atom actualType = None;
    int actualFmt = 0;
    unsigned long count = 0, bytesAfter = 0;
    unsigned char* data = nullptr;

    if (clientListAtom != None &&
        XGetWindowProperty(dpy, DefaultRootWindow(dpy), clientListAtom, 0, 1024, False,
                           XA_WINDOW, &actualType, &actualFmt, &count, &bytesAfter, &data) == Success && data) {
        auto* wins = reinterpret_cast<Window*>(data);
        for (unsigned long i = 0; i < count; ++i) {
            XWindowAttributes wa{};
            if (!XGetWindowAttributes(dpy, wins[i], &wa) || wa.map_state != IsViewable || wa.width < 64 || wa.height < 64) {
                continue;
            }

            std::string title;
            unsigned char* nameData = nullptr;
            unsigned long nameLen = 0, after = 0;
            Atom t = None; int fmt = 0;
            if (wmNameAtom != None &&
                XGetWindowProperty(dpy, wins[i], wmNameAtom, 0, 256, False, utf8Atom,
                                   &t, &fmt, &nameLen, &after, &nameData) == Success && nameData) {
                title.assign(reinterpret_cast<const char*>(nameData));
                XFree(nameData);
            } else {
                char* legacyName = nullptr;
                if (XFetchName(dpy, wins[i], &legacyName) && legacyName) {
                    title = legacyName;
                    XFree(legacyName);
                }
            }
            if (title.empty()) continue;

            uint32_t pid = 0;
            unsigned char* pidData = nullptr;
            unsigned long pidItems = 0;
            if (wmPidAtom != None &&
                XGetWindowProperty(dpy, wins[i], wmPidAtom, 0, 1, False, XA_CARDINAL,
                                   &t, &fmt, &pidItems, &after, &pidData) == Success && pidData && pidItems > 0) {
                pid = static_cast<uint32_t>(*reinterpret_cast<unsigned long*>(pidData));
                XFree(pidData);
            }

            WindowInfo wi{};
            wi.nativeId    = static_cast<uint64_t>(wins[i]);
            wi.processId   = pid;
            wi.width       = static_cast<uint32_t>(wa.width);
            wi.height      = static_cast<uint32_t>(wa.height);
            wi.title       = title;
            wi.processName = ReadProcComm(pid);
            wi.isBrowser   = DetectBrowserWindow(wi.processName, wi.title, wi.browserName, wi.tabTitle);
            wi.label       = wi.isBrowser
                ? ("[" + wi.browserName + "] " + wi.tabTitle)
                : (wi.processName.empty() ? wi.title : ("[" + wi.processName + "] " + wi.title));
            out.push_back(std::move(wi));
        }
        XFree(data);
    }

    std::stable_sort(out.begin(), out.end(), [](const WindowInfo& a, const WindowInfo& b) {
        return a.isBrowser && !b.isBrowser;
    });
    XCloseDisplay(dpy);
    return out;
}

uint64_t X11ScreenCapture::FindDiscordWindowId() {
    for (const auto& w : EnumerateWindows()) {
        if (ContainsCaseInsensitive(w.processName, "discord") ||
            ContainsCaseInsensitive(w.processName, "vesktop") ||
            ContainsCaseInsensitive(w.processName, "webcord") ||
            ContainsCaseInsensitive(w.title, "Discord")) {
            return w.nativeId;
        }
    }
    return 0;
}

bool X11ScreenCapture::StartMonitor(VulkanGraphicsBackend* vkGfx, const MonitorInfo& mon,
                                    bool captureCursor, FrameReadyCallback cb) {
    Stop();
    m_vkGfx = vkGfx;
    m_onFrame = std::move(cb);
    m_captureCursor.store(captureCursor, std::memory_order_relaxed);
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&X11ScreenCapture::CaptureLoop, this, false,
                           mon.x, mon.y, mon.width, mon.height, 0);
    return true;
}

bool X11ScreenCapture::StartWindow(VulkanGraphicsBackend* vkGfx, uint64_t x11WindowId,
                                   bool captureCursor, FrameReadyCallback cb) {
    Stop();
    if (x11WindowId == 0) return false;
    m_vkGfx = vkGfx;
    m_onFrame = std::move(cb);
    m_captureCursor.store(captureCursor, std::memory_order_relaxed);
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&X11ScreenCapture::CaptureLoop, this, true, 0, 0, 0, 0, x11WindowId);
    return true;
}

void X11ScreenCapture::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable()) m_thread.join();
}

namespace {

std::atomic<bool> g_x11ErrorOccurred{false};
int NonFatalX11ErrorHandler(Display*, XErrorEvent*) {
    g_x11ErrorOccurred.store(true, std::memory_order_relaxed);
    return 0;
}

} // namespace

void X11ScreenCapture::CaptureLoop(bool isWindow, int32_t x, int32_t y,
                                   uint32_t w, uint32_t h, uint64_t targetWin) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        CSLOG_ERROR("X11ScreenCapture: XOpenDisplay failed.");
        return;
    }

    XErrorHandler prevHandler = XSetErrorHandler(NonFatalX11ErrorHandler);
    m_windowStatus.store(WindowCaptureStatus::Ok, std::memory_order_release);

    int scr = DefaultScreen(dpy);
    Drawable drawable = isWindow ? static_cast<Drawable>(targetWin) : DefaultRootWindow(dpy);
    if (isWindow) {
        g_x11ErrorOccurred.store(false, std::memory_order_relaxed);
        XCompositeRedirectWindow(dpy, static_cast<Window>(targetWin), CompositeRedirectAutomatic);
        XSync(dpy, False);
        XWindowAttributes wa{};
        if (XGetWindowAttributes(dpy, static_cast<Window>(targetWin), &wa) && !g_x11ErrorOccurred.load()) {
            w = static_cast<uint32_t>(std::max(64, wa.width));
            h = static_cast<uint32_t>(std::max(64, wa.height));
            Window child = None;
            XTranslateCoordinates(dpy, static_cast<Window>(targetWin), DefaultRootWindow(dpy),
                                  0, 0, &x, &y, &child);
        }
    }

    XShmSegmentInfo shmInfo{};
    XImage* shmImg = nullptr;
    bool useShm = false;
    uint32_t shmW = 0, shmH = 0;

    auto destroyShm = [&]() {
        if (useShm && shmImg) {
            XShmDetach(dpy, &shmInfo);
            shmdt(shmInfo.shmaddr);
            XDestroyImage(shmImg);
        } else if (shmImg) {
            XDestroyImage(shmImg);
        }
        shmImg = nullptr;
        useShm = false;
        shmW = shmH = 0;
    };

    auto ensureShm = [&](uint32_t reqW, uint32_t reqH) {
        if (reqW == 0 || reqH == 0) return;
        if (useShm && shmImg && shmW == reqW && shmH == reqH) return;
        destroyShm();
        if (XShmQueryExtension(dpy)) {
            shmImg = XShmCreateImage(dpy, DefaultVisual(dpy, scr), static_cast<unsigned>(DefaultDepth(dpy, scr)),
                                     ZPixmap, nullptr, &shmInfo, reqW, reqH);
            if (shmImg) {
                shmInfo.shmid = shmget(IPC_PRIVATE, static_cast<size_t>(shmImg->bytes_per_line) * shmImg->height,
                                       IPC_CREAT | 0600);
                if (shmInfo.shmid >= 0) {
                    shmInfo.shmaddr = shmImg->data = static_cast<char*>(shmat(shmInfo.shmid, nullptr, 0));
                    shmInfo.readOnly = False;
                    if (shmInfo.shmaddr != reinterpret_cast<char*>(-1) && XShmAttach(dpy, &shmInfo)) {
                        useShm = true;
                        shmW = reqW;
                        shmH = reqH;
                    }
                    shmctl(shmInfo.shmid, IPC_RMID, nullptr);
                }
            }
        }
    };

    ensureShm(w, h);
    CSLOG_INFO("X11 Screen Capture started (%ux%u, MIT-SHM=%s)", w, h, useShm ? "YES" : "NO");

    while (m_running.load(std::memory_order_acquire)) {
        auto t0 = std::chrono::steady_clock::now();

        if (isWindow) {
            g_x11ErrorOccurred.store(false, std::memory_order_relaxed);
            XWindowAttributes wa{};
            Status st = XGetWindowAttributes(dpy, static_cast<Window>(targetWin), &wa);
            XSync(dpy, False);
            if (!st || g_x11ErrorOccurred.load(std::memory_order_relaxed)) {
                m_windowStatus.store(WindowCaptureStatus::Closed, std::memory_order_release);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            if (wa.map_state != IsViewable || wa.width < 16 || wa.height < 16) {
                m_windowStatus.store(WindowCaptureStatus::Minimized, std::memory_order_release);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            m_windowStatus.store(WindowCaptureStatus::Ok, std::memory_order_release);
            const uint32_t newW = static_cast<uint32_t>(wa.width);
            const uint32_t newH = static_cast<uint32_t>(wa.height);
            if (newW != w || newH != h) {
                w = newW;
                h = newH;
                ensureShm(w, h);
            }
            Window child = None;
            XTranslateCoordinates(dpy, static_cast<Window>(targetWin), DefaultRootWindow(dpy),
                                  0, 0, &x, &y, &child);
        }

        bool got = false;
        uint8_t* pixels = nullptr;
        uint32_t stride = 0;
        XImage* fallbackImg = nullptr;

        g_x11ErrorOccurred.store(false, std::memory_order_relaxed);
        if (useShm && shmImg) {
            got = (XShmGetImage(dpy, drawable, shmImg, isWindow ? 0 : x, isWindow ? 0 : y, AllPlanes) != 0) &&
                  !g_x11ErrorOccurred.load(std::memory_order_relaxed);
            pixels = reinterpret_cast<uint8_t*>(shmImg->data);
            stride = static_cast<uint32_t>(shmImg->bytes_per_line);
        } else {
            fallbackImg = XGetImage(dpy, drawable, isWindow ? 0 : x, isWindow ? 0 : y, w, h, AllPlanes, ZPixmap);
            if (fallbackImg && !g_x11ErrorOccurred.load(std::memory_order_relaxed)) {
                got = true;
                pixels = reinterpret_cast<uint8_t*>(fallbackImg->data);
                stride = static_cast<uint32_t>(fallbackImg->bytes_per_line);
            }
        }

        if (got && pixels && m_vkGfx) {
            if (m_captureCursor.load(std::memory_order_relaxed)) {
                CompositeXFixesCursor(dpy, pixels, w, h, stride, x, y);
            }
            CapturedFrameView view{};
            if (m_vkGfx->UploadHostBgraPreview(pixels, w, h, stride, false, view) && m_onFrame) {
                m_onFrame(view);
            }
        }

        if (fallbackImg) XDestroyImage(fallbackImg);

        auto elapsed = std::chrono::steady_clock::now() - t0;
        auto target = std::chrono::milliseconds(16);
        if (elapsed < target) {
            std::this_thread::sleep_for(target - elapsed);
        }
    }

    destroyShm();
    XSetErrorHandler(prevHandler);
    XCloseDisplay(dpy);
}

} // namespace camscreen
