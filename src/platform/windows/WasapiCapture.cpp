#include "platform/windows/WasapiCapture.h"
#include "core/Logger.h"

#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <vector>

namespace camscreen {

using Microsoft::WRL::ComPtr;

namespace {

WAVEFORMATEXTENSIBLE MakeCanonicalFloatFormat() {
    WAVEFORMATEXTENSIBLE wf{};
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = WasapiCapture::kCanonicalChannels;
    wf.Format.nSamplesPerSec = WasapiCapture::kCanonicalSampleRate;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = wf.Format.nChannels * (wf.Format.wBitsPerSample / 8);
    wf.Format.nAvgBytesPerSec = wf.Format.nSamplesPerSec * wf.Format.nBlockAlign;
    wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    static constexpr GUID kIeeeFloatGuid = {
        0x00000003u, 0x0000u, 0x0010u, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}
    };
    wf.SubFormat = kIeeeFloatGuid;
    return wf;
}

std::string ReadDeviceFriendlyName(IMMDevice* dev) {
    if (!dev) return "Устройство по умолчанию";
    ComPtr<IPropertyStore> props;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &props)) || !props) {
        return "Аудиоустройство";
    }
    PROPVARIANT var{};
    PropVariantInit(&var);
    std::string name = "Аудиоустройство";
    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) &&
        var.vt == VT_LPWSTR && var.pwszVal) {
        name = WideToUtf8(var.pwszVal);
    }
    PropVariantClear(&var);
    return name;
}

} // namespace

WasapiCapture::~WasapiCapture() {
    Stop();
}

std::vector<AudioDeviceInfo> WasapiCapture::EnumerateDevices(bool captureEndpoints) {
    std::vector<AudioDeviceInfo> result;

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = (coHr == S_OK || coHr == S_FALSE);

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   IID_PPV_ARGS(&enumerator))) && enumerator) {
        const EDataFlow flow = captureEndpoints ? eCapture : eRender;

        std::string defaultId;
        ComPtr<IMMDevice> defDev;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &defDev)) && defDev) {
            LPWSTR idW = nullptr;
            if (SUCCEEDED(defDev->GetId(&idW)) && idW) {
                defaultId = WideToUtf8(idW);
                CoTaskMemFree(idW);
            }
        }

        ComPtr<IMMDeviceCollection> collection;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) && collection) {
            UINT count = 0;
            collection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                ComPtr<IMMDevice> dev;
                if (FAILED(collection->Item(i, &dev)) || !dev) continue;
                LPWSTR idW = nullptr;
                if (FAILED(dev->GetId(&idW)) || !idW) continue;

                AudioDeviceInfo info;
                info.id = WideToUtf8(idW);
                CoTaskMemFree(idW);
                info.name = ReadDeviceFriendlyName(dev.Get());
                info.isDefault = (!defaultId.empty() && info.id == defaultId);
                result.push_back(std::move(info));
            }
        }
    }

    if (didInit) CoUninitialize();
    return result;
}

bool WasapiCapture::Start(bool loopback, const std::string& deviceId) {
    Stop();
    m_ring.Clear();
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&WasapiCapture::CaptureLoop, this, loopback, deviceId);
    return true;
}

void WasapiCapture::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void WasapiCapture::CaptureLoop(bool loopback, std::string deviceId) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    DWORD taskIndex = 0;
    HANDLE mmcssHandle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    auto interruptibleSleep = [this](int totalMs) {
        for (int t = 0; t < totalMs && m_running.load(std::memory_order_acquire); t += 50) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, totalMs - t)));
        }
    };

    while (m_running.load(std::memory_order_acquire)) {
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&enumerator))) || !enumerator) {
            interruptibleSleep(500);
            continue;
        }

        const EDataFlow flow = loopback ? eRender : eCapture;
        ComPtr<IMMDevice> device;
        if (!deviceId.empty()) {
            std::wstring idW = Utf8ToWide(deviceId);
            enumerator->GetDevice(idW.c_str(), &device);
        }
        if (!device) {
            enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device);
        }
        if (!device) {
            interruptibleSleep(500);
            continue;
        }

        std::string openedDeviceId;
        {
            LPWSTR idW = nullptr;
            if (SUCCEEDED(device->GetId(&idW)) && idW) {
                openedDeviceId = WideToUtf8(idW);
                CoTaskMemFree(idW);
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_nameMutex);
            m_activeDeviceName = ReadDeviceFriendlyName(device.Get());
        }

        ComPtr<IAudioClient> audioClient;
        HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &audioClient);
        if (FAILED(hr) || !audioClient) {
            interruptibleSleep(500);
            continue;
        }

        WAVEFORMATEXTENSIBLE wf = MakeCanonicalFloatFormat();
        DWORD streamFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (loopback) {
            streamFlags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        } else {
            streamFlags |= AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        }

        // 20 ms shared buffer for ultra-low latency
        const REFERENCE_TIME bufferDuration = 200000;
        hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, bufferDuration, 0,
                                     reinterpret_cast<const WAVEFORMATEX*>(&wf), nullptr);
        if (FAILED(hr)) {
            // Fallback without EVENTCALLBACK if driver rejects event-driven capture
            streamFlags &= ~AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
            hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, bufferDuration, 0,
                                         reinterpret_cast<const WAVEFORMATEX*>(&wf), nullptr);
        }
        if (FAILED(hr)) {
            CSLOG_WARN("WASAPI Initialize failed (%s, loopback=%d): 0x%08lX",
                      m_activeDeviceName.c_str(), loopback ? 1 : 0, hr);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        HANDLE sampleEvent = nullptr;
        const bool useEvent = (streamFlags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) != 0;
        if (useEvent) {
            sampleEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!sampleEvent || FAILED(audioClient->SetEventHandle(sampleEvent))) {
                if (sampleEvent) CloseHandle(sampleEvent);
                sampleEvent = nullptr;
            }
        }

        ComPtr<IAudioCaptureClient> captureClient;
        hr = audioClient->GetService(IID_PPV_ARGS(&captureClient));
        if (FAILED(hr) || !captureClient) {
            if (sampleEvent) CloseHandle(sampleEvent);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        hr = audioClient->Start();
        if (FAILED(hr)) {
            if (sampleEvent) CloseHandle(sampleEvent);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        CSLOG_INFO("WASAPI %s started: %s (48000 Hz stereo float32)",
                  loopback ? "Loopback" : "Mic", m_activeDeviceName.c_str());

        std::vector<float> silenceBuf(4800 * kCanonicalChannels, 0.0f);
        bool deviceLost = false;
        auto lastDefaultCheck = std::chrono::steady_clock::now();

        while (m_running.load(std::memory_order_acquire) && !deviceLost) {
            if (sampleEvent) {
                WaitForSingleObject(sampleEvent, 20);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }

            // Detect OS default device switches when tracking the system default endpoint
            if (deviceId.empty() && !openedDeviceId.empty()) {
                auto now = std::chrono::steady_clock::now();
                if (now - lastDefaultCheck >= std::chrono::milliseconds(1000)) {
                    lastDefaultCheck = now;
                    ComPtr<IMMDevice> curDef;
                    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &curDef)) && curDef) {
                        LPWSTR curIdW = nullptr;
                        if (SUCCEEDED(curDef->GetId(&curIdW)) && curIdW) {
                            const std::string curId = WideToUtf8(curIdW);
                            CoTaskMemFree(curIdW);
                            if (curId != openedDeviceId) {
                                CSLOG_INFO("WASAPI default %s device changed; reconnecting...",
                                           loopback ? "output" : "input");
                                deviceLost = true;
                                break;
                            }
                        }
                    }
                }
            }

            UINT32 packetLength = 0;
            hr = captureClient->GetNextPacketSize(&packetLength);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
                deviceLost = true;
                break;
            }

            while (packetLength > 0 && m_running.load(std::memory_order_acquire)) {
                BYTE* data = nullptr;
                UINT32 numFrames = 0;
                DWORD flags = 0;
                hr = captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
                    deviceLost = true;
                    break;
                }

                if (numFrames > 0) {
                    const size_t totalFloats = static_cast<size_t>(numFrames) * kCanonicalChannels;
                    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                        if (silenceBuf.size() < totalFloats) {
                            silenceBuf.assign(totalFloats, 0.0f);
                        }
                        m_ring.Push(silenceBuf.data(), totalFloats);
                    } else {
                        m_ring.Push(reinterpret_cast<const float*>(data), totalFloats);
                    }
                }

                captureClient->ReleaseBuffer(numFrames);
                hr = captureClient->GetNextPacketSize(&packetLength);
                if (FAILED(hr)) {
                    deviceLost = true;
                    break;
                }
            }
        }

        audioClient->Stop();
        if (sampleEvent) CloseHandle(sampleEvent);

        if (deviceLost && m_running.load(std::memory_order_acquire)) {
            CSLOG_WARN("WASAPI device invalidated (%s); reconnecting...", m_activeDeviceName.c_str());
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
    }

    if (mmcssHandle) AvRevertMmThreadCharacteristics(mmcssHandle);
    CoUninitialize();
}

} // namespace camscreen
