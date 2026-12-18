/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "features/shadows/shadowset.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED

#include "gl/cellunits.h"	// lane HARNESSMIN1 (testint): the terrain/contact maps registered on 31/32
#include "gl/celluniform.h"	// lane CELLUNI2
#include "features/shared/glstatememo.h"	// lane EMPTY240 R11-2: the contact pass's state reads kept
#include "features/shared/camunired.h"	// lane EMPTY240 R12-1: the sun path's key strings kept
#include "features/clouds/cloudshadow.h"	// lane CLOUD3: the clouds' shadow map joins the composition
#include "gl/celllooks.h"	// lane GAPLOOK1: the contact far tier's switch
#include "features/sky/skyephem.h"	// lane EPHEM1: FO4CS Solar's sun + moon arithmetic
#include "features/sky/skyplacerun.h"	// lane INTSKY1: the worldspace's place (location)
#include "features/post/gametaa.h"
#include "features/shadows/sunshadow.h"	// lane SHADOWSHIMMER1: the stable shadows' red
#include "features/shadows/sunshadowfit.h"	// lane PERFFIX2 b: the cascade count per tier
#include "features/reflections/cellssr.h"		// the cell view's shared opaque pass (contact shadows read its depth)
#include "gl/glnode.h"
#include "gl/glscene.h"
#include "gl/glshape.h"
#include "gl/lookdevstage.h"
#include "gl/renderer.h"
#include "harnesswindow.h"
#include "features/far-lod/impostorchunk.h"	// lane FAR5: the far cards as terrain-shadow casters
#include "features/far-lod/lodpreview.h"	// lane PERFLOAD1 P10: the preview's ring alone and near grid
#include "features/water/cellwater.h"	// lane FOGTERRAIN3: the water shapes the ground fog stands on
#include "gl/fogterrain.h"	// lane FOGTERRAIN1: the ground fog's low-pass terrain (FOGTERRAIN2: its own job here)
#include "features/shared/cellpasstime.h"	// lane PERFFIX2: the contact sub-timer
#include "features/shadows/contactlines.h"	// lane PERFFIX2: the contact march's line layout (ww_contact.comp)
#include "features/vkframe/vkpresent.h"	// lane VKLIGHT1: the contact lines on the present device

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_3_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QSettings>
#include <QStringList>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <future>
#include <limits>
#include <vector>

/* See shadowset.h. Design sources (ported, written fresh for OpenGL): FO4CS docs/plans/unified-shadows-plan.md
 * (the composition), far-field-shadows-plan.md (the sweep, its cadence and failure contract),
 * DirectionalShadowCascadePolicy.h (the filter law), SunSync.h (one sun). */

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr float kNoHeight = -1.0e30f;
constexpr double kSunRadius = 0.265;	// degrees: the penumbra's half-angle
constexpr double kRelatch = 0.25;	// degrees: the sun moved this far -> a new sweep
constexpr int kUploadBytes = 512 * 1024;	// the finished map goes up this much a frame
constexpr double kLatitude = 42.36;	// Boston
constexpr float kContactReach = 48.0f;	// lane FIX1101A: the near contact march's reach inside the cascades (game units)

const char * const kCascadeKey = "Settings/Render/Scene/Shadow Cascade Quality";
const char * const kContactKey = "Settings/Render/Scene/Contact Shadows";
const char * const kTerrainKey = "Settings/Render/Scene/Terrain Shadows";
const char * const kSunPathKey = "Settings/Render/Scene/Sun Path";
const char * const kParKey = "Settings/Render/Scene/FO4CS-Level Shadows";
const char * const kParKey2 = "Settings/Render/Scene/FO4CS-Level Shadows2";	// lane DEFAULTS1: ships on
const char * const kDistanceKey = "Settings/Render/Scene/Shadow Distance";
const char * const kParNames[14] = { "dist", "cradius", "cphase", "cslope", "contact", "objlod", "near", "pen", "lowsun",
	"moon", "tslope", "dim", "temporal", "fogtail" };

struct GpuTimer
{
	unsigned int q[4] = { 0, 0, 0, 0 };	// lane TERRSHADOW1: two slots of begin/end GL_TIMESTAMP counters
	bool pending[2] = { false, false };
	int cur = 0;
	double ms = -1.0;
};

//! a terrain shape as the worker sees it: implicitly shared copies (the render thread may replace its own)
struct TerrSrc
{
	Transform xf;
	QVector<Vector3> verts;
	QVector<Triangle> tris;
	float cut[4] = { 1.0f, 1.0f, 0.0f, 0.0f };	// lane OBJLODSHADOW1: triangles centred in this XY rect skipped (x0 > x1: none)
	bool obj = false;	// lane FAR5: an object-LOD or card caster (not in the terrain-only heights)
	bool nearOut = false;	// SHAFTS1b: a card pyramid not wholly inside the near window: the near tier skips it
};

struct Terrain
{
	// the grid
	int N = 0;
	double T = 160.0, x0 = 0, y0 = 0, cx = 1e300, cy = 1e300;
	std::vector<float> H;
	float zmin = 0, zmax = 0;
	// the encoded range: a pad below the lowest terrain so a shadow height decays past it onto the receivers
	// below (lane TERRSHADOW1: S under zmin clamped to zmin made the shadow never end over lower ground)
	float encLo = 0, encSpan = 1;
	quint64 sig = 0;
	int shapes = 0, tris = 0;
	double rasterMs = 0;
	int checkIn = 0;

	// the sweep in flight
	bool running = false;
	int line = 0;
	double dir[2] = { 1, 0 }, tanLo = 0, tanHi = 0, elev = 0, az = 0, latched[3] = { 0, 0, 1 };
	bool majorX = true;
	int sMaj = 1;
	double vMin = 0, stepLen = 1;
	std::vector<float> gLo, gHi, nLo;	// the rays' horizons (lo, hi limb); the line's heights
	std::vector<std::uint16_t> out;
	double sweepMs = 0, frameMs = 0;
	int linesPerFrame = 0;
	quint64 sweepSig = 0;
	float swLo = 0, swSpan = 1;	// the encoded range, latched at the sweep's start

	// published (the front texture)
	bool valid = false;
	int pubN = 0;
	double pubX0 = 0, pubY0 = 0, pubT = 1, pubElev = 0, pubAz = 0, pubTanLo = 0, pubTanHi = 0, pubDir[2] = { 1, 0 };
	float pubZmin = 0, pubSpan = 1;
	std::vector<std::uint16_t> pubOut;
	int sweeps = 0;

	// the render thread's side of the worker: the set to raster next, the upload in flight, the frame costs
	std::vector<TerrSrc> src;
	bool needRaster = false;
	int setShapes = 0;
	bool uploading = false;
	int upRow = 0;
	double frameMax = 0, upMs = 0;
	int frames = 0;

	// lane SHADOWPAR1: the near tier (its own grid under the far map in the same texture), the object-LOD casters
	int Nn = 0;
	double nT = 64.0, nx0 = 0, ny0 = 0, ncx = 1e300, ncy = 1e300;
	int pubNn = 0;
	double pubNX0 = 0, pubNY0 = 0, pubNT = 64.0;
	int objLod = 0;		// the far object-LOD shapes in the set (casters)
	bool objOn = false;
	int objSkipped = 0;	// lane OBJLODSHADOW1: object-LOD shapes wholly inside the cut (not casters)
	float objCut[4] = { 1.0f, 1.0f, 0.0f, 0.0f };	// the loaded LAND grown by the cascades' reach (x0 > x1: none)
	double objReach = 0;
	float strength = 1.0f;	// the low sun's fade / the moon's strength
	bool blended = false;	// the last published map blended with the one before (temporal)
	// lane FAR5: extra far-grid blocks under the tiers: 1 = the terrain-only heights (slope, ground band), 2 = also
	// the terrain-only sweep (what an elevated receiver sees without the object-LOD casters)
	int extra = 0, Nx = 0, pubExtra = 0;
	// lane FAR6: per ray the height of the caster that set the lower-limb horizon, per texel encoded (the self-test)
	std::vector<float> gCast;
	std::vector<std::uint16_t> castOut;
	bool wantCast = false;
	int cards = -1;	// far cards cast this set (-1: Far tree card shadows off)
	int cardsCut = 0;	// SHAFTS1b: card pyramids dropped, their base outside the near tier (-1: red nocut)

	// GL
	const void * ctx = nullptr;
	unsigned int tex[2] = { 0, 0 };
	int texN = 0, texNn = 0, texNx = 0;
	int front = 0;
	QString last = QStringLiteral( "off" );
};

//! the raster and the sweep run here, off the render thread (lane TERRSHADOW1: 600 ms of CPU at Ultra stalled a
//! frame); the render thread hands it a grid, a set and a sun, and uploads the finished map a band a frame
struct TerrJob
{
	Terrain w;	// the CPU half only: grid, heights, sweep, out
	Terrain wn;	// lane SHADOWPAR1: the near tier (N 0 = off), seeded from w at its upwind edge
	std::vector<TerrSrc> src, srcKept;	// the set to raster; the last one, kept for the near tier's re-raster
	bool raster = false, rasterNear = false, flip = false, nodecay = false;
	bool temporal = false;	// blend with the last result (FO4CS: 0.5, only under a temporal AA)
	bool blended = false;
	std::vector<std::uint16_t> prevOut, prevNear;
	int prevN = 0, prevNn = 0;
	double prevX0 = 0, prevY0 = 0, prevNX0 = 0, prevNY0 = 0;
	double toSun[3] = { 0, 0, 1 };
	std::future<void> fut;
	bool busy = false;
	std::atomic<bool> stop { false };
	double workMs = 0;
	// lane FAR5: the extra blocks (Terrain::extra): the terrain-only raster + sweep, the encoded heights
	int extra = 0;
	Terrain w0;
	std::vector<std::uint16_t> hOut;
};

//! lane FOGTERRAIN2: the ground fog's terrain grid has its own worker (it lived inside the shadow job, so it was gone at
//! night and with terrain shadows off): terrain-only heights, rastered and low-passed while the air pass asks for them
struct FogJob
{
	Terrain t;	// the raster, freed once low-passed
	std::vector<TerrSrc> next, src;	// the set last collected; the set in flight
	// lane FOGTERRAIN3: the water shapes (raised over the terrain), the fine level's window and what the red leaves out
	std::vector<TerrSrc> nextWater, srcWater;
	Terrain ft;	// the fine level's raster (window set at dispatch)
	double fx = 1e300, fy = 1e300;
	bool water = true, fine = true;
	WwFogTerrGrid grid;
	std::future<void> fut;
	std::atomic<bool> stop { false };
	bool busy = false, haveGrid = false;
	quint64 sig = 0, rastered = 0;	// the set (and window) now; the one the grid in flight or in use was made from
	double cx = 1e300, cy = 1e300;
	int checkIn = 0, shapes = 0;
	double ms = 0;
};

struct Contact
{
	const void * ctx = nullptr;
	unsigned int tex = 0, fbo = 0;
	int w = 0, h = 0, fullW = 0, fullH = 0;
	bool valid = false;
	const void * doc = nullptr;
	QString last = QStringLiteral( "off" );
	// lane GAPLOOK1 (C7): the far tier's coarse depth (RGBA32F) and coarse mask (R8)
	unsigned int farDepth = 0, farDepthFbo = 0, farMask = 0, farMaskFbo = 0;
	int fw = 0, fh = 0;
	float reach = 0.0f;	// lane FIX1101A: the near march's world reach inside the cascades (0 = the whole march)
	// lane PERFFIX2 (item 7): the half-size mask upsampled to full size by depth (R8), when it is valid this frame
	unsigned int up = 0, upFbo = 0;
	int upW = 0, upH = 0;
	bool upValid = false;
	// lane EMPTY240 R11-2: the target shape that passed its status check (0: ask) and the pass's entry state
	quint64 okKey = 0;
	WwGlMemo<GLint, 10> entry;
};

struct SetState
{
	bool init = false;
	quint64 liveGen = 0;	// lane TESTDRIVER1: the switch generation last read
	int cascade = 0, contact = 0, terrain = 0, sunPath = 0;
	bool pinCascade = false, pinContact = false, pinTerrain = false, pinSunPath = false;
	bool sunPin = false;
	int par = 0;		// lane SHADOWPAR1: the WwShadowPar mask
	unsigned frame = 0;
	float airAmb = 0.3f;
	bool pinPar = false, pinDist = false;
	double dist = 24000.0;	// DEBUGVIEW1 item 4: bungo 11-11, his FO4CS setting (~24k; FO4CS code default 14000 = red WW_SHADOW_DIST_RED=1)
	const char * distSrc = "default";
	double pinElev = 0, pinAz = 0;
	int view = 0;
	bool sync = false;
	bool terrainAll = false;	// WW_SHADOW_TERRAIN_ALL=1: every visible shape is terrain (the known-answer fixtures)
	QString dump, echo;
	QStringList reds;
	bool csmSeen = false;	// lane SHADOWBAND1: the cascades were valid at the last receiver upload (the far contact tier)
	bool unitsOk = true;
	int unitsChecked = 0;

	Terrain t;
	TerrJob job;
	FogJob fog;	// lane FOGTERRAIN2
	bool terrWants = false;	// fix 10-22: the last frame found the map stale (a sweep owed or running)
	Contact c;
	GpuTimer tmTerrain, tmContact;
	double lastElevReal = 0, lastElevShaded = 0, lastElevEngine = 0, lastDiscEngine = 0;
	QString sunLast = QStringLiteral( "engine" );
};

int tierFrom( const QString & e )
{
	bool ok = false;
	const int v = e.trimmed().toInt( &ok );
	if ( ok )
		return std::clamp( v, 0, 4 );
	const QString l = e.trimmed().toLower();
	return l == QLatin1StringView( "low" ) ? 1 : l == QLatin1StringView( "medium" ) ? 2 : l == QLatin1StringView( "high" ) ? 3
		: l == QLatin1StringView( "ultra" ) ? 4 : 0;
}

SetState & ss()
{
	static SetState s;
	// lane TESTDRIVER1: a live set of these switches re-reads them (pins and or-ed reds back to their defaults first)
	if ( !s.init || wwSwitchMovedFor( s.liveGen, { "WW_SHADOW_", "WW_SUNPATH" } ) ) {
		s.init = true;
		s.liveGen = wwSwitchGen();
		{
			const SetState d {};
			s.cascade = d.cascade;
			s.contact = d.contact;
			s.terrain = d.terrain;
			s.sunPath = d.sunPath;
			s.pinCascade = d.pinCascade;
			s.pinContact = d.pinContact;
			s.pinTerrain = d.pinTerrain;
			s.pinSunPath = d.pinSunPath;
			s.sunPin = d.sunPin;
			s.pinElev = d.pinElev;
			s.pinAz = d.pinAz;
		}
		QSettings q;
		auto tier = [&q]( const char * env, const char * key, int & v, bool & pin ) {
			const QString e = wwEnvStr( env );
			if ( !e.trimmed().isEmpty() ) {
				v = tierFrom( e );
				pin = true;
			} else if ( wwHarnessRun() ) {
				v = 0;	// a harness measures what it pins
				pin = true;
			} else {
				v = std::clamp( q.value( QLatin1StringView( key ), 0 ).toInt(), 0, 4 );
			}
		};
		tier( "WW_SHADOW_CASCADE", kCascadeKey, s.cascade, s.pinCascade );
		tier( "WW_SHADOW_CONTACT", kContactKey, s.contact, s.pinContact );
		tier( "WW_SHADOW_TERRAIN", kTerrainKey, s.terrain, s.pinTerrain );
		tier( "WW_SUNPATH", kSunPathKey, s.sunPath, s.pinSunPath );
		s.sunPath = std::clamp( s.sunPath, 0, 1 );
		// lane SHADOWPAR1: the parity mask (row Off / On) and the Shadow Distance slider
		const QString pe = wwEnvStr( "WW_SHADOW_PAR" ).trimmed().toLower();
		if ( !pe.isEmpty() ) {
			s.pinPar = true;
			bool ok = false;
			const int m = pe.toInt( &ok );
			if ( pe == QLatin1StringView( "all" ) )
				s.par = WwParAll;
			else if ( ok )
				s.par = m & WwParAll;
			else
				for ( const QString & n : pe.split( QChar( ',' ), Qt::SkipEmptyParts ) )
					for ( int i = 0; i < 14; i++ )
						if ( n.trimmed() == QLatin1StringView( kParNames[i] ) )
							s.par |= 1 << i;
		} else if ( wwHarnessRun() ) {
			s.pinPar = true;
		} else {
			// lane DEFAULTS1: the Fusion Shaders shadow rules ship on (new key); WW_DEFAULTS1_RED=1 = the old row
			s.par = ( wwEnvInt( "WW_DEFAULTS1_RED" ) == 1 ? q.value( QLatin1StringView( kParKey ), 0 ).toInt()
				: q.value( QLatin1StringView( kParKey2 ), 1 ).toInt() ) != 0 ? WwParAll : 0;
		}
		bool dok = false;
		const double de = wwEnvStr( "WW_SHADOW_DISTANCE" ).toDouble( &dok );
		// DEBUGVIEW1 item 4: the default reach is bungo's FO4CS fCascadeShadowDistanceUnits (~24k); FO4CS's code default is 14000 (the red)
		const bool distRed = wwEnvInt( "WW_SHADOW_DIST_RED" ) == 1;
		const double distDef = distRed ? 14000.0 : 24000.0;
		s.dist = distDef;
		s.distSrc = distRed ? "red 14000 (WW_SHADOW_DIST_RED; FO4CS code default)" : "bungo 11-11 (FO4CS user setting ~24k; FO4CS code default 14000)";
		if ( dok ) {
			s.dist = std::clamp( de, 2000.0, 24000.0 );
			s.pinDist = true;
			s.distSrc = "WW_SHADOW_DISTANCE";
		} else if ( !wwHarnessRun() && q.contains( QLatin1StringView( kDistanceKey ) ) ) {
			s.dist = std::clamp( q.value( QLatin1StringView( kDistanceKey ), distDef ).toDouble(), 2000.0, 24000.0 );
			s.distSrc = "saved Shadow Distance setting";
		}
		const QStringList pin = wwEnvStr( "WW_SUNPATH_PIN" ).split( QChar( ',' ), Qt::SkipEmptyParts );
		if ( pin.size() == 2 ) {
			bool a = false, b = false;
			s.pinElev = pin.at( 0 ).toDouble( &a );
			s.pinAz = pin.at( 1 ).toDouble( &b );
			s.sunPin = a && b;
		}
		s.view = wwEnvStr( "WW_SHADOW_VIEW" ).toInt();
		s.sync = wwEnvStr( "WW_SHADOW_TERRAIN_SYNC" ) == QLatin1StringView( "1" );
		s.terrainAll = wwEnvStr( "WW_SHADOW_TERRAIN_ALL" ) == QLatin1StringView( "1" );
		s.dump = wwEnvStr( "WW_SHADOW_DUMP" ).trimmed();
		if ( !QDir::isAbsolutePath( s.dump ) )
			s.dump.clear();
		s.echo = wwEnvStr( "WW_SHADOW_ECHO" ).trimmed();
		if ( !QDir::isAbsolutePath( s.echo ) )
			s.echo.clear();
		s.reds = wwEnvStr( "WW_SHADOW_RED" ).split( QChar( ',' ), Qt::SkipEmptyParts );
		for ( QString & r : s.reds )
			r = r.trimmed().toLower();
	}
	return s;
}

void setTier( int & v, int tier, bool pin, const char * key )
{
	v = std::clamp( tier, 0, 4 );
	if ( !pin )
		QSettings().setValue( QLatin1StringView( key ), v );
}

double dot3( const double * a, const double * b )
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

bool norm3( double * v )
{
	const double l = std::sqrt( dot3( v, v ) );
	if ( l < 1e-12 )
		return false;
	for ( int i = 0; i < 3; i++ )
		v[i] /= l;
	return true;
}

// ---- GPU timers (read a frame late, never stall) ----
// Timestamp pairs, not GL_TIME_ELAPSED: elapsed queries cannot nest, and a producer's End closed the frame
// timer (WW_RENDER_GPUMS, glview.cpp) early, so the frame read ~13 ms with contact shadows on.
// Red WW_SHADOW_RED=elapsedtimer brings the elapsed query back.
namespace {
constexpr GLenum kTimeElapsed = 0x88BF;
constexpr GLenum kTimestamp = 0x8E28;
bool elapsedRed()
{
	WW_SWITCH_STATIC( bool, r, wwEnvStr( "WW_SHADOW_RED" ).split( QChar( ',' ) ).contains( QStringLiteral( "elapsedtimer" ) ) );
	return r;
}
void timerRead( NifSkopeOpenGLContext::GLFunctions * fn, GpuTimer & t, int slot, bool wait )
{
	if ( !t.pending[slot] )
		return;
	const GLuint last = elapsedRed() ? t.q[slot * 2] : t.q[slot * 2 + 1];
	if ( !wait || !wwSyncRed() ) {	// lane PERFFIX6: an unfinished query is read next frame
		GLuint avail = 0;
		fn->glGetQueryObjectuiv( last, GL_QUERY_RESULT_AVAILABLE, &avail );
		if ( !avail )
			return;
	}
	if ( elapsedRed() ) {
		GLuint ns = 0;
		fn->glGetQueryObjectuiv( t.q[slot * 2], GL_QUERY_RESULT, &ns );
		t.ms = double( ns ) * 1e-6;
	} else {
		GLuint64 a = 0, b = 0;
		fn->glGetQueryObjectui64v( t.q[slot * 2], GL_QUERY_RESULT, &a );
		fn->glGetQueryObjectui64v( t.q[slot * 2 + 1], GL_QUERY_RESULT, &b );
		t.ms = b > a ? double( b - a ) * 1e-6 : 0.0;
	}
	t.pending[slot] = false;
}
}

void timerBegin( NifSkopeOpenGLContext::GLFunctions * fn, GpuTimer & t )
{
	if ( !t.q[0] )
		fn->glGenQueries( 4, t.q );
	timerRead( fn, t, 1 - t.cur, false );
	timerRead( fn, t, t.cur, true );	// both in flight: take the older one (a wait of at most a frame)
	if ( elapsedRed() )
		fn->glBeginQuery( kTimeElapsed, t.q[t.cur * 2] );
	else
		fn->glQueryCounter( t.q[t.cur * 2], kTimestamp );
}

void timerEnd( NifSkopeOpenGLContext::GLFunctions * fn, GpuTimer & t )
{
	if ( elapsedRed() )
		fn->glEndQuery( kTimeElapsed );
	else
		fn->glQueryCounter( t.q[t.cur * 2 + 1], kTimestamp );
	t.pending[t.cur] = true;
	t.cur = 1 - t.cur;
}

bool unitsOk( NifSkopeOpenGLContext::GLFunctions * fn )
{
	SetState & s = ss();
	if ( !s.unitsChecked ) {
		GLint units = 0;
		fn->glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units );	// lane HARNESSMIN1: a unit index is bindable up to combined - 1
		s.unitsOk = units > WwCellUnit::ContactShadow;
		s.unitsChecked = 1;
	}
	return s.unitsOk;
}

// ---- (C) terrain ----

struct TerrPreset
{
	int N;
	double T;
};

TerrPreset terrPreset( int tier )
{
	switch ( tier ) {
	case 1: return { 512, 160.0 };	// 82 k units across
	case 2: return { 1024, 160.0 };	// 164 k
	case 3: return { 2048, 160.0 };	// 328 k
	default: return { 4096, 128.0 };	// 524 k
	}
}

//! a terrain shape: the cells' LAND (under a node named "ground") or the far LOD's terrain
bool isTerrainShape( const Shape * sh )
{
	if ( ss().terrainAll )
		return true;
	if ( sh->getName().startsWith( QLatin1StringView( "FarLOD terrain" ) )
		|| sh->getName().startsWith( QLatin1StringView( "TerrainLOD" ) ) )
		return true;
	for ( const Node * p = sh->parentNode(); p; p = p->parentNode() ) {
		const QString & n = p->getName();
		if ( n.compare( QLatin1StringView( "ground" ), Qt::CaseInsensitive ) == 0 || n.startsWith( QLatin1StringView( "FarLOD terrain" ) ) )
			return true;
	}
	return false;
}

/*! lane SHADOWPAR1: a far object-LOD shape (FO4CS's far map casters: the LOD objects, radius >= 128): named under a
 *  "FarLOD " node that is not the terrain's or the water's */
bool isObjLodShape( const Shape * sh )
{
	bool lod = false;
	for ( const Node * p = sh; p; p = p->parentNode() ) {
		const QString & n = p->getName();
		if ( n.startsWith( QLatin1StringView( "FarLOD water" ) ) || n.startsWith( QLatin1StringView( "FarLOD terrain" ) ) )
			return false;
		if ( n.startsWith( QLatin1StringView( "FarLOD " ) ) )
			lod = true;
	}
	return lod;
}

constexpr int kObjBudget = 1500;	// FO4CS iFarMapCasterBudget: first come in the scene's walk, no sort
constexpr float kObjMinRadius = 128.0f;

//! lane OBJLODSHADOW1: a loaded cell's own LAND (under "ground", not the far field's terrain)
bool isLoadedLand( const Shape * sh )
{
	if ( ss().terrainAll || sh->getName().startsWith( QLatin1StringView( "FarLOD" ) ) )
		return false;
	bool ground = false;
	for ( const Node * p = sh->parentNode(); p; p = p->parentNode() ) {
		const QString & n = p->getName();
		if ( n.startsWith( QLatin1StringView( "FarLOD" ) ) )
			return false;
		if ( n.compare( QLatin1StringView( "ground" ), Qt::CaseInsensitive ) == 0 )
			ground = true;
	}
	return ground;
}

/*! lane OBJLODSHADOW1: where object LOD may not cast -- the loaded LAND's XY box grown by the cascades' reach. The
 *  cascades already shadow every object there (the far-LOD shapes too); a height column on top of them shadowed the
 *  objects' own surfaces and the ground under them (BATCH1: 81 % of the frame). FO4CS's far map is the same band:
 *  authority 1 - fade, nothing inside the cascades. Red WW_SHADOW_RED=objlodall: every object-LOD shape casts. */
void objLodCut( Scene * scene, float cut[4], double & reach )
{
	cut[0] = cut[1] = 1.0f;
	cut[2] = cut[3] = 0.0f;
	WwCascadePreset p;
	reach = wwShadowCascadePreset( p ) ? p.D : 0.0;
	if ( wwShadowRed( "objlodall" ) )
		return;
	float lo[2] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
	float hi[2] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
	for ( Node * node : scene->nodes.list() ) {
		const Shape * sh = dynamic_cast<const Shape *>( node );
		if ( !sh || !sh->isVisible() || sh->verts.isEmpty() || !isLoadedLand( sh ) || wwShadowPreviewDrops( scene, sh ) )
			continue;
		const Transform w = sh->worldTrans();
		for ( const Vector3 & v : sh->verts ) {
			const Vector3 q = w * v;
			for ( int k = 0; k < 2; k++ ) {
				lo[k] = std::min( lo[k], q[k] );
				hi[k] = std::max( hi[k], q[k] );
			}
		}
	}
	if ( lo[0] > hi[0] )
		return;	// no loaded LAND: nothing is drawn at full detail
	cut[0] = float( lo[0] - reach );
	cut[1] = float( lo[1] - reach );
	cut[2] = float( hi[0] + reach );
	cut[3] = float( hi[1] + reach );
}

void collectTerrain( Scene * scene, std::vector<const Shape *> & out, std::vector<char> & isObj, quint64 & sig, bool objLod,
	int & objCount, int & objSkipped, const float cut[4] )
{
	out.clear();
	isObj.clear();
	objCount = 0;
	objSkipped = 0;
	sig = 1469598103934665603ull;
	auto mix = [&sig]( quint64 v ) {
		sig ^= v;
		sig *= 1099511628211ull;
	};
	const bool cutOn = cut[0] <= cut[2];
	for ( Node * node : scene->nodes.list() ) {
		const Shape * sh = dynamic_cast<const Shape *>( node );
		if ( !sh || !sh->isVisible() || sh->verts.isEmpty() || sh->triangles.isEmpty() || wwShadowPreviewDrops( scene, sh ) )
			continue;
		const bool terr = isTerrainShape( sh );
		if ( !terr ) {
			if ( !objLod || objCount >= kObjBudget || !isObjLodShape( sh ) )
				continue;
			const BoundSphere b = sh->bounds();
			if ( b.radius < kObjMinRadius )
				continue;
			if ( cutOn && b.center[0] - b.radius >= cut[0] && b.center[0] + b.radius <= cut[2]
				&& b.center[1] - b.radius >= cut[1] && b.center[1] + b.radius <= cut[3] ) {
				objSkipped++;	// wholly inside: no caster, no budget spent
				continue;
			}
			objCount++;
		}
		out.push_back( sh );
		isObj.push_back( terr ? 0 : 1 );
		const Transform & w = sh->worldTrans();
		mix( quint64( reinterpret_cast<quintptr>( sh ) ) );
		mix( quint64( sh->verts.size() ) );
		mix( quint64( sh->triangles.size() ) );
		quint32 b[4];
		const float f[4] = { w.translation[0], w.translation[1], w.translation[2], w.scale };
		std::memcpy( b, f, sizeof( b ) );
		for ( quint32 v : b )
			mix( v );
	}
	mix( quint64( out.size() ) );
	mix( quint64( objLod ? 1 : 0 ) );
	quint32 c[4];
	std::memcpy( c, cut, sizeof( c ) );
	for ( quint32 v : c )
		mix( v );
}

//! the heights at the texel centres (point samples of the surface; the max where surfaces overlap)
void rasterTerrain( Terrain & t, const std::vector<TerrSrc> & shapes, const std::atomic<bool> & stop, bool nearTier = false )
{
	QElapsedTimer tm;
	tm.start();
	const int N = t.N;
	t.H.assign( size_t( N ) * size_t( N ), kNoHeight );
	t.tris = 0;
	std::vector<Vector3> w;
	for ( const TerrSrc & sh : shapes ) {
		if ( stop.load( std::memory_order_relaxed ) )
			return;
		if ( nearTier && sh.nearOut )
			continue;
		const Transform & xf = sh.xf;
		w.resize( size_t( sh.verts.size() ) );
		for ( qsizetype v = 0; v < sh.verts.size(); v++ )
			w[size_t( v )] = xf * sh.verts.at( v );
		const bool cutOn = sh.cut[0] <= sh.cut[2];
		for ( const Triangle & tri : sh.tris ) {
			if ( tri[0] >= w.size() || tri[1] >= w.size() || tri[2] >= w.size() )
				continue;
			const Vector3 & a = w[tri[0]], & b = w[tri[1]], & c = w[tri[2]];
			if ( cutOn ) {
				const float mx = ( a[0] + b[0] + c[0] ) / 3.0f, my = ( a[1] + b[1] + c[1] ) / 3.0f;
				if ( mx >= sh.cut[0] && mx <= sh.cut[2] && my >= sh.cut[1] && my <= sh.cut[3] )
					continue;
			}
			// texel space: centre of texel i at x0 + (i + 0.5) T
			const double ax = ( a[0] - t.x0 ) / t.T - 0.5, ay = ( a[1] - t.y0 ) / t.T - 0.5;
			const double bx = ( b[0] - t.x0 ) / t.T - 0.5, by = ( b[1] - t.y0 ) / t.T - 0.5;
			const double cx = ( c[0] - t.x0 ) / t.T - 0.5, cy = ( c[1] - t.y0 ) / t.T - 0.5;
			const double area = ( bx - ax ) * ( cy - ay ) - ( by - ay ) * ( cx - ax );
			if ( std::fabs( area ) < 1e-12 )
				continue;
			const int i0 = std::max( 0, int( std::ceil( std::min( { ax, bx, cx } ) ) ) );
			const int i1 = std::min( N - 1, int( std::floor( std::max( { ax, bx, cx } ) ) ) );
			const int j0 = std::max( 0, int( std::ceil( std::min( { ay, by, cy } ) ) ) );
			const int j1 = std::min( N - 1, int( std::floor( std::max( { ay, by, cy } ) ) ) );
			if ( i0 > i1 || j0 > j1 )
				continue;
			t.tris++;
			const double inv = 1.0 / area, eps = -1e-7;
			for ( int j = j0; j <= j1; j++ ) {
				for ( int i = i0; i <= i1; i++ ) {
					const double px = i, py = j;
					const double wa = ( ( bx - px ) * ( cy - py ) - ( by - py ) * ( cx - px ) ) * inv;
					const double wb = ( ( cx - px ) * ( ay - py ) - ( cy - py ) * ( ax - px ) ) * inv;
					const double wc = 1.0 - wa - wb;
					if ( wa < eps || wb < eps || wc < eps )
						continue;
					const float z = float( wa * a[2] + wb * b[2] + wc * c[2] );
					float & h = t.H[size_t( j ) * size_t( N ) + size_t( i )];
					h = std::max( h, z );
				}
			}
		}
	}
	t.zmin = std::numeric_limits<float>::max();
	t.zmax = -std::numeric_limits<float>::max();
	for ( float h : t.H ) {
		if ( h <= kNoHeight )
			continue;
		t.zmin = std::min( t.zmin, h );
		t.zmax = std::max( t.zmax, h );
	}
	if ( t.zmin > t.zmax ) {
		t.zmin = 0;
		t.zmax = 1;
	}
	t.encLo = t.zmin - std::max( 4096.0f, t.zmax - t.zmin );
	t.encSpan = std::max( t.zmax - t.encLo, 1.0f );
	t.shapes = int( shapes.size() );
	t.rasterMs = double( tm.nsecsElapsed() ) * 1e-6;
}

float heightAt( const Terrain & t, int i, int j )
{
	return t.H[size_t( j ) * size_t( t.N ) + size_t( i )];
}

//! a line of heights at a fractional minor index; -inf off the map or where no terrain was
float sampleLine( const std::vector<float> & g, double m )
{
	const int n = int( g.size() );
	if ( m < 0.0 || m > double( n - 1 ) )
		return kNoHeight;
	const int m0 = int( std::floor( m ) );
	const int m1 = std::min( m0 + 1, n - 1 );
	const float f = float( m - m0 );
	const float a = g[size_t( m0 )], b = g[size_t( m1 )];
	if ( a > kNoHeight && b > kNoHeight )
		return a + ( b - a ) * f;
	if ( a > kNoHeight )
		return f < 0.5f ? a : kNoHeight;
	if ( b > kNoHeight )
		return f >= 0.5f ? b : kNoHeight;
	return kNoHeight;
}

std::uint16_t encodeS( float S, float zmin, float span )
{
	// 0 = no shadow height (nothing toward the sun, or decayed below the encoded range): lit
	if ( S <= kNoHeight * 0.5f || S < zmin )
		return 0;
	const double v = ( double( S ) - double( zmin ) ) / double( span );
	return std::uint16_t( std::max( 1L, std::lround( std::min( v, 1.0 ) * 65535.0 ) ) );
}

void startSweep( Terrain & t, const double toSun[3], bool flip, bool nodecay )
{
	const double hz = std::sqrt( toSun[0] * toSun[0] + toSun[1] * toSun[1] );
	t.elev = std::atan2( toSun[2], hz ) / kDeg;
	t.az = std::atan2( toSun[0], toSun[1] ) / kDeg;
	t.dir[0] = toSun[0] / hz;
	t.dir[1] = toSun[1] / hz;
	if ( flip ) {
		t.dir[0] = -t.dir[0];
		t.dir[1] = -t.dir[1];
	}
	const double lo = std::max( t.elev - kSunRadius, 0.05 ), hi = t.elev + kSunRadius;
	t.tanLo = nodecay ? 0.0 : std::tan( lo * kDeg );
	t.tanHi = nodecay ? 0.0 : std::tan( std::min( hi, 89.0 ) * kDeg );
	t.majorX = std::fabs( t.dir[0] ) >= std::fabs( t.dir[1] );
	const double dMaj = t.majorX ? t.dir[0] : t.dir[1], dMin = t.majorX ? t.dir[1] : t.dir[0];
	t.sMaj = dMaj >= 0 ? 1 : -1;
	t.vMin = dMin / std::fabs( dMaj );
	t.stepLen = t.T / std::fabs( dMaj );	// world length of one step (one texel along the major axis)
	for ( int k = 0; k < 3; k++ )
		t.latched[k] = toSun[k];
	// one ray per minor texel, enough of them that the sheared fan covers every texel of every line
	const int rays = t.N + int( std::ceil( double( t.N ) * std::fabs( t.vMin ) ) ) + 2;
	t.gLo.assign( size_t( rays ), kNoHeight );
	t.gHi.assign( size_t( rays ), kNoHeight );
	t.nLo.assign( size_t( t.N ), kNoHeight );	// the current line's heights
	t.out.assign( size_t( t.N ) * size_t( t.N ) * 2, 0 );
	t.gCast.assign( t.wantCast ? size_t( rays ) : 0, kNoHeight );
	t.castOut.assign( t.wantCast ? size_t( t.N ) * size_t( t.N ) : 0, 0 );
	t.line = 0;
	t.running = true;
	t.sweepMs = 0;
	t.sweepSig = t.sig;
	t.swLo = t.encLo;
	t.swSpan = t.encSpan;
}

//! lines [line, line + count) of the sweep; returns the band of major indices written.
//! Rays run exactly along the sun's direction (one per minor texel, sheared by vMin a line) and carry their
//! own horizon; each texel reads the two rays either side of it. Resampling the horizon onto the texel grid
//! every line instead drifts sideways off-axis (nearest rounding compounds: a 30-degree shadow ran at 45).
void sweepLines( Terrain & t, int count, int & aLo, int & aHi )
{
	const int N = t.N;
	const int R = int( t.gLo.size() );
	const float zmin = t.swLo, span = t.swSpan;
	const float dLo = float( t.stepLen * t.tanLo ), dHi = float( t.stepLen * t.tanHi );
	// ray r sits at minor r + base - line * vMin: base keeps the fan over [0, N - 1] on every line
	const double base = t.vMin < 0.0 ? std::floor( double( N ) * t.vMin ) : 0.0;
	aLo = N;
	aHi = -1;
	for ( int k = 0; k < count && t.line < N; k++, t.line++ ) {
		const int a = t.sMaj > 0 ? N - 1 - t.line : t.line;
		aLo = std::min( aLo, a );
		aHi = std::max( aHi, a );
		const double c = base - double( t.line ) * t.vMin;
		for ( int m = 0; m < N; m++ )
			t.nLo[size_t( m )] = heightAt( t, t.majorX ? a : m, t.majorX ? m : a );
		// one step down the sun line: the carried horizon decays
		if ( t.line > 0 ) {
			for ( int r = 0; r < R; r++ ) {
				if ( t.gLo[size_t( r )] > kNoHeight )
					t.gLo[size_t( r )] -= dLo;
				if ( t.gHi[size_t( r )] > kNoHeight )
					t.gHi[size_t( r )] -= dHi;
			}
		}
		// each texel: the rays either side (the horizon toward the sun, not counting its own height)
		for ( int m = 0; m < N; m++ ) {
			const double q = double( m ) - c;
			const int r0 = int( std::floor( q ) );
			const float w = float( q - r0 );
			auto pick = [&]( const std::vector<float> & g ) {
				const float A = ( r0 >= 0 && r0 < R ) ? g[size_t( r0 )] : kNoHeight;
				const float B = ( r0 + 1 >= 0 && r0 + 1 < R ) ? g[size_t( r0 + 1 )] : kNoHeight;
				if ( A > kNoHeight && B > kNoHeight )
					return A + ( B - A ) * w;
				if ( A > kNoHeight )
					return w < 0.5f ? A : kNoHeight;
				if ( B > kNoHeight )
					return w >= 0.5f ? B : kNoHeight;
				return kNoHeight;
			};
			const float sLo = pick( t.gLo ), sHi = pick( t.gHi );
			const int i = t.majorX ? a : m, j = t.majorX ? m : a;
			const size_t o = ( size_t( j ) * size_t( N ) + size_t( i ) ) * 2;
			t.out[o + 0] = encodeS( sLo, zmin, span );	// .x lit above (the lower limb clears)
			t.out[o + 1] = encodeS( sHi, zmin, span );	// .y shadowed below (the upper limb is hidden)
			if ( !t.castOut.empty() )
				t.castOut[size_t( j ) * size_t( N ) + size_t( i )] = encodeS( pick( t.gCast ), zmin, span );
		}
		// then every ray meets the terrain under it on this line
		for ( int r = 0; r < R; r++ ) {
			const float h = sampleLine( t.nLo, double( r ) + c );
			if ( h > kNoHeight ) {
				if ( !t.gCast.empty() && h >= t.gLo[size_t( r )] )
					t.gCast[size_t( r )] = h;
				t.gLo[size_t( r )] = std::max( t.gLo[size_t( r )], h );
				t.gHi[size_t( r )] = std::max( t.gHi[size_t( r )], h );
			}
		}
	}
}

bool ensureTerrTex( NifSkopeOpenGLContext::GLFunctions * fn, Terrain & t )
{
	const void * ctx = QOpenGLContext::currentContext();
	if ( ctx != t.ctx ) {
		t.ctx = ctx;
		t.tex[0] = t.tex[1] = 0;
		t.texN = 0;
		t.valid = false;
	}
	if ( t.tex[0] && t.texN == t.N && t.texNn == t.Nn && t.texNx == t.Nx )
		return true;
	if ( !t.tex[0] )
		fn->glGenTextures( 2, t.tex );
	GLint prev = 0;
	fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prev );
	for ( int k = 0; k < 2; k++ ) {
		fn->glBindTexture( GL_TEXTURE_2D, t.tex[k] );
		// lane SHADOWPAR1: the near tier's rows sit under the far map's (an atlas: no new sampler unit)
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RG16, t.N, t.N + t.Nn + t.Nx, 0, GL_RG, GL_UNSIGNED_SHORT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	}
	fn->glBindTexture( GL_TEXTURE_2D, GLuint( prev ) );
	t.texN = t.N;
	t.texNn = t.Nn;
	t.texNx = t.Nx;
	t.valid = false;
	return t.tex[0] != 0;
}

//! rows [r0, r1) of a finished map (width texels a row) into the back texture at row dst + r0
void uploadRows( NifSkopeOpenGLContext::GLFunctions * fn, Terrain & t, const std::vector<std::uint16_t> & out, int width, int dst,
	int r0, int r1 )
{
	if ( r0 >= r1 || out.size() < size_t( r1 ) * size_t( width ) * 2 )
		return;
	GLint prev = 0, rl = 0, sp = 0, sr = 0, al = 4;
	fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prev );
	fn->glGetIntegerv( GL_UNPACK_ROW_LENGTH, &rl );
	fn->glGetIntegerv( GL_UNPACK_SKIP_PIXELS, &sp );
	fn->glGetIntegerv( GL_UNPACK_SKIP_ROWS, &sr );
	fn->glGetIntegerv( GL_UNPACK_ALIGNMENT, &al );
	fn->glBindTexture( GL_TEXTURE_2D, t.tex[1 - t.front] );
	fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
	fn->glPixelStorei( GL_UNPACK_ROW_LENGTH, 0 );
	fn->glPixelStorei( GL_UNPACK_SKIP_PIXELS, 0 );
	fn->glPixelStorei( GL_UNPACK_SKIP_ROWS, 0 );
	fn->glTexSubImage2D( GL_TEXTURE_2D, 0, 0, dst + r0, width, r1 - r0, GL_RG, GL_UNSIGNED_SHORT, out.data() + size_t( r0 ) * size_t( width ) * 2 );
	fn->glPixelStorei( GL_UNPACK_ROW_LENGTH, rl );
	fn->glPixelStorei( GL_UNPACK_SKIP_PIXELS, sp );
	fn->glPixelStorei( GL_UNPACK_SKIP_ROWS, sr );
	fn->glPixelStorei( GL_UNPACK_ALIGNMENT, al );
	fn->glBindTexture( GL_TEXTURE_2D, GLuint( prev ) );
}

//! WW_SHADOW_DUMP: the published map and the heights it was swept from (tests/features/shadows/terrshadow1_march.py)
void dumpTerrain( const Terrain & t, const std::vector<float> & H, const QString & path )
{
	QFile f( path );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return;
	const qint32 n = t.pubN;
	f.write( reinterpret_cast<const char *>( &n ), 4 );
	const double hd[12] = { t.pubX0, t.pubY0, t.pubT, double( t.pubZmin ), double( t.pubSpan ), t.pubDir[0], t.pubDir[1],
		t.pubTanLo, t.pubTanHi, t.pubElev, t.pubAz, double( kNoHeight ) };
	f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
	f.write( reinterpret_cast<const char *>( H.data() ), qint64( H.size() * sizeof( float ) ) );
	f.write( reinterpret_cast<const char *>( t.pubOut.data() ), qint64( t.pubOut.size() * sizeof( std::uint16_t ) ) );
}

//! the far map's decoded limb heights at a world point (nearest texel); kNoHeight off it or where it has none
void farS( const Terrain & f, double x, double y, float & lo, float & hi )
{
	lo = hi = kNoHeight;
	const int i = int( std::floor( ( x - f.x0 ) / f.T ) ), j = int( std::floor( ( y - f.y0 ) / f.T ) );
	if ( i < 0 || j < 0 || i >= f.N || j >= f.N || f.out.size() != size_t( f.N ) * size_t( f.N ) * 2 )
		return;
	const size_t o = ( size_t( j ) * size_t( f.N ) + size_t( i ) ) * 2;
	if ( f.out[o] )
		lo = f.swLo + float( f.out[o] ) / 65535.0f * f.swSpan;
	if ( f.out[o + 1] )
		hi = f.swLo + float( f.out[o + 1] ) / 65535.0f * f.swSpan;
}

/*! lane SHADOWPAR1 (FO4CS FarFieldSweepCS): the near tier's rays enter at its upwind edge carrying the far map's
 *  horizon there (what lies toward the sun outside the window), then sweep its finer heights */
void seedNear( Terrain & n, const Terrain & f )
{
	const int a = n.sMaj > 0 ? n.N - 1 : 0;
	const double base = n.vMin < 0.0 ? std::floor( double( n.N ) * n.vMin ) : 0.0;
	for ( size_t r = 0; r < n.gLo.size(); r++ ) {
		const double m = double( r ) + base;
		const double i = n.majorX ? a : m, jj = n.majorX ? m : a;
		float lo, hi;
		farS( f, n.x0 + ( i + 0.5 ) * n.T, n.y0 + ( jj + 0.5 ) * n.T, lo, hi );
		// line 0 reads the carried horizon undecayed: the far map's value at the edge texel is exactly that
		n.gLo[r] = lo;
		n.gHi[r] = hi;
	}
}

//! FO4CS's temporal blend: out = lerp(past, new, 0.5) where both hold a height (0 = none: the new one)
void blendOut( std::vector<std::uint16_t> & out, const std::vector<std::uint16_t> & past )
{
	if ( past.size() != out.size() )
		return;
	for ( size_t k = 0; k < out.size(); k++ )
		if ( out[k] && past[k] )
			out[k] = std::uint16_t( ( unsigned( out[k] ) + unsigned( past[k] ) + 1u ) / 2u );
}

//! the worker: the raster when the set changed, then the whole sweep (and the near tier's)
void runTerrJob( TerrJob * j )
{
	QElapsedTimer tm;
	tm.start();
	Terrain & w = j->w;
	if ( j->raster ) {
		rasterTerrain( w, j->src, j->stop );
		j->srcKept = std::move( j->src );
		j->src.clear();
		j->rasterNear = true;
	}
	Terrain & wn = j->wn;
	if ( wn.N > 0 && j->rasterNear ) {
		rasterTerrain( wn, j->srcKept, j->stop, true );
		j->rasterNear = false;
	}
	w.wantCast = j->extra >= 2;	// lane FAR6: the self-test reads the casters' heights
	startSweep( w, j->toSun, j->flip, j->nodecay );
	QElapsedTimer sw;
	sw.start();
	while ( w.line < w.N && !j->stop.load( std::memory_order_relaxed ) ) {
		int aLo = 0, aHi = -1;
		sweepLines( w, 64, aLo, aHi );
	}
	if ( wn.N > 0 ) {
		// one encoded range for both tiers (the shader's)
		wn.encLo = w.swLo;
		wn.encSpan = w.swSpan;
		startSweep( wn, j->toSun, j->flip, j->nodecay );
		if ( !j->flip )
			seedNear( wn, w );
		while ( wn.line < wn.N && !j->stop.load( std::memory_order_relaxed ) ) {
			int aLo = 0, aHi = -1;
			sweepLines( wn, 64, aLo, aHi );
		}
		wn.running = false;
	}
	w.sweepMs = double( sw.nsecsElapsed() ) * 1e-6;
	w.running = false;
	// the temporal blend: only over the same grids, never the first map after a change of them
	j->blended = false;
	if ( j->temporal ) {
		const bool same = j->prevN == w.N && j->prevX0 == w.x0 && j->prevY0 == w.y0 && j->prevNn == wn.N
			&& ( wn.N == 0 || ( j->prevNX0 == wn.x0 && j->prevNY0 == wn.y0 ) );
		if ( same && !j->prevOut.empty() ) {
			blendOut( w.out, j->prevOut );
			if ( wn.N > 0 )
				blendOut( wn.out, j->prevNear );
			j->blended = true;
		}
		j->prevOut = w.out;
		j->prevNear = wn.N > 0 ? wn.out : std::vector<std::uint16_t>();
		j->prevN = w.N;
		j->prevX0 = w.x0;
		j->prevY0 = w.y0;
		j->prevNn = wn.N;
		j->prevNX0 = wn.x0;
		j->prevNY0 = wn.y0;
	} else if ( !j->prevOut.empty() ) {
		j->prevOut = std::vector<std::uint16_t>();
		j->prevNear = std::vector<std::uint16_t>();
		j->prevN = 0;
	}
	// lane FAR5: the terrain-only heights on the far grid (FO4CS's TexHeight) and, for the ground band, their own
	// sweep in the same encoded range; never blended (temporal) and never seeded into the near tier
	Terrain & w0 = j->w0;
	if ( j->extra > 0 && !j->stop.load( std::memory_order_relaxed ) ) {
		if ( j->raster || w0.N != w.N || w0.x0 != w.x0 || w0.y0 != w.y0 || w0.H.size() != w.H.size() ) {
			w0.N = w.N;
			w0.T = w.T;
			w0.x0 = w.x0;
			w0.y0 = w.y0;
			std::vector<TerrSrc> terr;
			for ( const TerrSrc & k : j->srcKept )
				if ( !k.obj )
					terr.push_back( k );
			if ( terr.size() == j->srcKept.size() )
				w0.H = w.H;
			else
				rasterTerrain( w0, terr, j->stop );
		}
		const size_t n = w0.H.size();
		j->hOut.assign( n * 2, 0 );
		for ( size_t k = 0; k < n; k++ )
			j->hOut[k * 2] = encodeS( w0.H[k], w.swLo, w.swSpan );
		if ( w.castOut.size() == n )	// lane FAR6: the heights block's G = the full sweep's caster heights
			for ( size_t k = 0; k < n; k++ )
				j->hOut[k * 2 + 1] = w.castOut[k];
		if ( j->extra >= 2 ) {
			w0.encLo = w.swLo;
			w0.encSpan = w.swSpan;
			startSweep( w0, j->toSun, j->flip, j->nodecay );
			while ( w0.line < w0.N && !j->stop.load( std::memory_order_relaxed ) ) {
				int aLo = 0, aHi = -1;
				sweepLines( w0, 64, aLo, aHi );
			}
			w0.running = false;
		} else {
			w0.out = std::vector<std::uint16_t>();
		}
	} else if ( j->extra == 0 && !w0.H.empty() ) {
		w0 = Terrain();
		j->hOut = std::vector<std::uint16_t>();
	}
	j->workMs = double( tm.nsecsElapsed() ) * 1e-6;
}

void runFogJob( FogJob * j )
{
	QElapsedTimer tm;
	tm.start();
	// lane FOGTERRAIN3: a level's raster = the terrain, raised by the water where the water is higher
	int wet = 0;
	auto level = [j, &wet]( Terrain & t, bool buildWetMask ) {
		rasterTerrain( t, j->src, j->stop );
		if ( j->srcWater.empty() || j->stop.load( std::memory_order_relaxed ) ) {
			if ( buildWetMask )
				j->grid.W.clear();
			return;
		}
		Terrain w;
		w.N = t.N;
		w.T = t.T;
		w.x0 = t.x0;
		w.y0 = t.y0;
		rasterTerrain( w, j->srcWater, j->stop );
		if ( buildWetMask && !j->stop.load( std::memory_order_relaxed ) )
			wwFogTerrainWetness( t.H, w.H, t.N, t.T, t.x0, t.y0, kNoHeight, kFogTerrSigma, j->grid );
		wet += wwFogTerrainWaterMerge( t.H, w.H, kNoHeight );
	};
	level( j->t, true );
	if ( !j->stop.load( std::memory_order_relaxed ) )
		wwFogTerrainLowpass( j->t.H, j->t.N, j->t.T, j->t.x0, j->t.y0, kNoHeight, kFogTerrSigma, j->grid );
	j->grid.shapes = j->t.shapes;
	j->t.H = std::vector<float>();	// 16 MB: the raster lives only while the job runs
	if ( j->ft.N > 0 && !j->stop.load( std::memory_order_relaxed ) ) {
		level( j->ft, false );
		if ( !j->stop.load( std::memory_order_relaxed ) )
			wwFogTerrainFine( j->ft.H, j->ft.N, j->ft.T, j->ft.x0, j->ft.y0, kNoHeight, j->grid );
		j->ft.H = std::vector<float>();
	}
	j->grid.water = int( j->srcWater.size() );
	j->grid.wet = wet;
	j->ms = double( tm.nsecsElapsed() ) * 1e-6;
	j->grid.ms = j->ms;
}

void stopFogJob( FogJob & j )
{
	if ( !j.busy )
		return;
	j.stop = true;
	j.fut.wait();
	j.fut = std::future<void>();
	j.busy = false;
	j.stop = false;
}

//! lane FOGTERRAIN2: the fog's grid, every frame: reap, collect the terrain-only set (every 16 frames, no object LOD, a
//! window re-centred in eighths), then wwFogTerrainAct's decision (pure, gated in notes/fogterrain2/gate)
void fogTerrainFrame( Scene * scene )
{
	SetState & s = ss();
	FogJob & j = s.fog;
	auto reap = [&j]() {
		j.fut.get();
		j.busy = false;
		j.src.clear();
		j.srcWater.clear();
		if ( j.grid.nx > 0 ) {
			wwFogTerrainPublish( std::move( j.grid ) );
			j.haveGrid = true;
		}
		j.grid = WwFogTerrGrid();
	};
	if ( j.busy && ( s.sync || j.fut.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready ) )
		reap();
	const bool requested = wwFogTerrainRequested();
	const double span = kFogTerrRasterN * kFogTerrRasterT;
	if ( requested && --j.checkIn <= 0 ) {
		j.checkIn = 16;
		const Transform & vt = scene->view;
		const double sc = vt.scale != 0.0f ? double( vt.scale ) : 1.0;
		double cam[2];
		for ( int a = 0; a < 2; a++ ) {
			double c = 0;
			for ( int k = 0; k < 3; k++ )
				c -= vt.rotation( k, a ) * vt.translation[k];
			cam[a] = c / sc;
		}
		if ( std::fabs( cam[0] - j.cx ) > span / 4.0 || std::fabs( cam[1] - j.cy ) > span / 4.0 ) {
			j.cx = std::round( cam[0] / ( span / 8.0 ) ) * ( span / 8.0 );
			j.cy = std::round( cam[1] / ( span / 8.0 ) ) * ( span / 8.0 );
		}
		std::vector<const Shape *> shapes;
		std::vector<char> isObj;
		quint64 sig = 0;
		int objCount = 0, objSkipped = 0;
		const float noCut[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
		collectTerrain( scene, shapes, isObj, sig, false, objCount, objSkipped, noCut );
		sig ^= quint64( std::llround( j.cx ) ) * 31ull ^ quint64( std::llround( j.cy ) ) * 17ull;
		// lane FOGTERRAIN3: the fine level's window (re-centred in its own eighths), the water shapes, the red
		const double fspan = kFogTerrFineN * kFogTerrFineCell;
		if ( std::fabs( cam[0] - j.fx ) > fspan / 4.0 || std::fabs( cam[1] - j.fy ) > fspan / 4.0 ) {
			j.fx = std::round( cam[0] / ( fspan / 8.0 ) ) * ( fspan / 8.0 );
			j.fy = std::round( cam[1] / ( fspan / 8.0 ) ) * ( fspan / 8.0 );
		}
		const WwFogTerrRed red = wwFogTerrainRed();
		j.water = red != WwFogTerrRed::Seafloor;
		j.fine = red != WwFogTerrRed::Coarse;
		std::vector<const Shape *> water;
		if ( j.water && !shapes.empty() )
			for ( Node * node : scene->nodes.list() ) {
				const Shape * sh = dynamic_cast<const Shape *>( node );
				if ( sh && sh->isVisible() && !sh->verts.isEmpty() && !sh->triangles.isEmpty()
					&& wwCellWaterIsShape( scene->nifModel, sh->id() ) ) {
					water.push_back( sh );
					const Transform & w = sh->worldTrans();
					sig = ( sig ^ quint64( reinterpret_cast<quintptr>( sh ) ) ) * 1099511628211ull;
					sig = ( sig ^ quint64( std::llround( double( w.translation[2] ) * 16.0 ) ) ) * 1099511628211ull;
				}
			}
		sig ^= quint64( water.size() ) * 0x9e3779b97f4a7c15ull ^ ( j.fine ? 0x51ull : 0x52ull );
		if ( j.fine )
			sig ^= quint64( std::llround( j.fx ) ) * 131ull ^ quint64( std::llround( j.fy ) ) * 137ull;
		j.shapes = int( shapes.size() );
		if ( sig != j.sig ) {
			j.sig = sig;
			j.next.clear();
			j.next.reserve( shapes.size() );
			for ( const Shape * sh : shapes )
				j.next.push_back( { sh->worldTrans(), sh->verts, sh->triangles } );
			j.nextWater.clear();
			for ( const Shape * sh : water )
				j.nextWater.push_back( { sh->worldTrans(), sh->verts, sh->triangles } );
		}
	}
	WwFogTerrFrame f;
	f.requested = requested;
	f.shapes = j.shapes;
	f.setChanged = j.sig != j.rastered;
	f.busy = j.busy;
	f.haveGrid = j.haveGrid;
	switch ( wwFogTerrainAct( f ) ) {
	case WwFogTerrAct::Retire:
		stopFogJob( j );
		j.next.clear();
		j.src.clear();
		j.nextWater.clear();
		j.srcWater.clear();
		j.grid = WwFogTerrGrid();
		j.sig = j.rastered = 0;
		j.cx = j.cy = 1e300;
		j.fx = j.fy = 1e300;
		j.checkIn = 0;
		j.shapes = 0;
		if ( j.haveGrid )
			wwFogTerrainPublish( WwFogTerrGrid() );
		j.haveGrid = false;
		break;
	case WwFogTerrAct::Empty:
		wwFogTerrainPublish( WwFogTerrGrid() );
		j.haveGrid = false;
		j.rastered = j.sig;
		break;
	case WwFogTerrAct::Raster:
		j.t = Terrain();
		j.t.N = kFogTerrRasterN;
		j.t.T = kFogTerrRasterT;
		j.t.x0 = j.cx - span * 0.5;
		j.t.y0 = j.cy - span * 0.5;
		j.ft = Terrain();
		if ( j.fine ) {
			j.ft.N = kFogTerrFineN;
			j.ft.T = kFogTerrFineCell;
			j.ft.x0 = j.fx - kFogTerrFineN * kFogTerrFineCell * 0.5;
			j.ft.y0 = j.fy - kFogTerrFineN * kFogTerrFineCell * 0.5;
		}
		j.src = j.next;
		j.srcWater = j.nextWater;
		j.rastered = j.sig;
		j.stop = false;
		j.busy = true;
		if ( s.sync ) {
			std::promise<void> done;
			runFogJob( &j );
			done.set_value();
			j.fut = done.get_future();
			reap();
		} else {
			j.fut = std::async( std::launch::async, runFogJob, &j );
		}
		break;
	case WwFogTerrAct::Idle:
		break;
	}
}

void stopTerrJob( TerrJob & j )
{
	if ( !j.busy )
		return;
	j.stop = true;
	j.fut.wait();
	j.fut = std::future<void>();
	j.busy = false;
	j.stop = false;
}

/*! lane SHADOWPAR1: the terrain shadow's strength. FO4CS fades the sun's in over 1 -> 4 degrees (smoothstep) where ours
 *  cut hard at 0.05; with the sun down the light is the moon's, at 0.15 phase^3 (phase |idx - 4| / 4, 3 game days each) */
float terrStrength( const double toSun[3], const float disc[3], double gameDay, double & cutDeg )
{
	cutDeg = 0.05;
	const bool lowSun = wwShadowPar( WwParLowSun ), moon = wwShadowPar( WwParMoon );
	const double elev = std::asin( std::clamp( toSun[2], -1.0, 1.0 ) ) / kDeg;
	const bool sunUp = disc[2] > 0.0f;
	if ( !sunUp && moon ) {
		const int idx = int( std::floor( std::max( gameDay, 0.0 ) / 3.0 ) ) % 8;
		const double ph = std::fabs( double( idx ) - 4.0 ) / 4.0;
		cutDeg = lowSun ? 1.0 : 0.05;
		// lane GAPLOOK1 (TERRSHADOWLEFT): the climate's moons, their fade-in alpha and the sky's clearness (FO4CS's
		// phase^3 x moonAlpha x skyClear). Red WW_SHADOW_MOONSKY_RED=cloudy inverts the clearness
		if ( wwLookOn( WwLook::TerrMoonSky ) )
			return 0.15f * wwLookdevMoonShadowTerm( wwEnvStr( "WW_SHADOW_MOONSKY_RED" ) == QLatin1String( "cloudy" ), nullptr );
		return float( 0.15 * ph * ph * ph );
	}
	if ( !lowSun )
		return 1.0f;
	cutDeg = 1.0;
	const double x = std::clamp( ( elev - 1.0 ) / 3.0, 0.0, 1.0 );
	return float( x * x * ( 3.0 - 2.0 * x ) );
}

/* MODULES1 M9 (bungo 11-10, 3 AM at eye -3046,65527,6437: a giant square). The terrain shadow map is the last tier past
 * the cascades; it faded only over 2 % of its square's edges, and its window re-centred when the eye was a quarter of
 * the map off, so from a high eye its lit square border stood in view, off to one side. Now the window re-centres at an
 * eighth (its edge always 3/8 of the map from the eye) and the map fades out on a circle around the eye (80 to 100 % of
 * the reach: 3/8 of the map, or the published map's nearest edge if nearer). Red WW_SHADOW_TERR_SQUARE_RED=1. */
bool wwShadowTerrSquareRed()
{
	WW_SWITCH_STATIC( bool, red, wwEnvStr( "WW_SHADOW_TERR_SQUARE_RED" ).trimmed() == QLatin1StringView( "1" ) );
	return red;
}

void terrainFrame( Scene * scene, const double toSun[3], const float disc[3] )
{
	SetState & s = ss();
	Terrain & t = s.t;
	TerrJob & j = s.job;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	s.terrWants = false;
	if ( !s.terrain ) {
		stopTerrJob( j );
		j.w.H.clear();
		j.w.H.shrink_to_fit();
		j.w.out.clear();
		j.w.out.shrink_to_fit();
		j.wn = Terrain();
		j.w0 = Terrain();
		j.hOut = std::vector<std::uint16_t>();
		j.srcKept.clear();
		j.prevOut = std::vector<std::uint16_t>();
		j.prevNear = std::vector<std::uint16_t>();
		j.src.clear();
		t.src.clear();
		t.valid = false;
		t.uploading = false;
		t.pubOut.clear();
		t.pubOut.shrink_to_fit();
		t.sig = 0;
		t.setShapes = 0;
		t.cx = t.cy = 1e300;
		t.frameMax = 0;
		t.frames = 0;
		t.last = QStringLiteral( "off" );
		return;
	}
	if ( !unitsOk( fn ) ) {
		t.valid = false;
		t.last = QStringLiteral( "refused(fewer than 26 texture units)" );
		return;
	}
	QElapsedTimer tm;
	tm.start();
	const TerrPreset p = terrPreset( s.terrain );
	bool regrid = p.N != t.N || p.T != t.T;
	t.N = p.N;
	t.T = p.T;
	// world-locked, re-centred on the camera in eighths of the map
	const Transform & vt = scene->view;
	const double sc = vt.scale != 0.0f ? double( vt.scale ) : 1.0;
	double cam[3];
	for ( int a = 0; a < 3; a++ ) {
		double c = 0;
		for ( int k = 0; k < 3; k++ )
			c -= vt.rotation( k, a ) * vt.translation[k];
		cam[a] = c / sc;
	}
	const double snap = t.N * t.T / 8.0;
	const double off = t.N * t.T / ( wwShadowTerrSquareRed() ? 4.0 : 8.0 );	// MODULES1 M9: re-centred at an eighth
	if ( std::fabs( cam[0] - t.cx ) > off || std::fabs( cam[1] - t.cy ) > off || regrid ) {
		t.cx = std::round( cam[0] / snap ) * snap;
		t.cy = std::round( cam[1] / snap ) * snap;
		regrid = true;
		fprintf( stderr, "shadow terrain map: centre %.0f,%.0f half %.0f, eye %.0f,%.0f,%.0f (off %.0f,%.0f), fade circle %.0f "
			"around the eye (red WW_SHADOW_TERR_SQUARE_RED=1: the square's edge)\n", t.cx, t.cy, t.N * t.T * 0.5, cam[0], cam[1],
			cam[2], cam[0] - t.cx, cam[1] - t.cy, wwShadowTerrSquareRed() ? 0.0 : t.N * t.T * 0.375 );
	}
	t.x0 = t.cx - t.N * t.T * 0.5;
	t.y0 = t.cy - t.N * t.T * 0.5;
	// lane SHADOWPAR1 near tier (FO4CS: 1024 texels at 64 units), its own window re-centred the same way
	const int Nn = wwShadowPar( WwParNear ) ? std::min( 1024, t.N ) : 0;
	if ( Nn != t.Nn ) {
		t.Nn = Nn;
		t.ncx = t.ncy = 1e300;
	}
	if ( t.Nn > 0 ) {
		t.nT = 64.0;
		const double ns = t.Nn * t.nT;
		if ( std::fabs( cam[0] - t.ncx ) > ns / 4.0 || std::fabs( cam[1] - t.ncy ) > ns / 4.0 ) {
			t.ncx = std::round( cam[0] / ( ns / 8.0 ) ) * ( ns / 8.0 );
			t.ncy = std::round( cam[1] / ( ns / 8.0 ) ) * ( ns / 8.0 );
		}
		t.nx0 = t.ncx - ns * 0.5;
		t.ny0 = t.ncy - ns * 0.5;
	}
	// lane FAR5: the looks that need the extra blocks (the slope from heights rides FO4CS's slope bias)
	const bool cardsOn = wwLookOn( WwLook::FarCardShadows );
	const bool gateOn = wwLookOn( WwLook::TerrGroundGate ) && ( wwShadowPar( WwParObjLod ) || cardsOn );
	t.extra = gateOn ? 2 : ( wwLookOn( WwLook::TerrSlopeMap ) && wwShadowPar( WwParTerrSlope ) ) ? 1 : 0;
	t.Nx = t.extra * t.N;
	if ( cardsOn != ( t.cards >= 0 ) )
		t.checkIn = 0;	// the card casters joined or left: collect the set now
	if ( !ensureTerrTex( fn, t ) ) {
		t.last = QStringLiteral( "refused(no GL texture)" );
		return;
	}
	if ( t.uploading && ( j.w.N != t.N || j.wn.N != t.Nn || j.extra != t.extra ) )
		t.uploading = false;	// a map for the old grid size (the textures were just re-made): drop it
	// the terrain set: checked every 16 frames (and on a re-grid); a change hands the worker a snapshot to raster
	if ( regrid || t.sig == 0 || --t.checkIn <= 0 ) {
		t.checkIn = 16;
		std::vector<const Shape *> shapes;
		std::vector<char> isObj;
		quint64 sig = 0;
		t.objOn = wwShadowPar( WwParObjLod );
		if ( t.objOn )
			objLodCut( scene, t.objCut, t.objReach );
		collectTerrain( scene, shapes, isObj, sig, t.objOn, t.objLod, t.objSkipped, t.objCut );
		sig ^= quint64( std::llround( t.x0 ) ) * 31ull ^ quint64( std::llround( t.y0 ) ) * 17ull ^ quint64( t.N );
		// lane FAR5: the far cards cast as crown pyramids, outside the block (no cut: the cascades never draw them).
		// Red WW_SHADOW_FARCARDS_RED=tall raises each apex 3x.
		// SHAFTS1b (bungo's rock marks): the pyramids whose base square is not wholly inside the near tier's window are
		// kept out of the near tier's raster (the far tiers still cast them all); red WW_SHADOW_FARCARDS_RED=nocut puts
		// them all in the near tier too (today's rule). Census: cardcut=near:N on the set line.
		QVector<ImpostorChunk::FarCasterPiece> cardPieces;
		t.cards = -1;
		t.cardsCut = 0;
		if ( cardsOn ) {
			const bool noCut = wwEnvStr( "WW_SHADOW_FARCARDS_RED" ) == QLatin1String( "nocut" ) || t.Nn <= 0;
			const float keep[4] = { float( t.nx0 ), float( t.ny0 ), float( t.nx0 + t.Nn * t.nT ), float( t.ny0 + t.Nn * t.nT ) };
			t.cards = ImpostorChunk::cellFarCasters( cardPieces,
				wwEnvStr( "WW_SHADOW_FARCARDS_RED" ) == QLatin1String( "tall" ) ? 3.0f : 1.0f, noCut ? nullptr : keep, &t.cardsCut );
			if ( noCut )
				t.cardsCut = -1;
			sig ^= ( ImpostorChunk::cellFarGen() + 1ull ) * 0x9E3779B97F4A7C15ull ^ quint64( t.cards ) * 131ull
				^ ( wwEnvStr( "WW_SHADOW_FARCARDS_RED" ) == QLatin1String( "tall" ) ? 7ull : 0ull )
				^ ( noCut ? 0ull : quint64( std::llround( keep[0] ) ) * 37ull ^ quint64( std::llround( keep[1] ) ) * 41ull );
		}
		if ( sig != t.sig ) {
			t.sig = sig;
			t.src.clear();
			t.src.reserve( shapes.size() + size_t( cardPieces.size() ) );
			for ( size_t k = 0; k < shapes.size(); k++ ) {
				const Shape * sh = shapes[k];
				t.src.push_back( { sh->worldTrans(), sh->verts, sh->triangles } );
				if ( isObj[k] ) {
					std::copy( t.objCut, t.objCut + 4, t.src.back().cut );
					t.src.back().obj = true;
				}
			}
			for ( const ImpostorChunk::FarCasterPiece & k : std::as_const( cardPieces ) ) {
				t.src.push_back( { Transform(), k.verts, k.tris } );
				t.src.back().obj = true;
				t.src.back().nearOut = k.nearOut;
			}
			t.setShapes = int( t.src.size() );
			t.needRaster = true;
		}
	}
	if ( t.setShapes == 0 ) {
		t.valid = false;
		t.last = QStringLiteral( "on(no terrain shapes)" );
		return;
	}
	// the sun: below the cut (0.05 degrees; 1 with the FO4CS fade) or overhead, no terrain shadows (fail open)
	double cutDeg = 0.05;
	t.strength = terrStrength( toSun, disc, wwLookdevGameDay(), cutDeg );
	const double hz = std::sqrt( toSun[0] * toSun[0] + toSun[1] * toSun[1] );
	if ( toSun[2] <= std::sin( cutDeg * kDeg ) || hz < 1e-4 || t.strength <= 0.0f ) {
		t.valid = false;
		t.last = QStringLiteral( "on(sun below the horizon or overhead: lit) strength=%1" ).arg( double( t.strength ), 0, 'f', 3 );
		return;
	}
	// steps 1 and 2 run again right after a synchronous job, so a pinned harness publishes in one frame
	auto reap = [&]() {
		// 1. a finished job becomes an upload
		if ( j.busy && ( s.sync || j.fut.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready ) ) {
			j.fut.get();
			j.busy = false;
			if ( j.w.line >= j.w.N && j.w.N == t.N && j.wn.N == t.Nn && j.wn.line >= j.wn.N && j.extra == t.extra ) {
				t.uploading = true;
				t.upRow = 0;
				t.upMs = 0;
			}
			t.shapes = j.w.shapes;
			t.tris = j.w.tris;
			t.zmin = j.w.zmin;
			t.zmax = j.w.zmax;
			t.rasterMs = j.w.rasterMs;
			t.sweepMs = j.w.sweepMs;
			t.elev = j.w.elev;
			t.az = j.w.az;
		}
		// 2. the upload, a band a frame (the whole map in one frame when synchronous)
		if ( t.uploading ) {
			// far rows [0, N), then the near tier's [N, N + Nn) (narrower rows: its own band size); lane FAR5: then
			// the terrain-only heights and sweep, N rows each
			struct Seg { const std::vector<std::uint16_t> * out; int width, dst, rows; };
			Seg seg[4];
			int nseg = 0;
			seg[nseg++] = { &j.w.out, t.N, 0, t.N };
			if ( t.Nn > 0 )
				seg[nseg++] = { &j.wn.out, t.Nn, t.N, t.Nn };
			if ( t.extra >= 1 )
				seg[nseg++] = { &j.hOut, t.N, t.N + t.Nn, t.N };
			if ( t.extra >= 2 )
				seg[nseg++] = { &j.w0.out, t.N, t.N + t.Nn + t.N, t.N };
			int total = 0;
			for ( int k = 0; k < nseg; k++ )
				total += seg[k].rows;
			int base = 0, cur = 0;
			while ( cur < nseg - 1 && t.upRow >= base + seg[cur].rows )
				base += seg[cur++].rows;
			const int rows = s.sync ? total : std::max( 1, kUploadBytes / ( seg[cur].width * 4 ) );
			const int r1 = std::min( seg[cur].rows, t.upRow - base + rows );
			QElapsedTimer ut;
			ut.start();
			timerBegin( fn, s.tmTerrain );
			if ( s.sync ) {
				for ( int k = 0; k < nseg; k++ )
					uploadRows( fn, t, *seg[k].out, seg[k].width, seg[k].dst, 0, seg[k].rows );
			} else {
				uploadRows( fn, t, *seg[cur].out, seg[cur].width, seg[cur].dst, t.upRow - base, r1 );
			}
			timerEnd( fn, s.tmTerrain );
			t.upMs += double( ut.nsecsElapsed() ) * 1e-6;
			t.upRow = s.sync ? total : base + r1;
			if ( t.upRow >= total ) {
				// publish: the back texture is complete
				const Terrain & w = j.w;
				t.uploading = false;
				t.front = 1 - t.front;
				t.valid = true;
				t.sweeps++;
				t.pubN = w.N;
				t.pubX0 = w.x0;
				t.pubY0 = w.y0;
				t.pubT = w.T;
				t.pubZmin = w.swLo;
				t.pubSpan = w.swSpan;
				t.pubElev = w.elev;
				t.pubAz = w.az;
				t.pubTanLo = w.tanLo;
				t.pubTanHi = w.tanHi;
				t.pubDir[0] = w.dir[0];
				t.pubDir[1] = w.dir[1];
				t.pubNn = j.wn.N;
				t.pubNX0 = j.wn.x0;
				t.pubNY0 = j.wn.y0;
				t.pubNT = j.wn.T;
				t.pubExtra = j.extra;
				t.blended = j.blended;
				if ( !s.dump.isEmpty() ) {
					t.pubOut = w.out;
					dumpTerrain( t, w.H, s.dump );
				}
			}
		}
	};
	reap();
	// 3. a new job: the sun moved past the threshold, or the set or the grid changed; one at a time, never mid-upload
	const double moved = std::acos( std::clamp( dot3( toSun, t.latched ), -1.0, 1.0 ) ) / kDeg;
	const bool nearStale = t.pubNn != t.Nn || ( t.Nn > 0 && ( t.pubNX0 != t.nx0 || t.pubNY0 != t.ny0 ) );
	static quint64 sweptGen = 0;	// lane TESTDRIVER1: a live set (the terrain reds) sweeps again
	const bool stale = sweptGen != wwSwitchGen() || !t.valid || t.pubN != t.N || t.pubX0 != t.x0 || t.pubY0 != t.y0
		|| t.needRaster || moved > kRelatch || nearStale || t.pubExtra != t.extra;
	s.terrWants = stale;
	if ( !j.busy && !t.uploading && stale ) {
		sweptGen = wwSwitchGen();
		Terrain & w = j.w;
		w.N = t.N;
		w.T = t.T;
		w.x0 = t.x0;
		w.y0 = t.y0;
		j.raster = t.needRaster || w.H.size() != size_t( t.N ) * size_t( t.N );
		if ( j.raster ) {
			j.src = std::move( t.src );
			t.src.clear();
			t.needRaster = false;
		}
		Terrain & wn = j.wn;
		if ( t.Nn > 0 ) {
			j.rasterNear = j.rasterNear || wn.N != t.Nn || wn.x0 != t.nx0 || wn.y0 != t.ny0
				|| wn.H.size() != size_t( t.Nn ) * size_t( t.Nn );
			wn.N = t.Nn;
			wn.T = t.nT;
			wn.x0 = t.nx0;
			wn.y0 = t.ny0;
		} else if ( wn.N != 0 ) {
			wn = Terrain();
			j.rasterNear = false;
		}
		j.temporal = wwShadowPar( WwParTemporal ) && wwGameTaaOn();
		for ( int k = 0; k < 3; k++ ) {
			j.toSun[k] = toSun[k];
			t.latched[k] = toSun[k];
		}
		j.flip = wwShadowRed( "terrflip" );
		j.nodecay = wwShadowRed( "terrnodecay" );
		j.extra = t.extra;
		j.stop = false;
		j.busy = true;
		if ( s.sync ) {
			std::promise<void> done;
			runTerrJob( &j );
			done.set_value();
			j.fut = done.get_future();
			reap();
		} else {
			j.fut = std::async( std::launch::async, runTerrJob, &j );
		}
	}
	t.frameMs = double( tm.nsecsElapsed() ) * 1e-6;
	if ( !s.sync && t.frames++ > 2 )
		t.frameMax = std::max( t.frameMax, t.frameMs );
	t.last = QStringLiteral( "on N=%1 texel=%2 x0=%3 y0=%4 z=%5..%6 shapes=%7 tris=%8 raster_ms=%9 elev=%10 az=%11 "
		"worker=%12 upload_row=%13/%14 sweep_cpu_ms=%15 frame_cpu_ms=%16 frame_cpu_max_ms=%17 upload_cpu_ms=%18 "
		"upload_gpu_ms=%19 sweeps=%20 valid=%21 mem_mb=%22 cpu_mb=%23 near=%24 objlod=%25 strength=%26 blended=%27" )
		.arg( t.N ).arg( t.T ).arg( t.x0, 0, 'f', 1 ).arg( t.y0, 0, 'f', 1 ).arg( double( t.zmin ), 0, 'f', 1 )
		.arg( double( t.zmax ), 0, 'f', 1 ).arg( t.shapes ).arg( t.tris ).arg( t.rasterMs, 0, 'f', 2 )
		.arg( t.elev, 0, 'f', 3 ).arg( t.az, 0, 'f', 3 ).arg( j.busy ? QStringLiteral( "busy" ) : QStringLiteral( "idle" ) )
		.arg( t.uploading ? t.upRow : t.N ).arg( t.N ).arg( t.sweepMs, 0, 'f', 2 ).arg( t.frameMs, 0, 'f', 3 )
		.arg( t.frameMax, 0, 'f', 3 ).arg( t.upMs, 0, 'f', 3 ).arg( s.tmTerrain.ms, 0, 'f', 4 ).arg( t.sweeps )
		.arg( t.valid ? 1 : 0 ).arg( double( t.N ) * ( t.N + t.Nn + t.Nx ) * 4.0 * 2.0 / ( 1024.0 * 1024.0 ), 0, 'f', 1 )
		.arg( double( j.w.H.size() * 4 + j.w.out.size() * 2 + j.wn.H.size() * 4 + j.wn.out.size() * 2 + t.pubOut.size() * 2
			+ j.prevOut.size() * 2 + j.prevNear.size() * 2 + j.w0.H.size() * 4 + j.w0.out.size() * 2 + j.hOut.size() * 2
			+ j.w.castOut.size() * 2 + j.w.gCast.size() * 4 )
			/ ( 1024.0 * 1024.0 ), 0, 'f', 1 )
		.arg( t.Nn > 0 ? QStringLiteral( "%1x%2@%3(%4,%5)" ).arg( t.Nn ).arg( t.Nn ).arg( t.nT ).arg( t.nx0, 0, 'f', 0 ).arg( t.ny0, 0, 'f', 0 )
			: QStringLiteral( "off" ) )
		.arg( t.objOn ? QStringLiteral( "%1 objlod_skipped=%2 objlod_cut=%3" ).arg( t.objLod ).arg( t.objSkipped )
			.arg( t.objCut[0] <= t.objCut[2] ? QStringLiteral( "%1,%2..%3,%4(reach %5)" ).arg( double( t.objCut[0] ), 0, 'f', 0 )
				.arg( double( t.objCut[1] ), 0, 'f', 0 ).arg( double( t.objCut[2] ), 0, 'f', 0 ).arg( double( t.objCut[3] ), 0, 'f', 0 )
				.arg( t.objReach, 0, 'f', 0 ) : QStringLiteral( "none" ) )
			: QStringLiteral( "off" ) ).arg( double( t.strength ), 0, 'f', 3 )
		.arg( t.blended ? 1 : 0 );
	if ( t.extra > 0 || t.pubExtra > 0 || t.cards >= 0 )
		t.last += QStringLiteral( " extra=%1 pub_extra=%2 cards=%3 cardcut=near:%4" ).arg( t.extra ).arg( t.pubExtra ).arg( t.cards )
			.arg( t.cardsCut );
}

// ---- (B) contact ----

struct ContactPreset
{
	int samples;
	int scale;	// 1 full, 2 half
};

ContactPreset contactPreset( int tier )
{
	switch ( tier ) {
	case 1: return { 32, 2 };
	case 2: return { 60, 2 };
	case 3: return { 60, 1 };
	default: return { 96, 1 };
	}
}

void echoSummary()
{
	SetState & s = ss();
	if ( s.echo.isEmpty() )
		return;
	static QString lastWritten;
	const QString line = wwShadowSetSummary() + QStringLiteral( "\n" );
	if ( line == lastWritten )
		return;
	QFile f( s.echo );
	if ( f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) {
		f.write( line.toUtf8() );
		lastWritten = line;
	}
}

} // namespace

bool wwCellIsTerrainShape( const Shape * sh )
{
	return sh && isTerrainShape( sh );
}

bool wwShadowPreviewDrops( const Scene * scene, const Shape * sh )
{
	if ( LodPreview::ringHides( sh->getName() ) )
		return true;
	if ( LodPreview::grid() != LodPreview::Off )
		return false;
	// Stream::nearOffCell takes the cell's node off its parent: the draw walks the roots, the casters every node
	const Node * top = sh;
	while ( top->parentNode() )
		top = top->parentNode();
	return !scene->roots.list().contains( const_cast<Node *>( top ) );
}

bool wwShadowRed( const char * name )
{
	const SetState & s = ss();
	return !s.reds.isEmpty() && s.reds.contains( QString::fromLatin1( name ) );	// lane EMPTY240 R11-2: no string with no red
}

/* MODULES1 R6-8 (bungo 11-10: the shadow views are unreadable): the views wrote their value into the LIT frame, so the
 * air, the bloom, the glare, the exposure and the tone map all ran over it, and the effects, cards and sky drew
 * around it as lit pictures. Now the frame is a probe pass while a view is shown. */
bool wwShadowViewPass( Scene * scene )
{
	const SetState & s = ss();
	const int probe = wwSunShadowProbeMode();
	const bool asked = ( s.view > 0 && s.view <= 5 ) || probe == 1 || ( probe >= 3 && probe <= 5 );	// probe 2 tints the lit picture
	const bool red = wwShadowRed( "viewpost" );
	const bool on = asked && !red && scene && !scene->selecting && wwSunShadowWanted( scene );
	static int saidKey = 0;	// asked off at start: nothing to say (this runs per shape: no string work unless it changed)
	const int key = !asked ? 0 : ( 1 | ( on ? 2 : 0 ) | ( red ? 4 : 0 ) | ( s.view << 3 ) | ( probe << 8 ) );
	if ( scene && !scene->selecting && key != saidKey ) {
		saidKey = key;
		static QString said;
		const QString line = !asked ? QStringLiteral( "shadow view: off" )
			: QStringLiteral( "shadow view: WW_SHADOW_VIEW=%1 WW_CSM_PROBE=%2: %3" ).arg( s.view ).arg( probe )
				.arg( on ? QStringLiteral( "readable pass ON: cell-lit surfaces write the view's value as drawn (0 black = shadowed, 1 white = lit; view 5 = the weights as colours), the sky is a flat 0.5; not drawn: effects, water, particles, far tree cards, clouds, precipitation, far bulbs; bypassed: the air / fog, the linear frame, bloom, glare, lens flare, exposure + tone map, depth of field, motion blur, TAA jitter + resolve + sharpen (red WW_SHADOW_RED=viewpost)" )
					: red ? QStringLiteral( "RED WW_SHADOW_RED=viewpost: the value inside the lit frame, through the air and the post chain" )
					: QStringLiteral( "asked, no receiver this frame (no cascade map and no terrain / contact producer): the plain picture" ) );
		if ( line != said ) {
			said = line;
			fprintf( stderr, "%s\n", qPrintable( line ) );
		}
	}
	return on;
}

bool wwShadowPar( int bit )
{
	const SetState & s = ss();
	if ( ( s.par & bit ) == 0 )
		return false;
	if ( s.reds.isEmpty() )
		return true;	// lane EMPTY240 R11-2: no string with no red
	for ( int i = 0; i < 14; i++ )
		if ( bit == ( 1 << i ) )
			return !s.reds.contains( QStringLiteral( "no" ) + QLatin1StringView( kParNames[i] ) );
	return true;
}

int wwShadowParMask() { return ss().par; }

void wwShadowSetParMask( int mask )
{
	SetState & s = ss();
	s.par = mask & WwParAll;
	if ( !s.pinPar )
		QSettings().setValue( QLatin1StringView( kParKey2 ), s.par ? 1 : 0 );
}

void wwShadowSetAirAmbientShare( float a ) { ss().airAmb = std::clamp( a, 0.05f, 0.95f ); }

double wwShadowDistance() { return ss().dist; }

const char * wwShadowDistanceSource() { return ss().distSrc; }

void wwShadowSetDistance( double d )
{
	SetState & s = ss();
	s.dist = std::clamp( d, 2000.0, 24000.0 );
	if ( !s.pinDist ) {
		QSettings().setValue( QLatin1StringView( kDistanceKey ), s.dist );
		s.distSrc = "Shadow Distance setting";
	}
}

int wwShadowCascadeTier() { return ss().cascade; }
int wwShadowContactTier() { return ss().contact; }
int wwShadowTerrainTier() { return ss().terrain; }
int wwSunPathMode() { return ss().sunPath; }

void wwShadowSetCascadeTier( int tier )
{
	SetState & s = ss();
	setTier( s.cascade, tier, s.pinCascade, kCascadeKey );
}

void wwShadowSetContactTier( int tier )
{
	SetState & s = ss();
	setTier( s.contact, tier, s.pinContact, kContactKey );
}

void wwShadowSetTerrainTier( int tier )
{
	SetState & s = ss();
	setTier( s.terrain, tier, s.pinTerrain, kTerrainKey );
}

void wwSunPathSetMode( int mode )
{
	SetState & s = ss();
	setTier( s.sunPath, std::clamp( mode, 0, 1 ), s.pinSunPath, kSunPathKey );
}

WwSunPathKey wwSunPathKey()
{
	const SetState & s = ss();
	WwSunPathKey k;
	k.mode = s.sunPath;
	k.pin = s.sunPin;
	// lane EMPTY240 R12-1: the two reds read once per switch generation, not per call (red WW_CAMUNI_RED=envkeys)
	WW_SWITCH_STATIC( bool, realClockRed, wwEnvStr( "WW_SUNPATH_RED" ).trimmed() == QLatin1String( "realclock" ) );
	WW_SWITCH_STATIC( bool, juneRed, wwEnvStr( "WW_SKY_EPHEM_RED" ) == QLatin1String( "june" ) );
	const bool perCall = wwCamUniRed( "envkeys" );
	k.realClock = s.sunPath == 1 && ( perCall ? wwEnvStr( "WW_SUNPATH_RED" ).trimmed() == QLatin1String( "realclock" )
		: realClockRed );
	if ( s.sunPin ) {
		k.elev = s.pinElev;
		k.az = s.pinAz;
	} else if ( s.sunPath == 1 && wwLookOn( WwLook::Ephemeris ) ) {
		k.ephem = true;
		k.june = perCall ? wwEnvStr( "WW_SKY_EPHEM_RED" ) == QLatin1String( "june" ) : juneRed;
	}
	return k;
}

// ---- (D) the sun ----

namespace {
/* lane EPHEM1: the game's date at Boston; red (read per call) june = the date forced to 21 June (a higher sun).
 * lane INTSKY1: at the open cell's place (gl/skyplacerun.h: the climate's .recx location, the vanilla table, the parent
 * worldspace, else Boston); lat and the clock's zone ride out beside the longitude */
wwephem::Date ephemDate( double hour, double gameDay, double & lon, double * lat = nullptr, double * tz = nullptr )
{
	const wwplace::Place p = wwplace::effectivePlace( wwSkyPlaceNow() );
	lon = p.lonDeg;
	if ( lat )
		*lat = p.latDeg;
	if ( tz )
		*tz = p.tzHours;
	const double effGameDay = wwplace::userOverride().hasDate ? 0.0 : gameDay;
	wwephem::Date d = wwephem::dateFromGameDay( effGameDay, hour, p.startYear, p.startMonth, p.startDay );
	if ( wwEnvStr( "WW_SKY_EPHEM_RED" ) == QLatin1String( "june" ) ) {
		d.month = 6;
		d.day = 21;
	}
	return d;
}
}	// namespace

static double sunPathRealRaw( double hour, double gameDay, double out[3] )
{
	const SetState & s = ss();
	if ( s.sunPin ) {
		const double el = s.pinElev * kDeg, az = s.pinAz * kDeg;
		out[0] = std::sin( az ) * std::cos( el );
		out[1] = std::cos( az ) * std::cos( el );
		out[2] = std::sin( el );
		return s.pinElev;
	}
	if ( wwLookOn( WwLook::Ephemeris ) ) {
		// lane EPHEM1: FO4CS Solar's NOAA sun on the game's date
		double lon, lat, tz;
		const wwephem::Date d = ephemDate( hour, gameDay, lon, &lat, &tz );
		const wwephem::Body b = wwephem::sun( d, lat, lon, tz );
		std::copy( b.dir, b.dir + 3, out );
		return b.elevDeg;
	}
	// the game starts on 23 October (day 296 of the year); solar time = the game hour
	const wwplace::Place p = wwplace::effectivePlace( wwSkyPlaceNow() );
	double n = std::fmod( 296.0 + std::floor( std::max( gameDay, 0.0 ) ), 365.0 ) + 1.0;
	if ( wwplace::userOverride().hasDate ) {
		static const int doyOff[13] = { 0, 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
		const int m = std::clamp( p.startMonth, 1, 12 );
		n = double( doyOff[m] + std::clamp( p.startDay, 1, 31 ) );
	}
	const double decl = 23.44 * kDeg * std::sin( 2.0 * kPi * ( 284.0 + n ) / 365.0 );
	const double H = ( hour - 12.0 ) * 15.0 * kDeg;
	const double phi = p.latDeg * kDeg;	// lane INTSKY1: the place's latitude (kLatitude = Boston, the default)
	out[0] = -std::cos( decl ) * std::sin( H );
	out[1] = std::cos( phi ) * std::sin( decl ) - std::sin( phi ) * std::cos( decl ) * std::cos( H );
	out[2] = std::sin( phi ) * std::sin( decl ) + std::cos( phi ) * std::cos( decl ) * std::cos( H );
	norm3( out );
	return std::asin( std::clamp( out[2], -1.0, 1.0 ) ) / kDeg;
}

/* ---- MODULES1 R6-6 (bungo 11-10: at 6:30 the sun's disc is under the horizon and the light comes from 21 degrees up):
 * the real path ran on the real clock of the place and date (Boston, 23 October: sunrise 7:05), while the game's
 * day starts by its climate record (the sky clock's A: the game's own disc is on the horizon then). At 6:30 the real
 * sun was at -4 degrees, so the one light was the crossfade toward the moon (116 / 21) and the disc was not drawn.
 * Now the real sky is read on the game's clock: game hours A..D map to the real sunrise..sunset of that day, the
 * night to the real night; the arc (azimuths, noon height) stays the real one. Red WW_SUNPATH_RED=realclock. ---- */
namespace {
struct SunClock
{
	double gameRise = -1.0, gameSet = -1.0;
	double key[5] = { -1e9, 0.0, 0.0, 0.0, 0.0 };	// the day, the place, the reds, and the calendar date the real crossings were found for
	double realRise = -1.0, realSet = -1.0;
	double lastIn = -1.0, lastOut = -1.0, lastElev = 0.0;
	bool lastOn = false;
};
SunClock & sunClock()
{
	static SunClock c;
	return c;
}

//! the hour of the real sky the game hour shows
double sunClockHour( double hour, double gameDay )
{
	SunClock & c = sunClock();
	c.lastOn = false;
	if ( ss().sunPin || c.gameRise < 0.0 || !( c.gameSet > c.gameRise )
		|| wwEnvStr( "WW_SUNPATH_RED" ).trimmed() == QLatin1String( "realclock" ) )
		return hour;
	const wwplace::Place p = wwplace::effectivePlace( wwSkyPlaceNow() );
	const double key[5] = { std::floor( gameDay ), p.latDeg, p.lonDeg, ( wwLookOn( WwLook::Ephemeris ) ? 1.0 : 0.0 )
		+ ( wwEnvStr( "WW_SKY_EPHEM_RED" ) == QLatin1String( "june" ) ? 2.0 : 0.0 ),
		double( p.startYear * 10000 + p.startMonth * 100 + p.startDay ) };
	if ( !std::equal( key, key + 5, c.key ) ) {
		std::copy( key, key + 5, c.key );
		c.realRise = c.realSet = -1.0;
		double o[3], prev = sunPathRealRaw( 0.0, gameDay, o );
		for ( int i = 1; i <= 240; i++ ) {
			const double h = i * 0.1, e = sunPathRealRaw( h, gameDay, o );
			if ( ( prev < 0.0 ) != ( e < 0.0 ) ) {
				const double x = h - 0.1 + 0.1 * prev / ( prev - e );
				if ( prev < 0.0 && c.realRise < 0.0 )
					c.realRise = x;
				else if ( prev >= 0.0 && c.realSet < 0.0 )
					c.realSet = x;
			}
			prev = e;
		}
	}
	if ( !( c.realRise >= 0.0 && c.realSet > c.realRise ) )
		return hour;	// no sunrise or sunset that day: nothing to align
	double h = std::fmod( hour, 24.0 );
	if ( h < 0.0 )
		h += 24.0;
	double out;
	if ( h >= c.gameRise && h <= c.gameSet ) {
		out = c.realRise + ( h - c.gameRise ) / ( c.gameSet - c.gameRise ) * ( c.realSet - c.realRise );
	} else {
		const double tt = h > c.gameSet ? h - c.gameSet : h + 24.0 - c.gameSet;
		out = c.realSet + tt / ( 24.0 - ( c.gameSet - c.gameRise ) ) * ( 24.0 - ( c.realSet - c.realRise ) );
		if ( out >= 24.0 )
			out -= 24.0;
	}
	c.lastOn = true;
	return out;
}
}	// namespace

void wwSunPathGameHorizon( double riseHour, double setHour )
{
	SunClock & c = sunClock();
	c.gameRise = riseHour;
	c.gameSet = setHour;
}

double wwSunPathReal( double hour, double gameDay, double out[3] )
{
	const double h = sunClockHour( hour, gameDay );
	const double e = sunPathRealRaw( h, gameDay, out );
	SunClock & c = sunClock();
	c.lastIn = hour;
	c.lastOut = h;
	c.lastElev = e;
	return e;
}

QString wwSunPathClockEcho()
{
	const SunClock & c = sunClock();
	const SetState & s = ss();
	if ( s.sunPath != 1 )
		return QStringLiteral( "sky bodies sources: sun disc, body, lens, light = the engine's clock (the climate's sunrise and sunset, Sun Path off)" );
	if ( s.sunPin )
		return QStringLiteral( "sky bodies sources: sun disc, body, lens, light = the pinned sun (WW_SUNPATH)" );
	if ( !c.lastOn )
		return QStringLiteral( "sky bodies sources: sun disc, body, lens = the real path on the REAL clock (%1); light = that sun, crossfaded to the night light from 0 to -6 deg; engine = the climate's clock, not drawn" )
			.arg( wwEnvStr( "WW_SUNPATH_RED" ).trimmed() == QLatin1String( "realclock" ) ? QStringLiteral( "RED WW_SUNPATH_RED=realclock" )
				: QStringLiteral( "no game horizon or no sunrise that day" ) );
	return QStringLiteral( "sky bodies sources: sun disc, body, lens = the real path on the GAME's clock (game horizon %1 / %2 h = real sunrise %3 / sunset %4 h); light = that sun, crossfaded to the night light from 0 to -6 deg; engine = the climate's clock, not drawn; red WW_SUNPATH_RED=realclock" )
		.arg( c.gameRise, 0, 'f', 2 ).arg( c.gameSet, 0, 'f', 2 ).arg( c.realRise, 0, 'f', 2 ).arg( c.realSet, 0, 'f', 2 );
}

bool wwSunPathApply( double hour, double gameDay, float sunDir[3], float disc[3] )
{
	SetState & s = ss();
	{
		const double l = std::sqrt( double( sunDir[0] ) * sunDir[0] + double( sunDir[1] ) * sunDir[1] + double( sunDir[2] ) * sunDir[2] );
		s.lastElevEngine = l > 1e-9 ? std::asin( std::clamp( sunDir[2] / l, -1.0, 1.0 ) ) / kDeg : 0.0;
		const double d = std::sqrt( double( disc[0] ) * disc[0] + double( disc[1] ) * disc[1] + double( disc[2] ) * disc[2] );
		s.lastDiscEngine = d > 1e-9 ? std::asin( std::clamp( disc[2] / d, -1.0, 1.0 ) ) / kDeg : 0.0;
	}
	if ( s.sunPath != 1 ) {
		double r[3];
		const double e = wwSunPathReal( hour, gameDay, r );
		s.sunLast = QStringLiteral( "engine elev=%1 disc_elev=%2 (real would be %3)" ).arg( s.lastElevEngine, 0, 'f', 3 )
			.arg( s.lastDiscEngine, 0, 'f', 3 ).arg( e, 0, 'f', 3 );
		return false;
	}
	double r[3];
	const double e = wwSunPathReal( hour, gameDay, r );
	s.lastElevReal = e;
	double night[3] = { sunDir[0], sunDir[1], sunDir[2] };
	norm3( night );
	/* lane INTSKY1 (bungo 11-01, LATE ITEM 27f: the moon's light computed like the sun's, from the place and date): with
	 * the real moon (Real sun and moon), the night light comes FROM the moon while it is above the horizon (FO4CS
	 * MOON2's one seat: the shading, the cascades and the air follow it); below the horizon the engine's night
	 * direction stays and its light fades out (lookdevstage.cpp moonLightFactor). Red WW_MOONLIGHT_RED=engine */
	double mr[3];
	if ( e < 0.0 && wwEnvStr( "WW_MOONLIGHT_RED" ).trimmed() != QLatin1String( "engine" )
		&& wwSkyMoonReal( hour, gameDay, mr, nullptr, nullptr ) && mr[2] > 0.0 ) {
		std::copy( mr, mr + 3, night );
		norm3( night );
	}
	double o[3];
	if ( e >= 0.0 ) {
		std::copy( r, r + 3, o );
	} else {
		// SunSync's rule: one light; under the horizon it crossfades to the night light by -6 degrees
		double rh[3] = { r[0], r[1], 0.0 };
		if ( !norm3( rh ) )
			rh[2] = 1.0;
		const double w0 = std::clamp( -e / 6.0, 0.0, 1.0 ), w = w0 * w0 * ( 3.0 - 2.0 * w0 );
		const double c = std::clamp( dot3( rh, night ), -1.0, 1.0 ), om = std::acos( c );
		if ( om < 1e-4 || om > kPi - 1e-3 ) {
			for ( int k = 0; k < 3; k++ )
				o[k] = rh[k] * ( 1.0 - w ) + night[k] * w;
			if ( !norm3( o ) )
				std::copy( night, night + 3, o );
		} else {
			const double a = std::sin( ( 1.0 - w ) * om ) / std::sin( om ), b = std::sin( w * om ) / std::sin( om );
			for ( int k = 0; k < 3; k++ )
				o[k] = rh[k] * a + night[k] * b;
			norm3( o );
		}
	}
	const double dl = std::sqrt( double( disc[0] ) * disc[0] + double( disc[1] ) * disc[1] + double( disc[2] ) * disc[2] );
	if ( e >= 0.0 )
		for ( int k = 0; k < 3; k++ )
			disc[k] = float( r[k] * ( dl > 1e-6 ? dl : 400.0 ) );
	for ( int k = 0; k < 3; k++ )
		sunDir[k] = float( o[k] );
	s.lastElevShaded = std::asin( std::clamp( o[2], -1.0, 1.0 ) ) / kDeg;
	s.sunLast = QStringLiteral( "real elev=%1 shaded_elev=%2 az=%3 engine_elev=%4%5" ).arg( e, 0, 'f', 3 )
		.arg( s.lastElevShaded, 0, 'f', 3 ).arg( std::atan2( r[0], r[1] ) / kDeg, 0, 'f', 3 ).arg( s.lastElevEngine, 0, 'f', 3 )
		.arg( s.sunPin ? QStringLiteral( " (pinned)" ) : QString() );
	double m[3], el = 0.0, lit = 0.0;
	if ( wwSkyMoonReal( hour, gameDay, m, &el, &lit ) ) {
		double lon;
		const wwephem::Date d = ephemDate( hour, gameDay, lon );
		s.sunLast += QStringLiteral( " ephem date=%1-%2-%3 moon_elev=%4 moon_az=%5 elong=%6 lit=%7" ).arg( d.year )
			.arg( d.month, 2, 10, QChar( '0' ) ).arg( d.day, 2, 10, QChar( '0' ) )
			.arg( std::asin( std::clamp( m[2], -1.0, 1.0 ) ) / kDeg, 0, 'f', 3 ).arg( std::atan2( m[0], m[1] ) / kDeg, 0, 'f', 3 )
			.arg( el, 0, 'f', 2 ).arg( lit, 0, 'f', 3 );
	}
	return true;
}

bool wwSkyMoonReal( double hour, double gameDay, double dir[3], double * elongDeg, double * litFraction )
{
	if ( ss().sunPath != 1 || !wwLookOn( WwLook::Ephemeris ) )
		return false;
	double lon, lat, tz;
	const wwephem::Date d = ephemDate( hour, gameDay, lon, &lat, &tz );
	const wwephem::Body b = wwephem::moon( d, lat, lon, tz );
	if ( !b.valid )
		return false;
	std::copy( b.dir, b.dir + 3, dir );
	const double el = wwephem::elongationDeg( b.julianDay );
	if ( elongDeg )
		*elongDeg = el;
	if ( litFraction )
		*litFraction = wwephem::illuminatedFraction( el );
	return true;
}

bool wwSkyMoonFrame( double hour, double gameDay, double moon[3], double sun[3], double pole[3], double * libLonDeg )
{
	if ( !wwSkyMoonReal( hour, gameDay, moon, nullptr, nullptr ) )
		return false;
	double lon, lat, tz;
	const wwephem::Date d = ephemDate( hour, gameDay, lon, &lat, &tz );
	const wwephem::Body s = wwephem::sun( d, lat, lon, tz );
	std::copy( s.dir, s.dir + 3, sun );
	const double jd = wwephem::moon( d, lat, lon, tz ).julianDay;
	const wwephem::Libration L = wwephem::libration( jd );
	wwephem::eclipticToHorizontal( jd, L.poleLon, L.poleLat, lat, lon, pole );
	if ( libLonDeg )
		*libLonDeg = L.lDeg;
	return true;
}

// ---- (A) ----

bool wwShadowCascadePreset( WwCascadePreset & p )
{
	switch ( ss().cascade ) {
	case 1: p.D = 4000; p.split0 = 900; p.split1 = 2600; p.blend = 150; p.map = 2048; p.radius = 2.0f; break;
	case 2: p.D = 6000; p.split0 = 1100; p.split1 = 3400; p.blend = 200; p.map = 2048; p.radius = 2.5f; break;
	case 3: p.D = 10000; p.split0 = 1500; p.split1 = 4800; p.blend = 300; p.map = 4096; p.radius = 3.0f; break;
	case 4: p.D = 16000; p.split0 = 2000; p.split1 = 6500; p.blend = 400; p.map = 4096; p.radius = 3.5f; break;
	default: return false;
	}
	if ( wwShadowPar( WwParDistance ) ) {
		// lane SHADOWPAR1: FO4CS's fCascadeShadowDistanceUnits (0..24000); the tier's splits and band scale with it
		const double k = ss().dist / p.D;
		p.D = ss().dist;
		p.split0 *= k;
		p.split1 *= k;
		p.blend *= k;
	}
	// a low sun reaches far: the light's origin sits behind the camera by twice the reach (never under CSM1's)
	p.lightBack = std::max( 15000.0, 2.0 * p.D );
	// lane PERFFIX2 b (item 8b): Low draws 2 cascades; red WW_SHADOW_CASCADES_RED=1 keeps 3 at every tier (today's)
	WW_SWITCH_STATIC( bool, countRed, wwEnvInt( "WW_SHADOW_CASCADES_RED" ) == 1 );
	p.cascades = WwCsmFit::cascadesForTier( ss().cascade, countRed );
	p.taps = std::clamp( int( std::lround( 32.0 * ( p.radius / 3.0 ) * ( p.radius / 3.0 ) ) ), 8, 48 );
	p.biasTexels = 1.5f;
	p.slopeBias = 6.0f;
	p.unitBias = 12.0f;
	/* lane SHADOWSHIMMER1: the contact gap of a thin caster (B sin e cos e / texel, B the caster's slope + unit offset plus
	 * the receiver's) was 4-7 texels: the unit bias alone is 12 D16 quanta of a ~32000-unit range, 6 world units. A normal
	 * offset of 1 texel x sin(angle) does the acne work instead (its depth margin is texel x the plane's own slope), so the
	 * caster keeps slope 0.5 and 2 quanta and the receiver 0.25 texel: the gap <= 0.9 texel at any sun (tests/features/shadows/shadowshimmer1
	 * G2). Red WW_SUN_SHADOW_STABLE_RED=bias (or old): the numbers above, no normal offset. */
	if ( !( wwSunShadowStableRed() & 4 ) ) {
		p.biasTexels = 0.25f;
		p.slopeBias = 0.5f;
		p.unitBias = 2.0f;
		p.normalTexels = 1.0f;
	}
	return true;
}

// ---- the frame ----

void wwShadowSetFrame( Scene * scene )
{
	if ( !scene || !scene->renderer || WwVkPresent::viewIsNative() || scene->selecting )
		return;
	SetState & s = ss();
	s.frame++;
	float sunDir[3], disc[3];
	wwLookdevShadowLight( sunDir, disc );
	double to[3] = { sunDir[0], sunDir[1], sunDir[2] };
	norm3( to );
	fogTerrainFrame( scene );	// lane FOGTERRAIN2: before the sun's early returns, by night too
	terrainFrame( scene, to, disc );
	echoSummary();
}

bool wwContactShadowWantsTargets( Scene * scene )
{
	return scene && ss().contact > 0 && wwLookdevActive() && !scene->selecting;
}

/* lane PERFFIX2 (item 7): the near march on GL compute in Bend Studio's own layout, one 64-lane workgroup per
 * light-space line with the line's depths read once into shared memory (res/shaders/features/shadows/ww_contact.comp; the dispatch is
 * src/features/shadows/contactlines.h). The app asks GL 4.2 core and the driver gives its newest core (4.6 on NVIDIA); compute needs
 * 4.3, else the fragment pass runs and the echo says why. SHADOWPAR1's tiers keep the fragment pass (their fades and
 * rejects are not in the compute march). Red WW_SHADOW_RED=contactfrag: the fragment pass. */
namespace {

static_assert( sizeof( WwContactBand ) == 16, "std430 ivec4" );

struct ContactLine
{
	const void * ctx = nullptr;
	bool tried = false;
	QOpenGLFunctions_4_3_Core * g = nullptr;
	GLuint prog = 0, ssbo = 0;
	GLint loc[12] = {};
	QString why = QStringLiteral( "not tried" );
	int major = 0, minor = 0;
};

ContactLine & contactLine()
{
	static ContactLine l;
	return l;
}

bool contactLineReady()
{
	ContactLine & L = contactLine();
	QOpenGLContext * ctx = QOpenGLContext::currentContext();
	if ( L.ctx != ctx ) {
		L = ContactLine();
		L.ctx = ctx;
	}
	if ( L.tried )
		return L.prog != 0;
	L.tried = true;
	if ( !ctx ) {
		L.why = QStringLiteral( "no context" );
		return false;
	}
	const QSurfaceFormat f = ctx->format();
	L.major = f.majorVersion();
	L.minor = f.minorVersion();
	if ( L.major * 10 + L.minor < 43 ) {
		L.why = QStringLiteral( "GL %1.%2 has no compute" ).arg( L.major ).arg( L.minor );
		return false;
	}
	L.g = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_4_3_Core>( ctx );
	if ( !L.g || !L.g->initializeOpenGLFunctions() ) {
		L.g = nullptr;
		L.why = QStringLiteral( "no GL 4.3 functions" );
		return false;
	}
	// part 18 (module-move audit): through the loader's lookup, the file sits in shaders/features/shadows/ since 4f5fb625
	QFile file( wwShaderPath( QCoreApplication::applicationDirPath() + QStringLiteral( "/shaders/ww_contact.comp" ) ) );
	if ( !file.open( QIODevice::ReadOnly ) ) {
		L.why = QStringLiteral( "no ww_contact.comp in shaders/ or its modules" );
		return false;
	}
	const QByteArray src = file.readAll();
	const char * s = src.constData();
	auto * g = L.g;
	const GLuint sh = g->glCreateShader( GL_COMPUTE_SHADER );
	g->glShaderSource( sh, 1, &s, nullptr );
	g->glCompileShader( sh );
	GLint ok = 0;
	g->glGetShaderiv( sh, GL_COMPILE_STATUS, &ok );
	if ( !ok ) {
		char log[1024] = {};
		g->glGetShaderInfoLog( sh, sizeof( log ) - 1, nullptr, log );
		g->glDeleteShader( sh );
		L.why = QStringLiteral( "ww_contact.comp did not compile: %1" ).arg( QString::fromLatin1( log ).left( 300 ).simplified() );
		return false;
	}
	const GLuint p = g->glCreateProgram();
	g->glAttachShader( p, sh );
	g->glLinkProgram( p );
	g->glDeleteShader( sh );
	g->glGetProgramiv( p, GL_LINK_STATUS, &ok );
	if ( !ok ) {
		char log[1024] = {};
		g->glGetProgramInfoLog( p, sizeof( log ) - 1, nullptr, log );
		g->glDeleteProgram( p );
		L.why = QStringLiteral( "ww_contact.comp did not link: %1" ).arg( QString::fromLatin1( log ).left( 300 ).simplified() );
		return false;
	}
	static const char * const names[12] = { "gbuf", "fullSize", "maskSize", "maskScale", "lightCoord", "sssParams",
		"sssFloor", "sssReach", "sssTan", "bandCount", "waveCount", "sideFirst" };
	for ( int i = 0; i < 12; i++ )
		L.loc[i] = g->glGetUniformLocation( p, names[i] );
	g->glGenBuffers( 1, &L.ssbo );
	L.prog = p;
	L.why.clear();
	return true;
}

/* lane VKLIGHT1 (L2): the line march as Vulkan compute (contact_vk.hlsl) into GL's own mask, the cleared mask copied
 * in and the marched one back. false: GL's dispatch */
bool contactLineVk( GLuint gbuf, GLuint mask, int W, int H, int mw, int mh, int scale, const float light[4],
	const float params[4], float floorU, const float reach[4], const float tanXY[2], const WwContactBands & B )
{
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_CONTACT_RED" ) ) {
		WwVkPresent::lightSay( WwVkPresent::LightContact, false, "red WW_VKVIEW_CONTACT_RED=1 or the view not on Vulkan" );
		return false;
	}
	WwVkPresent::LightRun t;
	t.pass = WwVkPresent::LightContact;
	WwVkPresent::LightImage gi;
	gi.tex = gbuf;
	gi.glFmt = GL_RGBA32F;
	gi.w = W;
	gi.h = H;
	gi.in = true;
	t.img.push_back( gi );
	WwVkPresent::LightImage mi;
	mi.tex = mask;
	mi.glFmt = GL_R8;
	mi.w = mw;
	mi.h = mh;
	mi.in = true;
	mi.out = true;
	t.img.push_back( mi );
	WwVkPresent::LightDispatch d;
	d.kernel = WwVkPresent::LightContactK;
	d.out0 = 1;
	d.t[0] = 0;
	d.gx = std::min( B.waves, 32768 );
	d.gy = ( B.waves + 32767 ) / 32768;
	const float c[6][4] = { { light[0], light[1], light[2], light[3] }, { params[0], params[1], params[2], params[3] },
		{ reach[0], reach[1], reach[2], reach[3] }, { float( scale ), floorU, tanXY[0], tanXY[1] },
		{ float( W ), float( H ), float( mw ), float( mh ) }, { float( B.bands.size() ), float( B.waves ), 0.0f, 0.0f } };
	std::memcpy( d.pc, c, sizeof( c ) );
	std::memcpy( d.pc + 112, B.first, sizeof( B.first ) );
	t.d.push_back( d );
	t.buf.resize( B.bands.size() * sizeof( WwContactBand ) );
	std::memcpy( t.buf.data(), B.bands.data(), t.buf.size() );
	std::string why;
	const bool ok = WwVkPresent::lightRun( t, why );
	WwVkPresent::lightSay( WwVkPresent::LightContact, true, nullptr );
	return ok;
}

/* one near march into `mask` (R8, mw x mh, its fbo bound with the viewport): cleared to lit first (the light's own
 * pixel has no line), then the line dispatch. The same uniforms as ww_contact.frag's non-SHADOWPAR1 march. */
void contactLineRun( GLuint gbuf, GLuint mask, int W, int H, int mw, int mh, int scale, const float light[4],
	const float params[4], float floorU, const float reach[4], const float tanXY[2] )
{
	ContactLine & L = contactLine();
	auto * g = L.g;
	const GLfloat lit[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	g->glClearBufferfv( GL_COLOR, 0, lit );
	const WwContactBands B = wwContactBands( light[0], light[1], mw, mh );
	if ( B.waves <= 0 )
		return;
	if ( contactLineVk( gbuf, mask, W, H, mw, mh, scale, light, params, floorU, reach, tanXY, B ) )
		return;
	g->glBindBuffer( GL_SHADER_STORAGE_BUFFER, L.ssbo );
	g->glBufferData( GL_SHADER_STORAGE_BUFFER, GLsizeiptr( B.bands.size() * sizeof( WwContactBand ) ), B.bands.data(), GL_STREAM_DRAW );
	g->glBindBufferBase( GL_SHADER_STORAGE_BUFFER, 1, L.ssbo );
	g->glUseProgram( L.prog );
	g->glUniform1i( L.loc[0], 0 );
	g->glUniform2i( L.loc[1], W, H );
	g->glUniform2i( L.loc[2], mw, mh );
	g->glUniform1f( L.loc[3], float( scale ) );
	g->glUniform4f( L.loc[4], light[0], light[1], light[2], light[3] );
	g->glUniform4f( L.loc[5], params[0], params[1], params[2], params[3] );
	g->glUniform1f( L.loc[6], floorU );
	g->glUniform4f( L.loc[7], reach[0], reach[1], reach[2], reach[3] );
	g->glUniform2f( L.loc[8], tanXY[0], tanXY[1] );
	g->glUniform1i( L.loc[9], int( B.bands.size() ) );
	g->glUniform1i( L.loc[10], B.waves );
	g->glUniform4i( L.loc[11], B.first[0], B.first[1], B.first[2], B.first[3] );
	g->glActiveTexture( GL_TEXTURE0 );
	g->glBindTexture( GL_TEXTURE_2D, gbuf );
	g->glBindImageTexture( 0, mask, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8 );
	g->glDispatchCompute( GLuint( std::min( B.waves, 32768 ) ), GLuint( ( B.waves + 32767 ) / 32768 ), 1 );
	g->glMemoryBarrier( GL_ALL_BARRIER_BITS );	// the far tier blends into it, the receivers sample it
	g->glBindImageTexture( 0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8 );
	g->glBindBufferBase( GL_SHADER_STORAGE_BUFFER, 1, 0 );
	g->glBindBuffer( GL_SHADER_STORAGE_BUFFER, 0 );
	g->glUseProgram( 0 );
}

/* lane VKSHADOW3: contactFarPass's three stages on the present device (contactfar_vk.hlsl stages 1-3, gated by
 * tests/vklight/light.sh contactfar + tests/vkframe/lightview.sh): the min by 4 and the march into twins only the
 * dispatches use, then the resolve by min into the near mask (copied in and back). The push constants are the GL
 * uniforms the frags read (see contactfar_vk.hlsl's header). false: lightRun refused, nothing changed (GL draws). */
bool contactFarVk( GLuint gbuf, GLuint mask, int W, int H, int mw, int mh, int scale, int fw, int fh, int div,
	const float light[4], bool par, bool earlyExit, const double lv[3], float tolerance, const float fade[4] )
{
	WwVkPresent::LightRun t;
	t.pass = WwVkPresent::LightContactFar;
	auto image = [&t]( GLuint tex, unsigned fmt, int w, int h, bool in, bool out ) {
		WwVkPresent::LightImage im;
		im.tex = tex;
		im.glFmt = fmt;
		im.w = w;
		im.h = h;
		im.in = in;
		im.out = out;
		t.img.push_back( im );
	};
	image( gbuf, GL_RGBA32F, W, H, true, false );	// 0
	image( 0, GL_RGBA32F, fw, fh, false, false );	// 1 farDepth
	image( 0, GL_R8, fw, fh, false, false );	// 2 farMask
	image( mask, GL_R8, mw, mh, true, true );	// 3 the near mask
	auto dispatch = [&t]( int kernel, int out0, int t0, int t1, int t2, const float ( &c )[6][4], int i0, int i1 ) {
		WwVkPresent::LightDispatch d;
		d.kernel = kernel;
		d.out0 = out0;
		d.t[0] = t0;
		d.t[1] = t1;
		d.t[2] = t2;
		std::memcpy( d.pc, c, sizeof( c ) );
		const std::int32_t i[4] = { i0, i1, 0, 0 };
		std::memcpy( d.pc + 112, i, sizeof( i ) );
		t.d.push_back( d );
	};
	const float c1[6][4] = { {}, {}, {}, {}, { float( W ), float( H ), float( fw ), float( fh ) }, {} };
	dispatch( WwVkPresent::LightCfarMin, 1, 0, -1, -1, c1, div, 0 );
	const float c2[6][4] = { { light[0], light[1], light[2], light[3] }, { par ? 0.005f : 0.02f, 0.02f, 4.0f, 96.0f }, {},
		{ 1.0f, 250.0f, 0.0f, 0.0f }, { float( fw ), float( fh ), 0.0f, 0.0f }, { float( lv[0] ), float( lv[1] ), float( lv[2] ), 0.0f } };
	dispatch( WwVkPresent::LightCfarMarch, 2, 1, -1, -1, c2, par ? 1 : 0, earlyExit ? 1 : 0 );
	const float c3[6][4] = { { float( W ), float( H ), float( fw ), float( fh ) }, { float( scale ), tolerance, float( div ), 0.0f },
		{ fade[0], fade[1], fade[2], fade[3] }, {}, {}, {} };
	dispatch( WwVkPresent::LightCfarComp, 3, 0, 1, 2, c3, 0, 0 );
	std::string why;
	return WwVkPresent::lightRun( t, why );
}

}	// namespace

/* lane GAPLOOK1 (C7): FO4CS's far tier (res/Effects/ScreenSpaceShadows/Far*.hlsl): the depth min-reduced by 4, the
 * same march over it (96 samples = 384 full pixels further, a 250-unit thickness floor for crowns), composed into
 * the near mask by min through a depth-aware upsample (2 % of the view depth). Returns the echo part. */
QString contactFarPass( Renderer * r, Contact & c, unsigned int gbuf, int W, int H, int mw, int mh, int scale,
	double ndcX, double ndcY, double lz, double cw, const double lv[3], bool par, bool earlyExit )
{
	auto fn = r->fn;
	const int div = 4, fw = ( W + div - 1 ) / div, fh = ( H + div - 1 ) / div;
	// Red WW_CELL_CONTACT_FAR_RED=halo: no depth agreement in the resolve; =inside: the tier at every distance (below)
	const bool halo = wwEnvStr( "WW_CELL_CONTACT_FAR_RED" ) == QLatin1String( "halo" );
	float fade[4];
	{
		WwCascadePreset cp;
		const bool give = ss().csmSeen && wwShadowCascadePreset( cp ) && wwEnvStr( "WW_CELL_CONTACT_FAR_RED" ) != QLatin1String( "inside" );
		const auto & pm = r->globalUniforms->projectionMatrix;
		fade[0] = give ? float( cp.D ) : 0.0f;
		fade[1] = give ? 1.0f : 0.0f;
		fade[2] = pm[0][0] != 0.0f ? 1.0f / pm[0][0] : 1.0f;
		fade[3] = pm[1][1] != 0.0f ? 1.0f / pm[1][1] : 1.0f;
	}
	const float light[4] = { float( ( ndcX * 0.5 + 0.5 ) * fw ), float( ( ndcY * 0.5 + 0.5 ) * fh ), float( lz ), cw > 0 ? 1.0f : -1.0f };
	// lane VKSHADOW3: the three stages on the present device first; red WW_VKVIEW_CONTACTFAR_RED=1 (or the view on GL): GL's
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_CONTACTFAR_RED" ) ) {
		WwVkPresent::lightSay( WwVkPresent::LightContactFar, false, "red WW_VKVIEW_CONTACTFAR_RED=1 or the view not on Vulkan" );
	} else {
		const bool ok = contactFarVk( gbuf, c.tex, W, H, mw, mh, scale, fw, fh, div, light, par, earlyExit, lv, halo ? 1e6f : 0.02f, fade );
		WwVkPresent::lightSay( WwVkPresent::LightContactFar, true, nullptr );
		if ( ok ) {
			fn->glBindFramebuffer( GL_FRAMEBUFFER, c.fbo );	// GL's stages leave the near mask's target bound
			fn->glViewport( 0, 0, mw, mh );
			return QStringLiteral( "far=%1x%2 vk%3" ).arg( fw ).arg( fh ).arg( halo ? QStringLiteral( "(red halo)" ) : QString() );
		}
	}
	auto makeTarget = [fn]( unsigned int & tex, unsigned int & fbo, int w, int h, GLenum ifmt, GLenum fmt, GLenum type ) {
		if ( !tex ) {
			fn->glGenTextures( 1, &tex );
			fn->glGenFramebuffers( 1, &fbo );
		}
		fn->glBindTexture( GL_TEXTURE_2D, tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, fbo );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0 );
	};
	if ( c.fw != fw || c.fh != fh || !c.farDepth ) {
		makeTarget( c.farDepth, c.farDepthFbo, fw, fh, GL_RGBA32F, GL_RGBA, GL_FLOAT );
		makeTarget( c.farMask, c.farMaskFbo, fw, fh, GL_R8, GL_RED, GL_UNSIGNED_BYTE );
		c.fw = fw;
		c.fh = fh;
	}
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	// 1: the min reduction
	fn->glBindFramebuffer( GL_FRAMEBUFFER, c.farDepthFbo );
	fn->glViewport( 0, 0, fw, fh );
	NifSkopeOpenGLContext::Program * prog = r->useProgram( "ww_contact_farmin.prog" );
	if ( !prog )
		return QStringLiteral( "far=refused(ww_contact_farmin.prog)" );
	fn->glActiveTexture( GL_TEXTURE0 );
	fn->glBindTexture( GL_TEXTURE_2D, gbuf );
	prog->uni1i( "gbuf", 0 );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	prog->uni1i( "divisor", div );
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	r->stopProgram();
	// 2: the march over it, in coarse pixels
	fn->glBindFramebuffer( GL_FRAMEBUFFER, c.farMaskFbo );
	prog = r->useProgram( "ww_contact.prog" );
	if ( !prog )
		return QStringLiteral( "far=refused(ww_contact.prog)" );
	fn->glBindTexture( GL_TEXTURE_2D, c.farDepth );
	prog->uni1i( "gbuf", 0 );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), fw, fh );
	prog->uni1f( "maskScale", 1.0f );
	prog->uni4f( "lightCoord", FloatVector4( light[0], light[1], light[2], light[3] ) );
	prog->uni4f( "sssParams", FloatVector4( par ? 0.005f : 0.02f, 0.02f, 4.0f, 96.0f ) );
	prog->uni1f( "sssFloor", 250.0f );
	prog->uni1i( "sssPar", par ? 1 : 0 );
	prog->uni1i( "sssExit", earlyExit ? 1 : 0 );
	prog->uni3f( "sssLightView", float( lv[0] ), float( lv[1] ), float( lv[2] ) );
	prog->uni4f( "sssReach", FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );	// lane FIX1101A: the far tier's own cascade fade (farFade)
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	r->stopProgram();
	// 3: the depth-aware resolve into the near mask, by min. Red WW_CELL_CONTACT_FAR_RED=halo: no depth agreement
	fn->glBindFramebuffer( GL_FRAMEBUFFER, c.fbo );
	fn->glViewport( 0, 0, mw, mh );
	prog = r->useProgram( "ww_contact_farcomp.prog" );
	if ( !prog )
		return QStringLiteral( "far=refused(ww_contact_farcomp.prog)" );
	fn->glBindTexture( GL_TEXTURE_2D, gbuf );
	fn->glActiveTexture( GL_TEXTURE1 );
	fn->glBindTexture( GL_TEXTURE_2D, c.farDepth );
	fn->glActiveTexture( GL_TEXTURE2 );
	fn->glBindTexture( GL_TEXTURE_2D, c.farMask );
	prog->uni1i( "gbuf", 0 );
	prog->uni1i( "farDepth", 1 );
	prog->uni1i( "farMask", 2 );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	fn->glUniform2i( prog->uniLocation( "coarseSize" ), fw, fh );
	prog->uni1f( "maskScale", float( scale ) );
	prog->uni1i( "divisor", div );
	prog->uni1f( "tolerance", halo ? 1e6f : 0.02f );
	/* lane SHADOWBAND1: inside the cascades' reach the tier gives way to them (it counts by 1 - their fade weight): there
	 * the cascade map holds the far casters to the texel, and the tier's 250-unit slab made a thin caster in front of a
	 * wall (a power line 85 u off it) a 384-pixel band of stripes. Past the reach, and with the cascades off, today's tier.
	 * Red WW_CELL_CONTACT_FAR_RED=inside: the tier at every distance (the banding) */
	prog->uni4f( "farFade", FloatVector4( fade[0], fade[1], fade[2], fade[3] ) );
	fn->glEnable( GL_BLEND );
	fn->glBlendEquation( GL_MIN );
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	fn->glBlendEquation( GL_FUNC_ADD );
	fn->glDisable( GL_BLEND );
	r->stopProgram();
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GL_TEXTURE1 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GL_TEXTURE0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	return QStringLiteral( "far=%1x%2%3" ).arg( fw ).arg( fh ).arg( halo ? QStringLiteral( "(red halo)" ) : QString() );
}

static std::uintptr_t g_contactNatKey = 0;
static int g_contactNatW = 0, g_contactNatH = 0;

std::uintptr_t wwContactShadowNativeKey( int & fullW, int & fullH )
{
	if ( !WwVkPresent::viewIsNative() || !g_contactNatKey ) {
		fullW = fullH = 0;
		return 0;
	}
	fullW = g_contactNatW;
	fullH = g_contactNatH;
	return g_contactNatKey;
}

void wwContactShadowPass( Scene * scene )
{
	SetState & s = ss();
	Contact & c = s.c;
	c.valid = false;
	g_contactNatKey = 0;
	g_contactNatW = g_contactNatH = 0;
	if ( !scene || scene->selecting )
		return;
	if ( WwVkPresent::viewIsNative() ) {
		if ( !s.contact || !wwLookdevActive() ) {
			c.last = QStringLiteral( "off" );
			return;
		}
		WwCellAoNativeKeys aoKeys {};
		if ( !wwCellAoNativeKeys( scene, aoKeys ) || !aoKeys.gbufKey || aoKeys.w < 1 || aoKeys.h < 1 ) {
			c.last = QStringLiteral( "on(no native gbuf)" );
			return;
		}
		const FloatVector4 * pmPtr = scene->activeProjection();
		if ( !pmPtr ) {
			c.last = QStringLiteral( "refused(no projection)" );
			return;
		}
		FloatVector4 pm[4];
		for ( int k = 0; k < 4; k++ )
			pm[k] = pmPtr[k];
		Matrix4 Pu;
		if ( wwGameTaaUnjittered( Pu ) ) {
			const float * u = Pu.data();
			for ( int k = 0; k < 4; k++ )
				pm[k] = FloatVector4( u[k * 4 + 0], u[k * 4 + 1], u[k * 4 + 2], u[k * 4 + 3] );
		}
		if ( pm[3][3] == 1.0f ) {
			c.last = QStringLiteral( "refused(orthographic view)" );
			return;
		}
		ContactPreset p = contactPreset( s.contact );
		const bool par = wwShadowPar( WwParContact );
		const bool full = wwShadowRed( "contactfull" );
		if ( par ) {
			p.samples = full ? 384 : 192;
			p.scale = full ? p.scale : 2;
		}
		const bool standaloneNif = ( scene->bounds().radius > 1.0f && scene->bounds().radius < 1500.0f );
		if ( standaloneNif )
			p.scale = 1;
		const int W = aoKeys.w, H = aoKeys.h;
		const int mw = ( W + p.scale - 1 ) / p.scale, mh = ( H + p.scale - 1 ) / p.scale;
		static char sContactMaskKey;
		const std::uintptr_t kMask = reinterpret_cast<std::uintptr_t>( &sContactMaskKey );
		std::string why;
		if ( !WwVkPresent::sharedTargetNative( kMask, 0, mw, mh, 1, 0x8229u /*GL_R8*/, why ) ) {
			c.last = QStringLiteral( "refused(native target: %1)" ).arg( QString::fromStdString( why ) );
			return;
		}
		float sunDir[3], disc[3];
		wwLookdevShadowLight( sunDir, disc );
		const Transform & vt = scene->view;
		double lv[3];
		for ( int i = 0; i < 3; i++ )
			lv[i] = vt.rotation( i, 0 ) * sunDir[0] + vt.rotation( i, 1 ) * sunDir[1] + vt.rotation( i, 2 ) * sunDir[2];
		norm3( lv );
		if ( wwShadowRed( "contactflip" ) )
			for ( double & v : lv )
				v = -v;
		const double cx = pm[0][0] * lv[0] + pm[1][0] * lv[1] + pm[2][0] * lv[2];
		const double cy = pm[0][1] * lv[0] + pm[1][1] * lv[1] + pm[2][1] * lv[2];
		const double cz = pm[0][2] * lv[0] + pm[1][2] * lv[1] + pm[2][2] * lv[2];
		double cw = pm[0][3] * lv[0] + pm[1][3] * lv[1] + pm[2][3] * lv[2];
		if ( std::fabs( cw ) < 1e-6 )
			cw = cw < 0 ? -1e-6 : 1e-6;
		const double lx = ( cx / cw * 0.5 + 0.5 ) * mw, ly = ( cy / cw * 0.5 + 0.5 ) * mh, lz = cz / cw * 0.5 + 0.5;
		const WwContactBands B = wwContactBands( float( lx ), float( ly ), mw, mh );
		if ( B.waves <= 0 ) {
			c.last = QStringLiteral( "native-vk(no waves)" );
			return;
		}
		float lineReach[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const bool aerialChunk = ( scene->bounds().radius > 8000.0f );
		{
			WwCascadePreset cp;
			const bool reach = !aerialChunk && wwShadowCascadePreset( cp ) && !wwShadowRed( "contactreach" );
			c.reach = reach ? kContactReach : 0.0f;
			lineReach[0] = c.reach;
			lineReach[2] = reach ? float( cp.D ) : 0.0f;
		}
		WwVkPresent::LightRun t;
		t.pass = WwVkPresent::LightContact;
		WwVkPresent::LightImage gi;
		gi.share = aoKeys.gbufKey;
		gi.glFmt = 0x8814u; // GL_RGBA32F
		gi.w = W;
		gi.h = H;
		t.img.push_back( gi );
		WwVkPresent::LightImage mi;
		mi.share = kMask;
		mi.glFmt = 0x8229u; // GL_R8
		mi.w = mw;
		mi.h = mh;
		t.img.push_back( mi );
		WwVkPresent::LightDispatch d;
		d.kernel = WwVkPresent::LightContactK;
		d.out0 = 1;
		d.t[0] = 0;
		d.gx = std::min( B.waves, 32768 );
		d.gy = ( B.waves + 32767 ) / 32768;
		const float tanX = pm[0][0] != 0.0f ? 1.0f / pm[0][0] : 1.0f;
		const float tanY = pm[1][1] != 0.0f ? 1.0f / pm[1][1] : 1.0f;
		const float thick = aerialChunk ? 0.025f : ( standaloneNif ? 0.008f : ( par ? 0.005f : 0.02f ) );
		const float contrast = standaloneNif ? 2.0f : 4.0f;
		if ( standaloneNif && lineReach[0] > 0.0f )
			lineReach[0] = std::min( lineReach[0], 18.0f );
		const float pc[6][4] = {
			{ float( lx ), float( ly ), float( lz ), cw > 0 ? 1.0f : -1.0f },
			{ thick, 0.02f, contrast, float( p.samples ) },
			{ lineReach[0], lineReach[1], lineReach[2], lineReach[3] },
			{ float( p.scale ), 1.5f, tanX, tanY },
			{ float( W ), float( H ), float( mw ), float( mh ) },
			{ float( B.bands.size() ), float( B.waves ), 0.0f, 0.0f }
		};
		std::memcpy( d.pc, pc, sizeof( pc ) );
		std::memcpy( d.pc + 112, B.first, sizeof( B.first ) );
		t.d.push_back( d );
		t.buf.resize( B.bands.size() * sizeof( WwContactBand ) );
		std::memcpy( t.buf.data(), B.bands.data(), t.buf.size() );
		if ( WwVkPresent::lightRun( t, why ) ) {
			g_contactNatKey = kMask;
			g_contactNatW = W;
			g_contactNatH = H;
			c.fullW = W;
			c.fullH = H;
			c.w = mw;
			c.h = mh;
			c.valid = true;
			c.last = QStringLiteral( "native-vk(%1x%2,s=%3)" ).arg( mw ).arg( mh ).arg( p.samples );
			WwVkPresent::lightSay( WwVkPresent::LightContact, true, nullptr );
		} else {
			c.last = QStringLiteral( "refused(native lightRun: %1)" ).arg( QString::fromStdString( why ) );
		}
		return;
	}
	if ( !scene->renderer )
		return;
	if ( !s.contact || !wwLookdevActive() ) {
		c.last = QStringLiteral( "off" );
		return;
	}
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	if ( !unitsOk( fn ) ) {
		c.last = QStringLiteral( "refused(fewer than 26 texture units)" );
		return;
	}
	WwCellAoTargets g;
	if ( !wwCellAoTargets( scene, g ) || !g.gbuf ) {
		c.last = QStringLiteral( "on(no opaque pass: the cell view only)" );
		return;
	}
	const auto & pm = r->globalUniforms->projectionMatrix;
	if ( pm[3][3] == 1.0f ) {
		c.last = QStringLiteral( "refused(orthographic view)" );
		return;
	}
	ContactPreset p = contactPreset( s.contact );
	// lane SHADOWPAR1: FO4CS's march (384 samples, 0.5 % thickness) with its fades and rejects (ww_contact.frag sssPar)
	const bool par = wwShadowPar( WwParContact );
	// the same 384-full-pixel reach on a half-res mask with half the steps, the usual shipped-game trade (the mask is soft anyway).
	// Red WW_SHADOW_RED=contactfull brings back the full-res 384-sample march.
	const bool full = wwShadowRed( "contactfull" );
	if ( par ) {
		p.samples = full ? 384 : 192;
		p.scale = full ? p.scale : 2;
	}
	// stop marching once every lane is past the contrast floor (the output is 0 from there on: exact).
	// Red WW_SHADOW_RED=contactnoexit marches every sample.
	const bool earlyExit = par && !wwShadowRed( "contactnoexit" );
	const void * ctx = QOpenGLContext::currentContext();
	if ( ctx != c.ctx ) {
		c.ctx = ctx;
		c.tex = c.fbo = 0;
		c.w = c.h = 0;
		c.up = c.upFbo = 0;	// lane PERFFIX2
		c.upW = c.upH = 0;
	}
	const int W = g.w, H = g.h, mw = ( W + p.scale - 1 ) / p.scale, mh = ( H + p.scale - 1 ) / p.scale;
	if ( !c.tex ) {
		fn->glGenTextures( 1, &c.tex );
		fn->glGenFramebuffers( 1, &c.fbo );
	}
	GLint prevTex = 0, prevFbo = 0, prevRead = 0, vp[4], prevActive = 0;
	fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	/* lane EMPTY240 R11-2: the active unit, four enables and the masks kept (build 86 read them every frame, contact
	 * 0.10 ms CPU; glstatememo.h, red WW_GLSTATE_MEMO_RED=1); the targets, the binding and the viewport still asked */
	if ( c.entry.due() ) {
		GLint now[10] = { GL_TEXTURE0, 0, 0, 0, 0, 1, 1, 1, 1, 1 };
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &now[0] );
		now[1] = fn->glIsEnabled( GL_DEPTH_TEST ) ? 1 : 0;
		now[2] = fn->glIsEnabled( GL_BLEND ) ? 1 : 0;
		now[3] = fn->glIsEnabled( GL_CULL_FACE ) ? 1 : 0;
		now[4] = fn->glIsEnabled( GL_SCISSOR_TEST ) ? 1 : 0;
		GLboolean dm = GL_TRUE, cm[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &dm );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, cm );
		now[5] = dm ? 1 : 0;
		for ( int k = 0; k < 4; k++ )
			now[6 + k] = cm[k] ? 1 : 0;
		c.entry.keep( now, "contact entry" );
	}
	prevActive = c.entry.v[0];
	if ( c.w != mw || c.h != mh ) {
		fn->glBindTexture( GL_TEXTURE_2D, c.tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_R8, mw, mh, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		fn->glBindFramebuffer( GL_FRAMEBUFFER, c.fbo );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c.tex, 0 );
		c.w = mw;
		c.h = mh;
		c.okKey = 0;
	}
	fn->glBindFramebuffer( GL_FRAMEBUFFER, c.fbo );
	// lane EMPTY240 R11-2: asked once a shape (build 86 every frame); red WW_GLSTATE_MEMO_RED=1: every frame
	const quint64 okKey = quint64( c.fbo & 0xFFFF ) | quint64( mw & 0xFFFF ) << 16 | quint64( mh & 0xFFFF ) << 32 | quint64( 1 ) << 48;
	const bool complete = ( c.okKey == okKey && !wwGlStateMemoRed() )
		|| fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
	c.okKey = complete ? okKey : 0;
	NifSkopeOpenGLContext::Program * prog = complete ? r->useProgram( "ww_contact.prog" ) : nullptr;
	if ( !prog ) {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		c.last = complete ? QStringLiteral( "refused(ww_contact.prog did not link)" ) : QStringLiteral( "refused(target incomplete)" );
		return;
	}
	timerBegin( fn, s.tmContact );
	PassTime::subBegin( PassTime::ContactMarch );	// lane PERFFIX2: "| sub contact" each frame
	const bool wasDepth = c.entry.v[1] != 0, wasBlend = c.entry.v[2] != 0;
	const bool wasCull = c.entry.v[3] != 0, wasScissor = c.entry.v[4] != 0;
	const GLboolean depthMask = c.entry.v[5] ? GL_TRUE : GL_FALSE;
	GLboolean colorMask[4];
	for ( int k = 0; k < 4; k++ )
		colorMask[k] = c.entry.v[6 + k] ? GL_TRUE : GL_FALSE;
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glViewport( 0, 0, mw, mh );

	// the light in view space, then where it projects (Bend's light coordinate)
	float sunDir[3], disc[3];
	wwLookdevShadowLight( sunDir, disc );
	const Transform & vt = scene->view;
	double lv[3];
	for ( int i = 0; i < 3; i++ )
		lv[i] = vt.rotation( i, 0 ) * sunDir[0] + vt.rotation( i, 1 ) * sunDir[1] + vt.rotation( i, 2 ) * sunDir[2];
	norm3( lv );
	if ( wwShadowRed( "contactflip" ) )
		for ( double & v : lv )
			v = -v;
	const double cx = pm[0][0] * lv[0] + pm[1][0] * lv[1] + pm[2][0] * lv[2];
	const double cy = pm[0][1] * lv[0] + pm[1][1] * lv[1] + pm[2][1] * lv[2];
	const double cz = pm[0][2] * lv[0] + pm[1][2] * lv[1] + pm[2][2] * lv[2];
	double cw = pm[0][3] * lv[0] + pm[1][3] * lv[1] + pm[2][3] * lv[2];
	if ( std::fabs( cw ) < 1e-6 )
		cw = cw < 0 ? -1e-6 : 1e-6;
	// mask pixels, bottom-left origin (the g-buffer's own row order)
	const double lx = ( cx / cw * 0.5 + 0.5 ) * mw, ly = ( cy / cw * 0.5 + 0.5 ) * mh, lz = cz / cw * 0.5 + 0.5;

	fn->glActiveTexture( GL_TEXTURE0 );
	fn->glBindTexture( GL_TEXTURE_2D, g.gbuf );
	prog->uni1i( "gbuf", 0 );
	fn->glUniform2i( prog->uniLocation( "fullSize" ), W, H );
	prog->uni1f( "maskScale", float( p.scale ) );
	prog->uni4f( "lightCoord", FloatVector4( float( lx ), float( ly ), float( lz ), cw > 0 ? 1.0f : -1.0f ) );
	// the thickness window (2 % of the depth, 1.5 units at least), Bend's bilinear threshold 0.02 and contrast 4
	prog->uni4f( "sssParams", FloatVector4( par ? 0.005f : 0.02f, 0.02f, 4.0f, float( p.samples ) ) );
	prog->uni1f( "sssFloor", 1.5f );
	prog->uni1i( "sssPar", par ? 1 : 0 );
	prog->uni1i( "sssExit", earlyExit ? 1 : 0 );
	prog->uni3f( "sssLightView", float( lv[0] ), float( lv[1] ), float( lv[2] ) );
	/* lane FIX1101A (LATE ITEM 14, bungo's "banding on shadows"): inside the cascades' reach the near march stops
	 * kContactReach game units from the receiver (opening up as the cascades fade out); a thin caster further off is the
	 * cascade map's. Offline twin notes/fix1101a/fx/tools/wiretwin.py: a wire 85 u in front of a wall at 2700 u drew a row
	 * of dashes (stair 1.30 px composed); with the reach the cascade line alone (0.20 px); a wire 6 u off keeps its contact.
	 * Red WW_SHADOW_RED=contactreach: the march's whole reach, as before (live). */
	float lineReach[4] = { 0.0f, 0.0f, 0.0f, 0.0f };	// lane PERFFIX2: the same reach for the compute march
	{
		WwCascadePreset cp;
		const bool reach = s.csmSeen && wwShadowCascadePreset( cp ) && !wwShadowRed( "contactreach" );
		prog->uni4f( "sssReach", FloatVector4( reach ? kContactReach : 0.0f, 0.0f, reach ? float( cp.D ) : 0.0f, 0.0f ) );
		prog->uni2f( "sssTan", pm[0][0] != 0.0f ? 1.0f / pm[0][0] : 1.0f, pm[1][1] != 0.0f ? 1.0f / pm[1][1] : 1.0f );
		c.reach = reach ? kContactReach : 0.0f;
		lineReach[0] = c.reach;
		lineReach[2] = reach ? float( cp.D ) : 0.0f;
	}
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	// lane PERFFIX2 (item 7): the line-layout compute march where it can run (not SHADOWPAR1's tiers, not the red)
	const bool lineAsked = !par && !wwShadowRed( "contactfrag" );
	const bool line = lineAsked && contactLineReady();
	if ( line ) {
		r->stopProgram();
		const float light[4] = { float( lx ), float( ly ), float( lz ), cw > 0 ? 1.0f : -1.0f };
		const float params[4] = { 0.02f, 0.02f, 4.0f, float( p.samples ) };
		const float tanXY[2] = { pm[0][0] != 0.0f ? 1.0f / pm[0][0] : 1.0f, pm[1][1] != 0.0f ? 1.0f / pm[1][1] : 1.0f };
		contactLineRun( g.gbuf, c.tex, W, H, mw, mh, p.scale, light, params, 1.5f, lineReach, tanXY );
	} else {
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		r->stopProgram();
	}
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	const QString far = wwLookOn( WwLook::ContactFar )
		? contactFarPass( r, c, g.gbuf, W, H, mw, mh, p.scale, cx / cw, cy / cw, lz, cw, lv, par, earlyExit ) : QStringLiteral( "far=off" );
	/* lane PERFFIX2 (item 7): a half-size mask comes back to full size through a depth-aware bilinear upsample
	 * (ww_contact_up.frag, 2 % of the depth), so a silhouette's contact does not bleed onto what lies behind it; the
	 * receivers then read the full-size mask. Red WW_SHADOW_RED=contactbilinear: the half-size mask, bilinear, as before */
	c.upValid = false;
	QString upWord = p.scale == 1 ? QStringLiteral( "full" ) : QStringLiteral( "bilinear" );
	if ( p.scale == 2 && !wwShadowRed( "contactbilinear" ) ) {
		if ( !c.up ) {
			fn->glGenTextures( 1, &c.up );
			fn->glGenFramebuffers( 1, &c.upFbo );
		}
		if ( c.upW != W || c.upH != H ) {
			fn->glBindTexture( GL_TEXTURE_2D, c.up );
			fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_R8, W, H, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glBindFramebuffer( GL_FRAMEBUFFER, c.upFbo );
			fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c.up, 0 );
			c.upW = W;
			c.upH = H;
		}
		fn->glBindFramebuffer( GL_FRAMEBUFFER, c.upFbo );
		NifSkopeOpenGLContext::Program * up = fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE
			? r->useProgram( "ww_contact_up.prog" ) : nullptr;
		if ( up ) {
			fn->glViewport( 0, 0, W, H );
			fn->glActiveTexture( GL_TEXTURE0 );
			fn->glBindTexture( GL_TEXTURE_2D, g.gbuf );
			fn->glActiveTexture( GL_TEXTURE1 );
			fn->glBindTexture( GL_TEXTURE_2D, c.tex );
			up->uni1i( "gbuf", 0 );
			up->uni1i( "mask", 1 );
			fn->glUniform2i( up->uniLocation( "fullSize" ), W, H );
			fn->glUniform2i( up->uniLocation( "maskSize" ), mw, mh );
			up->uni1f( "maskScale", float( p.scale ) );
			up->uni1f( "tolerance", 0.02f );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			r->stopProgram();
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glActiveTexture( GL_TEXTURE0 );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			c.upValid = true;
			upWord = QStringLiteral( "depth" );
		} else {
			upWord = QStringLiteral( "refused(ww_contact_up.prog)" );
		}
	}
	PassTime::subEnd( PassTime::ContactMarch );
	timerEnd( fn, s.tmContact );
	/* lane SHADOWBAND1: WW_SHADOW_CONTACT_DUMP=<ABSOLUTE dir> (gates only): the frame's opaque pass (gbuf.bin, RGBA32F view
	 * normal + linear depth, bottom row first), the composed mask (mask.bin, R8) and the march's inputs (contact.txt),
	 * rewritten every pass (the last write is the grabbed frame); notes/shadowband1/tools/contact_twin.py replays them */
	{
		const QString cd = wwEnvStr( "WW_SHADOW_CONTACT_DUMP" ).trimmed();
		if ( !cd.isEmpty() && QDir::isAbsolutePath( cd ) && QDir().mkpath( cd ) ) {
			std::vector<float> gb( size_t( W ) * size_t( H ) * 4 );
			std::vector<unsigned char> mk( size_t( mw ) * size_t( mh ) );
			GLint pack = 0, align = 4;
			fn->glGetIntegerv( GL_PIXEL_PACK_BUFFER_BINDING, &pack );
			fn->glGetIntegerv( GL_PACK_ALIGNMENT, &align );
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
			fn->glPixelStorei( GL_PACK_ALIGNMENT, 1 );
			fn->glActiveTexture( GL_TEXTURE0 );
			fn->glBindTexture( GL_TEXTURE_2D, g.gbuf );
			fn->glGetTexImage( GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, gb.data() );
			fn->glBindTexture( GL_TEXTURE_2D, c.tex );
			fn->glGetTexImage( GL_TEXTURE_2D, 0, GL_RED, GL_UNSIGNED_BYTE, mk.data() );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glPixelStorei( GL_PACK_ALIGNMENT, align );
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, GLuint( pack ) );
			QFile fg( cd + QStringLiteral( "/gbuf.bin" ) ), fm( cd + QStringLiteral( "/mask.bin" ) ), ft( cd + QStringLiteral( "/contact.txt" ) );
			if ( fg.open( QIODevice::WriteOnly ) )
				fg.write( reinterpret_cast<const char *>( gb.data() ), qint64( gb.size() * sizeof( float ) ) );
			if ( fm.open( QIODevice::WriteOnly ) )
				fm.write( reinterpret_cast<const char *>( mk.data() ), qint64( mk.size() ) );
			if ( ft.open( QIODevice::WriteOnly | QIODevice::Text ) )
				ft.write( QStringLiteral( "full %1 %2\nmask %3 %4\nscale %5\nlight %6 %7 %8 %9\nsamples %10\npar %11\nexit %12\nlightview %13 %14 %15\nfar %16\n" )
					.arg( W ).arg( H ).arg( mw ).arg( mh ).arg( p.scale ).arg( lx, 0, 'f', 3 ).arg( ly, 0, 'f', 3 ).arg( lz, 0, 'f', 6 )
					.arg( cw > 0 ? 1 : -1 ).arg( p.samples ).arg( par ? 1 : 0 ).arg( earlyExit ? 1 : 0 )
					.arg( lv[0], 0, 'f', 6 ).arg( lv[1], 0, 'f', 6 ).arg( lv[2], 0, 'f', 6 ).arg( far ).toUtf8() );
		}
	}

	fn->glActiveTexture( GLenum( prevActive ) );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
	fn->glDepthMask( depthMask );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	wasDepth ? fn->glEnable( GL_DEPTH_TEST ) : fn->glDisable( GL_DEPTH_TEST );
	wasBlend ? fn->glEnable( GL_BLEND ) : fn->glDisable( GL_BLEND );
	wasCull ? fn->glEnable( GL_CULL_FACE ) : fn->glDisable( GL_CULL_FACE );
	wasScissor ? fn->glEnable( GL_SCISSOR_TEST ) : fn->glDisable( GL_SCISSOR_TEST );

	c.valid = true;
	c.doc = scene->nifModel;
	c.fullW = W;
	c.fullH = H;
	c.last = QStringLiteral( "on mask=%1x%2 full=%3x%4 samples=%5 light=%6,%7,%8,%9 gpu_ms=%10 mem_mb=%11 par=%12 exit=%13" ).arg( mw ).arg( mh )
		.arg( W ).arg( H ).arg( p.samples ).arg( lx, 0, 'f', 1 ).arg( ly, 0, 'f', 1 ).arg( lz, 0, 'f', 6 ).arg( cw > 0 ? 1 : -1 )
		.arg( s.tmContact.ms, 0, 'f', 4 ).arg( double( mw ) * mh / ( 1024.0 * 1024.0 ), 0, 'f', 2 ).arg( par ? 1 : 0 ).arg( earlyExit ? 1 : 0 )
		+ QStringLiteral( " reach=%1" ).arg( c.reach, 0, 'f', 0 )	// lane FIX1101A: 0 = the whole march (red / no cascades)
		// lane PERFFIX2 (item 7): which march ran (line = the compute pass; frag(why)) and how the receivers read it
		+ QStringLiteral( " path=%1 up=%2 gl=%3.%4" ).arg( line ? QStringLiteral( "line" ) : !lineAsked
			? QStringLiteral( "frag" ) : QStringLiteral( "frag(%1)" ).arg( contactLine().why ) ).arg( upWord )
			.arg( contactLine().major ).arg( contactLine().minor )
		+ QStringLiteral( " " ) + far;
}

bool wwShadowSetActive( Scene * scene )
{
	const SetState & s = ss();
	if ( !scene )
		return false;
	// a pinned debug view draws even when the terrain has nothing to cast (sun under the horizon: the view shows lit).
	// Red WW_SHADOW_RED=viewidle brings back the old rule (no view at all, the plain shaded picture).
	const bool viewPinned = s.view > 0 && ( s.terrain > 0 || s.contact > 0 ) && !wwShadowRed( "viewidle" );
	return ( s.t.valid && s.terrain > 0 ) || ( s.c.valid && s.c.doc == scene->nifModel ) || viewPinned
		|| wwCloudShadowValid();	// lane CLOUD3: the clouds alone also need the receivers
}

void wwShadowSetUniforms( Scene * scene, NifSkopeOpenGLContext::Program * prog, bool csmValid, const float csmTexel[3] )
{
	if ( !scene || !scene->renderer || !prog || prog->uniLocation( "ussOn" ) < 0 )
		return;
	SetState & s = ss();
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	// the volumetric fog's froxels and the effect shaders' (blended) surfaces: no screen-space term
	const bool volume = prog->uniLocation( "volStage" ) >= 0;
	// fo4_default also samples a GreyscaleMap (palettes), so only the effect shaders' own uniforms mark an effect.
	// Red WW_SHADOW_RED=contactgrey brings back the old test that kept contact off every fo4_default surface.
	const bool effect = prog->uniLocation( "hasGreyscaleMap" ) >= 0 || prog->uniLocation( "useFalloff" ) >= 0
		|| ( wwShadowRed( "contactgrey" ) && prog->uniLocation( "GreyscaleMap" ) >= 0 );
	const bool noScreen = volume || effect;
	const bool terr = s.terrain > 0 && s.t.valid && s.t.tex[s.t.front];
	const bool contact = !noScreen && s.c.valid && s.c.doc == scene->nifModel && s.c.tex;
	const bool upgraded = s.cascade > 0 && csmValid;
	s.csmSeen = csmValid;
	// a frame with the cascades invalid (the Shadows row off) runs the composition so CSM1's path never reads them
	const bool on = upgraded || terr || contact || !csmValid;
	prog->uni1i( "ussOn", on ? 1 : 0 );
	const bool units = unitsOk( fn );
	if ( units ) {
		WwCellUni::Units<std::remove_pointer_t<decltype( fn )>> u( fn, wwCellUniDsa() );	// lane CELLUNI2: no query with DSA
		u.bind( WwCellUnit::TerrShadow, GL_TEXTURE_2D, terr ? s.t.tex[s.t.front] : 0 );
		// lane PERFFIX2 (item 7): the depth-aware full-size mask when this frame made one
		u.bind( WwCellUnit::ContactShadow, GL_TEXTURE_2D, contact ? ( s.c.upValid ? s.c.up : s.c.tex ) : 0 );
		u.done();
		prog->uni1i( "ussTerrMap", WwCellUnit::TerrShadow );
		prog->uni1i( "ussContactMap", WwCellUnit::ContactShadow );
	}
	// lane CLOUD3: before the early out, so the clouds' factor (or its 0) reaches every receiver
	wwCloudShadowUniforms( scene, prog, volume, s.airAmb );
	if ( !on )
		return;
	prog->uni1i( "ussCsmOn", csmValid ? 1 : 0 );
	WwCascadePreset cp;
	const bool vogel = upgraded && wwShadowCascadePreset( cp ) && !wwShadowRed( "novogel" );
	/* MODULES1 R7 item 9: w 1 = the receiver plane's depth slope with each tap's walk held to 4 texels, 2 = the red
	 * WW_SHADOW_RED=walk2000 (the walk clamped at 2000 u: a grazed wall reads half lit behind its own pier) */
	const bool walkRed = wwShadowRed( "walk2000" );
	prog->uni4f( "ussCsmFilter", FloatVector4( vogel ? 1.0f : 0.0f, cp.radius, float( cp.taps ),
		( vogel && !volume ) ? ( walkRed ? 2.0f : 1.0f ) : 0.0f ) );
	if ( vogel && !volume ) {
		static int saidWalk = -1;
		static float saidTexel = -1.0f;
		if ( saidWalk != int( walkRed ) || saidTexel != csmTexel[0] ) {
			saidWalk = int( walkRed );
			saidTexel = csmTexel[0];
			if ( walkRed )
				std::fprintf( stderr, "sun cascades filter: RED walk2000: a tap's depth follows the receiver's slope up to 2000 u along the light "
					"(a wall the sun grazes compares half of its taps past every caster)\n" );
			else
				std::fprintf( stderr, "sun cascades filter: a tap's depth follows the receiver's slope for at most 4 texels along the light "
					"(%.2f / %.2f / %.2f u in cascades 0 / 1 / 2), a steeper tap is pulled toward the point (red WW_SHADOW_RED=walk2000)\n",
					double( 4.0f * csmTexel[0] ), double( 4.0f * csmTexel[1] ), double( 4.0f * csmTexel[2] ) );
		}
	}
	// lane SHADOWPAR1: FO4CS's world-unit radius clamp(r, 1, 6) x {0.8, 1, 1.2} x {1, 3, 10}, its taps per cascade
	const float wr = std::clamp( cp.radius, 1.0f, 6.0f );
	prog->uni4f( "ussCsmWorld", FloatVector4( vogel && wwShadowPar( WwParCascRadius ) ? 1.0f : 0.0f, wr * 0.8f, wr * 3.0f, wr * 12.0f ) );
	prog->uni3f( "ussCsmTexel", csmTexel[0], csmTexel[1], csmTexel[2] );
	prog->uni1f( "ussCsmPhase", vogel && wwShadowPar( WwParCascPhase ) && wwGameTaaOn() ? float( s.frame % 61 ) : 0.0f );
	prog->uni3f( "ussCsmBias", cp.biasTexels * csmTexel[0], cp.biasTexels * csmTexel[1], cp.biasTexels * csmTexel[2] );
	prog->uni1i( "ussTerrOn", terr ? 1 : 0 );
	if ( !terr )
		prog->uni2f( "ussDim", 0.0f, 0.0f );
	if ( terr ) {
		const Terrain & t = s.t;
		const double span = t.pubN * t.pubT;
		prog->uni4f( "ussTerrXform", FloatVector4( float( 1.0 / span ), float( -t.pubX0 / span ), float( 1.0 / span ), float( -t.pubY0 / span ) ) );
		// zmin, span, the receiver's bias (world units up), the edge fade (uv)
		/* MODULES1 M9: a negative w = the fade circle's radius around the eye (world units): 3/8 of the map, or the
		 * published map's nearest edge from the eye if nearer (a map still being re-rastered behind a fast eye) */
		float edgeFade = 0.02f;
		if ( !wwShadowTerrSquareRed() ) {
			const Transform & vt = scene->view;
			const double sc = vt.scale != 0.0f ? double( vt.scale ) : 1.0;
			double e[2] = { 0, 0 };
			for ( int a = 0; a < 2; a++ ) {
				for ( int k = 0; k < 3; k++ )
					e[a] -= vt.rotation( k, a ) * vt.translation[k];
				e[a] /= sc;
			}
			const double edge = std::min( { e[0] - t.pubX0, t.pubX0 + span - e[0], e[1] - t.pubY0, t.pubY0 + span - e[1] } );
			edgeFade = -float( std::max( 1.0, std::min( span * 0.375, edge ) ) );
		}
		prog->uni4f( "ussTerrRange", FloatVector4( t.pubZmin, t.pubSpan, float( 0.05 * t.pubT + 4.0 ), edgeFade ) );
		// lane SHADOWPAR1: the near tier's atlas rows and window (off: the far map alone, as before)
		const float rowsAll = float( t.pubN + t.pubNn + t.pubExtra * t.pubN );
		if ( t.pubNn > 0 ) {
			const double ns = t.pubNn * t.pubNT;
			prog->uni4f( "ussTerrAtlas", FloatVector4( float( t.pubN ) / rowsAll, float( t.pubNn ) / float( t.pubN ), float( t.pubN ) / rowsAll,
				float( t.pubNn ) / rowsAll ) );
			prog->uni4f( "ussTerrNearXform", FloatVector4( float( 1.0 / ns ), float( -t.pubNX0 / ns ), float( 1.0 / ns ), float( -t.pubNY0 / ns ) ) );
		} else {
			prog->uni4f( "ussTerrAtlas", FloatVector4( float( t.pubN ) / rowsAll, 0.0f, 0.0f, 0.0f ) );
		}
		// lane FAR5: the terrain-only heights' and sweep's rows (v offsets, v scale) and FO4CS's fFarMapGroundBand 250;
		// red WW_SHADOW_GROUNDGATE_RED=allup treats every receiver as elevated (band < 0)
		const bool gateUp = wwEnvStr( "WW_SHADOW_GROUNDGATE_RED" ) == QLatin1String( "allup" );
		// (the v scale stays for the fog's froxels: the far tier's rows are scaled by it; they read no extra block)
		prog->uni4f( "ussTerrExtra", t.pubExtra > 0
			? FloatVector4( volume ? 0.0f : float( t.pubN + t.pubNn ) / rowsAll,
				t.pubExtra >= 2 && !volume ? float( 2 * t.pubN + t.pubNn ) / rowsAll : 0.0f,
				float( t.pubN ) / rowsAll, gateUp ? -1.0f : 250.0f )
			: FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );
		// lane FAR6: FO4CS's light-space self-test (bFarMapLightSpaceSelfTest, on in its ini) in place of the band:
		// relief band, margin cap 100, the height quantum; reds =band (FO4CS's 0) and =norelief
		// lane FAR7: relief low edge 2 far texels (256/320 u, FO4CS 293), measured in notes/far7/relief; red =far6 (4)
		const QString gateRed = wwEnvStr( "WW_SHADOW_GROUNDGATE_RED" );
		const bool selfOn = t.pubExtra >= 2 && !volume && !gateUp && gateRed != QLatin1String( "band" );
		const double reliefTexels = gateRed == QLatin1String( "far6" ) ? 4.0 : 2.0;
		prog->uni4f( "ussTerrSelf", FloatVector4( selfOn ? 1.0f : 0.0f,
			gateRed == QLatin1String( "norelief" ) ? 0.0f : float( reliefTexels * t.pubT ), 100.0f, t.pubSpan / 65535.0f ) );
		prog->uni2f( "ussTerrSize", float( t.pubN ), float( t.pubNn ) );
		// the disc penumbra and FO4CS's slope bias: surfaces only (the fog's froxels keep the plain lookup)
		prog->uni4f( "ussTerrPen", FloatVector4( wwShadowPar( WwParPenumbra ) && !volume ? 1.0f : 0.0f, float( t.pubT ),
			float( t.pubTanLo ), float( t.pubTanHi ) ) );
		const double sinEl = std::max( std::sin( t.pubElev * kDeg ), std::sin( 1.0 * kDeg ) );
		// lane FAR5: 2 = the slope from the heights (red WW_SHADOW_SLOPEMAP_RED=flat: 3, the gradient 0)
		const float slopeOn = wwShadowPar( WwParTerrSlope ) && !volume ? 1.0f : 0.0f;
		const float slopeMap = slopeOn > 0.0f && t.pubExtra > 0 && wwLookOn( WwLook::TerrSlopeMap )
			? ( wwEnvStr( "WW_SHADOW_SLOPEMAP_RED" ) == QLatin1String( "flat" ) ? 3.0f : 2.0f ) : slopeOn;
		prog->uni4f( "ussTerrBias", FloatVector4( slopeMap, float( sinEl ), t.strength, float( t.pubNT ) ) );
		// FO4CS: ambient and specular dimmed to 0.5 in full terrain shadow, faded with the strength
		const float dim = wwShadowPar( WwParDim ) ? 0.5f * t.strength : 0.0f;
		prog->uni2f( "ussDim", dim, dim );
		// lane GAPLOOK1 (TERRSHADOWLEFT): the PBR path's ambient and environment dimmed the same way (red all: the sun too)
		prog->uni1i( "ussPbrDim", !wwLookOn( WwLook::TerrPbrDim ) ? 0 : wwEnvStr( "WW_SHADOW_PBRDIM_RED" ) == QLatin1String( "all" ) ? 2 : 1 );
		// world from view: Q = R^T (p - t) / sc
		const Transform & vt = scene->view;
		const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
		float m[16];
		for ( int i = 0; i < 3; i++ ) {
			float k = 0.0f;
			for ( int j = 0; j < 3; j++ ) {
				m[j * 4 + i] = vt.rotation( j, i ) / sc;	// column j, row i: R^T(i, j) = R(j, i)
				k -= vt.rotation( j, i ) * vt.translation[j];
			}
			m[12 + i] = k / sc;
		}
		m[3] = m[7] = m[11] = 0.0f;
		m[15] = 1.0f;
		const int l = prog->uniLocation( "ussWorldFromView" );
		if ( l >= 0 ) {
			fn->glUniformMatrix4fv( l, 1, GL_FALSE, m );
			WwCellUni::wrote( prog->wwUni, l, 1 );	// lane CELLUNI2: a raw write
		}
	}
	prog->uni1i( "ussContactOn", contact ? 1 : 0 );
	if ( contact )
		prog->uni2f( "ussContactInvSize", 1.0f / float( std::max( s.c.fullW, 1 ) ), 1.0f / float( std::max( s.c.fullH, 1 ) ) );
	prog->uni2f( "ussTail", terr && wwShadowPar( WwParFogTail ) ? 1.0f : 0.0f, s.airAmb );
	prog->uni1i( "ussView", s.view );
	prog->uni1i( "ussRed", ( wwShadowRed( "terrseam" ) ? 1 : 0 ) | ( wwShadowRed( "mulcompose" ) ? 2 : 0 ) );
}

bool wwTerrainShadowPending()
{
	const SetState & s = ss();
	return s.terrain > 0 && ( s.job.busy || s.t.uploading || s.terrWants );
}

bool wwTerrainShadowMap( WwTerrainShadowMap & out )
{
	const SetState & s = ss();
	const Terrain & t = s.t;
	if ( s.terrain <= 0 || !t.valid || !t.tex[t.front] )
		return false;
	out.tex = t.tex[t.front];
	out.n = t.pubN;
	out.x0 = t.pubX0;
	out.y0 = t.pubY0;
	out.texel = t.pubT;
	out.elevDeg = t.pubElev;
	out.azDeg = t.pubAz;
	out.zLo = t.pubZmin;
	out.zSpan = t.pubSpan;
	return true;
}

QString wwShadowSetSummary()
{
	const SetState & s = ss();
	WwCascadePreset cp;
	const bool up = wwShadowCascadePreset( cp );
	QStringList pars;
	for ( int b = 0; b < 14; b++ )
		if ( wwShadowPar( 1 << b ) )
			pars << QLatin1StringView( kParNames[b] );
	return QStringLiteral( "shadowset cascade=%1%2 contact=%3 [%4] terrain=%5 [%6] sunpath=%7 [%8] view=%9 red=%10 par=%11 [%12] dist=%13" )
		.arg( s.cascade )
		.arg( up ? QStringLiteral( " (D=%1 split=%2,%3 blend=%4 map=%5 radius=%6 taps=%7 lightback=%8)" ).arg( cp.D ).arg( cp.split0 )
			.arg( cp.split1 ).arg( cp.blend ).arg( cp.map ).arg( double( cp.radius ) ).arg( cp.taps ).arg( cp.lightBack ) : QString() )
		.arg( s.contact ).arg( s.c.last ).arg( s.terrain ).arg( s.t.last ).arg( s.sunPath ).arg( s.sunLast ).arg( s.view )
		.arg( s.reds.isEmpty() ? QStringLiteral( "none" ) : s.reds.join( QChar( '+' ) ) )
		.arg( s.par ).arg( pars.isEmpty() ? QStringLiteral( "none" ) : pars.join( QChar( '+' ) ) ).arg( s.dist );
}
