#include "encoder/FlacWriter.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace camscreen {

namespace {

class BitWriter {
public:
    void Reserve(size_t bytes) { m_bytes.reserve(bytes); }

    void WriteBits(uint32_t val, int count) {
        while (count > 0) {
            int space = 8 - m_bitPos;
            int take = std::min(count, space);
            uint32_t shifted = (val >> (count - take)) & ((1u << take) - 1u);
            m_curByte = static_cast<uint8_t>((m_curByte << take) | shifted);
            m_bitPos += take;
            count -= take;
            if (m_bitPos == 8) {
                m_bytes.push_back(m_curByte);
                m_curByte = 0;
                m_bitPos = 0;
            }
        }
    }

    void WriteSignedBits(int32_t val, int count) {
        uint32_t mask = (count == 32) ? 0xFFFFFFFFu : ((1u << count) - 1u);
        WriteBits(static_cast<uint32_t>(val) & mask, count);
    }

    void WriteUnary(uint32_t q) {
        while (q >= 24) {
            WriteBits(0, 24);
            q -= 24;
        }
        if (q > 0) WriteBits(0, static_cast<int>(q));
        WriteBits(1, 1);
    }

    void AlignToByte() {
        if (m_bitPos > 0) {
            m_curByte = static_cast<uint8_t>(m_curByte << (8 - m_bitPos));
            m_bytes.push_back(m_curByte);
            m_curByte = 0;
            m_bitPos = 0;
        }
    }

    void WriteUtf8Number(uint64_t val) {
        if (val < 0x80) {
            WriteBits(static_cast<uint32_t>(val), 8);
        } else if (val < 0x800) {
            WriteBits(0xC0 | static_cast<uint32_t>(val >> 6), 8);
            WriteBits(0x80 | static_cast<uint32_t>(val & 0x3F), 8);
        } else if (val < 0x10000) {
            WriteBits(0xE0 | static_cast<uint32_t>(val >> 12), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 6) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>(val & 0x3F), 8);
        } else if (val < 0x200000) {
            WriteBits(0xF0 | static_cast<uint32_t>(val >> 18), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 12) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 6) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>(val & 0x3F), 8);
        } else if (val < 0x4000000) {
            WriteBits(0xF8 | static_cast<uint32_t>(val >> 24), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 18) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 12) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 6) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>(val & 0x3F), 8);
        } else {
            WriteBits(0xFC | static_cast<uint32_t>(val >> 30), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 24) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 18) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 12) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>((val >> 6) & 0x3F), 8);
            WriteBits(0x80 | static_cast<uint32_t>(val & 0x3F), 8);
        }
    }

    const std::vector<uint8_t>& Data() const { return m_bytes; }

private:
    std::vector<uint8_t> m_bytes;
    uint8_t m_curByte = 0;
    int m_bitPos = 0;
};

uint8_t FlacCrc8(const uint8_t* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07) : static_cast<uint8_t>(crc << 1);
        }
    }
    return crc;
}

uint16_t FlacCrc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x8005) : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

inline uint32_t ZigZagEncode(int32_t v) {
    return (v >= 0) ? (static_cast<uint32_t>(v) << 1)
                    : ((static_cast<uint32_t>(-(v + 1)) << 1) | 1u);
}

void EncodeSubframe(BitWriter& bw, const int32_t* samples, uint32_t n, int bps) {
    // Check for constant subframe (pure silence / DC)
    bool allSame = true;
    for (uint32_t i = 1; i < n; ++i) {
        if (samples[i] != samples[0]) {
            allSame = false;
            break;
        }
    }
    if (allSame) {
        bw.WriteBits(0, 1);  // zero pad
        bw.WriteBits(0, 6);  // SUBFRAME_CONSTANT
        bw.WriteBits(0, 1);  // no wasted bits
        bw.WriteSignedBits(samples[0], bps);
        return;
    }

    // Evaluate FIXED predictor orders 0..4 and pick the lowest residual sum
    int bestOrder = 0;
    uint64_t bestSum = UINT64_MAX;
    std::vector<int32_t> bestRes(n);
    std::vector<int32_t> curRes(n);

    const int maxOrder = std::min<int>(4, static_cast<int>(n) - 1);
    for (int order = 0; order <= maxOrder; ++order) {
        uint64_t absSum = 0;
        for (uint32_t i = static_cast<uint32_t>(order); i < n; ++i) {
            int64_t pred = 0;
            switch (order) {
                case 0: pred = 0; break;
                case 1: pred = samples[i - 1]; break;
                case 2: pred = 2LL * samples[i - 1] - samples[i - 2]; break;
                case 3: pred = 3LL * samples[i - 1] - 3LL * samples[i - 2] + samples[i - 3]; break;
                case 4: pred = 4LL * samples[i - 1] - 6LL * samples[i - 2] + 4LL * samples[i - 3] - samples[i - 4]; break;
            }
            int64_t diff = static_cast<int64_t>(samples[i]) - pred;
            curRes[i] = static_cast<int32_t>(diff);
            absSum += static_cast<uint64_t>(diff < 0 ? -diff : diff);
        }
        if (absSum < bestSum) {
            bestSum = absSum;
            bestOrder = order;
            bestRes.swap(curRes);
        }
    }

    // Choose optimal Rice parameter k (0..14) using single partition (order 0)
    const uint32_t resCount = n - static_cast<uint32_t>(bestOrder);
    int bestK = 0;
    uint64_t bestBits = UINT64_MAX;
    for (int k = 0; k <= 14; ++k) {
        uint64_t bits = static_cast<uint64_t>(bestOrder) * bps + 6 + 4;
        for (uint32_t i = static_cast<uint32_t>(bestOrder); i < n; ++i) {
            uint32_t zz = ZigZagEncode(bestRes[i]);
            uint32_t q = zz >> k;
            bits += static_cast<uint64_t>(q) + 1 + k;
            if (bits >= bestBits) break;
        }
        if (bits < bestBits) {
            bestBits = bits;
            bestK = k;
        }
    }

    // Compare against VERBATIM subframe to guarantee worst-case bounded size
    const uint64_t verbatimBits = static_cast<uint64_t>(n) * bps;
    if (bestBits >= verbatimBits || resCount == 0) {
        bw.WriteBits(0, 1);
        bw.WriteBits(1, 6); // SUBFRAME_VERBATIM
        bw.WriteBits(0, 1);
        for (uint32_t i = 0; i < n; ++i) {
            bw.WriteSignedBits(samples[i], bps);
        }
        return;
    }

    // Emit SUBFRAME_FIXED
    bw.WriteBits(0, 1);
    bw.WriteBits(static_cast<uint32_t>(8 + bestOrder), 6); // 001xxx = FIXED
    bw.WriteBits(0, 1); // no wasted bits

    for (int i = 0; i < bestOrder; ++i) {
        bw.WriteSignedBits(samples[i], bps);
    }

    bw.WriteBits(0, 2); // Coding method 0: RICE (4-bit param)
    bw.WriteBits(0, 4); // Partition order 0 (1 partition)
    bw.WriteBits(static_cast<uint32_t>(bestK), 4);

    const uint32_t rMask = (bestK == 0) ? 0u : ((1u << bestK) - 1u);
    for (uint32_t i = static_cast<uint32_t>(bestOrder); i < n; ++i) {
        uint32_t zz = ZigZagEncode(bestRes[i]);
        bw.WriteUnary(zz >> bestK);
        if (bestK > 0) {
            bw.WriteBits(zz & rMask, bestK);
        }
    }
}

uint8_t SampleRateCode(uint32_t sr) {
    switch (sr) {
        case 44100: return 9;
        case 48000: return 10;
        case 96000: return 11;
        default:    return 0; // Get from STREAMINFO
    }
}

} // namespace

// Standard RFC 1321 MD5 for FLAC STREAMINFO integrity check
void FlacWriter::Md5State::Transform(const uint8_t block[64]) {
    static constexpr uint32_t k[64] = {
        0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
        0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
        0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
        0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
        0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
        0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
        0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
        0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
    };
    static constexpr uint32_t s[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5, 9,14,20,5, 9,14,20,5, 9,14,20,5, 9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
    };

    uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
        m[i] = static_cast<uint32_t>(block[i * 4 + 0]) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
    }

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t f = 0, g = 0;
        if (i < 16)      { f = (b & c) | ((~b) & d); g = i; }
        else if (i < 32) { f = (d & b) | ((~d) & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d;            g = (3 * i + 5) & 15; }
        else             { f = c ^ (b | (~d));       g = (7 * i) & 15; }

        uint32_t tmp = d;
        d = c;
        c = b;
        uint32_t x = a + f + k[i] + m[g];
        b = b + ((x << s[i]) | (x >> (32 - s[i])));
        a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}

void FlacWriter::Md5State::Update(const uint8_t* data, size_t len) {
    totalBytes += len;
    size_t idx = 0;
    if (bufLen > 0) {
        size_t need = 64 - bufLen;
        size_t take = std::min(len, need);
        std::memcpy(buf + bufLen, data, take);
        bufLen += take;
        idx += take;
        if (bufLen == 64) {
            Transform(buf);
            bufLen = 0;
        }
    }
    while (idx + 64 <= len) {
        Transform(data + idx);
        idx += 64;
    }
    if (idx < len) {
        bufLen = len - idx;
        std::memcpy(buf, data + idx, bufLen);
    }
}

void FlacWriter::Md5State::Finalize(uint8_t digest[16]) {
    uint64_t totalBits = totalBytes * 8;
    uint8_t pad = 0x80;
    Update(&pad, 1);
    uint8_t zero = 0;
    while (bufLen != 56) {
        Update(&zero, 1);
    }
    uint8_t lenBytes[8];
    for (int i = 0; i < 8; ++i) {
        lenBytes[i] = static_cast<uint8_t>((totalBits >> (i * 8)) & 0xFF);
    }
    Update(lenBytes, 8);
    for (int i = 0; i < 4; ++i) {
        digest[i * 4 + 0] = static_cast<uint8_t>(h[i] & 0xFF);
        digest[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 8) & 0xFF);
        digest[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 16) & 0xFF);
        digest[i * 4 + 3] = static_cast<uint8_t>((h[i] >> 24) & 0xFF);
    }
}

FlacWriter::~FlacWriter() {
    Close();
}

bool FlacWriter::Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) {
    Close();
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_totalSamples = 0;
    m_frameIndex = 0;
    m_minFrameSize = UINT32_MAX;
    m_maxFrameSize = 0;
    m_bytesWritten = 0;
    m_pending.clear();
    m_pending.reserve(kBlockSize * channels * 2);
    m_md5 = Md5State{};

    m_file.open(path, std::ios::binary | std::ios::trunc);
    if (!m_file.is_open()) return false;

    // Write "fLaC" magic + placeholder STREAMINFO block (42 bytes total)
    const char magic[4] = {'f', 'L', 'a', 'C'};
    m_file.write(magic, 4);
    WriteStreamInfo(false);
    m_bytesWritten = 42;
    return m_file.good();
}

void FlacWriter::WriteStreamInfo(bool finalize) {
    uint8_t block[38]{};
    // Metadata block header: last-metadata-block = 1, type = 0 (STREAMINFO), length = 34
    block[0] = 0x80;
    block[1] = 0x00;
    block[2] = 0x00;
    block[3] = 34;

    uint8_t* p = block + 4;
    // min/max block size (16-bit big endian)
    p[0] = static_cast<uint8_t>((kBlockSize >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(kBlockSize & 0xFF);
    p[2] = p[0];
    p[3] = p[1];

    uint32_t minF = (finalize && m_minFrameSize != UINT32_MAX) ? m_minFrameSize : 0;
    uint32_t maxF = finalize ? m_maxFrameSize : 0;
    p[4] = static_cast<uint8_t>((minF >> 16) & 0xFF);
    p[5] = static_cast<uint8_t>((minF >> 8) & 0xFF);
    p[6] = static_cast<uint8_t>(minF & 0xFF);
    p[7] = static_cast<uint8_t>((maxF >> 16) & 0xFF);
    p[8] = static_cast<uint8_t>((maxF >> 8) & 0xFF);
    p[9] = static_cast<uint8_t>(maxF & 0xFF);

    // 20-bit sampleRate | 3-bit (channels-1) | 5-bit (bps-1) | 36-bit totalSamples
    const uint64_t sr = m_sampleRate & 0xFFFFFu;
    const uint64_t ch = (m_channels - 1u) & 0x7u;
    const uint64_t bps = 15u; // 16 - 1
    const uint64_t ts = finalize ? (m_totalSamples & 0xFFFFFFFFFULL) : 0ULL;

    const uint64_t packed = (sr << 44) | (ch << 41) | (bps << 36) | ts;
    for (int i = 0; i < 8; ++i) {
        p[10 + i] = static_cast<uint8_t>((packed >> (56 - i * 8)) & 0xFF);
    }

    if (finalize) {
        uint8_t md5[16]{};
        m_md5.Finalize(md5);
        std::memcpy(p + 18, md5, 16);
    }

    if (finalize) {
        m_file.seekp(4, std::ios::beg);
    }
    m_file.write(reinterpret_cast<const char*>(block), sizeof(block));
}

bool FlacWriter::WriteFloatSamples(const float* interleaved, size_t frameCount) {
    if (!m_file.is_open() || !interleaved || frameCount == 0) return false;

    const size_t total = frameCount * m_channels;
    const size_t oldSize = m_pending.size();
    m_pending.resize(oldSize + total);
    for (size_t i = 0; i < total; ++i) {
        float c = std::clamp(interleaved[i], -1.0f, 1.0f);
        int32_t s = static_cast<int32_t>(std::lrintf(c * 32767.0f));
        m_pending[oldSize + i] = static_cast<int16_t>(std::clamp(s, -32768, 32767));
    }

    const size_t blockSamples = static_cast<size_t>(kBlockSize) * m_channels;
    size_t consumed = 0;
    while (m_pending.size() - consumed >= blockSamples) {
        if (!EncodeBlock(m_pending.data() + consumed, kBlockSize)) {
            return false;
        }
        consumed += blockSamples;
    }
    if (consumed > 0) {
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<ptrdiff_t>(consumed));
    }
    return true;
}

bool FlacWriter::EncodeBlock(const int16_t* interleaved, uint32_t numFrames) {
    if (numFrames == 0) return true;

    // Update MD5 with little-endian signed 16-bit interleaved PCM (FLAC spec requirement)
    m_md5.Update(reinterpret_cast<const uint8_t*>(interleaved),
                 static_cast<size_t>(numFrames) * m_channels * sizeof(int16_t));

    BitWriter bw;
    bw.Reserve(static_cast<size_t>(numFrames) * m_channels * 2 + 64);

    // Frame header
    bw.WriteBits(0x3FFE, 14); // Sync code
    bw.WriteBits(0, 1);       // Reserved
    bw.WriteBits(0, 1);       // Fixed blocksize stream (frame number)

    uint8_t bsCode = (numFrames == 4096) ? 12 : 7; // 12 = 4096, 7 = 16-bit (blocksize-1) at end
    bw.WriteBits(bsCode, 4);
    bw.WriteBits(SampleRateCode(m_sampleRate), 4);

    // Channel assignment: stereo mid-side (0xA) if stereo, else independent
    bool useMidSide = (m_channels == 2);
    uint8_t chAssign = useMidSide ? 10 : static_cast<uint8_t>(m_channels - 1);
    bw.WriteBits(chAssign, 4);
    bw.WriteBits(4, 3); // 16 bits per sample
    bw.WriteBits(0, 1); // Reserved

    bw.WriteUtf8Number(m_frameIndex);
    if (bsCode == 7) {
        bw.WriteBits(numFrames - 1, 16);
    }

    bw.AlignToByte();
    uint8_t crc8 = FlacCrc8(bw.Data().data(), bw.Data().size());
    bw.WriteBits(crc8, 8);

    // Channel subframes
    if (useMidSide) {
        std::vector<int32_t> mid(numFrames), side(numFrames);
        for (uint32_t i = 0; i < numFrames; ++i) {
            int32_t l = interleaved[i * 2 + 0];
            int32_t r = interleaved[i * 2 + 1];
            mid[i]  = (l + r) >> 1; // Arithmetic floor average per FLAC spec
            side[i] = l - r;        // Side channel is 17-bit!
        }
        EncodeSubframe(bw, mid.data(), numFrames, 16);
        EncodeSubframe(bw, side.data(), numFrames, 17);
    } else {
        std::vector<int32_t> chBuf(numFrames);
        for (uint16_t c = 0; c < m_channels; ++c) {
            for (uint32_t i = 0; i < numFrames; ++i) {
                chBuf[i] = interleaved[i * m_channels + c];
            }
            EncodeSubframe(bw, chBuf.data(), numFrames, 16);
        }
    }

    bw.AlignToByte();
    uint16_t crc16 = FlacCrc16(bw.Data().data(), bw.Data().size());
    bw.WriteBits(crc16, 16);

    const auto& frameBytes = bw.Data();
    m_file.write(reinterpret_cast<const char*>(frameBytes.data()),
                 static_cast<std::streamsize>(frameBytes.size()));
    if (!m_file.good()) return false;

    const uint32_t fsz = static_cast<uint32_t>(frameBytes.size());
    m_minFrameSize = std::min(m_minFrameSize, fsz);
    m_maxFrameSize = std::max(m_maxFrameSize, fsz);
    m_bytesWritten += fsz;
    m_totalSamples += numFrames;
    ++m_frameIndex;
    return true;
}

void FlacWriter::Close() {
    if (!m_file.is_open()) return;

    if (!m_pending.empty()) {
        uint32_t remFrames = static_cast<uint32_t>(m_pending.size() / m_channels);
        if (remFrames > 0) {
            EncodeBlock(m_pending.data(), remFrames);
        }
        m_pending.clear();
    }

    WriteStreamInfo(true);
    m_file.flush();
    m_file.close();
}

} // namespace camscreen
