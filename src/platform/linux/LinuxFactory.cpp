#include "platform/PlatformFactory.h"

#include "platform/linux/FFmpegAudioEncoder.h"
#include "platform/linux/FFmpegVideoEncoder.h"
#include "platform/linux/LinuxPlatformSystem.h"
#include "platform/linux/LinuxScreenCapture.h"
#include "platform/linux/PipeWireAudioCapture.h"
#include "platform/linux/VulkanGraphicsBackend.h"

#include <X11/Xlib.h>
#include <pipewire/pipewire.h>

namespace camscreen {

bool PlatformRuntimeInit() {
    XInitThreads();
    int argc = 0;
    char** argv = nullptr;
    pw_init(&argc, &argv);
    return true;
}

void PlatformRuntimeShutdown() {
    pw_deinit();
}

std::unique_ptr<IGraphicsBackend> CreateGraphicsBackend() {
    return std::make_unique<VulkanGraphicsBackend>();
}

std::unique_ptr<IScreenCapture> CreateScreenCapture() {
    return std::make_unique<LinuxScreenCapture>();
}

std::unique_ptr<IAudioStreamCapture> CreateMicCapture() {
    return std::make_unique<PipeWireAudioStream>();
}

std::unique_ptr<IAudioStreamCapture> CreateSystemLoopbackCapture() {
    return std::make_unique<PipeWireAudioStream>();
}

std::unique_ptr<IProcessAudioCapture> CreateDiscordAudioCapture() {
    return std::make_unique<PipeWireDiscordCapture>();
}

std::unique_ptr<IVideoEncoder> CreateVideoEncoder() {
    return std::make_unique<FFmpegVideoEncoder>();
}

std::unique_ptr<ICompressedAudioWriter> CreateCompressedAudioWriter() {
    return std::make_unique<FFmpegAudioEncoder>();
}

std::unique_ptr<IPlatformSystem> CreatePlatformSystem() {
    return std::make_unique<LinuxPlatformSystem>();
}

} // namespace camscreen
