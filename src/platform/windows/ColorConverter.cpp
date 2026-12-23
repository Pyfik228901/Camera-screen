#include "platform/windows/ColorConverter.h"
#include "platform/windows/D3D12Context.h"
#include "core/Logger.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <cstring>

namespace camscreen {

using Microsoft::WRL::ComPtr;

namespace {

struct alignas(16) ConvertRootConstants {
    float uvOffsetX;
    float uvOffsetY;
    float uvScaleX;
    float uvScaleY;
    uint32_t dstWidth;
    uint32_t dstHeight;
    uint32_t pad0;
    uint32_t pad1;
};

constexpr const char* kFallbackShaderSource = R"(
cbuffer ConvertParams : register(b0) {
    float2 uvOffset;
    float2 uvScale;
    uint   dstWidth;
    uint   dstHeight;
    uint   pad0;
    uint   pad1;
};
Texture2D<float4>         SrcBGRA : register(t0);
RWTexture2D<unorm float>  OutY    : register(u0);
RWTexture2D<unorm float2> OutUV   : register(u1);
SamplerState              LinearClamp : register(s0);

float ComputeY(float3 rgb) {
    return saturate(0.0627451f + dot(rgb, float3(0.1825859f, 0.6142306f, 0.0620071f)));
}
float2 ComputeUV(float3 rgb) {
    float u = 0.5019608f + dot(rgb, float3(-0.1006437f, -0.3385720f,  0.4392157f));
    float v = 0.5019608f + dot(rgb, float3( 0.4392157f, -0.3989422f, -0.0402735f));
    return saturate(float2(u, v));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    uint x2 = tid.x * 2u;
    uint y2 = tid.y * 2u;
    if (x2 >= dstWidth || y2 >= dstHeight) return;
    float2 invDst = float2(1.0f / float(dstWidth), 1.0f / float(dstHeight));
    float2 uv00 = uvOffset + (float2(float(x2) + 0.5f, float(y2) + 0.5f) * invDst) * uvScale;
    float2 uv10 = uvOffset + (float2(float(x2) + 1.5f, float(y2) + 0.5f) * invDst) * uvScale;
    float2 uv01 = uvOffset + (float2(float(x2) + 0.5f, float(y2) + 1.5f) * invDst) * uvScale;
    float2 uv11 = uvOffset + (float2(float(x2) + 1.5f, float(y2) + 1.5f) * invDst) * uvScale;
    float3 c00 = SrcBGRA.SampleLevel(LinearClamp, uv00, 0).rgb;
    float3 c10 = SrcBGRA.SampleLevel(LinearClamp, uv10, 0).rgb;
    float3 c01 = SrcBGRA.SampleLevel(LinearClamp, uv01, 0).rgb;
    float3 c11 = SrcBGRA.SampleLevel(LinearClamp, uv11, 0).rgb;
    OutY[uint2(x2,      y2)]      = ComputeY(c00);
    OutY[uint2(x2 + 1u, y2)]      = ComputeY(c10);
    OutY[uint2(x2,      y2 + 1u)] = ComputeY(c01);
    OutY[uint2(x2 + 1u, y2 + 1u)] = ComputeY(c11);
    float3 avgRgb = 0.25f * (c00 + c10 + c01 + c11);
    OutUV[tid.xy] = ComputeUV(avgRgb);
}
)";

} // namespace

ColorConverter::~ColorConverter() {
    Shutdown();
}

bool ColorConverter::Initialize(D3D12Context* d3d12, ID3D11Device* d3d11Device,
                                uint32_t dstWidth, uint32_t dstHeight) {
    Shutdown();
    if (!d3d12 || !d3d12->Device() || !d3d11Device) return false;

    m_d3d12 = d3d12;
    m_dstWidth = std::max(64u, dstWidth & ~1u);
    m_dstHeight = std::max(64u, dstHeight & ~1u);

    ID3D12Device* dev = d3d12->Device();
    if (!CompilePipeline(dev)) return false;

    D3D12_COMMAND_QUEUE_DESC qDesc{};
    qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    HRESULT hr = dev->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&m_computeQueue));
    if (FAILED(hr)) return false;

    for (uint32_t s = 0; s < kSlots; ++s) {
        hr = dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_cmdAlloc[s]));
        if (FAILED(hr)) return false;
        m_slotFenceVal[s] = 0;
    }
    m_activeSlot = 0;

    hr = dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_cmdAlloc[0].Get(), nullptr, IID_PPV_ARGS(&m_cmdList));
    if (FAILED(hr)) return false;
    m_cmdList->Close();

    // Dedicated shader-visible descriptor heap for double-buffered compute:
    // Slot s uses descriptors [s*4 + 0: SrcBGRA SRV, s*4 + 1: OutY UAV, s*4 + 2: OutUV UAV]
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = kSlots * 4;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_computeHeap));
    if (FAILED(hr)) return false;
    m_descSize = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // Shared D3D12 <-> D3D11 fence for zero-stall GPU handoff
    hr = dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&m_d3d12Fence));
    if (FAILED(hr)) {
        CSLOG_ERROR("ColorConverter: CreateFence(SHARED) failed: 0x%08lX", hr);
        return false;
    }

    HANDLE sharedFenceHandle = nullptr;
    hr = dev->CreateSharedHandle(m_d3d12Fence.Get(), nullptr, GENERIC_ALL, nullptr, &sharedFenceHandle);
    if (SUCCEEDED(hr) && sharedFenceHandle) {
        ComPtr<ID3D11Device5> d3d11Dev5;
        if (SUCCEEDED(d3d11Device->QueryInterface(IID_PPV_ARGS(&d3d11Dev5)))) {
            hr = d3d11Dev5->OpenSharedFence(sharedFenceHandle, IID_PPV_ARGS(&m_d3d11Fence));
            if (FAILED(hr)) {
                CSLOG_WARN("ColorConverter: OpenSharedFence failed (0x%08lX); falling back to CPU sync.", hr);
            }
        }
        CloseHandle(sharedFenceHandle);
    }

    m_cpuEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_cpuEvent) return false;
    m_fenceVal = 1;

    if (!AllocateTextures(dev, d3d11Device)) {
        return false;
    }

    CSLOG_INFO("D3D12 Compute BGRA->NV12 pipeline ready (%ux%u, shared NV12=%s x%u)",
              m_dstWidth, m_dstHeight, m_d3d11Nv12Tex[0] ? "YES" : "NO", kSlots);
    return true;
}

bool ColorConverter::CompilePipeline(ID3D12Device* device) {
    ComPtr<ID3DBlob> csBlob;
    ComPtr<ID3DBlob> errBlob;

    std::wstring shaderPath = GetExecutableDirectory() + L"\\shaders\\bgra_to_nv12.hlsl";
    HRESULT hr = D3DCompileFromFile(
        shaderPath.c_str(), nullptr, nullptr, "CSMain", "cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob);

    if (FAILED(hr)) {
        CSLOG_WARN("Shader file not found at executable dir; compiling embedded BGRA->NV12 HLSL.");
        hr = D3DCompile(
            kFallbackShaderSource, std::strlen(kFallbackShaderSource),
            "bgra_to_nv12.hlsl", nullptr, nullptr, "CSMain", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob);
    }

    if (FAILED(hr)) {
        const char* msg = errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown";
        CSLOG_ERROR("Failed to compile bgra_to_nv12.hlsl: %s", msg);
        return false;
    }

    // Root signature:
    // [0] 8 x 32-bit root constants (b0)
    // [1] Descriptor table: SRV t0
    // [2] Descriptor table: UAV u0, u1
    // Static sampler s0: linear clamp
    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    srvRange.BaseShaderRegister = 0;

    D3D12_DESCRIPTOR_RANGE uavRange{};
    uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uavRange.NumDescriptors = 2;
    uavRange.BaseShaderRegister = 0;

    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.RegisterSpace = 0;
    params[0].Constants.Num32BitValues = sizeof(ConvertRootConstants) / 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &srvRange;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable.NumDescriptorRanges = 1;
    params[2].DescriptorTable.pDescriptorRanges = &uavRange;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 3;
    rsDesc.pParameters = params;
    rsDesc.NumStaticSamplers = 1;
    rsDesc.pStaticSamplers = &sampler;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> sigBlob;
    hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr)) {
        CSLOG_ERROR("D3D12SerializeRootSignature failed: 0x%08lX", hr);
        return false;
    }

    hr = device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                     IID_PPV_ARGS(&m_rootSig));
    if (FAILED(hr)) return false;

    D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = m_rootSig.Get();
    psoDesc.CS.pShaderBytecode = csBlob->GetBufferPointer();
    psoDesc.CS.BytecodeLength = csBlob->GetBufferSize();

    hr = device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&m_pso));
    if (FAILED(hr)) {
        CSLOG_ERROR("CreateComputePipelineState failed: 0x%08lX", hr);
        return false;
    }
    return true;
}

bool ColorConverter::AllocateTextures(ID3D12Device* d3d12Dev, ID3D11Device* d3d11Dev) {
    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    // 1. Planar Y UAV (R8_UNORM, W x H)
    D3D12_RESOURCE_DESC yDesc{};
    yDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    yDesc.Width = m_dstWidth;
    yDesc.Height = m_dstHeight;
    yDesc.DepthOrArraySize = 1;
    yDesc.MipLevels = 1;
    yDesc.Format = DXGI_FORMAT_R8_UNORM;
    yDesc.SampleDesc.Count = 1;
    yDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    HRESULT hr = d3d12Dev->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &yDesc,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&m_yPlaneTex));
    if (FAILED(hr)) return false;

    // 2. Planar UV UAV (R8G8_UNORM, W/2 x H/2)
    D3D12_RESOURCE_DESC uvDesc = yDesc;
    uvDesc.Width = m_dstWidth / 2;
    uvDesc.Height = m_dstHeight / 2;
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;

    hr = d3d12Dev->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &uvDesc,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&m_uvPlaneTex));
    if (FAILED(hr)) return false;

    // Populate UAV descriptors in compute heap for each double-buffered slot
    D3D12_CPU_DESCRIPTOR_HANDLE cpuStart = m_computeHeap->GetCPUDescriptorHandleForHeapStart();

    D3D12_UNORDERED_ACCESS_VIEW_DESC uavY{};
    uavY.Format = DXGI_FORMAT_R8_UNORM;
    uavY.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

    D3D12_UNORDERED_ACCESS_VIEW_DESC uavUV{};
    uavUV.Format = DXGI_FORMAT_R8G8_UNORM;
    uavUV.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

    for (uint32_t s = 0; s < kSlots; ++s) {
        D3D12_CPU_DESCRIPTOR_HANDLE hY = cpuStart;
        hY.ptr += static_cast<SIZE_T>(s * 4 + 1) * m_descSize;
        d3d12Dev->CreateUnorderedAccessView(m_yPlaneTex.Get(), nullptr, &uavY, hY);

        D3D12_CPU_DESCRIPTOR_HANDLE hUV = cpuStart;
        hUV.ptr += static_cast<SIZE_T>(s * 4 + 2) * m_descSize;
        d3d12Dev->CreateUnorderedAccessView(m_uvPlaneTex.Get(), nullptr, &uavUV, hUV);
    }

    // 3. Create double-buffered Shared NV12 Textures on D3D11 (NT Shared Handle) and open in D3D12
    for (uint32_t s = 0; s < kSlots; ++s) {
        D3D11_TEXTURE2D_DESC nv12Desc{};
        nv12Desc.Width = m_dstWidth;
        nv12Desc.Height = m_dstHeight;
        nv12Desc.MipLevels = 1;
        nv12Desc.ArraySize = 1;
        nv12Desc.Format = DXGI_FORMAT_NV12;
        nv12Desc.SampleDesc.Count = 1;
        nv12Desc.Usage = D3D11_USAGE_DEFAULT;
        nv12Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        nv12Desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;

        hr = d3d11Dev->CreateTexture2D(&nv12Desc, nullptr, &m_d3d11Nv12Tex[s]);
        if (FAILED(hr)) {
            nv12Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            hr = d3d11Dev->CreateTexture2D(&nv12Desc, nullptr, &m_d3d11Nv12Tex[s]);
        }
        if (FAILED(hr)) {
            nv12Desc.BindFlags = 0;
            hr = d3d11Dev->CreateTexture2D(&nv12Desc, nullptr, &m_d3d11Nv12Tex[s]);
        }
        if (FAILED(hr)) {
            CSLOG_ERROR("ColorConverter: Failed to create shared D3D11 NV12 texture[%u]: 0x%08lX", s, hr);
            return false;
        }

        ComPtr<IDXGIResource1> dxgiRes;
        hr = m_d3d11Nv12Tex[s].As(&dxgiRes);
        if (FAILED(hr)) return false;

        HANDLE sharedTexHandle = nullptr;
        hr = dxgiRes->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                         nullptr, &sharedTexHandle);
        if (FAILED(hr) || !sharedTexHandle) {
            CSLOG_ERROR("ColorConverter: CreateSharedHandle for NV12[%u] failed: 0x%08lX", s, hr);
            return false;
        }

        hr = d3d12Dev->OpenSharedHandle(sharedTexHandle, IID_PPV_ARGS(&m_d3d12Nv12Tex[s]));
        CloseHandle(sharedTexHandle);
        if (FAILED(hr)) {
            CSLOG_ERROR("ColorConverter: D3D12 OpenSharedHandle for NV12[%u] failed: 0x%08lX", s, hr);
            return false;
        }
    }

    return true;
}

void ColorConverter::Shutdown() {
    if (m_d3d12 && m_d3d12->Device() && m_d3d12Fence && m_fenceVal > 1) {
        WaitGpuComplete(m_fenceVal - 1);
    }
    for (uint32_t s = 0; s < kSlots; ++s) {
        m_d3d12Nv12Tex[s].Reset();
        m_d3d11Nv12Tex[s].Reset();
        m_cmdAlloc[s].Reset();
        m_slotFenceVal[s] = 0;
    }
    m_uvPlaneTex.Reset();
    m_yPlaneTex.Reset();
    m_d3d11Fence.Reset();
    m_d3d12Fence.Reset();
    if (m_cpuEvent) {
        CloseHandle(m_cpuEvent);
        m_cpuEvent = nullptr;
    }
    m_computeHeap.Reset();
    m_cmdList.Reset();
    m_pso.Reset();
    m_rootSig.Reset();
    m_computeQueue.Reset();
    m_d3d12 = nullptr;
    m_dstWidth = 0;
    m_dstHeight = 0;
}

void ColorConverter::WaitGpuComplete(uint64_t fenceValue) {
    if (!m_d3d12Fence || !m_cpuEvent || fenceValue == 0) return;
    if (m_d3d12Fence->GetCompletedValue() < fenceValue) {
        if (SUCCEEDED(m_d3d12Fence->SetEventOnCompletion(fenceValue, m_cpuEvent))) {
            WaitForSingleObject(m_cpuEvent, 2000);
        }
    }
}

bool ColorConverter::Convert(ID3D12Resource* srcBgraTexture,
                             D3D12_RESOURCE_STATES srcCurrentState,
                             const CropUvRect& crop,
                             ID3D12Fence* waitFence,
                             uint64_t waitFenceValue,
                             ID3D11Texture2D*& outD3D11Nv12,
                             uint64_t& outSignalValue) {
    const uint32_t slot = (m_activeSlot + 1) % kSlots;
    if (!m_d3d12 || !m_d3d12->Device() || !m_computeQueue || !srcBgraTexture ||
        !m_d3d12Nv12Tex[slot] || !m_cmdAlloc[slot]) {
        return false;
    }

    // Wait only for this slot's previous submission (2 frames ago -> normally already complete, 0 ms stall)
    if (m_slotFenceVal[slot] > 0) {
        WaitGpuComplete(m_slotFenceVal[slot]);
    }
    m_activeSlot = slot;

    if (FAILED(m_cmdAlloc[slot]->Reset())) return false;
    if (FAILED(m_cmdList->Reset(m_cmdAlloc[slot].Get(), m_pso.Get()))) return false;

    // Bind source BGRA SRV into slot's descriptor base
    D3D12_RESOURCE_DESC srcDesc = srcBgraTexture->GetDesc();
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Format = srcDesc.Format;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = m_computeHeap->GetCPUDescriptorHandleForHeapStart();
    srvCpu.ptr += static_cast<SIZE_T>(slot * 4) * m_descSize;
    m_d3d12->Device()->CreateShaderResourceView(srcBgraTexture, &srvDesc, srvCpu);

    // Transition source if needed
    bool transitionSrc = (srcCurrentState != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE &&
                          srcCurrentState != (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
    if (transitionSrc) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = srcBgraTexture;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = srcCurrentState;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        m_cmdList->ResourceBarrier(1, &b);
    }

    // Dispatch BGRA -> Y + UV compute shader
    ID3D12DescriptorHeap* heaps[] = { m_computeHeap.Get() };
    m_cmdList->SetDescriptorHeaps(1, heaps);
    m_cmdList->SetComputeRootSignature(m_rootSig.Get());

    ConvertRootConstants rc{};
    rc.uvOffsetX = crop.u0;
    rc.uvOffsetY = crop.v0;
    rc.uvScaleX  = crop.uSize;
    rc.uvScaleY  = crop.vSize;
    rc.dstWidth  = m_dstWidth;
    rc.dstHeight = m_dstHeight;
    m_cmdList->SetComputeRoot32BitConstants(0, sizeof(rc) / 4, &rc, 0);

    D3D12_GPU_DESCRIPTOR_HANDLE gpuSrv = m_computeHeap->GetGPUDescriptorHandleForHeapStart();
    gpuSrv.ptr += static_cast<UINT64>(slot * 4) * m_descSize;
    m_cmdList->SetComputeRootDescriptorTable(1, gpuSrv);
    D3D12_GPU_DESCRIPTOR_HANDLE gpuUav = gpuSrv;
    gpuUav.ptr += static_cast<UINT64>(1) * m_descSize;
    m_cmdList->SetComputeRootDescriptorTable(2, gpuUav);

    const uint32_t groupsX = ((m_dstWidth / 2u) + 7u) / 8u;
    const uint32_t groupsY = ((m_dstHeight / 2u) + 7u) / 8u;
    m_cmdList->Dispatch(groupsX, groupsY, 1);

    // Transition Y & UV UAVs -> COPY_SOURCE, Shared NV12 -> COPY_DEST
    ID3D12Resource* dstNv12 = m_d3d12Nv12Tex[slot].Get();
    D3D12_RESOURCE_BARRIER preCopy[3]{};
    preCopy[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    preCopy[0].Transition.pResource = m_yPlaneTex.Get();
    preCopy[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    preCopy[0].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    preCopy[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;

    preCopy[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    preCopy[1].Transition.pResource = m_uvPlaneTex.Get();
    preCopy[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    preCopy[1].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    preCopy[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;

    preCopy[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    preCopy[2].Transition.pResource = dstNv12;
    preCopy[2].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    preCopy[2].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    preCopy[2].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    m_cmdList->ResourceBarrier(3, preCopy);

    // Copy Plane 0 (Y: subresource 0)
    D3D12_TEXTURE_COPY_LOCATION dstY{}, srcY{};
    dstY.pResource = dstNv12;
    dstY.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstY.SubresourceIndex = 0;
    srcY.pResource = m_yPlaneTex.Get();
    srcY.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcY.SubresourceIndex = 0;
    m_cmdList->CopyTextureRegion(&dstY, 0, 0, 0, &srcY, nullptr);

    // Copy Plane 1 (UV: subresource 1)
    D3D12_TEXTURE_COPY_LOCATION dstUV{}, srcUV{};
    dstUV.pResource = dstNv12;
    dstUV.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstUV.SubresourceIndex = 1;
    srcUV.pResource = m_uvPlaneTex.Get();
    srcUV.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcUV.SubresourceIndex = 0;
    m_cmdList->CopyTextureRegion(&dstUV, 0, 0, 0, &srcUV, nullptr);

    // Restore resource states (NV12 MUST return to COMMON before cross-API D3D11 access!)
    D3D12_RESOURCE_BARRIER postCopy[3]{};
    postCopy[0] = preCopy[0];
    std::swap(postCopy[0].Transition.StateBefore, postCopy[0].Transition.StateAfter);
    postCopy[1] = preCopy[1];
    std::swap(postCopy[1].Transition.StateBefore, postCopy[1].Transition.StateAfter);
    postCopy[2] = preCopy[2];
    std::swap(postCopy[2].Transition.StateBefore, postCopy[2].Transition.StateAfter);
    m_cmdList->ResourceBarrier(3, postCopy);

    if (transitionSrc) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = srcBgraTexture;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.StateAfter = srcCurrentState;
        m_cmdList->ResourceBarrier(1, &b);
    }

    if (FAILED(m_cmdList->Close())) return false;

    ID3D12CommandQueue* queue = m_computeQueue.Get();
    if (waitFence && waitFenceValue > 0) {
        queue->Wait(waitFence, waitFenceValue);
    }

    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    queue->ExecuteCommandLists(1, lists);

    outSignalValue = m_fenceVal++;
    m_slotFenceVal[slot] = outSignalValue;
    queue->Signal(m_d3d12Fence.Get(), outSignalValue);
    outD3D11Nv12 = m_d3d11Nv12Tex[slot].Get();
    return true;
}

} // namespace camscreen
