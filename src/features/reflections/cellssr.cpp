/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "features/reflections/cellssr.h"
#include "features/reflections/cellssrwater.h"	// lane FIX1101A: the water's own reflections part
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "features/gi/cellssgi.h"
#include "features/shared/cellpasstime.h"	// lane PERF2: the draws' CPU setup time
#include "features/near/celldrawstate.h"	// lane PERF3
#include "gl/cellunits.h"
#include "gl/celluniform.h"	// lane CELLUNI2

#include "gl/celllights.h"
#include "features/far-lod/cellfarinst.h"
#include "features/exposure/cellhdr.h"	// lane FRAMEFMT1: the frame's colour format for the previous-frame copy
#include "features/vkframe/vkpresent.h"	// lane VKLIGHT2: the full-screen stages on the present device
#include "features/vkframe/vkwater.h"	// lane VKWATER4: the water ray pass's depth twin
extern bool wwVkCellRenderSsrScene( Scene * scene, std::uintptr_t sceneKey, std::uintptr_t depthKey, int w, int h, std::string & why );
extern bool wwVkCellRenderSsrWaterRays( Scene * scene, std::uintptr_t wrayKey, std::uintptr_t depthKey, int w, int h, std::string & why );
#include "features/water/cellwater.h"
#include "gl/celllooks.h"	// lane WATERREFL1: the Water reflections row picks the water march's twin
#include "gl/glnode.h"
#include "features/particles/glparticles.h"	// lane PERFFIX1: the water ray walk skips particles after the masks shut
#include "gl/glscene.h"
#include "features/particles/cellfxres.h"	// lane PERFFIX1: the soft-effect layer keeps the sorted list in the water rays
#include "gl/glshape.h"
#include "gl/renderer.h"

#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>

/* ---- the screen-space reflections (cellssr.h, res/shaders/features/reflections/cell_ssr.frag) ---- */
namespace
{

constexpr int kSsrUnit = WwCellUnit::Ssr;			// the reflection (sampler2D, half the view); 10..16 are the cell lights' and AO's
// the game's: color scale, angle gate, normal z scale, confidence scale; its camera's near; its far ceiling
constexpr float kSsrK[4] = { 1.0f, 0.2f, 2.0f, 1.0f };
constexpr float kSsrNear = 15.0f, kSsrFarMax = 353840.0f;

struct SsrState
{
	bool loaded = false;
	quint64 liveGen = 0;	// lane TESTDRIVER1: the switch generation last read
	int red = 0;			// 1 off (computed, not applied), 2 nogap, 4 nofade
	int probe = 0;			// WW_CELL_LIT_PROBE: another probe reads its own term, without the reflection
	QString dump;			// WW_CELL_SSR_DUMP
	bool pass = false;		// the scene pass is drawing
	bool waterRay = false;	// the water ray pass is drawing
	bool waterRayShut = false;	// lane PERFFIX1: in it, a draw that is not water shut the masks (wwCellSsrDraw)
	// lane VKWATER4: the ray pass's shared target + depth twin this pass (0: the water's rays on GL, vkRayNo why)
	unsigned int vkRayFbo = 0, vkRayColor = 0, vkRayDepth = 0;
	int vkRayW = 0, vkRayH = 0;
	std::string vkRayNo;
	unsigned int gbuf = 0;
	bool flagged = false;	// the draw being set up carries the flag
	int zreuse = 0;			// lane PERF4: the scene pass tests against the obscurance pass's depth (1; 2 = its red)
	bool on = true, ext = false, pinOn = false, pinExt = false;	// the rows (cellssr.h)
	// lane FIX1101A (cellssrwater.h): the water's own part, on by default; its red ties it to the SSR row again
	bool water = true, pinWater = false, waterRed = false;
	int lastVerdict = -1;	// the telemetry line prints when it changes
};

SsrState & ssr()
{
	static SsrState s;
	// lane TESTDRIVER1: a live set of these switches re-reads them (pins and or-ed reds back to their defaults first)
	if ( !s.loaded || wwSwitchMovedFor( s.liveGen, { "WW_CELL_SSR", "WW_CELL_LIT_PROBE" } ) ) {
		s.loaded = true;
		s.liveGen = wwSwitchGen();
		const QByteArray red = wwEnv( "WW_CELL_SSR_RED" ).trimmed();
		s.red = red == "off" ? 1 : red == "nogap" ? 2 : red == "nofade" ? 4 : 0;
		s.dump = QString::fromLocal8Bit( wwEnv( "WW_CELL_SSR_DUMP" ) );
		s.probe = wwEnvInt( "WW_CELL_LIT_PROBE" );
		const QByteArray pinOn = wwEnv( "WW_CELL_SSR" ).trimmed(), pinExt = wwEnv( "WW_CELL_SSR_EXT" ).trimmed();
		s.pinOn = !pinOn.isEmpty();
		s.pinExt = !pinExt.isEmpty();
		s.on = s.pinOn ? pinOn != "0" : QSettings().value( QStringLiteral( "WW/CellSsr" ), true ).toBool();
		// lane DEFAULTS1: outdoors ships on (the one SSR row means both halves); WW_DEFAULTS1_RED=1 = the old row
		s.ext = s.pinExt ? pinExt != "0" : wwEnvInt( "WW_DEFAULTS1_RED" ) == 1
			? QSettings().value( QStringLiteral( "WW/CellSsrExterior" ), false ).toBool()
			: QSettings().value( QStringLiteral( "WW/CellSsrExterior2" ), true ).toBool();
		const QByteArray pinWater = wwEnv( "WW_CELL_SSR_WATER" ).trimmed();
		s.pinWater = !pinWater.isEmpty();
		s.water = s.pinWater ? pinWater != "0" : QSettings().value( QStringLiteral( "WW/CellSsrWater" ), true ).toBool();
		s.waterRed = wwEnv( "WW_CELL_SSR_WATER_RED" ).trimmed() == "1";
	}
	return s;
}

//! lane FIX1101A: this frame's verdict inputs (cellssrwater.h)
WwSsrVerdictIn ssrVerdictIn( const SsrState & s, const WwCellLighting * L, bool waterSsr, bool aoTargets )
{
	WwSsrVerdictIn v;
	v.cell = L != nullptr;
	v.rowOn = s.on;
	v.ext = s.ext;
	v.interior = L && L->interior;
	v.waterWanted = waterSsr;
	v.waterRow = s.water;
	v.red = s.waterRed;
	v.aoTargets = aoTargets;
	return v;
}

struct SsrTarget
{
	GLuint tex = 0, fbo = 0;
	int w = 0, h = 0;
	GLenum fmt = 0;	// lane FRAMEFMT1: the format ssrAlloc made it in
	bool vk = false;	// lane VKLIGHT2: tex is a shared target (WwVkPresent::sharedTarget, keyed by this target): never deleted here
};

struct SsrGpu
{
	SsrTarget scene;			// full size: the lit color without the reflection, alpha the flag (RGBA32F, bilinear)
	SsrTarget ray;				// half size: u0, v0, start depth
	SsrTarget raw, across, fin;	// half size: rgb the reflected color, a the confidence (bilinear)
	SsrTarget wray;				// full size, bottom row first: the water's ray in the view, view depth
	SsrTarget emission;				// lane SSGI2: full size, the scene pass's emitted share (RGBA16F, a = coverage, mips 0..4)
	const void * doc = nullptr;
	bool ready = false;
	bool sceneReady = false;	// lane SSGI1: step 1 drew this frame (the bounce's donor)
	bool emitReady = false;		// lane SSGI2: step 1 also wrote the emission (the bounce's emissive cast)
	bool waterOnly = false;		// an exterior: the pass ran for the water alone
	bool haveWater = false;		// the water ray pass drew
	bool waterPart = false;		// lane FIX1101A: this frame's pass ran for the water (its previous frame is kept too)
	int unit = -1;
	// lane PERF3 (WW_CELL_SSR_PREV): the previous frame's resolved linear color and its camera
	SsrTarget prev;
	bool prevValid = false;
	const void * prevDoc = nullptr;
	float prevRot[9] = {}, prevT[3] = {}, prevSc = 1.0f, prevP00 = 1.0f, prevP11 = 1.0f;
	int lastPrev = -1;			// the telemetry line prints when the verdict changes
};

// lane PERFFIX1: the bounce's donor and the water's rays from the previous frame too; =1 the scene pass as before (live)
bool wwCellReflPrevRed()
{
	WW_SWITCH_STATIC( bool, red, wwEnvInt( "WW_CELL_REFL_PREV_RED" ) == 1 );
	return red;
}

bool ssrPrevOn()
{
	// lane PERF5: a speed change, on with the reflections; WW_CELL_SSR_PREV=0 or a red is the test way back
	WW_SWITCH_STATIC( bool, on, wwEnv( "WW_CELL_SSR_PREV" ).trimmed() != "0" && wwEnvInt( "WW_CELL_SSR_PREV_RED" ) == 0
		&& wwEnvInt( "WW_PERF3_RED" ) == 0 );	// lane LIVESET1: follows a live set
	return on;
}

QHash<const void *, SsrGpu> & ssrGpus()
{
	static QHash<const void *, SsrGpu> g;
	return g;
}

void ssrAlloc( NifSkopeOpenGLContext::GLFunctions * fn, SsrTarget & t, int w, int h, bool linear, GLenum fmt = GL_RGBA32F )
{
	if ( t.tex && t.w == w && t.h == h && t.fmt == fmt )
		return;
	if ( !t.tex )
		fn->glGenTextures( 1, &t.tex );
	if ( !t.fbo )
		fn->glGenFramebuffers( 1, &t.fbo );
	fn->glBindTexture( GL_TEXTURE_2D, t.tex );
	fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( fmt ), w, h, 0, GL_RGBA, GL_FLOAT, nullptr );
	t.fmt = fmt;
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, t.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0 );
	t.w = w;
	t.h = h;
}

/* lane VKLIGHT2: the target on the present device (vk, RGBA32F, keyed by the target) or GL's own as ssrAlloc made it.
 * false: the shared one could not be made (GL's own is left in place) */
bool ssrPlace( NifSkopeOpenGLContext::GLFunctions * fn, SsrTarget & t, int w, int h, bool linear, bool vk, std::string & why )
{
	const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( &t );
	if ( !vk ) {
		if ( t.vk ) {
			WwVkPresent::sharedTargetDrop( key );
			t.tex = 0;
			t.vk = false;
		}
		ssrAlloc( fn, t, w, h, linear );
		return true;
	}
	unsigned tex = 0;
	if ( !WwVkPresent::sharedTarget( key, 0, w, h, 1, GL_RGBA32F, tex, why ) || !tex ) {
		ssrPlace( fn, t, w, h, linear, false, why );
		return false;
	}
	if ( t.vk && t.tex == tex )
		return true;
	if ( t.tex && !t.vk )
		fn->glDeleteTextures( 1, &t.tex );
	t.tex = tex;
	t.vk = true;
	t.fmt = GL_RGBA32F;
	t.w = w;
	t.h = h;
	fn->glBindTexture( GL_TEXTURE_2D, t.tex );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	if ( !t.fbo )
		fn->glGenFramebuffers( 1, &t.fbo );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, t.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0 );
	return true;
}

/* lane PERF3: game-unit view P = R world + t / sc (cellAoPassOut's depth); the previous view: M P + T with
 * M = Rp R^T, T = tp / scp - M t / sc (M row-major) */
void ssrPrevMT( const SsrGpu & g, const Transform & vt, float M[9], float T[3] )
{
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ ) {
			float m = 0.0f;
			for ( int k = 0; k < 3; k++ )
				m += g.prevRot[i * 3 + k] * vt.rotation( j, k );
			M[i * 3 + j] = m;
		}
	for ( int i = 0; i < 3; i++ ) {
		float mt = 0.0f;
		for ( int j = 0; j < 3; j++ )
			mt += M[i * 3 + j] * vt.translation[j];
		T[i] = g.prevT[i] / g.prevSc - mt / sc;
	}
}

// lane VKLIGHT2: the route's line, one a 5 s window while the stages are wanted on Vulkan, else once a change
void ssrVkSay( bool wanted, const std::string & glWhy )
{
	static std::string said;
	static QElapsedTimer at;
	if ( !wanted ) {
		const std::string line = "vk ssr: on GL (" + glWhy + ")";
		if ( line != said ) {
			said = line;
			std::fprintf( stderr, "%s\n", line.c_str() );
		}
		return;
	}
	if ( at.isValid() && at.elapsed() < 5000 && said.rfind( "vk ssr: on V", 0 ) == 0 )
		return;
	at.start();
	const WwVkPresent::SsrStat st = WwVkPresent::takeSsrStat();
	char b[512];
	if ( st.runs > 0 )
		std::snprintf( b, sizeof( b ), "vk ssr: on Vulkan %d frames (ssr_vk stages 5, 1-4, one crossing; %d pipelines built in %.1f ms; "
			"drawing thread %.3f ms, max %.3f)", st.runs, st.pipelines, st.buildMs, st.cpuMs / st.runs, st.maxMs );
	else
		std::snprintf( b, sizeof( b ), "vk ssr: on Vulkan wanted, 0 frames run" );
	std::string line = b;
	if ( st.gl > 0 )
		line += ", on GL " + std::to_string( st.gl ) + " frames (last: " + st.glWhy + ")";
	if ( st.fails > 0 )
		line += ", " + std::to_string( st.fails ) + " refused to GL (last: " + st.failWhy + ")";
	said = line;
	std::fprintf( stderr, "%s\n", line.c_str() );
}

bool ssrIsCellProgram( const NifSkopeOpenGLContext::Program * p )
{
	return p && ( wwIsCellProgramName( p->name ) );
}

/*! lane REFLDRAWS1, gates only: the water rays just drawn the new way, read back; then cleared, drawn by the old walk
 *  and compared. The old walk's result stays, so a check row's picture is the old one. */
template <typename F> void ssrWaterRayCheck( NifSkopeOpenGLContext::GLFunctions * fn, GLuint fbo, int W, int H, F oldWalk )
{
	static std::vector<float> a, b;	// scratch: the GL thread alone draws
	static long long frames = 0, bad = 0, lastDiff = -1;
	a.resize( size_t( W ) * size_t( H ) * 4 );
	b.resize( a.size() );
	auto readBack = [&]( std::vector<float> & v ) {
		GLint prevRead = 0;
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, fbo );
		fn->glReadBuffer( GL_COLOR_ATTACHMENT0 );
		fn->glReadPixels( 0, 0, W, H, GL_RGBA, GL_FLOAT, v.data() );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	};
	readBack( a );
	const GLfloat none4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glClearBufferfv( GL_COLOR, 0, none4 );
	fn->glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );	// the pass's start state
	fn->glDepthMask( GL_TRUE );
	oldWalk();
	readBack( b );
	long long diff = 0, water = 0;
	for ( size_t p = 0; p < a.size(); p += 4 ) {
		diff += std::memcmp( &a[p], &b[p], 4 * sizeof( float ) ) != 0 ? 1 : 0;
		water += ( b[p] != 0.0f || b[p + 1] != 0.0f || b[p + 2] != 0.0f || b[p + 3] != 0.0f ) ? 1 : 0;
	}
	frames++;
	bad += diff ? 1 : 0;
	if ( diff != lastDiff || frames % 120 == 0 ) {
		lastDiff = diff;
		std::fprintf( stderr, "refldraws check: water rays differ px=%lld of %lld (old walk wrote %lld) frames=%lld bad=%lld (must be 0)\n",
			diff, (long long)( a.size() / 4 ), water, frames, bad );
	}
}

}	// namespace

bool wwCellSsrOn()
{
	return ssr().on;
}

void wwCellSsrSetOn( bool on )
{
	SsrState & s = ssr();
	if ( s.pinOn )
		return;
	s.on = on;
	QSettings().setValue( QStringLiteral( "WW/CellSsr" ), on );
}

bool wwCellSsrExteriorOn()
{
	return ssr().ext;
}

void wwCellSsrExteriorSetOn( bool on )
{
	SsrState & s = ssr();
	if ( s.pinExt )
		return;
	s.ext = on;
	QSettings().setValue( QStringLiteral( "WW/CellSsrExterior2" ), on );
}

bool wwCellSsrWantsTargets( Scene * scene )
{
	if ( !scene || ( !WwVkPresent::viewIsNative() && !scene->renderer ) || !wwCellLightsWanted( scene ) )
		return false;
	const SsrState & s = ssr();
	const WwCellLighting * L = wwCellLightsFor( scene->nifModel );
	// the same verdict as wwCellSsrPass, before its "no obscurance pass" step (lane FIX1101A: cellssrwater.h)
	return wwSsrWantsTargets( ssrVerdictIn( s, L, wwCellWaterSsrWanted( scene ), true ) ) || wwCellSsgiWantsScene( scene );
}

void wwCellSsrNote( bool flagged )
{
	ssr().flagged = flagged;
}

bool wwCellSsrPrevStencil()
{
	return ssrPrevOn() && ssr().on;
}

bool wwCellSsrFlagged()
{
	return ssr().flagged;
}

static int g_ssrNatTags[10] = {};
static WwCellSsrNativeKeys g_ssrNatKeys;
static const void * g_ssrNatDoc = nullptr;

void wwCellSsrKeepFrame( Scene * scene, unsigned int hdrFbo, int w, int h )
{
	if ( WwVkPresent::viewIsNative() ) {
		if ( !ssrPrevOn() || !scene || w <= 0 || h <= 0 )
			return;
		SsrGpu & g = ssrGpus()[nullptr];
		if ( !ssr().on && !g.waterPart && !( !wwCellReflPrevRed() && wwCellSsgiWantsScene( scene ) ) )
			return;
		const std::uintptr_t srcKey = WwVkPresent::toneFrameColorKey();
		if ( !srcKey )
			return;
		const std::uintptr_t kPrev = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[0] );
		std::string why;
		if ( !WwVkPresent::sharedTargetNative( kPrev, 0, w, h, 1, 0x8814u, why )
			|| !WwVkPresent::sharedCopyOrResolveNative( srcKey, kPrev, false, why ) )
			return;
		g.prev.w = w;
		g.prev.h = h;
		const Transform & vt = scene->view;
		for ( int j = 0; j < 3; j++ ) {
			for ( int k = 0; k < 3; k++ )
				g.prevRot[j * 3 + k] = vt.rotation( j, k );
			g.prevT[j] = vt.translation[j];
		}
		g.prevSc = vt.scale != 0.0f ? vt.scale : 1.0f;
		if ( const FloatVector4 * pm = scene->activeProjection() ) {
			g.prevP00 = pm[0][0];
			g.prevP11 = pm[1][1];
		}
		g.prevValid = true;
		g.prevDoc = scene->nifModel;
		g_ssrNatKeys.prevKey = kPrev;
		return;
	}
	if ( !ssrPrevOn() || !scene || !scene->renderer || !hdrFbo || w <= 0 || h <= 0 )
		return;
	Renderer * r = scene->renderer;
	SsrGpu & g = ssrGpus()[r];
	// lane FIX1101A: kept for the SSR row (as before) or for a frame whose pass ran for the water alone
	// lane PERFFIX1: or for the bounce's donor (stage 5), unless WW_CELL_REFL_PREV_RED=1
	if ( !ssr().on && !g.waterPart && !( !wwCellReflPrevRed() && wwCellSsgiWantsScene( scene ) ) )
		return;
	auto fn = r->fn;
	GLint prevDraw = 0, prevRead = 0;
	if ( const WwCellUni::KnownGl * kn = WwCellUni::known( fn ) ) {	// lane CELLUNI4: the tone map's known state
		prevDraw = kn->draw;
		prevRead = kn->read;
	} else {
		fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	}
	// lane FRAMEFMT1: the frame's own format (RGBA16F by default): a multisampled resolve needs equal formats
	ssrAlloc( fn, g.prev, w, h, true, GLenum( wwCellHdrColorFormat() ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( hdrFbo ) );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, g.prev.fbo );
	fn->glBlitFramebuffer( 0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST );	// the samples resolved
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	const Transform & vt = scene->view;
	for ( int j = 0; j < 3; j++ ) {
		for ( int k = 0; k < 3; k++ )
			g.prevRot[j * 3 + k] = vt.rotation( j, k );
		g.prevT[j] = vt.translation[j];
	}
	g.prevSc = vt.scale != 0.0f ? vt.scale : 1.0f;
	const auto & pm = r->globalUniforms->projectionMatrix;
	g.prevP00 = pm[0][0];
	g.prevP11 = pm[1][1];
	g.prevValid = true;
	g.prevDoc = scene->nifModel;
}

void wwCellSsrPass( Scene * scene, bool run )
{
	if ( !scene )
		return;
	SsrState & s = ssr();
	if ( WwVkPresent::viewIsNative() ) {
		SsrGpu & g = ssrGpus()[nullptr];
		g.ready = false;
		g.sceneReady = false;
		g.waterPart = false;
		g_ssrNatKeys.sceneKey = g_ssrNatKeys.emitKey = g_ssrNatKeys.rawKey = g_ssrNatKeys.finKey = 0;
		g_ssrNatDoc = nullptr;
		if ( !run || !wwCellLightsWanted( scene ) )
			return;
		const WwCellLighting * L = wwCellLightsFor( scene->nifModel );
		WwCellAoNativeKeys ao;
		const bool aoHave = L && wwCellAoNativeKeys( scene, ao );
		const WwSsrVerdictIn vin = ssrVerdictIn( s, L, wwCellWaterSsrWanted( scene ), aoHave );
		const bool waterSsr = wwSsrWaterPart( vin );
		const int verdict = wwSsrVerdict( vin );
		const bool passOn = verdict == 4 || verdict == 5 || verdict == 6;
		const bool sceneOnly = !passOn && L && wwCellSsgiWantsScene( scene ) && aoHave;
		if ( !passOn && !sceneOnly )
			return;
		g.waterOnly = wwSsrWaterOnly( vin );
		g.waterPart = waterSsr && passOn;
		g.haveWater = false;
		const int W = ao.w, H = ao.h;
		const int hw = std::max( ( W + 1 ) / 2, 1 ), hh = std::max( ( H + 1 ) / 2, 1 );
		const std::uintptr_t kPrev = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[0] );
		const std::uintptr_t kAtlas = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[1] );
		const std::uintptr_t kScene = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[2] );
		const std::uintptr_t kWray = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[3] );
		const std::uintptr_t kRay = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[4] );
		const std::uintptr_t kRaw = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[5] );
		const std::uintptr_t kAcross = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[6] );
		const std::uintptr_t kFin = reinterpret_cast<std::uintptr_t>( &g_ssrNatTags[7] );
		std::string why;
		// ssr_vk.hlsl writes rgba32f storage images (LightBindingsVk.hlsli default): match exact VK_FORMAT_R32G32B32A32_SFLOAT!
		if ( !WwVkPresent::sharedTargetNative( kScene, 0, W, H, 1, 0x8814u, why )
			|| !WwVkPresent::sharedTargetNative( kWray, 0, W, H, 1, 0x8814u, why )
			|| !WwVkPresent::sharedTargetNative( kRay, 0, hw, hh, 1, 0x8814u, why )
			|| !WwVkPresent::sharedTargetNative( kRaw, 0, hw, hh, 1, 0x8814u, why )
			|| !WwVkPresent::sharedTargetNative( kAcross, 0, hw, hh, 1, 0x8814u, why )
			|| !WwVkPresent::sharedTargetNative( kFin, 0, hw, hh, 1, 0x8814u, why ) )
			return;
		// Always build linear kScene (rgb = linear lit scene, a = per-material cellSsrMat flag) via z-reused probe 60 pass
		if ( !ao.depthKey || !wwVkCellRenderSsrScene( scene, kScene, ao.depthKey, W, H, why ) )
			return;
		// Wave 248: Render Pure-Vulkan water reflection rays into kWray so Crest Water 4 gets live SSR!
		std::string wrayWhy;
		if ( g.waterPart )
			g.haveWater = wwVkCellRenderSsrWaterRays( scene, kWray, ao.depthKey, W, H, wrayWhy );
		float p00 = 1.0f, p11 = 1.0f, farZ = 100000.0f;
		if ( const FloatVector4 * pm = scene->activeProjection() ) {
			p00 = pm[0][0];
			p11 = pm[1][1];
			// Wave 249: Pure-Vulkan uses Reverse-Z [0, 1] (pm[2][2] = nr/(fr-nr) >= 0, pm[3][2] = nr*fr/(fr-nr) > 0).
			// The old OpenGL formula pm[3][2] / (pm[2][2] + 1) returned nearZ (~16 u!) instead of farZ (~122880 u),
			// terminating every water & opaque SSR ray at 16 units from the camera!
			if ( pm[3][2] > 0.0f && pm[2][2] >= 0.0f )
				farZ = ( pm[2][2] > 1e-6f ) ? ( pm[3][2] / pm[2][2] ) : 1000000.0f;
			else if ( std::fabs( pm[2][2] + 1.0f ) > 1e-6f )
				farZ = pm[3][2] / ( pm[2][2] + 1.0f );
		}
		const Transform & vt = scene->view;
		float rot[9];
		for ( int j = 0; j < 3; j++ )
			for ( int k = 0; k < 3; k++ )
				rot[j * 3 + k] = vt.rotation( j, k );
		WwVkPresent::SsrRun v;
		v.W = W; v.H = H; v.hw = hw; v.hh = hh;
		v.gbufKey = ao.gbufKey;
		for ( int m = 1; m < 5; m++ ) {
			v.mipKey[m] = ao.mipKey[m];
			v.mipW[m] = ao.mipW[m];
			v.mipH[m] = ao.mipH[m];
		}
		v.atlasKey = kAtlas;
		v.prevKey = 0;
		v.prevFmt = 0;
		v.sceneKey = kScene;
		v.wrayKey = kWray;
		v.rayKey = kRay;
		v.rawKey = kRaw;
		v.acrossKey = kAcross;
		v.finKey = kFin;
		v.haveWater = g.haveWater;
		v.waterLook = wwLookOn( WwLook::WaterRefl ) || wwCellSsrWaterAll();
		v.prevOn = false;
		v.stage5 = false;
		v.march = !sceneOnly;
		const float c0[4] = { float( W ), float( H ), float( hw ), float( hh ) };
		const float c1[4] = { p00, p11, kSsrNear, farZ };
		for ( int k = 0; k < 4; k++ ) {
			v.c[0][k] = c0[k];
			v.c[1][k] = c1[k];
			v.c[2][k] = kSsrK[k];
		}
		for ( int j = 0; j < 3; j++ )
			for ( int k = 0; k < 3; k++ )
				v.c[3 + j][k] = rot[j * 3 + k];
		v.i[0] = s.red | ( s.waterRed ? 8 : 0 );
		v.i[1] = g.haveWater ? 1 : 0;
		v.i[2] = g.waterOnly ? 0 : 1;
		const bool ssrOk = sceneOnly || WwVkPresent::ssrRun( v, why );
		{
			static int sLastLog[5] = { -1, -1, -1, -1, -1 };
			const int curLog[5] = { g.waterPart ? 1 : 0, g.haveWater ? 1 : 0, ssrOk ? 1 : 0, v.waterLook ? 1 : 0, int( farZ ) };
			if ( std::memcmp( sLastLog, curLog, sizeof( curLog ) ) != 0 ) {
				std::memcpy( sLastLog, curLog, sizeof( curLog ) );
				std::fprintf( stderr, "ssr native: waterPart=%d haveWater=%d ssrOk=%d waterLook=%d farZ=%.0f wrayWhy='%s' ssrWhy='%s'\n",
					curLog[0], curLog[1], curLog[2], curLog[3], double( farZ ), wrayWhy.c_str(), why.c_str() );
			}
		}
		if ( ssrOk ) {
			g_ssrNatKeys.sceneKey = kScene;
			g_ssrNatKeys.rawKey = sceneOnly ? 0 : kRaw;
			g_ssrNatKeys.finKey = sceneOnly ? 0 : kFin;
			g_ssrNatKeys.prevKey = kPrev;
			g_ssrNatKeys.w = W;
			g_ssrNatKeys.h = H;
			g_ssrNatDoc = scene->nifModel;
			g.sceneReady = true;
			if ( !sceneOnly ) {
				g.ready = true;
				g.doc = scene->nifModel;
			}
		}
		return;
	}
	if ( !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	SsrGpu & g = ssrGpus()[r];
	g.ready = false;
	g.sceneReady = false;
	g.waterPart = false;
	if ( !run || !wwCellLightsWanted( scene ) )
		return;
	const WwCellLighting * L = wwCellLightsFor( scene->nifModel );
	WwCellAoTargets ao;
	/* the rows; an exterior only with "SSR outdoors". Lane FIX1101A (cellssrwater.h): the water's part runs on its own
	 * row (on by default) whatever the SSR row says, outdoors and indoors: verdict 5 (exterior, SSR outdoors off) or 6
	 * (SSR row off) is the pass for the water alone. The red WW_CELL_SSR_WATER_RED=1 ties it to the SSR row again. */
	const bool aoHave = L && wwCellAoTargets( scene, ao );
	const WwSsrVerdictIn vin = ssrVerdictIn( s, L, wwCellWaterSsrWanted( scene ), aoHave );
	const bool waterSsr = wwSsrWaterPart( vin );
	const int verdict = wwSsrVerdict( vin );
	if ( verdict != s.lastVerdict ) {
		static const char * const words[7] = { "no cell", "off (row)", "off (exterior, SSR outdoors row off)",
			"off (no obscurance pass)", "on", "water only (exterior, SSR outdoors row off)",
			"water only (SSR row off; the water's own row WW_CELL_SSR_WATER on)" };
		std::fprintf( stderr, "cell ssr: %s %s%s\n", words[verdict], L ? ( L->interior ? "interior" : "exterior" ) : "-",
			s.waterRed ? " (WW_CELL_SSR_WATER_RED=1: the water follows the SSR row)" : "" );
		s.lastVerdict = verdict;
	}
	const bool passOn = verdict == 4 || verdict == 5 || verdict == 6;
	// lane SSGI1: the bounce reads step 1 alone; the printed verdict stays the reflections'
	const bool sceneOnly = !passOn && L && wwCellSsgiWantsScene( scene ) && aoHave;
	if ( !passOn && !sceneOnly )
		return;
	g.waterOnly = wwSsrWaterOnly( vin );	// SSR outdoors (or indoors) with the row on runs the full pass, else water only
	g.waterPart = waterSsr && passOn;
	g.haveWater = false;
	QElapsedTimer timer;
	timer.start();
	auto fn = r->fn;
	if ( g.unit < 0 ) {
		GLint units = 0;
		fn->glGetIntegerv( GL_MAX_TEXTURE_IMAGE_UNITS, &units );
		g.unit = units > kSsrUnit ? kSsrUnit : 0;
	}
	if ( g.unit <= 0 )
		return;
	GLint prevFbo = 0, prevRead = 0, vp[4] = { 0, 0, 1, 1 }, prevActive = 0;
	GLboolean depthMask = GL_TRUE, colorMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasCull = fn->glIsEnabled( GL_CULL_FACE );
	const bool wasBlend = fn->glIsEnabled( GL_BLEND ), wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	const bool wasStencil = fn->glIsEnabled( GL_STENCIL_TEST );
	const int W = ao.w, H = ao.h;
	const int hw = ( W + 1 ) / 2, hh = ( H + 1 ) / 2;
	auto restore = [&]() {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
		fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
		fn->glDepthMask( depthMask );
		if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
		if ( wasCull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
		if ( wasBlend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
		if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST ); else fn->glDisable( GL_SCISSOR_TEST );
		if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST ); else fn->glDisable( GL_STENCIL_TEST );
	};

	/* lane PERF3 (cellssr.h): the flag from the obscurance pass's stencil and the color from the previous frame, when
	 * this frame can use them; else the scene pass as before */
	int prevWhy = 0;
	/* lane PERFFIX1 (bungo 11-01, "Last frame"): the bounce's donor is the previous frame too (its colour at each pixel's
	 * place in it, stage 5; no emissive share then) and the water's rays march it with or without the Water reflections
	 * row: no second scene pass while a previous frame is usable. WW_CELL_REFL_PREV_RED=1: the scene pass for both. */
	const bool reflPrevRed = wwCellReflPrevRed();
	const bool bounce = wwCellSsgiWantsScene( scene );
	if ( ssrPrevOn() && ( s.on || g.waterPart || ( sceneOnly && !reflPrevRed ) ) ) {	// lane FIX1101A: the water-only pass reuses the previous frame too
		// lane WATERREFL1: with the Water reflections row the water's rays march the previous frame too (no second scene)
		prevWhy = reflPrevRed && ( sceneOnly || bounce ) ? 2
			: reflPrevRed && waterSsr && !wwLookOn( WwLook::WaterRefl ) && !wwCellSsrWaterAll() ? 3 : !g.prevValid ? 4
			: g.prevDoc != scene->nifModel ? 5 : ( g.prev.w != W || g.prev.h != H ) ? 6 : 1;
		if ( prevWhy != g.lastPrev ) {
			static const char * const words[7] = { "", "on", "scene pass (the bounce reads it)", "scene pass (water rays)",
				"scene pass (no previous frame)", "scene pass (another document)", "scene pass (size changed)" };
			std::fprintf( stderr, "cell ssr prev: %s\n", words[prevWhy] );
			g.lastPrev = prevWhy;
		}
	}
	const bool usePrev = prevWhy == 1;
	const bool prevBounce = usePrev && bounce;	// lane PERFFIX1: stage 5 makes the bounce's donor
	/* lane VKLIGHT2 (row L4): stage 5 and stages 1-4 on the present device, the pass's targets shared; GL keeps stage 0,
	 * the scene pass and the water's rays. Red WW_VKVIEW_SSR_RED=1 (or the view on GL): GL's quads. */
	static std::string vkOff;	// a shared target could not be made: GL for good, said once
	const bool vkWant = WwVkPresent::shareWanted( "WW_VKVIEW_SSR_RED" );
	bool vkUse = vkWant && vkOff.empty() && s.dump.isEmpty() && ( !sceneOnly || prevBounce );
	std::string vkWhy;
	if ( !vkWant )
		ssrVkSay( false, "red WW_VKVIEW_SSR_RED=1 or the view not on Vulkan" );
	else if ( !vkOff.empty() )
		ssrVkSay( false, vkOff );
	else if ( !s.dump.isEmpty() )
		ssrVkSay( false, "WW_CELL_SSR_DUMP reads GL's own stages" );
	// the targets; the scene pass borrows the obscurance pass's depth buffer (that pass is done with it)
	if ( !ssrPlace( fn, g.scene, W, H, true, vkUse, vkWhy ) )
		vkUse = false;
	if ( !sceneOnly ) {
		for ( SsrTarget * t : { &g.ray, &g.raw, &g.across, &g.fin } )
			if ( !ssrPlace( fn, *t, hw, hh, t != &g.ray, vkUse, vkWhy ) )
				vkUse = false;
	}
	if ( vkWant && !vkWhy.empty() ) {
		vkOff = "a shared target failed: " + vkWhy;
		ssrVkSay( false, vkOff );
	}
	g.prevValid = false;	// used once: the end of this frame keeps the next
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	// lane SSGI2: the emitted share beside it (FO4CS's emission source), only while the bounce's emissive cast wants it
	const bool wantEmit = wwCellSsgiWantsEmission( scene ) && !usePrev;	// lane PERFFIX1: no emissive share from the previous frame
	g.emitReady = false;
	if ( wantEmit && ( !g.emission.tex || g.emission.w != W || g.emission.h != H ) ) {
		if ( !g.emission.tex )
			fn->glGenTextures( 1, &g.emission.tex );
		fn->glBindTexture( GL_TEXTURE_2D, g.emission.tex );
		for ( int i = 0; i <= 4; i++ )
			fn->glTexImage2D( GL_TEXTURE_2D, i, GL_RGBA16F, std::max( W >> i, 1 ), std::max( H >> i, 1 ), 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 4 );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		g.emission.w = W;
		g.emission.h = H;
	}
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.scene.fbo );
	if ( ao.depthTex )	// lane VKAO3: the AO pass's shared depth texture (the view on Vulkan)
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, ao.depthRb, 0 );
	else
		fn->glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ao.depthRb );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, wantEmit ? g.emission.tex : 0, 0 );
	const GLenum sceneBufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
	fn->glDrawBuffers( wantEmit ? 2 : 1, sceneBufs );
	const bool complete = fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
	// lane WATERREFL1: the twin (cell_ssrwater.prog) marches the water's rays further, edge fade only, unclamped
	// lane FIX1101A: the water twin also whenever the water's own SSR part reflects every body (any water preset)
	const char * ssrProg = wwLookOn( WwLook::WaterRefl ) || wwCellSsrWaterAll() ? "cell_ssrwater.prog" : "cell_ssr.prog";
	NifSkopeOpenGLContext::Program * prog = complete ? r->useProgram( ssrProg ) : nullptr;
	if ( prog )
		r->stopProgram();
	if ( !prog ) {
		restore();
		return;
	}

	/* lane PERF2: the pass is CPU-bound per draw. memo: the scene-global setters once per program; opaque: the sorted
	 * draws that wrote nothing here last frame are skipped (PERF2FIX1), the water pass draws the water alone.
	 * =0 or *_RED=1: the old path */
	WW_SWITCH_STATIC( bool, memo, wwSwitchEcho( "ssr memo", qgetenv( "WW_CELL_SSR_MEMO" ) != "0" && !qEnvironmentVariableIntValue( "WW_CELL_SSR_MEMO_RED" ) ) );
	WW_SWITCH_STATIC( bool, opaqueOnly, qgetenv( "WW_CELL_SSR_OPAQUE" ) != "0" && !qEnvironmentVariableIntValue( "WW_CELL_SSR_OPAQUE_RED" ) );
	NodeList sceneSecond;
	const GLfloat none4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	if ( usePrev ) {
		// 1'. the flag alone: alpha 1 where the obscurance pass's stencil bit 0x01 says flagged
		fn->glViewport( 0, 0, W, H );
		fn->glDisable( GL_SCISSOR_TEST );
		fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		fn->glClearBufferfv( GL_COLOR, 0, none4 );
		fn->glDisable( GL_DEPTH_TEST );
		fn->glDisable( GL_CULL_FACE );
		fn->glDisable( GL_BLEND );
		fn->glDepthMask( GL_FALSE );
		fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		fn->glEnable( GL_STENCIL_TEST );
		fn->glStencilMask( 0 );
		fn->glStencilFunc( GL_EQUAL, 1, 0x01 );
		prog = r->useProgram( ssrProg );
		prog->uni1i( "ssrStage", 0 );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		r->stopProgram();
		fn->glDisable( GL_STENCIL_TEST );
		fn->glStencilMask( 0xFF );
		fn->glStencilFunc( GL_ALWAYS, 0, 0xFF );
		fn->glDepthMask( GL_TRUE );
	} else {
	PassTime::Swap donorT( PassTime::Reflections, PassTime::SsrDonor );	// lane TIMING1: the scene pass (SSGI's donor) alone
	// 1. the opaque cell-lit fragments once more: the lit color the game marches (probe 60)
	fn->glViewport( 0, 0, W, H );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glDepthMask( GL_TRUE );
	fn->glClearBufferfv( GL_COLOR, 0, none4 );
	if ( wantEmit )
		fn->glClearBufferfv( GL_COLOR, 1, none4 );
	/* lane PERF4: THE DEPTH KEPT. The obscurance pass just wrote this buffer from the same opaque draws (same programs,
	 * same masks, same cut), so it already holds the depth this pass would build. Testing against it (GL_LEQUAL, no
	 * write) shades only the fragment that ends visible, early-Z on, instead of every layer; the last fragment to pass
	 * is the same one, so the colour is the same. WW_CELL_SSR_ZREUSE=0: clear and build it as before.
	 * WW_CELL_SSR_ZREUSE_RED=1 (gates only): GL_LESS against the kept depth, every surface fails, the picture changes. */
	WW_SWITCH_STATIC( bool, zreuseOn, wwEnv( "WW_CELL_SSR_ZREUSE" ) != "0" );
	WW_SWITCH_STATIC( bool, zreuseRed, wwEnv( "WW_CELL_SSR_ZREUSE_RED" ) == "1" );
	s.zreuse = zreuseOn ? ( zreuseRed ? 2 : 1 ) : 0;
	{
		static int said = -1;
		if ( s.zreuse != said ) {
			said = s.zreuse;
			std::fprintf( stderr, "cell ssr: scene pass depth %s\n", s.zreuse == 0 ? "own (WW_CELL_SSR_ZREUSE=0)"
				: s.zreuse == 1 ? "kept from the obscurance pass (shades the visible layer only)" : "kept, RED less" );
		}
	}
	fn->glClear( s.zreuse ? GLbitfield( GL_STENCIL_BUFFER_BIT ) : GLbitfield( GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT ) );
	fn->glDisable( GL_BLEND );
	fn->glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );	// wwCellSsrDraw opens it for the opaque cell-lit draws
	s.pass = true;
	if ( memo )
		wwSetupMemoArm( true, "cellProbe" );	// wwCellSsrDraw sets it (60) after every setup
	scene->collectShapes( sceneSecond );
	if ( memo )
		wwSetupMemoArm( false );
	if ( opaqueOnly )
		wwOpaqueCutArm( true, "ssr" );
	const bool sortedMemo = memo && wwCellSortedMemo();	// lane PERFHUNT2: as the main sorted pass
	if ( sortedMemo )
		wwSetupMemoArm( true, "cellProbe" );
	Scene::drawDeferredShapes( sceneSecond );
	scene->drawShapeEffects();
	if ( sortedMemo )
		wwSetupMemoArm( false );
	if ( opaqueOnly )
		wwOpaqueCutArm( false, "ssr" );
	s.pass = false;
	if ( s.zreuse == 2 )
		fn->glDepthFunc( GL_LEQUAL );
	s.zreuse = 0;
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glDepthMask( GL_TRUE );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDisable( GL_POLYGON_OFFSET_FILL );
	g.sceneReady = true;
	}
	g.doc = scene->nifModel;
	if ( wantEmit ) {
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.scene.fbo );
		fn->glDrawBuffers( 1, sceneBufs );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0 );
		fn->glBindTexture( GL_TEXTURE_2D, g.emission.tex );
		fn->glGenerateMipmap( GL_TEXTURE_2D );	// box means: rgb the area's emission, a its coverage (FO4CS's pyramid)
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		g.emitReady = true;
	}
	if ( sceneOnly && !prevBounce ) {
		restore();
		return;
	}

	// 1b. the water's rays, depth-tested against the opaque depth just drawn
	if ( waterSsr ) {
		PassTime::Swap waterT( PassTime::Reflections, PassTime::SsrWater );	// lane TIMING1: the water's rays alone
		if ( !ssrPlace( fn, g.wray, W, H, false, vkUse, vkWhy ) ) {
			vkUse = false;
			vkOff = "a shared target failed: " + vkWhy;
			ssrVkSay( false, vkOff );
		}
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.wray.fbo );
		if ( ao.depthTex )	// lane VKAO3: the AO pass's shared depth texture (the view on Vulkan)
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, ao.depthRb, 0 );
		else
			fn->glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ao.depthRb );
		if ( fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE ) {
			fn->glViewport( 0, 0, W, H );
			fn->glClearBufferfv( GL_COLOR, 0, none4 );
			fn->glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );	// wwCellSsrDraw opens it for the water
			s.pass = true;
			s.waterRay = true;
			s.gbuf = ao.gbuf;
			/* lane VKWATER4: the water's draws on the present device into the shared target (while the SSR stages run there),
			 * against a twin of the opaque depth copied once here (the pass writes no depth). Red WW_VKVIEW_WATER_RAY_RED=1 */
			s.vkRayFbo = s.vkRayColor = s.vkRayDepth = 0;
			s.vkRayNo = "the water ray pass's target is GL's own (the SSR stages on GL)";
			if ( g.wray.vk && wwEnvInt( "WW_VKVIEW_WATER_RAY_RED" ) == 1 ) {
				s.vkRayNo = "red WW_VKVIEW_WATER_RAY_RED=1 (the water ray pass on GL)";
			} else if ( g.wray.vk ) {
				unsigned depthTwin = 0;
				std::string why;
				if ( WwVkPresent::waterRayDepth( reinterpret_cast<std::uintptr_t>( &s.vkRayDepth ), ao.depthRb, ao.depthFmt, W, H,
						depthTwin, why, ao.depthTex ) ) {
					s.vkRayFbo = g.wray.fbo;
					s.vkRayColor = g.wray.tex;
					s.vkRayDepth = depthTwin;
					s.vkRayW = W;
					s.vkRayH = H;
					s.vkRayNo.clear();
				} else {
					s.vkRayNo = "the water ray pass's depth twin: " + why;
				}
				fn->glBindFramebuffer( GL_FRAMEBUFFER, g.wray.fbo );
			}
			const bool rayMemo = memo && wwCellSortedMemo();	// lane PERFHUNT2: the rays' draws as the main sorted pass
			if ( rayMemo )
				wwSetupMemoArm( true );
			if ( usePrev ) {	// lane WATERREFL1: the previous frame stood in for step 1, so nothing was collected
				/* lane PERFHUNT2: that walk drew the whole opaque scene here with both masks shut (no water is opaque;
				 * wwCellSsrDraw) only to fill the sorted list, and the obscurance walk of this paint already collected the
				 * same list (same scene, camera and add rules). Take that list; no walk. The far splat queues from its
				 * walk (a flag the draws read): then walk. WW_CELL_SSR_AOLIST_RED=1: the walk always; =2 (check gate only,
				 * with WW_CELL_REFLDRAWS_CHECK=1): an empty list, the water rays must differ. */
				WW_SWITCH_STATIC( int, aoListRed, wwEnvInt( "WW_CELL_SSR_AOLIST_RED" ) );
				bool took = false;
				if ( aoListRed == 2 ) {
					NodeList dropped;
					took = wwCellAoSortedTake( scene, dropped );
				} else if ( aoListRed != 1 && CellFarInst::splatPx() <= 0.0f ) {
					took = wwCellAoSortedTake( scene, sceneSecond );
				}
				if ( !took )
					scene->collectShapes( sceneSecond );
				static int said = -1;
				const int how = took ? ( aoListRed == 2 ? 3 : 0 ) : aoListRed == 1 ? 2 : 1;
				if ( how != said ) {
					said = how;
					std::fprintf( stderr, "cell ssr water rays list: %s\n", how == 0 ? "the obscurance walk's, no opaque walk"
						: how == 2 ? "walked (WW_CELL_SSR_AOLIST_RED=1)" : how == 3 ? "dropped (WW_CELL_SSR_AOLIST_RED=2, check gate only)"
						: "walked (no obscurance list this paint, or far splat on)" );
				}
			}
			// a particle inherits the masks of the draw before it (it may follow the water): then the whole old pass
			bool waterAlone = opaqueOnly;
			for ( Node * node : sceneSecond.list() )
				waterAlone = waterAlone && dynamic_cast<Shape *>( node ) != nullptr;
			if ( waterAlone ) {	// the sorted list's water, in its order (the opaque and the rest write nothing here)
				sceneSecond.alphaSort();
				for ( Node * node : sceneSecond.list() ) {
					Shape * sh = dynamic_cast<Shape *>( node );
					if ( sh && !sh->wwDecalDrawsFirst() && sh->wwWaterDraws() )
						node->drawShapes();
				}
			} else {
				/* lane REFLDRAWS1: with a particle in the list, the sorted part again in the old order, but no second walk
				 * of the opaque scene: no water is opaque, so each opaque draw there shut both masks and wrote nothing.
				 * WW_CELL_REFLDRAWS_RED=1: the old walk. WW_CELL_REFLDRAWS_CHECK=1 draws both and compares the rays */
				WW_SWITCH_STATIC( int, reflRed, wwEnvInt( "WW_CELL_REFLDRAWS_RED" ) );
				WW_SWITCH_STATIC( bool, reflCheck, wwEnvInt( "WW_CELL_REFLDRAWS_CHECK" ) == 1 );
				auto oldWalk = [&]() {
					NodeList second;
					scene->collectShapes( second );
					Scene::drawDeferredShapes( second );
				};
				{
					static int said = -1;
					if ( reflRed != said ) {
						said = reflRed;
						std::fprintf( stderr, "cell ssr water rays: %s\n", reflRed == 1 ? "opaque scene walked again (RED=1)"
							: reflRed == 2 ? "sorted list skipped (RED=2, check gate only)" : "sorted list reused, no opaque walk" );
					}
				}
				if ( reflRed == 1 ) {
					oldWalk();
				} else {
					fn->glDepthMask( GL_FALSE );	// as the old walk's opaque draws left it
					/* lane PERFFIX1: drawDeferredShapes' order is decals, water, the other sorted draws, the soft-effect
					 * layer, the particles; only the water opens the colour mask here, and a sorted draw that reaches its
					 * setup with another program shuts both (wwCellSsrDraw, s.waterRayShut). So: the water in its order, then
					 * the other sorted draws only until one has shut the masks; every draw after it (the rest, the
					 * particles: they inherit the masks) writes nothing here. None shut them (all returned before their
					 * setup), or the soft-effect layer on: the sorted list as before. Offline model with its reds:
					 * tests/ssrwaterpart. Red WW_CELL_SSR_WATERPART_RED=1: the sorted list always. */
					WW_SWITCH_STATIC( bool, partRed, wwEnvInt( "WW_CELL_SSR_WATERPART_RED" ) == 1 );
					int how = partRed ? 2 : 0;	// 0 the list, 1 the lean walk, 2 the list (red)
					if ( reflRed != 2 && !partRed ) {
						sceneSecond.alphaSort();
						if ( wwCellFxResSplit( sceneSecond.list() ).isEmpty() ) {
							auto isDecal = []( Node * node ) {
								Shape * sh = dynamic_cast<Shape *>( node );
								return sh && sh->wwDecalDrawsFirst();
							};
							auto isWater = [&isDecal]( Node * node ) {
								Shape * sh = dynamic_cast<Shape *>( node );
								return sh && !isDecal( node ) && sh->wwWaterDraws();
							};
							++Scene::fxDepthPassNow;	// as drawDeferredShapes
							bool waterDrew = false;
							for ( Node * node : sceneSecond.list() ) {
								if ( isWater( node ) ) {
									node->drawShapes();
									waterDrew = true;
								}
							}
							if ( waterDrew && !( wwCellFxRed() & 16 ) )
								++Scene::fxDepthPassNow;
							s.waterRayShut = false;
							for ( Node * node : sceneSecond.list() ) {
								if ( s.waterRayShut )
									break;
								if ( !dynamic_cast<Particles *>( node ) && !isDecal( node ) && !isWater( node ) )
									node->drawShapes();
							}
							how = s.waterRayShut ? 1 : 0;
							if ( !s.waterRayShut ) {	// nothing shut the masks: the particles write, as in the list
								for ( Node * node : sceneSecond.list() )
									if ( dynamic_cast<Particles *>( node ) )
										node->drawShapes();
							}
						} else {
							Scene::drawDeferredShapes( sceneSecond );
						}
					} else if ( reflRed != 2 ) {
						Scene::drawDeferredShapes( sceneSecond );
					}
					{
						static int said = -1;
						if ( how != said ) {
							said = how;
							std::fprintf( stderr, "cell ssr water rays with particles: %s\n", how == 2 ? "the sorted list (RED=1)"
								: how == 1 ? "the water, then the sorted draws until one shut the masks" : "the sorted list" );
						}
					}
					if ( reflCheck )
						ssrWaterRayCheck( fn, g.wray.fbo, W, H, oldWalk );
				}
			}
			if ( rayMemo )
				wwSetupMemoArm( false );
			s.pass = false;
			s.waterRay = false;
			s.vkRayFbo = s.vkRayColor = s.vkRayDepth = 0;
			g.haveWater = true;
			fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
			fn->glDepthMask( GL_TRUE );
			fn->glDisable( GL_STENCIL_TEST );
			fn->glDisable( GL_POLYGON_OFFSET_FILL );
		}
	}

	const Transform & vt = scene->view;
	const auto & pm = r->globalUniforms->projectionMatrix;
	const float p00 = pm[0][0], p11 = pm[1][1];
	const float farZ = std::min( kSsrFarMax, L->clipDist > 0.0f ? L->clipDist : kSsrFarMax );
	// world = R^T x view: column j of the uniform is the view axis j in the world
	float rot[9];
	for ( int j = 0; j < 3; j++ )
		for ( int k = 0; k < 3; k++ )
			rot[j * 3 + k] = vt.rotation( j, k );
	float prevM[9] = {}, prevT[3] = {};
	if ( usePrev )
		ssrPrevMT( g, vt, prevM, prevT );

	// 2v. lane VKLIGHT2: the same stages on the present device (ssr_vk.hlsl), into the same targets
	if ( vkUse ) {
		static char keys[4];	// the twins' keys: addresses no other owner uses
		WwVkPresent::SsrRun v;
		v.W = W; v.H = H; v.hw = hw; v.hh = hh;
		v.gbuf = ao.gbuf;
		for ( int m = 1; m < 5; m++ ) {
			v.mip[m] = ao.mip[m];
			v.mipW[m] = ao.mipW[m];
			v.mipH[m] = ao.mipH[m];
		}
		v.gbufKey = reinterpret_cast<std::uintptr_t>( &keys[0] );
		v.atlasKey = reinterpret_cast<std::uintptr_t>( &keys[1] );
		v.prevKey = reinterpret_cast<std::uintptr_t>( &keys[2] );
		v.prev = usePrev ? g.prev.tex : 0;
		v.prevFmt = usePrev ? g.prev.fmt : 0;
		v.scene = g.scene.tex; v.sceneKey = reinterpret_cast<std::uintptr_t>( &g.scene );
		v.wray = g.wray.tex; v.wrayKey = reinterpret_cast<std::uintptr_t>( &g.wray );
		v.ray = g.ray.tex; v.rayKey = reinterpret_cast<std::uintptr_t>( &g.ray );
		v.raw = g.raw.tex; v.rawKey = reinterpret_cast<std::uintptr_t>( &g.raw );
		v.across = g.across.tex; v.acrossKey = reinterpret_cast<std::uintptr_t>( &g.across );
		v.fin = g.fin.tex; v.finKey = reinterpret_cast<std::uintptr_t>( &g.fin );
		v.haveWater = g.haveWater;
		v.waterLook = wwLookOn( WwLook::WaterRefl ) || wwCellSsrWaterAll();
		v.prevOn = usePrev;
		v.stage5 = prevBounce;
		v.march = !sceneOnly;
		const float c0[4] = { float( W ), float( H ), float( hw ), float( hh ) };
		const float c1[4] = { p00, p11, kSsrNear, farZ };
		for ( int k = 0; k < 4; k++ ) {
			v.c[0][k] = c0[k];
			v.c[1][k] = c1[k];
			v.c[2][k] = kSsrK[k];
		}
		for ( int j = 0; j < 3; j++ )
			for ( int k = 0; k < 3; k++ )
				v.c[3 + j][k] = rot[j * 3 + k];
		v.i[0] = s.red | ( s.waterRed ? 8 : 0 );
		v.i[1] = g.haveWater ? 1 : 0;
		v.i[2] = g.waterOnly ? 0 : 1;
		std::copy( prevM, prevM + 9, v.prevM );
		std::copy( prevT, prevT + 3, v.prevT );
		v.prevProj[0] = g.prevP00;
		v.prevProj[1] = g.prevP11;
		std::string why;
		if ( WwVkPresent::ssrRun( v, why ) ) {
			ssrVkSay( true, std::string() );
			if ( prevBounce )
				g.sceneReady = true;
			if ( !sceneOnly ) {
				g.ready = true;
				g.doc = scene->nifModel;
			}
			restore();
			return;
		}
		WwVkPresent::ssrOnGl( why.c_str() );
		ssrVkSay( false, "this frame: " + why );
	}

	// 2. the full-screen passes (cell_ssr.frag)
	prog = r->useProgram( ssrProg );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_BLEND );
	fn->glDepthMask( GL_FALSE );
	fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	const GLuint bound[9] = { ao.gbuf, ao.mip[1], ao.mip[2], ao.mip[3], ao.mip[4], g.scene.tex, 0,
		g.haveWater ? g.wray.tex : 0, usePrev ? g.prev.tex : 0 };
	const int nBound = usePrev ? 9 : 8;	// lane PERF3: unit 8 only for the previous frame
	for ( int u = 0; u < nBound; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, bound[u] );
	}
	prog->uni1i( "gbuf", 0 );
	prog->uni1i( "zMip1", 1 );
	prog->uni1i( "zMip2", 2 );
	prog->uni1i( "zMip3", 3 );
	prog->uni1i( "zMip4", 4 );
	prog->uni1i( "scene", 5 );
	prog->uni1i( "src", 6 );
	prog->uni1i( "waterRay", 7 );
	prog->uni1b( "haveWaterRay", g.haveWater );
	prog->uni1b( "opaqueRays", !g.waterOnly );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	fn->glUniform2i( prog->uniLocation( "halfSize" ), hw, hh );
	fn->glUniform2i( prog->uniLocation( "mipSize[%d]", 0 ), W, H );
	for ( int m = 1; m < 5; m++ )
		fn->glUniform2i( prog->uniLocation( "mipSize[%d]", m ), ao.mipW[m], ao.mipH[m] );
	fn->glUniformMatrix3fv( prog->uniLocation( "viewToWorld" ), 1, GL_FALSE, rot );
	prog->uni2f( "proj", p00, p11 );
	prog->uni4f( "ssrK", FloatVector4( kSsrK[0], kSsrK[1], kSsrK[2], kSsrK[3] ) );
	prog->uni2f( "ssrClip", kSsrNear, farZ );
	prog->uni1i( "ssrRed", s.red | ( s.waterRed ? 8 : 0 ) );	// lane FIX1101A: 8 = the water rays' old end (no step fade)
	prog->uni1b( "ssrPrev", usePrev );
	if ( usePrev ) {
		fn->glUniformMatrix3fv( prog->uniLocation( "ssrPrevRot" ), 1, GL_TRUE, prevM );	// M is row-major
		prog->uni3f( "ssrPrevT", prevT[0], prevT[1], prevT[2] );
		prog->uni2f( "ssrPrevProj", g.prevP00, g.prevP11 );
		prog->uni1i( "prevScene", 8 );
	}
	if ( prevBounce ) {	// lane PERFFIX1: the bounce's donor, the previous frame's colour where each pixel was (full size)
		fn->glActiveTexture( GL_TEXTURE5 );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );	// the target stage 5 writes
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.scene.fbo );
		fn->glViewport( 0, 0, W, H );
		fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE );	// alpha keeps stage 0's flag
		prog->uni1i( "ssrStage", 5 );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		fn->glBindTexture( GL_TEXTURE_2D, g.scene.tex );
		g.sceneReady = true;
		static bool said = false;
		if ( !said ) {
			said = true;
			std::fprintf( stderr, "cell ssr prev: the bounce's donor reprojected from the previous frame (no scene pass, no emissive share)\n" );
		}
	}
	if ( sceneOnly ) {	// lane PERFFIX1: the bounce alone (the reflections are off): nothing marched
		r->stopProgram();
		for ( int u = 0; u < nBound; u++ ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
		}
		fn->glActiveTexture( GLenum( prevActive ) );
		restore();
		return;
	}
	auto pass = [&]( int stage, const SsrTarget & out, const SsrTarget * in ) {
		fn->glActiveTexture( GL_TEXTURE6 );
		fn->glBindTexture( GL_TEXTURE_2D, in ? in->tex : 0 );
		prog->uni1i( "ssrStage", stage );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, out.fbo );
		fn->glViewport( 0, 0, out.w, out.h );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	};
	pass( 1, g.ray, nullptr );
	pass( 2, g.raw, &g.ray );
	pass( 3, g.across, &g.raw );
	pass( 4, g.fin, &g.across );
	r->stopProgram();
	for ( int u = 0; u < nBound; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
	}
	fn->glActiveTexture( GLenum( prevActive ) );

	g.ready = true;
	g.doc = scene->nifModel;

	// WW_CELL_SSR_DUMP=<file>: int32 W H hw hh; the obscurance pass's normal + depth and the scene pass (W x H
	// RGBA float, bottom row first); the ray, the march and the blurred result (hw x hh RGBA float, top row
	// first); <file>.txt the numbers
	if ( !s.dump.isEmpty() ) {
		std::vector<float> full( size_t( W ) * size_t( H ) * 4 ), half( size_t( hw ) * size_t( hh ) * 4 );
		QFile f( s.dump );
		const bool open = f.open( QIODevice::WriteOnly );
		const qint32 hd[4] = { W, H, hw, hh };
		if ( open )
			f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		GLuint gbFbo = 0;
		fn->glGenFramebuffers( 1, &gbFbo );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, gbFbo );
		fn->glFramebufferTexture2D( GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ao.gbuf, 0 );
		fn->glReadPixels( 0, 0, W, H, GL_RGBA, GL_FLOAT, full.data() );
		if ( open )
			f.write( reinterpret_cast<const char *>( full.data() ), qint64( full.size() * sizeof( float ) ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.scene.fbo );
		fn->glReadPixels( 0, 0, W, H, GL_RGBA, GL_FLOAT, full.data() );
		if ( open )
			f.write( reinterpret_cast<const char *>( full.data() ), qint64( full.size() * sizeof( float ) ) );
		double sum = 0.0;
		for ( const SsrTarget * t : { &g.ray, &g.raw, &g.fin } ) {
			fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, t->fbo );
			fn->glReadPixels( 0, 0, hw, hh, GL_RGBA, GL_FLOAT, half.data() );
			if ( open )
				f.write( reinterpret_cast<const char *>( half.data() ), qint64( half.size() * sizeof( float ) ) );
			if ( t == &g.fin )
				for ( size_t i = 3; i < half.size(); i += 4 )
					sum += double( half[i] );
		}
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, 0 );
		fn->glDeleteFramebuffers( 1, &gbFbo );
		QFile t( s.dump + QStringLiteral( ".txt" ) );
		if ( t.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
			QString o = QStringLiteral( "ssr: on %1x%2 half %3x%4 near %5 far %6 k %7 %8 %9 %10 p00 %11 p11 %12 unit %13 red %14"
				" water %15 waterOnly %16 prev %17" )
				.arg( W ).arg( H ).arg( hw ).arg( hh ).arg( double( kSsrNear ), 0, 'f', 2 ).arg( double( farZ ), 0, 'f', 2 )
				.arg( double( kSsrK[0] ) ).arg( double( kSsrK[1] ) ).arg( double( kSsrK[2] ) ).arg( double( kSsrK[3] ) )
				.arg( double( p00 ), 0, 'f', 6 ).arg( double( p11 ), 0, 'f', 6 ).arg( g.unit ).arg( s.red )
				.arg( g.haveWater ? 1 : 0 ).arg( g.waterOnly ? 1 : 0 ).arg( usePrev ? 1 : 0 );
			o += QStringLiteral( " rot" );
			for ( float v : rot )
				o += QStringLiteral( " %1" ).arg( double( v ), 0, 'f', 7 );
			o += QStringLiteral( " confidence %1 ms %2\n" ).arg( sum / double( std::max( hw * hh, 1 ) ), 0, 'f', 6 )
				.arg( timer.elapsed() );
			t.write( o.toUtf8() );
		}
	}

	restore();
}

void wwCellSsrDraw( Scene * scene, bool cellProgram )
{
	if ( WwVkPresent::viewIsNative() )
		return;
	PassTime::DrawCpuScope cpuT( PassTime::CpuSsrDraw );	// lane PERF2
	if ( !scene || !scene->renderer )
		return;
	SsrState & s = ssr();
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	cellProgram = cellProgram && ssrIsCellProgram( prog );
	if ( s.pass && s.waterRay ) {
		// the water ray pass: the water alone writes, behind the opaque depth, writing no depth
		const bool water = prog && wwIsCellWaterProgramName( prog->name );
		glColorMask( water, water, water, water );
		glDepthMask( GL_FALSE );
		s.waterRayShut = !water;	// lane PERFFIX1: the lean water ray walk stops after such a draw
		if ( water ) {
			glDisable( GL_BLEND );
			wwDrawGlCacheBlend( false );	// lane PERF3; CELLUNI4: known off, no ask
			glEnable( GL_DEPTH_TEST );
			glDepthFunc( GL_LEQUAL );
		}
		return;
	}
	if ( s.pass ) {
		// the game's opaque (deferred) pass: no blended draw, no effect, nothing that is not cell-lit
		const bool opaque = cellProgram && !wwDrawBlend();
		glColorMask( opaque, opaque, opaque, opaque );
		if ( !opaque || s.zreuse )
			glDepthMask( GL_FALSE );	// lane PERF4: with the kept depth no draw writes it (it is already final)
		if ( opaque && s.zreuse == 2 )
			glDepthFunc( GL_LESS );
		wwOpaqueCutSaw( opaque );	// lane PERF2FIX1 (the cut's check)
		if ( cellProgram ) {
			prog->uni1i( "cellProbe", 60 );
			prog->uni1b( "cellAoOn", false );
			prog->uni1b( "cellSsrOn", false );
			prog->uni1b( "cellSsrMat", s.flagged );
			if ( !wwCellReflPrevRed() ) {	// lane PERFFIX1: the donor (a frame with no usable previous one) reads no GI
				prog->uni1b( "cellGiOn", false );
				prog->uni1b( "cellDdgiOn", false );
			}
		}
		return;
	}
	if ( !cellProgram || prog->uniLocation( "cellSsrOn" ) < 0 )
		return;
	SsrGpu & g = ssrGpus()[r];
	const bool on = g.ready && g.doc == scene->nifModel && g.unit > 0 && !( s.red & 1 ) && s.flagged && !g.waterOnly
		&& !wwDrawBlend() && wwCellLightsWanted( scene ) && ( s.probe == 0 || s.probe == 61 );
	prog->uni1b( "cellSsrOn", on );
	prog->uni1b( "cellSsrMat", s.flagged );
	if ( g.unit <= 0 )
		return;
	// bound whether or not this draw reads it (a sampler left on unit 0 would sit beside BaseMap)
	WwCellUni::Units<std::remove_pointer_t<decltype( r->fn )>> u( r->fn, wwCellUniDsa() );	// lane CELLUNI2: no query
	if ( !u.dsa )
		u.seed( wwDrawActiveTexture() );	// lane PERF3
	u.bind( g.unit, GL_TEXTURE_2D, on ? g.fin.tex : 0 );
	u.done();
	prog->uni1i( "cellSsr", g.unit );
	if ( on ) {
		int vp[4];
		wwDrawViewport( vp );
		prog->uni4f_l( prog->uniLocation( "cellSsrRect" ), FloatVector4( float( vp[0] ), float( vp[1] ),
			1.0f / float( std::max( vp[2], 1 ) ), 1.0f / float( std::max( vp[3], 1 ) ) ) );
	}
}

bool wwCellSsrWaterFlat()
{
	return !ssr().waterRed;
}

bool wwCellSsrWaterAll()
{
	const SsrState & s = ssr();
	return s.water && !s.waterRed;
}

bool wwCellSsrWaterRayPass( unsigned int * gbufTex )
{
	const SsrState & s = ssr();
	if ( gbufTex )
		*gbufTex = s.waterRay ? s.gbuf : 0;
	return s.pass && s.waterRay;
}

const char * wwCellSsrVkRayTarget( unsigned int fbo, unsigned int & color, unsigned int & depth, int & w, int & h )
{
	const SsrState & s = ssr();
	color = depth = 0;
	w = h = 0;
	if ( !s.pass || !s.waterRay )
		return "not in the water ray pass";
	if ( !s.vkRayFbo )
		return s.vkRayNo.c_str();
	if ( fbo != s.vkRayFbo )
		return "the bound framebuffer is not the water ray pass's target";
	color = s.vkRayColor;
	depth = s.vkRayDepth;
	w = s.vkRayW;
	h = s.vkRayH;
	return nullptr;
}

bool wwCellSsrInPass()
{
	return ssr().pass;
}

bool wwCellSsrSceneTexture( Scene * scene, unsigned int & tex )
{
	tex = 0;
	if ( !scene || !scene->renderer )
		return false;
	const auto it = ssrGpus().constFind( scene->renderer );
	if ( it == ssrGpus().constEnd() || !it->sceneReady || it->doc != scene->nifModel )
		return false;
	tex = it->scene.tex;
	return tex != 0;
}

bool wwCellSsrEmissionTexture( Scene * scene, unsigned int & tex )
{
	tex = 0;
	if ( !scene || !scene->renderer )
		return false;
	const auto it = ssrGpus().constFind( scene->renderer );
	if ( it == ssrGpus().constEnd() || !it->sceneReady || !it->emitReady || it->doc != scene->nifModel )
		return false;
	tex = it->emission.tex;
	return tex != 0;
}

bool wwCellSsrWaterTextures( Scene * scene, unsigned int & raw, unsigned int & fin )
{
	raw = fin = 0;
	if ( !scene || !scene->renderer )
		return false;
	const auto it = ssrGpus().constFind( scene->renderer );
	if ( it == ssrGpus().constEnd() || !it->ready || !it->haveWater || it->doc != scene->nifModel )
		return false;
	raw = it->raw.tex;
	fin = it->fin.tex;
	return raw && fin;
}

bool wwCellSsrNativeKeys( Scene * scene, WwCellSsrNativeKeys & out )
{
	out = WwCellSsrNativeKeys();
	if ( !WwVkPresent::viewIsNative() || !scene || g_ssrNatDoc != scene->nifModel )
		return false;
	out = g_ssrNatKeys;
	return out.finKey != 0 || out.sceneKey != 0;
}
