#include "features/exposure/cellhdr.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED
#include "wwsyncwait.h"	// lane EMPTY240 R4-2: the waits by name
#include "gl/cellunits.h"

#include "features/sky/atmosphere.h"	// lane SKYA (EXPO1): the sky in the exposure's mean
#include "features/post/cellbloom.h"
#include "features/post/cellfogbloom.h"
#include "features/exposure/cellhdrformat.h"	// lane FRAMEFMT1: the frame's format rule (pure; tests/framefmt)
#include "gl/celllights.h"
#include "gl/lookdevstage.h"	// Wave 150D.3B: wwLookdevImageSpace for native toneRun
#include "gl/scenelighting.h"	// Wave 236C: wwSceneViewTransform & wwSceneExposureScale
#include "features/reflections/cellssr.h"
#include "gl/celluniform.h"	// lane CELLUNI4: the known state the frame end's passes take
#include "gl/glscene.h"
#include "gl/renderer.h"
#include "features/shared/cellpasstime.h"
#include "features/near/cellvrs.h"
#include "features/post/gametaa.h"	// lane TAA3: the Modern resolve before the tone map
#include "features/exposure/physunits.h"	// lane PHYSUNITS1: the physical camera; the frame in RGBA32F
#include "features/lights/lightmeas.h"	// lane LIGHTMEAS1: the light at the camera in real units (measure only)
#include "features/vkframe/vkframe.h"	// lane VKFRAME1 round 3: the frame shared with the Vulkan bloom source
#include "features/vkframe/vkpresent.h"	// lane VKFRAME1 round 10: the view on Vulkan keeps the view's cached format
#include "features/vkframe/vkobjpipe.h"	// lane VKOBJ4 open item 3: the frame as shared targets (objBlFrame)
#include "features/vkframe/vkdepthmax.h"	// lane VKSMALL2: the farthest depth on the Vulkan view (row 40)
#include "features/near/cellbindless.h"	// WwBl::vkShadeOn
#include "features/shared/glstatememo.h"	// lane EMPTY240 R11-2: the clear's state reads kept

#include <QDebug>
#include <QFile>
#include <QHash>
#include <QOpenGLContext>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

// the cell view's linear frame and its one tone map (cellhdr.h)

namespace {

constexpr int kSrcUnit = 8;		// the linear frame (sampler2DMS) in cell_hdr.prog; the cell units are 10..16
constexpr int kFogBloomUnit = 7;	// the bloom-intensity target (sampler2DMS); no TexCache map in this pass (9 holds the stencil)
constexpr int kFoBloomUnit = WwCellUnit::Bloom;	// the FO4CS chain's top (sampler2D), on the vanilla bloom's unit (same type)

constexpr int kStencilUnit = WwPassUnit::HdrStencil;	// the frame's stencil (usampler2DMS) in cell_hdr.prog, always assigned
constexpr int kBackdropUnit = WwPassUnit::HdrBackdrop;	// lane GLAREBLOW2: the view under mode 3 (sampler2D) in cell_hdr.prog, always assigned

// lane TONEMAP1: the depth / stencil is a texture and the tone map tests the stencil in its shader, so only the depth
// goes back to the view (the MSAA stencil blit was the pass's cost). WW_CELL_HDR_STEX_RED=1: renderbuffer + both blitted.
bool stexOn()
{
	// lane LIVESET1: follows a live set (the frame's targets compare dsTex, so they are made again)
	WW_SWITCH_STATIC( bool, on, qEnvironmentVariableIntValue( "WW_CELL_HDR_STEX_RED" ) == 0 && qEnvironmentVariableIntValue( "WW_TONEMAP1_RED" ) == 0
		&& qEnvironmentVariableIntValue( "WW_CELL_HDR_EARLY_RED" ) == 0 );	// cell_hdr_fd.prog has no stencil test of its own
	return on;
}

/* lane AAFORMAT1 (study): WW_CELL_HDR_FORMAT=rgba32f | rgba16f | r11g11b10f picks the linear frame's format.
 * r11g11b10f has no alpha (the effects over the sky lose their coverage): a cost arm, never a default.
 * The default is RGBA16F (gl/cellhdrformat.h); WW_FRAMEFMT1_RED=1 / WW_CELL_HDR_FORMAT_RED=1 /
 * WW_AAFORMAT1_RED=1: RGBA32F whatever was asked (the frame and every copy that follows it, as before). */
using HdrFormat = WwHdrFormatRule;
static_assert( GL_RGBA16F == 0x881A && GL_RGBA32F == 0x8814 && GL_R11F_G11F_B10F == 0x8C3A, "cellhdrformat.h's GL enums" );
const HdrFormat & hdrFormat()
{
	WW_SWITCH_STATIC( HdrFormat, f, [] {	// lane LIVESET1: a live set makes the frame's colour target again (HdrGpu.colorFormat)
		const QByteArray v = qgetenv( "WW_CELL_HDR_FORMAT" ).trimmed().toLower();
		const bool red = qEnvironmentVariableIntValue( "WW_FRAMEFMT1_RED" ) != 0
			|| qEnvironmentVariableIntValue( "WW_CELL_HDR_FORMAT_RED" ) != 0 || qEnvironmentVariableIntValue( "WW_AAFORMAT1_RED" ) != 0;
		// lane PHYSUNITS1: real units default the frame to RGBA32F (a sun highlight runs past RGBA16F's 65504)
		return wwHdrFormatOf( v.isEmpty() ? ( wwPhysOn() ? "rgba32f" : nullptr ) : v.constData(), red );
	}() );
	return f;
}

// lane PRESETPERF1 (FRAMEFMT1-B): the measure copy + bloom quarter format (gl/cellhdrformat.h wwPostFormatOf); live
unsigned postFormat()
{
	WW_SWITCH_STATIC( unsigned, f, [] {
		const QByteArray v = qgetenv( "WW_CELL_POST_FORMAT" ).trimmed().toLower();
		const bool red = qEnvironmentVariableIntValue( "WW_FRAMEFMT1B_RED" ) != 0;
		return wwPostFormatOf( v.isEmpty() ? nullptr : v.constData(), red ).gl;
	}() );
	return f;
}

// lane AAFORMAT1 (gates only): WW_CELL_AA_MEM=1 logs the card's used video memory (GL_NVX_gpu_memory_info) when it moves
template <typename F> void aaVidmemNote( F * fn )
{
	WW_SWITCH_STATIC( bool, on, qEnvironmentVariableIntValue( "WW_CELL_AA_MEM" ) != 0 );
	static int have = -1, lastMb = -1;
	if ( !on )
		return;
	if ( have < 0 ) {
		const QOpenGLContext * c = QOpenGLContext::currentContext();
		have = c && c->hasExtension( QByteArrayLiteral( "GL_NVX_gpu_memory_info" ) ) ? 1 : 0;
		if ( !have )
			qInfo().noquote() << "cell aa: vidmem unknown (no GL_NVX_gpu_memory_info)";
	}
	if ( !have )
		return;
	GLint totalKb = 0, freeKb = 0;
	fn->glGetIntegerv( 0x9048, &totalKb );	// GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX
	fn->glGetIntegerv( 0x9049, &freeKb );	// GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX
	const int usedMb = int( ( qint64( totalKb ) - freeKb ) / 1024 );
	if ( usedMb != lastMb ) {
		lastMb = usedMb;
		qInfo().noquote() << QStringLiteral( "cell aa: vidmem used %1 MB of %2 MB" ).arg( usedMb ).arg( totalKb / 1024 );
	}
}

// lane SYNC1: each glGet / glGetError waits for the driver's thread; the frame's own configuration is cached, the state
// read once per tone map, errors checked on a new configuration only. WW_CELL_HDR_SYNC_RED=1: every query every frame.
bool syncOn()
{
	WW_SWITCH_STATIC( bool, on, qEnvironmentVariableIntValue( "WW_CELL_HDR_SYNC_RED" ) == 0 && qEnvironmentVariableIntValue( "WW_TONEMAP1_RED" ) == 0 );
	return on;
}

struct HdrGpu
{
	GLuint fbo = 0, color = 0, ds = 0;
	int w = 0, h = 0, samples = 0;
	GLenum dsFormat = 0;
	GLenum colorFormat = 0;	// lane LIVESET1: the colour target's format, so a live WW_CELL_HDR_FORMAT makes it again
	bool dsTex = false;		// lane TONEMAP1: ds is a multisample texture (else a renderbuffer)
	bool stexFailed = false;	// its texture or target was refused once: renderbuffers from then on
	bool complete = false;	// lane SYNC1: the target passed its status check since it was made
	bool trusted = false;	// lane SYNC1: a frame on this target raised no GL error
	bool cfgValid = false;	// lane SYNC1: the view's (framebuffer 0) depth format and samples at this size
	int cfgW = 0, cfgH = 0, cfgSamples = 0;
	GLenum cfgFormat = 0;
	bool vkShared = false;	// lane VKFRAME1 round 3: color and ds are Vulkan's images GL imported (WwVkPost::freeFrame drops them)
	bool vkTried = false;	// a share was refused once at this shape: GL's own from then on
	bool vkTone = false;	// lane VKFRAME1 round 11: color and ds are the present device's (WwVkPresent::toneFrame), the tone on Vulkan
	bool vkToneTried = false;	// that make was refused once at this shape
	bool vkObj = false;	// lane VKOBJ4 open item 3: color and ds are shared targets (objBlFrame), the cell runs draw into them on Vulkan
	bool vkObjTried = false;	// that make was refused once at this shape
};

// lane SYNC1: the state the measure and the tone quads restore, read once (sync) or each where it was (red)
struct GlSnap
{
	GLint active = 0, vp[4] = { 0, 0, 1, 1 };
	GLfloat clear[4] = { 0, 0, 0, 0 };
	GLboolean colorMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE }, depthMask = GL_TRUE;
	bool depth = false, blend = false, cull = false, stencil = false, scissor = false;
	GLint sFunc = GL_ALWAYS, sRef = 0, sMask = 0xFF, sWrite = 0xFF, sFail = GL_KEEP, sZFail = GL_KEEP, sPass = GL_KEEP;
	GLint depthFunc = GL_LESS, blendF[4] = { GL_ONE, GL_ZERO, GL_ONE, GL_ZERO };

	template <typename F> void enables( F * fn )
	{
		depth = fn->glIsEnabled( GL_DEPTH_TEST );
		blend = fn->glIsEnabled( GL_BLEND );
		cull = fn->glIsEnabled( GL_CULL_FACE );
		stencil = fn->glIsEnabled( GL_STENCIL_TEST );
		scissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	}
	template <typename F> void measurePart( F * fn )	// what isMeasureFrame read
	{
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &active );
		fn->glGetIntegerv( GL_VIEWPORT, vp );
		fn->glGetFloatv( GL_COLOR_CLEAR_VALUE, clear );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
		enables( fn );
		fn->glGetIntegerv( GL_STENCIL_FUNC, &sFunc );
		fn->glGetIntegerv( GL_STENCIL_REF, &sRef );
		fn->glGetIntegerv( GL_STENCIL_VALUE_MASK, &sMask );
		fn->glGetIntegerv( GL_STENCIL_WRITEMASK, &sWrite );
		fn->glGetIntegerv( GL_STENCIL_FAIL, &sFail );
		fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_FAIL, &sZFail );
		fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_PASS, &sPass );
	}
	template <typename F> void quadsExtra( F * fn )	// what the tone quads read beyond that
	{
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
		fn->glGetIntegerv( GL_DEPTH_FUNC, &depthFunc );
		fn->glGetIntegerv( GL_BLEND_SRC_RGB, &blendF[0] );
		fn->glGetIntegerv( GL_BLEND_DST_RGB, &blendF[1] );
		fn->glGetIntegerv( GL_BLEND_SRC_ALPHA, &blendF[2] );
		fn->glGetIntegerv( GL_BLEND_DST_ALPHA, &blendF[3] );
	}
	template <typename F> void quadsPart( F * fn )	// what the tone quads read (red: as before)
	{
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &active );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
		enables( fn );
		quadsExtra( fn );
	}
};

struct HdrState
{
	bool active = false;
	Scene * scene = nullptr;
	GLint prevDraw = 0, prevRead = 0;
	int w = 0, h = 0, samples = 0;
	std::uint64_t serial = 0;	// lane CELLUNI6: the HDR frames begun (the depth max's once-a-frame key)
	bool skyIn = false;	// lane PERFFIX3 (item 2): the backdrop drawn into this frame (wwCellHdrNoteSkyIn)
	bool red = wwEnv( "WW_CELL_HDR_RED" ) == "perfrag";
	QString last = QStringLiteral( "off" );
	QString said;
};

HdrState & hst()
{
	static HdrState s;
	static quint64 liveGen = 0;
	if ( wwSwitchMovedFor( liveGen, { "WW_CELL_HDR" } ) )	// lane TESTDRIVER1: a live set re-reads the red
		s.red = wwEnv( "WW_CELL_HDR_RED" ) == "perfrag";
	return s;
}

QHash<Renderer *, HdrGpu> & hdrGpus()
{
	static QHash<Renderer *, HdrGpu> g;
	return g;
}

void note( HdrState & s, const QString & line )
{
	s.last = line;
	if ( s.said != line ) {	// the notes get a line when it changes, not once a frame
		s.said = line;
		qInfo().noquote() << "cell hdr:" << line;
	}
}

/* lane VOLAIR1 (gates only): WW_CELL_DRAW_PROBE=x,y[;x,y...] (picture pixels, row 0 at the top) watches those pixels
 * of whatever float target a draw goes to (the linear frame, the obscurance pass's g-buffer) and, with WW_CELL_HDR_DUMP
 * set, writes <dump>.probe once a frame: every draw that changed one, with the target and the draw's depth test, depth
 * write and blend state. Names the draw behind a pixel. */
struct DrawProbe
{
	std::vector<int> xy;	// picture coordinates, top row 0
	QHash<GLint, std::vector<float>> last;	// per target
	QHash<GLint, std::vector<float>> lastZ;	// per target: window depth (-1 where it cannot be read, multisampled)
	QByteArray log;
	GLuint fbo = 0, tex = 0;
	GLuint zfbo = 0, ztex = 0;	// the multisampled frame's depth, resolved for the read
	GLenum zfmt = 0;
	int w = 0, h = 0, zw = 0, zh = 0;
	int on = -1;
};

DrawProbe & dprobe()
{
	static DrawProbe p;
	if ( p.on < 0 ) {
		p.on = 0;
		const QByteArray spec = wwEnv( "WW_CELL_DRAW_PROBE" );
		if ( !spec.isEmpty() && !wwEnv( "WW_CELL_HDR_DUMP" ).isEmpty() ) {
			for ( const QByteArray & pt : spec.split( ';' ) ) {
				const QList<QByteArray> v = pt.split( ',' );
				if ( v.size() == 2 ) {
					p.xy.push_back( v[0].trimmed().toInt() );
					p.xy.push_back( v[1].trimmed().toInt() );
				}
			}
			p.on = p.xy.empty() ? 0 : 1;
		}
	}
	return p;
}

// the watched pixels of the bound draw target (W x H, bottom row 0 in GL); false when it cannot be read as float
bool probeRead( Renderer * r, GLint src, int W, int H, DrawProbe & p, std::vector<float> & out )
{
	for ( size_t i = 0; i + 1 < p.xy.size(); i += 2 ) {
		if ( p.xy[i] < 0 || p.xy[i] >= W || p.xy[i + 1] < 0 || p.xy[i + 1] >= H )
			return false;	// a smaller target (a shadow map, a probe face): not the picture's
	}
	auto fn = r->fn;
	while ( fn->glGetError() != GL_NO_ERROR ) {
	}
	if ( !p.fbo || p.w != W || p.h != H ) {
		if ( !p.fbo )
			fn->glGenFramebuffers( 1, &p.fbo );
		if ( p.tex )
			fn->glDeleteTextures( 1, &p.tex );
		fn->glGenTextures( 1, &p.tex );
		fn->glBindTexture( GL_TEXTURE_2D, p.tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, W, H, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		p.w = W;
		p.h = H;
	}
	GLint prevRead = 0;
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	const bool scissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, p.fbo );
	fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p.tex, 0 );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( src ) );
	out.assign( p.xy.size() * 2, 0.0f );
	for ( size_t i = 0; i + 1 < p.xy.size(); i += 2 ) {
		const int x = p.xy[i], y = H - 1 - p.xy[i + 1];
		fn->glBlitFramebuffer( x, y, x + 1, y + 1, x, y, x + 1, y + 1, GL_COLOR_BUFFER_BIT, GL_NEAREST );
	}
	bool ok = fn->glGetError() == GL_NO_ERROR;
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, p.fbo );
	fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
	for ( size_t i = 0; ok && i + 1 < p.xy.size(); i += 2 )
		fn->glReadPixels( p.xy[i], H - 1 - p.xy[i + 1], 1, 1, GL_RGBA, GL_FLOAT, &out[i * 2] );
	ok = ok && fn->glGetError() == GL_NO_ERROR;
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( src ) );
	if ( scissor )
		fn->glEnable( GL_SCISSOR_TEST );
	return ok;
}

/* lane PERF1: the exposure and the bloom from the linear frame already drawn, as the game reads its own HDR target
 * (its downsample chain), instead of a second scene submission (glview.cpp's measure pass). WW_IS_MEASURE, read each
 * frame: unset/frame = this frame's light, read back a frame late (no wait, the game's adaptation lags the same way);
 * sync = read back the same frame (waits for the GPU); old = the old submission only; red = the old submission runs
 * as well (its cost back) and the frame's values replace its. WW_CELL_IS_DUMP keeps the old (full-size) measure. */
int isMeasureMode()
{
	const QByteArray v = wwEnv( "WW_IS_MEASURE" ).trimmed();
	if ( !wwEnv( "WW_CELL_IS_DUMP" ).isEmpty() )
		return 2;
	return v == "sync" ? 1 : v == "old" ? 2 : v == "red" ? 3 : 0;
}

struct IsMeasureGpu
{
	GLuint fbo = 0, tex = 0, ds = 0, pbo = 0;
	int w = 0, h = 0;
	// lane PERFFIX1: the vanilla bloom's blur on the GPU: two finals (one shown, one made) and the column pass between
	GLuint bfbo = 0, btex[3] = { 0, 0, 0 };
	int bw = 0, bh = 0;
	int bmade = -1;	// the final the last measure blurred into (shown at the next frame, as the CPU bloom was)
	GLenum dsFormat = 0;
	GLenum fmt = 0, bfmt = 0;	// lane PRESETPERF1: tex / btex colour formats (postFormat; a change remakes them)
	GLsync fence = nullptr;	// frame mode: the readback in flight
	bool trusted = false;	// lane SYNC1: a measure on this target raised no GL error
	int qw = 0, qh = 0;
	const void * doc = nullptr;
	// lane EMPTY240 R11-1: the quarter-size measure's own target (drawn straight at qw x qh, no full-size copy or mips)
	GLuint qfbo = 0, qtex = 0;
	int qtw = 0, qth = 0;
	GLenum qfmt = 0;
	int route = -1;	// the route last measured by (1 quarter, 0 full size); a change reads errors again
	bool vkAsked = false;	// lane VKFRAME1 P4: this frame's measure was asked of Vulkan (isMeasureFinish takes it)
	// lane VKBLOOM1: the measure rides in the tone pass on the present device (vkToneAsk: asked this frame; vkTone: one waits)
	bool vkToneAsk = false, vkTone = false;
};

QHash<Renderer *, IsMeasureGpu> & isGpus()
{
	static QHash<Renderer *, IsMeasureGpu> g;
	return g;
}

QHash<const void *, bool> & isServed()	// the document's last linear frame was measured (glview skips its pass)
{
	static QHash<const void *, bool> s;
	return s;
}

/* lane PERFFIX1: the vanilla bloom's blur on the GPU (cell_bloomblur.frag) instead of the CPU blur of the read-back
 * measure and its upload; the red WW_CELL_BLOOM_GPU_RED=1 is the CPU blur (celllights.cpp wwCellImageSpaceSetBloom,
 * also the twin of the numpy gate notes/perffix1/bloom). Live. */
bool bloomGpuOn()
{
	WW_SWITCH_STATIC( bool, red, wwEnvInt( "WW_CELL_BLOOM_GPU_RED" ) == 1 );
	return !red;
}

// the measure's quarter size (srcTex level srcLod: m.tex level 2, or m.qtex level 0) blurred into m.btex[slot]; false = none
bool bloomBlur( Scene * scene, IsMeasureGpu & m, GLuint srcTex, int srcLod, int qw, int qh, int slot )
{
	float thresh = 0.0f, scale = 0.0f;
	if ( !wwCellImageSpaceBloomParams( scene, thresh, scale ) )
		return false;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	auto prog = r->useProgram( "cell_bloomblur.prog" );
	if ( !prog )
		return false;
	if ( !m.bfbo || m.bw != qw || m.bh != qh || m.bfmt != postFormat() ) {
		if ( !m.bfbo )
			fn->glGenFramebuffers( 1, &m.bfbo );
		for ( GLuint & t : m.btex ) {
			if ( !t )
				fn->glGenTextures( 1, &t );
			fn->glBindTexture( GL_TEXTURE_2D, t );
			fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( postFormat() ), qw, qh, 0, GL_RGBA, GL_FLOAT, nullptr );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );	// as the CPU bloom's upload
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		}
		m.bw = qw;
		m.bh = qh;
		m.bfmt = postFormat();
		m.bmade = -1;
	}
	// the CPU bloom's weights, in the same floats (celllights.cpp wwCellImageSpaceSetBloom)
	constexpr int rr = 7;
	float wt[2 * rr + 1];
	float wsum = 0.0f;
	for ( int x = -rr; x <= rr; x++ )
		wsum += ( wt[x + rr] = std::exp( -2.0f * float( x * x ) / float( rr * rr ) ) );
	for ( float & v : wt )
		v /= wsum;
	for ( int k = 0; k < 2 * rr + 1; k++ )
		prog->uni1f_l( prog->uniLocation( "bloomW[%d]", k ), wt[k] );
	prog->uni2f( "bloomPass", thresh, scale );
	prog->uni1i( "bloomSrc", kSrcUnit );
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	fn->glDisable( GL_STENCIL_TEST );
	fn->glViewport( 0, 0, qw, qh );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, m.bfbo );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
	// 1. the bright pass and the column, from the measure's quarter size
	fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m.btex[2], 0 );
	fn->glBindTexture( GL_TEXTURE_2D, srcTex );
	prog->uni1i( "bloomLod", srcLod );
	prog->uni1i( "bloomVertical", 1 );
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	// 2. the row, into the final
	fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m.btex[slot], 0 );
	fn->glBindTexture( GL_TEXTURE_2D, m.btex[2] );
	prog->uni1i( "bloomLod", 0 );
	prog->uni1i( "bloomVertical", 0 );
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0 );
	m.bmade = slot;
	return true;
}

// the measure's quarter-size mip: rgb = the mean of the light over the linear pixels, a = their share of the texel
void isApply( Scene * scene, const float * px, int qw, int qh )
{
	const double wgt[3] = { 0.2125, 0.7154, 0.0721 };
	double sum = 0.0, cover = 0.0;
	for ( size_t i = 0; i < size_t( qw ) * size_t( qh ); i++ ) {
		const float a = px[i * 4 + 3];
		if ( !( a > 0.0f ) )
			continue;
		cover += a;
		for ( int c = 0; c < 3; c++ )
			if ( std::isfinite( px[i * 4 + c] ) )
				sum += wgt[c] * px[i * 4 + c];
	}
	// Wave 281C: what the take holds (WW_IS_MEASURE_ECHO=1, every 32nd take): counted share, black share, median, p97, max
	{
		WW_SWITCH_STATIC( bool, statEcho, wwEnvInt( "WW_IS_MEASURE_ECHO" ) == 1 );
		static unsigned takes = 0;
		if ( statEcho && ( takes++ % 32u ) == 0u ) {
			std::vector<float> lum;
			lum.reserve( size_t( qw ) * size_t( qh ) );
			int black = 0;
			for ( size_t i = 0; i < size_t( qw ) * size_t( qh ); i++ ) {
				if ( !( px[i * 4 + 3] > 0.0f ) )
					continue;
				const float l = float( wgt[0] * px[i * 4] + wgt[1] * px[i * 4 + 1] + wgt[2] * px[i * 4 + 2] );
				if ( !std::isfinite( l ) )
					continue;
				black += l < 1e-4f ? 1 : 0;
				lum.push_back( l );
			}
			std::sort( lum.begin(), lum.end() );
			const auto at = [&lum]( double q ) { return lum.empty() ? 0.0f : lum[size_t( q * double( lum.size() - 1 ) )]; };
			std::fprintf( stderr, "cell is measure (take %u): %dx%d counted %.3f black %.3f p10 %.4g median %.4g p97 %.4g max %.4g\n",
				takes - 1u, qw, qh, double( lum.size() ) / double( std::max( qw * qh, 1 ) ),
				double( black ) / double( std::max<size_t>( lum.size(), 1 ) ), double( at( 0.10 ) ), double( at( 0.5 ) ),
				double( at( 0.97 ) ), double( lum.empty() ? 0.0f : lum.back() ) );
		}
	}
	// lane PHYSUNITS1 (LATE ITEM 11-08): the physical camera meters the log average, so a bulb cannot set the street's EV
	const float meter = wwPhysMeter( px, qw * qh );
	if ( meter >= 0.0f )
		wwPhysNoteFrameMeter();	// RESUME 11-09 b: the one camera writer (wwCellImageSpaceMeasureByPass stands down)
	wwLightMeasFrame( scene, px, qw, qh );	// lane LIGHTMEAS1: `light meas:` lines (WW_LIGHT_MEAS=0 off)
	// SKY2B (EXPO2): the sky pixels in view, each along its own ray
	wwCellImageSpaceSetAdapted( scene, wwAtmoAdaptedInView( scene, meter >= 0.0f ? meter : cover > 0.0 ? float( sum / cover ) : 0.0f, px, qw, qh ),
		int( std::lround( cover ) ) );
	WW_SWITCH_STATIC( bool, echo, wwEnvInt( "WW_IS_MEASURE_ECHO" ) == 1 );
	if ( !bloomGpuOn() || echo )	// lane PERFFIX1: with the GPU blur the CPU one runs only for the echo's lit/peak
		wwCellImageSpaceSetBloom( scene, px, qw, qh, 1 );
	static QString said;
	if ( echo ) {
		const QString e = wwCellImageSpaceEcho( scene );
		if ( e != said ) {
			said = e;
			qInfo().noquote() << "cell is measure (frame):" << e;
		}
	}
}

// the state the measure found (sn: the tone map's one read, or the measure's own), set back
void isRestore( Renderer * r, const GlSnap & sn, GLint prevDraw, GLint prevRead )
{
	auto fn = r->fn;
	fn->glActiveTexture( GLenum( sn.active ) );
	fn->glViewport( sn.vp[0], sn.vp[1], sn.vp[2], sn.vp[3] );
	fn->glClearColor( sn.clear[0], sn.clear[1], sn.clear[2], sn.clear[3] );
	fn->glColorMask( sn.colorMask[0], sn.colorMask[1], sn.colorMask[2], sn.colorMask[3] );
	fn->glStencilFunc( GLenum( sn.sFunc ), sn.sRef, GLuint( sn.sMask ) );
	fn->glStencilMask( GLuint( sn.sWrite ) );
	fn->glStencilOp( GLenum( sn.sFail ), GLenum( sn.sZFail ), GLenum( sn.sPass ) );
	if ( sn.stencil ) fn->glEnable( GL_STENCIL_TEST ); else fn->glDisable( GL_STENCIL_TEST );
	if ( sn.depth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
	if ( sn.blend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
	if ( sn.cull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
	if ( sn.scissor ) fn->glEnable( GL_SCISSOR_TEST );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
}

// mayVk: lane VKFRAME1 P4, the call before the bloom may hand the draw to Vulkan (false: isMeasureFinish's GL fallback)
void isMeasureFrame( Scene * scene, HdrGpu & g, int W, int H, int S, GLint prevDraw, GLint prevRead, const GlSnap * shared,
	bool mayVk )
{
	const int mode = isMeasureMode();
	static int saidMode = -1;
	if ( saidMode != mode ) {
		saidMode = mode;
		static const char * names[4] = { "from the linear frame, read a frame late", "from the linear frame, read the same frame",
			"by its own scene submission (old)", "by its own submission (red: its cost) and then from the linear frame" };
		qInfo().noquote() << "cell imagespace: exposure and bloom measured" << names[mode];
	}
	if ( mode == 2 )
		return;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	const void * doc = scene->nifModel;
	IsMeasureGpu & m = isGpus()[r];
	const int qw = std::max( 1, W >> 2 ), qh = std::max( 1, H >> 2 );
	/* lane VKBLOOM1: the measure the last frame's tone pass ran on the present device, applied as GL's read buffer is (a
	 * frame late); its blur is drawn now from the same quarter values (GL draws it at the measure and shows it a frame
	 * later: the same picture). -1: that pass is not done yet, as GL's fence poll below: nothing applied, nothing asked */
	if ( mayVk && m.vkTone ) {
		const float * tpx = nullptr;
		int tqw = 0, tqh = 0;
		unsigned ttex = 0;
		const int took = WwVkPresent::toneMeasureTake( tpx, tqw, tqh, ttex );
		if ( took < 0 ) {
			isServed().insert( doc, true );
			return;
		}
		m.vkTone = false;
		if ( took > 0 && m.doc == doc ) {
			isApply( scene, tpx, tqw, tqh );
			if ( bloomGpuOn() ) {
				GlSnap own;
				if ( !shared )
					own.measurePart( fn );
				const GlSnap & sn = shared ? *shared : own;
				GLint prevTex = 0;
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
				fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
				if ( bloomBlur( scene, m, GLuint( ttex ), 0, tqw, tqh, m.bmade == 0 ? 1 : 0 ) )
					wwCellImageSpaceSetBloomGpu( scene, m.btex[m.bmade], m.bw, m.bh );
				else
					m.bmade = -1;
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
				fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
				r->stopProgram();
				isRestore( r, sn, prevDraw, prevRead );
			}
		}
	}
	/* lane PERFFIX6 (PHASE 2): the fence polled with a zero timeout; the GPU not past it yet: this frame applies nothing and
	 * measures nothing (its read buffer is still in flight; the last value stays), and the read is tried again next frame.
	 * Red ^WW_SYNC_RED=1: the wait (up to 1 s) */
	if ( m.fence && !wwSyncRed() && fn->glClientWaitSync( m.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 0 ) == GL_TIMEOUT_EXPIRED ) {
		isServed().insert( doc, true );	// glview's own pass stays off: the measure is late, not missing
		return;
	}
	if ( m.fence ) {	// the last frame's readback (a frame old: the GPU is past it in a GPU-bound frame)
		{
			WwSync::Wait wwWait( WwSync::ClientWait );	// lane EMPTY240 R4-2: instant unless the red
			fn->glClientWaitSync( m.fence, GL_SYNC_FLUSH_COMMANDS_BIT, GLuint64( 1000000000 ) );
		}
		fn->glDeleteSync( m.fence );
		m.fence = nullptr;
		if ( m.doc == doc && mode != 1 ) {
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, m.pbo );
			const auto * px = static_cast<const float *>( fn->glMapBufferRange( GL_PIXEL_PACK_BUFFER, 0,
				GLsizeiptr( size_t( m.qw ) * size_t( m.qh ) * 4 * sizeof( float ) ), GL_MAP_READ_BIT ) );
			if ( px )
				isApply( scene, px, m.qw, m.qh );
			fn->glUnmapBuffer( GL_PIXEL_PACK_BUFFER );
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
			// lane PERFFIX1: the bloom blurred from that same measure, shown from now on (as the CPU bloom was)
			if ( px && bloomGpuOn() && m.bmade >= 0 )
				wwCellImageSpaceSetBloomGpu( scene, m.btex[m.bmade], m.bw, m.bh );
		}
	}
	isServed().insert( doc, false );
	/* lane EMPTY240 R11-1: build 86's measure cost 0.33 ms CPU a frame: a full-size stencil blit, a full-size clear and
	 * draw, then a mip build, to read level 2. With the frame's stencil a texture the measure is drawn straight at the
	 * quarter size (cell_is_measure_q.frag reads each texel's 4 x 4 pixels and their stencil): one small draw, no copy, no
	 * mips. Red WW_IS_MEASURE_Q_RED=1: the full-size route. Live */
	WW_SWITCH_STATIC( bool, qRed, wwEnvInt( "WW_IS_MEASURE_Q_RED" ) == 1 );
	/* lane VKFRAME1 P4: the quarter measure on Vulkan (measure_q.hlsl: bit-identical offline, 0.073 ms vs GL's 0.082 at
	 * 1920 x 1045, tests/vkframe/measure.sh), dispatched in the bloom's submit from the shared frame; isMeasureFinish reads
	 * it back after wwCellBloomRun, or draws GL's quarter measure there when Vulkan did not run it. Frame mode, the quarter
	 * route and RGBA32F only. Red WW_IS_MEASURE_VK_RED=1: GL's draw here, as before. Live */
	/* lane VKBLOOM1: the tone map on the present device: the measure goes into its pass (measure_q.hlsl on the shared
	 * frame), read back after it; the tone stays on GL or refuses: GL's quarter draw after the tone (isMeasureAfterTone) */
	const bool vkAskOk = mayVk && mode == 0 && g.dsTex && !qRed && postFormat() == GL_RGBA32F
		&& wwEnvInt( "WW_IS_MEASURE_VK_RED" ) != 1;
	if ( vkAskOk && g.vkTone && WwVkPresent::toneFrameIs( g.color ) && WwVkPresent::toneBloomReady() ) {
		m.vkToneAsk = true;
		return;
	}
	if ( vkAskOk && WwVkPost::requestMeasure( r, g.color, g.ds, qw, qh ) ) {
		m.vkAsked = true;
		return;
	}
	auto prog = g.dsTex && !qRed ? r->useProgram( "cell_is_measure_q.prog" ) : nullptr;
	const bool q = prog != nullptr;
	if ( !q )
		prog = r->useProgram( "cell_is_measure.prog" );
	if ( !prog )
		return;	// glview's pass measures the next frame
	if ( m.route != int( q ) ) {
		m.route = int( q );
		m.trusted = false;
		std::fprintf( stderr, "tone map measure: %s (EMPTY240 R11-1%s)\n", q ? "drawn at the quarter size, the stencil read in "
			"the shader" : "the full-size draw, its stencil copy and mips", q ? "" : qRed ? ", WW_IS_MEASURE_Q_RED=1"
			: ": the stencil is a renderbuffer or the quarter program is missing" );
	}
	GLint prevTex = 0;
	GlSnap own;	// lane SYNC1: the tone map's one read of the state (shared), else this pass's own as before
	if ( !shared )
		own.measurePart( fn );
	const GlSnap & sn = shared ? *shared : own;
	const bool check = !shared || !m.trusted;	// lane SYNC1: errors read on a new target only
	if ( check ) {
		while ( fn->glGetError() != GL_NO_ERROR ) {
		}
	}
	if ( q && ( !m.qfbo || m.qtw != qw || m.qth != qh || m.qfmt != postFormat() ) ) {
		m.trusted = false;
		std::fprintf( stderr, "tone map measure: quarter target made %dx%d (format 0x%x, was %dx%d 0x%x): the first frame, a "
			"resize or a live set\n", qw, qh, unsigned( postFormat() ), m.qtw, m.qth, unsigned( m.qfmt ) );
		if ( !m.qfbo )
			fn->glGenFramebuffers( 1, &m.qfbo );
		if ( m.qtex )
			fn->glDeleteTextures( 1, &m.qtex );
		fn->glGenTextures( 1, &m.qtex );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		fn->glBindTexture( GL_TEXTURE_2D, m.qtex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( postFormat() ), qw, qh, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, m.qfbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m.qtex, 0 );
		m.qtw = qw;
		m.qth = qh;
		m.qfmt = postFormat();
		if ( !m.pbo )
			fn->glGenBuffers( 1, &m.pbo );
	}
	if ( !q && ( !m.fbo || m.w != W || m.h != H || m.dsFormat != g.dsFormat || m.fmt != postFormat() ) ) {
		m.trusted = false;
		// lane EMPTY240 R5-2: build 77's frame 546 ran 265 ms in the tone map with nothing uploaded; a remade target is one cause
		std::fprintf( stderr, "tone map measure: target made %dx%d (format 0x%x, was %dx%d 0x%x): the first frame, a resize "
			"or a live set\n", W, H, unsigned( postFormat() ), m.w, m.h, unsigned( m.fmt ) );
		if ( !m.fbo )
			fn->glGenFramebuffers( 1, &m.fbo );
		if ( m.tex )
			fn->glDeleteTextures( 1, &m.tex );
		fn->glGenTextures( 1, &m.tex );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		fn->glBindTexture( GL_TEXTURE_2D, m.tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( postFormat() ), W, H, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 2 );	// the mips stop at the quarter size
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		if ( !m.ds )
			fn->glGenRenderbuffers( 1, &m.ds );
		fn->glBindRenderbuffer( GL_RENDERBUFFER, m.ds );
		fn->glRenderbufferStorage( GL_RENDERBUFFER, g.dsFormat, W, H );
		fn->glBindRenderbuffer( GL_RENDERBUFFER, 0 );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, m.fbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m.tex, 0 );
		fn->glFramebufferRenderbuffer( GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m.ds );
		m.w = W;
		m.h = H;
		m.dsFormat = g.dsFormat;
		m.fmt = postFormat();
		if ( !m.pbo )
			fn->glGenBuffers( 1, &m.pbo );
	}
	// the frame's stencil (who wrote each pixel last) into the measure's own, then its linear pixels only
	if ( q ) {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, m.qfbo );	// lane EMPTY240 R11-1: the shader reads the frame's stencil
	} else {
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, m.fbo );
		fn->glBlitFramebuffer( 0, 0, W, H, 0, 0, W, H, GL_STENCIL_BUFFER_BIT, GL_NEAREST );
	}
	bool ok = !check || fn->glGetError() == GL_NO_ERROR;
	if ( ok ) {
		fn->glViewport( 0, 0, q ? qw : W, q ? qh : H );
		fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		if ( !q ) {	// the quarter draw writes every texel
			fn->glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
			fn->glClear( GL_COLOR_BUFFER_BIT );
		}
		fn->glDisable( GL_DEPTH_TEST );
		fn->glDisable( GL_BLEND );
		fn->glDisable( GL_CULL_FACE );
		fn->glDisable( GL_SCISSOR_TEST );
		if ( q ) {
			fn->glDisable( GL_STENCIL_TEST );
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kStencilUnit ) );
			fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.ds );
			prog->uni1i( "hdrStencil", kStencilUnit );
		} else {
			fn->glEnable( GL_STENCIL_TEST );
			fn->glStencilMask( 0 );
			fn->glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
			fn->glStencilFunc( GL_EQUAL, 1, 0x03 );	// a cell program or a cell effect wrote it last: linear light
		}
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.color );
		prog->uni1i( "hdrSrc", kSrcUnit );
		prog->uni1i( "hdrSamples", S );
		static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
		static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
		const float * attrs = quad;
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		if ( q ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kStencilUnit ) );
			fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
		}
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		const GLuint src = q ? m.qtex : m.tex;
		const int lod = q ? 0 : 2;
		fn->glBindTexture( GL_TEXTURE_2D, src );
		if ( !q )
			fn->glGenerateMipmap( GL_TEXTURE_2D );	// level 2: the quarter size, a 4 x 4 box mean (the game's downsample)
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		if ( mode == 1 ) {
			std::vector<float> px( size_t( qw ) * size_t( qh ) * 4 );
			{
				WwSync::Wait wwWait( WwSync::GetTexImage );	// lane EMPTY240 R5-2: WW_IS_MEASURE=sync waits for the GPU here
				fn->glGetTexImage( GL_TEXTURE_2D, lod, GL_RGBA, GL_FLOAT, px.data() );
			}
			isApply( scene, px.data(), qw, qh );
			// lane PERFFIX1: the same frame's bloom, blurred on the GPU
			if ( bloomGpuOn() && bloomBlur( scene, m, src, lod, qw, qh, 0 ) )
				wwCellImageSpaceSetBloomGpu( scene, m.btex[0], qw, qh );
		} else {
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, m.pbo );
			fn->glBufferData( GL_PIXEL_PACK_BUFFER, GLsizeiptr( size_t( qw ) * size_t( qh ) * 4 * sizeof( float ) ), nullptr, GL_STREAM_READ );
			fn->glGetTexImage( GL_TEXTURE_2D, lod, GL_RGBA, GL_FLOAT, nullptr );
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
			m.fence = fn->glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
			m.doc = doc;
			m.qw = qw;
			m.qh = qh;
			// lane PERFFIX1: blurred now on the GPU, shown when this measure is applied (the next frame); the other final
			if ( bloomGpuOn() && !bloomBlur( scene, m, src, lod, qw, qh, m.bmade == 0 ? 1 : 0 ) )
				m.bmade = -1;
		}
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		ok = !check || fn->glGetError() == GL_NO_ERROR;
		if ( check && ok )
			m.trusted = true;
	}
	r->stopProgram();
	isServed().insert( doc, ok );
	isRestore( r, sn, prevDraw, prevRead );
}

/* lane VKFRAME1 P4: after wwCellBloomRun. The measure Vulkan ran in the bloom's submit is read back as GL's quarter target
 * was (the same read buffer, fence, apply a frame late and blur); Vulkan did not run it (its queue held, no bloom this
 * frame): GL's quarter draw now, on the same frame. No call asked: nothing (no GL call) */
void isMeasureFinish( Scene * scene, HdrGpu & g, int W, int H, int S, GLint prevDraw, GLint prevRead, const GlSnap * shared )
{
	Renderer * r = scene->renderer;
	IsMeasureGpu & m = isGpus()[r];
	if ( !m.vkAsked )
		return;
	m.vkAsked = false;
	PassTime::subBegin( PassTime::ToneMeasure );
	const GLuint tex = WwVkPost::measureTexture( r );
	static int said = -1, says = 0;
	if ( said != int( tex != 0 ) && says < 40 ) {
		said = int( tex != 0 );
		says++;
		std::fprintf( stderr, "tone map measure: %s (VKFRAME1 P4)\n", tex ? "on Vulkan in the bloom's submit (measure_q.hlsl)"
			: "GL's quarter draw after the bloom (Vulkan did not run it this frame)" );
	}
	if ( !tex ) {
		isMeasureFrame( scene, g, W, H, S, prevDraw, prevRead, shared, false );
	} else {
		auto fn = r->fn;
		const int qw = std::max( 1, W >> 2 ), qh = std::max( 1, H >> 2 );
		GlSnap own;
		if ( !shared )
			own.measurePart( fn );
		const GlSnap & sn = shared ? *shared : own;
		if ( !m.pbo )
			fn->glGenBuffers( 1, &m.pbo );
		GLint prevTex = 0;
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		fn->glBindTexture( GL_TEXTURE_2D, tex );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, m.pbo );
		fn->glBufferData( GL_PIXEL_PACK_BUFFER, GLsizeiptr( size_t( qw ) * size_t( qh ) * 4 * sizeof( float ) ), nullptr, GL_STREAM_READ );
		fn->glGetTexImage( GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
		m.fence = fn->glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
		m.doc = scene->nifModel;
		m.qw = qw;
		m.qh = qh;
		if ( bloomGpuOn() && !bloomBlur( scene, m, tex, 0, qw, qh, m.bmade == 0 ? 1 : 0 ) )
			m.bmade = -1;
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		r->stopProgram();
		isServed().insert( scene->nifModel, true );
		isRestore( r, sn, prevDraw, prevRead );
	}
	PassTime::subEnd( PassTime::ToneMeasure );
}

}	// namespace

bool wwCellImageSpaceMeasureByPass( Scene * scene )
{
	if ( isMeasureMode() >= 2 || !scene )
		return true;
	// the first frame (no value yet), or the last frame took no linear frame or its measure failed: the old pass
	const bool served = isServed().take( scene->nifModel );
	// lane PHYSUNITS1 (RESUME 11-09 b): one camera writer: a fresh frame meter keeps the pass off (it only seeds)
	if ( wwPhysFrameMeterFresh() && wwCellImageSpaceAdapted( scene ) >= 0.0f )
		return false;
	/* lane EMPTY240 R4-2: the old pass draws the scene again and reads it back in the same frame (build 76: the first
	 * paint's 100 ms `measure` zone). The linear frame measures a frame late, so a document waits up to 4 paints for it
	 * before the old pass takes over. Red WW_MEASURE_WAIT_RED=1: the old pass at every miss. */
	static QHash<const void *, int> missed;
	int & miss = missed[scene->nifModel];
	miss = served ? 0 : miss + 1;
	if ( !served && miss <= 4 && wwEnvInt( "WW_MEASURE_WAIT_RED" ) != 1 )
		return false;
	return !served || wwCellImageSpaceAdapted( scene ) < 0.0f;
}

bool wwCellDrawProbeOn()
{
	return dprobe().on == 1;
}

void wwCellDrawProbe( Scene * scene, const QString & what )
{
	DrawProbe & p = dprobe();
	if ( p.on != 1 || !scene || !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	GLint src = 0, vp[4] = { 0, 0, 1, 1 };
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &src );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	if ( src == 0 || GLuint( src ) == p.fbo )
		return;
	std::vector<float> now;
	if ( !probeRead( r, src, vp[0] + vp[2], vp[1] + vp[3], p, now ) )
		return;
	GLboolean dmask = GL_FALSE;
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &dmask );
	GLint dfunc = 0;
	fn->glGetIntegerv( GL_DEPTH_FUNC, &dfunc );
	// the depth too: a draw that writes depth and no colour moves what later fragments are tested against
	std::vector<float> nowZ( p.xy.size() / 2, -1.0f );
	{
		GLint prevRead = 0;
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
		while ( fn->glGetError() != GL_NO_ERROR ) {
		}
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( src ) );
		for ( size_t i = 0; i + 1 < p.xy.size(); i += 2 )
			fn->glReadPixels( p.xy[i], vp[1] + vp[3] - 1 - p.xy[i + 1], 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &nowZ[i / 2] );
		if ( fn->glGetError() != GL_NO_ERROR ) {
			nowZ.assign( nowZ.size(), -1.0f );
			const HdrGpu g = hdrGpus().value( r );
			const int W = vp[0] + vp[2], H = vp[1] + vp[3];
			if ( GLuint( src ) == g.fbo && g.dsFormat ) {	// the frame: resolve its depth into a plain texture first
				if ( !p.zfbo || p.zw != W || p.zh != H || p.zfmt != g.dsFormat ) {
					if ( !p.zfbo )
						fn->glGenFramebuffers( 1, &p.zfbo );
					if ( p.ztex )
						fn->glDeleteTextures( 1, &p.ztex );
					fn->glGenTextures( 1, &p.ztex );
					fn->glBindTexture( GL_TEXTURE_2D, p.ztex );
					fn->glTexImage2D( GL_TEXTURE_2D, 0, g.dsFormat, W, H, 0, GL_DEPTH_STENCIL,
						g.dsFormat == GL_DEPTH32F_STENCIL8 ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_UNSIGNED_INT_24_8, nullptr );
					fn->glBindTexture( GL_TEXTURE_2D, 0 );
					p.zw = W;
					p.zh = H;
					p.zfmt = g.dsFormat;
				}
				const bool scissor = fn->glIsEnabled( GL_SCISSOR_TEST );
				fn->glDisable( GL_SCISSOR_TEST );
				fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, p.zfbo );
				fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, p.ztex, 0 );
				fn->glBlitFramebuffer( 0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
				fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, p.zfbo );
				for ( size_t i = 0; i + 1 < p.xy.size(); i += 2 )
					fn->glReadPixels( p.xy[i], H - 1 - p.xy[i + 1], 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &nowZ[i / 2] );
				if ( fn->glGetError() != GL_NO_ERROR )
					nowZ.assign( nowZ.size(), -2.0f );
				fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( src ) );
				if ( scissor )
					fn->glEnable( GL_SCISSOR_TEST );
			}
		}
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	}
	std::vector<float> & lastZ = p.lastZ[src];
	if ( lastZ.size() != nowZ.size() )
		lastZ.assign( nowZ.size(), -1.0f );
	const bool seen = p.last.contains( src );
	std::vector<float> & last = p.last[src];
	if ( !seen )
		last.assign( now.size(), -1.0f );
	const QString target = GLuint( src ) == hdrGpus().value( r ).fbo ? QStringLiteral( "frame" ) : QStringLiteral( "fbo%1" ).arg( src );
	for ( size_t i = 0; i + 1 < p.xy.size(); i += 2 ) {
		const float * a = &last[i * 2];
		const float * b = &now[i * 2];
		if ( a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3] && lastZ[i / 2] == nowZ[i / 2] )
			continue;
		GLint cullFace = 0, frontFace = 0;
		GLfloat offF = 0.0f, offU = 0.0f;
		fn->glGetIntegerv( GL_CULL_FACE_MODE, &cullFace );
		fn->glGetIntegerv( GL_FRONT_FACE, &frontFace );
		fn->glGetFloatv( GL_POLYGON_OFFSET_FACTOR, &offF );
		fn->glGetFloatv( GL_POLYGON_OFFSET_UNITS, &offU );
		p.log += QStringLiteral( "cull %1/0x%2/0x%3 offset %4 %5 %6 " ).arg( int( fn->glIsEnabled( GL_CULL_FACE ) ) ).arg( cullFace, 0, 16 )
			.arg( frontFace, 0, 16 ).arg( int( fn->glIsEnabled( GL_POLYGON_OFFSET_FILL ) ) ).arg( double( offF ) ).arg( double( offU ) ).toUtf8();
		p.log += QStringLiteral( "z %1 -> %2 " ).arg( double( lastZ[i / 2] ), 0, 'g', 9 ).arg( double( nowZ[i / 2] ), 0, 'g', 9 ).toUtf8();
		p.log += QStringLiteral( "px %1,%2 %3 %4 test=%5 func=0x%6 write=%7 blend=%8 rgba %9 %10 %11 %12 -> %13 %14 %15 %16\n" )
			.arg( p.xy[i] ).arg( p.xy[i + 1] ).arg( target, what )
			.arg( int( fn->glIsEnabled( GL_DEPTH_TEST ) ) ).arg( dfunc, 0, 16 ).arg( int( dmask ) )
			.arg( int( fn->glIsEnabled( GL_BLEND ) ) )
			.arg( double( a[0] ), 0, 'g', 9 ).arg( double( a[1] ), 0, 'g', 9 ).arg( double( a[2] ), 0, 'g', 9 )
			.arg( double( a[3] ), 0, 'g', 9 )
			.arg( double( b[0] ), 0, 'g', 9 ).arg( double( b[1] ), 0, 'g', 9 ).arg( double( b[2] ), 0, 'g', 9 )
			.arg( double( b[3] ), 0, 'g', 9 ).toUtf8();
	}
	last.swap( now );
	lastZ.swap( nowZ );
}

bool wwCellHdrActive()
{
	return hst().active;
}

void wwCellHdrNoteSkyIn()
{
	HdrState & s = hst();
	if ( s.active )
		s.skyIn = true;
}

bool wwCellHdrSkyIn()
{
	const HdrState & s = hst();
	return s.active && s.skyIn;
}

void wwCellHdrFrameSize( int & w, int & h )
{
	const HdrState & s = hst();
	w = s.active ? s.w : 0;
	h = s.active ? s.h : 0;
}

unsigned int wwCellHdrDepthFormat( unsigned int fbo )
{
	if ( fbo )
		for ( const HdrGpu & g : hdrGpus() )
			if ( g.fbo == fbo )
				return g.dsFormat;
	return 0;
}

unsigned int wwCellHdrVkToneColor( unsigned int fbo )
{
	if ( fbo )
		for ( const HdrGpu & g : hdrGpus() )
			if ( g.fbo == fbo )
				return g.vkTone ? g.color : 0;
	return 0;
}

bool wwCellHdrIsFrame( unsigned int fbo )
{
	if ( fbo )
		for ( const HdrGpu & g : hdrGpus() )
			if ( g.fbo == fbo )
				return true;
	return false;
}

bool wwCellHdrDepthSpec( Scene * scene, int & w, int & h, int & samples, unsigned int & format )
{
	w = h = samples = 0;
	format = 0;
	if ( WwVkPresent::viewIsNative() ) {
		const HdrState & s = hst();
		int vw = s.w, vh = s.h;
		if ( vw <= 0 || vh <= 0 )
			WwVkPresent::viewSize( vw, vh );
		if ( vw <= 0 || vh <= 0 )
			return false;
		w = vw;
		h = vh;
		samples = std::max( 1, s.samples > 0 ? s.samples : WwVkPresent::viewSamples() );
		format = GL_DEPTH24_STENCIL8;
		return true;
	}
	if ( !scene || !scene->renderer )
		return false;
	const auto it = hdrGpus().constFind( scene->renderer );
	if ( it == hdrGpus().constEnd() || !it->fbo || !it->complete )
		return false;
	w = it->w;
	h = it->h;
	samples = it->samples;
	format = it->dsFormat;
	return format != 0 && samples > 0;
}

QString wwCellHdrEcho()
{
	return hst().last;
}

unsigned int wwCellHdrColorFormat()
{
	return hdrFormat().gl;
}

namespace {
struct DepthMaxGpu
{
	GLuint fbo = 0, tex = 0;
	int w = 0, h = 0;
	bool ok = false;
};

/* lane GLAREBLOW2: THE FO4CS GLOW OVER THE SKY FOLLOWS THE CURVE. Mode 3 (cell_hdr.frag) lays the bloom over every
 * pixel mode 0 does not take (the sky backdrop, the other programs) in display space, as IS(bloom) - IS(0): the curve's
 * response from black, its steepest part (the 1 / 2.2 toe), whatever the backdrop already shows. A sky pixel at 0.85
 * took + 0.15 from a glow of 0.02 exposed and blew, where the game runs the sky through the curve with its bloom
 * (FO4CS spreads it over its whole HDR target): IS(sky + b), + 0.002 there. So the view is copied (resolved) once mode
 * 0-2 are drawn and the shader scales the glow by the curve's slope at the backdrop (cellGlowShoulder): 1 over black,
 * toward 0 toward white. Red WW_CELL_BLOOM_SKY_RED=add: no copy, the glow as before. */
struct BackdropGpu
{
	GLuint fbo = 0, tex = 0;
	int w = 0, h = 0;
	bool ok = false, tested = false;
};
}

// lane GLAREBLOW2: the view's colour as mode 3 finds it, resolved into a texture left bound on kBackdropUnit (prevTex:
// the unit's 2D texture before, for the caller to put back); the framebuffers and the active unit (kSrcUnit, the
// quads') as they were. 0: refused (the glow as before).
static GLuint backdropCopy( Renderer * r, GLint viewDraw, GLint viewRead, int w, int h, GLint & prevTex )
{
	auto fn = r->fn;
	static QHash<Renderer *, BackdropGpu> gpus;
	BackdropGpu & d = gpus[r];
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kBackdropUnit ) );
	fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
	if ( !d.fbo || d.w != w || d.h != h ) {
		if ( !d.fbo )
			fn->glGenFramebuffers( 1, &d.fbo );
		if ( d.tex )
			fn->glDeleteTextures( 1, &d.tex );
		fn->glGenTextures( 1, &d.tex );
		fn->glBindTexture( GL_TEXTURE_2D, d.tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, d.fbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, d.tex, 0 );
		d.ok = fn->glCheckFramebufferStatus( GL_DRAW_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( viewDraw ) );
		d.w = w;
		d.h = h;
		if ( !d.ok )
			qInfo().noquote() << "cell hdr: the Fusion Shaders glow's backdrop copy is incomplete; the glow over the sky as before";
	}
	if ( d.ok ) {
		if ( !d.tested ) {	// the first copy on this renderer: a refused blit (a view format it cannot take) turns it off
			while ( fn->glGetError() != GL_NO_ERROR ) {
			}
		}
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( viewDraw ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, d.fbo );
		fn->glBlitFramebuffer( 0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( viewRead ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( viewDraw ) );
		if ( !d.tested ) {
			d.tested = true;
			const GLenum err = fn->glGetError();
			if ( err != GL_NO_ERROR ) {
				d.ok = false;
				qInfo().noquote() << QStringLiteral( "cell hdr: the Fusion Shaders glow's backdrop copy refused (GL error %1); the glow over the sky as before" ).arg( err );
			}
		}
	}
	fn->glBindTexture( GL_TEXTURE_2D, d.ok ? d.tex : 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
	return d.ok ? d.tex : 0;
}

/* lane VKSMALL2 (census row 40): the farthest depth drawn on the present device (vkdepthmax.inc; WW_VKVIEW=1, red
 * WW_VKVIEW_DEPTHMAX_RED=1: GL's quad). The shared tone frame's own depth is read in place. true: tex = the route's
 * shared R32F twin (GL's readers take that name); false: GL's quad (the reason on "vk depthmax:") */
static bool depthMaxVk( Renderer * r, const HdrGpu & g, const HdrState & s, unsigned int & tex )
{
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	auto say = [&]( const QString & line ) {
		if ( line == said )
			return;
		said = line;
		at = std::chrono::steady_clock::now();
		qInfo().noquote() << line;
	};
	tex = 0;
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_DEPTHMAX_RED" ) ) {
		say( QStringLiteral( "vk depthmax: on GL (red WW_VKVIEW_DEPTHMAX_RED=1 or the view not on Vulkan)" ) );
		return false;
	}
	bool drew = false;
	if ( !g.vkTone || !WwVkPresent::toneFrameIs( g.color ) ) {
		WwVkPresent::depthMaxOnGl( "the frame is not the shared tone frame" );
	} else {
		WwVkPresent::DepthMaxRun t;
		t.w = s.w;
		t.h = s.h;
		t.ds = g.ds;
		t.samples = std::max( s.samples, 1 );
		std::string why;
		drew = WwVkPresent::depthMaxRun( t, tex, why );
		static unsigned int filtered = 0;	// the twin's GL sampling as GL's own target: NEAREST, CLAMP (once per new twin)
		if ( drew && tex != filtered ) {
			filtered = tex;
			auto fn = r->fn;
			GLint prev = 0;
			fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prev );
			fn->glBindTexture( GL_TEXTURE_2D, tex );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
			fn->glBindTexture( GL_TEXTURE_2D, GLuint( prev ) );
		}
	}
	const WwVkPresent::FxStat st = WwVkPresent::takeDepthMaxStat();
	static WwVkPresent::FxStat sum;
	sum.runs += st.runs;
	sum.gl += st.gl;
	sum.fails += st.fails;
	sum.cpuMs += st.cpuMs;
	sum.maxMs = std::max( sum.maxMs, st.maxMs );
	sum.pipelines = st.pipelines;
	sum.buildMs = st.buildMs;
	if ( !st.glWhy.empty() )
		sum.glWhy = st.glWhy;
	if ( !st.failWhy.empty() )
		sum.failWhy = st.failWhy;
	if ( std::chrono::duration<double>( std::chrono::steady_clock::now() - at ).count() >= 5.0 || !said.startsWith( QStringLiteral( "vk depthmax: on V" ) ) ) {
		QString line = sum.runs > 0
			? QStringLiteral( "vk depthmax: on Vulkan %1 runs (%2x%3 R32F twin, the tone frame's depth read in place, one draw, one crossing; "
				"%4 pipelines built in %5 ms; drawing thread %6 ms, max %7)" ).arg( sum.runs ).arg( s.w ).arg( s.h )
				.arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 ).arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
			: QStringLiteral( "vk depthmax: on Vulkan wanted, 0 runs drawn" );
		if ( sum.gl > 0 )
			line += QStringLiteral( ", on GL %1 runs (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
		if ( sum.fails > 0 )
			line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
		said.clear();
		say( line );
		sum = WwVkPresent::FxStat();
	}
	return drew;
}

static unsigned int depthMaxMake( Scene * scene )
{
	HdrState & s = hst();
	if ( !s.active || s.scene != scene || !scene || !scene->renderer )
		return 0;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	HdrGpu & g = hdrGpus()[r];
	if ( !g.dsTex || !g.ds )
		return 0;
	if ( unsigned int vkTex = 0; depthMaxVk( r, g, s, vkTex ) )
		return vkTex;
	static QHash<Renderer *, DepthMaxGpu> gpus;
	DepthMaxGpu & d = gpus[r];
	GLint prevDraw = 0, prevActive = 0, vp[4] = { 0, 0, 1, 1 };
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	if ( !d.fbo || d.w != s.w || d.h != s.h ) {
		if ( !d.fbo )
			fn->glGenFramebuffers( 1, &d.fbo );
		if ( d.tex )
			fn->glDeleteTextures( 1, &d.tex );
		fn->glGenTextures( 1, &d.tex );
		fn->glBindTexture( GL_TEXTURE_2D, d.tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_R32F, s.w, s.h, 0, GL_RED, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, d.fbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, d.tex, 0 );
		d.ok = fn->glCheckFramebufferStatus( GL_DRAW_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
		d.w = s.w;
		d.h = s.h;
		if ( !d.ok )
			qInfo().noquote() << "far cards: the depth reject's target is incomplete; cards march every fragment";
	}
	if ( !d.ok )
		return 0;
	auto prog = r->useProgram( "cell_depthmax.prog" );
	if ( !prog )
		return 0;
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	GLboolean colorMask[4], depthMask = GL_TRUE;
	fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasStencil = fn->glIsEnabled( GL_STENCIL_TEST ),
		wasBlend = fn->glIsEnabled( GL_BLEND ), wasCull = fn->glIsEnabled( GL_CULL_FACE ),
		wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, d.fbo );
	fn->glViewport( 0, 0, s.w, s.h );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	// the frame's depth / stencil texture reads stencil for the tone map (TONEMAP1): depth for this one draw
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CardDepth ) );
	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.ds );
	fn->glTexParameteri( GL_TEXTURE_2D_MULTISAMPLE, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT );
	prog->uni1i( "depthMs", WwCellUnit::CardDepth );
	prog->uni1i( "depthSamples", std::max( s.samples, 1 ) );
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	fn->glTexParameteri( GL_TEXTURE_2D_MULTISAMPLE, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX );
	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
	r->stopProgram();
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	fn->glDepthMask( depthMask );
	if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST );
	if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST );
	if ( wasBlend ) fn->glEnable( GL_BLEND );
	if ( wasCull ) fn->glEnable( GL_CULL_FACE );
	if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST );
	fn->glActiveTexture( GLenum( prevActive ) );
	return d.tex;
}

namespace {
WwCellUni::FrameOnce & depthMaxOnce()
{
	static WwCellUni::FrameOnce o;
	return o;
}
template <class F> std::vector<float> depthMaxRead( F * fn, GLuint tex, int w, int h )
{
	std::vector<float> px( size_t( w ) * size_t( h ) );
	GLint prev = 0;
	fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prev );
	fn->glBindTexture( GL_TEXTURE_2D, tex );
	fn->glGetTexImage( GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, px.data() );
	fn->glBindTexture( GL_TEXTURE_2D, GLuint( prev ) );
	return px;
}
}

/* lane CELLUNI6: made once per HDR frame and handed to every later reader of that frame (the far cards, the volume
 * clouds, the underwater pass), until a draw that writes the frame's depth says so (wwCellHdrDepthMaxWrote: the far
 * cards, which draw after taking it). WW_SETUP_MEMO_CHECK=1 makes it again on a hit and counts a different one
 * (knownstale). WW_CELL_UNI6_RED=hdrdepth: made at every call. */
unsigned int wwCellHdrDepthMax( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() )
		return 0;
	HdrState & s = hst();
	if ( !s.active || s.scene != scene || !scene || !scene->renderer )
		return 0;
	Renderer * r = scene->renderer;
	WwCellUni::FrameOnce & once = depthMaxOnce();
	const std::uint64_t key = ( std::uint64_t( std::uint32_t( s.w ) ) << 32 ) | std::uint32_t( s.h );
	unsigned int tex = 0;
	if ( wwCellUni6Red( "hdrdepth" ) )
		return depthMaxMake( scene );
	if ( !once.take( r, s.serial, key, tex ) ) {
		tex = depthMaxMake( scene );
		if ( tex )
			once.keep( r, s.serial, key, tex );
		return tex;
	}
	if ( wwSetupMemoChecking() ) {
		const std::vector<float> kept = depthMaxRead( r->fn, GLuint( tex ), s.w, s.h );
		const unsigned int made = depthMaxMake( scene );
		if ( made != tex || depthMaxRead( r->fn, GLuint( made ), s.w, s.h ) != kept )
			WwCellUni::state().knownStale++;
		return made;
	}
	return tex;
}

void wwCellHdrDepthMaxWrote()
{
	depthMaxOnce().dirty();
}

namespace {
struct ColorOnlyGpu
{
	GLuint fbo = 0, color = 0;
	int w = 0, h = 0, samples = 0;
	bool ok = false;
	GLint prevDraw = 0;
};
QHash<Renderer *, ColorOnlyGpu> & colorOnlyGpus()
{
	static QHash<Renderer *, ColorOnlyGpu> g;
	return g;
}
}

int wwCellHdrDepthMsBegin( Scene * scene, int unit )
{
	if ( WwVkPresent::viewIsNative() )
		return 0;
	HdrState & s = hst();
	if ( !s.active || s.scene != scene || !scene || !scene->renderer )
		return 0;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	HdrGpu & g = hdrGpus()[r];
	if ( !g.dsTex || !g.ds || !g.color || g.samples < 2 )
		return 0;
	ColorOnlyGpu & c = colorOnlyGpus()[r];
	GLint prev = 0;
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prev );
	if ( !c.fbo )
		fn->glGenFramebuffers( 1, &c.fbo );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, c.fbo );
	// attached every call: a remade colour target can reuse the old texture name
	fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, g.color, 0 );
	if ( c.color != g.color || c.w != g.w || c.h != g.h || c.samples != g.samples ) {
		c.ok = fn->glCheckFramebufferStatus( GL_DRAW_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
		c.color = g.color;
		c.w = g.w;
		c.h = g.h;
		c.samples = g.samples;
	}
	if ( !c.ok ) {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prev ) );
		return 0;
	}
	c.prevDraw = prev;
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.ds );
	fn->glTexParameteri( GL_TEXTURE_2D_MULTISAMPLE, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT );
	return g.samples;
}

void wwCellHdrDepthMsEnd( Scene * scene, int unit )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glTexParameteri( GL_TEXTURE_2D_MULTISAMPLE, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX );
	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( colorOnlyGpus()[r].prevDraw ) );
}

quint64 wwGlPaintCount();	// glview.cpp

bool wwCellHdrBegin( Scene * scene )
{
	HdrState & s = hst();
	s.active = false;
	s.scene = nullptr;
	if ( WwVkPresent::viewIsNative() ) {
		if ( !scene || scene->selecting || !wwCellImageSpaceWanted( scene ) || wwCellProbePass( scene ) )
			return false;
		if ( s.red ) {
			note( s, QStringLiteral( "off (red perfrag: every fragment tone-mapped as drawn)" ) );
			return false;
		}
		int W = 0, H = 0;
		if ( !WwVkPresent::viewSize( W, H ) || W <= 0 || H <= 0 )
			return false;
		const int S = std::max( 1, WwVkPresent::viewSamples() );
		std::string why;
		if ( !WwVkPresent::toneFrameNative( W, H, S, why ) ) {
			note( s, QStringLiteral( "refused (native toneFrame: %1)" ).arg( QString::fromStdString( why ) ) );
			return false;
		}
		const float clearRgba[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		WwVkPresent::toneFrameClearNative( clearRgba, 1.0f, 0u, why );
		s.active = true;
		s.serial++;
		s.skyIn = false;
		s.scene = scene;
		s.w = W;
		s.h = H;
		s.samples = S;
		// Wave 265: Keep physical-sky mode alive for every active cell/LODH HDR frame even when all opaque
		// geometry is frustum-culled (e.g. looking straight up at the sky/sun). Otherwise wwPhysSkyOn() times
		// out after 3 frames and snaps exposure from ~2e-5 to ~1.0 (instant binary full-screen whiteout).
		wwPhysNoteCellFrame();
		return true;
	}
	if ( !scene || !scene->renderer || scene->selecting || !wwCellImageSpaceWanted( scene ) || wwCellProbePass( scene ) )
		return false;
	if ( s.red ) {
		note( s, QStringLiteral( "off (red perfrag: every fragment tone-mapped as drawn)" ) );
		return false;
	}
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	if ( !r->useProgram( "cell_hdr.prog" ) ) {
		note( s, QStringLiteral( "refused (no cell_hdr.prog)" ) );
		return false;
	}
	r->stopProgram();

	GLint vp[4] = { 0, 0, 1, 1 }, samples = 0;
	/* lane CELLUNI6: the frame's target as the obscurance pass asked it in this paint (every cell pass since put it
	 * back); no note (no obscurance pass, another paint) or WW_CELL_UNI6_RED=hdrbegin (it keeps none): asked */
	WwCellUni::targetFrom( fn, WwCellUni::frameTarget(), wwGlPaintCount(), s.prevDraw, s.prevRead, vp, wwSetupMemoChecking() );
	const int W = vp[0] + vp[2], H = vp[1] + vp[3];
	HdrGpu & g = hdrGpus()[r];
	const bool sync = syncOn();
	// lane SYNC1: the view's own framebuffer keeps its format for the window's life (an FBO name can come back as another)
	// round 10: the view on Vulkan (one FBO name for life, the back buffer's format) is the view's own framebuffer too
	const bool viewFb = s.prevDraw == 0 || ( WwVkPresent::viewFbo() && s.prevDraw == GLint( WwVkPresent::viewFbo() ) );
	const bool cached = sync && viewFb && g.cfgValid && g.cfgW == W && g.cfgH == H;
	GLenum dsFormat = 0;
	if ( cached ) {
		dsFormat = g.cfgFormat;
		samples = g.cfgSamples;
	} else {
		fn->glGetIntegerv( GL_SAMPLES, &samples );
		// the frame's depth format: depth and stencil go back by a blit, which needs the same format both sides
		GLint depthBits = 0, stencilBits = 0, compType = 0;
		const GLenum att = s.prevDraw ? GL_DEPTH_ATTACHMENT : GL_DEPTH;
		fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits );
		fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, s.prevDraw ? GL_STENCIL_ATTACHMENT : GL_STENCIL,
			GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &stencilBits );
		fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &compType );
		if ( stencilBits == 8 && depthBits == 24 && compType != GL_FLOAT )
			dsFormat = GL_DEPTH24_STENCIL8;
		else if ( stencilBits == 8 && depthBits == 32 && compType == GL_FLOAT )
			dsFormat = GL_DEPTH32F_STENCIL8;
		if ( !dsFormat ) {
			note( s, QStringLiteral( "refused (the frame's depth is %1 bits, %2 stencil: no stencil to sort the pixels by)" )
				.arg( depthBits ).arg( stencilBits ) );
			return false;
		}
		if ( sync && viewFb ) {
			g.cfgValid = true;
			g.cfgW = W;
			g.cfgH = H;
			g.cfgSamples = samples;
			g.cfgFormat = dsFormat;
		}
	}
	const int S = std::max( int( samples ), 1 );
	const bool wantTex = stexOn() && !g.stexFailed;
	/* lane VKFRAME1 round 3 (P3): with the Vulkan bloom on, the frame's colour and depth / stencil are images Vulkan made
	 * and GL imported, so the bloom's source reads them on Vulkan (RGBA16F only; the stencil read needs the texture). */
	const bool wantVk = wantTex && hdrFormat().gl == GL_RGBA16F && WwVkPost::ready() && WwVkPost::chainRunning( r );
	/* lane VKFRAME1 round 11 (stage 1): the view on Vulkan and the stage wanted (WW_VKVIEW_TONE_RED unset): the frame is
	 * made on the present device, which tone-maps it into the view (wwCellHdrEnd); the Vulkan bloom's frame comes first */
	const bool wantTone = !wantVk && wantTex && hdrFormat().gl == GL_RGBA16F && dsFormat == GL_DEPTH24_STENCIL8 && WwVkPresent::viewFbo()
		&& s.prevDraw == GLint( WwVkPresent::viewFbo() ) && WwVkPresent::toneWanted();
	/* lane VKOBJ4 open item 3: the cell runs on Vulkan (WW_VKOBJ_SHADE=1) and neither stage above: the frame's colour and depth /
	 * stencil are shared targets (objBlFrame), so objBlShade draws into them; multisample only (the tone reads sampler2DMS).
	 * With the tone stage on, its frame is the shared one (toneFrame registers it): objBlShade draws into the frame the tone
	 * and the bloom read. The Vulkan bloom chain's frame (wantVk) is on the present device and lent to objBlFrameRead
 * (vkframe.cpp, borrowTarget): objBlShade draws into that frame, so none of its own is made there. */
	const bool wantObj = !wantVk && !wantTone && wantTex && S >= 2 && WwBl::vkShadeOn();
	if ( !g.fbo || g.w != W || g.h != H || g.samples != S || g.dsFormat != dsFormat || g.dsTex != wantTex
		|| g.colorFormat != hdrFormat().gl || ( wantVk && !g.vkShared && !g.vkTried ) || ( g.vkShared && !wantVk )
		|| ( wantTone && !g.vkTone && !g.vkToneTried ) || ( g.vkTone && ( !wantTone || !WwVkPresent::toneFrameIs( g.color ) ) )
		|| ( wantObj && !g.vkObj && !g.vkObjTried ) || ( g.vkObj && ( !wantObj || !WwVkPresent::objBlFrameIs( g.color ) ) ) ) {
		if ( !g.fbo )
			fn->glGenFramebuffers( 1, &g.fbo );
		if ( g.w != W || g.h != H || g.samples != S || g.dsFormat != dsFormat ) {
			g.vkTried = false;	// a new shape is worth a new try
			g.vkToneTried = false;
			g.vkObjTried = false;
		}
		if ( g.vkShared ) {	// Vulkan's: dropped there, not deleted here
			WwVkPost::freeFrame( r );
			g.color = g.ds = 0;
			g.dsTex = g.vkShared = false;
			if ( !wantVk ) {	// build 79: a frame Vulkan does not read is GL's own (shared only while the chain runs there)
				g.vkTried = false;
				qInfo().noquote() << "cell hdr: the frame back to GL's own (no Vulkan bloom chain ran in the last 2 s)";
			}
		}
		if ( g.vkTone ) {	// the present device's: dropped there, not deleted here
			WwVkPresent::toneFrameDrop();
			g.color = g.ds = 0;
			g.dsTex = g.vkTone = false;
			if ( !wantTone ) {
				g.vkToneTried = false;
				qInfo().noquote() << "cell hdr: the frame back to GL's own (the tone stage on Vulkan is not wanted this frame)";
			}
		}
		if ( g.vkObj ) {	// shared targets: dropped there, not deleted here
			WwVkPresent::objBlFrameDrop();
			g.color = g.ds = 0;
			g.dsTex = g.vkObj = false;
			if ( !wantObj ) {
				g.vkObjTried = false;
				qInfo().noquote() << "cell hdr: the frame back to GL's own (the cell runs are not on Vulkan this frame)";
			}
		}
		if ( wantTone && !g.vkToneTried ) {
			std::string toneWhy;
			unsigned tc = 0, td = 0;
			if ( g.color )
				fn->glDeleteTextures( 1, &g.color );
			if ( g.ds && g.dsTex )
				fn->glDeleteTextures( 1, &g.ds );
			else if ( g.ds )
				fn->glDeleteRenderbuffers( 1, &g.ds );
			g.color = g.ds = 0;
			g.dsTex = false;
			g.vkTone = WwVkPresent::toneFrame( W, H, S, tc, td, toneWhy );
			if ( g.vkTone ) {
				g.color = tc;
				g.ds = td;
				g.dsTex = true;
				g.colorFormat = GL_RGBA16F;
				qInfo().noquote() << QStringLiteral( "cell hdr: the frame on the present device (%1x%2, %3 samples): the tone map draws on Vulkan" )
					.arg( W ).arg( H ).arg( S );
			} else {
				g.vkToneTried = true;
				qInfo().noquote() << QStringLiteral( "cell hdr: the frame stays GL's own, the tone map on GL (%1)" )
					.arg( QString::fromStdString( toneWhy ) );
			}
		}
		if ( wantVk && !g.vkTried ) {
			QString vkWhy;
			unsigned vc = 0, vd = 0;
			if ( g.color )
				fn->glDeleteTextures( 1, &g.color );
			if ( g.ds && g.dsTex )
				fn->glDeleteTextures( 1, &g.ds );
			else if ( g.ds )
				fn->glDeleteRenderbuffers( 1, &g.ds );
			g.color = g.ds = 0;
			g.dsTex = false;
			g.vkShared = WwVkPost::makeFrame( r, W, H, S, dsFormat, vc, vd, vkWhy );
			if ( g.vkShared ) {
				g.color = vc;
				g.ds = vd;
				g.dsTex = true;
				g.colorFormat = GL_RGBA16F;
			} else {
				g.vkTried = true;
				qInfo().noquote() << QStringLiteral( "cell hdr: the frame stays GL's own (%1)" ).arg( vkWhy );
			}
		}
		if ( wantObj && !g.vkObjTried ) {
			std::string objWhy;
			unsigned oc = 0, od = 0;
			if ( g.color )
				fn->glDeleteTextures( 1, &g.color );
			if ( g.ds && g.dsTex )
				fn->glDeleteTextures( 1, &g.ds );
			else if ( g.ds )
				fn->glDeleteRenderbuffers( 1, &g.ds );
			g.color = g.ds = 0;
			g.dsTex = false;
			g.vkObj = WwVkPresent::objBlFrame( W, H, S, hdrFormat().gl, dsFormat, oc, od, objWhy );
			if ( g.vkObj ) {
				g.color = oc;
				g.ds = od;
				fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, od );	// the tone map's usampler2DMS reads the stencil
				fn->glTexParameteri( GL_TEXTURE_2D_MULTISAMPLE, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX );
				fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
				g.dsTex = true;
				g.colorFormat = hdrFormat().gl;
				qInfo().noquote() << QStringLiteral( "cell hdr: the frame as shared targets (%1x%2, %3 samples): the cell runs draw into it on Vulkan" )
					.arg( W ).arg( H ).arg( S );
			} else {
				g.vkObjTried = true;
				qInfo().noquote() << QStringLiteral( "cell hdr: the frame stays GL's own, the cell runs on GL (%1)" )
					.arg( QString::fromStdString( objWhy ) );
			}
		}
		if ( !g.vkShared && !g.vkTone && !g.vkObj ) {
		if ( g.color )
			fn->glDeleteTextures( 1, &g.color );
		fn->glGenTextures( 1, &g.color );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.color );
		/* RGBA16F by default (gl/cellhdrformat.h); WW_FRAMEFMT1_RED=1: RGBA32F. */
		const HdrFormat & hf = hdrFormat();
		fn->glTexImage2DMultisample( GL_TEXTURE_2D_MULTISAMPLE, S, hf.gl, W, H, GL_TRUE );
		g.colorFormat = hf.gl;
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
		const double mb = double( W ) * H * S / ( 1024.0 * 1024.0 );
		qInfo().noquote() << QStringLiteral( "cell aa: linear frame %1%2, %3x%4, %5 sample(s): colour %6 MB, depth / stencil %7 MB" )
			.arg( QLatin1StringView( hf.name ) ).arg( hf.red ? QStringLiteral( " (red)" ) : QString() ).arg( W ).arg( H ).arg( S )
			.arg( mb * hf.bytes, 0, 'f', 1 ).arg( mb * ( dsFormat == GL_DEPTH32F_STENCIL8 ? 8 : 4 ), 0, 'f', 1 );
		if ( g.ds && g.dsTex )
			fn->glDeleteTextures( 1, &g.ds );
		else if ( g.ds )
			fn->glDeleteRenderbuffers( 1, &g.ds );
		g.ds = 0;
		g.dsTex = false;
		if ( wantTex ) {	// lane TONEMAP1: the stencil read as an unsigned integer (usampler2DMS) by the tone map
			while ( fn->glGetError() != GL_NO_ERROR ) {
			}
			fn->glGenTextures( 1, &g.ds );
			fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.ds );
			fn->glTexImage2DMultisample( GL_TEXTURE_2D_MULTISAMPLE, S, dsFormat, W, H, GL_TRUE );
			fn->glTexParameteri( GL_TEXTURE_2D_MULTISAMPLE, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX );
			fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
			g.dsTex = fn->glGetError() == GL_NO_ERROR;
			if ( !g.dsTex ) {
				fn->glDeleteTextures( 1, &g.ds );
				g.ds = 0;
				g.stexFailed = true;
				qInfo().noquote() << "cell hdr: the depth / stencil texture was refused; renderbuffer and stencil blit (lane TONEMAP1 off)";
			}
		}
		if ( !g.dsTex ) {
			fn->glGenRenderbuffers( 1, &g.ds );
			fn->glBindRenderbuffer( GL_RENDERBUFFER, g.ds );
			fn->glRenderbufferStorageMultisample( GL_RENDERBUFFER, S, dsFormat, W, H );
			fn->glBindRenderbuffer( GL_RENDERBUFFER, 0 );
		}
		}	// !g.vkShared (the GL body above keeps its indent: one diff hunk)
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fbo );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, g.color, 0 );
		if ( g.dsTex )
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D_MULTISAMPLE, g.ds, 0 );
		else
			fn->glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g.ds );
		g.w = W;
		g.h = H;
		g.samples = S;
		g.dsFormat = dsFormat;
		g.complete = false;
		g.trusted = false;
	}
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fbo );
	if ( !( sync && g.complete ) ) {
		if ( fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
			fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( s.prevDraw ) );
			fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( s.prevRead ) );
			if ( g.dsTex ) {	// lane TONEMAP1: a target the driver will not take: renderbuffers from the next frame
				g.stexFailed = true;
				qInfo().noquote() << "cell hdr: the linear frame with a depth / stencil texture is incomplete; renderbuffer and stencil blit";
			}
			note( s, QStringLiteral( "refused (the linear frame is incomplete)" ) );
			return false;
		}
		g.complete = true;
	}
	// a clean target: no colour (pixels no draw reaches are not written back), the depth / stencil clears
	// lane EMPTY240 R11-2: the clear colour, the masks and the scissor kept (glstatememo.h; red WW_GLSTATE_MEMO_RED=1)
	static QHash<const void *, WwGlMemo<GLfloat, 10>> clMemos;
	WwGlMemo<GLfloat, 10> & cl = clMemos[r];
	if ( cl.due() ) {
		GLfloat now[10] = {};
		fn->glGetFloatv( GL_COLOR_CLEAR_VALUE, now );
		GLboolean cm[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE }, dm = GL_TRUE;
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, cm );
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &dm );
		for ( int k = 0; k < 4; k++ )
			now[4 + k] = cm[k] ? 1.0f : 0.0f;
		now[8] = dm ? 1.0f : 0.0f;
		now[9] = fn->glIsEnabled( GL_SCISSOR_TEST ) ? 1.0f : 0.0f;
		cl.keep( now, "tone map clear" );
	}
	const GLfloat * clear = cl.v;
	GLboolean colorMask[4];
	for ( int k = 0; k < 4; k++ )
		colorMask[k] = cl.v[4 + k] != 0.0f ? GL_TRUE : GL_FALSE;
	const GLboolean depthMask = cl.v[8] != 0.0f ? GL_TRUE : GL_FALSE;
	const bool wasScissor = cl.v[9] != 0.0f;
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glDepthMask( GL_TRUE );
	fn->glStencilMask( 0xFF );
	fn->glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	fn->glClearStencil( 0 );
	fn->glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
	fn->glClearColor( clear[0], clear[1], clear[2], clear[3] );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	fn->glDepthMask( depthMask );
	if ( wasScissor )
		fn->glEnable( GL_SCISSOR_TEST );
	aaVidmemNote( fn );
	s.active = true;
	s.serial++;
	s.skyIn = false;	// lane PERFFIX3: until the backdrop is drawn into it
	s.scene = scene;
	s.w = W;
	s.h = H;
	s.samples = S;
	return true;
}

namespace {
/* lane EMPTY240 R11-1: build 86's frame 217 spent 140.2 ms CPU in the tone map with no draw and no wait counted (the
 * frame of the flight's live set WW_CELL_SSR=0). Each step of the frame end is clocked: one over 20 ms prints
 * `tone map slow step:` with its name (at most 32 lines), so the next flight names the step */
struct ToneSteps
{
	std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
	void at( const char * step )
	{
		const auto now = std::chrono::steady_clock::now();
		const double ms = std::chrono::duration<double, std::milli>( now - t ).count();
		t = now;
		static int said = 0;
		if ( ms >= 20.0 && said < 32 ) {
			said++;
			std::fprintf( stderr, "tone map slow step: %s %.1f ms CPU in paint %llu (EMPTY240 R11-1: a tone-map step over 20 ms)\n",
				step, ms, static_cast<unsigned long long>( wwGlPaintCount() ) );
		}
	}
};
}	// namespace

void wwCellHdrEnd( Scene * scene )
{
	ToneSteps ts;	// lane EMPTY240 R11-1
	HdrState & s = hst();
	if ( WwVkPresent::viewIsNative() ) {
		if ( !s.active || s.scene != scene || !scene )
			return;
		s.active = false;
		s.scene = nullptr;
		const void * doc = scene->nifModel;
		IsMeasureGpu & mg = isGpus()[nullptr];
		if ( mg.vkTone ) {
			const float * tpx = nullptr;
			int tqw = 0, tqh = 0;
			unsigned ttex = 0;
			const int took = WwVkPresent::toneMeasureTake( tpx, tqw, tqh, ttex );
			if ( took >= 0 ) {
				mg.vkTone = false;
				if ( took > 0 && mg.doc == doc && tpx )
					isApply( scene, tpx, tqw, tqh );
			}
			// Wave 281C: the native take's outcome (WW_IS_MEASURE_ECHO=1), once per change
			WW_SWITCH_STATIC( bool, takeEcho, wwEnvInt( "WW_IS_MEASURE_ECHO" ) == 1 );
			static int saidTake = -9;
			const int tk = took * 4 + ( mg.doc == doc ? 2 : 0 ) + ( tpx ? 1 : 0 );
			if ( takeEcho && tk != saidTake ) {
				saidTake = tk;
				std::fprintf( stderr, "cell is measure (native take): took %d doc %s px %s %dx%d\n", took,
					mg.doc == doc ? "same" : "other", tpx ? "yes" : "no", tqw, tqh );
			}
		} else {
			WW_SWITCH_STATIC( bool, takeEcho, wwEnvInt( "WW_IS_MEASURE_ECHO" ) == 1 );
			static bool saidNone = false;
			if ( takeEcho && !saidNone ) {
				saidNone = true;
				std::fprintf( stderr, "cell is measure (native take): none asked (vkTone off)\n" );
			}
		}
		std::string copyWhy;
		WwVkPresent::toneFrameCopyDepthToViewNative( copyWhy );
		wwCellSsrKeepFrame( scene, 0, s.w, s.h );

		wwCellBloomPresentAllow( true );
		wwCellBloomRun( scene, 0, 0, s.w, s.h, s.samples, GL_DEPTH24_STENCIL8, true );
		const bool fogBloom = wwCellFogBloomRun( scene, 0, 0, s.w, s.h, s.samples, GL_DEPTH24_STENCIL8, true );

		const WwCellLighting * L = wwCellLightsFor( scene->nifModel );
		WwLookdevIs ldis;
		const bool haveLd = !L || !L->interior ? wwLookdevImageSpace( ldis ) : false;
		const float * hdr = haveLd ? ldis.hdr : ( L && L->hasImageSpace ? L->isHdr : nullptr );
		const float * cine = haveLd ? ldis.cine : ( L && L->hasImageSpace ? L->isCine : nullptr );
		const float * tint = haveLd ? ldis.tint : ( L && L->hasImageSpace ? L->isTint : nullptr );

		WwVkPresent::ToneRun t;
		if ( cine ) {
			t.job.cineE[0] = cine[0];
			t.job.cineE[1] = cine[1];
			t.job.cineE[2] = cine[2];
		} else {
			t.job.cineE[0] = t.job.cineE[1] = t.job.cineE[2] = 1.0f;
		}
		t.job.cineE[3] = hdr ? hdr[1] : 0.0f;
		if ( tint ) {
			for ( int i = 0; i < 4; i++ )
				t.job.tint[i] = tint[i];
		}
		{
			float wb[3] = { 1.0f, 1.0f, 1.0f };
			wwAtmoWbGain( wb );
			t.job.wbExposure[0] = wb[0] - 1.0f;
			t.job.wbExposure[1] = wb[1] - 1.0f;
			t.job.wbExposure[2] = wb[2] - 1.0f;
		}
		const float adapted = wwCellImageSpaceAdapted( scene );
		float exposure = 1.0f;
		if ( wwPhysSkyOn() ) {
			wwPhysNoteOutdoor( !L || !L->interior );
			exposure = wwPhysExposure( hdr, adapted );
		} else if ( hdr && adapted >= 0.0f )
			exposure = wwCellExposure( hdr, adapted );
		t.job.wbExposure[3] = exposure * wwSceneExposureScale();
		t.job.bloomRect[0] = 0.0f;
		t.job.bloomRect[1] = 0.0f;
		t.job.bloomRect[2] = s.w > 0 ? 1.0f / float( s.w ) : 0.0f;
		t.job.bloomRect[3] = s.h > 0 ? 1.0f / float( s.h ) : 0.0f;
		t.job.fo[3] = adapted >= 0.0f ? adapted : 0.0f;

		int flags = 0;
		if ( wwEnvIsSet( "WW_TONEMAP_RED" ) ) {
			if ( wwCellTonemapVanilla() )
				flags |= ( 1 << 4 ) | ( 1 << 12 );
		} else {
			int tmOp = 0; // 0 GT7 (Physical)
			switch ( wwSceneViewTransform() ) {
			case WwViewVanilla:    tmOp = 1; flags |= 1 << 4; break;
			case WwViewACES:       tmOp = 2; break;
			case WwViewAgX:        tmOp = 3; break;
			case WwViewPbrNeutral: tmOp = 4; break;
			case WwViewReinhard:   tmOp = 5; break;
			case WwViewStandard:   tmOp = 6; break;
			case WwViewGT7:
			default:               tmOp = 0; break;
			}
			flags |= ( tmOp & 15 ) << 12;
		}
		const WwCellToneInputs & ti = wwCellToneInputs();
		if ( ti.lut )
			flags |= 1 << 5;
		if ( ( L && L->hasImageSpace ) || haveLd || wwPhysSkyOn() )
			flags |= 1 << 10;
		std::uintptr_t fogKey = 0;
		unsigned fogTex = 0;
		if ( fogBloom && wwCellFogBloomVkTarget( fogKey, fogTex ) ) {
			flags |= 1 << 9;
			t.fogKey = fogKey;
			t.fogTex = 0u;
		}
		if ( wwCellBloomPresent() ) {
			WW_SWITCH_STATIC( bool, skyAddVk, wwEnv( "WW_CELL_BLOOM_SKY_RED" ).trimmed() == "add" );
			flags |= 1 << 7;
			if ( !skyAddVk )
				flags |= 1 << 11;
			t.bloom = &wwCellBloomPresentJob();
			wwCellBloomPresentWeights( t.job.fo[0], t.job.fo[1], t.job.fo[2] );
		}
		if ( isMeasureMode() == 0 ) {
			// Meter every 4th frame (~40 Hz at 160 FPS vs ~1s eye adaptation constant) to save 75% of readback+metering CPU work
			static int sMeasCadence = 0;
			if ( ( sMeasCadence++ & 3 ) == 0 || !mg.doc ) {
				t.measQw = std::max( 1, s.w >> 2 );
				t.measQh = std::max( 1, s.h >> 2 );
			}
		}
		t.job.ints[0] = flags;
		const int dither = wwCellDitherSeed();
		t.job.ints[1] = dither >= 0 ? 1 : 0;
		t.job.ints[2] = std::max( dither, 0 );
		WW_SWITCH_STATIC( bool, skyholeOld, wwEnv( "WW_CELL_SKYHOLE_RED" ).trimmed() == "old" );
		t.splitSky = !skyholeOld && !s.skyIn;
		t.sorted = true;
		t.lut = ti.lut;
		t.lutGen = ti.lutGen;
		t.vp[0] = 0;
		t.vp[1] = 0;
		t.vp[2] = s.w;
		t.vp[3] = s.h;
		std::string runWhy;
		const bool vkDrew = WwVkPresent::toneRun( t, runWhy );
		wwCellBloomDone( nullptr, kFoBloomUnit );
		wwCellFogBloomDone( nullptr, kFogBloomUnit );
		if ( vkDrew && t.measQw > 0 && WwVkPresent::toneMeasureRan() ) {
			mg.vkTone = true;
			mg.doc = doc;
			mg.qw = t.measQw;
			mg.qh = t.measQh;
			isServed().insert( doc, true );
		}
		note( s, vkDrew
			? QStringLiteral( "linear frame %1x%2, %3 sample(s), native Vulkan tone map" ).arg( s.w ).arg( s.h ).arg( s.samples )
			: QStringLiteral( "native toneRun refused: %1" ).arg( QString::fromStdString( runWhy ) ) );
		return;
	}
	if ( !s.active || s.scene != scene || !scene || !scene->renderer )
		return;
	wwCellDrawProbe( scene, QStringLiteral( "at the frame's end" ) );	// lane VOLAIR1 (gates only)
	s.active = false;
	s.scene = nullptr;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	HdrGpu & g = hdrGpus()[r];
	const bool sync = syncOn();
	const bool check = !sync || !g.trusted;	// lane SYNC1: errors read on a new target only
	if ( check ) {
		while ( fn->glGetError() != GL_NO_ERROR ) {
		}
	}
	/* depth and stencil back to the frame: later draws test against the scene, the stencil sorts the pixels.
	 * lane TONEMAP1: with the stencil a texture the tone map reads it itself; only the depth goes back. */
	PassTime::subBegin( PassTime::ToneBlit );	// lane PERF2: the tone-map pass's four parts
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( s.prevDraw ) );
	fn->glBlitFramebuffer( 0, 0, s.w, s.h, 0, 0, s.w, s.h, g.dsTex ? GL_DEPTH_BUFFER_BIT : GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT,
		GL_NEAREST );
	const GLenum blitErr = check ? fn->glGetError() : GLenum( GL_NO_ERROR );
	if ( check && sync && blitErr == GL_NO_ERROR )
		g.trusted = true;
	PassTime::subEnd( PassTime::ToneBlit );
	ts.at( "probe, error drain and depth blit" );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( s.prevRead ) );
	GlSnap sn;	// lane SYNC1: read once here for the measure and the tone quads (the measure and the bloom restore it)
	if ( sync ) {
		sn.measurePart( fn );
		sn.quadsExtra( fn );
	}
	/* lane CELLUNI4: read before the SSR keep and the temporal AA too. Every pass from here to the tone quads restores
	 * what it changed, so they take this instead of asking (WW_CELL_UNI_RED=1: they ask) */
	WwCellUni::KnownGl known;
	known.draw = s.prevDraw;
	known.read = s.prevRead;
	known.active = sn.active;
	std::memcpy( known.vp, sn.vp, sizeof known.vp );
	std::memcpy( known.clear, sn.clear, sizeof known.clear );
	std::memcpy( known.colorMask, sn.colorMask, sizeof known.colorMask );
	known.depthMask = sn.depthMask;
	known.depth = sn.depth, known.blend = sn.blend, known.cull = sn.cull, known.stencil = sn.stencil, known.scissor = sn.scissor;
	known.sFunc = sn.sFunc, known.sRef = sn.sRef, known.sMask = sn.sMask, known.sWrite = sn.sWrite;
	known.sFail = sn.sFail, known.sZFail = sn.sZFail, known.sPass = sn.sPass;
	WwCellUni::knownSlot() = sync && !wwCellUniRed() ? &known : nullptr;
	ts.at( "state read" );
	wwCellSsrKeepFrame( scene, g.fbo, s.w, s.h );	// lane PERF3: WW_CELL_SSR_PREV's previous frame (else nothing)
	ts.at( "reflections' previous frame" );
	if ( wwGameTaaLinearOn() ) {	// lane POSTFX3: the Modern temporal AA on this linear frame (no GL call when off)
		const float adapted = wwCellImageSpaceAdapted( scene );
		wwGameTaaResolveLinear( scene, g.fbo, g.colorFormat, g.color, g.samples,
			wwPhysSkyOn() ? 1.0f / ( 1.2f * std::exp2( wwPhysLastEvApplied() ) )	// lane PHYSUNITS1: the frame's camera
			: adapted >= 0.0f ? std::clamp( 0.18f / ( adapted + 0.001f ), 1.0f / 64.0f, 64.0f ) : 1.0f );
	}
	ts.at( "temporal AA" );
	// lane VOLAIR1 (gates only): WW_CELL_HDR_DUMP=<file> writes the linear frame before the bloom and the tone map,
	// samples resolved: int32 W H, then W x H x RGBA float32, bottom row first. Every frame (a still path: the last).
	WW_SWITCH_STATIC( QByteArray, hdrDump, wwEnv( "WW_CELL_HDR_DUMP" ) );
	if ( !hdrDump.isEmpty() ) {
		GLuint tex = 0, fbo = 0;
		fn->glGenTextures( 1, &tex );
		fn->glBindTexture( GL_TEXTURE_2D, tex );
		// lane FRAMEFMT1: the resolve's target in the frame's own format (a multisampled resolve needs equal formats);
		// read back as float32 either way
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( hdrFormat().gl ), s.w, s.h, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glGenFramebuffers( 1, &fbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, fbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0 );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
		fn->glBlitFramebuffer( 0, 0, s.w, s.h, 0, 0, s.w, s.h, GL_COLOR_BUFFER_BIT, GL_NEAREST );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, fbo );
		std::vector<float> px( size_t( s.w ) * size_t( s.h ) * 4 );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		fn->glReadPixels( 0, 0, s.w, s.h, GL_RGBA, GL_FLOAT, px.data() );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( s.prevRead ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( s.prevDraw ) );
		fn->glDeleteFramebuffers( 1, &fbo );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glDeleteTextures( 1, &tex );
		QFile f( QString::fromLocal8Bit( hdrDump ) );
		if ( f.open( QIODevice::WriteOnly ) ) {
			const int32_t wh[2] = { s.w, s.h };
			f.write( reinterpret_cast<const char *>( wh ), sizeof( wh ) );
			f.write( reinterpret_cast<const char *>( px.data() ), qint64( px.size() * sizeof( float ) ) );
		}
		static bool said = false;
		if ( !said ) {
			said = true;
			qInfo().noquote() << QStringLiteral( "cell hdr: dump of the linear frame %1x%2 to %3 (every frame)" ).arg( s.w ).arg( s.h )
				.arg( QString::fromLocal8Bit( hdrDump ) );
		}
		// and <file>.depth: the main pass's own depth (samples nearest-resolved), to set against the obscurance
		// pass's: int32 W H, float32 projection [col][row] x 16, then W x H window depth float32, bottom row first
		GLuint dtex = 0, dfbo = 0;
		fn->glGenTextures( 1, &dtex );
		fn->glBindTexture( GL_TEXTURE_2D, dtex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, g.dsFormat, s.w, s.h, 0, GL_DEPTH_STENCIL,
			g.dsFormat == GL_DEPTH32F_STENCIL8 ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_UNSIGNED_INT_24_8, nullptr );
		fn->glGenFramebuffers( 1, &dfbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, dfbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, dtex, 0 );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
		fn->glBlitFramebuffer( 0, 0, s.w, s.h, 0, 0, s.w, s.h, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, dfbo );
		std::vector<float> dz( size_t( s.w ) * size_t( s.h ) );
		fn->glReadPixels( 0, 0, s.w, s.h, GL_DEPTH_COMPONENT, GL_FLOAT, dz.data() );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( s.prevRead ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( s.prevDraw ) );
		fn->glDeleteFramebuffers( 1, &dfbo );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glDeleteTextures( 1, &dtex );
		if ( dprobe().on == 1 ) {	// this frame's log (its obscurance pass, then the frame), then a clean one
			QFile pf( QString::fromLocal8Bit( hdrDump ) + QStringLiteral( ".probe" ) );
			if ( pf.open( QIODevice::WriteOnly ) )
				pf.write( dprobe().log );
			dprobe().log.clear();
			dprobe().last.clear();
		}
		QFile df( QString::fromLocal8Bit( hdrDump ) + QStringLiteral( ".depth" ) );
		if ( df.open( QIODevice::WriteOnly ) ) {
			const auto & pm = r->globalUniforms->projectionMatrix;
			float proj[16];
			for ( int c = 0; c < 4; c++ )
				for ( int k = 0; k < 4; k++ )
					proj[c * 4 + k] = pm[c][k];
			const int32_t wh[2] = { s.w, s.h };
			df.write( reinterpret_cast<const char *>( wh ), sizeof( wh ) );
			df.write( reinterpret_cast<const char *>( proj ), sizeof( proj ) );
			df.write( reinterpret_cast<const char *>( dz.data() ), qint64( dz.size() * sizeof( float ) ) );
		}
		/* MODULES1 part 28 (bungo 11-08: "looks like a depth buffer issue"): and <file>.fxdepth, the depth the Soft
		 * effects and the volumetric cards read (Scene::fxDepthTexId, this frame's last grab), in the .depth layout, to
		 * set against it: a mesh missing from it is a place the smoke cuts through with no fade */
		if ( scene->fxDepthTexId && scene->fxDepthFbo && scene->fxDepthTexW > 0 && scene->fxDepthTexH > 0 ) {
			const int32_t fwh[2] = { scene->fxDepthTexW, scene->fxDepthTexH };
			std::vector<float> fz( size_t( fwh[0] ) * size_t( fwh[1] ) );
			fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, scene->fxDepthFbo );
			fn->glReadPixels( 0, 0, fwh[0], fwh[1], GL_DEPTH_COMPONENT, GL_FLOAT, fz.data() );
			fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( s.prevRead ) );
			QFile ff( QString::fromLocal8Bit( hdrDump ) + QStringLiteral( ".fxdepth" ) );
			if ( ff.open( QIODevice::WriteOnly ) ) {
				const auto & pm = r->globalUniforms->projectionMatrix;
				float proj[16];
				for ( int c = 0; c < 4; c++ )
					for ( int k = 0; k < 4; k++ )
						proj[c * 4 + k] = pm[c][k];
				ff.write( reinterpret_cast<const char *>( fwh ), sizeof( fwh ) );
				ff.write( reinterpret_cast<const char *>( proj ), sizeof( proj ) );
				ff.write( reinterpret_cast<const char *>( fz.data() ), qint64( fz.size() * sizeof( float ) ) );
			}
			static int saidState = -9;
			if ( saidState != scene->fxDepthState ) {
				saidState = scene->fxDepthState;
				qInfo().noquote() << QStringLiteral( "cell hdr: fx depth dump %1x%2 state %3 pass %4/%5" ).arg( fwh[0] )
					.arg( fwh[1] ).arg( scene->fxDepthState ).arg( scene->fxDepthPass ).arg( Scene::fxDepthPassNow );
			}
		}
		while ( fn->glGetError() != GL_NO_ERROR ) {
		}
	}
	ts.at( "dump switch" );
	// lane PERF1: the exposure and the bloom from this linear frame (before the uniforms take them)
	PassTime::subBegin( PassTime::ToneMeasure );
	isMeasureFrame( scene, g, s.w, s.h, s.samples, s.prevDraw, s.prevRead, sync ? &sn : nullptr, true );
	PassTime::subEnd( PassTime::ToneMeasure );
	ts.at( "measure" );
	// the Fusion Shaders bloom's chain on the linear frame, when that mode is picked (cellbloom.h); Vanilla: no GL call
	/* lane VKBLOOM1: the tone will run on the present device (the conditions of the glWhy chain below that the bloom does
	 * not decide itself): the chain goes into that pass */
	wwCellBloomPresentAllow( g.vkTone && g.dsTex && qEnvironmentVariableIntValue( "WW_CELL_HDR_STEX_BREAK" ) != 1
		&& qEnvironmentVariableIntValue( "WW_CELL_HDR_EARLY_RED" ) == 0 && WwVkPresent::viewFbo()
		&& s.prevDraw == GLint( WwVkPresent::viewFbo() ) );
	PassTime::subBegin( PassTime::ToneBloom );
	const bool foBloom = wwCellBloomRun( scene, g.color, g.ds, s.w, s.h, s.samples, g.dsFormat, g.dsTex );
	PassTime::subEnd( PassTime::ToneBloom );
	ts.at( "bloom" );
	// lane VKFRAME1 P4: the measure Vulkan made in the bloom's submit read back (or GL's draw now); no Vulkan ask: no call
	isMeasureFinish( scene, g, s.w, s.h, s.samples, s.prevDraw, s.prevRead, sync ? &sn : nullptr );
	// lane FOGBLOOM1: the per-pixel bloom strength from the air along each ray (cellfogbloom.h); off: no GL call
	const bool fogBloom = wwCellFogBloomRun( scene, g.fbo, g.ds, s.w, s.h, s.samples, g.dsFormat, g.dsTex );
	ts.at( "fog bloom" );
	WwCellUni::knownSlot() = nullptr;	// lane CELLUNI4: the quads change the state

	// lane PERF2: the quad at the far plane keeps the early tests (WW_CELL_HDR_EARLY_RED=1: depth written per sample)
	WW_SWITCH_STATIC( bool, earlyRed, qEnvironmentVariableIntValue( "WW_CELL_HDR_EARLY_RED" ) != 0 );
	auto prog = r->useProgram( earlyRed && !g.dsTex ? "cell_hdr_fd.prog" : "cell_hdr.prog" );
	if ( !prog ) {
		wwCellFogBloomDone( r, kFogBloomUnit );
		wwCellBloomDone( r, kFoBloomUnit );
		note( s, QStringLiteral( "lost (cell_hdr.prog went away mid-frame)" ) );
		return;
	}
	if ( !sync )
		sn.quadsPart( fn );	// red: read here, as before
	const GLint prevActive = sn.active, prevDepthFunc = sn.depthFunc;
	const GLint * prevBlend = sn.blendF;
	const GLboolean * colorMask = sn.colorMask;
	const GLboolean depthMask = sn.depthMask;
	const bool wasDepth = sn.depth, wasBlend = sn.blend, wasCull = sn.cull, wasStencil = sn.stencil, wasScissor = sn.scissor;
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	ts.at( "tone program" );
	PassTime::subBegin( PassTime::ToneQuads );
	if ( g.vkTone )
		prog->wwMirror.on = true;	// lane VKFRAME1 round 11: the Vulkan tone pass reads the values back from the mirror
	wwCellLightsUniforms( scene );	// the imagespace's uniforms (exposure, curve, grade, LUT, bloom)
	ts.at( "imagespace uniforms" );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.color );
	prog->uni1i( "hdrSrc", kSrcUnit );
	// lane TONEMAP1: the stencil sampler always gets its own unit (two sampler types on one unit fail the draw)
	if ( g.dsTex ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kStencilUnit ) );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.ds );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
	}
	prog->uni1i( "hdrStencil", kStencilUnit );
	prog->uni1i( "hdrStencilTest", 0 );
	{	// lane FOGGLOW1: the 8-bit view's write dithered (cell_hdr.frag modes 0 and 2; WW_CELL_DITHER=0: as before)
		const int dither = wwCellDitherSeed();
		prog->uni1i( "wwDitherOn", dither >= 0 ? 1 : 0 );
		prog->uni1i( "wwDitherSeed", std::max( dither, 0 ) );
	}

	prog->uni1i( "hdrBackdrop", kBackdropUnit );	// lane GLAREBLOW2: its own unit (one sampler type a unit), read in mode 3 only
	prog->uni1b( "hdrBackdropOn", false );
	/* lane CELLUNI5: from here to the fog bloom's Done the active unit is kSrcUnit (the quads draw on it, the VRS build
	 * ends on its own source unit, the same one), so the bloom passes take it instead of asking (red: they ask) */
	static_assert( WwPassUnit::VrsSrc == kSrcUnit, "the VRS build must end on the tone map's source unit" );
	const int quadsActive = sync && !wwCellUniRed() ? int( GL_TEXTURE0 + kSrcUnit ) : -1;
	wwCellFogBloomFinal( r, kFogBloomUnit, fogBloom, quadsActive );
	wwCellBloomFinal( r, kFoBloomUnit, quadsActive );	// the final combine's uniforms (off: cellIsFoBloomOn false)

	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	const bool sorted = blitErr == GL_NO_ERROR;
	// lane TONEMAP1: test 1 keeps the samples whose stencil (& 3) is ref, 2 the others; in the shader with the texture
	// WW_CELL_HDR_STEX_BREAK=1 (gates only): mode 1 keeps the wrong samples, so the picture gate must fail
	WW_SWITCH_STATIC( bool, stexBreak, qEnvironmentVariableIntValue( "WW_CELL_HDR_STEX_BREAK" ) == 1 );
	auto pick = [&]( int test, int ref ) {
		if ( stexBreak && ref == 2 )
			test = 2;
		if ( g.dsTex ) {
			prog->uni1i( "hdrStencilTest", test );
			prog->uni1i( "hdrStencilRef", ref );
		} else {
			fn->glStencilFunc( test == 1 ? GL_EQUAL : GL_NOTEQUAL, ref, 0x03 );
		}
	};
	fn->glStencilMask( 0 );
	if ( sorted && !g.dsTex ) {
		fn->glEnable( GL_STENCIL_TEST );
		fn->glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	} else {
		fn->glDisable( GL_STENCIL_TEST );
	}
	if ( sorted )
		pick( 1, 1 );	// a cell program or a cell effect wrote it last: the imagespace
	/* Mode 0 takes only pixels an opaque draw reached (GL_GREATER vs the far-plane quad), mode 2 the rest, so a cell
	 * effect over the sky is not laid over the backdrop as black. WW_CELL_SKYHOLE_RED=old: mode 0 everywhere. */
	WW_SWITCH_STATIC( bool, skyholeOld, wwEnv( "WW_CELL_SKYHOLE_RED" ).trimmed() == "old" );
	static bool skyholeSaid = false;
	if ( !skyholeSaid ) {
		skyholeSaid = true;
		qInfo().noquote() << "cell hdr: effects over the sky" << ( skyholeOld
			? "replace the backdrop (RED=old)" : "composite over the backdrop by their coverage (lane SKYHOLE1)" );
	}
	/* lane PERFFIX3 (item 2): with the backdrop drawn INTO the frame (WW_SKY_LINEAR) every sky pixel is cell light
	 * under whatever went over it, so mode 0 takes the far plane too: one tone map, one exposure, the bloom included */
	const bool skyIn = s.skyIn;
	static int skyInSaid = -1;
	if ( skyInSaid != int( skyIn ) ) {
		skyInSaid = int( skyIn );
		qInfo().noquote() << "cell hdr: the sky" << ( skyIn
			? "inside the linear frame (one tone map, one exposure: lane PERFFIX3)" : "in the view under the frame (display space)" );
	}
	const bool splitSky = sorted && !skyholeOld && !skyIn;
	/* lane VKFRAME1 round 11 (stage 1): modes 0, 2 and 1 on the present device into the view (vkpresent.cpp toneRun) from
	 * the uniforms just set; the fog bloom and every refusal: GL's quads, the reason in the route line. Lane VKBLOOM1: the
	 * Fusion Shaders glow (mode 3) and the measure in the same pass (cellbloom.cpp filled the job) */
	bool vkDrew = false;
	if ( g.vkTone ) {
		const char * glWhy = nullptr;
		std::uintptr_t fogKey = 0;	// lane VKFAR2: the fog bloom's shared R8 when the present device drew it
		unsigned fogTex = 0;
		if ( foBloom )
			glWhy = "the Fusion Shaders bloom ran on GL (mode 3 reads GL's chain)";
		else if ( fogBloom && !wwCellFogBloomVkTarget( fogKey, fogTex ) )
			glWhy = "the fog bloom drew on GL (its target is not shared)";
		else if ( !g.dsTex )
			glWhy = "no stencil texture";
		else if ( stexBreak || earlyRed )
			glWhy = "a gate switch (WW_CELL_HDR_STEX_BREAK / EARLY_RED)";
		else if ( !WwVkPresent::viewFbo() || s.prevDraw != GLint( WwVkPresent::viewFbo() ) )
			glWhy = "the frame is not drawn into the view";
		if ( !glWhy ) {
			auto toneI = [&]( const char * n ) {
				GLint v = 0;
				const int l = prog->uniLocation( n );
				if ( l >= 0 && !prog->wwMirror.get( l, WwCellUni::K1i, &v, 1 ) )
					fn->glGetUniformiv( prog->id, l, &v );
				return v;
			};
			auto toneF = [&]( const char * n, float * v, int cnt ) {
				const int l = prog->uniLocation( n );
				if ( l >= 0 && !prog->wwMirror.get( l, WwCellUni::K4f, v, cnt ) )
					fn->glGetUniformfv( prog->id, l, v );
			};
			WwVkPresent::ToneRun t;
			toneF( "cellIsCine", t.job.cineE, 3 );
			toneF( "cellIsE", &t.job.cineE[3], 1 );
			toneF( "cellIsTint", t.job.tint, 4 );
			toneF( "cellIsWbD", t.job.wbExposure, 3 );
			toneF( "cellIsExposure", &t.job.wbExposure[3], 1 );
			toneF( "cellIsBloomRect", t.job.bloomRect, 4 );
			toneF( "cellIsAdapted", &t.job.fo[3], 1 );
			int flags = toneI( "cellIsRed" ) & 15;
			if ( toneI( "cellIsVanCurve" ) )
				flags |= 1 << 4;
			if ( toneI( "cellIsLutOn" ) )
				flags |= 1 << 5;
			if ( toneI( "cellIsBloomOn" ) )
				flags |= 1 << 6;
			if ( toneI( "cellOn" ) && toneI( "cellIsOn" ) )
				flags |= 1 << 10;
			if ( fogBloom ) {	// lane VKFAR2: the pass reads the shared target per sample (red: it ignores it)
				flags |= 1 << 9;
				t.fogKey = fogKey;
				t.fogTex = fogTex;
				WW_SWITCH_STATIC( int, fogRedVk, qEnvironmentVariableIntValue( "WW_VKVIEW_TONE_FOGBLOOM_RED" ) );
				t.fogRed = fogRedVk;
			}
			// lane VKBLOOM1: the bloom's chain and mode 3 in this pass (11: over the backdrop, unless the sky red adds it)
			if ( wwCellBloomPresent() ) {
				WW_SWITCH_STATIC( bool, skyAddVk, wwEnv( "WW_CELL_BLOOM_SKY_RED" ).trimmed() == "add" );
				flags |= 1 << 7;
				if ( !skyAddVk )
					flags |= 1 << 11;
				t.bloom = &wwCellBloomPresentJob();
				wwCellBloomPresentWeights( t.job.fo[0], t.job.fo[1], t.job.fo[2] );
			}
			if ( isGpus()[r].vkToneAsk ) {
				t.measQw = std::max( 1, s.w >> 2 );
				t.measQh = std::max( 1, s.h >> 2 );
			}
			t.job.ints[0] = flags;
			const int dither = wwCellDitherSeed();
			t.job.ints[1] = dither >= 0 ? 1 : 0;
			t.job.ints[2] = std::max( dither, 0 );
			t.splitSky = splitSky;
			t.sorted = sorted;
			const WwCellToneInputs & ti = wwCellToneInputs();
			t.lut = ti.lut;
			t.lutGen = ti.lutGen;
			t.measure = ti.measure;
			t.measureW = ti.mw;
			t.measureH = ti.mh;
			t.measureGen = ti.measureGen;
			if ( sync )
				std::memcpy( t.vp, sn.vp, sizeof t.vp );
			else
				fn->glGetIntegerv( GL_VIEWPORT, t.vp );
			t.drawFb = GLuint( s.prevDraw );
			t.readFb = GLuint( s.prevRead );
			std::string runWhy;
			vkDrew = WwVkPresent::toneRun( t, runWhy );	// a refusal is counted there with its reason
		} else {
			WwVkPresent::toneOnGl( glWhy );
		}
	}
	if ( !vkDrew ) {
	if ( splitSky ) {
		fn->glEnable( GL_DEPTH_TEST );
		fn->glDepthFunc( GL_GREATER );	// an opaque draw's depth is nearer than the quad's 1.0
	}
	prog->uni1i( "hdrMode", 0 );
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	if ( splitSky ) {
		fn->glDepthFunc( GL_LEQUAL );	// the depth still at the far plane: only effects (or nothing) drew there
		fn->glEnable( GL_BLEND );
		fn->glBlendFunc( GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
		prog->uni1i( "hdrMode", 2 );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		fn->glDisable( GL_BLEND );
		fn->glDisable( GL_DEPTH_TEST );
		fn->glDepthFunc( GLenum( prevDepthFunc ) );
	}
	if ( sorted ) {
		pick( 1, 2 );	// any other program: its value as written
		prog->uni1i( "hdrMode", 1 );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	}
	}	// !vkDrew (the GL quads above keep their indent: one diff hunk)
	/* The Fusion Shaders glow over the pixels mode 0 did not take, added in display space as the tone-mapped difference the
	 * bloom makes (cell_hdr.frag mode 3): only cell-lit pixels are light here. */
	if ( foBloom && sorted ) {
		// lane GLAREBLOW2: the view as mode 3 finds it (modes 0-2 drawn), so the glow follows the curve there
		WW_SWITCH_STATIC( bool, skyAdd, wwEnv( "WW_CELL_BLOOM_SKY_RED" ).trimmed() == "add" );
		static int skySaid = -1;
		if ( skySaid != int( skyAdd ) ) {
			skySaid = int( skyAdd );
			qInfo().noquote() << "cell hdr: the Fusion Shaders glow over the sky" << ( skyAdd
				? "added from black (RED add)" : "at the backdrop's place on the curve (lane GLAREBLOW2)" );
		}
		GLint backdropPrev = 0;
		const GLuint backdrop = skyAdd ? 0 : backdropCopy( r, s.prevDraw, s.prevRead, s.w, s.h, backdropPrev );
		prog->uni1b( "hdrBackdropOn", backdrop != 0 );
		fn->glEnable( GL_BLEND );
		fn->glBlendFunc( GL_ONE, GL_ONE );
		prog->uni1i( "hdrMode", 3 );
		pick( 2, 1 );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		if ( splitSky ) {	// the 1s at the far plane: mode 2's pixels
			pick( 1, 1 );
			fn->glEnable( GL_DEPTH_TEST );
			fn->glDepthFunc( GL_LEQUAL );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			fn->glDisable( GL_DEPTH_TEST );
			fn->glDepthFunc( GLenum( prevDepthFunc ) );
		}
		fn->glDisable( GL_BLEND );
		if ( !skyAdd ) {	// lane GLAREBLOW2: the unit's 2D texture as it was before the copy
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kBackdropUnit ) );
			fn->glBindTexture( GL_TEXTURE_2D, GLuint( backdropPrev ) );
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
		}
	}
	r->stopProgram();
	wwCellBloomDone( r, kFoBloomUnit, quadsActive );
	if ( g.dsTex ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kStencilUnit ) );
		fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kSrcUnit ) );
	}
	PassTime::subEnd( PassTime::ToneQuads );
	ts.at( "tone quads" );
	// lane VRS1: the next frame's shading rate images from this picture (returns at once while the row is off)
	if ( !sync && wwCellVrsWanted() )
		fn->glGetIntegerv( GL_VIEWPORT, sn.vp );
	wwCellVrsBuild( scene, s.prevDraw, s.prevRead, s.w, s.h, sn.vp );
	ts.at( "shading rate build" );
	wwCellFogBloomDone( r, kFogBloomUnit, quadsActive );

	fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
	fn->glActiveTexture( GLenum( prevActive ) );
	fn->glStencilMask( 0xFF );
	fn->glStencilFunc( GL_ALWAYS, 0, 0xFF );
	if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST ); else fn->glDisable( GL_STENCIL_TEST );
	if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
	fn->glBlendFuncSeparate( GLenum( prevBlend[0] ), GLenum( prevBlend[1] ), GLenum( prevBlend[2] ), GLenum( prevBlend[3] ) );
	if ( wasBlend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
	if ( wasCull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
	if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	fn->glDepthMask( depthMask );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( s.prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( s.prevRead ) );
	{	// lane VKBLOOM1: the measure asked of the tone pass: taken next frame, or GL's quarter draw now (the pass did not run it)
		IsMeasureGpu & mg = isGpus()[r];
		if ( mg.vkToneAsk ) {
			mg.vkToneAsk = false;
			PassTime::subBegin( PassTime::ToneMeasure );
			const bool ran = vkDrew && WwVkPresent::toneMeasureRan();
			static int saidRan = -1;
			if ( saidRan != int( ran ) ) {
				saidRan = int( ran );
				std::fprintf( stderr, "tone map measure: %s (VKBLOOM1)\n", ran ? "in the tone pass on the present device "
					"(measure_q.hlsl), read a frame late" : "GL's quarter draw after the tone (the tone pass did not run it)" );
			}
			if ( ran ) {
				mg.vkTone = true;
				mg.doc = scene->nifModel;
				mg.qw = std::max( 1, s.w >> 2 );
				mg.qh = std::max( 1, s.h >> 2 );
				isServed().insert( scene->nifModel, true );
			} else {
				isMeasureFrame( scene, g, s.w, s.h, s.samples, s.prevDraw, s.prevRead, nullptr, false );
			}
			PassTime::subEnd( PassTime::ToneMeasure );
		}
	}
	// lane TONEMAP1 / SYNC1: which stencil path and which query regime ran (the gates read these words)
	const QString lane = QStringLiteral( " [stencil %1, sync %2]" ).arg( g.dsTex ? QStringLiteral( "in shader" ) : QStringLiteral( "blit" ),
		sync ? QStringLiteral( "cached" ) : QStringLiteral( "red" ) );
	note( s, sorted ? QStringLiteral( "linear frame %1x%2, %3 sample(s), one tone map" ).arg( s.w ).arg( s.h ).arg( s.samples ) + lane
		: QStringLiteral( "linear frame %1x%2, %3 sample(s), one tone map over every pixel (depth / stencil blit refused, GL error %4)" )
			.arg( s.w ).arg( s.h ).arg( s.samples ).arg( blitErr ) );
	ts.at( "restore and note" );
}

std::uintptr_t wwCellHdrColorNativeKey()
{
	return WwVkPresent::toneFrameIsNative() ? WwVkPresent::toneFrameColorKey() : 0;
}

std::uintptr_t wwCellHdrDepthNativeKey()
{
	return WwVkPresent::toneFrameIsNative() ? WwVkPresent::toneFrameDsKey() : 0;
}
