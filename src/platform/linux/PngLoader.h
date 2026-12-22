#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace verdant {

struct RgbaImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // Tightly packed RGBA8
};

// Loads an RGBA PNG image using system libpng (used on Linux for window icon,
// Vulkan titlebar logo, and D-Bus StatusNotifierItem IconPixmap).
bool LoadPngRgba(const std::filesystem::path& path, RgbaImage& outImage);

} // namespace verdant
