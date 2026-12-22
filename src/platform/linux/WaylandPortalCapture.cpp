#include "platform/linux/WaylandPortalCapture.h"
#include "core/Logger.h"
#include "platform/linux/VulkanGraphicsBackend.h"

#include <dbus/dbus.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <spa/buffer/buffer.h>
#include <spa/utils/result.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

namespace camscreen {

namespace {

std::atomic<uint32_t> g_portalReqCounter{1};

std::string MakeHandleToken(const char* prefix) {
    return std::string("camera-screen_") + prefix + "_" +
           std::to_string(getpid()) + "_" +
           std::to_string(g_portalReqCounter.fetch_add(1));
}

std::string BuildExpectedRequestPath(DBusConnection* conn, const std::string& token) {
    const char* uniqueName = dbus_bus_get_unique_name(conn);
    std::string sender = uniqueName ? uniqueName : "";
    if (!sender.empty() && sender[0] == ':') sender.erase(0, 1);
    for (char& ch : sender) {
        if (ch == '.') ch = '_';
    }
    return "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;
}

void AppendDictString(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter entry{}, variant{};
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

void AppendDictUInt32(DBusMessageIter* dict, const char* key, uint32_t val) {
    DBusMessageIter entry{}, variant{};
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &val);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

void AppendDictBool(DBusMessageIter* dict, const char* key, dbus_bool_t val) {
    DBusMessageIter entry{}, variant{};
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &val);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

// Waits for org.freedesktop.portal.Request::Response signal on expectedPath (timeoutMs).
DBusMessage* WaitPortalResponse(DBusConnection* conn, const std::string& expectedPath, int timeoutMs) {
    std::string rule = "type='signal',interface='org.freedesktop.portal.Request',member='Response',path='" +
                       expectedPath + "'";
    DBusError err;
    dbus_error_init(&err);
    dbus_bus_add_match(conn, rule.c_str(), &err);
    dbus_connection_flush(conn);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    DBusMessage* resultMsg = nullptr;

    while (std::chrono::steady_clock::now() < deadline) {
        dbus_connection_read_write(conn, 100);
        while (DBusMessage* msg = dbus_connection_pop_message(conn)) {
            if (dbus_message_is_signal(msg, "org.freedesktop.portal.Request", "Response") &&
                dbus_message_has_path(msg, expectedPath.c_str())) {
                resultMsg = msg;
                break;
            }
            dbus_message_unref(msg);
        }
        if (resultMsg) break;
    }

    dbus_bus_remove_match(conn, rule.c_str(), nullptr);
    return resultMsg;
}

bool ParseResponseSessionHandle(DBusMessage* responseMsg, std::string& outSessionHandle) {
    DBusMessageIter iter{};
    if (!dbus_message_iter_init(responseMsg, &iter)) return false;
    uint32_t responseCode = 2;
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) return false;
    dbus_message_iter_get_basic(&iter, &responseCode);
    if (responseCode != 0) return false;

    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return false;
    DBusMessageIter dict{};
    dbus_message_iter_recurse(&iter, &dict);
    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry{};
        dbus_message_iter_recurse(&dict, &entry);
        const char* key = nullptr;
        dbus_message_iter_get_basic(&entry, &key);
        if (key && std::strcmp(key, "session_handle") == 0 && dbus_message_iter_next(&entry)) {
            DBusMessageIter var{};
            dbus_message_iter_recurse(&entry, &var);
            if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING ||
                dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_OBJECT_PATH) {
                const char* val = nullptr;
                dbus_message_iter_get_basic(&var, &val);
                if (val) {
                    outSessionHandle = val;
                    return true;
                }
            }
        }
        dbus_message_iter_next(&dict);
    }
    return false;
}

bool ParseResponseNodeId(DBusMessage* responseMsg, uint32_t& outNodeId) {
    DBusMessageIter iter{};
    if (!dbus_message_iter_init(responseMsg, &iter)) return false;
    uint32_t code = 2;
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) return false;
    dbus_message_iter_get_basic(&iter, &code);
    if (code != 0) return false;

    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return false;
    DBusMessageIter dict{};
    dbus_message_iter_recurse(&iter, &dict);
    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry{};
        dbus_message_iter_recurse(&dict, &entry);
        const char* key = nullptr;
        dbus_message_iter_get_basic(&entry, &key);
        if (key && std::strcmp(key, "streams") == 0 && dbus_message_iter_next(&entry)) {
            DBusMessageIter var{}, arr{}, st{};
            dbus_message_iter_recurse(&entry, &var);
            if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&var, &arr);
                if (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                    dbus_message_iter_recurse(&arr, &st);
                    if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_UINT32) {
                        dbus_message_iter_get_basic(&st, &outNodeId);
                        return true;
                    }
                }
            }
        }
        dbus_message_iter_next(&dict);
    }
    return false;
}

} // namespace

WaylandPortalCapture::~WaylandPortalCapture() {
    Stop();
}

bool WaylandPortalCapture::Start(VulkanGraphicsBackend* vkGfx, uint32_t sourceTypeMask,
                                 bool captureCursor, FrameReadyCallback onFrame) {
    Stop();
    if (!vkGfx) return false;
    m_vkGfx = vkGfx;
    m_onFrame = std::move(onFrame);

    int pwFd = -1;
    uint32_t nodeId = 0;
    if (!NegotiatePortalSession(sourceTypeMask, captureCursor, pwFd, nodeId)) {
        return false;
    }

    m_pwFd = pwFd;
    m_nodeId = nodeId;
    if (!StartPipeWireStream(pwFd, nodeId)) {
        Stop();
        return false;
    }
    return true;
}

bool WaylandPortalCapture::NegotiatePortalSession(uint32_t sourceTypeMask, bool captureCursor,
                                                  int& outPwFd, uint32_t& outNodeId) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        CSLOG_ERROR("WaylandPortalCapture: D-Bus session bus connection failed: %s",
                   err.message ? err.message : "unknown");
        dbus_error_free(&err);
        return false;
    }

    auto cleanupConn = [&]() {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
    };

    // 1. CreateSession
    const std::string req1 = MakeHandleToken("create");
    const std::string sessTok = MakeHandleToken("sess");
    const std::string exp1 = BuildExpectedRequestPath(conn, req1);
    {
        DBusMessage* msg = dbus_message_new_method_call(
            "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.ScreenCast", "CreateSession");
        DBusMessageIter args{}, dict{};
        dbus_message_iter_init_append(msg, &args);
        dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
        AppendDictString(&dict, "handle_token", req1.c_str());
        AppendDictString(&dict, "session_handle_token", sessTok.c_str());
        dbus_message_iter_close_container(&args, &dict);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 5000, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            CSLOG_ERROR("Portal CreateSession failed: %s", err.message ? err.message : "err");
            dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            cleanupConn();
            return false;
        }
        dbus_message_unref(reply);
    }

    DBusMessage* resp1 = WaitPortalResponse(conn, exp1, 10000);
    if (!resp1 || !ParseResponseSessionHandle(resp1, m_portalSessionHandle)) {
        if (resp1) dbus_message_unref(resp1);
        CSLOG_ERROR("Portal CreateSession did not return a valid session_handle.");
        cleanupConn();
        return false;
    }
    dbus_message_unref(resp1);

    // 2. SelectSources (types: 1=Monitor, 2=Window, 3=Both; cursor_mode: 2=Embedded, 1=Hidden)
    const std::string req2 = MakeHandleToken("select");
    const std::string exp2 = BuildExpectedRequestPath(conn, req2);
    {
        DBusMessage* msg = dbus_message_new_method_call(
            "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.ScreenCast", "SelectSources");
        DBusMessageIter args{}, dict{};
        const char* sh = m_portalSessionHandle.c_str();
        dbus_message_iter_init_append(msg, &args);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &sh);
        dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
        AppendDictString(&dict, "handle_token", req2.c_str());
        AppendDictUInt32(&dict, "types", sourceTypeMask ? sourceTypeMask : 3u);
        AppendDictBool(&dict, "multiple", FALSE);
        AppendDictUInt32(&dict, "cursor_mode", captureCursor ? 2u : 1u);
        dbus_message_iter_close_container(&args, &dict);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 5000, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            cleanupConn();
            return false;
        }
        dbus_message_unref(reply);
    }

    DBusMessage* resp2 = WaitPortalResponse(conn, exp2, 15000);
    if (!resp2) { cleanupConn(); return false; }
    dbus_message_unref(resp2);

    // 3. Start (triggers native Wayland compositor source approval dialog)
    const std::string req3 = MakeHandleToken("start");
    const std::string exp3 = BuildExpectedRequestPath(conn, req3);
    {
        DBusMessage* msg = dbus_message_new_method_call(
            "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.ScreenCast", "Start");
        DBusMessageIter args{}, dict{};
        const char* sh = m_portalSessionHandle.c_str();
        const char* parentWin = "";
        dbus_message_iter_init_append(msg, &args);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &sh);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &parentWin);
        dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
        AppendDictString(&dict, "handle_token", req3.c_str());
        dbus_message_iter_close_container(&args, &dict);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 5000, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            cleanupConn();
            return false;
        }
        dbus_message_unref(reply);
    }

    DBusMessage* resp3 = WaitPortalResponse(conn, exp3, 60000);
    if (!resp3 || !ParseResponseNodeId(resp3, outNodeId)) {
        if (resp3) dbus_message_unref(resp3);
        CSLOG_WARN("Wayland ScreenCast Start cancelled or returned no PipeWire node.");
        cleanupConn();
        return false;
    }
    dbus_message_unref(resp3);

    // 4. OpenPipeWireRemote -> acquire sandboxed PipeWire file descriptor
    {
        DBusMessage* msg = dbus_message_new_method_call(
            "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.ScreenCast", "OpenPipeWireRemote");
        DBusMessageIter args{}, dict{};
        const char* sh = m_portalSessionHandle.c_str();
        dbus_message_iter_init_append(msg, &args);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &sh);
        dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict);
        dbus_message_iter_close_container(&args, &dict);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 5000, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            cleanupConn();
            return false;
        }
        int fd = -1;
        if (!dbus_message_get_args(reply, &err, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID) || fd < 0) {
            dbus_error_free(&err);
            dbus_message_unref(reply);
            cleanupConn();
            return false;
        }
        outPwFd = fd;
        dbus_message_unref(reply);
    }

    cleanupConn();
    CSLOG_INFO("Wayland XDG ScreenCast Portal granted PipeWire node=%u (fd=%d)", outNodeId, outPwFd);
    return true;
}

void WaylandPortalCapture::OnStreamStateChanged(void* userdata, int, int state, const char* error) {
    auto* self = static_cast<WaylandPortalCapture*>(userdata);
    if (state == PW_STREAM_STATE_ERROR) {
        CSLOG_ERROR("PipeWire ScreenCast stream error: %s", error ? error : "unknown");
        self->m_running.store(false, std::memory_order_release);
    }
}

void WaylandPortalCapture::OnStreamParamChanged(void* userdata, uint32_t id, const struct spa_pod* param) {
    static_cast<WaylandPortalCapture*>(userdata)->HandlePipeWireParamChanged(id, param);
}

void WaylandPortalCapture::OnStreamProcess(void* userdata) {
    static_cast<WaylandPortalCapture*>(userdata)->HandlePipeWireProcess();
}

void WaylandPortalCapture::HandlePipeWireParamChanged(uint32_t id, const void* paramPtr) {
    const auto* param = static_cast<const struct spa_pod*>(paramPtr);
    if (!param || id != SPA_PARAM_Format) return;

    struct spa_video_info info{};
    if (spa_format_parse(param, &info.media_type, &info.media_subtype) < 0) return;
    if (info.media_type != SPA_MEDIA_TYPE_video || info.media_subtype != SPA_MEDIA_SUBTYPE_raw) return;
    if (spa_format_video_raw_parse(param, &info.info.raw) < 0) return;

    m_videoWidth  = info.info.raw.size.width;
    m_videoHeight = info.info.raw.size.height;
    m_videoFormat = info.info.raw.format;
    m_drmModifier = info.info.raw.modifier;

    uint8_t buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
    const uint32_t dataTypes = m_vkGfx && m_vkGfx->SupportsDmaBuf()
        ? ((1u << SPA_DATA_DmaBuf) | (1u << SPA_DATA_MemFd) | (1u << SPA_DATA_MemPtr))
        : ((1u << SPA_DATA_MemFd) | (1u << SPA_DATA_MemPtr));

    const struct spa_pod* params[1];
    params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(dataTypes)));
    pw_stream_update_params(m_pwStream, params, 1);
}

void WaylandPortalCapture::HandlePipeWireProcess() {
    if (!m_pwStream || !m_vkGfx) return;
    struct pw_buffer* pwBuf = pw_stream_dequeue_buffer(m_pwStream);
    if (!pwBuf) return;

    struct spa_buffer* sb = pwBuf->buffer;
    if (sb && sb->n_datas > 0 && m_videoWidth > 0 && m_videoHeight > 0) {
        const struct spa_data& d = sb->datas[0];
        const bool isRgba = (m_videoFormat == SPA_VIDEO_FORMAT_RGBA || m_videoFormat == SPA_VIDEO_FORMAT_RGBx);
        const uint32_t stride = (d.chunk && d.chunk->stride > 0)
            ? static_cast<uint32_t>(d.chunk->stride) : (m_videoWidth * 4u);

        CapturedFrameView view{};
        bool imported = false;

        if (d.type == SPA_DATA_DmaBuf && d.fd >= 0) {
            imported = m_vkGfx->ImportDmaBufPreview(static_cast<int>(d.fd), m_videoWidth, m_videoHeight,
                                                    stride, m_drmModifier, isRgba, view);
            if (imported) {
                m_usingDmaBuf.store(true, std::memory_order_relaxed);
            }
        }

        if (!imported && d.data) {
            m_usingDmaBuf.store(false, std::memory_order_relaxed);
            const auto* bytes = static_cast<const uint8_t*>(d.data) + (d.chunk ? d.chunk->offset : 0);
            imported = m_vkGfx->UploadHostBgraPreview(bytes, m_videoWidth, m_videoHeight, stride, isRgba, view);
        }

        if (imported && m_onFrame) {
            m_onFrame(view);
        }
    }

    pw_stream_queue_buffer(m_pwStream, pwBuf);
}

bool WaylandPortalCapture::StartPipeWireStream(int pwFd, uint32_t nodeId) {
    m_pwLoop = pw_thread_loop_new("camera-screen-pw-video", nullptr);
    if (!m_pwLoop) return false;

    pw_thread_loop_lock(m_pwLoop);
    m_pwContext = pw_context_new(pw_thread_loop_get_loop(m_pwLoop), nullptr, 0);
    if (!m_pwContext) {
        pw_thread_loop_unlock(m_pwLoop);
        return false;
    }

    m_pwCore = pw_context_connect_fd(m_pwContext, pwFd, nullptr, 0);
    if (!m_pwCore) {
        pw_thread_loop_unlock(m_pwLoop);
        return false;
    }
    m_pwFd = -1; // Owned by PipeWire core now

    static const struct pw_stream_events kEvents = []() {
        struct pw_stream_events e{};
        e.version       = PW_VERSION_STREAM_EVENTS;
        e.state_changed = [](void* d, enum pw_stream_state oldS, enum pw_stream_state newS, const char* err) {
            OnStreamStateChanged(d, static_cast<int>(oldS), static_cast<int>(newS), err);
        };
        e.param_changed = OnStreamParamChanged;
        e.process       = OnStreamProcess;
        return e;
    }();

    m_pwStream = pw_stream_new(m_pwCore, "Camera-Screen ScreenCast",
                               pw_properties_new(
                                   PW_KEY_MEDIA_TYPE, "Video",
                                   PW_KEY_MEDIA_CATEGORY, "Capture",
                                   PW_KEY_MEDIA_ROLE, "Screen",
                                   nullptr));
    if (!m_pwStream) {
        pw_thread_loop_unlock(m_pwLoop);
        return false;
    }

    m_streamHook = new spa_hook{};
    pw_stream_add_listener(m_pwStream, m_streamHook, &kEvents, this);

    uint8_t podBuf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(podBuf, sizeof(podBuf));
    struct spa_rectangle defRect = SPA_RECTANGLE(1920, 1080);
    struct spa_rectangle minRect = SPA_RECTANGLE(64, 64);
    struct spa_rectangle maxRect = SPA_RECTANGLE(7680, 4320);
    struct spa_fraction  defFps  = SPA_FRACTION(60, 1);
    struct spa_fraction  minFps  = SPA_FRACTION(1, 1);
    struct spa_fraction  maxFps  = SPA_FRACTION(144, 1);

    const struct spa_pod* params[1];
    params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType,    SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(
            4, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA,
               SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA),
        SPA_FORMAT_VIDEO_size,      SPA_POD_CHOICE_RANGE_Rectangle(&defRect, &minRect, &maxRect),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&defFps, &minFps, &maxFps)));

    int res = pw_stream_connect(
        m_pwStream, PW_DIRECTION_INPUT, nodeId,
        static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
        params, 1);

    if (res < 0) {
        pw_thread_loop_unlock(m_pwLoop);
        return false;
    }

    m_running.store(true, std::memory_order_release);
    pw_thread_loop_start(m_pwLoop);
    pw_thread_loop_unlock(m_pwLoop);
    return true;
}

void WaylandPortalCapture::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_pwLoop) {
        pw_thread_loop_lock(m_pwLoop);
        if (m_pwStream) {
            pw_stream_disconnect(m_pwStream);
            pw_stream_destroy(m_pwStream);
            m_pwStream = nullptr;
        }
        delete m_streamHook;
        m_streamHook = nullptr;
        if (m_pwCore)    { pw_core_disconnect(m_pwCore); m_pwCore = nullptr; }
        if (m_pwContext) { pw_context_destroy(m_pwContext); m_pwContext = nullptr; }
        pw_thread_loop_unlock(m_pwLoop);
        pw_thread_loop_stop(m_pwLoop);
        pw_thread_loop_destroy(m_pwLoop);
        m_pwLoop = nullptr;
    }
    if (m_pwFd >= 0) {
        close(m_pwFd);
        m_pwFd = -1;
    }
    m_portalSessionHandle.clear();
}

} // namespace camscreen
