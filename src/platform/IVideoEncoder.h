#pragma once

#include "platform/Types.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace camscreen {

class IGraphicsBackend;
class IScreenCapture;

// Abstract hardware GPU video + multi-track audio encoder (.mp4 / .mkv).
// Windows: Media Foundation IMFSinkWriter (MP4) + Hardware MFT / MkvMuxer (MKV).
// Linux:   FFmpeg libavcodec/libavformat with VA-API / NVENC / Vulkan Video (MP4 & MKV).
class IVideoEncoder {
public:
    virtual ~IVideoEncoder() = default;

    virtual bool Initialize(IGraphicsBackend* gfx, IScreenCapture* capture, const VideoEncoderConfig& cfg) = 0;
    virtual bool SubmitGpuNv12Frame(const ConvertedNv12Frame& nv12,
                                    int64_t timestampHns,
                                    int64_t durationHns) = 0;
    virtual bool SubmitAudioFloatBlock(int trackIndex,
                                       const float* interleaved,
                                       size_t frameCount,
                                       int64_t timestampHns) = 0;
    virtual void Finalize() = 0;

    virtual bool IsOpen() const = 0;
    virtual bool IsHardwareAccelerated() const = 0;
    virtual std::string ActiveEncoderName() const = 0;
    virtual uint64_t EncodedBytesEstimate() const = 0;
};

// Abstract compressed audio writer for Voice / Discord Audio-Only modes (AAC .m4a, OGG Opus/Vorbis).
class ICompressedAudioWriter {
public:
    virtual ~ICompressedAudioWriter() = default;

    virtual bool Open(const std::filesystem::path& path, VoiceFormat format,
                      uint32_t sampleRate, uint16_t channels, int bitrateKbps) = 0;
    virtual bool WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t timestampHns) = 0;
    virtual void Close() = 0;
    virtual bool IsOpen() const = 0;
    virtual uint64_t BytesWritten() const = 0;
};

} // namespace camscreen
