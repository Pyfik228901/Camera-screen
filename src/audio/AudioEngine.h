#pragma once

#include "audio/AudioProcessor.h"
#include "audio/LockFreeRingBuffer.h"
#include "core/Clock.h"
#include "core/Config.h"
#include "platform/IAudioCapture.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace camscreen {

struct AudioBlock {
    static constexpr uint32_t kBlockFrames = 480; // 10 ms at 48000 Hz
    static constexpr uint32_t kBlockFloats = kBlockFrames * 2;

    int64_t timestampHns = 0;
    float   samples[kBlockFloats]{};
};

struct AudioRoutingConfig {
    bool enableMic     = true;
    bool enableSystem  = true;
    bool enableDiscord = false;
    bool multitrack    = false; // true: Track0 = Discord/System, Track1 = Mic
};

// Cross-platform studio audio engine operating purely through IAudioStreamCapture and
// IProcessAudioCapture (WASAPI on Windows, PipeWire/PulseAudio on Linux).
class AudioEngine {
public:
    static constexpr uint32_t kSampleRate = 48000;
    static constexpr uint32_t kChannels   = 2;

    AudioEngine() = default;
    ~AudioEngine();

    bool Initialize(const AppConfig& config);
    void Shutdown();

    void RefreshDevices();
    void ApplyConfig(const AppConfig& config);

    void StartDiscordMonitor(bool allowFallback);
    void StartProcessMonitor(uint32_t targetPid, const std::string& processName, bool allowFallback);
    void StopDiscordMonitor();

    void BeginRecording(const MasterClock* clock, const AudioRoutingConfig& routing);
    void EndRecording();

    bool PopTrack0Block(AudioBlock& outBlock) { return m_track0Out.Pop(&outBlock, 1) == 1; }
    bool PopTrack1Block(AudioBlock& outBlock) { return m_track1Out.Pop(&outBlock, 1) == 1; }

    AudioMeterState GetMicMeter()     const { return m_micProc.GetMeter(); }
    AudioMeterState GetSystemMeter()  const { return m_sysProc.GetMeter(); }
    AudioMeterState GetDiscordMeter() const { return m_discordProc.GetMeter(); }

    void CopyMicWaveform(std::array<float, AudioChannelProcessor::kWaveformBins>& out) const {
        m_micProc.CopyWaveformHistory(out);
    }
    void CopyDiscordWaveform(std::array<float, AudioChannelProcessor::kWaveformBins>& out) const {
        m_discordProc.CopyWaveformHistory(out);
    }

    ProcessLoopbackState DiscordState() const {
        return m_discordCap ? m_discordCap->State() : ProcessLoopbackState::Idle;
    }
    std::string DiscordStatusText() const {
        return m_discordCap ? m_discordCap->StatusText() : "Ожидание Discord...";
    }
    uint32_t DiscordPid() const {
        return m_discordCap ? m_discordCap->TargetPid() : 0;
    }

    float CurrentReactiveAudioLevel() const;

    std::vector<AudioDeviceInfo> GetMicDevices() const;
    std::vector<AudioDeviceInfo> GetRenderDevices() const;

private:
    void MixerLoop();

    std::unique_ptr<IAudioStreamCapture>  m_micCap;
    std::unique_ptr<IAudioStreamCapture>  m_sysCap;
    std::unique_ptr<IProcessAudioCapture> m_discordCap;

    AudioChannelProcessor m_micProc{kSampleRate};
    AudioChannelProcessor m_sysProc{kSampleRate};
    AudioChannelProcessor m_discordProc{kSampleRate};

    std::string m_curMicId;
    std::string m_curRenderId;
    bool m_discordRunning = false;
    bool m_discordFallback = true;
    uint32_t m_curProcessPid = 0;
    std::string m_curProcessHint;

    mutable std::mutex m_devMutex;
    std::vector<AudioDeviceInfo> m_micDevices;
    std::vector<AudioDeviceInfo> m_renderDevices;

    std::atomic<bool> m_recording{false};
    const MasterClock* m_clock = nullptr;
    AudioRoutingConfig m_routing{};
    std::mutex m_routeMutex;

    LockFreeRingBuffer<AudioBlock> m_track0Out{512};
    LockFreeRingBuffer<AudioBlock> m_track1Out{512};

    std::thread m_mixerThread;
    std::atomic<bool> m_running{false};
};

} // namespace camscreen
