#include "platform/windows/MediaFoundationEncoder.h"
#include "core/Logger.h"
#include "platform/windows/WinScreenCapture.h"

#include <strmif.h>
#include <codecapi.h>
#include <mferror.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

namespace camscreen {

using Microsoft::WRL::ComPtr;

namespace {

int ClampMfAacBps(int kbps) {
    if (kbps <= 112) return 96000;
    if (kbps <= 144) return 128000;
    if (kbps <= 176) return 160000;
    return 192000;
}

} // namespace

MediaFoundationEncoder::~MediaFoundationEncoder() {
    Finalize();
}

bool MediaFoundationEncoder::Initialize(IGraphicsBackend*, IScreenCapture* capture,
                                        const VideoEncoderConfig& cfg) {
    Finalize();
    auto* winCap = dynamic_cast<WinScreenCapture*>(capture);
    if (!winCap || !winCap->D3D11Device() || !winCap->D3D11Context()) return false;

    m_d3d11Dev  = winCap->D3D11Device();
    m_d3d11Ctx  = winCap->D3D11Context();
    m_d3d11Ctx4 = winCap->D3D11Context4();
    m_cfg = cfg;
    m_cfg.width  = std::max(64u, m_cfg.width & ~1u);
    m_cfg.height = std::max(64u, m_cfg.height & ~1u);
    m_cfg.fps    = std::clamp(m_cfg.fps, 15u, 120u);
    m_cfg.bitrateMbps = std::clamp(m_cfg.bitrateMbps, 2u, 80u);
    m_bytesEstimate.store(0, std::memory_order_relaxed);
    m_poolIdx = 0;

    HRESULT hr = MFCreateDXGIDeviceManager(&m_dxgiResetToken, &m_dxgiMgr);
    if (FAILED(hr) || !m_dxgiMgr) {
        CSLOG_ERROR("MFCreateDXGIDeviceManager failed: 0x%08lX", hr);
        return false;
    }
    hr = m_dxgiMgr->ResetDevice(m_d3d11Dev, m_dxgiResetToken);
    if (FAILED(hr)) {
        CSLOG_ERROR("IMFDXGIDeviceManager::ResetDevice failed: 0x%08lX", hr);
        return false;
    }

    if (!AllocateNv12SurfacePool()) {
        return false;
    }

    bool ok = false;
    if (m_cfg.container == VideoContainer::MP4) {
        ok = InitMp4SinkWriter(m_cfg.codec);
        if (!ok && m_cfg.codec == VideoCodec::HEVC) {
            CSLOG_WARN("HEVC hardware encoder unavailable for MP4; falling back to H.264.");
            m_cfg.codec = VideoCodec::H264;
            ok = InitMp4SinkWriter(VideoCodec::H264);
        }
    } else {
        ok = InitMkvHardwareMft(m_cfg.codec);
        if (!ok && m_cfg.codec == VideoCodec::HEVC) {
            CSLOG_WARN("HEVC hardware encoder unavailable for MKV; falling back to H.264.");
            m_cfg.codec = VideoCodec::H264;
            ok = InitMkvHardwareMft(VideoCodec::H264);
        }
    }

    m_open = ok;
    if (ok) {
        CSLOG_INFO("Video encoder started: %s (%ux%u @ %u fps, %u Mbps, %d audio tracks, container=%s)",
                  m_activeEncoderName.c_str(), m_cfg.width, m_cfg.height, m_cfg.fps,
                  m_cfg.bitrateMbps, m_cfg.audioTracks,
                  m_cfg.container == VideoContainer::MP4 ? "MP4" : "MKV");
    }
    return ok;
}

bool MediaFoundationEncoder::AllocateNv12SurfacePool() {
    m_nv12Pool.clear();
    m_nv12Pool.reserve(kPoolSize);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = m_cfg.width;
    td.Height = m_cfg.height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = 0;

    for (size_t i = 0; i < kPoolSize; ++i) {
        ComPtr<ID3D11Texture2D> tex;
        HRESULT hr = m_d3d11Dev->CreateTexture2D(&td, nullptr, &tex);
        if (FAILED(hr)) {
            td.BindFlags = 0;
            hr = m_d3d11Dev->CreateTexture2D(&td, nullptr, &tex);
        }
        if (FAILED(hr) || !tex) {
            CSLOG_ERROR("Failed to allocate NV12 encoder pool texture: 0x%08lX", hr);
            return false;
        }
        m_nv12Pool.push_back(std::move(tex));
    }
    return true;
}

bool MediaFoundationEncoder::InitMp4SinkWriter(VideoCodec codec) {
    m_sinkWriter.Reset();

    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 5))) return false;
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, m_dxgiMgr.Get());
    attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

    HRESULT hr = MFCreateSinkWriterFromURL(m_cfg.outputPath.wstring().c_str(), nullptr, attrs.Get(), &m_sinkWriter);
    if (FAILED(hr) || !m_sinkWriter) {
        CSLOG_ERROR("MP4 MFCreateSinkWriterFromURL failed: 0x%08lX", hr);
        return false;
    }

    // Video output media type
    ComPtr<IMFMediaType> outVid;
    if (FAILED(MFCreateMediaType(&outVid))) return false;
    outVid->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outVid->SetGUID(MF_MT_SUBTYPE, codec == VideoCodec::HEVC ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    outVid->SetUINT32(MF_MT_AVG_BITRATE, m_cfg.bitrateMbps * 1000000u);
    outVid->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(outVid.Get(), MF_MT_FRAME_SIZE, m_cfg.width, m_cfg.height);
    MFSetAttributeRatio(outVid.Get(), MF_MT_FRAME_RATE, m_cfg.fps, 1);
    MFSetAttributeRatio(outVid.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    outVid->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    outVid->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    if (codec == VideoCodec::H264) {
        outVid->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    }

    hr = m_sinkWriter->AddStream(outVid.Get(), &m_videoStreamIdx);
    if (FAILED(hr)) {
        CSLOG_WARN("MP4 AddStream(Video %s) failed: 0x%08lX",
                  codec == VideoCodec::HEVC ? "HEVC" : "H264", hr);
        m_sinkWriter.Reset();
        return false;
    }

    // Video input media type (Zero-Copy NV12 from D3D12 Compute Shader)
    ComPtr<IMFMediaType> inVid;
    if (FAILED(MFCreateMediaType(&inVid))) return false;
    inVid->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inVid->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    inVid->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(inVid.Get(), MF_MT_FRAME_SIZE, m_cfg.width, m_cfg.height);
    MFSetAttributeRatio(inVid.Get(), MF_MT_FRAME_RATE, m_cfg.fps, 1);
    MFSetAttributeRatio(inVid.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    inVid->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    inVid->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);

    ComPtr<IMFAttributes> encParams;
    MFCreateAttributes(&encParams, 6);
    if (encParams) {
        const uint32_t meanBps = m_cfg.bitrateMbps * 1000000u;
        const uint32_t maxBps  = (m_cfg.bitrateMbps * 3u / 2u) * 1000000u;
        encParams->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_UnconstrainedVBR);
        encParams->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, meanBps);
        encParams->SetUINT32(CODECAPI_AVEncCommonMaxBitRate, maxBps);
        encParams->SetUINT32(CODECAPI_AVEncMPVGOPSize, m_cfg.fps * 2);
        encParams->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    }

    hr = m_sinkWriter->SetInputMediaType(m_videoStreamIdx, inVid.Get(), encParams.Get());
    if (FAILED(hr)) {
        // Retry without optional CodecAPI attributes (some hardware MFTs prefer default rate control)
        hr = m_sinkWriter->SetInputMediaType(m_videoStreamIdx, inVid.Get(), nullptr);
    }
    if (FAILED(hr)) {
        CSLOG_WARN("MP4 SetInputMediaType(NV12) failed: 0x%08lX", hr);
        m_sinkWriter.Reset();
        return false;
    }

    // Audio streams (1 or 2 independent AAC streams for single-track or Discord multitrack)
    const int mfBps = ClampMfAacBps(m_cfg.audioBitrateKbps);
    for (int t = 0; t < std::min(m_cfg.audioTracks, 2); ++t) {
        ComPtr<IMFMediaType> outAud;
        if (FAILED(MFCreateMediaType(&outAud))) return false;
        outAud->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        outAud->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        outAud->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        outAud->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, m_cfg.audioSampleRate);
        outAud->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, m_cfg.audioChannels);
        outAud->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(mfBps / 8));
        outAud->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        outAud->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);

        hr = m_sinkWriter->AddStream(outAud.Get(), &m_audioStreamIdx[t]);
        if (FAILED(hr)) {
            CSLOG_ERROR("MP4 AddStream(Audio #%d) failed: 0x%08lX", t, hr);
            m_sinkWriter.Reset();
            return false;
        }

        ComPtr<IMFMediaType> inAud;
        if (FAILED(MFCreateMediaType(&inAud))) return false;
        inAud->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inAud->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        inAud->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        inAud->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, m_cfg.audioSampleRate);
        inAud->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, m_cfg.audioChannels);
        inAud->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, m_cfg.audioChannels * 2);
        inAud->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, m_cfg.audioSampleRate * m_cfg.audioChannels * 2);

        hr = m_sinkWriter->SetInputMediaType(m_audioStreamIdx[t], inAud.Get(), nullptr);
        if (FAILED(hr)) {
            CSLOG_ERROR("MP4 SetInputMediaType(Audio #%d) failed: 0x%08lX", t, hr);
            m_sinkWriter.Reset();
            return false;
        }
    }

    hr = m_sinkWriter->BeginWriting();
    if (FAILED(hr)) {
        CSLOG_ERROR("MP4 BeginWriting failed: 0x%08lX", hr);
        m_sinkWriter.Reset();
        return false;
    }

    m_hwAccelerated = true;
    m_activeEncoderName = (codec == VideoCodec::HEVC) ? "MF GPU HEVC (.mp4)" : "MF GPU H.264 (.mp4)";
    return true;
}

bool MediaFoundationEncoder::InitMkvHardwareMft(VideoCodec codec) {
    m_videoMft.Reset();
    m_mftEventGen.Reset();
    m_mftIsAsync = false;
    m_mftNeedInputTokens = 0;
    m_mftDrainComplete = false;
    m_mftInputPtsQueue.clear();
    m_mftOutputCount = 0;
    m_lastMkvVideoTsMs = -1;

    const GUID subtype = (codec == VideoCodec::HEVC) ? MFVideoFormat_HEVC : MFVideoFormat_H264;
    MFT_REGISTER_TYPE_INFO outInfo{ MFMediaType_Video, subtype };

    // First look for hardware GPU MFT, then fall back to synchronous MFT
    UINT32 enumPasses[2] = {
        MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER
    };

    std::string chosenName;
    bool chosenHw = false;

    for (int pass = 0; pass < 2 && !m_videoMft; ++pass) {
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, enumPasses[pass], nullptr, &outInfo, &activates, &count);
        if (FAILED(hr) || count == 0 || !activates) continue;

        for (UINT32 i = 0; i < count && !m_videoMft; ++i) {
            ComPtr<IMFTransform> candidate;
            if (FAILED(activates[i]->ActivateObject(IID_PPV_ARGS(&candidate))) || !candidate) continue;

            // Unlock Async MFT if needed (AMD AMF / NVIDIA NVENC / Intel QSV are Async MFTs)
            ComPtr<IMFAttributes> mftAttrs;
            bool isAsync = false;
            if (SUCCEEDED(candidate->GetAttributes(&mftAttrs)) && mftAttrs) {
                UINT32 asyncFlag = 0;
                if (SUCCEEDED(mftAttrs->GetUINT32(MF_TRANSFORM_ASYNC, &asyncFlag)) && asyncFlag != 0) {
                    mftAttrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
                    isAsync = true;
                }
            }

            // Bind DXGI Device Manager for Zero-Copy GPU NV12 surfaces
            candidate->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                      reinterpret_cast<ULONG_PTR>(m_dxgiMgr.Get()));

            ComPtr<IMFMediaType> outType;
            MFCreateMediaType(&outType);
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            outType->SetGUID(MF_MT_SUBTYPE, subtype);
            outType->SetUINT32(MF_MT_AVG_BITRATE, m_cfg.bitrateMbps * 1000000u);
            outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, m_cfg.width, m_cfg.height);
            MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, m_cfg.fps, 1);
            MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            if (codec == VideoCodec::H264) {
                outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
            }

            if (FAILED(candidate->SetOutputType(0, outType.Get(), 0))) continue;

            ComPtr<IMFMediaType> inType;
            MFCreateMediaType(&inType);
            inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, m_cfg.width, m_cfg.height);
            MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, m_cfg.fps, 1);
            MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            inType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);

            if (FAILED(candidate->SetInputType(0, inType.Get(), 0))) continue;

            if (isAsync) {
                if (FAILED(candidate.As(&m_mftEventGen)) || !m_mftEventGen) continue;
            }

            LPWSTR nameW = nullptr;
            UINT32 nameLen = 0;
            if (SUCCEEDED(activates[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &nameW, &nameLen)) && nameW) {
                chosenName = WideToUtf8(nameW);
                CoTaskMemFree(nameW);
            } else {
                chosenName = (pass == 0) ? "Hardware MFT" : "Software MFT";
            }

            m_videoMft = candidate;
            m_mftIsAsync = isAsync;
            chosenHw = (pass == 0);
        }

        for (UINT32 i = 0; i < count; ++i) {
            if (activates[i]) activates[i]->Release();
        }
        CoTaskMemFree(activates);
    }

    if (!m_videoMft) {
        CSLOG_ERROR("MKV: No usable video encoder MFT found.");
        return false;
    }

    MFT_OUTPUT_STREAM_INFO outStreamInfo{};
    if (SUCCEEDED(m_videoMft->GetOutputStreamInfo(0, &outStreamInfo))) {
        m_mftProvidesSamples = ((outStreamInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0) ||
                               ((outStreamInfo.dwFlags & MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES) != 0);
    }

    // Configure keyframe interval & low latency if supported
    static constexpr GUID kIidCodecApi = {
        0x901db4c7u, 0x31ceu, 0x41a2u, {0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda}
    };
    ComPtr<ICodecAPI> codecApi;
    if (SUCCEEDED(m_videoMft->QueryInterface(kIidCodecApi, reinterpret_cast<void**>(codecApi.GetAddressOf()))) && codecApi) {
        VARIANT v{};
        v.vt = VT_UI4;
        v.ulVal = m_cfg.fps * 2;
        codecApi->SetValue(&CODECAPI_AVEncMPVGOPSize, &v);
        v.ulVal = 0;
        codecApi->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &v);
        v.ulVal = m_cfg.bitrateMbps * 1000000u;
        codecApi->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &v);
        v.vt = VT_BOOL;
        v.boolVal = VARIANT_TRUE;
        codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &v);
    }

    m_videoMft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    m_videoMft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    MkvMuxer::Config mkvCfg{};
    mkvCfg.hasVideo = true;
    mkvCfg.videoCodec = codec;
    mkvCfg.width = m_cfg.width;
    mkvCfg.height = m_cfg.height;
    mkvCfg.fps = m_cfg.fps;
    mkvCfg.audioTrackCount = std::clamp(m_cfg.audioTracks, 0, 2);
    mkvCfg.audioSampleRate = m_cfg.audioSampleRate;
    mkvCfg.audioChannels = m_cfg.audioChannels;
    mkvCfg.track0Name = m_cfg.track0Name;
    mkvCfg.track1Name = m_cfg.track1Name;

    if (!m_mkvMuxer.Open(m_cfg.outputPath, mkvCfg)) {
        CSLOG_ERROR("MKV: Failed to open output file.");
        m_videoMft.Reset();
        return false;
    }

    m_hwAccelerated = chosenHw;
    m_activeEncoderName = chosenName + " (.mkv)";
    return true;
}

bool MediaFoundationEncoder::SubmitGpuNv12Frame(const ConvertedNv12Frame& nv12,
                                                int64_t timestampHns,
                                                int64_t durationHns) {
    auto* sharedNv12Tex = static_cast<ID3D11Texture2D*>(nv12.nativeSurface);
    auto* waitFence     = static_cast<ID3D11Fence*>(nv12.syncFence);
    const uint64_t waitFenceValue = nv12.syncFenceValue;

    std::lock_guard<std::mutex> lock(m_writeMutex);
    if (!m_open || !sharedNv12Tex || m_nv12Pool.empty()) return false;

    // Synchronize D3D11 queue to D3D12 ColorConverter shared fence on the GPU (zero CPU stall!)
    if (m_d3d11Ctx4 && waitFence && waitFenceValue > 0) {
        m_d3d11Ctx4->Wait(waitFence, waitFenceValue);
    }

    ID3D11Texture2D* poolSurf = m_nv12Pool[m_poolIdx].Get();
    m_poolIdx = (m_poolIdx + 1) % m_nv12Pool.size();
    m_d3d11Ctx->CopyResource(poolSurf, sharedNv12Tex);
    // Flush D3D11 queue immediately so CopyResource executes before ColorConverter recycles the slot
    m_d3d11Ctx->Flush();

    ComPtr<IMFMediaBuffer> dxgiBuf;
    HRESULT hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), poolSurf, 0, FALSE, &dxgiBuf);
    if (FAILED(hr) || !dxgiBuf) return false;

    // Set exact NV12 buffer length for MF transforms that query GetCurrentLength
    ComPtr<IMF2DBuffer> buf2d;
    if (SUCCEEDED(dxgiBuf.As(&buf2d)) && buf2d) {
        DWORD len = 0;
        if (SUCCEEDED(buf2d->GetContiguousLength(&len)) && len > 0) {
            dxgiBuf->SetCurrentLength(len);
        }
    }

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(dxgiBuf.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durationHns);

    if (m_cfg.container == VideoContainer::MP4) {
        hr = m_sinkWriter->WriteSample(m_videoStreamIdx, sample.Get());
        if (SUCCEEDED(hr)) {
            // Track realistic bitrate estimate (exact file size is also queried via disk stats if desired)
            const uint64_t estFrameBytes = static_cast<uint64_t>(
                (static_cast<double>(m_cfg.bitrateMbps) * 1000000.0 / 8.0) / static_cast<double>(m_cfg.fps));
            m_bytesEstimate.fetch_add(estFrameBytes, std::memory_order_relaxed);
            return true;
        }
        return false;
    } else {
        return SubmitVideoSampleToMft(sample.Get());
    }
}

void MediaFoundationEncoder::PumpAsyncMftEvents() {
    if (!m_mftIsAsync || !m_mftEventGen) return;
    for (int i = 0; i < 32; ++i) {
        ComPtr<IMFMediaEvent> ev;
        HRESULT hr = m_mftEventGen->GetEvent(MF_EVENT_FLAG_NO_WAIT, &ev);
        if (hr == MF_E_NO_EVENTS_AVAILABLE || FAILED(hr) || !ev) {
            break;
        }
        MediaEventType met = MEUnknown;
        ev->GetType(&met);
        if (met == METransformNeedInput) {
            ++m_mftNeedInputTokens;
        } else if (met == METransformHaveOutput) {
            PullOneMftOutput();
        } else if (met == METransformDrainComplete) {
            m_mftDrainComplete = true;
        }
    }
}

bool MediaFoundationEncoder::SubmitVideoSampleToMft(IMFSample* sample) {
    if (!m_videoMft || !sample) return false;

    LONGLONG inputPtsHns = 0;
    sample->GetSampleTime(&inputPtsHns);

    if (m_mftIsAsync && m_mftEventGen) {
        // Strict Async MFT protocol: wait briefly (non-blocking) for METransformNeedInput,
        // servicing any METransformHaveOutput events immediately along the way.
        for (int waitMs = 0; waitMs < 40 && m_mftNeedInputTokens == 0; ++waitMs) {
            PumpAsyncMftEvents();
            if (m_mftNeedInputTokens > 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (m_mftNeedInputTokens <= 0) {
            return false; // Encoder busy; drop this frame rather than blocking
        }
        --m_mftNeedInputTokens;
        HRESULT hr = m_videoMft->ProcessInput(0, sample, 0);
        if (SUCCEEDED(hr)) {
            m_mftInputPtsQueue.push_back(inputPtsHns);
        }
        PumpAsyncMftEvents();
        return SUCCEEDED(hr);
    } else {
        HRESULT hr = m_videoMft->ProcessInput(0, sample, 0);
        if (hr == MF_E_NOTACCEPTING) {
            DrainMftOutputs(false);
            hr = m_videoMft->ProcessInput(0, sample, 0);
        }
        if (SUCCEEDED(hr)) {
            m_mftInputPtsQueue.push_back(inputPtsHns);
        }
        DrainMftOutputs(false);
        return SUCCEEDED(hr);
    }
}

bool MediaFoundationEncoder::PullOneMftOutput() {
    if (!m_videoMft) return false;

    MFT_OUTPUT_DATA_BUFFER outBuf{};
    outBuf.dwStreamID = 0;

    ComPtr<IMFSample> allocSample;
    if (!m_mftProvidesSamples) {
        MFT_OUTPUT_STREAM_INFO info{};
        m_videoMft->GetOutputStreamInfo(0, &info);
        DWORD cbSize = info.cbSize > 0 ? info.cbSize : (m_cfg.width * m_cfg.height);
        ComPtr<IMFMediaBuffer> buf;
        if (SUCCEEDED(MFCreateMemoryBuffer(cbSize, &buf)) && SUCCEEDED(MFCreateSample(&allocSample))) {
            allocSample->AddBuffer(buf.Get());
            outBuf.pSample = allocSample.Get();
        }
    }

    DWORD status = 0;
    HRESULT hr = m_videoMft->ProcessOutput(0, 1, &outBuf, &status);
    if (outBuf.pEvents) {
        outBuf.pEvents->Release();
    }
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        ComPtr<IMFMediaType> newType;
        if (SUCCEEDED(m_videoMft->GetOutputAvailableType(0, 0, &newType)) && newType) {
            m_videoMft->SetOutputType(0, newType.Get(), 0);
        }
        return true;
    }
    if (FAILED(hr) || !outBuf.pSample) {
        return false;
    }

    ComPtr<IMFSample> produced;
    if (m_mftProvidesSamples) {
        produced.Attach(outBuf.pSample);
    } else {
        produced = allocSample;
    }

    LONGLONG sampleTime = 0;
    const HRESULT tsHr = produced->GetSampleTime(&sampleTime);
    int64_t queuedPtsHns = -1;
    if (!m_mftInputPtsQueue.empty()) {
        queuedPtsHns = m_mftInputPtsQueue.front();
        m_mftInputPtsQueue.pop_front();
    }
    // Many hardware Async MFTs omit or zero output sampleTime; fall back to our authoritative CFR input PTS FIFO.
    if (FAILED(tsHr) || (m_mftOutputCount > 0 && sampleTime == 0 && queuedPtsHns > 0)) {
        if (queuedPtsHns >= 0) {
            sampleTime = queuedPtsHns;
        }
    }
    int64_t tsMs = sampleTime / 10000LL;
    if (tsMs < 0) tsMs = 0;
    if (m_lastMkvVideoTsMs >= 0 && tsMs <= m_lastMkvVideoTsMs) {
        tsMs = m_lastMkvVideoTsMs + std::max<int64_t>(1, 1000 / std::max<uint32_t>(15, m_cfg.fps));
    }
    m_lastMkvVideoTsMs = tsMs;
    ++m_mftOutputCount;

    UINT32 cleanPoint = 0;
    produced->GetUINT32(MFSampleExtension_CleanPoint, &cleanPoint);

    ComPtr<IMFMediaBuffer> flatBuf;
    if (SUCCEEDED(produced->ConvertToContiguousBuffer(&flatBuf)) && flatBuf) {
        BYTE* ptr = nullptr;
        DWORD len = 0;
        if (SUCCEEDED(flatBuf->Lock(&ptr, nullptr, &len)) && ptr && len > 0) {
            m_mkvMuxer.WriteVideoAnnexB(ptr, len, tsMs, cleanPoint != 0);
            m_bytesEstimate.store(m_mkvMuxer.BytesWritten(), std::memory_order_relaxed);
            flatBuf->Unlock();
        }
    }
    return true;
}

void MediaFoundationEncoder::DrainMftOutputs(bool drainAll) {
    if (!m_videoMft) return;

    if (m_mftIsAsync && m_mftEventGen) {
        if (!drainAll) {
            PumpAsyncMftEvents();
            return;
        }
        // Bounded non-blocking drain loop (max ~800ms) so Finalize never deadlocks
        for (int iter = 0; iter < 400 && !m_mftDrainComplete; ++iter) {
            PumpAsyncMftEvents();
            if (m_mftDrainComplete) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return;
    }

    for (int iter = 0; iter < (drainAll ? 64 : 8); ++iter) {
        if (!PullOneMftOutput()) break;
    }
}

bool MediaFoundationEncoder::SubmitAudioFloatBlock(int trackIndex, const float* interleaved,
                                                   size_t frameCount, int64_t timestampHns) {
    std::lock_guard<std::mutex> lock(m_writeMutex);
    if (!m_open || !interleaved || frameCount == 0) return false;
    if (trackIndex < 0 || trackIndex >= m_cfg.audioTracks) return false;

    if (m_cfg.container == VideoContainer::MKV) {
        bool ok = m_mkvMuxer.WriteAudioFloat(trackIndex, interleaved, frameCount, timestampHns / 10000LL);
        m_bytesEstimate.store(m_mkvMuxer.BytesWritten(), std::memory_order_relaxed);
        return ok;
    }

    if (!m_sinkWriter) return false;
    const size_t totalSamples = frameCount * m_cfg.audioChannels;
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

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(static_cast<int64_t>((frameCount * 10000000ULL) / m_cfg.audioSampleRate));

    return SUCCEEDED(m_sinkWriter->WriteSample(m_audioStreamIdx[trackIndex], sample.Get()));
}

void MediaFoundationEncoder::Finalize() {
    std::lock_guard<std::mutex> lock(m_writeMutex);
    if (m_sinkWriter) {
        m_sinkWriter->Finalize();
        m_sinkWriter.Reset();
    }
    if (m_videoMft) {
        m_videoMft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        m_videoMft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        DrainMftOutputs(true);
        m_mftEventGen.Reset();
        m_videoMft.Reset();
    }
    m_mkvMuxer.Close();
    m_nv12Pool.clear();
    m_dxgiMgr.Reset();
    m_open = false;
}

} // namespace camscreen
