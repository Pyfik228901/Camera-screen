#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

namespace camscreen {

// Unified high-resolution monotonic clock (std::chrono::steady_clock -> QPC on Windows,
// CLOCK_MONOTONIC on Linux) shared across video capture, audio engine, and encoders.
// Recording timestamps are expressed in 100-ns HNS ticks (10,000,000 ticks/sec).
class MasterClock {
public:
    MasterClock() = default;

    static int64_t NowNs();
    static int64_t NsToHns(int64_t ns) { return ns > 0 ? (ns / 100LL) : 0; }

    void Start();
    void Pause();
    void Resume();
    void Stop();

    bool IsRunning() const { return m_running.load(std::memory_order_acquire); }
    bool IsPaused()  const { return m_paused.load(std::memory_order_acquire); }

    int64_t ToRecordingHns(int64_t nowNs) const;
    int64_t CurrentRecordingHns() const { return ToRecordingHns(NowNs()); }
    double  CurrentRecordingSeconds() const { return static_cast<double>(CurrentRecordingHns()) / 10000000.0; }

private:
    mutable std::mutex m_mutex;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    int64_t m_startNs = 0;
    int64_t m_pauseStartNs = 0;
    int64_t m_accumulatedPausedNs = 0;
};

} // namespace camscreen
