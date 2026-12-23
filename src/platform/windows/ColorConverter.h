#pragma once

#include "platform/Types.h"
#include "platform/windows/WinCompat.h"
#include <wrl/client.h>
#include <cstdint>

namespace camscreen {

class D3D12Context;

// Zero-Copy DirectX 12 Compute Shader BGRA -> NV12 color converter and scaler.
// Converts a GPU BGRA texture directly into a shared D3D12 <-> D3D11 NV12 texture
// with zero CPU frame readbacks, synchronized via a shared GPU fence.
class ColorConverter {
public:
    ColorConverter() = default;
    ~ColorConverter();

    bool Initialize(D3D12Context* d3d12, ID3D11Device* d3d11Device,
                    uint32_t dstWidth, uint32_t dstHeight);
    void Shutdown();

    // Runs D3D12 Compute Shader (crop + scale + BGRA -> BT.709 NV12) and copies planes
    // into a double-buffered shared D3D12/D3D11 NV12 texture.
    // Returns the active shared D3D11 NV12 texture and fence value signaled on completion.
    bool Convert(ID3D12Resource* srcBgraTexture,
                 D3D12_RESOURCE_STATES srcCurrentState,
                 const CropUvRect& crop,
                 ID3D12Fence* waitFence,
                 uint64_t waitFenceValue,
                 ID3D11Texture2D*& outD3D11Nv12,
                 uint64_t& outSignalValue);

    ID3D11Texture2D* GetSharedD3D11Nv12Texture() const { return m_d3d11Nv12Tex[m_activeSlot].Get(); }
    ID3D11Fence*     GetSharedD3D11Fence()       const { return m_d3d11Fence.Get(); }
    ID3D12Fence*     GetSharedD3D12Fence()       const { return m_d3d12Fence.Get(); }

    uint32_t OutputWidth()  const { return m_dstWidth; }
    uint32_t OutputHeight() const { return m_dstHeight; }
    bool     IsSharedNv12Active() const { return m_d3d11Nv12Tex[0] != nullptr; }

    // Wait on CPU only if an external fallback needs direct NV12 readback (normally unused!)
    void WaitGpuComplete(uint64_t fenceValue);

private:
    bool CompilePipeline(ID3D12Device* device);
    bool AllocateTextures(ID3D12Device* d3d12Dev, ID3D11Device* d3d11Dev);

    static constexpr uint32_t kSlots = 2;

    D3D12Context* m_d3d12 = nullptr;
    uint32_t m_dstWidth = 0;
    uint32_t m_dstHeight = 0;

    Microsoft::WRL::ComPtr<ID3D12CommandQueue>        m_computeQueue;
    Microsoft::WRL::ComPtr<ID3D12RootSignature>       m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>       m_pso;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    m_cmdAlloc[kSlots];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_cmdList;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_computeHeap;
    uint32_t m_descSize = 0;

    // Planar compute UAV targets
    Microsoft::WRL::ComPtr<ID3D12Resource> m_yPlaneTex;  // R8_UNORM (W x H)
    Microsoft::WRL::ComPtr<ID3D12Resource> m_uvPlaneTex; // R8G8_UNORM (W/2 x H/2)

    // Double-buffered Zero-Copy shared NV12 surfaces (prevents D3D12/D3D11 cross-API overwrite race)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_d3d11Nv12Tex[kSlots];
    Microsoft::WRL::ComPtr<ID3D12Resource>  m_d3d12Nv12Tex[kSlots];
    uint64_t m_slotFenceVal[kSlots]{ 0, 0 };
    uint32_t m_activeSlot = 0;

    // Shared GPU synchronization fence (D3D12 -> D3D11)
    Microsoft::WRL::ComPtr<ID3D12Fence> m_d3d12Fence;
    Microsoft::WRL::ComPtr<ID3D11Fence> m_d3d11Fence;
    HANDLE m_cpuEvent = nullptr;
    uint64_t m_fenceVal = 1;
};

} // namespace camscreen
