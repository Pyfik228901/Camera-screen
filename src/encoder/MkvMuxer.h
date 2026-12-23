#pragma once

#include "platform/Types.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace camscreen {

// Native streaming Matroska (.mkv) EBML muxer supporting:
// - H.264 (V_MPEG4/ISO/AVC) and HEVC (V_MPEGH/ISO/HEVC) Annex-B hardware encoder packets
// - 1 or 2 lossless 16-bit PCM audio tracks (e.g. mixed audio or separated Discord + Mic multitrack)
// Streams clusters continuously with unknown segment length for crash resilience.
class MkvMuxer {
public:
    struct Config {
        bool       hasVideo   = true;
        VideoCodec videoCodec = VideoCodec::H264;
        uint32_t   width      = 1920;
        uint32_t   height     = 1080;
        uint32_t   fps        = 60;

        int        audioTrackCount = 1; // 0, 1, or 2
        uint32_t   audioSampleRate = 48000;
        uint16_t   audioChannels   = 2;
        std::string track0Name = "Audio";
        std::string track1Name = "Microphone";
    };

    MkvMuxer() = default;
    ~MkvMuxer();

    bool Open(const std::filesystem::path& path, const Config& cfg);

    // Feed Annex-B encoded H.264/HEVC packet. Automatically extracts SPS/PPS/VPS for CodecPrivate
    // on the first keyframe and converts NALUs to 4-byte length-prefixed AVCC/HVCC format.
    bool WriteVideoAnnexB(const uint8_t* data, size_t size, int64_t timestampMs, bool isKeyframe);

    // Feed interleaved float32 stereo audio for trackIndex (0 or 1).
    bool WriteAudioFloat(int trackIndex, const float* interleaved, size_t frameCount, int64_t timestampMs);

    void Close();

    bool IsOpen() const { return m_file.is_open(); }
    uint64_t BytesWritten() const { return m_bytesWritten; }

private:
    void WriteHeadersWithCodecPrivate(const std::vector<uint8_t>& codecPrivate);
    void StartCluster(int64_t clusterTsMs);
    void WriteSimpleBlock(uint8_t trackNum, int64_t tsMs, bool keyframe, const uint8_t* payload, size_t size);

    bool ExtractAvcPrivateAndConvert(const uint8_t* data, size_t size,
                                     std::vector<uint8_t>& outAvccPacket,
                                     std::vector<uint8_t>& outCodecPrivate,
                                     bool& outHasParamSets);
    bool ExtractHevcPrivateAndConvert(const uint8_t* data, size_t size,
                                      std::vector<uint8_t>& outHvccPacket,
                                      std::vector<uint8_t>& outCodecPrivate,
                                      bool& outHasParamSets);

    std::mutex m_mutex;
    std::ofstream m_file;
    Config m_cfg{};
    bool m_headersWritten = false;
    bool m_clusterOpen = false;
    int64_t m_clusterBaseTsMs = 0;
    int64_t m_maxTsMs = 0;
    std::streampos m_durationValueOffset = -1;
    uint64_t m_bytesWritten = 0;

    // Buffer early audio packets if they arrive before the first video SPS/PPS keyframe
    struct PendingAudio {
        int trackIndex = 0;
        int64_t tsMs = 0;
        std::vector<uint8_t> pcm16;
    };
    std::vector<PendingAudio> m_pendingAudio;
};

} // namespace camscreen
