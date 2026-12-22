#include "platform/linux/PipeWireAudioCapture.h"
#include "core/Logger.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/pod/builder.h>
#include <spa/utils/dict.h>

#ifndef PW_KEY_TARGET_OBJECT
#define PW_KEY_TARGET_OBJECT "target.object"
#endif
#ifndef PW_KEY_STREAM_CAPTURE_SINK
#define PW_KEY_STREAM_CAPTURE_SINK "stream.capture.sink"
#endif

#ifdef CAMERASCREEN_HAS_PULSEAUDIO
#include <pulse/simple.h>
#include <pulse/error.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace camscreen {

namespace {

bool MatchesDiscordToken(std::string_view value) {
    if (value.empty()) return false;
    std::string low(value);
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    static constexpr std::array<const char*, 10> kDiscordNames = {
        "discord", "discordcanary", "discordptb",
        "vesktop", "webcord", "armcord",
        "equibop", "dorion", "legcord", "vencord"
    };
    for (const char* tok : kDiscordNames) {
        if (low.find(tok) != std::string::npos) return true;
    }
    return false;
}

const struct spa_pod* BuildCanonicalAudioPod(uint8_t* buf, size_t bufSize) {
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, static_cast<uint32_t>(bufSize));
    struct spa_audio_info_raw info{};
    info.format   = SPA_AUDIO_FORMAT_F32;
    info.channels = IAudioStreamCapture::kCanonicalChannels;
    info.rate     = IAudioStreamCapture::kCanonicalSampleRate;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    return spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info);
}

} // namespace

// ============================================================================
// PipeWireAudioStream (Mic & System Loopback + PulseAudio Fallback)
// ============================================================================

PipeWireAudioStream::~PipeWireAudioStream() {
    Stop();
}

std::vector<AudioDeviceInfo> PipeWireAudioStream::EnumerateDevices(bool captureEndpoints) {
    std::vector<AudioDeviceInfo> out;

    struct pw_main_loop* ml = pw_main_loop_new(nullptr);
    if (!ml) return out;
    struct pw_context* ctx = pw_context_new(pw_main_loop_get_loop(ml), nullptr, 0);
    struct pw_core* core = ctx ? pw_context_connect(ctx, nullptr, 0) : nullptr;
    if (!core) {
        if (ctx) pw_context_destroy(ctx);
        pw_main_loop_destroy(ml);
        return out;
    }

    struct EnumCtx {
        bool wantSources;
        std::vector<AudioDeviceInfo>* list;
        struct pw_main_loop* loop;
        int syncSeq;
    } ec{ captureEndpoints, &out, ml, 0 };

    struct pw_registry* reg = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
    struct spa_hook regHook{}, coreHook{};

    static const struct pw_registry_events kRegEv = []() {
        struct pw_registry_events e{};
        e.version = PW_VERSION_REGISTRY_EVENTS;
        e.global = [](void* data, uint32_t, uint32_t, const char* type, uint32_t, const struct spa_dict* props) {
            auto* c = static_cast<EnumCtx*>(data);
            if (!props || !type || std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0) return;
            const char* mediaClass = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
            if (!mediaClass) return;

            const bool match = c->wantSources
                ? (std::strcmp(mediaClass, "Audio/Source") == 0)
                : (std::strcmp(mediaClass, "Audio/Sink") == 0);
            if (!match) return;

            const char* nodeName = spa_dict_lookup(props, PW_KEY_NODE_NAME);
            const char* nodeDesc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
            if (!nodeName) return;

            AudioDeviceInfo info{};
            info.id        = nodeName;
            info.name      = nodeDesc ? nodeDesc : nodeName;
            info.isDefault = c->list->empty();
            c->list->push_back(std::move(info));
        };
        return e;
    }();

    static const struct pw_core_events kCoreEv = []() {
        struct pw_core_events e{};
        e.version = PW_VERSION_CORE_EVENTS;
        e.done = [](void* data, uint32_t id, int seq) {
            auto* c = static_cast<EnumCtx*>(data);
            if (id == PW_ID_CORE && seq == c->syncSeq) {
                pw_main_loop_quit(c->loop);
            }
        };
        return e;
    }();

    pw_registry_add_listener(reg, &regHook, &kRegEv, &ec);
    pw_core_add_listener(core, &coreHook, &kCoreEv, &ec);
    ec.syncSeq = pw_core_sync(core, PW_ID_CORE, 0);
    pw_main_loop_run(ml);

    spa_hook_remove(&regHook);
    spa_hook_remove(&coreHook);
    pw_proxy_destroy(reinterpret_cast<struct pw_proxy*>(reg));
    pw_core_disconnect(core);
    pw_context_destroy(ctx);
    pw_main_loop_destroy(ml);
    return out;
}

std::string PipeWireAudioStream::ActiveDeviceName() const {
    std::lock_guard<std::mutex> lock(m_nameMutex);
    return m_activeDeviceName;
}

bool PipeWireAudioStream::Start(bool loopback, const std::string& deviceId) {
    Stop();
    m_ring.Clear();

    if (StartPipeWire(loopback, deviceId)) {
        return true;
    }

#ifdef CAMERASCREEN_HAS_PULSEAUDIO
    CSLOG_WARN("PipeWire audio unavailable; falling back to PulseAudio (%s).",
              loopback ? "loopback" : "mic");
    m_running.store(true, std::memory_order_release);
    m_fallbackThread = std::thread(&PipeWireAudioStream::PulseFallbackLoop, this, loopback, deviceId);
    return true;
#else
    return false;
#endif
}

bool PipeWireAudioStream::StartPipeWire(bool loopback, const std::string& deviceId) {
    m_loop = pw_thread_loop_new(loopback ? "camerascreen-pw-sys" : "camerascreen-pw-mic", nullptr);
    if (!m_loop) return false;

    pw_thread_loop_lock(m_loop);
    m_context = pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0);
    m_core    = m_context ? pw_context_connect(m_context, nullptr, 0) : nullptr;
    if (!m_core) {
        pw_thread_loop_unlock(m_loop);
        Stop();
        return false;
    }

    struct pw_properties* props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Production",
        PW_KEY_NODE_NAME, loopback ? "Camera-Screen System Audio" : "Camera-Screen Microphone",
        nullptr);

    if (loopback) {
        pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
    }
    if (!deviceId.empty()) {
        pw_properties_set(props, PW_KEY_TARGET_OBJECT, deviceId.c_str());
    }

    m_stream = pw_stream_new(m_core, loopback ? "Camera-Screen System" : "Camera-Screen Mic", props);
    if (!m_stream) {
        pw_thread_loop_unlock(m_loop);
        Stop();
        return false;
    }

    static const struct pw_stream_events kEvents = []() {
        struct pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = OnStreamProcess;
        return e;
    }();
    m_hook = new spa_hook{};
    pw_stream_add_listener(m_stream, m_hook, &kEvents, this);

    uint8_t podBuf[256];
    const struct spa_pod* params[1] = { BuildCanonicalAudioPod(podBuf, sizeof(podBuf)) };

    int res = pw_stream_connect(
        m_stream, PW_DIRECTION_INPUT, PW_ID_ANY,
        static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
        params, 1);

    if (res < 0) {
        pw_thread_loop_unlock(m_loop);
        Stop();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_nameMutex);
        m_activeDeviceName = deviceId.empty() ? (loopback ? "PipeWire System Monitor" : "PipeWire Default Mic") : deviceId;
    }

    m_running.store(true, std::memory_order_release);
    pw_thread_loop_start(m_loop);
    pw_thread_loop_unlock(m_loop);
    CSLOG_INFO("PipeWire %s audio stream started (48000 Hz stereo float32).", loopback ? "System" : "Mic");
    return true;
}

void PipeWireAudioStream::OnStreamProcess(void* userdata) {
    static_cast<PipeWireAudioStream*>(userdata)->HandlePipeWireProcess();
}

void PipeWireAudioStream::HandlePipeWireProcess() {
    if (!m_stream) return;
    struct pw_buffer* b = pw_stream_dequeue_buffer(m_stream);
    if (!b) return;

    struct spa_buffer* buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data && buf->datas[0].chunk) {
        const uint32_t byteSize = buf->datas[0].chunk->size;
        const uint32_t offset   = buf->datas[0].chunk->offset;
        const size_t floatCount = byteSize / sizeof(float);
        if (floatCount > 0) {
            const auto* src = reinterpret_cast<const float*>(
                static_cast<const uint8_t*>(buf->datas[0].data) + offset);
            m_ring.Push(src, floatCount);
        }
    }
    pw_stream_queue_buffer(m_stream, b);
}

void PipeWireAudioStream::PulseFallbackLoop(bool loopback, std::string deviceId) {
#ifdef CAMERASCREEN_HAS_PULSEAUDIO
    pa_sample_spec ss{};
    ss.format   = PA_SAMPLE_FLOAT32LE;
    ss.rate     = kCanonicalSampleRate;
    ss.channels = kCanonicalChannels;

    std::string dev = deviceId;
    if (loopback && dev.empty()) dev = "@DEFAULT_MONITOR@";

    int err = 0;
    pa_simple* pa = pa_simple_new(nullptr, "Camera-Screen", PA_STREAM_RECORD,
                                  dev.empty() ? nullptr : dev.c_str(),
                                  loopback ? "System Audio" : "Microphone",
                                  &ss, nullptr, nullptr, &err);
    if (!pa) {
        CSLOG_WARN("PulseAudio fallback failed: %s", pa_strerror(err));
        return;
    }

    float block[480 * 2]{};
    while (m_running.load(std::memory_order_acquire)) {
        if (pa_simple_read(pa, block, sizeof(block), &err) < 0) break;
        m_ring.Push(block, 480 * 2);
    }
    pa_simple_free(pa);
#else
    (void)loopback;
    (void)deviceId;
#endif
}

void PipeWireAudioStream::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_fallbackThread.joinable()) m_fallbackThread.join();

    if (m_loop) {
        pw_thread_loop_lock(m_loop);
        if (m_stream) {
            pw_stream_disconnect(m_stream);
            pw_stream_destroy(m_stream);
            m_stream = nullptr;
        }
        delete m_hook;
        m_hook = nullptr;
        if (m_core)    { pw_core_disconnect(m_core); m_core = nullptr; }
        if (m_context) { pw_context_destroy(m_context); m_context = nullptr; }
        pw_thread_loop_unlock(m_loop);
        pw_thread_loop_stop(m_loop);
        pw_thread_loop_destroy(m_loop);
        m_loop = nullptr;
    }
}

// ============================================================================
// PipeWireDiscordCapture (Isolated Discord Graph Node Capture)
// ============================================================================

PipeWireDiscordCapture::~PipeWireDiscordCapture() {
    Stop();
}

void PipeWireDiscordCapture::SetStatus(ProcessLoopbackState st, const std::string& txt) {
    m_state.store(st, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_statusMutex);
    m_statusText = txt;
}

std::string PipeWireDiscordCapture::StatusText() const {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    return m_statusText;
}

bool PipeWireDiscordCapture::Start(uint32_t targetPid, bool allowSystemFallback) {
    Stop();
    m_ring.Clear();
    m_requestedPid  = targetPid;
    m_allowFallback = allowSystemFallback;
    m_boundNodeId   = 0;

    m_loop = pw_thread_loop_new("camerascreen-pw-proc", nullptr);
    if (!m_loop) {
        SetStatus(ProcessLoopbackState::Error, "PipeWire недоступен");
        return false;
    }

    pw_thread_loop_lock(m_loop);
    m_context = pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0);
    m_core    = m_context ? pw_context_connect(m_context, nullptr, 0) : nullptr;
    if (!m_core) {
        pw_thread_loop_unlock(m_loop);
        Stop();
        SetStatus(ProcessLoopbackState::Error, "Нет подключения к PipeWire");
        return false;
    }

    m_registry = pw_core_get_registry(m_core, PW_VERSION_REGISTRY, 0);
    static const struct pw_registry_events kRegEv = []() {
        struct pw_registry_events e{};
        e.version       = PW_VERSION_REGISTRY_EVENTS;
        e.global        = OnRegistryGlobal;
        e.global_remove = OnRegistryGlobalRemove;
        return e;
    }();

    m_registryHook = new spa_hook{};
    pw_registry_add_listener(m_registry, m_registryHook, &kRegEv, this);

    if (m_requestedPid != 0) {
        SetStatus(ProcessLoopbackState::SearchingDiscord,
                  "Поиск аудиопотока процесса (PID " + std::to_string(m_requestedPid) + ")...");
    } else {
        SetStatus(ProcessLoopbackState::SearchingDiscord, "Поиск аудиопотока Discord в PipeWire...");
    }
    m_running.store(true, std::memory_order_release);
    pw_thread_loop_start(m_loop);
    pw_thread_loop_unlock(m_loop);
    return true;
}

void PipeWireDiscordCapture::OnRegistryGlobal(void* data, uint32_t id, uint32_t,
                                              const char* type, uint32_t, const struct spa_dict* props) {
    auto* self = static_cast<PipeWireDiscordCapture*>(data);
    if (!self || !props || !type || std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0) return;

    const char* mediaClass = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    if (!mediaClass || std::strcmp(mediaClass, "Stream/Output/Audio") != 0) return;

    const char* appName = spa_dict_lookup(props, PW_KEY_APP_NAME);
    const char* appBin  = spa_dict_lookup(props, PW_KEY_APP_PROCESS_BINARY);
    const char* nodeNm  = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char* mediaNm = spa_dict_lookup(props, PW_KEY_MEDIA_NAME);
    const char* pidStr  = spa_dict_lookup(props, PW_KEY_APP_PROCESS_ID);
    const uint32_t pid  = pidStr ? static_cast<uint32_t>(std::strtoul(pidStr, nullptr, 10)) : 0;

    bool matched = false;
    if (self->m_requestedPid != 0) {
        if (pid != 0 && pid == self->m_requestedPid) {
            matched = true;
        } else {
            std::string hint;
            {
                std::lock_guard<std::mutex> lk(self->m_statusMutex);
                hint = self->m_processHint;
            }
            if (!hint.empty()) {
                std::string hintLow = hint;
                for (char& c : hintLow) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                auto containsHint = [&](const char* s) {
                    if (!s || !*s) return false;
                    std::string low(s);
                    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    return low.find(hintLow) != std::string::npos || hintLow.find(low) != std::string::npos;
                };
                matched = containsHint(appBin) || containsHint(appName) || containsHint(nodeNm);
            }
        }
    } else {
        matched =
            (appName && MatchesDiscordToken(appName)) ||
            (appBin  && MatchesDiscordToken(appBin))  ||
            (nodeNm  && MatchesDiscordToken(nodeNm))  ||
            (mediaNm && MatchesDiscordToken(mediaNm));
    }

    if (!matched) return;

    // Prefer Discord's actual voice call playback node (WEBRTC VoiceEngine / Voice) over UI notification nodes
    auto isVoiceNode = [](const char* s) {
        if (!s) return false;
        std::string low(s);
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return low.find("webrtc") != std::string::npos || low.find("voice") != std::string::npos;
    };
    const bool candidateIsVoice = isVoiceNode(mediaNm) || isVoiceNode(nodeNm) || isVoiceNode(appName);
    if (self->m_boundNodeId == id && self->m_stream != nullptr) return;
    if (self->m_stream != nullptr && self->m_boundIsVoiceNode && !candidateIsVoice) return;

    const char* serialStr = spa_dict_lookup(props, PW_KEY_OBJECT_SERIAL);
    const std::string targetObj = serialStr ? serialStr : std::to_string(id);
    const std::string label     = appName ? appName : (appBin ? appBin : "Process");

    self->m_boundNodeId = id;
    self->m_boundIsVoiceNode = candidateIsVoice;
    self->ConnectStreamToNode(targetObj, label, pid);
}

void PipeWireDiscordCapture::OnRegistryGlobalRemove(void* data, uint32_t id) {
    auto* self = static_cast<PipeWireDiscordCapture*>(data);
    if (self && self->m_boundNodeId == id) {
        self->DisconnectStreamLocked();
        self->m_boundNodeId = 0;
        self->m_boundIsVoiceNode = false;
        self->m_activePid.store(0, std::memory_order_release);
        self->SetStatus(ProcessLoopbackState::SearchingDiscord, "Аудиопоток Discord завершён — ожидание...");
    }
}

void PipeWireDiscordCapture::ConnectStreamToNode(const std::string& targetSerialOrName,
                                                 const std::string& label, uint32_t pid) {
    DisconnectStreamLocked();

    struct pw_properties* props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Communication",
        PW_KEY_NODE_NAME, "Camera-Screen Discord Capture",
        PW_KEY_TARGET_OBJECT, targetSerialOrName.c_str(),
        PW_KEY_STREAM_CAPTURE_SINK, "true",
        nullptr);

    m_stream = pw_stream_new(m_core, "Camera-Screen Discord", props);
    if (!m_stream) return;

    static const struct pw_stream_events kEv = []() {
        struct pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = OnStreamProcess;
        return e;
    }();
    m_streamHook = new spa_hook{};
    pw_stream_add_listener(m_stream, m_streamHook, &kEv, this);

    uint8_t podBuf[256];
    const struct spa_pod* params[1] = { BuildCanonicalAudioPod(podBuf, sizeof(podBuf)) };

    int res = pw_stream_connect(
        m_stream, PW_DIRECTION_INPUT, PW_ID_ANY,
        static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
        params, 1);

    if (res >= 0) {
        m_activePid.store(pid, std::memory_order_release);
        std::string msg = "PipeWire: " + label;
        if (pid > 0) msg += " (PID " + std::to_string(pid) + ")";
        SetStatus(ProcessLoopbackState::ActiveProcessLoopback, msg);
        CSLOG_INFO("PipeWire isolated Discord capture attached: %s (target=%s)", label.c_str(), targetSerialOrName.c_str());
    }
}

void PipeWireDiscordCapture::DisconnectStreamLocked() {
    if (m_stream) {
        pw_stream_disconnect(m_stream);
        pw_stream_destroy(m_stream);
        m_stream = nullptr;
    }
    delete m_streamHook;
    m_streamHook = nullptr;
}

void PipeWireDiscordCapture::OnStreamProcess(void* userdata) {
    static_cast<PipeWireDiscordCapture*>(userdata)->HandleProcess();
}

void PipeWireDiscordCapture::HandleProcess() {
    if (!m_stream) return;
    struct pw_buffer* b = pw_stream_dequeue_buffer(m_stream);
    if (!b) return;
    struct spa_buffer* buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data && buf->datas[0].chunk) {
        const uint32_t sz  = buf->datas[0].chunk->size;
        const uint32_t off = buf->datas[0].chunk->offset;
        const size_t nFloats = sz / sizeof(float);
        if (nFloats > 0) {
            const auto* src = reinterpret_cast<const float*>(
                static_cast<const uint8_t*>(buf->datas[0].data) + off);
            m_ring.Push(src, nFloats);
        }
    }
    pw_stream_queue_buffer(m_stream, b);
}

void PipeWireDiscordCapture::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_loop) {
        pw_thread_loop_lock(m_loop);
        DisconnectStreamLocked();
        if (m_registryHook) { spa_hook_remove(m_registryHook); delete m_registryHook; m_registryHook = nullptr; }
        if (m_registry) { pw_proxy_destroy(reinterpret_cast<struct pw_proxy*>(m_registry)); m_registry = nullptr; }
        if (m_core)    { pw_core_disconnect(m_core); m_core = nullptr; }
        if (m_context) { pw_context_destroy(m_context); m_context = nullptr; }
        pw_thread_loop_unlock(m_loop);
        pw_thread_loop_stop(m_loop);
        pw_thread_loop_destroy(m_loop);
        m_loop = nullptr;
    }
    m_boundNodeId = 0;
    m_activePid.store(0, std::memory_order_release);
    SetStatus(ProcessLoopbackState::Idle, "Ожидание Discord в PipeWire...");
}

} // namespace camscreen
