// Lane VKFAR2 (row P8, 2026-11-14): the clouds in front of the scene on the present device (vkcloudfront.inc, cvFront 2) compile
// this frozen copy of cloud_composite_ps.hlsl (the view's SPIR-V and kT_cloudfront stay put while the readable source moves).
// HLSL source of features/clouds/cloud_composite.frag (fragment shader), lane HLSLSRC2 (notes/hlslsrc2/tools/glsl2hlsl.py): one readable file for every
// variant, the GLSL's comments, names and order kept. Loose uniforms are the LooseUniforms cbuffer (b31).
// variants: #if none (the loader's defines; res/shaders/hlsl/variants.txt lists the sets built)
// profile: ps_6_0
#include "CloudsBindingsVk.hlsli"
#define WW_HLSL_SRC 1	// the shared .hlsli files give their readable half
// inlined (no readable .hlsli yet): lookdev_output.glsl
#ifndef WW_GLSL_SIZE_Texture2D_float4_
#define WW_GLSL_SIZE_Texture2D_float4_
int2 textureSize(Texture2D<float4> t, int lod) { uint w, h, l; t.GetDimensions(uint(lod), w, h, l); return int2(w, h); }
#endif
static float4 gl_FragCoord;
/* lane CLOUD2: the volume clouds over the sky, as the 2D layers composite (SRC_ALPHA in display space): the history
 * upsampled bilinear, its light un-premultiplied, through the view transform. */

Texture2D<float4> cvHist : register(t0, space0); SamplerState _cvHist_sampler : register(s0, space0);	// rgb = light (premultiplied by the opacity), a = transmittance
cbuffer LooseUniforms : register(b31, space0)
{
	float4 cvRect;	// viewport x, y, 1 / w, 1 / h
	float sceneExposure;
	int viewTransform;
	// lane CLOUD2B: cvFront = 1 draws over the scene after it (the sky had its pass first): only where the clouds' mean depth
	// (cvHistDepth, km) is in front of the scene's (cvScene window depth; cvSceneZ as cloud_march.frag), never over the sky
	int cvFront;
	float4 cvSceneZ;
	float4 cvProj;	// P00, P11, P20, P21
	// lane CLOUD2C: cvFront = 2 is that pass INSIDE the cell's linear frame, before the tone map: the light as it is (no
	// exposure, no view transform), premultiplied (the caller blends ONE, ONE_MINUS_SRC_ALPHA), so the tone map treats the
	// clouds in front of the terrain as it treats the terrain
	/* lane CLOUD6f (RDR2 slide 40: a lightning strike is a point light inside the cloud, added to the scattering): during a
	 * storm's flash the light of a point source inside the Low band reaches the eye from the cloud at its mean depth
	 * (cvHistDepth): (1 - T) x cvLtCol x max(phi + 3 g D grad(phi).d, 0), phi the diffusion Green's function with images
	 * across the band's extrapolated boundaries. No density read; cvLtOn 0 (no storm, between flashes, the switch off)
	 * skips it, so the output is today's. Twin: src/features/clouds/cloudlightning.h fieldAt. */
	int cvLtOn;
	float4 cvLtSrc;	// the strike, km: world x, y, height; w = 1 / delta (1 / km)
	float4 cvLtPrm;	// r0^2 (km^2), the image planes' doubled heights 2 (base - z_b), 2 (top + z_b), 3 g D (km)
	float3 cvLtCol;	// the flash's light: colour x level x power x w / (4 pi) / (4 pi D) x the Low band's tint
	row_major float3x3 cvCam;	// world columns: right, up, back (cloud_march.frag)
	float3 cvCamKm;	// world x, y km, height km
	/* Wave 280B, the Fusion Shaders high ice sheet (CirrusSheet.hlsli / CirrusModel.h), the backdrop pass only:
	 * cvCi0 cover (0 = none), type (0 cirrocumulus, 0.5 cirrus, 1 cirrostratus), the sheet's altitude (m), on;
	 * cvCi1 the high wind's direction xy, its along-wind offset and the slower field's (m, wrapped at 96 km);
	 * cvCi2 toward the key light (world), w the pixel's angle (rad); cvCiE the key's irradiance at the sheet (scene units)
	 * (w the air's zenith optical depth between the camera and the sheet, scatterers only); cvCiL the sky and ground light
	 * on the sheet, 0.5 (L_up + L_ground), w the air's zenith optical depth beyond the sheet;
	 * cvCiTz the air's transmittance straight up from the camera to the sheet. */
	float4 cvCi0;
	float4 cvCi1;
	float4 cvCi2;
	float4 cvCiE;
	float4 cvCiL;
	float4 cvCiTz;
};

Texture2D<float4> cvHistDepth : register(t1, space0); SamplerState _cvHistDepth_sampler : register(s1, space0);
Texture2D<float4> cvScene : register(t2, space0); SamplerState _cvScene_sampler : register(s2, space0);

static float4 fragColor;

// lookdev_output.glsl inlined here: its .hlsli has no readable half yet (lane HLSLSRC1)
// Lookdev output path (lane PBRR2B): a COPY of pbrm_default.frag's decode,
// sRGB encode, AgX, PBR Neutral and studioOutput, so the lookdev background and
// ground go out exactly as the PBR program does. A copy rather than a move:
// pbr_r2a_gates.sh's red "grey" patches linearToSrgb inside pbrm_default.frag.
// Keep the two in step (owed: one shared include once that red is re-pointed).
// Needs: uniform float sceneExposure; uniform int viewTransform;

float3 srgbToLinear( float3 c )
{
	return lerp( c / 12.92, pow( ( c + 0.055 ) / 1.055, (float3)( 2.4 ) ), step( (float3)( 0.04045 ), c ) );
}

// the sRGB OETF: the encode is here, never GL_FRAMEBUFFER_SRGB (docs s8)
float3 linearToSrgb( float3 c )
{
	c = clamp( c, 0.0, 1.0 );
	return lerp( c * 12.92, 1.055 * pow( c, (float3)( 1.0 / 2.4 ) ) - 0.055, step( (float3)( 0.0031308 ), c ) );
}

// AgX, Benjamin Wrensch's minimal fit (sRGB display out, the "base" look)
float3 agxContrast( float3 x )
{
	float3 x2 = x * x;
	float3 x4 = x2 * x2;
	return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 agxDisplay( float3 c )
{
	const float3x3 agxMat = float3x3( 0.842479062253094, 0.0423282422610123, 0.0423756549057051,
	                          0.0784335999999992, 0.878468636469772, 0.0784336,
	                          0.0792237451477643, 0.0791661274605434, 0.879142973793104 );
	const float3x3 agxMatInv = float3x3( 1.19687900512017, -0.0528968517574562, -0.0529716355144438,
	                             -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
	                             -0.0990297440797205, -0.0989611768448433, 1.15107367264116 );
	const float minEv = -12.47393;
	const float maxEv = 4.026069;
	c = mul(max( c, (float3)( 1e-10 ) ), agxMat);
	c = clamp( log2( c ), minEv, maxEv );
	c = ( c - minEv ) / ( maxEv - minEv );
	c = agxContrast( c );
	return clamp( mul(c, agxMatInv), 0.0, 1.0 );
}

// Khronos PBR Neutral (linear in, linear out)
float3 pbrNeutral( float3 color )
{
	const float startCompression = 0.8 - 0.04;
	const float desaturation = 0.15;
	float x = min( color.r, min( color.g, color.b ) );
	float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
	color -= offset;
	float peak = max( color.r, max( color.g, color.b ) );
	if ( peak < startCompression )
		return color;
	const float d = 1.0 - startCompression;
	float newPeak = 1.0 - d * d / ( peak + d - startCompression );
	color *= newPeak / peak;
	float g = 1.0 - 1.0 / ( desaturation * ( peak - newPeak ) + 1.0 );
	return lerp( color, (float3)( newPeak ), g );
}

float3 studioOutput( float3 c )
{
	c = max( c, (float3)( 0.0 ) ) * sceneExposure;
	if ( viewTransform == 3 )
		return c;	// lane SKYPIC1: the sky captured for the probes, light into a float target (never a view setting)
	if ( viewTransform == 1 )
		return agxDisplay( c );
	if ( viewTransform == 2 )
		return linearToSrgb( pbrNeutral( c ) );
	return linearToSrgb( c );	// Standard = "tonemap None"
}
// end of lookdev_output.glsl

float cvLtField( float3 p, float3 d )
{
	float phi = 0.0, gd = 0.0;
	for ( int i = 0; i < 3; i++ ) {
		float zs = i == 0 ? cvLtSrc.z : ( i == 1 ? cvLtPrm.y : cvLtPrm.z ) - cvLtSrc.z;
		float3 a = p - float3( cvLtSrc.xy, zs );
		float r = sqrt( dot( a, a ) + cvLtPrm.x );
		float e = exp( -r * cvLtSrc.w ) / r;
		float s = i == 0 ? 1.0 : -1.0;
		phi += s * e;
		gd += s * ( -e * ( cvLtSrc.w + 1.0 / r ) / r ) * dot( a, d );
	}
	return max( phi + cvLtPrm.w * gd, 0.0 );
}

// the flash's light at this pixel (premultiplied, as the history's), a = the clouds' opacity
float3 cvLtLight( float2 uv, float a )
{
	// the nearest cloudy depth of the bilinear footprint (an edge texel of no cloud holds 1e4)
	float4 q = cvHistDepth.GatherRed( _cvHistDepth_sampler, uv );
	float dm = min( min( q.x, q.y ), min( q.z, q.w ) );
	if ( dm >= 1e3 )
		return (float3)( 0.0 );
	float2 ndc = uv * 2.0 - 1.0;
	float3 d = normalize( mul(float3( ( ndc.x + cvProj.z ) / cvProj.x, ( ndc.y + cvProj.w ) / cvProj.y, -1.0 ), cvCam) );
	const float kRbKm = 6360.0;
	float3 e = float3( d.xy * dm, kRbKm + cvCamKm.z + d.z * dm );
	float3 p = float3( cvCamKm.xy + d.xy * dm, length( e ) - kRbKm );
	return a * cvLtCol * cvLtField( p, d );
}

// ---- Wave 280B: the high ice sheet (Fusion Shaders CirrusSheet.hlsli), its textures as periodic value noise ----
static const float kCiR = 6360000.0;
static const float3 kCiHaloDeg = float3( 21.69, 21.87, 22.14 );
static const float kCiGForward = 0.95, kCiGBody = 0.6, kCiForwardShare = 0.5;
static const float kCiHaloInnerDeg = 0.3, kCiHaloOuterDeg = 2.0;

float ciHash( int2 i )
{
	uint h = uint( i.x ) * 73856093u ^ uint( i.y ) * 19349663u;
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	return float( h & 0xffffu ) / 65535.0;
}

// value noise whose lattice wraps every px cells along x (the along-wind offsets wrap at 96 km: no jump)
float ciNoise( float2 p, int px )
{
	float2 i = floor( p );
	float2 f = p - i;
	float2 u = f * f * ( 3.0 - 2.0 * f );
	int2 a = int2( i );
	int x0 = ( ( a.x % px ) + px ) % px;
	int x1 = ( x0 + 1 ) % px;
	float n00 = ciHash( int2( x0, a.y ) ), n10 = ciHash( int2( x1, a.y ) );
	float n01 = ciHash( int2( x0, a.y + 1 ) ), n11 = ciHash( int2( x1, a.y + 1 ) );
	return lerp( lerp( n00, n10, u.x ), lerp( n01, n11, u.x ), u.y );
}

// an fbm stretched to the full 0..1 range of a noise texture's channel (around 0.5)
float ciField( float2 p, int px, int oct )
{
	float s = 0.0, a = 0.5, w = 0.0;
	for ( int k = 0; k < oct; k++ ) {
		s += a * ciNoise( p, px );
		w += a;
		p *= 2.0;
		px *= 2;
		a *= 0.5;
	}
	return saturate( 0.5 + ( s / w - 0.5 ) * 2.2 );
}

float3 ciWeights( float t )
{
	float cc = saturate( 1.0 - 2.0 * t ), cs = saturate( 2.0 * t - 1.0 );
	return float3( cc, 1.0 - cc - cs, cs );
}

float ciHG( float g, float c )
{
	float d = max( 1.0 + g * g - 2.0 * g * c, 1e-6 );
	return ( 1.0 - g * g ) / ( 12.5663706 * d * sqrt( d ) );
}

float3 ciHaloLobe( float thetaDeg )
{
	float3 x = thetaDeg - kCiHaloDeg;
	float3 inner = exp( -( x / kCiHaloInnerDeg ) * ( x / kCiHaloInnerDeg ) );
	float3 outer = exp( -x / kCiHaloOuterDeg );
	float3 f = lerp( inner, outer, step( (float3)( 0.0 ), x ) );	// x < 0 inside the ring
	float3 norm = 6.2831853 * sin( kCiHaloDeg * 0.01745329 ) * ( kCiHaloInnerDeg * 0.886226925 + kCiHaloOuterDeg ) * 0.01745329;
	return f / norm;
}

float3 ciPhase( float cosT, float halo )
{
	float th = degrees( acos( clamp( cosT, -1.0, 1.0 ) ) );
	float sm = kCiForwardShare * ciHG( kCiGForward, cosT ) + ( 1.0 - kCiForwardShare ) * ciHG( kCiGBody, cosT );
	return ( 1.0 - halo ) * sm + halo * ciHaloLobe( th );
}

float ciFade( float n, float feature, float fp ) { return lerp( 0.5, n, saturate( 1.5 - fp / feature ) ); }

// CirrusSheet.hlsli CiTau: the sheet's optical depth straight through it at world xy (m); fp the footprint (m)
float ciTau( float2 xy, float fp )
{
	float2 wd = cvCi1.xy;
	float u0 = dot( xy, wd ), v = dot( xy, float2( -wd.y, wd.x ) );
	float u = u0 + cvCi1.z, us = u0 + cvCi1.w;
	float cover = cvCi0.x;
	float3 w = ciWeights( cvCi0.y );
	// where the sheet lies: patches tens of km across, on the slower field so they evolve
	float patch = ciField( float2( us / 24000.0, v / 24000.0 ), 4, 2 );
	// hooks and bends: the strands' cross-wind position warped along their length
	float2 dw = float2( ciField( float2( u / 6000.0, v / 3000.0 ), 16, 2 ),
		ciField( float2( u / 6000.0, v / 3000.0 + 517.3 ), 16, 2 ) ) - 0.5;
	float vb = v + 2600.0 * dw.x + 1200.0 * dw.y;
	// cirrus: long strands (along 24..3 km, across 1.5 km..190 m) and fine fibres over them
	float strands = ciFade( ciField( float2( us / 24000.0, vb / 1500.0 ), 4, 4 ), 250.0, fp );
	float fibres = ciFade( ciField( float2( u / 6000.0, vb / 375.0 + 211.9 ), 16, 3 ), 60.0, fp );
	float fib = 0.65 * strands + 0.35 * fibres;
	float lift = 0.9 * ( patch - 0.5 );
	float tau = 0.0;
	[branch] if ( w.y > 0.0 ) {
		float d = saturate( ( fib + lift - ( 1.0 - cover ) ) / 0.2 );
		tau += w.y * 0.45 * d * d * ( 3.0 - 2.0 * d );
	}
	// cirrocumulus: puffs ~600 m in rows across the wind (1.2 km apart)
	[branch] if ( w.x > 0.0 ) {
		float rows = 0.5 + 0.5 * cos( 6.2831853 * ( u + 500.0 * dw.x ) / 1200.0 );
		float puffs = ciField( float2( u / 600.0, vb / 600.0 + 733.1 ), 160, 2 );
		float cc = ciFade( puffs * ( 0.35 + 0.65 * rows ), 300.0, fp );
		float d = saturate( ( cc + lift - ( 1.0 - cover ) ) / 0.15 );
		tau += w.x * 0.30 * d * d * ( 3.0 - 2.0 * d );
	}
	// cirrostratus: a nearly even veil with a faint grain of the strands
	[branch] if ( w.z > 0.0 ) {
		float veil = 0.72 + 0.28 * strands;
		float d = saturate( ( veil + 0.7 * lift - ( 1.0 - cover ) ) / 0.35 );
		tau += w.z * 0.3 * d;
	}
	return tau;
}

/* CirrusSheet.hlsli CiSheet: the sheet along the world direction d; S light toward the camera (the air between applied),
 * A its opacity over the sky behind it: (1 - T) x the share of the sky's light from beyond the sheet along this ray, so
 * the in-scatter between the camera and the sheet (already in the sky this pass blends over) is kept, not greyed */
bool ciSheet( float3 d, out float3 S, out float A )
{
	S = (float3)( 0.0 );
	A = 0.0;
	float T = 1.0;
	float h0 = max( cvCamKm.z * 1000.0, 1.0 ), alt = cvCi0.z;
	float b = ( kCiR + h0 ) * d.z;
	float c = ( h0 - alt ) * ( 2.0 * kCiR + h0 + alt );
	if ( c >= 0.0 )
		return false;	// at or above the sheet
	float muH = -sqrt( h0 * ( 2.0 * kCiR + h0 ) ) / ( kCiR + h0 );
	if ( d.z < muH )
		return false;	// the ground first
	float s = sqrt( b * b - c );
	float t = b > 0.0 ? -c / ( b + s ) : s - b;
	float3 p = d * t;
	float3 up = normalize( float3( p.xy, kCiR + h0 + p.z ) );
	float muV = max( dot( d, up ), 0.0 );
	float fp = t * cvCi2.w / max( muV, 0.03 );
	float tauV = ciTau( cvCamKm.xy * 1000.0 + p.xy, fp );
	if ( tauV <= 1e-4 )
		return false;
	T = exp( -tauV / max( muV, 0.06 ) );
	float halo = dot( ciWeights( cvCi0.y ), float3( 0.0, 0.015, 0.05 ) );
	float ms = 0.6 * min( tauV, 2.0 ) / 12.5663706;	// the veil's diffuse light, per unit irradiance
	float mus = dot( up, cvCi2.xyz );
	float3 src = cvCiE.rgb * ( ciPhase( dot( d, cvCi2.xyz ), halo ) * exp( -0.5 * tauV / max( abs( mus ), 0.05 ) ) + ms );
	src += cvCiL.rgb;	// sky light from above, the lit air and ground below
	// Wave 282B: the layers' tone compression (VcSource step 7, knee 1.6 as the march's cvKnee) against the sky light at
	// the clouds, cvCiTz.w = lum(cvAmb); 0 = off (WW_CLOUDVOL_RED=notone)
	if ( cvCiTz.w > 0.0 ) {
		float x = dot( src, float3( 0.2126, 0.7152, 0.0722 ) ) / cvCiTz.w;
		if ( x > 1.6 )
			src *= 1.6 * ( 1.0 + log( x / 1.6 ) ) / x;
	}
	// the air between the camera and the sheet: the zenith transmittance over the slant path's airmass
	float3 tair = pow( max( cvCiTz.rgb, (float3)( 1e-6 ) ), (float3)( t / max( alt - h0, 1.0 ) ) );
	S = max( src, (float3)( 0.0 ) ) * ( 1.0 - T ) * tair;
	/* the sky behind: only the share of its light from beyond the sheet is hidden, the air in front stays in the sky this
	 * pass blends over. Single scattering of an even source along the ray: the slant optical depth in front tf (zenith
	 * cvCiE.w x the airmass to the sheet) and beyond tb (zenith cvCiL.w over the ray's cosine at the sheet): the share is
	 * e^-tf (1 - e^-tb) / (1 - e^-(tf + tb)), ~0.3 at the zenith, ~0.02 along the horizon (the far light is dimmed) */
	float tf = cvCiE.w * t / max( alt - h0, 1.0 );
	float tb = cvCiL.w / max( muV, 0.05 );
	float share = exp( -tf ) * ( 1.0 - exp( -tb ) ) / max( 1.0 - exp( -( tf + tb ) ), 1e-5 );
	A = ( 1.0 - T ) * saturate( share );
	return true;
}

/* Wave 280C, the Fusion Shaders composite's VcTap / VcCompatible: the history texel q was marched to the scene distance
 * at its centre (cloud_march: cvScene at (q + 0.5) / size), so a texel whose scene distance differs from this pixel's d
 * (|a - b| >= 0.1 min(a, b) + 20 m) holds another surface's clouds (the sky's behind a twig, or a wall's few metres) */
bool cvTapOk( int2 q, int2 hs, float d, out float4 c, out float e )
{
	q = clamp( q, (int2)( 0 ), hs - 1 );
	c = cvHist.Load( int3( q, 0 ) );
	float2 quv = ( float2( q ) + 0.5 ) / float2( hs );
	float z = cvScene.SampleLevel( _cvScene_sampler, quv, 0 ).r;
	float2 ndc = quv * 2.0 - 1.0;
	float3 v = float3( ( ndc.x + cvProj.z ) / cvProj.x, ( ndc.y + cvProj.w ) / cvProj.y, -1.0 );
	float ts = z <= 1e-6 ? 1e9 : length( v ) * cvSceneZ.y / max( z + cvSceneZ.x, 1e-7 ) * cvSceneZ.z;
	e = abs( ts - d );
	return e < 0.1 * min( ts, d ) + 0.02;
}

// VcBilinearTap: a bilinear of the history at hpos (texels) that drops depth-incompatible texels; returns the weight
float cvBilinearOk( float2 hpos, int2 hs, float d, out float4 S )
{
	int2 h0 = int2( floor( hpos ) );
	float2 f = hpos - float2( h0 );
	S = (float4)( 0.0 );
	float w = 0.0;
	[unroll] for ( int b = 0; b < 2; b++ ) {
		[unroll] for ( int a = 0; a < 2; a++ ) {
			float4 c;
			float e;
			if ( cvTapOk( h0 + int2( a, b ), hs, d, c, e ) ) {
				float wt = ( a == 0 ? 1.0 - f.x : f.x ) * ( b == 0 ? 1.0 - f.y : f.y ) + 1e-5;
				S += c * wt;
				w += wt;
			}
		}
	}
	return w;
}

void frag_main()
{
	float2 uv = ( gl_FragCoord.xy - cvRect.xy ) * cvRect.zw;
	const bool overScene = cvFront >= 1 && cvSceneZ.w > 0.5;
	float tScene = 1e9;
	if ( overScene ) {
		float z = cvScene.Sample( _cvScene_sampler, uv ).r;
		if ( z <= 1e-6 )
			discard;
		float2 ndc = uv * 2.0 - 1.0;
		float3 v = float3( ( ndc.x + cvProj.z ) / cvProj.x, ( ndc.y + cvProj.w ) / cvProj.y, -1.0 );
		tScene = length( v ) * cvSceneZ.y / max( z + cvSceneZ.x, 1e-7 ) * cvSceneZ.z;
		int2 hs = textureSize( cvHistDepth, 0 );
		float dm = cvHistDepth.Load( int3(clamp( int2( uv * float2( hs ) ), (int2)( 0 ), hs - 1 ), 0) ).r;
		if ( dm >= tScene )
			discard;
	}
	int2 hsz = textureSize( cvHist, 0 );
	float4 h = (float4)( 0.0 );
	bool f3 = true;
	const bool tapDepth = overScene && cvSceneZ.w < 1.5;	// w 2: the red control, the taps as before 280C
	/* Wave 280C, Fusion's steps 2-3 over the scene: the 2 x 2 around the pixel, each texel weighted by its depth match
	 * exp(-e / (0.05 d + 1 m)); a geometry pixel with any incompatible texel is on a depth edge and takes the nearest-depth
	 * texel as it is (no smoothing across the silhouette: no sky clouds bled onto a near rock's rim) */
	if ( tapDepth ) {
		float2 hpos = uv * float2( hsz ) - 0.5;
		int2 h0 = int2( floor( hpos ) );
		float2 f = hpos - float2( h0 );
		float4 S = (float4)( 0.0 ), nearC = float4( 0.0, 0.0, 0.0, 1.0 );
		float w = 0.0, nearE = 1e30;
		bool edge = false;
		[unroll] for ( int b = 0; b < 2; b++ ) {
			[unroll] for ( int a = 0; a < 2; a++ ) {
				float4 c;
				float e;
				bool ok = cvTapOk( h0 + int2( a, b ), hsz, tScene, c, e );
				if ( e < nearE ) {
					nearE = e;
					nearC = c;
				}
				if ( ok ) {
					float wt = ( a == 0 ? 1.0 - f.x : f.x ) * ( b == 0 ? 1.0 - f.y : f.y ) * exp( -e / ( 0.05 * tScene + 0.001 ) ) + 1e-4;
					S += c * wt;
					w += wt;
				} else {
					edge = true;
				}
			}
		}
		if ( edge || w <= 1e-4 ) {
			h = nearC;
			f3 = false;
		} else {
			h = S / w;
		}
	}
	/* Wave 280A, the Fusion Shaders composite's step 4 (VolumetricCloudsCompositePS.hlsl F3): the history is a quarter
	 * (High) or half (Ultra) of the frame, and one bilinear read of it showed its texel grid as facets on every cloud
	 * edge. Four bilinear reads on a cross turned per pixel (interleaved gradient noise in place of Fusion's blue noise
	 * tile), radius lerp(1.25, 0.5, D / 8 km) history texels: near clouds smooth, far edges kept sharp. Over the scene
	 * (280C) each read keeps only its depth-compatible texels, and a read with none is left out. */
	if ( f3 ) {
		float2 inv = 1.0 / float2( hsz );
		float4 qd = cvHistDepth.GatherRed( _cvHistDepth_sampler, uv );
		float dk = min( min( qd.x, qd.y ), min( qd.z, qd.w ) );	// km; 1e4 where no cloud
		float radius = lerp( 1.25, 0.5, saturate( dk / 8.0 ) );
		float ign = frac( 52.9829189 * frac( dot( gl_FragCoord.xy, float2( 0.06711056, 0.00583715 ) ) ) );
		float ang = ign * 1.5707963;
		float4 S4 = (float4)( 0.0 );
		float n4 = 0.0;
		[unroll] for ( int k = 0; k < 4; k++ ) {
			float t = ang + float( k ) * 1.5707963;
			float2 o = radius * float2( cos( t ), sin( t ) );
			if ( tapDepth ) {
				float4 c;
				float wt = cvBilinearOk( uv * float2( hsz ) - 0.5 + o, hsz, tScene, c );
				if ( wt > 1e-4 ) {
					S4 += c / wt;
					n4 += 1.0;
				}
			} else {
				S4 += cvHist.SampleLevel( _cvHist_sampler, uv + o * inv, 0 );
				n4 += 1.0;
			}
		}
		if ( n4 > 0.0 )
			h = S4 / n4;
	}
	float a = clamp( 1.0 - h.a, 0.0, 1.0 );
	/* Wave 317t: no horizon fade here (279E's smoothstep( 0, 0.045, d.z )): it wiped the deck off the last 2.6 degrees over
	 * the horizon, a white strip of clear sky under Rain, and every cloud below eye level from above the deck. The march
	 * fades the rays under the planet's limb instead (cvLimb) */
	{
		float2 ndcH = uv * 2.0 - 1.0;
		float3 dRay = normalize( mul( float3( ( ndcH.x + cvProj.z ) / cvProj.x, ( ndcH.y + cvProj.w ) / cvProj.y, -1.0 ), cvCam ) );
		/* Wave 280B: the high ice sheet behind the volume (Fusion Shaders VolumetricCloudsCompositePS.hlsl: cl.rgb +=
		 * T_vol x S_sheet), in the sky backdrop pass only (no scene depth: the sheet is behind anything drawn) */
		if ( cvCi0.w > 0.5 && cvSceneZ.w < 0.5 && cvFront == 2 ) {
			float3 Sc;
			float Ac;
			if ( ciSheet( dRay, Sc, Ac ) ) {
				float Tv = 1.0 - a;
				h.rgb += Tv * Sc;
				a = 1.0 - Tv * ( 1.0 - Ac );
			}
		}
	}
	if ( a <= 1e-4 )
		discard;
	if ( cvLtOn != 0 )
		h.rgb += cvLtLight( uv, a );
	fragColor = cvFront == 2 ? float4( max( h.rgb, (float3)( 0.0 ) ), a ) : float4( studioOutput( h.rgb / a ), a );
}

struct SPIRV_Cross_Input
{
    float4 gl_FragCoord : SV_Position;
};

struct SPIRV_Cross_Output
{
    float4 fragColor : SV_Target0;
};

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    gl_FragCoord = stage_input.gl_FragCoord;
    gl_FragCoord.w = 1.0 / gl_FragCoord.w;
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.fragColor = fragColor;
    return stage_output;
}
