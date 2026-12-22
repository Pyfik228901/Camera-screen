#include "audio/AudioProcessor.h"

#include <algorithm>
#include <cmath>

namespace camscreen {

AudioChannelProcessor::AudioChannelProcessor(uint32_t sampleRate)
    : m_sampleRate(sampleRate > 0 ? sampleRate : 48000) {
    for (auto& b : m_waveBins) {
        b.store(0.0f, std::memory_order_relaxed);
    }
}

float AudioChannelProcessor::DbToLinear(float db) {
    return std::pow(10.0f, db / 20.0f);
}

float AudioChannelProcessor::LinearToDb(float lin) {
    if (lin <= 1e-5f) return -96.0f;
    return std::clamp(20.0f * std::log10(lin), -96.0f, 6.0f);
}

void AudioChannelProcessor::SetGainDb(float gainDb) {
    m_targetGainDb.store(std::clamp(gainDb, -24.0f, 24.0f), std::memory_order_relaxed);
}

void AudioChannelProcessor::SetNoiseGate(bool enabled, float thresholdDb) {
    m_gateEnabled.store(enabled, std::memory_order_relaxed);
    m_gateThresholdDb.store(std::clamp(thresholdDb, -60.0f, -10.0f), std::memory_order_relaxed);
}

void AudioChannelProcessor::SetVolumeAndMute(float volume, bool muted) {
    m_volume.store(std::clamp(volume, 0.0f, 2.0f), std::memory_order_relaxed);
    m_muted.store(muted, std::memory_order_relaxed);
}

void AudioChannelProcessor::ProcessStereoInPlace(float* interleavedStereo, size_t frameCount, bool applyDsp) {
    if (!interleavedStereo || frameCount == 0) return;

    const float targetGain = applyDsp ? DbToLinear(m_targetGainDb.load(std::memory_order_relaxed)) : 1.0f;
    const bool  gateOn     = applyDsp && m_gateEnabled.load(std::memory_order_relaxed);
    const float openThresh = DbToLinear(m_gateThresholdDb.load(std::memory_order_relaxed));
    const float closeThresh = DbToLinear(m_gateThresholdDb.load(std::memory_order_relaxed) - 3.5f); // Hysteresis
    const float faderVol   = m_muted.load(std::memory_order_relaxed) ? 0.0f : m_volume.load(std::memory_order_relaxed);

    const float gainAlpha    = 1.0f - std::exp(-1.0f / (0.005f * static_cast<float>(m_sampleRate)));
    const float attackAlpha  = 1.0f - std::exp(-1.0f / (0.004f * static_cast<float>(m_sampleRate)));
    const float releaseAlpha = 1.0f - std::exp(-1.0f / (0.140f * static_cast<float>(m_sampleRate)));
    const int   holdTotal    = static_cast<int>(0.090f * static_cast<float>(m_sampleRate));

    double sumSq = 0.0;
    float blockPeak = 0.0f;
    bool clipped = false;
    const size_t samplesPerWaveBin = std::max<size_t>(1, m_sampleRate / 60); // ~60 bins/sec

    for (size_t i = 0; i < frameCount; ++i) {
        m_smoothedGain += (targetGain - m_smoothedGain) * gainAlpha;

        float l = interleavedStereo[i * 2 + 0] * m_smoothedGain;
        float r = interleavedStereo[i * 2 + 1] * m_smoothedGain;

        const float absSample = std::max(std::fabs(l), std::fabs(r));

        if (gateOn) {
            // Fast envelope detector
            const float envAlpha = (absSample > m_gateEnv) ? attackAlpha : releaseAlpha;
            m_gateEnv += (absSample - m_gateEnv) * envAlpha;

            if (m_gateEnv >= openThresh) {
                m_gateIsOpen = true;
                m_gateHoldSamples = holdTotal;
            } else if (m_gateEnv < closeThresh) {
                if (m_gateHoldSamples > 0) {
                    --m_gateHoldSamples;
                } else {
                    m_gateIsOpen = false;
                }
            }

            const float desiredGate = m_gateIsOpen ? 1.0f : 0.0f;
            const float gAlpha = (desiredGate > m_gateGain) ? attackAlpha : releaseAlpha;
            m_gateGain += (desiredGate - m_gateGain) * gAlpha;

            l *= m_gateGain;
            r *= m_gateGain;
        } else {
            m_gateIsOpen = true;
            m_gateGain = 1.0f;
        }

        // Apply mixer fader / mute
        l *= faderVol;
        r *= faderVol;

        // Soft-knee limiter above 0.90 to protect against harsh clipping
        auto softLimit = [&clipped](float x) -> float {
            const float ax = std::fabs(x);
            if (ax > 0.98f) clipped = true;
            if (ax <= 0.90f) return x;
            const float sign = (x >= 0.0f) ? 1.0f : -1.0f;
            return sign * (0.90f + 0.095f * std::tanh((ax - 0.90f) / 0.095f));
        };
        l = softLimit(l);
        r = softLimit(r);

        interleavedStereo[i * 2 + 0] = l;
        interleavedStereo[i * 2 + 1] = r;

        const float postAbs = std::max(std::fabs(l), std::fabs(r));
        sumSq += static_cast<double>(l) * l + static_cast<double>(r) * r;
        if (postAbs > blockPeak) blockPeak = postAbs;
        if (postAbs > m_binAccumPeak) m_binAccumPeak = postAbs;

        if (++m_binAccumSamples >= samplesPerWaveBin) {
            uint32_t idx = m_waveWriteIdx.load(std::memory_order_relaxed);
            m_waveBins[idx % kWaveformBins].store(m_binAccumPeak, std::memory_order_relaxed);
            m_waveWriteIdx.store(idx + 1, std::memory_order_release);
            m_binAccumPeak = 0.0f;
            m_binAccumSamples = 0;
        }
    }

    const float rms = static_cast<float>(std::sqrt(sumSq / (2.0 * static_cast<double>(frameCount))));
    const float decay = std::pow(0.18f, static_cast<float>(frameCount) / static_cast<float>(m_sampleRate));
    m_peakHoldLinear = std::max(blockPeak, m_peakHoldLinear * decay);

    m_pubRmsLin.store(rms, std::memory_order_relaxed);
    m_pubRmsDb.store(LinearToDb(rms), std::memory_order_relaxed);
    m_pubPeakDb.store(LinearToDb(blockPeak), std::memory_order_relaxed);
    m_pubPeakHoldDb.store(LinearToDb(m_peakHoldLinear), std::memory_order_relaxed);
    m_pubGateOpen.store(m_gateIsOpen, std::memory_order_relaxed);
    m_pubClipping.store(clipped, std::memory_order_relaxed);
}

void AudioChannelProcessor::PushSilence(size_t frameCount) {
    if (frameCount == 0) return;
    const float decay = std::pow(0.10f, static_cast<float>(frameCount) / static_cast<float>(m_sampleRate));
    m_peakHoldLinear *= decay;
    float curRms = m_pubRmsLin.load(std::memory_order_relaxed) * decay;
    m_pubRmsLin.store(curRms, std::memory_order_relaxed);
    m_pubRmsDb.store(LinearToDb(curRms), std::memory_order_relaxed);
    m_pubPeakDb.store(-96.0f, std::memory_order_relaxed);
    m_pubPeakHoldDb.store(LinearToDb(m_peakHoldLinear), std::memory_order_relaxed);
    m_pubGateOpen.store(false, std::memory_order_relaxed);
    m_pubClipping.store(false, std::memory_order_relaxed);

    const size_t samplesPerWaveBin = std::max<size_t>(1, m_sampleRate / 60);
    m_binAccumSamples += frameCount;
    while (m_binAccumSamples >= samplesPerWaveBin) {
        uint32_t idx = m_waveWriteIdx.load(std::memory_order_relaxed);
        m_waveBins[idx % kWaveformBins].store(m_binAccumPeak, std::memory_order_relaxed);
        m_waveWriteIdx.store(idx + 1, std::memory_order_release);
        m_binAccumPeak = 0.0f;
        m_binAccumSamples -= samplesPerWaveBin;
    }
}

AudioMeterState AudioChannelProcessor::GetMeter() const {
    AudioMeterState s;
    s.rmsDb      = m_pubRmsDb.load(std::memory_order_relaxed);
    s.peakDb     = m_pubPeakDb.load(std::memory_order_relaxed);
    s.peakHoldDb = m_pubPeakHoldDb.load(std::memory_order_relaxed);
    s.rmsLinear  = m_pubRmsLin.load(std::memory_order_relaxed);
    s.gateOpen   = m_pubGateOpen.load(std::memory_order_relaxed);
    s.clipping   = m_pubClipping.load(std::memory_order_relaxed);
    return s;
}

void AudioChannelProcessor::CopyWaveformHistory(std::array<float, kWaveformBins>& outPeaks) const {
    const uint32_t head = m_waveWriteIdx.load(std::memory_order_acquire);
    for (size_t i = 0; i < kWaveformBins; ++i) {
        const size_t srcIdx = (head + i) % kWaveformBins;
        outPeaks[i] = m_waveBins[srcIdx].load(std::memory_order_relaxed);
    }
}

} // namespace camscreen
