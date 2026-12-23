#include "platform/linux/FFmpegVideoEncoder.h"
#include "core/Logger.h"

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/version.h>
}

#include <algorithm>
#include <cstring>
#include <vector>

namespace camscreen {

FFmpegVideoEncoder::~FFmpegVideoEncoder() {
    Finalize();
}

bool FFmpegVideoEncoder::Initialize(IGraphicsBackend*, IScreenCapture*, const VideoEncoderConfig& cfg) {
    Finalize();
    m_cfg = cfg;
    m_cfg.width  = std::max(64u, cfg.width & ~1u);
    m_cfg.height = std::max(64u, cfg.height & ~1u);
    m_cfg.fps    = std::clamp(cfg.fps, 15u, 120u);
    m_cfg.bitrateMbps = std::clamp(cfg.bitrateMbps, 2u, 80u);
    m_bytesWritten.store(0, std::memory_order_relaxed);
    m_lastVideoPts = -1;

    const char* fmtName = (m_cfg.container == VideoContainer::MKV) ? "matroska" : "mp4";
    const std::string pathStr = m_cfg.outputPath.string();

    if (avformat_alloc_output_context2(&m_fmtCtx, nullptr, fmtName, pathStr.c_str()) < 0 || !m_fmtCtx) {
        CSLOG_ERROR("FFmpeg: avformat_alloc_output_context2 failed for %s", pathStr.c_str());
        return false;
    }

    if (!OpenVideoStream(m_cfg.codec, m_cfg.hwPref)) {
        if (m_cfg.codec == VideoCodec::HEVC) {
            CSLOG_WARN("FFmpeg: HEVC unavailable; falling back to H.264.");
            m_cfg.codec = VideoCodec::H264;
            if (!OpenVideoStream(VideoCodec::H264, m_cfg.hwPref)) {
                Finalize();
                return false;
            }
        } else {
            Finalize();
            return false;
        }
    }

    m_numAudioTracks = std::clamp(m_cfg.audioTracks, 0, 2);
    for (int i = 0; i < m_numAudioTracks; ++i) {
        if (!OpenAudioTrack(i, i == 0 ? m_cfg.track0Name : m_cfg.track1Name)) {
            Finalize();
            return false;
        }
    }

    if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&m_fmtCtx->pb, pathStr.c_str(), AVIO_FLAG_WRITE) < 0) {
            CSLOG_ERROR("FFmpeg: avio_open failed for %s", pathStr.c_str());
            Finalize();
            return false;
        }
    }

    AVDictionary* muxOpts = nullptr;
    if (m_cfg.container == VideoContainer::MP4) {
        av_dict_set(&muxOpts, "movflags", "+faststart", 0);
    }
    int hr = avformat_write_header(m_fmtCtx, &muxOpts);
    av_dict_free(&muxOpts);
    if (hr < 0) {
        CSLOG_ERROR("FFmpeg: avformat_write_header failed (%d)", hr);
        Finalize();
        return false;
    }

    m_swNv12Frame = av_frame_alloc();
    m_swNv12Frame->format = AV_PIX_FMT_NV12;
    m_swNv12Frame->width  = static_cast<int>(m_cfg.width);
    m_swNv12Frame->height = static_cast<int>(m_cfg.height);
    av_frame_get_buffer(m_swNv12Frame, 32);

    if (m_hwDeviceCtx) {
        m_hwFrame = av_frame_alloc();
    }

    m_open = true;
    CSLOG_INFO("FFmpeg video encoder started: %s (%ux%u @ %u fps, %u Mbps, %d audio tracks)",
              m_activeEncoderName.c_str(), m_cfg.width, m_cfg.height, m_cfg.fps,
              m_cfg.bitrateMbps, m_numAudioTracks);
    return true;
}

bool FFmpegVideoEncoder::OpenVideoStream(VideoCodec codec, HwEncoderPref pref) {
    const bool hevc = (codec == VideoCodec::HEVC);
    const char* vaapiName  = hevc ? "hevc_vaapi"  : "h264_vaapi";
    const char* nvencName  = hevc ? "hevc_nvenc"  : "h264_nvenc";
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(56, 39, 100)
    const char* vulkanName = hevc ? "hevc_vulkan" : "h264_vulkan";
#endif
    const char* swName     = hevc ? "libx265"     : "libx264";

    if (pref == HwEncoderPref::VAAPI) {
        if (TryOpenHwVideoCodec(vaapiName, AV_HWDEVICE_TYPE_VAAPI, AV_PIX_FMT_VAAPI)) return true;
    } else if (pref == HwEncoderPref::NVENC) {
        if (TryOpenHwVideoCodec(nvencName, AV_HWDEVICE_TYPE_CUDA, AV_PIX_FMT_CUDA)) return true;
    } else if (pref == HwEncoderPref::VulkanVideo) {
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(56, 39, 100)
        if (TryOpenHwVideoCodec(vulkanName, AV_HWDEVICE_TYPE_VULKAN, AV_PIX_FMT_VULKAN)) return true;
#endif
    } else if (pref == HwEncoderPref::Auto) {
        if (TryOpenHwVideoCodec(nvencName, AV_HWDEVICE_TYPE_CUDA, AV_PIX_FMT_CUDA)) return true;
        if (TryOpenHwVideoCodec(vaapiName, AV_HWDEVICE_TYPE_VAAPI, AV_PIX_FMT_VAAPI)) return true;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(56, 39, 100)
        if (TryOpenHwVideoCodec(vulkanName, AV_HWDEVICE_TYPE_VULKAN, AV_PIX_FMT_VULKAN)) return true;
#endif
    }

    return TryOpenSwVideoCodec(swName);
}

bool FFmpegVideoEncoder::TryOpenHwVideoCodec(const char* codecName, AVHWDeviceType hwType, AVPixelFormat hwPixFmt) {
    const AVCodec* codec = avcodec_find_encoder_by_name(codecName);
    if (!codec) return false;

    AVBufferRef* devCtx = nullptr;
    const char* devicePath = (hwType == AV_HWDEVICE_TYPE_VAAPI) ? "/dev/dri/renderD128" : nullptr;
    if (av_hwdevice_ctx_create(&devCtx, hwType, devicePath, nullptr, 0) < 0 || !devCtx) {
        if (devicePath) {
            if (av_hwdevice_ctx_create(&devCtx, hwType, nullptr, nullptr, 0) < 0 || !devCtx) return false;
        } else {
            return false;
        }
    }

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) { av_buffer_unref(&devCtx); return false; }

    ctx->width     = static_cast<int>(m_cfg.width);
    ctx->height    = static_cast<int>(m_cfg.height);
    ctx->time_base = AVRational{ 1, 90000 };
    ctx->framerate = AVRational{ static_cast<int>(m_cfg.fps), 1 };
    ctx->bit_rate  = static_cast<int64_t>(m_cfg.bitrateMbps) * 1000000LL;
    ctx->gop_size  = static_cast<int>(m_cfg.fps * 2);
    ctx->max_b_frames = 0;
    ctx->pix_fmt   = hwPixFmt;
    ctx->color_primaries = AVCOL_PRI_BT709;
    ctx->color_trc       = AVCOL_TRC_BT709;
    ctx->colorspace      = AVCOL_SPC_BT709;
    ctx->color_range     = AVCOL_RANGE_MPEG;

    if (m_fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVBufferRef* hwFramesRef = av_hwframe_ctx_alloc(devCtx);
    if (!hwFramesRef) {
        avcodec_free_context(&ctx);
        av_buffer_unref(&devCtx);
        return false;
    }
    auto* framesCtx = reinterpret_cast<AVHWFramesContext*>(hwFramesRef->data);
    framesCtx->format    = hwPixFmt;
    framesCtx->sw_format = AV_PIX_FMT_NV12;
    framesCtx->width     = ctx->width;
    framesCtx->height    = ctx->height;
    framesCtx->initial_pool_size = 8;

    if (av_hwframe_ctx_init(hwFramesRef) < 0) {
        av_buffer_unref(&hwFramesRef);
        avcodec_free_context(&ctx);
        av_buffer_unref(&devCtx);
        return false;
    }

    ctx->hw_device_ctx = av_buffer_ref(devCtx);
    ctx->hw_frames_ctx = av_buffer_ref(hwFramesRef);
    av_buffer_unref(&hwFramesRef);

    if (hwType == AV_HWDEVICE_TYPE_CUDA) {
        av_opt_set(ctx->priv_data, "preset", "p4", 0);
        av_opt_set(ctx->priv_data, "tune", "ll", 0);
    }

    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        av_buffer_unref(&devCtx);
        return false;
    }

    AVStream* st = avformat_new_stream(m_fmtCtx, nullptr);
    if (!st || avcodec_parameters_from_context(st->codecpar, ctx) < 0) {
        avcodec_free_context(&ctx);
        av_buffer_unref(&devCtx);
        return false;
    }
    st->time_base = ctx->time_base;

    m_hwDeviceCtx       = devCtx;
    m_hwPixFmt          = hwPixFmt;
    m_vidCodecCtx       = ctx;
    m_vidStream         = st;
    m_hwAccelerated     = true;
    m_activeEncoderName = std::string(codecName) + (m_cfg.container == VideoContainer::MKV ? " (.mkv)" : " (.mp4)");
    return true;
}

bool FFmpegVideoEncoder::TryOpenSwVideoCodec(const char* codecName) {
    const AVCodec* codec = avcodec_find_encoder_by_name(codecName);
    if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    if (!codec) return false;

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;

    ctx->width     = static_cast<int>(m_cfg.width);
    ctx->height    = static_cast<int>(m_cfg.height);
    ctx->time_base = AVRational{ 1, 90000 };
    ctx->framerate = AVRational{ static_cast<int>(m_cfg.fps), 1 };
    ctx->bit_rate  = static_cast<int64_t>(m_cfg.bitrateMbps) * 1000000LL;
    ctx->gop_size  = static_cast<int>(m_cfg.fps * 2);
    ctx->max_b_frames = 0;
    ctx->pix_fmt   = AV_PIX_FMT_NV12;
    ctx->colorspace = AVCOL_SPC_BT709;
    ctx->color_range = AVCOL_RANGE_MPEG;

    if (m_fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    av_opt_set(ctx->priv_data, "preset", "veryfast", 0);
    av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);

    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        return false;
    }

    AVStream* st = avformat_new_stream(m_fmtCtx, nullptr);
    if (!st || avcodec_parameters_from_context(st->codecpar, ctx) < 0) {
        avcodec_free_context(&ctx);
        return false;
    }
    st->time_base = ctx->time_base;

    m_vidCodecCtx       = ctx;
    m_vidStream         = st;
    m_hwAccelerated     = false;
    m_activeEncoderName = std::string(codec->name) + " (CPU)";
    return true;
}

bool FFmpegVideoEncoder::OpenAudioTrack(int trackIdx, const std::string& title) {
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!codec) return false;

    AudioTrack& tr = m_audioTracks[trackIdx];
    tr.codecCtx = avcodec_alloc_context3(codec);
    if (!tr.codecCtx) return false;

    tr.codecCtx->sample_rate = static_cast<int>(m_cfg.audioSampleRate);
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    AVChannelLayout stereoLayout = AV_CHANNEL_LAYOUT_STEREO;
    av_channel_layout_copy(&tr.codecCtx->ch_layout, &stereoLayout);
#else
    tr.codecCtx->channel_layout = AV_CH_LAYOUT_STEREO;
    tr.codecCtx->channels       = 2;
#endif
    tr.codecCtx->sample_fmt = AV_SAMPLE_FMT_FLTP;
    tr.codecCtx->bit_rate   = static_cast<int64_t>(m_cfg.audioBitrateKbps) * 1000LL;
    tr.codecCtx->time_base  = AVRational{ 1, static_cast<int>(m_cfg.audioSampleRate) };

    if (m_fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
        tr.codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (avcodec_open2(tr.codecCtx, codec, nullptr) < 0) return false;

    tr.stream = avformat_new_stream(m_fmtCtx, nullptr);
    if (!tr.stream || avcodec_parameters_from_context(tr.stream->codecpar, tr.codecCtx) < 0) return false;
    tr.stream->time_base = tr.codecCtx->time_base;
    if (!title.empty()) {
        av_dict_set(&tr.stream->metadata, "title", title.c_str(), 0);
    }

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    swr_alloc_set_opts2(&tr.swrCtx,
                        &tr.codecCtx->ch_layout, tr.codecCtx->sample_fmt, tr.codecCtx->sample_rate,
                        &stereoLayout, AV_SAMPLE_FMT_FLT, static_cast<int>(m_cfg.audioSampleRate),
                        0, nullptr);
#else
    tr.swrCtx = swr_alloc_set_opts(nullptr,
                                   AV_CH_LAYOUT_STEREO, tr.codecCtx->sample_fmt, tr.codecCtx->sample_rate,
                                   AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_FLT, static_cast<int>(m_cfg.audioSampleRate),
                                   0, nullptr);
#endif
    if (!tr.swrCtx || swr_init(tr.swrCtx) < 0) return false;

    tr.fifo = av_audio_fifo_alloc(tr.codecCtx->sample_fmt, 2, 8192);
    tr.nextPts = 0;
    return tr.fifo != nullptr;
}

bool FFmpegVideoEncoder::DrainCodecPackets(AVCodecContext* ctx, AVStream* stream) {
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return false;

    for (;;) {
        int ret = avcodec_receive_packet(ctx, pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
        if (ret < 0) {
            av_packet_free(&pkt);
            return false;
        }
        av_packet_rescale_ts(pkt, ctx->time_base, stream->time_base);
        pkt->stream_index = stream->index;
        m_bytesWritten.fetch_add(static_cast<uint64_t>(pkt->size), std::memory_order_relaxed);
        int wret = av_interleaved_write_frame(m_fmtCtx, pkt);
        av_packet_unref(pkt);
        if (wret < 0) {
            av_packet_free(&pkt);
            return false;
        }
    }
    av_packet_free(&pkt);
    return true;
}

bool FFmpegVideoEncoder::SubmitGpuNv12Frame(const ConvertedNv12Frame& nv12,
                                            int64_t timestampHns,
                                            int64_t durationHns) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_open || !m_vidCodecCtx || !nv12.yPlaneData || !nv12.uvPlaneData) return false;

    if (av_frame_make_writable(m_swNv12Frame) < 0) return false;
    for (uint32_t y = 0; y < m_cfg.height; ++y) {
        std::memcpy(m_swNv12Frame->data[0] + y * m_swNv12Frame->linesize[0],
                    nv12.yPlaneData + y * nv12.yStride, m_cfg.width);
    }
    for (uint32_t y = 0; y < m_cfg.height / 2; ++y) {
        std::memcpy(m_swNv12Frame->data[1] + y * m_swNv12Frame->linesize[1],
                    nv12.uvPlaneData + y * nv12.uvStride, m_cfg.width);
    }

    int64_t pts = (timestampHns * 9LL) / 1000LL; // HNS (10MHz) -> 90kHz time_base
    if (pts <= m_lastVideoPts) pts = m_lastVideoPts + 1;
    m_lastVideoPts = pts;

    AVFrame* sendFrame = m_swNv12Frame;
    if (m_hwDeviceCtx && m_hwFrame) {
        av_frame_unref(m_hwFrame);
        if (av_hwframe_get_buffer(m_vidCodecCtx->hw_frames_ctx, m_hwFrame, 0) < 0) return false;
        if (av_hwframe_transfer_data(m_hwFrame, m_swNv12Frame, 0) < 0) return false;
        sendFrame = m_hwFrame;
    }
    sendFrame->pts = pts;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 30, 100)
    sendFrame->duration = std::max<int64_t>(1, (durationHns * 9LL) / 1000LL);
#else
    (void)durationHns;
#endif

    if (avcodec_send_frame(m_vidCodecCtx, sendFrame) < 0) return false;
    return DrainCodecPackets(m_vidCodecCtx, m_vidStream);
}

bool FFmpegVideoEncoder::SubmitAudioFloatBlock(int trackIndex, const float* interleaved,
                                               size_t frameCount, int64_t) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_open || trackIndex < 0 || trackIndex >= m_numAudioTracks || !interleaved || frameCount == 0) {
        return false;
    }

    AudioTrack& tr = m_audioTracks[trackIndex];
    if (!tr.codecCtx || !tr.swrCtx || !tr.fifo) return false;

    uint8_t* convPlanes[2]{};
    int convLinesize = 0;
    if (av_samples_alloc(convPlanes, &convLinesize, 2, static_cast<int>(frameCount),
                         tr.codecCtx->sample_fmt, 0) < 0) {
        return false;
    }
    const uint8_t* inData[1] = { reinterpret_cast<const uint8_t*>(interleaved) };
    int converted = swr_convert(tr.swrCtx, convPlanes, static_cast<int>(frameCount),
                                inData, static_cast<int>(frameCount));
    if (converted > 0) {
        av_audio_fifo_realloc(tr.fifo, av_audio_fifo_size(tr.fifo) + converted);
        av_audio_fifo_write(tr.fifo, reinterpret_cast<void**>(convPlanes), converted);
    }
    av_freep(&convPlanes[0]);

    const int frameSize = tr.codecCtx->frame_size > 0 ? tr.codecCtx->frame_size : 1024;
    while (av_audio_fifo_size(tr.fifo) >= frameSize) {
        AVFrame* af = av_frame_alloc();
        af->nb_samples  = frameSize;
        af->format      = tr.codecCtx->sample_fmt;
        af->sample_rate = tr.codecCtx->sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
        av_channel_layout_copy(&af->ch_layout, &tr.codecCtx->ch_layout);
#else
        af->channel_layout = tr.codecCtx->channel_layout;
        af->channels       = tr.codecCtx->channels;
#endif
        av_frame_get_buffer(af, 0);

        av_audio_fifo_read(tr.fifo, reinterpret_cast<void**>(af->data), frameSize);
        af->pts = tr.nextPts;
        tr.nextPts += frameSize;

        avcodec_send_frame(tr.codecCtx, af);
        DrainCodecPackets(tr.codecCtx, tr.stream);
        av_frame_free(&af);
    }
    return true;
}

void FFmpegVideoEncoder::Finalize() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_open) {
        if (m_vidCodecCtx && m_vidStream) {
            avcodec_send_frame(m_vidCodecCtx, nullptr);
            DrainCodecPackets(m_vidCodecCtx, m_vidStream);
        }
        for (int i = 0; i < m_numAudioTracks; ++i) {
            auto& tr = m_audioTracks[i];
            if (tr.codecCtx && tr.stream) {
                // Flush trailing partial samples (< frame_size) before EOF so end of speech isn't cut off
                const int remain = tr.fifo ? av_audio_fifo_size(tr.fifo) : 0;
                if (remain > 0) {
                    const int frameSize = tr.codecCtx->frame_size > 0 ? tr.codecCtx->frame_size : remain;
                    const bool allowSmall = (tr.codecCtx->codec &&
                        (tr.codecCtx->codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE) != 0);
                    const int nbOut = allowSmall ? remain : std::max(remain, frameSize);
                    AVFrame* af = av_frame_alloc();
                    if (af) {
                        af->nb_samples  = nbOut;
                        af->format      = tr.codecCtx->sample_fmt;
                        af->sample_rate = tr.codecCtx->sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
                        av_channel_layout_copy(&af->ch_layout, &tr.codecCtx->ch_layout);
#else
                        af->channel_layout = tr.codecCtx->channel_layout;
                        af->channels       = tr.codecCtx->channels;
#endif
                        if (av_frame_get_buffer(af, 0) >= 0) {
                            av_samples_set_silence(af->data, 0, nbOut, 2, tr.codecCtx->sample_fmt);
                            av_audio_fifo_read(tr.fifo, reinterpret_cast<void**>(af->data), remain);
                            af->pts = tr.nextPts;
                            tr.nextPts += nbOut;
                            avcodec_send_frame(tr.codecCtx, af);
                            DrainCodecPackets(tr.codecCtx, tr.stream);
                        }
                        av_frame_free(&af);
                    }
                }
                avcodec_send_frame(tr.codecCtx, nullptr);
                DrainCodecPackets(tr.codecCtx, tr.stream);
            }
        }
        if (m_fmtCtx) {
            av_write_trailer(m_fmtCtx);
        }
    }

    av_frame_free(&m_hwFrame);
    av_frame_free(&m_swNv12Frame);
    avcodec_free_context(&m_vidCodecCtx);
    av_buffer_unref(&m_hwDeviceCtx);

    for (auto& tr : m_audioTracks) {
        if (tr.fifo) { av_audio_fifo_free(tr.fifo); tr.fifo = nullptr; }
        swr_free(&tr.swrCtx);
        avcodec_free_context(&tr.codecCtx);
        tr.stream = nullptr;
    }

    if (m_fmtCtx) {
        if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE) && m_fmtCtx->pb) {
            avio_closep(&m_fmtCtx->pb);
        }
        avformat_free_context(m_fmtCtx);
        m_fmtCtx = nullptr;
    }

    m_vidStream = nullptr;
    m_numAudioTracks = 0;
    m_open = false;
}

} // namespace camscreen
