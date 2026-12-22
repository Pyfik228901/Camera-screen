#pragma once

#include "audio/LockFreeRingBuffer.h"
#include "platform/IAudioCapture.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_registry;
struct pw_stream;
struct spa_hook;

namespace camscreen {

// Native PipeWire 0.3 audio capture stream (48000 Hz stereo float32) with automatic
// PulseAudio (libpulse-simple) fallback when PipeWire daemon is unavailable.
class PipeWireAudioStream final : public IAudioStreamCapture {
public:
    PipeWireAudioStream() = default;
    ~PipeWireAudioStream() override;

    std::vector<AudioDeviceInfo> EnumerateDevices(bool captureEndpoints) override;
    bool Start(bool loopback, const std::string& deviceId = "") override;
    void Stop() override;

    bool IsRunning() const override { return m_running.load(std::memory_order_acquire); }
    std::string ActiveDeviceName() const override;

    size_t PopSamples(float* outInterleaved, size_t maxFloats) override {
        return m_ring.Pop(outInterleaved, maxFloats);
    }
    size_t AvailableSamples() const override { return m_ring.AvailableRead(); }
    void ClearBuffer() override { m_ring.Clear(); }

private:
    bool StartPipeWire(bool loopback, const std::string& deviceId);
    void PulseFallbackLoop(bool loopback, std::string deviceId);
    void HandlePipeWireProcess();
    static void OnStreamProcess(void* userdata);

    LockFreeRingBuffer<float> m_ring{262144};
    pw_thread_loop* m_loop = nullptr;
    pw_context*     m_context = nullptr;
    pw_core*        m_core = nullptr;
    pw_stream*      m_stream = nullptr;
    spa_hook*       m_hook = nullptr;

    std::thread m_fallbackThread;
    std::atomic<bool> m_running{false};
    mutable std::mutex m_nameMutex;
    std::string m_activeDeviceName = "PipeWire Default";
};

// Isolated Discord audio capture on Linux using PipeWire graph node discovery:
// Matches Stream/Output/Audio nodes by application.name, application.process.binary,
// and node.name across Discord, DiscordCanary, DiscordPTB, Vesktop, WebCord, ArmCord, Equibop, Dorion.
class PipeWireDiscordCapture final : public IProcessAudioCapture {
public:
    PipeWireDiscordCapture() = default;
    ~PipeWireDiscordCapture() override;

    bool Start(uint32_t targetPid = 0, bool allowSystemFallback = true) override;
    void SetTargetProcessHint(const std::string& processName) override {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_processHint = processName;
    }
    void Stop() override;

    bool IsRunning() const override { return m_running.load(std::memory_order_acquire); }
    ProcessLoopbackState State() const override { return m_state.load(std::memory_order_acquire); }
    uint32_t TargetPid() const override { return m_activePid.load(std::memory_order_acquire); }
    std::string StatusText() const override;

    size_t PopSamples(float* outInterleaved, size_t maxFloats) override {
        return m_ring.Pop(outInterleaved, maxFloats);
    }
    size_t AvailableSamples() const override { return m_ring.AvailableRead(); }
    void ClearBuffer() override { m_ring.Clear(); }

private:
    void SetStatus(ProcessLoopbackState st, const std::string& txt);
    void ConnectStreamToNode(const std::string& targetSerialOrName, const std::string& label, uint32_t pid);
    void DisconnectStreamLocked();
    void HandleProcess();

    static void OnRegistryGlobal(void* data, uint32_t id, uint32_t permissions,
                                 const char* type, uint32_t version, const struct spa_dict* props);
    static void OnRegistryGlobalRemove(void* data, uint32_t id);
    static void OnStreamProcess(void* userdata);

    LockFreeRingBuffer<float> m_ring{262144};

    pw_thread_loop* m_loop = nullptr;
    pw_context*     m_context = nullptr;
    pw_core*        m_core = nullptr;
    pw_registry*    m_registry = nullptr;
    spa_hook*       m_registryHook = nullptr;
    pw_stream*      m_stream = nullptr;
    spa_hook*       m_streamHook = nullptr;

    uint32_t m_boundNodeId = 0;
    uint32_t m_requestedPid = 0;
    bool     m_boundIsVoiceNode = false;
    bool     m_allowFallback = true;
    std::string m_processHint;

    std::atomic<bool>                 m_running{false};
    std::atomic<ProcessLoopbackState> m_state{ProcessLoopbackState::Idle};
    std::atomic<uint32_t>             m_activePid{0};
    mutable std::mutex                m_statusMutex;
    std::string                       m_statusText = "Ожидание Discord в PipeWire...";
};

} // namespace camscreen
