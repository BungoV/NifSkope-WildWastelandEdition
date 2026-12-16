#pragma once

/* Lane VKWATER1 (2026-11-13, plan row G5): the sorted water pass on the Vulkan view. Behind WW_VKVIEW=1 (the view on
 * Vulkan), red WW_VKVIEW_WATER_RED=1 keeps the route off. Before any draw moves, the pass takes a census of what GL's
 * water program reads (every sampler: its unit, the texture bound there, type, format, levels, anisotropy; its stages;
 * its loose uniforms) and checks each input against what the present device can share (sharedTarget). GL draws the
 * water whenever one input or stage is refused; the reasons are named in the `vk water:` line, slot by slot.
 * The census is GL queries only (Qt's functions or a harness's, Fn), so tests/vkframe/waterview.cpp runs the shipped code. */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "features/vkframe/vkwater_tables.h"
#include "features/vkframe/vkfarlod_tables.h"
#include "features/vkframe/vkfarground_tables.h"  // lane VKFAR3
#include "features/vkframe/vkfarlodrt_tables.h"  // lane VKFAR26: the rings' RT / DG twins (b31)
#include "features/vkframe/vkfargroundrt_tables.h"  // lane VKGROUND11: the far ground's RT / DG twins (b31)

namespace WwVkPresent
{

//! one sampler of the water program
struct WaterSlot
{
	std::string name;
	unsigned glType = 0;   //!< GL's sampler type (GL_SAMPLER_2D ...)
	int unit = -1;
	unsigned tex = 0;      //!< the name bound on that unit (0: GL's zero texture)
	int kind = -1;         //!< 0 2D, 1 3D, 2 2D array, 3 cube, 4 cube array, 5 buffer, 6 other
	unsigned glFmt = 0;
	int w = 0, h = 0, d = 1, levels = 1;
	float aniso = 1.0f;
	bool samplerObj = false;  //!< a sampler object on its unit (its state, not the texture's, samples)
	// lane VKWATER3: the texture's sampling state (the draw's VkSampler), a texel buffer's data store
	unsigned magF = 0x2601, minF = 0x2601, wrap[3] = { 0x2901, 0x2901, 0x2901 }, cmpMode = 0, cmpFunc = 0x0203;
	int baseLevel = 0;
	unsigned srgbDecode = 0x8A49;  //!< lane VKFLIGHT7: GL_TEXTURE_SRGB_DECODE_EXT (0x8A4A: GL skips the decode)
	unsigned dataBuf = 0;
	long long bufBytes = 0;
	std::uintptr_t sharedKey = 0;      //!< native Vulkan (viewIsNative): sharedTarget key
	std::uintptr_t farTwinKey = 0;     //!< native Vulkan (viewIsNative): farTwin key
	std::uintptr_t bufKey = 0;         //!< native Vulkan (viewIsNative): farTexelBuffer key
	std::uint64_t directTexHandle = 0; //!< native Vulkan (viewIsNative): directTexUpload handle
};

//! why an input cannot move (0: it takes a twin)
enum WaterBlock { kWaterOk = 0, kWaterBc, kWaterIntFormat, kWaterFormat, kWaterCubeArray, kWaterTexelBuffer, kWaterAniso,
	kWaterSamplerObj, kWaterKind, kWaterSrgbSkip, kWaterBlocks };
inline const char * waterBlockName( int b )
{
	static const char * const k[kWaterBlocks] = { "ok", "BC formats", "integer formats", "other formats", "cube-map arrays",
		"texel buffers", "anisotropic sampling", "sampler objects", "sampler kinds", "sRGB with the decode skipped" };
	return b >= 0 && b < kWaterBlocks ? k[b] : "?";
}

//! what the present device takes this run (the gate's reds switch single fields)
struct WaterCaps
{
	bool bc = false, intFormats = false, cubeArray = false, texelBuffer = false, aniso = false, tess = false;
	bool shadedDraw = false;   //!< a shaded mesh draw (the water's vertex stage over the shapes' buffers) on the present device
	bool ( *sharedFmt )( unsigned glFmt ) = nullptr;  //!< sharedTarget's formats (vkFormatOf)
};

struct WaterCensus
{
	unsigned prog = 0;
	std::vector<WaterSlot> inputs;
	bool tess = false;     //!< a tessellation stage (fo4_waterlookd / dp)
	int loose = 0;         //!< active non-sampler uniforms outside blocks
	std::vector<std::string> looseNames;  //!< their names (waterUnslotted)
	int samplersSeen = 0;  //!< sampler uniforms the program reports (the gate: every one has a slot)
};

inline int waterKindOf( unsigned t )
{
	switch ( t ) {
	case 0x8B5E: case 0x8B62: case 0x8DCA: case 0x8DD2: return 0;              // sampler2D, 2DShadow, isampler2D, usampler2D
	case 0x8B5F: case 0x8DCB: case 0x8DD3: return 1;                           // sampler3D, i, u
	case 0x8DC1: case 0x8DC4: case 0x8DCF: case 0x8DD7: return 2;              // sampler2DArray, Shadow, i, u
	case 0x8B60: case 0x8DC5: case 0x8DCC: case 0x8DD4: return 3;              // samplerCube, Shadow, i, u
	case 0x900C: case 0x900D: case 0x900E: case 0x900F: return 4;              // samplerCubeMapArray, Shadow, i, u
	case 0x8DC2: case 0x8DD0: case 0x8DD8: return 5;                           // samplerBuffer, i, u
	default: break;
	}
	// another sampler / image kind (refused) -- the uvec2-4 (0x8DC6-8) and non-square matrices (0x8B65-A) between are not
	const bool other = ( t >= 0x8B5D && t <= 0x8B64 ) || ( t >= 0x8DC0 && t <= 0x8DC5 ) || ( t >= 0x8DC9 && t <= 0x8DD8 )
		|| ( t >= 0x9050 && t <= 0x906C ) || ( t >= 0x9108 && t <= 0x910D );
	return other ? 6 : -1;
}

inline bool waterIsSampler( unsigned t )
{
	return waterKindOf( t ) >= 0;
}

inline bool waterBcFormat( unsigned f )
{
	return ( f >= 0x83F0 && f <= 0x83F3 ) || ( f >= 0x8C4C && f <= 0x8C4F ) || ( f >= 0x8DBB && f <= 0x8DBE )
		|| ( f >= 0x8E8C && f <= 0x8E8F );  // S3TC (BC1-3), sRGB S3TC, RGTC (BC4-5), BPTC (BC6-7)
}

inline bool waterIntFormat( unsigned f )
{
	return f >= 0x8231 && f <= 0x823C;  // R8I .. RG32UI
}

/* lane VKFLIGHT1: a bound plain cube (the far ground's CubeMap: the material's env cube or the gray fallback, bungo's
 * Goodneighbor flight 11-16 refused "sampler kinds CubeMap" on every draw) takes farTwin's plain cube (type 4, as the
 * objects' cubes); cube arrays and BC go through farTwin too */
inline bool waterViaFar( const WaterSlot & s )
{
	return s.kind == 3 || s.kind == 4 || waterBcFormat( s.glFmt );
}

//! layers / depth of level l in glCopyImageSubData's terms (a cube: its 6 faces)
inline int waterCopyDepth( const WaterSlot & s, int l )
{
	return s.kind == 1 ? std::max( s.d >> l, 1 ) : ( s.kind == 2 || s.kind == 4 ) ? s.d : s.kind == 3 ? 6 : 1;
}

inline int waterSlotBlock( const WaterSlot & s, const WaterCaps & c )
{
	if ( s.kind == 5 )
		return c.texelBuffer ? kWaterOk : kWaterTexelBuffer;
	if ( s.kind == 4 )
		return c.cubeArray ? kWaterOk : kWaterCubeArray;
	if ( s.kind == 3 && !s.tex )
		return kWaterOk;  // lane VKFAR2: GL's unbound cube reads 0 (the rings' zero cube; the water's draw refuses it)
	if ( s.kind < 0 || s.kind > 3 || ( s.kind == 3 && s.w != s.h ) )
		return kWaterKind;
	if ( !s.tex )
		return kWaterOk;  // GL's zero texture: a zero twin
	if ( s.samplerObj )
		return kWaterSamplerObj;
	if ( s.aniso > 1.0f && !c.aniso )
		return kWaterAniso;
	// lane VKFLIGHT7: an sRGB view always decodes; GL's 2D maps skip it (gltexloaders), its env cubes do not
	if ( s.srgbDecode == 0x8A4A && ( s.glFmt == 0x8C41 || s.glFmt == 0x8C43 || ( s.glFmt >= 0x8C4C && s.glFmt <= 0x8C4F ) || s.glFmt == 0x8E8D ) )
		return kWaterSrgbSkip;
	if ( waterBcFormat( s.glFmt ) )
		return c.bc ? kWaterOk : kWaterBc;
	if ( waterIntFormat( s.glFmt ) && !c.intFormats )
		return kWaterIntFormat;
	if ( !waterIntFormat( s.glFmt ) && !( c.sharedFmt && c.sharedFmt( s.glFmt ) ) )
		return kWaterFormat;
	return kWaterOk;
}

inline std::string waterFmtName( unsigned f )
{
	switch ( f ) {
	case 0x8236: return "R32UI";
	case 0x823C: return "RG32UI";
	case 0x8232: return "R8UI";
	case 0x8D70: return "RGBA32UI";  // lane VKFAR3: fgGrid
	case 0x8D76: return "RGBA16UI";  // fgCells
	case 0x8CAD: return "D32F_S8";
	case 0x8CAC: return "D32F";
	case 0x88F0: return "D24S8";
	case 0x83F0: case 0x83F1: return "BC1";
	case 0x83F2: return "BC2";
	case 0x83F3: return "BC3";
	case 0x8DBB: case 0x8DBC: return "BC4";
	case 0x8DBD: case 0x8DBE: return "BC5";
	default: break;
	}
	char b[16];
	std::snprintf( b, sizeof( b ), "0x%04X", f );
	return b;
}

/* the refusal: empty when every input and stage moves; else "<class> <slot> <slot>...; ..." in WaterBlock order, then the
 * stages. Fills blocks (one per slot) when given. */
inline std::string waterVerdict( const WaterCensus & c, const WaterCaps & caps, std::vector<int> * blocks = nullptr )
{
	std::vector<std::string> per( kWaterBlocks );
	int nBlocked = 0;
	if ( blocks )
		blocks->assign( c.inputs.size(), 0 );
	for ( std::size_t i = 0; i < c.inputs.size(); i++ ) {
		const WaterSlot & s = c.inputs[i];
		const int b = waterSlotBlock( s, caps );
		if ( blocks )
			( *blocks )[i] = b;
		if ( b == kWaterOk )
			continue;
		nBlocked++;
		per[b] += " " + ( s.name.empty() ? "unit" + std::to_string( s.unit ) : s.name );
		if ( b == kWaterIntFormat || b == kWaterFormat )
			per[b] += "(" + waterFmtName( s.glFmt ) + ")";
	}
	std::string out;
	if ( nBlocked )
		out = std::to_string( nBlocked ) + " of " + std::to_string( c.inputs.size() ) + " inputs:";
	for ( int b = 1; b < kWaterBlocks; b++ )
		if ( !per[b].empty() )
			out += std::string( out.back() == ':' ? " " : "; " ) + waterBlockName( b ) + per[b];
	auto add = [&]( const std::string & x ) { out += ( out.empty() ? "" : "; " ) + x; };
	if ( c.tess && !caps.tess )
		add( "the tessellated twin (no tessellationShader on the present device)" );
	if ( !caps.shadedDraw )
		add( "the shaded draw (fo4_default vs over the shapes' GL buffers, " + std::to_string( c.loose ) + " loose uniforms into b31)" );
	return out;
}

/* GL current, prog in use with its units set (wwCellWaterUniforms done): every sampler of prog and what is bound on its
 * unit. GL enums as numbers: this header carries no GL header. Fn: the caller's GL functions (Qt's 4.x core). */
template <class Fn> void waterCensusOf( Fn * fn, unsigned prog, WaterCensus & c )
{
	c = WaterCensus();
	c.prog = prog;
	int n = 0, active = 0x84C0;
	fn->glGetProgramiv( prog, 0x8B86, &n );  // GL_ACTIVE_UNIFORMS
	fn->glGetIntegerv( 0x84E0, &active );    // GL_ACTIVE_TEXTURE
	for ( int i = 0; i < n; i++ ) {
		char nm[256] = {};
		int len = 0, size = 0;
		unsigned type = 0;
		fn->glGetActiveUniform( prog, unsigned( i ), int( sizeof( nm ) ), &len, &size, &type, nm );
		unsigned idx = unsigned( i );
		int block = -1;
		fn->glGetActiveUniformsiv( prog, 1, &idx, 0x8A3A, &block );  // GL_UNIFORM_BLOCK_INDEX
		if ( !waterIsSampler( type ) ) {
			if ( block < 0 ) {
				c.loose++;
				c.looseNames.push_back( nm );
			}
			continue;
		}
		c.samplersSeen++;
		WaterSlot s;
		s.name = nm;
		s.glType = type;
		s.kind = waterKindOf( type );
		const int l = fn->glGetUniformLocation( prog, nm );
		int unit = -1;
		if ( l >= 0 )
			fn->glGetUniformiv( prog, l, &unit );
		s.unit = unit;
		static const unsigned kTarget[6] = { 0x0DE1, 0x806F, 0x8C1A, 0x8513, 0x9009, 0x8C2A };
		static const unsigned kBinding[6] = { 0x8069, 0x806A, 0x8C1D, 0x8514, 0x900A, 0x8C2C };
		if ( unit >= 0 && s.kind >= 0 && s.kind <= 5 ) {
			fn->glActiveTexture( 0x84C0u + unsigned( unit ) );
			int name = 0, sobj = 0;
			fn->glGetIntegerv( kBinding[s.kind], &name );
			fn->glGetIntegerv( 0x8919, &sobj );  // GL_SAMPLER_BINDING
			s.tex = unsigned( name );
			s.samplerObj = sobj != 0;
			if ( name ) {
				const unsigned target = s.kind == 3 ? 0x8515u : kTarget[s.kind];  // a cube's +X face
				int w = 0, h = 0, d = 1, fmt = 0;
				fn->glGetTexLevelParameteriv( target, 0, 0x1003, &fmt );  // GL_TEXTURE_INTERNAL_FORMAT
				fn->glGetTexLevelParameteriv( target, 0, 0x1000, &w );
				fn->glGetTexLevelParameteriv( target, 0, 0x1001, &h );
				if ( s.kind == 1 || s.kind == 2 || s.kind == 4 )
					fn->glGetTexLevelParameteriv( target, 0, 0x8071, &d );  // GL_TEXTURE_DEPTH
				s.glFmt = unsigned( fmt );
				s.w = w;
				s.h = h;
				s.d = d;
				if ( s.kind != 5 ) {
					int minF = 0, maxL = 0;
					float an = 1.0f;
					fn->glGetTexParameteriv( kTarget[s.kind], 0x2801, &minF );  // GL_TEXTURE_MIN_FILTER
					fn->glGetTexParameteriv( kTarget[s.kind], 0x813D, &maxL );  // GL_TEXTURE_MAX_LEVEL
					fn->glGetTexParameterfv( kTarget[s.kind], 0x84FE, &an );    // GL_TEXTURE_MAX_ANISOTROPY
					s.aniso = an;
					int magF = 0, wr[3] = {}, cm = 0, cf = 0, bl = 0;
					fn->glGetTexParameteriv( kTarget[s.kind], 0x2800, &magF );  // GL_TEXTURE_MAG_FILTER
					fn->glGetTexParameteriv( kTarget[s.kind], 0x2802, &wr[0] );  // WRAP_S / T / R
					fn->glGetTexParameteriv( kTarget[s.kind], 0x2803, &wr[1] );
					fn->glGetTexParameteriv( kTarget[s.kind], 0x8072, &wr[2] );
					fn->glGetTexParameteriv( kTarget[s.kind], 0x884C, &cm );     // GL_TEXTURE_COMPARE_MODE / FUNC
					fn->glGetTexParameteriv( kTarget[s.kind], 0x884D, &cf );
					fn->glGetTexParameteriv( kTarget[s.kind], 0x813C, &bl );     // GL_TEXTURE_BASE_LEVEL
					int sd = 0x8A49;
					fn->glGetTexParameteriv( kTarget[s.kind], 0x8A48, &sd );     // lane VKFLIGHT7: GL_TEXTURE_SRGB_DECODE_EXT
					s.magF = unsigned( magF );
					s.minF = unsigned( minF );
					for ( int k = 0; k < 3; k++ )
						s.wrap[k] = unsigned( wr[k] );
					s.cmpMode = unsigned( cm );
					s.cmpFunc = unsigned( cf );
					s.baseLevel = bl;
					s.srgbDecode = unsigned( sd );
					const bool mip = minF >= 0x2700 && minF <= 0x2703;
					while ( mip && s.levels <= maxL && s.levels < 16 ) {
						int lw = 0;
						fn->glGetTexLevelParameteriv( target, s.levels, 0x1000, &lw );
						if ( lw < 1 )
							break;
						s.levels++;
					}
				} else {
					int ds = 0;
					fn->glGetTexLevelParameteriv( 0x8C2A, 0, 0x8C2D, &ds );  // GL_TEXTURE_BUFFER_DATA_STORE_BINDING
					int bytes = 0;
					fn->glGetTexLevelParameteriv( 0x8C2A, 0, 0x919E, &bytes );  // GL_TEXTURE_BUFFER_SIZE
					s.dataBuf = unsigned( ds );
					s.bufBytes = bytes;
				}
			}
		}
		c.inputs.push_back( s );
	}
	fn->glActiveTexture( unsigned( active ) );
	unsigned sh[8] = {};
	int ns = 0;
	fn->glGetAttachedShaders( prog, 8, &ns, sh );
	for ( int k = 0; k < ns; k++ ) {
		int t = 0;
		fn->glGetShaderiv( sh[k], 0x8B4F, &t );  // GL_SHADER_TYPE
		if ( t == 0x8E88 || t == 0x8E87 )      // GL_TESS_CONTROL_SHADER / GL_TESS_EVALUATION_SHADER
			c.tess = true;
	}
}

/* Lane VKWATER3: the shaded draw. The vertex inputs water_view_vs reads (SPIR-V location, GL's attribute location in
 * fo4_default.vert = the HLSL TEXCOORD index, components); DXC dropped boneWeights[1] and the far boxes. */
struct WaterVsIn
{
	int spv, gl, comps;
};
inline constexpr WaterVsIn kWaterVsIn[] = { { 0, 0, 3 }, { 1, 1, 4 }, { 2, 2, 3 }, { 3, 3, 3 }, { 4, 4, 3 }, { 5, 5, 4 }, { 7, 7, 2 },
	{ 8, 9, 2 }, { 9, 10, 4 }, { 10, 11, 4 }, { 11, 12, 4 }, { 12, 13, 4 } };
constexpr int kWaterAttribs = int( sizeof( kWaterVsIn ) / sizeof( kWaterVsIn[0] ) );

//! one vertex attribute as GL's vertex array holds it
struct WaterAttrib
{
	bool on = false;
	int size = 4, stride = 0;
	unsigned type = 0x1406, buf = 0;
	bool norm = false, integer = false;
	std::uintptr_t off = 0;
	long long bufBytes = 0;
	int divisor = 0;
	float cur[4] = { 0, 0, 0, 1 };  //!< GL's current value (a disabled array)
	const void * cpuPtr = nullptr;  //!< native Vulkan (viewIsNative): CPU vertex buffer data (bufBytes = size)
};
//! one uniform block's range as GL's indexed binding holds it (buf 0: no block / nothing bound)
struct WaterUbo
{
	unsigned buf = 0;
	long long off = 0, size = 0, bufBytes = 0;
	int need = 0;  //!< the block's size in the program (GL_UNIFORM_BLOCK_DATA_SIZE)
	const void * cpuPtr = nullptr;  //!< native Vulkan (viewIsNative): CPU UBO data (size/bufBytes = size)
};
/* lane VKWATER3 item 4: the water programs with Vulkan twins (cellwater.cpp wwCellWaterProgram's names), their pixel
 * stage's tables. Every one takes water_view_vs; a tessellated one adds water_view_hs + water_view_ds (fo4_waterdisp).
 * Piece 2: the Medium / ray-pass look (m) and the probes' looks (p, tessellated dp). Lane VKWATER4: the water look off
 * (fo4_water, "off"). */
enum WaterVariant { kWaterLook = 0, kWaterLookD, kWaterLookM, kWaterLookP, kWaterLookDp, kWaterOff, kWaterVariants };
struct WaterTables
{
	const char * prog;  //!< GL's program file
	bool tess;
	const FxField * ps;
	int psN, psBytes;
	const WaterBindName * psNames;
	int psNamesN;
};
template <class T, int N> constexpr int waterN( const T ( & )[N] )
{
	return N;
}
inline const WaterTables & waterTables( int v )
{
	static const WaterTables k[kWaterVariants] = {
		{ "fo4_waterlook.prog", false, kT_waterPs, waterN( kT_waterPs ), kT_waterPsBytes, kN_waterPs, waterN( kN_waterPs ) },
		{ "fo4_waterlookd.prog", true, kT_waterPsD, waterN( kT_waterPsD ), kT_waterPsDBytes, kN_waterPsD, waterN( kN_waterPsD ) },
		{ "fo4_waterlookm.prog", false, kT_waterPsM, waterN( kT_waterPsM ), kT_waterPsMBytes, kN_waterPsM, waterN( kN_waterPsM ) },
		{ "fo4_waterlookp.prog", false, kT_waterPsP, waterN( kT_waterPsP ), kT_waterPsPBytes, kN_waterPsP, waterN( kN_waterPsP ) },
		{ "fo4_waterlookdp.prog", true, kT_waterPsDp, waterN( kT_waterPsDp ), kT_waterPsDpBytes, kN_waterPsDp, waterN( kN_waterPsDp ) },
		{ "fo4_water.prog", false, kT_waterPsOff, waterN( kT_waterPsOff ), kT_waterPsOffBytes, kN_waterPsOff, waterN( kN_waterPsOff ) } };
	return k[v >= 0 && v < kWaterVariants ? v : 0];
}
//! the variant of GL's program file (-1: no twin)
inline int waterVariantOf( std::string_view prog )
{
	for ( int v = 0; v < kWaterVariants; v++ )
		if ( prog == waterTables( v ).prog )
			return v;
	return -1;
}
//! the variant's pixel twin declares this block or input (e.g. wwShadowFrame: GL's program must be the WW_FRAME_UBO one)
inline bool waterPsReads( int v, std::string_view name )
{
	const WaterTables & t = waterTables( v );
	for ( int k = 0; k < t.psNamesN; k++ )
		if ( name == t.psNames[k].name )
			return true;
	return false;
}
/* lane VKWATER4 (all-on census): GL's active inputs (samplers and loose uniforms) the variant's twins never declare, e.g.
 * cellDdgiAtlas / cellRestir of a WW_CELL_RTDDGI / WW_CELL_RESTIR build; empty when every one has a slot */
inline std::string waterUnslotted( int v, const WaterCensus & c )
{
	const WaterTables & t = waterTables( v );
	auto has = [&]( std::string_view n ) {
		auto inN = [&]( const WaterBindName * k, int nk ) {
			for ( int i = 0; i < nk; i++ )
				if ( n == k[i].name )
					return true;
			return false;
		};
		auto inT = [&]( const FxField * k, int nk ) {
			for ( int i = 0; i < nk; i++ )
				if ( n == k[i].name )
					return true;
			return false;
		};
		if ( inN( t.psNames, t.psNamesN ) || inT( t.ps, t.psN ) || inN( kN_waterVs, waterN( kN_waterVs ) )
			|| inT( kT_waterVs, waterN( kT_waterVs ) ) )
			return true;
		return t.tess && ( inN( kN_waterHs, waterN( kN_waterHs ) ) || inT( kT_waterHs, waterN( kT_waterHs ) )
			|| inN( kN_waterDs, waterN( kN_waterDs ) ) || inT( kT_waterDs, waterN( kT_waterDs ) ) );
	};
	std::string names;
	int n = 0;
	auto check = [&]( const std::string & full ) {
		const std::string_view b = std::string_view( full ).substr( 0, full.find( '[' ) );
		if ( b.substr( 0, 3 ) == "gl_" || has( b ) )
			return;
		if ( ++n <= 12 )
			names += " " + std::string( b );
	};
	for ( const WaterSlot & s : c.inputs )
		check( s.name );
	for ( const std::string & s : c.looseNames )
		check( s );
	if ( !n )
		return {};
	return std::string( t.prog ) + ": GL's program reads " + std::to_string( n ) + " inputs its Vulkan twin has no slot for:" + names
		+ ( n > 12 ? " ..." : "" );
}
inline constexpr int kWaterPsLooseMax = std::max( { kT_waterPsBytes, kT_waterPsDBytes, kT_waterPsMBytes, kT_waterPsPBytes, kT_waterPsDpBytes,
	kT_waterPsOffBytes } );
//! lane VKFAR2: one instanced command (CellMeshInst::Cmd's layout; GL's DrawElementsIndirectCommand)
struct WaterCmd
{
	std::uint32_t count = 0, instanceCount = 0, firstIndex = 0;
	std::int32_t baseVertex = 0;
	std::uint32_t baseInstance = 0;
};
//! the largest pixel-stage loose block of the shaded twins (water, the far LOD rings, lane VKFAR3: the far ground)
constexpr int kTwinPsMax2 = kT_farlodPsBytes > kWaterPsLooseMax ? kT_farlodPsBytes : kWaterPsLooseMax;
constexpr int kTwinPsMax3 = kT_fargndPsBytes > kTwinPsMax2 ? kT_fargndPsBytes : kTwinPsMax2;
constexpr int kTwinPsMax4 = kT_farlodDgPsBytes > kTwinPsMax3 ? kT_farlodDgPsBytes : kTwinPsMax3;  // lane VKFAR26: the rings' RT twins
constexpr int kTwinPsMax5 = kT_farlodRtPsBytes > kTwinPsMax4 ? kT_farlodRtPsBytes : kTwinPsMax4;
constexpr int kTwinPsMax6 = kT_fargndDgPsBytes > kTwinPsMax5 ? kT_fargndDgPsBytes : kTwinPsMax5;  // lane VKGROUND11: the far ground's RT twins
constexpr int kTwinPsMax7 = kT_fargndRtPsBytes > kTwinPsMax6 ? kT_fargndRtPsBytes : kTwinPsMax6;
constexpr int kTwinPsMax8 = kT_fargndpDgPsBytes > kTwinPsMax7 ? kT_fargndpDgPsBytes : kTwinPsMax7;  // lane VKGROUND18: mode 2's RT twins
constexpr int kTwinPsMax = kT_fargndpRtPsBytes > kTwinPsMax8 ? kT_fargndpRtPsBytes : kTwinPsMax8;

/* everything the shaded draw reads: the census, GL's vertex array, element range, blocks, loose uniforms, raster state.
 * Indices GL_UNSIGNED_SHORT triangles, or 3-vertex patches for a tessellated variant (bsshape's drawElements). */
struct WaterRun
{
	int w = 0, h = 0;               //!< the target's size
	unsigned color = 0;             //!< the tone frame's colour (toneFrameIs), or the ray target's (rayDepth set)
	unsigned rayDepth = 0;          //!< lane VKWATER4: the water ray pass's depth twin (waterRayDepth); 0: the tone frame
	                                //!< lane VKFLIGHT10 (twinRun): the obscurance g-buffer's depth-stencil (color its RGBA32F)
	std::uintptr_t colorKey = 0;    //!< native Vulkan (viewIsNative): ray/gbuf color sharedTarget key (0: tone frame)
	std::uintptr_t rayDepthKey = 0; //!< native Vulkan (viewIsNative): ray/gbuf depth sharedTarget key (0: tone frame)
	int variant = kWaterLook;       //!< the caller's (waterVariantOf GL's program), before waterStateOf
	WaterCensus census;
	WaterAttrib attr[kWaterAttribs];
	unsigned ebo = 0;
	long long eboBytes = 0;
	const void * eboCpuPtr = nullptr; //!< native Vulkan (viewIsNative): CPU uint16 index buffer data (eboBytes = size)
	long long idxOff = 0;           //!< bytes into the element buffer
	int count = 0, baseVertex = 0;
	WaterUbo global, shadow, skin;  //!< globalUniforms (vs b41 + ps b1), wwShadowFrame (ps b0), skinningUniforms (vs b40)
	std::uint8_t vsLoose[kT_waterVsBytes] = {}, hsLoose[kT_waterHsBytes] = {}, dsLoose[kT_waterDsBytes] = {};
	std::uint8_t psLoose[kTwinPsMax] = {};  //!< the variant's pixel table (waterTables) or the rings' (lane VKFAR2)
	int psBytes = kT_waterPsBytes;  //!< lane VKFAR2: the pixel twin's block (twinStateOf's table)
	int patchVerts = 3;             //!< GL_PATCH_VERTICES (a tessellated variant)
	int vp[4] = {}, scissor[4] = {};
	bool scissorOn = false, cullOn = false, depthTest = true, depthMask = true, blend = false, stencil = false;
	bool colorMask[4] = { true, true, true, true };
	unsigned cullFace = 0x0405, frontFace = 0x0901, depthFunc = 0x0203;
	//! lane VKFLIGHT10: GL's stencil state while its test is on (front, back): func, ref, value mask, write mask, sfail, dpfail, dppass
	int stFront[7] = { 0x0207, 0, 0xFF, 0xFF, 0x1E00, 0x1E00, 0x1E00 }, stBack[7] = { 0x0207, 0, 0xFF, 0xFF, 0x1E00, 0x1E00, 0x1E00 };
	bool polyOffset = false;
	// lane VKFAR2: GL's polygon offset (factor, units), FRAMEBUFFER_SRGB, the second draw buffer (GL_NONE 0), the commands
	float polyFactor = 0.0f, polyUnits = 0.0f;
	bool srgb = false;
	unsigned drawBuf1 = 0;
	std::vector<WaterCmd> cmds;     //!< far rings: instanced commands (empty: one draw of count from idxOff / baseVertex)
	std::uintptr_t key = 0;         //!< the twins' keys: key + slot index
	int red = 0;                    //!< gates only: 1 the ps loose block a vec4 off, 2 plain samplers, 4 cull flipped, 8 depth ALWAYS,
	                                //!< 16 water: the tessellation domain's origin upper-left (Vulkan's default, not GL's),
	                                //!< rings (lane VKFAR2): the polygon offset dropped; 32 water: the ds loose block a vec4 off,
	                                //!< 64 the ray depth view keyed on its VkImage handle only (lane VKWATER4), 128 the last
	                                //!< crossing's fence wait reads VK_TIMEOUT (must refuse); twinRun (lane VKFLIGHT10): 512 the
	                                //!< stencil state dropped, 4096 the colour mask ignored (1024 / 2048 are twinRunN's);
	                                //!< 8192 (lane VKFLIGHT13) every run copies its GL inputs (no once-a-frame memo)
};

/* GL current, prog in use, its uniforms set, the shape's vertex array bound: GL's side of the draw into r (the census
 * first: waterCensusOf). count / idxOff / baseVertex / cmds / w / h / color / key are the caller's. ps / nPs / psBytes:
 * the pixel twin's loose block (lane VKFAR2: the water's or the far LOD rings'). */
template <class Fn> void twinStateOf( Fn * fn, unsigned prog, WaterRun & r, const FxField * ps, int nPs, int psBytes )
{
	waterCensusOf( fn, prog, r.census );
	int was = 0;
	fn->glGetIntegerv( 0x8F36, &was );  // GL_COPY_READ_BUFFER binding
	auto bytesOf = [&]( unsigned b ) -> long long {
		if ( !b )
			return 0;
		int n = 0;
		fn->glBindBuffer( 0x8F36, b );
		fn->glGetBufferParameteriv( 0x8F36, 0x8764, &n );  // GL_BUFFER_SIZE
		return n;
	};
	for ( int i = 0; i < kWaterAttribs; i++ ) {
		WaterAttrib & a = r.attr[i];
		a = WaterAttrib();
		const unsigned l = unsigned( kWaterVsIn[i].gl );
		int on = 0, size = 4, stride = 0, type = 0x1406, norm = 0, integer = 0, div = 0, buf = 0;
		fn->glGetVertexAttribiv( l, 0x8622, &on );      // ENABLED
		fn->glGetVertexAttribiv( l, 0x8623, &size );
		fn->glGetVertexAttribiv( l, 0x8624, &stride );
		fn->glGetVertexAttribiv( l, 0x8625, &type );
		fn->glGetVertexAttribiv( l, 0x886A, &norm );
		fn->glGetVertexAttribiv( l, 0x88FD, &integer );
		fn->glGetVertexAttribiv( l, 0x88FE, &div );
		fn->glGetVertexAttribiv( l, 0x889F, &buf );     // BUFFER_BINDING
		void * p = nullptr;
		fn->glGetVertexAttribPointerv( l, 0x8645, &p );
		fn->glGetVertexAttribfv( l, 0x8626, a.cur );    // CURRENT_VERTEX_ATTRIB
		a.on = on != 0;
		a.size = size;
		a.stride = stride;
		a.type = unsigned( type );
		a.norm = norm != 0;
		a.integer = integer != 0;
		a.divisor = div;
		a.buf = unsigned( buf );
		a.off = reinterpret_cast<std::uintptr_t>( p );
		a.bufBytes = a.on ? bytesOf( a.buf ) : 0;
	}
	int ebo = 0;
	fn->glGetIntegerv( 0x8895, &ebo );  // GL_ELEMENT_ARRAY_BUFFER_BINDING (the vertex array's)
	r.ebo = unsigned( ebo );
	r.eboBytes = bytesOf( r.ebo );
	auto ubo = [&]( const char * name, WaterUbo & u ) {
		u = WaterUbo();
		const unsigned bi = fn->glGetUniformBlockIndex( prog, name );
		if ( bi == 0xFFFFFFFFu )
			return;
		int bp = 0, need = 0, b = 0;
		fn->glGetActiveUniformBlockiv( prog, bi, 0x8A3F, &bp );    // GL_UNIFORM_BLOCK_BINDING
		fn->glGetActiveUniformBlockiv( prog, bi, 0x8A40, &need );  // GL_UNIFORM_BLOCK_DATA_SIZE
		u.need = need;
		fn->glGetIntegeri_v( 0x8A28, unsigned( bp ), &b );         // GL_UNIFORM_BUFFER_BINDING
		u.buf = unsigned( b );
		if ( !u.buf )
			return;
		long long st = 0, sz = 0;
		fn->glGetInteger64i_v( 0x8A29, unsigned( bp ), &st );      // START / SIZE (0: the whole buffer)
		fn->glGetInteger64i_v( 0x8A2A, unsigned( bp ), &sz );
		u.bufBytes = bytesOf( u.buf );
		u.off = st;
		u.size = sz > 0 ? sz : u.bufBytes - st;
	};
	ubo( "globalUniforms", r.global );
	ubo( "wwShadowFrame", r.shadow );
	ubo( "skinningUniforms", r.skin );
	fn->glBindBuffer( 0x8F36, unsigned( was ) );
	fxPack( fn, prog, kT_waterVs, int( sizeof( kT_waterVs ) / sizeof( kT_waterVs[0] ) ), r.vsLoose );
	fxPack( fn, prog, ps, nPs, r.psLoose );
	r.psBytes = psBytes;
	fn->glGetIntegerv( 0x0BA2, r.vp );       // GL_VIEWPORT
	fn->glGetIntegerv( 0x0C10, r.scissor );  // GL_SCISSOR_BOX
	r.scissorOn = fn->glIsEnabled( 0x0C11 ) != 0;
	r.cullOn = fn->glIsEnabled( 0x0B44 ) != 0;
	r.depthTest = fn->glIsEnabled( 0x0B71 ) != 0;
	r.blend = fn->glIsEnabled( 0x0BE2 ) != 0;
	r.stencil = fn->glIsEnabled( 0x0B90 ) != 0;
	if ( r.stencil ) {  // lane VKFLIGHT10: GL_STENCIL_FUNC, REF, VALUE_MASK, WRITEMASK, FAIL, PASS_DEPTH_FAIL, PASS_DEPTH_PASS (+ BACK_)
		static const unsigned kFront[7] = { 0x0B92, 0x0B97, 0x0B93, 0x0B98, 0x0B94, 0x0B95, 0x0B96 };
		static const unsigned kBack[7] = { 0x8800, 0x8CA3, 0x8CA4, 0x8CA5, 0x8801, 0x8802, 0x8803 };
		for ( int k = 0; k < 7; k++ ) {
			fn->glGetIntegerv( kFront[k], &r.stFront[k] );
			fn->glGetIntegerv( kBack[k], &r.stBack[k] );
		}
	}
	r.polyOffset = fn->glIsEnabled( 0x8037 ) != 0;  // GL_POLYGON_OFFSET_FILL
	int cf = 0, ff = 0, df = 0;
	fn->glGetIntegerv( 0x0B45, &cf );  // GL_CULL_FACE_MODE
	fn->glGetIntegerv( 0x0B46, &ff );  // GL_FRONT_FACE
	fn->glGetIntegerv( 0x0B74, &df );  // GL_DEPTH_FUNC
	r.cullFace = unsigned( cf );
	r.frontFace = unsigned( ff );
	r.depthFunc = unsigned( df );
	unsigned char dm = 1, cm[4] = { 1, 1, 1, 1 };
	fn->glGetBooleanv( 0x0B72, &dm );  // GL_DEPTH_WRITEMASK
	fn->glGetBooleanv( 0x0C23, cm );   // GL_COLOR_WRITEMASK
	r.depthMask = dm != 0;
	for ( int k = 0; k < 4; k++ )
		r.colorMask[k] = cm[k] != 0;
	fn->glGetFloatv( 0x8038, &r.polyFactor );  // GL_POLYGON_OFFSET_FACTOR
	fn->glGetFloatv( 0x2A00, &r.polyUnits );   // GL_POLYGON_OFFSET_UNITS
	r.srgb = fn->glIsEnabled( 0x8DB9 ) != 0;  // GL_FRAMEBUFFER_SRGB
	int db1 = 0;
	fn->glGetIntegerv( 0x8826, &db1 );         // GL_DRAW_BUFFER1
	r.drawBuf1 = unsigned( db1 );
}

template <class Fn> void waterStateOf( Fn * fn, unsigned prog, WaterRun & r )
{
	const WaterTables & t = waterTables( r.variant );
	twinStateOf( fn, prog, r, t.ps, t.psN, t.psBytes );
	if ( t.tess ) {  // lane VKWATER3 item 4
		fxPack( fn, prog, kT_waterHs, waterN( kT_waterHs ), r.hsLoose );
		fxPack( fn, prog, kT_waterDs, waterN( kT_waterDs ), r.dsLoose );
		fn->glGetIntegerv( 0x8E72, &r.patchVerts );  // GL_PATCH_VERTICES
	}
}

//! lane VKFAR2: the far LOD rings' side (fo4_cellcsm's twin), the rings' vertex array bound
template <class Fn> void farLodStateOf( Fn * fn, unsigned prog, WaterRun & r )
{
	twinStateOf( fn, prog, r, kT_farlodPs, int( sizeof( kT_farlodPs ) / sizeof( kT_farlodPs[0] ) ), kT_farlodPsBytes );
}

//! lane VKFAR3: the far ground's side (fo4_cellcsmfgl's twin), the ring-0 terrain shape's vertex array bound
template <class Fn> void farGroundStateOf( Fn * fn, unsigned prog, WaterRun & r )
{
	twinStateOf( fn, prog, r, kT_fargndPs, int( sizeof( kT_fargndPs ) / sizeof( kT_fargndPs[0] ) ), kT_fargndPsBytes );
}

//! lane VKGROUND3: far ground mode 2's side (fo4_cellcsmfgp's twin: Live, cached pages), the same vertex array
template <class Fn> void farGroundLiveStateOf( Fn * fn, unsigned prog, WaterRun & r )
{
	twinStateOf( fn, prog, r, kT_fargndpPs, int( sizeof( kT_fargndpPs ) / sizeof( kT_fargndpPs[0] ) ), kT_fargndpPsBytes );
}

//! lane VKFAR26: the far LOD rings' RT GI side (fo4_cellcsm under the RT keys): v 1 the all-on key, 2 the DG key
template <class Fn> void farLodRtStateOf( Fn * fn, unsigned prog, WaterRun & r, int v )
{
	if ( v == 2 )
		twinStateOf( fn, prog, r, kT_farlodDgPs, int( sizeof( kT_farlodDgPs ) / sizeof( kT_farlodDgPs[0] ) ), kT_farlodDgPsBytes );
	else
		twinStateOf( fn, prog, r, kT_farlodRtPs, int( sizeof( kT_farlodRtPs ) / sizeof( kT_farlodRtPs[0] ) ), kT_farlodRtPsBytes );
}

/* lane VKGROUND11: the far ground's RT GI side (fo4_cellcsmfgl under the RT keys): v 1 the all-on key, 2 the DG key. GL's
 * program has no location for cellCenter / cellRoomsDims (fxPack skips them): the pixel block is zeroed first so they pack
 * as 0, as GL reads them, never a reused run's bytes (red 1's loop bounds cellAmboCount / cellGiFineN read them) */
template <class Fn> void farGroundRtStateOf( Fn * fn, unsigned prog, WaterRun & r, int v )
{
	for ( std::uint8_t & b : r.psLoose )
		b = 0;
	if ( v == 2 )
		twinStateOf( fn, prog, r, kT_fargndDgPs, int( sizeof( kT_fargndDgPs ) / sizeof( kT_fargndDgPs[0] ) ), kT_fargndDgPsBytes );
	else
		twinStateOf( fn, prog, r, kT_fargndRtPs, int( sizeof( kT_fargndRtPs ) / sizeof( kT_fargndRtPs[0] ) ), kT_fargndRtPsBytes );
}

//! lane VKGROUND18: far ground mode 2's RT GI side (fo4_cellcsmfgp under the RT keys), the pixel block zeroed first as above
template <class Fn> void farGroundLiveRtStateOf( Fn * fn, unsigned prog, WaterRun & r, int v )
{
	for ( std::uint8_t & b : r.psLoose )
		b = 0;
	if ( v == 2 )
		twinStateOf( fn, prog, r, kT_fargndpDgPs, int( sizeof( kT_fargndpDgPs ) / sizeof( kT_fargndpDgPs[0] ) ), kT_fargndpDgPsBytes );
	else
		twinStateOf( fn, prog, r, kT_fargndpRtPs, int( sizeof( kT_fargndpRtPs ) / sizeof( kT_fargndpRtPs[0] ) ), kT_fargndpRtPsBytes );
}

//! lane VKWATER1: the device's side of the verdict (vkwater.inc)
WaterCaps waterCaps();
/*! lane VKWATER2: one census input's twin on the present device, GL current: sharedTarget (colour, integer, depth 2D /
 * 3D / array), VKFAR1's farTwin (BC 2D / array, cube-map arrays) or farTexelBuffer (texel buffers). false: why */
bool waterTwin( std::uintptr_t key, const WaterSlot & s, unsigned & tex, std::string & why );
void waterTwinDrop( std::uintptr_t key, const WaterSlot & s );
//! one water draw stayed on GL (why: the verdict or the route's reason; variant: its twin, -1 none)
void waterOnGl( const char * why, int variant = -1 );
struct WaterStat
{
	int gl = 0, census = 0;
	std::string glWhy;
	double censusMs = 0.0;
	int vk[kWaterVariants] = {}, glV[kWaterVariants] = {};	// lane VKWATER4: per twin (look / d / m / p / dp / off)
};
WaterStat takeWaterStat();
void waterCensusTook( double ms );
/*! lane VKWATER3: the shaded water draw (r.variant's twins: fo4_default vs [+ fo4_waterdisp hs + ds] + the pixel twin)
 * into the tone frame on Vulkan, one crossing. false: why; nothing drawn (GL draws the shape) */
bool waterRun( const WaterRun & r, std::string & why );
/*! lane VKWATER4: the water ray pass's depth on the present device: a shared twin (key, w x h, GL's renderbuffer format,
 * D24S8 or D32F_S8, 1 sample) GL copies the renderbuffer rb into, once a pass (the pass writes no depth). false: why */
bool waterRayDepth( std::uintptr_t key, unsigned rb, unsigned glFmt, int w, int h, unsigned & tex, std::string & why,
	bool srcTex = false );  // lane VKAO3: srcTex: rb is a 2D texture (the AO pass's shared depth while the view is on Vulkan)
#ifdef WW_VKPRESENT_NO_QT
/*! harness only (waterdraw, WW_WATERDRAW_RAYREUSE): frees the ray depth twin at key and remakes it at glFmt (same size)
 * up to 8 times until the new VkImage has the freed one's handle value. Tries on a hit, 0: 8 misses, -1: no twin at key,
 * -2: the remake failed (why) */
int waterRayForceReuse( std::uintptr_t key, unsigned glFmt, std::string & why );
#endif
//! what waterRun cannot take on this device (empty: none)
std::string waterDrawRefusal();
FxStat takeWaterDrawStat();
/*! lane VKFAR2: the far LOD rings (fo4_default vs + fo4_cellcsm FOGLEAK + FRAME_UBO ps twins; r from farLodStateOf, r.cmds
 * the instanced commands) into the tone frame on Vulkan, one crossing. false: why; nothing drawn (GL draws the rings) */
bool farLodRun( const WaterRun & r, std::string & why );
std::string farLodDrawRefusal();
FxStat takeFarLodDrawStat();
//! one far LOD rings draw stayed on GL (why: the route's reason or farLodRun's)
void farLodOnGl( const char * why );
WaterStat takeFarLodGlStat();
/*! lane VKFAR3 (row G3): the far ground's ring-0 terrain (fo4_default vs + fo4_cellcsmfgl FOGLEAK + FRAME_UBO ps twins; r from
 * farGroundStateOf, r.cmds one command for the shape) into the tone frame on Vulkan, one crossing. false: why (GL draws it) */
bool farGroundRun( const WaterRun & r, std::string & why );
std::string farGroundDrawRefusal();
FxStat takeFarGroundDrawStat();
//! one far-ground draw stayed on GL (why: the route's reason or farGroundRun's)
void farGroundOnGl( const char * why );
WaterStat takeFarGroundGlStat();
/*! lane VKFAR26: the far LOD rings under an RT GI key (fargnd_view_vs + fo4_cellcsm's RT twin: v 1 the all-on key RESTIR +
 * RTDDGI + CASCADES, v 2 the DG key RTDDGI + CASCADES; r from farLodRtStateOf) into the tone frame, one crossing. false: why */
bool farLodRtRun( const WaterRun & r, int v, std::string & why );
std::string farLodRtDrawRefusal( int v );
FxStat takeFarLodRtDrawStat( int v );
/*! lane VKGROUND11: the far ground's ring-0 terrain under an RT GI key (fargnd_view_vs + fo4_cellcsmfgl's RT twin: v 1 the
 * all-on key, v 2 the DG key; r from farGroundRtStateOf, one command a shape) into the tone frame, one crossing (no queue:
 * flush mode 1's base queue first). false: why (GL draws it) */
bool farGroundRtRun( const WaterRun & r, int v, std::string & why );
std::string farGroundRtDrawRefusal( int v );
FxStat takeFarGroundRtDrawStat( int v );
/*! lane VKGROUND18: far ground mode 2 (fo4_cellcsmfgp's RT twin) under an RT GI key: v 1 the all-on key (kind 25), v 2 the
 * DG key (kind 26); r from farGroundLiveRtStateOf, one command a shape. Flushes mode 1's queue first. false: why (GL draws it) */
bool farGroundLiveRtRun( const WaterRun & r, int v, std::string & why );
std::string farGroundLiveRtDrawRefusal( int v );
FxStat takeFarGroundLiveRtDrawStat( int v );
/*! lane VKFAR4 (batching): the frame's ring-0 tiles in one crossing a batch (twinRunN: per-draw host slices and sets).
 * farGroundQueue checks and readies r (false: why, GL draws it) and holds a copy; farGroundFlush draws the queue (before
 * any other draw into the frame, before the bindless arena moves, at the end of the shapes). A failed flush loses its
 * tiles this frame and turns batching off (one crossing a tile after). farGroundRunN: n draws now (gates). */
struct TwinBatchStat
{
	int crossings = 0, draws = 0, lost = 0, slips = 0;
	bool off = false;
	std::string offWhy;
};
bool farGroundQueue( const WaterRun & r, std::string & why );
bool farGroundFlush( std::string & why );
int farGroundQueued();
bool farGroundRunN( const WaterRun * const * rs, int n, std::string & why );
TwinBatchStat takeFarGroundBatchStat();
/*! lane VKFLIGHT14 (frame time 1b): the far ground RT / DG twin (v 1 / 2) batched as the base twin. farGroundRtQueue checks
 * and readies r (the half-rate refusal, twinReadyN; false: why, GL draws it) into the same queue, one twin a batch (a twin
 * change flushes first), so every farGroundFlush site flushes it. farGroundRtRunN: n draws now (gates). The AO g-buffer
 * draws stay single (farGroundRtRun). takeFarGroundRtBatchStat( v ): that twin's crossings / draws; lost counts both twins. */
bool farGroundRtQueue( const WaterRun & r, int v, std::string & why );
bool farGroundRtRunN( const WaterRun * const * rs, int n, int v, std::string & why );
TwinBatchStat takeFarGroundRtBatchStat( int v );
/*! lane VKFLIGHT18 (frame time): the far LOD rings' RT / DG twins (v 1 / 2) in the same queue (FgQueue v 3 / 4): farLodRtQueue
 * readies r (the half-rate refusal, twinReadyN; false: why, the caller flushes and GL draws it); an AO g-buffer draw (rayDepth)
 * flushes and runs alone. farLodRtRunN: n draws now (gates). takeFarLodRtBatchStat( v ): that twin's crossings / draws. */
bool farLodRtQueue( const WaterRun & r, int v, std::string & why );
bool farLodRtRunN( const WaterRun * const * rs, int n, int v, std::string & why );
TwinBatchStat takeFarLodRtBatchStat( int v );
/*! lane VKFLIGHT18: fxWork's GPU time of one kind (TwinSpec kind: 5 rings, 21 / 22 rings RT / DG, 9 far ground, 23 / 24 its RT / DG)
 * since the last take, from TOP / BOTTOM timestamps (after GL's semaphore: Vulkan's own work, not the drain); n timed crossings,
 * miss: samples not ready at the next crossing (all kinds). fxGpuTimed: the queue has timestamps. */
void takeFxGpu( int kind, double & ms, int & n, int & miss );
bool fxGpuTimed();
/*! lane VKGROUND3: far ground mode 2 (Show > Far ground: Live, cached pages; fo4_default vs + fo4_cellcsmfgp FOGLEAK +
 * FRAME_UBO ps twins; r from farGroundLiveStateOf, one command a shape) into the tone frame, one crossing. Flushes mode 1's
 * queue first. false: why (GL draws it) */
bool farGroundLiveRun( const WaterRun & r, std::string & why );
std::string farGroundLiveDrawRefusal();
FxStat takeFarGroundLiveDrawStat();
void farGroundLiveOnGl( const char * why );
WaterStat takeFarGroundLiveGlStat();
}

#ifndef WW_VKPRESENT_NO_QT
namespace WwVkPresent
{
//! the water's route line ("vk water:"), one a 5 s window while the view is on Vulkan
void waterSay( bool wanted, const char * glWhy );
//! lane VKFAR2: the far LOD rings' route line ("vk far: LOD rings"), the same shape
void farLodSay( bool wanted, const char * glWhy );
//! lane VKFAR3: the far ground's route line ("vk farground:"), the same shape
void farGroundSay( bool wanted, const char * glWhy );
//! lane VKGROUND3: far ground mode 2's route line ("vk fargroundlive:"), the same shape
void farGroundLiveSay( bool wanted, const char * glWhy );
}
#endif
