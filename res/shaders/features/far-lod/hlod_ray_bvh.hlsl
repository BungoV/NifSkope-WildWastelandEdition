// Wave 149A: Pure Vulkan 1.2 BVH-SSBO compute fallback for GPUs without VK_KHR_ray_query
// Mode 0: 16-ray cosine Fibonacci hemisphere vertex AO (computeVertexExteriorAo)
// Mode 1: 24-ray R2-jittered distance-falloff bent normal + AO + chunkLights shadow rays (bakePbrAtlas)

struct PushConsts {
	uint mode;
	uint first;
	uint count;
	uint lightCount;
};

[[vk::push_constant]] PushConsts pc;

struct BvhNodeGpu {
	float4 bmin_left;  // .xyz = bmin, asint(.w) = (count > 0 ? first : left)
	float4 bmax_count; // .xyz = bmax, asint(.w) = (count > 0 ? count : -right)
};

struct BvhTriGpu {
	float4 p0_cl;  // .xyz = p0, asint(.w) = clusterId
	float4 e1_cat; // .xyz = p1 - p0, asint(.w) = category
	float4 e2_pad; // .xyz = p2 - p0
};

struct VertIn {
	float4 p_pad;
	float4 n_onlyCl;
};

struct TexelIn {
	float4 pc_wantCl;
	float4 nc_pxPy;
	float4 bren_isShared;
	float4 tren_srcAo;
	float4 alb_pad;
};

struct LightIn {
	float4 pos_rad;
	float4 col_int;
	float4 dir_cone;
};

struct TexelOut {
	float4 bent_ao_lit;
	float4 light_sky;
};

[[vk::binding(0, 0)]] StructuredBuffer<BvhNodeGpu> gNodes;
[[vk::binding(1, 0)]] StructuredBuffer<BvhTriGpu>  gTris;
[[vk::binding(2, 0)]] StructuredBuffer<VertIn>     gVerts;
[[vk::binding(3, 0)]] RWStructuredBuffer<float>    gVertAoOut;
[[vk::binding(4, 0)]] StructuredBuffer<TexelIn>    gTexels;
[[vk::binding(5, 0)]] StructuredBuffer<LightIn>    gLights;
[[vk::binding(6, 0)]] RWStructuredBuffer<TexelOut> gTexelOut;

bool rayBox( float3 o, float3 invD, float tMin, float tMax, float3 bmin, float3 bmax )
{
	const float3 t0 = ( bmin - o ) * invD;
	const float3 t1 = ( bmax - o ) * invD;
	const float3 lo = min( t0, t1 );
	const float3 hi = max( t0, t1 );
	const float tEnter = max( tMin, max( lo.x, max( lo.y, lo.z ) ) );
	const float tExit = min( tMax, min( hi.x, min( hi.y, hi.z ) ) );
	return tExit >= tEnter;
}

bool rayTri( float3 o, float3 d, float maxT, float3 p0, float3 e1, float3 e2, out float outT )
{
	const float3 h = cross( d, e2 );
	const float a = dot( e1, h );
	if ( abs( a ) < 1e-7 ) { outT = maxT; return false; }
	const float f = 1.0 / a;
	const float3 s = o - p0;
	const float u = f * dot( s, h );
	if ( u < -1e-4 || u > 1.0001 ) { outT = maxT; return false; }
	const float3 q = cross( s, e1 );
	const float v = f * dot( d, q );
	if ( v < -1e-4 || u + v > 1.0001 ) { outT = maxT; return false; }
	const float t = f * dot( e2, q );
	if ( t < 0.0 || t > maxT ) { outT = maxT; return false; }
	outT = t;
	return true;
}

bool traceAnyHitBvh( float3 o, float3 d, float tMin, float tMax, int onlyCl )
{
	const float3 invD = float3(
		abs( d.x ) > 1e-12 ? ( 1.0 / d.x ) : 1e12,
		abs( d.y ) > 1e-12 ? ( 1.0 / d.y ) : 1e12,
		abs( d.z ) > 1e-12 ? ( 1.0 / d.z ) : 1e12 );
	int stack[48];
	int sp = 0;
	stack[sp++] = 0;
	while ( sp > 0 ) {
		const BvhNodeGpu n = gNodes[stack[--sp]];
		if ( !rayBox( o, invD, tMin, tMax, n.bmin_left.xyz, n.bmax_count.xyz ) )
			continue;
		const int cntOrNegR = asint( n.bmax_count.w );
		const int leftOrFirst = asint( n.bmin_left.w );
		if ( cntOrNegR > 0 ) {
			for ( int i = 0; i < cntOrNegR; i++ ) {
				const BvhTriGpu tr = gTris[leftOrFirst + i];
				if ( onlyCl >= 0 && asint( tr.p0_cl.w ) != onlyCl )
					continue;
				float t;
				if ( rayTri( o, d, tMax, tr.p0_cl.xyz, tr.e1_cat.xyz, tr.e2_pad.xyz, t ) && t >= tMin )
					return true;
			}
		} else if ( cntOrNegR < 0 && sp + 2 <= 48 ) {
			stack[sp++] = leftOrFirst;
			stack[sp++] = -cntOrNegR;
		}
	}
	return false;
}

bool traceClosestDistBvh( float3 o, float3 d, float tMin, float tMax, int onlyCl, out float outDist )
{
	const float3 invD = float3(
		abs( d.x ) > 1e-12 ? ( 1.0 / d.x ) : 1e12,
		abs( d.y ) > 1e-12 ? ( 1.0 / d.y ) : 1e12,
		abs( d.z ) > 1e-12 ? ( 1.0 / d.z ) : 1e12 );
	int stack[48];
	int sp = 0;
	stack[sp++] = 0;
	float bestT = tMax;
	bool hit = false;
	while ( sp > 0 ) {
		const BvhNodeGpu n = gNodes[stack[--sp]];
		if ( !rayBox( o, invD, tMin, bestT, n.bmin_left.xyz, n.bmax_count.xyz ) )
			continue;
		const int cntOrNegR = asint( n.bmax_count.w );
		const int leftOrFirst = asint( n.bmin_left.w );
		if ( cntOrNegR > 0 ) {
			for ( int i = 0; i < cntOrNegR; i++ ) {
				const BvhTriGpu tr = gTris[leftOrFirst + i];
				if ( onlyCl >= 0 && asint( tr.p0_cl.w ) != onlyCl )
					continue;
				float t;
				if ( rayTri( o, d, bestT, tr.p0_cl.xyz, tr.e1_cat.xyz, tr.e2_pad.xyz, t ) && t >= tMin && t < bestT ) {
					bestT = t;
					hit = true;
				}
			}
		} else if ( cntOrNegR < 0 && sp + 2 <= 48 ) {
			stack[sp++] = leftOrFirst;
			stack[sp++] = -cntOrNegR;
		}
	}
	outDist = bestT;
	return hit;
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
		for ( int i = 0; i < 16; i++ ) {
			const float u = ( float( i ) + 0.5 ) * ( 1.0 / 16.0 );
			const float r = sqrt( u );
			const float theta = float( i ) * 2.39996323;
			const float z = sqrt( max( 0.0, 1.0 - u ) );
			const float3 dir = T * ( r * cos( theta ) ) + B * ( r * sin( theta ) ) + N * z;
			if ( traceAnyHitBvh( origin, dir, 2.0, 160.0, onlyCl ) )
				hits++;
		}
		gVertAoOut[idx] = 0.68 + 0.32 * ( 1.0 - float( hits ) * ( 1.0 / 16.0 ) );
		return;
	}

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
		if ( traceClosestDistBvh( rayO, rayDir, 1.5, 512.0, onlyCl, hitD ) ) {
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
		if ( !traceAnyHitBvh( rayO, sDir, 2.0, 6144.0, onlyCl ) )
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
			if ( d > clipR + 4.0 && traceAnyHitBvh( rayO, toL, 0.0, d - clipR, -1 ) )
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
