#ifndef WW_VKAIRINJECT_H
#define WW_VKAIRINJECT_H

/* Lane VKAIR5 (2026-11-16): the air inject's stage 0 (cellvolair.cpp vaPassInner, the first drawShape: each froxel column's
 * opaque ray distances (far, near) into the RG32F tile) on the present device. GL draws one full-screen quad (viewport
 * cols x rows) with cell_volair at volStage 0 reading volGbuf (the shared D24S8 depth, or the AO pass's RGBA32F g-buffer);
 * here: one colour-only render pass over the SHARED RG32F tile (LOAD / STORE, GENERAL), one draw of 6 vertices, GL's b31
 * as is. Only volGbuf is fed: every other declared image reads a zero view and every texel buffer a 16-byte zero buffer, so
 * the inject's volumes, cascades and atlases are never copied. The twins: airinject_view_vs + airinject_view_ps (the default
 * key) or airinject_view_rt_ps (the all-on RT GI key). Gate: tests/vkframe/airinjectview.sh. */

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "features/vkframe/vkwater.h"
#include "features/vkframe/vkairinject_tables.h"

namespace WwVkPresent
{
//! Wave 150D.3B: pure-Vulkan native binding for cell_volair passes (stage 0 / 1 / 4)
struct AirNativeBind
{
	const char * name = nullptr;
	std::uintptr_t key = 0;  //!< sharedTargetNative / farTwinNative / farTexelBufferNative key
	bool isTexelBuf = false;
	bool isFarTwin = false;
	bool isRtBuf = false;    //!< rtBufOf(name) ("cellDdgiAtlas", "cellRestir")
	unsigned magF = 0x2601, minF = 0x2601;
	unsigned wrap[3] = { 0x812F, 0x812F, 0x812F };
	unsigned cmpMode = 0, cmpFunc = 0x0203;
	int levels = 1;
};

struct AirNativeIn
{
	const void * globalUbo = nullptr;
	std::size_t globalBytes = 0;
	const void * shadowUbo = nullptr;
	std::size_t shadowBytes = 0;
	std::vector<AirNativeBind> binds;

	void addImg( const char * nm, std::uintptr_t k, unsigned minF = 0x2601, unsigned magF = 0x2601,
		unsigned wrapS = 0x812F, unsigned wrapT = 0x812F, unsigned wrapR = 0x812F, int levels = 1,
		bool farTwin = false, unsigned cmpMode = 0, unsigned cmpFunc = 0x0203 )
	{
		AirNativeBind b;
		b.name = nm;
		b.key = k;
		b.isFarTwin = farTwin;
		b.magF = magF;
		b.minF = minF;
		b.wrap[0] = wrapS;
		b.wrap[1] = wrapT;
		b.wrap[2] = wrapR;
		b.cmpMode = cmpMode;
		b.cmpFunc = cmpFunc;
		b.levels = levels;
		binds.push_back( b );
	}
	void addBuf( const char * nm, std::uintptr_t k )
	{
		AirNativeBind b;
		b.name = nm;
		b.key = k;
		b.isTexelBuf = true;
		binds.push_back( b );
	}
	void addRtBuf( const char * nm )
	{
		AirNativeBind b;
		b.name = nm;
		b.isTexelBuf = true;
		b.isRtBuf = true;
		binds.push_back( b );
	}
};

//! Wave 150D.3B: pure-C++ std140 loose-uniform packer matching fxPack() layout (zero GL calls)
struct FxNativePack
{
	const FxField * tab = nullptr;
	int n = 0;
	std::uint8_t * out = nullptr;
	int outBytes = 0;

	FxNativePack( const FxField * t, int cnt, std::uint8_t * dst, int bytes )
		: tab( t ), n( cnt ), out( dst ), outBytes( bytes )
	{
		if ( out && outBytes > 0 )
			std::memset( out, 0, std::size_t( outBytes ) );
	}
	template <std::size_t B>
	FxNativePack( const FxField * t, int cnt, std::uint8_t ( &dst )[B] )
		: FxNativePack( t, cnt, dst, int( B ) )
	{}
	const FxField * find( const char * name ) const
	{
		for ( int i = 0; i < n; i++ )
			if ( std::strcmp( tab[i].name, name ) == 0 )
				return &tab[i];
		return nullptr;
	}
	void setI( const char * name, int v, int elem = 0 ) const
	{
		const FxField * f = find( name );
		if ( !f || elem < 0 || elem >= f->count )
			return;
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		const int off = f->offset + elem * stride;
		if ( off + 4 > outBytes )
			return;
		if ( f->isInt ) {
			std::int32_t x = v;
			std::memcpy( out + off, &x, 4 );
		} else {
			float x = float( v );
			std::memcpy( out + off, &x, 4 );
		}
	}
	void setIv( const char * name, const int * v, int words, int elem = 0 ) const
	{
		const FxField * f = find( name );
		if ( !f || !v || elem < 0 || elem >= f->count )
			return;
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		const int w = words < f->words ? words : f->words;
		const int off = f->offset + elem * stride;
		if ( off + w * 4 > outBytes )
			return;
		for ( int i = 0; i < w; i++ ) {
			if ( f->isInt ) {
				std::int32_t x = v[i];
				std::memcpy( out + off + i * 4, &x, 4 );
			} else {
				float x = float( v[i] );
				std::memcpy( out + off + i * 4, &x, 4 );
			}
		}
	}
	void setF( const char * name, float v, int elem = 0 ) const
	{
		const FxField * f = find( name );
		if ( !f || elem < 0 || elem >= f->count )
			return;
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		const int off = f->offset + elem * stride;
		if ( off + 4 > outBytes )
			return;
		if ( f->isInt ) {
			std::int32_t x = int( v );
			std::memcpy( out + off, &x, 4 );
		} else {
			std::memcpy( out + off, &v, 4 );
		}
	}
	void setFv( const char * name, const float * v, int words, int elem = 0 ) const
	{
		const FxField * f = find( name );
		if ( !f || !v || elem < 0 || elem >= f->count )
			return;
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		const int w = words < f->words ? words : f->words;
		const int off = f->offset + elem * stride;
		if ( off + w * 4 > outBytes )
			return;
		for ( int i = 0; i < w; i++ )
			std::memcpy( out + off + i * 4, &v[i], 4 );
	}
	void setFvArray( const char * name, const float * v, int wordsPerElem, int count ) const
	{
		const FxField * f = find( name );
		if ( !f || !v )
			return;
		const int c = count < f->count ? count : f->count;
		const int w = wordsPerElem < f->words ? wordsPerElem : f->words;
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		for ( int e = 0; e < c; e++ ) {
			const int off = f->offset + e * stride;
			if ( off + w * 4 > outBytes )
				break;
			for ( int i = 0; i < w; i++ )
				std::memcpy( out + off + i * 4, &v[e * wordsPerElem + i], 4 );
		}
	}
	void setIvArray( const char * name, const int * v, int wordsPerElem, int count ) const
	{
		const FxField * f = find( name );
		if ( !f || !v )
			return;
		const int c = count < f->count ? count : f->count;
		const int w = wordsPerElem < f->words ? wordsPerElem : f->words;
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		for ( int e = 0; e < c; e++ ) {
			const int off = f->offset + e * stride;
			if ( off + w * 4 > outBytes )
				break;
			for ( int i = 0; i < w; i++ ) {
				std::int32_t x = v[e * wordsPerElem + i];
				std::memcpy( out + off + i * 4, &x, 4 );
			}
		}
	}
	//! GL column-major mat<cols>x<rows> (e.g. mat4: 16 floats, mat3: 9 floats)
	void setMat( const char * name, const float * colMajor, int cols, int rows, int elem = 0 ) const
	{
		const FxField * f = find( name );
		if ( !f || !colMajor || f->cols <= 0 || elem < 0 || elem >= f->count )
			return;
		const int stride = 16 * f->cols;
		const int nc = cols < f->cols ? cols : f->cols;
		const int nr = rows < f->words ? rows : f->words;
		const int base = f->offset + elem * stride;
		for ( int c = 0; c < nc; c++ ) {
			const int off = base + 16 * c;
			if ( off + nr * 4 > outBytes )
				break;
			for ( int r = 0; r < nr; r++ )
				std::memcpy( out + off + r * 4, &colMajor[c * rows + r], 4 );
		}
	}
	// Shorthand helpers
	void i1( const char * name, int v, int elem = 0 ) const { setI( name, v, elem ); }
	void i2( const char * name, int a, int b, int elem = 0 ) const { const int v[2] = { a, b }; setIv( name, v, 2, elem ); }
	void i4( const char * name, int a, int b, int c, int d, int elem = 0 ) const { const int v[4] = { a, b, c, d }; setIv( name, v, 4, elem ); }
	void i1v( const char * name, const int * v, int count ) const { setIvArray( name, v, 1, count ); }
	void f1( const char * name, float v, int elem = 0 ) const { setF( name, v, elem ); }
	void f2( const char * name, float a, float b, int elem = 0 ) const { const float v[2] = { a, b }; setFv( name, v, 2, elem ); }
	void f3( const char * name, float a, float b, float c, int elem = 0 ) const { const float v[3] = { a, b, c }; setFv( name, v, 3, elem ); }
	void f4( const char * name, float a, float b, float c, float d, int elem = 0 ) const { const float v[4] = { a, b, c, d }; setFv( name, v, 4, elem ); }
	void f1v( const char * name, const float * v, int count ) const { setFvArray( name, v, 1, count ); }
	void f3v( const char * name, const float * v, int count ) const { setFvArray( name, v, 3, count ); }
	void f4v( const char * name, const float * v, int count ) const { setFvArray( name, v, 4, count ); }
	void m3( const char * name, const float * colMajor, int elem = 0 ) const { setMat( name, colMajor, 3, 3, elem ); }
	void m4( const char * name, const float * colMajor, int elem = 0 ) const { setMat( name, colMajor, 4, 4, elem ); }
};

/*! the pass: GL's program (in use, its uniforms set, volGbuf on its unit), its pixel stage's loader defines (Program::wwDefs),
 * the RT GI variant or not, the tile's size and its shared target's key; red (route reds, the gate's): 1 fogDistScale doubled,
 * 2 volGbufZ flipped, 4 volGbufSize.x one short, 8 volDims.y one more (b31 fields only) */
struct AirInjectRun
{
	unsigned prog = 0;
	std::string wwDefs;
	bool rt = false;
	int cols = 0, rows = 0;
	std::uintptr_t tileKey = 0;
	int red = 0;
	AirNativeIn native;
};

struct AirInjectStat
{
	int runs = 0, copies = 0, fails = 0, gl = 0, pipelines = 0;
	double cpuMs = 0.0, maxMs = 0.0, buildMs = 0.0;
	std::string failWhy, glWhy;
};

//! the pixel stage's loader defines each twin is built for (Program::wwDefs)
inline const char * airInjectKey( bool rt )
{
	return rt ? "WW_CELL_AIR_SKYVIEW+WW_CELL_FOGLEAK+WW_CELL_RESTIR+WW_CELL_RTDDGI+WW_CELL_RTDDGI_CASCADES+WW_FRAME_UBO"
		: "WW_CELL_AIR_SKYVIEW+WW_CELL_FOGLEAK+WW_FRAME_UBO";
}

//! the run on the present device, GL's state already read into s (vkairinject.inc)
bool airInjectRunState( const AirInjectRun & r, WaterRun & s, std::string & why );
//! "" when the device can take a run now
std::string airInjectRefusal();
void airInjectOnGl( const char * why );
AirInjectStat takeAirInjectStat();
//! the route's WaterRun (big: the loose blocks), in its own state; GL's thread only
WaterRun & airInjectScratch();

//! GL current, r.prog in use with its uniforms and volGbuf bound: GL's side read, then the run
template <class GL> bool airInjectRun( const AirInjectRun & r, GL & fn, std::string & why )
{
	WaterRun & s = airInjectScratch();
	s = WaterRun();
	if ( r.rt )
		twinStateOf( &fn, r.prog, s, kT_airinjectRtPs, int( sizeof( kT_airinjectRtPs ) / sizeof( kT_airinjectRtPs[0] ) ), kT_airinjectRtPsBytes );
	else
		twinStateOf( &fn, r.prog, s, kT_airinjectPs, int( sizeof( kT_airinjectPs ) / sizeof( kT_airinjectPs[0] ) ), kT_airinjectPsBytes );
	return airInjectRunState( r, s, why );
}
}  // namespace WwVkPresent

#endif
