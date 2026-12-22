#pragma once

#include "audio/AudioEngine.h"
#include "core/Clock.h"
#include "core/Config.h"
#include "encoder/AudioFileEncoder.h"
#include "platform/IGraphicsBackend.h"
#include "platform/IScreenCapture.h"
#include "platform/IVideoEncoder.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace camscreen {

struct RecordingStats {
    bool        isRecording   = false;
    bool        isPaused      = false;
    double      elapsedSec    = 0.0;
    float       encodedFps    = 0.0f;
    float       bitrateMbps   = 0.0f;
    uint64_t    encodedFrames = 0;
    uint64_t    droppedFrames = 0;
    uint64_t    bytesWritten  = 0;
    std::string activeEncoder;
    std::string lastOutputPath;
    std::string lastError;
};

// Cross-platform multi-threaded recording pipeline orchestrating GPU zero-copy video encoding
// and lock-free audio recording across Screen, Voice, and Discord Call modes.
class RecordingSession {
public:
    RecordingSession() = default;
    ~RecordingSession();

    bool Start(const AppConfig& config,
               IGraphicsBackend* gfx,
               IScreenCapture* capture,
               AudioEngine* audio);
    void Pause();
    void Resume();
    void Stop();

    bool IsRecording() const { return m_recording.load(std::memory_order_acquire); }
    bool IsPaused()    const { return m_clock.IsPaused(); }

    RecordingStats GetStats() const;

private:
    void VideoAudioLoop(AppConfig cfg);
    void AudioOnlyLoop(AppConfig cfg, bool multitrack);

    static std::filesystem::path BuildOutputPath(const std::string& dirUtf8,
                                                 const char* prefix,
                                                 const char* ext);
    static void ComputeOutputResolution(const AppConfig& cfg,
                                        uint32_t srcW, uint32_t srcH,
                                        uint32_t& outW, uint32_t& outH,
                                        CropUvRect& outCrop);

    IGraphicsBackend* m_gfx = nullptr;
    IScreenCapture*   m_capture = nullptr;
    AudioEngine*      m_audio = nullptr;

    MasterClock                    m_clock;
    std::unique_ptr<IVideoEncoder> m_videoEncoder;
    AudioFileEncoder               m_audioEncoder0;
    AudioFileEncoder               m_audioEncoder1;

    std::thread m_worker;
    std::atomic<bool> m_recording{false};
    std::atomic<bool> m_stopRequested{false};

    std::atomic<float>    m_encodedFps{0.0f};
    std::atomic<float>    m_bitrateMbps{0.0f};
    std::atomic<uint64_t> m_encodedFrames{0};
    std::atomic<uint64_t> m_droppedFrames{0};
    std::atomic<uint64_t> m_bytesWritten{0};

    mutable std::mutex m_infoMutex;
    std::string m_activeEncoder;
    std::string m_lastOutputPath;
    std::string m_lastError;
};

} // namespace camscreen
