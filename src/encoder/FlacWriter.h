#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace camscreen {

// RFC 9639 compliant native lossless streaming FLAC encoder (16-bit stereo 48kHz).
// Implements adaptive FIXED LPC prediction (orders 0..4), Rice residual coding,
// exact CRC-8/CRC-16 frame checksums, and MD5 audio signature in STREAMINFO.
class FlacWriter {
public:
    FlacWriter() = default;
    ~FlacWriter();

    bool Open(const std::filesystem::path& path, uint32_t sampleRate = 48000, uint16_t channels = 2);
    bool WriteFloatSamples(const float* interleaved, size_t frameCount);
    void Close();

    bool IsOpen() const { return m_file.is_open(); }
    uint64_t BytesWritten() const { return m_bytesWritten; }

private:
    static constexpr uint32_t kBlockSize = 4096;

    struct Md5State {
        uint32_t h[4]{0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u};
        uint64_t totalBytes = 0;
        uint8_t  buf[64]{};
        size_t   bufLen = 0;

        void Update(const uint8_t* data, size_t len);
        void Finalize(uint8_t digest[16]);
        void Transform(const uint8_t block[64]);
    };

    bool EncodeBlock(const int16_t* interleaved, uint32_t numFrames);
    void WriteStreamInfo(bool finalize);

    std::ofstream m_file;
    uint32_t m_sampleRate = 48000;
    uint16_t m_channels = 2;
    uint64_t m_totalSamples = 0;
    uint32_t m_frameIndex = 0;
    uint32_t m_minFrameSize = UINT32_MAX;
    uint32_t m_maxFrameSize = 0;
    uint64_t m_bytesWritten = 0;

    std::vector<int16_t> m_pending;
    Md5State m_md5;
};

} // namespace camscreen
