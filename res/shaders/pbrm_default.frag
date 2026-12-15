#version 410 core

#include "uniforms.glsl"
#include "lookdev_fog.glsl"
#ifdef WW_SUNSHADOW
#include "ww_sunshadow.glsl"
#endif
#ifdef WW_CELLLIGHTS
#define WW_CELL_PBR 1
#ifndef WW_CELL_GI_MARCH_COPIES	// red (tests/spells/pbrm_headroom.sh): a march copy per call site, the old shader
#define WW_CELL_GI_MARCH_ONCE 1	// lane PBRMCSMHEADROOM: the march (PRT red + march red) once a fragment, as fo4_default
#endif
#define CELL_GI_ONEREAD 1	// DDGIREADPERF1: one volume read site (cellGiFirst in main, cell_lights.glsl)
#define CELL_RESTIR_MISS_PIXEL 1	// MODULES1 R7 item 2: a surface off the traced depth takes the pixel's shadow ratio (cellShadowF)
#include "cell_lights.glsl"
#include "cell_ao.glsl"
#include "cell_ssr.glsl"
#include "cell_grass.glsl"
// lane WATERWETBAKE1: the land side of the shore plane; WATERLOOK1 step 13: the Wet shore band on it
#include "land_shore.glsl"
#include "land_wet.glsl"
// lane WATERLOOK1 step 14: the Wave run-up row reads the baked water's bodies and wave heights too
#include "water_info.glsl"
#include "water_shore.glsl"
#include "land_swash.glsl"
#include "rain_wet.glsl"
#define WW_CELL_FOGGED cellOn	// a cell-lit draw is fogged before its imagespace
uniform sampler2D CellSpecMap;	// a legacy material's specular map (R scale, G smoothness), for the cube term
uniform vec4 landLod;	// lane LANDSPEC2: as fo4_default.frag (src/features/far-ground/landlodspec.h), for ground with a .pbrm
uniform vec4 landLodK;
#else
#define WW_CELL_FOGGED false
#endif

// PBRM (PBR Material Editor) metallic/roughness path: the FO4CS runtime BRDF (truepbr_brdf.hlsli) with the v6
// specular, evaluated from one resolved surface (evalSurface). GGX + height-correlated Smith, Lazarov env DFG with
// multiscatter, Burley or EON diffuse, OpenPBR v1.1.1 specular weight; tint/emission/opacity follow the editor.

uniform sampler2D BaseMap;      // sRGB RGB, A opacity
uniform sampler2D NormalMap;    // linear RG (+B height, A curvature)
uniform sampler2D RmaosMap;     // R rough, G metal, B AO, A dielectric F0/porosity
uniform sampler2D EmissiveMap;  // sRGB RGB, A intensity mask
uniform sampler2D SpecColorMap; // v6: sRGB RGB specular tint (bit 25), A = IOR / iorMax (bit 30)
uniform sampler2D TintMaskMap;  // linear RGBA: the four tint masks (special layer 0)
uniform samplerCube CubeMap;

// Constants stand in wherever the corresponding channel is overridden. These
// mirror the reader's resolved values (src/io/pbrmfile.h).
uniform vec3 pbrBaseColor;
uniform float pbrOpacity;
#ifdef WW_CELLLIGHTS
flat in vec2 farLadder;	// lane LODLIVE1: the LOD coloration's band (fo4_default.vert)
#endif
uniform float pbrRoughness;
uniform float pbrMetallic;
uniform float pbrAo;
uniform float pbrF0;            // the untinted F0 of a weight-1 surface (v6 IorF0(ior), v4/v5 min(f0, .16))
uniform bool pbrSpecV6;         // bit 7 is the specular WEIGHT map (v6), not an F0 map (v4/v5)
uniform float pbrSpecWeight;    // v6 specularWeight (1 for v4/v5)
uniform vec3 pbrSpecTint;       // the constant specular colour, linear (white = none)
uniform float pbrIorMax;        // the IOR map's ceiling
uniform float pbrDiffuseRoughness;	// EON above 0
uniform float pbrNormalStrength;
uniform bool hasHlodBentNormalBA;	// Wave 144A: unified .pbrm HLOD BC7 _n.ba carries ray-traced tangent-space bent normal
uniform vec3 pbrEmissiveColor;		// raw sRGB as authored; decoded pow 2.2 here (the editor's)
uniform float pbrEmissiveIntensity;	// luminance / 100
uniform float pbrEmissiveMask;		// the constant A mask
uniform bool pbrEmissiveMapColor;	// the map's RGB replaces the constant (!overrideColor)
uniform bool pbrEmissiveMapMask;	// the map's A replaces the constant mask (!overrideMask)

// Tint masks: the editor's special layer 0 (ED:2310-2316)
uniform bool pbrTintEnabled;
uniform int pbrTintUseTex;			// bit c: mask c comes from TintMaskMap
uniform vec4 pbrTintMasks;			// the constant masks
uniform vec3 pbrTintColors[4];		// raw sRGB (Q13: the editor does not decode them)
uniform int pbrTintMode;			// 0 Normalize, 1 Add, 2 Priority RGBA

// Composition: -1 = the NIF alpha property (derived/legacy shapes);
// 0 Opaque, 1 Alpha Test, 2 Alpha Blend, 3 Premultiplied, 4 Additive, 5 Multiply,
// 6 Physical Transmission, 7 Water (6/7 blend like 2 until the merge)
uniform int pbrComposition;
uniform float pbrGlobalOpacity;
uniform float pbrAlphaThreshold;
uniform bool pbrAlphaConst;			// alphaSource "Constant"

// Feature bits, matching PbrmMaterial::Feature so the shader never guesses which
// channels are real. Bit set = sample the texture; clear = use the constant.
uniform int pbrFeatures;
#define F_BASECOLOR   1
#define F_NORMAL      2
#define F_HEIGHTBLUE  4
#define F_RMAOS       8
#define F_ROUGHNESS   16
#define F_METALLIC    32
#define F_AO          64
#define F_F0          128
#define F_EMISSIVE    256
#define F_OPACITY     2048
#define F_SPECCOLOR   0x2000000	// bit 25: the spec map's RGB is the tint
#define F_SPECIOR     0x40000000	// bit 30: the spec map's A x iorMax is the IOR

uniform bool hasCubeMap;
uniform float envReflection;

// Scene lighting. Only this program reads these, so the
// legacy programs cannot move. sceneMode 0 = Legacy, 1 = Studio, 2 = Lookdev (Studio + the weather DALC).
uniform int sceneMode;
uniform float sceneExposure;		// 2^EV, Studio only
uniform int viewTransform;			// 0 Standard (clamp + sRGB), 1 AgX, 2 Khronos PBR Neutral
uniform bool baseIsSrgbTex;			// the bound base texture is sRGB-tagged: GL already decoded it
uniform bool emissiveIsSrgbTex;
uniform bool specIsSrgbTex;
uniform bool hasStudioCube;
uniform samplerCube StudioCube;		// SFCubeMapCache GGX-prefiltered specular cube (Studio)
uniform samplerCube IrradianceMap;	// its 32 px diffuse cube (Studio)
uniform float studioProbe;			// >= 0: replace the lit result by this linear value (debug output)
uniform vec3 lookdevDalc[6];		// Lookdev (sceneMode 2): DALC ambient, linear, X+ X- Y+ Y- Z+ Z-
uniform bool lookdevDalcFlip;		// debug "dalcflip": the other axis-sign convention
uniform float studioSun;			// WW_STUDIO_SUN: the Studio/Lookdev sun scale (0 = the white furnace)
uniform int r3Term;					// WW_R3_TERM: 0 all, 1 diffuse only, 2 specular only
uniform int r3Red;					// WW_R3_RED: 1 noms, 2 nosplit, 4 fo4csweight, 8 notint, 16 f90scaled, 32 lambert
uniform int r4Red;					// WW_R4_RED: 1 nodiv, 2 emitmul, 4 notintmask, 8 emitraw, 16 nocomp

uniform float alpha;
uniform int alphaFlags;
uniform bool landSplat;		// vertex alpha = this blended-ground pass's share
uniform int landSplatDbg;	// lane ALLON2: 0 edge guard, 1 red WW_TERRBLEND_RED=edgepass (no guard), 2 probe WW_TERRBLEND_PROBE=edge
uniform float alphaThreshold;

uniform vec2 uvScale;
uniform vec2 uvOffset;

in vec3 LightDir;
in vec3 ViewDir;
in vec2 texCoord;

flat in vec4 A;
in vec4 C;
in float rawVertexAlpha;	// the vertex color's own alpha (fo4_default.vert)
in float wwFarSkyVis;	// MODULES1 10c: a far draw's baked sky factor (fo4_default.vert), 1 elsewhere
in float wwFarAo;	// MODULES1 10c: a far draw's baked AO (fo4_default.vert farVcAo), 1 elsewhere
flat in vec4 D;

in mat3 btnMatrix;
flat in mat3 reflMatrix;

layout ( location = 0 ) out vec4 fragColor;
#ifdef WW_CELLLIGHTS
// lane SSGI2: the scene pass's second target, the emitted share alone (the bounce's emissive cast; 0 elsewhere)
layout ( location = 1 ) out vec4 cellEmitOut;
#endif

#ifndef M_PI
	#define M_PI 3.1415926535897932384626433832795
#endif

vec3 ViewDir_norm = normalize( ViewDir );
mat3 btnMatrix_norm = mat3( normalize( btnMatrix[0] ), normalize( btnMatrix[1] ), normalize( btnMatrix[2] ) );

bool hasFeature( int bit ) { return ( pbrFeatures & bit ) != 0; }

float pow5( float x )
{
	float x2 = x * x;
	return x2 * x2 * x;
}

vec3 fresnelSchlick( float c, vec3 F0 )
{
	return F0 + ( vec3( 1.0 ) - F0 ) * pow5( clamp( 1.0 - c, 0.0, 1.0 ) );
}

// OpenPBR F82 conductor Fresnel (the editor's, materialpreviewwidget.cpp:1789):
// Schlick bent so the 82-degree reflectance is tint x Schlick(82); tint 1 = Schlick.
vec3 fresnelF82( float mu, vec3 f0, vec3 tint )
{
	const float mb = 1.0 / 7.0;
	vec3 fs = fresnelSchlick( mu, f0 );
	vec3 fsb = fresnelSchlick( mb, f0 );
	vec3 b = fsb * ( vec3( 1.0 ) - tint ) / ( mb * pow( 1.0 - mb, 6.0 ) );
	return clamp( fs - b * mu * pow( 1.0 - mu, 6.0 ), 0.0, 1.0 );
}

// Lazarov's analytic environment DFG (FO4CS truepbr_brdf.hlsli:90-93), perceptual
// roughness: env specular = F0 * x + y. No LUT texture.
vec2 dfgLazarov( float NdotV, float r )
{
	vec4 rr = r * vec4( -1.0, -0.0275, -0.572, 0.022 ) + vec4( 1.0, 0.0425, 1.04, -0.04 );
	float a004 = min( rr.x * rr.x, exp2( -9.28 * NdotV ) ) * rr.x + rr.y;
	return vec2( -1.04, 1.04 ) * a004 + rr.zw;
}

// EON directional albedo (Portsmouth-Kutz-Hill 2024 fit; the editor's eonAlbedo)
float eonAlbedo( float mu, float r )
{
	float mc = 1.0 - mu, mc2 = mc * mc;
	float g = 0.0571085289 * mc + 0.491881867 * mc2 + ( -0.332181442 * mc + 0.0714429953 * mc2 ) * mc2;
	return ( 1.0 + r * g ) / ( 1.0 + 0.287861 * r );
}

vec3 srgbToLinear( vec3 c )
{
	return mix( c / 12.92, pow( ( c + 0.055 ) / 1.055, vec3( 2.4 ) ), step( vec3( 0.04045 ), c ) );
}

// the sRGB OETF: the encode is here, never GL_FRAMEBUFFER_SRGB
vec3 linearToSrgb( vec3 c )
{
	c = clamp( c, 0.0, 1.0 );
	return mix( c * 12.92, 1.055 * pow( c, vec3( 1.0 / 2.4 ) ) - 0.055, step( vec3( 0.0031308 ), c ) );
}

// AgX, Benjamin Wrensch's minimal fit (sRGB display out, the "base" look)
vec3 agxContrast( vec3 x )
{
	vec3 x2 = x * x;
	vec3 x4 = x2 * x2;
	return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

vec3 agxDisplay( vec3 c )
{
	const mat3 agxMat = mat3( 0.842479062253094, 0.0423282422610123, 0.0423756549057051,
	                          0.0784335999999992, 0.878468636469772, 0.0784336,
	                          0.0792237451477643, 0.0791661274605434, 0.879142973793104 );
	const mat3 agxMatInv = mat3( 1.19687900512017, -0.0528968517574562, -0.0529716355144438,
	                             -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
	                             -0.0990297440797205, -0.0989611768448433, 1.15107367264116 );
	const float minEv = -12.47393;
	const float maxEv = 4.026069;
	c = agxMat * max( c, vec3( 1e-10 ) );
	c = clamp( log2( c ), minEv, maxEv );
	c = ( c - minEv ) / ( maxEv - minEv );
	c = agxContrast( c );
	return clamp( agxMatInv * c, 0.0, 1.0 );
}

// Khronos PBR Neutral (linear in, linear out)
vec3 pbrNeutral( vec3 color )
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
	return mix( color, vec3( newPeak ), g );
}

vec3 studioOutput( vec3 c )
{
	c = max( c, vec3( 0.0 ) ) * sceneExposure;
	if ( viewTransform == 1 )
		return agxDisplay( c );
	if ( viewTransform == 2 )
		return linearToSrgb( pbrNeutral( c ) );
	return linearToSrgb( c );	// Standard = "tonemap None"
}

// Same Hable/Uncharted curve as the FO4 path, so PBRM and BGSM materials in one scene tonemap identically.
vec3 tonemap( vec3 x )
{
	float a = 0.15;
	float b = 0.50;
	float c = 0.10;
	float d = 0.20;
	float e = 0.02;
	float f = 0.30;

	vec3 z = x * x * D.a * ( A.a * 4.22978723 );
	z = ( z * ( a * z + b * c ) + d * e ) / ( z * ( a * z + b ) + d * f ) - e / f;
	return sqrt( z / ( A.a * 0.93333333 ) );
}

/* ---- the resolved surface (evalSurface) ---- */
struct Surface
{
	vec3 base;			// linear base colour
	vec3 N;				// view-space shading normal
	float rough;		// perceptual roughness, floored
	float metal;
	float ao;
	float weight;		// dielectric specular weight
	vec3 f0d;			// tint x F0_ior: the dielectric F0 at weight 1
	vec3 tint;			// the specular colour (the F82 edge tint of metals)
	float diffRough;	// EON roughness, 0 = Burley
};

/* The specular weight, OpenPBR v1.1.1: F0' = clamp( w F0(ior) ), and the dielectric Fresnel is that of
 * ior' = (1 + sqrt F0') / (1 - sqrt F0'). F90' = sat( 50 F0' ) keeps the grazing rise yet reaches 0 at weight 0.
 * Debug: "fo4csweight" = F90 = 1 at every weight, "f90scaled" = w x Schlick. */
vec3 dielF0( Surface s ) { return clamp( s.weight * s.f0d, 0.0, 1.0 ); }
vec3 dielF90( Surface s )
{
	if ( ( r3Red & 4 ) != 0 )
		return vec3( 1.0 );
	return clamp( 50.0 * dielF0( s ), 0.0, 1.0 );
}

// The whole specular Fresnel of the surface at cosine c
vec3 surfaceF( Surface s, float c )
{
	vec3 fd;
	if ( ( r3Red & 16 ) != 0 ) {
		fd = s.weight * fresnelSchlick( c, s.f0d );
	} else {
		vec3 F0 = dielF0( s );
		fd = F0 + ( dielF90( s ) - F0 ) * pow5( clamp( 1.0 - c, 0.0, 1.0 ) );
	}
	// metals: the weight scales the F82 conductor Fresnel (the specular colour is its edge tint)
	return mix( fd, s.weight * fresnelF82( c, s.base, s.tint ), s.metal );
}

// The specular F0 the multiscatter term takes (FO4CS: lerp(F0_diel, base, metal))
vec3 surfaceF0( Surface s )
{
	return mix( s.weight * s.f0d, s.weight * s.base, s.metal );
}

// Multiscatter energy compensation (FO4CS truepbr_brdf.hlsli:104-105). Debug "noms": 1.
vec3 multiScatter( Surface s, vec2 dfg )
{
	if ( ( r3Red & 1 ) != 0 )
		return vec3( 1.0 );
	float Ess = max( clamp( dfg.x + dfg.y, 0.0, 1.0 ), 0.05 );
	return vec3( 1.0 ) + clamp( surfaceF0( s ), 0.0, 1.0 ) * ( 1.0 / Ess - 1.0 );
}

// E_spec: the specular lobe's directional albedo, multiscatter included -- the env
// specular scale and the energy the indirect diffuse gives up
vec3 specAlbedo( Surface s, vec2 dfg, vec3 ms )
{
	// the split sum of Schlick( F0, F90 ) is F0 A + F90 B
	vec3 diel = ( ( r3Red & 16 ) != 0 ) ? s.weight * ( s.f0d * dfg.x + dfg.y ) : dielF0( s ) * dfg.x + dielF90( s ) * dfg.y;
	vec3 metl = s.weight * ( s.base * dfg.x + dfg.y * s.tint );	// the editor's F82 split-sum: B x tint
	return mix( diel, metl, s.metal ) * ms;
}

// One directional light: diffuse and specular BRDF x NoL (radiance per unit irradiance). Lane LIGHTPHYS1: the
// specular lobe takes Ls and roughness rS (an area light's representative point); the diffuse keeps L.
void directLightA( Surface s, vec3 L, vec3 Ls, float rS, vec3 V, vec3 ms, out vec3 dDiff, out vec3 dSpec )
{
	vec3 H = normalize( Ls + V );
	float NoL = clamp( dot( s.N, L ), 0.0, 1.0 );
	float NoLs = clamp( dot( s.N, Ls ), 0.0, 1.0 );
	float NoV = clamp( dot( s.N, V ), 1e-4, 1.0 );
	float NoH = clamp( dot( s.N, H ), 0.0, 1.0 );
	float VoH = clamp( dot( V, H ), 0.0, 1.0 );
	float LoH = clamp( dot( L, H ), 0.0, 1.0 );

	float alpha = rS * rS;
	float a2 = alpha * alpha;
	float d = max( NoH * NoH * ( a2 - 1.0 ) + 1.0, 1e-4 );
	float D = a2 / ( M_PI * d * d );
	float lambdaV = NoLs * sqrt( NoV * NoV * ( 1.0 - a2 ) + a2 );
	float lambdaL = NoV * sqrt( NoLs * NoLs * ( 1.0 - a2 ) + a2 );
	float Vis = 0.5 / max( lambdaV + lambdaL, 1e-4 );
	vec3 F = surfaceF( s, VoH );
	dSpec = D * Vis * F * ms * NoLs;

	vec3 rho = ( 1.0 - s.metal ) * s.base;
	vec3 keep = clamp( vec3( 1.0 ) - F, 0.0, 1.0 );
	if ( s.diffRough > 0.0 ) {
		// EON (OpenPBR base_diffuse_roughness; the editor's lines 2683-2689)
		float dr = s.diffRough, AF = 1.0 / ( 1.0 + 0.287861 * dr );
		float sON = dot( L, V ) - NoL * NoV;
		float stinv = sON > 0.0 ? sON / max( max( NoL, NoV ), 0.001 ) : sON;
		vec3 fss = rho / M_PI * AF * ( 1.0 + dr * stinv );
		float EFo = eonAlbedo( NoV, dr ), EFi = eonAlbedo( NoL, dr ), avgEF = AF * ( 1.0 + 0.072488 * dr );
		vec3 rhoMs = rho * rho * avgEF / max( vec3( 1.0 ) - rho * ( 1.0 - avgEF ), vec3( 0.001 ) );
		vec3 fms = rhoMs / M_PI * max( 0.01, 1.0 - EFo ) * max( 0.01, 1.0 - EFi ) / max( 0.01, 1.0 - avgEF );
		dDiff = keep * ( fss + fms ) * NoL;
	} else {
		// Burley, the game's (FO4CS truepbr_brdf.hlsli:57-66), with the specular energy removed.
		// Debug "lambert": fd = 1.
		float f90 = 0.5 + 2.0 * s.rough * LoH * LoH;
		float fd = ( 1.0 + ( f90 - 1.0 ) * pow5( 1.0 - NoL ) ) * ( 1.0 + ( f90 - 1.0 ) * pow5( 1.0 - NoV ) );
		if ( ( r3Red & 32 ) != 0 )
			fd = 1.0;
		dDiff = keep * rho / M_PI * fd * NoL;
	}
}

void directLight( Surface s, vec3 L, vec3 V, vec3 ms, out vec3 dDiff, out vec3 dSpec )
{
	directLightA( s, L, L, s.rough, V, ms, dDiff, dSpec );
}

void main()
{
#ifdef WW_CELLLIGHTS
	cellEmitOut = vec4( 0.0 );
#endif
	vec2 offset = texCoord.st * uvScale + uvOffset;

	// --- base color / opacity ---
	vec3 base = pbrBaseColor;
	float op = pbrOpacity;
	if ( hasFeature( F_BASECOLOR ) ) {
		vec4 bc = texture( BaseMap, offset );
		// decoded as sRGB whatever the DXGI tag says: an sRGB-tagged
		// texture arrives decoded by GL, an UNORM one is decoded here
		base = ( baseIsSrgbTex ? bc.rgb : srgbToLinear( bc.rgb ) ) * pbrBaseColor;
		// Alpha is coverage only when the material says so: legacy diffuse alpha is often zero or unrelated.
		if ( hasFeature( F_OPACITY ) )
			op = ( pbrComposition >= 0 ) ? bc.a : bc.a * pbrOpacity;	// the editor's baseAlpha replaces (ED:2258)
	}

	// --- tint masks (ED:2310-2316, verbatim) ---
	if ( pbrTintEnabled && ( r4Red & 4 ) == 0 ) {
		vec4 masks = pbrTintMasks;
		if ( pbrTintUseTex != 0 ) {
			vec4 tm = texture( TintMaskMap, offset );
			if ( ( pbrTintUseTex & 1 ) != 0 ) masks.r = tm.r;
			if ( ( pbrTintUseTex & 2 ) != 0 ) masks.g = tm.g;
			if ( ( pbrTintUseTex & 4 ) != 0 ) masks.b = tm.b;
			if ( ( pbrTintUseTex & 8 ) != 0 ) masks.a = tm.a;
		}
		float total = dot( masks, vec4( 1.0 ) );
		if ( pbrTintMode == 0 && total > 1.0 && ( r4Red & 1 ) == 0 )
			masks /= total;
		else if ( pbrTintMode == 2 )
			masks = vec4( masks.r, masks.g * ( 1.0 - masks.r ), masks.b * ( 1.0 - masks.r ) * ( 1.0 - masks.g ),
				masks.a * ( 1.0 - masks.r ) * ( 1.0 - masks.g ) * ( 1.0 - masks.b ) );
		vec3 tintMix = max( vec3( 0.0 ), vec3( 1.0 - dot( masks, vec4( 1.0 ) ) ) + pbrTintColors[0] * masks.r
			+ pbrTintColors[1] * masks.g + pbrTintColors[2] * masks.b + pbrTintColors[3] * masks.a );
		base *= tintMix;
	}
	base *= C.rgb;

	vec4 color = vec4( base, 1.0 );
	if ( pbrComposition >= 0 && ( r4Red & 16 ) == 0 ) {
		// the .pbrm composition (ED:2282-2283, 2336-2337); vertex alpha is not read (the editor's)
		float opacity = ( pbrAlphaConst ? 1.0 : op ) * pbrGlobalOpacity;
		if ( pbrComposition == 0 )
			opacity = 1.0;
		else if ( pbrComposition == 1 ) {
			if ( opacity < pbrAlphaThreshold )
				discard;
			opacity = 1.0;
		}
		color.a = opacity;
#ifdef WW_CELLLIGHTS
		if ( wwGrassFadeK( ViewDir ) <= 0.0 )	// a composed grass material past its fade
			discard;
#endif
	} else if ( alphaFlags > 0 ) {
#ifdef WW_CELLLIGHTS
		float a = wwGrassVertexA( C.a ) * op * alpha;
		a *= wwGrassFadeK( ViewDir );	// exactly 1.0 on every non-grass shape
#else
		float a = C.a * op * alpha;
#endif
		int m = ( a < alphaThreshold ? 0x2B2B : ( a > alphaThreshold ? 0x7171 : 0x4D4D ) );
		if ( ( m & ( 1 << alphaFlags ) ) == 0 )
			discard;
		if ( ( alphaFlags & 8 ) != 0 )
			color.a = a;
	}

	// --- normal ---
	// (s*255 - 128)/127 like the game's unpack, Z rebuilt (B is
	// height when the material says so, never a normal component)
	vec3 normal = vec3( 0.0, 0.0, 1.0 );
	vec4 nm = vec4( 0.5, 0.5, 0.5, 0.5 );
	if ( hasFeature( F_NORMAL ) ) {
		nm = texture( NormalMap, offset );
		normal.rg = clamp( ( nm.rg * 255.0 - 128.0 ) / 127.0, -1.0, 1.0 ) * pbrNormalStrength;
		normal.b = sqrt( max( 1.0 - dot( normal.rg, normal.rg ), 0.0 ) );
	}
	// back faces: the GEOMETRIC normal flips before the tangent frame is applied
	mat3 tbn = btnMatrix_norm;
	if ( !gl_FrontFacing )
		tbn[2] = -tbn[2];

	// --- evalSurface ---
	Surface s;
	s.base = base;
	s.N = normalize( tbn * normal );
	vec3 bentNormalView = s.N;
	bool useBentNormal = false;
	if ( hasHlodBentNormalBA && hasFeature( F_NORMAL ) ) {
		vec2 bentXY = nm.ba * 2.0 - 1.0;
		float bentZ = sqrt( clamp( 1.0 - dot( bentXY, bentXY ), 0.0, 1.0 ) );
		bentNormalView = normalize( tbn * vec3( bentXY, bentZ ) );
		useBentNormal = true;
	}
#ifdef WW_CELLLIGHTS
	if ( cellOn && cellProbe == 20 && ( cellAoEarly == 1 || cellAoEarly == 4 ) ) {	// lane PERF1: the obscurance pass reads the normal and depth only
		fragColor = cellAoPassOut( s.N, -ViewDir );
		return;
	}
#endif
	s.rough = pbrRoughness;
	s.metal = pbrMetallic;
	s.ao = pbrAo;
	s.weight = pbrSpecWeight;
	float f0ior = pbrF0;
	if ( hasFeature( F_RMAOS ) ) {
		vec4 rm = texture( RmaosMap, offset );
		if ( hasFeature( F_ROUGHNESS ) ) s.rough = rm.r;
		if ( hasFeature( F_METALLIC ) )  s.metal = rm.g;
		if ( hasFeature( F_AO ) )        s.ao    = rm.b;
		// bit 7: v6 the specular weight map, v4/v5 the dielectric F0 (clamped 0.16);
		// the reader clears it when alpha carries porosity
		if ( hasFeature( F_F0 ) ) {
			if ( pbrSpecV6 )
				s.weight = rm.a;
			else
				f0ior = min( rm.a, 0.16 );
		}
	}
	// Wave 144A: fold directional horizon/sky alignment of baked HLOD bent normal (_n.ba) into ambient/IBL AO
	// (1:1 parity with Fusion Shaders deferred_prepass.hlsl Wave 141B).
	if ( useBentNormal ) {
		float bentAlign = clamp( dot( bentNormalView, s.N ), 0.0, 1.0 );
		float bentSky = clamp( ( envMapRotation * bentNormalView ).z * 0.5 + 0.5, 0.0, 1.0 );
		s.ao *= mix( 0.65, 1.0, bentAlign * mix( 0.75, 1.0, bentSky ) );
	}
	s.tint = pbrSpecTint;
	if ( hasFeature( F_SPECCOLOR ) || hasFeature( F_SPECIOR ) ) {
		vec4 sc = texture( SpecColorMap, offset );
		if ( hasFeature( F_SPECCOLOR ) )
			s.tint = specIsSrgbTex ? sc.rgb : srgbToLinear( sc.rgb );
		if ( hasFeature( F_SPECIOR ) ) {
			float ior = sc.a * pbrIorMax;
			float r = ( ior - 1.0 ) / ( ior + 1.0 );
			f0ior = min( r * r, 1.0 );
		}
	}
	if ( ( r3Red & 8 ) != 0 )
		s.tint = vec3( 1.0 );
	s.f0d = s.tint * f0ior;
	s.rough = clamp( s.rough, 0.035, 1.0 );	// the design's floor (FO4CS uses 0.045)
	s.metal = clamp( s.metal, 0.0, 1.0 );
	s.weight = clamp( s.weight, 0.0, 1.0 );
	s.diffRough = clamp( pbrDiffuseRoughness, 0.0, 1.0 );
#if defined( WW_CELLLIGHTS ) && !defined( WW_LANDSPEC_NONE )
	// lane LANDSPEC2: the LOD land spec law; gloss 0.22 taken as roughness 0.78
	float landLodV = landLod.x > 1.5 ? 1.0 : ( landLod.x > 0.5
		? 1.0 - clamp( ( landLodK.z - distance( cellWorldPos( -ViewDir ).xy, landLod.yz ) ) * landLodK.w, 0.0, 1.0 ) : 0.0 );
	/* lane LANDSPEC3: the roughness whose GGX lobe matches the legacy draw's Blinn-Phong power 2^(10 g + 1) at the
	 * LOD gloss g (alpha^2 = 2 / (n + 2), rough = sqrt(alpha)): 0.650 at 0.22, not 1 - g = 0.78 */
	s.rough = mix( s.rough, sqrt( sqrt( 2.0 / ( exp2( landLodK.x * 10.0 + 1.0 ) + 2.0 ) ) ), landLodV );
	s.weight = mix( s.weight, landLodK.y, landLodV );
#elif defined( WW_CELLLIGHTS )
	const float landLodV = 0.0;
#endif
#ifdef WW_CELLLIGHTS
	if ( cellOn && ( landWetOn || landSwashOn ) ) {	// lane WATERLOOK1 steps 13-14: the Wet shore and Wave run-up rows
		vec3 Pl = cellWorldPos( -ViewDir ), Nl = cellWorldDir( normalize( tbn[2] ) );
		vec2 wet = wwLandWet( Pl, Nl );
		vec4 sw = wwLandSwash( Pl, Nl, landSwashTime );
		wet = max( wet, sw.zx );
		float por = landShoreTerrain ? 1.0 - s.metal : 0.0;
		s.base *= wwLandWetBase( wet.x, por );
		s.base = mix( s.base, vec3( 0.8 ), sw.y );	// the run-up's foam
		s.rough = max( wwLandWetRough( s.rough, wet, por ), 0.035 );
	}
	if ( cellOn && rainWet.x > 0.0 ) {	// lane FO76WEATHER1: rain wetness, Fallout 76's law (metal from the F0)
		float rw = wwRainWetW( 1.0 - s.rough, wwRainWetMetal( mix( s.weight * s.f0d, s.base, s.metal ) ) )
			* wwRainWetExposed( cellWorldPos( -ViewDir ), cellWorldDir( normalize( tbn[2] ) ) );	// FO76WEATHER2: dry under cover
		s.base *= 1.0 - 0.8 * rw;
		s.rough = max( ( 1.0 - 0.4 * rw ) * s.rough, 0.035 );
	}
#endif

	vec3 V = ViewDir_norm;
	vec3 R = reflect( -V, s.N );
	float NdotV = clamp( dot( s.N, V ), 1e-4, 1.0 );
	vec2 dfg = dfgLazarov( NdotV, s.rough );
	vec3 ms = multiScatter( s, dfg );
	vec3 Espec = specAlbedo( s, dfg, ms );
	// the indirect diffuse gives up the energy the specular lobe took. Debug "nosplit".
	vec3 keepInd = ( ( r3Red & 2 ) != 0 ) ? vec3( 1.0 ) : clamp( vec3( 1.0 ) - Espec, 0.0, 1.0 );
	vec3 rho = s.base * ( 1.0 - s.metal );

	// Linear throughout. The sun's irradiance is the uploaded diffuse color x PI, so a white Lambert surface
	// facing a sun of 1 reads 1; D.rgb is sqrt(diffuse), so read the uniform rather than square a sqrt.
	vec3 sunE = lightSourceDiffuse[0].rgb * M_PI * ( sceneMode >= 1 ? studioSun : 1.0 );
	vec3 dDiff, dSpec;
	directLight( s, normalize( LightDir ), V, ms, dDiff, dSpec );
	vec3 outDiff = dDiff * sunE;
	vec3 outSpec = dSpec * sunE;
#ifdef WW_SUNSHADOW
	// the cascade factor on the SUN's diffuse and specular only
	float csmF = wwSunShadow( -ViewDir );
	outDiff *= csmF;
	if ( ( csmRed & 4 ) == 0 )
		outSpec *= csmF;
#endif
	// FOGSUN1: the sun through the air (1 where the air is off)
	float airSunT = wwVolAirSunT( -ViewDir );
	outDiff *= airSunT;
	outSpec *= airSunT;

	// --- ambient + environment ---
	// AO belongs on ambient only: applying it to a direct lobe double-darkens contact shadows.
	s.ao *= clamp( wwFarSkyVis, 0.0, 1.0 );	// MODULES1 10c: the far bake's sky occlusion on the ambient (1 elsewhere)
	vec3 preAmbDiff = outDiff;	// what the block below adds is the ambient's diffuse
	vec3 preAmbSpec = outSpec;	// lane SPECOCC1: what the block below adds is the cube reflection
#ifdef WW_DV
	wwDvSun = preAmbDiff;	// lane DEBUGVIEW1: outdoors the key light's direct terms (the cascades and the air in)
	wwDvSpec = preAmbSpec;
#endif
	if ( sceneMode >= 1 && hasStudioCube ) {
		// Studio: the irradiance cube is the radiance average, so Lambert takes it without 1/PI.
		// FO76's roughness->lod law m = r*(10-4r) over the 7 filtered levels (f76_default.frag:188).
		vec3 irr = texture( IrradianceMap, reflMatrix * s.N ).rgb;
		if ( sceneMode == 2 ) {
			// Lookdev: the weather's DALC 6-axis ambient on the WORLD normal (Z up); an up-facing normal
			// takes the Z- color (measured). The engine blends linearly in gamma space; this n^2 pick approximates it.
			vec3 wn = envMapRotation * s.N;
			vec3 n2 = wn * wn;
			vec3 ax = ( ( wn.x > 0.0 ) != lookdevDalcFlip ) ? lookdevDalc[1] : lookdevDalc[0];
			vec3 ay = ( ( wn.y > 0.0 ) != lookdevDalcFlip ) ? lookdevDalc[3] : lookdevDalc[2];
			vec3 az = ( ( wn.z > 0.0 ) != lookdevDalcFlip ) ? lookdevDalc[5] : lookdevDalc[4];
			irr = n2.x * ax + n2.y * ay + n2.z * az;
		}
		outDiff += irr * rho * keepInd * s.ao;
		vec3 env = textureLod( StudioCube, reflMatrix * R, s.rough * ( 10.0 - 4.0 * s.rough ) ).rgb;
		outSpec += env * Espec * s.ao;
	} else {
		// Legacy (or Studio without a cube): A.rgb = sqrt(ambient) * 0.375, so A.rgb^2 is the
		// ambient the legacy shapes see in linear terms.
		outDiff += A.rgb * A.rgb * rho * keepInd * s.ao;
		if ( hasCubeMap ) {
			vec3 cube = textureLod( CubeMap, reflMatrix * R, s.rough * 8.0 ).rgb;
			// the legacy cube is display-encoded: squared into the same linear space
			outSpec += cube * cube * envReflection * Espec * s.ao;
		}
	}
#ifdef WW_SUNSHADOW
	if ( ussPbrDim != 0 ) {
		// lane GAPLOOK1 (TERRSHADOWLEFT): FO4CS's terrain-shadow dimming of the ambient and the environment (red all: the sun too)
		vec3 ad;
		float sd;
		ussTerrainDim( ad, sd );
		outDiff = ( ussPbrDim == 2 ? preAmbDiff * ad : preAmbDiff ) + ( outDiff - preAmbDiff ) * ad;
		outSpec = ( ussPbrDim == 2 ? preAmbSpec * sd : preAmbSpec ) + ( outSpec - preAmbSpec ) * sd;
	}
#endif
#ifdef WW_CELLLIGHTS
	/* the cell's own lights through this BRDF (irradiance x PI, as the sun above) and the bake's bounce.
	 * Interior: they replace the viewport light and ambient (DALC for the cube); exterior: they add. */
	vec3 cubeK = vec3( 0.0 );	// the interior cube reflection before its light (probe 50)
#ifdef CELL_GI_ONE
	cellGiOneRead = true;	// DDGIREADPERF1: every cellGiSample below takes cellGiFirst's answer (unconditional: no read compiled there)
#endif
	if ( cellOn ) {
		vec3 Pw = cellWorldPos( -ViewDir );
		Surface sw = s;
		sw.N = cellWorldDir( s.N );
		vec3 Vw = cellWorldDir( V );
#if defined( WW_CELL_GI_MARCH ) && defined( WW_CELL_GI_MARCH_ONCE )
		// lane PBRMCSMHEADROOM: the one GI read, at the (P, N) every later caller passes (cellPassOut's nonormal red: up)
		if ( cellGiOn )
			cellGiMarchPrime( Pw, cellPass > 0 && cellPass != 6 && cellProbe == 0 && ( cellPassRed & 2 ) != 0
			                      ? vec3( 0.0, 0.0, 1.0 ) : sw.N );
#endif
		vec3 cDiff = vec3( 0.0 ), cSpec = vec3( 0.0 ), cE = vec3( 0.0 );
		vec3 farF, farGP;	// the real lights fade over the band, the surfels take over (diffuse only)
		float farW = cellFarTerms( Pw, sw.N, farF, farGP );
		int farN;
		int farB = cellLightsBegin( Pw, farN );
		if ( farW >= 1.0 )
			farN = 0;
		for ( int k = 0; k < farN; k++ ) {
			int i = cellLightAt( farB, k );
			vec3 Lw;
			bool noSpec;
			vec3 E = cellLightE( i, Pw, sw.N, Lw, noSpec );
			if ( E.r + E.g + E.b <= 0.0 )
				continue;
			vec3 dD, dS;
			vec3 Ls = Lw;
			float rS = sw.rough;
			if ( cellLightPhysB.y > 0.0 && !noSpec )	// lane LIGHTPHYS1: Area lights
				cellAreaSpec( i, Pw, sw.N, Vw, Ls, rS );
			directLightA( sw, Lw, Ls, rS, Vw, ms, dD, dS );
			cE += E * max( dot( sw.N, Lw ), 0.0 );
			cDiff += dD * E * M_PI;
			if ( !noSpec )
				cSpec += dS * E * M_PI;
		}
#ifdef CELL_GI_ONE
		/* DDGIREADPERF1: the one volume read, after the light loop (before it the PBR loop ran slower), at the P and N
		 * every site asks for (cellGiE, cellGiSkyK, cellSpecSky, the probe and pass views; the PROBEVIEW1 pass red's up
		 * normal included) */
		cellGiFirst( Pw, sw.N, cellPass > 0 && cellPass != 6 && cellProbe == 0 && ( cellPassRed & 2 ) != 0 ? vec3( 0.0, 0.0, 1.0 ) : sw.N,
		             cellWorldDir( R ), s.rough );
#endif
		vec3 giE = cellSsgiE( CELL_GI_UP ? cellGiE( Pw, sw.N ) : vec3( 0.0 ) ) / M_PI;	// lane PRTOFF1: the PRT's grid or the ray-traced volume
		if ( farW > 0.0 ) {
			cDiff = cDiff * ( 1.0 - farW ) + farW * rho * farF;
			cSpec *= 1.0 - farW;
			cE = cE * ( 1.0 - farW ) + farW * farF;
			giE = max( giE - farW * farGP, vec3( 0.0 ) );
		}
		vec3 giDiff = rho * keepInd * giE;
#ifdef WW_DV
		wwDvGi = giDiff;
#endif
		if ( cellInterior ) {
			outDiff = cDiff + giDiff;
			outSpec = cSpec;
#ifdef WW_DV
			wwDvSun = vec3( 0.0 );	// indoors the sun is the block below's alone
			wwDvSpec = vec3( 0.0 );
#endif
			cE += giE;
			if ( cellHasDalc && cellGiAmb == 0 ) {
				outDiff += cellAmbient( sw.N, Pw ) * rho * keepInd * s.ao;	// P picks the Ambient Only volume
				outSpec += cellAmbient( reflect( -Vw, sw.N ), Pw ) * Espec * s.ao;
				cE += cellAmbient( sw.N, Pw );
			} else if ( cellHasDalc ) {	// WW_CELL_GI_AMB (cellAmbGi); the reflection's ambient by the same luminance share
				vec3 a0 = cellAmbient( sw.N, Pw );
				vec3 a1 = cellAmbGi( a0, giE, Pw, sw.N );
				float k = dot( a1, vec3( 0.2126, 0.7152, 0.0722 ) ) / max( dot( a0, vec3( 0.2126, 0.7152, 0.0722 ) ), 1.0e-6 );
				outDiff += a1 * rho * keepInd * s.ao;
				outSpec += cellAmbient( reflect( -Vw, sw.N ), Pw ) * k * Espec * s.ao;
				cE += a1;
			}
			if ( cellHasDir ) {
				vec3 dD, dS;
				directLight( sw, normalize( cellDirTo ), Vw, ms, dD, dS );
				vec3 sunC = cellDirColor * ( cellInterior ? 1.0 : airSunT );	// FOGSUN1: outdoors the sun through the air
				outDiff += dD * sunC * M_PI;
				outSpec += dS * sunC * M_PI;
#ifdef WW_DV
				wwDvSun = dD * sunC * M_PI;
				wwDvSpec = dS * sunC * M_PI;
#endif
				cE += sunC * max( dot( sw.N, normalize( cellDirTo ) ), 0.0 );
			}
			// the material's cubemap, lit by the light reaching this point (a dark corner reflects dark);
			// legacy materials take the game's term, .pbrm shapes (and WW_CELL_LIT_RED=cubeold) the old law
			if ( hasCubeMap ) {
				if ( cellCubeGameOn() && ( cellRed & 512 ) == 0 ) {
					vec2 sg = texture( CellSpecMap, offset ).rg;
					cubeK = cellCubeGame( CubeMap, reflMatrix * R, mix( cellCubeMat.y * sg.g, landLodK.x, landLodV ),
					                      mix( cellCubeMat.x * sg.r, landLodK.y, landLodV ), envReflection, -ViewDir );
				} else {
					vec3 cube = textureLod( CubeMap, reflMatrix * R, s.rough * 8.0 ).rgb;
					cubeK = cube * cube * envReflection * Espec * s.ao;
				}
			}
			// the screen-space reflection over the cube term, by the march's confidence (cell_ssr.glsl)
			if ( cellSsrOn || cellProbe == 60 ) {
				vec2 sg = texture( CellSpecMap, offset ).rg;
				cubeK = cellSsrMix( cubeK, mix( cellCubeMat.y * sg.g, landLodK.x, landLodV ),
				                    mix( cellCubeMat.x * sg.r, landLodK.y, landLodV ), envReflection );
			}
			outSpec += cubeK * cE;
#ifdef WW_DV
			wwDvRefl = cubeK * cE;
#endif
		} else if ( cellGiSky ) {
			// the grid's sky stands in for the weather's unshadowed ambient by its valid share,
			// and takes the material's AO as that ambient did
			outDiff += cDiff + giDiff * s.ao - cellGiSkyK( Pw, sw.N ) * ( outDiff - preAmbDiff );
			// lane SPECOCC1: the cube reflection keeps the sky visibility along R (exactly 1 with the row off: untouched)
			float specSky = cellSpecSky( Pw, sw.N, cellWorldDir( R ), s.rough );
			if ( specSky < 1.0 )
				outSpec = preAmbSpec + ( outSpec - preAmbSpec ) * specSky;
			outSpec += cSpec;
		} else {
			outDiff += cDiff + giDiff;
			outSpec += cSpec;
		}
	}
#endif
	color.rgb = ( r3Term == 1 ) ? outDiff : ( r3Term == 2 ) ? outSpec : outDiff + outSpec;
	if ( r3Term == 3 )	// debug: the surface Fresnel at N.V
		color.rgb = surfaceF( s, NdotV );

	// --- emission (ED:2519-2521): color x mask x luminance/100, added before exposure; a map REPLACES the
	// constant unless overridden. Debug "emitmul": constant x map, "emitraw": no /100.
	vec3 pbrEmitLin = vec3( 0.0 );	// lane SSGI2: the emission alone (cellEmitOut)
	if ( pbrEmissiveIntensity > 0.0 && r3Term == 0 ) {
		vec3 ecol = pow( max( pbrEmissiveColor, vec3( 0.0 ) ), vec3( 2.2 ) );
		float emask = pbrEmissiveMask;
		if ( hasFeature( F_EMISSIVE ) ) {
			vec4 em = texture( EmissiveMap, offset );
			vec3 emap = emissiveIsSrgbTex ? em.rgb : srgbToLinear( em.rgb );
			if ( ( r4Red & 2 ) != 0 ) {
				ecol *= emap;
				emask *= em.a;
			} else {
				if ( pbrEmissiveMapColor ) ecol = emap;
				if ( pbrEmissiveMapMask ) emask = em.a;
			}
		}
		pbrEmitLin = ecol * emask * pbrEmissiveIntensity * ( ( r4Red & 8 ) != 0 ? 100.0 : 1.0 );
		color.rgb += pbrEmitLin;
	}

#ifdef WW_CELLLIGHTS
	vec3 cellSsrScene = color.rgb;	// what the reflections' march samples (probe 60)
	if ( cellOn && cellProbe == 60 ) {
		vec3 em = clamp( pbrEmitLin, vec3( 0.0 ), max( cellSsrScene, vec3( 0.0 ) ) );	// coverage in a
		cellEmitOut = vec4( em, dot( em, vec3( 0.2126, 0.7152, 0.0722 ) ) > 1.0e-6 ? 1.0 : 0.0 );
	}
	// lane AO1: the ambient obscurance on the whole lit colour, before the fog
	if ( cellOn )
		color.rgb *= cellAoShared( wwFarAo );	// MODULES1 10c: near (screen) and far (baked) through one rule
#ifdef WW_DV
	vec3 wwDvLit = max( color.rgb, vec3( 0.0 ) );	// lane DEBUGVIEW1: the lit colour before the fog
#endif
	// a cell-lit draw fogs here, once (the interior's fog, or the Lookdev weather's outdoors)
	if ( cellOn && ( fogOn || wwApOn() ) )	// lane SKYA: the sky's aerial perspective with the fog off too
		color.rgb = wwFog( max( color.rgb, vec3( 0.0 ) ), -ViewDir );
	// the cell's imagespace in place of the viewer's curve; probe 6 writes the linear color raw
	vec3 cellHdr = max( color.rgb, vec3( 0.0 ) );
	if ( cellOn && cellIsOn )
		color.rgb = cellIsLinear ? cellHdr : cellImageSpace( sqrt( cellHdr ) );	// linear into the HDR frame
	else
#endif
	if ( sceneMode >= 1 ) {
		if ( sceneMode == 2 && !WW_CELL_FOGGED )
			color.rgb = wwFog( color.rgb, -ViewDir );	// linear, before the exposure
		if ( studioProbe >= 0.0 )
			color.rgb = vec3( studioProbe );
		color.rgb = studioOutput( color.rgb );
	} else {
		// Legacy lighting: the linear result goes out through the legacy Hable + sqrt (sqrt-space input).
		color.rgb = tonemap( sqrt( max( color.rgb, vec3( 0.0 ) ) ) );
	}
	// Premultiplied: the mapped color times opacity (ED:2921), blended ONE, 1 - SRC_ALPHA
	if ( pbrComposition == 3 && ( r4Red & 16 ) == 0 )
		color.rgb *= color.a;

	fragColor = color;
#ifdef WW_CELLLIGHTS
	/* lane PBRMVIEWS1: as fo4_default.frag (FO4CELLGI1), the probe and pass views compile only under the loader's
	 * WW_CELL_VIEWS in the programs with the ray-traced GI volume; elsewhere the source is unchanged */
#if defined( WW_CELL_VIEWS ) || !defined( WW_CELL_RTDDGI )
	if ( cellOn && cellProbe > 0 )
		fragColor = cellProbe == 6 ? vec4( cellHdr, color.a )
			: vec4( cellProbeRaw( cellWorldPos( -ViewDir ), cellWorldDir( s.N ) ), 1.0 );
#else
	if ( cellOn && cellProbe > 0 )	// 6 the measuring pass; 20, 60 and 61 (the AO and SSR passes) write over it below
		fragColor = cellProbe == 6 ? vec4( cellHdr, color.a ) : vec4( cellWorldDir( s.N ) * 0.5 + 0.5, 1.0 );
#endif
	if ( cellOn && cellProbe >= 50 && cellProbe <= 53 )
		fragColor = vec4( cellProbe == 50 ? clamp( cubeK * 0.25, 0.0, 1.0 ) : cellCubeProbe( offset, s.N ), 1.0 );
#if defined( WW_CELL_VIEWS ) || !defined( WW_CELL_RTDDGI )
	if ( cellOn && cellPass > 0 && cellProbe == 0 )	// the PRTP band's Pass view
		fragColor = vec4( cellPassOut( cellWorldPos( -ViewDir ), cellWorldDir( s.N ) ), 1.0 );
#endif
#endif
	vec3 fogProbeOut;
	if ( wwFogProbe( -ViewDir, fogProbeOut ) )
		fragColor = vec4( fogProbeOut, 1.0 );
#ifdef WW_SUNSHADOW
	vec3 csmProbeOut;
	if ( wwSunShadowProbe( -ViewDir, fragColor.rgb, csmProbeOut ) )
		fragColor = vec4( csmProbeOut, 1.0 );
#endif
#ifdef WW_CELLLIGHTS
	if ( cellOn && cellProbe == 20 ) {
		fragColor = cellAoPassOut( s.N, -ViewDir );
		if ( cellAoEarly == 2 )
			fragColor.w *= 1.001;	// lane PERF1 red: full shading runs (the old cost), and the gate must see the mark
	}
	if ( cellOn && ( cellProbe == 60 || cellProbe == 61 ) )
		fragColor = cellSsrProbeOut( cellSsrScene );
#endif
#ifdef WW_DV
	if ( cellOn && wwDebugView != 0 ) {	// lane DEBUGVIEW1: one pass or term in place of the pixel (debug_view.glsl)
		wwDvAmb = max( outDiff - wwDvSun, vec3( 0.0 ) );	// PBR: the ambient, the GI and the lamps, one sum
		if ( !cellInterior )
			wwDvRefl = max( outSpec - wwDvSpec, vec3( 0.0 ) );	// outdoors the environment and the lamps' specular
		float dvSh = 1.0, dvCl = 1.0;
#ifdef WW_SUNSHADOW
		dvSh = wwSunShadowGeo( -ViewDir );
		vec3 dvCi = ussCloudDvInfo( -ViewDir );	// SEAMCLOUD1: T, the height share, the far share
		dvCl = dvCi.x;
		wwDvCloud = dvCi.yz;
#endif
		vec3 dvT = vec3( 1.0 ), dvIn = vec3( 0.0 );
		if ( fogOn || wwApOn() ) {
			dvIn = max( wwFog( vec3( 0.0 ), -ViewDir ), vec3( 0.0 ) );
			dvT = clamp( wwFog( vec3( 1.0 ), -ViewDir ) - dvIn, 0.0, 1.0 );
		}
		fragColor = vec4( wwDvSurface( s.base, cellWorldDir( s.N ), 1.0 - s.rough, s.metal, wwFarAo, cellAoFactor(),
			dvSh, dvCl, pbrEmitLin, dvT, dvIn, wwDvLit, cellHdr, length( ViewDir ) * length( cellRow[0].xyz ), wwDvOwner ),
			fragColor.a );
	}
#endif
	/* a blended-ground pass (src/cellsplat.h): the RAW vertex alpha (C.a may be overridden) is this pass's share;
	 * an opaque base is scaled by it, a layer is added at it (SRC_ALPHA, ONE). */
	/* never over the data passes (20, 60/61): the ground would write depth 1 there and the water SSR march
	 * would die on it */
	bool splatData = false;
#ifdef WW_CELLLIGHTS
	splatData = cellOn && ( cellProbe == 20 || cellProbe == 60 || cellProbe == 61 );
#endif
#ifdef WW_CELLLIGHTS
	/* lane LODLIVE1: the LOD coloration in the PBR path too (fo4_default.frag's colours; farLadder from fo4_default.vert:
	 * y = band + 1, x != 0 mid ladder fade) */
	if ( farLadder.y > 0.5 ) {
		vec3 lt = farLadder.x != 0.0 ? vec3( 1.0, 0.2, 1.0 ) : farLadder.y < 1.5 ? vec3( 0.92 ) : farLadder.y < 2.5 ? vec3( 0.2, 0.85, 0.25 )
			: farLadder.y < 3.5 ? vec3( 0.95, 0.9, 0.15 ) : farLadder.y < 4.5 ? vec3( 1.0, 0.55, 0.1 ) : vec3( 0.95, 0.15, 0.15 );
		fragColor.rgb = lt * ( 0.25 + 0.75 * clamp( dot( fragColor.rgb, vec3( 0.2126, 0.7152, 0.0722 ) ), 0.0, 1.0 ) );
	}
#endif
	if ( landSplat && !splatData ) {
		/* lane ALLON2 (bungo's thin dark lines along the ground's edges, 21.png): with MSAA a pixel on the
		 * OUTER edge of a layer's quads is shaded once at its centre, which lies outside every triangle of
		 * that layer, so every input is extrapolated past the edge -- the share below zero, and the lit
		 * colour can go non-finite. The blend then adds NaN x 0 = NaN and the resolve drops the whole
		 * pixel to black: one dark render pixel along every place a layer's quads stop. A share at or
		 * below zero adds nothing, so it is written as exactly nothing; a non-finite colour likewise.
		 * Red WW_TERRBLEND_RED=edgepass: the old output. Probe WW_TERRBLEND_PROBE=edge: such pixels green. */
		float	w = rawVertexAlpha;
		bool	bad = any( isnan( fragColor.rgb ) ) || any( isinf( fragColor.rgb ) ) || isnan( w ) || isinf( w );
		if ( landSplatDbg == 2 ) {
			fragColor = bad ? vec4( 0.0, 1.0, 0.0, 1.0 ) : ( ( alphaFlags & 8 ) != 0 ? vec4( 0.0 ) : vec4( 0.0, 0.0, 0.0, 1.0 ) );
		} else if ( landSplatDbg == 0 && ( bad || ( ( alphaFlags & 8 ) != 0 && !( w > 0.0 ) ) ) ) {
			fragColor = ( alphaFlags & 8 ) != 0 ? vec4( 0.0 ) : vec4( 0.0, 0.0, 0.0, 1.0 );
		} else if ( ( alphaFlags & 8 ) != 0 )
			fragColor.a = clamp( rawVertexAlpha, 0.0, 1.0 );
		else
			fragColor = vec4( fragColor.rgb * clamp( rawVertexAlpha, 0.0, 1.0 ), 1.0 );
	}
}
