#pragma once

#include "platform/windows/WinCompat.h"
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace verdant {

struct DescriptorHandle {
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    uint32_t index = UINT32_MAX;

    bool IsValid() const { return index != UINT32_MAX; }
};

class D3D12Context {
public:
    static constexpr uint32_t kNumBackBuffers = 3;
    static constexpr uint32_t kSrvHeapCapacity = 128;

    D3D12Context() = default;
    ~D3D12Context();

    bool Initialize(HWND hwnd, uint32_t width, uint32_t height);
    void Shutdown();

    bool Resize(uint32_t width, uint32_t height);

    // Frame rendering lifecycle
    bool BeginFrame(const float clearColor[4]);
    bool EndFrame(bool vsync = true);

    void WaitForGpu();

    // Device lost handling (DXGI_ERROR_DEVICE_REMOVED / DXGI_ERROR_DEVICE_RESET)
    bool IsDeviceLost() const { return m_deviceLost; }
    void MarkDeviceLost() { m_deviceLost = true; }
    bool RecoverDevice(HWND hwnd, uint32_t width, uint32_t height);

    // SRV/UAV/CBV descriptor pool allocation (thread-safe)
    DescriptorHandle AllocateDescriptor();
    void FreeDescriptor(DescriptorHandle handle);
    DescriptorHandle GetDescriptorAt(uint32_t index) const;

    // Upload an embedded Win32 icon resource as a D3D12 RGBA texture for ImGui titlebar
    bool LoadIconTexture(HINSTANCE hInstance, int iconResourceId, int sizePx);
    DescriptorHandle GetAppIconSrv() const { return m_appIconSrv; }

    // Capture current backbuffer into BGRA bytes (used for diagnostics / visual checks)
    bool SaveBackbufferBmp(const std::wstring& path);

    // Accessors
    IDXGIFactory6*               Factory() const { return m_factory.Get(); }
    IDXGIAdapter4*               Adapter() const { return m_adapter.Get(); }
    ID3D12Device*                Device()  const { return m_device.Get(); }
    ID3D12CommandQueue*          CommandQueue() const { return m_commandQueue.Get(); }
    ID3D12GraphicsCommandList*   CommandList()  const { return m_commandList.Get(); }
    ID3D12DescriptorHeap*        SrvHeap()      const { return m_srvHeap.Get(); }
    LUID                         AdapterLuid()  const { return m_adapterLuid; }
    const std::string&           AdapterName()  const { return m_adapterName; }
    uint32_t                     Width()        const { return m_width; }
    uint32_t                     Height()       const { return m_height; }

private:
    bool CreateDeviceAndQueue();
    bool CreateSwapChainAndRtvs(HWND hwnd, uint32_t width, uint32_t height);
    void ReleaseRenderTargets();
    void WaitForFrame(uint32_t frameIndex);

    Microsoft::WRL::ComPtr<IDXGIFactory6>      m_factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter4>      m_adapter;
    Microsoft::WRL::ComPtr<ID3D12Device>       m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_commandQueue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3>    m_swapChain;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    uint32_t m_rtvDescriptorSize = 0;
    uint32_t m_srvDescriptorSize = 0;

    struct FrameResources {
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
        Microsoft::WRL::ComPtr<ID3D12Resource>         backBuffer;
        D3D12_CPU_DESCRIPTOR_HANDLE                    rtvHandle{};
        uint64_t                                       fenceValue = 0;
    };
    std::array<FrameResources, kNumBackBuffers> m_frames{};
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;

    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    HANDLE m_fenceEvent = nullptr;
    uint64_t m_nextFenceValue = 1;

    uint32_t m_currentFrameIndex = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool m_allowTearing = false;
    bool m_deviceLost = false;

    LUID m_adapterLuid{};
    std::string m_adapterName = "DirectX 12 GPU";

    // Free-list for shader-visible descriptor heap
    mutable std::mutex m_descMutex;
    std::vector<bool> m_descUsed;

    // Embedded icon texture for UI titlebar
    Microsoft::WRL::ComPtr<ID3D12Resource> m_appIconTex;
    DescriptorHandle m_appIconSrv{};
};

} // namespace verdant
