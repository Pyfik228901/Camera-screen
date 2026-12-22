#include "platform/linux/PngLoader.h"
#include "core/Logger.h"

#include <png.h>
#include <cstdio>

namespace verdant {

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

} // namespace verdant
