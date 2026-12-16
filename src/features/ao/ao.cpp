// lane MODULES1: the screen AO module (the depth+normal pass, its targets, the AO methods), moved from
// src/gl/celllights.cpp unchanged. The screen GI half pass and the light spheres ride along until their module moves.
#include "gl/celllights.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "features/lights/cellclustergl.h"
#include "gl/alphabgsm.h"	// the side passes' alpha-test census
#include "features/reflections/cellssr.h"
#include "features/air/cellvolair.h"
#include "features/shadows/shadowset.h"
#include "gl/glnode.h"
#include "gl/glscene.h"
#include "gl/glshape.h"
#include "gl/glproperty.h"	// lane GAPFIX1: alpha-tested cube casters read the base map
#include "gl/renderer.h"
#include "features/exposure/cellhdr.h"
#include "features/post/cellbloom.h"	// lane BLOOM1b
#include "features/ao/cellaodecalgl.h"	// lane AODECAL1
#include "features/ao/cellaomethod.h"
#include "features/near/cellcull.h"	// wwCellDecalMappedHas
#include "features/near/cellgpucull.h"	// MODULES1 part 19: GpuDrivenB::cameraWalk
#include "features/shared/cellpasstime.h"	// sub-stage timers
#include "features/near/celldrawstate.h"
#include "gl/lookdevstage.h"
#include "features/water/cellwater.h"	// water casts no cube shadow
#include "features/water/cellunderwater.h"	// the WATR INAM imagespace under water
#include "features/water/esmwater.h"
#include "features/gi/cellwatergi.h"	// water reads no probe GI
#include "features/lights/celllampshadow.h"	// lane LAMPSHADOW1
#include "features/lights/cubefacecull.h"	// lane PERFFIX2 b: a caster draws only into the cube faces it can reach
#include "features/lights/lampslice.h"	// lane PERFFIX2 b: the lamp store's first stores spread over frames
#include "gl/celllooks.h"	// lane GAPLOOK1
#include "features/post/celllensflare.h"	// lane LIGHTS3 (LENSFLARE1): its echo
#include "features/lights/cellfxlit.h"	// lane LIGHTS4: a placement's emittance colour
#include "gamemanager.h"	// lane SUNCELL1: the weather imagespace's LUT
#include "features/weather/esmweather.h"	// lane WEATHERBLEND2: wwLutBlendN
#include "features/gi/probealbedo.h"	// lane LIGHTS5 (GOBO1): a spot's pattern
#include "recx.h"	// lane LIGHTS5 (FOGSCALE1): fog.scale
#include "features/lights/cellnifxlights.h"	// lane NIFXLIGHT1: a fixture mesh's .nifx lights
#include "features/gi/rtddgicell.h"	// lane RTXGI1 M2: the ray-traced GI volume's read (rtddgiCellUniforms)
#include "gl/celluniprof.h"	// lane PERFFIX1: WW_CELL_UNI_PROF
#include "features/shared/glstatememo.h"	// lane EMPTY240 R11-2: the obscurance pass's state reads and target checks kept
#include "gl/cellunirec.h"	// lane PERFFIX1: the cell-uniform class record
#include "features/vkframe/vkpresent.h"	// lane VKLIGHT1: the AO stages on the present device
#include "features/vkframe/vkvolmask.h"	// lane VKAO4: the GI volume mask on the present device
#include "features/vkframe/vkrtbuf.h"	// lane VKBUF2: cellGiHalf / cellGiHalfKey on the present device by name
#include <cstring>

extern bool wwVkCellRenderGbuf( Scene * scene, std::uintptr_t gbufKey, std::uintptr_t gbufDepthKey, int w, int h, std::string & why );

static WwCellAoNativeKeys g_aoNatKeys;
static const void * g_aoNatDoc = nullptr;
#include "features/clouds/cloudvol.h"	// lane LIGHTNING2: a storm's flash on the exterior ambient (wwLightningGround)
#include "cellworldanim.h"	// lane NIFXLIGHT3: the world clock a .nifx light's dimmer follows
#include "features/sky/atmosphere.h"	// lane FIX1101A (atmo): wwAtmoWbGain, the test white balance
#include "features/sky/cellsunlit.h"	// lane INTSKY1: the sunlit interior rule
#include "features/lights/cellflickclock.h"	// lane PERFFIX2 a: the flicker's phase on the world clock
#include <QDateTime>
#include <QDir>	// lane INTSKY1: the Cells file in the census
#include <QJsonValue>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSettings>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "gl/cellunits.h"
#include "gl/celluniform.h"	// lane CELLUNI1
#include <QOpenGLContext>
#include <cstring>
#include <map>
#include <vector>
#include <unordered_map>	// lane PERFFIX1: the cell-uniform class records
#include "gl/cellgrass.h"	// RESUME 15: a grass or tree-wind shape's vertex key (wwCellGrassIs)
#include "features/far-lod/cellfarlod.h"	// MODULES1: the far sway's clock before the depth pre-pass

quint64 wwGlPaintCount();	// glview.cpp
quint64 wwBoneUploadHash();	// glcontext.cpp: RESUME 15, the last skinning upload's contents

// RESUME 15: a projection's bytes, hashed (FNV-1a)
static quint64 aoBytesHash( quint64 h, const void * p, size_t n )
{
	const unsigned char * b = static_cast<const unsigned char *>( p );
	for ( size_t i = 0; i < n; i++ ) {
		h ^= b[i];
		h *= 1099511628211ull;
	}
	return h;
}

static quint64 aoMatHash( const FloatVector4 * m )
{
	return aoBytesHash( 1469598103934665603ull, &m[0][0], sizeof( FloatVector4 ) * 4 );
}
bool wwCellLitProbePicture();	// celllights.cpp: a probe picture (WW_CELL_LIT_PROBE) is drawn

namespace
{

constexpr int kAoUnit = WwCellUnit::Ao;			// the obscurance (sampler2D, half the view); 9 on a GPU with only 16 units
constexpr int kAoAngles = 8;		// a still view's mean over the game's per-frame angle in [0, pi)
constexpr float kAoRadius = 108.2f, kAoBias = 0.6f, kAoIntensity = 7.1f;	// the game's INI defaults, game units

struct AoState
{
	bool loaded = false;
	quint64 liveGen = 0;	// lane TESTDRIVER1: the switch generation last read
	bool on = true;			// WW_CELL_AO=0: none computed
	bool pinned = false;	// the AO row (WW/CellAo); the pin wins
	int red = 0;			// 1 off (computed, not applied), 2 radius (halved), 4 noblur, 8 noreset
	QString dump;			// WW_CELL_AO_DUMP
	int method = WwAoVanilla;	// lane SSAO2: WW_CELL_AO_METHOD (pin) or WW/CellAoMethod
	bool methodPinned = false;
	int methodRed = 0;		// WW_CELL_AO_METHOD_RED: 1 vanilla (the method runs, vanilla's term bound), 2 raw (no denoise)
	bool ssrRedOld = false;	// WW_CELL_AO_SSR_RED=old: AO off leaves the reflections no opaque pass (the old coupling)
	int quality = WwAoTierUltra;	// WW_CELL_AO_QUALITY (pin) or WW/CellAoQuality, the presets' tier
	bool qualityPinned = false;
	bool qualityRedOld = false;	// WW_CELL_AO_QUALITY_RED=old: every tier draws as before the tiers (8 angles, 9 x 3)
	bool pass = false;		// the opaque pass is drawing
	bool prepassGeom = true;	// MODULES1 (RESUME 16): the RGBA32F geometry pass, the main pass LEQUAL (the default); red prepass / zwin: the depth pre-pass
	bool prepass = false;		// MODULES1: this pass is the multisampled depth pre-pass (no colour target)
	bool equal = false;			// MODULES1: the main pass draws the pre-pass's draws with depth func EQUAL, writes off
	bool eqSet = false;			// the last main-pass draw was set EQUAL
	quint64 preFrame = ~quint64( 0 );	// the paint the pre-pass ran in
	std::unordered_map<const void *, quint64> preKey;	// the shapes whose depth it wrote, each with its vertex key
	int eqDraws = 0, eqMiss = 0;	// the main pass's EQUAL draws; its opaque cell-lit draws the pre-pass did not hold
	int eqLequal = 0;		// RESUME 15: held draws whose vertex key changed (aoVertexKey): LEQUAL, depth writes on
	// RESUME 15: a shape whose key changed -> the paint it changed in. Its stale pre-pass depth can still hide its LEQUAL
	// draw (tools/sway_offline.py: the fallback alone leaves holes), so the pre-pass leaves it out for kAoSkipPaints paints
	std::unordered_map<const void *, quint64> preSkip;
	int preSkipped = 0;		// the pre-pass draws left out this paint
	bool zwin = false;		// RESUME 15: WW_CELL_AO_PREPASS_RED=zwin: the pre-pass, stage 5 from the window depth (part 14)
	bool zlin = false;		// RESUME 15: this pre-pass writes linear view depth (R32F) for stage 5
	quint64 preProj = 0;	// RESUME 15: the pre-pass's projection; under another the main pass draws LEQUAL
	int projSame = -1;		// the main pass's projection is the pre-pass's (-1: not read yet this pass)
	QString preNote = QStringLiteral( "none yet" );
	QString last = QStringLiteral( "none yet" );
};

AoState & ao()
{
	static AoState a;
	// lane TESTDRIVER1: a live set of these switches re-reads them (pins and or-ed reds back to their defaults first)
	if ( !a.loaded || wwSwitchMovedFor( a.liveGen, { "WW_CELL_AO" } ) ) {
		a.loaded = true;
		a.liveGen = wwSwitchGen();
		const QByteArray aoPin = wwEnv( "WW_CELL_AO" ).trimmed();
		a.pinned = !aoPin.isEmpty();
		a.on = a.pinned ? aoPin != "0" : QSettings().value( QStringLiteral( "WW/CellAo" ), true ).toBool();
		const QByteArray red = wwEnv( "WW_CELL_AO_RED" ).trimmed();
		a.red = red == "off" ? 1 : red == "radius" ? 2 : red == "noblur" ? 4 : red == "noreset" ? 8 : 0;
		a.dump = QString::fromLocal8Bit( wwEnv( "WW_CELL_AO_DUMP" ) );
		const QByteArray mPin = wwEnv( "WW_CELL_AO_METHOD" ).trimmed().toLower();
		const int pinned = wwAoMethodParse( mPin.constData() );
		a.methodPinned = pinned >= 0;
		a.method = pinned >= 0 ? pinned : std::max( 0, wwAoMethodParse( QSettings().value( QStringLiteral( "WW/CellAoMethod" ),
			QStringLiteral( "vanilla" ) ).toString().toLatin1().constData() ) );
		const QByteArray mRed = wwEnv( "WW_CELL_AO_METHOD_RED" ).trimmed();
		a.methodRed = mRed == "vanilla" ? 1 : mRed == "raw" ? 2 : 0;
		a.ssrRedOld = wwEnv( "WW_CELL_AO_SSR_RED" ).trimmed() == "old";
		const QByteArray qPin = wwEnv( "WW_CELL_AO_QUALITY" ).trimmed().toLower();
		const int qp = wwAoTierParse( qPin.constData() );
		a.qualityPinned = qp >= 0;
		a.quality = qp >= 0 ? qp : std::clamp( QSettings().value( QStringLiteral( "WW/CellAoQuality" ), int( WwAoTierUltra ) ).toInt(),
			0, WwAoTierCount - 1 );
		a.qualityRedOld = wwEnv( "WW_CELL_AO_QUALITY_RED" ).trimmed() == "old";
		/* RESUME 16 (run28: the main pass over the pre-pass's depth cost 2x the geometry pass's whole frame, Museum
		 * 140.9 vs 86.5 ms, Memory Den 63.6 vs 26.9): the geometry pass is the default again */
		const QByteArray pre = wwEnv( "WW_CELL_AO_PREPASS_RED" ).trimmed();
		a.zwin = pre == "zwin";	// RESUME 15
		a.prepassGeom = pre != "prepass" && !a.zwin;	// MODULES1
	}
	return a;
}

struct AoTarget
{
	GLuint tex = 0, fbo = 0;
	int w = 0, h = 0;
};

struct AoGpu
{
	AoTarget gbuf;			// full size: view normal + linear depth (RGBA32F), with a depth-stencil buffer
	GLuint gbufDepth = 0;
	GLenum gbufFmt = 0;		// MODULES1: its format (the pre-pass's while the pre-pass feeds it)
	GLuint gbufDepthTex = 0;	// lane VKAO3: its shared twin while the view is on Vulkan (depthShare), attached instead of it
	int gbufDepthTexW = 0, gbufDepthTexH = 0, gbufDepthNoW = 0, gbufDepthNoH = 0;	// its shape; a shape the share refused
	GLenum gbufDepthTexFmt = 0, gbufDepthNoFmt = 0;
	std::shared_ptr<char> gbufDepthKey;	// its sharedTarget key (a stable address: the AoGpu moves with its hash)
	bool gbufShared = false;	// lane VKFLIGHT6: gbuf.tex is a shared RGBA32F of the present device (gbufShare)
	int gbufNoW = 0, gbufNoH = 0;	// a size the share refused
	std::shared_ptr<char> gbufKey;	// its sharedTarget key
	GLuint preFbo = 0, preDs = 0;	// MODULES1: the depth pre-pass, multisampled as the linear frame
	int preW = 0, preH = 0, preS = 0;
	GLenum preFmt = 0;
	AoTarget zres;			// MODULES1: its single-sample resolve (a depth-stencil texture, sample 0)
	GLenum zresFmt = 0;
	GLuint preZ = 0;		// RESUME 15: the pre-pass's linear view depth, multisampled as its depth (none: zlin itself)
	int preZW = 0, preZH = 0, preZS = -1;
	GLenum preZFmt = 0;
	AoTarget zlin;			// its sample 0 (R32F, game units, 0 = nothing drawn): stage 5's input
	AoTarget mip[5];		// 1..4: the min-of-2x2 depth (R32F)
	AoTarget raw, across, fin;	// half size: (A, key) RG32F, then the blurs; fin R32F, bilinear
	AoTarget xz[5], xa, xb, xe;	// lane SSAO2, full size: the working depth mips (R32F), the term ping-pong (R8), XeGTAO's (term, edges)
	GLuint aoTex = 0;		// lane SSAO2: the term the cell programs read this frame (fin, xa or xb)
	const void * doc = nullptr;
	bool ready = false;		// the opaque pass + depth pyramid of this frame (the shared g-buffer: SSR, the AO decal)
	bool aoReady = false;	// and the obscurance computed from it (false while the AO row is off)
	int unit = -1;
	GLuint decal = 0;		// this frame's AO decal target (0: none)
	int decalUnit = -1;		// WwCellUnit::AoDecal, or -1 on a GPU without it (lane VOLAIR1: was 20, under the far slots)
	AoTarget giHalf;		// lane PERF1: the screen GI (RGBA32F), its key on the same FBO's attachment 1
	GLuint giKey = 0;
	int giKeyW = 0, giKeyH = 0;
	int giStep = 2;			// 2 half resolution, 1 full
	bool giReady = false;	// this frame's screen GI
	bool giShared = false;	// lane VKWATER3: giHalf.tex and giKey are shared targets of the present device (giShare)
	std::shared_ptr<char> giHalfVk, giKeyVk;	// lane VKBUF2: their sharedTarget keys (a stable address: the AoGpu moves with its hash)
	bool volOn = false;		// this frame's volumes' mask was drawn
	AoTarget volMask;		// lane PERF1: full size, the pixel's interior volume's room + 1 (R32F; 0 none)
	bool volShared = false;	// lane VKAO4: volMask.tex is a shared target of the present device (volShare)
	int volNoW = 0, volNoH = 0;	// a size the share refused
	std::shared_ptr<char> volKey;	// its sharedTarget key (a stable address: the AoGpu moves with its hash)
	GLuint volBuf = 0, volTex = 0, volVao = 0;	// the shapes, 3 RGBA32F texels each (a buffer texture)
	std::vector<float> volData;	// what volBuf holds
	bool giUnits = false;	// the GPU has WwCellUnit::GiHalfKey
	// lane EMPTY240 R11-2: the targets' shapes that passed their status checks (0: ask), the depth buffer's size and owner
	quint64 preOkKey = 0, gbufOkKey = 0;
	int gbufDepthW = 0, gbufDepthH = 0;
	GLuint gbufDepthOn = 0;	// the g-buffer FBO the depth buffer is attached to
	WwGlMemo<GLint, 11> entry;	// the active unit, the masks and the five enables at the pass's start
};

QHash<const void *, AoGpu> & aoGpus()
{
	static QHash<const void *, AoGpu> g;
	return g;
}

/* lane VKAO3: while the view is on Vulkan (red WW_VKVIEW_AODEPTH_RED=1) the opaque pass's depth-stencil is a shared texture
 * of the present device (D24S8, or the pre-pass's D32F_S8), so the AO decals' route (vkaodecal.inc) uses it in place; every
 * attach of it goes through depthAttach. The view off (or a refusal): gbufDepth, the renderbuffer, as before */
bool depthShare( AoGpu & g, int W, int H, GLenum fmt )
{
	if ( !g.gbufDepthKey )
		g.gbufDepthKey = std::make_shared<char>( 0 );
	const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( g.gbufDepthKey.get() );
	const bool want = WwVkPresent::shareWanted( "WW_VKVIEW_AODEPTH_RED" ) && ( fmt == GL_DEPTH24_STENCIL8 || fmt == GL_DEPTH32F_STENCIL8 );
	if ( g.gbufDepthTex && ( !want || !WwVkPresent::sharedTargetIs( key, g.gbufDepthTex ) || g.gbufDepthTexW != W
		|| g.gbufDepthTexH != H || g.gbufDepthTexFmt != fmt ) ) {
		WwVkPresent::sharedTargetDrop( key );	// the present device's name: dropped there, not deleted here
		g.gbufDepthTex = 0;
		g.gbufDepthOn = 0;
		g.gbufOkKey = 0;
	}
	if ( !want )
		g.gbufDepthNoW = g.gbufDepthNoH = 0;
	if ( !want || g.gbufDepthTex )
		return g.gbufDepthTex != 0;
	if ( g.gbufDepthNoW == W && g.gbufDepthNoH == H && g.gbufDepthNoFmt == fmt )
		return false;
	unsigned t = 0;
	std::string why;
	if ( !WwVkPresent::sharedTarget( key, 0, W, H, 1, fmt, t, why ) || !t ) {
		WwVkPresent::sharedTargetDrop( key );
		g.gbufDepthNoW = W;
		g.gbufDepthNoH = H;
		g.gbufDepthNoFmt = fmt;
		qInfo().noquote() << "vk aodepth: the opaque depth stays GL's renderbuffer (" << QString::fromStdString( why ) << ")";
		return false;
	}
	g.gbufDepthTex = t;
	g.gbufDepthTexW = W;
	g.gbufDepthTexH = H;
	g.gbufDepthTexFmt = fmt;
	g.gbufDepthOn = 0;
	g.gbufOkKey = 0;
	return true;
}

/* lane VKFLIGHT6: while the view is on Vulkan (red WW_VKVIEW_AOGBUF_RED=1) the g-buffer's colour (view normal + linear depth,
 * RGBA32F) is a shared texture of the present device beside the shared depth (depthShare), so the obscurance pass's draws
 * (probe 20) take the object twins (objBlFrameRead takes shared targets only). The view off (or a refusal): aoAlloc's own
 * texture, as before */
bool gbufShare( NifSkopeOpenGLContext::GLFunctions * fn, AoGpu & g, int W, int H, bool depthTex )
{
	if ( !g.gbufKey )
		g.gbufKey = std::make_shared<char>( 0 );
	const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( g.gbufKey.get() );
	const bool want = depthTex && WwVkPresent::shareWanted( "WW_VKVIEW_AOGBUF_RED" );
	if ( g.gbufShared && ( !want || !WwVkPresent::sharedTargetIs( key, g.gbuf.tex ) || g.gbuf.w != W || g.gbuf.h != H ) ) {
		WwVkPresent::sharedTargetDrop( key );	// the present device's name: dropped there, not deleted here
		g.gbuf.tex = 0;	// aoAlloc makes GL's own again and attaches it
		g.gbuf.w = g.gbuf.h = 0;
		g.gbufShared = false;
		g.gbufOkKey = 0;
	}
	if ( !want )
		g.gbufNoW = g.gbufNoH = 0;
	if ( !want || g.gbufShared || ( g.gbufNoW == W && g.gbufNoH == H ) )
		return g.gbufShared;
	unsigned t = 0;
	std::string why;
	if ( !WwVkPresent::sharedTarget( key, 0, W, H, 1, GL_RGBA32F, t, why ) || !t ) {
		WwVkPresent::sharedTargetDrop( key );
		g.gbufNoW = W;
		g.gbufNoH = H;
		qInfo().noquote() << "vk aogbuf: the g-buffer stays GL's texture (" << QString::fromStdString( why ) << ")";
		return false;
	}
	if ( g.gbuf.tex )
		fn->glDeleteTextures( 1, &g.gbuf.tex );
	fn->glBindTexture( GL_TEXTURE_2D, t );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	if ( !g.gbuf.fbo )
		fn->glGenFramebuffers( 1, &g.gbuf.fbo );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.gbuf.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0 );
	g.gbuf.tex = t;
	g.gbuf.w = W;
	g.gbuf.h = H;
	g.gbufShared = true;
	g.gbufOkKey = 0;
	return true;
}

void depthAttach( NifSkopeOpenGLContext::GLFunctions * fn, GLenum fb, const AoGpu & g )
{
	if ( g.gbufDepthTex )
		fn->glFramebufferTexture2D( fb, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, g.gbufDepthTex, 0 );
	else
		fn->glFramebufferRenderbuffer( fb, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g.gbufDepth );
}

void aoAlloc( NifSkopeOpenGLContext::GLFunctions * fn, AoTarget & t, int w, int h, GLenum ifmt, GLenum fmt, bool linear )
{
	if ( t.tex && t.w == w && t.h == h )
		return;
	if ( !t.tex )
		fn->glGenTextures( 1, &t.tex );
	if ( !t.fbo )	// lane VKWATER3: kept when a shared texture went (giShare)
		fn->glGenFramebuffers( 1, &t.fbo );
	fn->glBindTexture( GL_TEXTURE_2D, t.tex );
	fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( ifmt ), w, h, 0, fmt, GL_FLOAT, nullptr );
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

bool aoIsCellProgram( const NifSkopeOpenGLContext::Program * p )
{
	return p && ( wwIsCellProgramName( p->name ) || wwIsCellDecalProgramName( p->name ) );	// a decal reads it too
}

/* Resolve the units whether or not the pass runs: unresolved, a cell-lit draw would bind texture 0 on unit 0
 * (BaseMap) and lose its albedo. */
void aoUnits( NifSkopeOpenGLContext::GLFunctions * fn, AoGpu & g )
{
	if ( g.unit >= 0 )
		return;
	GLint units = 0;
	fn->glGetIntegerv( GL_MAX_TEXTURE_IMAGE_UNITS, &units );
	g.unit = units > kAoUnit ? kAoUnit : 9;
	g.decalUnit = units > WwCellUnit::AoDecal ? WwCellUnit::AoDecal : -1;
	g.giUnits = units > WwCellUnit::GiHalfKey;
}

//! lane PERF1: the half-res GI's telemetry line, printed when it changes
void giEcho( const QString & line )
{
	static QString last;
	if ( line == last )
		return;
	last = line;
	std::fprintf( stderr, "cell gi rate: %s\n", qPrintable( line ) );
}

/* lane VKAO4: while the view is on Vulkan (red WW_VKVIEW_VOLMASK_RED=1) the volume mask is a shared R32F of the present
 * device, so its route (vkvolmask.inc) draws it in place. The view off (or a refusal): aoAlloc's own texture, as before */
bool volShare( NifSkopeOpenGLContext::GLFunctions * fn, AoGpu & g, int W, int H, bool want, std::string & why )
{
	if ( !g.volKey )
		g.volKey = std::make_shared<char>( 0 );
	const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( g.volKey.get() );
	if ( g.volShared && ( !want || !WwVkPresent::sharedTargetIs( key, g.volMask.tex ) || g.volMask.w != W || g.volMask.h != H ) ) {
		WwVkPresent::sharedTargetDrop( key );	// the present device's name: dropped there, not deleted here
		g.volMask.tex = 0;
		g.volMask.w = g.volMask.h = 0;
		g.volShared = false;
	}
	if ( !want )
		g.volNoW = g.volNoH = 0;
	if ( !want || g.volShared )
		return g.volShared;
	if ( g.volNoW == W && g.volNoH == H ) {
		why = "the volume mask's share was refused at this size";
		return false;
	}
	unsigned t = 0;
	std::string no;
	if ( !WwVkPresent::sharedTarget( key, 0, W, H, 1, GL_R32F, t, no ) || !t ) {
		WwVkPresent::sharedTargetDrop( key );
		g.volNoW = W;
		g.volNoH = H;
		why = "the volume mask's share failed: " + no;
		return false;
	}
	if ( g.volMask.tex )
		fn->glDeleteTextures( 1, &g.volMask.tex );
	fn->glBindTexture( GL_TEXTURE_2D, t );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	if ( !g.volMask.fbo )
		fn->glGenFramebuffers( 1, &g.volMask.fbo );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.volMask.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0 );
	g.volMask.tex = t;
	g.volMask.w = W;
	g.volMask.h = H;
	g.volShared = true;
	return true;
}

// lane VKAO4: the `vk volmask:` line (on GL: when its reason changes; on Vulkan: the counters every 5 s)
void volSay( bool onVk, const std::string & glWhy )
{
	static std::string said;
	static QElapsedTimer at;
	if ( !onVk ) {
		const std::string line = "vk volmask: on GL (" + glWhy + ")";
		if ( line != said ) {
			said = line;
			std::fprintf( stderr, "%s\n", line.c_str() );
		}
		return;
	}
	if ( at.isValid() && at.elapsed() < 5000 && said.rfind( "vk volmask: on V", 0 ) == 0 )
		return;
	at.start();
	const WwVkPresent::VolMaskStat st = WwVkPresent::takeVolMaskStat();
	char b[640];
	std::snprintf( b, sizeof( b ), "vk volmask: on Vulkan %d runs (%d draws, %d shapes, %d twin copies, %d pipelines in %.1f ms; "
		"drawing thread %.3f ms, max %.3f; fails %d%s%s; on GL %d%s%s)", st.runs, st.draws, st.shapes, st.twinCopies, st.pipelines,
		st.buildMs, st.runs > 0 ? st.cpuMs / st.runs : 0.0, st.maxMs, st.fails, st.failWhy.empty() ? "" : ": ", st.failWhy.c_str(),
		st.gl, st.glWhy.empty() ? "" : ": ", st.glWhy.c_str() );
	said = b;
	std::fprintf( stderr, "%s\n", b );
}

/* lane PERF1: the GI volume mask (the Division deck's D4: the volumes drawn into the stencil). Each interior shape's
 * hull, grown by the bias, back faces only, depth-tested against the shared opaque pass (a hull wholly in front of the
 * surface draws nothing); cell_givol.frag tests the surface's point a bias in front against the shape and writes its
 * room + 1, blended by max. The outdoors draws nothing (0). False: no mask this frame. */
bool giVolMaskPass( Scene * scene, AoGpu & g, const WwCellGi * G, int W, int H, float p00, float p11 )
{
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	const int n = G ? int( G->volShapes.size() / 12 ) : 0;
	if ( n <= 0 || !g.gbufDepth )
		return false;
	if ( !g.volBuf ) {
		fn->glGenBuffers( 1, &g.volBuf );
		fn->glGenTextures( 1, &g.volTex );
		fn->glGenVertexArrays( 1, &g.volVao );
		g.volData.clear();
	}
	if ( g.volData != G->volShapes ) {
		fn->glBindBuffer( GL_TEXTURE_BUFFER, g.volBuf );
		fn->glBufferData( GL_TEXTURE_BUFFER, GLsizeiptr( G->volShapes.size() * sizeof( float ) ), G->volShapes.data(), GL_STATIC_DRAW );
		fn->glBindBuffer( GL_TEXTURE_BUFFER, 0 );
		g.volData = G->volShapes;
	}
	/* lane VKAO4: behind WW_VKVIEW=1 (red WW_VKVIEW_VOLMASK_RED=1: GL) the pass runs on the present device (vkvolmask.inc)
	 * into the shared mask, on the AO pass's shared depth; every refusal is named in the `vk volmask:` line and GL draws */
	const bool vkWant = WwVkPresent::shareWanted( "WW_VKVIEW_VOLMASK_RED" );
	std::string vkNo;
	if ( vkWant ) {
		if ( !g.gbufDepthTex || !g.gbufDepthKey )
			vkNo = "the opaque depth is GL's renderbuffer (WW_VKVIEW_AODEPTH_RED=1 or its share refused)";
		else if ( g.gbufDepthTexFmt != GL_DEPTH24_STENCIL8 )
			vkNo = "the opaque depth is not D24S8 (the pre-pass's format " + std::to_string( g.gbufDepthTexFmt ) + ")";
		else if ( !g.gbuf.tex )
			vkNo = "no g-buffer";
		else
			vkNo = WwVkPresent::volMaskRefusal();
	}
	const bool vkShared = volShare( fn, g, W, H, vkWant && vkNo.empty(), vkNo );
	aoAlloc( fn, g.volMask, W, H, GL_R32F, GL_RED, false );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.volMask.fbo );
	depthAttach( fn, GL_FRAMEBUFFER, g );	// lane VKAO3
	const GLenum one = GL_COLOR_ATTACHMENT0;
	fn->glDrawBuffers( 1, &one );
	if ( fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE )
		return false;
	// world -> clip (the projection after posView = sc R world + t), and view -> world (cell_lights.glsl cellRow)
	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	const auto & pm = r->globalUniforms->projectionMatrix;
	float volClip[4][4], volRow[3][4];	// lane VKAO4: kept for the Vulkan route too
	for ( int row = 0; row < 4; row++ ) {
		double e[4] = { 0, 0, 0, double( pm[3][row] ) };
		for ( int i = 0; i < 3; i++ ) {
			for ( int j = 0; j < 3; j++ )
				e[j] += double( pm[i][row] ) * double( vt.rotation( i, j ) ) * double( sc );
			e[3] += double( pm[i][row] ) * double( vt.translation[i] );
		}
		for ( int j = 0; j < 4; j++ )
			volClip[row][j] = float( e[j] );
	}
	for ( int k = 0; k < 3; k++ ) {
		float w = 0.0f;
		for ( int j = 0; j < 3; j++ )
			w -= vt.rotation( j, k ) * vt.translation[j];
		volRow[k][0] = vt.rotation( 0, k ) / sc;
		volRow[k][1] = vt.rotation( 1, k ) / sc;
		volRow[k][2] = vt.rotation( 2, k ) / sc;
		volRow[k][3] = w / sc;
	}
	const float bias = 0.75f * G->roomsCell;	// the room grid's read (cell_lights.glsl cellGiVolAt)
	if ( vkShared ) {
		WwVkPresent::VolMaskRun run;
		run.w = W;
		run.h = H;
		run.gbuf = g.gbuf.tex;
		run.ds = reinterpret_cast<std::uintptr_t>( g.gbufDepthKey.get() );
		run.target = reinterpret_cast<std::uintptr_t>( g.volKey.get() );
		run.shapes = G->volShapes;
		std::memcpy( run.clip, volClip, sizeof( volClip ) );
		std::memcpy( run.row, volRow, sizeof( volRow ) );
		run.bias = bias;
		run.grow = bias + 1.0f;
		run.proj[0] = p00;
		run.proj[1] = p11;
		if ( WwVkPresent::volMaskRun( run, vkNo ) ) {
			fn->glViewport( 0, 0, W, H );
			volSay( true, std::string() );
			return true;
		}
	}
	if ( vkWant ) {
		WwVkPresent::volMaskOnGl( vkNo.c_str() );
		volSay( false, vkNo );
	}
	NifSkopeOpenGLContext::Program * prog = r->useProgram( "cell_givol.prog" );
	if ( !prog )
		return false;
	fn->glViewport( 0, 0, W, H );
	const GLfloat zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	fn->glClearBufferfv( GL_COLOR, 0, zero );
	for ( int row = 0; row < 4; row++ )
		prog->uni4f_l( prog->uniLocation( "volClip[%d]", row ), FloatVector4( volClip[row][0], volClip[row][1], volClip[row][2], volClip[row][3] ) );
	for ( int k = 0; k < 3; k++ )
		prog->uni4f_l( prog->uniLocation( "volRow[%d]", k ), FloatVector4( volRow[k][0], volRow[k][1], volRow[k][2], volRow[k][3] ) );
	prog->uni1f( "volBias", bias );
	prog->uni1f( "volGrow", bias + 1.0f );
	prog->uni2f( "volProj", p00, p11 );
	fn->glUniform2i( prog->uniLocation( "volFull" ), W, H );
	GLint prevActive = 0, prevCull = GL_BACK, prevFront = GL_CCW, prevDepthFunc = GL_LESS, prevEq = GL_FUNC_ADD;
	GLint prevBlend[4] = { GL_ONE, GL_ZERO, GL_ONE, GL_ZERO };
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	fn->glGetIntegerv( GL_CULL_FACE_MODE, &prevCull );
	fn->glGetIntegerv( GL_FRONT_FACE, &prevFront );
	fn->glGetIntegerv( GL_DEPTH_FUNC, &prevDepthFunc );
	fn->glGetIntegerv( GL_BLEND_EQUATION_RGB, &prevEq );
	fn->glGetIntegerv( GL_BLEND_SRC_RGB, &prevBlend[0] );
	fn->glGetIntegerv( GL_BLEND_DST_RGB, &prevBlend[1] );
	fn->glGetIntegerv( GL_BLEND_SRC_ALPHA, &prevBlend[2] );
	fn->glGetIntegerv( GL_BLEND_DST_ALPHA, &prevBlend[3] );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::GiHalf ) );
	fn->glBindTexture( GL_TEXTURE_2D, g.gbuf.tex );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::GiHalfKey ) );
	fn->glBindTexture( GL_TEXTURE_BUFFER, g.volTex );
	fn->glTexBuffer( GL_TEXTURE_BUFFER, GL_RGBA32F, g.volBuf );
	prog->uni1i( "volGbuf", WwCellUnit::GiHalf );
	prog->uni1i( "volShapes", WwCellUnit::GiHalfKey );
	fn->glEnable( GL_DEPTH_TEST );
	fn->glDepthFunc( GL_GEQUAL );	// the hull's back face behind the surface: the surface may be inside
	fn->glDepthMask( GL_FALSE );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glEnable( GL_CULL_FACE );
	fn->glFrontFace( GL_CCW );
	fn->glCullFace( GL_FRONT );
	fn->glEnable( GL_DEPTH_CLAMP );	// a back face past the far plane still covers its pixels
	fn->glEnable( GL_BLEND );
	fn->glBlendEquation( GL_MAX );
	fn->glBlendFunc( GL_ONE, GL_ONE );
	fn->glBindVertexArray( g.volVao );
	fn->glDrawArraysInstanced( GL_TRIANGLES, 0, 36, n );
	fn->glBindVertexArray( 0 );
	fn->glDisable( GL_DEPTH_CLAMP );
	fn->glBlendEquation( GLenum( prevEq ) );
	fn->glBlendFuncSeparate( GLenum( prevBlend[0] ), GLenum( prevBlend[1] ), GLenum( prevBlend[2] ), GLenum( prevBlend[3] ) );
	fn->glDisable( GL_BLEND );
	fn->glCullFace( GLenum( prevCull ) );
	fn->glFrontFace( GLenum( prevFront ) );
	fn->glDisable( GL_CULL_FACE );
	fn->glDepthFunc( GLenum( prevDepthFunc ) );
	fn->glDisable( GL_DEPTH_TEST );
	r->stopProgram();
	fn->glBindTexture( GL_TEXTURE_BUFFER, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::GiHalf ) );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GLenum( prevActive ) );
	return true;
}

/* lane PERF1: the screen GI. The volume read (cellGiVolume) once per giStep x giStep pixels over the shared opaque
 * g-buffer, in each pixel's volume (the mask above, else the room grid): the sample and its key (world position,
 * packed normal), which the opaque cell-lit draws upsample (cell_lights.glsl cellGiSample). Runs inside wwCellAoPass,
 * after the depth pyramid; the caller restores the state. */
/* lane VKWATER3 G4: while the view is on Vulkan the screen GI and its key are shared targets of the present device, so the
 * cell twins' RT GI variant reads them with no copy (red WW_VKVIEW_GIHALF_RED=1, or a refusal: GL's own, as before; the
 * twins then refuse the draws: "GL textures with no twin"). Sizes them hw x hh; aoAlloc and the key's upload then keep them */
/* lane VKBUF2: found by name ("cellGiHalf", "cellGiHalfKey": vkrtbuf.h rtImgOf), keyed by heap bytes the AoGpu holds (an
 * address inside a QHash value moves). A lookup answers only while GL's program reads them (wwCellAoDraw's bind): the screen
 * GI this frame, a rate the draws read, no GI debug view, no probe picture (that binds the volumes' mask on cellGiHalf) */
void giShare( NifSkopeOpenGLContext::GLFunctions * fn, AoGpu & g, const void * rk, int hw, int hh )
{
	if ( !g.giHalfVk )
		g.giHalfVk = std::make_shared<char>( 0 );
	if ( !g.giKeyVk )
		g.giKeyVk = std::make_shared<char>( 0 );
	const std::uintptr_t kHalf = reinterpret_cast<std::uintptr_t>( g.giHalfVk.get() ), kKey = reinterpret_cast<std::uintptr_t>( g.giKeyVk.get() );
	const bool want = WwVkPresent::shareWanted( "WW_VKVIEW_GIHALF_RED" );
	if ( g.giShared && ( !want || !WwVkPresent::sharedTargetIs( kHalf, g.giHalf.tex ) || !WwVkPresent::sharedTargetIs( kKey, g.giKey )
		|| g.giHalf.w != hw || g.giHalf.h != hh ) ) {
		WwVkPresent::rtImgDrop( WwVkPresent::kRtImgGiHalf, kHalf );	// the present device's names: dropped there, not deleted here
		WwVkPresent::rtImgDrop( WwVkPresent::kRtImgGiHalfKey, kKey );
		g.giHalf.tex = g.giKey = 0;
		g.giHalf.w = g.giHalf.h = g.giKeyW = g.giKeyH = 0;
		g.giShared = false;
	}
	if ( !want || g.giShared )
		return;
	unsigned a = 0, b = 0;
	std::string why;
	if ( !g.giHalf.fbo )
		fn->glGenFramebuffers( 1, &g.giHalf.fbo );
	// the key first: the GI goes on the pass's attachment 0 only once both are made (rtImgShare sets NEAREST, clamp, one level)
	if ( !WwVkPresent::rtImgShare( WwVkPresent::kRtImgGiHalfKey, kKey, hw, hh, 0, 0, b, why )
		|| !WwVkPresent::rtImgShare( WwVkPresent::kRtImgGiHalf, kHalf, hw, hh, g.giHalf.fbo, 0, a, why ) ) {
		WwVkPresent::rtImgDrop( WwVkPresent::kRtImgGiHalf, kHalf );
		WwVkPresent::rtImgDrop( WwVkPresent::kRtImgGiHalfKey, kKey );
		static std::string said;
		if ( said != why ) {
			said = why;
			qInfo().noquote() << "vk gihalf: the screen GI stays GL's (" << QString::fromStdString( why ) << ")";
		}
		return;
	}
	if ( g.giHalf.tex )
		fn->glDeleteTextures( 1, &g.giHalf.tex );
	if ( g.giKey )
		fn->glDeleteTextures( 1, &g.giKey );
	g.giHalf.tex = a;
	g.giKey = b;
	g.giHalf.w = g.giKeyW = hw;
	g.giHalf.h = g.giKeyH = hh;
	g.giShared = true;
	const auto fresh = [rk]( std::string & w ) {
		const auto it = aoGpus().constFind( rk );
		if ( it == aoGpus().constEnd() || !it->giShared ) {
			w = "the screen GI is GL's (not shared)";
			return false;
		}
		const int rate = wwCellGiRate();
		if ( !it->giReady || !( rate == 0 || rate == 1 || rate == 4 ) ) {
			w = "no screen GI this frame";
			return false;
		}
		if ( wwCellGiVis() != 0 ) {
			w = "a GI debug view (the draws read no screen GI)";
			return false;
		}
		if ( wwCellLitProbePicture() ) {
			w = "a probe picture (GL binds the volumes' mask on cellGiHalf)";
			return false;
		}
		return true;
	};
	WwVkPresent::rtImgOwner( WwVkPresent::kRtImgGiHalf, fresh );
	WwVkPresent::rtImgOwner( WwVkPresent::kRtImgGiHalfKey, fresh );
}

void giHalfPass( Scene * scene, AoGpu & g, int W, int H, float p00, float p11 )
{
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	const WwCellGi * G = wwCellGiFor( scene->nifModel );
	const bool volOn = giVolMaskPass( scene, g, G, W, H, p00, p11 );
	g.volOn = volOn;
	/* PERFFIX2: the ray-traced volume's read is FULL rate unless WW_CELL_GI_RATE=half (4): full is the inline picture
	 * (tests/ddgiscreen: rel err <= 1e-3), half bilinears across texels with other normals (p99 0.11 there) */
	const int rate = wwCellGiRate();
	g.giStep = rate == 1 || ( rate == 0 && !wwCellPrtOn() ) ? 1 : 2;
	const int hw = WwVkPresent::rtImgSize( W, g.giStep ), hh = WwVkPresent::rtImgSize( H, g.giStep );
	giShare( fn, g, r, hw, hh );
	WwVkPresent::rtImgSay();  // once a pass, after both slots (the `vk rtimg:` line)
	aoAlloc( fn, g.giHalf, hw, hh, GL_RGBA32F, GL_RGBA, false );
	if ( !g.giKey )
		fn->glGenTextures( 1, &g.giKey );
	if ( g.giKeyW != hw || g.giKeyH != hh ) {
		fn->glBindTexture( GL_TEXTURE_2D, g.giKey );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, hw, hh, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		g.giKeyW = hw;
		g.giKeyH = hh;
	}
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.giHalf.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, g.giKey, 0 );
	const GLenum bufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
	fn->glDrawBuffers( 2, bufs );
	if ( fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
		giEcho( QStringLiteral( "refused(target incomplete): the full chain" ) );
		return;
	}
	NifSkopeOpenGLContext::Program * prog = r->useProgram( "cell_gihalf.prog" );
	if ( !prog ) {
		giEcho( QStringLiteral( "refused(cell_gihalf.prog did not link): the full chain" ) );
		return;
	}
	wwCellLightsUniforms( scene );	// the surfaces' GI uniforms and grids, on this program
	prog->uni1b( "cellGiHalfOn", false );
	GLint prevActive = 0;
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::GiHalf ) );
	fn->glBindTexture( GL_TEXTURE_2D, g.gbuf.tex );
	prog->uni1i( "giGbuf", WwCellUnit::GiHalf );
	prog->uni1i( "cellGiHalf", WwCellUnit::GiHalf );	// the same sampler type on the unit (never read here)
	prog->uni1i( "cellGiHalfKey", WwCellUnit::GiHalf );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::GiHalfKey ) );
	fn->glBindTexture( GL_TEXTURE_2D, volOn ? g.volMask.tex : 0 );
	prog->uni1i( "giVolMask", WwCellUnit::GiHalfKey );
	prog->uni1b( "giVolOn", volOn );
	prog->uni1i( "giStep", g.giStep );
	fn->glUniform2i( prog->uniLocation( "giFull" ), W, H );
	prog->uni2f( "giProj", p00, p11 );
	/* lane VKFAR3 (A1 b): the ray-traced cascades' read on the present device (gihalf_vk.hlsl), the atlas read in place
	 * (WwVkPresent::ddgiAtlasView), the uniforms this program was just given (kT_gihalf). Red WW_VKVIEW_GIHALF_RED=1: GL.
	 * VKFAR4: refused while its gate (tests/vkframe/gihalfview.sh) is red; true only with that gate green */
	static constexpr bool kGiHalfGateGreen = false;
	bool vkDrew = false;
	const char * vkGlWhy = nullptr;
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_GIHALF_RED" ) )
		vkGlWhy = "red WW_VKVIEW_GIHALF_RED=1 or the view not on Vulkan";
	else if ( !kGiHalfGateGreen )
		vkGlWhy = "its gate is red (gihalfview: NV GL's float order on the key, 82 E texels), GL draws it";
	else if ( wwCellPrtOn() )
		vkGlWhy = "the PRT read (the kernel holds the ray-traced branch only)";
	else if ( prog->uniLocation( "cellDdgiCount" ) < 0 )
		vkGlWhy = "the program has no cascades' read (cellDdgiCount)";
	else {
		unsigned ddgiBuf = 0;
		const void * ddgiKey = rtddgiCellVkAtlas( scene, &ddgiBuf );
		if ( !ddgiKey ) {
			vkGlWhy = "the cascades' buffer is not shared with the present device";
		} else {
			WwVkPresent::LightRun t;
			t.pass = WwVkPresent::LightGi;
			auto put = [&]( unsigned tex, int w, int h, bool in, bool out ) {
				WwVkPresent::LightImage i;
				i.tex = tex;
				i.glFmt = GL_RGBA32F;
				i.w = w;
				i.h = h;
				i.in = in;
				i.out = out;
				t.img.push_back( i );
				return int( t.img.size() ) - 1;
			};
			WwVkPresent::LightDispatch d;
			d.kernel = WwVkPresent::LightGiHalf;
			d.t[0] = put( g.gbuf.tex, g.gbuf.w, g.gbuf.h, true, false );
			d.out0 = put( g.giHalf.tex, hw, hh, false, true );
			d.out1 = put( g.giKey, hw, hh, false, true );
			t.d.push_back( d );
			t.ubo.assign( size_t( WwVkPresent::kT_gihalfBytes ), 0 );
			WwVkPresent::fxPack( fn, prog->id, WwVkPresent::kT_gihalf, int( std::size( WwVkPresent::kT_gihalf ) ), t.ubo.data() );
			t.ddgiKey = ddgiKey;
			t.ddgiGlBuf = ddgiBuf;
			std::string why;
			vkDrew = WwVkPresent::lightRun( t, why );
		}
	}
	WwVkPresent::lightSay( WwVkPresent::LightGi, !vkGlWhy, vkGlWhy );
	if ( !vkDrew ) {
		fn->glViewport( 0, 0, hw, hh );
		fn->glDisable( GL_DEPTH_TEST );
		fn->glDisable( GL_STENCIL_TEST );
		fn->glDisable( GL_BLEND );
		fn->glDisable( GL_CULL_FACE );
		static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
		static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
		const float * attrs = quad;
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	}
	r->stopProgram();
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::GiHalf ) );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GLenum( prevActive ) );
	const GLenum one = GL_COLOR_ATTACHMENT0;
	fn->glDrawBuffers( 1, &one );
	g.giReady = true;
	giEcho( QStringLiteral( "%1 %2x%3 screen %4x%5; volumes: mask %6 (%7 shapes)%8; drawn on %9" ).arg( wwCellGiRate() == 3
		? QStringLiteral( "red (the screen pass runs, the surfaces read inline)" ) : g.giStep == 1 ? QStringLiteral( "full" )
		: QStringLiteral( "half" ) ).arg( W ).arg( H ).arg( hw ).arg( hh ).arg( volOn ? QStringLiteral( "on" ) : QStringLiteral( "off" ) )
		.arg( G ? qint64( G->volShapes.size() / 12 ) : 0 )
		.arg( wwCellPrtOn() ? QString() : QStringLiteral( "; the ray-traced volume's read (PERFFIX2)" ) )
		.arg( vkDrew ? QStringLiteral( "Vulkan" ) : QStringLiteral( "GL" ) ) );
}

//! the telemetry line, printed when it changes
void aoEcho( const QString & line )
{
	static QString last;
	if ( line == last )
		return;
	last = line;
	std::fprintf( stderr, "cell ao: %s\n", qPrintable( line ) );
}

/* lane VKLIGHT1 (L1): the depth mips and the obscurance (stages 1-4) as Vulkan compute (ao_vk.hlsl) on GL's own targets.
 * The g-buffer (stage 5) stays GL: it reads the depth-stencil resolve, which has no colour twin. false: why; GL's stages */
const AoTarget * aoxVkAppend( WwVkPresent::LightRun & t, const AoGpu & g, int gbufImg, int method, int red, int W, int H,
	const int ms[5][2], float p00, float p11 );

/* aoxMethod != WwAoVanilla (lane VKFAR3): that ported method's stages ride in the same run (one crossing); aoxOut = the GL
 * target that holds its term */
bool aoVkStages( const AoGpu & g, bool obs, int W, int H, int hw, int hh, const int ms[5][2], float p00, float p11,
	float radius, int angles, bool noBlur, bool noReset, int aoxMethod, int aoxRed, const AoTarget *& aoxOut, std::string & why )
{
	WwVkPresent::LightRun t;
	t.pass = WwVkPresent::LightAo;
	auto img = [&]( const AoTarget & a, unsigned fmt, bool in, bool out ) {
		WwVkPresent::LightImage i;
		i.tex = a.tex;
		i.glFmt = fmt;
		i.w = a.w;
		i.h = a.h;
		i.in = in;
		i.out = out;
		t.img.push_back( i );
		return int( t.img.size() ) - 1;
	};
	auto put = []( WwVkPresent::LightDispatch & d, int k, float x, float y, float z, float w ) {
		const float v[4] = { x, y, z, w };
		std::memcpy( d.pc + 16 * k, v, sizeof( v ) );
	};
	auto putI = []( WwVkPresent::LightDispatch & d, int x, int y ) {
		const int v[4] = { x, y, 0, 0 };
		std::memcpy( d.pc + 112, v, sizeof( v ) );
	};
	auto job = [&]( int kernel, int out0 ) {
		WwVkPresent::LightDispatch d;
		d.kernel = kernel;
		d.out0 = out0;
		put( d, 2, float( ms[1][0] ), float( ms[1][1] ), float( ms[2][0] ), float( ms[2][1] ) );
		put( d, 3, float( ms[3][0] ), float( ms[3][1] ), float( ms[4][0] ), float( ms[4][1] ) );
		put( d, 4, float( W ), float( H ), float( hw ), float( hh ) );
		return d;
	};
	int mip[5] = { img( g.gbuf, GL_RGBA32F, true, false ), -1, -1, -1, -1 };
	for ( int m = 1; m < 5; m++ )
		mip[m] = img( g.mip[m], GL_R32F, false, true );
	for ( int m = 1; m < 5; m++ ) {
		WwVkPresent::LightDispatch d = job( WwVkPresent::LightAoMip, mip[m] );
		putI( d, m, 0 );
		d.t[0] = mip[m - 1];
		t.d.push_back( d );
	}
	if ( obs ) {
		const int raw = img( g.raw, GL_RG32F, false, true ), across = img( g.across, GL_RG32F, false, false ),
			fin = img( g.fin, GL_R32F, false, true );
		WwVkPresent::LightDispatch d = job( WwVkPresent::LightAoRaw, raw );
		put( d, 0, p00, p11, radius, kAoBias );
		put( d, 1, kAoIntensity, 0.0f, 0.0f, 0.0f );
		putI( d, angles, noReset ? 1 : 0 );
		for ( int k = 0; k < 5; k++ )
			d.t[k] = mip[k];
		t.d.push_back( d );
		d = job( WwVkPresent::LightAoBlur, across );
		putI( d, 0, noBlur ? 1 : 0 );
		d.t[0] = raw;
		t.d.push_back( d );
		d = job( WwVkPresent::LightAoBlurF, fin );
		putI( d, 1, noBlur ? 1 : 0 );
		d.t[0] = across;
		t.d.push_back( d );
	}
	aoxOut = nullptr;
	if ( aoxMethod != WwAoVanilla ) {
		aoxOut = aoxVkAppend( t, g, mip[0], aoxMethod, aoxRed, W, H, ms, p00, p11 );
		if ( !aoxOut ) {
			why = "no aox stage";
			return false;
		}
	}
	return WwVkPresent::lightRun( t, why );
}

// lane SSAO2: FO4 Community Shaders' SSAO defaults (radius 1.2 x 32 units, falloff, intensity, power, quality, denoise)
constexpr float kAoxRadius = 38.4f, kAoxFalloff = 0.615f, kAoxIntensity = 1.0f, kAoxPower = 1.5f;
constexpr int kAoxSlices = 9, kAoxSteps = 3;
constexpr float kAoxDenoiseRadius = 2.0f, kAoxDenoiseSigma = 0.08f, kAoxBlurBeta = 1.2f;

/* lane VKFAR3 (row 2): aoxPasses' draws as dispatches of aox_vk.hlsl (gate tests/vklight/light.sh aox): stage 1, stage 2 x4,
 * then the method's stages ping-ponging xa / xb as GL does; every target but the last stays on Vulkan's side.
 * nullptr: no stage (GL draws aoxPasses) */
const AoTarget * aoxVkAppend( WwVkPresent::LightRun & t, const AoGpu & g, int gbufImg, int method, int red, int W, int H,
	const int ms[5][2], float p00, float p11 )
{
	auto img = [&]( const AoTarget & a, unsigned fmt ) {
		WwVkPresent::LightImage i;
		i.tex = a.tex;
		i.glFmt = fmt;
		i.w = a.w;
		i.h = a.h;
		t.img.push_back( i );
		return int( t.img.size() ) - 1;
	};
	int xz[5];
	for ( int m = 0; m < 5; m++ )
		xz[m] = img( g.xz[m], GL_R32F );
	const int xa = img( g.xa, GL_R8 ), xb = img( g.xb, GL_R8 ), xe = method == WwAoXeGtao ? img( g.xe, GL_RG32F ) : -1;
	int slices = kAoxSlices, steps = kAoxSteps;
	wwAoTierCounts( ao().quality, ao().qualityRedOld, slices, steps );
	// the push block: cell_aox.frag's uniforms (aox_vk.hlsl aoxLoad), i = ( stage, mipLevel )
	const float c[6][4] = { { 2.0f / p00, -2.0f / p11, -1.0f / p00, 1.0f / p11 }, { kAoxRadius, kAoxFalloff, kAoxIntensity, kAoxPower },
		{ float( slices ), float( steps ), kAoxDenoiseRadius, kAoxDenoiseSigma }, { kAoxBlurBeta, float( W ), float( H ), 0.0f },
		{ float( ms[1][0] ), float( ms[1][1] ), float( ms[2][0] ), float( ms[2][1] ) },
		{ float( ms[3][0] ), float( ms[3][1] ), float( ms[4][0] ), float( ms[4][1] ) } };
	auto job = [&]( int kernel, int out0, int stage, int level ) {
		WwVkPresent::LightDispatch d;
		d.kernel = kernel;
		d.out0 = out0;
		std::memcpy( d.pc, c, sizeof( c ) );
		const int v[4] = { stage, level, 0, 0 };
		std::memcpy( d.pc + 112, v, sizeof( v ) );
		return d;
	};
	WwVkPresent::LightDispatch d = job( WwVkPresent::LightAoxZ, xz[0], 1, 0 );
	d.t[0] = gbufImg;
	t.d.push_back( d );
	for ( int m = 1; m < 5; m++ ) {
		d = job( WwVkPresent::LightAoxZ, xz[m], 2, m );
		d.t[1] = xz[m - 1];
		t.d.push_back( d );
	}
	const int * st = wwAoMethodStages( method );
	int in = -1;
	for ( int i = 0; st[i]; i++ ) {
		if ( red == 2 && st[i] == 5 )
			break;	// WW_CELL_AO_METHOD_RED=raw: the term before the bilateral denoise
		const int out = st[i] == 6 ? xe : in == xa ? xb : xa;
		if ( out < 0 )
			return nullptr;
		d = job( st[i] == 6 ? WwVkPresent::LightAoxXe : WwVkPresent::LightAoxR8, out, st[i], 0 );
		if ( st[i] == 3 || st[i] == 4 || st[i] == 6 ) {
			d.t[0] = gbufImg;
			for ( int m = 1; m < 5; m++ )
				d.t[m] = xz[m];
		} else {
			if ( st[i] == 5 )
				d.t[0] = gbufImg;
			d.t[1] = in;
		}
		t.d.push_back( d );
		in = out;
	}
	if ( in < 0 || in == xe )
		return nullptr;
	t.img[size_t( in )].out = true;
	return in == xa ? &g.xa : &g.xb;
}

//! lane SSAO2: a ported method's full-size passes (res/shaders/features/ao/cell_aox.frag) over the opaque pass; sets g.aoTex
const char * aoxPasses( Renderer * r, AoGpu & g, int method, int red, int W, int H, const int ms[5][2], float p00, float p11 )
{
	auto fn = r->fn;
	NifSkopeOpenGLContext::Program * prog = r->useProgram( "cell_aox.prog" );
	if ( !prog ) {
		if ( red != 1 )
			g.aoTex = 0;
		return "refused(no cell_aox.prog)";
	}
	const AoTarget * bound[6] = { &g.gbuf, &g.xz[0], &g.xz[1], &g.xz[2], &g.xz[3], &g.xz[4] };
	for ( int u = 0; u < 6; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, bound[u]->tex );
	}
	prog->uni1i( "gbuf", 0 );
	prog->uni1i( "xz0", 1 );
	prog->uni1i( "xz1", 2 );
	prog->uni1i( "xz2", 3 );
	prog->uni1i( "xz3", 4 );
	prog->uni1i( "xz4", 5 );
	prog->uni1i( "src", 6 );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	for ( int m = 0; m < 5; m++ )
		fn->glUniform2i( prog->uniLocation( "mipSize[%d]", m ), ms[m][0], ms[m][1] );
	// view space x right, y up, z forward; uv top row first (FO4CS's NDCToViewMul / NDCToViewAdd)
	prog->uni4f( "ndcToView", FloatVector4( 2.0f / p00, -2.0f / p11, -1.0f / p00, 1.0f / p11 ) );
	prog->uni4f( "aoxParams", FloatVector4( kAoxRadius, kAoxFalloff, kAoxIntensity, kAoxPower ) );
	int slices = kAoxSlices, steps = kAoxSteps;
	wwAoTierCounts( ao().quality, ao().qualityRedOld, slices, steps );	// lane PERFFIX2 (item 9): the tier's taps
	prog->uni2f( "aoxCounts", float( slices ), float( steps ) );
	prog->uni3f( "aoxDenoise", kAoxDenoiseRadius, kAoxDenoiseSigma, kAoxBlurBeta );
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	auto pass = [&]( int stage, const AoTarget & out, const AoTarget * in ) {
		fn->glActiveTexture( GL_TEXTURE6 );
		fn->glBindTexture( GL_TEXTURE_2D, in ? in->tex : 0 );
		prog->uni1i( "aoxStage", stage );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, out.fbo );
		fn->glViewport( 0, 0, out.w, out.h );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	};
	pass( 1, g.xz[0], nullptr );
	for ( int m = 1; m < 5; m++ ) {
		prog->uni1i( "mipLevel", m );
		pass( 2, g.xz[m], &g.xz[m - 1] );
	}
	const int * st = wwAoMethodStages( method );
	const AoTarget * in = nullptr;
	for ( int i = 0; st[i]; i++ ) {
		if ( red == 2 && st[i] == 5 )
			break;	// WW_CELL_AO_METHOD_RED=raw: the term before the bilateral denoise
		const AoTarget & out = st[i] == 6 ? g.xe : in == &g.xa ? g.xb : g.xa;
		pass( st[i], out, in );
		in = &out;
	}
	r->stopProgram();
	fn->glActiveTexture( GL_TEXTURE6 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	if ( red != 1 && in )
		g.aoTex = in->tex;
	return nullptr;
}

}	// namespace

bool wwCellAoOn()
{
	return ao().on;
}

void wwCellAoSetOn( bool on )
{
	AoState & a = ao();
	if ( a.pinned )
		return;
	a.on = on;
	QSettings().setValue( QStringLiteral( "WW/CellAo" ), on );
}

bool wwCellAoPinned()
{
	return ao().pinned;
}

int wwCellAoMethod()
{
	return ao().method;
}

void wwCellAoSetMethod( int method )
{
	AoState & a = ao();
	if ( a.methodPinned || method < 0 || method >= WwAoMethodCount )
		return;
	a.method = method;
	QSettings().setValue( QStringLiteral( "WW/CellAoMethod" ), QString::fromLatin1( wwAoMethodName( method ) ) );
}

bool wwCellAoMethodPinned()
{
	return ao().methodPinned;
}

int wwCellAoQuality()
{
	return ao().quality;
}

void wwCellAoSetQuality( int tier )
{
	AoState & a = ao();
	if ( a.qualityPinned || tier < 0 || tier >= WwAoTierCount )
		return;
	a.quality = tier;
	QSettings().setValue( QStringLiteral( "WW/CellAoQuality" ), tier );
}

bool wwCellAoQualityPinned()
{
	return ao().qualityPinned;
}

namespace {
// lane PERFHUNT2: the obscurance walk's sorted list for the SSR water rays (raw pointers: read only within the paint)
struct AoSortedList
{
	Scene * scene = nullptr;
	QVector<Node *> nodes;
};
AoSortedList & aoSortedList()
{
	static AoSortedList l;
	return l;
}
}

bool wwCellSortedMemo()
{
	WW_SWITCH_STATIC( bool, on, wwSwitchEcho( "sorted memo", wwEnvInt( "WW_CELL_SORTMEMO_RED" ) != 1 ) );
	return on;
}

bool wwCellAoSortedTake( Scene * scene, NodeList & out )
{
	AoSortedList & l = aoSortedList();
	if ( !scene || l.scene != scene )
		return false;
	for ( Node * n : std::as_const( l.nodes ) )
		out.add( n );
	l.scene = nullptr;
	l.nodes.clear();
	return true;
}

void wwCellAoPass( Scene * scene, bool run )
{
	aoSortedList().scene = nullptr;	// lane PERFHUNT2: a list from an earlier paint is never taken
	aoSortedList().nodes.clear();
	if ( !scene )
		return;
	AoState & a = ao();
	if ( WwVkPresent::viewIsNative() ) {
		AoGpu & g = aoGpus()[nullptr];
		g.ready = false;
		g.aoReady = false;
		g.giReady = false;
		g.aoTex = 0;
		g_aoNatKeys = WwCellAoNativeKeys();
		g_aoNatDoc = nullptr;
		if ( !run || !wwCellLightsWanted( scene ) )
			return;
		const bool forSsr = wwCellSsrWantsTargets( scene );
		const bool forDecal = wwCellAoDecalWanted( scene->nifModel );
		const bool forContact = wwContactShadowWantsTargets( scene );
		const bool forDecalAngle = wwCellDecalMappedHas( scene->nifModel );
		const int giRate = wwCellGiRate();
		const bool forGi = giRate != 2 && wwCellGiVis() == 0
			&& ( wwCellPrtOn() ? wwCellGiOn() : rtddgiCellReadUp( scene ) ) && wwCellPassFor( scene->nifModel ) == 0;
		if ( !a.on && !wwAoSharedPassRuns( false, forSsr, forDecal || forContact || forGi || forDecalAngle || rtddgiRestirShaderDefine(), a.ssrRedOld ) ) {
			a.last = QStringLiteral( "off" );
			return;
		}
		int W = 0, H = 0;
		if ( !WwVkPresent::viewSize( W, H ) || W < 1 || H < 1 )
			return;
		const int hw = std::max( ( W + 1 ) / 2, 1 ), hh = std::max( ( H + 1 ) / 2, 1 );
		int ms[5][2] = { { W, H } };
		for ( int m = 1; m < 5; m++ ) {
			ms[m][0] = std::max( ms[m - 1][0] / 2, 1 );
			ms[m][1] = std::max( ms[m - 1][1] / 2, 1 );
		}
		static int g_aoNatTags[24] = {};
		auto tag = []( int idx ) { return reinterpret_cast<std::uintptr_t>( &g_aoNatTags[idx] ); };
		const std::uintptr_t kGbuf = tag( 0 ), kDepth = tag( 1 );
		const std::uintptr_t kMip[5] = { kGbuf, tag( 2 ), tag( 3 ), tag( 4 ), tag( 5 ) };
		const std::uintptr_t kRaw = tag( 6 ), kAcross = tag( 7 ), kFin = tag( 8 );
		const std::uintptr_t kXz[5] = { tag( 9 ), tag( 10 ), tag( 11 ), tag( 12 ), tag( 13 ) };
		const std::uintptr_t kXa = tag( 14 ), kXb = tag( 15 ), kXe = tag( 16 );
		const std::uintptr_t kGiHalf = tag( 17 ), kGiHalfKey = tag( 18 );
		std::string why;
		if ( !WwVkPresent::sharedTargetNative( kGbuf, 0, W, H, 1, 0x8814u, why )
			|| !WwVkPresent::sharedTargetNative( kDepth, 0, W, H, 1, 0x88F0u, why ) )
			return;
		for ( int m = 1; m < 5; m++ )
			if ( !WwVkPresent::sharedTargetNative( kMip[m], 0, ms[m][0], ms[m][1], 1, 0x822Eu, why ) )
				return;
		if ( !wwVkCellRenderGbuf( scene, kGbuf, kDepth, W, H, why ) )
			return;
		float p00 = 1.0f, p11 = 1.0f;
		if ( const FloatVector4 * pm = scene->activeProjection() ) {
			p00 = pm[0][0];
			p11 = pm[1][1];
		}
		WwVkPresent::LightRun t;
		t.pass = WwVkPresent::LightAo;
		auto shImg = [&]( std::uintptr_t key, unsigned fmt, int iw, int ih ) {
			WwVkPresent::LightImage i;
			i.share = key;
			i.glFmt = fmt;
			i.w = iw;
			i.h = ih;
			t.img.push_back( i );
			return int( t.img.size() ) - 1;
		};
		auto put = []( WwVkPresent::LightDispatch & d, int k, float x, float y, float z, float w ) {
			const float v[4] = { x, y, z, w };
			std::memcpy( d.pc + 16 * k, v, sizeof( v ) );
		};
		auto putI = []( WwVkPresent::LightDispatch & d, int x, int y ) {
			const int v[4] = { x, y, 0, 0 };
			std::memcpy( d.pc + 112, v, sizeof( v ) );
		};
		auto job = [&]( int kernel, int out0 ) {
			WwVkPresent::LightDispatch d;
			d.kernel = kernel;
			d.out0 = out0;
			put( d, 2, float( ms[1][0] ), float( ms[1][1] ), float( ms[2][0] ), float( ms[2][1] ) );
			put( d, 3, float( ms[3][0] ), float( ms[3][1] ), float( ms[4][0] ), float( ms[4][1] ) );
			put( d, 4, float( W ), float( H ), float( hw ), float( hh ) );
			return d;
		};
		int mip[5] = { shImg( kGbuf, 0x8814u, W, H ), -1, -1, -1, -1 };
		for ( int m = 1; m < 5; m++ )
			mip[m] = shImg( kMip[m], 0x822Eu, ms[m][0], ms[m][1] );
		for ( int m = 1; m < 5; m++ ) {
			WwVkPresent::LightDispatch d = job( WwVkPresent::LightAoMip, mip[m] );
			putI( d, m, 0 );
			d.t[0] = mip[m - 1];
			t.d.push_back( d );
		}
		std::uintptr_t aoOutKey = 0;
		const bool runVanilla = a.on && a.method == WwAoVanilla;
		if ( runVanilla ) {
			if ( WwVkPresent::sharedTargetNative( kRaw, 0, hw, hh, 1, 0x8230u, why )
				&& WwVkPresent::sharedTargetNative( kAcross, 0, hw, hh, 1, 0x8230u, why )
				&& WwVkPresent::sharedTargetNative( kFin, 0, hw, hh, 1, 0x822Eu, why ) ) {
				const int raw = shImg( kRaw, 0x8230u, hw, hh );
				const int across = shImg( kAcross, 0x8230u, hw, hh );
				const int fin = shImg( kFin, 0x822Eu, hw, hh );
				int angles = kAoAngles;
				if ( !a.qualityRedOld )
					angles = std::max( 2, angles >> ( 3 - std::clamp( a.quality, 0, 3 ) ) );
				WwVkPresent::LightDispatch d = job( WwVkPresent::LightAoRaw, raw );
				put( d, 0, p00, p11, kAoRadius, kAoBias );
				put( d, 1, kAoIntensity, 0.0f, 0.0f, 0.0f );
				putI( d, angles, ( a.red & 4 ) ? 1 : 0 );
				for ( int k = 0; k < 5; k++ )
					d.t[k] = mip[k];
				t.d.push_back( d );
				d = job( WwVkPresent::LightAoBlur, across );
				putI( d, 0, ( a.red & 2 ) ? 1 : 0 );
				d.t[0] = raw;
				t.d.push_back( d );
				d = job( WwVkPresent::LightAoBlurF, fin );
				putI( d, 1, ( a.red & 2 ) ? 1 : 0 );
				d.t[0] = across;
				t.d.push_back( d );
				aoOutKey = kFin;
			}
		} else if ( a.on && a.method != WwAoVanilla ) {
			bool aoxOk = true;
			for ( int m = 0; m < 5 && aoxOk; m++ )
				aoxOk = WwVkPresent::sharedTargetNative( kXz[m], 0, ms[m][0], ms[m][1], 1, 0x822Eu, why );
			aoxOk = aoxOk && WwVkPresent::sharedTargetNative( kXa, 0, W, H, 1, 0x8229u, why )
				&& WwVkPresent::sharedTargetNative( kXb, 0, W, H, 1, 0x8229u, why );
			if ( aoxOk && a.method == WwAoXeGtao )
				aoxOk = WwVkPresent::sharedTargetNative( kXe, 0, W, H, 1, 0x8230u, why );
			if ( aoxOk ) {
				int xz[5];
				for ( int m = 0; m < 5; m++ )
					xz[m] = shImg( kXz[m], 0x822Eu, ms[m][0], ms[m][1] );
				const int xa = shImg( kXa, 0x8229u, W, H ), xb = shImg( kXb, 0x8229u, W, H );
				const int xe = a.method == WwAoXeGtao ? shImg( kXe, 0x8230u, W, H ) : -1;
				int slices = kAoxSlices, steps = kAoxSteps;
				wwAoTierCounts( a.quality, a.qualityRedOld, slices, steps );
				const float c[6][4] = { { 2.0f / p00, -2.0f / p11, -1.0f / p00, 1.0f / p11 },
					{ kAoxRadius, kAoxFalloff, kAoxIntensity, kAoxPower },
					{ float( slices ), float( steps ), kAoxDenoiseRadius, kAoxDenoiseSigma },
					{ kAoxBlurBeta, float( W ), float( H ), 0.0f },
					{ float( ms[1][0] ), float( ms[1][1] ), float( ms[2][0] ), float( ms[2][1] ) },
					{ float( ms[3][0] ), float( ms[3][1] ), float( ms[4][0] ), float( ms[4][1] ) } };
				auto aJob = [&]( int kernel, int out0, int stage, int level ) {
					WwVkPresent::LightDispatch d;
					d.kernel = kernel;
					d.out0 = out0;
					std::memcpy( d.pc, c, sizeof( c ) );
					const int v[4] = { stage, level, 0, 0 };
					std::memcpy( d.pc + 112, v, sizeof( v ) );
					return d;
				};
				WwVkPresent::LightDispatch d = aJob( WwVkPresent::LightAoxZ, xz[0], 1, 0 );
				d.t[0] = mip[0];
				t.d.push_back( d );
				for ( int m = 1; m < 5; m++ ) {
					d = aJob( WwVkPresent::LightAoxZ, xz[m], 2, m );
					d.t[1] = xz[m - 1];
					t.d.push_back( d );
				}
				const int * st = wwAoMethodStages( a.method );
				int in = -1;
				for ( int i = 0; st[i]; i++ ) {
					if ( a.methodRed == 2 && st[i] == 5 )
						break;
					const int out = st[i] == 6 ? xe : in == xa ? xb : xa;
					if ( out < 0 )
						break;
					d = aJob( st[i] == 6 ? WwVkPresent::LightAoxXe : WwVkPresent::LightAoxR8, out, st[i], 0 );
					if ( st[i] == 3 || st[i] == 4 || st[i] == 6 ) {
						d.t[0] = mip[0];
						for ( int m = 1; m < 5; m++ )
							d.t[m] = xz[m];
					} else {
						if ( st[i] == 5 )
							d.t[0] = mip[0];
						d.t[1] = in;
					}
					t.d.push_back( d );
					in = out;
				}
				if ( in == xa ) aoOutKey = kXa;
				else if ( in == xb ) aoOutKey = kXb;
			}
		}
		if ( !WwVkPresent::lightRun( t, why ) )
			return;
		if ( forGi ) {
			if ( WwVkPresent::sharedTargetNative( kGiHalf, 0, hw, hh, 1, 0x881Au, why )
				&& WwVkPresent::sharedTargetNative( kGiHalfKey, 0, hw, hh, 1, 0x8814u, why ) ) {
				WwVkPresent::rtImgShareNative( WwVkPresent::kRtImgGiHalf, kGiHalf, hw, hh, why );
				WwVkPresent::rtImgShareNative( WwVkPresent::kRtImgGiHalfKey, kGiHalfKey, hw, hh, why );
			}
		}
		std::uintptr_t decalKey = 0;
		if ( forDecal )
			decalKey = wwCellAoDecalRunNative( scene, kGbuf, kDepth, W, H );
		g_aoNatKeys.gbufKey = kGbuf;
		g_aoNatKeys.depthKey = kDepth;
		g_aoNatKeys.aoKey = aoOutKey;
		g_aoNatKeys.decalKey = decalKey;
		g_aoNatKeys.w = W;
		g_aoNatKeys.h = H;
		for ( int m = 1; m < 5; m++ ) {
			g_aoNatKeys.mipKey[m] = kMip[m];
			g_aoNatKeys.mipW[m] = ms[m][0];
			g_aoNatKeys.mipH[m] = ms[m][1];
		}
		g_aoNatDoc = scene->nifModel;
		g.ready = true;
		g.aoReady = aoOutKey != 0;
		g.doc = scene->nifModel;
		a.last = QStringLiteral( "native vk %1x%2" ).arg( W ).arg( H );
		return;
	}
	if ( !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	AoGpu & g = aoGpus()[r];
	g.ready = false;
	g.aoReady = false;
	g.giReady = false;
	g.aoTex = 0;
	if ( !run || !wwCellLightsWanted( scene ) )
		return;
	auto fn = r->fn;
	aoUnits( fn, g );
	g.decal = 0;
	/* The opaque pass below is the frame's SHARED g-buffer (SSR and the AO decal read it); the AO row switches
	 * off only the obscurance computed from it, never the pass. */
	const bool forSsr = wwCellSsrWantsTargets( scene );
	const bool forDecal = g.decalUnit >= 0 && wwCellAoDecalWanted( scene->nifModel );
	const bool forContact = wwContactShadowWantsTargets( scene );	// lane TERRSHADOW1: contact shadows march its depth
	const bool forDecalAngle = wwCellDecalMappedHas( scene->nifModel );	// lane DECALANGLE2: placed decals read its normal
	// lane PERF1: the half-res GI reads it too (the GI row on, no probe pass, a GPU with the units)
	const int giRate = wwCellGiRate();
	/* PERFFIX2 (PERFRES1101 A gap 2): without the PRT (PRTOFF1) the pass runs for the ray-traced volume's read instead,
	 * once a screen texel (cell_gihalf.frag), when a volume is up; the stored GI row means nothing there */
	const bool forGi = giRate != 2 && wwCellGiVis() == 0 && g.giUnits
		&& ( wwCellPrtOn() ? wwCellGiOn() : rtddgiCellReadUp( scene ) ) && wwCellPassFor( scene->nifModel ) == 0;
	if ( wwCellGiVis() == 1 )
		giEcho( QStringLiteral( "march (red WW_CELL_GI_VIS or a march-only WW_CELL_PV_RED: the per-pixel chain every call, no screen pass)" ) );
	else if ( giRate == 2 )
		giEcho( QStringLiteral( "inline (no screen pass: every surface reads the volumes)" ) );
	else if ( !g.giUnits )
		giEcho( QStringLiteral( "full (the GPU has no unit %1)" ).arg( WwCellUnit::GiHalfKey ) );
	if ( !a.on ) {
		aoEcho( ( forSsr || forDecal || forContact || forGi || forDecalAngle ) ? QStringLiteral( "off (row); the shared opaque pass kept for%1%2%3%4%5" )
			.arg( forSsr ? QStringLiteral( " ssr" ) : QString() ).arg( forDecal ? QStringLiteral( " aodecal" ) : QString() )
			.arg( forContact ? QStringLiteral( " contact" ) : QString() ).arg( forGi ? QStringLiteral( " gihalf" ) : QString() )
			.arg( forDecalAngle ? QStringLiteral( " decalangle" ) : QString() )
			: QStringLiteral( "off (row); no opaque pass (nothing reads it)" ) );
		// lane SSAO2: the keep rule lives in cellaomethod.h (tests/aomethod); its red drops SSR's claim
		// lane RESTIRDI1: the RT quality preset's ReSTIR pass reads it too (rtddgiRestirPass)
		if ( !wwAoSharedPassRuns( false, forSsr, forDecal || forContact || forGi || forDecalAngle || rtddgiRestirShaderDefine(), a.ssrRedOld ) ) {
			a.last = QStringLiteral( "off" );
			return;
		}
	} else {
		aoEcho( ( ( a.red & 1 ) ? QStringLiteral( "computed, not applied (RED=off)" ) : QStringLiteral( "on" ) )
			+ ( a.method != WwAoVanilla ? QStringLiteral( " method %1" ).arg( QString::fromLatin1( wwAoMethodName( a.method ) ) ) : QString() ) );
	}
	QElapsedTimer timer;
	timer.start();
	GLint prevFbo = 0, prevRead = 0, vp[4] = { 0, 0, 1, 1 }, prevActive = 0;
	GLboolean depthMask = GL_TRUE, colorMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	if ( !wwCellUni6Red( "hdrbegin" ) )	// lane CELLUNI6: the HDR frame's Begin takes them (every pass after puts them back)
		WwCellUni::frameTarget().put( wwGlPaintCount(), prevFbo, prevRead, vp );
	/* lane EMPTY240 R11-2: build 86 read these 11 every frame (obscurance 0.25 ms CPU); kept (glstatememo.h; the targets
	 * and the viewport above follow a resize, still asked). Red WW_GLSTATE_MEMO_RED=1 */
	if ( g.entry.due() ) {
		GLint now[11] = { GL_TEXTURE0, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &now[0] );
		GLboolean dm = GL_TRUE, cm[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &dm );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, cm );
		now[1] = dm ? 1 : 0;
		for ( int k = 0; k < 4; k++ )
			now[2 + k] = cm[k] ? 1 : 0;
		now[6] = fn->glIsEnabled( GL_DEPTH_TEST ) ? 1 : 0;
		now[7] = fn->glIsEnabled( GL_CULL_FACE ) ? 1 : 0;
		now[8] = fn->glIsEnabled( GL_BLEND ) ? 1 : 0;
		now[9] = fn->glIsEnabled( GL_SCISSOR_TEST ) ? 1 : 0;
		now[10] = fn->glIsEnabled( GL_STENCIL_TEST ) ? 1 : 0;
		g.entry.keep( now, "obscurance entry" );
	}
	prevActive = g.entry.v[0];
	depthMask = g.entry.v[1] ? GL_TRUE : GL_FALSE;
	for ( int k = 0; k < 4; k++ )
		colorMask[k] = g.entry.v[2 + k] ? GL_TRUE : GL_FALSE;
	const bool wasDepth = g.entry.v[6] != 0, wasCull = g.entry.v[7] != 0;
	const bool wasBlend = g.entry.v[8] != 0, wasScissor = g.entry.v[9] != 0;
	const bool wasStencil = g.entry.v[10] != 0;
	{	// lane PERFFIX3: the air pass after SSR / contact / SSGI takes this state instead of asking (celluniform.h EntryNote)
		WwCellUni::EntryNote & en = WwCellUni::entryNote();
		en.frame = wwGlPaintCount();
		en.draw = prevFbo;
		en.read = prevRead;
		std::copy( vp, vp + 4, en.vp );
		en.active = prevActive;
		en.depthMask = depthMask;
		std::copy( colorMask, colorMask + 4, en.colorMask );
		en.depth = wasDepth;
		en.cull = wasCull;
		en.blend = wasBlend;
		en.scissor = wasScissor;
		en.stencil = wasStencil;
	}
	const int W = std::max( vp[2], 1 ), H = std::max( vp[3], 1 );
	const int hw = ( W + 1 ) / 2, hh = ( H + 1 ) / 2;
	int ms[5][2] = { { W, H } };
	for ( int m = 1; m < 5; m++ ) {
		ms[m][0] = std::max( ms[m - 1][0] / 2, 1 );
		ms[m][1] = std::max( ms[m - 1][1] / 2, 1 );
	}

	/* MODULES1: the depth pre-pass. The opaque cell-lit draws go once into a multisampled depth target with the linear
	 * frame's sample count and format; the main pass takes that depth (wwCellAoPrepassShare) and draws them again with
	 * depth func EQUAL, writes off. The obscurance reads its resolve, the normal rebuilt from depth (cell_ao.frag
	 * stage 5). The red WW_CELL_AO_PREPASS_RED=prepass (or zwin); the default is the RGBA32F geometry pass (RESUME 16).
	 * No linear frame yet (or another size): geom */
	int hdrW = 0, hdrH = 0, hdrS = 0;
	unsigned int hdrFmt = 0;
	bool usePre = !a.prepassGeom && wwCellHdrDepthSpec( scene, hdrW, hdrH, hdrS, hdrFmt ) && hdrW == W && hdrH == H;
	a.preFrame = ~quint64( 0 );
	a.preKey.clear();
	a.preSkipped = 0;
	a.zlin = false;
	a.projSame = -1;
	a.preNote = a.prepassGeom ? QStringLiteral( "off (geom, the default)" ) : !usePre ? QStringLiteral( "geom (no linear frame of this size yet)" )
		: QString();
	if ( usePre ) {
		if ( !g.preFbo )
			fn->glGenFramebuffers( 1, &g.preFbo );
		if ( !g.preDs )
			fn->glGenRenderbuffers( 1, &g.preDs );
		if ( g.preW != W || g.preH != H || g.preS != hdrS || g.preFmt != GLenum( hdrFmt ) ) {
			fn->glBindRenderbuffer( GL_RENDERBUFFER, g.preDs );
			fn->glRenderbufferStorageMultisample( GL_RENDERBUFFER, hdrS, GLenum( hdrFmt ), W, H );
			fn->glBindRenderbuffer( GL_RENDERBUFFER, 0 );
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.preFbo );
			fn->glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g.preDs );
			fn->glDrawBuffer( GL_NONE );
			fn->glReadBuffer( GL_NONE );
			g.preW = W;
			g.preH = H;
			g.preS = hdrS;
			g.preFmt = GLenum( hdrFmt );
		}
		if ( !g.zres.fbo ) {
			fn->glGenTextures( 1, &g.zres.tex );
			fn->glGenFramebuffers( 1, &g.zres.fbo );
		}
		if ( g.zres.w != W || g.zres.h != H || g.zresFmt != GLenum( hdrFmt ) ) {
			fn->glBindTexture( GL_TEXTURE_2D, g.zres.tex );
			fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( hdrFmt ), W, H, 0, GL_DEPTH_STENCIL,
				hdrFmt == GL_DEPTH32F_STENCIL8 ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_UNSIGNED_INT_24_8, nullptr );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.zres.fbo );
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, g.zres.tex, 0 );
			fn->glDrawBuffer( GL_NONE );
			fn->glReadBuffer( GL_NONE );
			g.zres.w = W;
			g.zres.h = H;
			g.zresFmt = GLenum( hdrFmt );
		}
		/* RESUME 15 (McGuire et al. 2012, SAO: camera-space z in R32F): the pre-pass also writes each fragment's linear
		 * view depth (cell_ao.glsl cellAoZOnly) into an R32F target sampled as its depth; stage 6 takes sample 0 (the depth
		 * resolve's) into zlin and stage 5 rebuilds the normal from it, as precise far as near (window depth loses it with
		 * distance). A perspective view only: an orthographic one, or red zwin, rebuilds from the window depth (part 14) */
		const FloatVector4 * pm = r->globalUniforms->projectionMatrix;
		a.zlin = !a.zwin && pm[3][3] == 0.0f;
		if ( a.zlin ) {
			aoAlloc( fn, g.zlin, W, H, GL_R32F, GL_RED, false );
			if ( g.preZW != W || g.preZH != H || g.preZS != hdrS || g.preZFmt != g.preFmt ) {
				fn->glBindFramebuffer( GL_FRAMEBUFFER, g.preFbo );
				if ( hdrS > 0 ) {	// a multisampled depth (even 1 sample) takes a multisampled colour target
					if ( !g.preZ )
						fn->glGenTextures( 1, &g.preZ );
					fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.preZ );
					fn->glTexImage2DMultisample( GL_TEXTURE_2D_MULTISAMPLE, hdrS, GL_R32F, W, H, GL_TRUE );
					fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
					fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, g.preZ, 0 );
				} else {
					fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.zlin.tex, 0 );
				}
				fn->glDrawBuffer( GL_COLOR_ATTACHMENT0 );
				g.preZW = W;
				g.preZH = H;
				g.preZS = hdrS;
				g.preZFmt = g.preFmt;
			}
		} else if ( g.preZS != -1 ) {	// depth only again
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.preFbo );
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0 );
			fn->glDrawBuffer( GL_NONE );
			g.preZS = -1;
			g.preZW = 0;
		}
		/* lane EMPTY240 R11-2: asked once a shape (build 86 asked both every frame); every later bind here is explicit.
		 * Red WW_GLSTATE_MEMO_RED=1: every frame */
		const quint64 preKey = quint64( W & 0xFFFF ) | quint64( H & 0xFFFF ) << 16 | quint64( hdrS & 0xFF ) << 32
			| quint64( hdrFmt & 0xFFFF ) << 40 | quint64( a.zlin ? 1 : 0 ) << 56 | quint64( 1 ) << 57;
		if ( g.preOkKey != preKey || wwGlStateMemoRed() ) {
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.zres.fbo );
			usePre = fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.preFbo );
			usePre = usePre && fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
			g.preOkKey = usePre ? preKey : 0;
		}
		if ( !usePre )
			a.preNote = QStringLiteral( "geom (the pre-pass target is incomplete)" );
	}
	const GLenum gbufFmt = usePre ? g.preFmt : GLenum( GL_DEPTH24_STENCIL8 );
	const bool depthTex = depthShare( g, W, H, gbufFmt );	// lane VKAO3: the shared twin while the view is on Vulkan

	// the targets
	gbufShare( fn, g, W, H, depthTex );	// lane VKFLIGHT6: the colour shared too while the depth is
	aoAlloc( fn, g.gbuf, W, H, GL_RGBA32F, GL_RGBA, false );
	if ( !g.gbufDepth )
		fn->glGenRenderbuffers( 1, &g.gbufDepth );
	/* lane EMPTY240 R11-2: the depth buffer's size kept here (build 86 asked the driver for it every frame) and attached
	 * once a g-buffer FBO; red WW_GLSTATE_MEMO_RED=1: asked and attached every frame */
	const bool gbufAsk = wwGlStateMemoRed();
	GLint rbw = g.gbufDepthW, rbh = g.gbufDepthH;
	if ( gbufAsk ) {
		fn->glBindRenderbuffer( GL_RENDERBUFFER, g.gbufDepth );
		fn->glGetRenderbufferParameteriv( GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &rbw );
		fn->glGetRenderbufferParameteriv( GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &rbh );
	}
	if ( depthTex )
		g.gbufFmt = gbufFmt;	// lane VKAO3: the shared texture holds the depth (the renderbuffer keeps its storage)
	else if ( rbw != W || rbh != H || g.gbufFmt != gbufFmt ) {
		fn->glBindRenderbuffer( GL_RENDERBUFFER, g.gbufDepth );
		fn->glRenderbufferStorage( GL_RENDERBUFFER, gbufFmt, W, H );
		g.gbufFmt = gbufFmt;
		g.gbufDepthW = W;
		g.gbufDepthH = H;
		g.gbufDepthOn = 0;
		g.gbufOkKey = 0;
	}
	fn->glBindRenderbuffer( GL_RENDERBUFFER, 0 );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.gbuf.fbo );
	if ( g.gbufDepthOn != g.gbuf.fbo || gbufAsk ) {
		depthAttach( fn, GL_FRAMEBUFFER, g );	// lane VKAO3
		g.gbufDepthOn = g.gbuf.fbo;
		g.gbufOkKey = 0;
	}
	for ( int m = 1; m < 5; m++ )
		aoAlloc( fn, g.mip[m], ms[m][0], ms[m][1], GL_R32F, GL_RED, false );
	aoAlloc( fn, g.raw, hw, hh, GL_RG32F, GL_RG, false );
	aoAlloc( fn, g.across, hw, hh, GL_RG32F, GL_RG, false );
	aoAlloc( fn, g.fin, hw, hh, GL_R32F, GL_RED, true );
	const int method = a.on ? a.method : WwAoVanilla;	// lane SSAO2
	if ( method != WwAoVanilla ) {
		for ( int m = 0; m < 5; m++ )
			aoAlloc( fn, g.xz[m], ms[m][0], ms[m][1], GL_R32F, GL_RED, false );
		aoAlloc( fn, g.xa, W, H, GL_R8, GL_RED, false );
		aoAlloc( fn, g.xb, W, H, GL_R8, GL_RED, false );
		if ( method == WwAoXeGtao )
			aoAlloc( fn, g.xe, W, H, GL_RG32F, GL_RG, false );
	}

	// 1. the opaque cell-lit fragments: the view normal and the linear depth (probe 20); the background far away
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.gbuf.fbo );
	// lane EMPTY240 R11-2: asked once a shape (the colour's size and the depth's format; red WW_GLSTATE_MEMO_RED=1: every frame)
	const quint64 gbufKey = quint64( g.gbuf.w & 0xFFFF ) | quint64( g.gbuf.h & 0xFFFF ) << 16 | quint64( gbufFmt & 0xFFFF ) << 32
		| quint64( g.gbuf.fbo & 0xFFFF ) << 48;
	const bool complete = ( g.gbufOkKey == gbufKey && gbufKey != 0 && !gbufAsk )
		|| fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
	g.gbufOkKey = complete ? gbufKey : 0;
	NifSkopeOpenGLContext::Program * prog = complete ? r->useProgram( "cell_ao.prog" ) : nullptr;
	if ( prog )
		r->stopProgram();
	if ( !prog ) {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		a.last = complete ? QStringLiteral( "refused(no cell_ao.prog)" ) : QStringLiteral( "refused(target incomplete)" );
		return;
	}
	fn->glViewport( 0, 0, W, H );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glDepthMask( GL_TRUE );
	const GLfloat far4[4] = { 0.0f, 0.0f, 0.0f, 1.0e6f };
	if ( !usePre )
		fn->glClearBufferfv( GL_COLOR, 0, far4 );
	else {	// MODULES1: the draws below write the pre-pass's depth (and the reflection flag) only
		wwCellFarLodFrame( scene );	// the far sway's clock of this paint (the main pass's, memoised per paint)
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.preFbo );
		if ( a.zlin ) {	// RESUME 15: linear depth 0 where nothing is drawn (the sky)
			const GLfloat zero4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			fn->glClearBufferfv( GL_COLOR, 0, zero4 );
		}
		a.preProj = aoMatHash( r->globalUniforms->projectionMatrix );
	}
	if ( wwCellSsrPrevStencil() )
		fn->glStencilMask( 0xFF );	// lane PERF3: the clear zeroes the flag bit too
	fn->glClear( GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
	fn->glDisable( GL_BLEND );
	fn->glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );	// wwCellAoDraw opens it for the opaque cell-lit draws
	a.pass = true;
	a.prepass = usePre;
	PassTime::subBegin( PassTime::AoGeometry );	// lane PERF2: the obscurance pass's three parts
	{
		/* lane PERF2: this pass is CPU-bound per draw. memo: the scene-global setters once per program (as the main
		 * pass); opaque: the sorted draws that write nothing here are skipped (PERF2FIX1). =0 or *_RED=1: old */
		WW_SWITCH_STATIC( bool, memo, qgetenv( "WW_CELL_AO_MEMO" ) != "0" && !qEnvironmentVariableIntValue( "WW_CELL_AO_MEMO_RED" ) );
		WW_SWITCH_STATIC( bool, opaqueOnly, qgetenv( "WW_CELL_AO_OPAQUE" ) != "0" && !qEnvironmentVariableIntValue( "WW_CELL_AO_OPAQUE_RED" ) );
		// lane MODULES1: the scene walk's draws that wrote nothing here last frame skip their setup too (=0: old)
		WW_SWITCH_STATIC( bool, collectCut, opaqueOnly && qgetenv( "WW_CELL_AO_COLLECT_CUT" ) != "0" );
		NodeList second;
		wwOpaqueCutNewFrame();
		if ( memo )
			wwSetupMemoArm( true, "cellProbe" );	// wwCellAoDraw sets it (20) after every setup
		{
			PassTime::DrawCpuScope cpuT( PassTime::CpuAoCollect );	// lane MODULES1
			if ( collectCut )
				wwOpaqueCutArm( true, "ao-collect" );
			// MODULES1 part 19: step B's frustum / cone / Hi-Z cull in this walk too (red WW_GPUDRIVEN_B_RED=aopass)
			GpuDrivenB::cameraWalk( true );
			scene->collectShapes( second );
			GpuDrivenB::cameraWalk( false );
			if ( collectCut )
				wwOpaqueCutArm( false, "ao-collect" );
		}
		if ( memo )
			wwSetupMemoArm( false );
		aoSortedList().scene = scene;	// lane PERFHUNT2: before the sort below reorders it
		aoSortedList().nodes = second.list();
		// lane PERF2FIX1: the sorted draws keep their order; the cut skips only those that wrote nothing here last frame
		if ( opaqueOnly )
			wwOpaqueCutArm( true, "ao" );
		const bool sortedMemo = memo && wwCellSortedMemo();
		if ( sortedMemo )
			wwSetupMemoArm( true, "cellProbe" );
		{
			PassTime::DrawCpuScope cpuT( PassTime::CpuAoSorted );	// lane MODULES1
			Scene::drawDeferredShapes( second );
		}
		{
			PassTime::DrawCpuScope cpuT( PassTime::CpuAoEffects );	// lane MODULES1
			scene->drawShapeEffects();
		}
		if ( sortedMemo )
			wwSetupMemoArm( false );
		if ( opaqueOnly )
			wwOpaqueCutArm( false, "ao" );
	}
	PassTime::subEnd( PassTime::AoGeometry );
	a.pass = false;
	a.prepass = false;
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glDepthMask( GL_TRUE );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDisable( GL_POLYGON_OFFSET_FILL );
	if ( wwCellSsrPrevStencil() ) {	// lane PERF3: the flag write's stencil state back to the defaults
		fn->glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
		fn->glStencilMask( 0xFF );
		fn->glStencilFunc( GL_ALWAYS, 0, 0xFF );
	}
	if ( usePre ) {
		// MODULES1: the pre-pass resolved (one sample a pixel: depth and the reflection flag), then into the shared pass
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.preFbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, g.zres.fbo );
		fn->glBlitFramebuffer( 0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.zres.fbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, g.gbuf.fbo );
		fn->glBlitFramebuffer( 0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST );
		if ( a.zlin && g.preZS > 0 ) {	// RESUME 15: stage 6, the linear depth's sample 0 into zlin
			if ( NifSkopeOpenGLContext::Program * zm = r->useProgram( "cell_aozms.prog" ) ) {
				fn->glDisable( GL_DEPTH_TEST );
				fn->glDisable( GL_CULL_FACE );
				fn->glDisable( GL_BLEND );
				fn->glDisable( GL_STENCIL_TEST );
				fn->glDepthMask( GL_FALSE );
				fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
				fn->glActiveTexture( GL_TEXTURE6 );
				fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, g.preZ );
				zm->uni1i( "zms", 6 );
				static const float mq[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
				static const std::uint16_t mi[6] = { 0, 1, 2, 2, 1, 3 };
				const float * ma = mq;
				fn->glBindFramebuffer( GL_FRAMEBUFFER, g.zlin.fbo );
				fn->glViewport( 0, 0, W, H );
				r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &ma, mi );
				fn->glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
				r->stopProgram();
			} else {
				a.zlin = false;	// no resolve program: the window depth, as part 14
			}
		}
		fn->glBindFramebuffer( GL_FRAMEBUFFER, g.gbuf.fbo );
		// the view normal from depth (the smaller-gradient side of each 3-tap cross) and the linear depth: stage 5
		if ( NifSkopeOpenGLContext::Program * zp = r->useProgram( "cell_ao.prog" ) ) {
			fn->glDisable( GL_DEPTH_TEST );
			fn->glDisable( GL_CULL_FACE );
			fn->glDisable( GL_BLEND );
			fn->glDisable( GL_STENCIL_TEST );
			fn->glDepthMask( GL_FALSE );
			fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
			fn->glActiveTexture( GL_TEXTURE5 );	// the stages' own unit (src)
			fn->glBindTexture( GL_TEXTURE_2D, g.zres.tex );
			zp->uni1i( "zres", 5 );
			fn->glActiveTexture( GL_TEXTURE6 );	// RESUME 15: the linear depth (stage 6's, or the pre-pass's own target)
			fn->glBindTexture( GL_TEXTURE_2D, a.zlin ? g.zlin.tex : 0 );
			zp->uni1i( "zlin", 6 );
			zp->uni1b( "aoZLin", a.zlin );
			fn->glActiveTexture( GL_TEXTURE5 );
			zp->uni1i( "aoStage", 5 );
			fn->glUniform2i( zp->uniLocation( "fullSize" ), W, H );
			const auto & zpm = r->globalUniforms->projectionMatrix;
			const Matrix4 inv = Matrix4( &zpm[0][0] ).inverted();
			fn->glUniformMatrix4fv( zp->uniLocation( "aoInvProj" ), 1, GL_FALSE, inv.data() );
			const float vsc = scene->view.scale != 0.0f ? scene->view.scale : 1.0f;
			zp->uni1f( "aoUnit", 1.0f / vsc );	// cell_ao.glsl cellAoPassOut: game units = view units x |cellRow[0]|
			static const float zq[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
			static const std::uint16_t zi[6] = { 0, 1, 2, 2, 1, 3 };
			const float * za = zq;
			fn->glViewport( 0, 0, W, H );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &za, zi );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glActiveTexture( GL_TEXTURE6 );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glActiveTexture( GL_TEXTURE5 );
			r->stopProgram();
			fn->glEnable( GL_DEPTH_TEST );
			fn->glDepthMask( GL_TRUE );
			a.preFrame = wwGlPaintCount();
			a.preNote = QStringLiteral( "msaa %1 draws %2 z %3 skipped %4" ).arg( g.preS ).arg( qint64( a.preKey.size() ) )
				.arg( a.zlin ? QStringLiteral( "linear" ) : QStringLiteral( "window" ) ).arg( a.preSkipped );
		} else {
			a.preNote = QStringLiteral( "refused (no cell_ao.prog for the rebuild)" );
		}
	}
	// the AO decal (src/gl/cellaodecalgl.h) copies over this opaque pass, into its own target
	if ( g.decalUnit >= 0 && wwCellAoDecalHas( scene->nifModel ) )
		g.decal = GLuint( wwCellAoDecalRun( scene, g.gbuf.tex, g.gbufDepthTex ? g.gbufDepthTex : g.gbufDepth, W, H, g.gbufDepthTex != 0,
			g.gbufFmt, g.gbufDepthTex ? reinterpret_cast<std::uintptr_t>( g.gbufDepthKey.get() ) : 0 ) );	// lane VKAO3

	// 2. the full-screen passes (cell_ao.frag)
	PassTime::subBegin( PassTime::AoStages );
	prog = r->useProgram( "cell_ao.prog" );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_BLEND );
	fn->glDepthMask( GL_FALSE );
	fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	const AoTarget * bound[6] = { &g.gbuf, &g.mip[1], &g.mip[2], &g.mip[3], &g.mip[4], nullptr };
	for ( int u = 0; u < 5; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, bound[u]->tex );
	}
	prog->uni1i( "gbuf", 0 );
	prog->uni1i( "zMip1", 1 );
	prog->uni1i( "zMip2", 2 );
	prog->uni1i( "zMip3", 3 );
	prog->uni1i( "zMip4", 4 );
	prog->uni1i( "src", 5 );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	fn->glUniform2i( prog->uniLocation( "halfSize" ), hw, hh );
	for ( int m = 0; m < 5; m++ )
		fn->glUniform2i( prog->uniLocation( "mipSize[%d]", m ), ms[m][0], ms[m][1] );
	const auto & pm = r->globalUniforms->projectionMatrix;
	const float p00 = pm[0][0], p11 = pm[1][1];
	const float radius = kAoRadius * ( ( a.red & 2 ) ? 0.5f : 1.0f );
	prog->uni2f( "proj", p00, p11 );
	prog->uni3f( "aoParams", radius, kAoBias, kAoIntensity );
	const int angles = wwAoTierAngles( a.quality, a.qualityRedOld );	// lane PERFFIX2 (item 9): the tier's angles
	prog->uni1i( "aoAngles", angles );
	prog->uni1b( "aoNoBlur", ( a.red & 4 ) != 0 );
	prog->uni1b( "aoNoReset", ( a.red & 8 ) != 0 );
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	auto pass = [&]( int stage, const AoTarget & out, const AoTarget * in ) {
		fn->glActiveTexture( GL_TEXTURE5 );
		fn->glBindTexture( GL_TEXTURE_2D, in ? in->tex : 0 );
		prog->uni1i( "aoStage", stage );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, out.fbo );
		fn->glViewport( 0, 0, out.w, out.h );
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	};
	// the obscurance itself; the pyramid is shared. A ported method skips it
	const bool aoObs = a.on && ( method == WwAoVanilla || a.methodRed == 1 );
	// lane VKLIGHT1 (L1): the pyramid and the obscurance on the present device (WW_VKVIEW=1; red WW_VKVIEW_AO_RED=1: GL)
	bool aoVk = false;
	/* lane VKFAR3 (row 2): XeGTAO, GTAO and HBAO in the same run (red WW_VKVIEW_AOX_RED=1: GL). HBAO since round 3: its step
	 * that lands on the centre texel is skipped in the readable HLSL (a direction from rounding noise before) */
	const char * aoxGlWhy = method == WwAoVanilla ? nullptr : a.methodRed == 1 ? "red WW_CELL_AO_METHOD_RED=vanilla" : wwEnvInt( "WW_VKVIEW_AOX_RED" ) == 1 ? "red WW_VKVIEW_AOX_RED=1" : nullptr;
	const bool aoxWant = method != WwAoVanilla && !aoxGlWhy;
	const AoTarget * aoxVkOut = nullptr;
	if ( WwVkPresent::shareWanted( "WW_VKVIEW_AO_RED" ) ) {
		std::string why;
		aoVk = aoVkStages( g, aoObs, W, H, hw, hh, ms, p00, p11, radius, angles, ( a.red & 4 ) != 0, ( a.red & 8 ) != 0,
			aoxWant ? method : int( WwAoVanilla ), a.methodRed, aoxVkOut, why );
		WwVkPresent::lightSay( WwVkPresent::LightAo, true, nullptr );
	} else {
		WwVkPresent::lightSay( WwVkPresent::LightAo, false, "red WW_VKVIEW_AO_RED=1 or the view not on Vulkan" );
	}
	if ( !aoVk ) {
		for ( int m = 1; m < 5; m++ ) {
			prog->uni1i( "mipLevel", m );
			pass( 1, g.mip[m], m > 1 ? &g.mip[m - 1] : nullptr );
		}
		if ( aoObs ) {
			pass( 2, g.raw, nullptr );
			pass( 3, g.across, &g.raw );
			pass( 4, g.fin, &g.across );
		}
	}
	r->stopProgram();
	g.aoTex = a.on ? g.fin.tex : 0;
	const char * aoxRefused = nullptr;
	const bool aoxOnVk = aoVk && aoxVkOut;
	if ( aoxOnVk )
		g.aoTex = aoxVkOut->tex;
	else if ( method != WwAoVanilla )
		aoxRefused = aoxPasses( r, g, method, a.methodRed, W, H, ms, p00, p11 );
	if ( method != WwAoVanilla ) {
		static std::string said;
		const std::string line = aoxOnVk ? std::string( "on Vulkan (" ) + wwAoMethodName( method ) + ", in the ao run)"
			: std::string( "on GL (" ) + ( aoxGlWhy ? aoxGlWhy : aoVk ? "the ao run had no aox stage" : "the ao run on GL" ) + ")";
		if ( line != said ) {
			said = line;
			std::fprintf( stderr, "vk aox: %s\n", line.c_str() );
		}
	}
	for ( int u = 0; u < 6; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
	}
	fn->glActiveTexture( GLenum( prevActive ) );
	PassTime::subEnd( PassTime::AoStages );
	PassTime::subBegin( PassTime::AoGi );
	if ( forGi )	// lane PERF1
		giHalfPass( scene, g, W, H, p00, p11 );
	PassTime::subEnd( PassTime::AoGi );

	g.ready = true;
	g.aoReady = a.on && g.aoTex;
	g.doc = scene->nifModel;
	int aoxSl = 0, aoxSt = 0;
	wwAoTierCounts( a.quality, a.qualityRedOld, aoxSl, aoxSt );
	if ( !a.on ) {
		a.last = QStringLiteral( "off (opaque pass %1x%2 kept, ms %3)" ).arg( W ).arg( H ).arg( timer.elapsed() );
	} else if ( method != WwAoVanilla ) {
		a.last = QStringLiteral( "on method %1 full %2x%3 radius %4 falloff %5 intensity %6 power %7 slices %8 steps %9 "
			"bound %10 red %11 ms %12 quality %13" ).arg( QString::fromLatin1( wwAoMethodName( method ) ) ).arg( W ).arg( H )
			.arg( double( kAoxRadius ), 0, 'f', 2 ).arg( double( kAoxFalloff ), 0, 'f', 3 ).arg( double( kAoxIntensity ), 0, 'f', 2 )
			.arg( double( kAoxPower ), 0, 'f', 2 ).arg( aoxSl ).arg( aoxSt )
			.arg( aoxRefused ? QString::fromLatin1( aoxRefused ) : g.aoTex == g.fin.tex ? QStringLiteral( "vanilla(red)" )
				: aoxOnVk ? QStringLiteral( "aox vk" ) : QStringLiteral( "aox" ) ).arg( a.methodRed ).arg( timer.elapsed() ).arg( a.quality );
	} else {
		a.last = QStringLiteral( "on %1x%2 half %3x%4 radius %5 bias %6 intensity %7 angles %8 p00 %9 p11 %10 p20 %11 p21 %12 "
			"unit %13 red %14 ms %15 quality %16" ).arg( W ).arg( H ).arg( hw ).arg( hh ).arg( double( radius ), 0, 'f', 2 )
			.arg( double( kAoBias ), 0, 'f', 2 ).arg( double( kAoIntensity ), 0, 'f', 2 ).arg( angles )
			.arg( double( p00 ), 0, 'f', 6 ).arg( double( p11 ), 0, 'f', 6 ).arg( double( pm[2][0] ), 0, 'f', 6 )
			.arg( double( pm[2][1] ), 0, 'f', 6 ).arg( g.unit ).arg( a.red ).arg( timer.elapsed() ).arg( a.quality );
	}

	// WW_CELL_AO_DUMP=<file>: int32 W H hw hh, the opaque pass (W x H RGBA float, bottom row first), the raw
	// (A, key) and the final obscurance (hw x hh, top row first); <file>.txt the numbers
	// lane SSAO2: a ported method writes <file>.aox instead: int32 W H, the bound term (W x H float, top row first)
	if ( !a.dump.isEmpty() && g.aoReady && method != WwAoVanilla && g.aoTex != g.fin.tex ) {
		std::vector<std::uint8_t> t8( size_t( W ) * size_t( H ) );
		std::vector<float> tf( t8.size() );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 1 );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.aoTex == g.xa.tex ? g.xa.fbo : g.xb.fbo );
		fn->glReadPixels( 0, 0, W, H, GL_RED, GL_UNSIGNED_BYTE, t8.data() );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		double mean = 0.0;
		for ( size_t i = 0; i < t8.size(); i++ ) {
			tf[i] = float( t8[i] ) / 255.0f;
			mean += double( tf[i] );
		}
		mean /= double( std::max<size_t>( tf.size(), 1 ) );
		a.last += QStringLiteral( " mean %1" ).arg( mean, 0, 'f', 4 );
		QFile f( a.dump + QStringLiteral( ".aox" ) );
		if ( f.open( QIODevice::WriteOnly ) ) {
			const qint32 hd[2] = { W, H };
			f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
			f.write( reinterpret_cast<const char *>( tf.data() ), qint64( tf.size() * sizeof( float ) ) );
		}
		QFile t( a.dump + QStringLiteral( ".txt" ) );
		if ( t.open( QIODevice::WriteOnly | QIODevice::Text ) )
			t.write( ( QStringLiteral( "ao: " ) + a.last + QStringLiteral( "\n" ) ).toUtf8() );
	} else if ( !a.dump.isEmpty() && g.aoReady ) {
		std::vector<float> gb( size_t( W ) * size_t( H ) * 4 ), raw( size_t( hw ) * size_t( hh ) * 2 ),
			fin( size_t( hw ) * size_t( hh ) );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.gbuf.fbo );
		fn->glReadPixels( 0, 0, W, H, GL_RGBA, GL_FLOAT, gb.data() );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.raw.fbo );
		fn->glReadPixels( 0, 0, hw, hh, GL_RG, GL_FLOAT, raw.data() );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fin.fbo );
		fn->glReadPixels( 0, 0, hw, hh, GL_RED, GL_FLOAT, fin.data() );
		double mean = 0.0;
		for ( float v : fin )
			mean += double( v );
		mean /= double( std::max<size_t>( fin.size(), 1 ) );
		a.last += QStringLiteral( " mean %1" ).arg( mean, 0, 'f', 4 );
		QFile f( a.dump );
		if ( f.open( QIODevice::WriteOnly ) ) {
			const qint32 hd[4] = { W, H, hw, hh };
			f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
			f.write( reinterpret_cast<const char *>( gb.data() ), qint64( gb.size() * sizeof( float ) ) );
			f.write( reinterpret_cast<const char *>( raw.data() ), qint64( raw.size() * sizeof( float ) ) );
			f.write( reinterpret_cast<const char *>( fin.data() ), qint64( fin.size() * sizeof( float ) ) );
		}
		QFile t( a.dump + QStringLiteral( ".txt" ) );
		if ( t.open( QIODevice::WriteOnly | QIODevice::Text ) )
			t.write( ( QStringLiteral( "ao: " ) + a.last + QStringLiteral( "\n" ) ).toUtf8() );
	}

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
}

// lane PERF3 (moved from renderer.cpp by MODULES1): the renderer's envOn, the same three keys
namespace {
bool envOn( const char * sw, const char * red )
{
	return qgetenv( sw ).trimmed() != "0" && qgetenv( red ).trimmed() != "1" && qgetenv( "WW_PERF3_RED" ).trimmed() != "1";
}
}
bool wwCellAoLean()
{
	/* MODULES1 R7 item 7: read again on every set (it was read once per process, so the stage table's "reopen" never
	 * reached it). Red WW_R7LIVE_RED=1 (launch): the first value stays. */
	static const bool once = envOn( "WW_CELL_AO_LEAN", "WW_CELL_AO_LEAN_RED" );
	static const bool stuck = qgetenv( "WW_R7LIVE_RED" ).trimmed() == "1";
	WW_SWITCH_STATIC( bool, on, wwSwitchEcho( "cell ao lean (WW_CELL_AO_LEAN, live)", envOn( "WW_CELL_AO_LEAN", "WW_CELL_AO_LEAN_RED" ) ) );
	return stuck ? once : on;
}

// this frame's opaque pass and depth pyramid, for the reflections' march (ao.h)
bool wwCellAoTargets( Scene * scene, WwCellAoTargets & out )
{
	if ( !scene || !scene->renderer || !aoGpus().contains( scene->renderer ) )
		return false;
	const AoGpu & g = aoGpus()[scene->renderer];
	if ( !g.ready || g.doc != scene->nifModel )
		return false;
	out.gbuf = g.gbuf.tex;
	out.depthRb = g.gbufDepthTex ? g.gbufDepthTex : g.gbufDepth;	// lane VKAO3: the shared texture while the view is on Vulkan
	out.depthTex = g.gbufDepthTex != 0;
	out.depthFmt = g.gbufFmt;
	out.w = g.gbuf.w;
	out.h = g.gbuf.h;
	for ( int m = 1; m < 5; m++ ) {
		out.mip[m] = g.mip[m].tex;
		out.mipW[m] = g.mip[m].w;
		out.mipH[m] = g.mip[m].h;
	}
	return true;
}

bool wwCellAoNativeKeys( Scene * scene, WwCellAoNativeKeys & out )
{
	out = WwCellAoNativeKeys();
	if ( !WwVkPresent::viewIsNative() || !scene || g_aoNatDoc != scene->nifModel || !g_aoNatKeys.gbufKey )
		return false;
	out = g_aoNatKeys;
	return true;
}

// MODULES1: the draw's setup left a depth test that writes (LESS / LEQUAL): the depth pre-pass may hold it
static bool aoDepthWrites()
{
	GLboolean m = GL_FALSE;
	glGetBooleanv( GL_DEPTH_WRITEMASK, &m );
	GLint f = 0;
	glGetIntegerv( GL_DEPTH_FUNC, &f );
	return m && glIsEnabled( GL_DEPTH_TEST ) && ( f == GL_LEQUAL || f == GL_LESS );
}

/* RESUME 15: what moves this draw's vertices in fo4_default.vert (gl_Position invariant there): the variant (the far
 * splat twin moves rows), and for a displaced shape its inputs as the program holds them (far sway, grass and tree
 * wind, the skinning upload). The pre-pass and the main pass with equal keys give the same gl_Position; a draw whose
 * key changed between them draws its main pass LEQUAL with depth writes on (census "lequal"). */
static constexpr quint64 kAoSkipPaints = 120;	// about two seconds at 60 paints a second, then the pre-pass tries again

static quint64 aoVertexKey( Scene * scene, NifSkopeOpenGLContext::Program * prog, const void * shape )
{
	const std::string_view nm = prog->name;
	const bool fs = nm.size() >= 7 && nm.substr( nm.size() - 7 ) == "fs.prog";
	quint64 h = aoBytesHash( 1469598103934665603ull, &fs, sizeof( fs ) );
	const Shape * s = static_cast<const Shape *>( shape );
	auto uni = [&]( const char * n ) {
		const int l = prog->uniLocation( n );
		if ( l < 0 )
			return;
		float v[16] = {};
		scene->renderer->fn->glGetUniformfv( prog->id, l, v );
		h = aoBytesHash( h, v, sizeof( v ) );
	};
	if ( fs )
		uni( "farSplat" );	// the splat pass a far row belongs to, and its size: both move gl_Position
	if ( s->wwTreeAnim() ) {
		uni( "lodTreeAnim" );
		uni( "farSwayAmp" );
		uni( "farSwayTime" );
		uni( "farSwayBlock" );
	}
	if ( wwCellGrassIs( scene, s->id() ) ) {
		uni( "wwGrassWind" );
		uni( "wwGrassWind2" );
		uni( "wwTreeWind" );
		uni( "wwTreeWind2" );
		uni( "wwTreeWind3" );
		uni( "wwTreeWind4" );
		uni( "wwTreeWind5" );
	}
	if ( s->wwGpuSkinned() ) {
		const quint64 b = wwBoneUploadHash();
		h = aoBytesHash( h, &b, sizeof( b ) );
	}
	return h;
}

void wwCellAoDraw( Scene * scene, bool cellProgram, const void * shape )
{
	if ( WwVkPresent::viewIsNative() )
		return;
	PassTime::DrawCpuScope cpuT( PassTime::CpuAoDraw );	// lane PERF2
	if ( !scene || !scene->renderer )
		return;
	AoState & a = ao();
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	cellProgram = cellProgram && aoIsCellProgram( prog );
	if ( a.pass ) {
		// the game's opaque (deferred) pass: no blended draw, no effect, nothing that is not cell-lit
		const bool opaque = cellProgram && !wwDrawBlend();
		glColorMask( opaque, opaque, opaque, opaque );
		if ( !opaque )
			glDepthMask( GL_FALSE );
		if ( wwCellSsrPrevStencil() ) {
			// lane PERF3 (cellssr.h): stencil bit 0x01 = the nearest opaque surface's reflection flag (AODECAL1 uses 0x80)
			glEnable( GL_STENCIL_TEST );
			glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
			glStencilMask( opaque ? 0x01u : 0x00u );
			glStencilFunc( GL_ALWAYS, opaque && wwCellSsrFlagged() ? 1 : 0, 0xFF );
		}
		wwOpaqueCutSaw( opaque );	// lane PERF2FIX1 (the cut's check)
		const auto sk = a.prepass && opaque && shape ? a.preSkip.find( shape ) : a.preSkip.end();
		if ( sk != a.preSkip.end() && wwGlPaintCount() - sk->second > kAoSkipPaints )
			a.preSkip.erase( sk );
		else if ( sk != a.preSkip.end() ) {	// RESUME 15: no depth from it this paint; the main pass draws it LEQUAL alone
			glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
			glDepthMask( GL_FALSE );
			if ( wwCellSsrPrevStencil() )
				glStencilMask( 0x00u );
			a.preSkipped++;
		}
		if ( a.prepass && opaque && shape && aoDepthWrites() )
			a.preKey[shape] = aoVertexKey( scene, prog, shape );	// MODULES1: the main pass draws it EQUAL (same key)
		if ( cellProgram ) {
			prog->uni1i( "cellProbe", 20 );
			if ( prog->uniLocation( "cellAoZOnly" ) >= 0 )
				prog->uni1b( "cellAoZOnly", a.prepass && a.zlin );	// RESUME 15: the linear view depth only
			// lane PERF1: the fragment returns once it has the normal (WW_AO_EARLY=0 shades it all, =red marks the early ones)
			WW_SWITCH_STATIC( int, early, [] { const QByteArray v = wwEnv( "WW_AO_EARLY" ).trimmed(); return v == "0" ? 0 : v == "red" ? 2 : 1; }() );
			// MODULES1 p18: early 1 also skips the sun's cascades and air read; red WW_CELL_AO_SUNSKIP_RED=1 (4) reads them
			WW_SWITCH_STATIC( bool, sunRead, wwEnvInt( "WW_CELL_AO_SUNSKIP_RED" ) == 1 );
			prog->uni1i( "cellAoEarly", early == 1 && sunRead ? 4 : early );
			prog->uni1b( "cellAoOn", false );
			prog->uni1b( "cellAoDecalOn", false );
			if ( prog->uniLocation( "cellCtOn" ) >= 0 )
				prog->uni1b( "cellCtOn", false );	// lane GAPLOOK1: this pass writes the depth C8 reads
			if ( prog->uniLocation( "wwDecalGbufOn" ) >= 0 )
				prog->uni1b( "wwDecalGbufOn", false );	// lane DECALANGLE2: nor may a decal read it while it is written
		}
		return;
	}
	if ( a.equal ) {	// MODULES1: a draw the depth pre-pass holds passes only where its own depth already is
		const bool opaque = cellProgram && !wwDrawBlend();
		const auto held = opaque && shape ? a.preKey.find( shape ) : a.preKey.end();
		bool eq = held != a.preKey.end() && aoDepthWrites();
		if ( eq ) {	// RESUME 15: the same projection and the same vertex inputs as in the pre-pass, or LEQUAL
			if ( a.projSame < 0 )
				a.projSame = aoMatHash( r->globalUniforms->projectionMatrix ) == a.preProj ? 1 : 0;
			if ( a.projSame == 0 || held->second != aoVertexKey( scene, prog, shape ) ) {
				eq = false;
				a.eqLequal++;
				if ( a.projSame != 0 )
					a.preSkip[shape] = wwGlPaintCount();
			}
		}
		if ( eq ) {
			glDepthFunc( GL_EQUAL );
			glDepthMask( GL_FALSE );
			a.eqSet = true;
			a.eqDraws++;
		} else {
			if ( a.eqSet ) {	// the last draw's EQUAL, unless this draw's setup set its own
				GLint f = 0;
				glGetIntegerv( GL_DEPTH_FUNC, &f );
				if ( f == GL_EQUAL )
					glDepthFunc( GL_LEQUAL );
				a.eqSet = false;
			}
			if ( opaque && held == a.preKey.end() )
				a.eqMiss++;
		}
	}
	if ( !cellProgram || prog->uniLocation( "cellAoOn" ) < 0 )
		return;
	AoGpu & g = aoGpus()[r];
	aoUnits( r->fn, g );	// never unit 0 (BaseMap), even when the pass has not run
	// an effect decal is blended, but the game draws it into the opaque surface it lies on
	const bool decalProg = wwIsCellDecalProgramName( prog->name );
	const bool on = g.aoReady && g.doc == scene->nifModel && !( a.red & 1 ) && ( !wwDrawBlend() || decalProg )
		&& wwCellLightsWanted( scene );
	// bound whether or not this draw reads it (a sampler left on unit 0 would sit beside BaseMap)
	WwCellUni::Units<std::remove_pointer_t<decltype( r->fn )>> u( r->fn, wwCellUniDsa() );	// lane CELLUNI2: no query
	if ( !u.dsa )
		u.seed( wwDrawActiveTexture() );	// lane PERF3
	u.bind( g.unit, GL_TEXTURE_2D, on ? g.aoTex : 0 );	// lane SSAO2: the method's term (fin for vanilla)
	u.done();
	prog->uni1i( "cellAo", g.unit );
	prog->uni1b( "cellAoOn", on );
	/* The AO decal target multiplies the probe term (cellGiE). Opaque draws only, like the obscurance:
	 * a blended draw is not in the opaque pass the target was made over. */
	const bool decalOn = g.ready && g.doc == scene->nifModel && g.decal && g.decalUnit >= 0 && ( !wwDrawBlend() || decalProg );
	{
		const int du = g.decalUnit >= 0 ? g.decalUnit : g.unit;
		if ( g.decalUnit >= 0 )
			u.bind( du, GL_TEXTURE_2D, decalOn ? g.decal : 0 );
		else if ( !u.dsa )
			u.raw( du );	// the old sequence moved the unit there and back
		u.done();
		prog->uni1i( "cellAoDecal", du );
		prog->uni1b( "cellAoDecalOn", decalOn );
		if ( decalOn ) {
			int dvp[4];
			wwDrawViewport( dvp );
			prog->uni4f_l( prog->uniLocation( "cellAoDecalRect" ), FloatVector4( float( dvp[0] ), float( dvp[1] ), 0.0f, 0.0f ) );
		}
	}
	// lane GAPLOOK1 (C8): the lamps' contact march reads the shared opaque pass (opaque draws, perspective views only)
	if ( prog->uniLocation( "cellCtOn" ) >= 0 ) {
		const auto & pm = r->globalUniforms->projectionMatrix;
		const bool ctOn = wwLookOn( WwLook::ContactLocal ) && g.ready && g.doc == scene->nifModel && g.gbuf.tex
			&& ( !wwDrawBlend() || decalProg ) && pm[3][3] != 1.0f;
		// lane DECALANGLE2: a placed decal reads the drawn normal under it from the same target
		const bool dgOn = decalProg && g.ready && g.doc == scene->nifModel && g.gbuf.tex && prog->uniLocation( "wwDecalGbufOn" ) >= 0;
		u.bind( WwCellUnit::ContactGbuf, GL_TEXTURE_2D, ( ctOn || dgOn ) ? g.gbuf.tex : 0 );
		u.done();
		prog->uni1i( "cellCtGbuf", WwCellUnit::ContactGbuf );
		prog->uni1b( "cellCtOn", ctOn );
		if ( prog->uniLocation( "wwDecalGbufOn" ) >= 0 ) {
			prog->uni1b( "wwDecalGbufOn", dgOn );
			if ( dgOn ) {
				int dvp[4];
				wwDrawViewport( dvp );
				prog->uni4f( "wwDecalGbufRect", FloatVector4( float( dvp[0] ), float( dvp[1] ), float( g.gbuf.w ), float( g.gbuf.h ) ) );
			}
		}
		if ( ctOn ) {
			prog->uni4f( "cellCtProj", FloatVector4( pm[0][0], pm[1][1], pm[2][0], pm[2][1] ) );
			prog->uni4f( "cellCtRect", FloatVector4( 0.0f, 0.0f, float( g.gbuf.w ), float( g.gbuf.h ) ) );
			prog->uni1i( "cellCtRed", wwEnvStr( "WW_CELL_CONTACT_LOCAL_RED" ) == QLatin1String( "away" ) ? 1 : 0 );	// red: march away from the light
		}
	}
	/* lane PERF1: the half-res GI, read by the opaque draws (and the decals on them), like the obscurance; the
	 * upsample's keys send any pixel that is not the g-buffer's surface to the full chain */
	if ( prog->uniLocation( "cellGiHalfOn" ) >= 0 ) {
		// a probe picture (WW_CELL_LIT_PROBE) reads the volumes' mask at its own pixel instead: the screen pass's read
		const bool probePic = wwCellLitProbePicture();
		const bool giOn = g.giReady && g.doc == scene->nifModel && ( wwCellGiRate() == 0 || wwCellGiRate() == 1 || wwCellGiRate() == 4 ) && wwCellGiVis() == 0
			&& ( !wwDrawBlend() || decalProg ) && ( !probePic || g.volOn );
		if ( g.giUnits ) {
			u.bind( WwCellUnit::GiHalf, GL_TEXTURE_2D, giOn ? ( probePic ? g.volMask.tex : g.giHalf.tex ) : 0 );
			u.bind( WwCellUnit::GiHalfKey, GL_TEXTURE_2D, giOn ? g.giKey : 0 );
			u.done();
		}
		prog->uni1b( "cellGiHalfOn", giOn );
		if ( giOn ) {
			int vp[4];
			wwDrawViewport( vp );
			prog->uni4f_l( prog->uniLocation( "cellGiHalfRect" ), FloatVector4( float( vp[0] ), float( vp[1] ),
				float( g.giHalf.w ), float( g.giHalf.h ) ) );
			prog->uni1f( "cellGiHalfScale", 1.0f / float( g.giStep ) );
		}
	}
	if ( on ) {
		int vp[4];
		wwDrawViewport( vp );
		prog->uni4f_l( prog->uniLocation( "cellAoRect" ), FloatVector4( float( vp[0] ), float( vp[1] ),
			1.0f / float( std::max( vp[2], 1 ) ), 1.0f / float( std::max( vp[3], 1 ) ) ) );
	}
}

bool wwCellAoInPass()
{
	return ao().pass;
}

bool wwCellAoVkTarget( unsigned drawFb, unsigned & color, unsigned & depth, int & w, int & h )
{
	if ( !ao().pass || !drawFb )
		return false;
	for ( const AoGpu & g : aoGpus() ) {
		if ( g.gbuf.fbo != drawFb || !g.gbufShared || !g.gbufDepthTex )
			continue;
		color = g.gbuf.tex;
		depth = g.gbufDepthTex;
		w = g.gbuf.w;
		h = g.gbuf.h;
		return true;
	}
	return false;
}

void wwCellAoPrepassShare( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() )
		return;
	AoState & a = ao();
	a.equal = false;
	a.eqSet = false;
	a.eqDraws = a.eqMiss = a.eqLequal = 0;
	a.projSame = -1;
	if ( !scene || !scene->renderer || a.preFrame != wwGlPaintCount() )
		return;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	AoGpu & g = aoGpus()[r];
	GLint draw = 0, read = 0;
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &draw );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &read );
	int w = 0, h = 0;
	wwCellHdrFrameSize( w, h );
	if ( !g.preFbo || wwCellHdrDepthFormat( GLuint( draw ) ) != g.preFmt || w != g.preW || h != g.preH ) {
		a.preNote += QStringLiteral( " not shared (the frame is not the pre-pass's size / format): LEQUAL" );
		return;
	}
	const bool scissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.preFbo );
	fn->glBlitFramebuffer( 0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( read ) );
	if ( scissor )
		fn->glEnable( GL_SCISSOR_TEST );
	const GLenum err = fn->glGetError();
	a.equal = err == GL_NO_ERROR;
	if ( !a.equal )
		a.preNote += QStringLiteral( " not shared (blit error 0x%1): LEQUAL" ).arg( uint( err ), 0, 16 );
}

void wwCellAoPrepassEnd( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() )
		return;
	Q_UNUSED( scene );
	AoState & a = ao();
	if ( a.equal && a.eqSet )
		glDepthFunc( GL_LEQUAL );
	const QString line = a.equal ? QStringLiteral( "%1 equal %2 lequal %3 miss %4" ).arg( a.preNote ).arg( a.eqDraws )
		.arg( a.eqLequal ).arg( a.eqMiss ) : a.preNote;
	a.equal = false;
	a.eqSet = false;
	static QString last;	// the census line, printed when it changes
	if ( line != last ) {
		last = line;
		std::fprintf( stderr, "cell ao prepass: %s\n", qPrintable( line ) );
	}
}

QString wwCellAoPrepassEcho()
{
	return ao().preNote;
}
