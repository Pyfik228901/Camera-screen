#include "platform/windows/ProcessLoopbackCapture.h"
#include "core/Logger.h"

#include <avrt.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <unordered_map>
#include <vector>

namespace camscreen {

using Microsoft::WRL::ComPtr;

namespace {

bool IsDiscordExeName(std::wstring_view name) {
    auto eq = [](std::wstring_view a, std::wstring_view b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (towlower(a[i]) != towlower(b[i])) return false;
        }
        return true;
    };
    return eq(name, L"Discord.exe") || eq(name, L"DiscordPTB.exe") || eq(name, L"DiscordCanary.exe");
}

// Walk parent chain for multi-process apps (e.g. Chrome/Edge/Brave/Opera/Discord) so
// PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE covers the audio utility child process.
DWORD ResolveRootProcessTreePid(DWORD startPid, std::string& outExeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return startPid;

    struct ProcNode { DWORD parentPid; std::wstring name; };
    std::unordered_map<DWORD, ProcNode> procs;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            procs[pe.th32ProcessID] = { pe.th32ParentProcessID, pe.szExeFile };
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    auto it = procs.find(startPid);
    if (it == procs.end()) return 0; // Process already exited

    const std::wstring targetName = it->second.name;
    outExeName = WideToUtf8(targetName);

    auto sameName = [](const std::wstring& a, const std::wstring& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (towlower(a[i]) != towlower(b[i])) return false;
        }
        return true;
    };

    DWORD cur = startPid;
    for (int hops = 0; hops < 8; ++hops) {
        auto cit = procs.find(cur);
        if (cit == procs.end()) break;
        DWORD parent = cit->second.parentPid;
        if (parent == 0 || parent == cur) break;
        auto pit = procs.find(parent);
        if (pit == procs.end() || !sameName(pit->second.name, targetName)) break;
        cur = parent;
    }
    return cur;
}

// Agile COM completion handler required by ActivateAudioInterfaceAsync
class ProcessLoopbackCompletionHandler final : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    ProcessLoopbackCompletionHandler() {
        m_doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ~ProcessLoopbackCompletionHandler() {
        if (m_doneEvent) CloseHandle(m_doneEvent);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
            *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_ref));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        if (op) {
            ComPtr<IUnknown> unk;
            HRESULT hrResult = E_FAIL;
            HRESULT hr = op->GetActivateResult(&hrResult, &unk);
            if (SUCCEEDED(hr) && SUCCEEDED(hrResult) && unk) {
                m_hr = unk.As(&m_client);
            } else {
                m_hr = FAILED(hr) ? hr : hrResult;
            }
        }
        if (m_doneEvent) SetEvent(m_doneEvent);
        return S_OK;
    }

    HRESULT WaitAndGet(IAudioClient** outClient, DWORD timeoutMs = 4000) {
        if (!m_doneEvent) return E_FAIL;
        if (WaitForSingleObject(m_doneEvent, timeoutMs) != WAIT_OBJECT_0) {
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
        if (SUCCEEDED(m_hr) && m_client) {
            *outClient = m_client.Detach();
            return S_OK;
        }
        return m_hr;
    }

private:
    volatile LONG m_ref = 1;
    HANDLE m_doneEvent = nullptr;
    HRESULT m_hr = E_FAIL;
    ComPtr<IAudioClient> m_client;
};

WAVEFORMATEX MakeProcessLoopbackFormat() {
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wf.nChannels = ProcessLoopbackCapture::kChannels;
    wf.nSamplesPerSec = ProcessLoopbackCapture::kSampleRate;
    wf.wBitsPerSample = 32;
    wf.nBlockAlign = wf.nChannels * (wf.wBitsPerSample / 8);
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
    wf.cbSize = 0;
    return wf;
}

} // namespace

ProcessLoopbackCapture::~ProcessLoopbackCapture() {
    Stop();
}

DiscordProcessInfo ProcessLoopbackCapture::DetectDiscordProcess() {
    DiscordProcessInfo result{};

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return result;

    struct ProcEntry {
        DWORD pid;
        DWORD parentPid;
        std::wstring name;
    };
    std::vector<ProcEntry> discordProcs;
    std::unordered_map<DWORD, bool> isDiscordPid;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (IsDiscordExeName(pe.szExeFile)) {
                discordProcs.push_back({pe.th32ProcessID, pe.th32ParentProcessID, pe.szExeFile});
                isDiscordPid[pe.th32ProcessID] = true;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    if (discordProcs.empty()) return result;

    // Pick the root Discord process that owns the LARGEST subtree of child processes
    // (Electron main process hosting AudioService + renderer/discord_voice.node),
    // rather than an unrelated helper/updater root with 0 children.
    std::unordered_map<DWORD, int> descendantCount;
    for (const auto& p : discordProcs) {
        DWORD cur = p.pid;
        for (int hops = 0; hops < 8; ++hops) {
            DWORD parent = 0;
            for (const auto& q : discordProcs) {
                if (q.pid == cur) { parent = q.parentPid; break; }
            }
            if (parent == 0 || isDiscordPid.find(parent) == isDiscordPid.end()) {
                descendantCount[cur] += 1;
                break;
            }
            cur = parent;
        }
    }

    const ProcEntry* root = &discordProcs.front();
    int bestTreeSize = -1;
    for (const auto& p : discordProcs) {
        if (isDiscordPid.find(p.parentPid) == isDiscordPid.end()) {
            const int sz = descendantCount[p.pid];
            if (sz > bestTreeSize) {
                bestTreeSize = sz;
                root = &p;
            }
        }
    }

    result.rootPid = root->pid;
    result.exeName = WideToUtf8(root->name);
    result.childCount = (bestTreeSize > 0) ? bestTreeSize : static_cast<int>(discordProcs.size());
    return result;
}

bool ProcessLoopbackCapture::Start(uint32_t targetPid, bool allowSystemFallback) {
    Stop();
    m_ring.Clear();
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&ProcessLoopbackCapture::WorkerLoop, this, static_cast<DWORD>(targetPid), allowSystemFallback);
    return true;
}

void ProcessLoopbackCapture::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    m_state.store(ProcessLoopbackState::Idle, std::memory_order_release);
    m_activePid.store(0, std::memory_order_release);
}

std::string ProcessLoopbackCapture::StatusText() const {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    return m_statusText;
}

HRESULT ProcessLoopbackCapture::ActivateProcessAudioClient(DWORD pid, IAudioClient** outClient) {
    if (!outClient || pid == 0) return E_INVALIDARG;
    *outClient = nullptr;

    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    params.ProcessLoopbackParams.TargetProcessId = pid;

    PROPVARIANT activateParams{};
    activateParams.vt = VT_BLOB;
    activateParams.blob.cbSize = sizeof(params);
    activateParams.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    auto* handler = new ProcessLoopbackCompletionHandler();
    ComPtr<IActivateAudioInterfaceAsyncOperation> asyncOp;
    HRESULT hr = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &activateParams,
        handler,
        &asyncOp);

    if (SUCCEEDED(hr)) {
        hr = handler->WaitAndGet(outClient, 4000);
    }
    handler->Release();
    return hr;
}

bool ProcessLoopbackCapture::RunAudioClientLoop(IAudioClient* client, bool isProcessLoopback, DWORD monitorPid) {
    if (!client) return false;

    WAVEFORMATEX wf = MakeProcessLoopbackFormat();
    // Request AUTOCONVERTPCM + SRC_DEFAULT_QUALITY for clean 48 kHz conversion even on 44.1 kHz endpoints;
    // fall back progressively if a specific Windows build/driver rejects any optional flag.
    const DWORD baseFlags = AUDCLNT_STREAMFLAGS_LOOPBACK;
    const DWORD attempts[4] = {
        baseFlags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        baseFlags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        baseFlags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        baseFlags
    };

    DWORD flags = baseFlags;
    HRESULT hr = E_FAIL;
    for (DWORD f : attempts) {
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, f, 100000 /* 10 ms */, 0, &wf, nullptr);
        if (SUCCEEDED(hr)) {
            flags = f;
            break;
        }
    }
    if (FAILED(hr)) {
        CSLOG_WARN("ProcessLoopback: IAudioClient::Initialize failed: 0x%08lX", hr);
        return false;
    }

    HANDLE evt = nullptr;
    if (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) {
        evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!evt || FAILED(client->SetEventHandle(evt))) {
            if (evt) CloseHandle(evt);
            evt = nullptr;
        }
    }

    ComPtr<IAudioCaptureClient> cap;
    hr = client->GetService(IID_PPV_ARGS(&cap));
    if (FAILED(hr) || !cap) {
        if (evt) CloseHandle(evt);
        return false;
    }

    hr = client->Start();
    if (FAILED(hr)) {
        if (evt) CloseHandle(evt);
        return false;
    }

    HANDLE procWatch = (isProcessLoopback && monitorPid != 0)
        ? OpenProcess(SYNCHRONIZE, FALSE, monitorPid) : nullptr;
    auto lastAliveCheck = std::chrono::steady_clock::now();

    std::vector<float> silenceBuf(4800 * kChannels, 0.0f);
    bool lost = false;

    while (m_running.load(std::memory_order_acquire) && !lost) {
        if (evt) {
            WaitForSingleObject(evt, 25);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        if (procWatch) {
            auto now = std::chrono::steady_clock::now();
            if (now - lastAliveCheck >= std::chrono::milliseconds(500)) {
                lastAliveCheck = now;
                if (WaitForSingleObject(procWatch, 0) == WAIT_OBJECT_0) {
                    CSLOG_INFO("ProcessLoopback: target PID %lu exited.", monitorPid);
                    lost = true;
                    break;
                }
            }
        }

        UINT32 packetSize = 0;
        hr = cap->GetNextPacketSize(&packetSize);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
            lost = true;
            break;
        }

        while (packetSize > 0 && m_running.load(std::memory_order_acquire)) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD bufFlags = 0;
            hr = cap->GetBuffer(&data, &frames, &bufFlags, nullptr, nullptr);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED || FAILED(hr)) {
                lost = true;
                break;
            }
            if (frames > 0) {
                const size_t floats = static_cast<size_t>(frames) * kChannels;
                if ((bufFlags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                    if (silenceBuf.size() < floats) silenceBuf.assign(floats, 0.0f);
                    m_ring.Push(silenceBuf.data(), floats);
                } else {
                    m_ring.Push(reinterpret_cast<const float*>(data), floats);
                }
            }
            cap->ReleaseBuffer(frames);
            if (FAILED(cap->GetNextPacketSize(&packetSize))) {
                lost = true;
                break;
            }
        }
    }

    client->Stop();
    if (evt) CloseHandle(evt);
    if (procWatch) CloseHandle(procWatch);
    return !lost;
}

void ProcessLoopbackCapture::WorkerLoop(DWORD requestedPid, bool allowSystemFallback) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    auto setStatus = [this](ProcessLoopbackState st, const std::string& txt) {
        m_state.store(st, std::memory_order_release);
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_statusText = txt;
    };

    while (m_running.load(std::memory_order_acquire)) {
        DWORD pid = requestedPid;
        std::string procName = "Discord.exe";
        if (pid == 0) {
            DiscordProcessInfo info = DetectDiscordProcess();
            pid = info.rootPid;
            if (!info.exeName.empty()) procName = info.exeName;
        } else {
            DWORD rootPid = ResolveRootProcessTreePid(pid, procName);
            if (rootPid == 0) {
                m_activePid.store(0, std::memory_order_release);
                setStatus(ProcessLoopbackState::SearchingDiscord, "Выбранный процесс завершён");
                for (int i = 0; i < 10 && m_running.load(std::memory_order_acquire); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
                continue;
            }
            pid = rootPid;
        }

        if (pid == 0) {
            m_activePid.store(0, std::memory_order_release);
            setStatus(ProcessLoopbackState::SearchingDiscord, "Discord не запущен — ожидание Discord.exe...");
            for (int i = 0; i < 10 && m_running.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            continue;
        }

        m_activePid.store(pid, std::memory_order_release);
        ComPtr<IAudioClient> procClient;
        HRESULT hr = ActivateProcessAudioClient(pid, &procClient);
        if (SUCCEEDED(hr) && procClient) {
            setStatus(ProcessLoopbackState::ActiveProcessLoopback,
                      "Изолированный захват " + procName + " (PID " + std::to_string(pid) + ")");
            CSLOG_INFO("Process-Specific WASAPI Loopback active on %s (PID %lu)", procName.c_str(), pid);
            RunAudioClientLoop(procClient.Get(), true, pid);
            continue;
        }

        // Process loopback is supported natively on Windows 10 build 20348+ and Windows 11.
        CSLOG_WARN("Process-Specific Loopback unavailable (hr=0x%08lX); OS may be Win10 < 20348.", hr);
        if (allowSystemFallback) {
            setStatus(ProcessLoopbackState::OsUnsupportedFallback,
                      "Резервный системный Loopback (" + procName + " PID " + std::to_string(pid) + ")");
            ComPtr<IMMDeviceEnumerator> enumerator;
            ComPtr<IMMDevice> defRender;
            ComPtr<IAudioClient> fallbackClient;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           IID_PPV_ARGS(&enumerator))) &&
                SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defRender)) &&
                SUCCEEDED(defRender->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &fallbackClient))) {
                RunAudioClientLoop(fallbackClient.Get(), false, 0);
                continue;
            }
        } else {
            setStatus(ProcessLoopbackState::Error,
                      "Process Loopback требует Windows 11 / Win10 build 20348+");
        }

        for (int i = 0; i < 15 && m_running.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    CoUninitialize();
}

} // namespace camscreen
