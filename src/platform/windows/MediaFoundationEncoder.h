#pragma once

#include "encoder/MkvMuxer.h"
#include "platform/IVideoEncoder.h"
#include "platform/windows/WinCompat.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace camscreen {

class MediaFoundationEncoder final : public IVideoEncoder {
public:
    MediaFoundationEncoder() = default;
    ~MediaFoundationEncoder() override;

    bool Initialize(IGraphicsBackend* gfx, IScreenCapture* capture, const VideoEncoderConfig& cfg) override;
    bool SubmitGpuNv12Frame(const ConvertedNv12Frame& nv12,
                            int64_t timestampHns,
                            int64_t durationHns) override;
    bool SubmitAudioFloatBlock(int trackIndex, const float* interleaved,
                               size_t frameCount, int64_t timestampHns) override;
    void Finalize() override;

    bool IsOpen() const override { return m_open; }
    bool IsHardwareAccelerated() const override { return m_hwAccelerated; }
    std::string ActiveEncoderName() const override { return m_activeEncoderName; }
    uint64_t EncodedBytesEstimate() const override { return m_bytesEstimate.load(std::memory_order_relaxed); }

private:
    bool InitMp4SinkWriter(VideoCodec codec);
    bool InitMkvHardwareMft(VideoCodec codec);
    bool AllocateNv12SurfacePool();
    bool SubmitVideoSampleToMft(IMFSample* sample);
    void PumpAsyncMftEvents();
    bool PullOneMftOutput();
    void DrainMftOutputs(bool drainAll);

    VideoEncoderConfig m_cfg{};
    bool m_open = false;
    bool m_hwAccelerated = false;
    std::string m_activeEncoderName;

    ID3D11Device*         m_d3d11Dev = nullptr;
    ID3D11DeviceContext*  m_d3d11Ctx = nullptr;
    ID3D11DeviceContext4* m_d3d11Ctx4 = nullptr;

    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> m_dxgiMgr;
    UINT m_dxgiResetToken = 0;

    static constexpr size_t kPoolSize = 6;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Texture2D>> m_nv12Pool;
    size_t m_poolIdx = 0;

    Microsoft::WRL::ComPtr<IMFSinkWriter> m_sinkWriter;
    DWORD m_videoStreamIdx = 0;
    DWORD m_audioStreamIdx[2]{0, 0};

    Microsoft::WRL::ComPtr<IMFTransform>           m_videoMft;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> m_mftEventGen;
    bool m_mftIsAsync = false;
    int  m_mftNeedInputTokens = 0;
    bool m_mftDrainComplete = false;
    bool m_mftProvidesSamples = false;
    std::deque<int64_t> m_mftInputPtsQueue;
    uint64_t m_mftOutputCount = 0;
    int64_t  m_lastMkvVideoTsMs = -1;
    MkvMuxer m_mkvMuxer;

    std::mutex m_writeMutex;
    std::atomic<uint64_t> m_bytesEstimate{0};
};

} // namespace camscreen
