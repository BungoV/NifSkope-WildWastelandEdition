/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "cellclustergl.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store

#include "cellcluster.h"
#include "gl/celllights.h"
#include "gl/cellunits.h"
#include "gl/celluniform.h"	// lane CELLUNI1
#include "gl/glscene.h"
#include "gl/renderer.h"
#include "features/near/cellbindless.h"     // lane VKOBJ4: WwBl::vkShadeOn
#include "features/vkframe/vkfarcards.h"    // Wave 150D.2: farTexelBufferSetNative
#include "features/vkframe/vkobjmesh.h"     // Wave 151B: directCacheGen()
#include "features/vkframe/vkobjpipe.h"     // lane VKOBJ4: the cluster lists as stores (objBlTexelFill)

#include <QElapsedTimer>
#include <QHash>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

quint64 wwGlPaintCount();	// glview.cpp: frames painted

namespace
{

constexpr int kClusterUnit = WwCellUnit::LightCluster;	// isamplerBuffer (MERGEALL1: was 24, VOLAIR1's AirVol)
constexpr int kTexelsPerLight = 8;  // celllights.cpp's light layout, 4 floats a texel
constexpr int kRebuildsPerFrame = 4;
/* LIGHTCLUSTER1: grids kept per renderer (passes that switch camera or viewport each keep theirs), and how far a
 * TAA jitter may move the projection, in pixels either axis, before the lists are rebuilt. The lists are built
 * padded by the same amount (cellcluster.h jitterPadPx), so a pixel drawn under any jitter within it is covered. */
constexpr int kSlots = 4;
constexpr double kJitterReusePx = 1.0;

struct Key
{
	float proj[16];
	int vp[4];
	float view[13];
	std::uint64_t stamp;
	int count;
	bool operator==( const Key & o ) const { return std::memcmp( this, &o, sizeof( Key ) ) == 0; }
};

struct Settings
{
	bool on = true;
	bool keep = true;   // LIGHTCLUSTER1: grids kept across jitter, camera switches and draws (off/red: one grid, exact key)
	int stats = 0;      // WW_CELL_CLUSTER_STATS=n: a stats line every n frames (0 none)
	WwClusterParams params;
	QString dump;       // lane PERFFIX2 a: WW_CELL_CLUSTER_DUMP=<file>: each build's camera and lights (tests/features/lights/clusterexact)
};

const Settings & settings()
{
	WW_SWITCH_STATIC( Settings, s, []() {
		Settings t;
		t.on = wwEnvStr( "WW_CELL_CLUSTER", QStringLiteral( "1" ) ) != QLatin1String( "0" );
		if ( const int v = wwEnvInt( "WW_CELL_CLUSTER_TILE" ); v > 0 )
			t.params.tilePx = std::clamp( v, 8, 512 );
		if ( const int v = wwEnvInt( "WW_CELL_CLUSTER_SLICES" ); v > 0 )
			t.params.slices = std::clamp( v, 1, 64 );
		if ( const int v = wwEnvInt( "WW_CELL_CLUSTER_MAX" ); v > 0 )
			t.params.maxPerCluster = v;
		// the refuter: slices culled at their middle depth only, so lights near a slice edge go missing
		const QString red = wwEnvStr( "WW_CELL_CLUSTER_RED" );
		t.params.redMidSlice = red.contains( QLatin1String( "midslice" ) );
		// LIGHTCLUSTER1: WW_CELL_CLUSTER_KEEP=0 the switch, WW_CELL_CLUSTER_RED=rebuild the red (both: the old
		// single grid on the exact projection, a rebuild per TAA frame, the buffer re-attached per draw)
		t.keep = wwEnvStr( "WW_CELL_CLUSTER_KEEP", QStringLiteral( "1" ) ) != QLatin1String( "0" )
			&& !red.contains( QLatin1String( "rebuild" ) );
		// lane PERFFIX2 a: the build on one thread with its boxes from the tile edges; the red the old build (same lists)
		t.params.redOldBuild = red.contains( QLatin1String( "oldbuild" ) );	// (WW_CELL_CLUSTER_THREADS1 is the green now)
		t.params.threadsFrom = std::max( wwEnvInt( "WW_CELL_CLUSTER_THREADS_FROM" ), 0 );
		t.dump = wwEnvStr( "WW_CELL_CLUSTER_DUMP" );
		if ( t.keep )
			t.params.jitterPadPx = kJitterReusePx;
		if ( wwEnvIsSet( "WW_CELL_CLUSTER_STATS" ) )
			t.stats = std::max( wwEnvInt( "WW_CELL_CLUSTER_STATS" ), 1 );
		return t;
	}() );
	return s;
}

struct Slot
{
	GLuint buf = 0, tex = 0;
	bool valid = false;
	bool attached = false;  // the buffer is attached to the texture (once per upload, not per draw)
	bool stored = false;    // lane VKOBJ4: buf is a store (WW_VKOBJ_SHADE: objBlTexelFill; the Vulkan runs read it in place)
	Key key = {};           // key.proj is the projection the lists were built with (the jitter anchor)
	WwClusterGrid grid;
	WwClusterScratch scratch;
	quint64 used = 0;
};

struct Stats
{
	quint64 builds = 0, boxesKept = 0, hits = 0, jitterHits = 0, evictions = 0, capped = 0;
	double buildMs = 0.0;
	quint64 lastFrame = ~quint64( 0 );
};

struct ClusterGpu
{
	int units = -1;
	std::array<Slot, kSlots> grids;	// not "slots": a Qt keyword macro
	quint64 tick = 0;
	QElapsedTimer window;   // rebuilds counted per frame-length window
	int rebuilds = 0;
	Stats stats;
};

QHash<const void *, ClusterGpu> & gpus()
{
	static QHash<const void *, ClusterGpu> h;
	return h;
}

QString & lastEcho()
{
	static QString s;
	return s;
}

Key keyFor( Renderer * r, const Transform & vt, const int vp[4], int count, std::uint64_t stamp )
{
	Key k;
	std::memset( &k, 0, sizeof( k ) );
	std::memcpy( k.proj, &r->globalUniforms->projectionMatrix[0][0], sizeof( k.proj ) );
	std::copy( vp, vp + 4, k.vp );
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ )
			k.view[i * 3 + j] = vt.rotation( i, j );
	for ( int i = 0; i < 3; i++ )
		k.view[9 + i] = vt.translation[i];
	k.view[12] = vt.scale;
	k.stamp = stamp;
	k.count = count;
	return k;
}

// The uploaded lights in view space (posView = R p s + t, as Transform applies it).
std::vector<WwClusterLight> viewLights( const std::vector<float> & texels, int count, const Transform & vt )
{
	std::vector<WwClusterLight> out( size_t( std::max( count, 0 ) ) );
	for ( int i = 0; i < count && size_t( i + 1 ) * kTexelsPerLight * 4 <= texels.size(); i++ ) {
		const float * t = texels.data() + size_t( i ) * kTexelsPerLight * 4;
		WwClusterLight & l = out[size_t( i )];
		const Vector3 p = vt * Vector3( t[0], t[1], t[2] );
		const Vector3 d = vt.rotation * Vector3( t[8], t[9], t[10] );
		for ( int k = 0; k < 3; k++ ) {
			l.pos[k] = p[k];
			l.dir[k] = d[k];
		}
		l.radius = double( t[3] ) * double( vt.scale );
		const float shape = t[7];   // cos of the half angle for a spot; -2 omni, -3 hemisphere, -4 box
		l.shape = shape > -1.5f ? 1 : ( shape > -3.5f && shape < -2.5f ) ? 2 : 0;
		l.cosOuter = shape > -1.5f ? shape : -1.0;
		const double len = std::sqrt( l.dir[0] * l.dir[0] + l.dir[1] * l.dir[1] + l.dir[2] * l.dir[2] );
		if ( l.shape != 0 && len > 0.0 )
			for ( double & c : l.dir )
				c /= len;
		else if ( l.shape != 0 )
			l.shape = 0;    // no axis: cull as a sphere
	}
	return out;
}

void echo( const WwClusterGrid & g, int count )
{
	double mean = 0.0;
	int listed = 0;
	for ( int c = 0; c < g.clusterCount(); c++ )
		if ( g.cells[size_t( c ) * 2 + 1] >= 0 )
			listed++;
	if ( listed )
		mean = double( g.refs ) / double( listed );
	const QString line = QStringLiteral( "cell cluster: %1x%2 tiles of %3 px x %4 slices, %5 lights, refs %6, mean list %7, "
		"max list %8, clusters over the cap %9 (flat loop), lights off screen %10, build %11 ms%12" )
		.arg( g.tilesX ).arg( g.tilesY ).arg( g.tilePx ).arg( g.slices ).arg( count ).arg( g.refs )
		.arg( mean, 0, 'f', 1 ).arg( g.maxCount ).arg( g.overflowed ).arg( g.culledOffscreen )
		.arg( g.buildMs, 0, 'f', 3 ).arg( settings().params.redMidSlice ? QStringLiteral( " (RED midslice)" ) : QString() );
	// once per change of what the lists hold, not per frame
	const QString shape = line.section( QStringLiteral( ", build" ), 0, 0 );
	if ( shape != lastEcho().section( QStringLiteral( ", build" ), 0, 0 ) || wwEnvIsSet( "WW_CELL_CLUSTER_ECHO" ) )
		std::fprintf( stderr, "%s\n", qPrintable( line ) );
	lastEcho() = line;
}

bool rebuild( Renderer * r, ClusterGpu & c, Slot & sl, const Key & k, const std::vector<float> & texels, int count, const Transform & vt )
{
	if ( !c.window.isValid() || c.window.elapsed() > 16 ) {
		c.window.start();
		c.rebuilds = 0;
	}
	// a pass that switches cameras draw by draw keeps the flat loop instead of rebuilding per draw
	if ( ++c.rebuilds > kRebuildsPerFrame ) {
		c.stats.capped++;
		return false;
	}
	const quint64 kept = sl.scratch.hits;
	const std::vector<WwClusterLight> lights = viewLights( texels, count, vt );
	sl.valid = wwClusterBuild( k.proj, k.vp, lights, settings().params, sl.grid,
		settings().keep ? &sl.scratch : nullptr );
	/* lane PERFFIX2 a: the build's inputs as text, the first 48 builds of a launch (tests/features/lights/clusterexact replays them
	 * through the old and the new build and compares the lists): proj (16, %a), vp, pad, then per light pos dir radius
	 * shape cosOuter, and the build's ms and refs */
	static int dumped = 0;
	if ( !settings().dump.isEmpty() && dumped < 48 ) {
		if ( FILE * f = std::fopen( qPrintable( settings().dump ), "a" ) ) {
			dumped++;
			std::fprintf( f, "build %d lights %d vp %d %d %d %d pad %a ms %.4f refs %d\n", dumped, int( lights.size() ),
				k.vp[0], k.vp[1], k.vp[2], k.vp[3], settings().params.jitterPadPx, sl.grid.buildMs, sl.grid.refs );
			std::fprintf( f, "proj" );
			for ( float v : k.proj )
				std::fprintf( f, " %a", double( v ) );
			std::fprintf( f, "\n" );
			for ( const WwClusterLight & l : lights )
				std::fprintf( f, "l %a %a %a %a %a %a %a %d %a\n", l.pos[0], l.pos[1], l.pos[2], l.dir[0], l.dir[1], l.dir[2],
					l.radius, l.shape, l.cosOuter );
			std::fclose( f );
		}
	}
	sl.key = k;
	sl.used = ++c.tick;
	if ( !sl.valid )
		return false;
	c.stats.builds++;
	c.stats.boxesKept += sl.scratch.hits - kept;
	c.stats.buildMs += sl.grid.buildMs;
	std::vector<std::int32_t> data;
	data.reserve( sl.grid.cells.size() + sl.grid.index.size() + 1 );
	data.insert( data.end(), sl.grid.cells.begin(), sl.grid.cells.end() );
	data.insert( data.end(), sl.grid.index.begin(), sl.grid.index.end() );
	data.push_back( 0 );    // a buffer texture must have a store
	if ( WwVkPresent::viewIsNative() ) {
		static char sNativeClusterKey = 0;
		std::string why;
		WwVkPresent::farTexelBufferSetNative( reinterpret_cast<std::uintptr_t>( &sNativeClusterKey ),
			data.data(), data.size() * sizeof( std::int32_t ), 0x8235u /* GL_R32I */, why );
		sl.attached = true;
		echo( sl.grid, count );
		return true;
	}
	auto fn = r->fn;
	if ( !sl.tex )
		fn->glGenTextures( 1, &sl.tex );
	// lane VKOBJ4: under WW_VKOBJ_SHADE a store (exported Vulkan memory GL writes; the Vulkan runs read it in place)
	bool moved = false;
	if ( !WwVkPresent::objBlTexelFill( sl.buf, sl.stored, WwBl::vkShadeOn(), { { data.data(), data.size() * sizeof( std::int32_t ) } }, moved ) ) {
		if ( !sl.buf )
			fn->glGenBuffers( 1, &sl.buf );
		fn->glBindBuffer( GL_TEXTURE_BUFFER, sl.buf );
		fn->glBufferData( GL_TEXTURE_BUFFER, GLsizeiptr( data.size() * sizeof( std::int32_t ) ), data.data(), GL_STREAM_DRAW );
		fn->glBindBuffer( GL_TEXTURE_BUFFER, 0 );
	}
	sl.attached = false;
	echo( sl.grid, count );
	return true;
}

// LIGHTCLUSTER1: the same projection but for a TAA jitter (perspective: m[8], m[9]) within kJitterReusePx of the anchor
bool jitterNear( const Key & anchor, const Key & k )
{
	if ( !std::equal( k.vp, k.vp + 4, anchor.vp ) )
		return false;
	for ( int i = 0; i < 16; i++ )
		if ( i != 8 && i != 9 && k.proj[i] != anchor.proj[i] )
			return false;
	if ( k.proj[11] != -1.0f || k.proj[15] != 0.0f )
		return k.proj[8] == anchor.proj[8] && k.proj[9] == anchor.proj[9];   // not a perspective: exact
	const double dx = std::fabs( double( k.proj[8] ) - double( anchor.proj[8] ) ) * 0.5 * double( k.vp[2] );
	const double dy = std::fabs( double( k.proj[9] ) - double( anchor.proj[9] ) ) * 0.5 * double( k.vp[3] );
	return dx <= kJitterReusePx && dy <= kJitterReusePx;
}

bool sameScene( const Key & a, const Key & b )
{
	return std::memcmp( a.view, b.view, sizeof( a.view ) ) == 0 && a.stamp == b.stamp && a.count == b.count;
}

// The slot whose lists serve this draw, rebuilt when they cannot; null keeps the flat loop.
Slot * slotFor( Renderer * r, ClusterGpu & c, const Key & k, const std::vector<float> & texels, int count, const Transform & vt )
{
	Stats & st = c.stats;
	if ( !settings().keep ) {
		// the old path: one grid, the exact key
		Slot & sl = c.grids[0];
		if ( sl.valid && sl.key == k ) {
			st.hits++;
			return &sl;
		}
		return rebuild( r, c, sl, k, texels, count, vt ) ? &sl : nullptr;
	}
	Slot * nearSlot = nullptr;
	for ( Slot & sl : c.grids ) {
		if ( !sl.valid || !jitterNear( sl.key, k ) )
			continue;
		if ( sameScene( sl.key, k ) ) {
			sl.used = ++c.tick;
			st.hits++;
			st.jitterHits += sl.key.proj[8] != k.proj[8] || sl.key.proj[9] != k.proj[9];
			return &sl;
		}
		nearSlot = &sl;
	}
	Key b = k;
	if ( nearSlot ) {
		// the camera or lights moved: new lists under the slot's own projection, so its boxes stay
		std::copy( nearSlot->key.proj, nearSlot->key.proj + 16, b.proj );
		return rebuild( r, c, *nearSlot, b, texels, count, vt ) ? nearSlot : nullptr;
	}
	Slot * lru = &c.grids[0];
	for ( Slot & sl : c.grids )
		if ( !sl.valid || sl.used < lru->used ) {
			lru = &sl;
			if ( !sl.valid )
				break;
		}
	st.evictions += lru->valid;
	return rebuild( r, c, *lru, b, texels, count, vt ) ? lru : nullptr;
}

void statsLine( ClusterGpu & c )
{
	const quint64 f = wwGlPaintCount();
	if ( !settings().stats || f == c.stats.lastFrame || f % quint64( settings().stats ) != 0 )
		return;
	c.stats.lastFrame = f;
	const Stats & s = c.stats;
	std::fprintf( stderr, "cell cluster stats: frame %llu, %s, builds %llu (boxes kept %llu), list reuses %llu (across jitter %llu), "
		"evictions %llu, over the rebuild cap %llu, build ms total %.3f\n", (unsigned long long)f,
		settings().keep ? "keep" : "keep OFF (one grid, exact key)", (unsigned long long)s.builds,
		(unsigned long long)s.boxesKept, (unsigned long long)s.hits, (unsigned long long)s.jitterHits,
		(unsigned long long)s.evictions, (unsigned long long)s.capped, s.buildMs );
}

} // namespace

void wwCellClusterUniforms( Scene * scene, const std::vector<float> * texels, int count, std::uint64_t stamp )
{
	if ( !scene || !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || prog->uniLocation( "cellClusterOn" ) < 0 )
		return;
	auto fn = r->fn;
	WwCellUni::state().red = wwCellUniRed();
	const WwCellUni::Scope uniScope;	// lane CELLUNI1
	ClusterGpu & c = gpus()[r];
	statsLine( c );
	if ( c.units < 0 ) {
		GLint units = 0;
		fn->glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units );	// a unit index is bounded by the combined limit
		c.units = units;
	}
	Slot * sl = nullptr;
	if ( texels && count > 0 && settings().on && c.units > kClusterUnit ) {
		GLint vp[4] = { 0, 0, 0, 0 };
		WwCellUni::viewport( fn, vp );
		const Key k = keyFor( r, scene->view, vp, count, stamp );
		sl = slotFor( r, c, k, *texels, count, scene->view );
	}
	const bool on = sl != nullptr;
	{
		// the last unit stands in on a GPU without kClusterUnit: the sampler must not share unit 0 with BaseMap
		const int unit = std::min( kClusterUnit, c.units - 1 );
		WwCellUni::Units<std::remove_pointer_t<decltype( fn )>> u( fn, wwCellUniDsa() );	// lane CELLUNI1: no query
		u.section();
		u.bind( unit, GL_TEXTURE_BUFFER, on ? sl->tex : 0 );
		if ( on && ( !sl->attached || !settings().keep ) ) {
			u.texBuffer( sl->tex, GL_R32I, sl->buf );
			sl->attached = true;
		}
		u.done();
		prog->uni1i( "cellCluster", unit );
	}
	prog->uni1b( "cellClusterOn", on );
	if ( !on )
		return;
	const WwClusterGrid & g = sl->grid;
	const Transform & vt = scene->view;
	prog->uni4f( "cellClusterDims", FloatVector4( float( g.tilesX ), float( g.tilesY ), float( g.slices ), float( g.tilePx ) ) );
	prog->uni2f( "cellClusterOrigin", float( g.vp[0] ), float( g.vp[1] ) );
	// view depth = -(posView.z) = -(s R[2] . P + t.z)
	prog->uni4f( "cellClusterDepth", FloatVector4( -vt.scale * vt.rotation( 2, 0 ), -vt.scale * vt.rotation( 2, 1 ),
		-vt.scale * vt.rotation( 2, 2 ), -vt.translation[2] ) );
	prog->uni2f( "cellClusterLog", g.logNear, g.sliceScale );
	prog->uni1i( "cellClusterBase", int( g.cells.size() ) );
}

QString wwCellClusterEcho()
{
	return lastEcho();
}

bool wwCellClusterNativeUpdate( Scene * scene, WwCellClusterNative & out )
{
	out = WwCellClusterNative {};
	if ( !scene || !scene->nifModel || !settings().on )
		return false;
	const WwCellLighting * L = wwCellLightsFor( scene->nifModel );
	if ( !L || L->lights.isEmpty() )
		return false;
	int vw = 0, vh = 0;
	if ( !WwVkPresent::viewSize( vw, vh ) || vw < 1 || vh < 1 )
		return false;

	float projArr[16] = {};
	if ( const FloatVector4 * ap = scene->activeProjection() )
		std::memcpy( projArr, ap, sizeof( projArr ) );
	else if ( scene->renderer && scene->renderer->globalUniforms )
		std::memcpy( projArr, &scene->renderer->globalUniforms->projectionMatrix[0][0], sizeof( projArr ) );
	else
		return false;
	const int vp[4] = { 0, 0, vw, vh };
	const Transform & vt = scene->view;
	const std::uint64_t cacheGen = WwVkPresent::directCacheGen();
	const int nL = int( L->lights.size() );
	const WwClusterParams & par = settings().params;

	// Wave 151B: cache native cluster grid + upload when doc, lights, camera, viewport, params & device gen match
	static struct
	{
		const void * doc = nullptr;
		int nL = -1;
		int vw = 0, vh = 0;
		float proj[16] = {};
		float view[16] = {};
		WwClusterParams par {};
		std::uint64_t gen = 0;
		WwCellClusterNative out {};
		bool valid = false;
	} sClusterCache;
	const Matrix4 vm = vt.toMatrix4();
	if ( sClusterCache.valid && sClusterCache.doc == scene->nifModel && sClusterCache.nL == nL
		&& sClusterCache.vw == vw && sClusterCache.vh == vh && sClusterCache.gen == cacheGen
		&& std::memcmp( sClusterCache.proj, projArr, sizeof( projArr ) ) == 0
		&& std::memcmp( sClusterCache.view, vm.data(), sizeof( sClusterCache.view ) ) == 0
		&& std::memcmp( &sClusterCache.par, &par, sizeof( par ) ) == 0 ) {
		out = sClusterCache.out;
		return true;
	}

	std::vector<WwClusterLight> lights;
	lights.reserve( std::size_t( nL ) );
	for ( int i = 0; i < nL; i++ ) {
		const WwCellLight & src = L->lights[i];
		WwClusterLight cl {};
		const Vector3 pv = vt * Vector3( src.pos[0], src.pos[1], src.pos[2] );
		cl.pos[0] = pv[0]; cl.pos[1] = pv[1]; cl.pos[2] = pv[2];
		cl.radius = std::max( src.radius, 1.0f ) * vt.scale;
		const Vector3 dv = vt.rotation * Vector3( src.dir[0], src.dir[1], src.dir[2] );
		cl.dir[0] = dv[0]; cl.dir[1] = dv[1]; cl.dir[2] = dv[2];
		cl.shape = src.shape;
		cl.cosOuter = src.cosOuter;
		lights.push_back( cl );
	}
	static WwClusterGrid sNativeGrid;
	static WwClusterScratch sNativeScratch;
	if ( !wwClusterBuild( projArr, vp, lights, settings().params, sNativeGrid, settings().keep ? &sNativeScratch : nullptr ) )
		return false;

	std::vector<std::int32_t> data;
	data.reserve( sNativeGrid.cells.size() + sNativeGrid.index.size() + 1 );
	data.insert( data.end(), sNativeGrid.cells.begin(), sNativeGrid.cells.end() );
	data.insert( data.end(), sNativeGrid.index.begin(), sNativeGrid.index.end() );
	data.push_back( 0 );

	static char sNativeClusterKey = 0;
	const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( &sNativeClusterKey );
	std::string why;
	if ( !WwVkPresent::farTexelBufferSetNative( key, data.data(), data.size() * sizeof( std::int32_t ), 0x8235u /* GL_R32I */, why ) )
		return false;
	out.bufKey = key;
	out.on = true;
	out.dims[0] = float( sNativeGrid.tilesX );
	out.dims[1] = float( sNativeGrid.tilesY );
	out.dims[2] = float( sNativeGrid.slices );
	out.dims[3] = float( sNativeGrid.tilePx );
	out.origin[0] = float( sNativeGrid.vp[0] );
	out.origin[1] = float( sNativeGrid.vp[1] );
	out.depth[0] = -vt.scale * vt.rotation( 2, 0 );
	out.depth[1] = -vt.scale * vt.rotation( 2, 1 );
	out.depth[2] = -vt.scale * vt.rotation( 2, 2 );
	out.depth[3] = -vt.translation[2];
	out.log[0] = sNativeGrid.logNear;
	out.log[1] = sNativeGrid.sliceScale;
	out.base = int( sNativeGrid.cells.size() );
	sClusterCache.doc = scene->nifModel;
	sClusterCache.nL = nL;
	sClusterCache.vw = vw;
	sClusterCache.vh = vh;
	std::memcpy( sClusterCache.proj, projArr, sizeof( projArr ) );
	std::memcpy( sClusterCache.view, vm.data(), sizeof( sClusterCache.view ) );
	sClusterCache.par = par;
	sClusterCache.gen = cacheGen;
	sClusterCache.out = out;
	sClusterCache.valid = true;
	return true;
}

std::uintptr_t wwCellClusterNativeUpdate( Scene * scene, bool & outOn )
{
	WwCellClusterNative cn {};
	wwCellClusterNativeUpdate( scene, cn );
	outOn = cn.on;
	return cn.bufKey;
}
