#pragma once

#include "audio/LockFreeRingBuffer.h"
#include "platform/IAudioCapture.h"
#include "platform/windows/WinCompat.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace camscreen {

struct DiscordProcessInfo {
    DWORD rootPid = 0;
    std::string exeName;
    int childCount = 0;
};

class ProcessLoopbackCapture final : public IProcessAudioCapture {
public:
    ProcessLoopbackCapture() = default;
    ~ProcessLoopbackCapture() override;

    static DiscordProcessInfo DetectDiscordProcess();

    bool Start(uint32_t targetPid = 0, bool allowSystemFallback = true) override;
    void SetTargetProcessHint(const std::string& processName) override {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_processHint = processName;
    }
    void Stop() override;

    bool IsRunning() const override { return m_running.load(std::memory_order_acquire); }
    ProcessLoopbackState State() const override { return m_state.load(std::memory_order_acquire); }
    uint32_t TargetPid() const override { return static_cast<uint32_t>(m_activePid.load(std::memory_order_acquire)); }
    std::string StatusText() const override;

    size_t PopSamples(float* outInterleaved, size_t maxFloats) override {
        return m_ring.Pop(outInterleaved, maxFloats);
    }
    size_t AvailableSamples() const override { return m_ring.AvailableRead(); }
    void ClearBuffer() override { m_ring.Clear(); }

private:
    void WorkerLoop(DWORD requestedPid, bool allowSystemFallback);
    HRESULT ActivateProcessAudioClient(DWORD pid, IAudioClient** outClient);
    bool RunAudioClientLoop(IAudioClient* client, bool isProcessLoopback, DWORD monitorPid);

    LockFreeRingBuffer<float> m_ring{262144};
    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<ProcessLoopbackState> m_state{ProcessLoopbackState::Idle};
    std::atomic<DWORD> m_activePid{0};

    mutable std::mutex m_statusMutex;
    std::string m_statusText = "Ожидание Discord.exe...";
    std::string m_processHint;
};

} // namespace camscreen
