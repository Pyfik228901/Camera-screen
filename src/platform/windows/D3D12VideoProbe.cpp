#include "platform/windows/D3D12VideoProbe.h"
#include "core/Logger.h"

#include <d3d12video.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

namespace camscreen {

using Microsoft::WRL::ComPtr;

namespace {

bool ProbeMfHardwareEncoder(const GUID& subtype, std::string& outName) {
    MFT_REGISTER_TYPE_INFO outInfo{};
    outInfo.guidMajorType = MFMediaType_Video;
    outInfo.guidSubtype = subtype;

    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFTEnumEx(
        MFT_CATEGORY_VIDEO_ENCODER,
        MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
        nullptr,
        &outInfo,
        &activates,
        &count);

    bool found = false;
    if (SUCCEEDED(hr) && count > 0 && activates) {
        LPWSTR nameW = nullptr;
        UINT32 len = 0;
        if (SUCCEEDED(activates[0]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &nameW, &len)) && nameW) {
            outName = WideToUtf8(nameW);
            CoTaskMemFree(nameW);
        } else {
            outName = "Hardware GPU Encoder";
        }
        found = true;
        for (UINT32 i = 0; i < count; ++i) {
            if (activates[i]) activates[i]->Release();
        }
        CoTaskMemFree(activates);
    }
    return found;
}

} // namespace

GpuVideoCapabilities D3D12VideoProbe::Probe(ID3D12Device* d3d12Device) {
    GpuVideoCapabilities caps{};

    if (d3d12Device) {
        struct FeatureDataVideoEncoderCodecAbi {
            UINT NodeIndex;
            D3D12_VIDEO_ENCODER_CODEC Codec;
            BOOL IsSupported;
        };
        ComPtr<ID3D12VideoDevice3> videoDev3;
        if (SUCCEEDED(d3d12Device->QueryInterface(IID_PPV_ARGS(&videoDev3))) && videoDev3) {
            FeatureDataVideoEncoderCodecAbi h264Feat{};
            h264Feat.NodeIndex = 0;
            h264Feat.Codec = D3D12_VIDEO_ENCODER_CODEC_H264;
            if (SUCCEEDED(videoDev3->CheckFeatureSupport(
                    D3D12_FEATURE_VIDEO_ENCODER_CODEC, &h264Feat, sizeof(h264Feat)))) {
                caps.supportsD3D12VideoApi = (h264Feat.IsSupported != FALSE);
            }
        }
    }

    caps.hwH264 = ProbeMfHardwareEncoder(MFVideoFormat_H264, caps.h264EncoderName);
    caps.hwHevc = ProbeMfHardwareEncoder(MFVideoFormat_HEVC, caps.hevcEncoderName);

    if (caps.h264EncoderName.empty()) caps.h264EncoderName = "Microsoft H.264 Encoder";
    if (caps.hevcEncoderName.empty()) caps.hevcEncoderName = "HEVC недоступен";
    caps.apiSummary = caps.supportsD3D12VideoApi ? "DX12 Video + MF GPU" : "MF GPU (Zero-Copy DX12->NV12)";

    CSLOG_INFO("GPU Video Capabilities: D3D12VideoEnc=%d | MF HW(H264=%d [%s], HEVC=%d [%s])",
              caps.supportsD3D12VideoApi ? 1 : 0,
              caps.hwH264 ? 1 : 0, caps.h264EncoderName.c_str(),
              caps.hwHevc ? 1 : 0, caps.hevcEncoderName.c_str());
    return caps;
}

} // namespace camscreen
