#include "encoder/AudioFileEncoder.h"
#include "core/Logger.h"
#include "platform/PlatformFactory.h"

#include <algorithm>

namespace camscreen {

const char* AudioFileEncoder::ExtensionFor(VoiceFormat fmt) {
    switch (fmt) {
        case VoiceFormat::WAV:  return ".wav";
        case VoiceFormat::FLAC: return ".flac";
        case VoiceFormat::AAC:  return ".m4a";
        case VoiceFormat::OGG:  return ".ogg";
    }
    return ".wav";
}

AudioFileEncoder::~AudioFileEncoder() {
    Close();
}

bool AudioFileEncoder::Open(const std::filesystem::path& path, VoiceFormat format,
                            uint32_t sampleRate, uint16_t channels, int bitrateKbps) {
    Close();
    m_format = format;
    bitrateKbps = std::clamp(bitrateKbps, 96, 320);

    bool ok = false;
    switch (format) {
        case VoiceFormat::WAV:
            ok = m_wav.Open(path, sampleRate, channels);
            break;
        case VoiceFormat::FLAC:
            ok = m_flac.Open(path, sampleRate, channels);
            break;
        case VoiceFormat::AAC:
        case VoiceFormat::OGG:
            m_compressed = CreateCompressedAudioWriter();
            if (m_compressed) {
                ok = m_compressed->Open(path, format, sampleRate, channels, bitrateKbps);
            }
            break;
    }

    m_open = ok;
    if (ok) {
        CSLOG_INFO("AudioFileEncoder opened: %s", path.u8string().c_str());
    }
    return ok;
}

bool AudioFileEncoder::WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t timestampHns) {
    if (!m_open || !interleaved || frameCount == 0) return false;

    switch (m_format) {
        case VoiceFormat::WAV:  return m_wav.WriteFloatSamples(interleaved, frameCount);
        case VoiceFormat::FLAC: return m_flac.WriteFloatSamples(interleaved, frameCount);
        case VoiceFormat::AAC:
        case VoiceFormat::OGG:
            return m_compressed && m_compressed->WriteFloatBlock(interleaved, frameCount, timestampHns);
    }
    return false;
}

void AudioFileEncoder::Close() {
    if (!m_open) return;
    if (m_format == VoiceFormat::WAV) {
        m_wav.Close();
    } else if (m_format == VoiceFormat::FLAC) {
        m_flac.Close();
    } else if (m_compressed) {
        m_compressed->Close();
        m_compressed.reset();
    }
    m_open = false;
}

uint64_t AudioFileEncoder::BytesWritten() const {
    switch (m_format) {
        case VoiceFormat::WAV:  return m_wav.BytesWritten();
        case VoiceFormat::FLAC: return m_flac.BytesWritten();
        case VoiceFormat::AAC:
        case VoiceFormat::OGG:  return m_compressed ? m_compressed->BytesWritten() : 0;
    }
    return 0;
}

} // namespace camscreen
