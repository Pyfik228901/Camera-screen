#include "platform/windows/D3D12Context.h"
#include "core/Logger.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace verdant {

using Microsoft::WRL::ComPtr;

D3D12Context::~D3D12Context() {
    Shutdown();
}

bool D3D12Context::Initialize(HWND hwnd, uint32_t width, uint32_t height) {
    Shutdown();
    m_deviceLost = false;
    m_descUsed.assign(kSrvHeapCapacity, false);

    if (!CreateDeviceAndQueue()) {
        return false;
    }
    if (!CreateSwapChainAndRtvs(hwnd, std::max(width, 64u), std::max(height, 64u))) {
        return false;
    }

    VLOG_INFO("DirectX 12 initialized on adapter: %s (%ux%u)", m_adapterName.c_str(), m_width, m_height);
    return true;
}

bool D3D12Context::CreateDeviceAndQueue() {
    UINT dxgiFlags = 0;
#if defined(_DEBUG)
    ComPtr<ID3D12Debug> debugController;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController)))) {
        debugController->EnableDebugLayer();
        dxgiFlags |= DXGI_CREATE_FACTORY_DEBUG;
    }
#endif

    HRESULT hr = CreateDXGIFactory2(dxgiFlags, IID_PPV_ARGS(&m_factory));
    if (FAILED(hr)) {
        VLOG_ERROR("CreateDXGIFactory2 failed: 0x%08lX", hr);
        return false;
    }

    BOOL tearing = FALSE;
    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(m_factory.As(&factory5))) {
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
            m_allowTearing = (tearing != FALSE);
        }
    }

    // Prefer the adapter driving the primary display (so DXGI Desktop Duplication & WGC share the same LUID)
    ComPtr<IDXGIAdapter1> chosenAdapter;
    for (UINT i = 0; m_factory->EnumAdapters1(i, &chosenAdapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        chosenAdapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            chosenAdapter.Reset();
            continue;
        }
        // Check if adapter has outputs or supports D3D12
        if (SUCCEEDED(D3D12CreateDevice(chosenAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)))) {
            chosenAdapter.As(&m_adapter);
            m_adapterLuid = desc.AdapterLuid;
            m_adapterName = WideToUtf8(desc.Description);
            break;
        }
        chosenAdapter.Reset();
    }

    if (!m_device) {
        // Fallback to WARP adapter if no hardware adapter succeeded
        ComPtr<IDXGIAdapter> warp;
        if (SUCCEEDED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) {
            hr = D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device));
            if (SUCCEEDED(hr)) {
                warp.As(&m_adapter);
                DXGI_ADAPTER_DESC desc{};
                warp->GetDesc(&desc);
                m_adapterLuid = desc.AdapterLuid;
                m_adapterName = WideToUtf8(desc.Description);
            }
        }
    }

    if (!m_device) {
        VLOG_ERROR("Failed to create ID3D12Device.");
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC qDesc{};
    qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = m_device->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&m_commandQueue));
    if (FAILED(hr)) {
        VLOG_ERROR("CreateCommandQueue failed: 0x%08lX", hr);
        return false;
    }

    // RTV heap
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = kNumBackBuffers;
    rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hr = m_device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&m_rtvHeap));
    if (FAILED(hr)) return false;
    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    // Shader-visible CBV/SRV/UAV heap
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = kSrvHeapCapacity;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = m_device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&m_srvHeap));
    if (FAILED(hr)) return false;
    m_srvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // Command allocators + graphics command list
    for (uint32_t i = 0; i < kNumBackBuffers; ++i) {
        hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_frames[i].allocator));
        if (FAILED(hr)) return false;
        m_frames[i].fenceValue = 0;
    }

    hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator.Get(),
                                     nullptr, IID_PPV_ARGS(&m_commandList));
    if (FAILED(hr)) return false;
    m_commandList->Close();

    hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence));
    if (FAILED(hr)) return false;
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent) return false;
    m_nextFenceValue = 1;

    return true;
}

bool D3D12Context::CreateSwapChainAndRtvs(HWND hwnd, uint32_t width, uint32_t height) {
    m_width = width;
    m_height = height;

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = width;
    scDesc.Height = height;
    scDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = kNumBackBuffers;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    scDesc.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), hwnd, &scDesc, nullptr, nullptr, &sc1);
    if (FAILED(hr)) {
        VLOG_ERROR("CreateSwapChainForHwnd failed: 0x%08lX", hr);
        return false;
    }

    m_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    hr = sc1.As(&m_swapChain);
    if (FAILED(hr)) return false;

    D3D12_CPU_DESCRIPTOR_HANDLE rtvStart = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kNumBackBuffers; ++i) {
        hr = m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_frames[i].backBuffer));
        if (FAILED(hr)) return false;
        m_frames[i].rtvHandle.ptr = rtvStart.ptr + static_cast<SIZE_T>(i) * m_rtvDescriptorSize;
        m_device->CreateRenderTargetView(m_frames[i].backBuffer.Get(), nullptr, m_frames[i].rtvHandle);
    }

    m_currentFrameIndex = m_swapChain->GetCurrentBackBufferIndex();
    return true;
}

void D3D12Context::ReleaseRenderTargets() {
    for (auto& f : m_frames) {
        f.backBuffer.Reset();
    }
}

void D3D12Context::Shutdown() {
    if (m_device && m_commandQueue && m_fence) {
        WaitForGpu();
    }
    if (m_appIconSrv.IsValid()) {
        FreeDescriptor(m_appIconSrv);
        m_appIconSrv = {};
    }
    m_appIconTex.Reset();

    ReleaseRenderTargets();
    m_swapChain.Reset();
    m_commandList.Reset();
    for (auto& f : m_frames) {
        f.allocator.Reset();
        f.fenceValue = 0;
    }
    m_srvHeap.Reset();
    m_rtvHeap.Reset();
    m_fence.Reset();
    if (m_fenceEvent) {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
    m_commandQueue.Reset();
    m_device.Reset();
    m_adapter.Reset();
    m_factory.Reset();
}

bool D3D12Context::Resize(uint32_t width, uint32_t height) {
    if (!m_swapChain || width == 0 || height == 0) return false;
    if (width == m_width && height == m_height) return true;

    WaitForGpu();
    ReleaseRenderTargets();

    UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr = m_swapChain->ResizeBuffers(kNumBackBuffers, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, flags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        VLOG_ERROR("D3D12 Device lost during ResizeBuffers: 0x%08lX", hr);
        m_deviceLost = true;
        return false;
    }
    if (FAILED(hr)) {
        VLOG_ERROR("ResizeBuffers failed: 0x%08lX", hr);
        return false;
    }

    m_width = width;
    m_height = height;
    D3D12_CPU_DESCRIPTOR_HANDLE rtvStart = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kNumBackBuffers; ++i) {
        hr = m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_frames[i].backBuffer));
        if (FAILED(hr)) return false;
        m_frames[i].rtvHandle.ptr = rtvStart.ptr + static_cast<SIZE_T>(i) * m_rtvDescriptorSize;
        m_device->CreateRenderTargetView(m_frames[i].backBuffer.Get(), nullptr, m_frames[i].rtvHandle);
    }
    m_currentFrameIndex = m_swapChain->GetCurrentBackBufferIndex();
    return true;
}

bool D3D12Context::RecoverDevice(HWND hwnd, uint32_t width, uint32_t height) {
    VLOG_WARN("Attempting DirectX 12 device recovery...");
    return Initialize(hwnd, width, height);
}

void D3D12Context::WaitForFrame(uint32_t frameIndex) {
    uint64_t val = m_frames[frameIndex].fenceValue;
    if (val != 0 && m_fence->GetCompletedValue() < val) {
        if (SUCCEEDED(m_fence->SetEventOnCompletion(val, m_fenceEvent))) {
            WaitForSingleObject(m_fenceEvent, INFINITE);
        }
    }
}

void D3D12Context::WaitForGpu() {
    if (!m_commandQueue || !m_fence || !m_fenceEvent) return;
    const uint64_t val = m_nextFenceValue++;
    if (SUCCEEDED(m_commandQueue->Signal(m_fence.Get(), val))) {
        if (m_fence->GetCompletedValue() < val) {
            if (SUCCEEDED(m_fence->SetEventOnCompletion(val, m_fenceEvent))) {
                WaitForSingleObject(m_fenceEvent, INFINITE);
            }
        }
    }
}

bool D3D12Context::BeginFrame(const float clearColor[4]) {
    if (m_deviceLost || !m_swapChain) return false;

    m_currentFrameIndex = m_swapChain->GetCurrentBackBufferIndex();
    WaitForFrame(m_currentFrameIndex);

    FrameResources& frame = m_frames[m_currentFrameIndex];
    if (FAILED(frame.allocator->Reset())) return false;
    if (FAILED(m_commandList->Reset(frame.allocator.Get(), nullptr))) return false;

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = frame.backBuffer.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    m_commandList->ResourceBarrier(1, &barrier);

    m_commandList->ClearRenderTargetView(frame.rtvHandle, clearColor, 0, nullptr);
    m_commandList->OMSetRenderTargets(1, &frame.rtvHandle, FALSE, nullptr);

    ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
    m_commandList->SetDescriptorHeaps(1, heaps);
    return true;
}

bool D3D12Context::EndFrame(bool vsync) {
    if (m_deviceLost || !m_swapChain) return false;

    FrameResources& frame = m_frames[m_currentFrameIndex];
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = frame.backBuffer.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    m_commandList->ResourceBarrier(1, &barrier);

    if (FAILED(m_commandList->Close())) return false;

    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(1, lists);

    UINT syncInterval = vsync ? 1 : 0;
    UINT presentFlags = (!vsync && m_allowTearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    HRESULT hr = m_swapChain->Present(syncInterval, presentFlags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        HRESULT reason = m_device ? m_device->GetDeviceRemovedReason() : hr;
        VLOG_ERROR("D3D12 Device Removed during Present! hr=0x%08lX reason=0x%08lX", hr, reason);
        m_deviceLost = true;
        return false;
    }

    const uint64_t val = m_nextFenceValue++;
    m_commandQueue->Signal(m_fence.Get(), val);
    frame.fenceValue = val;
    return true;
}

DescriptorHandle D3D12Context::AllocateDescriptor() {
    std::lock_guard<std::mutex> lock(m_descMutex);
    for (uint32_t i = 0; i < kSrvHeapCapacity; ++i) {
        if (!m_descUsed[i]) {
            m_descUsed[i] = true;
            return GetDescriptorAt(i);
        }
    }
    VLOG_ERROR("D3D12 SRV descriptor heap exhausted!");
    return {};
}

void D3D12Context::FreeDescriptor(DescriptorHandle handle) {
    if (!handle.IsValid() || handle.index >= kSrvHeapCapacity) return;
    std::lock_guard<std::mutex> lock(m_descMutex);
    m_descUsed[handle.index] = false;
}

DescriptorHandle D3D12Context::GetDescriptorAt(uint32_t index) const {
    DescriptorHandle h{};
    if (!m_srvHeap || index >= kSrvHeapCapacity) return h;
    h.index = index;
    h.cpu = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
    h.cpu.ptr += static_cast<SIZE_T>(index) * m_srvDescriptorSize;
    h.gpu = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
    h.gpu.ptr += static_cast<UINT64>(index) * m_srvDescriptorSize;
    return h;
}

bool D3D12Context::LoadIconTexture(HINSTANCE hInstance, int iconResourceId, int sizePx) {
    if (!m_device || !m_commandQueue) return false;
    if (sizePx <= 0 || sizePx > 256) sizePx = 64;

    HICON hIcon = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(iconResourceId), IMAGE_ICON, sizePx, sizePx, LR_DEFAULTCOLOR));
    if (!hIcon) {
        VLOG_WARN("LoadImageW failed for icon resource %d", iconResourceId);
        return false;
    }

    // Render icon into a 32-bit top-down ARGB DIB section so alpha channel is preserved accurately
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sizePx;
    bmi.bmiHeader.biHeight = -sizePx; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<uint8_t> rgba(static_cast<size_t>(sizePx) * sizePx * 4, 0);

    bool extracted = false;
    if (dib && bits) {
        HGDIOBJ oldBmp = SelectObject(memDc, dib);
        std::memset(bits, 0, rgba.size());
        DrawIconEx(memDc, 0, 0, hIcon, sizePx, sizePx, 0, nullptr, DI_NORMAL);
        SelectObject(memDc, oldBmp);

        const uint8_t* bgra = static_cast<const uint8_t*>(bits);
        for (size_t i = 0; i < static_cast<size_t>(sizePx) * sizePx; ++i) {
            rgba[i * 4 + 0] = bgra[i * 4 + 2]; // R
            rgba[i * 4 + 1] = bgra[i * 4 + 1]; // G
            rgba[i * 4 + 2] = bgra[i * 4 + 0]; // B
            rgba[i * 4 + 3] = bgra[i * 4 + 3]; // A
        }
        extracted = true;
    }

    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
    DestroyIcon(hIcon);

    if (!extracted) return false;

    // Upload RGBA pixels to a DEFAULT D3D12 texture via temporary upload buffer
    D3D12_RESOURCE_DESC texDesc{};
    texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width = static_cast<UINT64>(sizePx);
    texDesc.Height = static_cast<UINT>(sizePx);
    texDesc.DepthOrArraySize = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texDesc.SampleDesc.Count = 1;
    texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    ComPtr<ID3D12Resource> tex;
    HRESULT hr = m_device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &texDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
    if (FAILED(hr)) return false;

    const UINT rowPitch = (static_cast<UINT>(sizePx) * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
                          ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
    const UINT64 uploadSize = static_cast<UINT64>(rowPitch) * static_cast<UINT64>(sizePx);

    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bufDesc{};
    bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufDesc.Width = uploadSize;
    bufDesc.Height = 1;
    bufDesc.DepthOrArraySize = 1;
    bufDesc.MipLevels = 1;
    bufDesc.Format = DXGI_FORMAT_UNKNOWN;
    bufDesc.SampleDesc.Count = 1;
    bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> uploadBuf;
    hr = m_device->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&uploadBuf));
    if (FAILED(hr)) return false;

    uint8_t* mapped = nullptr;
    D3D12_RANGE readRange{0, 0};
    if (FAILED(uploadBuf->Map(0, &readRange, reinterpret_cast<void**>(&mapped)))) return false;
    for (int y = 0; y < sizePx; ++y) {
        std::memcpy(mapped + static_cast<size_t>(y) * rowPitch,
                    rgba.data() + static_cast<size_t>(y) * sizePx * 4,
                    static_cast<size_t>(sizePx) * 4);
    }
    uploadBuf->Unmap(0, nullptr);

    // One-shot upload command list
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)))) return false;
    if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)))) return false;

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = tex.Get();
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = uploadBuf.Get();
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    srcLoc.PlacedFootprint.Offset = 0;
    srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srcLoc.PlacedFootprint.Footprint.Width = static_cast<UINT>(sizePx);
    srcLoc.PlacedFootprint.Footprint.Height = static_cast<UINT>(sizePx);
    srcLoc.PlacedFootprint.Footprint.Depth = 1;
    srcLoc.PlacedFootprint.Footprint.RowPitch = rowPitch;

    cmd->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = tex.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &b);
    cmd->Close();

    ID3D12CommandList* lists[] = { cmd.Get() };
    m_commandQueue->ExecuteCommandLists(1, lists);
    WaitForGpu();

    if (!m_appIconSrv.IsValid()) {
        m_appIconSrv = AllocateDescriptor();
    }
    if (!m_appIconSrv.IsValid()) return false;

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    m_device->CreateShaderResourceView(tex.Get(), &srvDesc, m_appIconSrv.cpu);

    m_appIconTex = std::move(tex);
    return true;
}

bool D3D12Context::SaveBackbufferBmp(const std::wstring& path) {
    if (!m_device || !m_commandQueue || !m_swapChain || m_width == 0 || m_height == 0) return false;
    WaitForGpu();

    ID3D12Resource* src = m_frames[m_currentFrameIndex].backBuffer.Get();
    if (!src) return false;

    const UINT rowPitch = (m_width * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
                          ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
    const UINT64 readbackSize = static_cast<UINT64>(rowPitch) * static_cast<UINT64>(m_height);

    D3D12_HEAP_PROPERTIES rbHeap{};
    rbHeap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bufDesc{};
    bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufDesc.Width = readbackSize;
    bufDesc.Height = 1;
    bufDesc.DepthOrArraySize = 1;
    bufDesc.MipLevels = 1;
    bufDesc.Format = DXGI_FORMAT_UNKNOWN;
    bufDesc.SampleDesc.Count = 1;
    bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> rbBuf;
    if (FAILED(m_device->CreateCommittedResource(
            &rbHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rbBuf)))) {
        return false;
    }

    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)))) return false;
    if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)))) return false;

    D3D12_RESOURCE_BARRIER b1{};
    b1.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b1.Transition.pResource = src;
    b1.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b1.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b1.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    cmd->ResourceBarrier(1, &b1);

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = rbBuf.Get();
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dstLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    dstLoc.PlacedFootprint.Footprint.Width = m_width;
    dstLoc.PlacedFootprint.Footprint.Height = m_height;
    dstLoc.PlacedFootprint.Footprint.Depth = 1;
    dstLoc.PlacedFootprint.Footprint.RowPitch = rowPitch;

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = src;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0;

    cmd->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

    D3D12_RESOURCE_BARRIER b2 = b1;
    std::swap(b2.Transition.StateBefore, b2.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b2);
    cmd->Close();

    ID3D12CommandList* lists[] = { cmd.Get() };
    m_commandQueue->ExecuteCommandLists(1, lists);
    WaitForGpu();

    const uint8_t* mapped = nullptr;
    if (FAILED(rbBuf->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&mapped))))) return false;

    // Write standard 24-bit BMP (bottom-up BGR)
    const uint32_t bmpRow = (m_width * 3u + 3u) & ~3u;
    const uint32_t imgBytes = bmpRow * m_height;

    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + imgBytes;

    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(BITMAPINFOHEADER);
    ih.biWidth = static_cast<LONG>(m_width);
    ih.biHeight = static_cast<LONG>(m_height);
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = imgBytes;

    std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        rbBuf->Unmap(0, nullptr);
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    ofs.write(reinterpret_cast<const char*>(&ih), sizeof(ih));

    std::vector<uint8_t> rowBuf(bmpRow, 0);
    for (int y = static_cast<int>(m_height) - 1; y >= 0; --y) {
        const uint8_t* srcRow = mapped + static_cast<size_t>(y) * rowPitch;
        for (uint32_t x = 0; x < m_width; ++x) {
            rowBuf[x * 3 + 0] = srcRow[x * 4 + 2]; // B
            rowBuf[x * 3 + 1] = srcRow[x * 4 + 1]; // G
            rowBuf[x * 3 + 2] = srcRow[x * 4 + 0]; // R
        }
        ofs.write(reinterpret_cast<const char*>(rowBuf.data()), static_cast<std::streamsize>(bmpRow));
    }

    rbBuf->Unmap(0, nullptr);
    return ofs.good();
}

} // namespace verdant
