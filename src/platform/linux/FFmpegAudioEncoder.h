#pragma once

#include "platform/IVideoEncoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libswresample/swresample.h>
}

#include <atomic>
#include <cstdint>

namespace camscreen {

// Linux FFmpeg compressed audio writer supporting AAC (.m4a) and OGG (Opus / Vorbis .ogg).
class FFmpegAudioEncoder final : public ICompressedAudioWriter {
public:
    FFmpegAudioEncoder() = default;
    ~FFmpegAudioEncoder() override;

    bool Open(const std::filesystem::path& path, VoiceFormat format,
              uint32_t sampleRate, uint16_t channels, int bitrateKbps) override;
    bool WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t timestampHns) override;
    void Close() override;

    bool IsOpen() const override { return m_open; }
    uint64_t BytesWritten() const override { return m_bytesWritten.load(std::memory_order_relaxed); }

private:
    void DrainPackets();

    AVFormatContext* m_fmtCtx = nullptr;
    AVStream*        m_stream = nullptr;
    AVCodecContext*  m_codecCtx = nullptr;
    SwrContext*      m_swrCtx = nullptr;
    AVAudioFifo*     m_fifo = nullptr;
    int64_t          m_nextPts = 0;
    bool             m_open = false;
    std::atomic<uint64_t> m_bytesWritten{0};
};

} // namespace camscreen
