#pragma once

#include "core/Config.h"
#include "platform/windows/WinCompat.h"

namespace camscreen {

// Interactive translucent fullscreen overlay for selecting a screen capture region on a monitor.
class RegionOverlay {
public:
    // Blocks cleanly with a local modal message loop on the target monitor until user drags a box or presses ESC.
    // Returns true if a valid region (relative to the monitor top-left) was selected.
    static bool SelectRegionOnMonitor(HINSTANCE hInstance,
                                      HWND ownerHwnd,
                                      const RECT& monitorBounds,
                                      CaptureRegion& outRegion);
};

} // namespace camscreen
