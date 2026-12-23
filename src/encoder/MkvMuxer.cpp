#include "encoder/MkvMuxer.h"
#include "core/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace camscreen {

namespace {

void AppendUIntBE(std::vector<uint8_t>& dst, uint64_t val, int numBytes) {
    for (int i = numBytes - 1; i >= 0; --i) {
        dst.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFF));
    }
}

void AppendEbmlId(std::vector<uint8_t>& dst, uint32_t id) {
    if (id <= 0xFFu)          AppendUIntBE(dst, id, 1);
    else if (id <= 0xFFFFu)   AppendUIntBE(dst, id, 2);
    else if (id <= 0xFFFFFFu) AppendUIntBE(dst, id, 3);
    else                      AppendUIntBE(dst, id, 4);
}

void AppendVintSize(std::vector<uint8_t>& dst, uint64_t size) {
    if (size < 0x7Full) {
        dst.push_back(static_cast<uint8_t>(0x80u | size));
    } else if (size < 0x3FFFull) {
        dst.push_back(static_cast<uint8_t>(0x40u | (size >> 8)));
        dst.push_back(static_cast<uint8_t>(size & 0xFF));
    } else if (size < 0x1FFFFFull) {
        dst.push_back(static_cast<uint8_t>(0x20u | (size >> 16)));
        dst.push_back(static_cast<uint8_t>((size >> 8) & 0xFF));
        dst.push_back(static_cast<uint8_t>(size & 0xFF));
    } else if (size < 0x0FFFFFFFull) {
        dst.push_back(static_cast<uint8_t>(0x10u | (size >> 24)));
        dst.push_back(static_cast<uint8_t>((size >> 16) & 0xFF));
        dst.push_back(static_cast<uint8_t>((size >> 8) & 0xFF));
        dst.push_back(static_cast<uint8_t>(size & 0xFF));
    } else {
        dst.push_back(0x01);
        AppendUIntBE(dst, size, 7);
    }
}

void AppendElementBytes(std::vector<uint8_t>& dst, uint32_t id, const uint8_t* data, size_t len) {
    AppendEbmlId(dst, id);
    AppendVintSize(dst, len);
    dst.insert(dst.end(), data, data + len);
}

void AppendElementString(std::vector<uint8_t>& dst, uint32_t id, const std::string& s) {
    AppendElementBytes(dst, id, reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

void AppendElementUInt(std::vector<uint8_t>& dst, uint32_t id, uint64_t val) {
    int n = 1;
    uint64_t tmp = val;
    while (tmp >= 256) { tmp >>= 8; ++n; }
    AppendEbmlId(dst, id);
    AppendVintSize(dst, static_cast<uint64_t>(n));
    AppendUIntBE(dst, val, n);
}

void AppendElementFloat64(std::vector<uint8_t>& dst, uint32_t id, double val) {
    uint64_t bits = 0;
    std::memcpy(&bits, &val, sizeof(bits));
    AppendEbmlId(dst, id);
    AppendVintSize(dst, 8);
    AppendUIntBE(dst, bits, 8);
}

void AppendMasterElement(std::vector<uint8_t>& dst, uint32_t id, const std::vector<uint8_t>& body) {
    AppendEbmlId(dst, id);
    AppendVintSize(dst, body.size());
    dst.insert(dst.end(), body.begin(), body.end());
}

struct NaluSlice {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
};

std::vector<NaluSlice> SplitAnnexBNalus(const uint8_t* data, size_t size) {
    std::vector<NaluSlice> nalus;
    auto findStartCode = [&](size_t from, size_t& scLen) -> size_t {
        for (size_t p = from; p + 3 <= size; ++p) {
            if (data[p] == 0 && data[p + 1] == 0) {
                if (data[p + 2] == 1) { scLen = 3; return p; }
                if (p + 4 <= size && data[p + 2] == 0 && data[p + 3] == 1) { scLen = 4; return p; }
            }
        }
        return size;
    };

    size_t scLen = 0;
    size_t start = findStartCode(0, scLen);
    while (start < size) {
        size_t naluStart = start + scLen;
        size_t nextScLen = 0;
        size_t nextStart = findStartCode(naluStart, nextScLen);
        size_t naluEnd = nextStart;
        while (naluEnd > naluStart && data[naluEnd - 1] == 0) {
            --naluEnd;
        }
        if (naluEnd > naluStart) {
            nalus.push_back({data + naluStart, naluEnd - naluStart});
        }
        start = nextStart;
        scLen = nextScLen;
    }
    return nalus;
}

} // namespace

MkvMuxer::~MkvMuxer() {
    Close();
}

bool MkvMuxer::Open(const std::filesystem::path& path, const Config& cfg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_file.is_open()) m_file.close();

    m_cfg = cfg;
    m_headersWritten = false;
    m_clusterOpen = false;
    m_clusterBaseTsMs = 0;
    m_maxTsMs = 0;
    m_durationValueOffset = -1;
    m_bytesWritten = 0;
    m_pendingAudio.clear();

    m_file.open(path, std::ios::binary | std::ios::trunc);
    if (!m_file.is_open()) return false;

    if (!m_cfg.hasVideo) {
        WriteHeadersWithCodecPrivate({});
    }
    return m_file.good();
}

void MkvMuxer::WriteHeadersWithCodecPrivate(const std::vector<uint8_t>& codecPrivate) {
    if (m_headersWritten) return;

    std::vector<uint8_t> out;

    // 1. EBML Header (0x1A45DFA3)
    {
        std::vector<uint8_t> ebml;
        AppendElementUInt(ebml, 0x4286, 1);          // EBMLVersion
        AppendElementUInt(ebml, 0x42F7, 1);          // EBMLReadVersion
        AppendElementUInt(ebml, 0x42F2, 4);          // EBMLMaxIDLength
        AppendElementUInt(ebml, 0x42F3, 8);          // EBMLMaxSizeLength
        AppendElementString(ebml, 0x4282, "matroska");
        AppendElementUInt(ebml, 0x4287, 4);          // DocTypeVersion
        AppendElementUInt(ebml, 0x4285, 2);          // DocTypeReadVersion
        AppendMasterElement(out, 0x1A45DFA3, ebml);
    }

    // 2. Segment (0x18538067) with unknown streaming size (0x01FFFFFFFFFFFFFF)
    AppendEbmlId(out, 0x18538067);
    const uint8_t unknownSize[8] = {0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    out.insert(out.end(), unknownSize, unknownSize + 8);

    // 3. Segment Info (0x1549A966) — reserve 8-byte Duration (0x4489) patched on Close()
    size_t durationPatchByteOffset = 0;
    {
        std::vector<uint8_t> info;
        AppendElementUInt(info, 0x2AD7B1, 1000000); // TimestampScale = 1ms
        AppendElementString(info, 0x4D80, "Camera-Screen Muxer");
        AppendElementString(info, 0x5741, "Camera-Screen");
        // Duration element: 2-byte ID (0x4489) + 1-byte VINT size (0x88 = 8) + 8-byte IEEE 754 float64
        const size_t durInInfo = info.size() + 3;
        AppendElementFloat64(info, 0x4489, 0.0);

        const size_t infoStart = out.size();
        AppendMasterElement(out, 0x1549A966, info);
        const size_t infoHeaderLen = out.size() - infoStart - info.size();
        durationPatchByteOffset = infoStart + infoHeaderLen + durInInfo;
    }

    // 4. Tracks (0x1654AE6B)
    {
        std::vector<uint8_t> tracks;
        uint8_t nextTrackNum = 1;

        if (m_cfg.hasVideo) {
            std::vector<uint8_t> tr;
            AppendElementUInt(tr, 0xD7, nextTrackNum++);
            AppendElementUInt(tr, 0x73C5, 101); // TrackUID
            AppendElementUInt(tr, 0x83, 1);     // TrackType = Video
            AppendElementUInt(tr, 0x9C, 0);     // FlagLacing = 0
            AppendElementString(tr, 0x86,
                m_cfg.videoCodec == VideoCodec::HEVC ? "V_MPEGH/ISO/HEVC" : "V_MPEG4/ISO/AVC");
            if (m_cfg.fps > 0) {
                AppendElementUInt(tr, 0x23E383, 1000000000ULL / m_cfg.fps); // DefaultDuration (ns)
            }
            if (!codecPrivate.empty()) {
                AppendElementBytes(tr, 0x63A2, codecPrivate.data(), codecPrivate.size());
            }

            std::vector<uint8_t> video;
            AppendElementUInt(video, 0xB0, m_cfg.width);
            AppendElementUInt(video, 0xBA, m_cfg.height);
            AppendMasterElement(tr, 0xE0, video);

            AppendMasterElement(tracks, 0xAE, tr);
        }

        for (int a = 0; a < m_cfg.audioTrackCount; ++a) {
            std::vector<uint8_t> tr;
            AppendElementUInt(tr, 0xD7, nextTrackNum++);
            AppendElementUInt(tr, 0x73C5, 200u + static_cast<uint64_t>(a));
            AppendElementUInt(tr, 0x83, 2); // TrackType = Audio
            AppendElementUInt(tr, 0x9C, 0);
            AppendElementString(tr, 0x536E, a == 0 ? m_cfg.track0Name : m_cfg.track1Name);
            AppendElementString(tr, 0x86, "A_PCM/INT/LIT");

            std::vector<uint8_t> audio;
            AppendElementFloat64(audio, 0xB5, static_cast<double>(m_cfg.audioSampleRate));
            AppendElementUInt(audio, 0x9F, m_cfg.audioChannels);
            AppendElementUInt(audio, 0x6264, 16); // BitDepth
            AppendMasterElement(tr, 0xE1, audio);

            AppendMasterElement(tracks, 0xAE, tr);
        }

        AppendMasterElement(out, 0x1654AE6B, tracks);
    }

    m_file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    m_durationValueOffset = static_cast<std::streampos>(durationPatchByteOffset);
    m_bytesWritten += out.size();
    m_headersWritten = true;

    // Flush any audio packets buffered while awaiting initial video SPS/PPS
    for (const auto& pa : m_pendingAudio) {
        const uint8_t trackNum = static_cast<uint8_t>((m_cfg.hasVideo ? 2 : 1) + pa.trackIndex);
        WriteSimpleBlock(trackNum, pa.tsMs, true, pa.pcm16.data(), pa.pcm16.size());
    }
    m_pendingAudio.clear();
}

void MkvMuxer::StartCluster(int64_t clusterTsMs) {
    if (clusterTsMs < 0) clusterTsMs = 0;
    std::vector<uint8_t> hdr;
    AppendEbmlId(hdr, 0x1F43B675); // Cluster
    const uint8_t unknownSize[8] = {0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    hdr.insert(hdr.end(), unknownSize, unknownSize + 8);
    AppendElementUInt(hdr, 0xE7, static_cast<uint64_t>(clusterTsMs)); // Cluster Timestamp

    m_file.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    m_bytesWritten += hdr.size();
    m_clusterOpen = true;
    m_clusterBaseTsMs = clusterTsMs;
}

void MkvMuxer::WriteSimpleBlock(uint8_t trackNum, int64_t tsMs, bool keyframe,
                                const uint8_t* payload, size_t size) {
    if (tsMs < 0) tsMs = 0;
    if (tsMs > m_maxTsMs) m_maxTsMs = tsMs;

    // Matroska SimpleBlock stores a signed 16-bit relative timestamp (-32768..+32767 ms).
    // Never start a new cluster with a backwards base timestamp when audio & video interleave by 16-60 ms!
    int64_t rel = tsMs - m_clusterBaseTsMs;
    const bool startNew =
        !m_clusterOpen ||
        rel > 20000 ||
        rel < -30000 ||
        (trackNum == 1 && keyframe && rel >= 2000 && tsMs >= m_maxTsMs - 250);
    if (startNew) {
        const int64_t newBase = m_clusterOpen ? std::max(tsMs, m_clusterBaseTsMs) : tsMs;
        StartCluster(newBase);
        rel = tsMs - m_clusterBaseTsMs;
    }

    std::vector<uint8_t> blkHdr;
    AppendEbmlId(blkHdr, 0xA3); // SimpleBlock
    AppendVintSize(blkHdr, 4 + size);
    blkHdr.push_back(static_cast<uint8_t>(0x80u | trackNum));
    const int16_t rel16 = static_cast<int16_t>(std::clamp<int64_t>(rel, -32768, 32767));
    blkHdr.push_back(static_cast<uint8_t>((rel16 >> 8) & 0xFF));
    blkHdr.push_back(static_cast<uint8_t>(rel16 & 0xFF));
    blkHdr.push_back(keyframe ? 0x80 : 0x00);

    m_file.write(reinterpret_cast<const char*>(blkHdr.data()), static_cast<std::streamsize>(blkHdr.size()));
    m_file.write(reinterpret_cast<const char*>(payload), static_cast<std::streamsize>(size));
    m_bytesWritten += blkHdr.size() + size;
}

bool MkvMuxer::ExtractAvcPrivateAndConvert(const uint8_t* data, size_t size,
                                           std::vector<uint8_t>& outAvccPacket,
                                           std::vector<uint8_t>& outCodecPrivate,
                                           bool& outHasParamSets) {
    outHasParamSets = false;
    auto nalus = SplitAnnexBNalus(data, size);
    if (nalus.empty()) return false;

    std::vector<NaluSlice> spsList, ppsList;
    outAvccPacket.clear();
    outAvccPacket.reserve(size + 32);

    for (const auto& n : nalus) {
        uint8_t nalType = n.ptr[0] & 0x1Fu;
        if (nalType == 7) { spsList.push_back(n); continue; }
        if (nalType == 8) { ppsList.push_back(n); continue; }
        if (nalType == 9) continue; // AUD

        uint32_t len32 = static_cast<uint32_t>(n.len);
        outAvccPacket.push_back(static_cast<uint8_t>((len32 >> 24) & 0xFF));
        outAvccPacket.push_back(static_cast<uint8_t>((len32 >> 16) & 0xFF));
        outAvccPacket.push_back(static_cast<uint8_t>((len32 >> 8) & 0xFF));
        outAvccPacket.push_back(static_cast<uint8_t>(len32 & 0xFF));
        outAvccPacket.insert(outAvccPacket.end(), n.ptr, n.ptr + n.len);
    }

    if (!spsList.empty() && !ppsList.empty() && spsList[0].len >= 4) {
        outCodecPrivate.clear();
        outCodecPrivate.push_back(1);                // configurationVersion
        outCodecPrivate.push_back(spsList[0].ptr[1]); // AVCProfileIndication
        outCodecPrivate.push_back(spsList[0].ptr[2]); // profile_compatibility
        outCodecPrivate.push_back(spsList[0].ptr[3]); // AVCLevelIndication
        outCodecPrivate.push_back(0xFF);             // lengthSizeMinusOne = 3 (4-byte lengths)
        outCodecPrivate.push_back(static_cast<uint8_t>(0xE0 | (spsList.size() & 0x1F)));
        for (const auto& s : spsList) {
            outCodecPrivate.push_back(static_cast<uint8_t>((s.len >> 8) & 0xFF));
            outCodecPrivate.push_back(static_cast<uint8_t>(s.len & 0xFF));
            outCodecPrivate.insert(outCodecPrivate.end(), s.ptr, s.ptr + s.len);
        }
        outCodecPrivate.push_back(static_cast<uint8_t>(ppsList.size() & 0xFF));
        for (const auto& p : ppsList) {
            outCodecPrivate.push_back(static_cast<uint8_t>((p.len >> 8) & 0xFF));
            outCodecPrivate.push_back(static_cast<uint8_t>(p.len & 0xFF));
            outCodecPrivate.insert(outCodecPrivate.end(), p.ptr, p.ptr + p.len);
        }
        outHasParamSets = true;
    }
    return !outAvccPacket.empty();
}

bool MkvMuxer::ExtractHevcPrivateAndConvert(const uint8_t* data, size_t size,
                                            std::vector<uint8_t>& outHvccPacket,
                                            std::vector<uint8_t>& outCodecPrivate,
                                            bool& outHasParamSets) {
    outHasParamSets = false;
    auto nalus = SplitAnnexBNalus(data, size);
    if (nalus.empty()) return false;

    std::vector<NaluSlice> vpsList, spsList, ppsList;
    outHvccPacket.clear();
    outHvccPacket.reserve(size + 32);

    for (const auto& n : nalus) {
        uint8_t nalType = (n.ptr[0] >> 1) & 0x3Fu;
        if (nalType == 32) { vpsList.push_back(n); continue; }
        if (nalType == 33) { spsList.push_back(n); continue; }
        if (nalType == 34) { ppsList.push_back(n); continue; }
        if (nalType == 35) continue; // AUD

        uint32_t len32 = static_cast<uint32_t>(n.len);
        outHvccPacket.push_back(static_cast<uint8_t>((len32 >> 24) & 0xFF));
        outHvccPacket.push_back(static_cast<uint8_t>((len32 >> 16) & 0xFF));
        outHvccPacket.push_back(static_cast<uint8_t>((len32 >> 8) & 0xFF));
        outHvccPacket.push_back(static_cast<uint8_t>(len32 & 0xFF));
        outHvccPacket.insert(outHvccPacket.end(), n.ptr, n.ptr + n.len);
    }

    if (!vpsList.empty() && !spsList.empty() && !ppsList.empty()) {
        // Minimal compliant HEVCDecoderConfigurationRecord (ISO/IEC 14496-15)
        outCodecPrivate.assign(23, 0);
        outCodecPrivate[0] = 1;    // configurationVersion
        outCodecPrivate[1] = 1;    // Main profile
        outCodecPrivate[12] = 120; // Level 4.0 fallback
        outCodecPrivate[13] = 0xF0;
        outCodecPrivate[15] = 0xFC;
        outCodecPrivate[16] = 0xFC | 1; // 4:2:0
        outCodecPrivate[17] = 0xF8;
        outCodecPrivate[18] = 0xF8;
        outCodecPrivate[21] = 0x0F; // lengthSizeMinusOne = 3 (4 bytes)
        outCodecPrivate[22] = 3;    // 3 arrays: VPS, SPS, PPS

        auto appendArray = [&](uint8_t type, const std::vector<NaluSlice>& list) {
            outCodecPrivate.push_back(static_cast<uint8_t>(0x80 | (type & 0x3F)));
            outCodecPrivate.push_back(static_cast<uint8_t>((list.size() >> 8) & 0xFF));
            outCodecPrivate.push_back(static_cast<uint8_t>(list.size() & 0xFF));
            for (const auto& s : list) {
                outCodecPrivate.push_back(static_cast<uint8_t>((s.len >> 8) & 0xFF));
                outCodecPrivate.push_back(static_cast<uint8_t>(s.len & 0xFF));
                outCodecPrivate.insert(outCodecPrivate.end(), s.ptr, s.ptr + s.len);
            }
        };
        appendArray(32, vpsList);
        appendArray(33, spsList);
        appendArray(34, ppsList);
        outHasParamSets = true;
    }
    return !outHvccPacket.empty();
}

bool MkvMuxer::WriteVideoAnnexB(const uint8_t* data, size_t size, int64_t timestampMs, bool isKeyframe) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_file.is_open() || !data || size == 0) return false;

    std::vector<uint8_t> pkt, codecPriv;
    bool hasParams = false;
    bool ok = (m_cfg.videoCodec == VideoCodec::HEVC)
        ? ExtractHevcPrivateAndConvert(data, size, pkt, codecPriv, hasParams)
        : ExtractAvcPrivateAndConvert(data, size, pkt, codecPriv, hasParams);

    if (!m_headersWritten) {
        if (!hasParams) {
            return true; // Wait until first SPS/PPS keyframe arrives
        }
        WriteHeadersWithCodecPrivate(codecPriv);
    }

    if (!ok || pkt.empty()) return true;
    WriteSimpleBlock(1, timestampMs, isKeyframe, pkt.data(), pkt.size());
    return m_file.good();
}

bool MkvMuxer::WriteAudioFloat(int trackIndex, const float* interleaved, size_t frameCount, int64_t timestampMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_file.is_open() || !interleaved || frameCount == 0) return false;
    if (trackIndex < 0 || trackIndex >= m_cfg.audioTrackCount) return false;

    const size_t totalSamples = frameCount * m_cfg.audioChannels;
    std::vector<uint8_t> pcmBytes(totalSamples * 2);
    auto* dst16 = reinterpret_cast<int16_t*>(pcmBytes.data());
    for (size_t i = 0; i < totalSamples; ++i) {
        float c = std::clamp(interleaved[i], -1.0f, 1.0f);
        int32_t s = static_cast<int32_t>(std::lrintf(c * 32767.0f));
        dst16[i] = static_cast<int16_t>(std::clamp(s, -32768, 32767));
    }

    if (!m_headersWritten) {
        if (m_pendingAudio.size() < 200) {
            m_pendingAudio.push_back({trackIndex, timestampMs, std::move(pcmBytes)});
        }
        return true;
    }

    const uint8_t trackNum = static_cast<uint8_t>((m_cfg.hasVideo ? 2 : 1) + trackIndex);
    WriteSimpleBlock(trackNum, timestampMs, true, pcmBytes.data(), pcmBytes.size());
    return m_file.good();
}

void MkvMuxer::Close() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_file.is_open()) return;
    if (m_headersWritten && m_durationValueOffset != static_cast<std::streampos>(-1)) {
        const double frameDurMs = (m_cfg.hasVideo && m_cfg.fps > 0)
            ? (1000.0 / static_cast<double>(m_cfg.fps)) : 10.0;
        const double totalDurationMs = static_cast<double>(m_maxTsMs) + frameDurMs;
        uint64_t bits = 0;
        std::memcpy(&bits, &totalDurationMs, sizeof(bits));
        uint8_t be[8];
        for (int i = 0; i < 8; ++i) {
            be[i] = static_cast<uint8_t>((bits >> ((7 - i) * 8)) & 0xFFu);
        }
        m_file.seekp(m_durationValueOffset, std::ios::beg);
        m_file.write(reinterpret_cast<const char*>(be), 8);
    }
    m_file.flush();
    m_file.close();
}

} // namespace camscreen
