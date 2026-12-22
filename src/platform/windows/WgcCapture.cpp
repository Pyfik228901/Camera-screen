#include "platform/windows/WgcCapture.h"
#include "core/Logger.h"

#ifdef __MINGW32__
// Workaround for MinGW-W64 windows.foundation.h where boolean and BYTE both alias unsigned char
// causing duplicate template specialization for ABI::Windows::Foundation::IReference<unsigned char>.
#define ____FIReference_1_boolean_INTERFACE_DEFINED__
#endif

#include <roapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>

#include <mutex>

namespace camscreen {

using Microsoft::WRL::ComPtr;
namespace WGC = ABI::Windows::Graphics::Capture;
namespace WGD = ABI::Windows::Graphics::DirectX;
namespace WGD11 = ABI::Windows::Graphics::DirectX::Direct3D11;

namespace {

class ScopedHString {
public:
    explicit ScopedHString(const wchar_t* str) {
        WindowsCreateString(str, static_cast<UINT32>(wcslen(str)), &m_hstr);
    }
    ~ScopedHString() {
        if (m_hstr) WindowsDeleteString(m_hstr);
    }
    HSTRING Get() const { return m_hstr; }
private:
    HSTRING m_hstr = nullptr;
};

using FrameArrivedHandlerBase =
    ABI::Windows::Foundation::ITypedEventHandler<WGC::Direct3D11CaptureFramePool*, IInspectable*>;

class FrameArrivedHandler final : public FrameArrivedHandlerBase {
public:
    explicit FrameArrivedHandler(HANDLE evt) : m_event(evt) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(FrameArrivedHandlerBase)) {
            *ppvObject = static_cast<FrameArrivedHandlerBase*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG c = static_cast<ULONG>(InterlockedDecrement(&m_refCount));
        if (c == 0) delete this;
        return c;
    }

    HRESULT STDMETHODCALLTYPE Invoke(WGC::IDirect3D11CaptureFramePool*, IInspectable*) override {
        if (m_event) {
            SetEvent(m_event);
        }
        return S_OK;
    }

private:
    volatile LONG m_refCount = 1;
    HANDLE m_event = nullptr;
};

} // namespace

struct WgcCapture::Impl {
    ID3D11Device* d3d11Device = nullptr;
    ComPtr<WGD11::IDirect3DDevice>           winrtDevice;
    ComPtr<WGC::IGraphicsCaptureItem>        item;
    ComPtr<WGC::IDirect3D11CaptureFramePool> framePool;
    ComPtr<WGC::IGraphicsCaptureSession>     session;

    EventRegistrationToken frameArrivedToken{};
    bool hasToken = false;
    HANDLE frameEvent = nullptr;
    HANDLE stopEvent  = nullptr;

    std::mutex mutex;
    std::atomic<uint32_t> width{0};
    std::atomic<uint32_t> height{0};
    std::atomic<bool>     active{false};

    bool StartFromItem(ID3D11Device* dev, WGC::IGraphicsCaptureItem* capItem, bool captureCursor) {
        std::lock_guard<std::mutex> lock(mutex);
        d3d11Device = dev;
        item = capItem;

        ComPtr<IDXGIDevice> dxgiDevice;
        HRESULT hr = dev->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
        if (FAILED(hr)) return false;

        ComPtr<IInspectable> inspectableDev;
        hr = CsCreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), &inspectableDev);
        if (FAILED(hr) || !inspectableDev) {
            CSLOG_WARN("WgcCapture: CreateDirect3D11DeviceFromDXGIDevice failed: 0x%08lX", hr);
            return false;
        }
        hr = inspectableDev.As(&winrtDevice);
        if (FAILED(hr)) return false;

        ABI::Windows::Graphics::SizeInt32 size{};
        hr = item->get_Size(&size);
        if (FAILED(hr) || size.Width <= 0 || size.Height <= 0) {
            CSLOG_WARN("WgcCapture: Capture item has invalid size (%dx%d).", size.Width, size.Height);
            return false;
        }

        ScopedHString poolClass(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool");
        ComPtr<WGC::IDirect3D11CaptureFramePoolStatics2> poolStatics2;
        hr = RoGetActivationFactory(poolClass.Get(), IID_PPV_ARGS(&poolStatics2));
        if (SUCCEEDED(hr) && poolStatics2) {
            hr = poolStatics2->CreateFreeThreaded(
                winrtDevice.Get(),
                WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized,
                2,
                size,
                &framePool);
        } else {
            ComPtr<WGC::IDirect3D11CaptureFramePoolStatics> poolStatics;
            hr = RoGetActivationFactory(poolClass.Get(), IID_PPV_ARGS(&poolStatics));
            if (FAILED(hr)) return false;
            hr = poolStatics->Create(
                winrtDevice.Get(),
                WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized,
                2,
                size,
                &framePool);
        }

        if (FAILED(hr) || !framePool) {
            CSLOG_WARN("WgcCapture: CreateFramePool failed: 0x%08lX", hr);
            return false;
        }

        frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stopEvent  = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!frameEvent || !stopEvent) return false;

        auto* handler = new FrameArrivedHandler(frameEvent);
        hr = framePool->add_FrameArrived(handler, &frameArrivedToken);
        handler->Release();
        if (SUCCEEDED(hr)) {
            hasToken = true;
        }

        hr = framePool->CreateCaptureSession(item.Get(), &session);
        if (FAILED(hr) || !session) {
            CSLOG_WARN("WgcCapture: CreateCaptureSession failed: 0x%08lX", hr);
            return false;
        }

        ComPtr<WGC::IGraphicsCaptureSession2> session2;
        if (SUCCEEDED(session.As(&session2)) && session2) {
            session2->put_IsCursorCaptureEnabled(captureCursor ? TRUE : FALSE);
        }
        ComPtr<WGC::IGraphicsCaptureSession3> session3;
        if (SUCCEEDED(session.As(&session3)) && session3) {
            session3->put_IsBorderRequired(FALSE);
        }

        hr = session->StartCapture();
        if (FAILED(hr)) {
            CSLOG_WARN("WgcCapture: StartCapture failed: 0x%08lX", hr);
            return false;
        }

        width.store(static_cast<uint32_t>(size.Width), std::memory_order_release);
        height.store(static_cast<uint32_t>(size.Height), std::memory_order_release);
        active.store(true, std::memory_order_release);

        CSLOG_INFO("Windows Graphics Capture started (%dx%d, cursor=%s)",
                  size.Width, size.Height, captureCursor ? "ON" : "OFF");
        return true;
    }

    void Stop() {
        active.store(false, std::memory_order_release);
        if (stopEvent) SetEvent(stopEvent);

        std::lock_guard<std::mutex> lock(mutex);

        if (framePool && hasToken) {
            framePool->remove_FrameArrived(frameArrivedToken);
            hasToken = false;
        }
        if (session) {
            ComPtr<ABI::Windows::Foundation::IClosable> closable;
            if (SUCCEEDED(session.As(&closable)) && closable) {
                closable->Close();
            }
            session.Reset();
        }
        if (framePool) {
            ComPtr<ABI::Windows::Foundation::IClosable> closable;
            if (SUCCEEDED(framePool.As(&closable)) && closable) {
                closable->Close();
            }
            framePool.Reset();
        }
        item.Reset();
        winrtDevice.Reset();
        if (frameEvent) {
            CloseHandle(frameEvent);
            frameEvent = nullptr;
        }
        if (stopEvent) {
            CloseHandle(stopEvent);
            stopEvent = nullptr;
        }
        width.store(0, std::memory_order_release);
        height.store(0, std::memory_order_release);
    }
};

WgcCapture::WgcCapture() : m_impl(std::make_unique<Impl>()) {}
WgcCapture::~WgcCapture() { Stop(); }

bool WgcCapture::StartMonitor(ID3D11Device* d3d11Device, HMONITOR hMonitor, bool captureCursor) {
    Stop();
    if (!d3d11Device || !hMonitor) return false;

    ScopedHString className(L"Windows.Graphics.Capture.GraphicsCaptureItem");
    ComPtr<IGraphicsCaptureItemInterop> interop;
    HRESULT hr = RoGetActivationFactory(className.Get(), IID_PPV_ARGS(&interop));
    if (FAILED(hr)) {
        CSLOG_WARN("WgcCapture: RoGetActivationFactory(GraphicsCaptureItem) failed: 0x%08lX", hr);
        return false;
    }

    ComPtr<WGC::IGraphicsCaptureItem> item;
    hr = interop->CreateForMonitor(hMonitor, IID_PPV_ARGS(&item));
    if (FAILED(hr) || !item) {
        CSLOG_WARN("WgcCapture: CreateForMonitor failed: 0x%08lX", hr);
        return false;
    }
    return m_impl->StartFromItem(d3d11Device, item.Get(), captureCursor);
}

bool WgcCapture::StartWindow(ID3D11Device* d3d11Device, HWND targetHwnd, bool captureCursor) {
    Stop();
    if (!d3d11Device || !targetHwnd || !IsWindow(targetHwnd)) return false;

    ScopedHString className(L"Windows.Graphics.Capture.GraphicsCaptureItem");
    ComPtr<IGraphicsCaptureItemInterop> interop;
    HRESULT hr = RoGetActivationFactory(className.Get(), IID_PPV_ARGS(&interop));
    if (FAILED(hr)) {
        CSLOG_WARN("WgcCapture: RoGetActivationFactory(GraphicsCaptureItem) failed: 0x%08lX", hr);
        return false;
    }

    ComPtr<WGC::IGraphicsCaptureItem> item;
    hr = interop->CreateForWindow(targetHwnd, IID_PPV_ARGS(&item));
    if (FAILED(hr) || !item) {
        CSLOG_WARN("WgcCapture: CreateForWindow failed: 0x%08lX", hr);
        return false;
    }
    return m_impl->StartFromItem(d3d11Device, item.Get(), captureCursor);
}

void WgcCapture::Stop() {
    if (m_impl) m_impl->Stop();
}

void WgcCapture::SetCursorEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->session) return;
    ComPtr<WGC::IGraphicsCaptureSession2> session2;
    if (SUCCEEDED(m_impl->session.As(&session2)) && session2) {
        session2->put_IsCursorCaptureEnabled(enabled ? TRUE : FALSE);
    }
}

bool WgcCapture::TryAcquireFrame(uint32_t timeoutMs,
                                 ComPtr<ID3D11Texture2D>& outTexture,
                                 uint32_t& outWidth,
                                 uint32_t& outHeight) {
    if (!m_impl->active.load(std::memory_order_acquire)) return false;

    HANDLE waitHandles[2]{};
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        if (!m_impl->active.load(std::memory_order_relaxed) || !m_impl->frameEvent || !m_impl->stopEvent) {
            return false;
        }
        waitHandles[0] = m_impl->stopEvent;
        waitHandles[1] = m_impl->frameEvent;
    }

    const DWORD wr = WaitForMultipleObjects(2, waitHandles, FALSE, timeoutMs);
    if (wr == WAIT_OBJECT_0) return false; // Stop signaled

    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->framePool || !m_impl->active.load(std::memory_order_relaxed)) return false;

    ComPtr<WGC::IDirect3D11CaptureFrame> latestFrame;
    for (;;) {
        ComPtr<WGC::IDirect3D11CaptureFrame> next;
        HRESULT hr = m_impl->framePool->TryGetNextFrame(&next);
        if (FAILED(hr) || !next) break;
        latestFrame = std::move(next);
    }
    if (!latestFrame) return false;

    ABI::Windows::Graphics::SizeInt32 contentSize{};
    if (FAILED(latestFrame->get_ContentSize(&contentSize)) ||
        contentSize.Width <= 0 || contentSize.Height <= 0) {
        return false;
    }

    const uint32_t curW = m_impl->width.load(std::memory_order_relaxed);
    const uint32_t curH = m_impl->height.load(std::memory_order_relaxed);
    if (static_cast<uint32_t>(contentSize.Width) != curW ||
        static_cast<uint32_t>(contentSize.Height) != curH) {
        m_impl->framePool->Recreate(
            m_impl->winrtDevice.Get(),
            WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized,
            2,
            contentSize);
        m_impl->width.store(static_cast<uint32_t>(contentSize.Width), std::memory_order_release);
        m_impl->height.store(static_cast<uint32_t>(contentSize.Height), std::memory_order_release);
    }

    ComPtr<WGD11::IDirect3DSurface> surface;
    if (FAILED(latestFrame->get_Surface(&surface)) || !surface) return false;

    ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
    if (FAILED(surface.As(&access)) || !access) return false;

    ComPtr<ID3D11Texture2D> tex;
    if (FAILED(access->GetInterface(IID_PPV_ARGS(&tex))) || !tex) return false;

    outTexture = std::move(tex);
    outWidth = static_cast<uint32_t>(contentSize.Width);
    outHeight = static_cast<uint32_t>(contentSize.Height);
    return true;
}

uint32_t WgcCapture::Width()  const { return m_impl->width.load(std::memory_order_acquire); }
uint32_t WgcCapture::Height() const { return m_impl->height.load(std::memory_order_acquire); }
bool WgcCapture::IsActive()   const { return m_impl->active.load(std::memory_order_acquire); }

} // namespace camscreen
