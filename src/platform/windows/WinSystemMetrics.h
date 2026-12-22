#pragma once

#include "platform/Types.h"
#include <atomic>
#include <cstdint>
#include <thread>

struct IDXGIAdapter3;

namespace camscreen {

// Samples real GPU utilization via Windows PDH GPU Engine counters, DXGI VRAM telemetry,
// and process CPU usage on a low-priority background thread (zero UI stall).
class SystemMetrics {
public:
    SystemMetrics() = default;
    ~SystemMetrics();

    void Start(IDXGIAdapter3* adapter);
    void Stop();

    TelemetrySnapshot GetSnapshot() const;

private:
    void WorkerLoop();

    IDXGIAdapter3* m_adapter = nullptr; // Borrowed non-owning while D3D12Context lives
    std::thread m_thread;
    std::atomic<bool> m_running{false};

    std::atomic<float> m_gpuLoad{0.0f};
    std::atomic<float> m_cpuLoad{0.0f};
    std::atomic<uint64_t> m_vramUsedMB{0};
    std::atomic<uint64_t> m_vramBudgetMB{0};
};

} // namespace camscreen
