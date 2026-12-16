// Authoritative shared HLOD math header (Fusion Shaders D3D11 SM5/FXC + NifSkope Vulkan SM6/DXC).
// Zero register or cbuffer bindings: include cleanly from any HLOD vertex or pixel shader.
// Exact GPU inverse of NifSkope src/features/far-lod/lodhfile.cpp (Wave 155, magic 0x48444F4C v1)
// and Fusion Shaders Wave 141B (_N.ba bent normals, legacy _RMAOS) + Wave 145 (dusk/night emissive).
#ifndef F4FS_HLOD_COMMON_HLSLI
#define F4FS_HLOD_COMMON_HLSLI

static const float kLodhTwoPi = 6.28318530717958647692f;

float3 LodhSafeNormalize(float3 a_v, float3 a_fallback)
{
    const float lenSq = dot(a_v, a_v);
    return (lenSq > 1.0e-12f) ? (a_v * rsqrt(lenSq)) : a_fallback;
}

// Exact IEC 61966-2-1 sRGB -> linear (matches FarDraw.hlsl FarSrgbToLinear).
float3 LodhSrgbToLinear(float3 a_srgb)
{
    const float3 c = saturate(a_srgb);
    return lerp(c / 12.92f, pow((c + 0.055f) / 1.055f, 2.4f), step(0.04045f, c));
}

// Bit-for-bit inverse of lodhPackNormalOct12 (lodhfile.cpp:85-125).
// a_packed24 = nrm[0] | (nrm[1] << 8) | (nrm[2] << 16).
float3 LodhUnpackNormalOct12(uint a_packed24)
{
    float ox = float(a_packed24 & 0xFFFu) * (2.0f / 4095.0f) - 1.0f;
    float oy = float((a_packed24 >> 12) & 0xFFFu) * (2.0f / 4095.0f) - 1.0f;
    const float oz = 1.0f - abs(ox) - abs(oy);
    if (oz < 0.0f)
    {
        const float tx = (1.0f - abs(oy)) * ((ox >= 0.0f) ? 1.0f : -1.0f);
        const float ty = (1.0f - abs(ox)) * ((oy >= 0.0f) ? 1.0f : -1.0f);
        ox = tx;
        oy = ty;
    }
    return LodhSafeNormalize(float3(ox, oy, oz), float3(0.0f, 0.0f, 1.0f));
}

// Bit-for-bit inverse of lodhPackTangentRoll (lodhfile.cpp:57-74, 156-177).
// a_packedTang: bits [0..6] = roll angle in [0, 2*pi), bit 7 = bitangent sign (1 = flipped).
void LodhUnpackTangentRoll(float3 a_n, uint a_packedTang, out float3 a_outT, out float3 a_outB)
{
    const float3 N = LodhSafeNormalize(a_n, float3(0.0f, 0.0f, 1.0f));
    const float3 up = (abs(N.z) < 0.999f) ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 refU = LodhSafeNormalize(cross(up, N), float3(1.0f, 0.0f, 0.0f));
    const float3 refV = LodhSafeNormalize(cross(N, refU), float3(0.0f, 1.0f, 0.0f));

    const float angle = float(a_packedTang & 0x7Fu) * (kLodhTwoPi / 128.0f);
    float sa, ca;
    sincos(angle, sa, ca);

    a_outT = LodhSafeNormalize(refU * ca + refV * sa, refU);
    const float handedness = ((a_packedTang & 0x80u) != 0u) ? -1.0f : 1.0f;
    a_outB = LodhSafeNormalize(cross(N, a_outT) * handedness, refV * handedness);
}

// Decode unified HLOD BC7 _n.dds: .rg = tangent-space surface normal, .ba = tangent-space bent normal.
// Transforms both into the frame of (a_t, a_b, a_n) (world or view space).
void LodhDecodeNormalAndBent(
    float4 a_nrmTex,
    float3 a_t,
    float3 a_b,
    float3 a_n,
    bool a_isFrontFace,
    out float3 a_outSurfN,
    out float3 a_outBentN)
{
    const float faceSign = a_isFrontFace ? 1.0f : -1.0f;

    const float2 surfXY = a_nrmTex.rg * 2.0f - 1.0f;
    const float surfZ = sqrt(saturate(1.0f - dot(surfXY, surfXY))) * faceSign;
    a_outSurfN = LodhSafeNormalize(a_t * surfXY.x + a_b * surfXY.y + a_n * surfZ, a_n * faceSign);

    const float2 bentXY = a_nrmTex.ba * 2.0f - 1.0f;
    const float bentZ = sqrt(saturate(1.0f - dot(bentXY, bentXY))) * faceSign;
    a_outBentN = LodhSafeNormalize(a_t * bentXY.x + a_b * bentXY.y + a_n * bentZ, a_outSurfN);
}

// Wave 141B (deferred_prepass.hlsl:2557-2571): directional horizon/sky AO factor from bent normal.
float LodhBentNormalAoFactor(float3 a_bentN, float3 a_surfN, float3 a_upDir)
{
    const float align = saturate(dot(a_bentN, a_surfN));
    const float sky = saturate(dot(a_bentN, a_upDir) * 0.5f + 0.5f);
    return lerp(0.65f, 1.0f, align * lerp(0.75f, 1.0f, sky));
}

// Specular AA roughness widening (matches FarDraw.hlsl:923-929 FarSpecAaRoughness).
float LodhSpecAaRoughness(float a_roughness, float3 a_viewNormal)
{
    const float3 nDx = ddx(a_viewNormal);
    const float3 nDy = ddy(a_viewNormal);
    const float nVar = min(dot(nDx, nDx) + dot(nDy, nDy), 0.25f);
    return sqrt(saturate(a_roughness * a_roughness + nVar * 0.35f));
}

struct LodhMaterial
{
    float roughness;      // unified PBRM perceptual roughness [0..1]
    float metallic;       // unified PBRM metallic [0..1]
    float ao;             // combined RMAOS.b * vertexAo * bentAoFactor [0..1]
    float specWeight;     // unified PBRM specular weight / F0 scalar [0..1]
    float legacyGloss;    // Wave 141B legacy G-buffer gloss = 1 - roughness
    float legacySpec;     // Wave 141B legacy G-buffer specular mask
    float3 legacyAlbedo;  // Wave 141B legacy AO-modulated linear albedo
};

// Wave 141B (deferred_prepass.hlsl:2303-2314): decode unified _rmaos.dds (R=roughness, G=metallic, B=AO, A=specWeight)
// into both unified PBRM fields and legacy FO4 G-buffer (gloss, specMask, AO-modulated albedo).
LodhMaterial LodhDecodeRmaos(float4 a_rmaos, float a_vertexAo, float a_bentAoFactor, float3 a_linearAlbedo)
{
    LodhMaterial m;
    m.roughness = saturate(a_rmaos.x);
    m.metallic = saturate(a_rmaos.y);
    m.ao = saturate(saturate(a_rmaos.z) * saturate(a_vertexAo) * saturate(a_bentAoFactor));
    m.specWeight = saturate(a_rmaos.w);

    m.legacyGloss = saturate(1.0f - m.roughness);
    const float maxAlb = max(a_linearAlbedo.x, max(a_linearAlbedo.y, a_linearAlbedo.z));
    m.legacySpec = saturate(lerp(0.04f * m.specWeight, maxAlb, m.metallic));
    m.legacyAlbedo = a_linearAlbedo * lerp(0.55f, 1.0f, m.ao);
    return m;
}

// Wave 145 (deferred_prepass.hlsl:2767-2779): dusk/night emissive boost (1.35x at night -> 0.45x at midday).
float LodhEmissiveDuskCurve(float a_adaptedLum, bool a_exposureValid)
{
    if (!a_exposureValid)
    {
        return 1.0f;
    }
    const float day = smoothstep(-7.5f, -2.5f, log2(max(a_adaptedLum, 1.0e-5f)));
    return lerp(1.35f, 0.45f, day);
}

// Wave 158B (#11): Perceptual HDR emissive decode (exact inverse of baker sqrt(clamp(linearEmis / 4.0, 0, 1))).
float3 LodhDecodeEmissive(float3 a_encEmis)
{
    const float3 e = saturate(a_encEmis);
    return e * e * 4.0f;
}

// Wave 158 (#19): Procedural world-space macro-class micro-detail (zero extra texture binds).
// a_macroClass: 0 = masonry/arch, 1 = wood, 2 = metal, 3 = rock (packed in LodhVertex::pad[0] bits [0..1]).
// a_fade: distance weight in [0..1] (1 near LOD4/8, 0 past ~48k units so distant LOD16/32 never shimmers).
float LodhHash31(float3 a_p)
{
    float3 p3 = frac(a_p * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

float LodhValueNoise3(float3 a_p)
{
    const float3 i = floor(a_p);
    const float3 f = frac(a_p);
    const float3 u = f * f * (3.0f - 2.0f * f);
    const float n000 = LodhHash31(i + float3(0.0f, 0.0f, 0.0f));
    const float n100 = LodhHash31(i + float3(1.0f, 0.0f, 0.0f));
    const float n010 = LodhHash31(i + float3(0.0f, 1.0f, 0.0f));
    const float n110 = LodhHash31(i + float3(1.0f, 1.0f, 0.0f));
    const float n001 = LodhHash31(i + float3(0.0f, 0.0f, 1.0f));
    const float n101 = LodhHash31(i + float3(1.0f, 0.0f, 1.0f));
    const float n011 = LodhHash31(i + float3(0.0f, 1.0f, 1.0f));
    const float n111 = LodhHash31(i + float3(1.0f, 1.0f, 1.0f));
    return lerp(
        lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y),
        lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y),
        u.z);
}

void LodhApplyMacroDetail(
    float3 a_worldPos,
    uint a_macroClass,
    float a_fade,
    inout float3 a_worldSurfN,
    inout float a_roughness)
{
    if (a_fade <= 1.0e-3f)
    {
        return;
    }
    // World-space frequency and amplitude tuned per FO4 architectural/terrain surface class.
    float freq = 0.035f;      // masonry/arch (~28u)
    float roughAmp = 0.045f;
    float nrmAmp = 0.040f;
    float3 aniso = float3(1.0f, 1.0f, 1.25f);
    if (a_macroClass == 1u)
    {
        // Wood planks / siding: horizontal grain bias
        freq = 0.045f;
        roughAmp = 0.040f;
        nrmAmp = 0.035f;
        aniso = float3(0.65f, 0.65f, 2.2f);
    }
    else if (a_macroClass == 2u)
    {
        // Painted / weathered metal: subtle panel roughness break-up, minimal normal noise
        freq = 0.025f;
        roughAmp = 0.055f;
        nrmAmp = 0.018f;
        aniso = float3(1.0f, 1.0f, 1.0f);
    }
    else if (a_macroClass == 3u)
    {
        // Rock / cliff strata: stronger macro-normal grain
        freq = 0.022f;
        roughAmp = 0.050f;
        nrmAmp = 0.065f;
        aniso = float3(0.9f, 0.9f, 1.6f);
    }

    const float3 p = a_worldPos * (freq * aniso);
    const float n0 = LodhValueNoise3(p);
    const float nx = LodhValueNoise3(p + float3(0.35f, 0.0f, 0.0f)) - n0;
    const float ny = LodhValueNoise3(p + float3(0.0f, 0.35f, 0.0f)) - n0;
    const float nz = LodhValueNoise3(p + float3(0.0f, 0.0f, 0.35f)) - n0;

    a_roughness = saturate(a_roughness + (n0 * 2.0f - 1.0f) * roughAmp * a_fade);
    a_worldSurfN = LodhSafeNormalize(a_worldSurfN + float3(nx, ny, nz) * (nrmAmp * a_fade), a_worldSurfN);
}

#endif // F4FS_HLOD_COMMON_HLSLI
