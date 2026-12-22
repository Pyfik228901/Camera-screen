#pragma once

#include "audio/LockFreeRingBuffer.h"
#include "platform/IAudioCapture.h"
#include "platform/windows/WinCompat.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace camscreen {

class WasapiCapture final : public IAudioStreamCapture {
public:
    WasapiCapture() = default;
    ~WasapiCapture() override;

    std::vector<AudioDeviceInfo> EnumerateDevices(bool captureEndpoints) override;
    bool Start(bool loopback, const std::string& deviceId = "") override;
    void Stop() override;

    bool IsRunning() const override { return m_running.load(std::memory_order_acquire); }
    std::string ActiveDeviceName() const override {
        std::lock_guard<std::mutex> lock(m_nameMutex);
        return m_activeDeviceName;
    }

    size_t PopSamples(float* outInterleaved, size_t maxFloats) override {
        return m_ring.Pop(outInterleaved, maxFloats);
    }
    size_t AvailableSamples() const override { return m_ring.AvailableRead(); }
    void ClearBuffer() override { m_ring.Clear(); }

private:
    void CaptureLoop(bool loopback, std::string deviceId);

    LockFreeRingBuffer<float> m_ring{262144};
    std::thread m_thread;
    std::atomic<bool> m_running{false};
    mutable std::mutex m_nameMutex;
    std::string m_activeDeviceName;
};

} // namespace camscreen
