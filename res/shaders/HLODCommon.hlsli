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

#endif // F4FS_HLOD_COMMON_HLSLI
