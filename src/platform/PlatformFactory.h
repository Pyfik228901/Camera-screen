#pragma once

#include "platform/IAudioCapture.h"
#include "platform/IGraphicsBackend.h"
#include "platform/IPlatformSystem.h"
#include "platform/IScreenCapture.h"
#include "platform/IVideoEncoder.h"

#include <memory>

namespace camscreen {

// Implemented in src/platform/windows/WinFactory.cpp on Windows
// and in src/platform/linux/LinuxFactory.cpp on Linux.
std::unique_ptr<IGraphicsBackend>       CreateGraphicsBackend();
std::unique_ptr<IScreenCapture>         CreateScreenCapture();
std::unique_ptr<IAudioStreamCapture>    CreateMicCapture();
std::unique_ptr<IAudioStreamCapture>    CreateSystemLoopbackCapture();
std::unique_ptr<IProcessAudioCapture>   CreateDiscordAudioCapture();
std::unique_ptr<IVideoEncoder>          CreateVideoEncoder();
std::unique_ptr<ICompressedAudioWriter> CreateCompressedAudioWriter();
std::unique_ptr<IPlatformSystem>        CreatePlatformSystem();

// Process-wide OS runtime initialization/shutdown (WinRT/COM/MF on Windows, PipeWire/XInitThreads on Linux)
bool PlatformRuntimeInit();
void PlatformRuntimeShutdown();

} // namespace camscreen
