#pragma once

#include "platform/IVideoEncoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/hwcontext.h>
#include <libswresample/swresample.h>
}

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace camscreen {

// Linux Hardware GPU Video + Multi-Track Audio Encoder using FFmpeg libavcodec/libavformat.
// Supports VA-API (AMD/Intel), NVENC (NVIDIA CUDA), Vulkan Video, and graceful software fallback,
// outputting MP4 or Matroska (MKV) with 0, 1, or 2 synchronized AAC audio tracks.
class FFmpegVideoEncoder final : public IVideoEncoder {
public:
    FFmpegVideoEncoder() = default;
    ~FFmpegVideoEncoder() override;

    bool Initialize(IGraphicsBackend* gfx, IScreenCapture* capture, const VideoEncoderConfig& cfg) override;
    bool SubmitGpuNv12Frame(const ConvertedNv12Frame& nv12,
                            int64_t timestampHns,
                            int64_t durationHns) override;
    bool SubmitAudioFloatBlock(int trackIndex, const float* interleaved,
                               size_t frameCount, int64_t timestampHns) override;
    void Finalize() override;

    bool IsOpen() const override { return m_open; }
    bool IsHardwareAccelerated() const override { return m_hwAccelerated; }
    std::string ActiveEncoderName() const override { return m_activeEncoderName; }
    uint64_t EncodedBytesEstimate() const override { return m_bytesWritten.load(std::memory_order_relaxed); }

private:
    struct AudioTrack {
        AVStream*       stream   = nullptr;
        AVCodecContext* codecCtx = nullptr;
        SwrContext*     swrCtx   = nullptr;
        AVAudioFifo*    fifo     = nullptr;
        int64_t         nextPts  = 0;
    };

    bool OpenVideoStream(VideoCodec codec, HwEncoderPref pref);
    bool TryOpenHwVideoCodec(const char* codecName, AVHWDeviceType hwType, AVPixelFormat hwPixFmt);
    bool TryOpenSwVideoCodec(const char* codecName);
    bool OpenAudioTrack(int trackIdx, const std::string& title);
    bool DrainCodecPackets(AVCodecContext* ctx, AVStream* stream);

    VideoEncoderConfig m_cfg{};
    bool m_open = false;
    bool m_hwAccelerated = false;
    std::string m_activeEncoderName;

    AVFormatContext* m_fmtCtx = nullptr;
    AVStream*        m_vidStream = nullptr;
    AVCodecContext*  m_vidCodecCtx = nullptr;
    AVBufferRef*     m_hwDeviceCtx = nullptr;
    AVPixelFormat    m_hwPixFmt = AV_PIX_FMT_NONE;
    AVFrame*         m_swNv12Frame = nullptr;
    AVFrame*         m_hwFrame = nullptr;
    int64_t          m_lastVideoPts = -1;

    AudioTrack m_audioTracks[2]{};
    int        m_numAudioTracks = 0;

    std::mutex m_mutex;
    std::atomic<uint64_t> m_bytesWritten{0};
};

} // namespace camscreen
