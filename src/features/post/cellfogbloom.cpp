#include "features/post/cellfogbloom.h"
#include "wwswitch.h"	// lane LIVESET1: the pin and reds follow a live set
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED

#include "gl/celluniform.h"	// lane CELLUNI4: the tone map's known state
#include "gl/glscene.h"
#include "gl/lookdevstage.h"
#include "gl/renderer.h"
#include "harnesswindow.h"
#include "features/exposure/cellhdr.h"	// lane VKFAR2 (row P4b): wwCellHdrVkToneColor
#include "features/vkframe/vkpresent.h"	// lane VKFAR2 (row P4b): the fog bloom's own pass on the Vulkan view
#include "features/vkframe/vkairinject.h"	// Wave 150D.3B: FxNativePack
#include "features/air/cellvolair.h"	// Wave 150D.3B: wwVolAirNativeKeys / wwVolAirShareOf
#include "features/weather/esmweather.h"	// Wave 150D.3B: WwFog / wwLookdevFogNow

#include <QDebug>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>

bool wwFogLeakShaderDefine();	// src/features/air/cellvolair.cpp: WW_CELL_FOGLEAK in the cell programs (the Vulkan twin's define)

// lane FOGBLOOM1: the bloom-intensity target (cellfogbloom.h)

namespace {

constexpr int kDepthUnit = 1;	// the resolved depth (its own program); off 0, where the air's sampler3D falls when its units are refused
constexpr const char * kKey = "WW/CellFogBloom";
constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP
// k (at most twice the bloom in opaque fog), b (a translucent takes 1.5x the fog term), the mean extinction from
// mist (V 2 km) to fog (V 1 km), Koschmieder sigma = 3.912 / V, 1 game unit = 1.4287 cm
constexpr float kStrength = 1.0f, kTranslucent = 0.5f;
constexpr float kSigmaMist = 3.912f / 139986.0f, kSigmaFog = 3.912f / 69993.0f;

struct FbGpu
{
	GLuint fbo = 0, depthFbo = 0, depth = 0, target = 0;
	int w = 0, h = 0, samples = 0;
	GLenum dsFormat = 0;
	GLuint q[4] = { 0, 0, 0, 0 };	// two timestamp pairs, read a frame late
	bool pending[2] = { false, false };
	int cur = 0;
	WwCellUni::ErrTrust err;	// lane CELLUNI5: the error reads, until a clean frame on these targets
};

struct FbState
{
	bool on = false, pinned = false, red = false, time = false;
	quint64 liveGen = 0;	// lane LIVESET1
	bool ran = false;
	GLuint target = 0;
	bool vk = false;	// lane VKFAR2: target is the present device's shared R8 (vkTargetKey)
	bool lastVk = false;	// lane VKFAR2: the last run drew on the present device (Done keeps it for the next frame's bloom)
	double ms = -1.0;
	int frames = 0;
	QString last = QStringLiteral( "off" ), said;
};

FbState & fs()
{
	static FbState s;
	static bool init = false;
	// lane LIVESET1: a live set of WW_CELL_FOGBLOOM* reads the switches again (the targets are per renderer)
	if ( !init || wwSwitchMovedFor( s.liveGen, { "WW_CELL_FOGBLOOM" } ) ) {
		init = true;
		const QByteArray pin = qgetenv( "WW_CELL_FOGBLOOM" ).trimmed();
		s.pinned = pin == "0" || pin == "1";
		// a harness reads only the pin (off otherwise), never what the window saved
		s.on = s.pinned ? pin == "1" : !wwHarnessRun() && QSettings().value( QLatin1StringView( kKey ), false ).toBool();
		s.red = qgetenv( "WW_CELL_FOGBLOOM_RED" ).trimmed() == "flat";
		s.time = qgetenv( "WW_CELL_FOGBLOOM_TIME" ).trimmed() == "1";
	}
	return s;
}

QHash<Renderer *, FbGpu> & gpus()
{
	static QHash<Renderer *, FbGpu> g;
	return g;
}

void note( FbState & s, const QString & line )
{
	s.last = line;
	if ( line != s.said ) {
		s.said = line;
		qInfo().noquote() << "cell fog bloom:" << line;
	}
}

void timeRead( NifSkopeOpenGLContext::GLFunctions * fn, FbGpu & g, FbState & s, int slot, bool wait )
{
	if ( !g.pending[slot] )
		return;
	if ( !wait || !wwSyncRed() ) {	// lane PERFFIX6: an unfinished query is read next frame
		GLuint avail = 0;
		fn->glGetQueryObjectuiv( g.q[slot * 2 + 1], GL_QUERY_RESULT_AVAILABLE, &avail );
		if ( !avail )
			return;
	}
	GLuint64 a = 0, b = 0;
	fn->glGetQueryObjectui64v( g.q[slot * 2], GL_QUERY_RESULT, &a );
	fn->glGetQueryObjectui64v( g.q[slot * 2 + 1], GL_QUERY_RESULT, &b );
	s.ms = b > a ? double( b - a ) * 1e-6 : 0.0;
	g.pending[slot] = false;
	if ( ++s.frames % 60 == 1 )
		qInfo().noquote() << QStringLiteral( "cell fog bloom: gpu %1 ms" ).arg( s.ms, 0, 'f', 4 );
}

// lane VKFAR2: the shared R8 target's key (fogBloomRun makes it; the Vulkan tone pass finds it by this key)
std::uintptr_t vkTargetKey()
{
	static char key;
	return reinterpret_cast<std::uintptr_t>( &key );
}

/* lane VKFAR2 (row P4b): the target drawn on the present device (vkfogbloom.inc: GL's clear and two draws, the tone
 * frame's own depth sample 0 and stencil read in the pass, no blit). cell_fogbloom's uniforms are set here as for GL's
 * draws and read back. true: target = the shared R8 the tone map binds; false: GL's pass (the reason on "vk fogbloom:") */
bool onVulkan( Scene * scene, Renderer * r, GLuint color, int W, int H, int S, unsigned dsFormat, const GLint * vp, GLuint & target )
{
	auto fn = r->fn;
	target = 0;
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	auto say = [&]( const QString & line ) {
		if ( line == said )
			return;
		said = line;
		at = std::chrono::steady_clock::now();
		qInfo().noquote() << line;
	};
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_FOGBLOOM_RED" ) ) {
		say( QStringLiteral( "vk fogbloom: on GL (red WW_VKVIEW_FOGBLOOM_RED=1 or the view not on Vulkan)" ) );
		return false;
	}
	static WwVkPresent::FogBloomRun t;
	t = WwVkPresent::FogBloomRun();
	std::string why;
	bool drew = false;
	if ( !wwFogLeakShaderDefine() ) {
		WwVkPresent::fogBloomOnGl( "WW_CELL_FOGLEAK=0: GL's program is not the Vulkan pass's twin" );
	} else if ( dsFormat != GL_DEPTH24_STENCIL8 ) {
		WwVkPresent::fogBloomOnGl( "the frame's depth is not D24S8 (the tone frame's)" );
	} else if ( auto prog = r->useProgram( "cell_fogbloom.prog" ); !prog ) {
		WwVkPresent::fogBloomOnGl( "no cell_fogbloom.prog" );
	} else {
		wwLookdevFogUniforms( scene );	// the fog and the air, as GL's draws take them
		const auto & pm = r->globalUniforms->projectionMatrix;
		prog->uni2f( "fbProj", pm[0][0], pm[1][1] );
		prog->uni2f( "fbProjZ", pm[2][2], pm[3][2] );
		prog->uni4f( "fbParams", FloatVector4( kStrength, kTranslucent, kSigmaMist, kSigmaFog ) );
		prog->uni1i( "fbTranslucent", 0 );	// the pass writes 0 / 1 into its two sets itself
		t.w = W;
		t.h = H;
		t.samples = S;
		std::memcpy( t.vp, vp, sizeof( t.vp ) );
		t.color = color;
		t.key = vkTargetKey();
		// fogbloom_view_ps's t26..t29 (lookdev_fog's air); the air's integrated volume is read where it is shared
		static const char * const kName[4] = { "volTex", "volTile", "volAirTerr", "volAirRainMap" };
		static const int kType[4] = { 1, 0, 2, 0 };
		static char twin[4];
		bool ok = true;
		for ( int k = 0; k < 4 && ok; k++ ) {
			ok = WwVkPresent::fxTexOf( fn, prog->id, kName[k], kType[k], t.tex[k], why );
			t.tex[k].twin = reinterpret_cast<std::uintptr_t>( &twin[k] );
		}
		if ( !ok ) {
			WwVkPresent::fogBloomOnGl( why.c_str() );
		} else {
			WwVkPresent::fxPack( fn, prog->id, WwVkPresent::kT_fogbloom, int( std::size( WwVkPresent::kT_fogbloom ) ), t.loose );
			unsigned got = 0;
			drew = WwVkPresent::fogBloomRun( t, got, why );
			target = GLuint( got );
		}
		r->stopProgram();
	}
	const WwVkPresent::FxStat st = WwVkPresent::takeFogBloomStat();
	static WwVkPresent::FxStat sum;
	sum.runs += st.runs;
	sum.gl += st.gl;
	sum.fails += st.fails;
	sum.cpuMs += st.cpuMs;
	sum.maxMs = std::max( sum.maxMs, st.maxMs );
	sum.copies += st.copies;
	sum.pipelines = st.pipelines;
	sum.buildMs = st.buildMs;
	if ( !st.glWhy.empty() )
		sum.glWhy = st.glWhy;
	if ( !st.failWhy.empty() )
		sum.failWhy = st.failWhy;
	if ( std::chrono::duration<double>( std::chrono::steady_clock::now() - at ).count() >= 5.0 || !said.startsWith( QStringLiteral( "vk fogbloom: on V" ) ) ) {
		QString line = sum.runs > 0
			? QStringLiteral( "vk fogbloom: on Vulkan %1 frames (%2x%3 x%4, the R8 target cleared + 2 draws, the tone frame's depth and stencil "
				"read in the pass, one crossing; %5 pipelines built in %6 ms; %7 input copies; drawing thread %8 ms, max %9)" ).arg( sum.runs )
				.arg( W ).arg( H ).arg( S ).arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 ).arg( sum.copies )
				.arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
			: QStringLiteral( "vk fogbloom: on Vulkan wanted, 0 frames drawn" );
		if ( sum.gl > 0 )
			line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
		if ( sum.fails > 0 )
			line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
		line += QStringLiteral( "; the tone map reads it where it runs (its Vulkan pass binds the shared target)" );
		said.clear();
		say( line );
		sum = WwVkPresent::FxStat();
	}
	return drew;
}

}

bool wwCellFogBloomOn()
{
	return fs().on;
}

void wwCellFogBloomSetOn( bool on )
{
	FbState & s = fs();
	if ( s.pinned )
		return;
	s.on = on;
	QSettings().setValue( QLatin1StringView( kKey ), on );
}

bool wwCellFogBloomPinned()
{
	return fs().pinned;
}

bool wwCellFogBloomMarks()
{
	const FbState & s = fs();
	return s.on && !s.red;
}

bool wwCellFogBloomRun( Scene * scene, unsigned hdrFbo, unsigned ds, int W, int H, int S, unsigned dsFormat, bool dsTexture )
{
	FbState & s = fs();
	s.ran = false;
	s.target = 0;
	s.lastVk = false;
	if ( !s.on ) {
		note( s, QStringLiteral( "off" ) );
		return false;
	}
	if ( s.red ) {
		note( s, QStringLiteral( "RED flat: the uniform bloom" ) );
		return false;
	}
	if ( WwVkPresent::viewIsNative() ) {
		if ( !scene || W <= 0 || H <= 0 || !wwFogLeakShaderDefine() )
			return false;
		const FloatVector4 * pm = scene->activeProjection();
		if ( !pm )
			return false;
		WwVkPresent::FogBloomRun t;
		t.w = W;
		t.h = H;
		t.samples = std::max( 1, S );
		t.vp[0] = 0;
		t.vp[1] = 0;
		t.vp[2] = W;
		t.vp[3] = H;
		t.key = vkTargetKey();
		const WwVolAirNativeKeys vk = wwVolAirNativeKeys( scene );
		WwVolAirShare airShare;
		const bool airOn = wwVolAirShareOf( scene, airShare );
		WwFog fog;
		const bool fogOn = wwLookdevFogNow( fog );
		t.tex[0].type = 1;
		t.tex[0].shared = vk.integKey;
		t.tex[0].sampler = WwVkPresent::kFxLinearClamp;
		t.tex[1].type = 0;
		t.tex[1].shared = vk.tileKey;
		t.tex[1].sampler = WwVkPresent::kFxNearestClamp;
		t.tex[2].type = 2;
		t.tex[2].shared = vk.terrKey;
		t.tex[2].sampler = WwVkPresent::kFxLinearClamp;
		t.tex[3].type = 0;
		t.tex[3].shared = vk.rainKey;
		t.tex[3].sampler = WwVkPresent::kFxLinearClamp;
		WwVkPresent::FxNativePack pk( WwVkPresent::kT_fogbloom, int( std::size( WwVkPresent::kT_fogbloom ) ), t.loose );
		if ( fogOn ) {
			const Transform & vt = scene->view;
			const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
			float camZw = 0.0f;
			for ( int j = 0; j < 3; j++ )
				camZw -= vt.rotation( j, 2 ) * vt.translation[j] / sc;
			float gzFrame = 0.0f, gxyFrame[2] = { 0.0f, 0.0f }, ghFrame = 0.0f;
			wwLookdevGroundFrame( scene, gzFrame, gxyFrame, ghFrame );
			pk.i1( "fogOn", 1 );
			pk.f4v( "fogK", &fog.K[0][0], 6 );
			pk.f4( "fogView", vt.rotation( 0, 2 ) / sc, vt.rotation( 1, 2 ) / sc, vt.rotation( 2, 2 ) / sc, camZw - gzFrame );
			pk.f1( "fogDistScale", 1.0f / sc );
			pk.f1( "fogUnit", 1.0f );
		}
		if ( airOn ) {
			pk.i1( "volOn", 1 );
			pk.f4( "volRect", 0.0f, 0.0f, 1.0f / float( W ), 1.0f / float( H ) );
			pk.i1( "volFarClamp", airShare.volFarClamp ? 1 : 0 );
			pk.f4( "volSlices", airShare.volSlices[0], airShare.volSlices[1], airShare.volSlices[2], airShare.volSlices[3] );
			pk.i1( "volProbe", airShare.volProbe );
			pk.i1( "volFogBlend", airShare.volFogBlend );
			pk.f4( "volFar", airShare.volFar[0], airShare.volFar[1], airShare.volFar[2], airShare.volFar[3] );
			pk.f4( "volPack", airShare.volPack[0], airShare.volPack[1], airShare.volPack[2], airShare.volPack[3] );
			pk.f4( "volPackDims", airShare.volPackDims[0], airShare.volPackDims[1], airShare.volPackDims[2], airShare.volPackDims[3] );
			pk.f4( "volAirMed", airShare.volAirMed[0], airShare.volAirMed[1], airShare.volAirMed[2], airShare.volAirMed[3] );
			pk.f4( "volAirLayer", airShare.volAirLayer[0], airShare.volAirLayer[1], airShare.volAirLayer[2], airShare.volAirLayer[3] );
			pk.f4( "volAirGround", airShare.volAirGround[0], airShare.volAirGround[1], airShare.volAirGround[2], airShare.volAirGround[3] );
			pk.i1( "volAirFlags", airShare.volAirFlags );
		}
		pk.f2( "fbProj", pm[0][0], pm[1][1] );
		pk.f2( "fbProjZ", pm[2][2], pm[3][2] );
		pk.f4( "fbParams", kStrength, kTranslucent, kSigmaMist, kSigmaFog );
		pk.i1( "fbTranslucent", 0 );
		unsigned got = 0;
		std::string why;
		const bool drew = WwVkPresent::fogBloomRun( t, got, why );
		s.ran = drew;
		s.target = 0;
		s.vk = drew;
		s.lastVk = drew;
		if ( drew )
			note( s, QStringLiteral( "on native Vulkan %1x%2 x%3" ).arg( W ).arg( H ).arg( S ) );
		else
			note( s, QStringLiteral( "refused (native: %1)" ).arg( QString::fromStdString( why ) ) );
		return drew;
	}
	if ( !scene || !scene->renderer || !hdrFbo || !ds || W <= 0 || H <= 0 )
		return false;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	FbGpu & g = gpus()[r];
	const bool remake = !g.fbo || g.w != W || g.h != H || g.samples != S || g.dsFormat != GLenum( dsFormat );
	// lane CELLUNI5: the drain and the error reads until a clean frame on these targets (WW_CELL_UNI_RED=1: every frame)
	// lane CELLUNI6: WW_SETUP_MEMO_CHECK=1 reads on a trusted frame too, and names an error found there
	const bool trustedSkip = !g.err.check( wwCellUniRed(), remake );
	const bool trustErrCheck = WwCellUni::checkTrusted( trustedSkip, wwSetupMemoChecking(), wwCellUni6Red( "glerror" ) );
	const bool check = !trustedSkip || trustErrCheck;
	if ( check )
		WwCellUni::drainErrors( fn );
	if ( s.time ) {
		if ( !g.q[0] )
			fn->glGenQueries( 4, g.q );
		timeRead( fn, g, s, 1 - g.cur, false );
		timeRead( fn, g, s, g.cur, true );
		fn->glQueryCounter( g.q[g.cur * 2], kTimestamp );
	}
	bool made = false;
	if ( remake ) {
		made = true;
		g.err.forget();
		if ( !g.fbo ) {
			fn->glGenFramebuffers( 1, &g.fbo );
			fn->glGenFramebuffers( 1, &g.depthFbo );
		}
		if ( g.depth )
			fn->glDeleteTextures( 1, &g.depth );
		if ( g.target )
			fn->glDeleteTextures( 1, &g.target );
		// the depth resolve: a blit needs the frame's own depth format on both sides
		fn->glGenTextures( 1, &g.depth );
		fn->glBindTexture( GL_TEXTURE_2D, g.depth );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( dsFormat ), W, H, 0, GL_DEPTH_STENCIL,
			dsFormat == GL_DEPTH32F_STENCIL8 ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_UNSIGNED_INT_24_8, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.depthFbo );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, g.depth, 0 );
		// the target: R8 at the frame's sample count, beside the frame's own stencil (the translucents' marks)
		fn->glGenTextures( 1, &g.target );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.target );
		fn->glTexImage2DMultisample( GL_TEXTURE_2D_MULTISAMPLE, S, GL_R8, W, H, GL_TRUE );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
		g.w = W;
		g.h = H;
		g.samples = S;
		g.dsFormat = GLenum( dsFormat );
	}
	GLint prevDraw = 0, prevRead = 0, prevActive = 0;
	GLfloat clear[4];
	GLboolean colorMask[4], depthMask = GL_TRUE;
	GLint stFunc = GL_ALWAYS, stRef = 0, stValMask = 0xFF, stWriteMask = 0xFF, stFail = GL_KEEP, stZFail = GL_KEEP, stZPass = GL_KEEP;
	bool wasDepth = false, wasBlend = false, wasCull = false, wasStencil = false, wasScissor = false;
	GLint vp[4] = {};	// lane VKFAR2: the Vulkan pass's viewport (asked only when not known and the Vulkan route is tried)
	bool vpKnown = false;
	// lane CELLUNI4: the tone map's known state, unless the block above made the targets (it bound its own framebuffer)
	if ( const WwCellUni::KnownGl * kn = made ? nullptr : WwCellUni::known( fn ) ) {
		std::memcpy( vp, kn->vp, sizeof vp );
		vpKnown = true;
		prevDraw = kn->draw;
		prevRead = kn->read;
		prevActive = kn->active;
		std::memcpy( clear, kn->clear, sizeof clear );
		std::memcpy( colorMask, kn->colorMask, sizeof colorMask );
		depthMask = kn->depthMask;
		stFunc = kn->sFunc, stRef = kn->sRef, stValMask = kn->sMask, stWriteMask = kn->sWrite;
		stFail = kn->sFail, stZFail = kn->sZFail, stZPass = kn->sPass;
		wasDepth = kn->depth, wasBlend = kn->blend, wasCull = kn->cull, wasStencil = kn->stencil, wasScissor = kn->scissor;
	} else {
		fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
		fn->glGetFloatv( GL_COLOR_CLEAR_VALUE, clear );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
		fn->glGetIntegerv( GL_STENCIL_FUNC, &stFunc );
		fn->glGetIntegerv( GL_STENCIL_REF, &stRef );
		fn->glGetIntegerv( GL_STENCIL_VALUE_MASK, &stValMask );
		fn->glGetIntegerv( GL_STENCIL_WRITEMASK, &stWriteMask );
		fn->glGetIntegerv( GL_STENCIL_FAIL, &stFail );
		fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_FAIL, &stZFail );
		fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_PASS, &stZPass );
		wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasBlend = fn->glIsEnabled( GL_BLEND );
		wasCull = fn->glIsEnabled( GL_CULL_FACE ), wasStencil = fn->glIsEnabled( GL_STENCIL_TEST );
		wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	}

	bool ok = true;
	QString why;
	/* lane VKFAR2 (row P4b): on the present device's tone frame the pass is drawn there (vkfogbloom.inc) into a shared R8
	 * target the tone quads bind; every refusal draws GL's steps below (the reason on the "vk fogbloom:" line) */
	GLuint vkTarget = 0;
	bool vkDrew = false;
	if ( const GLuint color = wwCellHdrVkToneColor( GLuint( hdrFbo ) ) ) {
		if ( !vpKnown )
			fn->glGetIntegerv( GL_VIEWPORT, vp );
		vkDrew = onVulkan( scene, r, color, W, H, S, dsFormat, vp, vkTarget ) && vkTarget;
	}
	// 1. the depth, samples nearest-resolved
	if ( !vkDrew ) {
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( hdrFbo ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, g.depthFbo );
		fn->glBlitFramebuffer( 0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
		if ( const GLenum e = check ? fn->glGetError() : GLenum( GL_NO_ERROR ); e != GL_NO_ERROR ) {
			if ( trustErrCheck )
				WwCellUni::trustedError( "fog bloom", "the depth resolve", unsigned( e ) );
			ok = false;
			why = QStringLiteral( "the depth resolve failed, GL error %1" ).arg( e );
		}
	}
	// 2. the target on the frame's stencil
	const GLenum one = GL_COLOR_ATTACHMENT0;
	if ( ok && !vkDrew ) {
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fbo );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, g.target, 0 );
		// lane LIVESET2: the frame's depth / stencil is a texture by default (TONEMAP1); a texture name given as a
		// renderbuffer was GL error 1282 and the fog bloom always fell back to the uniform one
		if ( dsTexture )
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D_MULTISAMPLE, GLuint( ds ), 0 );
		else
			fn->glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GLuint( ds ) );
		fn->glDrawBuffers( 1, &one );
		if ( fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
			ok = false;
			why = QStringLiteral( "the target is incomplete" );
		}
	}
	if ( ok && !vkDrew ) {
		fn->glDisable( GL_SCISSOR_TEST );
		fn->glDisable( GL_DEPTH_TEST );
		fn->glDisable( GL_BLEND );
		fn->glDisable( GL_CULL_FACE );
		fn->glDepthMask( GL_FALSE );
		fn->glStencilMask( 0 );
		fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		fn->glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
		fn->glClear( GL_COLOR_BUFFER_BIT );
		auto prog = r->useProgram( "cell_fogbloom.prog" );
		if ( !prog ) {
			ok = false;
			why = QStringLiteral( "no cell_fogbloom.prog" );
		} else {
			wwLookdevFogUniforms( scene );	// the fog and the air (volTex, volRect from the scene's viewport)
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kDepthUnit ) );
			fn->glBindTexture( GL_TEXTURE_2D, g.depth );
			prog->uni1i( "fbDepth", kDepthUnit );
			const auto & pm = r->globalUniforms->projectionMatrix;
			prog->uni2f( "fbProj", pm[0][0], pm[1][1] );
			prog->uni2f( "fbProjZ", pm[2][2], pm[3][2] );
			prog->uni4f( "fbParams", FloatVector4( kStrength, kTranslucent, kSigmaMist, kSigmaFog ) );
			static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
			static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
			const float * attrs = quad;
			fn->glDisable( GL_STENCIL_TEST );
			prog->uni1i( "fbTranslucent", 0 );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			// the samples a blended linear draw (an effect, glass) wrote last: the same air, raised
			fn->glEnable( GL_STENCIL_TEST );
			fn->glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
			fn->glStencilFunc( GL_EQUAL, 0x04, 0x04 );
			prog->uni1i( "fbTranslucent", 1 );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			r->stopProgram();
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kDepthUnit ) );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
		}
		if ( dsTexture )
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D_MULTISAMPLE, 0, 0 );
		else
			fn->glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0 );
		if ( const GLenum e = check ? fn->glGetError() : GLenum( GL_NO_ERROR ); ok && e != GL_NO_ERROR ) {
			if ( trustErrCheck )
				WwCellUni::trustedError( "fog bloom", "the pass", unsigned( e ) );
			ok = false;
			why = QStringLiteral( "the pass failed, GL error %1" ).arg( e );
		}
	}
	// restore
	fn->glActiveTexture( GLenum( prevActive ) );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glClearColor( clear[0], clear[1], clear[2], clear[3] );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	fn->glDepthMask( depthMask );
	fn->glStencilFunc( GLenum( stFunc ), stRef, GLuint( stValMask ) );
	fn->glStencilMask( GLuint( stWriteMask ) );
	fn->glStencilOp( GLenum( stFail ), GLenum( stZFail ), GLenum( stZPass ) );
	if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST ); else fn->glDisable( GL_STENCIL_TEST );
	if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
	if ( wasBlend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
	if ( wasCull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
	if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST );
	if ( s.time ) {
		fn->glQueryCounter( g.q[g.cur * 2 + 1], kTimestamp );
		g.pending[g.cur] = true;
		g.cur = 1 - g.cur;
	}
	g.err.after( check, ok );
	if ( !ok ) {
		note( s, QStringLiteral( "refused (%1): the uniform bloom" ).arg( why ) );
		return false;
	}
	s.ran = true;
	s.target = vkDrew ? vkTarget : g.target;
	s.vk = vkDrew;
	s.lastVk = vkDrew;
	note( s, QStringLiteral( "on %1%2x%3 x%4 k=%5 translucent=%6 sigma=%7..%8" ).arg( vkDrew ? QStringLiteral( "Vulkan " ) : QString() ).arg( W ).arg( H ).arg( S )
		.arg( double( kStrength ) ).arg( double( kTranslucent ) ).arg( double( kSigmaMist ), 0, 'g', 4 ).arg( double( kSigmaFog ), 0, 'g', 4 ) );
	return true;
}

void wwCellFogBloomFinal( Renderer * r, int unit, bool ran, int knownActive )
{
	if ( WwVkPresent::viewIsNative() || !r )
		return;
	FbState & s = fs();
	auto prog = r ? r->getCurrentProgram() : nullptr;
	if ( !prog )
		return;
	const bool on = ran && s.ran && s.target;
	prog->uni1i( "cellFogBloom", unit );	// always its own unit: a sampler2DMS, never left on 0 beside another type
	prog->uni1b( "cellFogBloomOn", on );
	auto fn = r->fn;
	const GLint prevActive = WwCellUni::activeUnit( fn, knownActive );	// lane CELLUNI5: the tone quads' unit, or asked
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, on ? s.target : 0 );
	fn->glActiveTexture( GLenum( prevActive ) );
}

void wwCellFogBloomDone( Renderer * r, int unit, int knownActive )
{
	FbState & s = fs();
	if ( r && !WwVkPresent::viewIsNative() ) {
		auto fn = r->fn;
		const GLint prevActive = WwCellUni::activeUnit( fn, knownActive );	// lane CELLUNI5
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
		fn->glActiveTexture( GLenum( prevActive ) );
	}
	s.ran = false;
	s.target = 0;
	s.vk = false;
}

bool wwCellFogBloomVkLast()
{
	return fs().lastVk;
}

bool wwCellFogBloomVkTarget( std::uintptr_t & key, unsigned & tex )
{
	const FbState & s = fs();
	key = s.ran && s.vk ? vkTargetKey() : 0;
	tex = key ? unsigned( s.target ) : 0u;
	return key != 0 && ( tex != 0 || WwVkPresent::viewIsNative() );
}

QString wwCellFogBloomEcho()
{
	const FbState & s = fs();
	return s.ms >= 0.0 ? QStringLiteral( "%1 gpu=%2ms" ).arg( s.last ).arg( s.ms, 0, 'f', 4 ) : s.last;
}
