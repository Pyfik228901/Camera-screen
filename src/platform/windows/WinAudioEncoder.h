#pragma once

#include "platform/IVideoEncoder.h"
#include "platform/windows/WinCompat.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

namespace camscreen {

// Windows Media Foundation compressed audio writer (.m4a AAC).
class WinCompressedAudioWriter final : public ICompressedAudioWriter {
public:
    WinCompressedAudioWriter() = default;
    ~WinCompressedAudioWriter() override;

    bool Open(const std::filesystem::path& path, VoiceFormat format,
              uint32_t sampleRate, uint16_t channels, int bitrateKbps) override;
    bool WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t timestampHns) override;
    void Close() override;

    bool IsOpen() const override { return m_mfWriter != nullptr; }
    uint64_t BytesWritten() const override { return m_approxBytes; }

private:
    Microsoft::WRL::ComPtr<IMFSinkWriter> m_mfWriter;
    DWORD    m_streamIdx = 0;
    uint32_t m_sampleRate = 48000;
    uint16_t m_channels = 2;
    int      m_bitrateKbps = 192;
    uint64_t m_approxBytes = 0;
    int64_t  m_lastPtsHns = -1;
};

} // namespace camscreen
