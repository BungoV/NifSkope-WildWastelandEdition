// Milestone A (Fusion Shaders origin/bungo1): shared 3-layer volumetric cloud density & ray-interval functions.
// Ported verbatim from VolumetricCloudsCommon.hlsli:130-574 & 629-785.
// Included by: cloud_march_view_ps.hlsl, cloud_march_a_view_ps.hlsl, cloud_shadowmap_ps.hlsl.
// Caller must declare cvFusLayer[3]..cvFusShape0 in LooseUniforms and bind:
//   cvShape/_cvShape_sampler (BaseNoise 128^3 RGBA8), cvDetail/_cvDetail_sampler (DetailNoise 64^3 RGBA8),
//   cvFusMap/_cvFusMap_sampler (CloudMap 2048^2 RGBA8), cvDisp/_cvDisp_sampler (Displacement 128^2 RGBA8),
//   cvHeightLut/_cvHeightLut_sampler (HeightLut 64x16 RGBA32F), cvEvo/_cvEvo_sampler (Evolution 512^2 RGBA8),
//   cvDev/_cvDev_sampler (Development 128^2 RG16F), and define WW_FUS_CAM_XY_M (float2 camera world xy in metres).
#ifndef WW_CLOUD_BUNGO1_DENSITY_HLSLI
#define WW_CLOUD_BUNGO1_DENSITY_HLSLI

static const float kVcR = 6360000.0f;
static const float kVcMapTile = 32000.0f;
static const uint kVcLightReuse = 1u;
static const uint kVcDevelopment = 8u;
static const uint kVcRegional = 16u;
static const float kVcBaseErosion = 0.15f;
static const float kVcErosionRise = 0.3f;

static float gVcLightLod = 0.0f;

uint VcFlags() { return uint(cvFusShape0.z + 0.5f); }
bool VcFlag(uint f) { return (VcFlags() & f) != 0u; }

float VcRemap(float v, float lo, float hi, float nlo, float nhi)
{
    return nlo + (v - lo) / max(hi - lo, 1e-5f) * (nhi - nlo);
}

float4 VcMap(float2 xy, float s)
{
    return cvFusMap.SampleLevel(_cvFusMap_sampler, xy / s, 0.0f);
}

float VcRegime(float2 xy)
{
    const float Sr = 40000.0f;
    const float2 r = float2(0.8f * xy.x - 0.6f * xy.y, 0.6f * xy.x + 0.8f * xy.y);
    const float a = VcMap(r + cvFusWind01.zw, Sr).r;
    const float b = VcMap(xy + cvFusWind01.zw, 1.37f * Sr).r;
    return saturate(0.5f + 2.6f * (0.6f * (a - 0.475f) + 0.4f * (b - 0.475f)));
}

float VcRegional(float c, float2 xy, float2 off)
{
    if (!VcFlag(kVcRegional))
    {
        return c;
    }
    const float w = smoothstep(12000.0f, 45000.0f, length(xy - WW_FUS_CAM_XY_M)) * cvFusDrift2.z;
    if (w <= 0.0f)
    {
        return c;
    }
    const float a = VcMap(xy + off, 150000.0f).r;
    const float b = VcMap(xy + off, 61000.0f).r;
    const float n = saturate(0.5f + 2.6f * (0.65f * (a - 0.475f) + 0.35f * (b - 0.475f)));
    return lerp(c, saturate(c + 1.2f * (n - 0.5f)), w);
}

float VcMainCover(float2 xy, out float regime, out float hum)
{
    const float2 off = cvFusWind01.zw;
    regime = VcRegime(xy);
    hum = VcMap(xy + off, 56000.0f).g - 0.5f;
    float c = VcRegional(cvFusLayer[1].z, xy, off);
    const float h = smoothstep(0.6f, 0.9f, c);
    if (h > 0.0f)
    {
        const float dR = 2.0f * ((regime - 0.5f) * (1.0f - h) + 1.6f * hum * h);
        c = saturate(c + 0.35f * h * (dR > 0.0f ? dR : dR * 0.35f));
    }
    return lerp(c, max(c, cvFusLayer[1].z), smoothstep(0.90f, 0.95f, cvFusLayer[1].z));
}

float VcPW(float4 n)
{
    const float wfbm = 0.625f * n.g + 0.25f * n.b + 0.125f * n.a;
    return saturate((VcRemap(n.r, wfbm - 1.0f, 1.0f, 0.0f, 1.0f) - 0.72f) / 0.23f);
}

float VcHash2(float2 i)
{
    float3 p = frac(float3(i.xyx) * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    return frac((p.x + p.y) * p.z);
}

float VcValueNoise(float2 p)
{
    const float2 i = floor(p);
    const float2 u = smoothstep(0.0f, 1.0f, p - i);
    return lerp(lerp(VcHash2(i), VcHash2(i + float2(1.0f, 0.0f)), u.x),
        lerp(VcHash2(i + float2(0.0f, 1.0f)), VcHash2(i + 1.0f), u.x), u.y);
}

struct VcMainInfo
{
    float h;
    float type;
    float closure;
};

float4 VcMainMacro(float2 xy)
{
    float regime, hum;
    const float c = VcMainCover(xy, regime, hum);
    const float closure = smoothstep(0.70f, 1.0f, c);
    const float s = clamp(0.25f * (regime - 0.5f) + 0.5f * hum, -(0.30f - 0.25f * c), 0.06f + 0.25f * c);
    const float A = clamp(c, 0.02f, 0.98f);
    const float qa = 0.475f + 0.0606f * log((1.0f - A) / A);
    return float4(c, closure, hum, qa - 0.5f * s);
}

float VcDensityMainCore(float alt, float2 xy, bool detail, float carve, bool useMacro, float4 macro, bool allowRepBreak, out VcMainInfo info)
{
    info.h = 0.0f;
    info.type = cvFusLayerType.y;
    info.closure = cvFusLayerType.w;
    const float b = cvFusLayer[1].x, t = cvFusLayer[1].y;
    if (cvFusLayerOn.y < 0.5f || cvFusLayer[1].w <= 0.0f || alt <= b)
    {
        return 0.0f;
    }
    const float reach = cvFusLow0.w > 0.5f ? cvFusLow0.z : 0.0f;
    if (alt >= t + reach)
    {
        return 0.0f;
    }
    const float massTile = kVcMapTile * cvFusMain1.w;
    float e = 0.0f;
    bool devSampled = false;
    if (reach > 0.0f && alt >= t)
    {
        e = cvDev.SampleLevel(_cvDev_sampler, (xy + cvFusWind01.zw) / massTile, 0.0f).r;
        devSampled = true;
        if (alt >= t + reach * e)
        {
            return 0.0f;
        }
    }
    const float depth = max(t - b, 1.0f);
    const float hPhys = (alt - b) / depth;
    float2 q = xy - cvFusWindDir01.zw * cvFusWindDir2.z * (alt - b);
    const float2 dw = cvDisp.SampleLevel(_cvDisp_sampler, q / 2300.0f + float2(0.4f, 0.13f) * (alt - b) / 500.0f, 0.0f).xy * 2.0f - 1.0f;
    q += dw * 150.0f;
    const float4 evo = cvEvo.SampleLevel(_cvEvo_sampler, (q + cvFusWind01.zw) / massTile, 0.0f);
    float c = 0.0f, closure = 0.0f, hum = 0.0f, qEff = 0.0f;
    if (useMacro)
    {
        c = macro.x;
        closure = macro.y;
        hum = macro.z;
        qEff = macro.w;
    }
    else
    {
        const float2 dCam = q - WW_FUS_CAM_XY_M;
        const float cRegMax = (VcFlag(kVcRegional) && dot(dCam, dCam) > 144000000.0f)
            ? saturate(cvFusLayer[1].z + 0.6f * abs(cvFusDrift2.z))
            : cvFusLayer[1].z;
        const float hMax = smoothstep(0.6f, 0.9f, cRegMax);
        const float cbPre = saturate(cRegMax + 0.35f * hMax * 1.6f);
        if (cbPre <= 0.70f)
        {
            const float AbPre = clamp(cbPre, 0.02f, 0.98f);
            const float qbPre = 0.475f + 0.0606f * log((1.0f - AbPre) / AbPre);
            if (evo.r - qbPre + 0.5f * (0.06f + 0.25f * cbPre) <= 0.0f)
            {
                return 0.0f;
            }
        }
        float regime;
        c = VcMainCover(q, regime, hum);
        closure = smoothstep(0.70f, 1.0f, c);
        const float s = clamp(0.25f * (regime - 0.5f) + 0.5f * hum, -(0.30f - 0.25f * c), 0.06f + 0.25f * c);
        const float A = clamp(c, 0.02f, 0.98f);
        const float qa = 0.475f + 0.0606f * log((1.0f - A) / A);
        qEff = qa - 0.5f * s;
    }
    info.closure = closure;
    const float z = (evo.r - qEff) / 0.11f;
    const float cov0 = smoothstep(0.0f, 1.0f, saturate(z / 1.2f));
    const float cl = lerp(cov0, 1.0f, closure);
    if (cl <= 0.0f)
    {
        return 0.0f;
    }
    const float mapType = VcMap(q + cvFusWind01.zw, massTile).b;
    const float y = saturate(lerp(saturate(0.5f + (mapType - 0.5f) * 2.0f), cvFusLayerType.y, 0.45f));
    info.type = y;
    const float wbase = evo.b * 1.3f;
    const float lift = lerp(0.12f * saturate(1.0f - wbase), 0.18f * saturate(0.5f + 2.0f * hum), y);
    if (hPhys <= lift)
    {
        return 0.0f;
    }
    if (reach > 0.0f && !devSampled)
    {
        e = cvDev.SampleLevel(_cvDev_sampler, (xy + cvFusWind01.zw) / massTile, 0.0f).r;
    }
    float cD = lerp(0.25f, 1.0f, saturate(cl / 0.6f));
    cD *= lerp(lerp(0.15f, 0.5f, saturate(cl)), 1.0f, y);
    cD = lerp(cD, 0.85f, smoothstep(0.93f, 0.98f, c) * (1.0f - y));
    cD *= lerp(1.0f, lerp(0.5f, 1.0f, cvFusDrift2.w), y);
    cD = lerp(cD, max(cD, 1.0f), 1.0f - exp(-max(z - 0.5f, 0.0f) / 0.8f));
    if (e <= 0.0f)
    {
        const float cDMax = min(max(cD * (1.0f + 0.3f * (1.0f - saturate((cD - 0.6f) / 0.3f)) * (1.0f - closure)), 0.05f), 1.0f);
        if ((hPhys - lift) >= cDMax)
        {
            return 0.0f;
        }
    }
    if (closure < 1.0f)
    {
        const float2 qw = q + cvFusWind01.zw;
        const float tv = (VcValueNoise(qw / 2600.0f) - 0.5f) + (cvDisp.SampleLevel(_cvDisp_sampler, qw / 3100.0f, 0.0f).x - 0.5f);
        cD *= 1.0f + 0.3f * lerp(tv, min(tv, 0.0f), saturate((cD - 0.6f) / 0.3f)) * (1.0f - closure);
    }
    cD = clamp(cD, 0.05f, 1.0f);
    float hc;
    const float hLow = (hPhys - lift) / cD;
    if (e > 0.0f && hLow > 0.35f)
    {
        const float a0 = b + depth * (lift + 0.35f * cD);
        const float top = t + reach * e;
        hc = 0.35f + 0.65f * (alt - a0) / max(top - a0, 1.0f);
    }
    else
    {
        hc = hLow;
    }
    if (hc <= 0.0f || hc >= 1.0f)
    {
        return 0.0f;
    }
    const float bs = 1.0f / (9000.0f * max(cvFusMain0.x, 0.25f));
    const float3 nq = float3((q + cvFusWind01.zw) * bs, (alt + cvFusWind2.z) * bs * 2.0f);
    float4 n = cvShape.SampleLevel(_cvShape_sampler, nq, gVcLightLod);
    const float rw = (allowRepBreak && gVcLightLod <= 0.0f && y < 0.999f) ? smoothstep(0.35f, 0.65f, VcValueNoise(xy / 1500.0f)) * (1.0f - y) : 0.0f;
    if (rw > 0.001f)
    {
        const float2 r41 = float2(0.7547f * nq.x - 0.6561f * nq.y, 0.6561f * nq.x + 0.7547f * nq.y);
        const float3 nq2 = float3(r41 * 1.37f + dw * 0.02f, nq.z * 1.37f + 0.31f);
        const float3 n2 = cvShape.SampleLevel(_cvShape_sampler, nq2, gVcLightLod).gba;
        n.gba = 0.5f + ((1.0f - rw) * (n.gba - 0.5f) + rw * (n2 - 0.5f)) / sqrt((1.0f - rw) * (1.0f - rw) + rw * rw);
    }
    const float pw = VcPW(n);
    const float sc = smoothstep(0.8f, 0.95f, c) * (1.0f - y);
    hc -= sc * 0.2f * (0.5f - n.b);
    if (hc <= 0.0f || hc >= 1.0f)
    {
        return 0.0f;
    }
    info.h = hc;
    const float hb = saturate(hc + 0.08f * (1.0f - smoothstep(0.2f, 0.65f, hc)) * (n.b - 0.5f));
    const float4 lut = cvHeightLut.SampleLevel(_cvHeightLut_sampler, float2(hb * lerp(0.35f, 1.0f, y), y), 0.0f);
    float f = saturate(VcRemap(pw, 1.0f - cl, 1.0f, 0.0f, 1.0f));
    f -= 0.15f * saturate(smoothstep(0.6f, 1.0f, hc) + (1.0f - y) * (1.0f - smoothstep(0.0f, 0.25f, hc))) * (1.0f - closure);
    f = max(f, closure * 0.6f * lerp(0.25f + 0.75f * pw, 1.0f, smoothstep(0.90f, 0.95f, cvFusLayer[1].z)));
    f -= saturate((0.62f - (0.4f * n.b + 0.6f * n.a)) / 0.35f) * 0.1f * (0.25f + 0.75f * hc);
    f += 0.25f * e;
    float fe = f - lut.x;
    if (fe <= 0.0f)
    {
        return 0.0f;
    }
    const float wr = max(lut.z * 0.3f, 0.02f) * lerp(2.0f, 1.0f, y) * lerp(0.5f, 1.5f, cvFusMain0.y);
    if (detail)
    {
        const float K = cvFusMain0.w * lerp(cvFusMain1.z, 1.0f, smoothstep(0.3f, 0.8f, y)) * lerp(0.25f, 1.0f, y);
        const float rise = lerp(kVcBaseErosion, 1.0f, smoothstep(0.0f, kVcErosionRise, hc));
        const float baseFade = 1.0f - smoothstep(0.0f, 0.25f, hc);
        const float maxCarve = (K * rise + cvFusMain1.x * baseFade) * carve;
        if (fe - maxCarve < wr)
        {
            const float3 dp = float3(q + cvFusWind01.zw, alt + 0.5f * cvFusWind2.z);
            const float2 d1 = cvDisp.SampleLevel(_cvDisp_sampler, dp.xy / 1200.0f, 0.0f).zw * 2.0f - 1.0f;
            const float3 dq = (dp + float3(d1 * 120.0f, 0.0f)) / cvFusMain0.z;
            const float4 dn = cvDetail.SampleLevel(_cvDetail_sampler, dq, 0.0f);
            const float dfbm = saturate((0.625f * dn.r + 0.25f * dn.g + 0.125f * dn.b - 0.29f) / 0.41f);
            const float dmod = lerp(dfbm, 1.0f - dfbm, saturate(hc / 0.3f));
            fe -= (dmod * K * rise + cvFusMain1.x * dn.r * baseFade) * carve;
        }
    }
    const float feNorm = saturate(fe / wr);
    const float sb = feNorm * sqrt(feNorm);
    if (sb <= 0.0f)
    {
        return 0.0f;
    }
    const float deckWater = lerp(1.0f, wbase * lerp(0.5f, 1.0f, saturate(cov0 / 0.6f)), smoothstep(0.65f, 1.0f, c) * 0.8f);
    const float lumps = 1.0f - cvFusMain1.y * (1.0f - y) * (1.0f - n.b);
    const float scWater = lerp(1.0f, lerp(0.7f, 1.4f, n.b), sc);
    return sb * lerp(1.0f, cl, 0.5f) * pow(cD, 0.6f) * deckWater * scWater * lerp(0.65f, 1.1f, n.g) * lerp(0.75f, 1.0f, y) * lumps;
}

float VcDensityMain(float alt, float2 xy, bool detail, float carve, out VcMainInfo info)
{
    return VcDensityMainCore(alt, xy, detail, carve, false, 0.0f.xxxx, true, info);
}

float VcDensityMid(float alt, float2 xy, bool detail)
{
    const float b = cvFusLayer[2].x, t = cvFusLayer[2].y;
    if (cvFusLayerOn.z < 0.5f || cvFusLayer[2].w <= 0.0f || alt <= b || alt >= t)
    {
        return 0.0f;
    }
    float2 q = xy + cvFusWind2.xy;
    const float S = cvFusMid0.x;
    const float sheetW = saturate(-cvFusLayerType.z);
    const float cellW = saturate(cvFusLayerType.z);
    const float streak = saturate(cvFusLayerType.x);
    if (streak > 0.0f)
    {
        const float2 wd = cvFusWindDir2.xy;
        const float2 n2 = float2(-wd.y, wd.x);
        q = (dot(q, wd) / (1.0f + 5.0f * streak)) * wd + dot(q, n2) * n2;
    }
    const float a = cvEvo.SampleLevel(_cvEvo_sampler, q / (kVcMapTile * cvFusMain1.w), 0.0f).g;
    const float c = VcRegional(cvFusLayer[2].z, xy, cvFusWind2.xy);
    const float cells = smoothstep(0.0f, 1.0f, saturate(0.5f + (a - (0.475f + 0.275f * (0.5f - sqrt(c)))) / 0.12f));
    const float cl = saturate(c * lerp(0.6f, 1.4f, cells));
    const float4 nA = cvShape.SampleLevel(_cvShape_sampler, float3(q / S, 0.31f), 0.0f);
    const float th = lerp(cvFusMid0.z, cvFusMid0.y, saturate(cl)) - 0.2f * sheetW + 0.06f * cellW;
    if (0.55f * VcPW(nA) + 0.45f + 0.075f * cvFusMid1.w + 0.15f * cellW <= th)
    {
        return 0.0f;
    }
    const float2 r = float2(0.8f * q.x - 0.6f * q.y, 0.6f * q.x + 0.8f * q.y);
    const float4 nB = cvShape.SampleLevel(_cvShape_sampler, float3(r / (0.41f * S), 0.67f), 0.0f);
    float e = 0.55f * VcPW(nA) + 0.30f * VcPW(nB) + 0.15f * nB.g;
    if (cvFusMid1.w > 0.0f)
    {
        const float pf = cvShape.SampleLevel(_cvShape_sampler, float3(q / cvFusMid2.z, 0.83f), 0.0f).g;
        e += cvFusMid1.w * 0.15f * (pf - 0.5f);
    }
    if (cellW > 0.0f)
    {
        const float pc = cvShape.SampleLevel(_cvShape_sampler, float3(q / (0.2f * S), 0.45f), 0.0f).g;
        e += cellW * 0.3f * (pc - 0.5f);
    }
    const float cc = saturate((e - th) / (cvFusMid0.w * (1.0f + 2.0f * sheetW)));
    if (cc <= 0.0f)
    {
        return 0.0f;
    }
    const float4 T = VcMap(q, 40000.0f);
    const float tk = lerp(smoothstep(0.2f, 0.8f, T.g), 0.5f, sheetW);
    const float thick = lerp(cvFusMid2.y, cvFusMid2.x, tk * (0.65f + 0.35f * cc));
    const float hcen = b + (t - b) * saturate(0.5f + 0.4f * (T.b - 0.5f) + 0.25f * (nA.g - 0.5f));
    const float halfT = alt < hcen ? 0.85f * thick : 0.15f * thick;
    const float lens = smoothstep(0.0f, 1.0f, 1.0f - abs(alt - hcen) / max(halfT, 1.0f));
    if (lens <= 0.0f)
    {
        return 0.0f;
    }
    float d = lerp(cvFusMid1.z, 1.0f, tk) * lerp(0.55f, 1.0f, cc) * cc * lens;
    if (detail)
    {
        const float dn = cvDetail.SampleLevel(_cvDetail_sampler, float3(q, alt) / cvFusMain0.z, 0.0f).r;
        d *= 1.0f - cvFusMid1.x * (1.0f - sheetW) * (1.0f - smoothstep(0.2f, 0.7f, cc)) * dn;
        d *= 1.0f - 0.5f * cvFusMid1.y * (1.0f - dn) * smoothstep(0.4f, 0.9f, cc);
    }
    return d;
}

float VcDensityLow(float alt, float2 xy, bool detail, out float nimbo)
{
    nimbo = 0.0f;
    const float b = cvFusLayer[0].x, t = cvFusLayer[0].y;
    if (cvFusLayerOn.x < 0.5f || cvFusLayer[0].w <= 0.0f || alt <= b || alt >= t)
    {
        return 0.0f;
    }
    const float h = (alt - b) / max(t - b, 1.0f);
    const float2 q = xy + cvFusWind01.xy;
    const float2 wd = cvFusWindDir01.xy;
    const float2 uv = float2(dot(q, wd), dot(q, float2(-wd.y, wd.x)));
    const float S = 9000.0f * cvFusLow0.x;
    const float A = VcMap(float2(uv.x / cvFusLow0.y, uv.y), S).r;
    const float B = VcMap(uv, 0.37f * S).r;
    const float c1 = VcRegional(cvFusLayer[0].z, xy, cvFusWind01.xy);
    const float cw = saturate((0.65f * A + 0.35f * B - lerp(0.80f, 0.32f, c1) + 0.08f) / 0.30f);
    float cm = 0.0f;
    if (cvFusLayerOn.w > 0.0f)
    {
        const float wH = cvEvo.SampleLevel(_cvEvo_sampler, (xy + cvFusWind01.zw) / (kVcMapTile * cvFusMain1.w), 0.0f).b * 1.3f;
        cm = saturate((0.55f * wH + 0.45f * (0.65f * A + 0.35f * B) - lerp(1.1f, 0.55f, cvFusLayerOn.w)) / 0.25f);
    }
    if (cw <= 0.0f && cm <= 0.0f)
    {
        return 0.0f;
    }
    const float2 r27 = float2(0.891f * uv.x - 0.454f * uv.y, 0.454f * uv.x + 0.891f * uv.y);
    const float4 bw = cvShape.SampleLevel(_cvShape_sampler, float3(r27 / 4300.0f, (alt + cvFusWind2.z) / 4300.0f), 0.0f);
    const float centre = 0.45f + 0.55f * (bw.g - 0.5f);
    const float halfDepth = lerp(0.10f, 0.40f, cw);
    const float prof = smoothstep(0.0f, 1.0f, 1.0f - abs(h - centre) / halfDepth);
    if (prof <= 0.0f && cm <= 0.0f)
    {
        return 0.0f;
    }
    float det = 1.0f;
    if (detail)
    {
        const float2 dCam = xy - WW_FUS_CAM_XY_M;
        const float d2 = dot(dCam, dCam);
        if (d2 < 1e8f)
        {
            const float3 dq = float3(uv.x / 700.0f, uv.y / 260.0f, alt / 400.0f) * (500.0f / cvFusMain0.z);
            det = cvDetail.SampleLevel(_cvDetail_sampler, dq, 0.0f).r;
            const float fade = 1.0f - smoothstep(6000.0f, 10000.0f, sqrt(d2));
            det = lerp(1.0f, det, fade);
        }
    }
    const float ero = 0.55f * bw.r + 0.45f * det;
    float d = prof * saturate(VcRemap(ero, 1.0f - 0.85f * cw, 1.0f, 0.0f, 1.0f)) * lerp(0.75f, 1.15f, bw.b);
    if (cm > 0.0f)
    {
        const float base = lerp(0.6f, 0.33f, cm) + 0.08f * (bw.a - 0.5f);
        const float top = lerp(base + 0.15f, 0.98f, cm);
        const float pm = smoothstep(base, base + 0.08f, h) * (1.0f - smoothstep(top - 0.1f, top, h));
        nimbo = cm * pm * saturate(VcRemap(ero, 1.0f - 0.9f * cm, 1.0f, 0.0f, 1.0f)) * 1.4f;
        d = max(d, nimbo);
    }
    return d;
}

struct VcDensity
{
    float sigma; // summed extinction 1/m
    float sMain, sMid, sLow;
    VcMainInfo main;
    float nimbo;
    float alt;
};

VcDensity VcSampleKm(float3 pKm, bool detail, float carve)
{
    VcDensity o;
    const float alt = pKm.z * 1000.0f;
    o.alt = alt;
    const float2 xy = pKm.xy * 1000.0f;
    const float k = cvFusShape0.y;
    o.sMain = cvFusLayer[1].w * k * VcDensityMain(alt, xy, detail, carve, o.main);
    o.sMid = cvFusLayer[2].w * k * VcDensityMid(alt, xy, detail);
    o.sLow = cvFusLayer[0].w * k * VcDensityLow(alt, xy, detail, o.nimbo);
    o.sigma = o.sMain + o.sMid + o.sLow;
    return o;
}

float VcSigmaMacroExKm(float3 pKm, bool detail, float carve, float4 mainMacro, bool allowRepBreak)
{
    const float alt = pKm.z * 1000.0f;
    const float2 xy = pKm.xy * 1000.0f;
    const float k = cvFusShape0.y;
    VcMainInfo mainInfo;
    float nimbo;
    return k * (cvFusLayer[1].w * VcDensityMainCore(alt, xy, detail, carve, true, mainMacro, allowRepBreak, mainInfo) +
                cvFusLayer[2].w * VcDensityMid(alt, xy, detail) +
                cvFusLayer[0].w * VcDensityLow(alt, xy, detail, nimbo));
}

float VcSigmaMacroKm(float3 pKm, bool detail, float carve, float4 mainMacro)
{
    return VcSigmaMacroExKm(pKm, detail, carve, mainMacro, true);
}

// ---- intervals (VolumetricCloudsCommon.hlsli:631-785) ----

bool VcSphere(float h0, float mu, float a, out float t0, out float t1)
{
    const float r0 = kVcR + h0;
    const float b = r0 * mu;
    const float c = (h0 - a) * (2.0f * kVcR + h0 + a);
    const float disc = b * b - c;
    t0 = -1.0f;
    t1 = -1.0f;
    if (disc < 0.0f)
    {
        return false;
    }
    const float s = sqrt(disc);
    t0 = -b - s;
    t1 = -b + s;
    return true;
}

uint VcShellPieces(float h0, float mu, float base, float top, float end, out float2 a, out float2 b)
{
    a = 0.0f.xx;
    b = 0.0f.xx;
    float tt0, tt1, tb0, tb1;
    if (!VcSphere(h0, mu, top, tt0, tt1) || tt1 <= 0.0f)
    {
        return 0u;
    }
    const float s = max(tt0, 0.0f);
    const float e = min(tt1, end);
    uint n = 0u;
    if (VcSphere(h0, mu, base, tb0, tb1) && tb1 > 0.0f)
    {
        const float e0 = min(tb0, e);
        if (e0 > s)
        {
            a = float2(s, e0);
            n = 1u;
        }
        const float s1 = max(tb1, s);
        if (e > s1)
        {
            if (n == 0u) a = float2(s1, e);
            else b = float2(s1, e);
            n++;
        }
    }
    else if (e > s)
    {
        a = float2(s, e);
        n = 1u;
    }
    return n;
}

struct VcPieces
{
    float2 p[6];
    uint n;
};

VcPieces VcRayPieces(float h0, float mu, float end, float devReach)
{
    VcPieces o;
    o.n = 6u;
    [unroll] for (uint l = 0u; l < 3u; ++l)
    {
        float2 a = float2(1e30f, -1.0f), b = float2(1e30f, -1.0f);
        const float on = l == 0u ? cvFusLayerOn.x : (l == 1u ? cvFusLayerOn.y : cvFusLayerOn.z);
        if (on > 0.5f && cvFusLayer[l].w > 0.0f && cvFusLayer[l].z > 0.0f)
        {
            float2 pa, pb;
            const uint n = VcShellPieces(h0, mu, cvFusLayer[l].x, cvFusLayer[l].y + (l == 1u ? devReach : 0.0f), end, pa, pb);
            if (n > 0u) a = pa;
            if (n > 1u) b = pb;
        }
        o.p[2u * l] = a;
        o.p[2u * l + 1u] = b;
    }
    return o;
}

bool VcRayMeetsDevelopment(float h0, float3 dir, float end, float reach)
{
    if (reach <= 0.0f)
    {
        return false;
    }
    float2 a, b;
    const uint n = VcShellPieces(h0, dir.z, cvFusLayer[1].y, cvFusLayer[1].y + reach, end, a, b);
    const float massTile = kVcMapTile * cvFusMain1.w;
    const float spacing = 12.0f * massTile / 128.0f;
    uint reads = 0u;
    [loop] for (uint k = 0u; k < n; ++k)
    {
        float2 iv = k == 0u ? a : b;
        const uint m = uint(ceil((iv.y - iv.x) / spacing)) + 1u;
        reads += m;
        if (reads > 12u)
        {
            return true;
        }
        [loop] for (uint i = 0u; i < m; ++i)
        {
            const float x = m > 1u ? lerp(iv.x, iv.y, float(i) / float(m - 1u)) : iv.x;
            const float2 uv = frac((WW_FUS_CAM_XY_M + dir.xy * x + cvFusWind01.zw) / massTile);
            if (cvDev.Load(int3(int2(uv * 128.0f) & 127, 0)).g > 0.0f)
            {
                return true;
            }
        }
    }
    return false;
}

bool VcNextInterval(VcPieces ps, float t, out float2 iv, out uint merged)
{
    iv = 0.0f.xx;
    merged = 0u;
    int first = -1;
    float best = 1e30f;
    [unroll] for (uint i = 0u; i < 6u; ++i)
    {
        if (i < ps.n && ps.p[i].y > t && max(ps.p[i].x, t) < best)
        {
            best = max(ps.p[i].x, t);
            first = int(i);
        }
    }
    if (first < 0)
    {
        return false;
    }
    iv = float2(best, ps.p[first].y);
    merged = 1u;
    uint used = 1u << uint(first);
    [unroll] for (uint it = 0u; it < 3u; ++it)
    {
        [unroll] for (uint j = 0u; j < 6u; ++j)
        {
            const float pa = max(ps.p[j].x, t);
            if (j < ps.n && ((used >> j) & 1u) == 0u && ps.p[j].y > t && pa < iv.y && ps.p[j].y > iv.x)
            {
                iv = float2(min(iv.x, pa), max(iv.y, ps.p[j].y));
                used |= 1u << j;
                merged++;
            }
        }
    }
    return true;
}

float VcExpectedSigmaAt(float alt, float mainCover)
{
    const float k = cvFusShape0.y;
    float s = 0.0f;
    if (cvFusLayerOn.y > 0.5f && alt > cvFusLayer[1].x && alt < cvFusLayer[1].y)
    {
        const float c = mainCover;
        const float closure = smoothstep(0.70f, 1.0f, c);
        const float y = cvFusLayerType.y;
        const float cD = lerp(lerp(0.3f, 0.5f, c), 1.0f, y);
        const float h = (alt - cvFusLayer[1].x) / max(cvFusLayer[1].y - cvFusLayer[1].x, 1.0f) / cD;
        if (h < 1.0f)
        {
            const float lx = cvHeightLut.SampleLevel(_cvHeightLut_sampler, float2(saturate(h) * lerp(0.35f, 1.0f, y), y), 0.0f).x;
            const float f = max(c * (1.0f - lx), closure * 0.6f * (1.0f - lx));
            const float sIn = 0.6f * k * cvFusLayer[1].w * pow(cD, 0.6f);
            const float C = 1500.0f * 0.68f;
            s += f * (1.0f - exp(-sIn * C)) / C;
        }
    }
    if (cvFusLayerOn.z > 0.5f && alt > cvFusLayer[2].x && alt < cvFusLayer[2].y)
    {
        const float hn = (alt - cvFusLayer[2].x) / max(cvFusLayer[2].y - cvFusLayer[2].x, 1.0f);
        const float tri = saturate(1.0f - abs(hn - 0.49f) / 0.3f);
        const float C = max(cvFusMid2.x, 1.0f);
        const float genusCover = 1.0f + 0.5f * saturate(-cvFusLayerType.z) - 0.2f * saturate(cvFusLayerType.z);
        s += saturate(cvFusLayer[2].z * genusCover) * tri * (1.0f - exp(-0.5f * k * cvFusLayer[2].w * C)) / C;
    }
    if (cvFusLayerOn.x > 0.5f && alt > cvFusLayer[0].x && alt < cvFusLayer[0].y)
    {
        const float hn = (alt - cvFusLayer[0].x) / max(cvFusLayer[0].y - cvFusLayer[0].x, 1.0f);
        const float tri = saturate(1.0f - abs(hn - 0.5f) / 0.5f);
        const float C = 400.0f;
        s += (0.7f * cvFusLayer[0].z + 0.5f * cvFusLayerOn.w) * tri * (1.0f - exp(-0.6f * k * cvFusLayer[0].w * C)) / C;
    }
    return s;
}

float VcExpectedMainCover(float2 xy, float altMin, float altMax)
{
    if (cvFusLayerOn.y > 0.5f && altMax > cvFusLayer[1].x && altMin < cvFusLayer[1].y)
    {
        float regime, hum;
        return VcMainCover(xy, regime, hum);
    }
    return 0.0f;
}

#endif // WW_CLOUD_BUNGO1_DENSITY_HLSLI
