#include "audio/AudioEngine.h"
#include "core/Logger.h"
#include "platform/PlatformFactory.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace verdant {

AudioEngine::~AudioEngine() {
    Shutdown();
}

bool AudioEngine::Initialize(const AppConfig& config) {
    Shutdown();

    m_micCap     = CreateMicCapture();
    m_sysCap     = CreateSystemLoopbackCapture();
    m_discordCap = CreateDiscordAudioCapture();

    RefreshDevices();

    m_curMicId = config.micDeviceId;
    m_curRenderId = config.renderDeviceId;
    m_discordFallback = config.discordAllowFallback;

    if (m_micCap) m_micCap->Start(false, m_curMicId);
    if (m_sysCap) m_sysCap->Start(true, m_curRenderId);

    ApplyConfig(config);

    m_running.store(true, std::memory_order_release);
    m_mixerThread = std::thread(&AudioEngine::MixerLoop, this);
    VLOG_INFO("AudioEngine initialized (48000 Hz stereo float32).");
    return true;
}

void AudioEngine::Shutdown() {
    EndRecording();
    m_running.store(false, std::memory_order_release);
    if (m_mixerThread.joinable()) {
        m_mixerThread.join();
    }
    if (m_discordCap) {
        m_discordCap->Stop();
    }
    m_discordRunning = false;
    if (m_sysCap) m_sysCap->Stop();
    if (m_micCap) m_micCap->Stop();
}

void AudioEngine::RefreshDevices() {
    std::vector<AudioDeviceInfo> mics;
    std::vector<AudioDeviceInfo> renders;
    if (m_micCap) mics = m_micCap->EnumerateDevices(true);
    if (m_sysCap) renders = m_sysCap->EnumerateDevices(false);

    std::lock_guard<std::mutex> lock(m_devMutex);
    m_micDevices = std::move(mics);
    m_renderDevices = std::move(renders);
}

std::vector<AudioDeviceInfo> AudioEngine::GetMicDevices() const {
    std::lock_guard<std::mutex> lock(m_devMutex);
    return m_micDevices;
}

std::vector<AudioDeviceInfo> AudioEngine::GetRenderDevices() const {
    std::lock_guard<std::mutex> lock(m_devMutex);
    return m_renderDevices;
}

void AudioEngine::ApplyConfig(const AppConfig& config) {
    m_micProc.SetGainDb(config.micGainDb);
    m_micProc.SetNoiseGate(config.noiseGateEnabled, config.noiseGateThresholdDb);
    m_micProc.SetVolumeAndMute(config.micVolume, config.micMuted);

    m_sysProc.SetVolumeAndMute(config.systemVolume, config.systemMuted);
    m_discordProc.SetVolumeAndMute(config.discordVolume, config.discordMuted);

    if (m_running.load(std::memory_order_acquire)) {
        if (config.micDeviceId != m_curMicId && m_micCap) {
            m_curMicId = config.micDeviceId;
            m_micCap->Start(false, m_curMicId);
        }
        if (config.renderDeviceId != m_curRenderId && m_sysCap) {
            m_curRenderId = config.renderDeviceId;
            m_sysCap->Start(true, m_curRenderId);
        }
    }

    const bool needDiscord = (config.activeMode == AppMode::DiscordCall) ||
                             (config.activeMode == AppMode::Screen && config.recordDiscordAudio);
    if (needDiscord && (!m_discordRunning || m_discordFallback != config.discordAllowFallback)) {
        StartDiscordMonitor(config.discordAllowFallback);
    } else if (!needDiscord && m_discordRunning && !m_recording.load(std::memory_order_acquire)) {
        StopDiscordMonitor();
    }
}

void AudioEngine::StartDiscordMonitor(bool allowFallback) {
    m_discordFallback = allowFallback;
    if (m_discordCap) {
        m_discordCap->Start(0, allowFallback);
        m_discordRunning = true;
    }
}

void AudioEngine::StopDiscordMonitor() {
    if (m_discordCap) {
        m_discordCap->Stop();
    }
    m_discordRunning = false;
}

void AudioEngine::BeginRecording(const MasterClock* clock, const AudioRoutingConfig& routing) {
    {
        std::lock_guard<std::mutex> lock(m_routeMutex);
        m_clock = clock;
        m_routing = routing;
    }
    m_track0Out.Clear();
    m_track1Out.Clear();
    if (m_micCap)     m_micCap->ClearBuffer();
    if (m_sysCap)     m_sysCap->ClearBuffer();
    if (m_discordCap) m_discordCap->ClearBuffer();
    m_recording.store(true, std::memory_order_release);
}

void AudioEngine::EndRecording() {
    m_recording.store(false, std::memory_order_release);
}

void AudioEngine::MixerLoop() {
    constexpr uint32_t kBlockFrames = AudioBlock::kBlockFrames;
    constexpr uint32_t kBlockFloats = AudioBlock::kBlockFloats;

    float micBuf[kBlockFloats]{};
    float sysBuf[kBlockFloats]{};
    float discBuf[kBlockFloats]{};

    int64_t nextAudioPtsHns = 0;
    bool wasRecording = false;
    auto nextTick = std::chrono::steady_clock::now();

    while (m_running.load(std::memory_order_acquire)) {
        nextTick += std::chrono::milliseconds(10);

        auto trimLatency = [](auto* cap) {
            if (!cap) return;
            constexpr size_t kMaxLagFloats = 4800 * 2;
            float discard[kBlockFloats];
            while (cap->AvailableSamples() > kMaxLagFloats) {
                if (cap->PopSamples(discard, kBlockFloats) == 0) break;
            }
        };
        trimLatency(m_micCap.get());
        trimLatency(m_sysCap.get());
        if (m_discordRunning) trimLatency(m_discordCap.get());

        size_t micRead = m_micCap ? m_micCap->PopSamples(micBuf, kBlockFloats) : 0;
        if (micRead < kBlockFloats) {
            std::memset(micBuf + micRead, 0, (kBlockFloats - micRead) * sizeof(float));
        }

        size_t sysRead = m_sysCap ? m_sysCap->PopSamples(sysBuf, kBlockFloats) : 0;
        if (sysRead < kBlockFloats) {
            std::memset(sysBuf + sysRead, 0, (kBlockFloats - sysRead) * sizeof(float));
        }

        size_t discRead = (m_discordRunning && m_discordCap)
            ? m_discordCap->PopSamples(discBuf, kBlockFloats) : 0;
        if (discRead < kBlockFloats) {
            std::memset(discBuf + discRead, 0, (kBlockFloats - discRead) * sizeof(float));
        }

        if (micRead > 0) m_micProc.ProcessStereoInPlace(micBuf, kBlockFrames, true);
        else             m_micProc.PushSilence(kBlockFrames);

        if (sysRead > 0) m_sysProc.ProcessStereoInPlace(sysBuf, kBlockFrames, false);
        else             m_sysProc.PushSilence(kBlockFrames);

        if (discRead > 0) m_discordProc.ProcessStereoInPlace(discBuf, kBlockFrames, false);
        else              m_discordProc.PushSilence(kBlockFrames);

        const bool isRec = m_recording.load(std::memory_order_acquire);
        if (isRec) {
            const MasterClock* clk = nullptr;
            AudioRoutingConfig route{};
            {
                std::lock_guard<std::mutex> lock(m_routeMutex);
                clk = m_clock;
                route = m_routing;
            }
            if (!wasRecording) {
                nextAudioPtsHns = 0;
                wasRecording = true;
            }

            if (clk && clk->IsRunning() && !clk->IsPaused()) {
                const int64_t clockHns = clk->CurrentRecordingHns();
                if (std::llabs(clockHns - nextAudioPtsHns) > 800000LL) {
                    nextAudioPtsHns = clockHns;
                }

                AudioBlock b0{};
                b0.timestampHns = nextAudioPtsHns;

                if (route.multitrack) {
                    for (uint32_t i = 0; i < kBlockFloats; ++i) {
                        float v = 0.0f;
                        if (route.enableDiscord) v += discBuf[i];
                        if (route.enableSystem)  v += sysBuf[i];
                        b0.samples[i] = std::clamp(v, -1.0f, 1.0f);
                    }
                    m_track0Out.Push(&b0, 1);

                    AudioBlock b1{};
                    b1.timestampHns = nextAudioPtsHns;
                    if (route.enableMic) {
                        std::memcpy(b1.samples, micBuf, sizeof(b1.samples));
                    }
                    m_track1Out.Push(&b1, 1);
                } else {
                    for (uint32_t i = 0; i < kBlockFloats; ++i) {
                        float v = 0.0f;
                        if (route.enableMic)     v += micBuf[i];
                        if (route.enableSystem)  v += sysBuf[i];
                        if (route.enableDiscord) v += discBuf[i];
                        if (std::fabs(v) > 0.95f) v = std::tanh(v);
                        b0.samples[i] = v;
                    }
                    m_track0Out.Push(&b0, 1);
                }
                nextAudioPtsHns += 100000LL;
            }
        } else {
            wasRecording = false;
        }

        auto now = std::chrono::steady_clock::now();
        if (nextTick > now) {
            std::this_thread::sleep_until(nextTick);
        } else {
            nextTick = now;
        }
    }
}

} // namespace verdant
