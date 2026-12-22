#pragma once

#include "platform/Types.h"
#include <array>
#include <cstdint>
#include <vector>

namespace camscreen {

class IPlatformSystem;

// Lightweight procedural PCM UI Sound Engine (zero external audio asset files).
// Generates 5 distinct click presets with tailored accents for Click, Toggle, RecordStart, RecordStop.
class UiSoundEngine {
public:
    static constexpr uint32_t kSampleRate = 48000;
    static constexpr size_t   kPresetCount = 5;
    static constexpr size_t   kEventCount  = 4;

    UiSoundEngine();

    void AttachPlatform(IPlatformSystem* platform) { m_platform = platform; }
    void SetEnabled(bool enabled) { m_enabled = enabled; }
    void SetVolume(float volume); // 0.0 .. 1.0
    void SetPreset(UiSoundPreset preset) { m_preset = preset; }

    bool IsEnabled() const { return m_enabled; }
    float Volume() const { return m_volume; }
    UiSoundPreset Preset() const { return m_preset; }

    void Play(UiSoundEvent ev) const;
    void PlayPreview(UiSoundPreset preset, UiSoundEvent ev = UiSoundEvent::Click) const;

    static const char* PresetDisplayName(UiSoundPreset preset);

private:
    void SynthesizeAll();
    static std::vector<float> Synthesize(UiSoundPreset preset, UiSoundEvent ev);

    IPlatformSystem* m_platform = nullptr;
    bool             m_enabled  = true;
    float            m_volume   = 0.55f;
    UiSoundPreset    m_preset   = UiSoundPreset::SoftMechanical;

    // Pre-synthesized mono float waveforms [preset][event]
    std::array<std::array<std::vector<float>, kEventCount>, kPresetCount> m_waves;
};

} // namespace camscreen
