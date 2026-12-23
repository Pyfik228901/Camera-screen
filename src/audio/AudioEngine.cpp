#include "audio/AudioEngine.h"
#include "core/Logger.h"
#include "platform/PlatformFactory.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace camscreen {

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
    m_curProcessPid = 0;
    m_curProcessHint.clear();

    if (m_micCap) m_micCap->Start(false, m_curMicId);
    if (m_sysCap) m_sysCap->Start(true, m_curRenderId);

    ApplyConfig(config);

    m_running.store(true, std::memory_order_release);
    m_mixerThread = std::thread(&AudioEngine::MixerLoop, this);
    CSLOG_INFO("AudioEngine initialized (48000 Hz stereo float32).");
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
    m_curProcessPid = 0;
    m_curProcessHint.clear();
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

float AudioEngine::CurrentReactiveAudioLevel() const {
    const auto mic = m_micProc.GetMeter();
    const auto sys = m_sysProc.GetMeter();
    const auto dsc = m_discordProc.GetMeter();
    auto dbToNorm = [](float db) {
        return std::clamp((db + 55.0f) / 50.0f, 0.0f, 1.0f);
    };
    return std::max({ dbToNorm(mic.rmsDb), dbToNorm(sys.rmsDb), dbToNorm(dsc.rmsDb) });
}

void AudioEngine::ApplyConfig(const AppConfig& config) {
    m_micProc.SetGainDb(config.micGainDb);
    m_micProc.SetNoiseSuppression(config.noiseSuppressionEnabled,
                                  config.noiseSuppressionStrength,
                                  config.whisperSuppressionEnabled);
    m_micProc.SetNoiseGate(config.noiseGateEnabled, config.noiseGateThresholdDb);
    m_micProc.SetVolumeAndMute(config.micVolume, config.micMuted);

    m_sysProc.SetVolumeAndMute(config.systemVolume, config.systemMuted);

    m_discordProc.SetGainDb(config.discordGainDb);
    m_discordProc.SetAutoBoost(config.discordAutoBoost, -14.5f, 14.0f);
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

    const bool wantWindowProcess =
        (config.activeMode == AppMode::Screen) &&
        (config.captureSource == CaptureSourceType::Window) &&
        config.recordWindowAudioOnly &&
        (config.activeWindowPid != 0);

    const bool wantDiscord =
        (config.activeMode == AppMode::DiscordCall) ||
        (config.activeMode == AppMode::Screen && config.recordDiscordAudio && !wantWindowProcess);

    if (wantWindowProcess) {
        if (!m_discordRunning || m_curProcessPid != config.activeWindowPid ||
            m_curProcessHint != config.activeWindowProcessName ||
            m_discordFallback != config.discordAllowFallback) {
            StartProcessMonitor(config.activeWindowPid, config.activeWindowProcessName, config.discordAllowFallback);
        }
    } else if (wantDiscord) {
        if (!m_discordRunning || m_curProcessPid != 0 || m_discordFallback != config.discordAllowFallback) {
            StartDiscordMonitor(config.discordAllowFallback);
        }
    } else if (m_discordRunning && !m_recording.load(std::memory_order_acquire)) {
        StopDiscordMonitor();
    }
}

void AudioEngine::StartDiscordMonitor(bool allowFallback) {
    StartProcessMonitor(0, "", allowFallback);
}

void AudioEngine::StartProcessMonitor(uint32_t targetPid, const std::string& processName, bool allowFallback) {
    m_discordFallback = allowFallback;
    m_curProcessPid = targetPid;
    m_curProcessHint = processName;
    if (m_discordCap) {
        m_discordCap->SetTargetProcessHint(processName);
        m_discordCap->Start(targetPid, allowFallback);
        m_discordRunning = true;
    }
}

void AudioEngine::StopDiscordMonitor() {
    if (m_discordCap) {
        m_discordCap->Stop();
    }
    m_discordRunning = false;
    m_curProcessPid = 0;
    m_curProcessHint.clear();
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
    constexpr uint32_t kFadeFrames  = 240; // 5 ms anti-click ramp

    float micBuf[kBlockFloats]{};
    float sysBuf[kBlockFloats]{};
    float discBuf[kBlockFloats]{};

    int64_t nextAudioPtsHns = 0;
    int64_t recordedFrames = 0;
    bool wasRecording = false;
    bool wasActiveAudio = false;
    float fadeGain = 0.0f;
    auto nextTick = std::chrono::steady_clock::now();

    auto applyAntiClickFade = [](float* interleaved, uint32_t frames, float& gain, float targetGain) {
        if (std::fabs(gain - targetGain) < 1e-4f) {
            if (targetGain < 1e-4f) {
                std::memset(interleaved, 0, static_cast<size_t>(frames) * 2 * sizeof(float));
            }
            gain = targetGain;
            return;
        }
        const float step = (targetGain - gain) / static_cast<float>(kFadeFrames);
        for (uint32_t f = 0; f < frames; ++f) {
            if ((step > 0.0f && gain < targetGain) || (step < 0.0f && gain > targetGain)) {
                gain = std::clamp(gain + step, 0.0f, 1.0f);
            } else {
                gain = targetGain;
            }
            interleaved[f * 2 + 0] *= gain;
            interleaved[f * 2 + 1] *= gain;
        }
    };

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
            // Short fade-out at underrun boundary to prevent pops on mic unplug
            if (micRead >= 16) {
                for (size_t i = 0; i < 16; ++i) {
                    const float g = 1.0f - static_cast<float>(i) / 16.0f;
                    micBuf[micRead - 16 + i] *= g;
                }
            }
            std::memset(micBuf + micRead, 0, (kBlockFloats - micRead) * sizeof(float));
        }

        size_t sysRead = m_sysCap ? m_sysCap->PopSamples(sysBuf, kBlockFloats) : 0;
        if (sysRead < kBlockFloats) {
            std::memset(sysBuf + sysRead, 0, (kBlockFloats - sysRead) * sizeof(float));
        }

        size_t discRead = (m_discordRunning && m_discordCap)
            ? m_discordCap->PopSamples(discBuf, kBlockFloats) : 0;
        if (discRead < kBlockFloats) {
            if (discRead >= 16) {
                for (size_t i = 0; i < 16; ++i) {
                    const float g = 1.0f - static_cast<float>(i) / 16.0f;
                    discBuf[discRead - 16 + i] *= g;
                }
            }
            std::memset(discBuf + discRead, 0, (kBlockFloats - discRead) * sizeof(float));
        }

        if (micRead > 0) m_micProc.ProcessStereoInPlace(micBuf, kBlockFrames, true);
        else             m_micProc.PushSilence(kBlockFrames);

        if (sysRead > 0) m_sysProc.ProcessStereoInPlace(sysBuf, kBlockFrames, false);
        else             m_sysProc.PushSilence(kBlockFrames);

        if (discRead > 0) m_discordProc.ProcessStereoInPlace(discBuf, kBlockFrames, true);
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
                recordedFrames = 0;
                fadeGain = 0.0f;
                wasRecording = true;
                wasActiveAudio = false;
            }

            const bool activeNow = (clk && clk->IsRunning() && !clk->IsPaused());
            if (activeNow) {
                const int64_t clockHns = clk->CurrentRecordingHns();
                // Keep exact sample-accurate monotonic PTS; only resync on large pause/resume jump (>250ms)
                if (!wasActiveAudio) {
                    fadeGain = 0.0f;
                    const int64_t exactPts = (recordedFrames * 10000000LL) / kSampleRate;
                    if (clockHns > exactPts + 2500000LL) {
                        nextAudioPtsHns = clockHns;
                        recordedFrames = (nextAudioPtsHns * kSampleRate) / 10000000LL;
                    } else {
                        nextAudioPtsHns = exactPts;
                    }
                    wasActiveAudio = true;
                } else {
                    const int64_t exactPts = (recordedFrames * 10000000LL) / kSampleRate;
                    if (std::llabs(clockHns - exactPts) > 2500000LL) {
                        nextAudioPtsHns = clockHns;
                        recordedFrames = (nextAudioPtsHns * kSampleRate) / 10000000LL;
                    } else {
                        nextAudioPtsHns = exactPts;
                    }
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
                    float g0 = fadeGain;
                    applyAntiClickFade(b0.samples, kBlockFrames, g0, 1.0f);
                    m_track0Out.Push(&b0, 1);

                    AudioBlock b1{};
                    b1.timestampHns = nextAudioPtsHns;
                    if (route.enableMic) {
                        std::memcpy(b1.samples, micBuf, sizeof(b1.samples));
                    }
                    applyAntiClickFade(b1.samples, kBlockFrames, fadeGain, 1.0f);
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
                    applyAntiClickFade(b0.samples, kBlockFrames, fadeGain, 1.0f);
                    m_track0Out.Push(&b0, 1);
                }
                recordedFrames += kBlockFrames;
                nextAudioPtsHns = (recordedFrames * 10000000LL) / kSampleRate;
            } else if (wasActiveAudio) {
                // Smooth 5 ms fade-out block on Pause transition so no click occurs in the stream
                AudioBlock tail0{};
                tail0.timestampHns = nextAudioPtsHns;
                for (uint32_t i = 0; i < kBlockFloats; ++i) {
                    float v = 0.0f;
                    if (route.enableMic && !route.multitrack) v += micBuf[i];
                    if (route.enableSystem)  v += sysBuf[i];
                    if (route.enableDiscord) v += discBuf[i];
                    tail0.samples[i] = std::clamp(v, -1.0f, 1.0f);
                }
                float g0 = fadeGain;
                applyAntiClickFade(tail0.samples, kBlockFrames, g0, 0.0f);
                m_track0Out.Push(&tail0, 1);

                if (route.multitrack) {
                    AudioBlock tail1{};
                    tail1.timestampHns = nextAudioPtsHns;
                    if (route.enableMic) std::memcpy(tail1.samples, micBuf, sizeof(tail1.samples));
                    applyAntiClickFade(tail1.samples, kBlockFrames, fadeGain, 0.0f);
                    m_track1Out.Push(&tail1, 1);
                } else {
                    fadeGain = 0.0f;
                }
                recordedFrames += kBlockFrames;
                nextAudioPtsHns = (recordedFrames * 10000000LL) / kSampleRate;
                wasActiveAudio = false;
            }
        } else {
            wasRecording = false;
            wasActiveAudio = false;
            fadeGain = 0.0f;
        }

        auto now = std::chrono::steady_clock::now();
        if (nextTick > now) {
            std::this_thread::sleep_until(nextTick);
        } else if (now - nextTick > std::chrono::milliseconds(80)) {
            // Only reset schedule after a severe stall (>80 ms); otherwise catch up smoothly
            // so MixerLoop stays locked to exact 100 blocks/sec (48,000 samples/sec).
            nextTick = now;
        }
    }
}

} // namespace camscreen
