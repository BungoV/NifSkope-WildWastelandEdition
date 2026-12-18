// Wave 163C: Progressive Vulkan 1.2 VK_KHR_ray_query Physically Based Path Tracer
// Compiled with: dxc.exe -spirv -fspv-target-env=vulkan1.2 -T cs_6_5 -E main pathtrace_cs.hlsl

struct PtVertex
{
	float4 posU;   // xyz = world position, w = uv.x
	float4 nrmV;   // xyz = world normal,   w = uv.y
	float4 color;  // rgba vertex color / AO
	float4 tanH;   // xyz = world bitangent (btnMatrix[0], +U), w = handedness (+1/-1) or 0
};

struct PtMaterial
{
	float4 baseOpacity;    // rgb = baseColor, a = opacity
	float4 emisRough;      // rgb = emissive,  a = roughness
	float4 pbrParams;      // x = metallic, y = specWeight, z = ior, w = flags
	float4 specTintNorm;   // rgb = specTint,  w = normalStrength
	float4 uvXform;        // xy = uvScale,    zw = uvOffset
	float4 extraParams;    // x = aoConst,     y = alphaThreshold, z = asfloat(v7Swizzle), w = specularIorMax
	uint4  v7Routing0;     // Wave 279: x=flags, y=base/op/norm/height, z=rough/metal/ao/specW, w=emisCol/emisMask/sssCol/sssW
	uint4  v7Routing1;     // Wave 279: x=specCol/specIor/sssThick/sssAniso, y=tint0..3, z=0, w=0
	float4 coatParams;     // x = coatWeight,  y = coatRoughness, z = coatIor, w = coatDarkening
	float4 coatColorBaseW; // rgb = coatColor, w = baseWeight
	float4 fuzzParams;     // rgb = fuzzColor, w = fuzzWeight
};

[[vk::binding( 9, 0 )]]
cbuffer PtParams : register( b0, space0 )
{
	float4 camPosExp;     // xyz = camera world pos, w = exposure
	float4 camForwardFov; // xyz = camera forward,   w = unused
	float4 camRight;      // xyz = camera right * tan(fovY/2) * aspect, w = unused
	float4 camUp;         // xyz = camera up    * tan(fovY/2),          w = unused
	float4 sunDirInt;     // xyz = normalized dir toward sun, w = sunIntensity
	float4 sunColRad;     // rgb = sunColor,                  w = sunCosAngularRadius
	float4 skyZenExp;     // rgb = skyZenith,                 w = envExposure
	float4 skyHorYaw;     // rgb = skyHorizon,                w = envYawRadians
	float4 groundFlags;   // rgb = groundColor,               w = asfloat(envFlags)
	uint4  frameCfg;      // x = width, y = height, z = frameIndex, w = bounces | (spp << 8) | (tonemapMode << 16)
};

[[vk::binding( 0, 0 )]] RaytracingAccelerationStructure gTlas;
[[vk::binding( 1, 0 )]] StructuredBuffer<PtVertex>      gVerts;
[[vk::binding( 2, 0 )]] StructuredBuffer<uint>          gIndices;
[[vk::binding( 3, 0 )]] StructuredBuffer<uint>          gTriMat;
[[vk::binding( 4, 0 )]] StructuredBuffer<PtMaterial>    gMats;
[[vk::binding( 5, 0 )]] [[vk::image_format( "rgba32f" )]] RWTexture2D<float4> gAccum;
[[vk::binding( 6, 0 )]] RWTexture2D<float4>             gOutput;
[[vk::binding( 7, 0 )]] Texture2D<float4>               gEnvEquirect;
[[vk::binding( 8, 0 )]] SamplerState                    gEnvSampler;
// binding(9, 0) is cbuffer PtParams (mapped via -fvk-b-shift 9 0 or explicit [[vk::binding(9,0)]])
[[vk::binding( 10, 0 )]] Texture2D<float4>              gBaseTex[64];
[[vk::binding( 11, 0 )]] Texture2D<float4>              gRmaosTex[64];
[[vk::binding( 12, 0 )]] SamplerState                   gMatSampler;
[[vk::binding( 13, 0 )]] Texture2D<float4>              gNormalTex[64];
[[vk::binding( 14, 0 )]] Texture2D<float4>              gEmissiveTex[64];
[[vk::binding( 15, 0 )]] Texture2D<float4>              gTex4[64];
[[vk::binding( 16, 0 )]] Texture2D<float4>              gTex5[64];

static const float kPi     = 3.14159265359f;
static const float kTwoPi  = 6.28318530718f;
static const float kInvPi  = 0.31830988618f;

uint pcgHash( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word  = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}

float rand01( inout uint rng )
{
	rng = pcgHash( rng );
	return float( rng & 0x00FFFFFFu ) * ( 1.0f / 16777216.0f );
}

float halton( uint index, uint base )
{
	float f = 1.0f;
	float r = 0.0f;
	uint i = index;
	[unroll( 12 )]
	for ( uint k = 0u; k < 12u && i > 0u; k++ ) {
		f /= float( base );
		r += f * float( i % base );
		i /= base;
	}
	return r;
}

void buildOrthonormalBasis( float3 n, out float3 t, out float3 b )
{
	float s = ( n.z >= 0.0f ) ? 1.0f : -1.0f;
	float a = -1.0f / ( s + n.z );
	float c = n.x * n.y * a;
	t = float3( 1.0f + s * n.x * n.x * a, s * c, -s * n.x );
	b = float3( c, s + n.y * n.y * a, -n.y );
}

float3 fresnelSchlick( float cosTheta, float3 f0 )
{
	float m = saturate( 1.0f - cosTheta );
	float m2 = m * m;
	return f0 + ( 1.0f - f0 ) * ( m2 * m2 * m );
}

float ggxD( float NdotH, float a2 )
{
	float d = NdotH * NdotH * ( a2 - 1.0f ) + 1.0f;
	return a2 / max( kPi * d * d, 1e-7f );
}

float ggxG1( float NdotX, float a2 )
{
	float nx = max( NdotX, 1e-5f );
	return ( 2.0f * nx ) / ( nx + sqrt( a2 + ( 1.0f - a2 ) * nx * nx ) );
}

// Heitz (2018) exact GGX VNDF importance sampling in local Z-up tangent space
float3 sampleGgxVndf( float3 Ve, float alpha, float u1, float u2 )
{
	float3 Vh = normalize( float3( alpha * Ve.x, alpha * Ve.y, Ve.z ) );
	float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
	float3 T1 = ( lensq > 1e-7f ) ? ( float3( -Vh.y, Vh.x, 0.0f ) * rsqrt( lensq ) ) : float3( 1.0f, 0.0f, 0.0f );
	float3 T2 = cross( Vh, T1 );

	float r = sqrt( saturate( u1 ) );
	float phi = kTwoPi * u2;
	float t1 = r * cos( phi );
	float t2 = r * sin( phi );
	float s = 0.5f * ( 1.0f + Vh.z );
	t2 = ( 1.0f - s ) * sqrt( max( 0.0f, 1.0f - t1 * t1 ) ) + s * t2;

	float3 Nh = t1 * T1 + t2 * T2 + sqrt( max( 0.0f, 1.0f - t1 * t1 - t2 * t2 ) ) * Vh;
	return normalize( float3( alpha * Nh.x, alpha * Nh.y, max( 0.0f, Nh.z ) ) );
}

float3 sampleCosineHemisphere( float u1, float u2 )
{
	float r = sqrt( saturate( u1 ) );
	float phi = kTwoPi * u2;
	return float3( r * cos( phi ), r * sin( phi ), sqrt( max( 0.0f, 1.0f - u1 ) ) );
}

float3 sampleCone( float3 axis, float cosThetaMax, float u1, float u2 )
{
	float cosTheta = lerp( cosThetaMax, 1.0f, u1 );
	float sinTheta = sqrt( max( 0.0f, 1.0f - cosTheta * cosTheta ) );
	float phi = kTwoPi * u2;
	float3 t, b;
	buildOrthonormalBasis( axis, t, b );
	return normalize( t * ( cos( phi ) * sinTheta ) + b * ( sin( phi ) * sinTheta ) + axis * cosTheta );
}

float3 evalEnvironment( float3 dir, bool includeSunDisk )
{
	uint envFlags = asuint( groundFlags.w );
	float envExp = max( skyZenExp.w, 0.0f );

	// Optional equirectangular HDRI (Z-up)
	if ( ( envFlags & 1u ) != 0u ) {
		float u = frac( atan2( dir.y, dir.x ) * ( 1.0f / kTwoPi ) + 0.5f + skyHorYaw.w * ( 1.0f / kTwoPi ) );
		float v = acos( clamp( dir.z, -1.0f, 1.0f ) ) * kInvPi;
		return gEnvEquirect.SampleLevel( gEnvSampler, float2( u, v ), 0.0f ).rgb * envExp;
	}

	// Analytic physical sky (Z-up Rayleigh + Mie + ground bounce + solar disk)
	float3 sunDir = normalize( sunDirInt.xyz );
	float sunInt  = max( sunDirInt.w, 0.0f );
	float3 sunCol = sunColRad.rgb;
	float sunCosR = sunColRad.w;

	float elev = dir.z;
	float3 sky = float3( 0.0f, 0.0f, 0.0f );
	if ( elev >= 0.0f ) {
		float t = pow( saturate( elev ), 0.45f );
		sky = lerp( skyHorYaw.rgb, skyZenExp.rgb, t );
		// Mie forward scattering halo around sun
		float mu = max( dot( dir, sunDir ), 0.0f );
		float mie = pow( mu, 12.0f ) * 0.35f + pow( mu, 96.0f ) * 0.85f;
		sky += sunCol * ( mie * saturate( sunDir.z * 3.0f + 0.25f ) * 0.35f );
		if ( includeSunDisk && sunInt > 0.0f && mu >= sunCosR ) {
			float solidAngle = max( kTwoPi * ( 1.0f - sunCosR ), 1e-6f );
			sky += sunCol * ( sunInt / solidAngle );
		}
	} else {
		float g = pow( saturate( -elev ), 0.55f );
		sky = lerp( skyHorYaw.rgb * 0.55f, groundFlags.rgb, g );
	}
	return sky * envExp;
}

float3 evalBrdf( float3 N, float3 V, float3 L, float3 diffAlbedo, float3 f0, float alpha, out float pdfSpec, out float pdfDiff )
{
	float NdotV = max( dot( N, V ), 1e-5f );
	float NdotL = max( dot( N, L ), 0.0f );
	if ( NdotL <= 1e-5f ) {
		pdfSpec = 0.0f;
		pdfDiff = 0.0f;
		return float3( 0.0f, 0.0f, 0.0f );
	}
	float3 H = normalize( V + L );
	float NdotH = max( dot( N, H ), 1e-5f );
	float VdotH = max( dot( V, H ), 1e-5f );
	float a2 = alpha * alpha;

	float D = ggxD( NdotH, a2 );
	float Gv = ggxG1( NdotV, a2 );
	float Gl = ggxG1( NdotL, a2 );
	float3 F = fresnelSchlick( VdotH, f0 );

	float3 spec = ( D * Gv * Gl ) * F / max( 4.0f * NdotV * NdotL, 1e-6f );
	float3 diff = diffAlbedo * ( 1.0f - F ) * kInvPi;

	pdfSpec = ( D * Gv ) / max( 4.0f * NdotV, 1e-6f );
	pdfDiff = NdotL * kInvPi;
	return diff + spec;
}

float pickChannel( float4 v, uint ch )
{
	return ( ch == 0u ) ? v.r : ( ( ch == 1u ) ? v.g : ( ( ch == 2u ) ? v.b : v.a ) );
}

// Wave 279: Canonical PBRM v7 6-slot arbitrary routing helpers (slots 0..5 -> base/normal/rmaos/emissive/tex4/tex5)
float4 v7SamplePt( uint texSlot, uint v7Slot, float2 uv )
{
	if ( v7Slot == 0u ) return gBaseTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f );
	if ( v7Slot == 1u ) return gNormalTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f );
	if ( v7Slot == 2u ) return gRmaosTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f );
	if ( v7Slot == 3u ) return gEmissiveTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f );
	if ( v7Slot == 4u ) return gTex4[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f );
	return gTex5[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f );
}

float v7ReadScalarPt( uint texSlot, uint routeByte, float2 uv, float fallback )
{
	if ( routeByte == 0xFFu ) return fallback;
	return pickChannel( v7SamplePt( texSlot, routeByte & 15u, uv ), ( routeByte >> 4u ) & 3u );
}

float3 v7ReadColorPt( uint texSlot, uint routeByte, float2 uv, float3 fallback, bool decodeSrgb, bool graySrgb )
{
	if ( routeByte == 0xFFu ) return fallback;
	float4 t = v7SamplePt( texSlot, routeByte & 15u, uv );
	uint mode = ( routeByte >> 4u ) & 15u;
	float3 c = ( mode == 0u ) ? t.rgb : ( ( mode == 1u ) ? t.rrr : ( ( mode == 2u ) ? t.ggg : ( ( mode == 3u ) ? t.bbb : t.aaa ) ) );
	bool doSrgb = ( mode == 0u ) ? decodeSrgb : graySrgb;
	return doSrgb ? pow( max( c, 0.0f ), 2.2f ) : c;
}

bool passAlphaCandidate( uint triIdx, float2 bc )
{
	uint matIdx = gTriMat[triIdx];
	PtMaterial mat = gMats[matIdx];
	uint matFlags = uint( max( mat.pbrParams.w, 0.0f ) + 0.5f );
	if ( ( matFlags & 4096u ) == 0u )
		return true;
	uint i0 = gIndices[triIdx * 3u + 0u];
	uint i1 = gIndices[triIdx * 3u + 1u];
	uint i2 = gIndices[triIdx * 3u + 2u];
	PtVertex v0 = gVerts[i0];
	PtVertex v1 = gVerts[i1];
	PtVertex v2 = gVerts[i2];
	float w0 = 1.0f - bc.x - bc.y;
	float2 uv = float2( v0.posU.w, v0.nrmV.w ) * w0
		+ float2( v1.posU.w, v1.nrmV.w ) * bc.x
		+ float2( v2.posU.w, v2.nrmV.w ) * bc.y;
	uv = uv * mat.uvXform.xy + mat.uvXform.zw;
	uint texSlot = min( matIdx, 63u );
	float a = 1.0f;
	if ( ( mat.v7Routing0.x & 1u ) != 0u ) {
		uint rOp = ( mat.v7Routing0.y >> 8u ) & 0xFFu;
		a = v7ReadScalarPt( texSlot, rOp, uv, 1.0f ) * mat.baseOpacity.a;
	} else {
		a = gBaseTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, uv, 0.0f ).a * mat.baseOpacity.a;
	}
	return a >= mat.extraParams.y;
}

bool traceShadow( float3 origin, float3 dir, float tMax )
{
	RayDesc rd;
	rd.Origin    = origin;
	rd.TMin      = 0.01f;
	rd.Direction = dir;
	rd.TMax      = tMax;

	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
	q.TraceRayInline( gTlas, RAY_FLAG_NONE, 0xFF, rd );
	while ( q.Proceed() ) {
		if ( q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE ) {
			uint cTri = q.CandidateInstanceID() + q.CandidatePrimitiveIndex();
			if ( passAlphaCandidate( cTri, q.CandidateTriangleBarycentrics() ) )
				q.CommitNonOpaqueTriangleHit();
		}
	}
	return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

float3 agxTonemap( float3 x )
{
	// Compact AgX default contrast approximation (Troy Sobotka / Filament / Blender AgX)
	const float3x3 agxMat = float3x3(
		0.842479062253094f, 0.0784335999999992f, 0.0792237451477643f,
		0.0423282422610123f, 0.878468636469772f, 0.0791661274605434f,
		0.0423756549057051f, 0.0784336f,         0.879142973793104f
	);
	const float3x3 agxInv = float3x3(
		 1.19687900512017f,  -0.0980208811401368f, -0.0990297440797205f,
		-0.0528968517574562f, 1.15190312990417f,   -0.0989611768448433f,
		-0.0529716355144438f,-0.0980434501171241f,  1.15107367264116f
	);
	float3 v = mul( agxMat, max( x, 0.0f ) );
	const float minEv = -12.47393f;
	const float maxEv =   4.026069f;
	v = clamp( log2( max( v, 1e-10f ) ), minEv, maxEv );
	v = ( v - minEv ) / ( maxEv - minEv );
	float3 v2 = v * v;
	float3 v4 = v2 * v2;
	v = 15.5f * v4 * v2 - 40.14f * v4 * v + 31.96f * v4 - 6.868f * v2 * v + 0.4298f * v2 + 0.1191f * v - 0.00232f;
	v = mul( agxInv, v );
	return saturate( v );
}

#include "post/ToneCommon.hlsli"

float3 linearToSrgb( float3 c )
{
	c = clamp( c, 0.0f, 1.0f );
	float3 lo = c * 12.92f;
	float3 hi = 1.055f * pow( max( c, 1e-7f ), 1.0f / 2.4f ) - 0.055f;
	return lerp( lo, hi, step( 0.0031308f, c ) );
}

[numthreads( 8, 8, 1 )]
void main( uint3 dtid : SV_DispatchThreadID )
{
	uint width  = frameCfg.x;
	uint height = frameCfg.y;
	if ( dtid.x >= width || dtid.y >= height )
		return;

	uint frameIdx    = frameCfg.z;
	uint maxBounces  = clamp( frameCfg.w & 0xFFu, 1u, 8u );
	uint spp         = clamp( ( frameCfg.w >> 8u ) & 0xFFu, 1u, 4u );
	uint tonemapMode = ( frameCfg.w >> 16u ) & 0xFFu;

	uint rng = pcgHash( dtid.x * 1973u + dtid.y * 9277u + frameIdx * 26699u + 911u );
	float cpX = rand01( rng );
	float cpY = rand01( rng );

	float3 sunDir  = normalize( sunDirInt.xyz );
	float  sunInt  = max( sunDirInt.w, 0.0f );
	float3 sunCol  = sunColRad.rgb;
	float  sunCosR = sunColRad.w;
	float  sunSolidAngle = max( kTwoPi * ( 1.0f - sunCosR ), 1e-6f );
	float  sunPdf  = 1.0f / sunSolidAngle;
	bool   useHdri = ( ( asuint( groundFlags.w ) & 1u ) != 0u );

	float3 sampleSum = float3( 0.0f, 0.0f, 0.0f );

	for ( uint s = 0u; s < spp; s++ ) {
		uint sampleIdx = frameIdx * spp + s + 1u;
		float jx = frac( halton( sampleIdx, 2u ) + cpX );
		float jy = frac( halton( sampleIdx, 3u ) + cpY );

		float2 uv  = ( float2( dtid.xy ) + float2( jx, jy ) ) / float2( width, height );
		float2 ndc = float2( uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f );

		float3 rayO = camPosExp.xyz;
		float3 rayD = normalize( camForwardFov.xyz + ndc.x * camRight.xyz + ndc.y * camUp.xyz );

		float3 throughput = float3( 1.0f, 1.0f, 1.0f );
		float3 radiance   = float3( 0.0f, 0.0f, 0.0f );
		float  prevBsdfPdf = 0.0f;

		for ( uint bounce = 0u; bounce <= maxBounces; bounce++ ) {
			RayDesc rd;
			rd.Origin    = rayO;
			rd.TMin      = ( bounce == 0u ) ? 1e-3f : 0.01f;
			rd.Direction = rayD;
			rd.TMax      = 1e7f;

			RayQuery<RAY_FLAG_NONE> q;
			q.TraceRayInline( gTlas, RAY_FLAG_NONE, 0xFF, rd );
			while ( q.Proceed() ) {
				if ( q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE ) {
					uint cTri = q.CandidateInstanceID() + q.CandidatePrimitiveIndex();
					if ( passAlphaCandidate( cTri, q.CandidateTriangleBarycentrics() ) )
						q.CommitNonOpaqueTriangleHit();
				}
			}

			if ( q.CommittedStatus() != COMMITTED_TRIANGLE_HIT ) {
				bool hitSunDisk = ( !useHdri && sunInt > 0.0f && dot( rayD, sunDir ) >= sunCosR );
				if ( bounce == 0u ) {
					radiance += throughput * evalEnvironment( rayD, true );
				} else if ( hitSunDisk ) {
					// MIS balance heuristic between BSDF sampling and Sun NEE
					float misW = ( prevBsdfPdf > 1e-6f ) ? ( prevBsdfPdf / ( prevBsdfPdf + sunPdf ) ) : 1.0f;
					float3 skyOnly = evalEnvironment( rayD, false );
					float3 sunOnly = sunCol * ( sunInt / sunSolidAngle ) * max( skyZenExp.w, 0.0f );
					radiance += throughput * ( skyOnly + sunOnly * misW );
				} else {
					radiance += throughput * evalEnvironment( rayD, false );
				}
				break;
			}

			uint triIdx = q.CommittedInstanceID() + q.CommittedPrimitiveIndex();
			uint i0 = gIndices[triIdx * 3u + 0u];
			uint i1 = gIndices[triIdx * 3u + 1u];
			uint i2 = gIndices[triIdx * 3u + 2u];
			PtVertex v0 = gVerts[i0];
			PtVertex v1 = gVerts[i1];
			PtVertex v2 = gVerts[i2];

			float2 bc = q.CommittedTriangleBarycentrics();
			float  w0 = max( 0.0f, 1.0f - bc.x - bc.y );
			float3 hitPos = v0.posU.xyz * w0 + v1.posU.xyz * bc.x + v2.posU.xyz * bc.y;
			float3 geomN  = normalize( cross( v1.posU.xyz - v0.posU.xyz, v2.posU.xyz - v0.posU.xyz ) );
			if ( dot( geomN, rayD ) > 0.0f )
				geomN = -geomN;

			float3 shadeN = v0.nrmV.xyz * w0 + v1.nrmV.xyz * bc.x + v2.nrmV.xyz * bc.y;
			float  nLen   = length( shadeN );
			shadeN = ( nLen > 1e-5f ) ? ( shadeN / nLen ) : geomN;
			if ( dot( shadeN, geomN ) < 0.0f )
				shadeN = -shadeN;
			if ( dot( shadeN, -rayD ) < 0.02f )
				shadeN = normalize( lerp( shadeN, geomN, 0.5f ) );

			float4 vCol = v0.color * w0 + v1.color * bc.x + v2.color * bc.y;
			float2 hitUvRaw = float2( v0.posU.w, v0.nrmV.w ) * w0
				+ float2( v1.posU.w, v1.nrmV.w ) * bc.x
				+ float2( v2.posU.w, v2.nrmV.w ) * bc.y;
			uint matIdx = gTriMat[triIdx];
			PtMaterial mat = gMats[matIdx];
			uint matFlags = uint( max( mat.pbrParams.w, 0.0f ) + 0.5f );
			uint texSlot = min( matIdx, 63u );
			float2 hitUv = hitUvRaw * mat.uvXform.xy + mat.uvXform.zw;

			const bool v7Routed = ( mat.v7Routing0.x & 1u ) != 0u;
			float3 baseTexCol = float3( 1.0f, 1.0f, 1.0f );
			float4 nm = float4( 0.5f, 0.5f, 1.0f, 0.0f );
			bool hasNormMap = false;
			float  rough  = clamp( mat.emisRough.a, 0.045f, 1.0f );
			float  metal  = saturate( mat.pbrParams.x );
			float  specW  = max( mat.pbrParams.y, 0.0f );
			float  aoVal  = saturate( mat.extraParams.x );
			float  ior    = max( mat.pbrParams.z, 1.0f );
			float3 specTint = max( mat.specTintNorm.rgb, 0.0f );
			float3 emis   = max( mat.emisRough.rgb, 0.0f );

			if ( v7Routed ) {
				uint rBase = ( mat.v7Routing0.y >> 0u ) & 0xFFu;
				uint rNorm = ( mat.v7Routing0.y >> 16u ) & 0xFFu;
				if ( rBase != 0xFFu )
					baseTexCol = v7ReadColorPt( texSlot, rBase, hitUv, float3( 1.0f, 1.0f, 1.0f ), true, ( mat.v7Routing0.x & 2u ) != 0u );
				if ( rNorm != 0xFFu ) {
					nm = v7SamplePt( texSlot, rNorm & 15u, hitUv );
					hasNormMap = true;
				}
				rough = clamp( v7ReadScalarPt( texSlot, ( mat.v7Routing0.z >> 0u ) & 0xFFu,  hitUv, rough ), 0.045f, 1.0f );
				metal = saturate( v7ReadScalarPt( texSlot, ( mat.v7Routing0.z >> 8u ) & 0xFFu,  hitUv, metal ) );
				aoVal = saturate( v7ReadScalarPt( texSlot, ( mat.v7Routing0.z >> 16u ) & 0xFFu, hitUv, aoVal ) );
				specW = max( v7ReadScalarPt( texSlot, ( mat.v7Routing0.z >> 24u ) & 0xFFu, hitUv, specW ), 0.0f );
				uint rSpecCol = ( mat.v7Routing1.x >> 0u ) & 0xFFu;
				uint rSpecIor = ( mat.v7Routing1.x >> 8u ) & 0xFFu;
				if ( rSpecCol != 0xFFu )
					specTint = v7ReadColorPt( texSlot, rSpecCol, hitUv, specTint, true, false );
				if ( rSpecIor != 0xFFu )
					ior = max( v7ReadScalarPt( texSlot, rSpecIor, hitUv, ior / max( mat.extraParams.w, 1.0f ) ) * max( mat.extraParams.w, 1.0f ), 1.0f );
				uint rEmCol  = ( mat.v7Routing0.w >> 0u ) & 0xFFu;
				uint rEmMask = ( mat.v7Routing0.w >> 8u ) & 0xFFu;
				if ( rEmCol != 0xFFu )
					emis *= v7ReadColorPt( texSlot, rEmCol, hitUv, float3( 1.0f, 1.0f, 1.0f ), true, false );
				if ( rEmMask != 0xFFu )
					emis *= saturate( v7ReadScalarPt( texSlot, rEmMask, hitUv, 1.0f ) );
			} else {
				if ( ( matFlags & 2u ) != 0u ) {
					float4 bt = gBaseTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, hitUv, 0.0f );
					baseTexCol = pow( max( bt.rgb, 0.0f ), 2.2f );
				}
				if ( ( matFlags & 32u ) != 0u ) {
					nm = gNormalTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, hitUv, 0.0f );
					hasNormMap = true;
				}
				if ( ( matFlags & 4u ) != 0u ) {
					float4 rm = gRmaosTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, hitUv, 0.0f );
					if ( ( matFlags & 256u ) != 0u ) rough = clamp( rm.r, 0.045f, 1.0f );
					if ( ( matFlags & 512u ) != 0u ) metal = saturate( rm.g );
					if ( ( matFlags & 1024u ) != 0u ) aoVal = saturate( rm.b );
					if ( ( matFlags & 128u ) != 0u ) specW = saturate( rm.a );
				} else if ( ( matFlags & 16u ) != 0u ) {
					// Fallout 4 legacy _s.dds (fo4_default.frag:829): R = specular mask, G = smoothness/gloss
					float4 sp = gRmaosTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, hitUv, 0.0f );
					float baseSmooth = saturate( 1.0f - mat.emisRough.a );
					float smoothness = saturate( sp.g ) * max( baseSmooth, 0.01f );
					rough = clamp( 1.0f - smoothness, 0.045f, 1.0f );
					specW = saturate( sp.r ) * max( mat.pbrParams.y, 0.0f );
				}
				if ( ( matFlags & ( 64u | 2048u ) ) != 0u ) {
					float4 em = gEmissiveTex[NonUniformResourceIndex( texSlot )].SampleLevel( gMatSampler, hitUv, 0.0f );
					if ( ( matFlags & 64u ) != 0u ) emis *= pow( max( em.rgb, 0.0f ), 2.2f );
					if ( ( matFlags & 2048u ) != 0u ) emis *= saturate( em.a );
				}
			}

			float3 albedo = saturate( mat.baseOpacity.rgb * vCol.rgb * baseTexCol * max( mat.coatColorBaseW.w, 0.0f ) );
			albedo *= lerp( 1.0f, aoVal, 0.65f );
			if ( hasNormMap ) {
				float2 nxy = clamp( ( nm.rg * 255.0f - 128.0f ) / 127.0f, -1.0f, 1.0f ) * max( mat.specTintNorm.w, 0.0f );
				float  nxyLen2 = dot( nxy, nxy );
				if ( nxyLen2 > 0.99f ) {
					nxy *= rsqrt( nxyLen2 ) * 0.995f;
					nxyLen2 = dot( nxy, nxy );
				}
				float  nz  = sqrt( max( 1.0f - nxyLen2, 0.0f ) );
				// Wave 279B: Use smooth per-vertex NIF MikkTSpace btnMatrix (1:1 with fo4_default_vs.hlsl) when available;
				// falls back to triangle-edge UV derivatives only when mesh lacks vertex tangents.
				float3 Tn = float3( 0.0f, 0.0f, 0.0f );
				float3 Bn = float3( 0.0f, 0.0f, 0.0f );
				bool haveTbn = false;
				float4 thInterp = v0.tanH * w0 + v1.tanH * bc.x + v2.tanH * bc.y;
				if ( abs( thInterp.w ) > 0.1f ) {
					float3 tOrtho = thInterp.xyz - shadeN * dot( thInterp.xyz, shadeN );
					float  tLen   = length( tOrtho );
					if ( tLen > 1e-5f ) {
						Tn = tOrtho / tLen;
						float handed = ( thInterp.w < 0.0f ) ? -1.0f : 1.0f;
						Bn = cross( shadeN, Tn ) * handed;
						haveTbn = true;
					}
				}
				if ( !haveTbn ) {
					float3 dp1 = v1.posU.xyz - v0.posU.xyz;
					float3 dp2 = v2.posU.xyz - v0.posU.xyz;
					float2 duv1 = ( float2( v1.posU.w, v1.nrmV.w ) - float2( v0.posU.w, v0.nrmV.w ) ) * mat.uvXform.xy;
					float2 duv2 = ( float2( v2.posU.w, v2.nrmV.w ) - float2( v0.posU.w, v0.nrmV.w ) ) * mat.uvXform.xy;
					float  det  = duv1.x * duv2.y - duv1.y * duv2.x;
					if ( abs( det ) > 1e-8f ) {
						float  invDet = 1.0f / det;
						float3 tRaw   = ( dp1 * duv2.y - dp2 * duv1.y ) * invDet;
						float3 bRaw   = ( dp2 * duv1.x - dp1 * duv2.x ) * invDet;
						float3 tOrtho = tRaw - shadeN * dot( tRaw, shadeN );
						float  tLen   = length( tOrtho );
						if ( tLen > 1e-5f ) {
							Tn = tOrtho / tLen;
							float handed = ( dot( cross( shadeN, Tn ), bRaw ) < 0.0f ) ? -1.0f : 1.0f;
							Bn = cross( shadeN, Tn ) * handed;
							haveTbn = true;
						}
					}
				}
				if ( haveTbn ) {
					float3 mapped = normalize( Tn * nxy.x + Bn * nxy.y + shadeN * nz );
					float mg = dot( mapped, geomN );
					if ( mg < 0.05f )
						mapped = normalize( mapped + geomN * ( 0.05f - mg ) );
					shadeN = mapped;
					if ( dot( shadeN, -rayD ) < 0.02f )
						shadeN = normalize( lerp( shadeN, geomN, 0.35f ) );
				}
			}

			radiance += throughput * emis;
			if ( bounce == maxBounces )
				break;

			float3 V = -rayD;
			float  r0  = ( ior - 1.0f ) / ( ior + 1.0f );
			float  f0s = clamp( r0 * r0 * specW, 0.0f, 1.0f );
			float3 f0d = saturate( f0s * specTint );
			float3 f0  = lerp( f0d, albedo, metal );
			// OpenPBR Clearcoat darkening + grazing fuzz approximation in Path Tracer
			if ( mat.coatParams.x > 0.0f ) {
				float cIor = max( mat.coatParams.z, 1.01f );
				float cR0 = ( cIor - 1.0f ) / ( cIor + 1.0f );
				float3 cF0 = float3( cR0 * cR0, cR0 * cR0, cR0 * cR0 );
				albedo *= lerp( float3( 1.0f, 1.0f, 1.0f ), max( mat.coatColorBaseW.rgb, 0.0f ), mat.coatParams.x * mat.coatParams.w );
				f0 = lerp( f0, max( f0, cF0 ), mat.coatParams.x );
				rough = lerp( rough, min( rough, max( mat.coatParams.y, 0.045f ) ), mat.coatParams.x * 0.65f );
			}
			if ( mat.fuzzParams.w > 0.0f ) {
				float fz = pow( saturate( 1.0f - max( dot( shadeN, V ), 0.0f ) ), 3.0f ) * mat.fuzzParams.w;
				albedo = lerp( albedo, max( mat.fuzzParams.rgb, 0.0f ), fz * 0.5f );
			}
			float3 diffAlbedo = albedo * ( 1.0f - metal );
			float  alpha = rough * rough;

			float NdotV = max( dot( shadeN, V ), 1e-4f );
			float3 fApprox = fresnelSchlick( NdotV, f0 );
			float specLuma = dot( fApprox, float3( 0.2126f, 0.7152f, 0.0722f ) );
			float diffLuma = dot( diffAlbedo, float3( 0.2126f, 0.7152f, 0.0722f ) );
			float pSpec = clamp( specLuma / max( specLuma + diffLuma, 1e-4f ), 0.10f, 0.95f );

			// Wave 279B: Chiang et al. (2019) / Cycles smooth shadow-terminator offset eliminates hard faceted triangle shadows on curved meshes
			float3 n0 = ( length( v0.nrmV.xyz ) > 1e-5f ) ? normalize( v0.nrmV.xyz ) : geomN;
			float3 n1 = ( length( v1.nrmV.xyz ) > 1e-5f ) ? normalize( v1.nrmV.xyz ) : geomN;
			float3 n2 = ( length( v2.nrmV.xyz ) > 1e-5f ) ? normalize( v2.nrmV.xyz ) : geomN;
			if ( dot( n0, geomN ) < 0.0f ) n0 = -n0;
			if ( dot( n1, geomN ) < 0.0f ) n1 = -n1;
			if ( dot( n2, geomN ) < 0.0f ) n2 = -n2;
			float3 termShift = -w0   * min( 0.0f, dot( hitPos - v0.posU.xyz, n0 ) ) * n0
			                   -bc.x * min( 0.0f, dot( hitPos - v1.posU.xyz, n1 ) ) * n1
			                   -bc.y * min( 0.0f, dot( hitPos - v2.posU.xyz, n2 ) ) * n2;
			float3 rayOriginBias = hitPos + termShift + geomN * max( 0.02f, length( hitPos - rayO ) * 1e-4f );

			// Next-Event Estimation: direct physical sun light with MIS (smooth terminator, no hard geomN triangle cutoff)
			if ( !useHdri && sunInt > 0.0f ) {
				float3 Lsun = sampleCone( sunDir, sunCosR, rand01( rng ), rand01( rng ) );
				float  NdotLs = dot( shadeN, Lsun );
				if ( NdotLs > 1e-4f ) {
					if ( !traceShadow( rayOriginBias, Lsun, 1e7f ) ) {
						float pS, pD;
						float3 fVal = evalBrdf( shadeN, V, Lsun, diffAlbedo, f0, alpha, pS, pD );
						float bsdfPdf = pSpec * pS + ( 1.0f - pSpec ) * pD;
						float misW = sunPdf / max( sunPdf + bsdfPdf, 1e-6f );
						float3 sunLi = sunCol * ( sunInt * max( skyZenExp.w, 0.0f ) );
						radiance += throughput * fVal * sunLi * ( NdotLs * misW );
					}
				}
			}

			// Indirect bounce importance sampling (GGX VNDF vs Cosine Hemisphere)
			float3 T, B;
			buildOrthonormalBasis( shadeN, T, B );
			float choose = rand01( rng );
			float u1 = rand01( rng );
			float u2 = rand01( rng );

			float3 L;
			if ( choose < pSpec ) {
				float3 Vloc = float3( dot( V, T ), dot( V, B ), max( dot( V, shadeN ), 1e-4f ) );
				float3 Hloc = sampleGgxVndf( Vloc, alpha, u1, u2 );
				float3 H = normalize( T * Hloc.x + B * Hloc.y + shadeN * Hloc.z );
				L = reflect( -V, H );
				float NdotL = dot( shadeN, L );
				if ( NdotL <= 1e-4f )
					break;
				float gDotL = dot( geomN, L );
				if ( gDotL < 0.005f )
					L = normalize( L + geomN * ( 0.005f - gDotL ) );
				float VdotH = max( dot( V, H ), 1e-5f );
				float NdotH = max( dot( shadeN, H ), 1e-5f );
				float a2 = alpha * alpha;
				float3 F = fresnelSchlick( VdotH, f0 );
				float Gl = ggxG1( NdotL, a2 );
				float Gv = ggxG1( NdotV, a2 );
				float D  = ggxD( NdotH, a2 );
				float pdfS = ( D * Gv ) / max( 4.0f * NdotV, 1e-6f );
				float pdfD = NdotL * kInvPi;
				prevBsdfPdf = pSpec * pdfS + ( 1.0f - pSpec ) * pdfD;
				throughput *= ( F * Gl ) / max( pSpec, 1e-4f );
			} else {
				float3 Lloc = sampleCosineHemisphere( u1, u2 );
				L = normalize( T * Lloc.x + B * Lloc.y + shadeN * Lloc.z );
				float NdotL = dot( shadeN, L );
				if ( NdotL <= 1e-4f )
					break;
				float gDotL = dot( geomN, L );
				if ( gDotL < 0.005f )
					L = normalize( L + geomN * ( 0.005f - gDotL ) );
				float3 H = normalize( V + L );
				float VdotH = max( dot( V, H ), 1e-5f );
				float NdotH = max( dot( shadeN, H ), 1e-5f );
				float a2 = alpha * alpha;
				float3 F = fresnelSchlick( VdotH, f0 );
				float pdfS = ( ggxD( NdotH, a2 ) * ggxG1( NdotV, a2 ) ) / max( 4.0f * NdotV, 1e-6f );
				float pdfD = NdotL * kInvPi;
				prevBsdfPdf = pSpec * pdfS + ( 1.0f - pSpec ) * pdfD;
				throughput *= ( diffAlbedo * ( 1.0f - F ) ) / max( 1.0f - pSpec, 1e-4f );
			}

			// Firefly guard on indirect bounces
			float maxThr = max( throughput.r, max( throughput.g, throughput.b ) );
			if ( maxThr > 10.0f )
				throughput *= ( 10.0f / maxThr );

			// Russian Roulette after bounce 2
			if ( bounce >= 2u ) {
				float pSurvive = clamp( max( throughput.r, max( throughput.g, throughput.b ) ), 0.05f, 0.95f );
				if ( rand01( rng ) > pSurvive )
					break;
				throughput /= pSurvive;
			}

			rayO = rayOriginBias;
			rayD = L;
		}

		// NaN / Inf guard per sample
		if ( all( isfinite( radiance ) ) )
			sampleSum += max( radiance, 0.0f );
	}

	float3 curSample = sampleSum / float( spp );
	float3 accumRgb  = curSample;
	if ( frameIdx > 0u ) {
		float3 prevRgb = gAccum[dtid.xy].rgb;
		accumRgb = lerp( prevRgb, curSample, 1.0f / float( frameIdx + 1u ) );
	}
	gAccum[dtid.xy] = float4( accumRgb, 1.0f );

	float3 exposed = accumRgb * max( camPosExp.w, 0.0f );
	float3 displayRgb;
	// Matches WwViewTransform: 0=Linear, 1=AgX, 2=Khronos PBR Neutral, 4=ACES, 5=Reinhard, 6=GT7 (Physical), 7=FO4 Filmic (Vanilla)
	if ( tonemapMode == 1u ) {
		displayRgb = F4FX_TonemapAgXDisplay( exposed );
	} else if ( tonemapMode == 2u ) {
		displayRgb = linearToSrgb( F4FX_TonemapPbrNeutral( exposed ) );
	} else if ( tonemapMode == 4u ) {
		displayRgb = pow( max( F4FX_TonemapACES( exposed ), 0.0f ), 1.0f / 2.2f );
	} else if ( tonemapMode == 5u ) {
		displayRgb = pow( max( F4FX_TonemapReinhard( exposed ), 0.0f ), 1.0f / 2.2f );
	} else if ( tonemapMode == 6u ) {
		displayRgb = pow( max( F4FX_TonemapPhysicalSdr( exposed ), 0.0f ), 1.0f / 2.2f );
	} else if ( tonemapMode == 7u ) {
		float3 x = max( exposed, 0.0f ) * 2.0f;
		const float E = 0.02f;
		float3 c = ( x * ( 0.15f * x + 0.05f ) + 0.2f * E ) / ( x * ( 0.15f * x + 0.5f ) + 0.06f ) - E / 0.3f;
		c /= ( 0.2f * E + 19.376f ) * 0.040856f - E / 0.3f;
		displayRgb = pow( max( c, 0.0f ), 1.0f / 2.2f );
	} else {
		displayRgb = linearToSrgb( F4FX_TonemapLinear( exposed ) );
	}

	gOutput[dtid.xy] = float4( displayRgb, 1.0f );
}
