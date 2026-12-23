#include "platform/windows/WinScreenCapture.h"
#include "core/Clock.h"
#include "core/Logger.h"
#include "platform/IGraphicsBackend.h"
#include "platform/windows/RegionOverlay.h"

#include <d3d10.h>
#include <algorithm>
#include <chrono>

namespace camscreen {

using Microsoft::WRL::ComPtr;

WinScreenCapture::~WinScreenCapture() {
    Shutdown();
}

bool WinScreenCapture::Initialize(IGraphicsBackend* gfx) {
    Shutdown();
    if (!gfx) return false;
    m_gfx = gfx;
    m_d3d12 = static_cast<D3D12Context*>(gfx->NativeContext());
    if (!m_d3d12 || !m_d3d12->Device() || !m_d3d12->Adapter()) return false;

    if (!CreateD3D11DeviceOnAdapter(m_d3d12->Adapter())) {
        return false;
    }

    HRESULT hr = m_d3d12->Device()->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&m_d3d12Fence));
    if (FAILED(hr)) {
        CSLOG_ERROR("WinScreenCapture: CreateFence(SHARED) failed: 0x%08lX", hr);
        return false;
    }

    HANDLE fenceHandle = nullptr;
    hr = m_d3d12->Device()->CreateSharedHandle(m_d3d12Fence.Get(), nullptr, GENERIC_ALL, nullptr, &fenceHandle);
    if (SUCCEEDED(hr) && fenceHandle) {
        ComPtr<ID3D11Device5> dev5;
        if (SUCCEEDED(m_d3d11Device.As(&dev5))) {
            dev5->OpenSharedFence(fenceHandle, IID_PPV_ARGS(&m_d3d11Fence));
        }
        CloseHandle(fenceHandle);
    }

    m_nextFenceVal = 1;
    CSLOG_INFO("WinScreenCapture initialized with shared D3D11/D3D12 zero-copy bridge.");
    return true;
}

bool WinScreenCapture::CreateD3D11DeviceOnAdapter(IDXGIAdapter* adapter) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL outLevel = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(
        adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
        levels, _countof(levels), D3D11_SDK_VERSION,
        &m_d3d11Device, &outLevel, &m_d3d11Context);

    if (FAILED(hr)) {
        flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = D3D11CreateDevice(
            adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
            levels, _countof(levels), D3D11_SDK_VERSION,
            &m_d3d11Device, &outLevel, &m_d3d11Context);
    }
    if (FAILED(hr) || !m_d3d11Device) {
        CSLOG_ERROR("D3D11CreateDevice failed: 0x%08lX", hr);
        return false;
    }

    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(m_d3d11Device.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }
    m_d3d11Context.As(&m_d3d11Context4);
    return true;
}

void WinScreenCapture::Shutdown() {
    StopCapture();
    ReleaseSharedRing();
    m_d3d11Fence.Reset();
    m_d3d12Fence.Reset();
    m_d3d11Context4.Reset();
    m_d3d11Context.Reset();
    m_d3d11Device.Reset();
    m_d3d12 = nullptr;
    m_gfx = nullptr;
}

std::vector<MonitorInfo> WinScreenCapture::EnumerateMonitors() {
    return CaptureTargets::EnumerateMonitors(m_d3d12 ? m_d3d12->Adapter() : nullptr);
}

std::vector<WindowInfo> WinScreenCapture::EnumerateWindows() {
    HWND own = m_gfx ? static_cast<HWND>(m_gfx->NativeWindowHandle()) : nullptr;
    return CaptureTargets::EnumerateWindows(own);
}

uint64_t WinScreenCapture::FindDiscordWindowId() {
    return reinterpret_cast<uintptr_t>(CaptureTargets::FindDiscordWindow());
}

bool WinScreenCapture::SelectRegionOnMonitor(const MonitorInfo& monitor, CaptureRegion& outRegion) {
    RECT rc{};
    rc.left   = monitor.x;
    rc.top    = monitor.y;
    rc.right  = monitor.x + static_cast<LONG>(monitor.width);
    rc.bottom = monitor.y + static_cast<LONG>(monitor.height);
    HWND owner = m_gfx ? static_cast<HWND>(m_gfx->NativeWindowHandle()) : nullptr;
    return RegionOverlay::SelectRegionOnMonitor(GetModuleHandleW(nullptr), owner, rc, outRegion);
}

bool WinScreenCapture::EnsureSharedRing(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return false;
    if (m_ringWidth == width && m_ringHeight == height && m_ring[0].d3d12Tex) return true;

    if (m_d3d12) m_d3d12->WaitForGpu();

    std::lock_guard<std::mutex> lock(m_slotMutex);
    m_latestSlot = -1;

    for (int i = 0; i < kRingSize; ++i) {
        m_ring[i].d3d11Tex.Reset();
        m_ring[i].d3d12Tex.Reset();
        if (!m_ring[i].srv.IsValid() && m_d3d12) {
            m_ring[i].srv = m_d3d12->AllocateDescriptor();
        }
        if (!m_ring[i].srv.IsValid()) return false;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = width;
        td.Height = height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;

        if (FAILED(m_d3d11Device->CreateTexture2D(&td, nullptr, &m_ring[i].d3d11Tex))) return false;

        ComPtr<IDXGIResource1> res1;
        if (FAILED(m_ring[i].d3d11Tex.As(&res1))) return false;

        HANDLE sharedHandle = nullptr;
        if (FAILED(res1->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                            nullptr, &sharedHandle)) || !sharedHandle) {
            return false;
        }
        HRESULT hr = m_d3d12->Device()->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&m_ring[i].d3d12Tex));
        CloseHandle(sharedHandle);
        if (FAILED(hr)) return false;

        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        m_d3d12->Device()->CreateShaderResourceView(m_ring[i].d3d12Tex.Get(), &srvDesc, m_ring[i].srv.cpu);

        m_ring[i].fenceValue = 0;
        m_ring[i].captureTimeNs = 0;
        m_ring[i].frameSeq = 0;
    }

    m_ringWidth = width;
    m_ringHeight = height;
    CSLOG_INFO("Allocated Zero-Copy BGRA shared ring (%ux%u x %d slots)", width, height, kRingSize);
    return true;
}

void WinScreenCapture::ReleaseSharedRing() {
    if (m_d3d12) m_d3d12->WaitForGpu();
    std::lock_guard<std::mutex> lock(m_slotMutex);
    m_latestSlot = -1;
    for (int i = 0; i < kRingSize; ++i) {
        m_ring[i].d3d11Tex.Reset();
        m_ring[i].d3d12Tex.Reset();
        if (m_ring[i].srv.IsValid() && m_d3d12) {
            m_d3d12->FreeDescriptor(m_ring[i].srv);
            m_ring[i].srv = {};
        }
    }
    m_ringWidth = 0;
    m_ringHeight = 0;
}

bool WinScreenCapture::StartMonitorCapture(uint64_t monitorId, CaptureBackendPref backendPref, bool captureCursor) {
    StopCapture();
    HMONITOR hMonitor = reinterpret_cast<HMONITOR>(static_cast<uintptr_t>(monitorId));
    if (!m_d3d11Device || !hMonitor) return false;

    m_targetMonitor = hMonitor;
    m_targetWindow = nullptr;
    m_captureCursor = captureCursor;

    bool ok = false;
    if (backendPref == CaptureBackendPref::Fallback) {
        if (m_dupl.Initialize(m_d3d11Device.Get(), m_d3d11Context.Get(), m_d3d12->Adapter(), hMonitor)) {
            m_dupl.SetCursorEnabled(captureCursor);
            m_mode = ActiveMode::MonitorDxgi;
            ok = true;
        } else if (m_wgc.StartMonitor(m_d3d11Device.Get(), hMonitor, captureCursor)) {
            m_mode = ActiveMode::MonitorWgc;
            ok = true;
        }
    } else {
        if (m_wgc.StartMonitor(m_d3d11Device.Get(), hMonitor, captureCursor)) {
            m_mode = ActiveMode::MonitorWgc;
            ok = true;
        } else if (m_dupl.Initialize(m_d3d11Device.Get(), m_d3d11Context.Get(), m_d3d12->Adapter(), hMonitor)) {
            m_dupl.SetCursorEnabled(captureCursor);
            m_mode = ActiveMode::MonitorDxgi;
            ok = true;
        }
    }

    if (!ok) {
        m_mode = ActiveMode::None;
        return false;
    }

    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&WinScreenCapture::CaptureLoop, this);
    return true;
}

bool WinScreenCapture::StartWindowCapture(uint64_t windowId, bool captureCursor) {
    StopCapture();
    HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(windowId));
    if (!m_d3d11Device || !hwnd || !IsWindow(hwnd)) return false;

    m_targetWindow = hwnd;
    m_targetMonitor = nullptr;
    m_captureCursor = captureCursor;

    if (!m_wgc.StartWindow(m_d3d11Device.Get(), hwnd, captureCursor)) {
        m_mode = ActiveMode::None;
        return false;
    }

    m_mode = ActiveMode::WindowWgc;
    m_windowStatus.store(WindowCaptureStatus::Ok, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&WinScreenCapture::CaptureLoop, this);
    return true;
}

void WinScreenCapture::StopCapture() {
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    std::lock_guard<std::mutex> lock(m_backendMutex);
    m_wgc.Stop();
    m_dupl.Shutdown();
    m_mode = ActiveMode::None;
    m_windowStatus.store(WindowCaptureStatus::Ok, std::memory_order_release);
    m_captureFps.store(0.0f, std::memory_order_relaxed);
}

void WinScreenCapture::SetCursorEnabled(bool enabled) {
    m_captureCursor = enabled;
    std::lock_guard<std::mutex> lock(m_backendMutex);
    m_wgc.SetCursorEnabled(enabled);
    m_dupl.SetCursorEnabled(enabled);
}

std::string WinScreenCapture::ActiveBackendName() const {
    switch (m_mode) {
        case ActiveMode::MonitorWgc:  return "WGC (Монитор)";
        case ActiveMode::MonitorDxgi: return "DXGI Duplication";
        case ActiveMode::WindowWgc:   return "WGC (Окно)";
        case ActiveMode::None:        return "Не активно";
    }
    return "Не активно";
}

void WinScreenCapture::CaptureLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    uint64_t framesInSec = 0;
    auto fpsTimerStart = std::chrono::steady_clock::now();

    while (m_running.load(std::memory_order_acquire)) {
        if (m_mode == ActiveMode::MonitorWgc || m_mode == ActiveMode::WindowWgc) {
            if (m_mode == ActiveMode::WindowWgc && m_targetWindow) {
                if (!IsWindow(m_targetWindow)) {
                    m_windowStatus.store(WindowCaptureStatus::Closed, std::memory_order_release);
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    continue;
                }
                if (IsIconic(m_targetWindow)) {
                    m_windowStatus.store(WindowCaptureStatus::Minimized, std::memory_order_release);
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    continue;
                }
                m_windowStatus.store(WindowCaptureStatus::Ok, std::memory_order_release);
            }

            ComPtr<ID3D11Texture2D> srcTex;
            uint32_t w = 0, h = 0;
            if (!m_wgc.TryAcquireFrame(16, srcTex, w, h) || !srcTex) continue;
            if (w < 16 || h < 16) continue;
            if (!EnsureSharedRing(w, h)) continue;

            int writeSlot = 0;
            {
                std::lock_guard<std::mutex> lock(m_slotMutex);
                writeSlot = (m_latestSlot < 0) ? 0 : ((m_latestSlot + 1) % kRingSize);
            }

            D3D11_TEXTURE2D_DESC srcDesc{};
            srcTex->GetDesc(&srcDesc);
            if (srcDesc.Width == w && srcDesc.Height == h) {
                m_d3d11Context->CopyResource(m_ring[writeSlot].d3d11Tex.Get(), srcTex.Get());
            } else {
                D3D11_BOX box{ 0, 0, 0, std::min(w, srcDesc.Width), std::min(h, srcDesc.Height), 1 };
                m_d3d11Context->CopySubresourceRegion(
                    m_ring[writeSlot].d3d11Tex.Get(), 0, 0, 0, 0, srcTex.Get(), 0, &box);
            }

            const uint64_t signalVal = m_nextFenceVal++;
            if (m_d3d11Context4 && m_d3d11Fence) {
                m_d3d11Context4->Signal(m_d3d11Fence.Get(), signalVal);
            }
            m_d3d11Context->Flush();

            const int64_t nowNs = MasterClock::NowNs();
            {
                std::lock_guard<std::mutex> lock(m_slotMutex);
                m_ring[writeSlot].fenceValue = signalVal;
                m_ring[writeSlot].captureTimeNs = nowNs;
                m_ring[writeSlot].frameSeq = ++m_frameCounter;
                m_latestSlot = writeSlot;
            }
            ++framesInSec;
        } else if (m_mode == ActiveMode::MonitorDxgi) {
            if (!m_dupl.IsInitialized()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (!m_dupl.Initialize(m_d3d11Device.Get(), m_d3d11Context.Get(), m_d3d12->Adapter(), m_targetMonitor)) {
                    continue;
                }
                m_dupl.SetCursorEnabled(m_captureCursor);
            }
            if (!EnsureSharedRing(m_dupl.Width(), m_dupl.Height())) continue;

            int writeSlot = 0;
            {
                std::lock_guard<std::mutex> lock(m_slotMutex);
                writeSlot = (m_latestSlot < 0) ? 0 : ((m_latestSlot + 1) % kRingSize);
            }

            bool accessLost = false;
            if (!m_dupl.AcquireFrame(m_ring[writeSlot].d3d11Tex.Get(), 16, accessLost)) {
                if (accessLost) m_dupl.Shutdown();
                continue;
            }

            const uint64_t signalVal = m_nextFenceVal++;
            if (m_d3d11Context4 && m_d3d11Fence) {
                m_d3d11Context4->Signal(m_d3d11Fence.Get(), signalVal);
            }
            m_d3d11Context->Flush();

            const int64_t nowNs = MasterClock::NowNs();
            {
                std::lock_guard<std::mutex> lock(m_slotMutex);
                m_ring[writeSlot].fenceValue = signalVal;
                m_ring[writeSlot].captureTimeNs = nowNs;
                m_ring[writeSlot].frameSeq = ++m_frameCounter;
                m_latestSlot = writeSlot;
            }
            ++framesInSec;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - fpsTimerStart).count();
        if (elapsed >= 0.5) {
            m_captureFps.store(static_cast<float>(static_cast<double>(framesInSec) / elapsed),
                               std::memory_order_relaxed);
            framesInSec = 0;
            fpsTimerStart = now;
        }
    }

    CoUninitialize();
}

bool WinScreenCapture::GetLatestFrame(CapturedFrameView& outFrame) const {
    std::lock_guard<std::mutex> lock(m_slotMutex);
    if (m_latestSlot < 0 || m_latestSlot >= kRingSize) return false;
    const SharedSlot& s = m_ring[m_latestSlot];
    if (!s.d3d12Tex || !s.srv.IsValid()) return false;

    outFrame.gpuResource    = s.d3d12Tex.Get();
    outFrame.imguiTextureId = static_cast<uint64_t>(s.srv.gpu.ptr);
    outFrame.syncFence      = m_d3d12Fence.Get();
    outFrame.syncFenceValue = s.fenceValue;
    outFrame.width          = m_ringWidth;
    outFrame.height         = m_ringHeight;
    outFrame.captureTimeNs  = s.captureTimeNs;
    outFrame.frameSeq       = s.frameSeq;
    return true;
}

bool WinScreenCapture::WithLatestFrame(const std::function<void(const CapturedFrameView&)>& fn) const {
    ComPtr<ID3D12Resource> texRef;
    ComPtr<ID3D12Fence>    fenceRef;
    CapturedFrameView f{};
    {
        std::lock_guard<std::mutex> lock(m_slotMutex);
        if (m_latestSlot < 0 || m_latestSlot >= kRingSize) return false;
        const SharedSlot& s = m_ring[m_latestSlot];
        if (!s.d3d12Tex || !s.srv.IsValid()) return false;

        texRef   = s.d3d12Tex;
        fenceRef = m_d3d12Fence;

        f.gpuResource    = texRef.Get();
        f.imguiTextureId = static_cast<uint64_t>(s.srv.gpu.ptr);
        f.syncFence      = fenceRef.Get();
        f.syncFenceValue = s.fenceValue;
        f.width          = m_ringWidth;
        f.height         = m_ringHeight;
        f.captureTimeNs  = s.captureTimeNs;
        f.frameSeq       = s.frameSeq;
    }
    // Invoke callback outside m_slotMutex so CaptureLoop is never blocked by GPU conversion;
    // texRef & fenceRef keep COM objects alive even if the ring resizes concurrently.
    fn(f);
    return true;
}

} // namespace camscreen
