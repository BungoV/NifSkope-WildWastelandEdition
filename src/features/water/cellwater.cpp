#include "features/water/cellwater.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store

#include "features/exposure/cellhdr.h"
#include "gl/celllights.h"
#include "gl/celllooks.h"	// lane WATERDEPTH1: the Water depth colour row
#include "features/reflections/cellssr.h"
#include "gl/celllooks.h"	// lane WATERSHORE1: the Water soft edge and Shore foam rows
#include "features/water/cellwaterinfo.h"	// lane WATERDATA1: the baked water planes
#include "gl/lookdevstage.h"
#include "features/water/esmwater.h"
#include "features/shadows/sunshadow.h"	// lane WATERCAUSTICS1: the caustics read the sun's cascades when they are built
#include "cellworldanim.h"	// lane FXPARITY2: the world clock
#include "gl/cellunits.h"	// lane WATERREFL1: the noise layers' moment textures
#include "features/clouds/cloudmap.h"	// lane WATERREFL1: the weather's clouds in the reflected sky
#include "features/water/cellocean.h"	// lane WATERLOOK1: the wind's wave spectrum
#include "features/water/cellunderwater.h"	// lane WATERUNDER3: the sun under water
#include "features/water/waterplanefit.h"	// lane WATERUNDER5: the placed-water polygon, mean plane and room test
#include "features/water/endlesssea.h"	// lane FARSEA1: the endless sea sheet
#include "gl/glscene.h"
#include "gl/glshape.h"
#include "model/nifmodel.h"
#include "gl/gltex.h"
#include "gl/renderer.h"
#include "gl/celluniform.h"	// lane CELLUNI3: the blend note
#include "features/overlays/debugview.h"	// lane DEBUGVIEW1: the water draws under a debug view
#include "features/vkframe/vkpresent.h"	// lane VKWATER1: the water on the Vulkan view (row G5)
#include "features/vkframe/vkwater.h"
#include "features/vkframe/vkcell_scene.h"
#include "features/vkframe/vkobjmesh.h"
#include "features/exposure/physunits.h"
#include "ddstxt16.hpp"
#include "features/near/cellbindless.h"	// lane VKWATER3: a pooled shape's range

#include <QFile>
#include <QHash>
#include <QSet>
#include <QSettings>
#include <QTextStream>
#include <QVector>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>
#include <array>

namespace
{

struct WaterBody
{
	WwWaterRecord rec;
	WwWaterMaterial mat;
	QString noise[3];	// as the texture cache takes them: "textures\water\..."
};

struct WaterDoc
{
	QVector<WaterBody> bodies;
	QHash<quint32, int> byForm;
	QHash<int, int> shapeBody;	// written shape's block -> index into bodies
	QSet<int> farMask;		// lane SHORE2: far shore-law water blocks (dry samples discarded)
	QSet<int> endless;		// lane FARSEA1: the endless sea sheet (one block)
	float seaBox[4] = { 0.0f, 0.0f, 0.0f, 0.0f };	// lane FARSEA1: the bake's box, the sea level, the rim, the sea body
	float seaZ = 0.0f, seaReach = 0.0f;
	quint32 seaId = 0;
	// lane WATERUNDER1: the shapes' world surfaces, measured once per change of shapeBody (WATERUNDER5: polygons)
	quint64 gen = 1, planesGen = 0;
	std::vector<WwWaterPoly> planes;
	// lane WATERUNDER5: the last room test (eye, surface, shape count) and its answer
	float roofKey[5] = { 1e30f, 1e30f, 1e30f, 1e30f, 1e30f };
	int roofShapes = -1;
	quint64 roofGen = 0;
	bool roofed = false;
};

struct WaterState
{
	QHash<const void *, WaterDoc> docs;
	QHash<const void *, quint32> defaultForm;	// lane WATERUNDER5: the worldspace's default WATR (its water reads as sea)
	bool pinOff = false;	// off (the Water row, or the pin)
	bool pinned = false;
	int red = 0;		// 1 norefl, 2 nofresnel, 4 nosilt, 8 nospec, 16 noshore, 32 nonormal,
				// 64 nodepthfog, 128 nofar, 256 nossr, 512 fogunits,
				// 1024 hdrraw (linear light written back without the tone map)
	int probe = 0;
	int shoreRed = 0;	// WATERSHORE1: 1 nearest (WW_CELL_WATER_SHORE_RED)
	int wavesRed = 0;	// WATERWAVES1: 1 flat, 2 noshore, 4 alias (WW_CELL_WATER_WAVES_RED)
	bool foamOld = false;	// WATERFOAMDETAIL1: WW_CELL_WATER_FOAM_RED=old, the distance band instead of the wave law
	bool foamDim = false;	// FIX1031B: WW_CELL_WATER_FOAM_RED=dim, full foam only at 0.6 m breakers (the calibration before)
	int foamWind = -1;	// WATERFOAMDETAIL1: WW_CELL_WATER_FOAM_WIND=0..255 pins the weather's wind byte (gates)
	bool edgeOld = false;	// WATERFOAMDETAIL1: WW_CELL_WATER_EDGE_RED=old, the baked band only (no soft contact)
	bool linear = false;	// the last water draw wrote linear light into the HDR frame
	QString dump;
	QSet<QString> missing;	// noise textures that did not bind (the census says so)
	quint64 dumped = 0;
};

WaterState & st()
{
	static WaterState * s = nullptr;
	static quint64 liveGen = 0;
	// lane TESTDRIVER1: a live set of these switches re-reads them (pins and or-ed reds back to their defaults first)
	if ( !s || wwSwitchMovedFor( liveGen, { "WW_CELL_WATER" } ) ) {
		if ( !s )
			s = new WaterState;
		liveGen = wwSwitchGen();
		const QByteArray pin = wwEnv( "WW_CELL_WATER" ).trimmed();
		s->pinned = !pin.isEmpty();
		s->pinOff = s->pinned ? pin == "0" : !QSettings().value( QStringLiteral( "WW/CellWater" ), true ).toBool();
		const QByteArray r = wwEnv( "WW_CELL_WATER_RED" );
		s->red = r == "norefl" ? 1 : r == "nofresnel" ? 2 : r == "nosilt" ? 4 : r == "nospec" ? 8
			: r == "noshore" ? 16 : r == "nonormal" ? 32 : r == "nodepthfog" ? 64 : r == "nofar" ? 128
			: r == "nossr" ? 256 : r == "fogunits" ? 512 : r == "hdrraw" ? 1024 : 0;
		s->probe = wwEnvInt( "WW_CELL_WATER_PROBE" );
		s->shoreRed = wwEnv( "WW_CELL_WATER_SHORE_RED" ).trimmed() == "nearest" ? 1 : 0;
		const QByteArray wr = wwEnv( "WW_CELL_WATER_WAVES_RED" ).trimmed();
		s->wavesRed = wr == "flat" ? 1 : wr == "noshore" ? 2 : wr == "alias" ? 4 : 0;
		s->foamOld = wwEnv( "WW_CELL_WATER_FOAM_RED" ).trimmed() == "old";
		s->foamDim = wwEnv( "WW_CELL_WATER_FOAM_RED" ).trimmed() == "dim";
		const QByteArray fw = wwEnv( "WW_CELL_WATER_FOAM_WIND" ).trimmed();
		s->foamWind = fw.isEmpty() ? -1 : std::clamp( fw.toInt(), 0, 255 );
		s->edgeOld = wwEnv( "WW_CELL_WATER_EDGE_RED" ).trimmed() == "old";
		s->dump = QString::fromLocal8Bit( wwEnv( "WW_CELL_WATER_DUMP" ) );
	}
	return *s;
}

// lane WATERFOAMDETAIL1: the foam's drive, the weather's wind (or the pin) as m/s and the sea swell in m
void foamDrive( const WaterState & s, float & windMs, float & swellM )
{
	float wind[5] = { 0, 0, 0, 0, 0 };
	const bool haveWind = s.foamWind >= 0 || wwLookdevWind( wind );
	const float w01 = s.foamWind >= 0 ? float( s.foamWind ) / 255.0f : float( wind[0] ) / 255.0f;
	windMs = haveWind ? 1.0f + 19.0f * w01 : 5.0f;
	swellM = 0.344f * ( haveWind ? 0.6f + 0.8f * w01 : 1.0f );
}

//! NAM2-4 store "data\Textures\Water\X.dds"; the cache resolves paths under the data folder
QString noisePath( const QString & stored )
{
	QString p = QString( stored ).replace( '/', '\\' );
	if ( p.startsWith( QLatin1String( "data\\" ), Qt::CaseInsensitive ) )
		p = p.mid( 5 );
	return p;
}

void writeDump( const WaterDoc & d, const float sky[3][3], bool skyFromWeather, const float sun[3] )
{
	WaterState & s = st();
	QFile f( s.dump );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Text ) )
		return;
	QTextStream o( &f );
	o << "water bodies=" << d.bodies.size() << " shapes=" << d.shapeBody.size() << " red=" << s.red
	  << " probe=" << s.probe << "\n";
	o << "sky " << ( skyFromWeather ? "weather" : "reflection" );
	for ( int r = 0; r < 3; r++ )
		for ( int c = 0; c < 3; c++ )
			o << " " << QString::number( double( sky[r][c] ), 'g', 9 );
	o << "\nsun";
	for ( int c = 0; c < 3; c++ )
		o << " " << QString::number( double( sun[c] ), 'g', 9 );
	o << "\n";
	for ( const WaterBody & b : d.bodies )
		o << wwWaterDescribe( b.rec ) << "\n";
	for ( auto it = d.shapeBody.constBegin(); it != d.shapeBody.constEnd(); ++it )
		o << "shape " << it.key() << " body " << it.value() << " form "
		  << QString::number( d.bodies[it.value()].rec.form, 16 ) << "\n";
}

/* lane WATERREFL1: a noise layer's slope second moments for LEAN mapping (Olano and Baker 2010): (t.x^2, t.y^2) of
 * the decoded slope t = 2 texel - 1 at level 0, mipmapped, so the shader gets back the variance its filter averaged
 * away. Built once per renderer and texture (rebuilt if the cache hands the path another texture), bound on unit */
void bindWaterMoment( NifSkopeOpenGLContext::GLFunctions * fn, const void * renderer, const QString & path, GLuint src,
	int unit, float aniso )
{
	struct Moment { GLuint src = 0, tex = 0; };
	static QHash<QPair<const void *, QString>, Moment> cache;
	Moment & m = cache[qMakePair( renderer, path )];
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	if ( !m.tex || m.src != src ) {
		GLint w = 0, h = 0, pack = 0;
		std::vector<float> px;
		if ( src ) {
			fn->glBindTexture( GL_TEXTURE_2D, src );
			fn->glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w );
			fn->glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h );
		}
		if ( w > 0 && h > 0 && w <= 4096 && h <= 4096 ) {
			px.resize( size_t( w ) * size_t( h ) * 4 );
			fn->glGetIntegerv( GL_PIXEL_PACK_BUFFER_BINDING, &pack );
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
			fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
			fn->glGetTexImage( GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, px.data() );
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, GLuint( pack ) );
		} else {
			w = h = 1;
			px.assign( 4, 0.5f );	// a flat layer: no variance
		}
		std::vector<float> mo( size_t( w ) * size_t( h ) * 2 );
		for ( size_t i = 0; i < mo.size() / 2; i++ ) {
			const float tx = px[i * 4] * 2.0f - 1.0f, ty = px[i * 4 + 1] * 2.0f - 1.0f;
			mo[i * 2] = tx * tx;
			mo[i * 2 + 1] = ty * ty;
		}
		if ( !m.tex )
			fn->glGenTextures( 1, &m.tex );
		m.src = src;
		fn->glBindTexture( GL_TEXTURE_2D, m.tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RG32F, w, h, 0, GL_RG, GL_FLOAT, mo.data() );
		fn->glGenerateMipmap( GL_TEXTURE_2D );
		std::fprintf( stderr, "water moments: %s %dx%d\n", qPrintable( path ), int( w ), int( h ) );
	}
	fn->glBindTexture( GL_TEXTURE_2D, m.tex );
	// sampled as the layer is (lane WATER2's sampler), so the moment's footprint is the normal's
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
	fn->glTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, aniso );
}

} // namespace

void wwCellWaterBegin( const void * nif )
{
	st().docs.remove( nif );
}

void wwCellWaterShape( const void * nif, int block, const WwWaterRecord & rec, bool farMask )
{
	WaterDoc & d = st().docs[nif];
	auto it = d.byForm.constFind( rec.form );
	int i;
	if ( it == d.byForm.constEnd() ) {
		WaterBody b;
		b.rec = rec;
		b.mat = wwWaterMaterial( rec );
		for ( int k = 0; k < 3; k++ )
			b.noise[k] = noisePath( rec.noise[k] );
		i = d.bodies.size();
		d.bodies.append( b );
		d.byForm.insert( rec.form, i );
	} else {
		i = it.value();
	}
	d.shapeBody.insert( block, i );
	if ( farMask )
		d.farMask.insert( block );
	else
		d.farMask.remove( block );
	d.gen++;
}

void wwCellWaterForget( const void * nif, int block )
{
	auto d = st().docs.find( nif );
	if ( d != st().docs.end() ) {
		d->shapeBody.remove( block );
		d->farMask.remove( block );
		d->endless.remove( block );
		d->gen++;
	}
}

void wwCellWaterRemap( const void * nif, const WwBlockMap & m )
{
	auto d = st().docs.find( nif );
	if ( d != st().docs.end() ) {
		wwRemapKeys( d->shapeBody, m );
		wwRemapKeys( d->farMask, m );
		wwRemapKeys( d->endless, m );
		d->gen++;
	}
}

void wwCellWaterEndless( const void * nif, int block, const float box[4], float seaZ, float reach, quint32 seaId )
{
	WaterDoc & d = st().docs[nif];
	d.endless = { block };
	std::copy( box, box + 4, d.seaBox );
	d.seaZ = seaZ;
	d.seaReach = reach;
	d.seaId = seaId;
	d.gen++;
}

int wwCellWaterEndlessBlock( const void * nif, float box[4], float & seaZ, float & reach, quint32 & seaId )
{
	const WaterState & s = st();
	const auto it = s.docs.constFind( nif );
	if ( it == s.docs.constEnd() || it->endless.isEmpty() || !it->shapeBody.contains( *it->endless.constBegin() ) )
		return -1;
	std::copy( it->seaBox, it->seaBox + 4, box );
	seaZ = it->seaZ;
	reach = it->seaReach;
	seaId = it->seaId;
	return *it->endless.constBegin();
}

bool wwCellWaterOn()
{
	return !st().pinOff;
}

void wwCellWaterSetOn( bool on )
{
	WaterState & s = st();
	if ( s.pinned )
		return;
	s.pinOff = !on;
	QSettings().setValue( QStringLiteral( "WW/CellWater" ), on );
}

bool wwCellWaterWanted( Scene * scene, int block )
{
	const WaterState & s = st();
	// DEBUGVIEW1: a debug view is a probe pass, but its water views need the water drawn
	if ( s.pinOff || !scene || scene->selecting || !wwCellLightsWanted( scene ) || ( wwCellProbePass( scene ) && wwDebugViewId() == 0 ) )
		return false;
	const auto it = s.docs.constFind( scene->nifModel );
	return it != s.docs.constEnd() && it->shapeBody.contains( block );
}

namespace {
std::atomic<bool> wwFarWaterHeldFlag { false };	// lane FARWATER1: a sheet waited for the lookup this frame
}

bool wwCellWaterHeld( Scene * scene, int block )
{
	if ( !scene )
		return false;
	const WaterState & s = st();
	const auto it = s.docs.constFind( scene->nifModel );
	if ( it == s.docs.constEnd() )
		return false;
	if ( it->endless.contains( block ) )
		return !wwEndlessSeaOn();	// lane FARSEA1: the Endless sea row off (or its red) skips the sheet, no repaint
	if ( !it->farMask.contains( block ) )
		return false;
	WW_SWITCH_STATIC( QByteArray, red, wwEnv( "WW_CELL_FARWATER_RED" ).trimmed() );
	if ( red == "nomask" || red == "early" || !wwCellWaterInfoBuilding( scene->nifModel ) )
		return false;
	wwFarWaterHeldFlag.store( true, std::memory_order_relaxed );
	return true;
}

bool wwCellWaterWantsRepaint()
{
	return wwFarWaterHeldFlag.exchange( false, std::memory_order_relaxed );
}

bool wwCellWaterSsrWanted( Scene * scene )
{
	const WaterState & s = st();
	if ( s.pinOff || !scene || scene->selecting || !wwCellLightsWanted( scene ) || wwCellProbePass( scene ) )
		return false;
	const auto it = s.docs.constFind( scene->nifModel );
	if ( it == s.docs.constEnd() || it->shapeBody.isEmpty() )
		return false;
	for ( const WaterBody & b : it->bodies )
		if ( b.rec.ssr )
			return true;
	// lane WATERREFL1: every body reflects the scene (lakes' WATR flag is 0); FIX1101A: so does the water SSR part
	return wwLookOn( WwLook::WaterRefl ) || wwCellSsrWaterAll();
}

bool wwCellWaterIsShape( const void * nif, int block )
{
	const WaterState & s = st();
	const auto it = s.docs.constFind( nif );
	return it != s.docs.constEnd() && it->shapeBody.contains( block );
}

bool wwCellWaterHasShapes( const void * nif )
{
	const WaterState & s = st();
	const auto it = s.docs.constFind( nif );
	return it != s.docs.constEnd() && !it->shapeBody.isEmpty();
}

void wwCellWaterDrive( float & windMs, float & swellM )
{
	foamDrive( st(), windMs, swellM );
}

void wwCellWaterSurfConsts( float surfK[4], float shoreK2[4], float shoreK3[4] )
{
	float windMs = 0.0f, swellM = 0.0f;
	foamDrive( st(), windMs, swellM );
	const float k[4] = { 8.0f, 0.78f, 7.0f, 0.9f };
	/* lane FIX1031B: full foam from 0.3 m breakers (was 0.6 m): a 0.29 m sea at 5 m/s covered 1 % of its surf zone
	 * (tests/features/water/waterlook2/foam_gate.py), where every breaking crest of a surf zone is white water (REASONED: the share of
	 * breaking waves there runs 0.1-0.5, Battjes and Janssen 1978). Red WW_CELL_WATER_FOAM_RED=dim */
	const float k2[4] = { windMs, swellM, 40.0f, st().foamDim ? 0.6f : 0.3f };
	const float k3[4] = { 0.25f, 0.78f, 0.35f, 0.05f };
	for ( int i = 0; i < 4; i++ ) {
		surfK[i] = k[i];
		shoreK2[i] = k2[i];
		shoreK3[i] = k3[i];
	}
}

namespace {
// DEBUGVIEW1 item 5: the water draws of one frame per tier (0 near, 1 far map, 2 endless sea) and the widest far fade
struct WaterTierTally {
	int n[3] = { 0, 0, 0 };
	float fade[3] = { 0.0f, 0.0f, 0.0f };
	int ssr[3] = { 0, 0, 0 };	// FARWATER1: the draws with the march's reflections bound
	int air[3] = { 0, 0, 0 };	// FARWATER1 round 2: the draws' waterAir (the last one per tier)
	float handover = 0.0f;	// FARWATER1 late item 2: the map water's hand-over band at the box rim
};
WaterTierTally g_waterTierNow;
QString g_waterTierSaid;
}

void wwCellWaterTierFrame()
{
	const WaterTierTally t = g_waterTierNow;
	g_waterTierNow = WaterTierTally();
	if ( t.n[0] + t.n[1] + t.n[2] == 0 && g_waterTierSaid.isEmpty() )
		return;
	const auto reflSrc = []( const WaterTierTally & a, int k ) {
		return a.n[k] == 0 ? QStringLiteral( "none" ) : a.ssr[k] == a.n[k] ? QStringLiteral( "march + sky + clouds" )
			: a.ssr[k] == 0 ? QStringLiteral( "sky + clouds" ) : QStringLiteral( "march on %1 of %2 + sky + clouds" ).arg( a.ssr[k] ).arg( a.n[k] );
	};
	WW_SWITCH_STATIC( QByteArray, rr, wwEnv( "WW_CELL_WATER_REFL_RED" ).trimmed() );
	const bool nearLaw = wwCellWaterLookOn() && ( wwLookOn( WwLook::WaterRefl ) || wwLookOn( WwLook::WaterClear ) )
		&& rr != "farcolour";
	const QString line = QStringLiteral( "water tiers: near %1 draws, far map %2, endless sea %3 (far water draws %4); "
		"far fade 8192 -> %5 / %6 / %7 u from the eye per tier (the WATR's own distance, eye-relative: the band moves "
		"with the camera); far colour: %8; program %9; reflection per tier: near %10, far map %11, endless sea %12; "
		"grazing sky (R.z < 0.08, flat water past 12.5 x the eye's height): %13; air per tier: near %14, far map %15, endless "
		"sea %16; seam: %17" )
		.arg( t.n[0] ).arg( t.n[1] ).arg( t.n[2] ).arg( t.n[1] + t.n[2] )
		.arg( double( t.fade[0] ), 0, 'f', 0 ).arg( double( t.fade[1] ), 0, 'f', 0 ).arg( double( t.fade[2] ), 0, 'f', 0 )
		.arg( nearLaw ? QStringLiteral( "the near law to the horizon (one shading for every tier)" )
			: QStringLiteral( "the game's far swap past the fade (red farcolour or the looks off)" ) )
		.arg( QLatin1StringView( wwCellWaterProgram() ) )
		.arg( reflSrc( t, 0 ) ).arg( reflSrc( t, 1 ) ).arg( reflSrc( t, 2 ) )
		.arg( rr == "grazing" ? QStringLiteral( "the clear WTHR gradient, the clouds faded out (red WW_CELL_WATER_REFL_RED=grazing)" )
			: QStringLiteral( "the WTHR horizon row under the clouds' mean cover, the deck the drawn sky shows (FARWATER1)" ) );
	const auto airSrc = []( const WaterTierTally & a, int k ) {
		return a.n[k] == 0 ? QStringLiteral( "none" ) : a.air[k] == 3 ? QStringLiteral( "its point in the flat air frame (+ g^2 / 2R), no column clamp" )
			: a.air[k] == 1 ? QStringLiteral( "no column clamp" ) : QStringLiteral( "clamped to the column (RED WW_ENDLESS_SEA_RED=air)" );
	};
	const QString line2 = line.arg( airSrc( t, 0 ) ).arg( airSrc( t, 1 ) ).arg( airSrc( t, 2 ) )
		.arg( t.handover > 0.0f ? QStringLiteral( "the map water leaves the outer %1 u of the box rim to the endless sheet under it "
			"(a per-pixel cut, no mesh edge; red WW_ENDLESS_SEA_RED=edge)" ).arg( double( t.handover ), 0, 'f', 0 )
			: QStringLiteral( "the map water draws to its mesh edge (RED edge, or no endless sea)" ) );
	if ( line2 == g_waterTierSaid )
		return;
	g_waterTierSaid = line2;
	std::fprintf( stderr, "%s\n", qPrintable( line2 ) );
}

bool wwFogLeakShaderDefine();	// src/features/air/cellvolair.cpp: WW_CELL_FOGLEAK in the cell programs

/* lane VKWATER3: the shape's draw armed by the route below, taken (or dropped) by wwCellWaterVkDraw at its draw */
struct VkWaterArm
{
	NifSkopeOpenGLContext::GLFunctions * fn = nullptr;
	GLuint prog = 0;
	unsigned int color = 0;
	int variant = 0;	// WwVkPresent::WaterVariant (item 4: fo4_waterlook / d / m / p / dp)
	unsigned int depth = 0;	// lane VKWATER4: the water ray pass (color its target): its depth twin and size; 0 the tone frame
	int w = 0, h = 0;
};
static VkWaterArm g_vkWaterArm;
static char g_vkWaterKeys[128];	// the twins' keys (key + slot index)

/* lane VKWATER1 (row G5): the water on the Vulkan view (WW_VKVIEW=1; red WW_VKVIEW_WATER_RED=1). A census of the program GL
 * draws with (a new program, or every 5 s), its verdict against the present device, the `vk water:` line.
 * lane VKWATER3: a clear verdict on a program with twins (WwVkPresent::waterVariantOf: fo4_waterlook / d / m / p / dp;
 * VKWATER4 fo4_water) and
 * their defines into the shared tone frame arms the shape's draw for the present device; anything else stays on GL with
 * its reason. */
static void wwCellWaterVkRoute( NifSkopeOpenGLContext::GLFunctions * fn, NifSkopeOpenGLContext::Program * program )
{
	g_vkWaterArm = VkWaterArm();
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_WATER_RED" ) ) {
		WwVkPresent::waterSay( false, "red WW_VKVIEW_WATER_RED=1 or the view not on Vulkan" );
		return;
	}
	const GLuint prog = program->id;
	static GLuint censusProg = 0;
	static auto censusAt = std::chrono::steady_clock::now();
	static std::string verdict, unslotted;
	const int variant = WwVkPresent::waterVariantOf( program->name );
	const auto now = std::chrono::steady_clock::now();
	if ( prog != censusProg || std::chrono::duration<double>( now - censusAt ).count() >= 5.0 ) {
		WwVkPresent::WaterCensus c;
		WwVkPresent::waterCensusOf( fn, prog, c );
		WwVkPresent::WaterCaps caps = WwVkPresent::waterCaps();
		caps.shadedDraw = WwVkPresent::waterDrawRefusal().empty();	// lane VKWATER3: wired (wwCellWaterVkDraw)
		verdict = WwVkPresent::waterVerdict( c, caps );
		// lane VKWATER4: an input the twin never declares (an all-on RT GI / ReSTIR build) keeps the water on GL, named
		unslotted = variant >= 0 ? WwVkPresent::waterUnslotted( variant, c ) : std::string();
		WwVkPresent::waterCensusTook( std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - now ).count() );
		censusProg = prog;
		censusAt = now;
	}
	const char * no = nullptr;
	unsigned int color = 0, rayDepth = 0;
	int rayW = 0, rayH = 0;
	// lane VKWATER4: one red per twin (=1: that twin stays on GL), read every draw
	static const char * const kTwinRed[WwVkPresent::kWaterVariants] = { "WW_VKVIEW_WATER_LOOK_RED", "WW_VKVIEW_WATER_D_RED",
		"WW_VKVIEW_WATER_M_RED", "WW_VKVIEW_WATER_P_RED", "WW_VKVIEW_WATER_DP_RED", "WW_VKVIEW_WATER_OFF_RED" };
	static const char * const kTwinRedWhy[WwVkPresent::kWaterVariants] = { "red WW_VKVIEW_WATER_LOOK_RED=1 (fo4_waterlook on GL)",
		"red WW_VKVIEW_WATER_D_RED=1 (fo4_waterlookd on GL)", "red WW_VKVIEW_WATER_M_RED=1 (fo4_waterlookm on GL)",
		"red WW_VKVIEW_WATER_P_RED=1 (fo4_waterlookp on GL)", "red WW_VKVIEW_WATER_DP_RED=1 (fo4_waterlookdp on GL)",
		"red WW_VKVIEW_WATER_OFF_RED=1 (fo4_water, the water look off, on GL)" };
	if ( variant >= 0 && variant < WwVkPresent::kWaterVariants && wwEnvInt( kTwinRed[variant] ) == 1 )
		no = kTwinRedWhy[variant];
	else if ( !verdict.empty() )
		no = verdict.c_str();
	else if ( variant < 0 )
		no = "this water program has no Vulkan twin (fo4_water, fo4_waterlook / d / m / p / dp only)";
	else if ( !unslotted.empty() )
		no = unslotted.c_str();
	else if ( !wwFogLeakShaderDefine() )
		no = "WW_CELL_FOGLEAK=0: GL's program is not the Vulkan twin";
	else if ( !program->wwShadowFrame && WwVkPresent::waterPsReads( variant, "wwShadowFrame" ) )
		no = "WW_FRAME_UBO off: GL's program is not the Vulkan twin";
	else {
		GLint drawFb = 0;
		fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &drawFb );
		color = wwCellHdrVkToneColor( GLuint( drawFb ) );
		// lane VKWATER4: else the water ray pass's shared target (red WW_VKVIEW_WATER_RAY_RED=1 keeps it on GL)
		if ( !color && wwCellSsrWaterRayPass( nullptr ) && variant != WwVkPresent::kWaterLookM )
			no = "the water ray pass draws fo4_waterlookm alone on Vulkan (this twin there: WW_CELL_SSR_WATER_RED=1 or a probe)";
		else if ( !color && wwCellSsrWaterRayPass( nullptr ) )
			no = wwCellSsrVkRayTarget( GLuint( drawFb ), color, rayDepth, rayW, rayH );
		else if ( !color )
			no = "the draw target is neither the shared tone frame nor the water ray pass's target";
	}
	if ( no )
		WwVkPresent::waterOnGl( no, variant );
	else
		g_vkWaterArm = VkWaterArm { fn, prog, color, variant, rayDepth, rayW, rayH };
	WwVkPresent::waterSay( true, nullptr );
}

bool wwCellWaterVkDraw( int indexCount )
{
	if ( WwVkPresent::viewIsNative() )
		return false;
	const VkWaterArm a = g_vkWaterArm;
	g_vkWaterArm = VkWaterArm();
	if ( !a.fn || !a.prog )
		return false;
	GLint cur = 0;
	a.fn->glGetIntegerv( GL_CURRENT_PROGRAM, &cur );
	if ( GLuint( cur ) != a.prog ) {
		WwVkPresent::waterOnGl( "another program at the shape's draw", a.variant );
		return false;
	}
	static WwVkPresent::WaterRun r;
	r = WwVkPresent::WaterRun();
	r.variant = a.variant;	// before waterStateOf: its tables
	WwVkPresent::waterStateOf( a.fn, a.prog, r );
	if ( a.depth ) {	// lane VKWATER4: the water ray pass
		r.w = a.w;
		r.h = a.h;
		r.rayDepth = a.depth;
	} else {
		wwCellHdrFrameSize( r.w, r.h );
	}
	r.color = a.color;
	r.count = indexCount;
	r.idxOff = WwBl::geo.on ? (long long) WwBl::geo.idxOff : 0;	// a pooled shape: its arena range
	r.baseVertex = WwBl::geo.on ? WwBl::geo.baseVertex : 0;
	r.key = reinterpret_cast<std::uintptr_t>( g_vkWaterKeys );
	std::string why;
	if ( !WwVkPresent::waterRun( r, why ) ) {
		WwVkPresent::waterOnGl( why.c_str(), a.variant );
		return false;
	}
	return true;
}

bool wwCellWaterUniforms( Scene * scene, int block, int unit )
{
	if ( WwVkPresent::viewIsNative() )
		return false;
	WaterState & s = st();
	if ( !scene || !scene->renderer )
		return false;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || prog->uniLocation( "waterMat" ) < 0 )
		return false;
	const auto dit = s.docs.constFind( scene->nifModel );
	if ( dit == s.docs.constEnd() )
		return false;
	const auto sit = dit->shapeBody.constFind( block );
	if ( sit == dit->shapeBody.constEnd() )
		return false;
	const WaterBody & b = dit->bodies[sit.value()];
	auto fn = r->fn;
	{	// DEBUGVIEW1 item 5: this draw's tier for the "water tiers:" line
		const int tier = dit->endless.contains( block ) ? 2 : dit->farMask.contains( block ) ? 1 : 0;
		g_waterTierNow.n[tier]++;
		g_waterTierNow.fade[tier] = std::max( g_waterTierNow.fade[tier], b.mat.params1[0] );
	}

	// the record's constant block, in the order the game's shader reads it (src/features/water/esmwater.h)
	const float * rows[13] = { b.mat.shallow, b.mat.deep, b.mat.reflection, b.mat.underwater, b.mat.lightSilt,
		b.mat.darkSilt, b.mat.varAmounts, b.mat.params1, b.mat.params2, b.mat.params3, b.mat.params4,
		b.mat.amplitude, b.mat.uvScale };
	FloatVector4 m[13];
	for ( int k = 0; k < 13; k++ )
		m[k] = FloatVector4( rows[k][0], rows[k][1], rows[k][2], rows[k][3] );
	prog->uni4fv( "waterMat", m, 13 );

	// the water's sky: the weather's horizon, lower and upper rows at the hour the dome uses (linear)
	float sky[3][3];
	const bool fromWeather = wwLookdevWaterSky( sky[0], sky[1], sky[2] );
	if ( !fromWeather )
		for ( int k = 0; k < 3; k++ )
			for ( int c = 0; c < 3; c++ )
				sky[k][c] = b.mat.reflection[c];
	FloatVector4 sk[3];
	for ( int k = 0; k < 3; k++ )
		sk[k] = FloatVector4( sky[k][0], sky[k][1], sky[k][2], 0.0f );
	prog->uni4fv( "waterSky", sk, 3 );
	// Wave 241: Sharp depth-tested waterline (bit 16 disables soft shore-edge alpha fade)
	prog->uni1i( "waterRed", s.red | 16 );
	prog->uni1i( "waterProbe", s.probe );
	{	// lane WATERDEPTH1: its red and (WATERCOMBINE1) its row (only fo4_waterlook reads them)
		WW_SWITCH_STATIC( QByteArray, dr, wwEnv( "WW_CELL_WATER_DEPTH_RED" ).trimmed() );
		prog->uni1i( "waterDepthRed", dr == "flat" ? 1 : dr == "noabsorb" ? 2 : dr == "nearest" ? 3 : 0 );
		prog->uni1b( "waterDepthOn", wwLookOn( WwLook::WaterDepth ) );
	}
	if ( prog->uniLocation( "waterClearOn" ) >= 0 ) {	// lane WATERLOOK1 step 8: the Water clear colour row
		prog->uni1b( "waterClearOn", wwLookOn( WwLook::WaterClear ) );
		WW_SWITCH_STATIC( QByteArray, cl, wwEnv( "WW_CELL_WATER_CLEAR_RED" ).trimmed() );
		// lane FIX1031B: old = WATERCOLOR1's clear-ocean law, its hard bed switch and no Fresnel coupling (before Boston)
		prog->uni1i( "waterClearRed", cl == "noscatter" ? 1 : cl == "nodown" ? 2 : cl == "fast" ? 3 : cl == "old" ? 4
			: cl == "secchi" ? 5 : cl == "bake" ? 6 : 0 );	// FIX1031B LATE ITEMs 9-10: secchi = the overhaul's first k (sea 2.5 m, river 1.2 m); FIX1101A LATE ITEM 7: bake = the bed weight before the per-pixel near bed
	}
	if ( prog->uniLocation( "waterSkyVisOn" ) >= 0 ) {	// lane WATERLOOK1 step 10: the Water sky visibility row
		prog->uni1b( "waterSkyVisOn", wwLookOn( WwLook::WaterSkyVis ) );
		WW_SWITCH_STATIC( QByteArray, sv, wwEnv( "WW_CELL_WATER_SKYVIS_RED" ).trimmed() );
		prog->uni1i( "waterSkyVisRed", sv == "one" ? 1 : sv == "nosun" ? 2 : 0 );
	}
	if ( prog->uniLocation( "waterSurfOn" ) >= 0 ) {	// lane WATERLOOK1 step 11: the Surf row
		/* an 8 s swell (the period of a coastal swell; WATERFOAMDETAIL1 gives the height), breaker index 0.78 (McCowan
		 * 1894), 7 waves a group, the foam 0.9 opaque */
		prog->uni1b( "waterSurfOn", wwLookOn( WwLook::WaterSurf ) );
		WW_SWITCH_STATIC( QByteArray, sr, wwEnv( "WW_CELL_WATER_SURF_RED" ).trimmed() );
		prog->uni1i( "waterSurfRed", ( sr.contains( "noshoal" ) ? 1 : 0 ) | ( sr.contains( "nobreak" ) ? 2 : 0 )
			| ( sr.contains( "regular" ) ? 4 : 0 ) | ( sr.contains( "alias" ) ? 8 : 0 ) );
		float sk[4], k2[4], k3[4];
		wwCellWaterSurfConsts( sk, k2, k3 );	// step 14: shared with the land's Wave run-up row
		prog->uni4f( "waterSurfK", FloatVector4( sk[0], sk[1], sk[2], sk[3] ) );
	}
	if ( prog->uniLocation( "waterContactOn" ) >= 0 ) {	// lane WATERLOOK1 step 12: the Contact foam row
		/* the foam band 4 Hs wide (e-fold), each strike's foam lives 2 wave periods, the wind sea's period from its
		 * height at a steepness Hs / L of 0.04 (a developing sea), the foam 0.9 opaque */
		prog->uni1b( "waterContactOn", wwLookOn( WwLook::WaterContact ) );
		WW_SWITCH_STATIC( QByteArray, cr, wwEnv( "WW_CELL_WATER_CONTACT_RED" ).trimmed() );
		prog->uni1i( "waterContactRed", ( cr.contains( "nodepth" ) ? 1 : 0 ) | ( cr.contains( "flat" ) ? 2 : 0 )
			| ( cr.contains( "still" ) ? 4 : 0 ) | ( cr.contains( "noshorecut" ) ? 8 : 0 )
			| ( cr.contains( "noflow" ) ? 16 : 0 ) );	// FIX1031B LATE ITEM 8: noflow = no current-made foam
		prog->uni4f( "waterContactK", FloatVector4( 4.0f, 2.0f, 0.04f, 0.9f ) );
	}
	if ( prog->uniLocation( "waterRiverFoamOn" ) >= 0 ) {	// lane WATERLOOK1 step 15: the River foam row
		/* foam lives 120 s, covers 12% where the source is full, half of that at 0.4 u/s (the bake's median river);
		 * streaks 24 u wide and 8 times as long, edges 0.3 sd soft, the gathering capped at C T 0.8; 0.85 opaque */
		prog->uni1b( "waterRiverFoamOn", wwLookOn( WwLook::WaterRiverFoam ) );
		WW_SWITCH_STATIC( QByteArray, rr, wwEnv( "WW_CELL_WATER_RIVERFOAM_RED" ).trimmed() );
		prog->uni1i( "waterRiverFoamRed", ( rr.contains( "nodiv" ) ? 1 : 0 ) | ( rr.contains( "still" ) ? 2 : 0 )
			| ( rr.contains( "iso" ) ? 4 : 0 ) | ( rr.contains( "alias" ) ? 8 : 0 ) | ( rr.contains( "raw" ) ? 16 : 0 )
			| ( rr.contains( "paint" ) ? 32 : 0 ) );	// FIX1101A P0: paint = solid streaks, foam on the dry bank (before the lace + wet cut)
		/* FIX1031B LATE ITEM 8: the flow is m/s (carried at v / 0.0142875 u/s), so the foam lives 8 s (about one streak
		 * length at the river's speed); red raw = the old raw-flow reading with its 120 s life */
		prog->uni4f( "waterRiverFoamK", FloatVector4( rr.contains( "raw" ) ? 120.0f : 8.0f, 0.12f, 0.4f, 0.85f ) );
		prog->uni4f( "waterRiverFoamK2", FloatVector4( 24.0f, 8.0f, 0.3f, 0.8f ) );
	}
	if ( prog->uniLocation( "waterUnderOn" ) >= 0 ) {	// lane WATERLOOK1 step 16: the Underwater light row (Snell's window)
		prog->uni1b( "waterUnderOn", wwLookOn( WwLook::WaterUnderLight ) );
		WW_SWITCH_STATIC( QByteArray, ur, wwEnv( "WW_CELL_WATER_UNDERLIGHT_RED" ).trimmed() );
		prog->uni1i( "waterUnderRed", ( ur.contains( "nosnell" ) ? 1 : 0 ) | ( ur.contains( "oldsun" ) ? 2 : 0 ) );
		float to[3], col[3];	// lane WATERUNDER3: the underwater pass's sun, one source (cellunderwater.h)
		wwCellUnderwaterSun( scene, to, col );
		prog->uni3f( "waterUnderSun", col[0], col[1], col[2] );
		prog->uni3f( "waterUnderSunTo", to[0], to[1], to[2] );
	}
	if ( prog->uniLocation( "waterCauTime" ) >= 0 ) {	// lane WATERCAUSTICS1: fo4_waterlook only
		prog->uni1b( "waterCauOn", wwLookOn( WwLook::WaterCaustics ) );	// lane WATERCOMBINE1: its own row
		WW_SWITCH_STATIC( QByteArray, cr, wwEnv( "WW_CELL_WATER_CAUSTICS_RED" ).trimmed() );
		prog->uni1i( "waterCauRed", cr == "nofade" ? 1 : cr == "noshadow" ? 2 : cr == "still" ? 3 : cr == "flat" ? 4
			: cr == "lattice" ? 5 : 0 );	// lane CAUSTICPATTERN1: lattice = WATERCAUSTICS1's four-sine law
		// the water's own clock (its noise scroll's): pinned by WW_CELL_WORLDANIM_TIME, 0 with World animation off;
		// wrapped in double at the shader's 64 s loop (kWwCauLoop) so a long session keeps a float-exact phase
		prog->uni1f( "waterCauTime", wwCellWorldAnimOn() ? float( std::fmod( wwCellWorldSeconds(), 64.0 ) ) : 0.0f );
		prog->uni1b( "waterCauShadow", wwSunShadowWanted( scene ) );
	}
	// the normals' scroll: lane FXPARITY2, wind direction x speed x the world clock (INFERRED); off: time 0 as before
	if ( wwCellWorldAnimOn() ) {
		float s0[4], s1[4];
		wwWaterScroll( b.rec, wwCellWorldSeconds(), s0, s1 );
		prog->uni4f( "waterScroll0", FloatVector4( s0[0], s0[1], s0[2], s0[3] ) );
		prog->uni4f( "waterScroll1", FloatVector4( s1[0], s1[1], s1[2], s1[3] ) );
	} else {
		prog->uni4f( "waterScroll0", FloatVector4( 0.0f ) );
		prog->uni4f( "waterScroll1", FloatVector4( 0.0f ) );
	}

	static const char * const noiseUni[3] = { "waterNoise0", "waterNoise1", "waterNoise2" };
	GLint noiseTex[3] = { 0, 0, 0 };	// lane WATERREFL1: the layers as bound, for their moments
	float noiseAniso = 1.0f;
	for ( int k = 0; k < 3; k++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
		if ( b.noise[k].isEmpty() || !scene->textures->bind( QStringView( b.noise[k] ), scene->nifModel ) ) {
			if ( !b.noise[k].isEmpty() )
				s.missing.insert( b.noise[k] );
			scene->textures->bind( QStringView( u"#FF8080FF" ), scene->nifModel );	// a flat normal
		}
		/* the game samples noise slots 4..6 wrapped, anisotropic at 16x; the cache's default would average distant
		 * ripples flat and kill far glints */
		static GLfloat maxAniso = -1.0f;
		if ( maxAniso < 0.0f ) {
			maxAniso = 1.0f;
			glGetFloatv( GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso );
		}
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
		glTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, ( s.red & 128 ) ? 1.0f : std::min( 16.0f, maxAniso ) );
		noiseAniso = ( s.red & 128 ) ? 1.0f : std::min( 16.0f, maxAniso );
		// lane CELLUNI3: the cache's own bind names it (a first load binds elsewhere: asked)
		if ( scene->textures->wwBound && !wwCellUniRed() )
			noiseTex[k] = GLint( scene->textures->wwBound );
		else
			glGetIntegerv( GL_TEXTURE_BINDING_2D, &noiseTex[k] );
		prog->uni1i_l( prog->uniLocation( noiseUni[k] ), unit++ );
	}
	// the scene behind the water (the second pass's copy) and the opaque frame's depth; in the reflections' scene
	// passes no copy: the ray pass reads the obscurance pass's linear depth instead
	unsigned int gbuf = 0;
	const bool rayPass = wwCellSsrWaterRayPass( &gbuf );
	const bool inSsr = wwCellSsrInPass();
	const bool haveScene = !inSsr && scene->grabRefractionSource();
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D, haveScene ? scene->refractionTexId : 0 );
	prog->uni1i_l( prog->uniLocation( "waterScene" ), unit++ );
	const bool haveDepth = !inSsr && scene->grabEffectDepth();
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D, rayPass ? gbuf : haveDepth ? scene->fxDepthTexId : 0 );
	prog->uni1i_l( prog->uniLocation( "waterDepth" ), unit++ );
	prog->uni1b( "waterHaveDepth", haveDepth );
	prog->uni1i( "waterSslr", rayPass ? 1 : 0 );
	/* in the linear frame (cellhdr.h) the water writes linear light and is tone-mapped once with the cell programs;
	 * its probes and its reflection-ray pass write raw data */
	s.linear = wwCellHdrActive() && s.probe == 0 && !rayPass && !( s.red & 1024 );
	// this frame's reflections (the game reads them only when its WATR's SSR flag is set)
	unsigned int ssrRaw = 0, ssrFin = 0;
	const bool ssrOn = !inSsr && ( b.rec.ssr || wwLookOn( WwLook::WaterRefl ) || wwCellSsrWaterAll() ) && wwCellSsrWaterTextures( scene, ssrRaw, ssrFin );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D, ssrOn ? ssrRaw : 0 );
	prog->uni1i_l( prog->uniLocation( "waterSsrRaw" ), unit++ );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D, ssrOn ? ssrFin : 0 );
	prog->uni1i_l( prog->uniLocation( "waterSsrFin" ), unit++ );
	prog->uni1b( "waterSsrOn", ssrOn );
	if ( ssrOn )	// FARWATER1: the "water tiers:" line's reflection source per tier
		g_waterTierNow.ssr[dit->endless.contains( block ) ? 2 : dit->farMask.contains( block ) ? 1 : 0]++;
	unit += wwCellWaterInfoUniforms( scene, unit );	// lane WATERDATA1: units 7..9 when the program reads them (WATERFLOWBAKE1's flow: cell units 66/67)
	{	// lane SHORE2: per draw; the red keeps SHORE1's quads whole
		WW_SWITCH_STATIC( bool, maskRed, wwSwitchEcho( "far water dry mask red", wwEnv( "WW_CELL_FARWATER_RED" ).trimmed() == "nomask" ) );
		prog->uni1b( "waterFarMask", dit->farMask.contains( block ) && !maskRed );
	}
	if ( prog->uniLocation( "waterSeam" ) >= 0 ) {	// lane FARSEA1: the endless sea and its seam (water_info.glsl)
		const bool seaOn = !dit->endless.isEmpty() && wwEndlessSeaOn();
		// FARWATER1 late item 2: on the map water w = the hand-over band (fo4_water.frag), inside the sheet's overlap
		const float handover = seaOn && !dit->endless.contains( block ) ? std::min( wwEndlessSeaHandover(), 0.5f * wwEndlessSeaOverlap() ) : 0.0f;
		if ( handover > 0.0f )
			g_waterTierNow.handover = handover;
		prog->uni4f( "waterSeam", FloatVector4( seaOn ? wwEndlessSeaSeam() : 0.0f, float( dit->seaId ),
			seaOn && dit->endless.contains( block ) ? 1.0f : 0.0f,
			seaOn && dit->endless.contains( block ) ? wwEndlessSeaOverlap() : handover ) );	// lane SKYSEA1: under the baked edge
		prog->uni4f( "waterSeamBox", FloatVector4( dit->seaBox[0], dit->seaBox[1], dit->seaBox[2], dit->seaBox[3] ) );
	}
	if ( prog->uniLocation( "waterAir" ) >= 0 ) {	// FARWATER1 round 2: the air the far land at the same distance gets
		const bool endless = dit->endless.contains( block ) && wwEndlessSeaOn();
		const int air = wwEndlessSeaAirFlat() ? ( endless ? 3 : 1 ) : 0;
		prog->uni1i( "waterAir", air );
		g_waterTierNow.air[endless ? 2 : dit->farMask.contains( block ) ? 1 : 0] = air;
	}
	if ( prog->uniLocation( "waterShoreOn" ) >= 0 ) {
		/* lane WATERSHORE1 (fo4_waterlook.prog, water_shore.glsl). Engineering choices in world units, no game value
		 * exists (the game draws no shore foam): the field reads 64 at the waterline (half a 128 u texel, a dry texel
		 * counts 0), the edge fades over 256 u, the foam band is 192 u wide with soft 0.25 noise edges; crests 96 u
		 * apart every 6 s, 0.3 of the foam between them, 0.85 opaque (Sea of Thieves 2018, Far Cry 5 2018 shapes) */
		const float waterline = 64.0f, edgeWidth = 256.0f, foamWidth = 192.0f, foamSoft = 0.25f;
		const float waveLength = 96.0f, wavePeriod = 6.0f, foamFloor = 0.3f, foamOpacity = 0.85f;
		// Wave 241: Sharp waterline — disable bit 0 (soft shore edge), keep bit 1 (shore foam)
		prog->uni1i( "waterShoreOn", wwLookOn( WwLook::ShoreFoam ) ? 2 : 0 );
		prog->uni1i( "waterShoreRed", s.shoreRed );
		prog->uni4f( "waterShoreK0", FloatVector4( waterline, edgeWidth, foamWidth, foamSoft ) );
		prog->uni4f( "waterShoreK1", FloatVector4( waveLength, wavePeriod, foamFloor, foamOpacity ) );
		// the world clock as the normals' scroll reads it: frozen at 0 with the world's animation off
		prog->uni1f( "waterShoreTime", wwCellWorldAnimOn() ? float( wwCellWorldSeconds() ) : 0.0f );
		/* lane WATERFOAMDETAIL1: the foam follows the wave energy at the shore (water_shore.glsl wwShoreFoamWave).
		 * Wind: the weather's speed byte as 1-20 m/s (the game's meaning of the byte is unknown; 5 m/s with no
		 * weather). Sea swell: WATERWAVES1's sea swell (a k 0.045 at 24 m = 0.34 m crest to trough) times its wind
		 * factor. A river's fetch is its width, 40 m. Full foam at 0.6 m breakers; fresh water keeps 0.25 of it;
		 * breaker index 0.78 (McCowan 1894); the lap line 0.35 opaque at most, from 5 cm waves (ripples run up clear). */
		float sk[4], k2[4], k3[4];
		wwCellWaterSurfConsts( sk, k2, k3 );	// lane WATERLOOK1 step 14: shared with the land's Wave run-up row
		prog->uni1i( "waterShoreLaw", s.foamOld ? 0 : 1 );
		prog->uni4f( "waterShoreK2", FloatVector4( k2[0], k2[1], k2[2], k2[3] ) );
		prog->uni4f( "waterShoreK3", FloatVector4( k3[0], k3[1], k3[2], k3[3] ) );
		/* the soft contact: the water path to the scene behind fades the water out over 35 u (0.5 m) looking down to
		 * 105 u (1.5 m) at a grazing view; the bake's distance counts 64 u (half a texel) more for its error */
		prog->uni1i( "waterShoreEdgeLaw", s.edgeOld ? 0 : 1 );
		prog->uni4f( "waterShoreK4", FloatVector4( 35.0f, 105.0f, 64.0f, 0.0f ) );
	}
	if ( prog->uniLocation( "waterWavesOn" ) >= 0 ) {
		/* lane WATERWAVES1 (fo4_waterlook.prog, water_waves.glsl). Engineering choices in game units (70 u = 1 m); the
		 * game draws no swell to match. Wavelength = the body's length (sqrt of its baked area) / a divisor, clamped:
		 * lakes 1.5-8 m (/12), rivers 1-4 m (/16), the sea one 24 m swell. Total steepness a k 0.03 / 0.015 / 0.045:
		 * calm water, far under the 0.44 breaking limit. It fades in from the waterline (64 u) over half a wavelength;
		 * a body flagged tiny or under 4 texels gets none, full from 64 texels. */
		const FloatVector4 cls[3] = { FloatVector4( 1.0f, 1680.0f, 1680.0f, 0.045f ),
			FloatVector4( 16.0f, 70.0f, 280.0f, 0.015f ), FloatVector4( 12.0f, 105.0f, 560.0f, 0.03f ) };
		prog->uni4fv( "waterWavesClass", cls, 3 );
		prog->uni4f( "waterWavesShore", FloatVector4( 64.0f, 0.5f, 4.0f, 64.0f ) );
		// travels along the WATR's first noise layer's wind (the compass, 0 = +Y, as the scroll); height by the
		// weather's wind speed byte, 0.6x calm to 1.4x full (1x with no weather loaded)
		const double a = double( b.rec.windDirection[0] ) * 3.14159265358979323846 / 180.0;
		float wind[5] = { 0, 0, 0, 0, 0 };
		const float amp = wwLookdevWind( wind ) ? 0.6f + 0.8f * float( wind[0] ) / 255.0f : 1.0f;
		prog->uni4f( "waterWavesK", FloatVector4( float( std::sin( a ) ), float( std::cos( a ) ),
			wwCellWorldAnimOn() ? float( wwCellWorldSeconds() ) : 0.0f, amp ) );	// the world clock, 0 with it off
		prog->uni1i( "waterWavesOn", wwLookOn( WwLook::WaterSwell ) ? 1 : 0 );
		prog->uni1i( "waterWavesRed", s.wavesRed );
	}
	if ( prog->uniLocation( "waterReflOn" ) >= 0 ) {
		/* lane WATERREFL1 (fo4_waterlook.prog, water_refl.glsl). F0 0.0204 = water at IOR 1.333; the glare's shoulder at
		 * 16 x the sun colour (the WATR sun magnitudes run 4.75 creek .. 17.6 ocean); footprint clamp 0.18 (Tokuyoshi and
		 * Kaplanyan 2019); the march stays sharp below alpha 0.015 and is its blur from 0.12 */
		const bool reflOn = wwLookOn( WwLook::WaterRefl ), glintOn = wwLookOn( WwLook::WaterGlint );
		WW_SWITCH_STATIC( QByteArray, rr, wwEnv( "WW_CELL_WATER_REFL_RED" ).trimmed() );
		WW_SWITCH_STATIC( QByteArray, gr, wwEnv( "WW_CELL_WATER_GLINT_RED" ).trimmed() );
		prog->uni1b( "waterReflOn", reflOn );
		prog->uni1b( "waterGlintOn", glintOn );
		prog->uni1i( "waterReflRed", rr == "record" ? 1 : rr == "farcolour" ? 2 : rr == "sharp" ? 4
			: rr == "cloudedge" ? 16 : rr == "grazing" ? 32 : 0 );	// FARWATER1: grazing = the clear sky at the horizon	// lane SKYSEA1: cloudedge = the cloud map's hard square edge in the water
		static bool edgeSaid = false;
		if ( reflOn && !edgeSaid ) {
			edgeSaid = true;
			fprintf( stderr, "cell water: reflected clouds %s\n", rr == "cloudedge"
				? "cut at the cloud map's square edge (red WW_CELL_WATER_REFL_RED=cloudedge)"
				: "fade to the band's mean cover over the cloud map's outer 15% (no square line on the sea; lane SKYSEA1)" );
		}
		prog->uni1i( "waterGlintRed", gr == "game" ? 1 : gr == "nolean" ? 2 : gr == "noshoulder" ? 4
			: gr == "noglitter" ? 8 : gr == "nodisc" ? 16 : gr == "pixel" ? 32 : gr == "nolodblend" ? 64
			: gr == "sparse" ? 128 : 0 );	// WATERLOOK1 step 9; FIX1031B: sparse = the bare count, then the shoulder
		prog->uni4f( "waterGlintK", FloatVector4( 16.0f, 0.0204f, 0.18f, 0.015f ) );
		// lane FIX1101A: the ray pass off the flat surface, the read bent by the normal (red WW_CELL_SSR_WATER_RED=1)
		prog->uni1b( "waterSsrFlat", wwCellSsrWaterFlat() );
		static const char * const momentUni[3] = { "waterMoment0", "waterMoment1", "waterMoment2" };
		for ( int k = 0; k < 3; k++ ) {
			const int mu = WwCellUnit::WaterMoment0 + k;
			if ( reflOn || glintOn ) {
				bindWaterMoment( fn, r, b.noise[k].isEmpty() ? QStringLiteral( "#flat" ) : b.noise[k], GLuint( noiseTex[k] ),
					mu, noiseAniso );
			} else {
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + mu ) );
				fn->glBindTexture( GL_TEXTURE_2D, 0 );
			}
			prog->uni1i_l( prog->uniLocation( momentUni[k] ), mu );
		}
		// the latest cloud map (built by the sky pass; never rebuilt here, mid-scene)
		const WwCloudMap & cm = wwCloudMap();
		const bool clouds = reflOn && cm.valid && cm.tex;
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::WaterCloudMap ) );
		fn->glBindTexture( GL_TEXTURE_2D, clouds ? cm.tex : 0 );
		prog->uni1i( "waterCloudMap", WwCellUnit::WaterCloudMap );
		prog->uni4f( "waterCloudGeo", FloatVector4( cm.centerX, cm.centerY, std::max( cm.halfExtent, 1.0f ), clouds ? 1.0f : 0.0f ) );
		prog->uni4f( "waterCloudZ", FloatVector4( cm.band[WwCloudLow].baseZ, cm.band[WwCloudMid].baseZ, cm.band[WwCloudHigh].baseZ, 0.0f ) );
		prog->uni4f( "waterCloudCov", FloatVector4( cm.band[WwCloudLow].coverage, cm.band[WwCloudMid].coverage,
			cm.band[WwCloudHigh].coverage, 0.0f ) );
		prog->uni3f( "waterCloudTint", cm.band[WwCloudLow].tint[0], cm.band[WwCloudLow].tint[1], cm.band[WwCloudLow].tint[2] );
	}
	// lane WATERLOOK1 (water_ocean.glsl): the wind's spectrum, built this frame by wwCellOceanPass; the tiles run along the wind
	if ( prog->uniLocation( "waterOceanOn" ) >= 0 )
		wwCellOceanUniforms( scene, b.rec.windDirection[0] );
	fn->glActiveTexture( GL_TEXTURE0 );

	// an opaque surface: it composites the scene behind it itself
	glDisable( GL_BLEND );
	WwCellUni::noteBlend( false );	// lane CELLUNI3
	glEnable( GL_DEPTH_TEST );
	glDepthFunc( GL_LEQUAL );
	glDepthMask( GL_TRUE );

	if ( !s.dump.isEmpty() && s.dumped != quint64( quintptr( scene->nifModel ) ) ) {
		s.dumped = quint64( quintptr( scene->nifModel ) );
		const float sun[3] = { 0.0f, 0.0f, 0.0f };	// the shader reads light 0 (the frame's sun); the probes echo it
		writeDump( *dit, sky, fromWeather, sun );
	}
	wwCellWaterVkRoute( fn, prog );	// lane VKWATER1
	return true;
}

const char * wwCellWaterProgram()
{
	// lane WATERCOMBINE1: one twin carries every water look, each switched by its own uniform (wwCellWaterUniforms)
	// lane WATERLOOK1 step 2: and its displaced form while the spectrum is built (the Ocean waves row, red not old/flat)
	if ( !wwCellWaterLookOn() )
		return "fo4_water.prog";
	// lane WATERFIX7: the probes live in the *p twins (in the shipping look they tipped a compiler cliff, +0.18 ms)
	if ( st().probe != 0 )
		return wwCellOceanDispOn() ? "fo4_waterlookdp.prog" : "fo4_waterlookp.prog";
	/* lane FIX1101A: the flat ray pass needs no look, so it takes the smallest twin (the full one's registers made the
	 * same few lines cost 0.10 ms at 1080p, the Medium twin's 0.017: tests/features/water/watercost); and the Medium preset draws its own
	 * twin while no row outside its set is on (0.45 vs 0.65 ms, tests/features/water/watercost; src/features/water/waterpreset.h) */
	if ( wwCellSsrWaterRayPass( nullptr ) && wwCellSsrWaterFlat() )
		return "fo4_waterlookm.prog";
	if ( wwCellWaterPreset() == 1 && !wwLookOn( WwLook::WaterCaustics ) && !wwLookOn( WwLook::WaterSwell )
		&& !wwLookOn( WwLook::WaterGlint ) && !wwLookOn( WwLook::WaterOcean ) && !wwLookOn( WwLook::WaterSkyVis )
		&& !wwLookOn( WwLook::WaterSurf ) && !wwLookOn( WwLook::WaterContact ) && !wwLookOn( WwLook::WaterUnderLight )
		&& !wwLookOn( WwLook::ShoreFoam ) )
		return "fo4_waterlookm.prog";
	return wwCellOceanDispOn() ? "fo4_waterlookd.prog" : "fo4_waterlook.prog";
}

bool wwCellWaterLookOn()
{
	return wwLookOn( WwLook::WaterDepth ) || wwLookOn( WwLook::WaterCaustics ) || wwLookOn( WwLook::WaterSoftEdge )
		|| wwLookOn( WwLook::ShoreFoam ) || wwLookOn( WwLook::WaterSwell ) || wwLookOn( WwLook::WaterRefl )
		|| wwLookOn( WwLook::WaterGlint )	// lane WATERREFL1
		|| wwLookOn( WwLook::WaterOcean )	// lane WATERLOOK1
		|| wwLookOn( WwLook::WaterClear )	// lane WATERLOOK1 step 8
		|| wwLookOn( WwLook::WaterSkyVis )	// lane WATERLOOK1 step 10
		|| wwLookOn( WwLook::WaterSurf )	// lane WATERLOOK1 step 11
		|| wwLookOn( WwLook::WaterContact )	// lane WATERLOOK1 step 12
		|| wwLookOn( WwLook::WaterRiverFoam )	// lane WATERLOOK1 step 15
		|| wwLookOn( WwLook::WaterUnderLight );	// lane WATERLOOK1 step 16
}

bool wwCellWaterRecordOf( const void * nif, quint32 form, WwWaterRecord & rec )
{
	const WaterState & s = st();
	const auto it = s.docs.constFind( nif );
	if ( it == s.docs.constEnd() || it->bodies.isEmpty() )
		return false;
	const int i = it->byForm.value( form, 0 );
	rec = it->bodies[i].rec;
	return true;
}

void wwCellWaterSetDefault( const void * nif, quint32 form )
{
	st().defaultForm.insert( nif, form );
}

bool wwCellWaterPlaneOver( Scene * scene, float x, float y, float z, float maxDepth, float & height, WwWaterRecord & rec,
	bool oldRule, bool * sea, bool * roofed, bool roofOnly )
{
	WaterState & s = st();
	if ( sea )
		*sea = false;
	if ( roofed )
		*roofed = false;
	if ( !scene || !scene->nifModel )
		return false;
	const auto it = s.docs.find( scene->nifModel );
	if ( it == s.docs.end() || it->shapeBody.isEmpty() )
		return false;
	WaterDoc & d = *it;
	if ( d.planesGen != d.gen ) {
		d.planes.clear();
		bool whole = true;
		std::vector<float> tri;
		for ( auto b = d.shapeBody.constBegin(); b != d.shapeBody.constEnd(); ++b ) {
			if ( d.endless.contains( b.key() ) )
				continue;	// lane FARSEA1: the endless sheet follows the camera; it answers below, past the box
			auto * sh = dynamic_cast<Shape *>( scene->findNode( scene->nifModel, scene->nifModel->getBlockIndex( b.key() ) ) );
			if ( !sh || sh->verts.isEmpty() ) {
				whole = false;	// not built yet: measured again next frame
				continue;
			}
			const Transform & w = sh->worldTrans();
			tri.clear();
			for ( const Triangle & t : sh->triangles ) {
				if ( t[0] >= sh->verts.size() || t[1] >= sh->verts.size() || t[2] >= sh->verts.size() )
					continue;
				for ( int k = 0; k < 3; k++ ) {
					const Vector3 q = w * sh->verts.at( t[k] );
					tri.insert( tri.end(), { q[0], q[1], q[2] } );
				}
			}
			d.planes.push_back( wwWaterPolyFrom( tri, b.value() ) );
		}
		if ( whole )
			d.planesGen = d.gen;
	}
	float h = 0.0f;
	const int best = wwWaterPolyPick( d.planes, x, y, z, maxDepth, oldRule, h );
	if ( best < 0 ) {
		// lane FARSEA1: past the bake's box the endless sea is the water over the camera
		const bool inBox = x > d.seaBox[0] && y > d.seaBox[1] && x < d.seaBox[2] && y < d.seaBox[3];
		if ( d.endless.isEmpty() || !wwEndlessSeaOn() || inBox || z >= d.seaZ || d.seaZ - z > maxDepth )
			return false;
		height = d.seaZ;
		rec = d.bodies[d.shapeBody.value( *d.endless.constBegin() )].rec;
		if ( sea )
			*sea = !oldRule;
		return true;
	}
	if ( !oldRule ) {
		// the room test: a non-water surface between the camera and the water above it = a room below the water
		const float key[5] = { x, y, z, h, roofOnly ? 1.0f : 0.0f };
		if ( d.roofGen != d.planesGen || d.roofShapes != int( scene->shapes.size() ) || !std::equal( key, key + 5, d.roofKey ) ) {
			std::copy( key, key + 5, d.roofKey );
			d.roofGen = d.planesGen;
			d.roofShapes = int( scene->shapes.size() );
			d.roofed = false;
			std::vector<float> tri;
			for ( Shape * sh : scene->shapes ) {
				if ( d.roofed )
					break;
				if ( !sh || sh->isHidden() || sh->verts.isEmpty() || d.shapeBody.contains( sh->id() ) )
					continue;
				const BoundSphere bs = sh->bounds();
				const float dx = bs.center[0] - x, dy = bs.center[1] - y;
				if ( dx * dx + dy * dy > bs.radius * bs.radius || bs.center[2] - bs.radius >= h || bs.center[2] + bs.radius <= z )
					continue;
				const Transform & w = sh->worldTrans();
				tri.clear();
				for ( const Triangle & t : sh->triangles ) {
					if ( t[0] >= sh->verts.size() || t[1] >= sh->verts.size() || t[2] >= sh->verts.size() )
						continue;
					for ( int k = 0; k < 3; k++ ) {
						const Vector3 q = w * sh->verts.at( t[k] );
						tri.insert( tri.end(), { q[0], q[1], q[2] } );
					}
				}
				d.roofed = wwWaterRoofOver( tri.data(), tri.size() / 9, x, y, z, h );
			}
			if ( d.roofed && !roofOnly ) {
				// WATERUNDER6: a roof is a room only if closed all round (waterplanefit.h); candidates = shapes in the cone
				const float reach = float( wwWaterRoomReach( double( h ) - z ) );
				tri.clear();
				for ( Shape * sh : scene->shapes ) {
					if ( !sh || sh->isHidden() || sh->verts.isEmpty() || d.shapeBody.contains( sh->id() ) )
						continue;
					const BoundSphere bs = sh->bounds();
					const float dx = bs.center[0] - x, dy = bs.center[1] - y, rr = bs.radius + reach;
					if ( dx * dx + dy * dy > rr * rr || bs.center[2] - bs.radius >= h || bs.center[2] + bs.radius <= z )
						continue;
					const Transform & w = sh->worldTrans();
					for ( const Triangle & t : sh->triangles ) {
						if ( t[0] >= sh->verts.size() || t[1] >= sh->verts.size() || t[2] >= sh->verts.size() )
							continue;
						for ( int k = 0; k < 3; k++ ) {
							const Vector3 q = w * sh->verts.at( t[k] );
							tri.insert( tri.end(), { q[0], q[1], q[2] } );
						}
					}
				}
				d.roofed = wwWaterRoomOver( tri.data(), tri.size() / 9, x, y, z, h );
			}
		}
		if ( d.roofed ) {
			if ( roofed )
				*roofed = true;
			return false;
		}
	}
	height = h;
	rec = d.bodies[d.planes[size_t( best )].body].rec;
	if ( sea )
		*sea = !oldRule && rec.form != 0 && rec.form == s.defaultForm.value( scene->nifModel, 0 );
	return true;
}

bool wwCellWaterWritesLinear()
{
	return st().linear;
}

QString wwCellWaterEcho( const void * nif )
{
	const WaterState & s = st();
	const auto it = s.docs.constFind( nif );
	if ( it == s.docs.constEnd() )
		return QStringLiteral( "water: no water surfaces registered" );
	QStringList names;
	for ( const WaterBody & b : it->bodies )
		names << QStringLiteral( "%1 %2" ).arg( b.rec.form, 8, 16, QLatin1Char( '0' ) ).arg( b.rec.editorId );
	return QStringLiteral( "water: %1 shape(s), %2 record(s) [%3]%4; program %5" ).arg( it->shapeBody.size() )
		.arg( it->bodies.size() ).arg( names.join( QLatin1String( ", " ) ) )
		.arg( s.pinOff ? ( s.pinned ? QStringLiteral( ", pinned off (WW_CELL_WATER=0)" ) : QStringLiteral( ", off (row)" ) )
			: QString() )
		.arg( QLatin1String( wwCellWaterProgram() ) )	// lane WATERDEPTH1
		// lane WATERSHORE1: said only when a shore look is on, so the census line with both rows off is as before
		+ ( wwLookOn( WwLook::WaterSoftEdge ) || wwLookOn( WwLook::ShoreFoam )
			? QStringLiteral( ", shore look: edge %1, foam %2%3" )
				.arg( wwLookOn( WwLook::WaterSoftEdge ) ? QLatin1String( "on" ) : QLatin1String( "off" ) )
				.arg( wwLookOn( WwLook::ShoreFoam ) ? QLatin1String( "on" ) : QLatin1String( "off" ) )
				.arg( s.shoreRed ? QLatin1String( " (red nearest)" ) : QLatin1String( "" ) )
			: QString() )
		// lane WATERFOAMDETAIL1: the edge's law
		+ ( wwLookOn( WwLook::WaterSoftEdge )
			? ( s.edgeOld ? QStringLiteral( ", edge law old (red)" ) : QStringLiteral( ", edge law contact 35-105 u" ) )
			: QString() )
		// lane WATERFOAMDETAIL1: the foam's law and what drove it at the last draw
		+ ( wwLookOn( WwLook::ShoreFoam )
			? ( s.foamOld ? QStringLiteral( ", foam law old (red)" )
				: [&s]() {
					float windMs = 0.0f, swellM = 0.0f;
					foamDrive( s, windMs, swellM );
					return QStringLiteral( ", foam law wave: wind %1 m/s%2, sea swell %3 m" ).arg( double( windMs ), 0, 'f', 2 )
						.arg( s.foamWind >= 0 ? QStringLiteral( " (pinned %1)" ).arg( s.foamWind ) : QString() )
						.arg( double( swellM ), 0, 'f', 3 );
				}() )
			: QString() )
		// lane WATERWAVES1: said only while the swell is on, so the census line with the row off is as before
		+ ( wwLookOn( WwLook::WaterSwell )
			? QStringLiteral( ", swell on%1" ).arg( s.wavesRed == 1 ? QLatin1String( " (red flat)" )
				: s.wavesRed == 2 ? QLatin1String( " (red noshore)" ) : s.wavesRed == 4 ? QLatin1String( " (red alias)" )
				: QLatin1String( "" ) )
			: QString() )
		// lane WATERCOMBINE1: which looks the one twin draws this frame
		+ ( wwCellWaterLookOn() ? QStringLiteral( ", looks:%1%2%3%4%5" )
				.arg( wwLookOn( WwLook::WaterDepth ) ? QLatin1String( " depth" ) : QLatin1String( "" ) )
				.arg( wwLookOn( WwLook::WaterCaustics ) ? QLatin1String( " caustics" ) : QLatin1String( "" ) )
				.arg( wwLookOn( WwLook::WaterSoftEdge ) ? QLatin1String( " edge" ) : QLatin1String( "" ) )
				.arg( wwLookOn( WwLook::ShoreFoam ) ? QLatin1String( " foam" ) : QLatin1String( "" ) )
				.arg( wwLookOn( WwLook::WaterSwell ) ? QLatin1String( " swell" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterRefl ) ? QLatin1String( " reflections" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterGlint ) ? QLatin1String( " glare" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterOcean ) ? QLatin1String( " ocean" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterClear ) ? QLatin1String( " clear" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterSkyVis ) ? QLatin1String( " skyvis" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterSurf ) ? QLatin1String( " surf" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterContact ) ? QLatin1String( " contact" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterRiverFoam ) ? QLatin1String( " riverfoam" ) : QLatin1String( "" ) )
				+ ( wwLookOn( WwLook::WaterUnderLight ) ? QLatin1String( " underlight" ) : QLatin1String( "" ) )
			: QString() )
		// lane WATERLOOK1: what the spectrum built (said only while its row is on)
		+ ( wwCellOceanEcho().isEmpty() ? QString() : QStringLiteral( "; " ) + wwCellOceanEcho() );
}

bool wwCellWaterNoisePaths( const void * nif, int block, QString outPaths[3] )
{
	if ( !nif || !outPaths )
		return false;
	const WaterState & s = st();
	const auto dit = s.docs.constFind( nif );
	if ( dit == s.docs.constEnd() )
		return false;
	const auto sit = dit->shapeBody.constFind( block );
	if ( sit == dit->shapeBody.constEnd() )
		return false;
	const WaterBody & b = dit->bodies[sit.value()];
	for ( int k = 0; k < 3; k++ )
		outPaths[k] = b.noise[k];
	return true;
}

bool wwCellWaterNativeDraw( Scene * scene, int block, const WwWaterNativeDraw & d )
{
	if ( !WwVkPresent::viewIsNative() || !scene || !d.posPtr || !d.idxPtr || d.indexCount < 3 )
		return false;
	WaterState & s = st();
	const auto dit = s.docs.constFind( scene->nifModel );
	if ( dit == s.docs.constEnd() )
		return false;
	const auto sit = dit->shapeBody.constFind( block );
	if ( sit == dit->shapeBody.constEnd() )
		return false;
	const WaterBody & b = dit->bodies[sit.value()];
	int w = 0, h = 0;
	if ( !WwVkPresent::viewSize( w, h ) || w < 1 || h < 1 )
		return false;
	std::string why;
	static int g_waterRefrColorKey = 0, g_waterRefrDepthKey = 0;
	static bool g_waterSnapScene = false, g_waterSnapDepth = false;
	static int g_waterSnapW = 0, g_waterSnapH = 0;
	const std::uintptr_t refrColorKey = reinterpret_cast<std::uintptr_t>( &g_waterRefrColorKey );
	const std::uintptr_t refrDepthKey = reinterpret_cast<std::uintptr_t>( &g_waterRefrDepthKey );
	bool haveScene = false, haveDepth = false;
	if ( !d.rayDepthKey && WwVkPresent::toneFrameColorKey() && WwVkPresent::toneFrameDsKey() ) {
		if ( d.reuseSceneSnapshot && g_waterSnapW == w && g_waterSnapH == h ) {
			haveScene = g_waterSnapScene;
			haveDepth = g_waterSnapDepth;
		} else {
			haveScene = WwVkPresent::sharedTargetNative( refrColorKey, 0, w, h, 1, 0x8814u, why )
				&& WwVkPresent::sharedCopyOrResolveNative( WwVkPresent::toneFrameColorKey(), refrColorKey, false, why );
			haveDepth = WwVkPresent::sharedTargetNative( refrDepthKey, 0, w, h, 1, 0x88F0u, why )
				&& WwVkPresent::sharedCopyOrResolveNative( WwVkPresent::toneFrameDsKey(), refrDepthKey, true, why );
			g_waterSnapScene = haveScene;
			g_waterSnapDepth = haveDepth;
			g_waterSnapW = w;
			g_waterSnapH = h;
		}
	}
	WwVkPresent::WaterRun r;
	r.w = w;
	r.h = h;
	r.colorKey = d.colorKey;
	r.rayDepthKey = d.rayDepthKey;
	r.variant = d.rayDepthKey ? WwVkPresent::kWaterLookM
		: ( wwCellWaterLookOn() ? WwVkPresent::kWaterLook : WwVkPresent::kWaterOff );
	const WwVkPresent::WaterTables & tab = WwVkPresent::waterTables( r.variant );
	r.psBytes = tab.psBytes;
	r.census.tess = tab.tess;
	r.count = d.indexCount;
	r.baseVertex = d.baseVertex;
	r.eboCpuPtr = d.idxPtr;
	r.eboBytes = d.idxBytes;
	r.vp[0] = 0; r.vp[1] = 0; r.vp[2] = w; r.vp[3] = h;
	r.depthTest = true;
	r.depthMask = ( d.rayDepthKey == 0 );
	r.cullOn = false;
	r.key = reinterpret_cast<std::uintptr_t>( g_vkWaterKeys );
	// Vertex attributes: loc 0 = pos (float3), loc 2 = norm (float3), loc 7 = uv (float2)
	r.attr[0].on = true; r.attr[0].size = 3; r.attr[0].type = 0x1406u; r.attr[0].stride = 12;
	r.attr[0].cpuPtr = d.posPtr; r.attr[0].bufBytes = d.posBytes;
	if ( d.normPtr && d.normBytes > 0 ) {
		r.attr[2].on = true; r.attr[2].size = 3; r.attr[2].type = 0x1406u; r.attr[2].stride = 12;
		r.attr[2].cpuPtr = d.normPtr; r.attr[2].bufBytes = d.normBytes;
	}
	if ( d.uvPtr && d.uvBytes > 0 ) {
		r.attr[6].on = true; r.attr[6].size = 2; r.attr[6].type = 0x1406u; r.attr[6].stride = 8;
		r.attr[6].cpuPtr = d.uvPtr; r.attr[6].bufBytes = d.uvBytes;
	}
	if ( d.globalUboPtr && d.globalUboBytes > 0 ) {
		r.global.cpuPtr = d.globalUboPtr; r.global.size = d.globalUboBytes; r.global.bufBytes = d.globalUboBytes;
	}
	if ( d.shadowUboPtr && d.shadowUboBytes > 0 ) {
		r.shadow.cpuPtr = d.shadowUboPtr; r.shadow.size = d.shadowUboBytes; r.shadow.bufBytes = d.shadowUboBytes;
	}
	auto putVs = [&]( const char * nm, const void * src, std::size_t bytes ) {
		for ( const WwVkPresent::FxField & f : WwVkPresent::kT_waterVs )
			if ( std::strcmp( f.name, nm ) == 0 && f.offset + bytes <= sizeof( r.vsLoose ) ) {
				std::memcpy( r.vsLoose + f.offset, src, bytes );
				return;
			}
	};
	auto putPs = [&]( const char * nm, const void * src, std::size_t bytes ) {
		for ( int i = 0; i < tab.psN; i++ )
			if ( std::strcmp( tab.ps[i].name, nm ) == 0 && tab.ps[i].offset + bytes <= std::size_t( tab.psBytes ) ) {
				std::memcpy( r.psLoose + tab.ps[i].offset, src, bytes );
				return;
			}
	};
	auto putPsBool = [&]( const char * nm, bool v ) {
		const std::int32_t iv = v ? 1 : 0;
		putPs( nm, &iv, 4 );
	};
	auto putPsInt = [&]( const char * nm, int v ) {
		const std::int32_t iv = v;
		putPs( nm, &iv, 4 );
	};
	auto putPsFloat = [&]( const char * nm, float v ) {
		putPs( nm, &v, 4 );
	};
	putVs( "modelViewMatrix", d.modelView, sizeof( d.modelView ) );
	// std140 mat3 = 3 columns of vec4 (48 bytes); packing 9 tightly-spaced floats corrupts col 1 & col 2!
	const float nm4[12] = {
		d.normalMat[0], d.normalMat[1], d.normalMat[2], 0.0f,
		d.normalMat[3], d.normalMat[4], d.normalMat[5], 0.0f,
		d.normalMat[6], d.normalMat[7], d.normalMat[8], 0.0f,
	};
	putVs( "normalMatrix", nm4, sizeof( nm4 ) );
	const float * matRows[13] = { b.mat.shallow, b.mat.deep, b.mat.reflection, b.mat.underwater, b.mat.lightSilt,
		b.mat.darkSilt, b.mat.varAmounts, b.mat.params1, b.mat.params2, b.mat.params3, b.mat.params4,
		b.mat.amplitude, b.mat.uvScale };
	float waterMat[52];
	for ( int k = 0; k < 13; k++ )
		std::memcpy( waterMat + k * 4, matRows[k], 16 );
	putPs( "waterMat", waterMat, sizeof( waterMat ) );

	// Sky reflection rows (horizon, lower, upper, linear) — matches wwCellWaterUniforms:617-626
	float skyRows[3][3] = {};
	bool havePhysWaterSky = false;
	// Wave 258: In Physical Sky mode, derive waterSky directly from the physical Hillaire sky DALC
	// (E / pi -> radiance in cd/m^2: dalc[5] = zenith, mean(dalc[0..3]) = horizon).
	// Using vanilla WTHR rows * physLight made night water glow bright blue while the physical night sky was dark.
	if ( wwPhysSkyOn() ) {
		float dalc[6][3] = {};
		if ( wwLookdevDalc( dalc ) ) {
			constexpr float kInvPi = 0.31830988618f;
			for ( int c = 0; c < 3; c++ ) {
				const float hz = 0.25f * ( dalc[0][c] + dalc[1][c] + dalc[2][c] + dalc[3][c] ) * kInvPi;
				const float up = std::max( dalc[5][c], 0.0f ) * kInvPi;
				skyRows[0][c] = std::max( hz, 0.0f );
				skyRows[2][c] = up;
				skyRows[1][c] = 0.5f * ( skyRows[0][c] + skyRows[2][c] );
			}
			havePhysWaterSky = true;
		}
	}
	if ( !havePhysWaterSky ) {
		const bool fromWeather = wwLookdevWaterSky( skyRows[0], skyRows[1], skyRows[2] );
		if ( !fromWeather ) {
			for ( int k = 0; k < 3; k++ )
				for ( int c = 0; c < 3; c++ )
					skyRows[k][c] = b.mat.reflection[c];
		}
	}
	float waterSky[12] = {};
	for ( int k = 0; k < 3; k++ ) {
		waterSky[k * 4 + 0] = skyRows[k][0];
		waterSky[k * 4 + 1] = skyRows[k][1];
		waterSky[k * 4 + 2] = skyRows[k][2];
	}
	putPs( "waterSky", waterSky, sizeof( waterSky ) );
	// Wave 261: Restore soft depth-based shore-edge feathering (removing Wave 241 bit 16 hard cutout).
	putPsInt( "waterRed", s.red );
	putPsInt( "waterProbe", s.probe );
	putPsBool( "waterHaveDepth", haveDepth );
	putPsInt( "waterSslr", d.rayDepthKey ? 1 : 0 );
	{
		WW_SWITCH_STATIC( QByteArray, dr, wwEnv( "WW_CELL_WATER_DEPTH_RED" ).trimmed() );
		putPsInt( "waterDepthRed", dr == "flat" ? 1 : dr == "noabsorb" ? 2 : dr == "nearest" ? 3 : 0 );
		putPsBool( "waterDepthOn", wwLookOn( WwLook::WaterDepth ) );
	}
	{
		putPsBool( "waterClearOn", wwLookOn( WwLook::WaterClear ) );
		WW_SWITCH_STATIC( QByteArray, cl, wwEnv( "WW_CELL_WATER_CLEAR_RED" ).trimmed() );
		putPsInt( "waterClearRed", cl == "noscatter" ? 1 : cl == "nodown" ? 2 : cl == "fast" ? 3 : cl == "old" ? 4
			: cl == "secchi" ? 5 : cl == "bake" ? 6 : 0 );
	}
	{
		putPsBool( "waterSkyVisOn", wwLookOn( WwLook::WaterSkyVis ) );
		WW_SWITCH_STATIC( QByteArray, sv, wwEnv( "WW_CELL_WATER_SKYVIS_RED" ).trimmed() );
		putPsInt( "waterSkyVisRed", sv == "one" ? 1 : sv == "nosun" ? 2 : 0 );
	}
	{
		putPsBool( "waterSurfOn", wwLookOn( WwLook::WaterSurf ) );
		WW_SWITCH_STATIC( QByteArray, sr, wwEnv( "WW_CELL_WATER_SURF_RED" ).trimmed() );
		putPsInt( "waterSurfRed", ( sr.contains( "noshoal" ) ? 1 : 0 ) | ( sr.contains( "nobreak" ) ? 2 : 0 )
			| ( sr.contains( "regular" ) ? 4 : 0 ) | ( sr.contains( "alias" ) ? 8 : 0 ) );
		float sk[4], k2[4], k3[4];
		wwCellWaterSurfConsts( sk, k2, k3 );
		putPs( "waterSurfK", sk, 16 );
		// Wave 241: Sharp waterline — disable bit 0 (soft shore edge), keep bit 1 (shore foam)
		putPsInt( "waterShoreOn", wwLookOn( WwLook::ShoreFoam ) ? 2 : 0 );
		putPsInt( "waterShoreRed", s.shoreRed );
		const float k0[4] = { 64.0f, 256.0f, 192.0f, 0.25f };
		const float k1[4] = { 96.0f, 6.0f, 0.3f, 0.85f };
		const float k4[4] = { 35.0f, 105.0f, 64.0f, 0.0f };
		putPs( "waterShoreK0", k0, 16 );
		putPs( "waterShoreK1", k1, 16 );
		putPs( "waterShoreK2", k2, 16 );
		putPs( "waterShoreK3", k3, 16 );
		putPs( "waterShoreK4", k4, 16 );
		putPsFloat( "waterShoreTime", wwCellWorldAnimOn() ? float( wwCellWorldSeconds() ) : 0.0f );
		putPsInt( "waterShoreLaw", s.foamOld ? 0 : 1 );
		putPsInt( "waterShoreEdgeLaw", s.edgeOld ? 0 : 1 );
	}
	{
		putPsBool( "waterContactOn", wwLookOn( WwLook::WaterContact ) );
		WW_SWITCH_STATIC( QByteArray, cr, wwEnv( "WW_CELL_WATER_CONTACT_RED" ).trimmed() );
		putPsInt( "waterContactRed", ( cr.contains( "nodepth" ) ? 1 : 0 ) | ( cr.contains( "flat" ) ? 2 : 0 )
			| ( cr.contains( "still" ) ? 4 : 0 ) | ( cr.contains( "noshorecut" ) ? 8 : 0 )
			| ( cr.contains( "noflow" ) ? 16 : 0 ) );
		const float ck[4] = { 4.0f, 2.0f, 0.04f, 0.9f };
		putPs( "waterContactK", ck, 16 );
	}
	{
		putPsBool( "waterRiverFoamOn", wwLookOn( WwLook::WaterRiverFoam ) );
		WW_SWITCH_STATIC( QByteArray, rr, wwEnv( "WW_CELL_WATER_RIVERFOAM_RED" ).trimmed() );
		putPsInt( "waterRiverFoamRed", ( rr.contains( "nodiv" ) ? 1 : 0 ) | ( rr.contains( "still" ) ? 2 : 0 )
			| ( rr.contains( "iso" ) ? 4 : 0 ) | ( rr.contains( "alias" ) ? 8 : 0 ) | ( rr.contains( "raw" ) ? 16 : 0 )
			| ( rr.contains( "paint" ) ? 32 : 0 ) );
		const float rfk[4] = { rr.contains( "raw" ) ? 120.0f : 8.0f, 0.12f, 0.4f, 0.85f };
		const float rfk2[4] = { 24.0f, 8.0f, 0.3f, 0.8f };
		putPs( "waterRiverFoamK", rfk, 16 );
		putPs( "waterRiverFoamK2", rfk2, 16 );
	}
	{
		putPsBool( "waterUnderOn", wwLookOn( WwLook::WaterUnderLight ) );
		WW_SWITCH_STATIC( QByteArray, ur, wwEnv( "WW_CELL_WATER_UNDERLIGHT_RED" ).trimmed() );
		putPsInt( "waterUnderRed", ( ur.contains( "nosnell" ) ? 1 : 0 ) | ( ur.contains( "oldsun" ) ? 2 : 0 ) );
		float to[3], col[3];
		wwCellUnderwaterSun( scene, to, col );
		putPs( "waterUnderSun", col, 12 );
		putPs( "waterUnderSunTo", to, 12 );
	}
	{
		putPsBool( "waterCauOn", wwLookOn( WwLook::WaterCaustics ) );
		WW_SWITCH_STATIC( QByteArray, cr, wwEnv( "WW_CELL_WATER_CAUSTICS_RED" ).trimmed() );
		putPsInt( "waterCauRed", cr == "nofade" ? 1 : cr == "noshadow" ? 2 : cr == "still" ? 3 : cr == "flat" ? 4
			: cr == "lattice" ? 5 : 0 );
		putPsFloat( "waterCauTime", wwCellWorldAnimOn() ? float( std::fmod( wwCellWorldSeconds(), 64.0 ) ) : 0.0f );
		putPsBool( "waterCauShadow", wwSunShadowWanted( scene ) );
	}
	if ( wwCellWorldAnimOn() ) {
		float s0[4], s1[4];
		wwWaterScroll( b.rec, wwCellWorldSeconds(), s0, s1 );
		putPs( "waterScroll0", s0, sizeof( s0 ) );
		putPs( "waterScroll1", s1, sizeof( s1 ) );
	}
	{
		const float cls[12] = { 1.0f, 1680.0f, 1680.0f, 0.045f,
			16.0f, 70.0f, 280.0f, 0.015f, 12.0f, 105.0f, 560.0f, 0.03f };
		const float wsh[4] = { 64.0f, 0.5f, 4.0f, 64.0f };
		const double a = double( b.rec.windDirection[0] ) * 3.14159265358979323846 / 180.0;
		float wind[5] = { 0, 0, 0, 0, 0 };
		const float amp = wwLookdevWind( wind ) ? 0.6f + 0.8f * float( wind[0] ) / 255.0f : 1.0f;
		const float wk[4] = { float( std::sin( a ) ), float( std::cos( a ) ),
			wwCellWorldAnimOn() ? float( wwCellWorldSeconds() ) : 0.0f, amp };
		putPs( "waterWavesClass", cls, sizeof( cls ) );
		putPs( "waterWavesShore", wsh, 16 );
		putPs( "waterWavesK", wk, 16 );
		putPsInt( "waterWavesOn", wwLookOn( WwLook::WaterSwell ) ? 1 : 0 );
		putPsInt( "waterWavesRed", s.wavesRed );
	}
	{
		WW_SWITCH_STATIC( bool, maskRed, wwEnv( "WW_CELL_FARWATER_RED" ).trimmed() == "nomask" );
		putPsBool( "waterFarMask", dit->farMask.contains( block ) && !maskRed );
		const bool seaOn = !dit->endless.isEmpty() && wwEndlessSeaOn();
		const float handover = seaOn && !dit->endless.contains( block ) ? std::min( wwEndlessSeaHandover(), 0.5f * wwEndlessSeaOverlap() ) : 0.0f;
		const float seam[4] = { seaOn ? wwEndlessSeaSeam() : 0.0f, float( dit->seaId ),
			seaOn && dit->endless.contains( block ) ? 1.0f : 0.0f,
			seaOn && dit->endless.contains( block ) ? wwEndlessSeaOverlap() : handover };
		putPs( "waterSeam", seam, 16 );
		putPs( "waterSeamBox", dit->seaBox, 16 );
		const bool endless = dit->endless.contains( block ) && wwEndlessSeaOn();
		putPsInt( "waterAir", wwEndlessSeaAirFlat() ? ( endless ? 3 : 1 ) : 0 );
	}
	const bool reflOn = wwLookOn( WwLook::WaterRefl );
	const bool glintOn = wwLookOn( WwLook::WaterGlint );
	{
		WW_SWITCH_STATIC( QByteArray, rr, wwEnv( "WW_CELL_WATER_REFL_RED" ).trimmed() );
		WW_SWITCH_STATIC( QByteArray, gr, wwEnv( "WW_CELL_WATER_GLINT_RED" ).trimmed() );
		putPsBool( "waterReflOn", reflOn );
		putPsBool( "waterGlintOn", glintOn );
		putPsInt( "waterReflRed", rr == "record" ? 1 : rr == "farcolour" ? 2 : rr == "sharp" ? 4
			: rr == "cloudedge" ? 16 : rr == "grazing" ? 32 : 0 );
		putPsInt( "waterGlintRed", gr == "game" ? 1 : gr == "nolean" ? 2 : gr == "noshoulder" ? 4
			: gr == "noglitter" ? 8 : gr == "nodisc" ? 16 : gr == "pixel" ? 32 : gr == "nolodblend" ? 64
			: gr == "sparse" ? 128 : 0 );
		const float gk[4] = { 16.0f, 0.0204f, 0.18f, 0.015f };
		putPs( "waterGlintK", gk, 16 );
		putPsBool( "waterSsrFlat", wwCellSsrWaterFlat() );
	}

	// Pack active Cell View frame lighting, world-from-view transform, fog, VolAir, AP & CSM uniforms
	{
		const Transform & vt = scene->view;
		const float sc = ( vt.scale > 1.0e-6f ) ? vt.scale : 1.0f;
		float cellRow[12] = {};
		for ( int k = 0; k < 3; k++ ) {
			float ww = 0.0f;
			for ( int j = 0; j < 3; j++ )
				ww -= vt.rotation( j, k ) * vt.translation[j];
			cellRow[k * 4 + 0] = vt.rotation( 0, k ) / sc;
			cellRow[k * 4 + 1] = vt.rotation( 1, k ) / sc;
			cellRow[k * 4 + 2] = vt.rotation( 2, k ) / sc;
			cellRow[k * 4 + 3] = ww / sc;
		}
		putPs( "cellRow", cellRow, sizeof( cellRow ) );
		float zr[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		for ( int k = 0; k < 3; k++ ) {
			zr[k] = vt.rotation( k, 2 ) / sc;
			zr[3] -= vt.rotation( k, 2 ) * vt.translation[k] / sc;
		}
		putPs( "fogView", zr, 16 );
		putPsFloat( "fogDistScale", 1.0f / sc );
	}
	const bool isHdrTarget = !d.rayDepthKey && WwVkPresent::toneFrameColorKey() != 0;
	if ( const WwVkCellFrameGlobals * g = d.frameGlobals ) {
		putPsBool( "cellOn", g->cellOn );
		putPsBool( "cellInterior", g->cellInterior );
		putPsBool( "cellHasDir", g->cellHasDir );
		putPsBool( "cellHasDalc", g->cellHasDalc );
		putPsBool( "cellExtDalc", g->cellExtDalc );
		putPs( "cellDalc", g->cellDalc, sizeof( g->cellDalc ) );
		putPsBool( "cellIsOn", g->cellIsOn );
		putPsBool( "cellIsLinear", g->cellIsOn && isHdrTarget && wwCellHdrActive() && !( s.red & 1024 ) );
		putPsBool( "cellIsLutOn", g->cellIsLutOn );
		putPsBool( "cellIsVanCurve", g->cellIsVanCurve );
		putPsFloat( "cellIsExposure", g->cellIsExposure );
		putPsFloat( "cellIsE", g->cellIsE );
		putPsFloat( "cellIsAdapted", g->cellIsAdapted );
		putPs( "cellIsCine", g->cellIsCine, 12 );
		putPs( "cellIsTint", g->cellIsTint, 16 );
		putPsInt( "cellIsRed", g->cellIsRed );
		putPs( "cellIsWbD", g->cellIsWbD, 12 );
		putPsFloat( "cellSunScale", g->cellSunScale );
		putPsFloat( "cellSkyVis", g->cellSkyVis );
		putPsInt( "cellRed", g->cellRed );
		putPs( "cellLightPhys", g->cellLightPhys, 16 );
		putPs( "cellLightPhysB", g->cellLightPhysB, 16 );
		putPs( "cellDirTo", g->cellDirTo, 12 );
		putPs( "cellDirColor", g->cellDirColor, 12 );
		putPs( "cellCenter", g->cellCenter, 12 );
		putPsInt( "cellLightCount", g->cellLightCount );
		putPsBool( "cellClusterOn", g->cellClusterOn );
		if ( g->cellClusterOn ) {
			putPs( "cellClusterDims", g->cellClusterDims, 16 );
			putPs( "cellClusterOrigin", g->cellClusterOrigin, 8 );
			putPs( "cellClusterDepth", g->cellClusterDepth, 16 );
			putPs( "cellClusterLog", g->cellClusterLog, 8 );
			putPsInt( "cellClusterBase", g->cellClusterBase );
		}
		putPsBool( "cellShadowOn", g->cellShadowOn );
		putPsFloat( "cellShadowTexel", g->cellShadowTexel );
		putPsBool( "ussOn", g->ussOn );
		putPsBool( "ussCsmOn", g->ussCsmOn );
		putPsBool( "ussContactOn", g->ussContactOn );
		putPsBool( "ussCloudOn", g->ussCloudOn );
		putPsBool( "fogOn", g->fogOn );
		putPsFloat( "fogUnit", g->fogUnit );
		putPs( "fogK", g->fogK, sizeof( g->fogK ) );
		putPs( "fogSun", g->fogSun, 16 );
		putPs( "fogSunColour", g->fogSunColour, 16 );
		putPs( "fogNight", g->fogNight, 16 );
		putPsFloat( "fogNightHue", g->fogNightHue );
		const float invW = w > 0 ? 1.0f / float( w ) : 0.0f;
		const float invH = h > 0 ? 1.0f / float( h ) : 0.0f;
		const float vrect[4] = { 0.0f, 0.0f, invW, invH };
		putPs( "volRect", vrect, 16 );
		putPsBool( "volOn", g->volOn );
		putPsBool( "volFarClamp", g->volFarClamp );
		putPs( "volSlices", g->volSlices, 16 );
		putPs( "volFar", g->volFar, 16 );
		putPs( "volPack", g->volPack, 16 );
		putPs( "volPackDims", g->volPackDims, 16 );
		putPs( "volAirMed", g->volAirMed, 16 );
		putPs( "volAirLayer", g->volAirLayer, 16 );
		putPs( "volAirGround", g->volAirGround, 16 );
		putPsInt( "volAirFlags", g->volAirFlags );
		putPsInt( "volProbe", g->volProbe );
		putPsInt( "volFogBlend", g->volFogBlend );
		const float atApV[4] = { g->atApOn ? 1.0f : 0.0f, g->atApMaxKm, g->atApOn ? g->atApKmPerView : 0.0f,
			g->atApOn ? float( std::max( g->atApN, 1 ) ) : 1.0f };
		putPs( "atAp", atApV, 16 );
		putPs( "atApProj", g->atApProj, 16 );
		putPsFloat( "atApDouble", g->atApDouble );
	} else {
		putPsBool( "cellOn", true );
		putPsBool( "cellIsOn", isHdrTarget && wwCellHdrActive() );
		putPsBool( "cellIsLinear", isHdrTarget && wwCellHdrActive() && !( s.red & 1024 ) );
	}

	auto addSlot = [&]( const char * nm, int kind, std::uintptr_t sk, bool clamp = true, bool nearest = false, bool cmp = false ) {
		if ( !sk )
			return;
		WwVkPresent::WaterSlot sl;
		sl.name = nm;
		sl.kind = kind;
		sl.sharedKey = sk;
		sl.w = w;
		sl.h = h;
		const unsigned wr = clamp ? 0x812Fu : 0x2901u;
		sl.wrap[0] = sl.wrap[1] = sl.wrap[2] = wr;
		sl.magF = nearest ? 0x2600u : 0x2601u;
		sl.minF = nearest ? 0x2600u : 0x2601u;
		if ( cmp )
			sl.cmpMode = 0x884Eu;
		r.census.inputs.push_back( std::move( sl ) );
	};
	auto addBufSlot = [&]( const char * nm, std::uintptr_t bk ) {
		if ( !bk )
			return;
		WwVkPresent::WaterSlot sl;
		sl.name = nm;
		sl.kind = 5;
		sl.bufKey = bk;
		r.census.inputs.push_back( std::move( sl ) );
	};
	static const char * const noiseNames[3] = { "waterNoise0", "waterNoise1", "waterNoise2" };
	static const char * const momentNames[3] = { "waterMoment0", "waterMoment1", "waterMoment2" };
	const float noiseAniso = ( s.red & 128 ) ? 1.0f : 16.0f;
	for ( int k = 0; k < 3; k++ ) {
		if ( d.noiseTex[k] != 0u ) {
			WwVkPresent::WaterSlot sl;
			sl.name = noiseNames[k];
			sl.kind = 0;
			sl.directTexHandle = d.noiseTex[k];
			sl.aniso = noiseAniso;
			sl.magF = 0x2601u;
			sl.minF = 0x2703u;
			sl.wrap[0] = sl.wrap[1] = sl.wrap[2] = 0x2901u;
			r.census.inputs.push_back( std::move( sl ) );
		}
	}
	if ( reflOn || glintOn ) {
		// Wave 151A: native LEAN normal-variance RG32F mip chain (tx^2, ty^2) via DDSTexture16 + directTexUpload
		static QHash<QString, std::uint64_t> sMomentCache;
		static std::uint64_t sMomentGen = 0;
		const std::uint64_t curGen = WwVkPresent::directCacheGen();
		if ( sMomentGen != curGen ) {
			sMomentCache.clear();
			sMomentGen = curGen;
		}
		auto getMomentHandle = [&]( const QString & path ) -> std::uint64_t {
			const auto it = sMomentCache.constFind( path );
			if ( it != sMomentCache.constEnd() )
				return it.value();
			int mw = 1, mh = 1;
			std::vector<float> lvl0( 2, 0.0f );
			if ( !path.isEmpty() && scene->nifModel ) {
				QByteArray raw;
				if ( scene->nifModel->getResourceFile( raw, path, "textures/", ".dds" ) && !raw.isEmpty() ) {
					try {
						DDSTexture16 tex( reinterpret_cast<const unsigned char *>( raw.constData() ),
							std::size_t( raw.size() ), 0, true );
						const int tw = tex.getWidth(), th = tex.getHeight();
						if ( tw > 0 && th > 0 && tw <= 4096 && th <= 4096 ) {
							mw = tw;
							mh = th;
							lvl0.resize( std::size_t( mw ) * std::size_t( mh ) * 2 );
							for ( int y = 0; y < mh; y++ ) {
								for ( int x = 0; x < mw; x++ ) {
									const FloatVector4 c = FloatVector4::convertFloat16( tex.getPixelN( x, y, 0 ) );
									const float tx = c[0] * 2.0f - 1.0f;
									const float ty = c[1] * 2.0f - 1.0f;
									const std::size_t o = ( std::size_t( y ) * std::size_t( mw ) + std::size_t( x ) ) * 2;
									lvl0[o] = tx * tx;
									lvl0[o + 1] = ty * ty;
								}
							}
						}
					} catch ( ... ) {
					}
				}
			}
			std::vector<std::vector<float>> chain;
			chain.push_back( std::move( lvl0 ) );
			int cw = mw, ch = mh;
			while ( cw > 1 || ch > 1 ) {
				const int nw = std::max( cw / 2, 1 ), nh = std::max( ch / 2, 1 );
				const std::vector<float> & src = chain.back();
				std::vector<float> dst( std::size_t( nw ) * std::size_t( nh ) * 2, 0.0f );
				for ( int y = 0; y < nh; y++ ) {
					const int y0 = std::min( y * 2, ch - 1 ), y1 = std::min( y * 2 + 1, ch - 1 );
					for ( int x = 0; x < nw; x++ ) {
						const int x0 = std::min( x * 2, cw - 1 ), x1 = std::min( x * 2 + 1, cw - 1 );
						const std::size_t i00 = ( std::size_t( y0 ) * std::size_t( cw ) + std::size_t( x0 ) ) * 2;
						const std::size_t i10 = ( std::size_t( y0 ) * std::size_t( cw ) + std::size_t( x1 ) ) * 2;
						const std::size_t i01 = ( std::size_t( y1 ) * std::size_t( cw ) + std::size_t( x0 ) ) * 2;
						const std::size_t i11 = ( std::size_t( y1 ) * std::size_t( cw ) + std::size_t( x1 ) ) * 2;
						const std::size_t o = ( std::size_t( y ) * std::size_t( nw ) + std::size_t( x ) ) * 2;
						dst[o] = 0.25f * ( src[i00] + src[i10] + src[i01] + src[i11] );
						dst[o + 1] = 0.25f * ( src[i00 + 1] + src[i10 + 1] + src[i01 + 1] + src[i11 + 1] );
					}
				}
				chain.push_back( std::move( dst ) );
				cw = nw;
				ch = nh;
			}
			std::vector<WwVkPresent::DirectTexMip> mips( chain.size() );
			cw = mw; ch = mh;
			for ( std::size_t lv = 0; lv < chain.size(); lv++ ) {
				mips[lv].data = chain[lv].data();
				mips[lv].bytes = chain[lv].size() * sizeof( float );
				mips[lv].w = cw;
				mips[lv].h = ch;
				cw = std::max( cw / 2, 1 );
				ch = std::max( ch / 2, 1 );
			}
			std::uint64_t h64 = 0x574D4F4D151A0001ull;
			const QByteArray utf8 = path.toUtf8();
			for ( char chByte : utf8 ) {
				h64 ^= std::uint64_t( static_cast<unsigned char>( chByte ) );
				h64 *= 1099511628211ull;
			}
			std::string mWhy;
			const std::uint64_t handle = WwVkPresent::directTexUpload( h64, 103u /* VK_FORMAT_R32G32_SFLOAT */,
				mw, mh, int( mips.size() ), false, mips.data(), mips.size(), nullptr, false, mWhy );
			sMomentCache.insert( path, handle );
			return handle;
		};
		for ( int k = 0; k < 3; k++ ) {
			const std::uint64_t mh = getMomentHandle( b.noise[k] );
			if ( mh != 0u ) {
				WwVkPresent::WaterSlot sl;
				sl.name = momentNames[k];
				sl.kind = 0;
				sl.directTexHandle = mh;
				sl.aniso = noiseAniso;
				sl.magF = 0x2601u;
				sl.minF = 0x2703u;
				sl.wrap[0] = sl.wrap[1] = sl.wrap[2] = 0x2901u;
				r.census.inputs.push_back( std::move( sl ) );
			}
		}
	}
	if ( haveScene )
		addSlot( "waterScene", 0, refrColorKey, true, false );
	if ( haveDepth )
		addSlot( "waterDepth", 0, refrDepthKey, true, true );
	if ( d.ssrRawKey && d.ssrFinKey ) {
		const bool ssrOk = !dit->endless.contains( block )
			&& ( b.rec.ssr || wwLookOn( WwLook::WaterRefl ) || wwCellSsrWaterAll() );
		putPsBool( "waterSsrOn", ssrOk );
		addSlot( "waterSsrRaw", 0, d.ssrRawKey, true, false );
		addSlot( "waterSsrFin", 0, d.ssrFinKey, true, false );
	}
	{
		const WwCloudMap & cm = wwCloudMap();
		const std::uintptr_t cmKey = wwCloudMapNativeKey();
		const bool clouds = reflOn && cm.valid && cmKey != 0;
		const float cgeo[4] = { cm.centerX, cm.centerY, std::max( cm.halfExtent, 1.0f ), clouds ? 1.0f : 0.0f };
		const float cz[4] = { cm.band[WwCloudLow].baseZ, cm.band[WwCloudMid].baseZ, cm.band[WwCloudHigh].baseZ, 0.0f };
		const float ccov[4] = { cm.band[WwCloudLow].coverage, cm.band[WwCloudMid].coverage, cm.band[WwCloudHigh].coverage, 0.0f };
		putPs( "waterCloudGeo", cgeo, 16 );
		putPs( "waterCloudZ", cz, 16 );
		putPs( "waterCloudCov", ccov, 16 );
		putPs( "waterCloudTint", cm.band[WwCloudLow].tint, 12 );
		if ( clouds )
			addSlot( "waterCloudMap", 0, cmKey, true, false );
	}
	if ( const WwVkCellFrameGlobals * g = d.frameGlobals ) {
		addBufSlot( "cellLights", g->cellLightsBufKey );
		addBufSlot( "cellCluster", g->cellClusterBufKey );
		addBufSlot( "cellFarSlots", g->cellFarSlotsBufKey );
		addBufSlot( "cellFarRecs", g->cellFarRecsBufKey );
		addSlot( "cellShadow", 4, g->cellShadowCubeKey, true, false, true );
		addSlot( "csmMap", 2, g->csmMapKey, true, false, true );
		addSlot( "ussTerrMap", 0, g->ussTerrKey, true, false );
		addSlot( "ussContactMap", 0, g->ussContactKey, true, true );
		addSlot( "ussCloudMap", 0, g->ussCloudKey, true, false );
		addSlot( "atApTex", 1, g->atApKey, true, false );
		addSlot( "volTex", 1, g->volTexKey, true, false );
		addSlot( "volTile", 0, g->volTileKey, true, true );
		addSlot( "volAirTerr", 0, g->volAirTerrKey, true, false );
		addSlot( "volAirRainMap", 0, g->volAirRainKey, true, false );
		addSlot( "volAirNoise", 1, g->volAirNoiseKey, false, false );
	}
	WwWaterInfoNative wi;
	if ( wwCellWaterInfoNative( scene->nifModel, wi ) ) {
		putPsBool( "waterInfoOn", wi.ready );
		putPsBool( "waterFlowOn", wi.flowReady );
		putPsBool( "waterSkyOn", wi.skyOn );
		putPs( "waterInfoGrid", wi.infoGrid, sizeof( wi.infoGrid ) );
		putPs( "waterInfoLayout", wi.infoLayout, sizeof( wi.infoLayout ) );
		putPs( "waterFlowGrid", wi.flowGrid, sizeof( wi.flowGrid ) );
		putPs( "waterFlowLayout", wi.flowLayout, sizeof( wi.flowLayout ) );
		putPs( "waterSkyGrid", wi.skyGrid, sizeof( wi.skyGrid ) );
		putPs( "waterSkyLayout", wi.skyLayout, sizeof( wi.skyLayout ) );
		addSlot( "waterInfoIndex", 0, wi.infoIndexKey, true, true );
		addSlot( "waterInfoAtlas", 0, wi.infoAtlasKey, true, true );
		addSlot( "waterInfoBodies", 0, wi.infoBodiesKey, true, true );
		addSlot( "waterFlowIndex", 0, wi.flowIndexKey, true, true );
		addSlot( "waterFlowAtlas", 0, wi.flowAtlasKey, true, true );
		addSlot( "waterSkyIndex", 0, wi.skyIndexKey, true, true );
		addSlot( "waterSkyAtlas", 0, wi.skyAtlasKey, true, true );
	} else if ( wwCellWaterInfoBuilding( scene->nifModel ) ) {
		wwFarWaterHeldFlag.store( true, std::memory_order_relaxed );
	}
	WwOceanNative oc;
	if ( wwCellOceanNative( b.rec.windDirection[0], oc ) ) {
		putPsBool( "waterOceanOn", true );
		putPsInt( "waterOceanRed", oc.red );
		putPs( "waterOceanDisp", oc.disp, sizeof( oc.disp ) );
		putPs( "waterOceanInvL", oc.invL, sizeof( oc.invL ) );
		putPs( "waterOceanSet", oc.set, sizeof( oc.set ) );
		putPs( "waterOceanSetB", oc.setB, sizeof( oc.setB ) );
		putPs( "waterOceanWind", oc.wind, sizeof( oc.wind ) );
		putPs( "waterOceanPatch", oc.patch, sizeof( oc.patch ) );
		putPs( "waterOceanRip", oc.rip, sizeof( oc.rip ) );
		putPs( "waterOceanFlow", oc.flow, sizeof( oc.flow ) );
		putPs( "waterOceanFlowCorr", oc.flowCorr, sizeof( oc.flowCorr ) );
		addSlot( "waterOceanB", 2, oc.arrBKey, false, false );
		addSlot( "waterOceanC", 2, oc.arrCKey, false, false );
		addSlot( "waterOceanD", 2, oc.arrDKey, false, false );
	}
	const bool ok = WwVkPresent::waterRun( r, why );
	static int sWaterLog = 0;
	if ( !ok && ++sWaterLog <= 5 ) {
		std::fprintf( stderr, "vk water native FAIL: block=%d var=%d why=%s\n", block, r.variant, why.c_str() );
	} else if ( ok && sWaterLog == 0 ) {
		sWaterLog = 1;
		std::fprintf( stderr, "vk water native OK: var=%d scene=%d depth=%d sky=(%.2f,%.2f,%.2f) ocean=%d\n",
			r.variant, int( haveScene ), int( haveDepth ), double( waterSky[0] ), double( waterSky[1] ), double( waterSky[2] ),
			int( oc.arrBKey != 0 ) );
	}
	return ok;
}
