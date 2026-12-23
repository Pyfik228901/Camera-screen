#include "platform/windows/WinAudioEncoder.h"
#include "core/Logger.h"

#include <algorithm>
#include <cmath>

namespace camscreen {

using Microsoft::WRL::ComPtr;

WinCompressedAudioWriter::~WinCompressedAudioWriter() {
    Close();
}

bool WinCompressedAudioWriter::Open(const std::filesystem::path& path, VoiceFormat format,
                                    uint32_t sampleRate, uint16_t channels, int bitrateKbps) {
    Close();
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_bitrateKbps = std::clamp(bitrateKbps, 96, 192);
    m_approxBytes = 0;
    m_lastPtsHns = -1;

    std::filesystem::path actualPath = path;
    if (format == VoiceFormat::OGG) {
        CSLOG_WARN("Native Windows Media Foundation does not ship an OGG encoder; encoding AAC (.m4a) instead.");
        actualPath.replace_extension(".m4a");
    }

    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 2))) return false;
    attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

    HRESULT hr = MFCreateSinkWriterFromURL(actualPath.wstring().c_str(), nullptr, attrs.Get(), &m_mfWriter);
    if (FAILED(hr) || !m_mfWriter) {
        CSLOG_ERROR("WinCompressedAudioWriter: MFCreateSinkWriterFromURL failed: 0x%08lX", hr);
        return false;
    }

    int mfBps = 192000;
    if (bitrateKbps <= 112)      mfBps = 96000;
    else if (bitrateKbps <= 144) mfBps = 128000;
    else if (bitrateKbps <= 176) mfBps = 160000;

    ComPtr<IMFMediaType> outType;
    if (FAILED(MFCreateMediaType(&outType))) return false;
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    outType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    outType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
    outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(mfBps / 8));
    outType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
    outType->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);

    if (FAILED(m_mfWriter->AddStream(outType.Get(), &m_streamIdx))) {
        m_mfWriter.Reset();
        return false;
    }

    ComPtr<IMFMediaType> inType;
    if (FAILED(MFCreateMediaType(&inType))) return false;
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    inType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    inType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    inType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
    inType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    inType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2);
    inType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate * channels * 2);

    if (FAILED(m_mfWriter->SetInputMediaType(m_streamIdx, inType.Get(), nullptr)) ||
        FAILED(m_mfWriter->BeginWriting())) {
        m_mfWriter.Reset();
        return false;
    }
    return true;
}

bool WinCompressedAudioWriter::WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t timestampHns) {
    if (!m_mfWriter || !interleaved || frameCount == 0) return false;

    const size_t totalSamples = frameCount * m_channels;
    const DWORD byteLen = static_cast<DWORD>(totalSamples * sizeof(int16_t));

    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(byteLen, &buf))) return false;

    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr))) return false;
    auto* pcm = reinterpret_cast<int16_t*>(dst);
    for (size_t i = 0; i < totalSamples; ++i) {
        float c = std::clamp(interleaved[i], -1.0f, 1.0f);
        int32_t s = static_cast<int32_t>(std::lrintf(c * 32767.0f));
        pcm[i] = static_cast<int16_t>(std::clamp(s, -32768, 32767));
    }
    buf->Unlock();
    buf->SetCurrentLength(byteLen);

    const int64_t durHns = static_cast<int64_t>((frameCount * 10000000ULL) / m_sampleRate);
    if (m_lastPtsHns >= 0 && timestampHns <= m_lastPtsHns) {
        timestampHns = m_lastPtsHns + durHns;
    }

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durHns);

    if (SUCCEEDED(m_mfWriter->WriteSample(m_streamIdx, sample.Get()))) {
        m_lastPtsHns = timestampHns;
        m_approxBytes += static_cast<uint64_t>((durHns * m_bitrateKbps * 1000LL) / (8LL * 10000000LL));
        return true;
    }
    return false;
}

void WinCompressedAudioWriter::Close() {
    if (m_mfWriter) {
        m_mfWriter->Finalize();
        m_mfWriter.Reset();
    }
}

} // namespace camscreen
