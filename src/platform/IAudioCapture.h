#pragma once

#include "platform/Types.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace camscreen {

// Abstract microphone / system loopback stream outputting canonical 48000 Hz stereo float32.
class IAudioStreamCapture {
public:
    static constexpr uint32_t kCanonicalSampleRate = 48000;
    static constexpr uint32_t kCanonicalChannels   = 2;

    virtual ~IAudioStreamCapture() = default;

    virtual std::vector<AudioDeviceInfo> EnumerateDevices(bool captureEndpoints) = 0;
    virtual bool Start(bool loopback, const std::string& deviceId = "") = 0;
    virtual void Stop() = 0;

    virtual bool IsRunning() const = 0;
    virtual std::string ActiveDeviceName() const = 0;

    // Pop interleaved stereo float32 samples from internal lock-free ring buffer.
    virtual size_t PopSamples(float* outInterleaved, size_t maxFloats) = 0;
    virtual size_t AvailableSamples() const = 0;
    virtual void ClearBuffer() = 0;
};

// Abstract isolated per-application audio capture for Discord calls.
// Windows: ActivateAudioInterfaceAsync + AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS.
// Linux:   PipeWire graph stream targeting Discord/Vesktop/WebCord/Canary nodes (PulseAudio fallback).
class IProcessAudioCapture {
public:
    static constexpr uint32_t kSampleRate = 48000;
    static constexpr uint32_t kChannels   = 2;

    virtual ~IProcessAudioCapture() = default;

    virtual bool Start(uint32_t targetPid = 0, bool allowSystemFallback = true) = 0;
    virtual void SetTargetProcessHint(const std::string& processName) { (void)processName; }
    virtual void Stop() = 0;

    virtual bool IsRunning() const = 0;
    virtual ProcessLoopbackState State() const = 0;
    virtual uint32_t TargetPid() const = 0;
    virtual std::string StatusText() const = 0;

    virtual size_t PopSamples(float* outInterleaved, size_t maxFloats) = 0;
    virtual size_t AvailableSamples() const = 0;
    virtual void ClearBuffer() = 0;
};

} // namespace camscreen
