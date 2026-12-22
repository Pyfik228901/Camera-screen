#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace camscreen {

struct RgbaImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // Tightly packed RGBA8
};

// Loads an RGBA PNG image using system libpng (used on Linux for window icon,
// Vulkan titlebar logo, and D-Bus StatusNotifierItem IconPixmap).
bool LoadPngRgba(const std::filesystem::path& path, RgbaImage& outImage);

// Loads PNG / JPEG / WebP image into RGBA8 (uses libpng for PNG, FFmpeg libavcodec for JPG/WebP/etc.).
bool LoadImageRgba(const std::filesystem::path& path, RgbaImage& outImage, uint32_t maxDim = 2560);

} // namespace camscreen
