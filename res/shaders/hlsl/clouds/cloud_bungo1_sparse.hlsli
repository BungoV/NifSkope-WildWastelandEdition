// Milestone B (Fusion Shaders origin/bungo1): shared sparse tile scheduling & depth compatibility
// for half-res Trace (cloud_march(_a)_view_ps) and Reconstruct (cloud_resolve(_a)_view_ps).
// Channel packing:
//   TraceAux (cvMarchDepth): x = D_km, y = sceneDist_km, z = flashW, w = asfloat(hp.x | (hp.y << 16))
//   HistAux  (cvPrevDepth):  x = D_km, y = sceneDist_km, z = flashW, w = fill (1 = fill, 0 = traced/valid)
#ifndef WW_CLOUD_BUNGO1_SPARSE_HLSLI
#define WW_CLOUD_BUNGO1_SPARSE_HLSLI

bool VcCompatibleKm(float aKm, float bKm)
{
    return abs(aKm - bKm) < 0.1f * min(aKm, bKm) + 0.02f;
}

uint2 VcRayPixel(float4 aux)
{
    const uint v = asuint(aux.w);
    return uint2(v & 0xFFFFu, v >> 16u);
}

float VcHalfDistKm(uint2 hp, float2 histSize, float4 proj, float4 sceneZ, Texture2D<float4> sceneTex, SamplerState sceneSmp)
{
    if (sceneZ.w < 0.5f)
    {
        return 1e5f;
    }
    const float2 uv = (float2(hp) + 0.5f.xx) / max(histSize, 1.0f.xx);
    const float z = sceneTex.SampleLevel(sceneSmp, uv, 0.0f).x;
    if (z <= 1e-6f)
    {
        return 1e5f;
    }
    const float2 ndc = uv * 2.0f - 1.0f.xx;
    const float3 v = float3((ndc.x + proj.z) / proj.x, (ndc.y + proj.w) / proj.y, -1.0f);
    return ((length(v) * sceneZ.y) / max(z + sceneZ.x, 1e-7f)) * sceneZ.z;
}

uint2 VcSlotOfPhase(uint K, uint phase)
{
    if (K <= 1u)
    {
        return uint2(0u, 0u);
    }
    const uint kk = K * K;
    const uint p = phase % kk;
    if (K == 2u)
    {
        const uint2 o[4] = { uint2(0u, 0u), uint2(1u, 1u), uint2(1u, 0u), uint2(0u, 1u) };
        return o[p];
    }
    if (K == 3u)
    {
        const uint2 o[9] = { uint2(0u, 0u), uint2(1u, 2u), uint2(2u, 1u), uint2(2u, 0u), uint2(0u, 2u), uint2(1u, 1u),
            uint2(0u, 1u), uint2(1u, 0u), uint2(2u, 2u) };
        return o[p];
    }
    uint s;
    if (K == 4u)
    {
        const uint b[16] = { 0u, 8u, 2u, 10u, 12u, 4u, 14u, 6u, 3u, 11u, 1u, 9u, 15u, 7u, 13u, 5u };
        s = b[p];
    }
    else
    {
        const uint step = K == 5u ? 7u : (K == 6u ? 13u : (K == 7u ? 17u : 27u));
        s = (p * step) % kk;
    }
    return uint2(s % K, s / K);
}

uint VcTileOffset(uint2 tile, uint K)
{
    uint h = (tile.x * 747796405u + tile.y * 2891336453u) ^ 0x9e3779b9u;
    h = (h ^ (h >> 15u)) * 2246822519u;
    return ((h >> 24u) * K * K) / 256u;
}

bool VcMovesAllowed(uint2 tile, uint frame, uint K)
{
    return (((frame / max(K * K, 1u)) + tile.x + tile.y) & 1u) == 1u;
}

uint2 VcScheduledSlot(uint2 tile, uint frame, uint K)
{
    return VcSlotOfPhase(K, frame + VcTileOffset(tile, K));
}

#endif // WW_CLOUD_BUNGO1_SPARSE_HLSLI
