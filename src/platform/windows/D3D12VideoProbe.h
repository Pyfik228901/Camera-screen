#pragma once

#include "platform/Types.h"
#include "platform/windows/WinCompat.h"

namespace camscreen {

class D3D12VideoProbe {
public:
    static GpuVideoCapabilities Probe(ID3D12Device* d3d12Device);
};

} // namespace camscreen
