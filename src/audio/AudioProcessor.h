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
    float activeBoostDb = 0.0f;
};

// Real-time studio DSP channel strip:
// - Smoothed Gain (-24..+24 dB)
// - Optional Real-Time Spectral Noise Suppressor (256-pt STFT WOLA Wiener + 95 Hz HPF)
// - Optional Whisper & Breath Suppressor (voiced-band vs hiss-band classifier + smooth expander)
// - Optional Voice Auto-Boost / AGC (lifts quiet Discord speakers cleanly without pumping noise)
// - Hysteresis Noise Gate & Soft-Knee Peak Limiter
class AudioChannelProcessor {
public:
    static constexpr size_t kWaveformBins = 240;
    static constexpr size_t kFftSize      = 256;
    static constexpr size_t kHopSize      = 128; // 2.67 ms at 48 kHz
    static constexpr size_t kNumBins      = kFftSize / 2 + 1;

    explicit AudioChannelProcessor(uint32_t sampleRate = 48000);

    void SetGainDb(float gainDb);
    void SetNoiseSuppression(bool enabled, float strength, bool suppressWhisper);
    void SetNoiseGate(bool enabled, float thresholdDb);
    void SetAutoBoost(bool enabled, float targetDb = -15.0f, float maxBoostDb = 14.0f);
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
    static void  FftRadix2(float* re, float* im, size_t n, bool inverse);

    void InitDspTables();
    void ProcessSpectralFrame(float strength, bool suppressWhisper);

    uint32_t m_sampleRate = 48000;

    std::atomic<float> m_targetGainDb{0.0f};
    std::atomic<bool>  m_nsEnabled{false};
    std::atomic<float> m_nsStrength{0.75f};
    std::atomic<bool>  m_whisperSuppress{false};
    std::atomic<bool>  m_gateEnabled{false};
    std::atomic<float> m_gateThresholdDb{-42.0f};
    std::atomic<bool>  m_autoBoostEnabled{false};
    std::atomic<float> m_autoBoostTargetDb{-15.0f};
    std::atomic<float> m_autoBoostMaxDb{14.0f};
    std::atomic<float> m_volume{1.0f};
    std::atomic<bool>  m_muted{false};

    // DSP internal state (accessed only on audio processing thread)
    float m_smoothedGain = 1.0f;
    float m_nsWetMix     = 0.0f;

    // 2nd-order Butterworth 95 Hz High-Pass Filter (L & R)
    float m_hpB0 = 1.0f, m_hpB1 = 0.0f, m_hpB2 = 0.0f, m_hpA1 = 0.0f, m_hpA2 = 0.0f;
    float m_hpX1[2]{}, m_hpX2[2]{}, m_hpY1[2]{}, m_hpY2[2]{};

    // WOLA STFT Spectral Noise & Whisper Suppressor state
    std::array<float, kFftSize> m_window{};
    std::array<float, kFftSize> m_inRingL{};
    std::array<float, kFftSize> m_inRingR{};
    std::array<float, kFftSize> m_outAccumL{};
    std::array<float, kFftSize> m_outAccumR{};
    std::array<float, kHopSize> m_outReadyL{};
    std::array<float, kHopSize> m_outReadyR{};
    size_t m_hopCursor = 0;

    std::array<float, kNumBins> m_noisePsd{};
    std::array<float, kNumBins> m_prevGain{};
    std::array<float, kNumBins> m_prevPostSnr{};
    bool  m_noiseInitialized = false;
    float m_whisperGain = 1.0f;
    int   m_whisperHoldHops = 0;

    // Auto-Boost / Voice Leveler (AGC) state
    float m_agcRmsSq = 0.0f;
    float m_agcGain  = 1.0f;

    // Noise Gate state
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
    std::atomic<float> m_pubBoostDb{0.0f};

    // Rolling waveform peak bins (~60 bins/sec)
    std::array<std::atomic<float>, kWaveformBins> m_waveBins{};
    std::atomic<uint32_t> m_waveWriteIdx{0};
    float  m_binAccumPeak = 0.0f;
    size_t m_binAccumSamples = 0;
};

} // namespace camscreen
