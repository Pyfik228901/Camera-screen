// Camera-Screen GPU Zero-Copy Crop + Scale + BGRA-to-NV12 Compute Shader
// Color Space: ITU-R BT.709 Studio Range (Y: 16..235, UV: 16..240)
// Each thread processes one 2x2 output luma block and one 4:2:0 chroma pair.

cbuffer ConvertParams : register(b0) {
    float2 uvOffset;   // Normalized top-left of crop rectangle in source texture
    float2 uvScale;    // Normalized width/height of crop rectangle in source texture
    uint   dstWidth;   // Even output width in pixels
    uint   dstHeight;  // Even output height in pixels
    uint   pad0;
    uint   pad1;
};

Texture2D<float4>       SrcBGRA : register(t0);
RWTexture2D<unorm float>  OutY  : register(u0);
RWTexture2D<unorm float2> OutUV : register(u1);
SamplerState            LinearClamp : register(s0);

// ITU-R BT.709 studio swing conversion
float ComputeY(float3 rgb) {
    // Y = 16/255 + (0.182586*R + 0.614231*G + 0.062007*B)
    return saturate(0.0627451f + dot(rgb, float3(0.1825859f, 0.6142306f, 0.0620071f)));
}

float2 ComputeUV(float3 rgb) {
    // Cb = 128/255 + (-0.100644*R - 0.338572*G + 0.439216*B)
    // Cr = 128/255 + ( 0.439216*R - 0.398942*G - 0.040274*B)
    float u = 0.5019608f + dot(rgb, float3(-0.1006437f, -0.3385720f,  0.4392157f));
    float v = 0.5019608f + dot(rgb, float3( 0.4392157f, -0.3989422f, -0.0402735f));
    return saturate(float2(u, v));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    uint x2 = tid.x * 2u;
    uint y2 = tid.y * 2u;
    if (x2 >= dstWidth || y2 >= dstHeight) {
        return;
    }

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

    // 2x2 box-filtered chroma for clean 4:2:0 subsampling
    float3 avgRgb = 0.25f * (c00 + c10 + c01 + c11);
    OutUV[tid.xy] = ComputeUV(avgRgb);
}
