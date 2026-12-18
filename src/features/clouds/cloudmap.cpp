#include "cloudmap.h"
#include "cloudmath.h"
#include "cloudfly.h"
#include "cloudvol.h"	// lane CLOUD5: Cloud Variety raises the Low top for towers
#include "cloudvolmath.h"
#include "wwswitch.h"
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED
#include "gl/glscene.h"
#include "gl/lookdevstage.h"
#include "gl/renderer.h"
#include "features/weather/weatherrecx.h"	// lane WX1
#include "features/weather/weatherrecxmath.h"
#include "cloudrecx14math.h"	// lane CLOUDRECX1
#include "cloudsheetmath.h"	// SKYLIGHT1 round 3: the layer's zenith-cap fit (uv = J world / altitude + c)
#include "harnesswindow.h"
#include "features/vkframe/vkcloudmap.h"	// lane VKCLOUD4: the map's layers on the Vulkan view
#include "cloudinshare.h"	// lane VKCLOUD10: the map on the present device

#include <QElapsedTimer>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>
#include <QDebug>
#include <chrono>

/* lane CLOUD1: the cloud map (cloudmap.h). Per band, the weather's layers are projected from the dome onto the band's
 * plane (res/shaders/cloudmap.*) and unioned; the band scalars are the census rung (gl/cloudcensus.inc, derived offline
 * by notes/cloud1/census/census.py) unioned per band (gl/cloudmath.h). */

namespace
{

using namespace WwCloudMath;

constexpr const char * kKey = "Settings/Render/Scene/Cloud Map";
constexpr float kUnitsPerM = 69.99f;	// game units per metre (the engine's 1/0.0142875)
constexpr float kHalfExtentM = 48000.0f;	// a 1 km base seen at 1.2 degrees above the horizon is still on the map
constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP

struct CensusRow
{
	const char * tex;
	int role;
	float meanA, breakup;
};

const CensusRow kCensus[] = {
#define WW_CLOUD_CENSUS_ROW( tex, role, meanA, breakup ) { tex, role, meanA, breakup },
#include "features/clouds/cloudcensus.inc"
};

const float kFoot[] = {
#define WW_CLOUD_FOOTPRINT( layer, share ) share,
#include "features/clouds/cloudcensus.inc"
};
constexpr int kFootN = int( sizeof( kFoot ) / sizeof( kFoot[0] ) );

//! one layer to draw: a weather layer at its weight (the transition's share)
struct Draw
{
	WwCloudLayerIn in;
	int role = Other;
	float meanA = 0.5f;
	bool censused = false;
	float cover = 0.0f;	// the census rung at full weight
};

struct CmState
{
	bool init = false;
	quint64 liveGen = 0;
	int tier = 0;
	bool pinned = false;
	WwCloudMap map;
	QString key;	// what the current map was built from
	QString last = QStringLiteral( "off" );
	// the transition: the previous weather's layers and band parameters, and when the change came
	QString weather;	// plugin|weather of the current layers
	QVector<WwCloudLayerIn> lastLayers;	// the layers of the last build
	QVector<WwCloudLayerIn> fromLayers;	// the previous weather's, frozen at the change
	BandParams prev[3], cur[3];
	bool havePrev = false;
	QElapsedTimer since;
	// GL
	GLuint fbo = 0;
	int texSize = 0;
	GLuint q[4] = { 0, 0, 0, 0 };
	bool pending[2] = { false, false };
	int cur2 = 0;
	double ms = 0.0;
	quint64 builds = 0;
	float anchor[2] = { 0.0f, 0.0f };	// SKYLIGHT1: the square's world centre (game units)
	bool anchored = false;
	float coverK[3] = { 1.0f, 1.0f, 1.0f };	// SKYLIGHT1 round 2: the texels x this per band (paramsOf)
	int worldLaid = 0, worldSkipped = 0;	// SKYLIGHT1 round 3: layers laid on the world / without a zenith cap (left out)
	// lane EMPTY240 R8-4: buildMap's parts (ms) for the `cloud map slow:` line; a refusal by the layers' shapes alone
	double partTarget = 0.0, partProgram = 0.0, partLayers = 0.0;
	bool bindTried = false;
	QString refusedShape;
	int refusedSkips = 0;
	WwCloudInShare::Vol tgt;	// lane VKCLOUD10: the map's texture (map.tex), a shared target while the view is on Vulkan
};

//! lane VKCLOUD10: the map target's sharedTarget key (one map a process: a static byte) and whether it is asked
std::uintptr_t mapKey()
{
	static char k;
	return reinterpret_cast<std::uintptr_t>( &k );
}

bool mapShareWanted()
{
	return WwVkPresent::shareWanted( "WW_VKVIEW_CLOUDIN_RED" );
}

CmState & cs()
{
	static CmState s;
	if ( !s.init || wwSwitchMovedFor( s.liveGen, { "WW_CLOUDMAP" } ) ) {
		s.init = true;
		s.liveGen = wwSwitchGen();
		s.pinned = false;
		s.key.clear();	// a live set rebuilds
		const QString e = wwEnvStr( "WW_CLOUDMAP" ).trimmed().toLower();
		if ( !e.isEmpty() ) {
			bool ok = false;
			const int v = e.toInt( &ok );
			s.tier = ok ? std::clamp( v, 0, 4 )
				: e == QLatin1StringView( "low" ) ? 1 : e == QLatin1StringView( "medium" ) ? 2
				: e == QLatin1StringView( "high" ) ? 3 : e == QLatin1StringView( "ultra" ) ? 4 : 0;
			s.pinned = true;
		} else if ( wwHarnessRun() ) {
			s.tier = 0;	// a harness measures what it pins
			s.pinned = true;
		} else {
			// Wave 257: Default cloud map to Medium (2) when unset, and follow Cloud Volume tier if Cloud Map was saved 0.
			s.tier = std::clamp( QSettings().value( QLatin1StringView( kKey ), 2 ).toInt(), 0, 4 );
			if ( s.tier == 0 && wwCloudVolTier() >= 2 )
				s.tier = wwCloudVolTier();
		}
	}
	return s;
}

//! the reds, read per build: max (largest layer instead of the union), colorblend (the tint blended as a colour)
bool red( const char * word )
{
	return wwEnvStr( "WW_CLOUDMAP_RED" ).split( QLatin1Char( ',' ) ).contains( QLatin1StringView( word ) );
}

void say( CmState & s, const QString & line )
{
	if ( line != s.last )
		fprintf( stderr, "cloudmap: %s\n", qPrintable( line ) );
	s.last = line;
}

void drop( Scene * scene, CmState & s )
{
	if ( WwVkPresent::viewIsNative() ) {
		if ( s.tgt.shared && WwVkPresent::sharedTargetIs( mapKey(), 0 ) )
			WwVkPresent::sharedTargetDrop( mapKey() );
	} else if ( scene && scene->renderer ) {
		auto fn = scene->renderer->fn;
		if ( s.tgt.shared )
			WwVkPresent::sharedTargetDrop( mapKey() );	// lane VKCLOUD10: never glDeleteTextures on a shared name
		else if ( s.tgt.tex )
			fn->glDeleteTextures( 1, &s.tgt.tex );
		if ( s.fbo )
			fn->glDeleteFramebuffers( 1, &s.fbo );
	}
	s.tgt.tex = 0;
	s.tgt.shared = false;
	s.fbo = 0;
	s.texSize = 0;
	const quint64 g = s.map.generation;
	s.map = WwCloudMap();
	s.map.generation = g + 1;
	s.key.clear();
}

QString texKey( const QString & path )
{
	QString k = path.toLower();
	k.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
	while ( k.startsWith( QLatin1Char( '/' ) ) )
		k.remove( 0, 1 );
	if ( k.startsWith( QLatin1StringView( "data/" ) ) )
		k.remove( 0, 5 );
	if ( k.startsWith( QLatin1StringView( "textures/" ) ) )
		k.remove( 0, 9 );
	return k;
}

const CensusRow * census( const QString & tex )
{
	static QHash<QString, int> idx;
	if ( idx.isEmpty() )
		for ( int i = 0; i < int( sizeof( kCensus ) / sizeof( kCensus[0] ) ); i++ )
			idx.insert( QString::fromLatin1( kCensus[i].tex ), i );
	const auto it = idx.constFind( texKey( tex ) );
	return it == idx.constEnd() ? nullptr : &kCensus[*it];
}

Draw drawOf( const WwCloudLayerIn & L )
{
	Draw d;
	d.in = L;
	const CensusRow * c = census( L.tex );
	if ( c ) {
		d.role = c->role;
		d.meanA = c->meanA;
		d.censused = true;
	} else {
		// a texture the census never saw (a mod's): its role by name, half the sky as its mean alpha
		d.role = roleOfName( texKey( L.tex ).toLatin1().constData() );
	}
	const float foot = ( L.layer >= 0 && L.layer < kFootN ) ? kFoot[L.layer] : 0.0f;
	d.cover = layerCover( L.alpha, d.meanA, foot );
	return d;
}

/* lane WEATHERBLEND3: a layer's draws. During a change ONE (tex cross-faded to tex2 by texBlend, the cover blended),
 * the game's one layer; two at their shares when the two textures' census bands differ */
void addDraws( QVector<Draw> & ds, const WwCloudLayerIn & L )
{
	if ( !( L.texBlend > 0.0f ) || L.tex2.isEmpty() ) {
		ds << drawOf( L );
		return;
	}
	WwCloudLayerIn a = L, b = L;
	a.tex2.clear();
	a.texBlend = 0.0f;
	b.tex = L.tex2;
	b.tex2.clear();
	b.texBlend = 0.0f;
	const Draw da = drawOf( a ), db = drawOf( b );
	const RoleInfo & ra = roleInfo( da.role );
	const RoleInfo & rb = roleInfo( db.role );
	if ( ra.band != rb.band || ra.sheet != rb.sheet ) {
		a.alpha *= 1.0f - L.texBlend;
		b.alpha *= L.texBlend;
		ds << drawOf( a ) << drawOf( b );
		return;
	}
	Draw d = db;
	d.in = L;
	d.meanA = da.meanA + ( db.meanA - da.meanA ) * L.texBlend;
	d.censused = da.censused && db.censused;
	d.cover = da.cover + ( db.cover - da.cover ) * L.texBlend;
	ds << d;
}

void paramsOf( const QVector<Draw> & ds, BandParams out[3], bool redMax,
	const std::vector<std::array<float, 2>> * heights = nullptr, const WwWeatherRecx * wx = nullptr, float eyeZ = 0.0f,
	float * coverK = nullptr )
{
	if ( coverK )
		coverK[0] = coverK[1] = coverK[2] = 1.0f;
	std::vector<int> role;
	std::vector<float> cover;
	std::vector<std::array<float, 3>> tint;
	std::vector<std::array<float, 2>> height;	// lane WX1: clouds.layers.<n>.base/top, above the eye
	bool own = false;
	for ( const Draw & d : ds ) {
		role.push_back( d.role );
		cover.push_back( d.cover );
		std::array<float, 3> t;
		tintOfLayerColor( d.in.rgb, t.data() );
		tint.push_back( t );
		std::array<float, 2> h = { -1.0f, -1.0f };
		if ( wx && wx->layers > 0 && d.in.layer >= 0 && d.in.layer < 32 && wx->layerBase[d.in.layer] >= 0.0f ) {
			WwWeatherRecxMath::layerAboveEye( wx->layerBase[d.in.layer], wx->layerTop[d.in.layer], eyeZ / kUnitsPerM, h[0], h[1] );
			own = true;
		}
		height.push_back( h );
	}
	bandsOf( role.data(), cover.data(), reinterpret_cast<const float( * )[3]>( tint.data() ), int( role.size() ), out,
		redMax, heights ? reinterpret_cast<const float( * )[2]>( heights->data() )
				: own ? reinterpret_cast<const float( * )[2]>( height.data() ) : nullptr,
		wx && wx->on && wx->heightsAlone );	// lane AIRPERF1 A9: file heights alone under physicalWeather
	if ( !wx || !wx->on )
		return;
	// lane WX1: clouds.coverage (each band keeps its share) and clouds.density
	float c[3] = { out[0].coverage, out[1].coverage, out[2].coverage };
	float d[3] = { out[0].density, out[1].density, out[2].density };
	// lane AIRPERF1 A9: under physicalWeather a written cover / water content decides alone (weatherrecxmath.h)
	WwWeatherRecxMath::cloudsFromFile( c, d, wx->coverage, wx->density, wx->recordFirst, wx->coverAlone, wx->densityAlone );
	for ( int b = 0; b < 3; b++ ) {
		/* SKYLIGHT1 round 2 (bungo set WW_WX_CLOUD_COVERAGE 0.25 then 0: the volume stayed exactly the same): the map's
		 * texels are the layers' own alpha, which a file's or a live coverage never reached (only the band's number did,
		 * read off the map's square). The texels now take the ratio. Red WW_CLOUDMAP_RED=coveralpha: the layers' alpha. */
		if ( coverK && !red( "coveralpha" ) )
			coverK[b] = out[b].coverage > 1e-4f ? std::clamp( c[b] / out[b].coverage, 0.0f, 1.0f / out[b].coverage ) : 1.0f;
		out[b].coverage = c[b];
		out[b].density = d[b];
	}
}

bool ensureTarget( NifSkopeOpenGLContext::GLFunctions * fn, CmState & s, int n )
{
	if ( !s.fbo )
		fn->glGenFramebuffers( 1, &s.fbo );
	/* lane VKCLOUD10: the target (cloudinshare.h ensureMap): a shared target while the view is on Vulkan, so the march and
	 * the fly bake read it in place; red WW_VKVIEW_CLOUDIN_RED=1 (or the view on GL): the old texture calls */
	bool remade = false;
	const bool made = WwCloudInShare::ensureMap( fn, s.tgt, s.texSize, s.fbo, mapKey(), n, GL_RGBA8, mapShareWanted(), remade );
	s.map.tex = s.tgt.tex;
	if ( !remade )
		return made;
	const GLenum one = GL_COLOR_ATTACHMENT0;
	fn->glDrawBuffers( 1, &one );
	return made && fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
}

void timeRead( NifSkopeOpenGLContext::GLFunctions * fn, CmState & s, int slot, bool wait )
{
	if ( !s.pending[slot] )
		return;
	if ( !wait || !wwSyncRed() ) {	// lane PERFFIX6: an unfinished query is read next frame
		GLuint avail = 0;
		fn->glGetQueryObjectuiv( s.q[slot * 2 + 1], GL_QUERY_RESULT_AVAILABLE, &avail );
		if ( !avail )
			return;
	}
	GLuint64 a = 0, b = 0;
	fn->glGetQueryObjectui64v( s.q[slot * 2], GL_QUERY_RESULT, &a );
	fn->glGetQueryObjectui64v( s.q[slot * 2 + 1], GL_QUERY_RESULT, &b );
	s.ms = b > a ? double( b - a ) * 1e-6 : 0.0;
	s.pending[slot] = false;
	if ( s.builds % 120 == 1 )
		fprintf( stderr, "cloudmap: gpu %.4f ms (%dx%d)\n", s.ms, s.texSize, s.texSize );
}

//! the saved GL state around the map pass (the sky pass runs inside the frame)
struct SavedGl
{
	GLint draw = 0, read = 0, active = 0, tex0 = 0, vp[4] = { 0, 0, 1, 1 };
	GLint srcRgb = GL_ONE, dstRgb = GL_ZERO, srcA = GL_ONE, dstA = GL_ZERO, eqRgb = GL_FUNC_ADD, eqA = GL_FUNC_ADD;
	GLboolean mask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE }, depthMask = GL_TRUE;
	GLfloat clear[4] = { 0, 0, 0, 0 };
	bool depth = false, blend = false, cull = false, scissor = false, stencil = false;

	void save( NifSkopeOpenGLContext::GLFunctions * fn )
	{
		fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &draw );
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &read );
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &active );
		fn->glActiveTexture( GL_TEXTURE0 );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &tex0 );
		fn->glGetIntegerv( GL_VIEWPORT, vp );
		fn->glGetIntegerv( GL_BLEND_SRC_RGB, &srcRgb );
		fn->glGetIntegerv( GL_BLEND_DST_RGB, &dstRgb );
		fn->glGetIntegerv( GL_BLEND_SRC_ALPHA, &srcA );
		fn->glGetIntegerv( GL_BLEND_DST_ALPHA, &dstA );
		fn->glGetIntegerv( GL_BLEND_EQUATION_RGB, &eqRgb );
		fn->glGetIntegerv( GL_BLEND_EQUATION_ALPHA, &eqA );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, mask );
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
		fn->glGetFloatv( GL_COLOR_CLEAR_VALUE, clear );
		depth = fn->glIsEnabled( GL_DEPTH_TEST );
		blend = fn->glIsEnabled( GL_BLEND );
		cull = fn->glIsEnabled( GL_CULL_FACE );
		scissor = fn->glIsEnabled( GL_SCISSOR_TEST );
		stencil = fn->glIsEnabled( GL_STENCIL_TEST );
	}
	void restore( NifSkopeOpenGLContext::GLFunctions * fn )
	{
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( draw ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( read ) );
		fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
		fn->glActiveTexture( GL_TEXTURE0 );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( tex0 ) );
		fn->glActiveTexture( GLenum( active ) );
		fn->glBlendFuncSeparate( GLenum( srcRgb ), GLenum( dstRgb ), GLenum( srcA ), GLenum( dstA ) );
		fn->glBlendEquationSeparate( GLenum( eqRgb ), GLenum( eqA ) );
		fn->glColorMask( mask[0], mask[1], mask[2], mask[3] );
		fn->glDepthMask( depthMask );
		fn->glClearColor( clear[0], clear[1], clear[2], clear[3] );
		auto set = [fn]( GLenum cap, bool on ) {
			if ( on )
				fn->glEnable( cap );
			else
				fn->glDisable( cap );
		};
		set( GL_DEPTH_TEST, depth );
		set( GL_BLEND, blend );
		set( GL_CULL_FACE, cull );
		set( GL_SCISSOR_TEST, scissor );
		set( GL_STENCIL_TEST, stencil );
	}
};

/* lane VKCLOUD4: the `vk cloudmap:` line, every 5 s while on Vulkan (or when the route changes); the stats summed over
 * the builds since the last line */
void vkSay( int n )
{
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	static WwVkPresent::FxStat sum;
	const WwVkPresent::FxStat st = WwVkPresent::takeCloudMapStat();
	sum.runs += st.runs;
	sum.gl += st.gl;
	sum.fails += st.fails;
	sum.cpuMs += st.cpuMs;
	sum.maxMs = std::max( sum.maxMs, st.maxMs );
	sum.copies += st.copies;
	sum.refusedPacks += st.refusedPacks;	// here: layer textures read in place through the texture cache's twins
	sum.pipelines = st.pipelines;
	sum.buildMs = st.buildMs;
	if ( !st.glWhy.empty() )
		sum.glWhy = st.glWhy;
	if ( !st.failWhy.empty() )
		sum.failWhy = st.failWhy;
	QString line = sum.runs > 0
		? QStringLiteral( "vk cloudmap: on Vulkan %1 runs (%2x%2 RGBA8 map, CLEAR + one indexed draw a layer, one crossing; "
			"%3 pipelines built in %4 ms; %5 input copies; %6 layer textures read in place; drawing thread %7 ms, max %8)" )
			.arg( sum.runs ).arg( n ).arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 ).arg( sum.copies ).arg( sum.refusedPacks )
			.arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
		: QStringLiteral( "vk cloudmap: on Vulkan wanted, 0 runs drawn" );
	if ( sum.gl > 0 )
		line += QStringLiteral( ", on GL %1 runs (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
	if ( sum.fails > 0 )
		line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
	const bool kind = line.left( 22 ) != said.left( 22 );
	if ( kind || std::chrono::duration<double>( std::chrono::steady_clock::now() - at ).count() >= 5.0 ) {
		if ( line != said )
			qInfo().noquote() << line;
		said = line;
		at = std::chrono::steady_clock::now();
		sum = WwVkPresent::FxStat();
	}
}

/* the map: each layer (weight w) drawn onto its band's plane into the band's channel, unioned by the blend
 * dst = src (1 - dst) + dst; the red "max" keeps the largest (GL_MAX).
 * lane VKCLOUD4: WW_VKVIEW=1 (red WW_VKVIEW_CLOUDMAP_RED=1: GL) gathers the layers (their uniforms set and units bound as
 * for GL's draw, read back) into one run on the present device (vkcloudmap.inc); a refusal draws them again on GL
 * (glOnly), the reason on the `vk cloudmap:` line */
bool buildMap( Scene * scene, CmState & s, const QVector<Draw> & ds, const QVector<float> & weight, const BandParams bp[3],
	int n, bool redMax, QString * why, bool glOnly = false )
{
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	QElapsedTimer partClock;	// lane EMPTY240 R8-4
	partClock.start();
	s.partTarget = s.partProgram = s.partLayers = 0.0;
	s.bindTried = false;
	const bool targetOk = ensureTarget( fn, s, n );
	s.partTarget = double( partClock.nsecsElapsed() ) * 1e-6;
	if ( !targetOk ) {
		*why = QStringLiteral( "the map target is incomplete" );
		return false;
	}
	fn->glBindFramebuffer( GL_FRAMEBUFFER, s.fbo );
	fn->glViewport( 0, 0, n, n );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glClearColor( 0, 0, 0, 0 );
	fn->glClear( GL_COLOR_BUFFER_BIT );
	fn->glEnable( GL_BLEND );
	if ( redMax ) {
		fn->glBlendEquation( GL_MAX );
		fn->glBlendFunc( GL_ONE, GL_ONE );
	} else {
		fn->glBlendEquation( GL_FUNC_ADD );
		fn->glBlendFunc( GL_ONE_MINUS_DST_COLOR, GL_ONE );
	}
	const qint64 progAt = partClock.nsecsElapsed();
	auto prog = r->useProgram( "cloudmap.prog" );
	s.partProgram = double( partClock.nsecsElapsed() - progAt ) * 1e-6;
	if ( !prog ) {
		*why = QStringLiteral( "cloudmap.prog did not link" );
		return false;
	}
	const qint64 layersAt = partClock.nsecsElapsed();
	int drawn = 0;
	/* SKYLIGHT1 round 3 (bungo: a dark area around him, the shadows vanish as he nears them; Coverage 0 left the
	 * volume as it was): the map was the dome seen from the square's centre, flattened: the zenith's dense texels
	 * under the centre, the horizon's edge fade (and its stretch) out to the sides, so the cover fell off with the
	 * distance from where the square was laid and jumped when it was laid again. Each layer is now laid on the world
	 * as the cloud shadow's sheets are (cloudsheetmath.h: its zenith cap's uv = J g + c, a sheet at the band's base
	 * maps world XY by J / base): a quad over the whole square, uv from the world point, the cap's own alpha. The
	 * same cover everywhere on the square, fixed on the ground (only the wind moves it). A layer with no zenith cap
	 * (a horizon band) is left out. Red WW_CLOUDMAP_RED=domeproj: the dome's projection (before). */
	const bool worldLay = !red( "domeproj" );
	s.worldLaid = s.worldSkipped = 0;
	const bool vkTried = !glOnly && WwVkPresent::shareWanted( "WW_VKVIEW_CLOUDMAP_RED" );
	// VKMERGE3: the target is VKCLOUD10's (s.tgt, mapKey()); red WW_VKVIEW_CLOUDIN_RED=1 unshares it (so GL builds), WW_VKVIEW_CLOUDMAP_RED=1 builds on GL
	bool onVk = vkTried && s.tgt.shared && WwVkPresent::sharedTargetIs( mapKey(), s.tgt.tex );
	std::string vkWhy = onVk ? "" : "the map is GL's own (not a shared target)";
	static WwVkPresent::CloudMapRun vt;
	vt = WwVkPresent::CloudMapRun();
	auto vkLayer = [&]( int nv, const float * pos, const float * col, const float * uv, const unsigned short * idx, int nIdx,
		int mask, bool tex2 ) {
		static char twin[2 * WwVkPresent::kCloudMapLayers];
		if ( !WwVkPresent::cloudMapAddMesh( vt, pos, col, uv, nv, idx, nIdx ) ) {
			onVk = false;
			vkWhy = "past the run's layer / vertex budget";
			return;
		}
		WwVkPresent::CloudMapLayer & x = vt.layer[vt.layers - 1];
		// Tex2 is read only when texBlend > 0: otherwise the zero texture (a stale unit 1 is not read)
		if ( !WwVkPresent::fxTexOf( fn, prog->id, "Tex", 0, x.tex, vkWhy )
			|| ( tex2 && !WwVkPresent::fxTexOf( fn, prog->id, "Tex2", 0, x.tex2, vkWhy ) ) ) {
			onVk = false;
			return;
		}
		x.tex.twin = reinterpret_cast<std::uintptr_t>( &twin[2 * ( vt.layers - 1 )] );
		x.tex2.twin = reinterpret_cast<std::uintptr_t>( &twin[2 * ( vt.layers - 1 ) + 1] );
		WwVkPresent::fxPack( fn, prog->id, WwVkPresent::kT_cloudmap_vs, int( std::size( WwVkPresent::kT_cloudmap_vs ) ), x.vs );
		WwVkPresent::fxPack( fn, prog->id, WwVkPresent::kT_cloudmap_ps, int( std::size( WwVkPresent::kT_cloudmap_ps ) ), x.ps );
		x.mask = mask;
	};
	for ( int i = 0; i < ds.size(); i++ ) {
		const Draw & d = ds[i];
		if ( !d.in.pos || !d.in.idx || d.in.nIdx <= 0 || weight[i] <= 0.0f )
			continue;
		WwCloudSheetMath::Fit cf;
		if ( worldLay ) {
			cf = WwCloudSheetMath::fit( d.in.pos, d.in.uv, d.in.col, d.in.nv );
			if ( !cf.valid ) {
				s.worldSkipped++;
				continue;
			}
		}
		const RoleInfo & ri = roleInfo( d.role );
		fn->glActiveTexture( GL_TEXTURE0 );
		s.bindTried = true;	// lane EMPTY240 R8-4: a texture may come a paint later (the upload budget): never memo this refusal
		if ( scene->bindTexture( QStringView( d.in.tex ), true ) <= 0 )
			continue;
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
		float tb = 0.0f;	// lane WEATHERBLEND3: the change's new texture on unit 1 (one draw per layer)
		if ( d.in.texBlend > 0.0f && !d.in.tex2.isEmpty() ) {
			fn->glActiveTexture( GL_TEXTURE1 );
			if ( scene->bindTexture( QStringView( d.in.tex2 ), true ) > 0 ) {
				fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
				fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
				tb = d.in.texBlend;
			}
			fn->glActiveTexture( GL_TEXTURE0 );
		}
		const int b = ri.band;
		// R = Low, G = Mid, A = High; a sheet layer also writes B (the Low band's sheet coverage)
		fn->glColorMask( b == 0, b == 1, b == 0 && ri.sheet, b == 2 );
		const int mask = ( b == 0 ? 1 : 0 ) | ( b == 1 ? 2 : 0 ) | ( b == 0 && ri.sheet ? 4 : 0 ) | ( b == 2 ? 8 : 0 );	// lane VKCLOUD4
		prog->uni1i( "Tex", 0 );
		prog->uni1i( "Tex2", 1 );
		prog->uni1f( "texBlend", tb );
		prog->uni1b( "cmShow", false );
		prog->uni1b( "cmQuad", worldLay );
		prog->uni1f( "cmHeight", std::max( 1.0f, bp[b].baseM ) * kUnitsPerM );
		prog->uni1f( "cmHalfExtent", kHalfExtentM * kUnitsPerM );
		prog->uni2f( "uvOffset", d.in.uvOffset[0], d.in.uvOffset[1] );
		prog->uni1f( "alpha", std::clamp( d.in.alpha * weight[i] * s.coverK[b], 0.0f, 1.0f ) );	// SKYLIGHT1 round 2
		if ( worldLay ) {
			float jm[4], c0[2];
			WwCloudSheetMath::worldMap( cf, std::max( 1.0f, bp[b].baseM ) * kUnitsPerM, jm, c0 );
			const float he = kHalfExtentM * kUnitsPerM;
			const float cx[4] = { -1.0f, 1.0f, 1.0f, -1.0f }, cy[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
			float qp[12], qc[16], qu[8];
			const unsigned short qi[6] = { 0, 1, 2, 0, 2, 3 };
			for ( int k = 0; k < 4; k++ ) {
				const float wx = s.anchor[0] + cx[k] * he, wy = s.anchor[1] + cy[k] * he;
				qp[k * 3] = cx[k];
				qp[k * 3 + 1] = cy[k];
				qp[k * 3 + 2] = 1.0f;
				qc[k * 4] = qc[k * 4 + 1] = qc[k * 4 + 2] = 1.0f;
				qc[k * 4 + 3] = std::clamp( cf.capAlpha, 0.0f, 1.0f );
				qu[k * 2] = jm[0] * wx + jm[1] * wy + c0[0];
				qu[k * 2 + 1] = jm[2] * wx + jm[3] * wy + c0[1];
			}
			const float * qa[8] = { qp, qc, nullptr, nullptr, nullptr, nullptr, nullptr, qu };
			if ( onVk )
				vkLayer( 4, qp, qc, qu, qi, 6, mask, tb > 0.0f );
			else
				r->drawShape( 4u, 0x20000043ULL, 6u, GL_TRIANGLES, GL_UNSIGNED_SHORT, qa, qi );
			s.worldLaid++;
		} else {
			const float * attrs[8] = { d.in.pos, d.in.col, nullptr, nullptr, nullptr, nullptr, nullptr, d.in.uv };
			if ( onVk )
				vkLayer( d.in.nv, d.in.pos, d.in.col, d.in.uv, d.in.idx, d.in.nIdx, mask, tb > 0.0f );
			else
				r->drawShape( unsigned( d.in.nv ), 0x20000043ULL, unsigned( d.in.nIdx ), GL_TRIANGLES, GL_UNSIGNED_SHORT, attrs,
					d.in.idx );
		}
		drawn++;
	}
	r->stopProgram();
	s.partLayers = double( partClock.nsecsElapsed() - layersAt ) * 1e-6;
	if ( vkTried && drawn > 0 ) {	// lane VKCLOUD4: the gathered layers in one run, or GL draws them all again
		bool drew = false;
		if ( onVk ) {
			vt.n = n;
			vt.key = mapKey();
			vt.max = redMax;
			drew = WwVkPresent::cloudMapRun( vt, vkWhy );
		} else {
			WwVkPresent::cloudMapOnGl( vkWhy.c_str() );
		}
		vkSay( n );
		if ( !drew )
			return buildMap( scene, s, ds, weight, bp, n, redMax, why, true );
	} else if ( !vkTried && !glOnly ) {
		static bool saidGl = false;
		if ( !saidGl )
			qInfo().noquote() << "vk cloudmap: on GL (red WW_VKVIEW_CLOUDMAP_RED=1 or the view not on Vulkan)";
		saidGl = true;
	}
	if ( !drawn && !ds.isEmpty() ) {
		*why = s.worldSkipped > 0 && !drawn ? QStringLiteral( "no layer has a zenith cap to lay on the world (red "
			"WW_CLOUDMAP_RED=domeproj: the dome's projection)" ) : QStringLiteral( "no layer drew (no mesh or texture resolved)" );
		return false;
	}
	return true;
}

//! WW_CLOUDMAP_ECHO=1: the map's channel means, read back once per build (rows check the shape against the scalars)
void echo( NifSkopeOpenGLContext::GLFunctions * fn, CmState & s )
{
	if ( wwEnvStr( "WW_CLOUDMAP_ECHO" ) != QLatin1StringView( "1" ) || !s.fbo )
		return;
	const int n = s.texSize;
	std::vector<unsigned char> px( size_t( n ) * size_t( n ) * 4 );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, s.fbo );
	fn->glReadPixels( 0, 0, n, n, GL_RGBA, GL_UNSIGNED_BYTE, px.data() );
	double m[4] = { 0, 0, 0, 0 };
	for ( size_t i = 0; i < px.size(); i++ )
		m[i & 3] += px[i];
	const double k = 1.0 / ( 255.0 * double( n ) * double( n ) );
	fprintf( stderr, "cloudmap: echo mean low=%.4f mid=%.4f sheet=%.4f high=%.4f\n", m[0] * k, m[1] * k, m[2] * k, m[3] * k );
}

//! WW_CLOUDMAP_SHOW=1: the map in the screen's top-right corner (R Low, G Mid, B High), every frame
void show( Scene * scene, CmState & s )
{
	if ( wwEnvStr( "WW_CLOUDMAP_SHOW" ) != QLatin1StringView( "1" ) || !s.map.valid || !s.map.tex )
		return;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	SavedGl g;
	g.save( fn );
	const int side = std::min( 256, std::max( 1, std::min( g.vp[2], g.vp[3] ) / 3 ) );
	fn->glViewport( g.vp[0] + g.vp[2] - side, g.vp[1] + g.vp[3] - side, side, side );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	auto prog = r->useProgram( "cloudmap.prog" );
	if ( prog ) {
		fn->glActiveTexture( GL_TEXTURE0 );
		fn->glBindTexture( GL_TEXTURE_2D, s.map.tex );
		prog->uni1i( "Tex", 0 );
		prog->uni1b( "cmShow", true );
		prog->uni1f( "texBlend", 0.0f );	// lane WEATHERBLEND3: the map alone
		prog->uni1f( "alpha", 1.0f );
		static const float q[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
		static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
		const float * attrs = q;
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		r->stopProgram();
	}
	g.restore( fn );
}

const char * tierName( int t )
{
	static const char * k[5] = { "off", "low", "medium", "high", "ultra" };
	return k[std::clamp( t, 0, 4 )];
}

} // namespace

int wwCloudMapTier()
{
	return cs().tier;
}

void wwCloudMapSetTier( int tier )
{
	CmState & s = cs();
	if ( s.pinned )
		return;
	s.tier = std::clamp( tier, 0, 4 );
	s.key.clear();
	QSettings().setValue( QLatin1StringView( kKey ), s.tier );
}

bool wwCloudMapPinned()
{
	return cs().pinned;
}

int wwCloudMapSizeFor( int tier )
{
	static const int k[5] = { 0, 256, 512, 512, 1024 };
	return k[std::clamp( tier, 0, 4 )];
}

const WwCloudMap & wwCloudMap()
{
	return cs().map;
}

std::uintptr_t wwCloudMapNativeKey()
{
	const CmState & s = cs();
	return ( WwVkPresent::viewIsNative() && s.map.valid && s.tgt.shared ) ? mapKey() : 0;
}

const WwCloudMap & wwCloudMapUpdate( Scene * scene )
{
	CmState & s = cs();
	/* lane EMPTY240 R8-4: build 82's load spent 139.1 ms in the cloud shadow's map part, a map that was then refused (no
	 * layer has a zenith cap). An update over 20 ms names its parts: the layers (meshes from the lookdev stage), the
	 * set-up and key, the build (its target, program and layer fits / binds / draws). */
	struct Slow {
		CmState & s;
		QElapsedTimer t;
		double layers = -1.0, setup = -1.0, build = -1.0;
		const char * how = "kept";
		explicit Slow( CmState & st ) : s( st ) { t.start(); }
		double now() const { return double( t.nsecsElapsed() ) * 1e-6; }
		~Slow()
		{
			const double all = now();
			if ( all > 20.0 ) {
				double lp[3] = { 0.0, 0.0, 0.0 };	// lane EMPTY240 R9-c: the layers part split (weather resolve, sky frame, meshes)
				wwLookdevCloudLayersParts( lp );
				std::fprintf( stderr, "cloud map slow: %.1f ms = layers %.1f (weather resolve %.1f, sky frame %.1f, sky meshes %.1f) "
					"+ setup and key %.1f + build %.1f (target %.1f, program %.1f, layer fits/binds/draws %.1f) + after %.1f; %s "
					"(R8-4, R9-c)\n", all, std::max( 0.0, layers ), lp[0], lp[1], lp[2],
					std::max( 0.0, setup ), std::max( 0.0, build ), s.partTarget, s.partProgram, s.partLayers,
					std::max( 0.0, all - std::max( 0.0, layers ) - std::max( 0.0, setup ) - std::max( 0.0, build ) ), how );
			}
		}
	} slow( s );
	const bool native = WwVkPresent::viewIsNative();
	if ( !s.tier || !scene || ( !native && !scene->renderer ) ) {
		if ( s.map.valid || s.map.tex )
			drop( scene, s );
		say( s, QStringLiteral( "off" ) );
		return s.map;
	}
	QVector<WwCloudLayerIn> layers;
	QString wkey, why;
	float eye[3] = { 0, 0, 0 };
	const bool layersOk = wwLookdevCloudLayers( scene, layers, wkey, eye, &why );
	slow.layers = slow.now();
	if ( !layersOk ) {
		slow.how = "no layers";
		if ( s.map.valid || s.map.tex )
			drop( scene, s );
		s.weather.clear();
		s.havePrev = false;
		say( s, QStringLiteral( "none(%1)" ).arg( why ) );
		return s.map;
	}
	const bool redMax = red( "max" ), redColor = red( "colorblend" );
	QVector<Draw> cur;
	for ( const WwCloudLayerIn & L : layers )
		addDraws( cur, L );
	BandParams now[3];
	const WwWeatherRecx & wx = wwWeatherRecx();	// lane WX1: the weather .recx clouds block (Weather .recx row)
	/* lane CLOUD4: with Fly-through Clouds on, the bands sit at metres above sea level (the layer types' heights, the
	 * weather's .recx clouds.layers.<n>.base/top, the pin WW_CLOUDFLY_BAND for the Low band), not above the eye */
	const bool world = wwCloudFlyWorldHeights();
	if ( world ) {
		float lh[32][2];
		wwCloudFlyLayerHeights( wkey, lh );
		std::vector<std::array<float, 2>> h;
		for ( const Draw & d : cur )
			h.push_back( d.in.layer >= 0 && d.in.layer < 32 ? std::array<float, 2>{ lh[d.in.layer][0], lh[d.in.layer][1] }
															 : std::array<float, 2>{ 0.0f, 0.0f } );
		paramsOf( cur, now, redMax, &h, wx.on ? &wx : nullptr, eye[2], s.coverK );
		float pb = 0.0f, pt = 0.0f;
		if ( wwCloudFlyBandPin( pb, pt ) ) {
			now[0].baseM = pb;
			now[0].topM = pt;
		}
	} else {
		paramsOf( cur, now, redMax, nullptr, wx.on ? &wx : nullptr, eye[2], s.coverK );
	}
	{	// lane CLOUD5: the Low band's cloud type from the record's class (DATA flags, thunder), a .recx clouds.type wins
		// lane CLOUD6d: one profile set per weather (spread 0) unless WW_CLOUDVOL_PROFILESET=0 / RED=typemix
		// lane CLOUDTYPE2: the storm signal = the thunder sounds (WW_CLOUDVOL_TYPERULE), -1 = CLOUD5's byte rule (the red)
		unsigned flags = 0, thunder = 0;
		int sounds = 0, precip = 0;
		wwLookdevWeatherClass( flags, thunder, &sounds, &precip );
		lowTypeOf( flags, thunder, wx.on ? wx.type : -1.0f, now[0].type, now[0].typeSpread, wwCloudVolProfileSet(),
			wwCloudVolTypeRule() ? sounds : -1, wwCloudVolPrecipRule() ? precip : -1 );	// lane CLOUDTYPE3: MNAM
	}
	/* lane CLOUDRECX1 (SPEC.md 1.4): the layers' liquidWater / dropletRadius (each band's sigma ratio against its default),
	 * iceFraction, anvil; the weather's evolution, precipitationBase and droplet radius. Nothing set: ratio 1, ice 0, the
	 * draw's defaults (today). Red WW_CLOUD_RECX14_RED: the reader read none of them. */
	WwCloudRecx14Draw r14;
	float bandIce[3] = { 0.0f, 0.0f, 0.0f };
	if ( wx.on ) {
		namespace C = WwCloudRecx14;
		std::vector<C::LayerIn> li;
		for ( const Draw & d : cur ) {
			C::LayerIn x;
			x.band = roleInfo( d.role ).band;
			x.cover = d.cover;
			if ( d.in.layer >= 0 && d.in.layer < 32 ) {
				x.lwc = wx.layerLwc[d.in.layer];
				x.rUm = wx.layerRadius[d.in.layer];
				x.ice = wx.layerIce[d.in.layer];
				x.anvil = wx.layerAnvil[d.in.layer];
				x.type = wx.layerType[d.in.layer];
			}
			li.push_back( x );
		}
		const C::BandsOut bo = C::layersOntoBands( li.data(), int( li.size() ), wx.iceFraction, now[0].type );
		for ( int b = 0; b < 3; b++ ) {
			if ( bo.ratio[b] != 1.0f )
				now[b].density *= bo.ratio[b];
			bandIce[b] = bo.ice[b];
		}
		r14.anvil = bo.anvil;
		r14.evolutionMin = std::max( wx.evolution, 0.0f );
		r14.dropletUm = wx.dropletRadius >= 0.0f ? C::phaseDiameterUm( wx.dropletRadius, WwCloudVolMath::kDropletUm ) : -1.0f;
		if ( wx.precipitationBase >= 0.0f ) {
			r14.shaftSigma = C::shaftSigmaPerKm( std::max( wx.rainRate, 0.0f ), std::max( wx.snowRate, 0.0f ) );
			r14.shaftZ = wx.precipitationBase * kUnitsPerM;	// metres above sea level = world z / kUnitsPerM (the layers' frame)
			r14.virga = r14.shaftZ > eye[2];	// ends above the eye's height: thins out before the ground (the viewer's proxy)
		}
	}

	// the transition: a new weather starts from the parameters shown at the change
	if ( wkey != s.weather ) {
		if ( !s.weather.isEmpty() ) {
			for ( int b = 0; b < 3; b++ )
				s.prev[b] = s.cur[b];
			s.fromLayers = s.map.valid ? s.lastLayers : QVector<WwCloudLayerIn>();
			s.havePrev = true;
		}
		s.weather = wkey;
		s.since.start();
	}
	// WW_CLOUDMAP_TRANSITION=<0..1> freezes the blend (rows, fixtures); WW_CLOUDMAP_FADE=<s> its length, else a snap
	// (the 2D layers change at once in the viewer)
	float t = 1.0f;
	const QString tp = wwEnvStr( "WW_CLOUDMAP_TRANSITION" ).trimmed();
	const float fade = wwEnvStr( "WW_CLOUDMAP_FADE" ).toFloat();
	if ( s.havePrev && !tp.isEmpty() )
		t = std::clamp( tp.toFloat(), 0.0f, 1.0f );
	else if ( s.havePrev && fade > 0.0f && s.since.isValid() )
		t = std::clamp( float( s.since.elapsed() ) / ( 1000.0f * fade ), 0.0f, 1.0f );
	BandParams shown[3];
	for ( int b = 0; b < 3; b++ ) {
		shown[b] = s.havePrev ? lerpParams( s.prev[b], now[b], t ) : now[b];
		if ( s.havePrev && redColor )
			lerpTintColorRed( s.prev[b].tint, now[b].tint, t, shown[b].tint );
	}

	// the layers drawn: this weather's at t, the previous weather's at 1 - t (their JNAM alpha is a parameter too)
	QVector<Draw> ds = cur;
	QVector<float> w( cur.size(), t );
	if ( s.havePrev && t < 1.0f )
		for ( const WwCloudLayerIn & P : s.fromLayers ) {
			WwCloudLayerIn L = P;
			if ( !wwLookdevCloudMesh( scene, L ) )
				continue;
			addDraws( ds, L );
			while ( w.size() < ds.size() )
				w << 1.0f - t;
		}
	if ( !s.havePrev || t >= 1.0f )
		w.fill( 1.0f );

	const int n = wwCloudMapSizeFor( s.tier );
	QString key = QStringLiteral( "%1|%2|%3|%4%5|%6" ).arg( wkey ).arg( n ).arg( double( t ), 0, 'f', 4 )
		.arg( redMax ? QStringLiteral( "max" ) : QString() ).arg( redColor ? QStringLiteral( "color" ) : QString() )
		.arg( ds.size() );
	if ( wx.on )
		key += QStringLiteral( "|wx:" ) + wx.key;	// lane WX1: a file's value moves the map
	key += QStringLiteral( "|k%1,%2,%3" ).arg( double( s.coverK[0] ), 0, 'f', 3 ).arg( double( s.coverK[1] ), 0, 'f', 3 )
		.arg( double( s.coverK[2] ), 0, 'f', 3 );	// SKYLIGHT1 round 2
	for ( const Draw & d : ds )
		key += QStringLiteral( "|%1:%2,%3,%4" ).arg( d.in.layer ).arg( double( d.in.alpha ), 0, 'f', 5 )
			.arg( double( d.in.uvOffset[0] ), 0, 'f', 5 ).arg( double( d.in.uvOffset[1] ), 0, 'f', 5 )
			+ ( d.in.texBlend > 0.0f ? QStringLiteral( "~%1" ).arg( double( d.in.texBlend ), 0, 'f', 4 ) : QString() );

	if ( world )	// lane CLOUD4: the projection follows the heights
		for ( int b = 0; b < 3; b++ )
			key += QStringLiteral( "|w%1,%2" ).arg( double( shown[b].baseM ), 0, 'f', 1 ).arg( double( shown[b].topM ), 0, 'f', 1 );
	const bool variety = wwCloudVolVarietyOn();	// lane CLOUD5
	if ( variety )
		key += QStringLiteral( "|var%1,%2" ).arg( double( shown[0].type ), 0, 'f', 3 ).arg( double( shown[0].typeSpread ), 0, 'f', 3 );

	WwCloudMap & m = s.map;
	/* SKYLIGHT1 (bungo: "they just have the same distance away from me, so they move away as I get closer"): the square
	 * stays where it was laid, so its coverage sits on the world and a cloud ahead grows as the camera nears it; it is laid
	 * again only when the camera is half a half-extent (24 km) from its centre (the map's content is the projection
	 * around the eye either way, so a new anchor needs no rebuild). Red WW_CLOUDMAP_RED=eyesquare: the square under the
	 * camera every frame (before). */
	const bool eyeSquare = red( "eyesquare" );
	const float reanchor = 0.5f * kHalfExtentM * kUnitsPerM;
	if ( eyeSquare || !s.anchored || std::hypot( eye[0] - s.anchor[0], eye[1] - s.anchor[1] ) > reanchor ) {
		s.anchor[0] = eye[0];
		s.anchor[1] = eye[1];
		s.anchored = !eyeSquare;
		if ( !eyeSquare )
			fprintf( stderr, "cloudmap: square=world@%.0f,%.0f (laid again past %.0f m; heights=%s; red WW_CLOUDMAP_RED=eyesquare)\n",
				double( eye[0] ), double( eye[1] ), double( reanchor / kUnitsPerM ), world ? "world" : "eye" );
	}
	m.centerX = s.anchor[0];
	m.centerY = s.anchor[1];
	if ( !red( "domeproj" ) )	// SKYLIGHT1 round 3: the laid map's texels depend on where the square lies
		key += QStringLiteral( "|a%1,%2" ).arg( double( s.anchor[0] ), 0, 'f', 0 ).arg( double( s.anchor[1] ), 0, 'f', 0 );
	const float zRef = world ? std::max( 0.0f, eye[2] ) : eye[2]; // Wave 253: keep cloud deck above high aerial camera so it never slabs below a floating .lodh chunk
	for ( int b = 0; b < 3; b++ ) {
		m.band[b].baseZ = zRef + shown[b].baseM * kUnitsPerM;
		m.band[b].topZ = zRef + shown[b].topM * kUnitsPerM;
		m.band[b].depthZ = ( shown[b].topM - shown[b].baseM ) * kUnitsPerM;
	}
	/* lane CLOUD5: Cloud Variety on: the Low band reaches the tallest type its sky can hold (a cumulonimbus' tower over a
	 * storm); every reader (the march's span, the shadow map's steps, the fly box) takes this one top. shown[] keeps the
	 * band's own top, so a later transition never raises it twice. */
	m.variety = variety;
	if ( variety ) {
		const float tmax = std::min( 1.0f, shown[0].type + shown[0].typeSpread );
		const float depthKm = std::max( shown[0].topM - shown[0].baseM, 1.0f ) / 1000.0f;
		m.band[0].topZ = m.band[0].baseZ
			+ 1000.0f * WwCloudVolMath::typeDepthKm( tmax, depthKm, WwCloudVolMath::kVarTowerKm ) * kUnitsPerM;
	}
	/* lane EMPTY240 R8-4: a map refused because no layer has a zenith cap was tried again every paint (the refusal kept no
	 * key) and made its target again each time (the refusal drops it). That verdict follows the layers' meshes alone, not
	 * the wind: it holds while the weather, size, blend and layer list stay. Red WW_CLOUDMAPMEMO_RED=1: try every paint,
	 * build 82. */
	WW_SWITCH_STATIC( bool, memoRed, wwEnvInt( "WW_CLOUDMAPMEMO_RED" ) == 1 );
	QString shape = QStringLiteral( "%1|%2|%3|%4|%5" ).arg( wkey ).arg( n ).arg( double( t ), 0, 'f', 4 ).arg( ds.size() )
		.arg( red( "domeproj" ) ? 1 : 0 );
	for ( const Draw & d : ds )
		shape += QStringLiteral( "|%1" ).arg( d.in.layer );
	slow.setup = slow.now() - slow.layers;
	if ( !memoRed && !s.refusedShape.isEmpty() && shape == s.refusedShape && !m.valid ) {
		slow.how = "refusal kept (same layers)";
		s.refusedSkips++;
		return s.map;
	}
	if ( WwCloudInShare::mapStale( s.tgt, mapKey(), mapShareWanted() ) )
		s.key.clear();	// lane VKCLOUD10: the target's share state moved or a shutdown took it: its texels are gone, build again
	if ( key != s.key || !m.valid ) {
		slow.how = "built";
		const double buildAt = slow.now();
		struct BuildMark {
			Slow & sl;
			double at;
			~BuildMark() { sl.build = sl.now() - at; }
		} buildMark{ slow, buildAt };
		bool ok = false;
		if ( native ) {
			bool remade = false;
			ok = WwCloudInShare::ensureMapNative( s.tgt, s.texSize, mapKey(), n, 0x8058u /* GL_RGBA8 */, remade );
			if ( ok ) {
				const float covLow = std::clamp( shown[0].coverage, 0.0f, 1.0f );
				const float covMid = std::clamp( shown[1].coverage, 0.0f, 1.0f );
				const float sheetLow = std::clamp( shown[0].sheet, 0.0f, 1.0f );
				const float covHigh = std::clamp( shown[2].coverage, 0.0f, 1.0f );
				const std::uint8_t r8 = std::uint8_t( covLow * 255.0f + 0.5f );
				const std::uint8_t g8 = std::uint8_t( covMid * 255.0f + 0.5f );
				const std::uint8_t b8 = std::uint8_t( sheetLow * 255.0f + 0.5f );
				const std::uint8_t a8 = std::uint8_t( covHigh * 255.0f + 0.5f );
				const std::uint32_t px = std::uint32_t( r8 ) | ( std::uint32_t( g8 ) << 8 ) | ( std::uint32_t( b8 ) << 16 ) | ( std::uint32_t( a8 ) << 24 );
				// Wave 278C: Synthesize a tileable multi-octave 2D weather coverage field (matching Fusion Shaders'
				// CloudCoverage macro variation) instead of a flat constant pixel, cached by (px, n) for 0 ms steady state.
				static std::uint32_t sLastNativePx = 0xFFFFFFFFu;
				static int sLastNativeN = -1;
				if ( remade || px != sLastNativePx || n != sLastNativeN ) {
					std::vector<std::uint32_t> fill( std::size_t( n ) * std::size_t( n ), 0u );
					if ( r8 > 0 || g8 > 0 || a8 > 0 ) {
						auto hash2 = []( int ix, int iy, int seed ) -> float {
							std::uint32_t h = std::uint32_t( ix ) * 374761393u + std::uint32_t( iy ) * 668265263u + std::uint32_t( seed ) * 1442695041u;
							h = ( h ^ ( h >> 13u ) ) * 1274126177u;
							return float( ( h ^ ( h >> 16u ) ) & 0xFFFFu ) * ( 1.0f / 65535.0f );
						};
						auto vnoise = [&]( float x, float y, int period, int seed ) -> float {
							const float fx = std::floor( x ), fy = std::floor( y );
							const float tx = x - fx, ty = y - fy;
							const float ux = tx * tx * ( 3.0f - 2.0f * tx );
							const float uy = ty * ty * ( 3.0f - 2.0f * ty );
							const int x0 = ( int( fx ) % period + period ) % period;
							const int y0 = ( int( fy ) % period + period ) % period;
							const int x1 = ( x0 + 1 ) % period;
							const int y1 = ( y0 + 1 ) % period;
							const float a00 = hash2( x0, y0, seed ), a10 = hash2( x1, y0, seed );
							const float a01 = hash2( x0, y1, seed ), a11 = hash2( x1, y1, seed );
							return ( a00 + ( a10 - a00 ) * ux ) + ( ( a01 + ( a11 - a01 ) * ux ) - ( a00 + ( a10 - a00 ) * ux ) ) * uy;
						};
						auto fbm = [&]( float u, float v, int baseP, int seed ) -> float {
							float sum = 0.0f, amp = 0.55f, norm = 0.0f;
							int p = baseP;
							for ( int o = 0; o < 4; o++ ) {
								sum += amp * vnoise( u * float( p ), v * float( p ), p, seed + o * 17 );
								norm += amp;
								amp *= 0.5f;
								p *= 2;
							}
							return sum / norm; // [0..1], mean ~0.5
						};
						// Shape macro coverage around target mean: clear sky gaps at low/mid coverage, full overcast at 1.0
						auto shapeCov = []( float target, float nVal ) -> std::uint8_t {
							if ( target <= 1e-4f )
								return 0u;
							if ( target >= 0.995f )
								return 255u;
							// Swing amplitude peaks at 50% coverage (distinct broken cumulus cells) and tapers at 0% / 100%
							const float swing = 4.0f * target * ( 1.0f - target );
							const float v = std::clamp( target + ( nVal - 0.5f ) * ( 1.35f * swing + 0.15f ), 0.0f, 1.0f );
							return std::uint8_t( v * 255.0f + 0.5f );
						};
						const float invN = 1.0f / float( std::max( n, 1 ) );
						for ( int y = 0; y < n; y++ ) {
							const float fv = ( float( y ) + 0.5f ) * invN;
							for ( int x = 0; x < n; x++ ) {
								const float fu = ( float( x ) + 0.5f ) * invN;
								const float nLow = fbm( fu, fv, 6, 11 );
								const std::uint8_t cr = shapeCov( covLow, nLow );
								const std::uint8_t cg = ( g8 > 0 ) ? shapeCov( covMid, fbm( fu + 0.37f, fv + 0.19f, 5, 73 ) ) : 0u;
								const std::uint8_t cb = std::uint8_t( float( cr ) * sheetLow + 0.5f );
								const std::uint8_t ca = ( a8 > 0 ) ? shapeCov( covHigh, fbm( fu * 1.5f, fv * 0.5f, 4, 137 ) ) : 0u;
								fill[std::size_t( y ) * std::size_t( n ) + std::size_t( x )] =
									std::uint32_t( cr ) | ( std::uint32_t( cg ) << 8 ) | ( std::uint32_t( cb ) << 16 ) | ( std::uint32_t( ca ) << 24 );
							}
						}
					}
					std::string upWhy;
					ok = WwVkPresent::sharedUploadNative( mapKey(), fill.data(), fill.size() * 4u, 0, -1, false, upWhy );
					if ( ok ) {
						sLastNativePx = px;
						sLastNativeN = n;
					} else {
						why = QString::fromStdString( upWhy );
					}
				}
			} else {
				why = QStringLiteral( "native cloud map target refused" );
			}
		} else {
			Renderer * r = scene->renderer;
			auto fn = r->fn;
			while ( fn->glGetError() != GL_NO_ERROR ) {
			}
			if ( !s.q[0] )
				fn->glGenQueries( 4, s.q );
			s.builds++;
			timeRead( fn, s, 1 - s.cur2, false );
			timeRead( fn, s, s.cur2, true );
			fn->glQueryCounter( s.q[s.cur2 * 2], kTimestamp );
			SavedGl g;
			g.save( fn );
			ok = buildMap( scene, s, ds, w, shown, n, redMax, &why );
			if ( ok )
				echo( fn, s );
			g.restore( fn );
			fn->glQueryCounter( s.q[s.cur2 * 2 + 1], kTimestamp );
			s.pending[s.cur2] = true;
			s.cur2 = 1 - s.cur2;
		}
		if ( !ok ) {
			drop( scene, s );
			say( s, QStringLiteral( "refused(%1)" ).arg( why ) );
			slow.how = "refused";
			s.refusedShape = !s.bindTried && s.worldSkipped > 0 ? shape : QString();	// lane EMPTY240 R8-4
			return s.map;
		}
		s.refusedShape.clear();
		m.valid = true;
		m.stub = false;
		m.size = n;
		m.halfExtent = kHalfExtentM * kUnitsPerM;
		int counts[3] = { 0, 0, 0 };
		for ( const Draw & d : cur )
			if ( d.cover > 0.0f )
				counts[roleInfo( d.role ).band]++;
		for ( int b = 0; b < 3; b++ ) {
			WwCloudBandInfo & bi = m.band[b];
			bi.coverage = shown[b].coverage;
			bi.density = shown[b].density;
			bi.sheet = shown[b].sheet;
			for ( int c = 0; c < 3; c++ )
				bi.tint[c] = shown[b].tint[c];
			bi.layers = counts[b];
			bi.type = shown[b].type;	// lane CLOUD5
			bi.typeSpread = shown[b].typeSpread;
			bi.ice = bandIce[b];	// lane CLOUDRECX1
			bi.coverK = s.coverK[b];	// SKYLIGHT1 round 2
		}
		m.recx14 = r14;
		m.transition = t;
		m.generation++;
		s.key = key;
		for ( int b = 0; b < 3; b++ )
			s.cur[b] = shown[b];
		s.lastLayers = layers;
		int unc = 0;
		for ( const Draw & d : cur )
			unc += d.censused ? 0 : 1;
		say( s, QStringLiteral( "%1 %2x%2 low=%3 mid=%4 high=%5 sheet=%6 layers=%7%8 t=%9%10" ).arg( QLatin1StringView( tierName( s.tier ) ) )
			.arg( n ).arg( double( m.band[0].coverage ), 0, 'f', 3 ).arg( double( m.band[1].coverage ), 0, 'f', 3 )
			.arg( double( m.band[2].coverage ), 0, 'f', 3 ).arg( double( m.band[0].sheet ), 0, 'f', 3 ).arg( cur.size() )
			.arg( unc ? QStringLiteral( " uncensused=%1" ).arg( unc ) : QString() ).arg( double( t ), 0, 'f', 2 )
			.arg( redMax || redColor ? QStringLiteral( " red=%1%2" ).arg( redMax ? "max" : "" ).arg( redColor ? "colorblend" : "" ) : QString() )
			+ ( variety ? QStringLiteral( " type=%1+-%2 lowtop=%3m" ).arg( double( shown[0].type ), 0, 'f', 3 )
							  .arg( double( shown[0].typeSpread ), 0, 'f', 3 )
							  .arg( double( ( m.band[0].topZ - m.band[0].baseZ ) / kUnitsPerM ), 0, 'f', 0 )
						: QString() )
			// SKYLIGHT1 round 2: the texels' coverage factor and where the bands sit (world = metres above sea level)
			+ QStringLiteral( " texels x%1,%2 heights=%3 square=%4,%5" ).arg( double( s.coverK[0] ), 0, 'f', 3 )
				.arg( double( s.coverK[1] ), 0, 'f', 3 ).arg( world ? QStringLiteral( "world" ) : QStringLiteral( "eye" ) )
				.arg( double( s.anchor[0] ), 0, 'f', 0 ).arg( double( s.anchor[1] ), 0, 'f', 0 )
			// SKYLIGHT1 round 3: how the layers were laid, and the density the bands carry
			+ ( red( "domeproj" ) ? QStringLiteral( " laid=dome_projection(red domeproj)" )
				: QStringLiteral( " laid=world(%1 layers on the world, %2 without a zenith cap left out)" ).arg( s.worldLaid )
					.arg( s.worldSkipped ) )
			+ QStringLiteral( " density=low %1 mid %2" ).arg( double( m.band[0].density ), 0, 'f', 2 )
				.arg( double( m.band[1].density ), 0, 'f', 2 ) );
	}
	if ( !native )
		show( scene, s );
	return m;
}
