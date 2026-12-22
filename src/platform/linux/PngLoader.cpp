#include "platform/linux/PngLoader.h"
#include "core/Logger.h"

#include <png.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixfmt.h>
}
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace camscreen {

bool LoadPngRgba(const std::filesystem::path& path, RgbaImage& outImage) {
    outImage = {};
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;

    uint8_t sig[8]{};
    if (std::fread(sig, 1, 8, fp) != 8 || png_sig_cmp(sig, 0, 8) != 0) {
        std::fclose(fp);
        return false;
    }

    png_structp pngPtr = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!pngPtr) {
        std::fclose(fp);
        return false;
    }
    png_infop infoPtr = png_create_info_struct(pngPtr);
    if (!infoPtr) {
        png_destroy_read_struct(&pngPtr, nullptr, nullptr);
        std::fclose(fp);
        return false;
    }

    if (setjmp(png_jmpbuf(pngPtr))) {
        png_destroy_read_struct(&pngPtr, &infoPtr, nullptr);
        std::fclose(fp);
        return false;
    }

    png_init_io(pngPtr, fp);
    png_set_sig_bytes(pngPtr, 8);
    png_read_info(pngPtr, infoPtr);

    const uint32_t w = png_get_image_width(pngPtr, infoPtr);
    const uint32_t h = png_get_image_height(pngPtr, infoPtr);
    const int colorType = png_get_color_type(pngPtr, infoPtr);
    const int bitDepth  = png_get_bit_depth(pngPtr, infoPtr);

    if (w == 0 || h == 0 || w > 4096 || h > 4096) {
        png_destroy_read_struct(&pngPtr, &infoPtr, nullptr);
        std::fclose(fp);
        return false;
    }

    if (bitDepth == 16) png_set_strip_16(pngPtr);
    if (colorType == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(pngPtr);
    if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) png_set_expand_gray_1_2_4_to_8(pngPtr);
    if (png_get_valid(pngPtr, infoPtr, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(pngPtr);
    if (colorType == PNG_COLOR_TYPE_RGB || colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(pngPtr, 0xFF, PNG_FILLER_AFTER);
    }
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(pngPtr);
    }
    png_read_update_info(pngPtr, infoPtr);

    outImage.width = w;
    outImage.height = h;
    outImage.pixels.resize(static_cast<size_t>(w) * h * 4);

    std::vector<png_bytep> rowPtrs(h);
    for (uint32_t y = 0; y < h; ++y) {
        rowPtrs[y] = outImage.pixels.data() + static_cast<size_t>(y) * w * 4;
    }
    png_read_image(pngPtr, rowPtrs.data());

    png_destroy_read_struct(&pngPtr, &infoPtr, nullptr);
    std::fclose(fp);
    return true;
}

bool LoadImageRgba(const std::filesystem::path& path, RgbaImage& outImage, uint32_t maxDim) {
    auto clampSize = [maxDim](RgbaImage& img) {
        if (maxDim == 0 || (img.width <= maxDim && img.height <= maxDim)) return;
        const double sc = static_cast<double>(maxDim) / static_cast<double>(std::max(img.width, img.height));
        const uint32_t nw = std::max<uint32_t>(16, static_cast<uint32_t>(img.width * sc));
        const uint32_t nh = std::max<uint32_t>(16, static_cast<uint32_t>(img.height * sc));
        std::vector<uint8_t> scaled(static_cast<size_t>(nw) * nh * 4);
        for (uint32_t y = 0; y < nh; ++y) {
            const uint32_t sy = std::min(img.height - 1, static_cast<uint32_t>((static_cast<uint64_t>(y) * img.height) / nh));
            for (uint32_t x = 0; x < nw; ++x) {
                const uint32_t sx = std::min(img.width - 1, static_cast<uint32_t>((static_cast<uint64_t>(x) * img.width) / nw));
                const uint8_t* sp = &img.pixels[(static_cast<size_t>(sy) * img.width + sx) * 4];
                uint8_t* dp = &scaled[(static_cast<size_t>(y) * nw + x) * 4];
                dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sp[3];
            }
        }
        img.width = nw;
        img.height = nh;
        img.pixels = std::move(scaled);
    };

    if (LoadPngRgba(path, outImage)) {
        clampSize(outImage);
        return true;
    }

    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0 || !fmt) return false;
    if (avformat_find_stream_info(fmt, nullptr) < 0) { avformat_close_input(&fmt); return false; }

    int vidIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vidIdx < 0) { avformat_close_input(&fmt); return false; }

    const AVCodec* codec = avcodec_find_decoder(fmt->streams[vidIdx]->codecpar->codec_id);
    if (!codec) { avformat_close_input(&fmt); return false; }

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx || avcodec_parameters_to_context(ctx, fmt->streams[vidIdx]->codecpar) < 0 ||
        avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        return false;
    }

    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    bool decoded = false;
    while (av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == vidIdx && avcodec_send_packet(ctx, pkt) >= 0) {
            if (avcodec_receive_frame(ctx, frame) == 0) {
                decoded = true;
                av_packet_unref(pkt);
                break;
            }
        }
        av_packet_unref(pkt);
    }

    bool ok = false;
    if (decoded && frame->width > 0 && frame->height > 0) {
        const uint32_t w = static_cast<uint32_t>(frame->width);
        const uint32_t h = static_cast<uint32_t>(frame->height);
        outImage.width = w;
        outImage.height = h;
        outImage.pixels.resize(static_cast<size_t>(w) * h * 4);

        auto clampByte = [](int v) -> uint8_t { return static_cast<uint8_t>(std::clamp(v, 0, 255)); };
        const AVPixelFormat pf = static_cast<AVPixelFormat>(frame->format);
        if (pf == AV_PIX_FMT_RGBA || pf == AV_PIX_FMT_RGB0) {
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(&outImage.pixels[static_cast<size_t>(y) * w * 4],
                            frame->data[0] + y * frame->linesize[0], w * 4);
            }
            ok = true;
        } else if (pf == AV_PIX_FMT_BGRA || pf == AV_PIX_FMT_BGR0) {
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* s = frame->data[0] + y * frame->linesize[0];
                uint8_t* d = &outImage.pixels[static_cast<size_t>(y) * w * 4];
                for (uint32_t x = 0; x < w; ++x) {
                    d[x * 4 + 0] = s[x * 4 + 2];
                    d[x * 4 + 1] = s[x * 4 + 1];
                    d[x * 4 + 2] = s[x * 4 + 0];
                    d[x * 4 + 3] = 255;
                }
            }
            ok = true;
        } else if (pf == AV_PIX_FMT_RGB24) {
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* s = frame->data[0] + y * frame->linesize[0];
                uint8_t* d = &outImage.pixels[static_cast<size_t>(y) * w * 4];
                for (uint32_t x = 0; x < w; ++x) {
                    d[x * 4 + 0] = s[x * 3 + 0];
                    d[x * 4 + 1] = s[x * 3 + 1];
                    d[x * 4 + 2] = s[x * 3 + 2];
                    d[x * 4 + 3] = 255;
                }
            }
            ok = true;
        } else if (pf == AV_PIX_FMT_YUV420P || pf == AV_PIX_FMT_YUVJ420P ||
                   pf == AV_PIX_FMT_YUVA420P || pf == AV_PIX_FMT_YUV422P ||
                   pf == AV_PIX_FMT_YUVJ422P || pf == AV_PIX_FMT_YUV444P ||
                   pf == AV_PIX_FMT_YUVJ444P) {
            const bool subX = (pf != AV_PIX_FMT_YUV444P && pf != AV_PIX_FMT_YUVJ444P);
            const bool subY = (pf == AV_PIX_FMT_YUV420P || pf == AV_PIX_FMT_YUVJ420P || pf == AV_PIX_FMT_YUVA420P);
            for (uint32_t y = 0; y < h; ++y) {
                const uint32_t cy = subY ? (y >> 1) : y;
                uint8_t* d = &outImage.pixels[static_cast<size_t>(y) * w * 4];
                for (uint32_t x = 0; x < w; ++x) {
                    const uint32_t cx = subX ? (x >> 1) : x;
                    const int Y = frame->data[0][y * frame->linesize[0] + x];
                    const int U = frame->data[1][cy * frame->linesize[1] + cx] - 128;
                    const int V = frame->data[2][cy * frame->linesize[2] + cx] - 128;
                    d[x * 4 + 0] = clampByte(Y + ((359 * V) >> 8));
                    d[x * 4 + 1] = clampByte(Y - ((88 * U + 183 * V) >> 8));
                    d[x * 4 + 2] = clampByte(Y + ((454 * U) >> 8));
                    d[x * 4 + 3] = 255;
                }
            }
            ok = true;
        }
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
    if (ok) clampSize(outImage);
    return ok;
}

} // namespace camscreen
