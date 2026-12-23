#include "platform/windows/WinGraphicsBackend.h"
#include "core/Logger.h"
#include "platform/windows/D3D12VideoProbe.h"
#include "resource.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>

namespace camscreen {

namespace {

void WinImGuiSrvAlloc(ImGui_ImplDX12_InitInfo* info,
                      D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                      D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
    auto* ctx = static_cast<D3D12Context*>(info->UserData);
    DescriptorHandle h = ctx->AllocateDescriptor();
    *outCpu = h.cpu;
    *outGpu = h.gpu;
}

void WinImGuiSrvFree(ImGui_ImplDX12_InitInfo* info,
                     D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                     D3D12_GPU_DESCRIPTOR_HANDLE) {
    auto* ctx = static_cast<D3D12Context*>(info->UserData);
    if (!ctx || !ctx->SrvHeap()) return;
    SIZE_T base = ctx->SrvHeap()->GetCPUDescriptorHandleForHeapStart().ptr;
    UINT inc = ctx->Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (cpu.ptr >= base && inc > 0) {
        DescriptorHandle h{};
        h.index = static_cast<uint32_t>((cpu.ptr - base) / inc);
        ctx->FreeDescriptor(h);
    }
}

} // namespace

WinGraphicsBackend::~WinGraphicsBackend() {
    Shutdown();
}

bool WinGraphicsBackend::Initialize(int width, int height, const std::string& titleUtf8, WindowEventCallbacks cb) {
    WindowCallbacks wcb{};
    wcb.onResize         = std::move(cb.onResize);
    wcb.onDpiChanged     = std::move(cb.onDpiChanged);
    wcb.onCloseRequested = std::move(cb.onCloseRequested);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    std::wstring titleW = Utf8ToWide(titleUtf8);
    if (!m_window.Create(hInst, width, height, titleW.c_str(), std::move(wcb))) {
        return false;
    }

    if (!m_d3d12.Initialize(m_window.Handle(), m_window.Width(), m_window.Height())) {
        return false;
    }

    m_d3d12.LoadIconTexture(hInst, IDI_APP_ICON, 64);
    m_metrics.Start(m_d3d12.Adapter());
    return true;
}

void WinGraphicsBackend::Shutdown() {
    m_converter.Shutdown();
    m_metrics.Stop();
    ShutdownImGuiBackend();
    m_d3d12.Shutdown();
    m_window.Destroy();
}

bool WinGraphicsBackend::InitImGuiBackend() {
    if (m_imguiInit) return true;
    if (!ImGui_ImplWin32_Init(m_window.Handle())) {
        CSLOG_ERROR("ImGui_ImplWin32_Init failed.");
        return false;
    }

    ImGui_ImplDX12_InitInfo initInfo{};
    initInfo.Device               = m_d3d12.Device();
    initInfo.CommandQueue         = m_d3d12.CommandQueue();
    initInfo.NumFramesInFlight    = static_cast<int>(D3D12Context::kNumBackBuffers);
    initInfo.RTVFormat            = DXGI_FORMAT_R8G8B8A8_UNORM;
    initInfo.DSVFormat            = DXGI_FORMAT_UNKNOWN;
    initInfo.SrvDescriptorHeap    = m_d3d12.SrvHeap();
    initInfo.SrvDescriptorAllocFn = WinImGuiSrvAlloc;
    initInfo.SrvDescriptorFreeFn  = WinImGuiSrvFree;
    initInfo.UserData             = &m_d3d12;

    if (!ImGui_ImplDX12_Init(&initInfo)) {
        CSLOG_ERROR("ImGui_ImplDX12_Init failed.");
        ImGui_ImplWin32_Shutdown();
        return false;
    }
    m_imguiInit = true;
    return true;
}

void WinGraphicsBackend::ShutdownImGuiBackend() {
    if (!m_imguiInit) return;
    m_d3d12.WaitForGpu();
    ImGui_ImplDX12_Shutdown();
    ImGui_ImplWin32_Shutdown();
    m_imguiInit = false;
}

void WinGraphicsBackend::NewImGuiFrame() {
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
}

void WinGraphicsBackend::RebuildImGuiFontTexture() {
    if (!m_imguiInit) return;
    m_d3d12.WaitForGpu();
    ImGui_ImplDX12_InvalidateDeviceObjects();
    ImGui_ImplDX12_CreateDeviceObjects();
}

void WinGraphicsBackend::WaitForPreviewFence(const CapturedFrameView& frame) {
    if (frame.syncFence && frame.syncFenceValue > 0 && m_d3d12.CommandQueue()) {
        m_d3d12.CommandQueue()->Wait(static_cast<ID3D12Fence*>(frame.syncFence), frame.syncFenceValue);
    }
}

void WinGraphicsBackend::RenderImGuiDrawData() {
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), m_d3d12.CommandList());
}

bool WinGraphicsBackend::RecoverDevice() {
    m_converter.Shutdown();
    m_metrics.Stop();
    ShutdownImGuiBackend();

    if (!m_d3d12.RecoverDevice(m_window.Handle(), m_window.Width(), m_window.Height())) {
        return false;
    }
    m_d3d12.LoadIconTexture(GetModuleHandleW(nullptr), IDI_APP_ICON, 64);
    if (!InitImGuiBackend()) return false;
    m_metrics.Start(m_d3d12.Adapter());
    return true;
}

uint64_t WinGraphicsBackend::AppIconTextureId() const {
    auto srv = m_d3d12.GetAppIconSrv();
    return srv.IsValid() ? static_cast<uint64_t>(srv.gpu.ptr) : 0;
}

bool WinGraphicsBackend::InitColorConverter(uint32_t dstWidth, uint32_t dstHeight, void* interopDevice) {
    auto* d3d11Dev = static_cast<ID3D11Device*>(interopDevice);
    return m_converter.Initialize(&m_d3d12, d3d11Dev, dstWidth, dstHeight);
}

bool WinGraphicsBackend::ConvertFrameToNv12(const CapturedFrameView& srcFrame,
                                            const CropUvRect& crop,
                                            ConvertedNv12Frame& outNv12) {
    auto* srcTex    = static_cast<ID3D12Resource*>(srcFrame.gpuResource);
    auto* waitFence = static_cast<ID3D12Fence*>(srcFrame.syncFence);
    ID3D11Texture2D* sharedNv12 = nullptr;
    uint64_t signalVal = 0;
    if (!m_converter.Convert(srcTex, D3D12_RESOURCE_STATE_COMMON, crop,
                             waitFence, srcFrame.syncFenceValue, sharedNv12, signalVal)) {
        return false;
    }

    outNv12.nativeSurface  = sharedNv12;
    outNv12.syncFence      = m_converter.GetSharedD3D11Fence();
    outNv12.syncFenceValue = signalVal;
    outNv12.width          = m_converter.OutputWidth();
    outNv12.height         = m_converter.OutputHeight();
    return true;
}

GpuVideoCapabilities WinGraphicsBackend::ProbeVideoCapabilities() {
    return D3D12VideoProbe::Probe(m_d3d12.Device());
}

} // namespace camscreen
