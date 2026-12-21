// Milestone B (Fusion Shaders origin/bungo1): Reconstruct fragment body shared by cloud_resolve_view_ps.hlsl
// and cloud_resolve_a_view_ps.hlsl (port of VolumetricCloudsReconstructCS.hlsl).
// Aux channel packing:
//   TraceAux (cvMarchDepth): x = D_km, y = sceneDist_km, z = flashW, w = asfloat(hp.x | (hp.y << 16))
//   HistAux  (cvPrevDepth):  x = D_km, y = sceneDist_km, z = flashW, w = fill (1 = fill, 0 = traced/valid)
#ifndef WW_CLOUD_BUNGO1_RECONSTRUCT_HLSLI
#define WW_CLOUD_BUNGO1_RECONSTRUCT_HLSLI

#include "cloud_bungo1_sparse.hlsli"

float2 cvRecDriftAtKm(float altKm)
{
    float2 d = 0.0f.xx;
    float w = 0.0f;
    [unroll] for (uint l = 0u; l < 3u; ++l)
    {
        if (cvRecLayer[l].z < 0.5f) continue;
        const float m = smoothstep(cvRecLayer[l].x - 0.2f, cvRecLayer[l].x, altKm)
                      * (1.0f - smoothstep(cvRecLayer[l].y, cvRecLayer[l].y + 0.2f, altKm));
        const float2 dl = (l == 0u) ? cvRecDrift01.xy : ((l == 1u) ? cvRecDrift01.zw : cvRecDrift2.xy);
        d += dl * m;
        w += m;
    }
    return w > 0.0f ? d / max(w, 1.0f) : 0.0f.xx;
}

float4 cvRecCatmullWeights(float t)
{
    return float4(
        t * (-0.5f + t * (1.0f - 0.5f * t)),
        1.0f + t * t * (-2.5f + 1.5f * t),
        t * (0.5f + t * (2.0f - 1.5f * t)),
        t * t * (-0.5f + 0.5f * t));
}

bool cvRecReprojectKm(float3 offsetFromPrevKm, out float2 pvPx)
{
    const float3 v = float3(
        dot(cvPrevCam[0], offsetFromPrevKm),
        dot(cvPrevCam[1], offsetFromPrevKm),
        dot(cvPrevCam[2], offsetFromPrevKm));
    pvPx = 0.0f.xx;
    if (v.z >= -1e-4f)
    {
        return false;
    }
    const float2 vr = v.xy / (-v.z).xx;
    const float2 pn = float2(vr.x * cvPrevProj.x - cvPrevProj.z, vr.y * cvPrevProj.y - cvPrevProj.w);
    const float2 uv = pn * 0.5f + 0.5f.xx;
    pvPx = uv * cvHistSize - 0.5f.xx;
    return all(pvPx >= -0.5f.xx) && all(pvPx <= cvHistSize - 0.5f.xx);
}

bool cvRecSampleHistory(uint2 hp, float3 dir, float myDistKm, float DrInKm,
    out float4 hist, out float2 histAux, out float histFill, out float k)
{
    hist = 0.0f.xxxx;
    histAux = 0.0f.xx;
    histFill = 1.0f;
    k = 1.0f;
    float Dr = min(DrInKm, 2000.0f);
    if (Dr >= 0.99f * min(myDistKm, 2000.0f))
    {
        // Sky ray: pick first active layer midpoint for wind advection
        float loKm = 1e4f;
        [unroll] for (uint l = 0u; l < 3u; ++l)
        {
            if (cvRecLayer[l].z > 0.5f) loKm = min(loKm, cvRecLayer[l].x);
        }
        if (loKm < 1e3f && dir.z > 0.01f && cvCamKm.z < loKm)
        {
            const float dHit = (loKm - cvCamKm.z) / dir.z;
            if (dHit < myDistKm) Dr = min(dHit + 1.0f, 2000.0f);
        }
    }
    const float3 pKm = dir * Dr;
    const float3 camStepKm = cvCamKm - cvPrevCamKm;
    const float altKm = cvCamKm.z + pKm.z + dot(pKm.xy, pKm.xy) / 12720.0f;
    const float2 driftKm = cvRecDriftAtKm(altKm);
    float2 pv = float2(hp), pvCam = float2(hp);
    bool ok = true, okCam = true;
    if (cvReproj > 0.5f)
    {
        ok = cvRecReprojectKm(pKm + camStepKm - float3(driftKm, 0.0f), pv);
        okCam = cvRecReprojectKm(pKm + camStepKm, pvCam);
    }
    // Stillness snap: frozen camera lands on its own texel bit-exact
    if (all(abs(pv - float2(hp)) < 1e-3f)) pv = float2(hp);
    if (all(abs(pvCam - float2(hp)) < 1e-3f)) pvCam = float2(hp);
    bool have = false;
    const int2 maxHp = int2(cvHistSize) - int2(1, 1);
    if (ok)
    {
        const int2 i0 = int2(floor(pv));
        const float2 f = pv - float2(i0);
        float4 acc = 0.0f.xxxx;
        float2 accA = 0.0f.xx;
        float wa = 0.0f, accFill = 0.0f;
        float4 c00 = 0.0f.xxxx, c10 = 0.0f.xxxx, c01 = 0.0f.xxxx, c11 = 0.0f.xxxx;
        uint compatCount = 0u;
        [unroll] for (int b = 0; b < 2; ++b)
        {
            [unroll] for (int a = 0; a < 2; ++a)
            {
                const int2 q = clamp(i0 + int2(a, b), int2(0, 0), maxHp);
                const float4 pa = cvPrevDepth.Load(int3(q, 0));
                if (!VcCompatibleKm(pa.y, myDistKm))
                {
                    continue;
                }
                compatCount++;
                const float4 pc = cvPrev.Load(int3(q, 0));
                if (b == 0)
                {
                    if (a == 0) c00 = pc; else c10 = pc;
                }
                else
                {
                    if (a == 0) c01 = pc; else c11 = pc;
                }
                const float w = (a != 0 ? f.x : 1.0f - f.x) * (b != 0 ? f.y : 1.0f - f.y);
                if (w <= 0.0f) continue;
                acc += pc * w;
                accA += float2(pa.x, pa.z) * w;
                accFill += pa.w * w;
                wa += w;
            }
        }
        if (wa > 1e-4f)
        {
            hist = acc / wa;
            histAux = accA / wa;
            histFill = (accFill / wa > 0.5f) ? 1.0f : 0.0f;
            have = true;
            if (compatCount == 4u && any(f > 0.0f))
            {
                // Verify all 16 neighbors in 4x4 are depth-compatible before Catmull-Rom
                bool all16 = true;
                [unroll] for (int jj = -1; jj <= 2; ++jj)
                {
                    [unroll] for (int ii = -1; ii <= 2; ++ii)
                    {
                        const int2 q = clamp(i0 + int2(ii, jj), int2(0, 0), maxHp);
                        if (!VcCompatibleKm(cvPrevDepth.Load(int3(q, 0)).y, myDistKm))
                        {
                            all16 = false;
                        }
                    }
                }
                if (all16)
                {
                    const float4 crLo = min(min(c00, c10), min(c01, c11));
                    const float4 crHi = max(max(c00, c10), max(c01, c11));
                    const float4 wx = cvRecCatmullWeights(f.x);
                    const float4 wy = cvRecCatmullWeights(f.y);
                    float4 cr = 0.0f.xxxx;
                    [unroll] for (int jj = 0; jj < 4; ++jj)
                    {
                        float4 row = 0.0f.xxxx;
                        [unroll] for (int ii = 0; ii < 4; ++ii)
                        {
                            const int2 q = clamp(i0 + int2(ii - 1, jj - 1), int2(0, 0), maxHp);
                            row += cvPrev.Load(int3(q, 0)) * wx[ii];
                        }
                        cr += row * wy[jj];
                    }
                    hist = clamp(cr, crLo, crHi);
                }
            }
            hist = float4(max(hist.rgb, 0.0f.xxx), saturate(hist.a));
        }
    }
    const float motion = okCam ? length(pvCam - float2(hp)) : 1e3f;
    const float rKm = max(Dr, 0.05f);
    const float drift1Km = max(max(length(cvRecDrift01.xy), length(cvRecDrift01.zw)), length(cvRecDrift2.xy));
    const float expectedError = cvRec0.w + (drift1Km + 0.5f * length(camStepKm)) / max(cvRec0.z, 1e-6f) / rKm;
    const float driftPx = length(driftKm) / max(cvRec0.z, 1e-6f) / rKm;
    k = saturate(4.0f * max(min(motion, expectedError), driftPx));
    return have;
}

void cvBungo1Reconstruct(bool temporalAccum)
{
    const uint2 hp = uint2(floor(gl_FragCoord.xy));
    const uint K = max(uint(cvRec0.y + 0.5f), 1u);
    const float myDist = VcHalfDistKm(hp, cvHistSize, cvProj, cvRecSceneZ, cvScene, _cvScene_sampler);
    // Opaque-below-cloud-base early-out
    if (myDist < 9.9e4f)
    {
        float lowestBase = 1e4f;
        [unroll] for (uint l = 0u; l < 3u; ++l)
        {
            if (cvRecLayer[l].z > 0.5f) lowestBase = min(lowestBase, cvRecLayer[l].x);
        }
        if (cvCamKm.z < lowestBase && (cvCamKm.z + myDist + (myDist * myDist) / 12720.0f) <= lowestBase)
        {
            cvOut = float4(0.0f, 0.0f, 0.0f, 1.0f);
            cvDepth = float4(min(myDist, 10000.0f), myDist, 0.0f, 0.0f);
            return;
        }
    }
    const int2 tile = int2(hp / K);
    const int2 tilesDim = int2(cvRecDrift2.zw);
    const float4 freshAux = cvMarchDepth.Load(int3(clamp(tile, int2(0, 0), max(tilesDim - 1, int2(0, 0))), 0));
    const bool isFresh = (K == 1u) || all(VcRayPixel(freshAux) == hp);
    float4 freshC = 0.0f.xxxx;
    float2 freshA = float2(freshAux.x, freshAux.z);
    float4 lo = 1e30f.xxxx, hi = (-1e30f).xxxx, fill = 0.0f.xxxx, fill2 = 0.0f.xxxx;
    float2 loA = 1e30f.xx, hiA = (-1e30f).xx, fillA = 0.0f.xx;
    float wsum = 0.0f, nearD = -1.0f, nearDd = 1e30f, nearCd = 1e30f, opD = 0.0f, opW = 0.0f;
    float4 nearC = float4(0.0f, 0.0f, 0.0f, 1.0f), nearAux = 0.0f.xxxx;
    float4 fillC = 0.0f.xxxx;
    float2 fillAux = 0.0f.xx;
    bool haveFill = false;
    float Dr = freshAux.x;

    if (isFresh)
    {
        freshC = cvMarch.Load(int3(clamp(tile, int2(0, 0), max(tilesDim - 1, int2(0, 0))), 0));
        if (!(cvHistOn > 0.5f && temporalAccum && K > 1u))
        {
            cvOut = freshC;
            cvDepth = float4(freshA.x, myDist, freshA.y, 0.0f);
            return;
        }
    }
    else
    {
        const float invK2 = 1.0f / float(K * K);
        [unroll] for (int j = -1; j <= 1; ++j)
        {
            [unroll] for (int i = -1; i <= 1; ++i)
            {
                const int2 nt = tile + int2(i, j);
                if (any(nt < 0) || any(nt >= tilesDim)) continue;
                const float4 a = cvMarchDepth.Load(int3(nt, 0));
                const float4 c = cvMarch.Load(int3(nt, 0));
                const float2 dd = float2(VcRayPixel(a)) - float2(hp);
                const float d2 = dot(dd, dd) * invK2;
                if (d2 < nearDd)
                {
                    nearDd = d2;
                    nearC = c;
                    nearAux = a;
                }
                if (!VcCompatibleKm(a.y, myDist)) continue;
                const float w = exp2(-2.885f * d2);
                lo = min(lo, c);
                hi = max(hi, c);
                const float2 az = float2(a.x, a.z);
                loA = min(loA, az);
                hiA = max(hiA, az);
                fill += c * w;
                fill2 += c * c * w;
                fillA += az * w;
                wsum += w;
                opD += w * (1.0f - c.a) * a.x;
                opW += w * (1.0f - c.a);
                if (d2 < nearCd)
                {
                    nearCd = d2;
                    nearD = a.x;
                }
            }
        }
        haveFill = wsum > 1e-6f;
        if (haveFill)
        {
            fillC = fill / wsum;
            fillAux = fillA / wsum;
        }
        else
        {
            // 5x5 outer ring fallback
            [loop] for (int jj = -2; jj <= 2; ++jj)
            {
                [loop] for (int ii = -2; ii <= 2; ++ii)
                {
                    if (abs(ii) < 2 && abs(jj) < 2) continue;
                    const int2 nt = tile + int2(ii, jj);
                    if (any(nt < 0) || any(nt >= tilesDim)) continue;
                    const float4 a = cvMarchDepth.Load(int3(nt, 0));
                    if (!VcCompatibleKm(a.y, myDist)) continue;
                    const float2 dd = float2(VcRayPixel(a)) - float2(hp);
                    const float d2 = dot(dd, dd) * invK2;
                    const float w = exp2(-0.72f * d2);
                    const float4 c = cvMarch.Load(int3(nt, 0));
                    lo = min(lo, c);
                    hi = max(hi, c);
                    const float2 az = float2(a.x, a.z);
                    loA = min(loA, az);
                    hiA = max(hiA, az);
                    fill += c * w;
                    fill2 += c * c * w;
                    fillA += az * w;
                    wsum += w;
                }
            }
            haveFill = wsum > 1e-6f;
            fillC = haveFill ? (fill / wsum) : nearC;
            fillAux = haveFill ? (fillA / wsum) : float2(nearAux.x, nearAux.z);
            if (!haveFill)
            {
                lo = fillC;
                hi = fillC;
            }
        }
        if (cvHistOn < 0.5f)
        {
            cvOut = fillC;
            cvDepth = float4(fillAux.x, haveFill ? myDist : nearAux.y, fillAux.y, 1.0f);
            return;
        }
        Dr = (opW > 0.02f * max(wsum, 1e-6f)) ? (opD / opW) :
             (VcCompatibleKm(freshAux.y, myDist) ? freshAux.x : (nearD > 0.0f ? nearD : myDist));
    }

    const float2 uv = (float2(hp) + 0.5f.xx) / cvHistSize;
    const float2 ndc = uv * 2.0f - 1.0f.xx;
    const float3 du = mul(float3((ndc.x + cvProj.z) / cvProj.x, (ndc.y + cvProj.w) / cvProj.y, -1.0f), cvCam);
    const float3 dir = normalize(du);
    float4 hist = fillC;
    float2 histAux = fillAux;
    float histFill = 1.0f;
    float k = 0.0f;
    const bool have = cvRecSampleHistory(hp, dir, myDist, Dr, hist, histAux, histFill, k);
    if (isFresh)
    {
        if (have && histFill < 0.5f)
        {
            const float alpha = lerp(0.25f, 1.0f, k);
            freshC = lerp(hist, freshC, alpha);
            freshA = lerp(histAux, freshA, alpha);
        }
        cvOut = freshC;
        cvDepth = float4(freshA.x, myDist, freshA.y, 0.0f);
        return;
    }
    if (!have && !haveFill)
    {
        cvOut = nearC;
        cvDepth = float4(nearAux.x, nearAux.y, nearAux.z, 1.0f);
        return;
    }
    if (have && haveFill)
    {
        if (wsum > 1e-6f)
        {
            const float4 sd = sqrt(max(fill2 / wsum - fillC * fillC, 0.0f.xxxx));
            lo = fillC - 2.0f * sd;
            hi = fillC + 2.0f * sd;
        }
        hist = lerp(hist, clamp(hist, lo, hi), k);
        histAux = lerp(histAux, clamp(histAux, loA, hiA), k);
    }
    cvOut = have ? hist : fillC;
    const float2 outA = have ? histAux : fillAux;
    cvDepth = float4(outA.x, myDist, outA.y, have ? histFill : 1.0f);
}

#endif // WW_CLOUD_BUNGO1_RECONSTRUCT_HLSLI
