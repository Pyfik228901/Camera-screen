#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace camscreen {

// Streaming 16-bit stereo PCM RIFF/WAVE writer with clean header finalization.
class WavWriter {
public:
    WavWriter() = default;
    ~WavWriter();

    bool Open(const std::filesystem::path& path, uint32_t sampleRate = 48000, uint16_t channels = 2);
    bool WriteFloatSamples(const float* interleaved, size_t frameCount);
    void Close();

    bool IsOpen() const { return m_file.is_open(); }
    uint64_t BytesWritten() const { return m_dataBytes + 44; }

private:
    std::ofstream m_file;
    uint32_t m_sampleRate = 48000;
    uint16_t m_channels = 2;
    uint64_t m_dataBytes = 0;
};

} // namespace camscreen
