#include "core/Clock.h"

namespace camscreen {

int64_t MasterClock::NowNs() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
}

void MasterClock::Start() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_startNs = NowNs();
    m_pauseStartNs = 0;
    m_accumulatedPausedNs = 0;
    m_paused.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
}

void MasterClock::Pause() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_running.load(std::memory_order_relaxed) || m_paused.load(std::memory_order_relaxed)) {
        return;
    }
    m_pauseStartNs = NowNs();
    m_paused.store(true, std::memory_order_release);
}

void MasterClock::Resume() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_running.load(std::memory_order_relaxed) || !m_paused.load(std::memory_order_relaxed)) {
        return;
    }
    const int64_t now = NowNs();
    if (now > m_pauseStartNs) {
        m_accumulatedPausedNs += (now - m_pauseStartNs);
    }
    m_pauseStartNs = 0;
    m_paused.store(false, std::memory_order_release);
}

void MasterClock::Stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_running.store(false, std::memory_order_release);
    m_paused.store(false, std::memory_order_release);
}

int64_t MasterClock::ToRecordingHns(int64_t nowNs) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_running.load(std::memory_order_relaxed)) {
        return 0;
    }
    const int64_t effectiveNow = m_paused.load(std::memory_order_relaxed) ? m_pauseStartNs : nowNs;
    int64_t elapsedNs = effectiveNow - m_startNs - m_accumulatedPausedNs;
    if (elapsedNs < 0) elapsedNs = 0;
    return elapsedNs / 100LL;
}

} // namespace camscreen
