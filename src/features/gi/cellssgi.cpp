/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "features/gi/cellssgi.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "features/reflections/cellssr.h"
#include "gl/cellunits.h"
#include "gl/celluniform.h"	// lane CELLUNI2
#include "features/near/celldrawstate.h"	// lane PERF3
#include "features/shared/cellpasstime.h"	// lane PERFFIX2: the stages' GPU sub-timers
#include "features/gi/cellssgiplan.h"	// lane PERFFIX2: the pass's pure decisions

#include "gl/celllights.h"
#include "gl/glnode.h"
#include "gl/glscene.h"
#include "gl/glshape.h"
#include "gl/renderer.h"
#include "harnesswindow.h"	// lane SSGI2FRAMES
#include "features/gi/rtddgicell.h"	// lane INTGI1: the traced volume's spacing (the interior march radius)
#include "features/vkframe/vkpresent.h"	// lane VKLIGHT1: the cast on the present device

#include <QFile>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

/* ---- lane SSGI1: screen-space GI (cellssgi.h, res/shaders/features/gi/cell_ssgi.frag) ---- */
namespace
{

constexpr int kSsgiUnit = WwCellUnit::Ssgi;
static_assert( PassTime::SsgiDenoise - PassTime::SsgiHiz == WwSsgiSubDenoise && WwSsgiSubCount == 7,
	"cellssgiplan.h's groups follow cellpasstime.h's Ssgi* subs" );

// lane PERFFIX2 (3d): the tiers are cellssgiplan.h wwSsgiTier (FO4CS's own are its red `oldtiers`: ScreenSpaceGI.h
// ApplyScreenSpaceGIQualityPreset, Low = its Standard, Medium = High, High = Ultra, Ultra = Extreme)

// FO4CS's live defaults (notes/ssgi1/FO4CS_METHOD.md section 7): fRadius 8 x 32 view units, thickness 32,
// fHistoryBlend 0.9 (rest ceiling 10 frames), fBlurRadius 3, fSaturation 0.8, fAoAmount 1, fIndirectAmount 1
constexpr float kRadius = 256.0f, kThickness = 32.0f, kHistoryBlend = 0.9f, kBlurPx = 3.0f, kSaturation = 0.8f;
constexpr float kMotionAccum = 4.0f;	// FO4CS fMotionAccumFrames
constexpr float kAoAmount = 1.0f, kIndirect = 1.0f, kSource = 1.0f, kNormalWeight = 1.0f;
constexpr int kEmissiveSlices = 2;	// FO4CS iEmissiveSlices

struct SsgiState
{
	bool loaded = false;
	quint64 liveGen = 0;	// lane TESTDRIVER1: the switch generation last read
	bool on = false, pinOn = false, pinQ = false;
	int quality = 3;
	int red = 0;	// 1 off, 2 stack, 4 notemporal, 8 noblur; lane SSGI2: 16 ign, 32 nohiz, 64 oldblur, 128 noemissive;
					// lane SSGI3: 256 oldlaw (SSGI1's fill law); lane SSGI2FRAMES: 512 oldframes;
					// lane PERFFIX2: 1024 emitchain (3b: the emissive cast's own chain, cellssgiplan.h), 2048 hiz
					// (3c: the interval pyramid built again), 4096 oldtiers (3d: FO4CS's four tiers); GIFIX1101 HO: 8192
				// nohandover; lane INTGI1: 16384 nointradius (cellssgiplan.h wwSsgiRadius)
	int pathFrame = -1;	// lane SSGI2FRAMES: the camera path's frame (wwCellSsgiSetPath), -1 a still view
	int lastVerdict = -1;
	float lastRadius = -1.0f;	// lane INTGI1: the echo again when the march radius moves
	bool lastEmisOff = false;	// RTEMIS1: the echo again when the traced-emission mode moves
	char echo[240] = {};
};

SsgiState & st()
{
	static SsgiState s;
	// lane TESTDRIVER1: a live set of these switches re-reads them (pins and or-ed reds back to their defaults first)
	if ( !s.loaded || wwSwitchMovedFor( s.liveGen, { "WW_RENDER_SSGI", "WW_CELL_SSGI" } ) ) {
		s.loaded = true;
		s.liveGen = wwSwitchGen();
		{
			const SsgiState d {};
			s.red = d.red;
		}
		const QByteArray pin = wwEnv( "WW_RENDER_SSGI" ).trimmed(), q = wwEnv( "WW_CELL_SSGI_QUALITY" ).trimmed().toLower();
		const QByteArray red = wwEnv( "WW_CELL_SSGI_RED" ).trimmed();
		s.pinOn = !pin.isEmpty();
		s.on = s.pinOn ? ( pin != "0" && pin != "off" ) : QSettings().value( QStringLiteral( "WW/CellSsgi" ), false ).toBool();
		s.pinQ = !q.isEmpty();
		const int qs = q == "low" ? 0 : q == "medium" ? 1 : q == "high" ? 2 : q == "ultra" ? 3 : -1;
		s.quality = s.pinQ && qs >= 0 ? qs : std::clamp( QSettings().value( QStringLiteral( "WW/CellSsgiQuality" ), 3 ).toInt(), 0, 3 );
		for ( const QByteArray & w : red.split( ',' ) )
			s.red |= w == "off" ? 1 : w == "stack" ? 2 : w == "notemporal" ? 4 : w == "noblur" ? 8 : w == "ign" ? 16
				: w == "nohiz" ? 32 : w == "oldblur" ? 64 : w == "noemissive" ? 128 : w == "oldlaw" ? 256
				: w == "oldframes" ? 512 : w == "emitchain" ? 1024 : w == "hiz" ? 2048 : w == "oldtiers" ? 4096
				: w == "nohandover" ? 8192 : w == "nointradius" ? 16384 : 0;	// GIFIX1101 HO; lane INTGI1
		// RTEMIS1: under the traced emission the screen GI leaves it out; =on keeps the old default (red bit 32768)
		const QByteArray er = wwEnv( "WW_CELL_SSGI_EMISSIVE_RED" ).trimmed().toLower();
		if ( er == "on" || er == "1" )
			s.red |= 32768;
	}
	return s;
}

struct Target
{
	GLuint tex = 0, tex2 = 0, tex3 = 0, fbo = 0;
	int w = 0, h = 0;
};

struct SsgiGpu
{
	Target cast, acc[2], fin;	// acc: two-sided history, attachment 1 = depth, n, normal xy, 2 = the moments
	Target qraw, qfilt;			// lane SSGI2: the quarter pyramid (qraw attachment 1 = its guide)
	Target ecast, eacc[2], efin;	// lane SSGI2: the emissive cast's own chain (as cast, acc, fin)
	bool eHistory = false;
	GLuint hizTex = 0, hizFbo = 0, noiseTex = 0;
	int hizW = 0, hizH = 0, hizN = 0;
	bool noiseTried = false;
	int cur = 0;
	bool haveHistory = false;
	float prevR[9] = {}, prevT[3] = {};
	const void * doc = nullptr;
	bool ready = false;
	int frame = 0;
	int unit = -1;
	// lane VKOBJ21: the result as a shared target while the view is on Vulkan (finShare); a heap key (the hash moves its values)
	std::shared_ptr<char> finKey = std::make_shared<char>( 0 );
	bool finShared = false;
	int finRefW = 0, finRefH = 0;	// a size the present device refused (not tried again until the size or the view moves)
	// lane SSGI2FRAMES: a harness run's temporal state belongs to the view (or path frame), not to how many paints ran
	struct Key { const void * doc; quint64 gen; int w, h, path, quality, red, shapes; float p0, p1, R[9], T[3]; };
	struct Snap { int cur, frame; bool have, eHave; float R[9], T[3]; };
	Key key = {};
	bool keyValid = false;
	Snap snap = {};
};

QHash<const void *, SsgiGpu> & gpus()
{
	static QHash<const void *, SsgiGpu> g;
	return g;
}

void alloc( NifSkopeOpenGLContext::GLFunctions * fn, Target & t, int w, int h, int meta, bool linear )
{
	if ( t.tex && t.w == w && t.h == h && ( meta < 2 || t.tex3 ) )
		return;
	auto mk = [&]( GLuint & tex ) {
		if ( !tex )
			fn->glGenTextures( 1, &tex );
		fn->glBindTexture( GL_TEXTURE_2D, tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	};
	mk( t.tex );
	if ( meta >= 1 ) {
		mk( t.tex2 );
		// the depth key needs float precision
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr );
	}
	if ( meta >= 2 ) {
		mk( t.tex3 );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr );
	}
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	if ( !t.fbo )
		fn->glGenFramebuffers( 1, &t.fbo );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, t.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0 );
	if ( meta >= 1 )
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, t.tex2, 0 );
	if ( meta >= 2 )
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, t.tex3, 0 );
	t.w = w;
	t.h = h;
}

/* lane VKOBJ21: while the view is on Vulkan the result (fin) is a shared target of the present device, so the cell twins read
 * cellSsgi in place (red WW_VKVIEW_SSGI_RED=1, or a refusal: GL's own, as before; the twins then refuse those draws: "GL
 * textures with no twin"). Runs before alloc( fin ), which then keeps it; the view off leaves the old calls as they were */
void finShare( NifSkopeOpenGLContext::GLFunctions * fn, SsgiGpu & g, int w, int h )
{
	const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( g.finKey.get() );
	const bool want = WwVkPresent::shareWanted( "WW_VKVIEW_SSGI_RED" );
	if ( g.finShared && ( !want || !WwVkPresent::sharedTargetIs( key, g.fin.tex ) || g.fin.w != w || g.fin.h != h ) ) {
		WwVkPresent::sharedTargetDrop( key );	// the present device's name: dropped there, not deleted here
		g.fin.tex = 0;
		g.fin.w = g.fin.h = 0;
		g.finShared = false;
		std::fprintf( stderr, "vk ssgi: the result back to GL's (%s)\n", want ? "a new size or a present shutdown" : "the view off or the red" );
	}
	if ( !want )
		g.finRefW = g.finRefH = 0;
	if ( !want || g.finShared || ( g.finRefW == w && g.finRefH == h ) )
		return;
	unsigned t = 0;
	std::string why;
	if ( !WwVkPresent::sharedTarget( key, 0, w, h, 1, GL_RGBA16F, t, why ) ) {
		WwVkPresent::sharedTargetDrop( key );
		g.finRefW = w;
		g.finRefH = h;
		std::fprintf( stderr, "vk ssgi: the result stays GL's at %dx%d (%s)\n", w, h, why.c_str() );
		return;
	}
	g.finRefW = g.finRefH = 0;
	if ( g.fin.tex )
		fn->glDeleteTextures( 1, &g.fin.tex );
	fn->glBindTexture( GL_TEXTURE_2D, t );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	if ( !g.fin.fbo )
		fn->glGenFramebuffers( 1, &g.fin.fbo );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fin.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0 );
	g.fin.tex = t;
	g.fin.w = w;
	g.fin.h = h;
	g.finShared = true;
	std::fprintf( stderr, "vk ssgi: the result shared %dx%d\n", w, h );
}

// lane SSGI2: EA's FAST spatiotemporal blue noise (res/ssgi, BSD-3; the sheet FO4CS's cast reads), 64 frames of 128 x 128
GLuint loadNoise( NifSkopeOpenGLContext::GLFunctions * fn )
{
	QFile f( QStringLiteral( ":/ssgi/fast_2uges.rg8" ) );
	if ( !f.open( QIODevice::ReadOnly ) )
		return 0;
	const QByteArray b = f.readAll();
	if ( b.size() != 128 * 8192 * 2 )
		return 0;
	GLuint t = 0;
	fn->glGenTextures( 1, &t );
	fn->glBindTexture( GL_TEXTURE_2D, t );
	fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RG8, 128, 8192, 0, GL_RG, GL_UNSIGNED_BYTE, b.constData() );
	fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	return t;
}

}	// namespace

bool wwCellSsgiOn()
{
	return st().on;
}

void wwCellSsgiSetOn( bool on )
{
	SsgiState & s = st();
	if ( s.pinOn )
		return;
	s.on = on;
	QSettings().setValue( QStringLiteral( "WW/CellSsgi" ), on );
}

int wwCellSsgiQuality()
{
	return st().quality;
}

void wwCellSsgiSetQuality( int q )
{
	SsgiState & s = st();
	if ( s.pinQ )
		return;
	s.quality = std::clamp( q, 0, 3 );
	QSettings().setValue( QStringLiteral( "WW/CellSsgiQuality" ), s.quality );
}

bool wwCellSsgiPinned()
{
	return st().pinOn;
}

bool wwCellSsgiWantsScene( Scene * scene )
{
	return scene && ( scene->renderer || WwVkPresent::viewIsNative() ) && st().on && wwCellLightsWanted( scene ) && wwCellLightsFor( scene->nifModel );
}

bool wwCellSsgiWantsEmission( Scene * scene )
{
	return wwCellSsgiWantsScene( scene )	// lane PERFFIX2 (3b); RTEMIS1: Off under the traced emission reads it too
		&& wwSsgiWantsEmissionTarget( st().red, rtddgiCellEmissiveTraced( scene ) );
}

const char * wwCellSsgiEcho()
{
	return st().echo;
}

void wwCellSsgiPass( Scene * scene, bool run )
{
	if ( !scene )
		return;
	SsgiState & s = st();
	if ( WwVkPresent::viewIsNative() ) {
		SsgiGpu & g = gpus()[nullptr];
		g.ready = false;
		if ( !run || !wwCellSsgiWantsScene( scene ) )
			return;
		WwCellAoNativeKeys ao;
		WwCellSsrNativeKeys ssr;
		if ( !wwCellAoNativeKeys( scene, ao ) || !ao.gbufKey || !wwCellSsrNativeKeys( scene, ssr ) || !ssr.sceneKey )
			return;
		const WwCellLighting * cellL = scene->nifModel ? wwCellLightsFor( scene->nifModel ) : nullptr;
		const float radius = wwSsgiRadius( kRadius, cellL && !wwCellAsOutdoor( cellL ), rtddgiCellReadSpacing( scene ), s.red );
		const WwSsgiTier tier = wwSsgiTier( s.quality, s.red );
		const int W = ao.w, H = ao.h;
		const int ww = wwSsgiWorkDim( W, tier.div ), wh = wwSsgiWorkDim( H, tier.div );
		const std::uintptr_t finKey = reinterpret_cast<std::uintptr_t>( g.finKey.get() );
		static int g_ssgiNoiseKey = 0;
		const std::uintptr_t noiseKey = reinterpret_cast<std::uintptr_t>( &g_ssgiNoiseKey );
		std::string why;
		if ( !WwVkPresent::sharedTargetNative( finKey, 0, ww, wh, 1, 0x881Au, why ) )  // GL_RGBA16F
			return;
		bool blue = false;
		if ( !( s.red & 16 ) ) {
			if ( !WwVkPresent::sharedTargetIs( noiseKey, 0 ) ) {
				QFile f( QStringLiteral( ":/ssgi/fast_2uges.rg8" ) );
				if ( f.open( QIODevice::ReadOnly ) ) {
					const QByteArray b = f.readAll();
					if ( b.size() == 128 * 8192 * 2
						&& WwVkPresent::sharedTargetNative( noiseKey, 0, 128, 8192, 1, 0x822Bu, why ) )  // GL_RG8
						WwVkPresent::sharedUploadNative( noiseKey, b.constData(), std::size_t( b.size() ), 0, 0, false, why );
				}
			}
			blue = WwVkPresent::sharedTargetIs( noiseKey, 0 );
		}
		const FloatVector4 * pm = scene->activeProjection();
		if ( !pm )
			return;
		const int emitMode = wwSsgiEmissive( s.red, rtddgiCellEmissiveTraced( scene ) );
		const bool emisOff = emitMode == WwSsgiEmitOff && ssr.emitKey != 0;
		WwVkPresent::LightRun t;
		t.pass = WwVkPresent::LightSsgi;
		auto shImg = [&]( std::uintptr_t key, unsigned fmt, int iw, int ih, int levels ) {
			WwVkPresent::LightImage i;
			i.share = key;
			i.glFmt = fmt;
			i.w = iw;
			i.h = ih;
			i.levels = levels;
			t.img.push_back( i );
			return int( t.img.size() ) - 1;
		};
		WwVkPresent::LightDispatch d;
		d.kernel = WwVkPresent::LightSsgiK;
		d.t[0] = shImg( ao.gbufKey, 0x8814u, W, H, 1 );
		d.t[1] = shImg( ssr.sceneKey, 0x8814u, W, H, 1 );
		d.t[2] = blue ? shImg( noiseKey, 0x822Bu, 128, 8192, 1 ) : -1;
		d.t[3] = emisOff ? shImg( ssr.emitKey, 0x881Au, W, H, 1 ) : -1;
		d.out0 = shImg( finKey, 0x881Au, ww, wh, 1 );
		const float c[3][4] = { { float( W ), float( H ), float( ww ), float( wh ) },
			{ pm[0][0], pm[1][1], radius, kThickness }, { kSource, kSaturation, 0.0f, 0.0f } };
		const int i[4] = { tier.slices, tier.steps, g.frame & 63,
			( blue ? 1 : 0 ) | ( wwSsgiFullBreak( s.red ) ? 2 : 0 ) | ( emisOff ? 4 : 0 ) };
		std::memcpy( d.pc, c, sizeof( c ) );
		std::memcpy( d.pc + 112, i, sizeof( i ) );
		t.d.push_back( d );
		if ( WwVkPresent::lightRun( t, why ) ) {
			g.ready = true;
			g.doc = scene->nifModel;
			g.frame++;
		}
		return;
	}
	if ( !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	SsgiGpu & g = gpus()[r];
	g.ready = false;
	WwCellAoTargets ao;
	unsigned int sceneTex = 0, emitTex = 0;
	const int verdict = !run || !wwCellSsgiWantsScene( scene ) ? 0 : !wwCellAoTargets( scene, ao ) ? 1
		: !wwCellSsrSceneTexture( scene, sceneTex ) ? 2 : 3;
	// lane INTGI1 (SSGIHO-INT): an interior under the traced volume marches to the probe spacing (cellssgiplan.h)
	const WwCellLighting * cellL = scene->nifModel ? wwCellLightsFor( scene->nifModel ) : nullptr;
	const float radius = wwSsgiRadius( kRadius, cellL && !wwCellAsOutdoor( cellL ), rtddgiCellReadSpacing( scene ), s.red );
	if ( ( verdict != s.lastVerdict || ( verdict == 3 && radius != s.lastRadius ) ) && ( verdict != 0 || s.lastVerdict > 0 ) ) {
		static const char * const words[4] = { "off", "off (no obscurance pass)", "off (no scene pass)", "on" };
		s.lastRadius = radius;
		std::snprintf( s.echo, sizeof( s.echo ),
			"cell ssgi: %s quality %d red %d noise %s hiz %s denoise %s emissive %s law %s frames %s tiers %s handover %s radius %.0f",
			words[verdict], s.quality, s.red, ( s.red & 16 ) ? "ign" : "fast",
			wwSsgiHizBuilt( s.red ) ? "on" : wwSsgiFullBreak( s.red ) ? "break" : "off",
			( s.red & 8 ) ? "none" : ( s.red & 64 ) ? "5x5" : "robust+quarter", ( s.red & 128 ) ? "off" : wwSsgiEmissive( s.red ) == WwSsgiEmitChain ? "chain" : "folded",
			( s.red & 256 ) ? "old" : "fill", !wwHarnessRun() ? "live" : ( s.red & 512 ) ? "per-paint" : "pinned",
			( s.red & 4096 ) ? "fo4cs" : "perffix2", ( s.red & 8192 ) ? "off" : "volume", double( radius ) );
		std::fprintf( stderr, "%s\n", s.echo );
		s.lastVerdict = verdict;
	}
	if ( verdict != 3 ) {
		g.haveHistory = false;
		g.eHistory = false;
		return;
	}
	// lane PERFFIX2 (3b): the emitters ride the ordinary march (folded); red `emitchain`: the emissive cast's own chain
	const int emitMode = wwSsgiEmissive( s.red, rtddgiCellEmissiveTraced( scene ) );
	const bool emis = emitMode == WwSsgiEmitChain && wwCellSsrEmissionTexture( scene, emitTex );
	// RTEMIS1: the traced volume carries the emission; the ordinary donor less it (no target this frame: folded as before)
	const bool emisOff = emitMode == WwSsgiEmitOff && wwCellSsrEmissionTexture( scene, emitTex );
	if ( emisOff != s.lastEmisOff ) {
		s.lastEmisOff = emisOff;
		std::fprintf( stderr, "cell ssgi: emissive %s\n", emisOff ? "off (traced by the probe volume; red WW_CELL_SSGI_EMISSIVE_RED=on)"
			: emitMode == WwSsgiEmitOff ? "folded (traced, but no emission target this frame)" : "as before (not traced)" );
	}
	auto fn = r->fn;
	if ( g.unit < 0 ) {
		GLint units = 0;
		fn->glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units );	// MERGEALL1: unit 33 is past the per-stage 32
		g.unit = units > kSsgiUnit ? kSsgiUnit : 0;
	}
	if ( g.unit <= 0 )
		return;
	const WwSsgiTier tier = wwSsgiTier( s.quality, s.red );	// lane PERFFIX2 (3d)
	const int W = ao.w, H = ao.h;
	const int ww = wwSsgiWorkDim( W, tier.div ), wh = wwSsgiWorkDim( H, tier.div );
	GLint prevFbo = 0, prevRead = 0, vp[4] = { 0, 0, 1, 1 }, prevActive = 0;
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	GLboolean depthMask = GL_TRUE;
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasCull = fn->glIsEnabled( GL_CULL_FACE );
	const bool wasBlend = fn->glIsEnabled( GL_BLEND ), wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );

	const bool resized = g.cast.w != ww || g.cast.h != wh;
	// lane PERFFIX2 (3c): the interval pyramid only under red `hiz`; the full-mask early out without it (cellssgiplan.h)
	const bool newBlur = !( s.red & ( 8 | 64 ) ), hizOn = wwSsgiHizBuilt( s.red );
	const int qw = ( ww + 1 ) / 2, qh = ( wh + 1 ) / 2;
	alloc( fn, g.cast, ww, wh, 0, false );
	alloc( fn, g.acc[0], ww, wh, newBlur ? 2 : 1, false );
	alloc( fn, g.acc[1], ww, wh, newBlur ? 2 : 1, false );
	finShare( fn, g, ww, wh );	// lane VKOBJ21
	alloc( fn, g.fin, ww, wh, 0, true );
	if ( newBlur ) {
		alloc( fn, g.qraw, qw, qh, 1, false );
		alloc( fn, g.qfilt, qw, qh, 0, false );
	}
	if ( emis ) {
		const bool eResized = g.ecast.w != ww || g.ecast.h != wh;
		alloc( fn, g.ecast, ww, wh, 0, false );
		alloc( fn, g.eacc[0], ww, wh, newBlur ? 2 : 1, false );
		alloc( fn, g.eacc[1], ww, wh, newBlur ? 2 : 1, false );
		alloc( fn, g.efin, ww, wh, 0, false );
		if ( eResized )
			g.eHistory = false;
	} else
		g.eHistory = false;
	if ( !g.noiseTried ) {
		g.noiseTried = true;
		g.noiseTex = loadNoise( fn );
		if ( !g.noiseTex )
			std::fprintf( stderr, "cell ssgi: blue noise sheet missing, IGN used\n" );
	}
	const bool blue = g.noiseTex && !( s.red & 16 );
	// the interval pyramid: level i is mip i + 1 of the full-size depth, up to FO4CS's geometry mip 4
	int hizN = 0;
	if ( hizOn ) {
		while ( hizN < 4 && ( W >> ( hizN + 1 ) ) >= 1 && ( H >> ( hizN + 1 ) ) >= 1 )
			hizN++;
		if ( !g.hizTex || g.hizW != W || g.hizH != H || g.hizN != hizN ) {
			if ( !g.hizTex )
				fn->glGenTextures( 1, &g.hizTex );
			fn->glBindTexture( GL_TEXTURE_2D, g.hizTex );
			for ( int i = 0; i < hizN; i++ )
				fn->glTexImage2D( GL_TEXTURE_2D, i, GL_RG32F, std::max( W >> ( i + 1 ), 1 ), std::max( H >> ( i + 1 ), 1 ), 0,
					GL_RG, GL_FLOAT, nullptr );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0 );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, hizN - 1 );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			if ( !g.hizFbo )
				fn->glGenFramebuffers( 1, &g.hizFbo );
			g.hizW = W;
			g.hizH = H;
			g.hizN = hizN;
		}
	}
	if ( resized || g.doc != scene->nifModel )
		g.haveHistory = g.eHistory = false;

	// this view (game units): v = R w + t / sc
	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float R[9], T[3];
	for ( int j = 0; j < 3; j++ ) {
		for ( int k = 0; k < 3; k++ )
			R[j * 3 + k] = vt.rotation( j, k );
		T[j] = vt.translation[j] / sc;
	}
	const auto & pm = r->globalUniforms->projectionMatrix;

	// lane SSGI2FRAMES (SSGI2FIX's row b): in a harness run a new view (a path jump, a live switch set, a quality or
	// red change) starts the history and pre-rolls kPreroll frames at once, the next path frame advances one, and a
	// repaint of the same one redoes its last frame from the saved state, so the grab never depends on how many paints
	// the launch happened to run (red `oldframes`: one frame per paint). Live views keep one frame per paint.
	constexpr int kPreroll = 16;
	int subFrames = 1;
	if ( wwHarnessRun() && !( s.red & 512 ) ) {
		SsgiGpu::Key k = {};
		k.doc = scene->nifModel;
		k.gen = wwSwitchGen();
		k.w = W;
		k.h = H;
		k.path = s.pathFrame;
		k.quality = s.quality;
		k.red = s.red;
		k.shapes = int( scene->shapes.size() );	// a cell streamed in since: a new view
		k.p0 = pm[0][0];
		k.p1 = pm[1][1];
		if ( k.path < 0 ) {
			std::memcpy( k.R, R, sizeof( R ) );
			std::memcpy( k.T, T, sizeof( T ) );
		}
		SsgiGpu::Key nextOf = g.key;
		nextOf.path = g.key.path + 1;
		const bool same = g.keyValid && g.haveHistory && std::memcmp( &k, &g.key, sizeof( k ) ) == 0;
		const bool next = g.keyValid && g.haveHistory && k.path >= 0 && g.key.path >= 0
			&& std::memcmp( &k, &nextOf, sizeof( k ) ) == 0;
		if ( same ) {
			g.cur = g.snap.cur;
			g.frame = g.snap.frame;
			g.haveHistory = g.snap.have;
			g.eHistory = g.snap.eHave;
			std::memcpy( g.prevR, g.snap.R, sizeof( R ) );
			std::memcpy( g.prevT, g.snap.T, sizeof( T ) );
		} else if ( !next ) {
			g.haveHistory = g.eHistory = false;
			g.frame = 0;
			std::memcpy( g.prevR, R, sizeof( R ) );
			std::memcpy( g.prevT, T, sizeof( T ) );
			subFrames = kPreroll;
		}
		g.key = k;
		g.keyValid = true;
	} else
		g.keyValid = false;

	NifSkopeOpenGLContext::Program * prog = r->useProgram( "cell_ssgi.prog" );
	if ( !prog ) {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		return;
	}
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	prog->uni1i( "gbuf", 0 );
	prog->uni1i( "scene", 1 );
	prog->uni1i( "src", 2 );
	prog->uni1i( "hist", 3 );
	prog->uni1i( "histMeta", 4 );
	prog->uni1i( "noiseTex", 5 );
	prog->uni1i( "hiz", 6 );
	prog->uni1i( "tstate", 7 );
	prog->uni1i( "qraw", 3 );
	prog->uni1i( "qguide", 4 );
	prog->uni1i( "qfilt", 8 );
	prog->uni1i( "emitTex", 9 );
	prog->uni1i( "emitFin", 9 );
	prog->uni1i( "emitSlices", kEmissiveSlices );
	prog->uni1b( "emitSub", emis || emisOff );
	prog->uni1b( "emissivePass", false );
	prog->uni1b( "emitAdd", false );
	prog->uni1b( "blueNoise", blue );
	prog->uni1i( "hizLevels", hizN );
	prog->uni1b( "fullBreak", wwSsgiFullBreak( s.red ) );
	prog->uni1b( "wantState", newBlur );
	prog->uni1f( "robustRadius", kBlurPx );
	fn->glUniform2i( prog->uniLocation( "quarterSize" ), qw, qh );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	fn->glUniform2i( prog->uniLocation( "workSize" ), ww, wh );
	prog->uni2f( "proj", pm[0][0], pm[1][1] );
	prog->uni1i( "slices", tier.slices );
	prog->uni1i( "steps", tier.steps );
	prog->uni1f( "radius", radius );	// lane INTGI1: kRadius, or the interior's probe spacing
	prog->uni1f( "thickness", kThickness );
	prog->uni1f( "sourceBrightness", kSource );
	prog->uni1b( "oldLaw", ( s.red & 256 ) != 0 );
	prog->uni1f( "saturation", kSaturation );
	prog->uni1f( "historyBlend", kHistoryBlend );
	prog->uni1f( "maxAccum", 1.0f / ( 1.0f - kHistoryBlend ) );
	prog->uni1f( "blurRadius", ( s.red & 8 ) ? 0.0f : kBlurPx / float( std::max( tier.div, 1 ) ) );
	prog->uni1i( "robustTaps", tier.robustTaps );
	prog->uni1f( "normalWeight", kNormalWeight );
	prog->uni1f( "motionAccum", kMotionAccum );
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	auto bind = [&]( int u, GLuint t ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, t );
	};
	const GLenum bufs[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
	/* lane PERFFIX2 (3a): each stage's pass is timed in its group (cellssgiplan.h wwSsgiStageSub), two timestamps a
	 * group change, logged as "| sub ssgi-<group> <ms>" (summed over a harness pre-roll's frames) */
	int curSub = -1;
	bool inEmissive = false;
	auto group = [&]( int sb ) {
		if ( sb == curSub )
			return;
		if ( curSub >= 0 )
			PassTime::subEnd( PassTime::SsgiHiz + curSub );
		if ( sb >= 0 )
			PassTime::subBegin( PassTime::SsgiHiz + sb );
		curSub = sb;
	};
	auto pass = [&]( int stage, const Target & out, GLuint in, int nDraw ) {
		group( wwSsgiStageSub( stage, inEmissive ) );
		bind( 2, in );
		prog->uni1i( "ssgiStage", stage );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, out.fbo );
		fn->glDrawBuffers( nDraw, bufs );
		fn->glViewport( 0, 0, out.w, out.h );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	};
	bind( 0, ao.gbuf );
	if ( hizN > 0 ) {
		// each level reads the one below it alone (base = max = that level), so no level is read while drawn
		bind( 6, g.hizTex );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.hizFbo );
		for ( int i = 0; i < hizN; i++ ) {
			if ( i > 0 ) {
				fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, i - 1 );
				fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, i - 1 );
			}
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.hizTex, i );
			fn->glDrawBuffers( 1, bufs );
			group( wwSsgiStageSub( i == 0 ? 10 : 11, false ) );
			prog->uni1i( "ssgiStage", i == 0 ? 10 : 11 );
			fn->glViewport( 0, 0, std::max( W >> ( i + 1 ), 1 ), std::max( H >> ( i + 1 ), 1 ) );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		}
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0 );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, hizN - 1 );
	}
	bind( 5, blue ? g.noiseTex : 0 );
	bind( 1, sceneTex );
	// the donor's mips for the far taps; lane SSR1 reads level 0 alone, so its filter is put back below
	group( WwSsgiSubMips );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 4 );
	fn->glGenerateMipmap( GL_TEXTURE_2D );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST );
	/* lane VKLIGHT1 (L3): the ordinary cast as Vulkan compute (ssgi_vk.hlsl) into GL's own target; the rest of the chain
	 * stays GL. Only the cast the kernel holds: no emissive chain or subtraction, no interval pyramid, the fill law */
	const bool castVkWant = WwVkPresent::shareWanted( "WW_VKVIEW_SSGI_RED" );
	// lane VKFAR3 (A1): the subtraction (emisOff, the traced volume carries the emission: the all-on route) is the kernel's
	const char * castVkNo = emis ? "the emissive chain (red emitchain)" : hizN > 0 ? "red hiz"
		: ( s.red & 256 ) ? "red oldlaw" : nullptr;
	if ( !castVkWant )
		WwVkPresent::lightSay( WwVkPresent::LightSsgi, false, "red WW_VKVIEW_SSGI_RED=1 or the view not on Vulkan" );
	else
		WwVkPresent::lightSay( WwVkPresent::LightSsgi, true, nullptr );
	auto castVk = [&]( const Target & cst ) {
		if ( !castVkWant )
			return false;
		if ( castVkNo ) {
			WwVkPresent::lightOnGl( WwVkPresent::LightSsgi, castVkNo );
			return false;
		}
		WwVkPresent::LightRun t;
		t.pass = WwVkPresent::LightSsgi;
		auto img = [&]( GLuint tex, unsigned fmt, int w, int h, int levels, bool out ) {
			WwVkPresent::LightImage i;
			i.tex = tex;
			i.glFmt = fmt;
			i.w = w;
			i.h = h;
			i.levels = levels;
			i.in = !out;
			i.out = out;
			t.img.push_back( i );
			return int( t.img.size() ) - 1;
		};
		WwVkPresent::LightDispatch d;
		d.kernel = WwVkPresent::LightSsgiK;
		d.t[0] = img( ao.gbuf, GL_RGBA32F, W, H, 1, false );
		d.t[1] = img( sceneTex, GL_RGBA32F, W, H, 5, false );
		d.t[2] = blue ? img( g.noiseTex, GL_RG8, 128, 8192, 1, false ) : -1;
		d.t[3] = emisOff ? img( GLuint( emitTex ), GL_RGBA16F, W, H, 5, false ) : -1;	// cellssr.cpp's emission, mips 0..4
		d.out0 = img( cst.tex, GL_RGBA16F, cst.w, cst.h, 1, true );
		const float c[3][4] = { { float( W ), float( H ), float( ww ), float( wh ) }, { pm[0][0], pm[1][1], radius, kThickness },
			{ kSource, kSaturation, 0.0f, 0.0f } };
		const int i[4] = { tier.slices, tier.steps, g.frame & 63,
			( blue ? 1 : 0 ) | ( wwSsgiFullBreak( s.red ) ? 2 : 0 ) | ( emisOff ? 4 : 0 ) };
		std::memcpy( d.pc, c, sizeof( c ) );
		std::memcpy( d.pc + 112, i, sizeof( i ) );
		t.d.push_back( d );
		std::string why;
		return WwVkPresent::lightRun( t, why );
	};
	// one chain: cast, temporal, denoise into out (the emissive one with its spans, then the ordinary adding it)
	auto chain = [&]( int castStage, Target & cst, const Target & pv, Target & nw, Target & out ) {
		bind( 3, pv.tex );
		bind( 4, pv.tex2 );
		bind( 7, newBlur ? pv.tex3 : 0 );
		if ( castStage != 1 || !castVk( cst ) )
			pass( castStage, cst, 0, 1 );
		pass( 2, nw, cst.tex, newBlur ? 3 : 2 );
		const bool add = emis && castStage == 1;
		if ( add )
			bind( 9, g.efin.tex );	// the emissive result now (the emission's own unit, done with)
		prog->uni1b( "emitAdd", add );
		if ( !newBlur ) {
			pass( 3, out, nw.tex, 1 );	// SSGI1's 5x5 (red `oldblur`), or none (red `noblur`)
		} else {
			// FO4CS's robust denoise into the cast target (spent), then the quarter pyramid into out
			bind( 7, nw.tex3 );
			pass( 4, cst, nw.tex, 1 );
			pass( 5, g.qraw, cst.tex, 2 );
			bind( 3, g.qraw.tex );
			bind( 4, g.qraw.tex2 );
			pass( 6, g.qfilt, 0, 1 );
			bind( 8, g.qfilt.tex );
			pass( 7, out, cst.tex, 1 );
		}
	};
	for ( int sub = 0; sub < subFrames; sub++ ) {
		bind( 9, emis || emisOff ? GLuint( emitTex ) : 0 );	// the last chain left efin there
		if ( sub == subFrames - 1 ) {	// lane SSGI2FRAMES: the state a repaint of this view redoes from
			g.snap = { g.cur, g.frame, g.haveHistory, g.eHistory, {}, {} };
			std::memcpy( g.snap.R, g.prevR, sizeof( R ) );
			std::memcpy( g.snap.T, g.prevT, sizeof( T ) );
		}
		// last frame's view the same; cur -> prev = Rp R^T (v - t) + tp
		float M[9], Mt[3];	// M = Rp R^T (row major), Mt = tp - M t
		for ( int i = 0; i < 3; i++ ) {
			for ( int k = 0; k < 3; k++ ) {
				float a = 0.0f;
				for ( int j = 0; j < 3; j++ )
					a += g.prevR[i * 3 + j] * R[k * 3 + j];
				M[i * 3 + k] = a;
			}
		}
		for ( int i = 0; i < 3; i++ )
			Mt[i] = g.prevT[i] - ( M[i * 3] * T[0] + M[i * 3 + 1] * T[1] + M[i * 3 + 2] * T[2] );
		float Mcol[9];	// GL wants column major
		for ( int i = 0; i < 3; i++ )
			for ( int k = 0; k < 3; k++ )
				Mcol[k * 3 + i] = M[i * 3 + k];
		bool moving = false;
		for ( int i = 0; i < 9; i++ )
			moving = moving || std::fabs( M[i] - ( i % 4 == 0 ? 1.0f : 0.0f ) ) > 1.0e-5f;
		for ( int i = 0; i < 3; i++ )
			moving = moving || std::fabs( Mt[i] ) > 1.0e-3f;
		prog->uni1b( "moving", moving );
		fn->glUniformMatrix3fv( prog->uniLocation( "curToPrev" ), 1, GL_FALSE, Mcol );
		prog->uni3f( "curToPrevT", Mt[0], Mt[1], Mt[2] );
		prog->uni1i( "frameIndex", g.frame & 63 );
		if ( emis ) {
			// FO4CS: the emitters' own cast, history and denoise; the ordinary result adds it at the end
			prog->uni1b( "emissivePass", true );
			prog->uni1b( "historyValid", g.eHistory && !( s.red & 4 ) );
			inEmissive = true;
			chain( 8, g.ecast, g.eacc[g.cur ^ 1], g.eacc[g.cur], g.efin );
			inEmissive = false;
			prog->uni1b( "emissivePass", false );
		}
		// the ordinary cast reads the emission (unit 9) to take it off its donor; its last stage reads efin there
		prog->uni1b( "historyValid", g.haveHistory && !( s.red & 4 ) );
		chain( 1, g.cast, g.acc[g.cur ^ 1], g.acc[g.cur], g.fin );
		std::memcpy( g.prevR, R, sizeof( R ) );
		std::memcpy( g.prevT, T, sizeof( T ) );
		g.cur ^= 1;
		g.haveHistory = true;
		g.eHistory = emis;
		g.frame++;
	}
	group( -1 );
	prog->uni1b( "emitAdd", false );
	r->stopProgram();
	bind( 1, sceneTex );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	for ( int u = 0; u < 10; u++ )
		bind( u, 0 );
	fn->glActiveTexture( GLenum( prevActive ) );
	for ( const Target & a : g.acc ) {
		const GLenum b0 = GL_COLOR_ATTACHMENT0;
		fn->glBindFramebuffer( GL_FRAMEBUFFER, a.fbo );
		fn->glDrawBuffers( 1, &b0 );
	}

	g.ready = true;
	g.doc = scene->nifModel;

	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
	fn->glDepthMask( depthMask );
	if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
	if ( wasCull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
	if ( wasBlend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
	if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST ); else fn->glDisable( GL_SCISSOR_TEST );
}

void wwCellSsgiDraw( Scene * scene, bool cellProgram )
{
	if ( WwVkPresent::viewIsNative() )
		return;
	if ( !scene || !scene->renderer || !cellProgram )
		return;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || !wwIsCellProgramName( prog->name ) || prog->uniLocation( "cellSsgiOn" ) < 0 )
		return;
	const SsgiState & s = st();
	const auto it = gpus().constFind( r );
	const bool have = it != gpus().constEnd() && it->unit > 0;
	// the scene pass (lane SSR1's) is the donor: it never reads the bounce it feeds
	const bool on = have && it->ready && it->doc == scene->nifModel && !( s.red & 1 ) && !wwCellSsrInPass()
		&& !wwDrawBlend() && wwCellLightsWanted( scene );
	prog->uni1b( "cellSsgiOn", on );
	if ( !have )
		return;
	WwCellUni::Units<std::remove_pointer_t<decltype( r->fn )>> u( r->fn, wwCellUniDsa() );	// lane CELLUNI2: no query
	if ( !u.dsa )
		u.seed( wwDrawActiveTexture() );	// lane PERF3
	u.bind( it->unit, GL_TEXTURE_2D, on ? it->fin.tex : 0 );
	u.done();
	prog->uni1i( "cellSsgi", it->unit );
	if ( on ) {
		int vp[4];
		wwDrawViewport( vp );
		prog->uni4f_l( prog->uniLocation( "cellSsgiRect" ), FloatVector4( float( vp[0] ), float( vp[1] ),
			1.0f / float( std::max( vp[2], 1 ) ), 1.0f / float( std::max( vp[3], 1 ) ) ) );
		prog->uni2f( "cellSsgiK", kAoAmount, kIndirect );
		prog->uni1i( "cellSsgiRed", s.red );
	}
}

void wwCellSsgiSetPath( int frame )
{
	st().pathFrame = frame;
}

std::uintptr_t wwCellSsgiNativeKey( Scene * scene )
{
	if ( !WwVkPresent::viewIsNative() || !scene )
		return 0;
	const auto it = gpus().constFind( nullptr );
	if ( it == gpus().constEnd() || !it->ready || it->doc != scene->nifModel )
		return 0;
	return reinterpret_cast<std::uintptr_t>( it->finKey.get() );
}
