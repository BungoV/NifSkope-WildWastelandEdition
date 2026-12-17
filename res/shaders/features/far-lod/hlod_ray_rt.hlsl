// Wave 149A: Vulkan 1.2 + VK_KHR_ray_query hardware RT-core baker for HLOD remesher
// Mode 0: 16-ray cosine Fibonacci hemisphere vertex AO (computeVertexExteriorAo)
// Mode 1: 24-ray R2-jittered distance-falloff bent normal + AO + chunkLights shadow rays (bakePbrAtlas)

struct PushConsts {
	uint mode;
	uint first;
	uint count;
	uint lightCount;
};

[[vk::push_constant]] PushConsts pc;

struct VertIn {
	float4 p_pad;
	float4 n_onlyCl; // .xyz = N, asint(.w) = onlyClusterId (< 0 = all)
};

struct TexelIn {
	float4 pc_wantCl;     // .xyz = Pc, asint(.w) = wantCl
	float4 nc_pxPy;       // .xyz = Nc, asuint(.w) = px | (py << 16)
	float4 bren_isShared; // .xyz = Bren, asint(.w) = isSharedP
	float4 tren_srcAo;    // .xyz = Tren, .w = srcAo
	float4 alb_pad;       // .xyz = albedoRGB
};

struct LightIn {
	float4 pos_rad;  // .xyz = pos, .w = radius
	float4 col_int;  // .xyz = rgb, .w = intensity
	float4 dir_cone; // .xyz = world dir (+X rotated), .w = <-1.5 omni, -1 hemi, >=-0.5 spot cosHalfFov
};

struct TexelOut {
	float4 bent_ao_lit; // .x = bx, .y = by, .z = aoMacro, .w = litFlag
	float4 light_sky;   // .xyz = lightRGB, .w = skyVis (long-range upper-hemisphere)
};

[[vk::binding(0, 0)]] RaytracingAccelerationStructure gTlas;
[[vk::binding(1, 0)]] StructuredBuffer<int>           gTriClusterId;
[[vk::binding(2, 0)]] StructuredBuffer<VertIn>        gVerts;
[[vk::binding(3, 0)]] RWStructuredBuffer<float>       gVertAoOut;
[[vk::binding(4, 0)]] StructuredBuffer<TexelIn>       gTexels;
[[vk::binding(5, 0)]] StructuredBuffer<LightIn>       gLights;
[[vk::binding(6, 0)]] RWStructuredBuffer<TexelOut>    gTexelOut;

bool traceAnyHitRt( float3 origin, float3 dir, float tMin, float tMax, int onlyCl )
{
	RayDesc ray;
	ray.Origin = origin;
	ray.Direction = dir;
	ray.TMin = tMin;
	ray.TMax = tMax;
	if ( onlyCl < 0 ) {
		RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
		q.TraceRayInline( gTlas, 0, 0xFF, ray );
		while ( q.Proceed() ) {}
		return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
	} else {
		RayQuery<RAY_FLAG_NONE> q;
		q.TraceRayInline( gTlas, 0, 0xFF, ray );
		while ( q.Proceed() ) {
			if ( q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE ) {
				if ( gTriClusterId[q.CandidatePrimitiveIndex()] == onlyCl ) {
					q.CommitNonOpaqueTriangleHit();
					q.Abort();
					break;
				}
			}
		}
		return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
	}
}

bool traceClosestDistRt( float3 origin, float3 dir, float tMin, float tMax, int onlyCl, out float outDist )
{
	RayDesc ray;
	ray.Origin = origin;
	ray.Direction = dir;
	ray.TMin = tMin;
	ray.TMax = tMax;
	if ( onlyCl < 0 ) {
		RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
		q.TraceRayInline( gTlas, 0, 0xFF, ray );
		while ( q.Proceed() ) {}
		if ( q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ) {
			outDist = q.CommittedRayT();
			return true;
		}
		outDist = tMax;
		return false;
	} else {
		RayQuery<RAY_FLAG_NONE> q;
		q.TraceRayInline( gTlas, 0, 0xFF, ray );
		while ( q.Proceed() ) {
			if ( q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE ) {
				if ( gTriClusterId[q.CandidatePrimitiveIndex()] == onlyCl ) {
					q.CommitNonOpaqueTriangleHit();
				}
			}
		}
		if ( q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ) {
			outDist = q.CommittedRayT();
			return true;
		}
		outDist = tMax;
		return false;
	}
}

[numthreads(64, 1, 1)]
void main( uint3 dtid : SV_DispatchThreadID )
{
	const uint lid = dtid.x;
	if ( lid >= pc.count )
		return;
	const uint idx = pc.first + lid;

	if ( pc.mode == 0u ) {
		const VertIn vi = gVerts[idx];
		const float3 P = vi.p_pad.xyz;
		float3 N = vi.n_onlyCl.xyz;
		const float nLen = length( N );
		N = ( nLen > 1e-6 ) ? ( N / nLen ) : float3( 0.0, 0.0, 1.0 );
		const int onlyCl = asint( vi.n_onlyCl.w );

		const float3 up = ( abs( N.z ) < 0.9 ) ? float3( 0.0, 0.0, 1.0 ) : float3( 1.0, 0.0, 0.0 );
		float3 T = cross( up, N );
		const float tLen = length( T );
		T = ( tLen > 1e-6 ) ? ( T / tLen ) : float3( 1.0, 0.0, 0.0 );
		const float3 B = cross( N, T );
		const float3 origin = P + N * 6.0;

		int hits = 0;
		[unroll]
		for ( int i = 0; i < 16; i++ ) {
			const float u = ( float( i ) + 0.5 ) * ( 1.0 / 16.0 );
			const float r = sqrt( u );
			const float theta = float( i ) * 2.39996323;
			const float z = sqrt( max( 0.0, 1.0 - u ) );
			const float3 dir = T * ( r * cos( theta ) ) + B * ( r * sin( theta ) ) + N * z;
			if ( traceAnyHitRt( origin, dir, 2.0, 160.0, onlyCl ) )
				hits++;
		}
		gVertAoOut[idx] = 0.68 + 0.32 * ( 1.0 - float( hits ) * ( 1.0 / 16.0 ) );
		return;
	}

	// Mode 1: 24-ray R2-jittered Fibonacci hemisphere bent normal + AO + chunkLights shadow rays
	const TexelIn ti = gTexels[idx];
	const float3 Pc = ti.pc_wantCl.xyz;
	const int wantCl = asint( ti.pc_wantCl.w );
	float3 Nc = ti.nc_pxPy.xyz;
	const float ncLen = length( Nc );
	Nc = ( ncLen > 1e-6 ) ? ( Nc / ncLen ) : float3( 0.0, 0.0, 1.0 );
	const uint pxPy = asuint( ti.nc_pxPy.w );
	const uint px = pxPy & 0xFFFFu;
	const uint py = pxPy >> 16u;
	const float3 Bren = ti.bren_isShared.xyz;
	const int isSharedP = asint( ti.bren_isShared.w );
	const float3 Tren = ti.tren_srcAo.xyz;
	const float3 alb = ti.alb_pad.xyz;

	// Build hemisphere sampling frame (Bc, Tc) around Nc
	float3 Bc = Bren - Nc * dot( Bren, Nc );
	const float bcLen = length( Bc );
	if ( bcLen > 1e-6 ) {
		Bc /= bcLen;
	} else {
		const float3 up = ( abs( Nc.z ) < 0.9 ) ? float3( 0.0, 0.0, 1.0 ) : float3( 1.0, 0.0, 0.0 );
		Bc = normalize( cross( up, Nc ) );
	}
	float3 Tc = Tren - Nc * dot( Tren, Nc ) - Bc * dot( Tren, Bc );
	const float tcLen = length( Tc );
	Tc = ( tcLen > 1e-6 ) ? ( Tc / tcLen ) : normalize( cross( Nc, Bc ) );

	const float jitAng = frac( float( px ) * 0.754877666 + float( py ) * 0.569840291 ) * 6.2831853;
	const float cJ = cos( jitAng );
	const float sJ = sin( jitAng );
	const float3 Tj = Tc * cJ + Bc * sJ;
	const float3 Bj = Bc * cJ - Tc * sJ;

	const float3 rayO = Pc + Nc * 2.5;
	const int onlyCl = ( isSharedP != 0 ) ? wantCl : -1;
	float3 bentSum = float3( 0.0, 0.0, 0.0 );
	float visSum = 0.0;
	for ( int rk = 0; rk < 64; rk++ ) {
		const float r2 = ( float( rk ) + 0.5 ) * ( 1.0 / 64.0 );
		const float r = sqrt( r2 );
		const float phi = float( rk ) * 2.39996323;
		const float lz = sqrt( max( 0.0, 1.0 - r2 ) );
		const float3 rayDir = Tj * ( r * cos( phi ) ) + Bj * ( r * sin( phi ) ) + Nc * lz;
		float hitD = 512.0;
		float occ = 0.0;
		if ( traceClosestDistRt( rayO, rayDir, 1.5, 512.0, onlyCl, hitD ) ) {
			occ = pow( max( 0.0, 1.0 - hitD * ( 1.0 / 512.0 ) ), 1.5 );
		}
		const float vis = 1.0 - occ;
		bentSum += rayDir * vis;
		visSum += vis;
	}
	float3 Nren = cross( Bren, Tren );
	const float nrLen = length( Nren );
	Nren = ( nrLen > 1e-6 ) ? ( Nren / nrLen ) : Nc;
	const float bLen = length( bentSum );
	const float3 bentWorld = ( bLen > 1e-6 ) ? ( bentSum / bLen ) : Nren;
	const float aoMacro = visSum * ( 1.0 / 64.0 );
	const float bx = saturate( dot( bentWorld, Bren ) * 0.5 + 0.5 );
	const float by = saturate( dot( bentWorld, Tren ) * 0.5 + 0.5 );

	// Wave 229 + 272: 48-ray long-range (6144 u) cosine-weighted upper-hemisphere (+Z) Sky Visibility.
	// Divided by the full 48 upper-hemisphere rays (no skyValid re-normalization) so roofs reach 1.0,
	// exposed vertical walls sit at ~0.5, alleys/courtyards darken naturally, and overhangs stay 0.0
	// (matching Fusion Shaders' skylighting & overhead snow-placement coverage semantics).
	float skySum = 0.0;
	for ( int sk = 0; sk < 48; sk++ ) {
		const float sr2 = ( float( sk ) + 0.5 ) * ( 1.0 / 48.0 );
		const float sr = sqrt( sr2 );
		const float sphi = float( sk ) * 2.39996323 + jitAng;
		const float sz = sqrt( max( 0.0, 1.0 - sr2 ) );
		const float3 sDir = float3( sr * cos( sphi ), sr * sin( sphi ), sz );
		if ( dot( sDir, Nc ) <= 0.02 )
			continue;
		if ( !traceAnyHitRt( rayO, sDir, 2.0, 6144.0, onlyCl ) )
			skySum += 1.0;
	}
	const float skyVis = skySum * ( 1.0 / 48.0 );

	float3 lRgb = float3( 0.0, 0.0, 0.0 );
	float litFlag = 0.0;
	if ( pc.lightCount > 0u && isSharedP == 0 ) {
		for ( uint li = 0u; li < pc.lightCount; li++ ) {
			const LightIn L = gLights[li];
			const float3 delta = L.pos_rad.xyz - Pc;
			const float d2 = dot( delta, delta );
			const float rad = L.pos_rad.w;
			if ( d2 >= rad * rad || d2 < 1.0 )
				continue;
			const float d = sqrt( d2 );
			const float3 toL = delta / d;
			const float ndotl = dot( Nc, toL );
			if ( ndotl <= 0.05 )
				continue;
			float coneAtt = 1.0;
			const float cone = L.dir_cone.w;
			if ( cone >= -1.5 ) {
				const float spotCos = dot( -toL, L.dir_cone.xyz );
				if ( cone < -0.5 ) {
					if ( spotCos <= 0.0 )
						continue;
				} else {
					if ( spotCos <= cone )
						continue;
					coneAtt = pow( saturate( ( spotCos - cone ) / max( 1.0 - cone, 1e-4 ) ), 1.5 );
				}
			}
			const float clipR = max( 48.0, rad * 0.05 );
			if ( d > clipR + 4.0 && traceAnyHitRt( rayO, toL, 0.0, d - clipR, -1 ) )
				continue;
			const float u = d / rad;
			const float f = 1.0 - u * u;
			const float att = f * f * ndotl * coneAtt * min( L.col_int.w, 4.0 ) * 2.25;
			lRgb += max( alb, float3( 0.18, 0.18, 0.18 ) ) * L.col_int.xyz * att;
		}
		if ( lRgb.x > 1e-3 || lRgb.y > 1e-3 || lRgb.z > 1e-3 )
			litFlag = 1.0;
	}

	TexelOut to;
	to.bent_ao_lit = float4( bx, by, aoMacro, litFlag );
	to.light_sky = float4( lRgb, skyVis );
	gTexelOut[idx] = to;
}
