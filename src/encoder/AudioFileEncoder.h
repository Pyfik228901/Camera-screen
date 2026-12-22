#pragma once

#include "encoder/FlacWriter.h"
#include "encoder/WavWriter.h"
#include "platform/IVideoEncoder.h"
#include "platform/Types.h"

#include <cstdint>
#include <filesystem>
#include <memory>

namespace camscreen {

// Cross-platform streaming audio file encoder supporting WAV, native RFC 9639 FLAC,
// and platform compressed formats (AAC .m4a via Media Foundation / FFmpeg, OGG Opus/Vorbis via FFmpeg).
class AudioFileEncoder {
public:
    AudioFileEncoder() = default;
    ~AudioFileEncoder();

    bool Open(const std::filesystem::path& path, VoiceFormat format,
              uint32_t sampleRate = 48000, uint16_t channels = 2, int bitrateKbps = 192);
    bool WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t timestampHns);
    void Close();

    bool IsOpen() const { return m_open; }
    uint64_t BytesWritten() const;

    static const char* ExtensionFor(VoiceFormat fmt);

private:
    VoiceFormat m_format = VoiceFormat::WAV;
    bool m_open = false;

    WavWriter  m_wav;
    FlacWriter m_flac;
    std::unique_ptr<ICompressedAudioWriter> m_compressed;
};

} // namespace camscreen
