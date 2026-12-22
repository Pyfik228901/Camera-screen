#include "audio/ui_sounds.h"
#include "platform/IPlatformSystem.h"

#include <algorithm>
#include <cmath>

namespace camscreen {

namespace {

constexpr float kTwoPi = 6.28318530718f;

float FastNoise(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return (static_cast<float>((state >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
}

} // namespace

UiSoundEngine::UiSoundEngine() {
    SynthesizeAll();
}

void UiSoundEngine::SetVolume(float volume) {
    m_volume = std::clamp(volume, 0.0f, 1.0f);
}

const char* UiSoundEngine::PresetDisplayName(UiSoundPreset preset) {
    switch (preset) {
        case UiSoundPreset::SoftMechanical: return "Soft Mechanical (Мягкий механический)";
        case UiSoundPreset::CyberGlass:     return "Cyber Glass (Стеклянный отклик)";
        case UiSoundPreset::MinimalPop:     return "Minimal Pop (Мягкий поп)";
        case UiSoundPreset::TactileSwitch:  return "Tactile Switch (Щелчок тумблера)";
        case UiSoundPreset::RetroSynth:     return "Retro Synth (Электронный тон)";
    }
    return "Soft Mechanical";
}

void UiSoundEngine::SynthesizeAll() {
    for (size_t p = 0; p < kPresetCount; ++p) {
        for (size_t e = 0; e < kEventCount; ++e) {
            m_waves[p][e] = Synthesize(static_cast<UiSoundPreset>(p), static_cast<UiSoundEvent>(e));
        }
    }
}

std::vector<float> UiSoundEngine::Synthesize(UiSoundPreset preset, UiSoundEvent ev) {
    const float sr = static_cast<float>(kSampleRate);

    // Distinct pleasant two-note confirmation cues for Record Start / Record Stop
    if (ev == UiSoundEvent::RecordStart || ev == UiSoundEvent::RecordStop) {
        const float durSec = 0.115f;
        const size_t n = static_cast<size_t>(sr * durSec);
        std::vector<float> out(n, 0.0f);

        const float f1 = (ev == UiSoundEvent::RecordStart) ? 523.25f : 783.99f; // C5 -> G5 or G5 -> C5
        const float f2 = (ev == UiSoundEvent::RecordStart) ? 783.99f : 523.25f;
        const float presetTint = 1.0f + 0.04f * static_cast<float>(static_cast<int>(preset));

        for (size_t i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) / sr;
            float s = 0.0f;
            if (t < 0.065f) {
                const float env = std::min(1.0f, t / 0.004f) * std::exp(-t * 42.0f);
                s += (0.75f * std::sin(kTwoPi * f1 * presetTint * t) +
                      0.25f * std::sin(kTwoPi * f1 * 2.0f * presetTint * t)) * env;
            }
            if (t >= 0.042f) {
                const float t2 = t - 0.042f;
                const float env = std::min(1.0f, t2 / 0.004f) * std::exp(-t2 * 36.0f);
                s += (0.80f * std::sin(kTwoPi * f2 * presetTint * t2) +
                      0.20f * std::sin(kTwoPi * f2 * 2.0f * presetTint * t2)) * env;
            }
            out[i] = std::clamp(s * 0.45f, -0.95f, 0.95f);
        }
        return out;
    }

    const float pitchMul = (ev == UiSoundEvent::Toggle) ? 1.16f : 1.0f;
    uint32_t rng = 0x51A7C0DEu ^ static_cast<uint32_t>(static_cast<int>(preset) * 7919);

    switch (preset) {
        case UiSoundPreset::SoftMechanical: {
            const size_t n = static_cast<size_t>(sr * 0.034f);
            std::vector<float> out(n, 0.0f);
            float lp = 0.0f;
            for (size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / sr;
                const float attack = std::min(1.0f, t / 0.0012f);
                // Low-mid switch housing thock + damped mechanical leaf click
                const float thock = std::sin(kTwoPi * (215.0f * pitchMul) * t) * std::exp(-t * 120.0f);
                const float click = std::sin(kTwoPi * (1950.0f * pitchMul) * t) * std::exp(-t * 280.0f);
                lp = lp * 0.65f + FastNoise(rng) * 0.35f;
                const float noiseBurst = lp * std::exp(-t * 360.0f);
                out[i] = std::clamp((thock * 0.58f + click * 0.28f + noiseBurst * 0.24f) * attack * 0.72f, -0.95f, 0.95f);
            }
            return out;
        }
        case UiSoundPreset::CyberGlass: {
            const size_t n = static_cast<size_t>(sr * 0.052f);
            std::vector<float> out(n, 0.0f);
            for (size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / sr;
                const float attack = std::min(1.0f, t / 0.0010f);
                const float f0 = 1380.0f * pitchMul;
                const float s1 = std::sin(kTwoPi * f0 * t) * std::exp(-t * 85.0f);
                const float s2 = std::sin(kTwoPi * (f0 * 2.003f) * t) * std::exp(-t * 140.0f);
                const float s3 = std::sin(kTwoPi * (f0 * 3.01f) * t) * std::exp(-t * 220.0f);
                out[i] = std::clamp((s1 * 0.55f + s2 * 0.26f + s3 * 0.12f) * attack * 0.65f, -0.95f, 0.95f);
            }
            return out;
        }
        case UiSoundPreset::MinimalPop: {
            const size_t n = static_cast<size_t>(sr * 0.028f);
            std::vector<float> out(n, 0.0f);
            float phase = 0.0f;
            for (size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / sr;
                const float u = t / 0.028f;
                const float freq = (480.0f - 310.0f * u) * pitchMul;
                phase += kTwoPi * freq / sr;
                const float env = std::sin(3.14159265f * std::min(1.0f, u)) * std::exp(-t * 65.0f);
                out[i] = std::clamp(std::sin(phase) * env * 0.72f, -0.95f, 0.95f);
            }
            return out;
        }
        case UiSoundPreset::TactileSwitch: {
            const size_t n = static_cast<size_t>(sr * 0.020f);
            std::vector<float> out(n, 0.0f);
            float prev = 0.0f;
            for (size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / sr;
                const float raw = FastNoise(rng);
                const float hp = raw - prev * 0.82f;
                prev = raw;
                const float snap = std::sin(kTwoPi * (3300.0f * pitchMul) * t) * std::exp(-t * 420.0f);
                const float body = std::sin(kTwoPi * (740.0f * pitchMul) * t) * std::exp(-t * 260.0f);
                const float env = std::min(1.0f, t / 0.0004f);
                out[i] = std::clamp((hp * 0.28f * std::exp(-t * 500.0f) + snap * 0.45f + body * 0.35f) * env * 0.70f, -0.95f, 0.95f);
            }
            return out;
        }
        case UiSoundPreset::RetroSynth: {
            const size_t n = static_cast<size_t>(sr * 0.042f);
            std::vector<float> out(n, 0.0f);
            float phase = 0.0f;
            for (size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / sr;
                const float freq = ((t < 0.017f) ? 587.33f : 880.0f) * pitchMul;
                phase += kTwoPi * freq / sr;
                // Warm soft-clipped triangle/sine synth timbre
                const float wave = std::tanh(1.5f * std::sin(phase) + 0.35f * std::sin(3.0f * phase));
                const float env = std::min(1.0f, t / 0.002f) * std::exp(-t * 78.0f);
                out[i] = std::clamp(wave * env * 0.48f, -0.95f, 0.95f);
            }
            return out;
        }
    }
    return {};
}

void UiSoundEngine::Play(UiSoundEvent ev) const {
    if (!m_enabled || m_volume <= 0.001f) return;
    PlayPreview(m_preset, ev);
}

void UiSoundEngine::PlayPreview(UiSoundPreset preset, UiSoundEvent ev) const {
    if (!m_platform || m_volume <= 0.001f) return;
    const size_t pIdx = std::min<size_t>(static_cast<size_t>(preset), kPresetCount - 1);
    const size_t eIdx = std::min<size_t>(static_cast<size_t>(ev), kEventCount - 1);
    const auto& mono = m_waves[pIdx][eIdx];
    if (mono.empty()) return;

    std::vector<int16_t> stereo(mono.size() * 2);
    const float gain = m_volume * 32767.0f;
    for (size_t i = 0; i < mono.size(); ++i) {
        const float v = std::clamp(mono[i] * gain, -32767.0f, 32767.0f);
        const int16_t s = static_cast<int16_t>(std::lrintf(v));
        stereo[i * 2 + 0] = s;
        stereo[i * 2 + 1] = s;
    }
    m_platform->PlayPcmSoundAsync(stereo.data(), mono.size(), kSampleRate);
}

} // namespace camscreen
