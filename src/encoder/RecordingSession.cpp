#include "encoder/RecordingSession.h"
#include "core/Logger.h"
#include "platform/PlatformFactory.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>

namespace camscreen {

namespace {

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path Utf8ToPath(const std::string& s) {
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t*>(s.data()),
        reinterpret_cast<const char8_t*>(s.data() + s.size())));
}

} // namespace

RecordingSession::~RecordingSession() {
    Stop();
}

std::filesystem::path RecordingSession::BuildOutputPath(const std::string& dirUtf8,
                                                        const char* suffix,
                                                        const char* ext) {
    std::filesystem::path dir = dirUtf8.empty() ? std::filesystem::path(".") : Utf8ToPath(dirUtf8);
    try {
        std::filesystem::create_directories(dir);
    } catch (...) {
    }

    const std::time_t tt = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif

    char name[160];
    if (suffix && suffix[0] != '\0') {
        std::snprintf(name, sizeof(name), "Camera-Screen_%04d-%02d-%02d_%02d-%02d-%02d_%s%s",
                      tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                      tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec,
                      suffix, ext);
    } else {
        std::snprintf(name, sizeof(name), "Camera-Screen_%04d-%02d-%02d_%02d-%02d-%02d%s",
                      tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                      tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec,
                      ext);
    }
    return dir / name;
}

void RecordingSession::ComputeOutputResolution(const AppConfig& cfg,
                                               uint32_t srcW, uint32_t srcH,
                                               uint32_t& outW, uint32_t& outH,
                                               CropUvRect& outCrop) {
    outCrop = {0.0f, 0.0f, 1.0f, 1.0f};
    uint32_t effW = srcW;
    uint32_t effH = srcH;

    if (cfg.activeMode == AppMode::Screen && cfg.captureSource == CaptureSourceType::Region &&
        srcW > 64 && srcH > 64) {
        int32_t rx = std::clamp<int32_t>(cfg.region.x, 0, static_cast<int32_t>(srcW) - 64);
        int32_t ry = std::clamp<int32_t>(cfg.region.y, 0, static_cast<int32_t>(srcH) - 64);
        int32_t rw = std::clamp<int32_t>(cfg.region.width, 64, static_cast<int32_t>(srcW) - rx);
        int32_t rh = std::clamp<int32_t>(cfg.region.height, 64, static_cast<int32_t>(srcH) - ry);
        outCrop.u0    = static_cast<float>(rx) / static_cast<float>(srcW);
        outCrop.v0    = static_cast<float>(ry) / static_cast<float>(srcH);
        outCrop.uSize = static_cast<float>(rw) / static_cast<float>(srcW);
        outCrop.vSize = static_cast<float>(rh) / static_cast<float>(srcH);
        effW = static_cast<uint32_t>(rw);
        effH = static_cast<uint32_t>(rh);
    } else if (cfg.activeMode == AppMode::Screen && cfg.captureSource == CaptureSourceType::Window &&
               cfg.cropBrowserHeader && srcW > 64 && srcH > 64) {
        const int32_t left   = std::clamp<int32_t>(cfg.browserCropLeft, 0, static_cast<int32_t>(srcW) - 64);
        const int32_t right  = std::clamp<int32_t>(cfg.browserCropRight, 0, static_cast<int32_t>(srcW) - left - 64);
        const int32_t top    = std::clamp<int32_t>(cfg.browserCropTop, 0, static_cast<int32_t>(srcH) - 64);
        const int32_t bottom = std::clamp<int32_t>(cfg.browserCropBottom, 0, static_cast<int32_t>(srcH) - top - 64);
        const int32_t cw = std::max<int32_t>(64, static_cast<int32_t>(srcW) - left - right);
        const int32_t ch = std::max<int32_t>(64, static_cast<int32_t>(srcH) - top - bottom);
        outCrop.u0    = static_cast<float>(left) / static_cast<float>(srcW);
        outCrop.v0    = static_cast<float>(top) / static_cast<float>(srcH);
        outCrop.uSize = static_cast<float>(cw) / static_cast<float>(srcW);
        outCrop.vSize = static_cast<float>(ch) / static_cast<float>(srcH);
        effW = static_cast<uint32_t>(cw);
        effH = static_cast<uint32_t>(ch);
    }

    switch (cfg.resolutionPreset) {
        case ResolutionPreset::P1080: outW = 1920; outH = 1080; break;
        case ResolutionPreset::P1440: outW = 2560; outH = 1440; break;
        case ResolutionPreset::P720:  outW = 1280; outH = 720;  break;
        case ResolutionPreset::Native:
        default:
            outW = effW;
            outH = effH;
            break;
    }

    outW = std::max(64u, outW & ~1u);
    outH = std::max(64u, outH & ~1u);
}

bool RecordingSession::Start(const AppConfig& config,
                             IGraphicsBackend* gfx,
                             IScreenCapture* capture,
                             AudioEngine* audio) {
    if (m_recording.load(std::memory_order_acquire)) return false;

    m_gfx = gfx;
    m_capture = capture;
    m_audio = audio;

    {
        std::lock_guard<std::mutex> lock(m_infoMutex);
        m_lastError.clear();
        m_activeEncoder.clear();
    }

    m_encodedFps.store(0.0f, std::memory_order_relaxed);
    m_bitrateMbps.store(0.0f, std::memory_order_relaxed);
    m_encodedFrames.store(0, std::memory_order_relaxed);
    m_droppedFrames.store(0, std::memory_order_relaxed);
    m_bytesWritten.store(0, std::memory_order_relaxed);

    const bool wantVideo = (config.activeMode == AppMode::Screen) ||
                           (config.activeMode == AppMode::DiscordCall && config.discordCaptureVideo);

    if (wantVideo) {
        if (!m_gfx || !m_capture || !m_capture->IsCapturing()) {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            m_lastError = "Нет активного источника видеозахвата.";
            return false;
        }

        CapturedFrameView probeFrame{};
        bool gotFrame = false;
        for (int i = 0; i < 45; ++i) {
            if (m_capture->GetLatestFrame(probeFrame) && probeFrame.width > 0 && probeFrame.height > 0) {
                gotFrame = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        if (!gotFrame) {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            m_lastError = "Не получен кадр от источника захвата.";
            return false;
        }

        uint32_t outW = 0, outH = 0;
        CropUvRect crop{};
        ComputeOutputResolution(config, probeFrame.width, probeFrame.height, outW, outH, crop);

        if (!m_gfx->InitColorConverter(outW, outH, m_capture->NativeInteropDevice())) {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            m_lastError = "Ошибка инициализации GPU конвертера BGRA->NV12.";
            return false;
        }

        const char* ext = (config.videoContainer == VideoContainer::MKV) ? ".mkv" : ".mp4";
        std::filesystem::path outPath = BuildOutputPath(config.outputDirectory, "", ext);

        AudioRoutingConfig routing{};
        int audioTracks = 1;
        std::string track0Name = "Mix";
        std::string track1Name = "Microphone";

        if (config.activeMode == AppMode::DiscordCall) {
            routing.enableMic     = true;
            routing.enableDiscord = true;
            routing.enableSystem  = false;
            routing.multitrack    = config.discordMultitrack;
            audioTracks           = config.discordMultitrack ? 2 : 1;
            track0Name            = config.discordMultitrack ? "Discord" : "Discord + Mic";
            track1Name            = "Microphone";
        } else {
            const bool winOnlyAudio = (config.captureSource == CaptureSourceType::Window) &&
                                      config.recordWindowAudioOnly &&
                                      (config.activeWindowPid != 0);
            routing.enableMic     = config.recordMicAudio;
            routing.enableSystem  = winOnlyAudio ? false : config.recordSystemAudio;
            routing.enableDiscord = winOnlyAudio ? true  : config.recordDiscordAudio;
            routing.multitrack    = false;
            audioTracks           = (routing.enableMic || routing.enableSystem || routing.enableDiscord) ? 1 : 0;
            track0Name            = winOnlyAudio ? "App Audio" : "Mix";
        }

        VideoEncoderConfig encCfg{};
        encCfg.outputPath       = outPath;
        encCfg.codec            = config.videoCodec;
        encCfg.container        = config.videoContainer;
        encCfg.hwPref           = config.hwEncoderPref;
        encCfg.width            = outW;
        encCfg.height           = outH;
        encCfg.fps              = static_cast<uint32_t>(config.targetFps);
        encCfg.bitrateMbps      = static_cast<uint32_t>(config.videoBitrateMbps);
        encCfg.audioTracks      = audioTracks;
        encCfg.audioSampleRate  = AudioEngine::kSampleRate;
        encCfg.audioChannels    = AudioEngine::kChannels;
        encCfg.audioBitrateKbps = config.audioBitrateKbps;
        encCfg.track0Name       = track0Name;
        encCfg.track1Name       = track1Name;

        m_videoEncoder = CreateVideoEncoder();
        if (!m_videoEncoder || !m_videoEncoder->Initialize(m_gfx, m_capture, encCfg)) {
            m_videoEncoder.reset();
            m_gfx->ShutdownColorConverter();
            std::lock_guard<std::mutex> lock(m_infoMutex);
            m_lastError = "Не удалось запустить аппаратный видеокодировщик.";
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            m_activeEncoder  = m_videoEncoder->ActiveEncoderName();
            m_lastOutputPath = PathToUtf8(outPath);
        }

        m_capture->SetHoldLastFrameOnLoss(true);
        m_clock.Start();
        if (m_audio && audioTracks > 0) {
            m_audio->BeginRecording(&m_clock, routing);
        }

        m_stopRequested.store(false, std::memory_order_release);
        m_recording.store(true, std::memory_order_release);
        m_worker = std::thread(&RecordingSession::VideoAudioLoop, this, config);
        return true;
    } else {
        if (!m_audio) {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            m_lastError = "Аудиодвижок не инициализирован.";
            return false;
        }

        const bool isDiscord  = (config.activeMode == AppMode::DiscordCall);
        const bool multitrack = isDiscord && config.discordMultitrack;
        const char* ext       = AudioFileEncoder::ExtensionFor(config.voiceFormat);
        const std::string& audioDir = config.audioDirectory.empty() ? config.outputDirectory : config.audioDirectory;

        AudioRoutingConfig routing{};
        if (isDiscord) {
            routing.enableMic     = true;
            routing.enableDiscord = true;
            routing.enableSystem  = false;
            routing.multitrack    = multitrack;
        } else {
            routing.enableMic     = true;
            routing.enableSystem  = false;
            routing.enableDiscord = false;
            routing.multitrack    = false;
        }

        std::filesystem::path path0;
        if (multitrack) {
            path0 = BuildOutputPath(audioDir, "Discord", ext);
            std::filesystem::path path1 = BuildOutputPath(audioDir, "Mic", ext);
            if (!m_audioEncoder0.Open(path0, config.voiceFormat, AudioEngine::kSampleRate,
                                      AudioEngine::kChannels, config.audioBitrateKbps) ||
                !m_audioEncoder1.Open(path1, config.voiceFormat, AudioEngine::kSampleRate,
                                      AudioEngine::kChannels, config.audioBitrateKbps)) {
                m_audioEncoder0.Close();
                m_audioEncoder1.Close();
                std::lock_guard<std::mutex> lock(m_infoMutex);
                m_lastError = "Не удалось открыть файлы мультитрековой аудиозаписи.";
                return false;
            }
        } else {
            path0 = BuildOutputPath(audioDir, "", ext);
            if (!m_audioEncoder0.Open(path0, config.voiceFormat, AudioEngine::kSampleRate,
                                      AudioEngine::kChannels, config.audioBitrateKbps)) {
                std::lock_guard<std::mutex> lock(m_infoMutex);
                m_lastError = "Не удалось открыть аудиофайл для записи.";
                return false;
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            const char* fmtName = (config.voiceFormat == VoiceFormat::WAV)  ? "WAV 16-bit PCM" :
                                  (config.voiceFormat == VoiceFormat::FLAC) ? "FLAC Lossless" :
                                  (config.voiceFormat == VoiceFormat::OGG)  ? "OGG (Opus/Vorbis)" :
                                                                              "AAC (.m4a)";
            m_activeEncoder  = multitrack ? (std::string(fmtName) + " (2 дорожки)") : fmtName;
            m_lastOutputPath = PathToUtf8(path0);
        }

        m_clock.Start();
        m_audio->BeginRecording(&m_clock, routing);

        m_stopRequested.store(false, std::memory_order_release);
        m_recording.store(true, std::memory_order_release);
        m_worker = std::thread(&RecordingSession::AudioOnlyLoop, this, config, multitrack);
        return true;
    }
}

void RecordingSession::Pause() {
    if (m_recording.load(std::memory_order_acquire)) {
        m_clock.Pause();
    }
}

void RecordingSession::Resume() {
    if (m_recording.load(std::memory_order_acquire)) {
        m_clock.Resume();
    }
}

void RecordingSession::Stop() {
    m_stopRequested.store(true, std::memory_order_release);
    if (m_audio) {
        m_audio->EndRecording();
    }
    if (m_worker.joinable()) {
        m_worker.join();
    }
    if (m_capture) {
        m_capture->SetHoldLastFrameOnLoss(false);
    }
    m_clock.Stop();
    if (m_videoEncoder) {
        m_videoEncoder->Finalize();
        m_videoEncoder.reset();
    }
    m_audioEncoder0.Close();
    m_audioEncoder1.Close();
    if (m_gfx) {
        m_gfx->ShutdownColorConverter();
    }
    m_recording.store(false, std::memory_order_release);
}

RecordingStats RecordingSession::GetStats() const {
    RecordingStats s{};
    s.isRecording   = m_recording.load(std::memory_order_acquire);
    s.isPaused      = m_clock.IsPaused();
    s.elapsedSec    = s.isRecording ? m_clock.CurrentRecordingSeconds() : 0.0;
    s.encodedFps    = m_encodedFps.load(std::memory_order_relaxed);
    s.bitrateMbps   = m_bitrateMbps.load(std::memory_order_relaxed);
    s.encodedFrames = m_encodedFrames.load(std::memory_order_relaxed);
    s.droppedFrames = m_droppedFrames.load(std::memory_order_relaxed);
    s.bytesWritten  = m_bytesWritten.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_infoMutex);
    s.activeEncoder  = m_activeEncoder;
    s.lastOutputPath = m_lastOutputPath;
    s.lastError      = m_lastError;
    return s;
}

void RecordingSession::VideoAudioLoop(AppConfig cfg) {
    const int64_t frameDurHns = 10000000LL / std::max(15, cfg.targetFps);
    const auto frameInterval = std::chrono::microseconds(1000000 / std::max(15, cfg.targetFps));
    const bool multitrack = (cfg.activeMode == AppMode::DiscordCall) && cfg.discordMultitrack;

    auto nextFrameDue = std::chrono::steady_clock::now();
    auto statsWindowStart = std::chrono::steady_clock::now();
    uint64_t statsFrames = 0;
    uint64_t statsPrevBytes = 0;
    int64_t lastSubmittedPtsHns = -1;

    ConvertedNv12Frame lastValidNv12{};
    bool hasLastValidNv12 = false;

    while (!m_stopRequested.load(std::memory_order_acquire)) {
        // Bounded audio drain per tick prevents queue build-up from starving video cadence
        if (m_audio && m_videoEncoder) {
            AudioBlock blk{};
            int drained0 = 0;
            while (drained0 < 16 && m_audio->PopTrack0Block(blk)) {
                m_videoEncoder->SubmitAudioFloatBlock(0, blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
                ++drained0;
            }
            if (multitrack) {
                int drained1 = 0;
                while (drained1 < 16 && m_audio->PopTrack1Block(blk)) {
                    m_videoEncoder->SubmitAudioFloatBlock(1, blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
                    ++drained1;
                }
            }
        }

        auto now = std::chrono::steady_clock::now();
        if (!m_clock.IsPaused() && now >= nextFrameDue && m_gfx && m_capture && m_videoEncoder) {
            ConvertedNv12Frame nv12{};
            bool converted = false;

            // Scoped lock guarantees capture ring cannot be freed/resized mid-conversion
            m_capture->WithLatestFrame([&](const CapturedFrameView& frame) {
                if (!frame.gpuResource || frame.width == 0 || frame.height == 0) return;
                uint32_t outW = 0, outH = 0;
                CropUvRect crop{};
                ComputeOutputResolution(cfg, frame.width, frame.height, outW, outH, crop);
                if (m_gfx->ConvertFrameToNv12(frame, crop, nv12)) {
                    converted = true;
                }
            });

            if (converted) {
                lastValidNv12 = nv12;
                hasLastValidNv12 = true;
            } else if (hasLastValidNv12) {
                // Window minimized or closed mid-recording: cleanly hold last frame to keep A/V sync locked
                nv12 = lastValidNv12;
                converted = true;
            }

            if (converted) {
                int64_t ptsHns = m_clock.CurrentRecordingHns();
                if (ptsHns <= lastSubmittedPtsHns) {
                    ptsHns = lastSubmittedPtsHns + frameDurHns;
                }
                if (m_videoEncoder->SubmitGpuNv12Frame(nv12, ptsHns, frameDurHns)) {
                    lastSubmittedPtsHns = ptsHns;
                    m_encodedFrames.fetch_add(1, std::memory_order_relaxed);
                    ++statsFrames;
                } else {
                    m_droppedFrames.fetch_add(1, std::memory_order_relaxed);
                }
            }

            nextFrameDue += frameInterval;
            if (nextFrameDue + frameInterval * 3 < now) {
                nextFrameDue = now + frameInterval;
            }
        }

        double dtStats = std::chrono::duration<double>(now - statsWindowStart).count();
        if (dtStats >= 0.5 && m_videoEncoder) {
            const uint64_t curBytes = m_videoEncoder->EncodedBytesEstimate();
            m_bytesWritten.store(curBytes, std::memory_order_relaxed);
            m_encodedFps.store(static_cast<float>(static_cast<double>(statsFrames) / dtStats),
                               std::memory_order_relaxed);
            const uint64_t dBytes = (curBytes >= statsPrevBytes) ? (curBytes - statsPrevBytes) : 0;
            m_bitrateMbps.store(static_cast<float>((static_cast<double>(dBytes) * 8.0) / (dtStats * 1000000.0)),
                                std::memory_order_relaxed);
            statsPrevBytes = curBytes;
            statsFrames = 0;
            statsWindowStart = now;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    if (m_audio && m_videoEncoder) {
        AudioBlock blk{};
        while (m_audio->PopTrack0Block(blk)) {
            m_videoEncoder->SubmitAudioFloatBlock(0, blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
        }
        if (multitrack) {
            while (m_audio->PopTrack1Block(blk)) {
                m_videoEncoder->SubmitAudioFloatBlock(1, blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
            }
        }
        m_bytesWritten.store(m_videoEncoder->EncodedBytesEstimate(), std::memory_order_relaxed);
    }
}

void RecordingSession::AudioOnlyLoop(AppConfig, bool multitrack) {
    auto statsWindowStart = std::chrono::steady_clock::now();
    uint64_t statsPrevBytes = 0;

    while (!m_stopRequested.load(std::memory_order_acquire)) {
        if (m_audio) {
            AudioBlock blk{};
            while (m_audio->PopTrack0Block(blk)) {
                m_audioEncoder0.WriteFloatBlock(blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
            }
            if (multitrack) {
                while (m_audio->PopTrack1Block(blk)) {
                    m_audioEncoder1.WriteFloatBlock(blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
                }
            }
        }

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - statsWindowStart).count();
        if (dt >= 0.5) {
            const uint64_t curBytes = m_audioEncoder0.BytesWritten() +
                                      (multitrack ? m_audioEncoder1.BytesWritten() : 0);
            m_bytesWritten.store(curBytes, std::memory_order_relaxed);
            const uint64_t dBytes = (curBytes >= statsPrevBytes) ? (curBytes - statsPrevBytes) : 0;
            m_bitrateMbps.store(static_cast<float>((static_cast<double>(dBytes) * 8.0) / (dt * 1000000.0)),
                                std::memory_order_relaxed);
            statsPrevBytes = curBytes;
            statsWindowStart = now;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    if (m_audio) {
        AudioBlock blk{};
        while (m_audio->PopTrack0Block(blk)) {
            m_audioEncoder0.WriteFloatBlock(blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
        }
        if (multitrack) {
            while (m_audio->PopTrack1Block(blk)) {
                m_audioEncoder1.WriteFloatBlock(blk.samples, AudioBlock::kBlockFrames, blk.timestampHns);
            }
        }
    }

    const uint64_t totalBytes = m_audioEncoder0.BytesWritten() +
                                (multitrack ? m_audioEncoder1.BytesWritten() : 0);
    m_bytesWritten.store(totalBytes, std::memory_order_relaxed);
}

} // namespace camscreen
