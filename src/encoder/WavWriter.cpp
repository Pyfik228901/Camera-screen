#include "encoder/WavWriter.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace camscreen {

namespace {

#pragma pack(push, 1)
struct WavHeader {
    char     riff[4]       = {'R', 'I', 'F', 'F'};
    uint32_t riffSize      = 36;
    char     wave[4]       = {'W', 'A', 'V', 'E'};
    char     fmtId[4]      = {'f', 'm', 't', ' '};
    uint32_t fmtSize       = 16;
    uint16_t audioFormat   = 1; // PCM
    uint16_t numChannels   = 2;
    uint32_t sampleRate    = 48000;
    uint32_t byteRate      = 192000;
    uint16_t blockAlign    = 4;
    uint16_t bitsPerSample = 16;
    char     dataId[4]     = {'d', 'a', 't', 'a'};
    uint32_t dataSize      = 0;
};
#pragma pack(pop)

} // namespace

WavWriter::~WavWriter() {
    Close();
}

bool WavWriter::Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) {
    Close();
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_dataBytes = 0;

    m_file.open(path, std::ios::binary | std::ios::trunc);
    if (!m_file.is_open()) return false;

    WavHeader hdr{};
    hdr.numChannels = channels;
    hdr.sampleRate = sampleRate;
    hdr.bitsPerSample = 16;
    hdr.blockAlign = static_cast<uint16_t>(channels * 2);
    hdr.byteRate = sampleRate * hdr.blockAlign;
    hdr.dataSize = 0;
    hdr.riffSize = 36;

    m_file.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    return m_file.good();
}

bool WavWriter::WriteFloatSamples(const float* interleaved, size_t frameCount) {
    if (!m_file.is_open() || !interleaved || frameCount == 0) return false;

    // Guard against standard RIFF 4GB limit
    const size_t totalSamples = frameCount * m_channels;
    const uint64_t chunkBytes = static_cast<uint64_t>(totalSamples) * sizeof(int16_t);
    if (m_dataBytes + chunkBytes > 0xFFFFFF00ULL) {
        return false;
    }

    std::vector<int16_t> pcm(totalSamples);
    for (size_t i = 0; i < totalSamples; ++i) {
        float clamped = std::clamp(interleaved[i], -1.0f, 1.0f);
        int32_t s = static_cast<int32_t>(std::lrintf(clamped * 32767.0f));
        pcm[i] = static_cast<int16_t>(std::clamp(s, -32768, 32767));
    }

    m_file.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(chunkBytes));
    if (!m_file.good()) return false;
    m_dataBytes += chunkBytes;
    return true;
}

void WavWriter::Close() {
    if (!m_file.is_open()) return;

    const uint32_t dataSize32 = static_cast<uint32_t>(std::min<uint64_t>(m_dataBytes, 0xFFFFFF00ULL));
    const uint32_t riffSize32 = 36u + dataSize32;

    m_file.seekp(4, std::ios::beg);
    m_file.write(reinterpret_cast<const char*>(&riffSize32), sizeof(riffSize32));
    m_file.seekp(40, std::ios::beg);
    m_file.write(reinterpret_cast<const char*>(&dataSize32), sizeof(dataSize32));

    m_file.flush();
    m_file.close();
}

} // namespace camscreen
