#include "features/water/cellocean.h"
#include "wwswitch.h"
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED

#include "gl/cellunits.h"
#include "gl/celllooks.h"
#include "features/water/cellwater.h"
#include "cellworldanim.h"
#include "features/water/oceanspectrum.h"
#include "features/vkframe/vkpresent.h"
#include "features/vkframe/vkobjmesh.h"
#include "gl/glscene.h"
#include "gl/renderer.h"

#include <QDebug>
#include <QHash>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace
{

constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP
constexpr int kW = WwOcean::kN * WwOcean::kTiles;	// the spectrum's six tiles side by side
constexpr int kLevels = 8;	// 128 .. 1

struct OceanGpu
{
	GLuint h0 = 0, q = 0, ping[2][2] = {}, fb[2] = {}, arrB = 0, arrC = 0, arrD = 0, fbArr = 0, qry[4] = {};
	bool ok = false, pending[2] = {};
	int cur = 0;
	double U = -1.0, swell = -1.0;	// the wind the uploaded h0 is for
	// lane VKWATER4 (G5): while the ocean runs on Vulkan, h0 / q and the arrays are shared targets (keys vKey + 0 h0,
	// + 1 q, + 2 + set * 3 + k the arrays B / C / D); set 1 only for red prev. The water samples vArr[vRead] in place
	std::uintptr_t vKey = 0;
	GLuint vh0 = 0, vq = 0, vArr[2][3] = {};
	double vU = -1.0, vSwell = -1.0;
	bool vOn = false, vRefused = false, vBuilt = false;
	float vBuiltPhase = -1.0f;
	double vBuiltU = -1.0, vBuiltSwell = -1.0;
	std::uint64_t vBuiltGen = 0;
	int vRead = 0, vWrote = 0;
};

struct OceanState
{
	WwOcean::SetParams P[2];
	double tail[2] = {}, curv[2] = {};
	double corr[2][2 * WwOcean::kCorrN] = {};	// step 5: the slope correlation tables (the flow's renormalisation)
	double U = 5.0, swell = 0.344;
	bool built = false;	// this frame
	int red = 0;		// 1 old, 2 tile, 4 nopatch, 8 novar, 16 nochop, 32 flat (step 2: no displacement), ... 256 noflow
	double ms = 0.0;
	int frames = 0;
	QString why;
};

OceanState & os()
{
	static OceanState s;
	return s;
}

QHash<Renderer *, OceanGpu> & gpus()
{
	static QHash<Renderer *, OceanGpu> g;
	return g;
}

int redNow()
{
	WW_SWITCH_STATIC( QByteArray, rr, wwEnv( "WW_CELL_WATER_OCEAN_RED" ).trimmed() );
	return rr == "old" ? 1 : rr == "tile" ? 2 : rr == "nopatch" ? 4 : rr == "novar" ? 8 : rr == "nochop" ? 16
		: rr == "flat" ? 32 : rr == "norip" ? 64 : rr == "noglow" ? 128 : rr == "noflow" ? 256
		: rr == "dimglow" ? 512 : rr == "rawflow" ? 1024 : rr == "oldwhite" ? 2048 : rr == "nodetail" ? 4096
		: rr == "densetess" ? 8192 : 0;	// FIX1031B: dimglow = the crest
		// glow's gain before (0.25), rawflow = the bake's flow read as u/s (the waves carried at 1/70 of the river's speed),
		// oldwhite = the whitecap ramp before LATE ITEM 8 (J 0.15..0.55: no whitecap at any wind)
		// FIX1101A (LATE ITEM 1): nodetail = the spectrum alone (no WATR fine layers as its tail, water_detail.glsl)
}

GLuint tex2d( NifSkopeOpenGLContext::GLFunctions * fn, GLint ifmt, int w, int h, GLenum fmt, const float * data )
{
	GLuint t = 0;
	fn->glGenTextures( 1, &t );
	fn->glBindTexture( GL_TEXTURE_2D, t );
	fn->glTexImage2D( GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, GL_FLOAT, data );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	return t;
}

// the bound 2D array's sampling state (the water's linear-mip REPEAT aniso read)
void arrSampling( NifSkopeOpenGLContext::GLFunctions * fn )
{
	fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT );
	fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT );
	fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BASE_LEVEL, 0 );
	fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, kLevels - 1 );
	GLfloat maxAniso = 1.0f;
	fn->glGetFloatv( GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso );
	fn->glTexParameterf( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min( 16.0f, maxAniso ) );
}

GLuint texArr( NifSkopeOpenGLContext::GLFunctions * fn, GLint ifmt )
{
	GLuint t = 0;
	fn->glGenTextures( 1, &t );
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, t );
	for ( int lv = 0; lv < kLevels; lv++ )
		fn->glTexImage3D( GL_TEXTURE_2D_ARRAY, lv, ifmt, WwOcean::kN >> lv, WwOcean::kN >> lv, WwOcean::kTiles, 0, GL_RGBA,
			GL_FLOAT, nullptr );
	arrSampling( fn );
	return t;
}

// lane VKWATER4 (G5): the shared targets, made or kept (sets 1 or 2); false: why (the caller drops them)
bool oceanShare( NifSkopeOpenGLContext::GLFunctions * fn, OceanGpu & g, int sets, std::string & why )
{
	static std::uintptr_t nextKey = 0x4F430000u;	// "OC": 8 keys a renderer
	if ( !g.vKey ) {
		g.vKey = nextKey;
		nextKey += 8;
	}
	bool live = g.vh0 && WwVkPresent::sharedTargetIs( g.vKey, g.vh0 ) && WwVkPresent::sharedTargetIs( g.vKey + 1, g.vq );
	for ( int st = 0; st < sets; st++ )
		for ( int k = 0; k < 3; k++ )
			live = live && WwVkPresent::sharedTargetIs( g.vKey + 2 + std::uintptr_t( st * 3 + k ), g.vArr[st][k] );
	if ( live )
		return true;
	unsigned t = 0;
	if ( !WwVkPresent::sharedTarget( g.vKey, 0, kW, WwOcean::kN, 1, GL_RGBA32F, t, why ) )
		return false;
	g.vh0 = t;
	if ( !WwVkPresent::sharedTarget( g.vKey + 1, 0, kW, WwOcean::kN, 1, GL_R32F, t, why ) )
		return false;
	g.vq = t;
	for ( GLuint x : { g.vh0, g.vq } ) {	// tex2d's state
		fn->glBindTexture( GL_TEXTURE_2D, x );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	}
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	static const GLenum fm[3] = { GL_RGBA16F, GL_RGBA32F, GL_RGBA16F };
	for ( int st = 0; st < sets; st++ )
		for ( int k = 0; k < 3; k++ ) {
			if ( !WwVkPresent::sharedTarget( g.vKey + 2 + std::uintptr_t( st * 3 + k ), 2, WwOcean::kN, WwOcean::kN, WwOcean::kTiles,
					fm[k], t, why, kLevels ) )
				return false;
			g.vArr[st][k] = t;
			fn->glBindTexture( GL_TEXTURE_2D_ARRAY, t );
			arrSampling( fn );
		}
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
	g.vU = g.vSwell = -1.0;	// new h0 / q: uploaded again
	return true;
}

void oceanShareDrop( OceanGpu & g )
{
	for ( std::uintptr_t i = 0; i < 8; i++ )
		WwVkPresent::sharedTargetDrop( g.vKey + i );
	g.vh0 = g.vq = 0;
	std::memset( g.vArr, 0, sizeof( g.vArr ) );
	g.vOn = false;
	g.vBuilt = false;
	g.vU = g.vSwell = -1.0;
}

bool create( NifSkopeOpenGLContext::GLFunctions * fn, OceanGpu & g )
{
	g.h0 = tex2d( fn, GL_RGBA32F, kW, WwOcean::kN, GL_RGBA, nullptr );
	g.q = tex2d( fn, GL_R32F, kW, WwOcean::kN, GL_RED, nullptr );
	fn->glGenFramebuffers( 2, g.fb );
	fn->glGenFramebuffers( 1, &g.fbArr );
	const GLenum bufs[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
	bool ok = true;
	for ( int i = 0; i < 2; i++ ) {
		g.ping[i][0] = tex2d( fn, GL_RGBA32F, kW, WwOcean::kN, GL_RGBA, nullptr );
		g.ping[i][1] = tex2d( fn, GL_RGBA32F, kW, WwOcean::kN, GL_RGBA, nullptr );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fb[i] );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.ping[i][0], 0 );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, g.ping[i][1], 0 );
		fn->glDrawBuffers( 2, bufs );
		ok = ok && fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
	}
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	g.arrB = texArr( fn, GL_RGBA16F );
	g.arrC = texArr( fn, GL_RGBA32F );
	g.arrD = texArr( fn, GL_RGBA16F );	// step 2: the heights and the chop for the displaced water
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fbArr );
	fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.arrB, 0 );
	fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, g.arrC, 0 );
	fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, g.arrD, 0 );
	fn->glDrawBuffers( 3, bufs );
	ok = ok && fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
	fn->glGenQueries( 4, g.qry );
	return ok;
}

void upload( NifSkopeOpenGLContext::GLFunctions * fn, OceanGpu & g, OceanState & s )
{
	WwOcean::params( s.U, s.swell, s.P );
	for ( int k = 0; k < 2; k++ ) {
		WwOcean::tail( k, s.U, s.P[k], s.tail[k], s.curv[k] );
		WwOcean::slopeCorr( k, s.P[k], s.corr[k] );
	}
	std::vector<float> h0, q;
	WwOcean::h0Tiles( s.P, h0, q );
	fn->glBindTexture( GL_TEXTURE_2D, g.h0 );
	fn->glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, kW, WwOcean::kN, GL_RGBA, GL_FLOAT, h0.data() );
	fn->glBindTexture( GL_TEXTURE_2D, g.q );
	fn->glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, kW, WwOcean::kN, GL_RED, GL_FLOAT, q.data() );
	if ( g.vh0 && g.vq ) {	// lane VKWATER4: the shared twins take the same upload (GL's signal publishes it to Vulkan)
		fn->glBindTexture( GL_TEXTURE_2D, g.vh0 );
		fn->glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, kW, WwOcean::kN, GL_RGBA, GL_FLOAT, h0.data() );
		fn->glBindTexture( GL_TEXTURE_2D, g.vq );
		fn->glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, kW, WwOcean::kN, GL_RED, GL_FLOAT, q.data() );
		g.vU = s.U;
		g.vSwell = s.swell;
	}
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	g.U = s.U;
	g.swell = s.swell;
	qInfo().noquote() << QStringLiteral( "cell ocean: spectrum for wind %1 m/s, sea swell %2 m: Hs sea %3 m, fresh %4 m"
		" (Cox-Munk factor %5 / %6)" ).arg( s.U, 0, 'f', 2 ).arg( s.swell, 0, 'f', 3 ).arg( s.P[0].hsSet, 0, 'f', 4 )
		.arg( s.P[1].hsSet, 0, 'f', 4 ).arg( s.P[0].fw, 0, 'f', 3 ).arg( s.P[1].fw, 0, 'f', 3 );
}

void timeRead( NifSkopeOpenGLContext::GLFunctions * fn, OceanGpu & g, OceanState & s, int slot, bool wait )
{
	if ( !g.pending[slot] )
		return;
	if ( !wait || !wwSyncRed() ) {	// lane PERFFIX6: an unfinished query is read next frame
		GLuint avail = 0;
		fn->glGetQueryObjectuiv( g.qry[slot * 2 + 1], GL_QUERY_RESULT_AVAILABLE, &avail );
		if ( !avail )
			return;
	}
	GLuint64 a = 0, b = 0;
	fn->glGetQueryObjectui64v( g.qry[slot * 2], GL_QUERY_RESULT, &a );
	fn->glGetQueryObjectui64v( g.qry[slot * 2 + 1], GL_QUERY_RESULT, &b );
	s.ms = b > a ? double( b - a ) * 1e-6 : 0.0;
	g.pending[slot] = false;
	if ( ++s.frames % 120 == 1 )
		qInfo().noquote() << QStringLiteral( "cell ocean: gpu %1 ms" ).arg( s.ms, 0, 'f', 4 );
}

void quad( Renderer * r )
{
	static const float verts[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = verts;
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
}

// lane VKWATER4 (G5): the spectrum, the 14 FFT stages, the fields and the mips as 31 dispatches on the present device,
// written back into arrB / arrC / arrD level by level (gated EXACT against GL by tests/vkframe/oceanview.sh). keys (the
// shared route): h0, q, B, C, D shared targets; the fields and mips (the *A kernels) write the arrays in place, no copy
bool oceanVk( const OceanGpu & g, const std::uintptr_t * keys, float phase, const float dk[WwOcean::kTiles], std::string & why )
{
	using namespace WwVkPresent;
	constexpr int kN = WwOcean::kN;
	auto img = [&]( GLuint tex, GLenum fmt, int w, int h, bool in, bool out, int tiles, int lv ) {
		LightImage x;
		x.tex = tex;
		x.glFmt = fmt;
		x.w = w;
		x.h = h;
		x.in = in;
		x.out = out;
		x.tiles = tiles;
		x.outLevel = lv;
		return x;
	};
	auto shared = [&]( std::uintptr_t key, GLenum fmt, int w, int h, int lv ) {
		LightImage x = img( 0, fmt, w, h, false, false, 0, lv );
		x.share = key;
		return x;
	};
	const int ka = keys ? 4 : 0;	// LightOceanFinBcAK .. MipDAK follow FinBcK .. MipDK
	auto disp = [&]( int kernel, int out0, int out1, int t0, int t1 ) {
		LightDispatch d;
		d.kernel = kernel;
		d.out0 = out0;
		d.out1 = out1;
		d.t[0] = t0;
		d.t[1] = t1;
		return d;
	};
	auto pcF = [&]( LightDispatch & d, int slot, float v ) { std::memcpy( d.pc + slot * 4, &v, 4 ); };
	auto pcI = [&]( LightDispatch & d, int comp, int v ) { std::memcpy( d.pc + 112 + comp * 4, &v, 4 ); };
	LightRun t;
	t.pass = LightOcean;
	t.img.push_back( keys ? shared( keys[0], GL_RGBA32F, kW, kN, 0 ) : img( g.h0, GL_RGBA32F, kW, kN, true, false, 0, 0 ) );
	t.img.push_back( keys ? shared( keys[1], GL_R32F, kW, kN, 0 ) : img( g.q, GL_R32F, kW, kN, true, false, 0, 0 ) );
	for ( int k = 0; k < 4; k++ )
		t.img.push_back( img( 0, GL_RGBA32F, kW, kN, false, false, 0, 0 ) );	// ping [0][0], [0][1], [1][0], [1][1]
	const GLuint arr[3] = { g.arrB, g.arrC, g.arrD };
	const GLenum fm[3] = { GL_RGBA16F, GL_RGBA32F, GL_RGBA16F };
	for ( int lv = 0; lv < kLevels; lv++ )
		for ( int k = 0; k < 3; k++ )
			t.img.push_back( keys ? shared( keys[2 + k], fm[k], kW >> lv, kN >> lv, lv )
				: img( arr[k], fm[k], kW >> lv, kN >> lv, false, true, WwOcean::kTiles, lv ) );
	auto strip = [&]( int lv, int k ) { return 6 + lv * 3 + k; };
	LightDispatch s = disp( LightOceanSpecK, 2, 3, 0, 1 );
	pcF( s, 0, phase );
	for ( int k = 0; k < WwOcean::kTiles; k++ )
		pcF( s, 4 + k, dk[k] );
	t.d.push_back( s );
	int cur = 0;
	for ( int ax = 0; ax < 2; ax++ )
		for ( int st = 0; st < 7; st++ ) {
			LightDispatch d = disp( LightOceanFftK, 2 + 2 * ( 1 - cur ), 3 + 2 * ( 1 - cur ), 2 + 2 * cur, 3 + 2 * cur );
			pcI( d, 0, 1 << st );
			pcI( d, 1, ax );
			t.d.push_back( d );
			cur = 1 - cur;
		}
	LightDispatch fbc = disp( LightOceanFinBcK + ka, strip( 0, 0 ), strip( 0, 1 ), 2 + 2 * cur, 3 + 2 * cur );
	pcI( fbc, 0, kN );
	t.d.push_back( fbc );
	LightDispatch fd = disp( LightOceanFinDK + ka, strip( 0, 2 ), -1, 3 + 2 * cur, -1 );
	pcI( fd, 0, kN );
	t.d.push_back( fd );
	for ( int lv = 1; lv < kLevels; lv++ ) {
		t.d.push_back( disp( LightOceanMipBcK + ka, strip( lv, 0 ), strip( lv, 1 ), strip( lv - 1, 0 ), strip( lv - 1, 1 ) ) );
		t.d.push_back( disp( LightOceanMipDK + ka, strip( lv, 2 ), -1, strip( lv - 1, 2 ), -1 ) );
	}
	return lightRun( t, why );
}

}	// namespace

void wwCellOceanPass( Scene * scene, bool cellPasses )
{
	OceanState & s = os();
	s.built = false;
	s.red = redNow();
	const bool native = WwVkPresent::viewIsNative();
	if ( !cellPasses || !scene || ( !native && !scene->renderer ) || scene->selecting || !wwLookOn( WwLook::WaterOcean ) ) {
		s.why.clear();
		return;
	}
	if ( !wwCellWaterOn() || !wwCellWaterHasShapes( scene->nifModel ) ) {
		s.why = QStringLiteral( "ocean: idle (no water drawn)" );
		return;
	}
	if ( s.red & 1 ) {	// red old: today's normals, nothing built
		s.why = QStringLiteral( "ocean: RED old (today's normals)" );
		return;
	}
	float windMs = 5.0f, swellM = 0.344f;
	wwCellWaterDrive( windMs, swellM );
	s.U = double( windMs );
	s.swell = double( swellM );

	if ( native ) {
		OceanGpu & g = gpus()[nullptr];
		static std::uintptr_t nextNativeKey = 0x4F438000u;
		if ( !g.vKey ) {
			g.vKey = nextNativeKey;
			nextNativeKey += 8;
		}
		std::string why;
		bool ok = WwVkPresent::sharedTargetIs( g.vKey, 0 ) && WwVkPresent::sharedTargetIs( g.vKey + 1, 0 )
			&& WwVkPresent::sharedTargetIs( g.vKey + 2, 0 ) && WwVkPresent::sharedTargetIs( g.vKey + 3, 0 )
			&& WwVkPresent::sharedTargetIs( g.vKey + 4, 0 );
		if ( !ok ) {
			static const unsigned fm[3] = { 0x881Au, 0x8814u, 0x881Au };  // GL_RGBA16F, GL_RGBA32F, GL_RGBA16F
			ok = WwVkPresent::sharedTargetNative( g.vKey, 0, kW, WwOcean::kN, 1, 0x8814u, why )
				&& WwVkPresent::sharedTargetNative( g.vKey + 1, 0, kW, WwOcean::kN, 1, 0x822Eu, why );
			for ( int k = 0; ok && k < 3; k++ )
				ok = WwVkPresent::sharedTargetNative( g.vKey + 2 + std::uintptr_t( k ), 2, WwOcean::kN, WwOcean::kN,
					WwOcean::kTiles, fm[k], why, kLevels );
			g.vU = g.vSwell = -1.0;
			g.vBuilt = false;
		}
		if ( ok && ( g.vU != s.U || g.vSwell != s.swell ) ) {
			WwOcean::params( s.U, s.swell, s.P );
			for ( int k = 0; k < 2; k++ ) {
				WwOcean::tail( k, s.U, s.P[k], s.tail[k], s.curv[k] );
				WwOcean::slopeCorr( k, s.P[k], s.corr[k] );
			}
			std::vector<float> h0, q;
			WwOcean::h0Tiles( s.P, h0, q );
			ok = WwVkPresent::sharedUploadNative( g.vKey, h0.data(), h0.size() * sizeof( float ), 0, 0, false, why )
				&& WwVkPresent::sharedUploadNative( g.vKey + 1, q.data(), q.size() * sizeof( float ), 0, 0, false, why );
			if ( ok ) {
				g.vU = s.U;
				g.vSwell = s.swell;
				g.vBuilt = false;
			}
		}
		bool onVk = false;
		if ( ok ) {
			const double phase = wwCellWorldAnimOn() ? std::fmod( wwCellWorldSeconds(), WwOcean::kLoop ) / WwOcean::kLoop : 0.0;
			const float phaseF = float( phase );
			const std::uint64_t curGen = WwVkPresent::directCacheGen();
			if ( g.vBuilt && g.vOn && g.vBuiltGen == curGen && g.vBuiltPhase == phaseF
				&& g.vBuiltU == s.U && g.vBuiltSwell == s.swell ) {
				onVk = true;
			} else {
				float dk[WwOcean::kTiles];
				for ( int t = 0; t < WwOcean::kTiles; t++ )
					dk[t] = float( 2.0 * WwOcean::kPi / WwOcean::set( t / 3 ).L[t % 3] );
				const std::uintptr_t keys[5] = { g.vKey, g.vKey + 1, g.vKey + 2, g.vKey + 3, g.vKey + 4 };
				onVk = oceanVk( g, keys, phaseF, dk, why );
				if ( onVk ) {
					g.vBuilt = true;
					g.vBuiltGen = curGen;
					g.vBuiltPhase = phaseF;
					g.vBuiltU = s.U;
					g.vBuiltSwell = s.swell;
				} else {
					g.vBuilt = false;
				}
			}
		}
		g.vOn = onVk;
		g.vRead = 0;
		g.vWrote = 0;
		s.built = onVk;
		s.why = onVk ? QStringLiteral( "ocean: native vk wind %1 m/s, swell %2 m" ).arg( s.U, 0, 'f', 2 ).arg( s.swell, 0, 'f', 3 )
			: QStringLiteral( "ocean: native vk refused (%1)" ).arg( QString::fromStdString( why ) );
		return;
	}

	Renderer * r = scene->renderer;
	auto fn = r->fn;
	OceanGpu & g = gpus()[r];
	GLint prevDraw = 0, prevRead = 0, prevActive = 0, vp[4] = { 0, 0, 1, 1 }, prevTex[3][2] = {};
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	const int units[3] = { WwCellUnit::WaterOceanB, WwCellUnit::WaterOceanC, WwCellUnit::WaterOceanD };
	for ( int k = 0; k < 3; k++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[k] ) );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex[k][0] );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D_ARRAY, &prevTex[k][1] );
	}
	auto restoreBindings = [&]() {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		for ( int k = 0; k < 3; k++ ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[k] ) );
			fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex[k][0] ) );
			fn->glBindTexture( GL_TEXTURE_2D_ARRAY, GLuint( prevTex[k][1] ) );
		}
		fn->glActiveTexture( GLenum( prevActive ) );
	};
	if ( !g.fb[0] ) {
		g.ok = create( fn, g );
		if ( !g.ok )
			qInfo().noquote() << "cell ocean: a target is incomplete; the water keeps today's normals";
	}
	if ( !g.ok ) {
		restoreBindings();
		s.why = QStringLiteral( "ocean: refused (incomplete target)" );
		return;
	}
	auto pSpec = r->useProgram( "ocean_spectrum.prog" );
	if ( !pSpec ) {
		restoreBindings();
		s.why = QStringLiteral( "ocean: refused (no ocean_spectrum.prog)" );
		return;
	}
	// lane VKWATER4 (G5): the whole build on the present device (WW_VKVIEW=1; red WW_VKVIEW_OCEAN_RED=1: GL's draws),
	// into the shared targets (a refusal: the copy route); red =prev: two sets, the water reads the one the frame before wrote
	const bool vkWant = WwVkPresent::shareWanted( "WW_VKVIEW_OCEAN_RED" );
	WW_SWITCH_STATIC( QByteArray, vkRed, wwEnv( "WW_VKVIEW_OCEAN_RED" ).trimmed() );
	const bool prevRed = vkRed == "prev";
	bool vkShared = false;
	if ( !vkWant ) {
		g.vRefused = false;	// asked again later: one more try
		if ( g.vh0 )
			oceanShareDrop( g );
	} else if ( !g.vRefused ) {
		std::string why;
		vkShared = oceanShare( fn, g, prevRed ? 2 : 1, why );
		if ( !vkShared ) {
			oceanShareDrop( g );
			g.vRefused = true;
			qInfo().noquote() << QStringLiteral( "cell ocean: the arrays stay GL's own, copied back (shared target refused: %1)" )
				.arg( QString::fromStdString( why ) );
		}
	}
	if ( g.U != s.U || g.swell != s.swell || ( vkShared && ( g.vU != s.U || g.vSwell != s.swell ) ) )
		upload( fn, g, s );

	timeRead( fn, g, s, 1 - g.cur, false );
	timeRead( fn, g, s, g.cur, true );
	fn->glQueryCounter( g.qry[g.cur * 2], kTimestamp );

	fn->glGetIntegerv( GL_VIEWPORT, vp );
	GLboolean colorMask[4], depthMask = GL_TRUE;
	fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasStencil = fn->glIsEnabled( GL_STENCIL_TEST ),
		wasBlend = fn->glIsEnabled( GL_BLEND ), wasCull = fn->glIsEnabled( GL_CULL_FACE ),
		wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	auto bind2 = [&]( GLuint t0, GLuint t1 ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[0] ) );
		fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
		fn->glBindTexture( GL_TEXTURE_2D, t0 );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[1] ) );
		fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
		fn->glBindTexture( GL_TEXTURE_2D, t1 );
	};

	// the spectrum at this frame's clock (the water's world clock, looped in double at T = 1024 s)
	const double phase = wwCellWorldAnimOn() ? std::fmod( wwCellWorldSeconds(), WwOcean::kLoop ) / WwOcean::kLoop : 0.0;
	float dk[WwOcean::kTiles];
	for ( int t = 0; t < WwOcean::kTiles; t++ )
		dk[t] = float( 2.0 * WwOcean::kPi / WwOcean::set( t / 3 ).L[t % 3] );
	bool onVk = false;
	WwVkPresent::lightSay( WwVkPresent::LightOcean, vkWant, vkWant ? nullptr : "red WW_VKVIEW_OCEAN_RED=1 or the view not on Vulkan" );
	g.vOn = false;
	if ( vkShared ) {
		std::string why;
		const int set = prevRed ? 1 - g.vWrote : 0;
		const std::uintptr_t keys[5] = { g.vKey, g.vKey + 1, g.vKey + 2 + std::uintptr_t( set * 3 ), g.vKey + 3 + std::uintptr_t( set * 3 ),
			g.vKey + 4 + std::uintptr_t( set * 3 ) };
		onVk = oceanVk( g, keys, float( phase ), dk, why );
		if ( onVk ) {
			g.vOn = true;
			g.vRead = prevRed ? g.vWrote : set;	// red prev: the set the frame before wrote
			g.vWrote = set;
		}
	}
	if ( vkWant && !onVk ) {
		std::string why;
		onVk = oceanVk( g, nullptr, float( phase ), dk, why );
	}
	if ( !onVk ) {
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fb[0] );
		fn->glViewport( 0, 0, kW, WwOcean::kN );
		bind2( g.h0, g.q );
		pSpec->uni1i( "oceanH0", units[0] );
		pSpec->uni1i( "oceanQ", units[1] );
		pSpec->uni1f( "oceanPhase", float( phase ) );
		pSpec->uni1fv_l( pSpec->uniLocation( "oceanDk" ), dk, WwOcean::kTiles );
		quad( r );
	}
	int cur = 0;
	// the inverse FFT, rows then columns, 7 radix-2 Stockham stages each
	if ( onVk ) {
		s.built = true;
	} else if ( auto pFft = r->useProgram( "ocean_fft.prog" ) ) {
		pFft->uni1i( "oceanIn0", units[0] );
		pFft->uni1i( "oceanIn1", units[1] );
		for ( int ax = 0; ax < 2; ax++ ) {
			pFft->uni1i( "oceanAxis", ax );
			for ( int st = 0; st < 7; st++ ) {
				fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fb[1 - cur] );
				bind2( g.ping[cur][0], g.ping[cur][1] );
				pFft->uni1i( "oceanNs", 1 << st );
				quad( r );
				cur = 1 - cur;
			}
		}
		// the fields into the arrays' level 0, all six layers in one draw (ocean_layers.geom)
		if ( auto pFin = r->useProgram( "ocean_final.prog" ) ) {
			bind2( g.ping[cur][0], g.ping[cur][1] );
			pFin->uni1i( "oceanX0", units[0] );
			pFin->uni1i( "oceanX1", units[1] );
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fbArr );
			fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.arrB, 0 );
			fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, g.arrC, 0 );
			fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, g.arrD, 0 );
			fn->glViewport( 0, 0, WwOcean::kN, WwOcean::kN );
			quad( r );
			// the mips: a 2 x 2 mean a level (C's mean of squares keeps the lost variance), not glGenerateMipmap
			// (0.6-0.85 ms on these arrays against 0.14 ms for the whole build)
			if ( auto pMip = r->useProgram( "ocean_mip.prog" ) ) {
				pMip->uni1i( "oceanB", units[0] );
				pMip->uni1i( "oceanC", units[1] );
				pMip->uni1i( "oceanD", units[2] );
				const GLuint arr[3] = { g.arrB, g.arrC, g.arrD };
				for ( int k = 0; k < 3; k++ ) {
					fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[k] ) );
					fn->glBindTexture( GL_TEXTURE_2D, 0 );
					fn->glBindTexture( GL_TEXTURE_2D_ARRAY, arr[k] );
				}
				for ( int lv = 1; lv < kLevels; lv++ ) {
					for ( int k = 0; k < 3; k++ ) {
						fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[k] ) );
						fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BASE_LEVEL, lv - 1 );
						fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, lv - 1 );
					}
					fn->glViewport( 0, 0, WwOcean::kN >> lv, WwOcean::kN >> lv );
					fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.arrB, lv );
					fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, g.arrC, lv );
					fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, g.arrD, lv );
					quad( r );
				}
				for ( int k = 0; k < 3; k++ ) {
					fn->glActiveTexture( GLenum( GL_TEXTURE0 + units[k] ) );
					fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BASE_LEVEL, 0 );
					fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, kLevels - 1 );
				}
				s.built = true;
			}
		}
	}
	r->stopProgram();
	fn->glQueryCounter( g.qry[g.cur * 2 + 1], kTimestamp );
	g.pending[g.cur] = true;
	g.cur = 1 - g.cur;

	fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	fn->glDepthMask( depthMask );
	if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST );
	if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST );
	if ( wasBlend ) fn->glEnable( GL_BLEND );
	if ( wasCull ) fn->glEnable( GL_CULL_FACE );
	if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST );
	restoreBindings();
	static const char * const redName[14] = { "old", "tile", "nopatch", "novar", "nochop", "flat", "norip", "noglow",
		"noflow", "dimglow", "rawflow", "oldwhite", "nodetail", "densetess" };
	QString red;
	for ( int k = 1; k < 14; k++ )
		if ( s.red & ( 1 << k ) )
			red = QStringLiteral( ", RED %1" ).arg( QLatin1String( redName[k] ) );
	s.why = s.built ? QStringLiteral( "ocean: wind %1 m/s, swell %2 m, Hs sea %3 m, fresh %4 m, gpu %5 ms, displaced %6%7" )
			.arg( s.U, 0, 'f', 2 ).arg( s.swell, 0, 'f', 3 ).arg( s.P[0].hsSet, 0, 'f', 4 ).arg( s.P[1].hsSet, 0, 'f', 4 )
			.arg( s.ms, 0, 'f', 4 ).arg( wwCellOceanDispOn() ? 1 : 0 ).arg( red )
		: QStringLiteral( "ocean: refused (a pass program did not link)" );
}

void wwCellOceanUniforms( Scene * scene, float windDeg )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || prog->uniLocation( "waterOceanOn" ) < 0 )
		return;
	OceanState & s = os();
	const bool on = s.built && wwLookOn( WwLook::WaterOcean );
	prog->uni1b( "waterOceanOn", on );
	prog->uni1i( "waterOceanRed", s.red );
	auto fn = r->fn;
	OceanGpu * g = on ? &gpus()[r] : nullptr;
	// lane VKWATER4 (G5): the shared arrays in place when the build wrote them (the Vulkan water draws take them uncopied)
	const bool vs = g && g->vOn;
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::WaterOceanB ) );
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g ? ( vs ? g->vArr[g->vRead][0] : g->arrB ) : 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::WaterOceanC ) );
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g ? ( vs ? g->vArr[g->vRead][1] : g->arrC ) : 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::WaterOceanD ) );
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g ? ( vs ? g->vArr[g->vRead][2] : g->arrD ) : 0 );
	prog->uni1i( "waterOceanB", WwCellUnit::WaterOceanB );
	prog->uni1i( "waterOceanC", WwCellUnit::WaterOceanC );
	prog->uni1i( "waterOceanD", WwCellUnit::WaterOceanD );
	/* step 2 (fo4_waterlookd.prog): full displacement out to 4096 u (one cell), none past 8192 u; an edge split to about
	 * 8 px, at most 64 times (GL's least GL_MAX_TESS_GEN_LEVEL), so a 4096 u quad's finest step is 64 u (0.9 m).
	 * Engineering choices: the waves' heights are a few metres at most, invisible as relief past two cells */
	prog->uni4f( "waterOceanDisp", FloatVector4( 4096.0f, 8192.0f, 8.0f, 64.0f ) );
	if ( !on )
		return;
	FloatVector4 invL[2], set[2], setB[2];
	for ( int k = 0; k < 2; k++ ) {
		const WwOcean::SetDef & d = WwOcean::set( k );
		invL[k] = FloatVector4( float( 1.0 / d.L[0] ), float( 1.0 / d.L[1] ), float( 1.0 / d.L[2] ), float( d.lam ) );
		set[k] = FloatVector4( float( s.P[k].hsSet ), float( s.P[k].hw ), float( s.P[k].hs2 ), float( s.tail[k] ) );
		setB[k] = FloatVector4( float( d.fetch ), float( s.curv[k] ), float( d.patch ), 0.0f );
	}
	prog->uni4fv( "waterOceanInvL", invL, 2 );
	prog->uni4fv( "waterOceanSet", set, 2 );
	prog->uni4fv( "waterOceanSetB", setB, 2 );
	/* the tiles run along the WATR's first noise layer's wind (the compass, 0 = +Y, as the swell and the scroll); the
	 * caustic net's own curvature 3.61 /m (CAUSTICPATTERN1's net at its sun path) */
	const double a = double( windDeg ) * WwOcean::kPi / 180.0;
	const double dx = std::sin( a ), dy = std::cos( a );
	prog->uni4f( "waterOceanWind", FloatVector4( float( dx ), float( dy ), float( s.U ), 3.61f ) );
	/* the wind patches drift downwind at half the wind (an engineering choice: cat's-paws run with the gusts), wrapped
	 * in double by the patch noise's period (1024 cells) so the float shader sees a small, continuous offset */
	const double t = wwCellWorldAnimOn() ? wwCellWorldSeconds() : 0.0;
	const double run = 0.5 * s.U / 0.0142875 * t;	// u
	double drift[4];
	for ( int k = 0; k < 2; k++ ) {
		const double per = 1024.0 * WwOcean::set( k ).patch;
		drift[k * 2] = -std::fmod( dx * run, per );
		drift[k * 2 + 1] = -std::fmod( dy * run, per );
	}
	prog->uni4f( "waterOceanPatch", FloatVector4( float( drift[0] ), float( drift[1] ), float( drift[2] ), float( drift[3] ) ) );
	/* step 3: the contact rings, 0.3 m and 0.8 m (engineering choices: the short band the eye reads as ripples), each
	 * at its capillary-gravity speed w^2 = g k + sigma / rho k^3; the phase wrapped in double */
	double rip[4];
	for ( int k = 0; k < 2; k++ ) {
		const double km = 2.0 * WwOcean::kPi / ( k ? 0.8 : 0.3 );	// rad / m
		rip[k] = km * 0.0142875;	// rad / u
		rip[2 + k] = std::fmod( std::sqrt( 9.81 * km + 7.4e-5 * km * km * km ) * t, 2.0 * WwOcean::kPi );
	}
	prog->uni4f( "waterOceanRip", FloatVector4( float( rip[0] ), float( rip[1] ), float( rip[2] ), float( rip[3] ) ) );
	/* step 5: the waves carried along the baked flow, two reads half a period apart (4 s, an engineering choice);
	 * the clock wrapped in double. Read A moved for fA T, B half a period on; each weighted by its distance from its own restart */
	const double T = 4.0, fA = std::fmod( t, T ) / T, wa = 1.0 - std::fabs( 2.0 * fA - 1.0 );
	prog->uni4f( "waterOceanFlow", FloatVector4( float( fA * T ), float( std::fmod( fA + 0.5, 1.0 ) * T ), float( wa ),
		float( 1.0 - wa ) ) );
	FloatVector4 corr[WwOcean::kCorrN];	// 2 sets x 2 directions x 16 distances, 4 a vec4
	for ( int k = 0; k < 2; k++ )
		for ( int i = 0; i < 8; i++ )
			corr[k * 8 + i] = FloatVector4( float( s.corr[k][i * 4] ), float( s.corr[k][i * 4 + 1] ),
				float( s.corr[k][i * 4 + 2] ), float( s.corr[k][i * 4 + 3] ) );
	prog->uni4fv( "waterOceanFlowCorr", corr, 16 );
}

QString wwCellOceanEcho()
{
	return os().why;
}

bool wwCellOceanDispOn()
{
	/* lane PERFFIX3 (PERFRES1101 B water OPT 2): the displaced water at the Ultra preset only; High keeps the spectrum's
	 * normals on the flat surface (the split cost +0.6-0.8 ms at 1080p 4x MSAA, tests/features/water/watertess). Red densetess = before
	 * (High displaced too, and every edge split to 16 u: fo4_waterdisp.tesc) */
	const OceanState & s = os();
	return s.built && !( s.red & 32 ) && ( ( s.red & 8192 ) || wwCellWaterPreset() >= 3 );
}

bool wwCellOceanNative( float windDeg, WwOceanNative & out )
{
	out = WwOceanNative();
	if ( !WwVkPresent::viewIsNative() )
		return false;
	const OceanState & s = os();
	out.red = s.red;
	const bool on = s.built && wwLookOn( WwLook::WaterOcean );
	out.on = on;
	const auto it = gpus().constFind( nullptr );
	if ( !on || it == gpus().constEnd() || !it->vOn )
		return false;
	out.arrBKey = it->vKey + 2;
	out.arrCKey = it->vKey + 3;
	out.arrDKey = it->vKey + 4;
	for ( int k = 0; k < 2; k++ ) {
		const WwOcean::SetDef & d = WwOcean::set( k );
		out.invL[k * 4 + 0] = float( 1.0 / d.L[0] ); out.invL[k * 4 + 1] = float( 1.0 / d.L[1] );
		out.invL[k * 4 + 2] = float( 1.0 / d.L[2] ); out.invL[k * 4 + 3] = float( d.lam );
		out.set[k * 4 + 0] = float( s.P[k].hsSet ); out.set[k * 4 + 1] = float( s.P[k].hw );
		out.set[k * 4 + 2] = float( s.P[k].hs2 ); out.set[k * 4 + 3] = float( s.tail[k] );
		out.setB[k * 4 + 0] = float( d.fetch ); out.setB[k * 4 + 1] = float( s.curv[k] );
		out.setB[k * 4 + 2] = float( d.patch ); out.setB[k * 4 + 3] = 0.0f;
	}
	const double a = double( windDeg ) * WwOcean::kPi / 180.0;
	const double dx = std::sin( a ), dy = std::cos( a );
	out.wind[0] = float( dx ); out.wind[1] = float( dy ); out.wind[2] = float( s.U ); out.wind[3] = 3.61f;
	const double t = wwCellWorldAnimOn() ? wwCellWorldSeconds() : 0.0;
	const double run = 0.5 * s.U / 0.0142875 * t;
	for ( int k = 0; k < 2; k++ ) {
		const double per = 1024.0 * WwOcean::set( k ).patch;
		out.patch[k * 2 + 0] = float( -std::fmod( dx * run, per ) );
		out.patch[k * 2 + 1] = float( -std::fmod( dy * run, per ) );
	}
	for ( int k = 0; k < 2; k++ ) {
		const double km = 2.0 * WwOcean::kPi / ( k ? 0.8 : 0.3 );
		out.rip[k] = float( km * 0.0142875 );
		out.rip[2 + k] = float( std::fmod( std::sqrt( 9.81 * km + 7.4e-5 * km * km * km ) * t, 2.0 * WwOcean::kPi ) );
	}
	const double T = 4.0, fA = std::fmod( t, T ) / T, wa = 1.0 - std::fabs( 2.0 * fA - 1.0 );
	out.flow[0] = float( fA * T ); out.flow[1] = float( std::fmod( fA + 0.5, 1.0 ) * T );
	out.flow[2] = float( wa ); out.flow[3] = float( 1.0 - wa );
	for ( int k = 0; k < 2; k++ )
		for ( int i = 0; i < 32; i++ )
			out.flowCorr[k * 32 + i] = float( s.corr[k][i] );
	return true;
}
