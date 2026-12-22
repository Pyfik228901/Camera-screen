#include "platform/windows/WinSystemMetrics.h"
#include "platform/windows/WinCompat.h"

#include <pdh.h>
#include <pdhmsg.h>
#include <algorithm>
#include <vector>
#include <chrono>

namespace camscreen {

SystemMetrics::~SystemMetrics() {
    Stop();
}

void SystemMetrics::Start(IDXGIAdapter3* adapter) {
    Stop();
    m_adapter = adapter;
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&SystemMetrics::WorkerLoop, this);
}

void SystemMetrics::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    m_adapter = nullptr;
}

TelemetrySnapshot SystemMetrics::GetSnapshot() const {
    TelemetrySnapshot s;
    s.gpuLoadPercent = m_gpuLoad.load(std::memory_order_relaxed);
    s.cpuLoadPercent = m_cpuLoad.load(std::memory_order_relaxed);
    s.vramUsedMB     = m_vramUsedMB.load(std::memory_order_relaxed);
    s.vramBudgetMB   = m_vramBudgetMB.load(std::memory_order_relaxed);
    return s;
}

static uint64_t FileTimeToU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

void SystemMetrics::WorkerLoop() {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER gpuCounter = nullptr;
    bool pdhOk = false;

    if (PdhOpenQueryW(nullptr, 0, &query) == ERROR_SUCCESS) {
        if (PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &gpuCounter) == ERROR_SUCCESS) {
            PdhCollectQueryData(query);
            pdhOk = true;
        }
    }

    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    const double numProcs = std::max(1.0, static_cast<double>(sysInfo.dwNumberOfProcessors));

    FILETIME prevCreation{}, prevExit{}, prevKernel{}, prevUser{};
    FILETIME prevSysTime{};
    GetProcessTimes(GetCurrentProcess(), &prevCreation, &prevExit, &prevKernel, &prevUser);
    GetSystemTimeAsFileTime(&prevSysTime);

    std::vector<uint8_t> pdhBuf;

    while (m_running.load(std::memory_order_acquire)) {
        for (int i = 0; i < 10 && m_running.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!m_running.load(std::memory_order_acquire)) break;

        // 1. DXGI VRAM telemetry
        if (m_adapter) {
            DXGI_QUERY_VIDEO_MEMORY_INFO memInfo{};
            if (SUCCEEDED(m_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memInfo))) {
                m_vramUsedMB.store(memInfo.CurrentUsage / (1024 * 1024), std::memory_order_relaxed);
                m_vramBudgetMB.store(memInfo.Budget / (1024 * 1024), std::memory_order_relaxed);
            }
        }

        // 2. Process CPU usage
        FILETIME creation{}, exitT{}, kernel{}, user{}, nowSys{};
        if (GetProcessTimes(GetCurrentProcess(), &creation, &exitT, &kernel, &user)) {
            GetSystemTimeAsFileTime(&nowSys);
            uint64_t dProc = (FileTimeToU64(kernel) - FileTimeToU64(prevKernel)) +
                             (FileTimeToU64(user) - FileTimeToU64(prevUser));
            uint64_t dWall = FileTimeToU64(nowSys) - FileTimeToU64(prevSysTime);
            if (dWall > 0) {
                double pct = (static_cast<double>(dProc) / static_cast<double>(dWall)) * 100.0 / numProcs;
                m_cpuLoad.store(static_cast<float>(std::clamp(pct, 0.0, 100.0)), std::memory_order_relaxed);
            }
            prevKernel = kernel;
            prevUser = user;
            prevSysTime = nowSys;
        }

        // 3. GPU utilization via PDH GPU Engine(*)
        if (pdhOk && PdhCollectQueryData(query) == ERROR_SUCCESS) {
            DWORD bufSize = 0;
            DWORD itemCount = 0;
            PDH_STATUS st = PdhGetFormattedCounterArrayW(gpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
            if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bufSize > 0) {
                pdhBuf.resize(bufSize);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(pdhBuf.data());
                if (PdhGetFormattedCounterArrayW(gpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount, items) == ERROR_SUCCESS) {
                    // Sum engtype_3D and engtype_VideoEncode across processes, take peak engine load
                    double sum3d = 0.0;
                    double sumEnc = 0.0;
                    for (DWORD i = 0; i < itemCount; ++i) {
                        if (items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
                        const wchar_t* name = items[i].szName;
                        if (!name) continue;
                        if (wcsstr(name, L"engtype_3D")) {
                            sum3d += items[i].FmtValue.doubleValue;
                        } else if (wcsstr(name, L"engtype_VideoEncode") || wcsstr(name, L"engtype_VideoCodec")) {
                            sumEnc += items[i].FmtValue.doubleValue;
                        }
                    }
                    double gpuPct = std::clamp(std::max(sum3d, sumEnc), 0.0, 100.0);
                    m_gpuLoad.store(static_cast<float>(gpuPct), std::memory_order_relaxed);
                }
            }
        }
    }

    if (query) {
        PdhCloseQuery(query);
    }
}

} // namespace camscreen
