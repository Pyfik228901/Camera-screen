#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace camscreen {

struct AudioMeterState {
    float rmsDb      = -96.0f;
    float peakDb     = -96.0f;
    float peakHoldDb = -96.0f;
    float rmsLinear  = 0.0f;
    bool  gateOpen   = false;
    bool  clipping   = false;
};

// Real-time studio DSP channel strip: smoothed Gain, hysteresis Noise Gate,
// soft-knee peak limiter, VU metering, and lock-free rolling waveform history.
class AudioChannelProcessor {
public:
    static constexpr size_t kWaveformBins = 240;

    explicit AudioChannelProcessor(uint32_t sampleRate = 48000);

    void SetGainDb(float gainDb);
    void SetNoiseGate(bool enabled, float thresholdDb);
    void SetVolumeAndMute(float volume, bool muted);

    // Processes interleaved stereo float32 samples in-place (frameCount = stereo sample pairs).
    void ProcessStereoInPlace(float* interleavedStereo, size_t frameCount, bool applyDsp);

    // Updates meter/waveform without modifying samples (e.g. for silent ticks).
    void PushSilence(size_t frameCount);

    AudioMeterState GetMeter() const;
    void CopyWaveformHistory(std::array<float, kWaveformBins>& outPeaks) const;

private:
    static float DbToLinear(float db);
    static float LinearToDb(float lin);

    uint32_t m_sampleRate = 48000;

    std::atomic<float> m_targetGainDb{0.0f};
    std::atomic<bool>  m_gateEnabled{false};
    std::atomic<float> m_gateThresholdDb{-42.0f};
    std::atomic<float> m_volume{1.0f};
    std::atomic<bool>  m_muted{false};

    // DSP internal state (accessed only on audio processing thread)
    float m_smoothedGain = 1.0f;
    float m_gateEnv = 0.0f;
    float m_gateGain = 1.0f;
    int   m_gateHoldSamples = 0;
    bool  m_gateIsOpen = false;
    float m_peakHoldLinear = 0.0f;

    // Published meter values
    std::atomic<float> m_pubRmsDb{-96.0f};
    std::atomic<float> m_pubPeakDb{-96.0f};
    std::atomic<float> m_pubPeakHoldDb{-96.0f};
    std::atomic<float> m_pubRmsLin{0.0f};
    std::atomic<bool>  m_pubGateOpen{false};
    std::atomic<bool>  m_pubClipping{false};

    // Rolling waveform peak bins (updated ~50-100 times/sec)
    std::array<std::atomic<float>, kWaveformBins> m_waveBins{};
    std::atomic<uint32_t> m_waveWriteIdx{0};
    float m_binAccumPeak = 0.0f;
    size_t m_binAccumSamples = 0;
};

} // namespace camscreen
