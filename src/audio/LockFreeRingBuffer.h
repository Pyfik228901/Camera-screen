#pragma once

#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>
#include <algorithm>

namespace camscreen {

// Wait-free Single-Producer Single-Consumer (SPSC) lock-free ring buffer.
// Capacity is always rounded up to a power of two for fast bitmask indexing.
template <typename T>
class LockFreeRingBuffer {
public:
    explicit LockFreeRingBuffer(size_t minCapacity = 262144) {
        size_t cap = 1024;
        while (cap < minCapacity) cap <<= 1;
        m_mask = cap - 1;
        m_buffer.resize(cap);
    }

    size_t Capacity() const { return m_buffer.size() - 1; }

    size_t AvailableRead() const {
        const size_t w = m_writePos.load(std::memory_order_acquire);
        const size_t r = m_readPos.load(std::memory_order_relaxed);
        return (w - r) & m_mask;
    }

    size_t AvailableWrite() const {
        return Capacity() - AvailableRead();
    }

    size_t Push(const T* data, size_t count) {
        if (!data || count == 0) return 0;
        const size_t w = m_writePos.load(std::memory_order_relaxed);
        const size_t r = m_readPos.load(std::memory_order_acquire);
        const size_t avail = (r - w - 1) & m_mask;
        const size_t toWrite = std::min(count, avail);
        if (toWrite == 0) return 0;

        const size_t firstPart = std::min(toWrite, m_buffer.size() - w);
        std::memcpy(&m_buffer[w], data, firstPart * sizeof(T));
        const size_t secondPart = toWrite - firstPart;
        if (secondPart > 0) {
            std::memcpy(&m_buffer[0], data + firstPart, secondPart * sizeof(T));
        }

        m_writePos.store((w + toWrite) & m_mask, std::memory_order_release);
        return toWrite;
    }

    size_t Pop(T* outData, size_t maxCount) {
        if (!outData || maxCount == 0) return 0;
        const size_t r = m_readPos.load(std::memory_order_relaxed);
        const size_t w = m_writePos.load(std::memory_order_acquire);
        const size_t avail = (w - r) & m_mask;
        const size_t toRead = std::min(maxCount, avail);
        if (toRead == 0) return 0;

        const size_t firstPart = std::min(toRead, m_buffer.size() - r);
        std::memcpy(outData, &m_buffer[r], firstPart * sizeof(T));
        const size_t secondPart = toRead - firstPart;
        if (secondPart > 0) {
            std::memcpy(outData + firstPart, &m_buffer[0], secondPart * sizeof(T));
        }

        m_readPos.store((r + toRead) & m_mask, std::memory_order_release);
        return toRead;
    }

    void Clear() {
        const size_t w = m_writePos.load(std::memory_order_acquire);
        m_readPos.store(w, std::memory_order_release);
    }

private:
    std::vector<T> m_buffer;
    size_t m_mask = 0;

    alignas(64) std::atomic<size_t> m_writePos{0};
    alignas(64) std::atomic<size_t> m_readPos{0};
};

} // namespace camscreen
