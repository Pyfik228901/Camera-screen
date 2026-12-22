#include "audio/AudioProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace camscreen {

namespace {

constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

} // namespace

AudioChannelProcessor::AudioChannelProcessor(uint32_t sampleRate)
    : m_sampleRate(sampleRate > 0 ? sampleRate : 48000) {
    for (auto& b : m_waveBins) {
        b.store(0.0f, std::memory_order_relaxed);
    }
    InitDspTables();
}

void AudioChannelProcessor::InitDspTables() {
    // 2nd-order Butterworth High-Pass Filter at 95 Hz (kills desk rumble, breath thumps, AC hum)
    const float fc = 95.0f;
    const float w0 = kTwoPi * fc / static_cast<float>(m_sampleRate);
    const float cosW = std::cos(w0);
    const float alpha = std::sin(w0) / std::sqrt(2.0f);
    const float a0 = 1.0f + alpha;
    m_hpB0 =  ((1.0f + cosW) * 0.5f) / a0;
    m_hpB1 = -(1.0f + cosW) / a0;
    m_hpB2 =  ((1.0f + cosW) * 0.5f) / a0;
    m_hpA1 = (-2.0f * cosW) / a0;
    m_hpA2 = (1.0f - alpha) / a0;

    // Square-root Hann window for exact WOLA 50%-overlap perfect reconstruction
    for (size_t i = 0; i < kFftSize; ++i) {
        const float hann = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(i) / static_cast<float>(kFftSize)));
        m_window[i] = std::sqrt(std::max(0.0f, hann));
    }

    m_noisePsd.fill(1e-7f);
    m_prevGain.fill(1.0f);
    m_prevPostSnr.fill(1.0f);
    m_noiseInitialized = false;
}

void AudioChannelProcessor::FftRadix2(float* re, float* im, size_t n, bool inverse) {
    // Bit-reversal permutation
    size_t j = 0;
    for (size_t i = 1; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }

    const float sign = inverse ? 1.0f : -1.0f;
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = sign * kTwoPi / static_cast<float>(len);
        const float wLenRe = std::cos(ang);
        const float wLenIm = std::sin(ang);
        const size_t half = len >> 1;
        for (size_t i = 0; i < n; i += len) {
            float wRe = 1.0f;
            float wIm = 0.0f;
            for (size_t k = 0; k < half; ++k) {
                const float uRe = re[i + k];
                const float uIm = im[i + k];
                const float vRe = re[i + k + half] * wRe - im[i + k + half] * wIm;
                const float vIm = re[i + k + half] * wIm + im[i + k + half] * wRe;
                re[i + k]        = uRe + vRe;
                im[i + k]        = uIm + vIm;
                re[i + k + half] = uRe - vRe;
                im[i + k + half] = uIm - vIm;
                const float nextWRe = wRe * wLenRe - wIm * wLenIm;
                wIm = wRe * wLenIm + wIm * wLenRe;
                wRe = nextWRe;
            }
        }
    }

    if (inverse) {
        const float invN = 1.0f / static_cast<float>(n);
        for (size_t i = 0; i < n; ++i) {
            re[i] *= invN;
            im[i] *= invN;
        }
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

void AudioChannelProcessor::SetNoiseSuppression(bool enabled, float strength, bool suppressWhisper) {
    m_nsEnabled.store(enabled, std::memory_order_relaxed);
    m_nsStrength.store(std::clamp(strength, 0.0f, 1.0f), std::memory_order_relaxed);
    m_whisperSuppress.store(suppressWhisper, std::memory_order_relaxed);
}

void AudioChannelProcessor::SetNoiseGate(bool enabled, float thresholdDb) {
    m_gateEnabled.store(enabled, std::memory_order_relaxed);
    m_gateThresholdDb.store(std::clamp(thresholdDb, -60.0f, -10.0f), std::memory_order_relaxed);
}

void AudioChannelProcessor::SetAutoBoost(bool enabled, float targetDb, float maxBoostDb) {
    m_autoBoostEnabled.store(enabled, std::memory_order_relaxed);
    m_autoBoostTargetDb.store(std::clamp(targetDb, -24.0f, -6.0f), std::memory_order_relaxed);
    m_autoBoostMaxDb.store(std::clamp(maxBoostDb, 0.0f, 24.0f), std::memory_order_relaxed);
}

void AudioChannelProcessor::SetVolumeAndMute(float volume, bool muted) {
    m_volume.store(std::clamp(volume, 0.0f, 2.5f), std::memory_order_relaxed);
    m_muted.store(muted, std::memory_order_relaxed);
}

void AudioChannelProcessor::ProcessSpectralFrame(float strength, bool suppressWhisper) {
    float reL[kFftSize]{}, imL[kFftSize]{};
    float reR[kFftSize]{}, imR[kFftSize]{};

    for (size_t i = 0; i < kFftSize; ++i) {
        reL[i] = m_inRingL[i] * m_window[i];
        reR[i] = m_inRingR[i] * m_window[i];
    }

    FftRadix2(reL, imL, kFftSize, false);
    FftRadix2(reR, imR, kFftSize, false);

    // 1. Compute combined power spectrum and speech-vs-whisper band energies
    float power[kNumBins]{};
    float voiceBandPower = 0.0f; // ~187..1500 Hz (core voiced speech fundamentals & formants)
    float highBandPower  = 0.0f; // ~2437..12000 Hz (whispers, breath rush, hiss)
    float totalPower     = 0.0f;

    for (size_t k = 0; k < kNumBins; ++k) {
        const float pL = reL[k] * reL[k] + imL[k] * imL[k];
        const float pR = reR[k] * reR[k] + imR[k] * imR[k];
        power[k] = 0.5f * (pL + pR);
        totalPower += power[k];
        if (k >= 1 && k <= 8)   voiceBandPower += power[k];
        if (k >= 13 && k <= 64) highBandPower  += power[k];
    }

    // Normalize power to approximate linear RMS^2
    const float frameRms = std::sqrt(totalPower / (static_cast<float>(kFftSize) * static_cast<float>(kFftSize)));
    const float voiceRms = std::sqrt(voiceBandPower / (static_cast<float>(kFftSize) * static_cast<float>(kFftSize)));
    const float voiceDb  = LinearToDb(voiceRms);
    const float voiceFraction = voiceBandPower / (voiceBandPower + highBandPower + 1e-12f);

    // Determine whether this frame looks like confident speech (to freeze noise floor growth)
    const bool likelySpeech = (voiceDb > -40.0f && voiceFraction > 0.24f) || (LinearToDb(frameRms) > -26.0f);

    // 2. Adaptive minimum-statistics noise floor estimation + Decision-Directed Wiener filter
    const float overSub = 1.15f + 2.35f * strength;
    const float minBinFloor = std::max(0.035f, 1.0f - 0.965f * strength);
    float rawGain[kNumBins]{};

    for (size_t k = 0; k < kNumBins; ++k) {
        const float p = std::max(power[k], 1e-12f);
        if (!m_noiseInitialized) {
            m_noisePsd[k] = p;
        } else if (p < m_noisePsd[k]) {
            m_noisePsd[k] = 0.82f * m_noisePsd[k] + 0.18f * p;
        } else if (!likelySpeech || p < m_noisePsd[k] * 2.2f) {
            const float upAlpha = likelySpeech ? 0.002f : 0.012f;
            m_noisePsd[k] = (1.0f - upAlpha) * m_noisePsd[k] + upAlpha * p;
        }

        const float noiseEst = std::max(m_noisePsd[k] * overSub, 1e-12f);
        const float postSnr = p / noiseEst;
        const float priorSnr = 0.88f * (m_prevGain[k] * m_prevGain[k] * m_prevPostSnr[k]) +
                               0.12f * std::max(0.0f, postSnr - 1.0f);
        m_prevPostSnr[k] = std::min(postSnr, 100.0f);

        float g = priorSnr / (priorSnr + 1.0f);
        // Stronger attenuation for sub-90 Hz bin 0
        if (k == 0) g *= (1.0f - 0.85f * strength);
        g = std::clamp(g, minBinFloor, 1.0f);
        rawGain[k] = g;
    }
    m_noiseInitialized = true;

    // 3. Whisper & Breath Suppressor (attenuates quiet whispers, breathing, and faint background voices)
    float speechPresenceGain = 1.0f;
    if (suppressWhisper && strength > 0.01f) {
        // Threshold scales gently with strength: at 75% strength requires voiced speech > -37 dB
        const float speechThreshDb = -46.0f + 12.0f * strength;
        const bool isNormalSpeech = (voiceDb >= speechThreshDb) && (voiceFraction >= 0.22f);

        if (isNormalSpeech) {
            m_whisperHoldHops = 48; // ~128 ms hold preserves natural sibilants ("с/ш/ч") & word endings
        } else if (m_whisperHoldHops > 0) {
            --m_whisperHoldHops;
        }

        const float whisperFloor = DbToLinear(-34.0f * strength); // Up to -34 dB attenuation on whispers
        const float targetW = (m_whisperHoldHops > 0) ? 1.0f : whisperFloor;
        const float wAlpha = (targetW > m_whisperGain) ? 0.45f : 0.085f; // Fast 6 ms open, smooth release
        m_whisperGain += (targetW - m_whisperGain) * wAlpha;
        speechPresenceGain = m_whisperGain;
    } else {
        m_whisperGain = 1.0f;
        m_whisperHoldHops = 0;
    }

    // 4. Frequency + time smoothing of Wiener gains (eliminates "musical noise" artifacts)
    for (size_t k = 0; k < kNumBins; ++k) {
        const float gPrev = (k > 0) ? rawGain[k - 1] : rawGain[k];
        const float gNext = (k + 1 < kNumBins) ? rawGain[k + 1] : rawGain[k];
        const float freqSmooth = 0.20f * gPrev + 0.60f * rawGain[k] + 0.20f * gNext;
        m_prevGain[k] = 0.62f * m_prevGain[k] + 0.38f * freqSmooth;

        const float finalGain = m_prevGain[k] * speechPresenceGain;
        reL[k] *= finalGain;
        imL[k] *= finalGain;
        reR[k] *= finalGain;
        imR[k] *= finalGain;

        if (k > 0 && k < kFftSize / 2) {
            const size_t sym = kFftSize - k;
            reL[sym] =  reL[k];
            imL[sym] = -imL[k];
            reR[sym] =  reR[k];
            imR[sym] = -imR[k];
        }
    }

    FftRadix2(reL, imL, kFftSize, true);
    FftRadix2(reR, imR, kFftSize, true);

    // Overlap-add synthesis
    for (size_t i = 0; i < kFftSize; ++i) {
        m_outAccumL[i] += reL[i] * m_window[i];
        m_outAccumR[i] += reR[i] * m_window[i];
    }

    std::memcpy(m_outReadyL.data(), m_outAccumL.data(), kHopSize * sizeof(float));
    std::memcpy(m_outReadyR.data(), m_outAccumR.data(), kHopSize * sizeof(float));

    std::memmove(m_outAccumL.data(), m_outAccumL.data() + kHopSize, kHopSize * sizeof(float));
    std::memmove(m_outAccumR.data(), m_outAccumR.data() + kHopSize, kHopSize * sizeof(float));
    std::memset(m_outAccumL.data() + kHopSize, 0, kHopSize * sizeof(float));
    std::memset(m_outAccumR.data() + kHopSize, 0, kHopSize * sizeof(float));
}

void AudioChannelProcessor::ProcessStereoInPlace(float* interleavedStereo, size_t frameCount, bool applyDsp) {
    if (!interleavedStereo || frameCount == 0) return;

    const float targetGain   = applyDsp ? DbToLinear(m_targetGainDb.load(std::memory_order_relaxed)) : 1.0f;
    const bool  nsOn         = applyDsp && m_nsEnabled.load(std::memory_order_relaxed);
    const float nsStrength   = m_nsStrength.load(std::memory_order_relaxed);
    const bool  whisperOn    = nsOn && m_whisperSuppress.load(std::memory_order_relaxed);
    const bool  gateOn       = applyDsp && m_gateEnabled.load(std::memory_order_relaxed);
    const float openThresh   = DbToLinear(m_gateThresholdDb.load(std::memory_order_relaxed));
    const float closeThresh  = DbToLinear(m_gateThresholdDb.load(std::memory_order_relaxed) - 3.5f);
    const bool  agcOn        = applyDsp && m_autoBoostEnabled.load(std::memory_order_relaxed);
    const float agcTargetLin = DbToLinear(m_autoBoostTargetDb.load(std::memory_order_relaxed));
    const float agcMaxGain   = DbToLinear(m_autoBoostMaxDb.load(std::memory_order_relaxed));
    const float faderVol     = m_muted.load(std::memory_order_relaxed) ? 0.0f : m_volume.load(std::memory_order_relaxed);

    const float sr           = static_cast<float>(m_sampleRate);
    const float gainAlpha    = 1.0f - std::exp(-1.0f / (0.005f * sr));
    const float nsMixAlpha   = 1.0f - std::exp(-1.0f / (0.010f * sr));
    const float attackAlpha  = 1.0f - std::exp(-1.0f / (0.004f * sr));
    const float releaseAlpha = 1.0f - std::exp(-1.0f / (0.140f * sr));
    const float agcRmsAlpha  = 1.0f - std::exp(-1.0f / (0.100f * sr));
    const float agcAttAlpha  = 1.0f - std::exp(-1.0f / (0.030f * sr));
    const float agcRelAlpha  = 1.0f - std::exp(-1.0f / (0.300f * sr));
    const int   holdTotal    = static_cast<int>(0.095f * sr);

    const float nsTargetMix = (nsOn && nsStrength > 0.005f) ? 1.0f : 0.0f;

    double sumSq = 0.0;
    float blockPeak = 0.0f;
    bool clipped = false;
    const size_t samplesPerWaveBin = std::max<size_t>(1, m_sampleRate / 60);

    for (size_t i = 0; i < frameCount; ++i) {
        m_smoothedGain += (targetGain - m_smoothedGain) * gainAlpha;

        float l = interleavedStereo[i * 2 + 0] * m_smoothedGain;
        float r = interleavedStereo[i * 2 + 1] * m_smoothedGain;

        // 1. Optional Real-Time Spectral Noise & Whisper Suppression (with click-free wet/dry crossfade)
        m_nsWetMix += (nsTargetMix - m_nsWetMix) * nsMixAlpha;
        if (m_nsWetMix > 0.001f || nsTargetMix > 0.5f) {
            // 95 Hz Butterworth HPF
            const float hpL = m_hpB0 * l + m_hpB1 * m_hpX1[0] + m_hpB2 * m_hpX2[0] - m_hpA1 * m_hpY1[0] - m_hpA2 * m_hpY2[0];
            m_hpX2[0] = m_hpX1[0]; m_hpX1[0] = l;
            m_hpY2[0] = m_hpY1[0]; m_hpY1[0] = hpL;

            const float hpR = m_hpB0 * r + m_hpB1 * m_hpX1[1] + m_hpB2 * m_hpX2[1] - m_hpA1 * m_hpY1[1] - m_hpA2 * m_hpY2[1];
            m_hpX2[1] = m_hpX1[1]; m_hpX1[1] = r;
            m_hpY2[1] = m_hpY1[1]; m_hpY1[1] = hpR;

            m_inRingL[kHopSize + m_hopCursor] = hpL;
            m_inRingR[kHopSize + m_hopCursor] = hpR;

            const float wetL = m_outReadyL[m_hopCursor];
            const float wetR = m_outReadyR[m_hopCursor];

            if (++m_hopCursor >= kHopSize) {
                ProcessSpectralFrame(nsStrength, whisperOn);
                std::memmove(m_inRingL.data(), m_inRingL.data() + kHopSize, kHopSize * sizeof(float));
                std::memmove(m_inRingR.data(), m_inRingR.data() + kHopSize, kHopSize * sizeof(float));
                m_hopCursor = 0;
            }

            l = l * (1.0f - m_nsWetMix) + wetL * m_nsWetMix;
            r = r * (1.0f - m_nsWetMix) + wetR * m_nsWetMix;
        }

        // 2. Optional Voice Auto-Boost / AGC (lifts quiet Discord speakers cleanly, never pumps silence)
        if (agcOn) {
            const float instSq = 0.5f * (l * l + r * r);
            m_agcRmsSq += (instSq - m_agcRmsSq) * agcRmsAlpha;
            const float curRms = std::sqrt(std::max(m_agcRmsSq, 1e-12f));
            float desiredAgc = m_agcGain;
            // Only engage AGC on real voice activity (> -48 dBFS) so silence isn't boosted
            if (curRms > 0.004f) {
                desiredAgc = std::clamp(agcTargetLin / curRms, 0.5f, agcMaxGain);
            } else {
                // Gently relax back toward 1.0 during extended silence
                desiredAgc = 1.0f + (m_agcGain - 1.0f) * 0.9995f;
            }
            const float a = (desiredAgc < m_agcGain) ? agcAttAlpha : agcRelAlpha;
            m_agcGain += (desiredAgc - m_agcGain) * a;
            l *= m_agcGain;
            r *= m_agcGain;
        } else {
            m_agcGain += (1.0f - m_agcGain) * gainAlpha;
        }

        // 3. Optional Hysteresis Noise Gate
        const float absSample = std::max(std::fabs(l), std::fabs(r));
        if (gateOn) {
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

        // 4. Mixer fader / mute
        l *= faderVol;
        r *= faderVol;

        // 5. Soft-knee peak limiter above 0.90 (-0.9 dBFS)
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
    m_pubBoostDb.store(LinearToDb(m_agcGain), std::memory_order_relaxed);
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
    m_pubBoostDb.store(0.0f, std::memory_order_relaxed);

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
    s.rmsDb         = m_pubRmsDb.load(std::memory_order_relaxed);
    s.peakDb        = m_pubPeakDb.load(std::memory_order_relaxed);
    s.peakHoldDb    = m_pubPeakHoldDb.load(std::memory_order_relaxed);
    s.rmsLinear     = m_pubRmsLin.load(std::memory_order_relaxed);
    s.gateOpen      = m_pubGateOpen.load(std::memory_order_relaxed);
    s.clipping      = m_pubClipping.load(std::memory_order_relaxed);
    s.activeBoostDb = m_pubBoostDb.load(std::memory_order_relaxed);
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
