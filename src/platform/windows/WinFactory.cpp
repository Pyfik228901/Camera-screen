#include "platform/PlatformFactory.h"

#include "platform/windows/MediaFoundationEncoder.h"
#include "platform/windows/ProcessLoopbackCapture.h"
#include "platform/windows/WasapiCapture.h"
#include "platform/windows/WinAudioEncoder.h"
#include "platform/windows/WinGraphicsBackend.h"
#include "platform/windows/WinPlatformSystem.h"
#include "platform/windows/WinScreenCapture.h"

#include <mfapi.h>
#include <mmsystem.h>
#include <roapi.h>

namespace camscreen {

namespace {
bool g_roInitialized = false;
bool g_timerPeriodSet = false;
}

bool PlatformRuntimeInit() {
    if (timeBeginPeriod(1) == TIMERR_NOERROR) {
        g_timerPeriodSet = true;
    }
    HRESULT roHr = RoInitialize(RO_INIT_SINGLETHREADED);
    if (SUCCEEDED(roHr)) {
        g_roInitialized = true;
    } else {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    }
    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    return true;
}

void PlatformRuntimeShutdown() {
    MFShutdown();
    if (g_roInitialized) {
        RoUninitialize();
        g_roInitialized = false;
    }
    if (g_timerPeriodSet) {
        timeEndPeriod(1);
        g_timerPeriodSet = false;
    }
}

std::unique_ptr<IGraphicsBackend> CreateGraphicsBackend() {
    return std::make_unique<WinGraphicsBackend>();
}

std::unique_ptr<IScreenCapture> CreateScreenCapture() {
    return std::make_unique<WinScreenCapture>();
}

std::unique_ptr<IAudioStreamCapture> CreateMicCapture() {
    return std::make_unique<WasapiCapture>();
}

std::unique_ptr<IAudioStreamCapture> CreateSystemLoopbackCapture() {
    return std::make_unique<WasapiCapture>();
}

std::unique_ptr<IProcessAudioCapture> CreateDiscordAudioCapture() {
    return std::make_unique<ProcessLoopbackCapture>();
}

std::unique_ptr<IVideoEncoder> CreateVideoEncoder() {
    return std::make_unique<MediaFoundationEncoder>();
}

std::unique_ptr<ICompressedAudioWriter> CreateCompressedAudioWriter() {
    return std::make_unique<WinCompressedAudioWriter>();
}

std::unique_ptr<IPlatformSystem> CreatePlatformSystem() {
    return std::make_unique<WinPlatformSystem>();
}

} // namespace camscreen
