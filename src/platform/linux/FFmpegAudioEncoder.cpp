#include "platform/linux/FFmpegAudioEncoder.h"
#include "core/Logger.h"

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/version.h>
}

namespace camscreen {

FFmpegAudioEncoder::~FFmpegAudioEncoder() {
    Close();
}

bool FFmpegAudioEncoder::Open(const std::filesystem::path& path, VoiceFormat format,
                              uint32_t sampleRate, uint16_t, int bitrateKbps) {
    Close();
    m_bytesWritten.store(0, std::memory_order_relaxed);
    m_nextPts = 0;

    const char* muxName = (format == VoiceFormat::OGG) ? "ogg" : "ipod";
    const std::string pathStr = path.string();

    if (avformat_alloc_output_context2(&m_fmtCtx, nullptr, muxName, pathStr.c_str()) < 0 || !m_fmtCtx) {
        return false;
    }

    const AVCodec* codec = nullptr;
    if (format == VoiceFormat::OGG) {
        codec = avcodec_find_encoder_by_name("libopus");
        if (!codec) codec = avcodec_find_encoder_by_name("libvorbis");
        if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_OPUS);
    } else {
        codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    }
    if (!codec) {
        Close();
        return false;
    }

    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) { Close(); return false; }

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    av_channel_layout_copy(&m_codecCtx->ch_layout, &stereo);
#else
    m_codecCtx->channel_layout = AV_CH_LAYOUT_STEREO;
    m_codecCtx->channels       = 2;
#endif
    m_codecCtx->sample_rate = static_cast<int>(sampleRate);
    m_codecCtx->sample_fmt  = (codec->sample_fmts && codec->sample_fmts[0] != AV_SAMPLE_FMT_NONE)
        ? codec->sample_fmts[0] : AV_SAMPLE_FMT_FLTP;
    m_codecCtx->bit_rate    = static_cast<int64_t>(bitrateKbps) * 1000LL;
    m_codecCtx->time_base   = AVRational{ 1, static_cast<int>(sampleRate) };

    if (m_fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
        m_codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
        Close();
        return false;
    }

    m_stream = avformat_new_stream(m_fmtCtx, nullptr);
    if (!m_stream || avcodec_parameters_from_context(m_stream->codecpar, m_codecCtx) < 0) {
        Close();
        return false;
    }
    m_stream->time_base = m_codecCtx->time_base;

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    swr_alloc_set_opts2(&m_swrCtx,
                        &m_codecCtx->ch_layout, m_codecCtx->sample_fmt, m_codecCtx->sample_rate,
                        &stereo, AV_SAMPLE_FMT_FLT, static_cast<int>(sampleRate),
                        0, nullptr);
#else
    m_swrCtx = swr_alloc_set_opts(nullptr,
                                  AV_CH_LAYOUT_STEREO, m_codecCtx->sample_fmt, m_codecCtx->sample_rate,
                                  AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_FLT, static_cast<int>(sampleRate),
                                  0, nullptr);
#endif
    if (!m_swrCtx || swr_init(m_swrCtx) < 0) {
        Close();
        return false;
    }

    m_fifo = av_audio_fifo_alloc(m_codecCtx->sample_fmt, 2, 8192);
    if (!m_fifo) { Close(); return false; }

    if (avio_open(&m_fmtCtx->pb, pathStr.c_str(), AVIO_FLAG_WRITE) < 0 ||
        avformat_write_header(m_fmtCtx, nullptr) < 0) {
        Close();
        return false;
    }

    m_open = true;
    return true;
}

void FFmpegAudioEncoder::DrainPackets() {
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return;
    for (;;) {
        int r = avcodec_receive_packet(m_codecCtx, pkt);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF || r < 0) break;
        av_packet_rescale_ts(pkt, m_codecCtx->time_base, m_stream->time_base);
        pkt->stream_index = m_stream->index;
        m_bytesWritten.fetch_add(static_cast<uint64_t>(pkt->size), std::memory_order_relaxed);
        av_interleaved_write_frame(m_fmtCtx, pkt);
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
}

bool FFmpegAudioEncoder::WriteFloatBlock(const float* interleaved, size_t frameCount, int64_t) {
    if (!m_open || !interleaved || frameCount == 0) return false;

    uint8_t* convPlanes[2]{};
    int ls = 0;
    if (av_samples_alloc(convPlanes, &ls, 2, static_cast<int>(frameCount), m_codecCtx->sample_fmt, 0) < 0) {
        return false;
    }
    const uint8_t* inData[1] = { reinterpret_cast<const uint8_t*>(interleaved) };
    int n = swr_convert(m_swrCtx, convPlanes, static_cast<int>(frameCount), inData, static_cast<int>(frameCount));
    if (n > 0) {
        av_audio_fifo_realloc(m_fifo, av_audio_fifo_size(m_fifo) + n);
        av_audio_fifo_write(m_fifo, reinterpret_cast<void**>(convPlanes), n);
    }
    av_freep(&convPlanes[0]);

    const int frameSize = m_codecCtx->frame_size > 0 ? m_codecCtx->frame_size : 960;
    while (av_audio_fifo_size(m_fifo) >= frameSize) {
        AVFrame* af = av_frame_alloc();
        af->nb_samples  = frameSize;
        af->format      = m_codecCtx->sample_fmt;
        af->sample_rate = m_codecCtx->sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
        av_channel_layout_copy(&af->ch_layout, &m_codecCtx->ch_layout);
#else
        af->channel_layout = m_codecCtx->channel_layout;
        af->channels       = m_codecCtx->channels;
#endif
        av_frame_get_buffer(af, 0);
        av_audio_fifo_read(m_fifo, reinterpret_cast<void**>(af->data), frameSize);
        af->pts = m_nextPts;
        m_nextPts += frameSize;

        avcodec_send_frame(m_codecCtx, af);
        DrainPackets();
        av_frame_free(&af);
    }
    return true;
}

void FFmpegAudioEncoder::Close() {
    if (m_open) {
        avcodec_send_frame(m_codecCtx, nullptr);
        DrainPackets();
        if (m_fmtCtx) av_write_trailer(m_fmtCtx);
    }
    if (m_fifo) { av_audio_fifo_free(m_fifo); m_fifo = nullptr; }
    swr_free(&m_swrCtx);
    avcodec_free_context(&m_codecCtx);
    if (m_fmtCtx) {
        if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE) && m_fmtCtx->pb) {
            avio_closep(&m_fmtCtx->pb);
        }
        avformat_free_context(m_fmtCtx);
        m_fmtCtx = nullptr;
    }
    m_stream = nullptr;
    m_open = false;
}

} // namespace camscreen
