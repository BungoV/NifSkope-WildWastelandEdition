/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "cellview.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "features/gi/probeincr.h"
#include <QCryptographicHash>

#include "cellpick.h"
#include "cellrefs.h"
#include "features/far-lod/cellfarhide.h"	// lane GEOLOD1: the large refs' far rows
#include "features/far-lod/largeref.h"	// lane GEOLOD1
#include "cellclick.h"		// lane CELLVIEW2
#include "cellground.h"		// lane CELLVIEW2
#include "cellsplat.h"		// lane CELLVIEW4
#include "features/far-ground/landlodspec.h"	// lane LANDSPEC6: fixedWorld
#include "cellmodsource.h"	// lane LANDSPEC8: uGridsToLoad
#include "recx.h"	// lane WEATHERRECX1: the provider's name and the .recx roots (the Volumes hand fixes)
#include "cellidentity.h"	// lane CELLVIEW2
#include "cellactor.h"		// lane PLACED1
#include "gl/celllooks.h"	// lane GAPLOOK2: Actors outdoors, Weapon mod parts
#include "features/air/fakeair.h"	// lane MUSGI1: the game's fake fog / shaft cards
#include "cellworldanim.h"		// lane FXPARITY2: Animated objects
#include "cellweapon.h"		// lane MISS1 (GAPLOOK2)
#include "cellvertexalpha.h"	// lane TERRAINBLOCK1
#include "cellcable.h"		// lane CABLES1
#include "celldecal.h"		// lane PLACED1
#include "celldecalangle.h"	// lane DECALANGLE2
#include "esmdata.h"
#include "esmfile.hpp"		// lane LEFTOVERS1: light-plugin form IDs back to their file
#include "features/weather/esmweather.h"		// the fog packing
#include "features/far-lod/lodgen.h"
#include "nativeemit.h"
#include "features/gi/probeplace.h"		// lane PRTPPLACE
#include "features/gi/rttraceset.h"		// lane AIRPERF1 r4: a streamed cell's soup for the ray-traced GI
#include "features/gi/rttracesetrule.h"	// lane AIRPERF1 r5: the soup's frame
#include "features/gi/probebake.h"		// lane PRTPBAKE
#include "features/gi/pgiwrite.h"
#include "features/gi/probegi.h"
#include "features/gi/probealbedo.h"
#include "features/gi/probefar.h"		// the far soup beyond the loaded block
#include "features/shared/cellpasstime.h"	// private bytes at each stage
#include "features/gi/proberelight.h"	// the relight from recorded operators (CPU + GPU)
#include "celldoorlive.h"	// one live door
#include "features/far-lod/farlight.h"		// distant light from the surfels
#include "cellmodelahead.h"	// models parsed on worker threads
#include "cellmesh.h"		// the welded geometry beside the document
#include "features/far-lod/cellfarlod.h"		// the far field around the block
#include "features/far-lod/lodinative.h"		// lane FIX1101A lodch: the far LOD's baked AO / sky switches (liveFarKey)
#include "features/far-lod/lodpreview.h"	// lane PERFLOAD1 P8: the forced level is part of liveFarKey
#include "cellmodpick.h"
#include "cellspeed.h"		// stage timers (WW_CELL_SPEED_DUMP)
#include "wwloadwatch.h"	// lane PERFLOAD1 P6: the views parked around the live far rebuild
#include "features/ao/cellaodecal.h"		// baked AO decals under big movable statics
#include "cellstream.h"		// the cells round the camera
#include "cellspawn.h"		// where the camera starts
#include "cellcambounds.h"	// lane CAMGATE1: the block and the ground the camera is judged against

#include <limits>

#include "model/nifmodel.h"
#include "spells/blocks.h"
#include "gl/celllights.h"
#include "io/nifxfile.h"	// lane NIFXLIGHT1: a model's .nifx path
#include "features/lights/cellnifxlights.h"	// lane NIFXLIGHT3: the .nifx path rule, kept live by src/gl/celllights.cpp
#include "features/lights/lightphys.h"	// lane MUSGI1 round 4: the vanilla curve's flux for the lamp scale
#include "features/exposure/physunits.h"	// lane PHYSUNITS1: lamps in lumens
#include "features/shadows/sunshadow.h"	// lane LIVESET1: wwSunShadowForget
#include "features/gi/cellprobeview.h"
#include "gl/lookdevstage.h"	// lane SKYTOP1: the cell's load order feeds the weather
#include "features/gi/cellvolumeview.h"	// lane VOLFIT1
#include "features/gi/probevolumes.h"	// lane VOLFIT1: the Space stage
#include "features/air/airzone.h"	// lane AIRZONE1: the hand-placed volumes' files (the cells, the GI merge, the converter)
#include "features/sky/skyplacerun.h"	// lane INTSKY1: the sun's place for the open cell
#include "features/air/cellairzone.h"	// lane AIRZONE1: the Air zones row
#include "features/gi/probevolumesgi.h"	// lane VOLFIT1: its rooms as the GI's volumes
#include "features/lights/cellfxlit.h"
#include "features/post/celllensflare.h"
#include "features/ao/cellaodecalgl.h"
#include "features/water/cellwater.h"
#include "features/water/cellwaterinfo.h"
#include "features/near/cellcull.h"	// the per-placement culling runs
#include "features/near/cellobjfade.h"	// the runs' fade class
#include "features/near/cellprevisrule.h"	// lane PERFFIX4: the tome's staleness
#include "features/near/cellpcmbload.h"	// lane PCMB1: the precombined meshes
#include "gl/glproperty.h"	// lane FIXPACK1: the renderer's .pbrm resolve (pbrmResolveForMaterial)
#include "gl/cellgrass.h"
#include "features/post/cellpost.h"
#include "features/water/esmwater.h"
#include "gamemanager.h"	// the imagespace LUT

#include <QBuffer>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>
#include <QSettings>
#include <QTextStream>

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <cmath>
#include <cstring>
#include <vector>

/* lane VOLFIT1: feeds the GI result's volume set (lane PERF1's ProbeGiResult::volumes) when this build's GI has one;
 * before that merge the second overload is chosen and nothing is fed. */
template <class R>
static auto wwVolumesIntoGi( R & r, const ProbeVolumesGi & g, int ) -> decltype( (void) r.volumes, bool() )
{
	probeVolumesGiFill( g, r.volumes );
	// the room-grid rooms the Space stage did not keep (ids after Space's) keep the stand-in's boxes and openings
	const int nSpace = int( g.rooms.size() );
	const GiVolumeSet st = giVolumesFromRooms( r.rooms );
	for ( const GiVolumeShape & s : st.shapes )
		if ( s.room > nSpace )
			r.volumes.shapes.push_back( s );
	for ( const GiThreshold & t : st.thresholds )
		if ( t.rooms[0] > nSpace || t.rooms[1] > nSpace )
			r.volumes.thresholds.push_back( t );
	return true;
}
template <class R>
static bool wwVolumesIntoGi( R &, const ProbeVolumesGi &, long )
{
	return false;
}

/* lane AIRZONE1: the cells this document shows, for the hand-placed volumes' files (src/features/air/airzone.h): an interior its one
 * cell, an exterior the loaded block; each by its CELL record's defining plugin and local id (the .recx "cell" key, as
 * LIGHTS5's recxKey names a light), the worldspace and grid beside it. A streamed chunk (no document) publishes nothing. */
static void cellAirZonePublish( const NifModel * nif, const EsmWorld & world, const CellSceneSpec & spec )
{
	if ( !nif )
		return;
	QStringList plugins;
	for ( const QString & pl : world.pluginList().split( QLatin1Char( ',' ), Qt::SkipEmptyParts ) )
		plugins << pl.trimmed();
	auto keyOf = [&]( quint32 f, QString & plugin, quint32 & local ) {
		const quint32 idx = world.plugin() ? world.plugin()->getFormIDFile( f ) : ( f >> 24 );
		plugin = idx < quint32( plugins.size() ) ? QFileInfo( plugins.at( int( idx ) ) ).fileName() : QString();
		local = ESMFile::getFormIDLocal( f );
	};
	std::vector<AirZoneCell> cells;
	if ( spec.interior ) {
		AirZoneCell c;
		c.interior = true;
		c.edid = world.interior().edid;
		if ( world.interior().cellForm )
			keyOf( world.interior().cellForm, c.plugin, c.localId );
		cells.push_back( c );
	} else {
		QString wp;
		quint32 wl = 0;
		if ( world.worldspace() )
			keyOf( world.worldspace(), wp, wl );
		const int h = ( std::max( spec.n, 1 ) - 1 ) / 2;
		for ( int y = spec.cy - h; y <= spec.cy + h; y++ )
			for ( int x = spec.cx - h; x <= spec.cx + h; x++ ) {
				AirZoneCell c;
				c.interior = false;
				c.gx = x;
				c.gy = y;
				c.worldPlugin = wp;
				c.worldLocalId = wl;
				c.worldEdid = world.worldspaceEdid();
				const quint32 f = world.cellForm( x, y );
				if ( f )
					keyOf( f, c.plugin, c.localId );
				cells.push_back( c );
			}
	}
	wwAirZoneCellsPublish( nif, cells, plugins, EsmWeather::gameDataDir() );
}

namespace
{

/* Per-document guard rails: a 5x5 downtown block welds to ~10.1M vertices, so the cap sits just
 * above that and a larger load order is refused in words instead of built. */
constexpr qint64 CELL_MAX_TOTAL_VERTS = 12000000;
constexpr qint64 CELL_MAX_SHAPES = 16384;
//! BSTriShape counts vertices in a u16, and its triangles index them the same way.
constexpr int MAX_SHAPE_VERTS = 65000;

//! Full precision, 28 bytes a vertex: these vertices are in BLOCK space, tens of thousands of
//! units out, which a half float cannot hold.
constexpr std::uint64_t CELL_VERTEX_DESC = 0x0041B00000650407ULL;

constexpr float CELL_UNITS = 4096.0f;       //!< one exterior cell, game units
constexpr int LAND_GRID = 33;               //!< LAND heights per side

/* 32-bit: a bucket welds every shape of one material across the block and can pass 65,536 vertices;
 * the writer cuts each bucket into <= MAX_SHAPE_VERTS shapes and remaps to 16 bits per shape. */
struct BucketTri
{
	quint32 v[3];
	quint32 operator[]( int k ) const { return v[k]; }
};

struct OutVert
{
	Vector3 pos, nrm, tan, bit;
	Vector2 uv;
	/* chan[3] is the splat weight: the layer's VTXT opacity at this corner, interpolated by the
	 * rasterizer like the engine's bilinear blend; 1.0 everywhere else. */
	float chan[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
};

struct Bucket
{
	QString name;
	QString matString;          //!< a `.bgsm`/`.bgem`, or a diffuse texture path
	QString normalTex, specTex; //!< only used when matString is a texture
	QString groundSpec;         //!< lane DUNESAND2: a ground shape's TX07 even under the nospec red (live set)
	/*! A material was named but nothing resolved from it: drawn neutral grey and counted;
	 *  magenta stays reserved for a genuinely missing file. */
	bool matUnreadable = false;
	bool hasAlpha = false;
	quint8 alphaThreshold = 128;
	/*! A blended-ground pass: vertex alpha is the pass's share of the engine's weighted sum (the base
	 *  opaque and scaled by it, a layer added at it with SRC_ALPHA, ONE). */
	bool landSplat = false;
	/*! Glass: a blended source (NiAlphaProperty bit 0, a material's bAlphaBlend) blends at fAlpha. */
	bool blend = false;
	float alpha = 1.0f;
	/* A BGEM shape: drawn through a BSEffectShaderProperty naming the BGEM with the source's flags,
	 * so the material's palette alpha and vertex alpha apply as in game. Empty otherwise. */
	QString effectMat;
	quint32 effSF1 = 0, effSF2 = 0;
	/* An effect property with no BGEM (the Vault's ground steam), the source
	 * block serialized and written back whole, with the source's NiAlphaProperty flags. */
	QByteArray effectBlock;
	quint16 effAlphaFlags = 0;
	/* A Refraction-flagged lighting shape: written back with Shader Flags 1 bit 15 and its strength,
	 * so the refraction preview bends what lies behind it. */
	bool refract = false;
	float refractStrength = 0.0f;
	bool emits = false;
	float emissiveScale = 1.0f;
	bool withColour = false;
	/* One placement's billboard shapes, under their own NiBillboardNode at bbPos/bbScale with vertices
	 * in the node's frame, so they turn to the camera; welded flat they would lie edge-on. */
	bool billboard = false;
	Vector3 bbPos;
	float bbScale = 1.0f;
	int bbMode = 0;
	//! One placement's lit effect shapes; the placed model's serial in src/features/lights/cellfxlit.h, -1 = none.
	int fxLit = -1;
	quint32 xemi = 0;   // lane LIGHTS2 (XEMI1): the placement's emittance colour, 0x01RRGGBB (bit 24 = set), 0 = none
	bool decal = false;   // lane PLACED1: a placed decal's pieces (src/celldecal.h): Decal flag, no depth write
	bool decalAngle = false;   // lane DECALANGLE: its vertex alpha is dot(N, D); the shader runs the angle rule
	bool decalMapped = false;  // lane DECALANGLE2: its vertex rgb is D; the rule reads the drawn normal
	quint32 decalSF1 = 0;   // lane GAPFIX1: a lighting source's own Decal / Dynamic_Decal bits (the model's flags), kept
	QString heightTex;      // a placed decal's TX04 height map (texture slot 2; no glow on decals)
	float pomScale = 0.0f;  // its DODT parallax scale and passes
	int pomPasses = 0;
	/* a water surface of one WATR record (the cell's plane or a placed water mesh); its shapes are
	 * registered with src/features/water/cellwater.h, which draws them the game's way while the Cell lights row is on. */
	bool water = false;
	WwWaterRecord waterRec;
	bool grass = false;   // blades of the game's grass (src/gl/cellgrass.h): the fade applies
	float grassWave = 0.0f;   // its GRAS wave period (one bucket per grass type), the wind's phase
	bool grassNoFade = false;   // lane CABLES1: a swaying cable: the grass wind, never the grass fade
	bool noSpecLobe = false;    // MODULES1 R6-4: a cable: no material names a specular lobe, so none is drawn
	bool treeWind = false;      // lane WINDTREE1: one placement's Tree_Anim shapes (gl/celltreewind.h)
	float treeWindK[10] = { 0.0f, 0.0f, 0.0f, 0.0f, 3.4e38f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f };   // its constants (WwTreeWindK's order)
	std::vector<OutVert> verts;
	std::vector<BucketTri> tris;   // 32-bit: a bucket welds far more than 65,536 vertices
	//! Where each placed shape's triangles start in `tris` (the culling runs, src/features/near/cellcull.h)
	std::vector<quint32> runStart;
	//! The placed reference of each run (parallel to `runStart`; 0 = none)
	std::vector<quint32> runRef;
	//! lane OBJFADE1: each run's placement bound (the whole model, placed; the vertices' space) and fade class
	struct RunFade { Vector3 c; float r = 0.0f; quint8 type = 0; };
	std::vector<RunFade> runFade;
	//! lane CELLSTREAM1: the shapes' own vertex lists, cut on the worker so the writer only copies them out
	struct Part { std::vector<OutVert> pv; std::vector<Triangle> pt; size_t p0 = 0, p1 = 0; };
	std::vector<Part> parts;
	size_t nVerts = 0, nTris = 0;   //!< the welded counts once `parts` holds them
};

/*! Only a `.bgsm` can go in the lighting shader property's Name: a `.bgem` is an effect material
 *  that does not read as a ShaderMaterial (its base map arrives via effectTex0 instead). */
bool isMaterialFile( const QString & s )
{
	return s.endsWith( QStringLiteral( ".bgsm" ), Qt::CaseInsensitive );
}

//! Separators only -- see the note in src/features/far-lod/lodinative.cpp: prepending
//! `materials\` is what BREAKS an absolute build-machine path.
QString materialNameFor( const QString & s )
{
	QString p = s;
	p.replace( QChar( '/' ), QChar( '\\' ) );
	return p;
}

/*! A deterministic color for an overlay key: FNV-1a over the key's bytes onto a fixed hue wheel,
 *  so a layer has the same color in every run; near-black and near-white are avoided. */
void overlayColour( quint64 key, float rgb[3] )
{
	quint64 h = 1469598103934665603ULL;
	for ( int i = 0; i < 8; i++ ) {
		h ^= ( key >> ( i * 8 ) ) & 0xFF;
		h *= 1099511628211ULL;
	}
	const float hue = float( h % 360ULL );
	const float sat = 0.55f + float( ( h >> 16 ) % 30ULL ) / 100.0f;   // 0.55..0.84
	const float val = 0.60f + float( ( h >> 32 ) % 30ULL ) / 100.0f;   // 0.60..0.89
	const float c = val * sat;
	const float hp = hue / 60.0f;
	const float x = c * ( 1.0f - std::fabs( std::fmod( hp, 2.0f ) - 1.0f ) );
	float r = 0, g = 0, b = 0;
	switch ( int( hp ) % 6 ) {
	case 0: r = c; g = x; break;
	case 1: r = x; g = c; break;
	case 2: g = c; b = x; break;
	case 3: g = x; b = c; break;
	case 4: r = x; b = c; break;
	default: r = c; b = x; break;
	}
	const float m = val - c;
	rgb[0] = r + m;
	rgb[1] = g + m;
	rgb[2] = b + m;
}

/* Reserved overlay keys have fixed colors off the wheel. overlayKeyColour() is the only color source
 * for both the draw and the legend, so the printed rgb equals the drawn one. NOLOD is expected;
 * ORPHAN (a base with a LOD model but no group) is a defect, drawn loud red. */
static const quint64 OVERLAY_KEY_NOLOD  = 0xFFFFFFFFFFULL;   //!< no LOD model on the base: correct, expected
static const quint64 OVERLAY_KEY_ORPHAN = 0xFFFFFFFFFEULL;   //!< HAS a LOD model, no group: a defect
static const quint64 OVERLAY_KEY_NONE   = 0xFFFFFFFFFDULL;   //!< the overlay has nothing to say about this placement

//! The ONE colour source for the overlay: sentinels fixed, everything else the wheel.
void overlayKeyColour( quint64 key, float rgb[3] )
{
	switch ( key ) {
	case OVERLAY_KEY_NOLOD:
		rgb[0] = rgb[1] = rgb[2] = 0.35f;                       // neutral grey
		return;
	case OVERLAY_KEY_ORPHAN:
		rgb[0] = 0.95f; rgb[1] = 0.10f; rgb[2] = 0.10f;         // red: look at me
		return;
	case OVERLAY_KEY_NONE:
		rgb[0] = rgb[1] = rgb[2] = 0.35f;
		return;
	default:
		overlayColour( key, rgb );
		return;
	}
}

//! The legend's word for a sentinel; empty for a real key (the caller names those).
QString overlayKeyLabel( quint64 key )
{
	switch ( key ) {
	case OVERLAY_KEY_NOLOD:  return QStringLiteral( "no LOD model on the base (correct)" );
	case OVERLAY_KEY_ORPHAN: return QStringLiteral( "has a LOD model but no group (a defect)" );
	case OVERLAY_KEY_NONE:   return QStringLiteral( "unknown" );
	}
	return QString();
}

//! The markers the CK hides behind its own marker toggle. Matched on the model
//! path, because that is the only thing every marker base has in common.
bool isMarkerModel( const QString & model )
{
	const QString m = model.toLower();
	// the black plane lives in the markers folder but is no marker: the game draws it
	if ( m.endsWith( QLatin1String( "\\blackplane01.nif" ) ) )
		return false;
	return m.contains( QLatin1String( "\\marker" ) )
		|| m.contains( QLatin1String( "marker_" ) )
		|| m.endsWith( QLatin1String( "markerx.nif" ) )
		/* At the meshes root there is no backslash, so markers there need their own test. */
		|| m.startsWith( QLatin1String( "marker" ) )
		|| m.contains( QLatin1String( "\\editor\\" ) );
}

//! Hands one welded shape's arrays to src/cellmesh.h instead of writing rows into the document;
//! the values match what the rows would hold. `lo`/`hi` come back for the bounding sphere.
void cellMeshEmit( NifModel * nif, const QModelIndex & iShape, const std::vector<OutVert> & pv,
	const std::vector<Triangle> & pt, bool withColour, Vector3 & lo, Vector3 & hi )
{
	QSharedPointer<CellMesh> m( new CellMesh );
	const int nv = int( pv.size() );
	m->withColour = withColour;
	m->verts.resize( nv );
	m->norms.resize( nv );
	m->tangents.resize( nv );
	m->bitangents.resize( nv );
	m->coords.resize( nv );
	m->colors.fill( Color4( 0.0f, 0.0f, 0.0f, 1.0f ), nv );
	for ( int v = 0; v < nv; v++ ) {
		const OutVert & o = pv[size_t( v )];
		m->verts[v] = o.pos;
		m->norms[v] = o.nrm;
		m->tangents[v] = o.tan;
		m->bitangents[v] = o.bit;
		m->coords[v] = o.uv;
		if ( withColour )
			m->colors[v] = ByteColor4( FloatVector4( o.chan[0], o.chan[1], o.chan[2], o.chan[3] ) );
		for ( int k = 0; k < 3; k++ ) {
			lo[k] = qMin( lo[k], o.pos[k] );
			hi[k] = qMax( hi[k], o.pos[k] );
		}
	}
	m->triangles.reserve( int( pt.size() ) );
	for ( const Triangle & t : pt )
		m->triangles.append( t );
	cellMeshPut( nif, iShape, m );
}

// lane CELLSTREAM1: while a streamed cell is written, its blocks come from the streamer (freed ones first)
static CellBlockSource * g_cellBlockSource = nullptr;
static CellChunk * g_cellChunkEmit = nullptr;
// lane CELLSTREAM1: where one bucket's main-thread time goes (remap, take, runs, shape, mesh, material)
double g_emitSecMs[6] = {};
static QElapsedTimer g_emitLap;
static void emitLap( int k ) { g_emitSecMs[k] += double( g_emitLap.nsecsElapsed() ) * 1.0e-6; g_emitLap.restart(); }
static QModelIndex cellNewBlock( NifModel * nif, const QString & type )
{
	const qint64 t0 = g_emitLap.nsecsElapsed();
	QModelIndex r = g_cellBlockSource ? g_cellBlockSource->take( nif, type ) : nif->insertNiBlock( type );
	g_emitSecMs[1] += double( g_emitLap.nsecsElapsed() - t0 ) * 1.0e-6;
	return r;
}

//! A bucket cut into shapes of at most MAX_SHAPE_VERTS, on TRIANGLE boundaries, so no triangle points across a cut.
static void splitBucket( const Bucket & b, std::vector<Bucket::Part> & out )
{
	size_t first = 0;
	while ( first < b.tris.size() ) {
		Bucket::Part P;
		P.p0 = first;
		QHash<int, quint16> remap;
		size_t i = first;
		for ( ; i < b.tris.size(); i++ ) {
			if ( P.pv.size() + 3 > size_t( MAX_SHAPE_VERTS ) )
				break;
			const BucketTri & t = b.tris[i];
			quint16 idx[3];
			for ( int k = 0; k < 3; k++ ) {
				const int src = int( t[k] );
				auto it = remap.constFind( src );
				if ( it != remap.constEnd() ) {
					idx[k] = it.value();
				} else {
					idx[k] = quint16( P.pv.size() );
					remap.insert( src, idx[k] );
					P.pv.push_back( b.verts[size_t( src )] );
				}
			}
			P.pt.push_back( Triangle( idx[0], idx[1], idx[2] ) );
		}
		first = i;
		P.p1 = i;
		const bool empty = P.pv.empty() || P.pt.empty();
		out.push_back( std::move( P ) );
		if ( empty )
			break;
	}
}

//! Write one bucket as one or more BSTriShapes under `iRoot`. Splits at
//! MAX_SHAPE_VERTS on TRIANGLE boundaries, so no triangle points across a cut.
bool emitBucket( NifModel * nif, const QModelIndex & iRoot, const Bucket & b,
	const Vector3 & origin, qint64 & shapesOut, qint64 & vertsOut, qint64 & trisOut,
	QString * error )
{
	auto fail = [error]( const QString & m ) {
		if ( error )
			*error = m;
		return false;
	};
	if ( b.parts.empty() && ( b.verts.empty() || b.tris.empty() ) )
		return true;

	BSVertexDesc desc( CELL_VERTEX_DESC );
	if ( b.withColour ) {
		desc.SetFlag( VertexFlags::VF_COLORS );
		desc.ResetAttributeOffsets( 130 );
	}
	const std::uint64_t vertexDesc = desc.Value();
	const int stride = int( desc.GetVertexSize() );
	for ( double & d : g_emitSecMs )
		d = 0.0;
	g_emitLap.start();

	std::vector<Bucket::Part> local;
	const std::vector<Bucket::Part> * parts = &b.parts;
	if ( b.parts.empty() ) {
		splitBucket( b, local );
		parts = &local;
	}
	emitLap( 0 );
	int part = 0;
	for ( const Bucket::Part & P : *parts ) {
		const std::vector<OutVert> & pv = P.pv;
		const std::vector<Triangle> & pt = P.pt;
		const size_t p0 = P.p0;   // this part's first bucket triangle
		const size_t i = P.p1;
		part++;
		if ( pv.empty() || pt.empty() )
			break;

		shapesOut++;
		vertsOut += qint64( pv.size() );
		trisOut += qint64( pt.size() );
		if ( shapesOut > CELL_MAX_SHAPES )
			return fail( QString( "this block needs more than %1 shapes; ask for a "
				"smaller block size" ).arg( CELL_MAX_SHAPES ) );
		if ( vertsOut > CELL_MAX_TOTAL_VERTS )
			return fail( QString( "this block needs more than %L1 vertices welded; ask "
				"for a smaller block size (a 3x3 downtown block is about 4.2M)" )
				.arg( CELL_MAX_TOTAL_VERTS ) );

		QModelIndex iShape = cellNewBlock( nif, QStringLiteral( "BSTriShape" ) );
		if ( b.fxLit >= 0 && g_cellChunkEmit )   // a local serial, registered by the streamer
			g_cellChunkEmit->fxShapes.emplace_back( nif->getBlockNumber( iShape ), b.fxLit );
		else if ( b.fxLit >= 0 )   // the renderer asks for this shape's four lights by block
			wwCellFxLitShape( nif, nif->getBlockNumber( iShape ), b.fxLit );
		if ( b.xemi && g_cellChunkEmit )   // the renderer asks for the colour by block
			g_cellChunkEmit->xemiShapes.emplace_back( nif->getBlockNumber( iShape ), b.xemi );
		else if ( b.xemi )
			wwCellXemiShape( nif, nif->getBlockNumber( iShape ), b.xemi );
		emitLap( 5 );   // the shape's take (counted in 1) plus the fx registration
		if ( !b.billboard && !b.runStart.empty() ) {   // the part's culling runs, spheres in its own space
			std::vector<WwCullRun> runs;
			auto rb = std::upper_bound( b.runStart.begin(), b.runStart.end(), quint32( p0 ) );
			size_t s0 = p0;
			while ( s0 < i ) {
				size_t s1 = i;
				if ( rb != b.runStart.end() && size_t( *rb ) < i )
					s1 = size_t( *rb++ );
				if ( s1 <= s0 )
					continue;
				Vector3 rlo( 3.4e38f, 3.4e38f, 3.4e38f ), rhi( -3.4e38f, -3.4e38f, -3.4e38f );
				for ( size_t t = s0 - p0; t < s1 - p0; t++ )
					for ( unsigned int k = 0; k < 3; k++ ) {
						const Vector3 & q = pv[pt[t][k]].pos;
						for ( int a = 0; a < 3; a++ ) {
							rlo[a] = qMin( rlo[a], q[a] );
							rhi[a] = qMax( rhi[a], q[a] );
						}
					}
				WwCullRun r;
				r.first = std::uint32_t( s0 - p0 );
				r.count = std::uint32_t( s1 - s0 );
				{	// the run's placed reference, for the previs tome's visible set
					const auto rr = std::upper_bound( b.runStart.begin(), b.runStart.end(), quint32( s0 ) );
					const size_t ri = size_t( rr - b.runStart.begin() );
					if ( ri > 0 && ri - 1 < b.runRef.size() )
						r.ref = b.runRef[ri - 1];
					if ( ri > 0 && ri - 1 < b.runFade.size() ) {	// lane OBJFADE1
						r.fadeCenter = b.runFade[ri - 1].c;
						r.fadeRadius = b.runFade[ri - 1].r;
						r.fadeType = b.runFade[ri - 1].type;
					}
				}
				r.center = ( rlo + rhi ) / 2.0f;
				for ( size_t t = s0 - p0; t < s1 - p0; t++ )
					for ( unsigned int k = 0; k < 3; k++ )
						r.radius = qMax( r.radius, ( pv[pt[t][k]].pos - r.center ).length() );
				r.radius *= 1.001f;
				runs.push_back( r );
				s0 = s1;
			}
			if ( b.decalSF1 && !b.decal )	// lane DECALS1: the game's decal LOD fade, per placement (gl/cellcull.h)
				wwCellDecalFadeShape( nif, nif->getBlockNumber( iShape ), runs );
			wwCellCullShape( nif, nif->getBlockNumber( iShape ), std::move( runs ) );
		}
		emitLap( 2 );
		if ( b.decalAngle )   // lane DECALANGLE: the renderer runs the game's angle rule per pixel on this shape
			wwCellDecalAngleShape( nif, nif->getBlockNumber( iShape ), b.decalMapped );
		if ( b.decal && !b.heightTex.isEmpty() )   // lane DECALS1: the renderer runs the decal parallax on this shape
			wwCellDecalPomShape( nif, nif->getBlockNumber( iShape ), b.pomScale, b.pomPasses );
		if ( b.water )        // the renderer draws this shape with the game's water terms
			wwCellWaterShape( nif, nif->getBlockNumber( iShape ), b.waterRec );
		if ( b.landSplat )    // the renderer tells the shader the alpha is a share
			wwCellLandShape( nif, nif->getBlockNumber( iShape ) );
		if ( !b.groundSpec.isEmpty() )
			wwCellGroundSpecShape( nif, nif->getBlockNumber( iShape ), b.groundSpec );
		if ( b.grass )        // the renderer fades this shape the game's grass way
			wwCellGrassShape( nif, nif->getBlockNumber( iShape ), b.grassWave, !b.grassNoFade );
		if ( b.treeWind )     // lane WINDTREE1: the renderer sways it in the weather's wind
			wwCellTreeWindShape( nif, nif->getBlockNumber( iShape ), b.treeWindK );
		nif->set<QString>( iShape, "Name", part > 1
			? QString( "%1 #%2" ).arg( b.name ).arg( part ) : b.name );
		nif->set<quint32>( iShape, "Flags", 14 );
		nif->set<float>( iShape, "Scale", 1.0f );
		nif->set<Vector3>( iShape, "Translation", origin );
		nif->set<BSVertexDesc>( iShape, "Vertex Desc", vertexDesc );
		nif->set<quint32>( iShape, "Num Vertices", quint32( pv.size() ) );
		nif->set<quint32>( iShape, "Num Triangles", quint32( pt.size() ) );
		nif->set<quint32>( iShape, "Data Size",
			quint32( qint64( pv.size() ) * stride + qint64( pt.size() ) * 6 ) );

		emitLap( 3 );
		nif->setState( BaseModel::Processing );
		QModelIndex iVertexData = nif->getIndex( iShape, "Vertex Data" );
		const bool sideMesh = cellMeshOn();   // the rows stay unwritten, the arrays go beside the document
		if ( !sideMesh )
			nif->updateArraySize( iVertexData );
		Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f ), hi( -3.4e38f, -3.4e38f, -3.4e38f );
		if ( sideMesh )
			cellMeshEmit( nif, iShape, pv, pt, b.withColour, lo, hi );
		for ( size_t v = 0; !sideMesh && v < pv.size(); v++ ) {
			QModelIndex row = nif->index( int( v ), 0, iVertexData );
			const OutVert & o = pv[v];
			nif->set<Vector3>( row, "Vertex", o.pos );
			nif->set<HalfVector2>( row, "UV", HalfVector2( o.uv ) );
			nif->set<ByteVector3>( row, "Normal", ByteVector3( o.nrm ) );
			nif->set<ByteVector3>( row, "Tangent", ByteVector3( o.tan ) );
			// a zero bitangent is a NaN in the shader's basis and renders BLACK
			nif->set<float>( row, "Bitangent X", o.bit[0] );
			nif->set<float>( row, "Bitangent Y", o.bit[1] );
			nif->set<float>( row, "Bitangent Z", o.bit[2] );
			if ( b.withColour )
				nif->set<ByteColor4>( row, "Vertex Colors",
					ByteColor4( FloatVector4( o.chan[0], o.chan[1], o.chan[2], o.chan[3] ) ) );
			for ( int k = 0; k < 3; k++ ) {
				lo[k] = qMin( lo[k], o.pos[k] );
				hi[k] = qMax( hi[k], o.pos[k] );
			}
		}
		if ( !sideMesh ) {
			QModelIndex iTriangles = nif->getIndex( iShape, "Triangles" );
			nif->updateArraySize( iTriangles );
			QVector<Triangle> qt;
			qt.reserve( int( pt.size() ) );
			for ( const Triangle & t : pt )
				qt.append( t );
			nif->setArray<Triangle>( iTriangles, qt );
		}
		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			const Vector3 c = ( lo + hi ) / 2.0f;
			const Vector3 h = ( hi - lo ) / 2.0f;
			nif->set<Vector3>( iBound, "Center", c );
			nif->set<float>( iBound, "Radius", h.length() );
		}
		nif->restoreState();
		emitLap( 4 );

		/* The same block pair and ten slots the chunk builder and native LOD scene write, with the BGSM in
		 * the shader's Name so the renderer resolves it as it does for a `.BTO` shape. */
		if ( !b.effectMat.isEmpty() || !b.effectBlock.isEmpty() ) {
			QModelIndex iShader = cellNewBlock( nif, QStringLiteral( "BSEffectShaderProperty" ) );
			if ( !b.effectBlock.isEmpty() ) {
				// the source property whole; its controller (UV scroll) is not welded
				QByteArray eb = b.effectBlock;
				QBuffer buf( &eb );
				if ( buf.open( QIODevice::ReadOnly ) )
					nif->loadIndex( buf, iShader );
				nif->setLink( iShader, "Controller", -1 );
			} else {
				nif->set<QString>( iShader, "Name", materialNameFor( b.effectMat ) );
				nif->set<QString>( iShader, "Source Texture", b.matString );
			}
			nif->set<quint32>( iShader, "Shader Flags 1", b.effSF1 );
			// Vertex_Colors only when this shape really carries them
			nif->set<quint32>( iShader, "Shader Flags 2", b.withColour ? b.effSF2 : ( b.effSF2 & ~0x20U ) );
			nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );
			if ( b.hasAlpha ) {
				QModelIndex iAlpha = cellNewBlock( nif, QStringLiteral( "NiAlphaProperty" ) );
				nif->set<int>( iAlpha, "Flags", b.effAlphaFlags ? int( b.effAlphaFlags ) : b.alphaThreshold ? 4844 : 4333 );
				nif->set<int>( iAlpha, "Threshold", int( b.alphaThreshold ) );
				nif->setLink( iShape, "Alpha Property", nif->getBlockNumber( iAlpha ) );
			}
			addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );
			emitLap( 5 );
			continue;
		}
		QModelIndex iShader = cellNewBlock( nif, QStringLiteral( "BSLightingShaderProperty" ) );
		nif->set<quint32>( iShader, "Shader Type", 0 );
		/* A Refraction bucket keeps Shader Flags 1 bit 15 and its strength, so the refraction preview bends
		 * the scene behind it instead of showing a solid swirled disk. */
		nif->set<quint32>( iShader, "Shader Flags 1",
			( b.emits ? 2151677953U : ( 2151677953U & ~0x400000U ) ) | ( b.refract ? 0x8000U : 0U )
			| ( b.decal ? 0x04000000U : 0U ) | b.decalSF1 );   // Decal; the model's own
		if ( b.refract )
			nif->set<float>( iShader, "Refraction Strength", b.refractStrength );
		nif->set<quint32>( iShader, "Shader Flags 2", ( b.withColour ? 0x25U : 5U ) & ( b.decal ? ~1U : ~0U ) );
		QModelIndex iTexSet = cellNewBlock( nif, QStringLiteral( "BSShaderTextureSet" ) );
		nif->setLink( iShader, "Texture Set", nif->getBlockNumber( iTexSet ) );
		nif->set<uint>( iTexSet, "Num Textures", 10 );
		nif->updateArraySize( iTexSet, "Textures" );
		QModelIndex iArr = nif->getIndex( iTexSet, "Textures" );
		if ( isMaterialFile( b.matString ) ) {
			nif->set<QString>( iShader, "Name", materialNameFor( b.matString ) );
		} else if ( !b.matString.isEmpty() ) {
			nif->set<QString>( nif->getIndex( iArr, 0 ), b.matString );
			if ( !b.normalTex.isEmpty() )
				nif->set<QString>( nif->getIndex( iArr, 1 ), b.normalTex );
			if ( !b.specTex.isEmpty() )
				nif->set<QString>( nif->getIndex( iArr, 7 ), b.specTex );
			if ( !b.heightTex.isEmpty() )	// lane DECALS1: read through GlowMap (no new sampler; shader type 0 = no glow)
				nif->set<QString>( nif->getIndex( iArr, 2 ), b.heightTex );
		} else {
			/* No material: ground, water and grid carry their look in vertex colors. An empty diffuse binds
			 * magenta, so a one-texel #AARRGGBB texture is used: white multiplies to the vertex color, 69% grey
			 * marks an unreadable material without claiming a missing file. */
			nif->set<QString>( nif->getIndex( iArr, 0 ),
				b.matUnreadable ? QStringLiteral( "#FFB0B0B0" ) : QStringLiteral( "#FFFFFFFF" ) );
			nif->set<QString>( nif->getIndex( iArr, 1 ), QStringLiteral( "#FFFF8080n" ) );
		}
		if ( b.emits )
			nif->set<float>( iShader, "Emissive Multiple", b.emissiveScale );
		if ( b.noSpecLobe )	// MODULES1 R6-4
			nif->set<float>( iShader, "Specular Strength", 0.0f );
		if ( b.blend )
			nif->set<float>( iShader, "Alpha", b.alpha );
		nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );
		if ( b.hasAlpha ) {
			QModelIndex iAlpha = cellNewBlock( nif, QStringLiteral( "NiAlphaProperty" ) );
			/* 4844 = alpha test only; 4333 = blend SRC_ALPHA / ONE_MINUS_SRC_ALPHA; 4109 = SRC_ALPHA / ONE,
			 * added: a blended-ground layer is one share of the engine's weighted sum. */
			nif->set<int>( iAlpha, "Flags", b.landSplat ? 4109 : b.alphaThreshold ? 4844 : 4333 );
			nif->set<int>( iAlpha, "Threshold", int( b.alphaThreshold ) );
			nif->setLink( iShape, "Alpha Property", nif->getBlockNumber( iAlpha ) );
		}
		addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );
		emitLap( 5 );
	}
	return true;
}

//! A flat quad, four corners counter-clockwise seen from +Z.
void appendQuad( Bucket & b, const Vector3 & a, const Vector3 & c,
	const Vector3 & d, const Vector3 & e, const Vector3 & nrm, const float rgb[3] )
{
	const int base = int( b.verts.size() );
	const Vector3 corners[4] = { a, c, d, e };
	const Vector2 uvs[4] = { Vector2( 0, 0 ), Vector2( 1, 0 ), Vector2( 1, 1 ), Vector2( 0, 1 ) };
	for ( int i = 0; i < 4; i++ ) {
		OutVert v;
		v.pos = corners[i];
		v.nrm = nrm;
		v.tan = Vector3( 1.0f, 0.0f, 0.0f );
		v.bit = Vector3( 0.0f, 1.0f, 0.0f );
		v.uv = uvs[i];
		v.chan[0] = rgb[0];
		v.chan[1] = rgb[1];
		v.chan[2] = rgb[2];
		b.verts.push_back( v );
	}
	b.tris.push_back( BucketTri{ { quint32( base ), quint32( base + 1 ), quint32( base + 2 ) } } );
	b.tris.push_back( BucketTri{ { quint32( base ), quint32( base + 2 ), quint32( base + 3 ) } } );
}

} // namespace


// ---------------------------------------------------------------- the spec

QString cellOverlayName( CellOverlay o )
{
	switch ( o ) {
	case CellOverlay::Layer: return QStringLiteral( "layer" );
	case CellOverlay::Identity: return QStringLiteral( "identity" );
	case CellOverlay::HasLod: return QStringLiteral( "has-lod" );
	case CellOverlay::RecordType: return QStringLiteral( "type" );
	case CellOverlay::Precombined: return QStringLiteral( "precombined" );
	default: return QString();
	}
}

QString cellOverlayNames()
{
	return QStringLiteral( "layer, identity, has-lod, type, precombined" );
}

CellOverlay cellOverlayFromName( const QString & name, bool * known )
{
	if ( known )
		*known = true;
	const QString n = name.trimmed().toLower();
	if ( n.isEmpty() || n == QLatin1String( "none" ) )
		return CellOverlay::None;
	if ( n == QLatin1String( "layer" ) )
		return CellOverlay::Layer;
	if ( n == QLatin1String( "identity" ) || n == QLatin1String( "group" ) )
		return CellOverlay::Identity;
	if ( n == QLatin1String( "has-lod" ) || n == QLatin1String( "haslod" ) )
		return CellOverlay::HasLod;
	if ( n == QLatin1String( "type" ) || n == QLatin1String( "record" ) )
		return CellOverlay::RecordType;
	if ( n == QLatin1String( "precombined" ) )
		return CellOverlay::Precombined;
	if ( known )
		*known = false;
	return CellOverlay::None;
}

void CellSceneSpec::rect( int & x0, int & y0, int & x1, int & y1 ) const
{
	const int half = ( qMax( 1, n ) - 1 ) / 2;
	x0 = cx - half;
	x1 = cx + half;
	y0 = cy - half;
	y1 = cy + half;
}

bool cellSpecFromLine( const QString & line, CellSceneSpec & spec, QString * error )
{
	auto fail = [error]( const QString & m ) {
		if ( error )
			*error = m;
		return false;
	};
	const QStringList parts = line.trimmed().split( QLatin1Char( '|' ) );
	/* `plugins|interior|<EDID or hex form>[|overlay]` */
	if ( parts.size() >= 3 && parts[1].trimmed().compare( QLatin1String( "interior" ), Qt::CaseInsensitive ) == 0 ) {
		spec.plugins = parts[0].trimmed();
		spec.world = QStringLiteral( "interior" );
		spec.interior = true;
		spec.interiorCell = parts[2].trimmed();
		spec.cx = spec.cy = 0;
		spec.n = 1;
		spec.terrain = spec.water = spec.grid = false;
		if ( parts.size() >= 4 ) {
			bool known = false;
			spec.overlay = cellOverlayFromName( parts[3], &known );
			if ( !known )
				return fail( QStringLiteral( "\"%1\" is not an overlay; try one of: %2" )
					.arg( parts[3].trimmed(), cellOverlayNames() ) );
		}
		if ( spec.plugins.isEmpty() || spec.interiorCell.isEmpty() )
			return fail( QStringLiteral( "expected plugins|interior|<cell>, got \"%1\"" ).arg( line.trimmed() ) );
		spec.valid = true;
		return true;
	}
	if ( parts.size() < 4 )
		return fail( QStringLiteral( "expected plugins|worldspace|x,y|n, got \"%1\"" )
			.arg( line.trimmed() ) );
	spec.plugins = parts[0].trimmed();
	spec.world = parts[1].trimmed();
	const QStringList xy = parts[2].split( QLatin1Char( ',' ) );
	if ( xy.size() != 2 )
		return fail( QStringLiteral( "expected x,y, got \"%1\"" ).arg( parts[2] ) );
	bool okx = false, oky = false, okn = false;
	spec.cx = xy[0].trimmed().toInt( &okx );
	spec.cy = xy[1].trimmed().toInt( &oky );
	spec.n = parts[3].trimmed().toInt( &okn );
	if ( !okx || !oky || !okn )
		return fail( QStringLiteral( "x, y and n must be whole numbers" ) );
	if ( spec.n < 1 || ( spec.n % 2 ) == 0 )
		return fail( QStringLiteral( "the block size must be odd (1, 3, 5); got %1" )
			.arg( spec.n ) );
	if ( parts.size() >= 5 ) {
		bool known = false;
		spec.overlay = cellOverlayFromName( parts[4], &known );
		if ( !known )
			return fail( QStringLiteral( "\"%1\" is not an overlay; try one of: %2" )
				.arg( parts[4].trimmed(), cellOverlayNames() ) );
	}
	if ( spec.plugins.isEmpty() )
		return fail( QStringLiteral( "no plugin named" ) );
	if ( spec.world.isEmpty() )
		return fail( QStringLiteral( "no worldspace named" ) );
	spec.valid = true;
	return true;
}

bool cellSpecFromFile( const QString & path, CellSceneSpec & spec, QString * error )
{
	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly | QIODevice::Text ) ) {
		if ( error )
			*error = QStringLiteral( "could not read %1" ).arg( path );
		return false;
	}
	QTextStream in( &f );
	bool read = false;
	while ( !in.atEnd() ) {
		const QString line = in.readLine().trimmed();
		if ( line.isEmpty() || line.startsWith( QLatin1Char( '#' ) ) )
			continue;
		if ( !read ) {
			if ( !cellSpecFromLine( line, spec, error ) )
				return false;
			read = true;
		} else if ( line.startsWith( QLatin1String( "resources|" ), Qt::CaseInsensitive ) ) {
			// lane OPENCELLFIX1: the Mod Organizer profile's folders, lowest first, so a mod's models load
			spec.resources = line.mid( 10 ).split( QLatin1Char( ';' ), Qt::SkipEmptyParts );
		}
	}
	if ( read )
		return true;
	if ( error )
		*error = QStringLiteral( "%1 has no spec line" ).arg( path );
	return false;
}

void cellApplyEnvModifiers( CellSceneSpec & spec )
{
	const QByteArray ov = wwEnv( "WW_CELL_OVERLAY" );
	if ( !ov.isEmpty() ) {
		bool known = false;
		const CellOverlay o = cellOverlayFromName( QString::fromLatin1( ov ), &known );
		if ( known )
			spec.overlay = o;
		else
			qWarning() << "WW_CELL_OVERLAY:" << ov << "is not an overlay; try one of:"
				<< cellOverlayNames();
	}
	if ( !wwEnv( "WW_CELL_DISABLED" ).isEmpty() )
		spec.showDisabled = true;
	if ( !wwEnv( "WW_CELL_MARKERS" ).isEmpty() )
		spec.showMarkers = true;
	if ( wwEnvInt( "WW_CELL_PROBES_SHOW_RED" ) == 1 )	// lane MODULES1 item 6: the old default, markers drawn
		spec.probesShow = true;
	if ( !wwEnv( "WW_CELL_PROBES_HIDE" ).isEmpty() ) {
		spec.probesHiddenByEnv = spec.probesHiddenByEnv || spec.probesShow;	// lane LIVESET1: a live unset shows them
		spec.probesShow = false;    // placed and baked, the markers not drawn (clean pictures)
	}
	if ( !wwEnv( "WW_CELL_NOTERRAIN" ).isEmpty() )
		spec.terrain = false;
	if ( !wwEnv( "WW_CELL_NOWATER" ).isEmpty() )
		spec.water = false;
	if ( !wwEnv( "WW_CELL_NOGRID" ).isEmpty() )
		spec.grid = false;
	if ( wwEnvInt( "WW_CELL_GRID" ) != 0 )
		spec.grid = true;     // the cell borders forced on
	const QByteArray dr = wwEnv( "WW_CELL_DATAROOT" );
	if ( !dr.isEmpty() )
		spec.dataRoot = QString::fromLocal8Bit( dr );
	const QByteArray li = wwEnv( "WW_CELL_LODI" );
	if ( !li.isEmpty() )
		spec.lodiPath = QString::fromLocal8Bit( li );
}

bool cellSpecFromEnv( CellSceneSpec & spec, QString * error )
{
	const QByteArray env = wwEnv( "WW_CELL_OPEN" );
	if ( env.isEmpty() )
		return false;
	if ( !cellSpecFromLine( QString::fromLocal8Bit( env ), spec, error ) )
		return false;
	cellApplyEnvModifiers( spec );
	return true;
}


// --------------------------------------------------------------- the build

/* The probe marker kinds. ONE table: the markers draw
 * with it and the Cell workspace's PRTP band paints its swatches from it. */
static const CellProbeKind g_probeKinds[] = {
	{ "First hit", { 0.2f, 0.85f, 0.25f } },
	{ "Interior",  { 1.0f, 0.55f, 0.1f } },
	{ "Wall",      { 0.2f, 0.45f, 1.0f } },
	{ "Doorway",   { 1.0f, 0.2f, 0.9f } },
	{ "Window",    { 0.1f, 0.9f, 0.95f } },
	{ "Breach",    { 1.0f, 0.1f, 0.1f } },
	{ "Room",      { 1.0f, 0.95f, 0.1f } },
	{ "Cover",     { 0.95f, 0.95f, 0.95f } }
};

const CellProbeKind * cellProbeKinds( int * count )
{
	if ( count )
		*count = int( sizeof( g_probeKinds ) / sizeof( g_probeKinds[0] ) );
	return g_probeKinds;
}

/* An interior's CELL DATA flags: bit 7 Show Sky, 8 Use Sky Lighting, 11 Sunlight Shadows.
 * WW_CELL_SKYINT_RED=noflag|all: read every interior as closed / as Show Sky. */
static quint16 cellInteriorFlags( const EsmInteriorCell & ic )
{
	const QByteArray red = wwEnv( "WW_CELL_SKYINT_RED" ).trimmed();
	if ( red == "noflag" )
		return quint16( ic.flags & ~0x0980u );
	if ( red == "all" )
		return quint16( ic.flags | 0x0080u );
	return ic.flags;
}

static int cellProbeKindOf( const ProbePoint & q )
{
	switch ( q.cls ) {
	case ProbeClass::FirstHit: return 0;
	case ProbeClass::Interior: return 1;
	case ProbeClass::Wall:     return 2;
	case ProbeClass::Room:     return 6;
	case ProbeClass::Cover:    return 7;
	default:
		return q.kind == ApertureKind::Doorway ? 3 : q.kind == ApertureKind::Window ? 4 : 5;
	}
}

/* lane NIFXLIGHT1: a placed model's .nifx (WW_NIFX_ROOT first, then the data root; Meshes\ added when the path lacks it)
 * and, when there is one, every NiAVObject's name and frame in the model (the root's own transform is the placement's) */
static std::shared_ptr<const WwNifxModel> cellNifxModel( const QString & dataRoot, const QString & model )
{
	// lane NIFXLIGHT3: the same rule as nifxPathForNif, shared with the live scan (src/features/lights/cellnifxlights.cpp)
	const QString found = wwNifxSidecarFind( { wwEnvStr( "WW_NIFX_ROOT" ), dataRoot }, model );
	if ( found.isEmpty() )
		return nullptr;
	return wwCellNifxModelLoad( dataRoot, model, found );
}

/* lane NIFXLIGHT3: a dimmer key group (NiFloatData "Data") as a track, timed by its controller's flags; null under 2 keys */
static std::shared_ptr<WwNifxDimTrack> cellNifxDimKeys( NifModel & src, const QModelIndex & ip, int flags )
{
	if ( !ip.isValid() || !src.blockInherits( ip, "NiFloatInterpolator" ) )
		return nullptr;
	const QModelIndex fd = src.getBlockIndex( src.getLink( ip, "Data" ) );
	const QModelIndex grp = fd.isValid() ? src.getIndex( fd, "Data" ) : QModelIndex();
	const QModelIndex keys = grp.isValid() ? src.getIndex( grp, "Keys" ) : QModelIndex();
	if ( !keys.isValid() || src.rowCount( keys ) < 2 )
		return nullptr;
	auto k = std::make_shared<WwNifxDimTrack>();
	k->interp = src.get<int>( grp, "Interpolation" );
	for ( int r = 0; r < src.rowCount( keys ); r++ ) {
		const QModelIndex ik = src.getIndex( keys, r );
		k->t.push_back( src.get<float>( ik, "Time" ) );
		k->v.push_back( src.get<float>( ik, "Value" ) );
		k->fwd.push_back( src.get<float>( ik, "Forward" ) );
		k->bwd.push_back( src.get<float>( ik, "Backward" ) );
	}
	k->cycle = ( flags & 6 ) >> 1;
	k->backwards = ( flags & 0x10 ) != 0;
	k->scaled = ( flags & 0x40 ) != 0;
	return k;
}

std::shared_ptr<const WwNifxModel> wwCellNifxModelLoad( const QString & dataRoot, const QString & model, const QString & found )
{
	auto m = std::make_shared<WwNifxModel>();
	m->model = model;
	m->sidecar = found;
	NifModel src;
	QByteArray bytes;
	QBuffer dev( &bytes );
	if ( !lodgenReadModelBytes( dataRoot, model, bytes ) || !dev.open( QIODevice::ReadOnly )
		|| !src.load( dev, model.toLocal8Bit().constData() ) )
		return m;
	src.resetState();
	const QList<int> roots = src.getRootLinks();
	QSet<qint32> seen;
	QHash<int, qint32> lightBlock;	// lane NIFXLIGHT3: node row -> its NiLight block (its own dimmer controller)
	std::function<void( qint32, const Transform & )> walk = [&]( qint32 b, const Transform & up ) {
		const QModelIndex ib = b < 0 || seen.contains( b ) ? QModelIndex() : src.getBlockIndex( b );
		if ( !ib.isValid() || !src.blockInherits( ib, "NiAVObject" ) )
			return;
		seen.insert( b );
		const Transform here = b != roots.first() ? up * Transform( &src, ib ) : up;
		WwNifxNode n;
		n.name = src.get<QString>( ib, "Name" );
		n.niLight = src.blockInherits( ib, "NiLight" );
		if ( n.niLight ) {
			n.dimmer = src.get<float>( ib, "Dimmer" );	// lane NIFXLIGHT2
			lightBlock.insert( int( m->nodes.size() ), b );
		}
		for ( int r = 0; r < 3; r++ ) {
			for ( int c = 0; c < 3; c++ )
				n.m[r][c] = here.rotation( r, c ) * here.scale;
			n.m[r][3] = here.translation[r];
		}
		m->nodes.append( n );
		for ( const int c : src.getChildLinks( b ) )
			walk( c, here );
	};
	if ( !roots.isEmpty() )
		walk( roots.first(), Transform() );
	/* lane NIFXLIGHT2: the sequences whose dimmer blocks name a NiLight (they still bind: an edit keeps the name), and the
	 * dimmer the cell view draws: the On sequence's last key (the lamp as placed is on), else the NiLight's Dimmer */
	for ( int b = 0; b < src.getBlockCount(); b++ ) {
		const QModelIndex is = src.getBlockIndex( b );
		if ( !is.isValid() || !src.blockInherits( is, "NiControllerSequence" ) )
			continue;
		const bool onSeq = src.get<QString>( is, "Name" ).compare( QLatin1String( "On" ), Qt::CaseInsensitive ) == 0;
		const QModelIndex arr = src.getIndex( is, "Controlled Blocks" );
		for ( int r = 0; arr.isValid() && r < src.rowCount( arr ); r++ ) {
			const QModelIndex cb = src.getIndex( arr, r );
			if ( src.resolveString( cb, "Controller Type" ) != QLatin1String( "NiLightDimmerController" ) )
				continue;
			const QString node = src.resolveString( cb, "Node Name" );
			for ( WwNifxNode & n : m->nodes ) {
				if ( !n.niLight || n.name.compare( node, Qt::CaseInsensitive ) != 0 )
					continue;
				n.sequences++;
				const QModelIndex ip = src.getBlockIndex( src.getLink( cb, "Interpolator" ) );
				if ( !onSeq || !ip.isValid() || !src.blockInherits( ip, "NiFloatInterpolator" ) )
					continue;
				float v = src.get<float>( ip, "Value" );
				const QModelIndex fd = src.getBlockIndex( src.getLink( ip, "Data" ) );
				const QModelIndex keys = fd.isValid() ? src.getIndex( src.getIndex( fd, "Data" ), "Keys" ) : QModelIndex();
				if ( keys.isValid() && src.rowCount( keys ) > 0 )
					v = src.get<float>( src.getIndex( keys, src.rowCount( keys ) - 1 ), "Value" );
				if ( std::isfinite( v ) && std::fabs( v ) < 1e30f )
					n.dimmer = v;
			}
		}
	}
	/* lane NIFXLIGHT3: the dimmer over time, as NifSkope plays it (src/gl/controllers.cpp ControllerManager::setSequence):
	 * a light a sequence binds follows the model's first looping sequence (start, stop, frequency and phase from the
	 * sequence, the flags from its controller); an unbound light its own active NiLightDimmerController */
	QModelIndex loopSeq;
	for ( int b = 0; b < src.getBlockCount() && !loopSeq.isValid(); b++ ) {
		const QModelIndex im = src.getBlockIndex( b );
		if ( !im.isValid() || !src.blockInherits( im, "NiControllerManager" ) )
			continue;
		for ( const qint32 l : src.getLinkArray( im, "Controller Sequences" ) ) {
			const QModelIndex iSeq = src.getBlockIndex( l, "NiControllerSequence" );
			if ( iSeq.isValid() && src.get<int>( iSeq, "Cycle Type" ) == 0 ) {
				loopSeq = iSeq;
				break;
			}
		}
	}
	auto ownDimmer = [&]( qint32 lb ) {
		QSet<qint32> seenC;
		for ( qint32 c = src.getLink( src.getBlockIndex( lb ), "Controller" ); c >= 0 && !seenC.contains( c ); ) {
			seenC.insert( c );
			const QModelIndex ic = src.getBlockIndex( c );
			if ( !ic.isValid() )
				break;
			if ( src.blockInherits( ic, "NiLightDimmerController" ) )
				return ic;
			c = src.getLink( ic, "Next Controller" );
		}
		return QModelIndex();
	};
	for ( auto it = lightBlock.cbegin(); it != lightBlock.cend(); ++it ) {
		WwNifxNode & n = m->nodes[it.key()];
		const QModelIndex own = ownDimmer( it.value() );
		std::shared_ptr<WwNifxDimTrack> k;
		if ( n.sequences > 0 && loopSeq.isValid() ) {
			const QModelIndex arr = src.getIndex( loopSeq, "Controlled Blocks" );
			for ( int r = 0; arr.isValid() && r < src.rowCount( arr ) && !k; r++ ) {
				const QModelIndex cb = src.getIndex( arr, r );
				if ( src.resolveString( cb, "Controller Type" ) != QLatin1String( "NiLightDimmerController" )
					|| src.resolveString( cb, "Node Name" ).compare( n.name, Qt::CaseInsensitive ) != 0 )
					continue;
				const QModelIndex ic = src.getBlockIndex( src.getLink( cb, "Controller" ) );
				const int flags = ic.isValid() ? src.get<int>( ic, "Flags" ) : own.isValid() ? src.get<int>( own, "Flags" ) : 76;
				k = cellNifxDimKeys( src, src.getBlockIndex( src.getLink( cb, "Interpolator" ) ), flags );
				if ( k ) {
					k->start = src.get<float>( loopSeq, "Start Time" );
					k->stop = src.get<float>( loopSeq, "Stop Time" );
					k->frequency = src.get<float>( loopSeq, "Frequency" );
					k->phase = src.get<float>( loopSeq, "Phase" );	// absent in Fallout 4 files: 0, as NifSkope reads it
					k->sequence = src.get<QString>( loopSeq, "Name" );
				}
			}
		} else if ( n.sequences == 0 && own.isValid() && ( src.get<int>( own, "Flags" ) & 0x08 ) ) {
			k = cellNifxDimKeys( src, src.getBlockIndex( src.getLink( own, "Interpolator" ) ), src.get<int>( own, "Flags" ) );
			if ( k ) {
				k->start = src.get<float>( own, "Start Time" );
				k->stop = src.get<float>( own, "Stop Time" );
				k->frequency = src.get<float>( own, "Frequency" );
				k->phase = src.get<float>( own, "Phase" );
			}
		}
		n.track = k;
	}
	return m;
}

/* The cell's lighting for src/gl/celllights.h: every placed light on at load (not disabled, not Off By
 * Default 0x20). radius = base DATA radius + the ref's XRDS (a delta); color = pow(byte/255, 2.2) x fade;
 * spots aim along the ref's local +X. An interior adds ambient (XCLL or its LGTM template) and directional
 * light; the directional Rotation convention (XY elevation, Z azimuth from +Y clockwise) is assumed. */
static void cellPublishLighting( const NifModel * nif, const EsmWorld & world, const CellSceneSpec & spec,
	const QVector<EsmRefr> & lightRefs, const QHash<quint32, EsmRefr> & primRefs, const Vector3 & center,
	WwCellLighting * chunkOut = nullptr, const QHash<quint32, bool> * startOffOf = nullptr,
	const QVector<WwNifxFixture> * nifx = nullptr, const float * eyeXY = nullptr )
{
	WwCellLighting L;
	L.interior = spec.interior;
	L.dataRoot = spec.dataRoot;	// an exterior's weather LUT is looked up there too
	L.showSky = spec.interior && ( cellInteriorFlags( world.interior() ) & 0x0080u );
	L.skyLighting = spec.interior && ( cellInteriorFlags( world.interior() ) & 0x0180u ) == 0x0180u;	// lane SKYINT1 (10-29)
	if ( !spec.interior ) {	// lane WEATHERBLEND4: the centre cell's regions, for a teleport's region weather
		L.regions = world.cellRegions( spec.cx, spec.cy, &L.regionSeed );
		L.regionAt[0] = ( float( spec.cx ) + 0.5f ) * 4096.0f;
		L.regionAt[1] = ( float( spec.cy ) + 0.5f ) * 4096.0f;
		L.regionWorld = world.worldspace();
		if ( eyeXY ) {	// lane WEATHERBLEND5: the areas are tested at the player (the spawn eye), as the game does
			L.regionEye[0] = eyeXY[0];
			L.regionEye[1] = eyeXY[1];
			L.regionEyeOk = true;
		}
	}
	for ( int k = 0; k < 3; k++ )
		L.center[k] = center[k];
	const bool axisRed = ( wwCellLightsRed() & 2 ) != 0;
	const bool shapeRed = ( wwCellLightsRed() & 256 ) != 0;	// WW_CELL_LIT_RED=hemiomni
	int omni = 0, spot = 0, off = 0, noRadius = 0, dark = 0, ambientOnly = 0, hemi = 0, box = 0, boxLost = 0;
	int ambientBox = 0;
	/* the box of primitive ref p for a light of scale `scale` (celllights.h): rotation
	 * Rz(-z) Rx(-x) Ry(-y) of the primitive's own angles, axis k = column k, half extent k = |XPRM bound k| x scale. */
	auto boxRows = []( const EsmRefr & p, float scale, float out[3][4] ) {
		auto rot = []( int ax, float a, double m[3][3] ) {
			const double c = std::cos( a ), s = std::sin( a );
			const int i = ( ax + 1 ) % 3, j = ( ax + 2 ) % 3;
			for ( int u = 0; u < 3; u++ )
				for ( int v = 0; v < 3; v++ )
					m[u][v] = u == v ? 1.0 : 0.0;
			m[i][i] = c; m[i][j] = -s; m[j][i] = s; m[j][j] = c;
		};
		auto mul = []( const double a[3][3], const double b2[3][3], double o[3][3] ) {
			for ( int u = 0; u < 3; u++ )
				for ( int v = 0; v < 3; v++ )
					o[u][v] = a[u][0] * b2[0][v] + a[u][1] * b2[1][v] + a[u][2] * b2[2][v];
		};
		double rz[3][3], rx[3][3], ry[3][3], t[3][3], m[3][3];
		rot( 2, -p.rot[2], rz );
		rot( 0, -p.rot[0], rx );
		rot( 1, -p.rot[1], ry );
		mul( rz, rx, t );
		mul( t, ry, m );
		for ( int k = 0; k < 3; k++ ) {
			const double h = std::max( double( std::abs( p.primHalf[k] ) ) * double( scale ), 1e-3 );
			double w = 0.0;
			for ( int c = 0; c < 3; c++ ) {
				out[k][c] = float( m[c][k] / h );
				w -= m[c][k] / h * double( p.pos[c] );
			}
			out[k][3] = float( w );
		}
	};
	// WW_CELL_GI_GPU keeps the lights that start off in L.offLights (the relight's record)
	const bool giKeepOff = wwCellGiGpuOn();	// the GPU relight row (the pin wins)
	/* WW_CELL_LIGHT_OFF=all|<ref form id hex>[,...]: start those placed lights off, as if initially
	 * disabled, so the frame and the probe relight both lose them (a measurement pin). */
	const QByteArray lightOffPin = wwEnv( "WW_CELL_LIGHT_OFF" ).trimmed().toLower();
	QSet<quint32> lightOffRefs;
	for ( const QByteArray & t : lightOffPin.split( ',' ) ) {
		bool ok = false;
		const quint32 id = t.trimmed().toUInt( &ok, 16 );
		if ( ok )
			lightOffRefs.insert( id );
	}
	int lightOffHit = 0;
	/* lane VOLAIR1 (bungo's barrel look test; a measurement pin, never a user toggle, never a shipped default):
	 * WW_CELL_LIGHT_BOOST = <ref form id hex>:<colour x>:<radius x>[,...] scales those placed lights' colour and
	 * radius where the cell reads them, so the surfaces, the probe relight and the air all see the same light.
	 * Unset: no change. */
	const QByteArray lightBoostPin = wwEnv( "WW_CELL_LIGHT_BOOST" ).trimmed().toLower();
	QHash<quint32, QPair<float, float>> lightBoost;
	for ( const QByteArray & t : lightBoostPin.split( ',' ) ) {
		const QList<QByteArray> f = t.trimmed().split( ':' );
		bool ok = false;
		const quint32 id = f.value( 0 ).toUInt( &ok, 16 );
		if ( ok && f.size() >= 2 )
			lightBoost.insert( id, qMakePair( f.value( 1 ).toFloat(), f.size() >= 3 ? f.value( 2 ).toFloat() : 1.0f ) );
	}
	int lightBoostHit = 0;
	int parentMoved = 0;
	// lane LIGHTS5 (FOGSCALE1): the load order, for each light's .recx keys (celllights.cpp reads fog.scale live)
	for ( const QString & pl : world.pluginList().split( QLatin1Char( ',' ), Qt::SkipEmptyParts ) )
		L.recxPlugins << pl.trimmed();
	L.recxData = EsmWeather::gameDataDir();
	if ( spec.interior ) {	// lane INTSKY1: Use Sky Lighting alone (the winning record) and the .recx Cells key
		L.useSkyLighting = ( cellInteriorFlags( world.interior() ) & 0x0100u ) != 0;
		L.cellEdid = world.interior().edid;
		if ( const quint32 cf = world.interior().cellForm ) {
			const quint32 idx = world.plugin() ? world.plugin()->getFormIDFile( cf ) : ( cf >> 24 );
			L.cellPlugin = idx < quint32( L.recxPlugins.size() ) ? QFileInfo( L.recxPlugins.at( int( idx ) ) ).fileName() : QString();
			L.cellLocal = ESMFile::getFormIDLocal( cf );
		}
	}
	QHash<quint32, QString> pluginFile;	// lane NIFXLIGHT3: every placed model is a fixture now, so name each plugin once
	auto recxKey = [&]( quint32 f, QString & plugin, quint32 & local ) {
		const quint32 idx = world.plugin() ? world.plugin()->getFormIDFile( f ) : ( f >> 24 );
		auto pf = pluginFile.constFind( idx );
		if ( pf == pluginFile.cend() )
			pf = pluginFile.insert( idx, idx < quint32( L.recxPlugins.size() ) ? QFileInfo( L.recxPlugins.at( int( idx ) ) ).fileName() : QString() );
		plugin = *pf;
		local = ESMFile::getFormIDLocal( f );
	};
	// what a .nifx light takes over from a placed light (lane NIFXLIGHT1): its keys, its flicker or pulse
	auto carry = [&]( const EsmRefr & r, const EsmLight & b, WwCellLight & l ) {
		l.ref = r.formID;
		recxKey( r.base, l.recxBasePlugin, l.recxBaseLocal );	// lane LIGHTS5 (FOGSCALE1)
		recxKey( r.formID, l.recxRefPlugin, l.recxRefLocal );
		l.recxBaseEdid = b.edid;
		// lane LIGHTFLICKER1: the game tests 0x8 first, then 0x180; the offset is in the light's local frame
		l.flicker = ( b.flags & 0x8 ) ? 1 : ( b.flags & 0x180 ) ? 2 : 0;
		if ( l.flicker ) {
			l.flickerPeriod = b.flickerPeriod;
			l.flickerIntensity = b.flickerIntensity;
			l.flickerMovement = b.flickerMovement;
			Matrix rm;
			rm.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
			const float sc = r.scale > 0.0f ? r.scale : 1.0f;
			for ( int a = 0; a < 3; a++ ) {
				const Vector3 d = rm * Vector3( a == 0 ? 1.0f : 0.0f, a == 1 ? 1.0f : 0.0f, a == 2 ? 1.0f : 0.0f );
				for ( int k = 0; k < 3; k++ )
					l.flickerAxes[a][k] = d[k] * sc;
			}
		}
	};
	for ( const EsmRefr & r : lightRefs ) {
		const EsmLight & b = world.light( r.base );
		if ( !b.exists )
			continue;
		const bool pinOff = lightOffPin == "all" || lightOffRefs.contains( r.formID );
		lightOffHit += pinOff ? 1 : 0;
		// lane GAPFIX1: a placed light starts in its enable parent's state, as every other ref does (MISS1)
		const bool refOff = startOffOf ? startOffOf->value( r.formID, r.initiallyDisabled ) : r.initiallyDisabled;
		parentMoved += refOff != r.initiallyDisabled ? 1 : 0;
		const bool startOff = refOff || ( b.flags & 0x20 ) || pinOff;
		if ( startOff ) {
			off++;
			if ( !giKeepOff || ( b.flags & 0x100000 ) ) {
				// lane NIFXLIGHT1: its state carries over (NIFXLIGHT3: kept for a .nifx made later too)
				if ( nifx && wwNifxKeepStartOff( *nifx, wwNifxLightsRed() ) && !( b.flags & 0x100000 ) ) {
					WwCellLight l;
					for ( int k = 0; k < 3; k++ )
						l.pos[k] = r.pos[k];
					carry( r, b, l );
					L.nifxOffPlaced.append( l );
				}
				continue;
			}
		}
		// An Ambient Only light (0x100000) adds no light of its own; it scales the cell's ambient inside a
		// sphere of 1.22077 x its radius (celllights.h). A black one still darkens.
		if ( ( b.flags & 0x100000 ) && !( wwCellLightsRed() & 128 ) ) {
			ambientOnly++;
			const float radius = float( b.radius ) + ( r.hasRadius ? r.radius : 0.0f );
			if ( radius > 0.0f ) {
				WwCellAmbientLight a;
				const float fade = b.fade + ( r.xligCount >= 2 ? r.xlig[1] : 0.0f );
				for ( int k = 0; k < 3; k++ ) {
					a.pos[k] = r.pos[k];
					a.k[k] = std::pow( float( b.color[k] ) / 255.0f, 2.2f ) * fade;
				}
				a.volume = 1.22077f * radius;
				// linked to a box, it fills the box instead (WW_CELL_LIT_RED=hemiomni: the sphere again)
				if ( r.lightBox && !( b.flags & ( 0x800 | 0x400 | 0x4000 ) ) ) {
					const auto it = primRefs.constFind( r.lightBox );
					if ( it == primRefs.cend() ) {
						boxLost++;
					} else {
						ambientBox++;
						a.hasBox = !shapeRed;
						boxRows( it.value(), r.scale, a.box );
					}
				}
				L.ambientLights.append( a );
			}
			continue;
		}
		WwCellLight l;
		l.radius = float( b.radius ) + ( r.hasRadius ? r.radius : 0.0f );
		if ( !( l.radius > 0.0f ) ) {
			noRadius++;
			continue;
		}
		const float fade = b.fade + ( r.xligCount >= 2 ? r.xlig[1] : 0.0f );
		for ( int c = 0; c < 3; c++ )
			l.color[c] = std::pow( float( b.color[c] ) / 255.0f, 2.2f ) * fade;
		if ( l.color[0] <= 0.0f && l.color[1] <= 0.0f && l.color[2] <= 0.0f ) {
			dark++;
			continue;
		}
		const auto bi = lightBoost.constFind( r.formID );
		if ( bi != lightBoost.cend() ) {	// WW_CELL_LIGHT_BOOST
			lightBoostHit++;
			for ( int c = 0; c < 3; c++ )
				l.color[c] *= bi.value().first;
			if ( bi.value().second > 0.0f )
				l.radius *= bi.value().second;
		}
		for ( int k = 0; k < 3; k++ )
			l.pos[k] = r.pos[k];
		if ( b.hasAttenuation ) {
			l.bias = b.constant;
			l.scale = b.scalar;
			l.exponent = b.exponent;
		}
		l.noSpecular = ( b.flags & 0x8000 ) != 0;
		l.noRim = ( b.flags & 0x80000 ) != 0;
		l.ignoreRoughness = ( b.flags & 0x40000 ) != 0;
		l.spot = !( b.flags & 0x800 ) && ( b.flags & ( 0x400 | 0x4000 ) ) != 0;	// the hemisphere flag wins
		// the shadow kind, near clip (DATA + XLIG delta) and XLIG Shadow Depth Bias
		l.shadow = ( b.flags & 0x400 ) ? 1 : ( b.flags & 0x800 ) ? 2 : ( b.flags & 0x1000 ) ? 3 : 0;
		// a shaft emitter is a shadowed light with a GDRY; its volume intensity is that GDRY's
		if ( l.shadow && b.godRays && world.plugin() ) {
			WwGodRays gr;
			if ( wwGodRaysRead( *world.plugin(), b.godRays, gr ) )
				l.godRay = gr.intensity;
		}
		// lane LIGHTS3 (LENSFLARE1): the base's LENS, read once into the flare pass's table
		if ( b.lens && world.plugin() && wwCellLensKnown( b.lens, *world.plugin() ) )
			l.lens = b.lens;
		for ( int c = 0; c < 3; c++ )
			l.byteColor[c] = float( b.color[c] ) / 255.0f;
		l.nearClip =std::max( b.nearClip + ( r.xligCount >= 5 ? r.xlig[4] : 0.0f ), 0.0f );
		l.shadowBias = r.xligCount >= 4 ? r.xlig[3] : 0.0f;
		if ( l.spot || ( b.flags & 0x800 ) ) {
			Matrix rm;
			rm.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
			const Vector3 d = rm * ( axisRed ? Vector3( 0, 0, -1 ) : Vector3( 1, 0, 0 ) );
			for ( int k = 0; k < 3; k++ )
				l.dir[k] = d[k];   // a hemisphere faces its local +X too
		}
		if ( l.spot ) {
			const float fov = b.fov + ( r.xligCount >= 1 ? r.xlig[0] : 0.0f );
			l.cosOuter = std::cos( fov * 0.5f * 3.14159265f / 180.0f );
			l.cone = b.falloff;
			Matrix rm;
			rm.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
			const Vector3 d = rm * ( axisRed ? Vector3( 0, 0, -1 ) : Vector3( 1, 0, 0 ) );
			for ( int k = 0; k < 3; k++ )
				l.dir[k] = d[k];
			if ( !b.gobo.isEmpty() ) {	// lane LIGHTS5 (GOBO1): the pattern's frame, the ref's local y and z
				l.gobo = b.gobo;
				const Vector3 y = rm * Vector3( 0, 1, 0 ), z = rm * Vector3( 0, 0, 1 );
				for ( int k = 0; k < 3; k++ ) {
					l.goboY[k] = y[k];
					l.goboZ[k] = z[k];
				}
				l.goboTan = std::tan( fov * 0.5f * 3.14159265f / 180.0f );
			}
			spot++;
		} else {
			omni++;
			if ( !b.gobo.isEmpty() ) {	// lane GOBO2: an omni/box pattern's frame, the ref's local x, y, z
				l.gobo = b.gobo;
				Matrix rm;
				rm.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
				const Vector3 x = rm * Vector3( 1, 0, 0 ), y = rm * Vector3( 0, 1, 0 ), z = rm * Vector3( 0, 0, 1 );
				for ( int k = 0; k < 3; k++ ) {
					l.goboX[k] = x[k];
					l.goboY[k] = y[k];
					l.goboZ[k] = z[k];
				}
			}
		}
		/* The light's shape: a hemisphere is clipped to its +X half space; a light linked by LightBoxLink
		 * to a primitive ref is clipped to that ref's box (boxRows). */
		if ( b.flags & 0x800 ) {
			hemi++;
			l.shape = shapeRed ? 0 : 1;
		} else if ( !l.spot && r.lightBox ) {
			const auto it = primRefs.constFind( r.lightBox );
			if ( it == primRefs.cend() ) {
				boxLost++;
			} else {
				box++;
				boxRows( it.value(), r.scale, l.box );
				l.shape = shapeRed ? 0 : 2;
			}
		}
		carry( r, b, l );
		/* lane LIGHTS4 (XEMI-LIGHT): the game's cell update multiplies a placed light's colour by its XEMI source's colour
		 * (a LIGH's bytes, a region's weather at the hour; notes/lights4); celllights.cpp applies it each frame */
		if ( r.emittance ) {
			const EsmLight & xl = world.light( r.emittance );
			const ESMFile::ESMRecord * xr = xl.exists || !world.plugin() ? nullptr : world.plugin()->findRecord( r.emittance );
			l.xemi = xl.exists ? 0x01000000U | ( quint32( xl.color[0] ) << 16 ) | ( quint32( xl.color[1] ) << 8 ) | quint32( xl.color[2] )
				: xr && *xr == "REGN" ? wwCellXemiRegionCode( r.emittance ) : 0U;
		}
		l.physIn = 1.0f;	// MODULES1 R6-13: the record's colour x fade; celllamps.cpp physTick moves it when the master flips
		if ( wwPhysOn() ) {	// lane PHYSUNITS1: lumens (637 per fade, the .nifx SPEC's law) x Game Light Brightness
			const float g = wwPhysGameLights();
			const float k = wwPhysLighK( l.radius ) * g;	// LATE ITEM 11-08: the radius law (red WW_PHYSUNITS_LAMP_RED=1)
			for ( int c = 0; c < 3; c++ )
				l.color[c] *= k;
			l.physG = g;
			l.physIn = k;
		}
		if ( startOff ) {   // recorded, lights nothing at the start
			L.offLights.append( l );
			continue;
		}
		L.lights.append( l );
		if ( !chunkOut )
			wwCellFxLitNoOffset( nif, L.lights.size() - 1, fade > 0.0f ? b.fade / fade : 1.0f );   // a red control's data
	}
	/* lane MUSGI1 round 4 (bungo 11-03 "night looks like the brightest noon"): a SUNLIT interior's lamps on the sun's
	 * physical scale. FO4 authors a lamp about as bright as its sun; the sun here is physical (lux per scene unit
	 * = 128 klx / k, k = the sky's level at CommonwealthClear 13 h, atmosphere.cpp census k=4.816), the lamps were not, so
	 * the Museum's lamp-lit night adapted 1.9x Concord's outdoor noon. Per lamp: its vanilla flux in lumens (637 lm per
	 * fade x Y of its colour bytes, the household-bulb anchor of the vanilla light census, skill fo4-vanilla-light-census)
	 * over the flux it draws (4 pi x lum(colour) x radius^2 x the vanilla curve's flux integral, lightphys.h) in lux m^2;
	 * the cell's ONE factor is the median over its lamps. Colour only, so the surfaces, the RT GI's lamps (rtddgi.cpp
	 * packs these colours), the air and the flares take the same factor. Other interiors keep theirs: no sun to stand
	 * against, and the eye's cap (7) would black them out. Pin WW_CELL_LAMP_SCALE=<x> (0 = lamps off, a measurement);
	 * red WW_CELL_LAMP_SCALE_RED=1 = the lamps as authored. Census `cell lamp scale:`. */
	/* lane PHYSUNITS1: the lamps' census in lumens (the law 637 x fade x Y before Game Light Brightness: the anchors) and
	 * an interior's ambient factor, the median lamp factor (the cell's ambient keeps its authored ratio to its lamps) */
	{	// MODULES1 R6-13: always (the master is live, the ambient factor must exist when it turns on later)
		auto y709 = []( const float c[3] ) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
		QVector<float> lm, ks, rs;
		for ( const QVector<WwCellLight> * v : { &L.lights, &L.offLights } )
			for ( const WwCellLight & l : *v ) {
				if ( !( l.physIn > 0.0f ) || !( l.radius > 0.0f ) )
					continue;
				const float k = wwPhysLighK( l.radius );	// the drawn lumens: colour / its factor x 637 / wwPhysLampK
				lm.append( wwphys::kLumenPerFade * y709( l.color ) / ( l.physIn * wwPhysLampK( l.radius ) ) );
				ks.append( k );
				rs.append( l.radius );
			}
		std::sort( lm.begin(), lm.end() );
		std::sort( ks.begin(), ks.end() );
		std::sort( rs.begin(), rs.end() );
		auto q = []( const QVector<float> & a, double f ) {
			return a.isEmpty() ? 0.0 : double( a.at( std::min( qsizetype( f * a.size() ), a.size() - 1 ) ) );
		};
		if ( spec.interior )
			L.physAmbK = ks.isEmpty() ? wwPhysLighK( 400.0f ) : ks.at( ks.size() / 2 );
		std::fprintf( stderr, "phys lamps: %s%s%s %lld lamps lumens (law, before x%.3f) p10 %.0f median %.0f p90 %.0f max %.0f; "
			"radius p10 %.0f median %.0f p90 %.0f; factor median %.4f%s\n",
			wwPhysOn() ? "" : "Physical Light Units OFF, the lamps drawn as recorded (x1), the law's census only: ",
			spec.interior ? qPrintable( world.interior().edid ) : "exterior", chunkOut ? " (chunk)" : "", qint64( lm.size() ),
			double( wwPhysGameLights() ), q( lm, 0.1 ), q( lm, 0.5 ), q( lm, 0.9 ), q( lm, 1.0 ), q( rs, 0.1 ), q( rs, 0.5 ),
			q( rs, 0.9 ), q( ks, 0.5 ),
			spec.interior ? qPrintable( QStringLiteral( "; ambient factor %1" ).arg( double( L.physAmbK ), 0, 'f', 4 ) ) : "" );
	}
	if ( spec.interior && !chunkOut && !wwPhysOn() ) {	// lane PHYSUNITS1: MUSGI1's scale is the red's
		constexpr float kLumenPerFade = 637.0f, kSunLux = 128000.0f, kSkyLevelNoon = 4.816f;
		auto y709 = []( const float c[3] ) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
		QVector<float> per;
		for ( const QVector<WwCellLight> * v : { &L.lights, &L.offLights } )
			for ( const WwCellLight & l : *v ) {
				const float lc = y709( l.color ), yb = y709( l.byteColor );
				if ( !( lc > 0.0f ) || !( l.radius > 0.0f ) || !( yb > 0.0f ) )
					continue;
				const float lin[3] = { std::pow( l.byteColor[0], 2.2f ), std::pow( l.byteColor[1], 2.2f ), std::pow( l.byteColor[2], 2.2f ) };
				const float fadeOf = lc / std::max( y709( lin ), 1e-6f );	// the fade (XLIG delta and boost in)
				const float phi = kLumenPerFade * fadeOf * yb;
				const float drawn = 4.0f * 3.14159265f * lc * l.radius * l.radius * wwlp::vanillaFlux()
					* ( kSunLux / kSkyLevelNoon ) / ( wwlp::kUnitsPerMetre * wwlp::kUnitsPerMetre );
				per.append( phi / drawn );
			}
		std::sort( per.begin(), per.end() );
		const float derived = per.isEmpty() ? 1.0f : per.at( per.size() / 2 );
		const QByteArray pin = wwEnv( "WW_CELL_LAMP_SCALE" ).trimmed();
		bool pinOk = false;
		const float pinned = pin.toFloat( &pinOk );
		const bool red = wwEnv( "WW_CELL_LAMP_SCALE_RED" ).trimmed() == "1";
		const bool sunlit = wwCellSunlit( &L ).on;
		/* MODULES1 R6-13: Physical Light Units off = the game's lamps, as recorded: the derived scale is no longer the
		 * off state's default (a pin still applies; red WW_PHYSUNITS_VANILLA_RED=lampscale: the derived scale) */
		const bool musgi = wwPhysVanillaRed( "lampscale" );
		const float s = ( red || !sunlit ) ? 1.0f : ( pinOk && pinned >= 0.0f ) ? pinned : musgi ? derived : 1.0f;
		if ( sunlit && !red && !musgi && !( pinOk && pinned >= 0.0f ) )
			std::fprintf( stderr, "cell lamp scale: %s Physical Light Units off: the lamps as recorded (the derived %.6f is not "
				"applied; red WW_PHYSUNITS_VANILLA_RED=lampscale)\n", qPrintable( world.interior().edid ), double( derived ) );
		int scaled = 0;
		if ( s != 1.0f )
			for ( QVector<WwCellLight> * v : { &L.lights, &L.offLights, &L.nifxOffPlaced } )
				for ( WwCellLight & l : *v ) {
					for ( int c = 0; c < 3; c++ )
						l.color[c] *= s;
					scaled++;
				}
		auto q = [&]( double f ) { return per.isEmpty() ? 0.0 : double( per.at( std::min( qsizetype( f * per.size() ), per.size() - 1 ) ) ); };
		std::fprintf( stderr, "cell lamp scale: %s %s factor %.6f on %d lights (derived %.6f = median of %lld lamps, p10 %.6f "
			"p90 %.6f: %g lm per fade x Y(bytes) / (4 pi lum r^2 x %.5f) at %g lux / k %.3f per scene unit, %.2f units/m)%s%s\n",
			qPrintable( world.interior().edid ), sunlit ? "sunlit" : "not sunlit (lamps as authored)", double( s ), scaled,
			double( derived ), qint64( per.size() ), q( 0.1 ), q( 0.9 ), double( kLumenPerFade ), double( wwlp::vanillaFlux() ),
			double( kSunLux ), double( kSkyLevelNoon ), double( wwlp::kUnitsPerMetre ),
			red ? " RED WW_CELL_LAMP_SCALE_RED=1" : "", pinOk ? " PINNED WW_CELL_LAMP_SCALE" : "" );
		// lane MUSGI1 r5 (bungo 11-05): the .nifx lights (cellnifxlights.cpp) and the emissive surfaces (glview.cpp glowScale,
		// rtddgi.cpp's glow) take the same factor, so a sunlit hall's lit signs and bulbs stand against the sun as its lamps do
		const bool nifxRed = wwEnv( "WW_CELL_NIFX_SCALE_RED" ).trimmed() == "1";
		const bool glowRed = wwEnv( "WW_CELL_GLOW_SCALE_RED" ).trimmed() == "1";
		L.nifxScale = nifxRed ? 1.0f : s;
		L.glowScale = glowRed ? 1.0f : s;
		std::fprintf( stderr, "cell lamp scale: %s the .nifx lights x %.6f%s, the emissive surfaces and their RT GI glow x %.6f%s\n",
			qPrintable( world.interior().edid ), double( L.nifxScale ), nifxRed ? " RED WW_CELL_NIFX_SCALE_RED=1" : "",
			double( L.glowScale ), glowRed ? " RED WW_CELL_GLOW_SCALE_RED=1" : "" );
	}
	if ( nifx && !nifx->isEmpty() ) {	// the fixtures, with their reference's .recx key
		L.nifxFixtures = *nifx;
		for ( WwNifxFixture & f : L.nifxFixtures )
			recxKey( f.ref, f.refPlugin, f.refLocal );
	}
	if ( chunkOut ) {	// lane CELLSTREAM1: one streamed cell's lights, merged and published by src/cellstream.cpp
		*chunkOut = L;
		return;
	}
	QString amb = QStringLiteral( "none (exterior: the viewport light)" ), dir = QStringLiteral( "none (exterior: the Lookdev weather sun or moon)" );
	if ( spec.interior ) {
		const EsmInteriorCell & ic = world.interior();
		QByteArray tData, tDalc;
		const bool haveT = ic.lightingTemplate && world.lightingTemplate( ic.lightingTemplate, tData, tDalc );
		// the god-ray medium: XGDR, else the template's WGDR, else the engine's fallback
		{
			const quint32 tg = ic.lightingTemplate ? world.lightingTemplateGodRays( ic.lightingTemplate ) : 0;
			const quint32 gform = ic.godRays ? ic.godRays : tg;
			WwGodRays gr;
			if ( gform && world.plugin() && wwGodRaysRead( *world.plugin(), gform, gr ) ) {
				const WwGodRayMedium m = wwGodRayMediumOf( gr );
				const float v[12] = { m.air[0], m.air[1], m.air[2], m.fwd[0], m.fwd[1], m.fwd[2], m.back[0], m.back[1], m.back[2],
					m.gFwd, m.gBack, m.post };
				std::copy( v, v + 12, L.godRay );
				L.godRayNote = QStringLiteral( "%1 %2 (%3)" ).arg( ic.godRays ? QStringLiteral( "XGDR" ) : QStringLiteral( "LGTM WGDR" ) )
					.arg( gform, 8, 16, QLatin1Char( '0' ) ).arg( gr.edid );
			} else {
				L.godRayNote = QStringLiteral( "fallback (no GDRY)" );
			}
		}
		const QByteArray & x = ic.xcll;
		// a field comes from the template when the cell has no XCLL or inherits it
		auto fromT = [&]( quint32 flag ) { return haveT && ( x.isEmpty() || ( ic.inherits & flag ) ); };
		auto u8 = [&]( const QByteArray & a, int o ) { return quint8( a.at( o ) ); };
		auto f32 = [&]( const QByteArray & a, int o ) { float v; std::memcpy( &v, a.constData() + o, 4 ); return v; };
		auto s32 = [&]( const QByteArray & a, int o ) { qint32 v; std::memcpy( &v, a.constData() + o, 4 ); return v; };
		// ambient (Inherits 0x1)
		const QByteArray & aSrc = fromT( 0x1 ) ? tData : x;
		const bool aT = fromT( 0x1 );
		if ( aT && tDalc.size() >= 24 ) {
			for ( int a = 0; a < 6; a++ )
				for ( int c = 0; c < 3; c++ )
					L.dalc[a][c] = u8( tDalc, a * 4 + c ) / 255.0f;
			L.hasDalc = true;
			amb = QStringLiteral( "DALC from the template" );
		} else if ( !aT && x.size() >= 64 ) {
			for ( int a = 0; a < 6; a++ )
				for ( int c = 0; c < 3; c++ )
					L.dalc[a][c] = u8( x, 40 + a * 4 + c ) / 255.0f;
			L.hasDalc = true;
			amb = QStringLiteral( "DALC from XCLL" );
		} else if ( aSrc.size() >= 4 ) {
			for ( int a = 0; a < 6; a++ )
				for ( int c = 0; c < 3; c++ )
					L.dalc[a][c] = u8( aSrc, c ) / 255.0f;
			L.hasDalc = true;
			amb = QStringLiteral( "flat Ambient Color from %1" ).arg( aT ? "the template" : "XCLL" );
		} else {
			amb = QStringLiteral( "none (no XCLL, no template)" );
		}
		// directional (Inherits 0x2 colour, 0x20 rotation, 0x40 fade)
		const QByteArray & cSrc = fromT( 0x2 ) ? tData : x;
		const QByteArray & rSrc = fromT( 0x20 ) ? tData : x;
		const QByteArray & fSrc = fromT( 0x40 ) ? tData : x;
		if ( cSrc.size() >= 8 && rSrc.size() >= 28 ) {
			const float dfade = fSrc.size() >= 32 ? f32( fSrc, 28 ) : 1.0f;
			for ( int c = 0; c < 3; c++ )
				L.dirColor[c] = std::pow( u8( cSrc, 4 + c ) / 255.0f, 2.2f ) * dfade;
			const float el = float( s32( rSrc, 20 ) ) * 3.14159265f / 180.0f;
			const float az = float( s32( rSrc, 24 ) ) * 3.14159265f / 180.0f;
			L.dirTo[0] = std::cos( el ) * std::sin( az );
			L.dirTo[1] = std::cos( el ) * std::cos( az );
			L.dirTo[2] = std::sin( el );
			L.hasDirectional = L.dirColor[0] > 0.0f || L.dirColor[1] > 0.0f || L.dirColor[2] > 0.0f;
			dir = L.hasDirectional
				? QStringLiteral( "%1,%2,%3 x%4 rot %5,%6" ).arg( u8( cSrc, 4 ) ).arg( u8( cSrc, 5 ) ).arg( u8( cSrc, 6 ) )
					.arg( dfade, 0, 'f', 2 ).arg( s32( rSrc, 20 ) ).arg( s32( rSrc, 24 ) )
				: QStringLiteral( "black" );
		}
		/* The fog (WwCellLighting::hasFog). WW_CELL_FOG=0 publishes none;
		 * WW_CELL_FOG_RED=noclamp|nogamma|noinherit each disable one rule. */
		{	// the clip distance (the reflections' far plane, src/features/reflections/cellssr.h)
			const QByteArray & clS = fromT( 0x80 ) ? tData : x;
			L.clipDist = clS.size() >= 36 ? f32( clS, 32 ) : 0.0f;
		}
		const QByteArray fogPin = wwEnv( "WW_CELL_FOG" ).trimmed();
		const QByteArray fogRed = wwEnv( "WW_CELL_FOG_RED" ).trimmed();
		auto fT = [&]( quint32 flag ) { return fogRed == "noinherit" ? ( haveT && x.isEmpty() ) : fromT( flag ); };
		const QByteArray & cS = fT( 0x4 ) ? tData : x;
		const QByteArray & nS = fT( 0x8 ) ? tData : x;
		const QByteArray & farS = fT( 0x10 ) ? tData : x;
		const QByteArray & pS = fT( 0x100 ) ? tData : x;
		const QByteArray & mS = fT( 0x200 ) ? tData : x;
		if ( fogPin == "0" ) {
			L.fogNote = QStringLiteral( "off (WW_CELL_FOG=0)" );
		} else if ( nS.size() < 20 || farS.size() < 20 ) {
			L.fogNote = QStringLiteral( "none (no XCLL, no template)" );
		} else {
			auto fOr = [&]( const QByteArray & a, int o, float d ) { return a.size() >= o + 4 ? f32( a, o ) : d; };
			WwFog F;
			F.fogFar = f32( farS, 16 );
			F.fogNear = f32( nS, 12 );
			if ( fogRed != "noclamp" ) {
				if ( !( F.fogFar > 0.0f ) || F.fogFar > 163840.0f )
					F.fogFar = 163840.0f;
				if ( !( F.fogNear > 0.0f ) || F.fogNear > F.fogFar )
					F.fogNear = F.fogFar * 0.17f;
			}
			F.power = fOr( pS, 36, 1.0f );
			F.maxv = fOr( mS, 76, 1.0f );
			F.nMid = fOr( cS, 92, 0.0f );
			F.nRange = fOr( cS, 96, 10000.0f );
			F.hds = fOr( cS, 108, 1.0f );
			F.fMid = fOr( cS, 128, 0.0f );
			F.fRange = fOr( cS, 132, 10000.0f );
			// near 8 x 112, far 72 x 116, high near 100 x 120, high far 104 x 124
			const int at[4] = { 8, 72, 100, 104 };
			float * dst[4] = { F.nearLow, F.farLow, F.nearHigh, F.farHigh };
			for ( int k = 0; k < 4; k++ ) {
				F.scale[k] = fOr( cS, 112 + 4 * k, 1.0f );
				for ( int c = 0; c < 3; c++ ) {
					const float v = std::max( 0.0f, ( cS.size() >= at[k] + 3 ? u8( cS, at[k] + c ) : 0 ) / 255.0f * F.scale[k] );
					dst[k][c] = fogRed == "nogamma" ? v : std::pow( v, 2.2f );
				}
			}
			wwFogPackK( F );
			std::memcpy( L.fogK, F.K, sizeof( F.K ) );
			L.hasFog = true;
			auto src = [&]( const QByteArray & a ) { return QChar( &a == &tData ? 'T' : 'X' ); };
			L.fogNote = QStringLiteral( "near=%1 far=%2 power=%3 max=%4 hds=%5 nmid=%6 nrange=%7 fmid=%8 frange=%9" )
				.arg( double( F.fogNear ), 0, 'f', 1 ).arg( double( F.fogFar ), 0, 'f', 1 ).arg( double( F.power ), 0, 'f', 4 )
				.arg( double( F.maxv ), 0, 'f', 4 ).arg( double( F.hds ), 0, 'f', 4 ).arg( double( F.nMid ), 0, 'f', 1 )
				.arg( double( F.nRange ), 0, 'f', 1 ).arg( double( F.fMid ), 0, 'f', 1 ).arg( double( F.fRange ), 0, 'f', 1 )
				+ QStringLiteral( " scale=%1,%2,%3,%4 src=%5%6%7%8%9 xcll=%10%11" )
				.arg( double( F.scale[0] ) ).arg( double( F.scale[1] ) ).arg( double( F.scale[2] ) ).arg( double( F.scale[3] ) )
				.arg( src( cS ) ).arg( src( nS ) ).arg( src( farS ) ).arg( src( pS ) ).arg( src( mS ) ).arg( x.size() )
				.arg( fogRed.isEmpty() ? QString() : QStringLiteral( " red=" ) + QString::fromLatin1( fogRed ) );
		}
	}
	/* The cell's imagespace (XCIM -> IMGS) and its LUT strip: a 256x16 B8G8R8 DDS with x = r + 16 b,
	 * y = g, sampled by the shaders as a 16^3 3D LUT. */
	wwCellPostSetCell( world, spec.interior );	// the depth of field's record (XCIM indoors)
	QString isNote = QStringLiteral( "none" );
	if ( spec.interior && world.interior().imageSpace ) {
		QByteArray h, c, t;
		QString edid, lut;
		if ( world.imageSpace( world.interior().imageSpace, edid, h, c, t, lut ) && h.size() >= 36 ) {
			L.hasImageSpace = true;
			L.isName = edid;
			std::memcpy( L.isHdr, h.constData(), 36 );
			if ( c.size() >= 12 )
				std::memcpy( L.isCine, c.constData(), 12 );
			if ( t.size() >= 16 )
				std::memcpy( L.isTint, t.constData(), 16 );
			L.isLutPath = lut;
			QString lutNote = QStringLiteral( "no LUT" );
			if ( !lut.isEmpty() ) {
				QByteArray dds;
				bool got = Game::GameManager::get_file( dds, Game::FALLOUT_4, lut, "textures", ".dds" );
				if ( !got && !spec.dataRoot.isEmpty() ) {
					QFile lf( spec.dataRoot + QStringLiteral( "/Textures/" ) + QString( lut ).replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) ) );
					got = lf.open( QIODevice::ReadOnly ) && !( dds = lf.readAll() ).isEmpty();
				}
				auto u32 = [&]( int o ) { quint32 v = 0; std::memcpy( &v, dds.constData() + o, 4 ); return v; };
				// DDS: height 12, width 16, pixel format flags 80 (0x40 RGB), bit count 88, R mask 92
				if ( got && dds.size() >= 128 + 256 * 16 * 3 && dds.startsWith( "DDS " ) && u32( 12 ) == 16 && u32( 16 ) == 256
					&& ( u32( 80 ) & 0x40 ) && u32( 88 ) == 24 && u32( 92 ) == 0xff0000 ) {
					const unsigned char * px = reinterpret_cast<const unsigned char *>( dds.constData() ) + 128;
					L.isLut.resize( 16 * 16 * 16 * 3 );
					for ( int b = 0; b < 16; b++ )
						for ( int g = 0; g < 16; g++ )
							for ( int r = 0; r < 16; r++ ) {
								const unsigned char * q = px + ( g * 256 + b * 16 + r ) * 3;
								unsigned char * o = &L.isLut[size_t( ( ( b * 16 + g ) * 16 + r ) * 3 )];
								o[0] = q[2];
								o[1] = q[1];
								o[2] = q[0];
							}
					lutNote = QStringLiteral( "LUT %1" ).arg( lut );
				} else {
					lutNote = got ? QStringLiteral( "LUT %1 UNREAD (not a 256x16 B8G8R8 strip)" ).arg( lut )
						: QStringLiteral( "LUT %1 NOT FOUND" ).arg( lut );
				}
			}
			isNote = QStringLiteral( "%1 hdr %2 cine %3,%4,%5 tint %6 %7" ).arg( edid )
				.arg( [&] { QStringList v; for ( float f : L.isHdr ) v << QString::number( double( f ), 'g', 4 ); return v.join( ',' ); }() )
				.arg( double( L.isCine[0] ) ).arg( double( L.isCine[1] ) ).arg( double( L.isCine[2] ) )
				.arg( double( L.isTint[0] ) ).arg( lutNote );
		} else {
			isNote = QStringLiteral( "XCIM %1 is not a readable IMGS" ).arg( world.interior().imageSpace, 8, 16, QLatin1Char( '0' ) );
		}
	}
	L.summary = QStringLiteral( "lights=%1 (omni %2, spot %3; skipped: off %4, no radius %5, black %6) ambient=%7 directional=%8 center=%9" )
		.arg( L.lights.size() ).arg( omni ).arg( spot ).arg( off ).arg( noRadius ).arg( dark ).arg( amb, dir )
		.arg( QStringLiteral( "%1,%2,%3" ).arg( center[0], 0, 'f', 1 ).arg( center[1], 0, 'f', 1 ).arg( center[2], 0, 'f', 1 ) )
		+ ( lightOffPin.isEmpty() ? QString() : QStringLiteral( " lightoff=%1 (%2 placed lights pinned off)" )
			.arg( QString::fromLatin1( lightOffPin ) ).arg( lightOffHit ) )
		+ ( lightBoostPin.isEmpty() ? QString() : QStringLiteral( " lightboost=%1 (%2 placed lights boosted)" )	// lane VOLAIR1
			.arg( QString::fromLatin1( lightBoostPin ) ).arg( lightBoostHit ) )
		+ QStringLiteral( " norim=%1 ignorerough=%2" )	// the lights whose shader drops the back-light
			.arg( std::count_if( L.lights.cbegin(), L.lights.cend(), []( const WwCellLight & l ) { return l.noRim; } ) )
			.arg( std::count_if( L.lights.cbegin(), L.lights.cend(), []( const WwCellLight & l ) { return l.ignoreRoughness; } ) )
		+ QStringLiteral( " parentstate=%1" ).arg( parentMoved )	// lane GAPFIX1: lights an enable parent turned on/off
		+ QStringLiteral( " xemilights=%1" )	// lane LIGHTS4: lights whose placement names an emittance source
			.arg( std::count_if( L.lights.cbegin(), L.lights.cend(), []( const WwCellLight & l ) { return l.xemi != 0; } ) )
		+ QStringLiteral( " ambientonly=%1" ).arg( ambientOnly )	// skipped, no direct light in game
		+ QStringLiteral( " ambientvolumes=%1" ).arg( L.ambientLights.size() )	// they scale the ambient
		+ QStringLiteral( " shapes=hemisphere %1 box %2 (box link unresolved %3) ambientboxes=%4" ).arg( hemi ).arg( box )
			.arg( boxLost ).arg( ambientBox )
		+ QStringLiteral( " imagespace=%1" ).arg( isNote )
		+ QStringLiteral( " fog=%1" ).arg( L.fogNote.isEmpty() ? QStringLiteral( "none (exterior: the Lookdev weather fog)" ) : L.fogNote )
		+ QStringLiteral( " godrays=%1 emitters=%2" ).arg( L.godRayNote )
			.arg( std::count_if( L.lights.cbegin(), L.lights.cend(), []( const WwCellLight & l ) { return l.godRay > 0.0f; } ) );
	wwCellLightsPublish( nif, L );
}

/* lane LANDSPEC4: the worldspace whose far LOD rings a worldspace draws: its parent's with WRLD "Use LOD Data"
 * (Goodneighbor -> Commonwealth), else its own; red WW_LANDSPEC_RED=ownlod keeps the child's own */
static QString cellLodWs( const QString & ws, const EsmWorld * w )
{
	if ( !w || ws.isEmpty() || wwEnv( "WW_LANDSPEC_RED" ) == "ownlod" )
		return ws;
	const QString p = w->lodWorldEdid();
	return p.isEmpty() || p.compare( w->worldspaceEdid(), Qt::CaseInsensitive ) == 0 ? ws : p;
}

/* the worldspace's far LOD (`FO4CSLOD/<ws>/<ws>.lodl`, its `.lodi` beside it), looked for in
 * WW_CELL_FAR_LOD (a folder or the .lodl), the data root, the LOD panel's resources and output folder, then
 * every mod of the Mod Organizer mods folder the panel uses. `searched` names where it looked. */
static QString cellFarLodl( const QString & ws, const QString & dataRoot, QStringList & searched )
{
	const QString rel = QStringLiteral( "FSLOD/%1/%1.lodl" ).arg( ws );
	const QString relLegacy = QStringLiteral( "FO4CSLOD/%1/%1.lodl" ).arg( ws );
	auto hit = [&]( const QString & root, const QString & r ) {
		searched << root;
		const QString p = QDir( root ).filePath( r );
		return QFileInfo( p ).isFile() ? QDir::cleanPath( p ) : QString();
	};
	auto hitAny = [&]( const QString & root ) {
		const QString p = hit( root, rel );
		return !p.isEmpty() ? p : hit( root, relLegacy );
	};
	const QString env = wwEnvStr( "WW_CELL_FAR_LOD" );
	if ( !env.isEmpty() ) {
		if ( QFileInfo( env ).isFile() )
			return QDir::cleanPath( env );
		for ( const QString & r : { QStringLiteral( "%1.lodl" ).arg( ws ), rel, relLegacy } ) {
			const QString p = hit( env, r );
			if ( !p.isEmpty() )
				return p;
		}
	}
	QSettings cfg;
	QStringList roots { dataRoot };
	roots << lodgenResources() << cfg.value( QStringLiteral( "LodGeneration/output" ) ).toString();
	for ( const QString & r : roots ) {
		const QString p = r.isEmpty() ? QString() : hitAny( r );
		if ( !p.isEmpty() )
			return p;
	}
	QString mods = cfg.value( QStringLiteral( "LodGeneration/mo2Mods" ) ).toString();
	if ( mods.isEmpty() )   // the LOD panel's own default
		mods = QStringLiteral( "E:/Projects/Fallout 4 Mods/mods" );
	QStringList names = QDir( mods ).entryList( QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name );
	if ( names.removeAll( QStringLiteral( "FO4CSLOD" ) ) )
		names.prepend( QStringLiteral( "FO4CSLOD" ) );
	if ( names.removeAll( QStringLiteral( "FSLOD" ) ) )
		names.prepend( QStringLiteral( "FSLOD" ) );
	for ( const QString & m : names ) {
		for ( const QString & r : { rel, relLegacy } ) {
			const QString cand = QDir( mods ).filePath( m + QLatin1Char( '/' ) + r );
			if ( QFileInfo( cand ).isFile() )
				return QDir::cleanPath( cand );
		}
	}
	searched << mods + QStringLiteral( "/*" );
	return QString();
}

/* append the far soup around the bake's block; the census line it returns says what went in */
/* lane GAPBAKE1: WW_CELL_BAKE_FARNORMALS=1 gives the far ring's ground quads smooth vertex normals (the .lodl
 * heights' central differences) instead of their faceted 1024-unit face normals; off = the old soup, byte for byte */
static bool cellBakeFarNormals()
{
	return wwEnvStr( "WW_CELL_BAKE_FARNORMALS" ) == QLatin1String( "1" ) && wwEnvStr( "WW_CELL_BAKE_SMOOTH" ) != QLatin1String( "0" );
}

static QString cellBakeFarSoup( const CellSceneSpec & spec, const QString & dataRoot, const QByteArray & red,
	ProbeSoup & soup, const EsmWorld * world )
{
	if ( !red.isEmpty() )
		return QStringLiteral( "far soup: none (RED %1)" ).arg( QString::fromLatin1( red ) );
	QElapsedTimer t;
	t.start();
	QStringList searched;
	const QString lodWs = cellLodWs( spec.world, world );	// lane LANDSPEC5: a "Use LOD Data" child bakes its parent's
	const QString lodl = cellFarLodl( lodWs, dataRoot, searched );
	if ( lodl.isEmpty() ) {
		const QString why = QStringLiteral( "far soup: NONE -- no FSLOD/%1/%1.lodl in %2" )
			.arg( lodWs, searched.join( QLatin1String( "; " ) ) );
		qWarning() << qPrintable( why );
		return why;
	}
	const QFileInfo li( lodl );
	const QString lodi = li.absoluteDir().filePath( li.completeBaseName() + QStringLiteral( ".lodi" ) );
	const int radius = int( std::ceil( ProbeBakeSpec().rayMax / CELL_UNITS ) );
	const qint64 before = soup.triCount();
	ProbeFarResult r;
	if ( !probeFarAppendRing( lodl, QFileInfo( lodi ).isFile() ? lodi : QString(), spec.cx, spec.cy, ( spec.n - 1 ) / 2,
			radius, soup, &r, cellBakeFarNormals() ) ) {
		qWarning() << "far soup:" << r.error;
		return QStringLiteral( "far soup: REFUSED -- %1" ).arg( r.error );
	}
	return QStringLiteral( "far soup %1 out to %2 cells: ground quads %3 (colour %4), water quads %5, boxes %6, "
		"trees %7, triangles +%8, %9 ms%10" ).arg( QDir::toNativeSeparators( lodl ) ).arg( radius ).arg( r.quads )
		.arg( r.albedoQuads ).arg( r.waterQuads ).arg( r.boxes ).arg( r.trees ).arg( soup.triCount() - before )
		.arg( t.elapsed() ).arg( r.normalQuads ? QStringLiteral( ", ground vertex normals %1 quads" ).arg( r.normalQuads ) : QString() );
}

/* the Particles row (WW/CellParticles2, env pin WW_CELL_PARTICLES). Read when a cell opens: the row reopens the cell.
 * lane PARTFX1: ships ON (the game always runs its placed particle systems; a new key so an old OFF does not stick);
 * WW_DEFAULTS1_RED=1 = the old row (WW/CellParticles, default off). */
static bool wwCellParticlesOldRow()
{
	return wwEnv( "WW_DEFAULTS1_RED" ).trimmed() == "1";
}

bool wwCellParticlesOn()
{
	const QByteArray pin = wwEnv( "WW_CELL_PARTICLES" ).trimmed();
	if ( !pin.isEmpty() )
		return pin != "0";
	return wwCellParticlesOldRow() ? QSettings().value( QStringLiteral( "WW/CellParticles" ), false ).toBool()
		: QSettings().value( QStringLiteral( "WW/CellParticles2" ), true ).toBool();
}

void wwCellParticlesSetOn( bool on )
{
	QSettings().setValue( wwCellParticlesOldRow() ? QStringLiteral( "WW/CellParticles" ) : QStringLiteral( "WW/CellParticles2" ), on );
}

// Copy / Paste Branch's per-block strings (src/spells/blocks.cpp)
QStringList serializeStrings( NifModel * nif, const QModelIndex & iBlock, const QString & type );
void deserializeStrings( NifModel * nif, const QModelIndex & iBlock, const QString & type, QStringList & strings );

/*! One placed model's particle systems copied into the cell's document as Paste Branch would, without
 *  its triangle shapes, collision and lights, links out mapped to none, the root's transform replaced
 *  by the reference's. Returns the systems copied (0: none, -1: a block would not copy; see `why`). */
/*! A primitive ref's world axes: Rz(-z) Rx(-x) Ry(-y) of its stored angles, axis k = column k. */
static void cellPrimAxes( const float r[3], Vector3 ax[3] )
{
	auto rot = []( int a, double ang, double m[3][3] ) {
		const double c = std::cos( ang ), s = std::sin( ang );
		const int i = ( a + 1 ) % 3, j = ( a + 2 ) % 3;
		for ( int u = 0; u < 3; u++ )
			for ( int v = 0; v < 3; v++ )
				m[u][v] = u == v ? 1.0 : 0.0;
		m[i][i] = c; m[i][j] = -s; m[j][i] = s; m[j][j] = c;
	};
	auto mul = []( const double a[3][3], const double b[3][3], double o[3][3] ) {
		for ( int u = 0; u < 3; u++ )
			for ( int v = 0; v < 3; v++ )
				o[u][v] = a[u][0] * b[0][v] + a[u][1] * b[1][v] + a[u][2] * b[2][v];
	};
	double rz[3][3], rx[3][3], ry[3][3], t[3][3], m[3][3];
	rot( 2, -r[2], rz );
	rot( 0, -r[0], rx );
	rot( 1, -r[1], ry );
	mul( rz, rx, t );
	mul( t, ry, m );
	for ( int k = 0; k < 3; k++ )
		ax[k] = Vector3( float( m[0][k] ), float( m[1][k] ), float( m[2][k] ) );
}

static quint32 cellLe32( const QByteArray & b, int at )
{
	quint32 v = 0;
	if ( at >= 0 && at + 4 <= b.size() )
		std::memcpy( &v, b.constData() + at, 4 );
	return v;
}

/* one copied particle system -- its block in the document, its bounding sphere in the
 * placed model's space (the root's own transform is the placement's), and its shader property in the source. */
struct CellPfxSystem
{
	qint32 block = -1;
	Vector3 center;
	float radius = 0.0f;
	qint32 srcShader = -1;
};

static int cellCopyParticleBranch( NifModel * nif, const QModelIndex & iParent, NifModel & src,
	const Vector3 & at, const Matrix & rot, float scale, QString * why, QVector<CellPfxSystem> * copied = nullptr,
	CellBlockSource * pool = nullptr, QVector<qint32> * written = nullptr )
{
	const QList<int> roots = src.getRootLinks();
	if ( roots.isEmpty() || !src.blockInherits( src.getBlockIndex( roots.first() ), "NiNode" ) ) {
		*why = QStringLiteral( "no NiNode root" );
		return -1;
	}
	QList<qint32> order;
	QSet<qint32> seen;
	int systems = 0;
	QVector<CellPfxSystem> found;	// block = the index in `order` until the copy's base is known
	std::function<void( qint32, const Transform & )> walk = [&]( qint32 b, const Transform & up ) {
		if ( b < 0 || seen.contains( b ) )
			return;
		seen.insert( b );
		const QModelIndex ib = src.getBlockIndex( b );
		if ( !ib.isValid() || src.blockInherits( ib, "BSTriShape" ) || src.blockInherits( ib, "NiCollisionObject" )
			|| src.blockInherits( ib, "NiLight" ) )
			return;
		order.append( b );
		// the model's frame: the root's own transform is replaced by the placement's, its children keep theirs
		const bool av = src.blockInherits( ib, "NiAVObject" );
		const Transform here = ( av && b != roots.first() ) ? up * Transform( &src, ib ) : up;
		if ( src.blockInherits( ib, "NiParticleSystem" ) ) {
			systems++;
			CellPfxSystem f;
			f.block = order.size() - 1;
			const QModelIndex iBound = src.getIndex( ib, "Bounding Sphere" );
			const Vector3 c = iBound.isValid() ? src.get<Vector3>( iBound, "Center" ) : Vector3();
			const float r = iBound.isValid() ? src.get<float>( iBound, "Radius" ) : 0.0f;
			f.center = here * c;
			f.radius = std::max( r, 0.0f ) * here.scale;
			f.srcShader = src.getLink( ib, "Shader Property" );
			found.append( f );
		}
		if ( av )
			for ( const int c : src.getChildLinks( b ) )
				walk( c, here );
		else
			for ( const int c : src.getChildLinks( b ) )
				walk( c, up );
	};
	walk( roots.first(), Transform() );
	if ( !systems )
		return 0;
	const qint32 base = nif->getBlockCount();
	QMap<qint32, qint32> map;	// every source block named: a link to one left out becomes none
	for ( qint32 b = 0; b < src.getBlockCount(); b++ )
		map.insert( b, -1 );
	// lane LIVESET4: a streamed cell takes freed blocks of each type first (the pool), so roaming does not grow the document
	QVector<qint32> dst;
	for ( int i = 0; i < order.size(); i++ ) {
		qint32 to = base + i;
		if ( pool ) {
			const QModelIndex ti = pool->take( nif, src.createRTTIName( src.getBlockIndex( order.at( i ) ) ) );
			to = ti.isValid() ? nif->getBlockNumber( ti ) : -1;
			if ( to < 0 ) {
				*why = QStringLiteral( "no block for source %1" ).arg( order.at( i ) );
				return -1;
			}
			if ( written )
				written->append( to );
		}
		map.insert( order.at( i ), to );
		dst.append( to );
	}
	for ( int oi = 0; oi < order.size(); oi++ ) {
		const qint32 b = order.at( oi );
		const QModelIndex ib = src.getBlockIndex( b );
		const QString type = src.createRTTIName( ib );
		QStringList strings = serializeStrings( &src, ib, type );
		QByteArray data;
		QBuffer buf( &data );
		if ( !buf.open( QIODevice::WriteOnly ) || !src.saveIndex( buf, ib ) ) {
			*why = QStringLiteral( "%1 %2 would not save" ).arg( type ).arg( b );
			return -1;
		}
		buf.close();
		const QModelIndex nb = !buf.open( QIODevice::ReadOnly ) ? QModelIndex()
			: pool ? nif->getBlockIndex( dst.at( oi ) ) : nif->insertNiBlock( type );
		if ( !nb.isValid() || !nif->loadAndMapLinks( buf, nb, map ) ) {
			*why = QStringLiteral( "%1 %2 would not load" ).arg( type ).arg( b );
			return -1;
		}
		deserializeStrings( nif, nb, type, strings );
	}
	Transform t;
	t.rotation = rot;
	t.translation = at;
	t.scale = scale;
	t.writeBack( nif, nif->getBlockIndex( dst.first() ) );
	addLink( nif, iParent, QStringLiteral( "Children" ), dst.first() );
	if ( copied )
		for ( CellPfxSystem f : found ) {
			f.block = dst.at( f.block );
			copied->append( f );
		}
	return systems;
}

/* lane DOORLIVE1: the live door's whole model (its shapes too, unlike the particles' copy) under a new node that
 * carries the placement; the copied root's own transform is cleared as the weld ignores it. Collision and lights are
 * left out. Returns the blocks copied (the root first), 0 or less on a refusal. */
static int cellCopyDoorBranch( NifModel * nif, const QModelIndex & iParent, NifModel & src, const Vector3 & at,
	const Matrix & rot, float scale, quint32 ref, qint32 * wrapper, qint32 * rootOut, QString * why,
	QString * animLoop = nullptr )
{
	/* lane FXPARITY2: with animLoop (an animated object) the particle systems stay out (the Particles row copies them)
	 * and so does a manager without a looping sequence (a door's Open / Close: the copy rests); the first looping
	 * sequence's name goes to *animLoop */
	auto managerLoops = [&]( const QModelIndex & ib ) -> QString {
		for ( const qint32 l : src.getLinkArray( ib, "Controller Sequences" ) ) {
			const QModelIndex iSeq = src.getBlockIndex( l, "NiControllerSequence" );
			if ( iSeq.isValid() && src.get<int>( iSeq, "Cycle Type" ) == 0 )
				return src.get<QString>( iSeq, "Name" );
		}
		return QString();
	};
	const QList<int> roots = src.getRootLinks();
	if ( roots.isEmpty() || !src.blockInherits( src.getBlockIndex( roots.first() ), "NiNode" ) ) {
		*why = QStringLiteral( "no NiNode root" );
		return -1;
	}
	QList<qint32> order;
	QSet<qint32> seen;
	std::function<void( qint32 )> walk = [&]( qint32 b ) {
		if ( b < 0 || seen.contains( b ) )
			return;
		seen.insert( b );
		const QModelIndex ib = src.getBlockIndex( b );
		if ( !ib.isValid() || src.blockInherits( ib, "NiCollisionObject" ) || src.blockInherits( ib, "NiLight" )
			|| src.blockInherits( ib, "bhkSerializable" ) )
			return;
		if ( animLoop && src.blockInherits( ib, "NiParticleSystem" ) )
			return;
		if ( animLoop && src.blockInherits( ib, "NiControllerManager" ) ) {
			const QString loop = managerLoops( ib );
			if ( loop.isEmpty() )
				return;
			if ( animLoop->isEmpty() )
				*animLoop = loop;
		}
		order.append( b );
		for ( const int c : src.getChildLinks( b ) )
			walk( c );
	};
	walk( roots.first() );
	const qint32 base = nif->getBlockCount();
	QMap<qint32, qint32> map;
	for ( qint32 b = 0; b < src.getBlockCount(); b++ )
		map.insert( b, -1 );
	for ( int i = 0; i < order.size(); i++ )
		map.insert( order.at( i ), base + i );
	for ( const qint32 b : order ) {
		const QModelIndex ib = src.getBlockIndex( b );
		const QString type = src.createRTTIName( ib );
		QStringList strings = serializeStrings( &src, ib, type );
		QByteArray data;
		QBuffer buf( &data );
		if ( !buf.open( QIODevice::WriteOnly ) || !src.saveIndex( buf, ib ) ) {
			*why = QStringLiteral( "%1 %2 would not save" ).arg( type ).arg( b );
			return -1;
		}
		buf.close();
		const QModelIndex nb = buf.open( QIODevice::ReadOnly ) ? nif->insertNiBlock( type ) : QModelIndex();
		if ( !nb.isValid() || !nif->loadAndMapLinks( buf, nb, map ) ) {
			*why = QStringLiteral( "%1 %2 would not load" ).arg( type ).arg( b );
			return -1;
		}
		deserializeStrings( nif, nb, type, strings );
	}
	Transform().writeBack( nif, nif->getBlockIndex( base ) );
	const QModelIndex iW = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
	nif->set<QString>( iW, "Name", QStringLiteral( "%1 %2" ).arg( animLoop ? "animobj" : "doorlive" ).arg( ref, 8, 16, QLatin1Char( '0' ) ) );
	nif->set<quint32>( iW, "Flags", 14 );
	nif->set<float>( iW, "Scale", 1.0f );
	Transform t;
	t.rotation = rot;
	t.translation = at;
	t.scale = scale;
	t.writeBack( nif, iW );
	const qint32 w = nif->getBlockNumber( iW );
	addLink( nif, iW, QStringLiteral( "Children" ), base );
	addLink( nif, iParent, QStringLiteral( "Children" ), w );
	*wrapper = w;
	*rootOut = base;
	return int( order.size() );
}

/* lane BAKEINCR1: the far soup a bake of (cx, cy) with this block would append, as one sha1 -- the
 * triangles, their albedo and glass, the very ring probeFarAppendRing reads. "none" when the world has
 * no FO4CSLOD .lodl (the bake then appends none either). Only cells whose ring content moved go dirty. */
QString cellBakeFarDigest( const QString & world, const QString & dataRoot, int cx, int cy, int half,
	const EsmWorld * w )
{
	QStringList searched;
	const QString lodl = cellFarLodl( cellLodWs( world, w ), dataRoot, searched );	// lane LANDSPEC5: the parent's ring
	if ( lodl.isEmpty() )
		return QStringLiteral( "none" );
	const QFileInfo li( lodl );
	const QString lodi = li.absoluteDir().filePath( li.completeBaseName() + QStringLiteral( ".lodi" ) );
	const int radius = int( std::ceil( ProbeBakeSpec().rayMax / CELL_UNITS ) );
	ProbeSoup soup;
	ProbeFarResult r;
	if ( !probeFarAppendRing( lodl, QFileInfo( lodi ).isFile() ? lodi : QString(), cx, cy, half, radius, soup, &r,
			cellBakeFarNormals() ) )
		return QStringLiteral( "refused" );
	QCryptographicHash h( QCryptographicHash::Sha1 );
	auto feed = [&h]( const void * p, size_t n ) { h.addData( QByteArrayView( static_cast<const char *>( p ), qsizetype( n ) ) ); };
	const qint64 n[4] = { qint64( soup.tris.size() ), qint64( soup.alb.size() ), qint64( soup.glass.size() ),
		qint64( soup.glassT.size() ) };
	feed( n, sizeof( n ) );
	feed( soup.tris.data(), soup.tris.size() * sizeof( float ) );
	feed( soup.alb.data(), soup.alb.size() );
	feed( soup.glass.data(), soup.glass.size() * sizeof( float ) );
	feed( soup.glassT.data(), soup.glassT.size() );
	if ( !soup.vn.empty() )   // lane GAPBAKE1: only with WW_CELL_BAKE_FARNORMALS=1, so the old digests stand
		feed( soup.vn.data(), soup.vn.size() * sizeof( qint16 ) );
	return QString::fromLatin1( h.result().toHex() );
}

// lane CELLSTREAM1: a streamed cell's welded buckets, handed from the worker to the writer
struct CellChunkBuckets
{
	QHash<QString, Bucket> buckets;
	QStringList keys;
};

//! lane PRTPPLACE: the probe markers, one small box each, colored by class, split under the 16-bit index limit
static void cellProbeMarkerBuckets( const std::vector<ProbePoint> & probes, const Vector3 & origin, QHash<QString, Bucket> & buckets )
{
	int bucketNo = 0;
	Bucket pb;
	pb.name = QStringLiteral( "probes" );
	pb.withColour = true;
	auto flush = [&]() {
		if ( pb.verts.empty() )
			return;
		buckets.insert( QStringLiteral( "\x01probes%1" ).arg( bucketNo++, 2, 10, QLatin1Char( '0' ) ), pb );
		pb.verts.clear();
		pb.tris.clear();
	};
	auto box = [&]( const Vector3 & c, float h, const float rgb[3] ) {
		if ( pb.verts.size() + 24 > 60000 )
			flush();
		const Vector3 X( h, 0, 0 ), Y( 0, h, 0 ), Z( 0, 0, h );
		appendQuad( pb, c - X - Y + Z, c + X - Y + Z, c + X + Y + Z, c - X + Y + Z, Vector3( 0, 0, 1 ), rgb );
		appendQuad( pb, c - X + Y - Z, c + X + Y - Z, c + X - Y - Z, c - X - Y - Z, Vector3( 0, 0, -1 ), rgb );
		appendQuad( pb, c + X - Y - Z, c + X + Y - Z, c + X + Y + Z, c + X - Y + Z, Vector3( 1, 0, 0 ), rgb );
		appendQuad( pb, c - X + Y - Z, c - X - Y - Z, c - X - Y + Z, c - X + Y + Z, Vector3( -1, 0, 0 ), rgb );
		appendQuad( pb, c + X + Y - Z, c - X + Y - Z, c - X + Y + Z, c + X + Y + Z, Vector3( 0, 1, 0 ), rgb );
		appendQuad( pb, c - X - Y - Z, c + X - Y - Z, c + X - Y + Z, c - X - Y + Z, Vector3( 0, -1, 0 ), rgb );
	};
	for ( const ProbePoint & q : probes ) {
		const float * rgb = g_probeKinds[cellProbeKindOf( q )].rgb;
		const Vector3 c( q.pos[0] - origin[0], q.pos[1] - origin[1], q.pos[2] - origin[2] );
		if ( q.cls == ProbeClass::Aperture ) {
			box( c, 16.0f, rgb );
			// a smaller box on the open side shows which way the opening faces
			box( c + Vector3( q.nrm[0], q.nrm[1], q.nrm[2] ) * 36.0f, 7.0f, rgb );
		} else {
			box( c, q.cls == ProbeClass::Room ? 14.0f : 10.0f, rgb );
		}
	}
	flush();
}

/* lane LIVESET1 (bungo 10-23: "In games, if you change a setting, that setting updates live"). The far LOD is the
 * document's last section: a live set cuts the document from the section on and appends it again, so the rest of the
 * cell stays as built. lane LIVESET3: the probe markers sit inside the document; they are cut from the middle or put
 * back where a fresh open builds them (liveRemove/liveMoveTo renumber every block-keyed side table), and the
 * streamer's cells after the far LOD are dropped with it and streamed again. A switch that moves the near cells' load
 * order still asks for the reopen. */
namespace
{
struct LiveDoc
{
	int rootBlock = -1;
	int tailEnd = -1;              //!< the block count our last step left: anything else appended = not our tail
	bool interior = false;
	bool farWanted = false;        //!< the far LOD was built (exterior, Far LOD on)
	int lodLevel = -1;             //!< lane LODLIVE1: the map level the far LOD was built at (its timing line)
	bool streamed = false;         //!< the cells come from the streamer, after the far LOD
	QByteArray farType, farRed;    //!< the inputs that also move the near cells' load order (the bake's stack)
	int farFirst = -1;             //!< the block count before the far section
	std::shared_ptr<EsmWorld> world;
	QString ws, lodl;
	int cx = 0, cy = 0, n = 1;
	Vector3 origin;
	std::vector<ProbePoint> probes;
	bool probesBand = true;        //!< the PRTP band's Show probes (before WW_CELL_PROBES_HIDE)
	int markersAt = -1;            //!< where a fresh open puts the probe markers (shown or not)
	int markersCount = 0;          //!< their blocks there (0 = hidden)
	quint64 farSeen = 0, probesSeen = 0;
	QByteArray farKey;             //!< liveFarKey() the far LOD was built with
	// lane LIVESET4: Far LOD on/off and type stay live while the near cells' stack is the one they were loaded with
	QString askedPlugins;          //!< the plugins the cell asked, before the far stack step and the mod pick
	QString specRoot;              //!< the spec's data root (empty: the resource stack's first)
	QByteArray stackSig;           //!< liveSigOf() of the stack the near cells were loaded with
	QByteArray cellsKey;           //!< liveCellsKey(): actors outdoors and weapon parts as built
	QByteArray terrRed;            //!< lane DUNESAND2: WW_TERRBLEND_RED the ground was built with
	quint64 terrSeen = 0;
};

std::map<const NifModel *, LiveDoc> & liveDocs()
{
	static std::map<const NifModel *, LiveDoc> m;
	return m;
}

QByteArray liveFarType()
{
	return wwEnv( "WW_CELL_FARLOD_TYPE" ).toLower() + '|' + QByteArray::number( cellFarLodTypePinned() );
}

//! The values cellFarLodAppend reads while it builds; the per-draw ones (NEAR, SWAYTIME, CARDSWAY, SKY*) stay out
QByteArray liveFarKey()
{
	QByteArray k;
	for ( const char * n : { "WW_CELL_FARLOD_RED", "WW_CELL_FARLOD_NEARONLY", "WW_CELL_FARLOD_MAX", "WW_CELL_FARLOD_L0",
			"WW_CELL_FARLOD_L1", "WW_CELL_FARLOD_L2", "WW_CELL_FARLOD_TREE_DIST", "WW_CELL_FARLOD_RINGS",
			"WW_CELL_FARLOD_BUDGET_MB", "WW_CELL_FARLOD_OURS", "WW_CELL_FARLOD_SWAY", "WW_CELL_FARLOD_SHORE",
			"WW_CELL_FARLOD_PRESET", "WW_CELL_FARLOD_PRESET_RED",	// lane FARPRESET1: the preset's ring distances
			"WW_CELL_FARLOD_SKIRT_RED" } )	// lane PERFLOAD1 P9: the skirts are written while the rings are built
		k += wwEnv( n ) + '\x1f';
	// lane FAR6: Game LOD trees sway is written into the .bto shapes at build; its menu tick lives in the settings
	k += QByteArray( wwLookOn( WwLook::BtoSway ) ? "1" : "0" ) + wwEnv( "WW_CELL_FARLOD_BTOSWAY_RED" ) + '\x1f';
	// lane FIX1101A lodch: the bake's AO and sky are written into the far rows and the far ground while it is built
	k += QByteArray( lodlAoOn() ? "1" : "0" ) + QByteArray::number( lodlSkyMode() ) + wwEnv( "WW_LODL_AO_RED" )
		+ wwEnv( "WW_LODL_SKY_RED" ) + '\x1f';
	// lane PERFLOAD1 P8: the LOD preview's forced level picks the far object rows' MNAM slot at build
	k += QByteArray::number( LodPreview::objectSlot() ) + '\x1f';
	k += QByteArray::number( LodPreview::level() ) + '\x1f';	// lane LODLIVE1: the map level, every ring past the band
	return k;
}

//! The near cells' load order as one key: the plugins, the resource stack, the far field's lent roots
QByteArray liveSigOf( const QString & plugins, const QStringList & stack, const QByteArray & lend )
{
	return plugins.toUtf8() + '\x1f' + stack.join( QLatin1Char( '|' ) ).toUtf8() + '\x1f' + lend;
}

/*! lane LIVESET5: what moved between two liveSigOf() keys, for the reopen reason. A bake made from another load
 *  order (MERGE1025 c3: the 09-29 Commonwealth bake, 44 plugins, against today's 45) moves the plugins on every far
 *  on/off set; the reason names them so a judge can tell a data drift from a code one */
QString liveSigDiff( const QByteArray & was, const QByteArray & now )
{
	const QList<QByteArray> a = was.split( '\x1f' ), b = now.split( '\x1f' );
	if ( a.size() != 3 || b.size() != 3 )
		return QString();
	auto names = []( const QByteArray & s ) {
		QStringList out;
		for ( const QByteArray & p : s.split( ',' ) )
			if ( !p.isEmpty() )
				out << QFileInfo( QString::fromUtf8( p ) ).fileName().toLower();
		return out;
	};
	auto count = []( const QByteArray & s ) { return s.isEmpty() ? 0 : int( s.count( '|' ) ) + 1; };
	QStringList parts;
	if ( a[0] != b[0] ) {
		const QStringList pa = names( a[0] ), pb = names( b[0] );
		QStringList d;
		for ( const QString & n : pb )
			if ( !pa.contains( n ) )
				d << QLatin1Char( '+' ) + n;
		for ( const QString & n : pa )
			if ( !pb.contains( n ) )
				d << QLatin1Char( '-' ) + n;
		parts << QStringLiteral( "plugins %1 -> %2%3" ).arg( pa.size() ).arg( pb.size() )
			.arg( d.isEmpty() ? QStringLiteral( " (same files, another order)" ) : QStringLiteral( ": " ) + d.join( QLatin1Char( ' ' ) ) );
	}
	if ( a[1] != b[1] )
		parts << QStringLiteral( "resource roots %1 -> %2" ).arg( count( a[1] ) ).arg( count( b[1] ) );
	if ( a[2] != b[2] )
		parts << QStringLiteral( "bake roots lent %1 -> %2" ).arg( a[2].isEmpty() ? QStringLiteral( "none" ) : QStringLiteral( "yes" ) )
			.arg( b[2].isEmpty() ? QStringLiteral( "none" ) : QStringLiteral( "yes" ) );
	return parts.join( QLatin1String( "; " ) );
}

QByteArray liveLendKey( const QStringList & bakeRoots )
{
	return bakeRoots.join( QLatin1Char( '|' ) ).toUtf8() + ( wwEnv( "WW_CELL_FARLOD_RED" ) == "nobakeroots" ? "|0" : "|1" );
}

//! The values the near cells read per build that a live set re-streams: weapon parts, actors outdoors (exterior)
QByteArray liveCellsKey( bool interior )
{
	QByteArray k = wwLookOn( WwLook::WeaponParts ) ? "w1|" : "w0|";
	k += wwEnv( "WW_CELL_WEAP_PARTS_RED" ) + '|';
	if ( !interior )
		k += ( wwLookOn( WwLook::ActorsOutdoors ) ? "a1|" : "a0|" ) + wwEnv( "WW_CELL_ACTORS_OUT_RED" );
	return k;
}

//! Every side table keyed by block number follows the document's renumbering (a removal or move in the middle)
void liveRemapTables( NifModel * nif, const WwBlockMap & m )
{
	wwCellCullRemap( nif, m );
	wwCellWaterRemap( nif, m );
	wwCellLandRemap( nif, m );
	wwCellGrassRemap( nif, m );
	wwCellFxLitRemap( nif, m );
	wwDoorLiveRemap( nif, m );
	cellHighlightRemap( m );
}

//! Drops blocks first..first+count-1 from anywhere in the document, the root's links to them and their side tables
void liveRemove( NifModel * nif, LiveDoc & d, int first, int count )
{
	const int n = nif->getBlockCount();
	count = std::min( count, n - first );
	if ( first < 0 || count <= 0 )
		return;
	for ( int b = first; b < first + count; b++ ) {
		cellMeshDrop( nif, b );
		wwCellCullForget( nif, b );
		wwCellWaterForget( nif, b );
		wwCellLandForget( nif, b );
		wwCellGrassForget( nif, b );
		wwCellFxLitForget( nif, b );
		wwCellXemiForget( nif, b );   // lane LIGHTS2 (XEMI1)
	}
	const QModelIndex iRoot = nif->getBlockIndex( d.rootBlock );
	for ( const qint32 l : nif->getLinkArray( nif->getIndex( iRoot, "Children" ) ) )
		if ( l >= first && l < first + count )
			delLink( nif, iRoot, QStringLiteral( "Children" ), l );
	nif->removeBlockRange( first, count );
	if ( first + count < n )
		liveRemapTables( nif, wwBlockMapRemove( first, count ) );
}

//! Drops blocks `first`.. (our tail)
void liveCut( NifModel * nif, LiveDoc & d, int first )
{
	liveRemove( nif, d, first, nif->getBlockCount() - first );
}

//! Blocks first..first+count-1 (just appended) moved to start at `dst`, where a fresh open writes them; the root's
//! Children keep block order, as a fresh open adds them
void liveMoveTo( NifModel * nif, LiveDoc & d, int first, int count, int dst )
{
	if ( count <= 0 || dst < 0 || dst >= first )
		return;
	nif->moveBlockRange( first, count, dst );
	liveRemapTables( nif, wwBlockMapMove( first, count, dst ) );
	const QModelIndex iRoot = nif->getBlockIndex( d.rootBlock );
	const QVector<qint32> links = nif->getLinkArray( iRoot, "Children" );
	QVector<qint32> moved, rest;
	for ( const qint32 l : links )
		( l >= dst && l < dst + count ? moved : rest ).append( l );
	int at = 0;
	while ( at < rest.size() && rest.at( at ) < dst )
		at++;
	for ( int i = 0; i < moved.size(); i++ )
		rest.insert( at + i, moved.at( i ) );
	if ( rest != links ) {
		nif->setLinkArray( nif->getBlockItem( d.rootBlock ), QStringLiteral( "Children" ), rest );
		nif->updateBlockLinks( d.rootBlock );
	}
}

QString liveAppendFar( NifModel * nif, LiveDoc & d, CellFarStream * stream )
{
	d.farFirst = nif->getBlockCount();
	return cellFarLodAppend( nif, nif->getBlockIndex( d.rootBlock ), *d.world, cellLodWs( d.ws, d.world.get() ), d.cx, d.cy,
		d.n, d.lodl, d.origin, stream );
}

void liveAppendMarkers( NifModel * nif, LiveDoc & d )
{
	QHash<QString, Bucket> buckets;
	cellProbeMarkerBuckets( d.probes, d.origin, buckets );
	QStringList keys = buckets.keys();
	std::sort( keys.begin(), keys.end() );
	qint64 shapes = 0, verts = 0, tris = 0;
	const QModelIndex iRoot = nif->getBlockIndex( d.rootBlock );
	for ( const QString & k : keys )
		emitBucket( nif, iRoot, buckets[k], d.origin, shapes, verts, tris, nullptr );
}

//! The markers to `want`: 0 nothing to do, 1 done, 2 a reopen is needed
int liveMarkers( NifModel * nif, LiveDoc & d, QString * why )
{
	const bool want = d.probesBand && wwEnvIsEmpty( "WW_CELL_PROBES_HIDE" ) && !d.probes.empty();
	wwCellProbeViewSetShown( nif, d.probesBand && wwEnvIsEmpty( "WW_CELL_PROBES_HIDE" ) );
	/* lane MODULES1 item 6 (bungo 11-09: the set replied ok, the cubes stayed): the marker shapes already in the
	 * document (a streamed cell's too) take the hidden flag in place, so the switch works with no reopen. Red
	 * WW_CELL_PROBES_LIVE_RED=1: blocks cut / appended, a reopen under streamed cells, as before. */
	if ( wwEnvInt( "WW_CELL_PROBES_LIVE_RED" ) != 1 ) {
		const bool hide = !( wwEnvIsEmpty( "WW_CELL_PROBES_HIDE" ) && d.probesBand );
		int found = 0, moved = 0;
		nif->holdUpdates( true );
		for ( int b = 0; b < nif->getBlockCount(); b++ ) {
			const QModelIndex iB = nif->getBlockIndex( b );
			if ( !nif->blockInherits( iB, "BSTriShape" ) )
				continue;
			const QString name = nif->get<QString>( iB, "Name" );
			if ( name != QLatin1String( "probes" ) && !name.startsWith( QLatin1String( "probes #" ) ) )
				continue;
			found++;
			const quint32 f = nif->get<quint32>( iB, "Flags" );
			const quint32 nf = hide ? ( f | 1u ) : ( f & ~1u );
			if ( nf != f ) {
				nif->set<quint32>( iB, "Flags", nf );
				moved++;
			}
		}
		nif->holdUpdates( false );
		if ( found > 0 && ( hide || d.markersCount > 0 || d.streamed || d.markersAt < 0 ) ) {
			*why = QStringLiteral( "probe markers %1 in place (%2 of %3 shapes flagged)" )
				.arg( hide ? QStringLiteral( "hidden" ) : QStringLiteral( "shown" ) ).arg( moved ).arg( found );
			return moved > 0 ? 1 : 0;
		}
	}
	if ( want == ( d.markersCount > 0 ) )
		return 0;
	if ( d.markersAt < 0 || d.streamed || nif->getBlockCount() != d.tailEnd ) {
		*why = d.markersAt < 0 ? QStringLiteral( "no place for the probe markers in this document" )
			: d.streamed ? QStringLiteral( "probe markers under streamed cells" )
			: QStringLiteral( "blocks were added after the live sections" );
		return 2;
	}
	nif->holdUpdates( true );
	if ( want ) {
		const int tail = nif->getBlockCount();
		liveAppendMarkers( nif, d );
		const int count = nif->getBlockCount() - tail;
		liveMoveTo( nif, d, tail, count, d.markersAt );
		d.markersCount = count;
		if ( d.farFirst >= d.markersAt )
			d.farFirst += count;
	} else {
		liveRemove( nif, d, d.markersAt, d.markersCount );
		if ( d.farFirst >= d.markersAt + d.markersCount )
			d.farFirst -= d.markersCount;
		d.markersCount = 0;
	}
	nif->holdUpdates( false );
	nif->updateModel();
	d.tailEnd = nif->getBlockCount();
	*why = QStringLiteral( "probe markers %1 in place" ).arg( want ? QStringLiteral( "shown" ) : QStringLiteral( "hidden" ) );
	return 1;
}

//! The data root a build would resolve now (the spec's, else the resource stack's first), as cellBuild does
QString liveRootNow( const LiveDoc & d )
{
	const QStringList stack = lodgenResourceSearchPaths();
	return d.specRoot.isEmpty() && !stack.isEmpty() ? stack.first() : d.specRoot;
}

/*! lane LIVESET4: the near cells' stack an open with the switches now would load (cellBuild's far stack step, then
 *  the mod pick), as liveSigOf(); empty with `refusal` set when it cannot be told without loading */
QByteArray liveStackNow( const LiveDoc & d, bool farOn, QString * viewNote, QString * lines, QString * refusal )
{
	QString plugins = d.askedPlugins, lodb;
	QStringList present;
	QByteArray lend;
	const QStringList stack = lodgenResources();
	if ( farOn ) {
		QStringList searched;
		const QString lodWs = cellLodWs( d.ws, d.world.get() );	// lane LANDSPEC4
		const CellFarStack fs = cellFarLodStackFor( lodWs, cellFarLodl( lodWs, liveRootNow( d ), searched ), plugins );
		lodb = fs.lodb;
		present = fs.bakePresent;
		*lines += QStringLiteral( "  " ) + fs.line + QLatin1Char( '\n' );
		if ( fs.adopt ) {
			plugins = fs.plugins;
			if ( !fs.resources.isEmpty() && fs.resources != stack ) {
				*refusal = QStringLiteral( "Far LOD: the bake's resource roots are not the loaded ones (the near cells load again)" );
				return QByteArray();
			}
		} else if ( !fs.bakeRoots.isEmpty() ) {
			lend = liveLendKey( fs.bakeRoots );
		}
	}
	const CellModApplied mp = cellModPickApply( d.ws, plugins, lodb, present );
	*lines += QStringLiteral( "  " ) + mp.line + QLatin1Char( '\n' );
	*viewNote = mp.viewNote;
	return liveSigOf( mp.plugins, mp.resources.isEmpty() ? stack : mp.resources, lend );
}

/*! The far LOD, and the streamed cells after it, again from the switches: 0 nothing to do, 1 rebuilt, 2 a reopen is
 *  needed. lane LIVESET4: on/off, type and the stack reds too while the near stack holds; actors and weapon parts by
 *  streaming the cells again (a fixed block welds them with its statics) */
int liveFar( NifModel * nif, LiveDoc & d, QString * why )
{
	const QByteArray red = wwEnv( "WW_CELL_FARLOD_RED" );
	const bool wanted = !d.interior && cellFarLodWanted();
	const QByteArray type = liveFarType(), key = liveFarKey(), cells = liveCellsKey( d.interior );
	/* lane LODLIVE1: on -> off hides the built far field at draw time (no cut, no stack check, no reopen); off -> on
	 * shows it again, rebuilt only when a build-time value moved while it was hidden */
	const bool hide = d.farWanted && !wanted;
	const bool farMoved = d.farWanted ? wanted && ( type != d.farType || red != d.farRed || key != d.farKey ) : wanted;
	const bool cellsMoved = cells != d.cellsKey;
	if ( !farMoved && !cellsMoved ) {
		if ( hide == cellFarLodHidden() )
			return 0;	// no far LOD either way, or no build-time value moved
		cellFarLodSetHidden( hide );
		*why = QStringLiteral( "far LOD %1 in place in 0 ms (a draw-time skip; the far data and the near stack kept)" )
			.arg( hide ? QStringLiteral( "hidden" ) : QStringLiteral( "shown" ) );
		return 1;
	}
	cellFarLodSetHidden( false );	// a rebuild below cuts the hidden far data or builds it shown
	if ( cellsMoved && !d.streamed ) {
		*why = d.interior ? QStringLiteral( "weapon parts: an interior is one fixed block, its weapons welded with the statics" )
			: QStringLiteral( "actors outdoors / weapon parts: this fixed block (a harness or bake open) welds them with the "
				"statics; a streamed view rebuilds them live" );
		return 2;
	}
	QString viewNote, lines;
	if ( farMoved ) {	// the stack the near cells load: live only while it is the one they were loaded with
		QString refusal;
		const QByteArray sig = liveStackNow( d, wanted, &viewNote, &lines, &refusal );
		if ( sig.isEmpty() || sig != d.stackSig ) {
			*why = !refusal.isEmpty() ? refusal : QStringLiteral( "Far LOD on/off, type or stack red: the near cells' load "
				"order (the bake's stack) is not the one they were loaded with" );
			const QString moved = sig.isEmpty() ? QString() : liveSigDiff( d.stackSig, sig );	// lane LIVESET5
			if ( !moved.isEmpty() )
				*why += QStringLiteral( " (" ) + moved + QLatin1Char( ')' );
			return 2;
		}
	}
	if ( !d.streamed && nif->getBlockCount() != d.tailEnd ) {
		*why = QStringLiteral( "blocks were added after the live sections" );
		return 2;
	}
	if ( wanted && !d.world ) {
		*why = QStringLiteral( "no worldspace index kept for this document" );
		return 2;
	}
	QElapsedTimer t;
	t.start();
	// lane LIVESET3 (FARSTREAM): the streamed cells sit after the far LOD; they go with it and stream in again
	const std::shared_ptr<CellStreamSeed> seed = d.streamed ? cellStreamSuspend( nif ) : nullptr;
	CellFarStream fs;
	if ( seed )
		fs.roam = seed->roam;
	const bool parked = wwParkViews( nif, true );	// lane PERFLOAD1 P6: thousands of blocks cut and appended
	nif->holdUpdates( true );
	liveCut( nif, d, d.farFirst );
	cellFarLodForget( nif );
	QString notes;
	if ( wanted ) {
		QStringList searched;
		d.lodl = cellFarLodl( cellLodWs( d.ws, d.world.get() ), liveRootNow( d ), searched );
		notes = liveAppendFar( nif, d, seed ? &fs : nullptr );
	}
	nif->holdUpdates( false );
	nif->updateModel();
	if ( parked )
		wwParkViews( nif, false );
	if ( seed ) {
		auto next = std::make_shared<CellStreamSeed>( *seed );
		/* lane LARGEREF4 (LARGEREF-MAP-LIVE): the restarted stream reads the rebuilt far map (cellStreamStart); a far LOD
		 * removed live leaves no far copy, so the large refs go full. Red WW_CELL_LARGEREFS_RED=stalemap: the open's kind */
		next->largeRefFar = int( LargeRef::liveFar( wanted, LargeRef::Far( seed->largeRefFar ),
			wwEnv( "WW_CELL_LARGEREFS_RED" ) == "stalemap" ) );
		next->farHand = fs.handBlocks;
		next->farLand = fs.landBlocks;
		cellStreamStart( nif, next );
	}
	if ( farMoved )
		cellModPickSetViewNote( nif, viewNote );
	const bool onOff = wanted != d.farWanted;
	d.farWanted = wanted;
	d.farType = type;
	d.farRed = red;
	d.farKey = key;
	d.cellsKey = cells;
	d.tailEnd = nif->getBlockCount();
	if ( !lines.isEmpty() )
		qInfo().noquote() << lines.trimmed();
	if ( !notes.isEmpty() )
		qInfo().noquote() << notes.trimmed();
	*why = QStringLiteral( "%1 in place in %2 ms%3" )
		.arg( onOff ? ( wanted ? QStringLiteral( "far LOD added" ) : QStringLiteral( "far LOD removed" ) )
			: farMoved ? QStringLiteral( "far LOD rebuilt" ) : QStringLiteral( "cells rebuilt (actors outdoors / weapon parts)" ) )
		.arg( t.elapsed() )
		.arg( QString( seed ? QStringLiteral( " (streamed cells dropped and streamed again)" ) : QString() )
			+ ( parked ? QStringLiteral( " (views parked)" ) : QString() ) );
	if ( wanted && LodPreview::level() != d.lodLevel ) {	// lane LODLIVE1: the map level's cost, said as it is
		d.lodLevel = LodPreview::level();
		qInfo().noquote() << QStringLiteral( "lod level: %1 on the whole map, far rebuilt in place in %2 ms on the GUI thread "
			"(the window waits that long: a stall, not a reopen)" ).arg( LodPreview::mapLevelName( d.lodLevel ) ).arg( t.elapsed() );
	}
	return 1;
}

void liveForget( const NifModel * nif )
{
	liveDocs().erase( nif );
}

void liveKeep( NifModel * nif, const CellSceneSpec & spec, const std::shared_ptr<EsmWorld> & world, const QString & lodl,
	int farFirst, const Vector3 & origin, int rootBlock, bool streamed, std::vector<ProbePoint> probes, int markersAt,
	int markersCount, const QString & askedPlugins, const QByteArray & stackSig )
{
	LiveDoc d;
	d.rootBlock = rootBlock;
	d.interior = spec.interior;
	d.farWanted = !spec.interior && cellFarLodWanted();
	d.lodLevel = LodPreview::level();
	cellFarLodSetHidden( false );	// lane LODLIVE1: a fresh open draws what it built
	d.streamed = streamed;
	d.farType = liveFarType();
	d.farRed = wwEnv( "WW_CELL_FARLOD_RED" );
	d.farKey = liveFarKey();
	d.farFirst = farFirst;
	if ( !spec.interior )
		d.world = world;	// read-only to a build (a stream holds it the same way); Far LOD on needs it later
	d.askedPlugins = askedPlugins;
	d.specRoot = spec.dataRoot;
	d.stackSig = stackSig;
	d.cellsKey = liveCellsKey( spec.interior );
	d.terrRed = wwEnv( "WW_TERRBLEND_RED" );
	d.ws = spec.world;
	d.lodl = lodl;
	d.cx = spec.cx;
	d.cy = spec.cy;
	d.n = spec.n;
	d.origin = origin;
	d.probesBand = spec.probesShow || spec.probesHiddenByEnv;
	d.markersAt = markersAt;
	d.markersCount = markersCount;
	d.probes = std::move( probes );
	d.tailEnd = nif->getBlockCount();
	d.farSeen = d.probesSeen = d.terrSeen = wwSwitchGen();
	liveDocs()[nif] = std::move( d );
	cellCamBoundsKeep( nif, world, spec.cx, spec.cy, spec.n, spec.interior, streamed );	// lane CAMGATE1
	static QSet<const void *> hooked;
	if ( hooked.contains( nif ) )
		return;
	hooked.insert( nif );
	const NifModel * key = nif;
	QObject::connect( nif, &QAbstractItemModel::modelReset, nif, [nif]() {
		if ( nif->getBlockCount() == 0 ) {
			liveForget( nif );
			cellCamBoundsForget( nif );	// lane CAMGATE1: a plain NIF in this tab is not judged against old cells
		}
	} );
	QObject::connect( nif, &QObject::destroyed, [key]() {
		liveForget( key );
		cellCamBoundsForget( key );
		hooked.remove( key );
	} );
}

/*! lane DUNESAND2: WW_TERRBLEND_RED. nospec only drops the ground's TX07, swapped here in place; nearest and
 *  facenormal are written into the ground's vertices at build (the reopen); edgepass and matalpha are per draw. */
int liveTerrRed( NifModel * nif, LiveDoc & d, QString * why )
{
	const QByteArray now = wwEnv( "WW_TERRBLEND_RED" );
	if ( now == d.terrRed )
		return 0;
	auto inVerts = []( const QByteArray & v ) { return v == "nearest" || v == "facenormal" || v == "five"; };	// five: MODULES1 item 2
	if ( inVerts( now ) || inVerts( d.terrRed ) ) {
		*why = QStringLiteral( "WW_TERRBLEND_RED=%1 is written into the ground's vertices at build" )
			.arg( QString::fromLatin1( inVerts( now ) ? now : d.terrRed ) );
		return 2;
	}
	const bool was = d.terrRed == "nospec", is = now == "nospec";
	d.terrRed = now;
	if ( was == is )
		return 0;
	const QHash<int, QString> specs = wwCellGroundSpecs( nif );
	nif->holdUpdates( true );
	for ( auto it = specs.cbegin(); it != specs.cend(); ++it ) {
		const QModelIndex iShape = nif->getBlockIndex( it.key() );
		const QModelIndex iShader = nif->getBlockIndex( nif->getLink( iShape, "Shader Property" ) );
		const QModelIndex iSet = nif->getBlockIndex( nif->getLink( iShader, "Texture Set" ) );
		if ( iSet.isValid() )
			nif->set<QString>( nif->getIndex( nif->getIndex( iSet, "Textures" ), 7 ), is ? QString() : it.value() );
	}
	nif->holdUpdates( false );
	nif->updateModel();
	*why = QStringLiteral( "ground TX07 %1 on %2 shapes" ).arg( is ? "dropped" : "bound" ).arg( specs.size() );
	return 1;
}
} // namespace

int cellLiveSections( NifModel * nif, QString * why )
{
	QString w;
	auto it = liveDocs().find( nif );
	if ( !nif || it == liveDocs().end() )
		return 0;
	LiveDoc & d = it->second;
	const bool farMoved = wwSwitchMovedFor( d.farSeen, { "WW_CELL_FARLOD", "WW_CELL_ACTORS_OUT", "WW_CELL_WEAP_PARTS",
		"WW_CELL_LOD_" } );	// lane LODLIVE1: the LOD level and map level move the far key
	const bool probesMoved = wwSwitchMovedFor( d.probesSeen, { "WW_CELL_PROBES_HIDE" } );
	const bool terrMoved = wwSwitchMovedFor( d.terrSeen, { "WW_TERRBLEND_RED" } );
	int r = farMoved ? liveFar( nif, d, &w ) : 0;
	if ( r != 2 && terrMoved ) {
		QString tw;
		const int t = liveTerrRed( nif, d, &tw );
		if ( t )
			w = w.isEmpty() || t == 2 ? tw : w + QStringLiteral( "; " ) + tw;
		r = std::max( r, t );
	}
	if ( r != 2 && probesMoved ) {
		QString pw;
		const int p = liveMarkers( nif, d, &pw );
		if ( p )
			w = w.isEmpty() || p == 2 ? pw : w + QStringLiteral( "; " ) + pw;
		r = std::max( r, p );
	}
	if ( r == 1 ) {	// held shadow maps still hold the old casters: drop them as a fresh open has none
		wwCellShadowsForget( nif );
		wwSunShadowForget();
	}
	if ( why )
		*why = w;
	return r;
}

int cellLiveRebuild( NifModel * nif, QString * why )
{
	auto it = liveDocs().find( nif );
	if ( !nif || it == liveDocs().end() ) {
		if ( why )
			*why = QStringLiteral( "no live cell document" );
		return 2;
	}
	QString w;
	const int r = liveFar( nif, it->second, &w );
	if ( r == 1 ) {
		wwCellShadowsForget( nif );
		wwSunShadowForget();
	}
	if ( why )
		*why = w;
	return r;
}

int cellLiveProbesShow( NifModel * nif, bool show, QString * why )
{
	auto it = liveDocs().find( nif );
	if ( !nif || it == liveDocs().end() ) {
		if ( why )
			*why = QStringLiteral( "no live cell document" );
		return 2;
	}
	LiveDoc & d = it->second;
	const bool was = d.probesBand;
	d.probesBand = show;
	QString w;
	const int r = liveMarkers( nif, d, &w );
	if ( r == 2 )
		d.probesBand = was;
	if ( r == 1 ) {
		wwCellShadowsForget( nif );
		wwSunShadowForget();
	}
	if ( why )
		*why = w;
	return r == 2 ? 2 : 1;
}

namespace
{
//! lane LIGHTPHYS4: the far light's inputs from the cell's bake, kept so a change of the light rows rebakes it live
struct CellFarLive
{
	const void * nif = nullptr;
	std::unique_ptr<ProbeRelightOps> ops;
	QString dir;
	FarLightBakeSpec fs;
	ProbeGiSpec gp;
	WwCellLighting lp;
};

CellFarLive & cellFarLive()
{
	static CellFarLive f;
	return f;
}
}

//! lane FARVIEW1 (a function since LIGHTPHYS4): the far tables for the group state, and the GI's placed share; the notes
static QString cellFarLightPublish( const void * nif, const QString & farDir, const ProbeSoup & probeSoup,
	const QString & giBakeDir, const WwCellLighting & lp, const ProbeGiSpec & gp )
{
	FarLightSet set;
	QString ferr;
	if ( !farLightLoad( farDir, &set, &ferr ) )
		return QStringLiteral( "  far light load FAILED: %1\n" ).arg( ferr );
	// WW_CELL_FARLIGHT_STATE: start (each group as the game starts it; the default) | all | none
	const QByteArray st = wwEnv( "WW_CELL_FARLIGHT_STATE" ).trimmed();
	auto on = [&]( quint64, bool onAtStart ) { return st == "all" ? true : st == "none" ? false : onAtStart; };
	std::vector<float> E;
	farLightSum( set, on, E );
	WwCellFar fr;
	farLightTables( set, E, fr.slotTab, fr.recs, &fr.bits, &fr.maxProbe );
	fr.cell = set.cell;
	fr.records = int( set.recs.size() );
	const QStringList band = QString::fromLatin1( wwEnv( "WW_CELL_FAR_BAND" ) ).split( QLatin1Char( ',' ) );
	if ( band.size() == 2 && band[0].toFloat() > 0.0f && band[1].toFloat() > band[0].toFloat() ) {
		fr.band[0] = band[0].toFloat();
		fr.band[1] = band[1].toFloat();
	}
	for ( const FarLightSet::Dot & d : set.dots )
		if ( on( d.group, d.onAtStart ) )
			fr.dots.insert( fr.dots.end(), { d.pos[0], d.pos[1], d.pos[2], 0.0f, d.I[0], d.I[1], d.I[2], 0.0f } );
	ProbeGiResult gq;
	if ( probeGiRelight( probeSoup, giBakeDir, lp, gp, &gq ) && !gq.grid.empty() ) {
		fr.placed = std::move( gq.grid );
		for ( int k = 0; k < 3; k++ ) {
			fr.placedOrigin[k] = gq.origin[k];
			fr.placedDims[k] = gq.dims[k];
		}
		fr.placedVoxel = gq.voxel;
	}
	fr.summary = QStringLiteral( "%1 records, table 2^%2 (walk %3), %4 dots, band %5-%6, placed grid %7 (%8 passes), state %9" )
		.arg( fr.records ).arg( fr.bits ).arg( fr.maxProbe ).arg( fr.dots.size() / 8 ).arg( double( fr.band[0] ) )
		.arg( double( fr.band[1] ) ).arg( fr.placed.empty() ? QStringLiteral( "none" ) : QStringLiteral( "%1x%2x%3" )
		.arg( fr.placedDims[0] ).arg( fr.placedDims[1] ).arg( fr.placedDims[2] ) ).arg( gq.passes )
		.arg( st.isEmpty() ? QStringLiteral( "start" ) : QString::fromLatin1( st ) );
	const QString note = QStringLiteral( "  far light published: %1; %2\n" ).arg( fr.summary, set.census );
	wwCellFarPublish( nif, fr );
	return note;
}

bool cellFarLightRelit( const void * nif, const ProbeSoup & soup, const QString & giBakeDir )
{
	CellFarLive & f = cellFarLive();
	if ( !f.ops || f.nif != nif )
		return false;
	const wwlp::Params now = wwLightPhysParams();
	if ( wwlp::sameBounce( now, f.fs.lightPhys ) )
		return false;
	QElapsedTimer t;
	t.start();
	f.fs.lightPhys = now;
	f.gp.lightPhys = now;
	FarLightBakeOut fo;
	QString err, note;
	if ( farLightBake( *f.ops, f.dir, f.fs, &fo, &err ) )
		note = fo.census + QLatin1Char( ';' ) + cellFarLightPublish( nif, f.dir, soup, giBakeDir, f.lp, f.gp ).trimmed();
	else
		note = QStringLiteral( "far light bake FAILED: %1" ).arg( err );
	fprintf( stderr, "far light relit for the light rows (%lld ms): %s\n", qint64( t.elapsed() ), qPrintable( note ) );
	fflush( stderr );
	return true;
}

// lane GLTFCELL1: the cell export's sink (cellview.h); null = an ordinary open
static CellExportSink * g_cellExportSink = nullptr;

void cellExportSetSink( CellExportSink * sink )
{
	g_cellExportSink = sink;
}

/* lane PRTOFF1 (bungo 10-29: "just don't ever render it since it gets removed"): without its red (WW_CELL_PRT_RED=1) the old
 * baked probe GI loads no bake: WW_CELL_GI_FROM neither loads the bake's block nor relights the bake */
static bool cellGiFromWanted()
{
	return wwCellPrtOn() && !wwEnvIsEmpty( "WW_CELL_GI_FROM" );
}
bool rtddgiCellShaderDefine();	// src/features/gi/rtddgicell.h
/* lane PRTOFF1: the ray-traced GI (src/features/gi/rtddgicell.cpp) traces the probe soup the PRT's relight used to keep. Without the PRT
 * an open with the Ray-traced GI row on gathers that soup itself (a welded block, as the bake load opened) and keeps it. */
static bool cellRtSoupWanted()
{
	return !wwCellPrtOn() && rtddgiCellShaderDefine();
}

// lane CELLSTREAM1: the builder; `chunk` set = one streamed cell (n = 1), no document touched, stops before emit
static bool cellBuild( NifModel * nif, const CellSceneSpec & specAsked, CellChunk * chunk,
	QString * error, QString * notes )
{
	/* An exterior BAKE loads the game's own 5x5 block around the cell at full detail (uGridsToLoad) plus
	 * the far soup beyond it; probes stay the asked block's. A relight from disk (WW_CELL_GI_FROM) loads
	 * the same. WW_CELL_BAKEBLOCK_RED=n1 (asked block, no far) | nolod (5x5, no far) are controls. */
	CellSceneSpec spec = specAsked;
	const QByteArray blockRed = wwEnv( "WW_CELL_BAKEBLOCK_RED" );
	const bool bakeExterior = !spec.interior && ( !wwEnvIsEmpty( "WW_CELL_PROBES" ) || spec.probes )
		&& ( spec.probesBake || !wwEnvIsEmpty( "WW_CELL_PROBE_BAKE" )
			|| cellGiFromWanted() );
	if ( bakeExterior && blockRed != "n1" )
		spec.n = qMax( spec.n, 2 * cellGameGridHalf() + 1 );	// lane LANDSPEC8: uGridsToLoad from the inis (was 5)
	auto fail = [error]( const QString & m ) {
		if ( error )
			*error = m;
		return false;
	};
	if ( !nif && !chunk )
		return fail( QStringLiteral( "no model" ) );
	if ( !spec.valid )
		return fail( QStringLiteral( "no cell spec" ) );
	if ( !chunk )
		liveForget( nif );	// lane LIVESET1: the old document's live context (and the world it holds) goes first
	// lane CELLSTREAM1: an exterior view streams its cells round the camera (src/cellstream.h); this open builds
	// the document, the far field and the lighting, and hands the world to the streamer instead of welding a block
	const bool rtSoup = !chunk && cellRtSoupWanted();	// lane PRTOFF1: the ray-traced GI's soup
	/* lane AIRPERF1 r4: the Ray-traced GI no longer stops the stream: every streamed cell gathers its own soup and the
	 * traced set follows the loaded cells (features/gi/rttraceset.h). Red WW_CELL_RTSET_WELD_RED=1 = the welded block */
	const bool rtWeld = rtSoup && rtTraceSetWeldRed();
	const bool streamInit = !chunk && !spec.interior && spec.overlay == CellOverlay::None && !bakeExterior
		&& !spec.probes && wwEnvIsEmpty( "WW_CELL_PROBES" )
		&& !cellGiFromWanted() && !rtWeld && cellStreamWanted();
	const bool chunkSoup = chunk && chunk->wantSoup;	// lane AIRPERF1 r4

	QElapsedTimer clock;
	clock.start();
	if ( !chunk ) {
		CellSpeed::begin();
		cellMeshClear( nif );
		cellStreamStop( nif );   // the last open's streamer lets go of this document
	}

	/* One stack for near and far (cellfarlod.h): with the FO4CS far LOD the near cells load the load order
	 * and resources it was baked from (its .lodb), so a mod's trees match on both sides of the block edge. */
	QString farStackNote;
	const QString liveAsked = spec.plugins;	// lane LIVESET4: the live stack key's inputs
	QByteArray liveLend;
	QString modLodb;               // the shown bake's record, empty when none
	QStringList modBakePresent;    // its plugins still on disk
	if ( !chunk && !spec.resources.isEmpty() )
		cellFarLodAdoptResources( spec.resources );	// lane OPENCELLFIX1: the picked load order's folders
	if ( !chunk && !spec.interior && cellFarLodWanted() ) {   // a streamed cell: the open's plugins (the seed)
		QString preRoot = spec.dataRoot;
		if ( preRoot.isEmpty() && !lodgenResourceSearchPaths().isEmpty() )
			preRoot = lodgenResourceSearchPaths().first();
		QStringList preSearched;
		/* lane LANDSPEC5: a "Use LOD Data" child's stack is its parent's bake (no EsmWorld yet: the WRLD read alone);
		 * red WW_LANDSPEC_RED=ownlod keeps the child's own */
		const QString preParent = wwEnv( "WW_LANDSPEC_RED" ) == "ownlod" ? QString()
			: EsmWorld::lodWorldOf( spec.plugins, spec.world );
		const QString preWs = preParent.isEmpty() ? spec.world : preParent;
		const CellFarStack fs = cellFarLodStackFor( preWs, cellFarLodl( preWs, preRoot, preSearched ), spec.plugins );
		farStackNote = QStringLiteral( "  " ) + fs.line + QLatin1Char( '\n' );
		if ( !preParent.isEmpty() ) {
			const QString pl = QStringLiteral( "far stack: %1 takes the far LOD stack of %2" ).arg( spec.world, preParent );
			farStackNote += QStringLiteral( "  " ) + pl + QLatin1Char( '\n' );
			qInfo().noquote() << pl;
		}
		modLodb = fs.lodb;
		modBakePresent = fs.bakePresent;
		qInfo().noquote() << fs.line;
		if ( fs.adopt ) {
			spec.plugins = fs.plugins;
			cellFarLodAdoptResources( fs.resources );
		} else if ( !fs.bakeRoots.isEmpty() ) {
			// not adopted, but the far field's own models still need the bake's roots
			const QString lend = cellFarLodLendRoots( fs.bakeRoots );
			liveLend = liveLendKey( fs.bakeRoots );
			farStackNote += QStringLiteral( "  " ) + lend + QLatin1Char( '\n' );
			qInfo().noquote() << lend;
		}
	}

	/* The mod picker's saved choice for this worldspace (cellmodpick.h); untouched, the plugin list stays
	 * what the cell asked. */
	QString modPickNote, modPickViewNote;
	if ( !chunk )
		cellModPickSetViewNote( nif, QString() );
	if ( !chunk && !spec.interior ) {
		const CellModApplied mp = cellModPickApply( spec.world, spec.plugins, modLodb, modBakePresent );
		spec.plugins = mp.plugins;
		cellFarLodAdoptResources( mp.resources );	// the MO2 profile's stack when the choice came from it
		modPickNote = QStringLiteral( "  " ) + mp.line + QLatin1Char( '\n' );
		modPickViewNote = mp.viewNote;
		qInfo().noquote() << mp.line;
	}
	const QByteArray liveStack = chunk ? QByteArray() : liveSigOf( spec.plugins, lodgenResources(), liveLend );
	if ( !chunk )	// lane SKYTOP1: the lookdev weather reads this cell's load order (the last plugin's record wins)
		wwLookdevSetCellPlugins( spec.plugins.split( QLatin1Char( ',' ), Qt::SkipEmptyParts ) );
	// lane BAKEINCR1: an exterior bake records every asset it reads, for its bakeincr.txt
	const bool incrRecord = !chunk && bakeExterior && !spec.interior && !cellGiFromWanted();
	if ( incrRecord )
		ProbeIncr::startRecording();

	// ---- the worldspace, or one interior cell
	// lane CELLSTREAM1: shared, so a streaming open can hand it on; a streamed cell reads the open's
	/* lane FARLIGHTMAP1: WW_CELL_KEEP_WORLD=1 (a whole-map walk) keeps the last worldspace index and hands it to the next
	 * open of the same plugins and world: the index is read-only to a build (its memo caches are pure), as a stream's is */
	static std::shared_ptr<EsmWorld> keptWorld;
	static QString keptKey;
	const bool keepWorld = !chunk && !spec.interior && qEnvironmentVariable( "WW_CELL_KEEP_WORLD" ) == QLatin1String( "1" );
	const QString worldKey = spec.plugins + QLatin1Char( '|' ) + spec.world.toLower();
	const bool worldKept = keepWorld && keptWorld && keptKey == worldKey;
	if ( !keepWorld )
		keptWorld.reset();
	std::shared_ptr<EsmWorld> worldOwn = chunk ? chunk->seed->world : worldKept ? keptWorld : std::make_shared<EsmWorld>();
	EsmWorld & world = *worldOwn;
	QString loadError;
	if ( chunk ) {
		// indexed once by the open
	} else if ( worldKept ) {
		// indexed by an earlier cell of the walk
	} else if ( spec.interior ) {
		if ( !world.loadInterior( spec.plugins, spec.interiorCell, &loadError ) )
			return fail( loadError.isEmpty()
				? QStringLiteral( "could not open interior %1" ).arg( spec.interiorCell ) : loadError );
	} else {
		const QString firstPlugin = spec.plugins.split( QLatin1Char( ',' ) ).first().trimmed();
		QString wsError;
		const QVector<QPair<quint32, QString>> worlds =
			EsmWorld::listWorldspaces( spec.plugins, &wsError );
		if ( worlds.isEmpty() )
			return fail( wsError.isEmpty()
				? QStringLiteral( "%1 names no worldspace" ).arg( firstPlugin ) : wsError );
		quint32 wsForm = 0;
		for ( const QPair<quint32, QString> & w : worlds ) {
			if ( w.second.compare( spec.world, Qt::CaseInsensitive ) == 0 ) {
				wsForm = w.first;
				break;
			}
		}
		if ( !wsForm ) {
			QStringList names;
			for ( int i = 0; i < worlds.size() && i < 12; i++ )
				names.append( worlds[i].second );
			return fail( QStringLiteral( "no worldspace called \"%1\"; this load order has %2 "
				"(first: %3)" ).arg( spec.world ).arg( worlds.size() )
				.arg( names.join( QLatin1String( ", " ) ) ) );
		}

		if ( !world.load( spec.plugins, wsForm, &loadError ) )
			return fail( loadError.isEmpty()
				? QStringLiteral( "could not index %1" ).arg( spec.world ) : loadError );
		if ( keepWorld ) {
			keptWorld = worldOwn;
			keptKey = worldKey;
		}
	}
	/* lane LANDSPEC7: the game loads a fixed world's cell only within uGridsToLoad / 2 of WCTR, so the open's block is
	 * fitted inside WCTR +- 2 (src/features/far-ground/landlodspec.h fixedBlock) before the camera, the far rings, the land-LOD block and
	 * the streamer read it. Red WW_LANDSPEC_RED=fixedopen: the asked block. LANDSPEC8: +- uGridsToLoad / 2 of the inis */
	QString fixedOpenNote;
	if ( !chunk && !spec.interior && LandLodSpec::fixedWorld( world.worldFlags() ) ) {
		const int ax = spec.cx, ay = spec.cy, an = spec.n;
		int fx = ax, fy = ay, fn = an;
		const int gh = cellGameGridHalf();
		const bool moved = LandLodSpec::fixedBlock( world.fixedCentreX(), world.fixedCentreY(), gh, fx, fy, fn );
		const bool red = wwEnv( "WW_LANDSPEC_RED" ) == "fixedopen";
		if ( moved && !red ) {
			spec.cx = fx;
			spec.cy = fy;
			spec.n = fn;
		}
		fixedOpenNote = QStringLiteral( "  landspec: fixed world, WCTR %1,%2 +-%3: asked %4,%5 n%6 -> %7\n" )
			.arg( world.fixedCentreX() ).arg( world.fixedCentreY() ).arg( gh )
			.arg( ax ).arg( ay ).arg( an )
			.arg( !moved ? QStringLiteral( "inside, kept" )
				: red ? QStringLiteral( "RED fixedopen: kept, %1,%2 n%3 is what the game loads" ).arg( fx ).arg( fy ).arg( fn )
				: QStringLiteral( "%1,%2 n%3" ).arg( fx ).arg( fy ).arg( fn ) );
		std::fprintf( stderr, "%s", qPrintable( fixedOpenNote.trimmed() + QLatin1Char( '\n' ) ) );
	}
	// lane CELLSPAWN1: where the window stands the camera when this open is a tab's first document (src/cellspawn.h)
	QString spawnNote = fixedOpenNote;
	float spawnXY[2] = { 0.0f, 0.0f };	// lane WEATHERBLEND5: the region weather's test point
	bool spawnAt = false;
	if ( !chunk ) {
		const CellSpawn spawn = cellSpawnCompute( world, spec, true );
		spawnAt = spawn.valid;
		spawnXY[0] = spawn.eye[0];
		spawnXY[1] = spawn.eye[1];
		cellSpawnPublish( nif, spawn );
		cellCamBoundsHome( nif, spawn.valid, spawn.eye, spawn.yawDeg );	// lane CAMGATE1: where a refused first view goes
		spawnNote += QStringLiteral( "  %1\n" ).arg( spawn.line() );
	}

	/* Models come from the spec's data root, else the first entry of the LOD panel's resource stack (one
	 * resolver). The notes say which answered, since both failures look identical in a picture. */
	QString dataRoot = chunk ? chunk->seed->dataRoot : spec.dataRoot;
	QString dataRootSource = QStringLiteral( "the spec" );
	if ( dataRoot.isEmpty() && !chunk ) {
		const QStringList stack = lodgenResourceSearchPaths();
		if ( !stack.isEmpty() ) {
			dataRoot = stack.first();
			dataRootSource = QStringLiteral( "the resource stack" );
		} else {
			dataRootSource = QStringLiteral( "nothing -- no data root and an empty resource stack" );
		}
	}

	/* lane LARGEREF3 (LARGEREF-FLAT, ruling a): over a flat far field (our rings flattened, or the game's .bto: cell masks
	 * only, no per-ref hide) the large refs are NOT drawn full outside their own cells: the far copy alone, the vanilla
	 * look. Decided here from the far build's own inputs (it runs after the cells). Red WW_CELL_LARGEREFS_RED=flatdouble:
	 * drawn full beside the far copy (LARGEREF1/2). A streamed cell takes the open's answer. */
	int largeRefFar = chunk ? chunk->seed->largeRefFar : 0;
	if ( !chunk && !spec.interior && CellFarHide::largeRefsWanted() ) {
		QStringList lrSearched;
		QString lrWhy;
		largeRefFar = cellFarLodObjectsFar( !cellFarLodl( cellLodWs( spec.world, &world ), dataRoot, lrSearched ).isEmpty(),
			&lrWhy );
		fprintf( stderr, "cell large refs: far objects %s: %s\n", qPrintable( lrWhy ),
			largeRefFar != int( LargeRef::Far::Flat ) ? "drawn full outside the block"
				: wwEnv( "WW_CELL_LARGEREFS_RED" ) == "flatdouble" ? "drawn full beside their far copies (RED flatdouble)"
				: wwEnv( "WW_CELL_LARGEREFS_RED" ) == "fixedflatnone" ? "the far copy alone outside their own cells (RED fixedflatnone)"
				: "placed, hidden after the far build where its map is flat (the far copy alone there)" );
	}

	int x0, y0, x1, y1;
	spec.rect( x0, y0, x1, y1 );
	// lane CELLSTREAM1: what the streamer is handed: the resolved spec (plugins after the far stack and the
	// mod pick), the data root, the world. The open itself welds no cell: an empty rectangle, no ground.
	auto seedPtr = std::make_shared<CellStreamSeed>();
	CellStreamSeed & seed = *seedPtr;
	if ( streamInit ) {
		seed.world = worldOwn;
		seed.spec = spec;
		seed.dataRoot = dataRoot;
		seed.largeRefFar = largeRefFar;	// lane LARGEREF3
		x1 = x0 - 1;
		y1 = y0 - 1;
		spec.terrain = spec.water = spec.grid = false;
	}
	if ( chunk && chunk->largeRef ) {	// lane LARGEREF2: a stream unit, one large ref (no cell, no ground)
		x1 = x0 - 1;
		y1 = y0 - 1;
		spec.terrain = spec.water = spec.grid = false;
	}
	CellSpeed::mark( "plugin index" );
	// lane CELLSTREAM1: a streamed cell fills its own tables; the view's are merged from the resident cells
	CellRefTable & refTable = chunk ? chunk->refs : cellRefTableMutable();

	// ---- the placements
	struct Placement
	{
		quint32 base = 0;
		Vector3 pos;
		Matrix rot;
		float scale = 1.0f;
		quint32 ref = 0;
		int part = -1;
		quint32 swap = 0;   //!< the MSWP this placement draws with (ref XMSP, else the base's MODS)
		quint32 xemi = 0;   //!< lane LIGHTS2 (XEMI1): XEMI's LIGH colour, 0x01RRGGBB (bit 24 = set); 0 none or a region
		int cellX = 0, cellY = 0;
		bool persistent = false;
		bool disabled = false;
		/* Carried whether or not the reader supplies them (0/false otherwise; the census says absent). */
		float storedRot[3] = { 0, 0, 0 };   //!< the euler as the plugin stores it, for the dump
		quint32 layerForm = 0;
		quint32 enableParentForm = 0;
		bool enableParentOppositeFlag = false;
		/*! Should this reference be in the object-LOD bake: true when its base (or, for a SCOL, any part's
		 *  base) carries a LOD model. Separates expected no-LOD refs from genuine orphans in the overlay. */
		bool expectLod = false;
		QString actorKey;   //!< a placed actor (src/cellactor.h); its shapes come from there
		bool cable = false;   //!< a placed cable (BNDS base); its tube is built (src/cellcable.h)
		WwCableSpec cableSpec;
		bool loadDoor = false;   //!< a door with a teleport (XTEL)
		//! lane PCMB1: a precombined mesh (its geometry is in world space: identity placement); `ref` is one of its refs
		QString pcmbModel;
		int pcmbMesh = -1;   //!< lane PCMB1: this ref went into precombined mesh #n, and is drawn by it once that loads
	};
	QVector<Placement> placements;
	QHash<QString, int> skippedByType;
	int refsRead = 0, refsDeleted = 0, refsHidden = 0, refsMarker = 0, refsNoBase = 0;
	// lane CABLES1: references carrying XBSD, on a BNDS base, placed as cables, detached, XBSD on another base
	int cableXbsd = 0, cableBnds = 0, cablePlaced = 0, cableDetached = 0, cableOtherBase = 0;
	QSet<quint32> seenRefs;
	/* lane LARGEREF4 (LARGEREF-FIXEDOPEN-MIXED): a fixed open's large refs outside the block (ref -> its own cell), each
	 * in buckets of its own (ref -> the blocks they wrote), hidden after the far build where the build's map says flat.
	 * Red WW_CELL_LARGEREFS_RED=fixedpermode: the mode alone, shared buckets. */
	QHash<quint32, QPair<int, int>> largeFixedCell;
	QHash<quint32, QVector<qint32>> largeFixedBlocks;
	const bool largeFixedPerMode = wwEnv( "WW_CELL_LARGEREFS_RED" ) == "fixedpermode";
	/* lane LARGEREF5 (LARGEREF-FIXEDOPEN-FLATMODE): a fixed open places every outside large ref, flat mode too; the far
	 * map then hides the flat ones, so a ref whose own cell the map calls None still shows. Red
	 * WW_CELL_LARGEREFS_RED=fixedflatnone: the mode alone (flat mode places none). */
	const bool largePlace = LargeRef::fixedPlaced( LargeRef::Far( largeRefFar ),
		streamInit || largeFixedPerMode || wwEnv( "WW_CELL_LARGEREFS_RED" ) == "fixedflatnone",
		wwEnv( "WW_CELL_LARGEREFS_RED" ) == "flatdouble" );

	/* The reference model is emptied here, right before the reads that fill it: the REFR loop runs before
	 * the pick table's clear further down. */
	refTable.clear();

	/* The cell's lights: every placed LIGH not deleted, with or without a model or a disabled start;
	 * WW_CELL_LIGHTS dumps it. */
	QVector<EsmRefr> lightRefs;
	QHash<quint32, bool> lightStartOff;	// lane GAPFIX1: each placed light's start state, its enable parent's included
	std::vector<CellDecalRef> decalRefs;   // placed decals, projected after the weld
	CellActors actors( world, dataRoot );  // placed actors, built at rest
	CellWeapons weapons( world, dataRoot );  // lane MISS1 (GAPLOOK2): placed weapons with their default parts
	int actorPlacements = 0;
	QHash<quint32, EsmRefr> primRefs;	// the refs carrying a primitive (a light's LightBoxLink target)
	/* A reference with an enable parent starts in the parent's state, inverted when "opposite"; a parent
	 * outside the loaded block counts as enabled. WW_CELL_REFS_RED=parent: the old rule that ignored it. */
	struct EnableFact { bool off; quint32 parent; bool opposite; };
	QHash<quint32, EnableFact> enableFacts;
	const QByteArray refsRed = wwEnv( "WW_CELL_REFS_RED" );
	auto startsDisabled = [&]( const EsmRefr & r ) {
		bool off = r.initiallyDisabled;
#ifdef ESM_HAS_CELL_FIELDS
		if ( refsRed == "parent" )
			return r.enableParent && r.enableParentOpposite ? !off : off;
		bool flip = false, opposite = r.enableParentOpposite;
		quint32 up = r.enableParent;
		for ( int hop = 0; up && hop < 16; hop++ ) {
			flip ^= opposite;
			const auto it = enableFacts.constFind( up );
			if ( it == enableFacts.constEnd() ) {
				off = false;
				break;
			}
			off = it->off;
			up = it->parent;
			opposite = it->opposite;
		}
		if ( r.enableParent )
			off = off != flip;
#endif
		return off;
	};
	/* lane LIGHTBOOTH1 (the light test booth; a harness pin, never a user toggle): WW_CELL_BOOTH = <ref form id
	 * hex>[,...] keeps ONLY those references of the opened cell -- meshes and lights alike -- so one fixture and its
	 * own lights stand alone (the booth adds the flat ground and the even air: WW_LOOKDEV_GROUND, WW_CELL_BOOTH_AIR).
	 * Every other reference is dropped before anything reads it: no row, no light, no shadow caster, no GI soup.
	 * Unset: no change. */
	QSet<quint32> boothRefs;
	for ( const QByteArray & t : wwEnv( "WW_CELL_BOOTH" ).split( ',' ) ) {
		bool ok = false;
		const quint32 id = t.trimmed().toUInt( &ok, 16 );
		if ( ok && id )
			boothRefs.insert( id );
	}
	int boothDropped = 0;
	QSet<quint32> boothSeen;
	/* lane LIGHTS2 (XEMI1): a reference's XEMI names a LIGH (its colour; the game returns the light's colour member, read
	 * here as DATA bytes / 255) or a REGN (a region colour the plugin does not state for FO4: counted, not drawn). */
	int xemiRefs = 0, xemiLigh = 0, xemiOther = 0, xemiRegn = 0;
	auto xemiOf = [&]( quint32 form ) -> quint32 {
		if ( !form )
			return 0;
		xemiRefs++;
		const EsmLight & el = world.light( form );
		if ( !el.exists ) {
			// lane LIGHTS3 (XEMI-REGN): a region gives its weather's Effect Lighting at the hour (look row of its own)
			const ESMFile::ESMRecord * rr = world.plugin() ? world.plugin()->findRecord( form ) : nullptr;
			if ( rr && *rr == "REGN" ) {
				xemiRegn++;
				return wwCellXemiRegionCode( form );
			}
			xemiOther++;
			return 0;
		}
		xemiLigh++;
		return 0x01000000U | ( quint32( el.color[0] ) << 16 ) | ( quint32( el.color[1] ) << 8 ) | quint32( el.color[2] );
	};
	auto pushRefr = [&]( const EsmRefr & r, int cellX, int cellY, bool persistent ) {
		if ( !boothRefs.isEmpty() ) {
			if ( !boothRefs.contains( r.formID ) ) {
				boothDropped++;
				return;
			}
			boothSeen.insert( r.formID );
		}
		refsRead++;
		if ( !r.deleted && std::memcmp( &r.baseType, "LIGH", 4 ) == 0 ) {
			lightRefs.append( r );
			lightStartOff.insert( r.formID, refsRed == "lightparent" ? r.initiallyDisabled : startsDisabled( r ) );	// red: the old rule
		}
		if ( !r.deleted && r.hasPrim )
			primRefs.insert( r.formID, r );

		/* The reference model: recorded at the top of the one funnel every REFR passes, before any drawing
		 * decision, so lights, markers, deleted and disabled refs all get a row. Each early return below sets
		 * the fate, so the census and the panel give the same reason. */
		CellRefEntry ref;
		ref.refForm = r.formID;
		ref.baseForm = r.base;
		ref.baseType = r.baseType;
		for ( int k = 0; k < 3; k++ ) {
			ref.pos[k] = r.pos[k];
			ref.rot[k] = r.rot[k];
		}
		ref.scale = r.scale;
		ref.cellX = cellX;
		ref.cellY = cellY;
		ref.persistent = persistent;
		ref.initiallyDisabled = r.initiallyDisabled;
#ifdef ESM_HAS_CELL_FIELDS
		ref.layer = r.layer;
		ref.enableParent = r.enableParent;
		ref.enableParentOpposite = r.enableParentOpposite;
#endif
		if ( r.base ) {
			const EsmLodBase & rb = world.lodBase( r.base );
			ref.baseEdid = rb.edid;
			ref.model = rb.model;
		}
		const int refRow = refTable.append( ref );

		if ( r.deleted ) {
			refsDeleted++;
			refTable.setFate( refRow, CellRefFate::Deleted );
			return;
		}
		if ( !r.base ) {
			refsNoBase++;
			refTable.setFate( refRow, CellRefFate::NoBase );
			return;
		}
		// the state the plugin starts the reference in (startsDisabled above); what a quest does
		// to an enable marker later is a runtime fact and is not simulated. The panel shows both facts.
		const bool disabled = startsDisabled( r );
		if ( disabled && !spec.showDisabled ) {
			refsHidden++;
			refTable.setFate( refRow, CellRefFate::Disabled );
			return;
		}
		const EsmLodBase & lb = world.lodBase( r.base );
		const bool isScol = std::memcmp( &r.baseType, "SCOL", 4 ) == 0;
		/* lane CABLES1: A CABLE. Its base (BNDS) has no model: the tube is built from the reference's XBSD and
		 * the base's look, in the reference's frame, and then placed like any static. WW_CELL_CABLES_RED=off
		 * leaves it to the "no model" row below, as before the lane. */
		if ( r.hasSpline )
			cableXbsd++;
		if ( std::memcmp( &r.baseType, "BNDS", 4 ) == 0 ) {
			cableBnds++;
			if ( wwCellCablesOn() && r.hasSpline && world.bendable( r.base ).exists ) {
				Placement out;
				out.base = r.base;
				out.pos = Vector3( r.pos[0], r.pos[1], r.pos[2] );
				out.rot.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
				out.scale = r.scale;
				out.ref = r.formID;
				out.cellX = cellX;
				out.cellY = cellY;
				out.persistent = persistent;
				out.disabled = disabled;
				for ( int k = 0; k < 3; k++ ) {
					out.storedRot[k] = r.rot[k];
					out.cableSpec.half[k] = r.splineHalf[k];
				}
#ifdef ESM_HAS_CELL_FIELDS
				out.layerForm = r.layer;
				out.enableParentForm = r.enableParent;
				out.enableParentOppositeFlag = r.enableParentOpposite;
#endif
				out.cable = true;
				out.cableSpec.slack = r.splineSlack;
				out.cableSpec.thickness = r.splineThickness;
				out.cableSpec.detached = r.splineDetached;
				cablePlaced++;
				cableDetached += r.splineDetached ? 1 : 0;
				placements.append( out );
				return;
			}
		} else if ( r.hasSpline ) {
			cableOtherBase++;   // an XBSD on a base that is not a BNDS (vanilla: STATs with zero extents): its own model
		}
		if ( std::memcmp( &r.baseType, "TXST", 4 ) == 0 ) {   // a decal; its fate is set after the weld
			CellDecalRef d;
			d.form = r.formID;
			d.base = r.base;
			for ( int k = 0; k < 3; k++ ) {
				d.pos[k] = r.pos[k];
				d.rot[k] = r.rot[k];
			}
			d.refRow = refRow;
			decalRefs.push_back( d );
			return;
		}
		if ( !isScol && lb.model.isEmpty() ) {
			skippedByType[CellPickTable::typeName( r.baseType )]++;
			refTable.setFate( refRow, CellRefFate::NoModel );
			return;
		}
		if ( !isScol && !spec.showMarkers && isMarkerModel( lb.model ) ) {
			refsMarker++;
			refTable.setFate( refRow, CellRefFate::Marker );
			return;
		}
		Matrix rm;
		rm.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
		const Vector3 rp( r.pos[0], r.pos[1], r.pos[2] );
		if ( isScol ) {
			int scolPart = 0;
			/* A collection is in the bake if any one part's base carries a LOD model; the whole collection
			 * shares the reference's form id, so this is a property of the reference. */
			bool anyPartLod = false;
			for ( const EsmScolPart & part : world.scolParts( r.base ) ) {
				if ( world.lodBase( part.base ).hasLod ) {
					anyPartLod = true;
					break;
				}
			}
			for ( const EsmScolPart & part : world.scolParts( r.base ) ) {
				for ( const EsmScolPlacement & pl : part.placements ) {
					Matrix pm;
					pm.fromEuler( -pl.rot[0], -pl.rot[1], -pl.rot[2] );
					Placement out;
					out.base = part.base;
					out.pos = rp + rm * ( Vector3( pl.pos[0], pl.pos[1], pl.pos[2] ) * r.scale );
					out.rot = rm * pm;
					out.scale = r.scale * pl.scale;
					out.ref = r.formID;
					out.part = scolPart++;
					out.cellX = cellX;
					out.cellY = cellY;
					out.persistent = persistent;
					out.disabled = disabled;
					out.expectLod = anyPartLod;
					for ( int k = 0; k < 3; k++ )
						out.storedRot[k] = r.rot[k];
#ifdef ESM_HAS_CELL_FIELDS
					out.layerForm = r.layer;
					out.enableParentForm = r.enableParent;
					out.enableParentOppositeFlag = r.enableParentOpposite;
#endif
					out.swap = r.materialSwap ? r.materialSwap : world.lodBase( part.base ).materialSwap;
					out.xemi = xemiOf( r.emittance );
					placements.append( out );
				}
			}
			return;
		}
		Placement out;
		out.base = r.base;
		out.pos = rp;
		out.rot = rm;
		out.scale = r.scale;
		out.ref = r.formID;
		out.cellX = cellX;
		out.cellY = cellY;
		out.persistent = persistent;
		out.disabled = disabled;
		out.expectLod = lb.hasLod;
		for ( int k = 0; k < 3; k++ )
			out.storedRot[k] = r.rot[k];
#ifdef ESM_HAS_CELL_FIELDS
		out.layerForm = r.layer;
		out.enableParentForm = r.enableParent;
		out.enableParentOppositeFlag = r.enableParentOpposite;
#endif
		out.swap = r.materialSwap ? r.materialSwap : lb.materialSwap;
		out.xemi = xemiOf( r.emittance );
		out.loadDoor = r.teleport != 0;
		placements.append( out );
	};

	QVector<EsmRefr> actorRefs;   // lane PLACED1
	if ( spec.interior ) {
		actorRefs = actors.references();
	} else if ( wwLookOn( WwLook::ActorsOutdoors ) ) {
		// lane GAPLOOK2: the block's own cells, then the persistent cell's actors standing in the block
		for ( int y = y0; y <= y1; y++ )
			for ( int x = x0; x <= x1; x++ )
				actorRefs += actors.referencesIn( world.cellChildGroups( x, y ) );
		const float box[4] = { float( x0 ) * CELL_UNITS, float( y0 ) * CELL_UNITS, float( x1 + 1 ) * CELL_UNITS,
			float( y1 + 1 ) * CELL_UNITS };
		actorRefs += actors.referencesIn( world.persistentChildGroups(), box );
	}
	// red WW_CELL_ACTORS_OUT_RED=lift (read per build): outdoor actors stand 256 units up
	const float actorLift = !spec.interior && wwEnvStr( "WW_CELL_ACTORS_OUT_RED" ) == QLatin1String( "lift" ) ? 256.0f : 0.0f;
	auto pushActor = [&]( const EsmRefr & r, int cellX, int cellY ) {
		Placement out;
		if ( !actors.place( r, startsDisabled( r ) && !spec.showDisabled, out.actorKey, out.scale ) )
			return;
		out.base = r.base;
		out.pos = Vector3( r.pos[0], r.pos[1], r.pos[2] + actorLift );
		out.rot.fromEuler( -r.rot[0], -r.rot[1], -r.rot[2] );
		out.ref = r.formID;
		out.cellX = cellX;
		out.cellY = cellY;
		for ( int k = 0; k < 3; k++ )
			out.storedRot[k] = r.rot[k];
		placements.append( out );
		actorPlacements++;
	};
	// every reference's enable facts, before the first one is placed (a parent may come later)
	{
		auto note = [&]( const QVector<EsmRefr> & refs ) {
#ifdef ESM_HAS_CELL_FIELDS
			for ( const EsmRefr & r : refs )
				enableFacts.insert( r.formID, EnableFact{ r.initiallyDisabled, r.enableParent, r.enableParentOpposite } );
#else
			Q_UNUSED( refs );
#endif
		};
		if ( spec.interior ) {
			note( world.interiorRefrs() );
			note( actorRefs );   // a placed actor has a start state too, and may be a parent
		} else {
			// lane CELLSTREAM1: a streamed cell takes the facts of the 5x5 round it, as the fixed block does
			const int fx0 = chunk ? chunk->facts[0] : x0, fy0 = chunk ? chunk->facts[1] : y0;
			const int fx1 = chunk ? chunk->facts[2] : x1, fy1 = chunk ? chunk->facts[3] : y1;
			for ( int y = fy0; y <= fy1; y++ )
				for ( int x = fx0; x <= fx1; x++ )
					if ( world.hasCell( x, y ) )
						note( world.refrs( x, y ) );
			/* lane GLOWHAZE1: the world's persistent refs are always loaded in the game, wherever they stand, so a
			 * parent outside the block still gives its state (Sanctuary: five MistLargeRoundDustyBrightish02 under the
			 * initially-disabled marker VideoTempClouds one cell north drew as a white glow). Red
			 * WW_CELL_REFS_RED=persistbox: only the block's persistent refs, as before. */
			if ( refsRed == "persistbox" )
				note( world.persistentRefrsIn( float( fx0 ) * CELL_UNITS, float( fy0 ) * CELL_UNITS,
					float( fx1 + 1 ) * CELL_UNITS, float( fy1 + 1 ) * CELL_UNITS ) );
			else
				note( world.persistentRefrsIn( -1e30f, -1e30f, 1e30f, 1e30f ) );
			note( actorRefs );   // lane GAPLOOK2: outdoor actors (empty with the row off)
		}
	}

	int cellsWithData = 0;
	if ( spec.interior ) {
		// one interior cell, persistent and temporary refs together
		cellsWithData = 1;
		CellBlockEntry block;
		block.cx = 0;
		block.cy = 0;
		block.cellForm = world.interior().cellForm;
		block.edid = world.interior().edid;
		refTable.addCell( block );
		for ( const EsmRefr & r : world.interiorRefrs() )
			pushRefr( r, 0, 0, false );
		/* the placed actors. They are not REFRs: they stay out of the reference
		 * list, the REFR counts and the placement dump, and have their own census line. */
		for ( const EsmRefr & r : actorRefs )
			pushActor( r, 0, 0 );
	} else {
		for ( int y = y0; y <= y1; y++ ) {
			for ( int x = x0; x <= x1; x++ ) {
				if ( !world.hasCell( x, y ) )
					continue;
				cellsWithData++;

				/* The loaded-cells list: one row per grid position in the block that has a CELL record, named by
				 * its EDID. */
				CellBlockEntry block;
				block.cx = x;
				block.cy = y;
				block.cellForm = world.cellForm( x, y );
				block.edid = world.cellEditorId( x, y );
				refTable.addCell( block );

				for ( const EsmRefr & r : world.refrs( x, y ) ) {
					seenRefs.insert( r.formID );
					pushRefr( r, x, y, false );
				}
			}
		}
		// the worldspace's persistent cell, grid-filtered to the block
		{
			const float minX = float( x0 ) * CELL_UNITS;
			const float minY = float( y0 ) * CELL_UNITS;
			const float maxX = float( x1 + 1 ) * CELL_UNITS;
			const float maxY = float( y1 + 1 ) * CELL_UNITS;
			for ( const EsmRefr & r : world.persistentRefrsIn( minX, minY, maxX, maxY ) ) {
				if ( seenRefs.contains( r.formID ) )
					continue;
				const int cx = int( std::floor( r.pos[0] / CELL_UNITS ) );
				const int cy = int( std::floor( r.pos[1] / CELL_UNITS ) );
				pushRefr( r, cx, cy, true );
			}
		}
		/* lane GEOLOD1 (LARGEREF1): the large refs (WRLD RNAM) the block's cells list draw full wherever they stand, as the
		 * game draws them while a listing cell is loaded (src/features/far-lod/largeref.h); their far rows hide as a loaded cell's do.
		 * Off by default (the game's bDisableLargeRefs is 1); WW_CELL_LARGEREFS=1 or the game's inis turn it on. The
		 * streamed view draws them in units of their own (lane LARGEREF2, src/cellstream.cpp). */
		{
			QVector<quint32> large;
			if ( chunk && chunk->largeRef ) {	// lane LARGEREF2: a stream unit places its one ref (src/cellstream.cpp)
				EsmRefr r;
				bool pers = false;
				if ( world.refrByForm( chunk->largeRef, chunk->cx, chunk->cy, r, &pers ) ) {
#ifdef ESM_HAS_CELL_FIELDS
					if ( !enableFacts.contains( r.formID ) )
						enableFacts.insert( r.formID, EnableFact{ r.initiallyDisabled, r.enableParent, r.enableParentOpposite } );
#endif
					pushRefr( r, int( std::floor( r.pos[0] / CELL_UNITS ) ), int( std::floor( r.pos[1] / CELL_UNITS ) ), pers );
				}
			}
			if ( !chunk && CellFarHide::largeRefsWanted() && largePlace ) {	// lane LARGEREF3/5: the far map decides after
				int missing = 0, persist = 0, farthest = 0;
				for ( const LargeRef::Row & lr : LargeRef::outside( world.largeRefRows(), x0, y0, x1, y1 ) ) {
					EsmRefr r;
					bool pers = false;
					if ( seenRefs.contains( lr.ref ) )
						continue;
					if ( !world.refrByForm( lr.ref, lr.rx, lr.ry, r, &pers ) ) {
						missing++;
						continue;
					}
					seenRefs.insert( r.formID );
#ifdef ESM_HAS_CELL_FIELDS
					if ( !enableFacts.contains( r.formID ) )
						enableFacts.insert( r.formID, EnableFact{ r.initiallyDisabled, r.enableParent, r.enableParentOpposite } );
#endif
					const int cx = int( std::floor( r.pos[0] / CELL_UNITS ) );
					const int cy = int( std::floor( r.pos[1] / CELL_UNITS ) );
					farthest = std::max( farthest, std::max( std::max( x0 - cx, cx - x1 ), std::max( y0 - cy, cy - y1 ) ) );
					persist += pers ? 1 : 0;
					pushRefr( r, cx, cy, pers );
					large << r.formID;
					if ( !streamInit && !largeFixedPerMode )	// lane LARGEREF4 (LARGEREF-FIXEDOPEN-MIXED)
						largeFixedCell.insert( r.formID, qMakePair( lr.rx, lr.ry ) );
				}
				fprintf( stderr, "cell large refs: %d drawn full outside the block (%d persistent), farthest %d cells; "
					"%d listed refs not found; %d RNAM rows in the world\n", int( large.size() ), persist, farthest, missing,
					int( world.largeRefRows().size() ) );
			}
			if ( !chunk )
				CellFarHide::setExtraRefs( nif, large );
		}
		// lane GAPLOOK2: outdoor actors, as the interior's (not REFRs: their own census line)
		for ( const EsmRefr & r : actorRefs )
			pushActor( r, int( std::floor( r.pos[0] / CELL_UNITS ) ), int( std::floor( r.pos[1] / CELL_UNITS ) ) );
	}

	/* Per-cell counts are a walk of the reference table after every fate is settled, not a second set of
	 * counters, so they cannot disagree with the rows the list shows. */
	refTable.tallyCells();

	// ---- the document
	if ( !chunk && !nif->createNew( 0x14020007, 12, 130 ) )
		return fail( QStringLiteral( "could not create a Fallout 4 document" ) );
	if ( !chunk )
		nif->holdUpdates( true );
	/* An ordinary NiNode root: a BSOrderedNode root would mark every node presorted and sort the whole
	 * transparent pass by block number instead of depth. Only the land shapes go under one (`iGround`). */
	QModelIndex iRoot;
	if ( !chunk ) {
		iRoot = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
		nif->set<QString>( iRoot, "Name", QStringLiteral( "%1 %2,%3 %4x%4" )
			.arg( spec.world ).arg( spec.cx ).arg( spec.cy ).arg( spec.n ) );
		nif->set<quint32>( iRoot, "Flags", 14 );
		nif->set<float>( iRoot, "Scale", 1.0f );
	}

	Vector3 origin( float( spec.cx ) * CELL_UNITS + CELL_UNITS * 0.5f,
		float( spec.cy ) * CELL_UNITS + CELL_UNITS * 0.5f, 0.0f );
	if ( spec.interior && placements.size() > actorPlacements ) {
		// an interior has no grid; centre the welded scene on its placements
		double sx = 0, sy = 0;
		for ( const Placement & p : placements ) {
			if ( !p.actorKey.isEmpty() )
				continue;   // the centre stays where the REFRs put it
			sx += p.pos[0];
			sy += p.pos[1];
		}
		const int n = int( placements.size() ) - actorPlacements;
		origin = Vector3( float( sx / n ), float( sy / n ), 0.0f );
	}

	if ( chunk )
		origin = chunk->seed->origin;   // lane CELLSTREAM1: every streamed cell shares the open's origin

	/* lane PCMB1: THE PRECOMBINED MESHES (src/features/near/cellpcmb.h), drawn merged as the game draws them. Each
	 * loaded CELL's XCRI lists its meshes (meshes\precombined\<cell & 0xFFFFFF>_<key>_oc.nif) and the refs each one
	 * replaced. A mesh is one static placement (its vertices are in world space) when none of its refs is stale -- the
	 * previs rule's `moved` against the plugin of the winning CELL record: a later plugin moved, scaled, deleted or
	 * disabled it. A mesh with one stale ref is not drawn at all (it still holds that ref's old geometry) and its
	 * refs stay. The refs of a drawn mesh are left out once it has loaded; a missing or unreadable mesh leaves them
	 * drawn. Red WW_CELL_PCMB_RED=refs: no mesh, every ref drawn (the code before the lane). */
	struct PcmbMesh
	{
		QString model;
		bool drawn = false;
	};
	std::vector<PcmbMesh> pcmbMeshes;
	EsmLodBase pcmbBase;	// what a precombined placement stands on: a static with no base form
	std::memcpy( &pcmbBase.type, "STAT", 4 );
	pcmbBase.edid = QStringLiteral( "(precombined)" );
	const bool pcmbRed = WwPcmb::redRefs();
	int pcmbCells = 0, pcmbKeys = 0, pcmbStale = 0, pcmbOrphans = 0, pcmbTagged = 0;
	{
		QHash<quint32, int> pcmbOfRef;	// a ref -> the mesh that replaced it
		auto pcmbCell = [&]( quint32 form, int cx, int cy ) {
			const EsmCellPrevis c = world.cellPrevis( form );
			if ( !c.exists || c.combinedMeshKeys.isEmpty() || c.combinedRefKeys.size() != c.combinedRefIds.size() )
				return;
			pcmbCells++;
			pcmbKeys += int( c.combinedMeshKeys.size() );
			QHash<quint32, EsmRefSource> srcOf;
			const QVector<quint32> groups = spec.interior ? world.interiorChildGroups() : world.cellChildGroups( cx, cy );
			for ( const EsmRefSource & r : world.refSources( groups ) )
				srcOf.insert( r.form, r );
			const std::vector<std::uint32_t> keys( c.combinedMeshKeys.begin(), c.combinedMeshKeys.end() );
			const std::vector<std::uint32_t> pairKey( c.combinedRefKeys.begin(), c.combinedRefKeys.end() );
			std::vector<bool> pairStale( pairKey.size(), false );
			const std::vector<bool> fileOk( keys.size(), true );	// a file is judged by its load, below
			for ( int k = 0; k < c.combinedRefIds.size(); k++ ) {
				const auto it = srcOf.constFind( c.combinedRefIds[k] );
				if ( it == srcOf.constEnd() )
					continue;
				const quint32 settled = it->settled == WwPrevisRule::RefSrc::kUnknown ? it->src : it->settled;
				pairStale[size_t( k )] = it->owner <= c.srcFile && settled > c.srcFile;
			}
			const WwPcmb::Plan pl = WwPcmb::plan( keys, pairKey, pairStale, fileOk, pcmbRed );
			pcmbStale += pl.staleMeshes;
			pcmbOrphans += pl.orphanPairs;
			std::vector<int> meshAt( keys.size(), -1 );
			for ( size_t m = 0; m < keys.size(); m++ ) {
				if ( !pl.meshDrawn[m] )
					continue;
				meshAt[m] = int( pcmbMeshes.size() );
				PcmbMesh pm;
				pm.model = QStringLiteral( "meshes\\precombined\\%1_%2_oc.nif" ).arg( form & 0xFFFFFFu, 8, 16, QLatin1Char( '0' ) )
					.arg( keys[m], 8, 16, QLatin1Char( '0' ) );
				Placement out;
				out.pcmbModel = pm.model;
				out.cellX = cx;
				out.cellY = cy;
				for ( size_t k = 0; k < pairKey.size(); k++ ) {	// the run's ref is one of its refs: the tome governs it
					if ( pairKey[k] == keys[m] ) {
						out.ref = c.combinedRefIds[int( k )];
						break;
					}
				}
				pcmbMeshes.push_back( pm );
				placements.append( out );
			}
			for ( size_t k = 0; k < pairKey.size(); k++ ) {
				if ( !pl.skipRef[k] )
					continue;
				for ( size_t m = 0; m < keys.size(); m++ ) {
					if ( keys[m] == pairKey[k] ) {
						pcmbOfRef.insert( c.combinedRefIds[int( k )], meshAt[m] );
						break;
					}
				}
			}
		};
		if ( !pcmbRed ) {
			if ( spec.interior ) {
				pcmbCell( world.interior().cellForm, 0, 0 );
			} else {
				for ( int y = y0; y <= y1; y++ )
					for ( int x = x0; x <= x1; x++ )
						if ( world.hasCell( x, y ) )
							pcmbCell( world.cellForm( x, y ), x, y );
			}
		}
		for ( Placement & p : placements ) {
			if ( !p.pcmbModel.isEmpty() || !p.actorKey.isEmpty() )
				continue;
			const auto it = pcmbOfRef.constFind( p.ref );
			if ( it != pcmbOfRef.constEnd() ) {
				p.pcmbMesh = it.value();
				pcmbTagged++;
			}
		}
	}

	CellPickTable & picks = chunk ? chunk->picks : cellPickTableMutable();
	picks.clear();

	/* The .lodi identity groups, read once per build so CellOverlay::Identity can color a reference by its
	 * LOD group. An absent, old or unreadable bake is not an error: every reference draws grey. */
	QHash<quint32, CellIdentity> identity;
	CellIdentityCensus identityCensus;
	QString identityError;
	if ( !spec.lodiPath.isEmpty() )
		cellIdentityLoad( spec.lodiPath, identity, &identityCensus, &identityError );

	QHash<QString, Bucket> buckets;
	std::vector<ProbePoint> liveProbes;	// lane LIVESET1: the placed probes, for a live Show probes
	QHash<QString, std::vector<NativeSrcShape>> modelCache;
	QSet<QString> modelsFailed;
	QHash<quint64, int> overlayLegend;      // key -> placements
	int drawn = 0, modelLoads = 0;
	// the material facts the census states
	int shapesFromEffectMat = 0;            //!< drawn from a `.bgem`'s base map
	int shapesUnreadableMat = 0;            //!< named a material, nothing resolved: neutral grey
	int blendBuckets = 0;                   //!< 2026-10-01: blended (glass) buckets
	int effectBuckets = 0;                  //!< 2026-10-01: BGEM buckets drawn by the effect shader
	int inlineFxBuckets = 0;                //!< BGEM-less effect buckets, the source block written back
	int refractBuckets = 0;                 //!< Refraction-flagged buckets, drawn by the refraction preview
	int decalFlagBuckets = 0, decalFlagShapes = 0;   //!< lighting buckets keeping the model's decal flags
	// lane GAPFIX1 red (gates only): the welded lighting shapes drop the model's decal flags again
	const bool fxdNoFlag = wwEnv( "WW_CELL_FXD_RED" ).trimmed() == "noflag";
	/* billboard shapes turned to the camera, and those welded flat (the red
	 * WW_CELL_GLOW_RED=1 welds all of them, as before; past the cap the rest weld flat too). */
	const bool glowRed = wwEnvInt( "WW_CELL_GLOW_RED" ) != 0;
	const int glowCap = 8192;
	int billboardShapes = 0, billboardFlat = 0;
	// in an interior a lit effect shape (the effect-lighting flag) takes a bucket per placement, because the
	// game lights it with its MODEL's four placed lights (src/features/lights/cellfxlit.h).
	const bool fxLitOn = spec.overlay == CellOverlay::None;
	const int fxLitCap = 4096;
	int fxLitModels = 0, fxLitShapes = 0;
	const bool treeWindOn = wwCellTreeWindBuild();   // lane WINDTREE1 (WW_CELL_TREEWIND=1)
	int treeWindModels = 0, treeWindShapes = 0, treeWindLeaf = 0;
	QHash<QString, std::array<float, 4>> fxLitBound;   // a loaded model's bounding sphere, model space
	/* lane LIGHTS2 (XEMI1): a placement's emittance colour on the shapes that ask for it (External Emittance): a lighting
	 * shape's emissive colour is replaced, an UNLIT effect is tinted (lit effect variants never read it). Read at build. */
	const bool xemiOn = wwLookOn( WwLook::PlacementEmittance ) && spec.overlay == CellOverlay::None;
	const bool xemiRegnOn = wwLookOn( WwLook::RegionEmittance ) && spec.overlay == CellOverlay::None;   // lane LIGHTS3
	const bool xemiGiOn = wwLookOn( WwLook::BounceEmittance );   // lane LIGHTS5: read once; the other state rides the soup
	const bool xemiBuild = spec.overlay == CellOverlay::None;   // lane LIGHTS4: registered always; the rows are read at draw time
	int xemiShapesLit = 0, xemiShapesFx = 0, xemiNoFlag = 0;
	int xemiLitFx = 0;   // lane REDFIX1: lit effect shapes on XEMI placements (skipped by rule, now counted)
	if ( !chunk ) {
		wwCellFxLitBegin( nif );
		wwCellXemiBegin( nif );
		wwCellCullBegin( nif );
	}

	/* Previs and occlusion: each loaded CELL's RVIS/VISI/PCMB/XCRI/XPRI, each block's previs file
	 * `vis/<plugin>/<RVIS>.uvd` (an Umbra tome), and the occlusion primitives, rooms and portals, handed to
	 * gl/cellcull; the Previs row applies them to the camera pass only (casters always cast). */
	std::vector<ProbeVolumeMarker> volMarkers;   // lane VOLFIT1: rooms and portals, evidence for the Space stage
	if ( !chunk ) {   // lane CELLSTREAM1: previs for streamed cells is an open item
		WwPrevisScene pv;
		pv.interior = spec.interior;	// lane PERFFIX4: interiors take previs whatever the row
		std::map<std::pair<int, int>, std::array<int, 3>> markerCells;	// lane PERFFIX4: rooms, portals, occluders a cell
		int planes = 0, boxes = 0, linked = 0, toOutside = 0, prevDisabled = 0;
		QList<quint32> primKeys = primRefs.keys();
		std::sort( primKeys.begin(), primKeys.end() );
		for ( const quint32 key : primKeys ) {
			const EsmRefr & r = primRefs[key];
			const bool occ = r.base == 0x17U && ( r.primType == 1 || r.primType == 3 );	// PlaneMarker
			const bool room = r.base == 0x1FU && r.primType == 1;					// RoomMarker
			const bool portal = r.base == 0x20U && r.primType == 3;				// PortalMarker
			if ( !occ && !room && !portal )
				continue;
			if ( startsDisabled( r ) ) {
				prevDisabled++;	// a disabled marker culls nothing in game
				continue;
			}
			WwPrevisBox x;
			x.c = Vector3( r.pos[0], r.pos[1], r.pos[2] );	// world units: cell shapes carry the origin as their translation
			cellPrimAxes( r.rot, x.ax );
			for ( int k = 0; k < 3; k++ )
				x.half[k] = std::max( std::abs( r.primHalf[k] ) * r.scale, 1.0f );
			x.type = int( r.primType );
			x.ref = r.formID;
			x.from = r.portalFrom;
			x.to = r.portalTo;
			for ( const quint32 l : r.linkedRooms )
				x.linked.push_back( l );
			if ( room || portal ) {
				ProbeVolumeMarker vm;
				vm.type = room ? 1 : 2;
				for ( int k = 0; k < 3; k++ ) {
					vm.c[k] = x.c[k];
					vm.half[k] = x.half[k];
					for ( int q = 0; q < 3; q++ )
						vm.ax[k][q] = x.ax[k][q];
				}
				vm.ref = x.ref;
				vm.from = x.from;
				vm.to = x.to;
				volMarkers.push_back( vm );
			}
			{
				const std::pair<int, int> mc = spec.interior ? std::make_pair( 0, 0 )
					: std::make_pair( int( std::floor( r.pos[0] / CELL_UNITS ) ), int( std::floor( r.pos[1] / CELL_UNITS ) ) );
				auto & mk = markerCells.try_emplace( mc, std::array<int, 3>{ 0, 0, 0 } ).first->second;
				mk[room ? 0 : portal ? 1 : 2]++;
			}
			if ( occ ) {
				( r.primType == 3 ? planes : boxes )++;
				pv.occluders.push_back( std::move( x ) );
			} else if ( room ) {
				linked += int( x.linked.size() );
				pv.rooms.push_back( std::move( x ) );
			} else {
				toOutside += ( !x.from || !x.to ) ? 1 : 0;
				pv.portals.push_back( std::move( x ) );
			}
		}
		fprintf( stderr, "cell previs scene: occluders %d (planes %d, boxes %d), rooms %d (linked %d), portals %d "
			"(to outside %d), %d disabled markers left out; Previs row %s%s\n", int( pv.occluders.size() ), planes,
			boxes, int( pv.rooms.size() ), linked, int( pv.portals.size() ), toOutside, prevDisabled,
			wwCellPrevisOn() ? "on" : "off", wwCellPrevisRed() == 1 ? " RED=casters" : "" );
		wwCellPrevisSet( nif, std::move( pv ) );

		// the cells' previs fields, grouped by the block that holds their visibility
		std::map<quint32, std::vector<std::pair<int, int>>> blocks;
		// each block's XCRI refs with their cell's code (bits 14..23 of a combined id; interiors 0)
		std::map<quint32, std::vector<std::pair<std::uint32_t, std::uint32_t>>> blockComb;
		std::vector<WwUmbraBlockIn> umbraIn;
		int cellsRead = 0, cellsRvis = 0, cellsVisi = 0, cellsPcmb = 0;
		quint64 combRefs = 0, combMeshes = 0, previsRefs = 0;
		/* lane PERFFIX4: per cell, is the tome its refs were baked against still true? (src/features/near/cellprevisrule.h) The
		 * writer = the winning CELL record's plugin when it carries XPRI / VISI; any ref whose winning version comes
		 * from a later plugin makes the block's tome stale. */
		struct PrevisCensus
		{
			quint32 form = 0, owner = 0, writer = 0, tomePlugin = 0xFFFFFFFFu;
			int cx = 0, cy = 0, refs = 0;
			bool fields = false;
			std::vector<WwPrevisRule::RefSrc> refsv;
			WwPrevisRule::Stale st;
		};
		std::vector<PrevisCensus> census;
		std::map<quint32, bool> blockStale;
		// lane PERFFIX4 (PREVISSTALE2): WW_CELL_UMBRA_RED=anyedit = every later add / override makes the tome stale
		const bool staleAnyEdit = wwEnv( "WW_CELL_UMBRA_RED" ).trimmed() == "anyedit";
		std::map<quint32, QString> tomeStatus;
		auto readCell = [&]( quint32 form, int cx, int cy ) {
			const EsmCellPrevis c = world.cellPrevis( form );
			if ( !c.exists )
				return;
			{
				const QVector<quint32> groups = spec.interior ? world.interiorChildGroups() : world.cellChildGroups( cx, cy );
				const QVector<EsmRefSource> rs = world.refSources( groups );
				std::vector<WwPrevisRule::RefSrc> refs;
				refs.reserve( size_t( rs.size() ) );
				for ( const EsmRefSource & r : rs )
					refs.push_back( { r.owner, r.src, r.deleted, r.disabled, r.settled } );
				PrevisCensus pc;
				pc.form = form;
				pc.cx = cx;
				pc.cy = cy;
				pc.owner = c.rvis ? c.rvis : ( spec.interior ? form : 0U );
				pc.writer = c.srcFile;
				pc.fields = c.hasPrevisFields;
				pc.refs = int( refs.size() );
				pc.st = WwPrevisRule::tomeStale( c.hasPrevisFields, c.srcFile, refs, false, staleAnyEdit );	// until the tome's plugin is known
				pc.refsv = std::move( refs );
				census.push_back( std::move( pc ) );
			}
			cellsRead++;
			cellsVisi += c.hasVisi ? 1 : 0;
			cellsPcmb += c.hasPcmb ? 1 : 0;
			combRefs += c.combinedRefs;
			combMeshes += c.combinedMeshes;
			previsRefs += c.previsRefs;
			if ( c.rvis ) {
				cellsRvis++;
				blocks[c.rvis].push_back( { cx, cy } );
			} else if ( spec.interior ) {
				blocks[form].push_back( { cx, cy } );	// an interior with no RVIS: its own file, if any
			}
			const quint32 owner = c.rvis ? c.rvis : ( spec.interior ? form : 0U );
			if ( owner ) {
				const std::uint32_t code = spec.interior ? 0U
					: ( ( std::uint32_t( cx ) & 31U ) << 19 ) | ( ( std::uint32_t( cy ) & 31U ) << 14 );
				for ( const quint32 cr : c.combinedRefIds )
					blockComb[owner].push_back( { std::uint32_t( cr ), code } );
			}
		};
		if ( spec.interior ) {
			readCell( world.interior().cellForm, 0, 0 );
		} else {
			for ( int y = y0; y <= y1; y++ )
				for ( int x = x0; x <= x1; x++ )
					if ( world.hasCell( x, y ) )
						readCell( world.cellForm( x, y ), x, y );
		}
		fprintf( stderr, "cell previs: %d cells read, %d with RVIS in %d previs blocks, VISI %d, PCMB %d; precombined %llu refs "
			"in %llu meshes; previs refs %llu\n", cellsRead, cellsRvis, int( blocks.size() ), cellsVisi, cellsPcmb,
			(unsigned long long)combRefs, (unsigned long long)combMeshes, (unsigned long long)previsRefs );
		const QStringList plugs = spec.plugins.split( QLatin1Char( ',' ), Qt::SkipEmptyParts );
		static const QRegularExpression verRx( QStringLiteral( "(\\d+\\.\\d+\\.\\d+)" ) );
		for ( const auto & b : blocks ) {
			const quint32 f = b.first;
			const quint32 idx = world.plugin() ? world.plugin()->getFormIDFile( f ) : ( f >> 24 );
			const QString plugin = idx < quint32( plugs.size() ) ? QFileInfo( plugs.at( int( idx ) ).trimmed() ).fileName()
				: QStringLiteral( "Fallout4.esm" );
			QByteArray u;
			QString path;
			/* lane PERFFIX4: the tome is looked for in the vis folder of the plugin that wrote the cells' winning
			 * XPRI / VISI first (a patch that baked its own previs ships it there), then the owner's; its staleness is
			 * judged against the plugin whose file was found (a plugin that copied the fields without a tome leaves the
			 * owner's tome, which knows nothing of that plugin's refs). */
			std::vector<quint32> tryPlugins;
			for ( const PrevisCensus & pc : census )
				if ( pc.owner == f && pc.fields && pc.writer != idx
					&& std::find( tryPlugins.begin(), tryPlugins.end(), pc.writer ) == tryPlugins.end() )
					tryPlugins.push_back( pc.writer );
			std::sort( tryPlugins.begin(), tryPlugins.end(), std::greater<quint32>() );
			tryPlugins.push_back( idx );
			quint32 tomePlugin = idx;
			for ( const quint32 tp : tryPlugins ) {
				const QString pn = tp < quint32( plugs.size() ) ? QFileInfo( plugs.at( int( tp ) ).trimmed() ).fileName() : plugin;
				for ( const quint32 name : { f, ESMFile::getFormIDLocal( f ) } ) {
					path = QStringLiteral( "vis/%1/%2.uvd" ).arg( pn ).arg( name, 8, 16, QLatin1Char( '0' ) );
					if ( lodgenReadVisFile( dataRoot, path, u ) && u.size() >= 44 )
						break;
					u.clear();
				}
				if ( !u.isEmpty() ) {
					tomePlugin = tp;
					break;
				}
			}
			if ( !u.isEmpty() ) {
				for ( PrevisCensus & pc : census ) {
					if ( pc.owner != f )
						continue;
					pc.tomePlugin = tomePlugin;
					pc.st = WwPrevisRule::tomeStale( pc.fields, tomePlugin, pc.refsv, false, staleAnyEdit );
					if ( pc.st.stale )
						blockStale[f] = true;
				}
			}
			if ( u.isEmpty() ) {
				fprintf( stderr, "cell previs block %08X: %d loaded cells; file %s not found\n", f, int( b.second.size() ),
					qPrintable( path ) );
				tomeStatus[f] = QStringLiteral( "%1 not found" ).arg( path );
				continue;
			}
			tomeStatus[f] = blockStale[f] ? QStringLiteral( "%1 STALE: refused (WW_CELL_UMBRA_RED=stale uses it)" ).arg( path )
				: QStringLiteral( "%1 fresh: used" ).arg( path );
			float bb[6];
			for ( int k = 0; k < 6; k++ ) {
				const quint32 w = cellLe32( u, 20 + 4 * k );
				std::memcpy( &bb[k], &w, 4 );
			}
			// the build string: the first printable run of 16+ bytes in the header
			QString build;
			const int lim = std::min<int>( int( u.size() ), 2048 );
			for ( int i = 44, run = 0; i < lim; i++ ) {
				const unsigned char ch = uchar( u.at( i ) );
				if ( ch >= 32 && ch < 127 ) {
					run++;
					continue;
				}
				if ( run >= 16 ) {
					build = QString::fromLatin1( u.constData() + i - run, run );
					break;
				}
				run = 0;
			}
			const QRegularExpressionMatch vm = verRx.match( build );
			bool covers = !spec.interior;
			for ( const auto & c : b.second )
				covers = covers && bb[0] <= float( c.first ) * CELL_UNITS + 1.0f && bb[3] >= float( c.first + 1 ) * CELL_UNITS - 1.0f
					&& bb[1] <= float( c.second ) * CELL_UNITS + 1.0f && bb[4] >= float( c.second + 1 ) * CELL_UNITS - 1.0f;
			fprintf( stderr, "cell previs block %08X: %d loaded cells; file %s %d bytes, magic %08X, size field %u, "
				"tome %s, bounds %.0f,%.0f,%.0f..%.0f,%.0f,%.0f = %.2fx%.2f cells, covers its cells %s; visibility: the "
				"cell umbra lines\n", f, int( b.second.size() ), qPrintable( path ), int( u.size() ), cellLe32( u, 0 ),
				cellLe32( u, 8 ), vm.hasMatch() ? qPrintable( vm.captured( 1 ) ) : "unknown", bb[0], bb[1], bb[2], bb[3], bb[4],
				bb[5], ( bb[3] - bb[0] ) / CELL_UNITS, ( bb[4] - bb[1] ) / CELL_UNITS,
				spec.interior ? "n/a (interior)" : covers ? "yes" : "NO" );
			/* The tome's header and object table as the game's Umbra 3.3.17 runtime reads them (self-relative
			 * offsets, 0 = absent); object user IDs are form IDs. The body is not decoded here. */
			{
				const auto u32At = [&u]( qint64 o ) -> quint32 { return o >= 0 && o + 4 <= u.size() ? cellLe32( u, int( o ) ) : 0U; };
				const bool magicOk = ( u32At( 0x00 ) & 0xFFFF0000U ) == 0xD6000000U && u32At( 0x08 ) == quint32( u.size() );
				const quint32 nObj = u32At( 0x40 ), oUid = u32At( 0x50 ), oStarts = u32At( 0x4c );
				const quint32 nTiles = u32At( 0x90 ), oCellStarts = u32At( 0x88 );
				quint32 refs = 0, combined = 0;
				bool uidsOk = magicOk && oStarts == 0 && oUid != 0 && qint64( oUid ) + 4 * qint64( nObj ) <= u.size();
				if ( uidsOk )
					for ( quint32 i = 0; i < nObj; i++ )
						( ( u32At( qint64( oUid ) + 4 * i ) >> 24 ) == 0xFDU ? combined : refs )++;
				const quint32 nCells = oCellStarts ? u32At( qint64( oCellStarts ) + 4 * qint64( nTiles ) ) : 0U;
				fprintf( stderr, "cell previs tome %08X: %s objects %u (%u reference ids, %u combined ids), clusters %u, tiles %u "
					"(%u leaf), cells %u, gates %u; body not decoded (tiles, KD trees, portals)\n", f,
					magicOk ? "header read," : "header NOT a 3.x tome,", nObj, refs, combined, u32At( 0x7c ), nTiles,
					u32At( 0x8c ), nCells, u32At( 0x68 ) );
			}
			{	// the whole tome, decoded and queried in gl/cellumbra
				WwUmbraBlockIn ui;
				ui.block = f;
				ui.tome = u;
				ui.stale = blockStale[f];	// lane PERFFIX4
				auto bc = blockComb.find( f );
				if ( bc != blockComb.end() )
					ui.combined = std::move( bc->second );
				umbraIn.push_back( std::move( ui ) );
			}
		}
		if ( !umbraIn.empty() )
			wwCellUmbraSet( nif, std::move( umbraIn ) );
		// lane PERFFIX4: one census line per cell
		const bool previsNow = wwCellPrevisFor( spec.interior );
		auto pluginName = [&plugs]( quint32 idx ) {
			return idx < quint32( plugs.size() ) ? QFileInfo( plugs.at( int( idx ) ).trimmed() ).fileName()
				: QStringLiteral( "#%1" ).arg( idx );
		};
		for ( const PrevisCensus & pc : census ) {
			const auto mk = markerCells.find( spec.interior ? std::make_pair( 0, 0 ) : std::make_pair( pc.cx, pc.cy ) );
			const std::array<int, 3> m = mk != markerCells.end() ? mk->second : std::array<int, 3>{ 0, 0, 0 };
			const QString name = spec.interior ? world.interior().edid : world.cellEditorId( pc.cx, pc.cy );
			const auto ts = tomeStatus.find( pc.owner );
			const QString tome = !pc.owner ? QStringLiteral( "none (no RVIS)" )
				: ts != tomeStatus.end() ? ts->second : QStringLiteral( "block %1 not read" ).arg( pc.owner, 8, 16, QLatin1Char( '0' ) );
			fprintf( stderr, "cell previs census: %s %08X %s: rooms %d portals %d occluders %d, previs %s; XPRI/VISI on the "
				"winning CELL %s (%s); tome plugin %s; refs %d, after it: added %d overridden %d placement moved %d (deleted %d disabled %d)%s; tome %s\n",
				qPrintable( name.isEmpty() ? QStringLiteral( "-" ) : name ), unsigned( pc.form ),
				spec.interior ? "interior" : qPrintable( QStringLiteral( "%1,%2" ).arg( pc.cx ).arg( pc.cy ) ), m[0], m[1], m[2],
				previsNow ? ( spec.interior ? "ON (interior rule)" : "ON (row)" ) : ( spec.interior ? "off (pinned)" : "off (exterior: Hi-Z only)" ),
				pc.fields ? "yes" : "NO", qPrintable( pluginName( pc.writer ) ),
				pc.tomePlugin != 0xFFFFFFFFu ? qPrintable( pluginName( pc.tomePlugin ) ) : "none", pc.refs, pc.st.added, pc.st.overridden, pc.st.moved,
				pc.st.deleted, pc.st.disabled,
				pc.st.firstLater != 0xFFFFFFFFu ? qPrintable( QStringLiteral( ", first by %1" ).arg( pluginName( pc.st.firstLater ) ) ) : "",
				qPrintable( tome ) );
		}
	}
	if ( !chunk ) {
		wwCellWaterBegin( nif );   // forget the last cell's water shapes
		wwCellLandBegin( nif );    // forget the last cell's blended-ground shapes
		// lane LANDSPEC2; LANDSPEC3: the band reads the worldspace whose LOD it draws (red ownlod: the child's own)
		wwCellLandOrigin( nif, spec.interior ? QString()
			: wwEnv( "WW_LANDSPEC_RED" ) == "ownlod" ? spec.world : world.lodWorldEdid(), origin[0], origin[1] );
		if ( !spec.interior )	// lane LANDSPEC4: the band window covers the whole near block
			wwCellLandBlock( nif, spec.cx, spec.cy, spec.n / 2 );
		{	// lane LANDSPEC6: a "Fixed Dimensions" world keeps its blend centre on WCTR (red fixedfollow: the camera's)
			const bool fixedWs = !spec.interior && LandLodSpec::fixedWorld( world.worldFlags() );
			wwCellLandFixed( nif, fixedWs, world.fixedCentreX(), world.fixedCentreY() );
			if ( fixedWs )
				std::fprintf( stderr, "landspec: %s is a fixed world: blend centre and streamed block stay on cell %d,%d%s\n",
					qPrintable( spec.world ), world.fixedCentreX(), world.fixedCentreY(),
					wwEnv( "WW_LANDSPEC_RED" ) == "fixedfollow" ? " (RED fixedfollow: they follow the camera)" : "" );
		}
		wwCellGrassBegin( nif );   // lane GRASSMB1: and its grass shapes
	}
	wwCellWaterSetDefault( nif, world.defaultWaterType() );	// lane WATERUNDER5: its placed water reads as sea under it
	QHash<quint32, WwWaterRecord> placedWaterRecs;   // lane WATER1: WNAM form -> its record (form 0 = unreadable)
	int placedWaterShapes = 0;
	int shapesVertexColor = 0;              //!< drawn with the mesh's own vertex colors
	int placementsSwapped = 0;              //!< drawn with a material swap
	int skyCardsHidden = 0;                 //!< sky cards left to the sky layer
	/*! One resolved swap per MSWP form -- the material substitution, and the
	 *  CNAM color remapping index per folded ORIGINAL material (self rows included). */
	struct SwapUse
	{
		LodgenMaterialSubst sub;
		QHash<QString, float> cnam;
	};
	QHash<quint32, SwapUse> swapCache;
	int shapesRepainted = 0;                //!< palette row replaced by a CNAM
	int cnamNoPalette = 0;                  //!< a CNAM on a material with no palette (the game ignores it)
	int modcShapes = 0;                     //!< palette row taken from the base's MODC
	QStringList unreadableMatNames;
	qint64 srcTris = 0;

	auto bucketFor = [&]( const NativeSrcShape & s, bool withColour, const QString & own = QString() ) -> Bucket & {
		/* The string describing this shape's surface: a `.bgsm`, else the BGEM's base map, else the diffuse
		 * (a `.bgem` cannot resolve in a lighting shader's Name). It is also the bucket key. */
		QString mat;
		if ( isMaterialFile( s.matName ) )
			mat = s.matName;
		else if ( !s.effectTex0.isEmpty() )
			mat = s.effectTex0;
		else
			mat = s.tex0;
		const bool blend = s.nearFacts.alphaBlend || s.effectBlend;
		const float alpha = blend ? qBound( 0.0f, s.matAlpha, 1.0f ) : 1.0f;
		const bool effect = s.nearFacts.effectShader && s.effectMatRead && spec.overlay == CellOverlay::None;
		// an effect property with no BGEM, keyed by its own bytes
		const bool inlineFx = s.nearFacts.effectShader && !s.effectMatRead && !s.effectBlock.isEmpty()
			&& spec.overlay == CellOverlay::None;
		// a Refraction-flagged lighting shape, drawn as the bend it is
		const bool refract = !s.nearFacts.effectShader && ( s.shaderSF1 & ( 1U << 15 ) )
			&& spec.overlay == CellOverlay::None;
		const QString key = QStringLiteral( "%1%2|%3|%4|%5|%6|%7|%8" )
			.arg( effect ? QStringLiteral( "E|%1|%2|%3|" ).arg( s.matName ).arg( s.shaderSF1 ).arg( s.shaderSF2 )
			    : inlineFx ? QStringLiteral( "I|%1|%2|%3|%4|" ).arg( QString::fromLatin1( s.effectBlock.toHex() ) )
			                     .arg( s.shaderSF1 ).arg( s.shaderSF2 ).arg( s.alphaFlags )
			    : refract ? QStringLiteral( "R|%1|" ).arg( double( s.refractStrength ) )
			             : QString() )
			.arg( mat )
			.arg( ( s.hasAlpha || blend ) ? 1 : 0 ).arg( blend ? 0 : int( s.alphaThreshold ) )
			.arg( s.ownEmit ? 1 : 0 ).arg( withColour ? 1 : 0 )
			.arg( ( mat.isEmpty() && s.matUnreadable ) ? 1 : 0 ).arg( double( alpha ) )
			+ own;   // a billboard placement's own bucket
		// lane GAPFIX1: the game honours a model's Decal flag without a material file; keyed only when set
		const quint32 decalBits = ( effect || inlineFx || refract || fxdNoFlag ) ? 0U : ( s.shaderSF1 & 0x0C000000U );
		const QString keyD = decalBits ? key + QStringLiteral( "|D%1" ).arg( decalBits ) : key;
		decalFlagShapes += decalBits ? 1 : 0;
		auto it = buckets.find( keyD );
		if ( it != buckets.end() )
			return it.value();
		Bucket b;
		b.name = mat.isEmpty()
			? ( s.matUnreadable ? QStringLiteral( "material unreadable" )
			                    : QStringLiteral( "untextured" ) )
			: QFileInfo( mat ).fileName();
		b.matString = mat;
		b.matUnreadable = mat.isEmpty() && s.matUnreadable;
		b.normalTex = s.tex1;
		b.specTex = s.tex7;
		/* A blended bucket takes threshold 0, which the writer turns into the
		 * blend flags (4333); the tested buckets keep their cutoff. */
		b.hasAlpha = s.hasAlpha || blend;
		b.alphaThreshold = blend ? 0 : s.alphaThreshold;
		b.blend = blend;
		b.alpha = alpha;
		if ( blend )
			blendBuckets++;
		b.emits = s.ownEmit;
		b.emissiveScale = s.emitMult;
		b.withColour = withColour;
		if ( effect ) {
			b.effectMat = s.matName;
			b.effSF1 = s.shaderSF1;
			b.effSF2 = s.shaderSF2;
			effectBuckets++;
		} else if ( inlineFx ) {
			b.effectBlock = s.effectBlock;
			b.effSF1 = s.shaderSF1;
			b.effSF2 = s.shaderSF2;
			b.effAlphaFlags = s.alphaFlags;
			b.name = QStringLiteral( "effect (in the NIF)" );
			inlineFxBuckets++;
		} else if ( refract ) {
			b.refract = true;
			b.refractStrength = s.refractStrength;
			refractBuckets++;
		}
		b.decalSF1 = decalBits;
		decalFlagBuckets += decalBits ? 1 : 0;
		return buckets.insert( keyD, b ).value();
	};

	const bool colouring = spec.overlay != CellOverlay::None;

	/* ---- The probe soup: the STATIC world only (docs/PRTP_PLAN.md 2b). Actors, havok clutter, FX and
	 * workshop builds are receivers; doors are baked open (boxes kept to tag openings); effect shaders,
	 * blended glass and decals are dropped per shape. */
	const QString probeOut = QString::fromLocal8Bit( wwEnv( "WW_CELL_PROBES" ) );
	const bool probeAsked = !probeOut.isEmpty() || spec.probes;   // the env, or the PRTP band's Place
	// lane PRTOFF1: or the ray-traced GI's soup (no bake, no probes written); AIRPERF1 r4: of a fixed block's open, or
	// of one streamed cell (the open of a streamed view gathers none: its cells are the stream's)
	const bool probing = probeAsked || ( rtSoup && !streamInit ) || chunkSoup;
	ProbeSoup probeSoup;
	int soupRefs = 0, soupShapesDropped = 0;
	/* the bake's albedo, one per soup triangle -- the band's Bake, or
	 * WW_CELL_PROBE_BAKE=<folder> (every probing build bakes there, for a headless run).
	 * WW_CELL_PROBE_BAKE_DIR=<folder> only moves the Bake button's folder. */
	const QString bakeEnv = QString::fromLocal8Bit( wwEnv( "WW_CELL_PROBE_BAKE" ) );
	const QString bakeDirEnv = QString::fromLocal8Bit( wwEnv( "WW_CELL_PROBE_BAKE_DIR" ) );
	const bool baking = probeAsked && ( spec.probesBake || !bakeEnv.isEmpty() );
	/* FIX1031B SOUPALB1: the ray-traced GI's soup takes the bake's per-surface albedo (ALB1) too, so the live bounce
	 * is the surfaces' own colour, not a flat grey 0.5 (covered shade read 1.05-1.2x open shade in the probe census).
	 * Albedo only: the smooth normals (VNM1) stay a bake's. WW_SOUPALB_RED=grey (any value) = the old grey soup;
	 * read at the open (a reopen applies it). */
	const bool soupAlb = baking || ( ( rtSoup || chunkSoup ) && wwEnvIsEmpty( "WW_SOUPALB_RED" ) );
	ProbeAlbedo probeAlb( dataRoot );
	/* WW_CELL_BAKE_ALBEDO=tri|hit|cube: where the surfels' albedo and normal come from (ProbeBakeSpec::albedoWay);
	 * hit and cube need every triangle's UVs, colors, normals and maps in the soup.
	 * WW_CELL_BAKE_ALBEDO_RED and WW_CELL_BAKE_CUBE_FACE/_DUMP/_PROBES are debug switches. */
	const QString albWay = wwEnvStr( "WW_CELL_BAKE_ALBEDO", QStringLiteral( "tri" ) );
	const QString albRed = wwEnvStr( "WW_CELL_BAKE_ALBEDO_RED" );
	const bool wantMat = baking && ( albWay == QLatin1String( "hit" ) || albWay == QLatin1String( "cube" ) );
	const bool wantExtra = wantMat && albWay == QLatin1String( "cube" ) && albRed == QLatin1String( "nofilter" );
	/* lane FIXPACK1 (PBRALBEDO1): a surface a .pbrm serves in the drawn view gives the bake its PBR diffuse,
	 * base x (1 - metallic) (ProbeAlbedo::samplePbrm), not the legacy diffuse slot. Found through the
	 * renderer's own resolve (pbrmResolveForMaterial) with the Name the shape's bucket property carries:
	 * a .bgsm (bucketFor's first choice), materialNameFor'd; any other bucket names no material and draws
	 * legacy. One resolve per material, through the bake's resource stack. The tri way (the default) only;
	 * the hit/cube ways, glass panes and folded decals still read the legacy diffuse.
	 * WW_CELL_BAKE_PBRALBEDO_RED=diffuse reads the legacy diffuse slot for every surface (the gate's red). */
	const bool pbrAlbRed = qEnvironmentVariable( "WW_CELL_BAKE_PBRALBEDO_RED" ) == QLatin1String( "diffuse" );
	QHash<QString, std::shared_ptr<PbrmMaterial>> bakePbrm;   // lower-case Name -> the material, null = legacy
	int albPbrm = 0;
	const QString bakePbrmTracePath = qEnvironmentVariable( "WW_CELL_BAKE_PBRM_TRACE" );   // lane PBRALBEDO2
	QStringList bakePbrmTrace;
	auto bakePbrmFor = [&]( const NativeSrcShape & s ) -> const PbrmMaterial * {
		if ( !isMaterialFile( s.matName ) )
			return nullptr;
		const QString name = materialNameFor( s.matName );
		const QString key = name.toLower();
		auto it = bakePbrm.constFind( key );
		if ( it == bakePbrm.constEnd() ) {
			const PbrmReader reader = [&]( const QString & path, QByteArray & out ) -> bool {
				out.clear();
				QString p = path;
				p.replace( QChar( '\\' ), QChar( '/' ) );
				return lodgenProbeAsset( dataRoot, p, nullptr, nullptr, nullptr, &out ) && !out.isEmpty();
			};
			const PbrmResolveResult r = pbrmResolveForMaterial( name, QString(), QString(), true, reader );
			if ( !bakePbrmTracePath.isEmpty() )   // lane PBRALBEDO2: why each material did or did not resolve
				bakePbrmTrace << QStringLiteral( "%1\t%2\t%3\t%4\t%5" ).arg( s.matName,
					QString::fromLatin1( pbrmRouteName( r.route ) ), r.path, r.refusal, r.tried.join( QStringLiteral( " | " ) ) );
			it = bakePbrm.insert( key, r.route != PbrmRoute::Legacy && r.material.ok
				? std::make_shared<PbrmMaterial>( r.material ) : std::shared_ptr<PbrmMaterial>() );
		}
		// the Legacy menu mode draws every surface the legacy way: the bake reads what is drawn
		return ( pbrAlbRed || pbrmMode() == PbrmModeLegacy ) ? nullptr : it->get();
	};
	/* A Refraction-flagged lighting shape only bends what is behind it in game (its diffuse holds a normal
	 * map), so it leaves the bake's soup and is counted. WW_CELL_BAKE_REFRACT_RED=keep keeps it solid. */
	const bool refractKeepRed = wwEnvStr( "WW_CELL_BAKE_REFRACT_RED" ) == QLatin1String( "keep" );
	// lane PRTP6: a water-shader shape is dynamic, so it is no surfel surface; WW_CELL_BAKE_WATER_SOUP_RED=1 keeps it (red)
	const bool waterSoupRed = wwEnvStr( "WW_CELL_BAKE_WATER_SOUP_RED" ) == QLatin1String( "1" );
	/* Decals and blended surfaces left out of the soup still color the surface under them, so they and the
	 * placed decals are folded into the surfel albedo (ProbeSoup::decal). WW_CELL_BAKE_DECALS=0: off. */
	const bool decalFold = wwEnvStr( "WW_CELL_BAKE_DECALS" ) != QLatin1String( "0" );
	/* The bake's hit normal is the surface's smooth one (vertex normals, LAND VNML), bent by the normal map
	 * in the hit and cube ways. WW_CELL_BAKE_SMOOTH=0 / WW_CELL_BAKE_NMAP=0 turn those off. */
	const bool smoothOn = wwEnvStr( "WW_CELL_BAKE_SMOOTH" ) != QLatin1String( "0" );
	const bool nmapOn = smoothOn && wwEnvStr( "WW_CELL_BAKE_NMAP" ) != QLatin1String( "0" );
	int soupSmoothTris = 0, soupLandVnml = 0, soupLandDerived = 0, soupNmapModelSpace = 0;
	const QString landDump = wwEnvStr( "WW_CELL_BAKE_LAND_DUMP" );
	/* Water surfaces in the placer and the bake (src/features/gi/probebake.cpp). WW_CELL_BAKE_WATER=0 leaves them out;
	 * WW_CELL_WATER_BAKEDUMP=<file> (+ _PROBES=x,y,z;...) dumps each ray's split. */
	const bool bakeWater = wwEnvStr( "WW_CELL_BAKE_WATER" ) != QLatin1String( "0" );
	int soupWaterCells = 0;
	int soupDecalShapes = 0, soupPlacedDecals = 0, soupPlacedDecalTris = 0;
	int soupRefractShapes = 0, soupRefractTris = 0;
	int soupWaterShapes = 0, soupWaterTris = 0;	// lane PRTP6
	QMap<QString, int> soupRefractModels;
	QHash<QString, int> matTexIdx;
	auto matTexOf = [&]( const QString & tex ) -> qint32 {
		if ( tex.isEmpty() )
			return -1;
		const QString k = tex.toLower();
		auto it = matTexIdx.constFind( k );
		if ( it != matTexIdx.constEnd() )
			return *it;
		const int i = int( probeSoup.matTex.size() );
		probeSoup.matTex.push_back( tex );
		matTexIdx.insert( k, i );
		return i;
	};
	// glass panes into the bake's soup; WW_CELL_PROBE_GLASS=<tsv> dumps the census
	QString glassCensus;
	const QByteArray glassDump = wwEnv( "WW_CELL_PROBE_GLASS" );
	int soupGlassShapes = 0;
	int soupLoadDoors = 0;
	/* WW_CELL_ROOMCLAMP_PIN=off (debug only) turns off the load-door, room, floor and eye-fallback rules. */
	const bool roomclampPin = wwEnv( "WW_CELL_ROOMCLAMP_PIN" ).trimmed() == "off";
	const bool loadDoorRed = roomclampPin || wwEnvStr( "WW_CELL_PROBE_LOADDOOR_RED" ) == QLatin1String( "open" );
	/* An alpha-tested shape's triangles carry UVs and map alpha (probemask.h), so a ray through a texel under
	 * the threshold passes on. WW_CELL_ALPHATEST_PIN=off (debug only) keeps alpha-tested faces solid. */
	const bool alphaPin = wwEnv( "WW_CELL_ALPHATEST_PIN" ).trimmed() == "off";
	/* WW_CELL_GI_GPU or WW_CELL_GI_DOORS: the doors' own triangles go into the soup's doorGeom (a
	 * closed door stops light by its faces, lets it through its alpha-test holes, tints it through its panes) */
	const bool giDoorGeom = baking && ( wwCellGiGpuOn() || !wwEnv( "WW_CELL_GI_DOORS" ).isEmpty() || wwDoorLiveWantsGi() );
	// lane DOORLIVE1: the live door is copied in whole after the weld (its own nodes move); the weld leaves it out
	const quint32 doorLiveRef = wwDoorLiveRef();
	int doorLiveShapes = 0;
	int dgShapes = 0, dgMasked = 0, dgGlass = 0, dgGlassUnread = 0, dgDropped = 0, dgScaled = 0, dgTrisScaled = 0;
	// Measurement pin only: WW_CELL_ALPHATEST_FOLIAGE=keep puts landscape\ alpha-tested cards in the soup with their mask.
	const bool foliageKeep = wwEnv( "WW_CELL_ALPHATEST_FOLIAGE" ).trimmed() == "keep";
	/* Glowing surfaces light the bake (probeemit.h). WW_CELL_EMISSIVE_PIN=off (debug only) lists none;
	 * WW_CELL_EMISSIVE_RED=nomask|noflag ignores the glow map / Own-Emit. */
	const bool emitPin = wwEnv( "WW_CELL_EMISSIVE_PIN" ).trimmed() == "off";
	const QByteArray emitRed = wwEnv( "WW_CELL_EMISSIVE_RED" ).trimmed();
	QHash<QString, int> glowMapOf;   // lower-case path -> into probeSoup.glow.maps; -1 = unread
	QHash<QString, int> emitterOf;
	int emShapes = 0, emShapesBlack = 0, emShapesUnread = 0, emShapesNoUv = 0, emOffShapes = 0;
	int emXemiShapes = 0;   // lane LIGHTS3 (XEMI-GI): shapes whose glow is their placement's emittance
	QSet<quint32> emRefs, emRefsNearLight, emNearLights;
	QString emModels;   // census: model, material, map, color x mult, lights within 256 units
	/* The effect surfaces that glow (the soup's veils); WW_CELL_EMISSIVE_RED=noeffects lists none. */
	int veilShapes = 0;
	QSet<quint32> veilRefs, veilRefsNearLight, veilNearLights;
	QMap<QString, int> veilLeftOut;   // why -> shapes
	QString veilModels;
	auto glowMapIdx = [&]( const QString & tex ) -> int {
		const QString k = tex.toLower();
		auto it = glowMapOf.constFind( k );
		if ( it != glowMapOf.constEnd() )
			return *it;
		ProbeEmit::Map mp;
		int idx = -1;
		if ( probeAlb.rgbBytes( tex, &mp.w, &mp.h, &mp.rgb ) ) {
			idx = int( probeSoup.glow.maps.size() );
			probeSoup.glow.maps.push_back( std::move( mp ) );
			probeSoup.glow.mapNames.push_back( tex.toStdString() );
		}
		glowMapOf.insert( k, idx );
		return idx;
	};
	struct MaskInfo { int map = -1; int minA = 255; };
	QHash<QString, MaskInfo> maskOfTex;
	/* The tested alpha is vertex x map x material alpha (probemask.h), so an all-255 map still has holes
	 * under a scale < 1 and is kept on demand. WW_CELL_ALPHATEST_RED=noscale (debug only): every scale 1. */
	const bool alphaNoScale = wwEnv( "WW_CELL_ALPHATEST_RED" ).trimmed() == "noscale";
	QHash<QString, int> fullMaskOfTex;   // lower-case path -> into probeSoup.amask.maps (an all-255 map kept for a scale)
	int amShapesScaled = 0, amShapesScaleOnly = 0, amTrisScaled = 0;
	auto fullMaskOf = [&]( const QString & tex ) -> int {
		const QString k = tex.toLower();
		auto it = fullMaskOfTex.constFind( k );
		if ( it != fullMaskOfTex.constEnd() )
			return *it;
		int idx = -1, minA = 255;
		probebvh::AlphaMask::Map mp;
		if ( probeAlb.alphaBytes( tex, &mp.w, &mp.h, &mp.a, &minA ) ) {
			idx = int( probeSoup.amask.maps.size() );
			probeSoup.amask.maps.push_back( std::move( mp ) );
			probeSoup.amask.mapNames.push_back( tex.toStdString() );
		}
		fullMaskOfTex.insert( k, idx );
		return idx;
	};
	QHash<QString, int> maskModelIdx;
	int amShapes = 0, amShapesNoHole = 0, amShapesUnread = 0, amAlbMoved = 0;
	QString amSolidList;   // lane SKYINT1: the alpha-tested shapes left solid, named (the first 80)
	// WW_CELL_PROBE_SOUP_SHAPES: one row per kept shape: first soup triangle, count, model, material, map
	const QByteArray soupShapesPath = wwEnv( "WW_CELL_PROBE_SOUP_SHAPES" );
	QString soupShapes;
	auto maskOf = [&]( const QString & tex ) -> MaskInfo {
		const QString k = tex.toLower();
		auto it = maskOfTex.constFind( k );
		if ( it != maskOfTex.constEnd() )
			return *it;
		MaskInfo mi;
		probebvh::AlphaMask::Map mp;
		if ( probeAlb.alphaBytes( tex, &mp.w, &mp.h, &mp.a, &mi.minA ) ) {
			mi.map = int( probeSoup.amask.maps.size() );
			if ( mi.minA >= 255 ) {
				mi.map = -2;   // read, nothing under any threshold: no mask kept
			} else {
				probeSoup.amask.maps.push_back( std::move( mp ) );
				probeSoup.amask.mapNames.push_back( tex.toStdString() );
			}
		}
		maskOfTex.insert( k, mi );
		return mi;
	};
	// WW_CELL_PROBE_SOUP_REFS=<tsv> lists every reference the soup took (form, role, base type)
	QString soupRefList;
	const QByteArray soupRefDump = wwEnv( "WW_CELL_PROBE_SOUP_REFS" );
	int albTextured = 0, albUntextured = 0, albLandSplat = 0, albLandFlat = 0, albPalette = 0;
	QHash<qint64, std::array<float, 3>> landAlb;   // 128-unit ground quad -> gamma color, from the splat
	QHash<QString, int> soupSkippedTypes;
	auto soupRole = []( const QString & t ) -> int {   // 0 left out, 1 in the soup, 2 a door
		static const QSet<QString> in { QStringLiteral( "STAT" ), QStringLiteral( "MSTT" ),
			QStringLiteral( "TREE" ), QStringLiteral( "FURN" ), QStringLiteral( "CONT" ),
			QStringLiteral( "ACTI" ), QStringLiteral( "TERM" ), QStringLiteral( "FLOR" ),
			QStringLiteral( "LIGH" ), QStringLiteral( "BNDS" ) };   // lane CABLES1: a cable is a static to the bake
		if ( t == QLatin1String( "DOOR" ) )
			return 2;
		// the bake sees the fixed world only; WW_CELL_PROBE_SOUP_RED=items lets pick-up items in (debug)
		WW_SWITCH_STATIC( bool, itemsRed, wwEnv( "WW_CELL_PROBE_SOUP_RED" ) == "items" );
		static const QSet<QString> items { QStringLiteral( "ARMO" ), QStringLiteral( "WEAP" ),
			QStringLiteral( "MISC" ), QStringLiteral( "ALCH" ), QStringLiteral( "AMMO" ),
			QStringLiteral( "BOOK" ), QStringLiteral( "KEYM" ), QStringLiteral( "NOTE" ) };
		if ( itemsRed && items.contains( t ) )
			return 1;
		return in.contains( t ) ? 1 : 0;
	};
	/* A headless bake (WW_CELL_PROBE_BAKE, no WW_CELL_LIT / WW_CELL_GI_DUMP) neither loads nor draws a
	 * placement the soup leaves out; the bake's files must be the same bytes either way
	 * (WW_CELL_SPEED_RED=nolean loads them all). */
	const bool bakeLean = probing && !bakeEnv.isEmpty() && wwEnvIsEmpty( "WW_CELL_LIT" )
		&& wwEnvIsEmpty( "WW_CELL_GI_DUMP" ) && wwEnv( "WW_CELL_SPEED_RED" ) != "nolean";
	int leanSkipped = 0;
	/* lane FXPARITY2: THE ANIMATED OBJECTS row (src/cellworldanim.h). A placed model that moves alone (lodgenModelMoves)
	 * is left out of the weld and copied whole after it, as the live door; WW_CELL_ANIMOBJ_MAX (256) caps the copies.
	 * The probe soup above still takes its triangles, so the GI is the same. Not in streamed chunks. */
	const bool animObjOn = !chunk && !bakeLean && wwLookOn( WwLook::AnimObjects );
	WW_SWITCH_STATIC( int, animObjCap, wwEnvIsSet( "WW_CELL_ANIMOBJ_MAX" ) ? wwEnvInt( "WW_CELL_ANIMOBJ_MAX" ) : 256 );
	/* lane FIREFX1: A COPIED BRANCH STANDS IN THE WORLD'S FRAME. Every welded shape keeps its vertices relative to `origin`
	 * and carries `origin` in its own Translation (emitBucket), so the document's frame is the world's. The copies (the
	 * animated objects, the live door, the particles) took p.pos - origin as their place and stood one origin away (Concord
	 * 60 km off, Memory Den 22 km): drawn every frame, never in view. They take p.pos now. Reds (read at the build, launch
	 * keys): WW_CELL_ANIMOBJ_RED=origin (the animated objects and the door), WW_CELL_PFX_RED=origin (the particles). */
	WW_SWITCH_STATIC( bool, copyRedOrigin, wwEnvStr( "WW_CELL_ANIMOBJ_RED" ).trimmed() == QLatin1String( "origin" ) );
	WW_SWITCH_STATIC( bool, pfxRedOrigin, wwEnvStr( "WW_CELL_PFX_RED" ).trimmed() == QLatin1String( "origin" ) );
	/* lane PARTFX1: a placed model's particle systems are found from the model itself (read once when no parse saw it:
	 * a precombined ref's model never loads). Red WW_CELL_PFX_FIND_RED=noted: only the models parsed this process. */
	WW_SWITCH_STATIC( bool, pfxFindRed, wwEnvStr( "WW_CELL_PFX_FIND_RED" ).trimmed() == QLatin1String( "noted" ) );
	const Vector3 copyShift = copyRedOrigin ? origin : Vector3( 0.0f, 0.0f, 0.0f );
	const Vector3 pfxShift = pfxRedOrigin ? origin : Vector3( 0.0f, 0.0f, 0.0f );
	QSet<quint32> animObjRefs, animObjCapped;
	QHash<QString, std::pair<Vector3, float>> fadeModelBound;	// lane OBJFADE1: a model's bound sphere, model space
	int animObjShapes = 0;
	int fakeAirShapes = 0;	// lane MUSGI1: the game's fake fog / shaft cards, by model
	QMap<QString, int> fakeAirModels;
	int beamShapes = 0;	// MODULES1 part 30: the game's light-beam cards (part 18 draws them), by model
	QMap<QString, int> beamModels;
	auto soupLeavesOut = [&]( const Placement & p, bool counted ) -> bool {
		const EsmLodBase & lb = world.lodBase( p.base );
		if ( !p.actorKey.isEmpty() ) {   // a placed actor never enters the soup
			if ( !p.disabled && counted )
				soupSkippedTypes[CellPickTable::typeName( lb.type )]++;
			return true;
		}
		if ( p.cable )
			return p.disabled;   // lane CABLES1: a cable is in the soup as a static is
		if ( lb.model.isEmpty() )
			return false;   // the loop's own row counts it
		if ( p.disabled || isMarkerModel( lb.model ) )
			return true;
		QString tn = CellPickTable::typeName( lb.type );
		int role = soupRole( tn );
		const QString ml = QString( lb.model ).replace( '/', '\\' ).toLower();
		if ( role == 1 && ml.startsWith( QLatin1String( "sky\\" ) ) ) {
			role = 0;
			tn = QStringLiteral( "sky" );
		} else if ( role == 1 && ml.startsWith( QLatin1String( "water\\" ) ) ) {
			role = 0;
			tn = QStringLiteral( "water" );
		}
		// WW_CELL_SPEED_RED=leanred (debug): every second reference the soup takes is skipped too
		WW_SWITCH_STATIC( bool, leanRed, wwEnv( "WW_CELL_SPEED_RED" ) == "leanred" );
		if ( leanRed && role == 1 && ( p.ref & 1 ) )
			return true;
		if ( role == 0 && counted )
			soupSkippedTypes[tn]++;
		return role == 0;
	};

	CellSpeed::mark( "references gathered" );
	/* WW_CELL_SPEED_RED=transform (debug): every copy of the most-placed model stands where the first does. */
	if ( wwEnv( "WW_CELL_SPEED_RED" ) == "transform" ) {
		QHash<QString, int> uses;
		for ( const Placement & p : placements )
			uses[world.lodBase( p.base ).model]++;
		QString worst;
		int most = 0;
		for ( auto it = uses.constBegin(); it != uses.constEnd(); ++it ) {
			if ( !it.key().isEmpty() && ( it.value() > most || ( it.value() == most && it.key() < worst ) ) ) {
				worst = it.key();
				most = it.value();
			}
		}
		const Placement * first = nullptr;
		for ( Placement & p : placements ) {
			if ( world.lodBase( p.base ).model != worst )
				continue;
			if ( first ) {
				p.pos = first->pos;
				p.rot = first->rot;
				p.scale = first->scale;
			} else {
				first = &p;
			}
		}
		fprintf( stderr, "cell speed red: %d placements of %s stand on the first one\n", most, qPrintable( worst ) );
	}
	// lane GLTFCELL1: an export takes the placements and their loaded models, then the build stops after the loop
	CellExportSink * const exportSink = chunk ? nullptr : g_cellExportSink;
	if ( exportSink )
		exportSink->begin( world, dataRoot );
	/* lane PCMB1: the precombined meshes load first, on worker threads. One that loads with shapes is drawn and its
	 * refs are left out of everything below; one that does not leaves its refs drawn. */
	int pcmbDrawn = 0, pcmbFailed = 0, pcmbSkipped = 0, pcmbRefsFated = 0;
	if ( !pcmbMeshes.empty() ) {
		CellSpeed::Acc speedPcmb( "precombined meshes loaded" );
		CellModelAhead pcmbAhead( dataRoot, true );
		for ( const PcmbMesh & m : pcmbMeshes )
			pcmbAhead.wantModel( m.model );
		pcmbAhead.load();
		for ( PcmbMesh & m : pcmbMeshes ) {
			if ( !modelCache.contains( m.model ) && !modelsFailed.contains( m.model ) ) {
				std::vector<NativeSrcShape> shapes;
				bool ok = false;
				if ( !pcmbAhead.take( m.model, nullptr, &shapes, &ok ) )
					ok = lodgenNativeLoadModelPlaced( const_cast<QString *>( &dataRoot ), m.model, nullptr, &shapes );
				if ( ok && !shapes.empty() ) {
					modelCache.insert( m.model, shapes );
					modelLoads++;
				} else {
					modelsFailed.insert( m.model );
				}
			}
			m.drawn = modelCache.contains( m.model );
			( m.drawn ? pcmbDrawn : pcmbFailed )++;
		}
		QSet<quint32> fated;
		for ( const Placement & p : placements ) {
			if ( p.pcmbMesh < 0 || !pcmbMeshes[size_t( p.pcmbMesh )].drawn )
				continue;
			pcmbSkipped++;
			if ( fated.contains( p.ref ) )
				continue;
			fated.insert( p.ref );
			const int row = refTable.indexOfForm( p.ref );
			if ( row >= 0 ) {
				refTable.setFate( row, CellRefFate::Precombined );
				pcmbRefsFated++;
			}
		}
	}
	{
		const WwPcmb::LoadStats ls = WwPcmb::loadStats();
		fprintf( stderr, "cell pcmb: %d cells with XCRI, %d mesh keys; %d meshes placed, %d left out stale (a ref moved, "
			"deleted or disabled after the writer); %d drawn, %d failed to load (their refs stay); %d placements of %d refs "
			"left to their mesh (%d tagged); %d pairs name no listed mesh; loader: %lld shapes filled, %lld refused, %lld "
			"chunks read, %lld cache hits%s\n", pcmbCells, pcmbKeys, int( pcmbMeshes.size() ), pcmbStale, pcmbDrawn,
			pcmbFailed, pcmbSkipped, pcmbRefsFated, pcmbTagged, pcmbOrphans, (long long)ls.shapes, (long long)ls.refused,
			(long long)ls.chunksRead, (long long)ls.chunkHits, pcmbRed ? "; RED=refs: every ref drawn" : "" );
	}
	// every model the loop below will ask for, read and parsed on worker threads first
	CellModelAhead modelsAhead( dataRoot, refsRed != "root" );
	for ( const Placement & p : placements )
		if ( p.actorKey.isEmpty() && !p.cable && ( !bakeLean || !soupLeavesOut( p, false ) )   // an actor or cable is built, not read
			&& ( p.pcmbMesh < 0 || !pcmbMeshes[size_t( p.pcmbMesh )].drawn ) )   // lane PCMB1: drawn by its mesh
			modelsAhead.want( world, p.base, p.swap );
	modelsAhead.load();
	CellSpeed::mark( "models read ahead" );
	AoDecalBuilder aoBuild;	// the copies that get a decal (off: the row's switch)
	/* lane CABLES1: a cable's tube, built once per reference, and its geometry gate: the ends against the
	 * reference's position -/+ its rotated half extents, the sag against 0.7 * L * slack. Every cable is
	 * checked; WW_CELL_CABLES_DUMP=<tsv> writes one row per cable (world ends, the curve's z under the chord's
	 * middle, sag) for the
	 * independent reader to compare against the plugin's own bytes. */
	int cableBuilt = 0, cableWind = 0, cableEndBad = 0, cableSagBad = 0, cableVerts = 0, cableTris = 0;
	float cableEndWorst = 0.0f, cableSagWorst = 0.0f;
	QString cableDump;
	const QString cableDumpPath = wwEnvStr( "WW_CELL_CABLES_DUMP" );
	auto cableBuild = [&]( const Placement & p, std::vector<NativeSrcShape> * shapes ) -> bool {
		const EsmBendable & look = world.bendable( p.base );
		NativeSrcShape s;
		WwCableBuilt cb;
		if ( !wwCellCableShape( look, p.cableSpec, &s, &cb ) || cb.rings < 2 )
			return false;
		cableBuilt++;
		cableWind += cb.wind && wwCellCablesWind() ? 1 : 0;
		cableVerts += int( s.geom.pos.size() / 3 );
		cableTris += int( s.geom.tris.size() / 3 );
		auto world3 = [&]( size_t i ) {
			return p.pos + p.rot * ( Vector3( cb.centres[i * 3], cb.centres[i * 3 + 1], cb.centres[i * 3 + 2] ) * p.scale );
		};
		const Vector3 he( p.cableSpec.half[0], p.cableSpec.half[1], p.cableSpec.half[2] );
		const Vector3 wantA = p.pos - p.rot * ( he * p.scale ), wantB = p.pos + p.rot * ( he * p.scale );
		const Vector3 gotA = world3( 0 ), gotB = world3( size_t( cb.rings - 1 ) );
		const float endErr = qMax( ( gotA - wantA ).length(), ( gotB - wantB ).length() );
		const float sagErr = std::fabs( cb.sagMeasured - cb.sagExpected );
		const float sagTol = qMax( 0.5f, 0.01f * cb.sagExpected );
		cableEndWorst = qMax( cableEndWorst, endErr );
		cableSagWorst = qMax( cableSagWorst, sagErr );
		cableEndBad += endErr > 0.01f ? 1 : 0;
		cableSagBad += sagErr > sagTol ? 1 : 0;
		if ( !cableDumpPath.isEmpty() ) {
			std::vector<float> wc;
			wc.reserve( size_t( cb.rings ) * 3 );
			for ( int i = 0; i < cb.rings; i++ ) {
				const Vector3 q = world3( size_t( i ) );
				wc.insert( wc.end(), { q[0], q[1], q[2] } );
			}
			const float lowZ = ( gotA[2] + gotB[2] ) * 0.5f - wwCableDropAtMiddle( wc );   // the curve under the chord's middle
			cableDump += QStringLiteral( "%1\t%2\t%3\t%4 %5 %6\t%7 %8 %9\t%10\t%11\t%12\t%13\t%14\t%15\n" )
				.arg( p.ref, 8, 16, QLatin1Char( '0' ) ).arg( look.edid ).arg( cb.wind ? 1 : 0 )
				.arg( double( gotA[0] ), 0, 'f', 3 ).arg( double( gotA[1] ), 0, 'f', 3 ).arg( double( gotA[2] ), 0, 'f', 3 )
				.arg( double( gotB[0] ), 0, 'f', 3 ).arg( double( gotB[1] ), 0, 'f', 3 ).arg( double( gotB[2] ), 0, 'f', 3 )
				.arg( double( lowZ ), 0, 'f', 3 ).arg( double( cb.sagMeasured ), 0, 'f', 3 )
				.arg( double( cb.sagExpected ), 0, 'f', 3 ).arg( cb.rings ).arg( cb.slices )
				.arg( double( cb.tiles ), 0, 'f', 4 );
		}
		shapes->push_back( std::move( s ) );
		return true;
	};
	for ( const Placement & p : placements ) {
		if ( p.pcmbMesh >= 0 && pcmbMeshes[size_t( p.pcmbMesh )].drawn )
			continue;   // lane PCMB1: drawn by its precombined mesh
		const EsmLodBase & lb = p.pcmbModel.isEmpty() ? world.lodBase( p.base ) : pcmbBase;
		const bool isActor = !p.actorKey.isEmpty();
		const bool isWeap = !isActor && !p.cable && !lb.model.isEmpty() && weapons.wants( p.base );   // lane MISS1 (GAPLOOK2)
		// lane CABLES1: each cable's tube is its own (the key names the reference)
		const QString model = !p.pcmbModel.isEmpty() ? p.pcmbModel : isActor ? p.actorKey
			: p.cable ? QStringLiteral( "cable|%1" ).arg( p.ref, 8, 16, QLatin1Char( '0' ) )
			: isWeap ? QStringLiteral( "weap|%1" ).arg( p.base, 8, 16, QLatin1Char( '0' ) ) : lb.model;
		if ( model.isEmpty() ) {
			skippedByType[CellPickTable::typeName( lb.type )]++;
			continue;
		}
		/* Sky cards (Sky\CloudDistant*) are placed STATs the game draws in its sky layer; as world geometry
		 * one hides a whole town. Hidden and counted; WW_CELL_SKY=1 draws them. */
		WW_SWITCH_STATIC( bool, showSky, !wwEnv( "WW_CELL_SKY" ).isEmpty() );
		if ( !showSky && QString( model ).replace( '/', '\\' ).startsWith( QLatin1String( "sky\\" ), Qt::CaseInsensitive ) ) {
			skyCardsHidden++;
			continue;
		}
		if ( bakeLean && soupLeavesOut( p, true ) ) {
			leanSkipped++;
			continue;
		}
		/* The material swap: the ref's XMSP, else the base's MODS, applied at load as the LOD bake does
		 * (lodgen.cpp swapFor: first row per key wins, a self-swap is dropped). The cache key carries the swap. */
		const LodgenMaterialSubst * subst = nullptr;
		const QHash<QString, float> * cnamOf = nullptr;
		if ( p.swap ) {
			auto sit = swapCache.constFind( p.swap );
			if ( sit == swapCache.constEnd() ) {
				SwapUse use;
				const EsmMaterialSwap & mw = world.materialSwap( p.swap );
				if ( mw.exists ) {
					QSet<QString> seen;
					for ( const EsmMaterialSubst & row : mw.rows ) {
						const QString k = lodgenMaterialSwapKey( row.original );
						if ( k.isEmpty() || row.replacement.isEmpty() || seen.contains( k ) )
							continue;
						seen.insert( k );
						// the engine takes the index only below FLT_MAX (unset = FLT_MAX)
						if ( row.hasColorRemap && row.colorRemap < std::numeric_limits<float>::max() )
							use.cnam.insert( k, row.colorRemap );
						if ( lodgenMaterialSwapKey( row.replacement ) != k )
							use.sub.append( qMakePair( k, row.replacement ) );
					}
				}
				sit = swapCache.insert( p.swap, use );
			}
			if ( !sit->sub.isEmpty() )
				subst = &sit->sub;
			if ( !sit->cnam.isEmpty() )
				cnamOf = &sit->cnam;
		}
		const QString mkey = subst
			? QStringLiteral( "%1|%2" ).arg( model ).arg( p.swap, 8, 16, QChar( '0' ) ) : model;
		auto mit = modelCache.find( mkey );
		if ( mit == modelCache.end() ) {
			if ( modelsFailed.contains( mkey ) )
				continue;
			std::vector<NativeSrcShape> shapes;
			CellSpeed::Acc speedLoad( "model loads" );
			// One load per distinct model and swap, shared by the whole block. A placed model's root takes the
			// reference's transform (WW_CELL_REFS_RED=root composes it, debug); actors come from src/cellactor.cpp.
			bool okAhead = false;   // the answer read ahead, else a load here
			const bool okLoad = p.cable ? cableBuild( p, &shapes )
				: isActor ? actors.shapes( model, &shapes )
				: isWeap ? weapons.shapes( p.base, &shapes )
				: modelsAhead.take( model, subst, &shapes, &okAhead ) ? okAhead : refsRed != "root"
				? lodgenNativeLoadModelPlaced( const_cast<QString *>( &dataRoot ), model, subst, &shapes )
				: subst
				? lodgenNativeLoadModelSwapped( const_cast<QString *>( &dataRoot ), model, *subst, &shapes )
				: lodgenNativeLoadModel( const_cast<QString *>( &dataRoot ), model, &shapes );
			if ( !okLoad || shapes.empty() ) {
				modelsFailed.insert( mkey );
				continue;
			}
			modelLoads += ( isActor || p.cable ) ? 0 : 1;
			mit = modelCache.insert( mkey, shapes );
		}
		placementsSwapped += subst ? 1 : 0;
		if ( exportSink ) {
			CellExportPlaced e;
			e.ref = p.ref;
			e.base = p.base;
			e.part = p.part;
			e.model = model;
			e.key = mkey;
			e.swap = subst ? p.swap : 0;
			e.paintSwap = p.swap;
			for ( int r = 0; r < 3; r++ ) {
				e.pos[r] = p.pos[r];
				for ( int c = 0; c < 3; c++ )
					e.rot[r * 3 + c] = p.rot( r, c );
			}
			e.scale = p.scale;
			e.cellX = p.cellX;
			e.cellY = p.cellY;
			e.shapes = &mit.value();
			exportSink->placed( e );
			continue;
		}
		/* The paint: an MSWP row's CNAM replaces the palette row, only on a Greyscale_To_PaletteColor material.
		 * The row is found by the shape's original material (the plain load); the renderer samples the palette
		 * at paletteScale * vertex R, so the index goes in as R = CNAM / scale. */
		const std::vector<NativeSrcShape> * plainShapes = nullptr;
		if ( cnamOf ) {
			auto pit = subst ? modelCache.find( model ) : mit;
			if ( pit == modelCache.end() && !modelsFailed.contains( model ) ) {
				std::vector<NativeSrcShape> shapes;
				if ( ( refsRed != "root"
						? lodgenNativeLoadModelPlaced( const_cast<QString *>( &dataRoot ), model, nullptr, &shapes )
						: lodgenNativeLoadModel( const_cast<QString *>( &dataRoot ), model, &shapes ) ) && !shapes.empty() ) {
					modelLoads++;
					pit = modelCache.insert( model, shapes );
					mit = modelCache.find( mkey );   // an insert may rehash
				} else {
					modelsFailed.insert( model );
				}
			}
			if ( pit != modelCache.end() && pit.value().size() == mit.value().size() )
				plainShapes = &pit.value();
		}
		/* WW_CELL_SWAPLOG=<model substring>: every shape of a matching placement, its material
		 * before and after the swap and what the paint rule decided -- to stderr. */
		WW_SWITCH_STATIC( QString, swapLog, QString::fromLocal8Bit( wwEnv( "WW_CELL_SWAPLOG" ) ) );
		if ( !swapLog.isEmpty() && model.contains( swapLog, Qt::CaseInsensitive ) ) {
			fprintf( stderr, "SWAPLOG ref %08x model %s swap %08x subst %d cnam %d modc %g\n", p.ref,
				qPrintable( model ), p.swap, subst ? int( subst->size() ) : 0, cnamOf ? int( cnamOf->size() ) : 0,
				lb.hasColorRemap ? double( lb.colorRemap ) : -1.0 );
			if ( cnamOf )
				for ( auto c = cnamOf->cbegin(); c != cnamOf->cend(); ++c )
					fprintf( stderr, "SWAPLOG   cnam %s = %g\n", qPrintable( c.key() ), double( c.value() ) );
			for ( size_t si = 0; si < mit.value().size(); si++ ) {
				const NativeSrcShape & s = mit.value()[si];
				fprintf( stderr, "SWAPLOG   shape %d mat %s orig %s g2p %d scale %g\n", int( si ),
					qPrintable( s.matName ), plainShapes ? qPrintable( ( *plainShapes )[si].matName ) : "-",
					int( s.g2p ), double( s.g2pScale ) );
			}
		}

		// the overlay key for THIS placement
		float rgb[3] = { 1.0f, 1.0f, 1.0f };
		quint64 okey = 0;
		bool haveKey = false;
		switch ( spec.overlay ) {
		case CellOverlay::RecordType:
			okey = quint64( lb.type );
			haveKey = true;
			break;
		case CellOverlay::HasLod: {
			quint32 mask = 0;
			for ( int k = 0; k < 4; k++ ) {
				if ( !lb.models[k].isEmpty() )
					mask |= 1U << k;
			}
			okey = quint64( mask ) | 0x100ULL;
			haveKey = true;
			break;
		}
		case CellOverlay::Layer:
#ifdef ESM_HAS_CELL_FIELDS
			okey = quint64( p.layerForm ) | 0x200000000ULL;
			haveKey = true;
#endif
			break;
		case CellOverlay::Precombined:
			// XCRI is not read by this build; see the notes line
			break;
		case CellOverlay::Identity: {
			/* The .lodi group, made file-wide in cellidentity.cpp (a group id is dense per chunk). A reference
			 * with no group is NOLOD when its base has no LOD model, else ORPHAN (a defect). */
			const auto idIt = identity.constFind( p.ref );
			if ( idIt != identity.constEnd() ) {
				okey = quint64( idIt->group ) | 0x400000000000ULL;
				haveKey = true;
			} else {
				okey = p.expectLod ? OVERLAY_KEY_ORPHAN : OVERLAY_KEY_NOLOD;
				haveKey = true;
			}
			break;
		}
		default:
			break;
		}
		if ( haveKey ) {
			overlayKeyColour( okey, rgb );
			overlayLegend[okey]++;
		} else if ( colouring ) {
			// the overlay has nothing to say here: flat grey, counted, so all-grey means "no data"
			overlayKeyColour( OVERLAY_KEY_NONE, rgb );
			overlayLegend[OVERLAY_KEY_NONE]++;
		}
		if ( p.disabled ) {
			// tinted, so a shown-disabled ref is never mistaken for a live one
			rgb[0] = qMin( 1.0f, rgb[0] * 0.4f + 0.6f );
			rgb[1] *= 0.35f;
			rgb[2] *= 0.35f;
		}

		CellPickEntry pick;
		pick.refForm = p.ref;
		pick.baseForm = p.base;
		pick.baseType = lb.type;
		pick.scolPart = p.part;
		pick.model = model;
		pick.pos[0] = p.pos[0];
		pick.pos[1] = p.pos[1];
		pick.pos[2] = p.pos[2];
		pick.rot[0] = p.storedRot[0];
		pick.rot[1] = p.storedRot[1];
		pick.rot[2] = p.storedRot[2];
		pick.drawPos[0] = p.pos[0];
		pick.drawPos[1] = p.pos[1];
		pick.drawPos[2] = p.pos[2];
		pick.scale = p.scale;
		pick.cellX = p.cellX;
		pick.cellY = p.cellY;
		pick.persistent = p.persistent;
		pick.disabled = p.disabled;
		pick.marker = isMarkerModel( model );
		pick.hasLod = lb.hasLod;
		{   // the `.lodi` group, for the pick panel's rows
			const auto idIt = identity.constFind( p.ref );
			if ( idIt != identity.constEnd() ) {
				pick.group = idIt->group;
				pick.groupSize = idIt->size;
				pick.haveGroup = true;
			}
		}
		for ( int k = 0; k < 4; k++ )
			pick.lodModels[k] = lb.models[k];
#ifdef ESM_HAS_CELL_FIELDS
		pick.baseEdid = lb.edid;
		pick.layer = p.layerForm;
		pick.enableParent = p.enableParentForm;
		pick.enableParentOpposite = p.enableParentOppositeFlag;
#endif
		Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f ), hi( -3.4e38f, -3.4e38f, -3.4e38f );
		int fxLitSerial = -1;   // this placement's model in the lit-effect table, once a shape needs it
		int twSerial = -1;      // lane WINDTREE1: this placement's tree-wind serial, once a Tree_Anim shape needs it
		float twK[10] = { 0.0f, 0.0f, 0.0f, 0.0f, 3.4e38f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f };
		int role = 0;
		bool soupFoliage = false;   // alpha-tested leaves and grass cards never roof or wall a probe
		if ( probing && !p.disabled && !pick.marker ) {
			QString tn = CellPickTable::typeName( lb.type );
			role = isActor ? 0 : soupRole( tn );   // an actor never enters the probe soup
			// Sky meshes (distant clouds) are kilometer sheets over the town: a false roof everywhere.
			// Water planes have no collision, so FO4CS's rays pass them too.
			const QString ml = QString( model ).replace( '/', '\\' ).toLower();
			if ( role == 1 && ml.startsWith( QLatin1String( "sky\\" ) ) ) {
				role = 0;
				tn = QStringLiteral( "sky" );
			} else if ( role == 1 && ml.startsWith( QLatin1String( "water\\" ) ) ) {
				role = 0;
				tn = QStringLiteral( "water" );
			}
			soupFoliage = ml.startsWith( QLatin1String( "landscape\\" ) );
			/* A load door (XTEL) never opens in game: solid in the soup, no opening for rooms or the placer.
			 * WW_CELL_PROBE_LOADDOOR_RED=open keeps it a door (debug). */
			if ( role == 2 && p.loadDoor ) {
				soupLoadDoors++;
				if ( !loadDoorRed )
					role = 1;
			}
			if ( role == 0 )
				soupSkippedTypes[tn]++;
			else if ( role == 1 )
				soupRefs++;
			if ( role != 0 && !soupRefDump.isEmpty() )
				soupRefList += QStringLiteral( "%1\t%2\t%3\n" ).arg( p.ref, 8, 16, QLatin1Char( '0' ) ).arg( role ).arg( tn );
		}

		const size_t aoTri0 = probeSoup.tris.size() / 9;	// this placement's share of the soup
		for ( size_t si = 0; si < mit.value().size(); si++ ) {
			const NativeSrcShape & s = mit.value()[si];
			const size_t nv = s.geom.pos.size() / 3;
			if ( !nv || s.geom.tris.empty() )
				continue;
			/* lane ALPHATEST2: each vertex's alpha-test scale = its vertex alpha x the material's fAlpha (empty = all 1). The
			 * vertex alpha counts as the renderer counts it (src/gl/renderer.cpp: vertexColorOverride[3] = 1 unless SLSF1
			 * Vertex_Alpha): a colour stream drawn (the .lodo W4 rule), the Vertex_Alpha bit, and not a tree's wind weight.
			 * Returns the smallest scale. Lane GAPFIX1: the soup and the doors' masks both take it. */
			auto alphaScaleOf = [&]( std::vector<float> & sc ) -> float {
				sc.clear();
				if ( alphaPin || alphaNoScale || !s.nearFacts.alphaTest )
					return 1.0f;
				const bool va = s.geom.rgba.size() == nv * 4 && s.geom.vertexAlpha && !s.nearFacts.treeAnim;
				const float ma = std::clamp( s.matAlpha, 0.0f, 1.0f );
				if ( !va && ma == 1.0f )
					return 1.0f;
				sc.assign( nv, ma );
				if ( va )
					for ( size_t v = 0; v < nv; v++ )
						sc[v] = float( s.geom.rgba[v * 4 + 3] ) / 255.0f * ma;
				float lo = 1.0f;
				for ( float x : sc )
					lo = std::min( lo, x );
				if ( lo >= 1.0f )
					sc.clear();
				return lo;
			};
			/* The paint row this shape takes: the swap row's CNAM for its original material, else the base's MODC;
			 * only a Greyscale_To_PaletteColor material takes one. */
			bool cnamHere = false, havePaint = false;
			float paintIndex = 0.0f;
			if ( plainShapes ) {
				auto cit = cnamOf->constFind( lodgenMaterialSwapKey( ( *plainShapes )[si].matName ) );
				if ( cit != cnamOf->constEnd() ) {
					cnamHere = havePaint = true;
					paintIndex = cit.value();
				}
			}
			if ( !havePaint && isActor && actors.hairPaint( model, s.nearFacts.name, &paintIndex ) )
				havePaint = true;   // MODULES1 item 16: the actor's hair colour (NPC_ HCLF)
			if ( !havePaint && lb.hasColorRemap ) {
				havePaint = true;
				paintIndex = lb.colorRemap;
			}
			const bool palette = s.g2p && s.g2pScale > 1.0e-6f;
			const bool painted = palette && havePaint;
			// a triangle's material for the hit and cube albedo ways
			auto triMat = [&]( size_t t, const QString & tex, bool withPalette ) {
				ProbeSoup::TriMat m;
				m.tex = matTexOf( tex );
				if ( withPalette && s.g2p && !s.g2pTex.isEmpty() ) {
					m.pal = matTexOf( s.g2pTex );
					m.row = painted ? paintIndex : -1.0f;
					m.rowScale = s.g2pScale;
				}
				for ( int i = 0; i < 3; i++ ) {
					const size_t vi = size_t( s.geom.tris[t + size_t( i )] );
					if ( s.geom.uv.size() >= nv * 2 ) {
						m.uv[i * 2] = s.geom.uv[vi * 2];
						m.uv[i * 2 + 1] = s.geom.uv[vi * 2 + 1];
					}
					if ( s.geom.rgba.size() == nv * 4 )
						for ( int k = 0; k < 3; k++ )
							m.vc[i * 3 + k] = s.geom.rgba[vi * 4 + size_t( k )];
					if ( s.geom.nrm.size() >= nv * 3 ) {
						const Vector3 wn = p.rot * Vector3( s.geom.nrm[vi * 3], s.geom.nrm[vi * 3 + 1], s.geom.nrm[vi * 3 + 2] );
						const float l = wn.length();
						for ( int k = 0; k < 3; k++ )
							m.n[i * 3 + k] = l > 1e-6f ? qint16( std::lround( std::clamp( wn[k] / l, -1.0f, 1.0f ) * 32767.0f ) ) : 0;
					}
					if ( nmapOn && s.geom.tan.size() >= nv * 3 ) {   // the tangent the cell view draws with
						const Vector3 wt = p.rot * Vector3( s.geom.tan[vi * 3], s.geom.tan[vi * 3 + 1], s.geom.tan[vi * 3 + 2] );
						const float l = wt.length();
						for ( int k = 0; k < 3; k++ )
							m.t[i * 3 + k] = l > 1e-6f ? qint16( std::lround( std::clamp( wt[k] / l, -1.0f, 1.0f ) * 32767.0f ) ) : 0;
					}
				}
				/* the shape's tangent-space normal map (a model-space one, Shader Flags 1 bit 12, is
				 * left out and counted: its channels are model axes, not a tangent frame) */
				if ( nmapOn && !s.tex1.isEmpty() && s.geom.tan.size() >= nv * 3 ) {
					if ( s.shaderSF1 & ( 1U << 12 ) )
						soupNmapModelSpace++;
					else
						m.ntex = matTexOf( s.tex1 );
				}
				return m;
			};
			if ( role == 2 && giDoorGeom && !s.nearFacts.effectShader && s.effectTex0.isEmpty() && !s.nearFacts.decal ) {
				/* this door's triangles, as placed (closed). The bake never sees them (a door only
				 * tags its opening); the relight re-traces whatever crosses the door's box against them. */
				ProbeSoup::DoorGeom & dg = probeSoup.doorGeom;
				const int doorIdx = int( probeSoup.doors.size() );   // this placement's door, tagged after its shapes
				const bool glassy = s.nearFacts.alphaBlend;
				int dMap = -1;
				const quint8 dThr = s.nearFacts.alphaRef;
				std::vector<float> dScale;   // lane GAPFIX1: the door's mask takes the vertex alpha too (as the soup's)
				const float dScaleMin = glassy ? 1.0f : alphaScaleOf( dScale );
				if ( !glassy && !alphaPin && s.nearFacts.alphaTest && s.geom.uv.size() >= nv * 2 ) {
					const MaskInfo mi = maskOf( s.tex0 );
					const bool scaleHole = mi.map != -1 && double( mi.minA ) * double( dScaleMin ) < double( dThr );
					if ( mi.map >= 0 && ( mi.minA < int( dThr ) || scaleHole ) )
						dMap = mi.map;
					else if ( mi.map < -1 && scaleHole )
						dMap = fullMaskOf( s.tex0 );
				}
				if ( dMap < 0 )
					dScale.clear();
				dgScaled += dScale.empty() ? 0 : 1;
				dgShapes++;
				dgMasked += dMap >= 0 ? 1 : 0;
				dgGlass += glassy ? 1 : 0;
				for ( size_t t = 0; t + 2 < s.geom.tris.size(); t += 3 ) {
					float w[9];
					size_t vi[3] = { 0, 0, 0 };
					bool okTri = true;
					for ( int k = 0; k < 3 && okTri; k++ ) {
						vi[k] = size_t( s.geom.tris[t + size_t( k )] );
						okTri = vi[k] < nv;
						if ( !okTri )
							break;
						const Vector3 wp = p.pos + p.rot * ( Vector3( s.geom.pos[vi[k] * 3], s.geom.pos[vi[k] * 3 + 1],
							s.geom.pos[vi[k] * 3 + 2] ) * p.scale );
						for ( int c = 0; c < 3; c++ )
							w[k * 3 + c] = wp[c];
					}
					if ( !okTri )
						continue;
					if ( glassy ) {   // the soup's glass rule: T = 1 - a (1 - c), c and a at the UV centroid
						float uv[2] = { 0.5f, 0.5f }, vc[3] = { 1, 1, 1 }, lin[3] = { 1, 1, 1 }, ta = 1.0f, va = 1.0f;
						if ( s.geom.uv.size() >= nv * 2 )
							for ( int k = 0; k < 2; k++ )
								uv[k] = ( s.geom.uv[vi[0] * 2 + size_t( k )] + s.geom.uv[vi[1] * 2 + size_t( k )]
									+ s.geom.uv[vi[2] * 2 + size_t( k )] ) / 3.0f;
						if ( s.geom.rgba.size() == nv * 4 ) {
							for ( int k = 0; k < 3; k++ )
								vc[k] = ( s.geom.rgba[vi[0] * 4 + size_t( k )] + s.geom.rgba[vi[1] * 4 + size_t( k )]
									+ s.geom.rgba[vi[2] * 4 + size_t( k )] ) / ( 3.0f * 255.0f );
							va = ( s.geom.rgba[vi[0] * 4 + 3] + s.geom.rgba[vi[1] * 4 + 3] + s.geom.rgba[vi[2] * 4 + 3] ) / ( 3.0f * 255.0f );
						}
						if ( !probeAlb.sample( s.tex0, uv[0], uv[1], vc, lin, &ta ) ) {
							dgGlassUnread++;   // no map read: a neutral half-clear pane
							lin[0] = lin[1] = lin[2] = 1.0f;
							ta = 0.5f;
						}
						const float a = std::clamp( ta * va, 0.0f, 1.0f );
						dg.glass.insert( dg.glass.end(), w, w + 9 );
						for ( int c = 0; c < 3; c++ )
							dg.glassT.push_back( quint8( std::lround( std::clamp( 1.0f - a * ( 1.0f - std::clamp( lin[c], 0.0f, 1.0f ) ),
								0.0f, 1.0f ) * 255.0f ) ) );
						dg.glassDoor.push_back( doorIdx );
						continue;
					}
					dg.tris.insert( dg.tris.end(), w, w + 9 );
					dg.door.push_back( doorIdx );
					if ( dMap >= 0 ) {
						dg.amask.triOf.resize( dg.door.size(), -1 );
						probebvh::AlphaMask::Tri mt;
						mt.map = dMap;
						mt.thr = dThr;
						for ( int k = 0; k < 3; k++ ) {
							mt.uv[k * 2] = s.geom.uv[vi[k] * 2];
							mt.uv[k * 2 + 1] = s.geom.uv[vi[k] * 2 + 1];
							if ( !dScale.empty() )
								mt.as[k] = dScale[vi[k]];
						}
						dgTrisScaled += mt.scaled() ? 1 : 0;
						dg.amask.triOf.back() = int( dg.amask.tris.size() );
						dg.amask.tris.push_back( mt );
					}
				}
			}
			if ( role == 1 ) {
				if ( baking && probeGlassFeed( probeSoup, probeAlb, s, p.pos, p.rot, p.scale, p.ref, model,
						glassDump.isEmpty() ? nullptr : &glassCensus ) )
					soupGlassShapes++;
				const bool refractOnly = !s.nearFacts.effectShader && ( s.shaderSF1 & ( 1U << 15 ) ) && !refractKeepRed;
				if ( refractOnly ) {   // refraction-only, no surface
					soupRefractShapes++;
					soupRefractTris += int( s.geom.tris.size() / 3 );
					soupRefractModels[model]++;
				}
				const bool waterSurf = s.nearFacts.waterShader && !waterSoupRed;
				if ( waterSurf ) {
					soupWaterShapes++;
					soupWaterTris += int( s.geom.tris.size() / 3 );
				}
				if ( refractOnly || waterSurf || s.nearFacts.effectShader || !s.effectTex0.isEmpty() || s.nearFacts.alphaBlend
					|| s.nearFacts.decal || ( soupFoliage && s.nearFacts.alphaTest && !foliageKeep ) ) {
					soupShapesDropped++;
					/* An additive effect surface (neon tubes) can only add light, so its triangles go into the soup's veils
					 * with the color the renderer draws (map x vertex color x base color x scale, gamma 2.2, times alpha
					 * when the blend reads it), the mean of 10 points per triangle. */
					if ( baking && !emitPin && emitRed != "noeffects" && s.nearFacts.effectShader && !refractOnly ) {
						const char * why = nullptr;
						if ( !s.effectMatRead )
							why = "no material read";
						else if ( !s.bakeBlend || s.bakeBlendDst != 0 || !( s.bakeBlendSrc == 6 || s.bakeBlendSrc == 0 ) )
							why = "not additive";
						else if ( s.bakeSoft )
							why = "soft (glow card, mist, beam)";
						else if ( s.effectLit )
							why = "lit effect";
						else if ( s.billboard || s.g2p )
							why = "billboard or palette";
						else if ( s.nearFacts.decal )
							why = "decal";
						const bool srcA = s.bakeBlendSrc == 6;
						const size_t vFirst = probeSoup.veil.count();
						double vArea = 0, vPow[3] = { 0, 0, 0 };
						bool unread = false;
						for ( size_t t = 0; !why && t + 2 < s.geom.tris.size(); t += 3 ) {
							size_t vi[3];
							bool okTri = true;
							float w[9];
							for ( int k = 0; k < 3 && okTri; k++ ) {
								vi[k] = size_t( s.geom.tris[t + size_t( k )] );
								okTri = vi[k] < nv;
								if ( !okTri )
									break;
								const Vector3 wp = p.pos + p.rot * ( Vector3( s.geom.pos[vi[k] * 3], s.geom.pos[vi[k] * 3 + 1],
									s.geom.pos[vi[k] * 3 + 2] ) * p.scale );
								for ( int c = 0; c < 3; c++ )
									w[k * 3 + c] = wp[c];
							}
							if ( !okTri )
								continue;
							double sum[3] = { 0, 0, 0 };
							int got = 0;
							for ( int i = 0; i < 4 && !unread; i++ )
								for ( int j = 0; i + j < 4; j++ ) {
									const float b1 = ( float( i ) + 1.0f / 3.0f ) / 4.0f, b2 = ( float( j ) + 1.0f / 3.0f ) / 4.0f;
									const float bw[3] = { 1.0f - b1 - b2, b1, b2 };
									float uv[2] = { 0.5f, 0.5f }, vc[3] = { 1, 1, 1 }, va = 1.0f, lin[3], ta = 1.0f;
									if ( s.geom.uv.size() >= nv * 2 )
										for ( int k = 0; k < 2; k++ )
											uv[k] = bw[0] * s.geom.uv[vi[0] * 2 + size_t( k )] + bw[1] * s.geom.uv[vi[1] * 2 + size_t( k )]
												+ bw[2] * s.geom.uv[vi[2] * 2 + size_t( k )];
									if ( s.geom.rgba.size() == nv * 4 ) {
										for ( int k = 0; k < 3; k++ )
											vc[k] = ( bw[0] * s.geom.rgba[vi[0] * 4 + size_t( k )] + bw[1] * s.geom.rgba[vi[1] * 4 + size_t( k )]
												+ bw[2] * s.geom.rgba[vi[2] * 4 + size_t( k )] ) / 255.0f;
										va = ( bw[0] * s.geom.rgba[vi[0] * 4 + 3] + bw[1] * s.geom.rgba[vi[1] * 4 + 3]
											+ bw[2] * s.geom.rgba[vi[2] * 4 + 3] ) / 255.0f;
									}
									if ( s.effectTex0.isEmpty() ) {   // no map: the shader's white
										for ( int k = 0; k < 3; k++ )
											lin[k] = std::pow( std::max( vc[k] * s.bakeColor[k], 0.0f ), 2.2f );
									} else if ( probeAlb.sample( s.effectTex0, uv[0], uv[1], vc, lin, &ta ) ) {
										for ( int k = 0; k < 3; k++ )
											lin[k] *= std::pow( std::max( s.bakeColor[k], 0.0f ), 2.2f );
									} else {
										unread = true;
										break;
									}
									const double a = srcA ? double( std::clamp( ta * va * s.matAlpha * s.matAlpha, 0.0f, 1.0f ) ) : 1.0;
									for ( int k = 0; k < 3; k++ )
										sum[k] += double( lin[k] ) * a;
									got++;
								}
							if ( unread ) {
								why = "map unread";
								break;
							}
							if ( !got || !( sum[0] + sum[1] + sum[2] > 0 ) )
								continue;
							const double e1[3] = { double( w[3] ) - w[0], double( w[4] ) - w[1], double( w[5] ) - w[2] };
							const double e2[3] = { double( w[6] ) - w[0], double( w[7] ) - w[1], double( w[8] ) - w[2] };
							const double cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2], cz = e1[0] * e2[1] - e1[1] * e2[0];
							const double ar = 0.5 * std::sqrt( cx * cx + cy * cy + cz * cz );
							if ( !( ar > 0 ) )
								continue;
							probeSoup.veil.tris.insert( probeSoup.veil.tris.end(), w, w + 9 );
							for ( int k = 0; k < 3; k++ ) {
								probeSoup.veil.le.push_back( float( sum[k] / got ) );
								vPow[k] += sum[k] / got * ar;
							}
							probeSoup.veil.two.push_back( s.nearFacts.twoSided ? 1 : 0 );
							vArea += ar;
						}
						if ( why ) {   // nothing of this shape stays
							probeSoup.veil.tris.resize( vFirst * 9 );
							probeSoup.veil.le.resize( vFirst * 3 );
							probeSoup.veil.two.resize( vFirst );
							veilLeftOut[QString::fromLatin1( why )]++;
						} else if ( probeSoup.veil.count() == vFirst ) {
							veilLeftOut[QStringLiteral( "black" )]++;
						} else {
							veilShapes++;
							veilRefs.insert( p.ref );
							// the double-count census: placed lights within 256 units of this placement
							int near = 0;
							for ( const EsmRefr & lr : lightRefs ) {
								const float dx = lr.pos[0] - p.pos[0], dy = lr.pos[1] - p.pos[1], dz = lr.pos[2] - p.pos[2];
								if ( dx * dx + dy * dy + dz * dz <= 256.0f * 256.0f && !startsDisabled( lr ) ) {
									near++;
									veilNearLights.insert( lr.formID );
								}
							}
							if ( near )
								veilRefsNearLight.insert( p.ref );
							if ( veilShapes <= 200 )
								veilModels += QStringLiteral( "    %1 | %2 | ref %3 | triangles %4, area %5 | Le mean %6,%7,%8 | lights within 256: %9\n" )
								.arg( model, s.matName ).arg( p.ref, 8, 16, QLatin1Char( '0' ) ).arg( int( probeSoup.veil.count() - vFirst ) )
								.arg( vArea, 0, 'f', 0 ).arg( vPow[0] / vArea, 0, 'f', 3 ).arg( vPow[1] / vArea, 0, 'f', 3 )
								.arg( vPow[2] / vArea, 0, 'f', 3 ).arg( near );
						}
					}
					if ( baking && decalFold && !refractOnly && !s.nearFacts.effectShader && s.effectTex0.isEmpty()
						&& ( s.nearFacts.alphaBlend || s.nearFacts.decal ) && !( soupFoliage && s.nearFacts.alphaTest ) ) {
						soupDecalShapes++;   // its albedo and coverage, the mean of 10 points a triangle
						for ( size_t t = 0; t + 2 < s.geom.tris.size(); t += 3 ) {
							size_t vi[3];
							bool okTri = true;
							float w[9];
							for ( int k = 0; k < 3; k++ ) {
								vi[k] = size_t( s.geom.tris[t + size_t( k )] );
								okTri = okTri && vi[k] < nv;
								if ( !okTri )
									break;
								const Vector3 wp = p.pos + p.rot * ( Vector3( s.geom.pos[vi[k] * 3], s.geom.pos[vi[k] * 3 + 1],
									s.geom.pos[vi[k] * 3 + 2] ) * p.scale );
								for ( int c = 0; c < 3; c++ )
									w[k * 3 + c] = wp[c];
							}
							if ( !okTri )
								continue;
							double sum[3] = { 0, 0, 0 }, sa = 0;
							int got = 0;
							for ( int i = 0; i < 4; i++ )
								for ( int j = 0; i + j < 4; j++ ) {
									const float b1 = ( float( i ) + 1.0f / 3.0f ) / 4.0f, b2 = ( float( j ) + 1.0f / 3.0f ) / 4.0f;
									const float bw[3] = { 1.0f - b1 - b2, b1, b2 };
									float uv[2] = { 0.5f, 0.5f }, vc[3] = { 1, 1, 1 }, va = 1.0f, lin[3], ta = 1.0f;
									if ( s.geom.uv.size() >= nv * 2 )
										for ( int k = 0; k < 2; k++ )
											uv[k] = bw[0] * s.geom.uv[vi[0] * 2 + size_t( k )] + bw[1] * s.geom.uv[vi[1] * 2 + size_t( k )]
												+ bw[2] * s.geom.uv[vi[2] * 2 + size_t( k )];
									if ( s.geom.rgba.size() == nv * 4 ) {
										for ( int k = 0; k < 3; k++ )
											vc[k] = ( bw[0] * s.geom.rgba[vi[0] * 4 + size_t( k )] + bw[1] * s.geom.rgba[vi[1] * 4 + size_t( k )]
												+ bw[2] * s.geom.rgba[vi[2] * 4 + size_t( k )] ) / 255.0f;
										va = ( bw[0] * s.geom.rgba[vi[0] * 4 + 3] + bw[1] * s.geom.rgba[vi[1] * 4 + 3]
											+ bw[2] * s.geom.rgba[vi[2] * 4 + 3] ) / 255.0f;
									}
									if ( !probeAlb.sample( s.tex0, uv[0], uv[1], vc, lin, &ta ) )
										continue;
									const double a = double( std::clamp( ta * va, 0.0f, 1.0f ) );
									for ( int k = 0; k < 3; k++ )
										sum[k] += lin[k] * a;
									sa += a;
									got++;
								}
							if ( !got || !( sa > 0 ) )
								continue;   // no map read, or nothing covered
							quint8 q[4];
							for ( int k = 0; k < 3; k++ )
								q[k] = quint8( std::lround( std::clamp( sum[k] / sa, 0.0, 1.0 ) * 255.0 ) );
							q[3] = quint8( std::lround( std::clamp( sa / got, 0.0, 1.0 ) * 255.0 ) );
							probeSoup.decal.insert( probeSoup.decal.end(), w, w + 9 );
							probeSoup.decalA.insert( probeSoup.decalA.end(), q, q + 4 );
						}
					}
					if ( wantExtra )   // WW_CELL_BAKE_ALBEDO_RED=nofilter: the cube sees what the soup leaves out
						for ( size_t t = 0; t + 2 < s.geom.tris.size(); t += 3 ) {
							bool okTri = true;
							float w[9];
							for ( int k = 0; k < 3 && okTri; k++ ) {
								const size_t vi = size_t( s.geom.tris[t + size_t( k )] );
								okTri = vi < nv;
								if ( !okTri )
									break;
								const Vector3 wp = p.pos + p.rot * ( Vector3( s.geom.pos[vi * 3], s.geom.pos[vi * 3 + 1],
									s.geom.pos[vi * 3 + 2] ) * p.scale );
								for ( int c = 0; c < 3; c++ )
									w[k * 3 + c] = wp[c];
							}
							if ( !okTri )
								continue;
							probeSoup.cubeExtra.insert( probeSoup.cubeExtra.end(), w, w + 9 );
							probeSoup.cubeExtraMat.push_back( triMat( t,
								s.nearFacts.effectShader || !s.effectTex0.isEmpty() ? s.effectTex0 : s.tex0, false ) );
						}
				} else {
					// this shape's alpha-test mask (-1: none, solid)
					int amMap = -1, amModel = -1;
					const quint8 amThr = s.nearFacts.alphaRef;
					/* Each vertex's scale = its vertex alpha x the material's fAlpha; vertex alpha counts as the renderer
					 * counts it (a color stream drawn, the Vertex_Alpha bit, and not a tree's wind weight). */
					std::vector<float> amScale;
					const float amScaleMin = alphaScaleOf( amScale );
					if ( !alphaPin && s.nearFacts.alphaTest && s.geom.uv.size() >= nv * 2 ) {
						const MaskInfo mi = maskOf( s.tex0 );
						// a hole exists where map alpha x scale < threshold (the smallest scale is a corner's)
						const bool scaleHole = mi.map != -1 && double( mi.minA ) * double( amScaleMin ) < double( amThr );
						if ( mi.map == -1 ) {
							amShapesUnread++;
						} else if ( ( mi.map < 0 || mi.minA >= int( amThr ) ) && !scaleHole ) {
							amShapesNoHole++;
							if ( amShapesNoHole <= 80 )
								amSolidList += QStringLiteral( "    %1 | %2 | %3 | threshold %4 map min alpha %5 scale min %6 | tris %7 | at %8 %9 %10\n" )
									.arg( model, s.matName, s.tex0 ).arg( int( amThr ) ).arg( mi.minA ).arg( double( amScaleMin ), 0, 'f', 3 )
									.arg( qint64( s.geom.tris.size() / 3 ) ).arg( double( p.pos[0] ), 0, 'f', 0 )
									.arg( double( p.pos[1] ), 0, 'f', 0 ).arg( double( p.pos[2] ), 0, 'f', 0 );
						} else if ( mi.map < 0 && ( amMap = fullMaskOf( s.tex0 ) ) < 0 ) {
							amShapesUnread++;   // read once, unreadable the second time (never seen)
						} else {
							if ( mi.map >= 0 )
								amMap = mi.map;
							amShapesScaleOnly += ( mi.map < 0 || mi.minA >= int( amThr ) ) ? 1 : 0;
							amShapesScaled += amScale.empty() ? 0 : 1;
							amShapes++;
							auto mit2 = maskModelIdx.constFind( model );
							if ( mit2 == maskModelIdx.constEnd() ) {
								mit2 = maskModelIdx.insert( model, int( probeSoup.amask.models.size() ) );
								probeSoup.amask.models.push_back( QString( model ).toStdString() );
							}
							amModel = *mit2;
						}
					}
					/* does this shape glow, as the renderer draws it (fo4_default.frag: emissive =
					 * hasEmit ? glowColor x glowMult x (hasGlowMap ? glowMap.rgb : 1) : 0)? -1 = no */
					int emIdx = -1;
					float emC[3] = { s.emitColor[0] * s.emitMult, s.emitColor[1] * s.emitMult, s.emitColor[2] * s.emitMult };
					/* lane LIGHTS3 (XEMI-GI): a placement's emittance replaces the emissive colour on the drawn shape, so
					 * the bounce takes it too (a region's colour at the bake's hour: the bake does not follow the clock) */
					float xeC[3];
					// lane LIGHTS5: emA = the colour under the other row state, kept so the row can flip live
					float emA[3] = { emC[0], emC[1], emC[2] };
					if ( p.xemi && s.extEmit && s.ownEmit
						&& !s.nearFacts.effectShader && ( ( p.xemi & 0x02000000U ) ? xemiRegnOn : xemiOn )
						&& wwCellXemiCode( p.xemi, xeC ) ) {
						for ( int k = 0; k < 3; k++ )
							( xemiGiOn ? emC : emA )[k] = xeC[k] * s.emitMult;
						if ( xemiGiOn )
							emXemiShapes++;
					}
					const bool emColor = emC[0] > 0.0f || emC[1] > 0.0f || emC[2] > 0.0f;
					const bool emAlt = emA[0] != emC[0] || emA[1] != emC[1] || emA[2] != emC[2];
					const bool emAltColor = emAlt && ( emA[0] > 0.0f || emA[1] > 0.0f || emA[2] > 0.0f );
					if ( !emitPin && emColor && !s.ownEmit )
						emOffShapes++;
					if ( !emitPin && ( emColor || emAltColor ) && ( s.ownEmit || emitRed == "noflag" ) ) {
						const bool useMap = s.glowFlag && emitRed != "nomask";
						int gm = -1;
						if ( useMap && s.glowTex.isEmpty() ) {
							emShapesBlack++;   // the flag with no map: the shader's sampler reads black
						} else if ( useMap && s.geom.uv.size() < nv * 2 ) {
							emShapesNoUv++;
						} else if ( useMap && ( gm = glowMapIdx( s.glowTex ) ) < 0 ) {
							emShapesUnread++;
						} else {
							QString ek = QStringLiteral( "%1|%2|%3|%4" ).arg( double( emC[0] ) ).arg( double( emC[1] ) )
								.arg( double( emC[2] ) ).arg( gm );
							if ( emAlt )
								ek += QStringLiteral( "|a%1|%2|%3" ).arg( double( emA[0] ) ).arg( double( emA[1] ) ).arg( double( emA[2] ) );
							auto eit = emitterOf.constFind( ek );
							if ( eit == emitterOf.constEnd() ) {
								ProbeEmit::Emitter em;
								for ( int k = 0; k < 3; k++ ) {
									em.e[k] = emC[k];
									em.alt[k] = emA[k];
								}
								em.hasAlt = emAlt;
								em.map = gm;
								eit = emitterOf.insert( ek, int( probeSoup.glow.emitters.size() ) );
								probeSoup.glow.emitters.push_back( em );
							}
							emIdx = *eit;
							emShapes += emColor ? 1 : 0;
							if ( emColor )
								emRefs.insert( p.ref );
							// the double-count census: placed lights within 256 units of this placement
							int near = 0;
							for ( const EsmRefr & lr : lightRefs ) {
								if ( !emColor )
									break;
								const float dx = lr.pos[0] - p.pos[0], dy = lr.pos[1] - p.pos[1], dz = lr.pos[2] - p.pos[2];
								if ( dx * dx + dy * dy + dz * dz <= 256.0f * 256.0f && !startsDisabled( lr ) ) {
									near++;
									emNearLights.insert( lr.formID );
								}
							}
							if ( emColor && emShapes <= 200 )
								emModels += QStringLiteral( "    %1 | %2 | %3 | e %4,%5,%6 | lights within 256: %7\n" )
								.arg( model, s.matName, useMap ? s.glowTex : QStringLiteral( "(whole surface)" ) )
								.arg( double( emC[0] ), 0, 'f', 3 ).arg( double( emC[1] ), 0, 'f', 3 ).arg( double( emC[2] ), 0, 'f', 3 )
								.arg( near );
							if ( near )
								emRefsNearLight.insert( p.ref );
						}
					}
					const int amFirst = probeSoup.triCount();
					const PbrmMaterial * shapePbrm = soupAlb ? bakePbrmFor( s ) : nullptr;   // lane FIXPACK1
					for ( size_t t = 0; t + 2 < s.geom.tris.size(); t += 3 ) {
						float w[3][3];
						bool okTri = true;
						for ( int k = 0; k < 3; k++ ) {
							const size_t vi = size_t( s.geom.tris[t + size_t( k )] );
							if ( vi >= nv ) {
								okTri = false;
								break;
							}
							const Vector3 lp( s.geom.pos[vi * 3 + 0], s.geom.pos[vi * 3 + 1],
								s.geom.pos[vi * 3 + 2] );
							const Vector3 wp = p.pos + p.rot * ( lp * p.scale );
							w[k][0] = wp[0];
							w[k][1] = wp[1];
							w[k][2] = wp[2];
						}
						if ( okTri && soupAlb ) {
							// the map at the triangle's UV centroid, times its vertex color
							float uv[2] = { 0.5f, 0.5f }, vc[3] = { 1, 1, 1 }, lin[3];
							const size_t i0 = size_t( s.geom.tris[t] ), i1 = size_t( s.geom.tris[t + 1] ),
								i2 = size_t( s.geom.tris[t + 2] );
							if ( s.geom.uv.size() >= nv * 2 )
								for ( int k = 0; k < 2; k++ )
									uv[k] = ( s.geom.uv[i0 * 2 + size_t( k )] + s.geom.uv[i1 * 2 + size_t( k )]
										+ s.geom.uv[i2 * 2 + size_t( k )] ) / 3.0f;
							if ( s.geom.rgba.size() == nv * 4 )
								for ( int k = 0; k < 3; k++ )
									vc[k] = ( s.geom.rgba[i0 * 4 + size_t( k )] + s.geom.rgba[i1 * 4 + size_t( k )]
										+ s.geom.rgba[i2 * 4 + size_t( k )] ) / ( 3.0f * 255.0f );
							/* A masked triangle whose UV centroid is a hole reads its color at the nearest solid point (a 4x4
							 * barycentric grid), so no ray stops on a hole; the scale interpolates like the vertex color. */
							auto amS = [&]( float b0, float b1, float b2 ) -> double {
								return amScale.empty() ? 1.0
									: double( b0 * amScale[i0] + b1 * amScale[i1] + b2 * amScale[i2] );
							};
							if ( amMap >= 0 && probeSoup.amask.holeAt( amMap, uv[0], uv[1], amThr, amS( 1.0f / 3, 1.0f / 3, 1.0f / 3 ) ) ) {
								double bestD = 1e300;
								float buv[2] = { uv[0], uv[1] };
								for ( int a = 0; a < 4; a++ )
									for ( int c = 0; a + c < 4; c++ ) {
										const float b1 = ( a + 0.5f ) / 4.5f, b2 = ( c + 0.5f ) / 4.5f, b0 = 1.0f - b1 - b2;
										const float q[2] = {
											b0 * s.geom.uv[i0 * 2] + b1 * s.geom.uv[i1 * 2] + b2 * s.geom.uv[i2 * 2],
											b0 * s.geom.uv[i0 * 2 + 1] + b1 * s.geom.uv[i1 * 2 + 1] + b2 * s.geom.uv[i2 * 2 + 1] };
										const double dd = std::pow( b1 - 1.0 / 3, 2 ) + std::pow( b2 - 1.0 / 3, 2 );
										if ( dd < bestD && !probeSoup.amask.holeAt( amMap, q[0], q[1], amThr, amS( b0, b1, b2 ) ) ) {
											bestD = dd;
											buv[0] = q[0];
											buv[1] = q[1];
										}
									}
								amAlbMoved += bestD < 1e300 ? 1 : 0;
								uv[0] = buv[0];
								uv[1] = buv[1];
							}
							quint8 rgb[3] = { 128, 128, 128 };
							/* a palette material is painted as the game paints it: the map's green
							 * picks the column, the paint index (or scale x vertex red) the row */
							// lane FIXPACK1: a .pbrm-served surface first (the PBR program draws it: no palette)
							const bool viaPbrm = shapePbrm && probeAlb.samplePbrm( *shapePbrm, uv[0], uv[1], vc, lin );
							albPbrm += viaPbrm ? 1 : 0;
							const bool viaPalette = !viaPbrm && s.g2p && !s.g2pTex.isEmpty()
								&& probeAlb.samplePalette( s.tex0, s.g2pTex, uv[0], uv[1],
									painted ? paintIndex : s.g2pScale * vc[0], lin );
							albPalette += viaPalette ? 1 : 0;
							if ( viaPbrm || viaPalette || probeAlb.sample( s.tex0, uv[0], uv[1], vc, lin ) ) {
								albTextured++;
								for ( int k = 0; k < 3; k++ )
									rgb[k] = quint8( std::lround( std::clamp( lin[k], 0.0f, 1.0f ) * 255.0f ) );
							} else {
								albUntextured++;
							}
							probeSoup.addTri( w[0], w[1], w[2], rgb );
							if ( wantMat )
								probeSoup.setLastMat( triMat( t, s.tex0, true ) );
							if ( baking && smoothOn && s.geom.nrm.size() >= nv * 3 ) {   // the NIF's vertex normals, world
								float vn9[9];
								for ( int i = 0; i < 3; i++ ) {
									const size_t vi = size_t( s.geom.tris[t + size_t( i )] );
									const Vector3 wn = p.rot * Vector3( s.geom.nrm[vi * 3], s.geom.nrm[vi * 3 + 1], s.geom.nrm[vi * 3 + 2] );
									for ( int k = 0; k < 3; k++ )
										vn9[i * 3 + k] = wn[k];
								}
								probeSoup.setLastNormals( vn9 );
								soupSmoothTris++;
							}
						} else if ( okTri ) {
							probeSoup.addTri( w[0], w[1], w[2] );
						}
						if ( okTri && s.nearFacts.twoSided )
							probeSoup.markLastTwoSided();   // no back face
						if ( okTri && amMap >= 0 ) {
							float tuv[6];
							for ( int k = 0; k < 3; k++ ) {
								const size_t vi = size_t( s.geom.tris[t + size_t( k )] );
								tuv[k * 2] = s.geom.uv[vi * 2];
								tuv[k * 2 + 1] = s.geom.uv[vi * 2 + 1];
							}
							float tas[3] = { 1.0f, 1.0f, 1.0f };
							if ( !amScale.empty() )
								for ( int k = 0; k < 3; k++ )
									tas[k] = amScale[size_t( s.geom.tris[t + size_t( k )] )];
							amTrisScaled += ( tas[0] != 1.0f || tas[1] != 1.0f || tas[2] != 1.0f ) ? 1 : 0;
							probeSoup.markLastMasked( amMap, amThr, tuv, amModel, tas );
						}
						if ( okTri && emIdx >= 0 ) {
							float tuv[6] = { 0, 0, 0, 0, 0, 0 };
							if ( s.geom.uv.size() >= nv * 2 )
								for ( int k = 0; k < 3; k++ ) {
									const size_t vi = size_t( s.geom.tris[t + size_t( k )] );
									tuv[k * 2] = s.geom.uv[vi * 2];
									tuv[k * 2 + 1] = s.geom.uv[vi * 2 + 1];
								}
							probeSoup.glow.markLast( probeSoup.triCount() - 1, emIdx, tuv );
						}
					}
					if ( !soupShapesPath.isEmpty() && probeSoup.triCount() > amFirst )
						soupShapes += QStringLiteral( "%1\t%2\t%3\t%4\t%5\n" ).arg( amFirst ).arg( probeSoup.triCount() - amFirst )
							.arg( model, s.matName, s.tex0 );
				}
			}
			// THE MESH'S OWN VERTEX COLORS: the loader kept them (geom.rgba, only where the game applies them)
			// and this view never drew them -- the Concord pickup came out bare rust orange.
			const bool ownColor = !colouring && s.geom.rgba.size() == nv * 4;
			shapesVertexColor += ownColor ? 1 : 0;
			float paletteR = 1.0f;
			bool repaint = false;
			if ( !colouring ) {
				if ( painted ) {
					repaint = true;
					paletteR = paintIndex / s.g2pScale;
					shapesRepainted++;
					modcShapes += cnamHere ? 0 : 1;
				} else if ( cnamHere ) {
					cnamNoPalette++;   // a swap row's CNAM the game ignores; a MODC on an unpainted part is normal
				}
			}
			/* A billboard shape takes a bucket of its own, its vertices in the
			 * billboard node's frame; the game drops the node's (and the reference's) rotation
			 * and faces the camera, which is what the viewer's NiBillboardNode does. */
			const bool bb = s.billboard && !glowRed && billboardShapes < glowCap;
			billboardFlat += ( s.billboard && !bb ) ? 1 : 0;
			Matrix bbInv;
			Vector3 bbPivot( s.bbPos[0], s.bbPos[1], s.bbPos[2] );
			float bbInvScale = 1.0f;
			QString bbOwn;
			if ( bb ) {
				Matrix bbRot;
				for ( int r = 0; r < 3; r++ )
					for ( int c = 0; c < 3; c++ )
						bbRot( r, c ) = s.bbRot[r * 3 + c];
				bbInv = bbRot.inverted();
				bbInvScale = s.bbScale > 1.0e-6f ? 1.0f / s.bbScale : 1.0f;
				bbOwn = QStringLiteral( "|BB|%1" ).arg( billboardShapes++ );
			}
			if ( !largeFixedCell.isEmpty() && largeFixedCell.contains( p.ref ) )	// lane LARGEREF4: buckets of its own
				bbOwn += QStringLiteral( "|\x03LR%1" ).arg( p.ref, 8, 16, QLatin1Char( '0' ) );
			/* A lit effect shape joins its placement's own bucket. The model's bound is the
			 * merge of its shapes' spheres, as a scene node merges its children's, placed by the reference. */
			if ( fxLitOn && s.effectLit && s.nearFacts.effectShader && !p.disabled
				&& ( fxLitSerial >= 0 || fxLitModels < fxLitCap ) ) {
				if ( fxLitSerial < 0 ) {
					auto bit = fxLitBound.constFind( mkey );
					if ( bit == fxLitBound.constEnd() ) {
						std::array<float, 4> all = { 0.0f, 0.0f, 0.0f, -1.0f };
						for ( const NativeSrcShape & o : mit.value() ) {
							float one[4];
							wwCellFxLitSphere( o.geom.pos.data(), o.geom.pos.size() / 3, one );
							wwCellFxLitMerge( all.data(), one );
						}
						bit = fxLitBound.insert( mkey, all );
					}
					const Vector3 wc = p.pos + p.rot * ( Vector3( bit.value()[0], bit.value()[1], bit.value()[2] ) * p.scale );
					WwFxLitModel m;
					for ( int k = 0; k < 3; k++ )
						m.center[k] = wc[k];
					m.radius = std::max( bit.value()[3], 0.0f ) * p.scale;
					m.ref = p.ref;
					m.model = model;
					if ( chunk ) {   // lane CELLSTREAM1: a local serial; registered when the cell is written
						chunk->fxModels.append( m );
						fxLitSerial = chunk->fxModels.size() - 1;
					} else {
						fxLitSerial = wwCellFxLitModel( nif, m );
					}
					fxLitModels++;
				}
				bbOwn += QStringLiteral( "|FL|%1" ).arg( fxLitSerial );
				fxLitShapes++;
			}
			if ( isActor )
				bbOwn += QLatin1String( "|ACTOR" );   // own buckets; no decal lands on an actor
			quint32 xemiHere = 0;   // a bucket per colour
			if ( xemiBuild && p.xemi && !isActor && !( s.nearFacts.effectShader && s.effectLit ) ) {
				if ( s.extEmit ) {
					xemiHere = p.xemi;
					bbOwn += QStringLiteral( "|XE|%1" ).arg( p.xemi, 8, 16, QLatin1Char( '0' ) );
					( s.nearFacts.effectShader ? xemiShapesFx : xemiShapesLit )++;
				} else {
					xemiNoFlag++;
				}
			} else if ( xemiBuild && p.xemi && !isActor ) {
				xemiLitFx++;   // lane REDFIX1: Memory Den's 34 XEMI cards are all lit effects; the line said 0 of everything
			}
			/* lane CABLES1: a cable whose base has wind sensibility sways: the game draws it with its grass shader
			 * (the wind, the colour's 2.2 power) and its wave period is the base's wind flexibility. One bucket per
			 * base; the vertex alpha is the weight. The grass FADE is not applied (not measured for cables). */
			const EsmBendable * cableLook = p.cable ? &world.bendable( p.base ) : nullptr;
			const bool cableSway = cableLook && cableLook->windSensibility > 0.0f;	// MODULES1 R6-7: the red nowind is a draw gate now (cellgrass.cpp), live
			if ( cableSway )
				bbOwn += QStringLiteral( "|CABLEWIND|%1" ).arg( p.base, 8, 16, QLatin1Char( '0' ) );
			else if ( cableLook )
				bbOwn += QLatin1String( "|CABLE" );	// MODULES1 R6-4: never one bucket with a static of the same texture
			/* Lane WATER1: a placed water mesh (an ACTI whose WNAM names a WATR; its shape carries the water
			 * shader) gets a bucket per record, drawn by src/features/water/cellwater.h with that record's terms. */
			const WwWaterRecord * placedWater = nullptr;
			if ( !isActor && lb.waterType != 0 && s.nearFacts.waterShader && !s.nearFacts.effectShader ) {
				auto pw = placedWaterRecs.find( lb.waterType );
				if ( pw == placedWaterRecs.end() ) {
					WwWaterRecord rec;
					if ( !world.waterRecord( lb.waterType, rec ) )
						rec.form = 0;
					pw = placedWaterRecs.insert( lb.waterType, rec );
				}
				if ( pw.value().form != 0 ) {
					placedWater = &pw.value();
					bbOwn += QStringLiteral( "|W%1" ).arg( lb.waterType, 8, 16, QLatin1Char( '0' ) );
					placedWaterShapes++;
				}
			}
			/* lane WINDTREE1: a Tree_Anim shape sways about its reference (the game's per-object constants), so each
			 * placement gets its own buckets: pivot, world sum, 2 x the model's bound (merged shape spheres) x scale, and
			 * the STAT's DNAM leaf values when the model's root is a BSLeafAnimNode (else amplitude 0, frequency 1). */
			const bool twHere = treeWindOn && s.nearFacts.treeAnim && !bb && !isActor && !cableSway && !placedWater
				&& !s.nearFacts.effectShader;
			if ( twHere ) {
				if ( twSerial < 0 ) {
					auto bit = fxLitBound.constFind( mkey );
					if ( bit == fxLitBound.constEnd() ) {
						std::array<float, 4> all = { 0.0f, 0.0f, 0.0f, -1.0f };
						for ( const NativeSrcShape & o : mit.value() ) {
							float one[4];
							wwCellFxLitSphere( o.geom.pos.data(), o.geom.pos.size() / 3, one );
							wwCellFxLitMerge( all.data(), one );
						}
						bit = fxLitBound.insert( mkey, all );
					}
					const Vector3 piv = p.pos - origin;
					const float r2 = 2.0f * bit.value()[3] * p.scale;
					const bool leaf = s.nearFacts.rootLeafAnim;
					twK[0] = piv[0];
					twK[1] = piv[1];
					twK[2] = piv[2];
					twK[3] = p.pos[0] + p.pos[1] + p.pos[2];
					twK[4] = r2 > 0.0f ? r2 : 3.4e38f;
					twK[5] = leaf ? lb.leafAmplitude * p.scale : 0.0f;
					twK[6] = leaf ? lb.leafFrequency : 1.0f;
					const Vector3 ax = p.rot * Vector3( 1.0f, 1.0f, 1.0f );   // the object normal's sum, from the world normal
					twK[7] = ax[0];
					twK[8] = ax[1];
					twK[9] = ax[2];
					twSerial = treeWindModels++;
					treeWindLeaf += leaf ? 1 : 0;
				}
				bbOwn += QStringLiteral( "|TW|%1" ).arg( twSerial );
				treeWindShapes++;
			}
			if ( doorLiveRef && p.ref == doorLiveRef && !isActor ) {   // lane DOORLIVE1: drawn by its copied branch
				for ( size_t v = 0; v < nv; v++ ) {
					const Vector3 wp = p.pos + p.rot * ( Vector3( s.geom.pos[v * 3 + 0], s.geom.pos[v * 3 + 1], s.geom.pos[v * 3 + 2] ) * p.scale );
					for ( int k = 0; k < 3; k++ ) {
						lo[k] = qMin( lo[k], wp[k] );
						hi[k] = qMax( hi[k], wp[k] );
					}
				}
				pick.triangles += quint32( s.geom.tris.size() / 3 );
				doorLiveShapes++;
				continue;
			}
			if ( animObjOn && !isActor && !animObjRefs.contains( p.ref ) && !animObjCapped.contains( p.ref )
				&& lodgenModelMoves( model ) )
				( animObjRefs.size() < animObjCap ? animObjRefs : animObjCapped ).insert( p.ref );
			if ( animObjOn && !isActor && animObjRefs.contains( p.ref ) ) {   // lane FXPARITY2: drawn by its copy
				for ( size_t v = 0; v < nv; v++ ) {
					const Vector3 wp = p.pos + p.rot * ( Vector3( s.geom.pos[v * 3 + 0], s.geom.pos[v * 3 + 1], s.geom.pos[v * 3 + 2] ) * p.scale );
					for ( int k = 0; k < 3; k++ ) {
						lo[k] = qMin( lo[k], wp[k] );
						hi[k] = qMax( hi[k], wp[k] );
					}
				}
				pick.triangles += quint32( s.geom.tris.size() / 3 );
				animObjShapes++;
				continue;
			}
			/* lane MUSGI1: a fake fog / light-shaft card (gl/fakeair.h) takes its own bucket named "FakeAir ...";
			 * BSShape hides it while our Volumetric Air is on (wwFakeAirHidden) */
			WW_SWITCH_STATIC( bool, beamRed, wwEnvInt( "WW_CELL_FAKEAIR_BEAM_RED" ) == 1 );	// part 18: light beams draw
			const bool fakeAir = s.nearFacts.effectShader && !isActor && wwFakeAirModel( model ) && ( beamRed || !wwFakeAirLightBeam( model ) );
			if ( s.nearFacts.effectShader && !isActor && wwFakeAirModel( model ) && wwFakeAirLightBeam( model ) ) {	// part 30
				beamShapes++;
				beamModels[QString( model ).replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) ).section( QLatin1Char( '/' ), -1 )]++;
			}
			if ( fakeAir ) {
				bbOwn += QLatin1String( "|FA" );
				fakeAirShapes++;
				fakeAirModels[QString( model ).replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) ).section( QLatin1Char( '/' ), -1 )]++;
			}
			Bucket & b = bucketFor( s, colouring || ownColor || repaint, bbOwn );
			if ( fakeAir && !b.name.startsWith( QLatin1String( "FakeAir " ) ) )
				b.name.prepend( QLatin1String( "FakeAir " ) );
			/* MODULES1 R6-4: a cable has textures and no material file, so its property kept the block's defaults
			 * (Smoothness 1, Specular Strength 1): the sun's sharpest lobe at full strength on a 1-2 px tube drew it
			 * flat white. Nothing authored that lobe (the game draws these with its grass shader): strength 0.
			 * Red WW_CELL_CABLES_RED=spec keeps the defaults. */
			if ( cableLook && wwEnv( "WW_CELL_CABLES_RED" ).trimmed() != "spec" )
				b.noSpecLobe = true;
			if ( cableSway ) {
				b.grass = true;
				b.grassWave = cableLook->windFlexibility;
				b.grassNoFade = true;
			}
			if ( placedWater ) {
				b.water = true;
				b.waterRec = *placedWater;
			}
			if ( twHere ) {
				b.treeWind = true;
				for ( int k = 0; k < 10; k++ )
					b.treeWindK[k] = twK[k];
			}
			if ( fxLitSerial >= 0 && bbOwn.contains( QLatin1String( "|FL|" ) ) )
				b.fxLit = fxLitSerial;
			if ( xemiHere )
				b.xemi = xemiHere;
			if ( bb ) {
				b.billboard = true;
				b.bbPos = p.pos + p.rot * ( bbPivot * p.scale );
				b.bbScale = p.scale * s.bbScale;
				b.bbMode = s.bbMode;
			}
			/* A shape drawn neutral because its material would not read is counted per drawn shape (buckets weld),
			 * so "no magenta" never just means the failure got quieter. */
			if ( b.matUnreadable ) {
				shapesUnreadableMat++;
				if ( unreadableMatNames.size() < 8 && !s.matName.isEmpty()
					&& !unreadableMatNames.contains( s.matName ) )
					unreadableMatNames.append( s.matName );
			} else if ( !s.effectTex0.isEmpty() ) {
				shapesFromEffectMat++;
			}
			const int base = int( b.verts.size() );
			static const bool vaRed = qgetenv( "WW_CELL_VERTEXALPHA_RED" ) == "1";
			static const bool vaFlagRed = qgetenv( "WW_CELL_VERTEXALPHA_RED" ) == "flag";
			const bool keepVa = wwCellKeepsVertexAlpha( ownColor, !b.effectMat.isEmpty() || !b.effectBlock.isEmpty(),
				cableSway, s.geom.vertexAlpha, s.nearFacts.treeAnim, vaRed, vaFlagRed );
			for ( size_t v = 0; v < nv; v++ ) {
				const Vector3 lp( s.geom.pos[v * 3 + 0], s.geom.pos[v * 3 + 1],
					s.geom.pos[v * 3 + 2] );
				const Vector3 ln( s.geom.nrm.size() >= ( v + 1 ) * 3
					? Vector3( s.geom.nrm[v * 3 + 0], s.geom.nrm[v * 3 + 1], s.geom.nrm[v * 3 + 2] )
					: Vector3( 0.0f, 0.0f, 1.0f ) );
				const Vector3 lt( s.geom.tan.size() >= ( v + 1 ) * 3
					? Vector3( s.geom.tan[v * 3 + 0], s.geom.tan[v * 3 + 1], s.geom.tan[v * 3 + 2] )
					: Vector3( 1.0f, 0.0f, 0.0f ) );
				OutVert o;
				const Vector3 wp = p.pos + p.rot * ( lp * p.scale );
				if ( bb ) {   // the billboard node's own frame
					o.pos = bbInv * ( lp - bbPivot ) * bbInvScale;
					o.nrm = bbInv * ln;
					o.tan = bbInv * lt;
				} else {
					o.pos = wp - origin;
					o.nrm = p.rot * ln;
					o.tan = p.rot * lt;
				}
				o.bit = Vector3::crossproduct( o.nrm, o.tan );
				if ( o.bit.length() < 1.0e-6f )
					o.bit = Vector3( 0.0f, 0.0f, 1.0f );
				if ( twHere ) {   // lane WINDTREE1: the bitangent's length carries the sway weight, 2 + the vertex alpha
					const float wgt = s.geom.rgba.size() >= ( v + 1 ) * 4 ? float( s.geom.rgba[v * 4 + 3] ) / 255.0f : 1.0f;
					o.bit = o.bit * ( ( 2.0f + wgt ) / o.bit.length() );
				}
				o.uv = s.geom.uv.size() >= ( v + 1 ) * 2
					? Vector2( s.geom.uv[v * 2 + 0], s.geom.uv[v * 2 + 1] )
					: Vector2( 0.0f, 0.0f );
				for ( int c = 0; c < 3; c++ )
					o.chan[c] = ownColor ? float( s.geom.rgba[v * 4 + size_t( c )] ) / 255.0f : rgb[c];
				if ( repaint )
					o.chan[0] *= paletteR;
				if ( keepVa )
					o.chan[3] = float( s.geom.rgba[v * 4 + 3] ) / 255.0f;   // the shape's vertex alpha; a cable's wind weight
				b.verts.push_back( o );
				for ( int k = 0; k < 3; k++ ) {
					lo[k] = qMin( lo[k], wp[k] );
					hi[k] = qMax( hi[k], wp[k] );
				}
			}
			b.runStart.push_back( quint32( b.tris.size() ) );   // one culling run per placed shape
			b.runRef.push_back( p.ref );
			{	// lane OBJFADE1: the placement's whole bound (the model's, as placed) and its class, for the distance fade
				auto fb = fadeModelBound.constFind( mkey );
				if ( fb == fadeModelBound.constEnd() ) {
					Vector3 mlo( 3.4e38f, 3.4e38f, 3.4e38f ), mhi( -3.4e38f, -3.4e38f, -3.4e38f );
					for ( const NativeSrcShape & ms : mit.value() )
						for ( size_t q = 0; q + 2 < ms.geom.pos.size(); q += 3 )
							for ( int a = 0; a < 3; a++ ) {
								mlo[a] = qMin( mlo[a], ms.geom.pos[q + size_t( a )] );
								mhi[a] = qMax( mhi[a], ms.geom.pos[q + size_t( a )] );
							}
					const Vector3 mc = mlo[0] <= mhi[0] ? ( mlo + mhi ) / 2.0f : Vector3( 0.0f, 0.0f, 0.0f );
					float mr = 0.0f;
					for ( const NativeSrcShape & ms : mit.value() )
						for ( size_t q = 0; q + 2 < ms.geom.pos.size(); q += 3 )
							mr = qMax( mr, ( Vector3( ms.geom.pos[q], ms.geom.pos[q + 1], ms.geom.pos[q + 2] ) - mc ).length() );
					fb = fadeModelBound.insert( mkey, std::make_pair( mc, mr ) );
				}
				Bucket::RunFade rf;
				rf.c = p.pos + p.rot * ( fb->first * p.scale ) - origin;
				rf.r = fb->second * p.scale;
				rf.type = p.ref ? WwObjFade::typeOf( lb.type, isActor ) : quint8( WwObjFade::None );
				if ( rf.type != WwObjFade::None && !isActor ) {	// the late items' bits (the cull reads them by switch)
					const ESMFile::ESMRecord * fr = world.plugin() ? world.plugin()->findRecord( p.ref ) : nullptr;
					if ( ( lb.recordFlags & 0x8000u ) || ( fr && ( fr->flags & 0x8000u ) ) )
						rf.type |= WwObjFade::VisibleDistant;	// VWD: the ref's or its base's Visible When Distant
					if ( std::memcmp( &lb.type, "LIGH", 4 ) == 0 && ( world.light( p.base ).flags & 0x2u ) )
						rf.type |= WwObjFade::CarriedLight;	// LIGH: DATA flag "Can be Carried"
				}
				b.runFade.push_back( rf );
			}
			for ( size_t t = 0; t + 2 < s.geom.tris.size(); t += 3 ) {
				b.tris.push_back( BucketTri{ { quint32( base + int( s.geom.tris[t + 0] ) ),
					quint32( base + int( s.geom.tris[t + 1] ) ),
					quint32( base + int( s.geom.tris[t + 2] ) ) } } );
			}
			pick.triangles += quint32( s.geom.tris.size() / 3 );
			srcTris += qint64( s.geom.tris.size() / 3 );
		}
		// a copy in the probe soup (its triangles are the sky the probes saw it take)
		if ( aoBuild.on() && role == 1 && !isActor )
			aoBuild.consider( CellPickTable::typeName( lb.type ), model, mit.value(), p.pos, p.rot, p.scale, p.ref,
				aoTri0, probeSoup.tris.size() / 9 );
		if ( pick.triangles ) {
			for ( int k = 0; k < 3; k++ ) {
				pick.bmin[k] = lo[k];
				pick.bmax[k] = hi[k];
			}
			if ( role == 2 ) {   // a door only tags an opening
				ProbeSoup::Door d;
				d.ref = p.ref;
				for ( int k = 0; k < 3; k++ ) {
					d.lo[k] = lo[k];
					d.hi[k] = hi[k];
				}
				probeSoup.doors.push_back( d );
			}
			picks.append( pick );
			drawn += isActor ? 0 : 1;
		}
	}
	if ( exportSink ) {
		exportSink->decals( decalRefs );
		return true;   // lane GLTFCELL1: the export has what it came for
	}
	CellSpeed::mark( "models loaded and placements welded" );
	/* lane CABLES1: the cables' census. "XBSD refs" counts every reference read that carries one and is not
	 * deleted or hidden; "placed" those on a BNDS base that reached the placements; "built" those the
	 * generator made a tube for. */
	const QString cableLine = wwCellCablesOn()
		? QStringLiteral( "cables: on, XBSD refs %1 (on a BNDS base %2, on another base %3, drawn as its model), placed %4"
		                  " (detached %5), built %6, swaying %7, verts %8, tris %9; geometry gate: ends off %10 (worst %11),"
		                  " sag off %12 (worst %13)" )
			.arg( cableXbsd ).arg( cableBnds ).arg( cableOtherBase ).arg( cablePlaced ).arg( cableDetached )
			.arg( cableBuilt ).arg( cableWind ).arg( cableVerts ).arg( cableTris ).arg( cableEndBad )
			.arg( double( cableEndWorst ), 0, 'f', 4 ).arg( cableSagBad ).arg( double( cableSagWorst ), 0, 'f', 4 )
			+ ( wwCellCablesWind() ? QString() : QStringLiteral( "; wind off (WW_CELL_CABLES_RED=nowind)" ) )
			+ ( wwEnv( "WW_CELL_CABLES_RED" ).trimmed() == "spec"
				? QStringLiteral( "; specular lobe: the block's defaults, smoothness 1 x strength 1 (RED WW_CELL_CABLES_RED=spec)" )
				: QStringLiteral( "; specular lobe: strength 0 (no material names one; sun and lamps light it by diffuse only)" ) )
		: QStringLiteral( "cables: off (WW_CELL_CABLES_RED=off), XBSD refs %1 (on a BNDS base %2), placed 0" )
			.arg( cableXbsd ).arg( cableBnds );
	qInfo().noquote() << cableLine;
	if ( !cableDumpPath.isEmpty() ) {
		QFile df( cableDumpPath );
		if ( df.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
			df.write( ( QStringLiteral( "ref\tbase\twind\tendA\tendB\tmidZ\tsag\tsagWant\trings\tslices\ttiles\n" )
				+ cableDump ).toUtf8() );
	}

	/* ---- The game's grass (src/gl/cellgrass.h): every exterior cell's blades, placed the engine's way and
	 * welded into the cell's "|GRASS" buckets, drawn by the cell programs with the grass fade. */
	if ( wwCellGrassOn() ) {
		QString gWhy;
		qint64 gBlades = 0, gDrawn = 0, gVerts = 0, gTris = 0, gCells = 0, gNoModel = 0, gNeed = 0, gRoom = 0;
		QSet<quint32> gTypes;
		QElapsedTimer gClock;
		gClock.start();
		if ( spec.interior )
			gWhy = QStringLiteral( "interior" );
		else if ( !spec.terrain )
			gWhy = QStringLiteral( "no terrain" );
		else if ( spec.overlay != CellOverlay::None )
			gWhy = QStringLiteral( "overlay view" );
		if ( gWhy.isEmpty() ) {
			std::vector<WwGrassBlade> blades;
			for ( int y = y0; y <= y1; y++ )
				for ( int x = x0; x <= x1; x++ )
					if ( wwCellGrassPlace( world, x, y, blades ) )
						gCells++;
			gBlades = qint64( blades.size() );
			// each grass's model, loaded once (copied out: a later cache insert may rehash the cache)
			QHash<quint32, std::vector<NativeSrcShape>> gShapes;
			QHash<quint32, bool> gUniform;
			QHash<quint32, float> gWave;   // the GRAS wave period: the wind's phase is per grass type
			for ( const WwGrassBlade & bl : blades ) {
				if ( gUniform.contains( bl.form ) )
					continue;
				gUniform.insert( bl.form, false );
				EsmGrass g;
				if ( !world.grass( bl.form, g ) || g.model.isEmpty() )
					continue;
				gUniform[bl.form] = ( g.flags & 2 ) != 0;
				gWave[bl.form] = g.wavePeriod;
				auto mit = modelCache.find( g.model );
				if ( mit == modelCache.end() && !modelsFailed.contains( g.model ) ) {
					std::vector<NativeSrcShape> shapes;
					if ( lodgenNativeLoadModel( const_cast<QString *>( &dataRoot ), g.model, &shapes ) && !shapes.empty() )
						mit = modelCache.insert( g.model, shapes );
					else
						modelsFailed.insert( g.model );
				}
				if ( mit != modelCache.end() )
					gShapes.insert( bl.form, mit.value() );
			}
			// the vertex bill first: a field that would break the block's cap is refused whole, not cut in half
			qint64 have = 0;
			for ( auto bit = buckets.cbegin(); bit != buckets.cend(); ++bit )
				have += qint64( bit.value().verts.size() );
			gRoom = qint64( CELL_MAX_TOTAL_VERTS ) - have - 1000000;   // the ground and water still to come
			for ( const WwGrassBlade & bl : blades ) {
				const auto sit = gShapes.constFind( bl.form );
				if ( sit == gShapes.constEnd() )
					continue;
				for ( const NativeSrcShape & s : sit.value() )
					gNeed += qint64( s.geom.pos.size() / 3 );
			}
			if ( gNeed > gRoom ) {
				gWhy = QStringLiteral( "REFUSED: %1 vertices, room for %2 under the block cap" ).arg( gNeed ).arg( gRoom );
			} else {
				for ( const WwGrassBlade & bl : blades ) {
					const auto sit = gShapes.constFind( bl.form );
					if ( sit == gShapes.constEnd() ) {
						gNoModel++;
						continue;
					}
					float t[3], R[9], sc[3], shade = 1.0f;
					wwCellGrassTransform( bl, gUniform.value( bl.form ), t, R, sc, &shade );
					// the wind's per-blade phase offset rides in the bitangent's length (fo4_default.vert reads it back);
					// only the side mesh keeps float bitangents (document rows store Y and Z as bytes: offset 0 there)
					const float bitLen = cellMeshOn() ? 1024.0f + wwCellGrassPhaseOffset( bl ) : 1.0f;
					gTypes.insert( bl.form );
					gDrawn++;
					for ( const NativeSrcShape & s : sit.value() ) {
						const size_t nv = s.geom.pos.size() / 3;
						if ( !nv || s.geom.tris.size() < 3 )
							continue;
						Bucket & b = bucketFor( s, true, QStringLiteral( "|GRASS|%1" ).arg( bl.form, 8, 16, QLatin1Char( '0' ) ) );
						b.grass = true;
						b.grassWave = gWave.value( bl.form, 0.0f );
						const bool haveC = s.geom.rgba.size() >= nv * 4;
						const int base = int( b.verts.size() );
						const bool haveN = s.geom.nrm.size() >= nv * 3, haveT = s.geom.tan.size() >= nv * 3;
						for ( size_t v = 0; v < nv; v++ ) {
							const float p[3] = { s.geom.pos[v * 3 + 0] * sc[0], s.geom.pos[v * 3 + 1] * sc[1],
								s.geom.pos[v * 3 + 2] * sc[2] };
							const float ln[3] = { haveN ? s.geom.nrm[v * 3 + 0] : 0.0f, haveN ? s.geom.nrm[v * 3 + 1] : 0.0f,
								haveN ? s.geom.nrm[v * 3 + 2] : 1.0f };
							const float lt[3] = { haveT ? s.geom.tan[v * 3 + 0] : 1.0f, haveT ? s.geom.tan[v * 3 + 1] : 0.0f,
								haveT ? s.geom.tan[v * 3 + 2] : 0.0f };
							OutVert o;
							const Vector3 wp( t[0] + R[0] * p[0] + R[1] * p[1] + R[2] * p[2],
								t[1] + R[3] * p[0] + R[4] * p[1] + R[5] * p[2],
								t[2] + R[6] * p[0] + R[7] * p[1] + R[8] * p[2] );
							o.pos = wp - origin;
							o.nrm = Vector3( R[0] * ln[0] + R[1] * ln[1] + R[2] * ln[2],
								R[3] * ln[0] + R[4] * ln[1] + R[5] * ln[2], R[6] * ln[0] + R[7] * ln[1] + R[8] * ln[2] );
							if ( o.nrm.length() > 1.0e-6f )
								o.nrm.normalize();
							else
								o.nrm = Vector3( 0.0f, 0.0f, 1.0f );
							o.tan = Vector3( R[0] * lt[0] + R[1] * lt[1] + R[2] * lt[2],
								R[3] * lt[0] + R[4] * lt[1] + R[5] * lt[2], R[6] * lt[0] + R[7] * lt[1] + R[8] * lt[2] );
							if ( o.tan.length() > 1.0e-6f )
								o.tan.normalize();
							else
								o.tan = Vector3( 1.0f, 0.0f, 0.0f );
							o.bit = Vector3::crossproduct( o.nrm, o.tan );
							if ( o.bit.length() < 1.0e-6f )
								o.bit = Vector3( 0.0f, 0.0f, 1.0f );
							o.bit.normalize();
							o.bit *= bitLen;
							o.uv = s.geom.uv.size() >= ( v + 1 ) * 2
								? Vector2( s.geom.uv[v * 2 + 0], s.geom.uv[v * 2 + 1] ) : Vector2( 0.0f, 0.0f );
							// the game's v4.rgb * v5.w: the model's vertex colour times the blade's shade; A = the model's
							// vertex alpha, the wind's weight (no colours: (1,1,1,1))
							for ( int c = 0; c < 3; c++ )
								o.chan[c] = ( haveC ? float( s.geom.rgba[v * 4 + size_t( c )] ) / 255.0f : 1.0f ) * shade;
							o.chan[3] = haveC ? float( s.geom.rgba[v * 4 + 3] ) / 255.0f : 1.0f;
							b.verts.push_back( o );
						}
						for ( size_t tt = 0; tt + 2 < s.geom.tris.size(); tt += 3 )
							b.tris.push_back( BucketTri{ { quint32( base + int( s.geom.tris[tt + 0] ) ),
								quint32( base + int( s.geom.tris[tt + 1] ) ),
								quint32( base + int( s.geom.tris[tt + 2] ) ) } } );
						gVerts += qint64( nv );
						gTris += qint64( s.geom.tris.size() / 3 );
					}
				}
			}
		}
		const double gMb = double( gVerts * qint64( sizeof( OutVert ) ) + gTris * qint64( sizeof( BucketTri ) ) )
			/ ( 1024.0 * 1024.0 );
		if ( !chunk )
		wwCellGrassNote( nif, gWhy.isEmpty()
			? QStringLiteral( "cell grass: on, %1 blades placed in %2 cells, %3 drawn of %4 grass types (%5 without a "
			                  "model), verts %6, tris %7, weld %8 MB, place+weld %9 ms" )
				.arg( gBlades ).arg( gCells ).arg( gDrawn ).arg( gTypes.size() ).arg( gNoModel ).arg( gVerts )
				.arg( gTris ).arg( gMb, 0, 'f', 1 ).arg( gClock.elapsed() )
			: QStringLiteral( "cell grass: on, nothing drawn (%1); %2 blades placed in %3 cells" )
				.arg( gWhy ).arg( gBlades ).arg( gCells ) );
		CellSpeed::mark( "grass placed and welded" );
	}

	// ---- the ground, the water and the grid
	int landsDrawn = 0, waterCells = 0;
	QString groundNote;   // the painted ground's own census
	if ( spec.terrain || spec.water || spec.grid ) {
		Bucket ground;
		ground.name = QStringLiteral( "landscape" );
		ground.withColour = true;
		Bucket waterB;
		waterB.name = QStringLiteral( "water" );
		waterB.withColour = true;
		/* One water bucket per WATR record, so each surface draws with its own record's
		 * terms. The worldspace default (and a record that does not read) stays in waterB under the
		 * old key; an override (XCWT: the rivers, the marshes, the Glowing Sea) gets its own. */
		QMap<quint32, Bucket> waterByForm;
		QHash<quint32, bool> waterReadable;
		WwWaterRecord waterDefaultRec;
		if ( world.defaultWaterType() != 0 && world.waterRecord( world.defaultWaterType(), waterDefaultRec ) ) {
			waterB.water = true;
			waterB.waterRec = waterDefaultRec;
		}
		Bucket waterAll;                       // every cell's water quad, in the old bucket's order
		std::vector<quint32> waterQuadOwner;   // per quad: 0 = waterB, else the WATR form of its bucket
		std::vector<Vector3> waterCellAt;      // lane WATERLOOK1: per quad its cell's corner x, y and the water height
		std::vector<quint32> waterVert0, waterTri0;   // per quad: its first vertex and triangle in waterAll (+ end)
		Bucket gridB;
		gridB.name = QStringLiteral( "cell grid" );
		gridB.withColour = true;

		/* The painted ground for the whole rectangle in one call, welded with this file's own vertex writer:
		 * a hard-edged mosaic of the strongest layer per quad (cellground.h). */
		QVector<Bucket> groundBuckets;
		/* The blended ground: the quadrant's BTXT then every ATXT layer in paint order, each with its VTXT
		 * opacity in the vertex alpha. It owns the rectangle when it builds anything; the mosaic is its fallback. */
		QString splatNote;   // carried past the mosaic fallback
		/* The blend's vertex cap: WW_CELL_SPLAT_CAP overrides it so the refusal path can be exercised on a
		 * small block (a test hook, not a feature switch). */
		qint64 splatCap = qint64( CELL_MAX_TOTAL_VERTS );
		{
			bool capOk = false;
			const qint64 v = wwEnvInt( "WW_CELL_SPLAT_CAP", &capOk );
			if ( capOk && v > 0 )
				splatCap = v;
		}
		if ( spec.terrain ) {
			const qint64 splatVerts = cellSplatCountVerts( world, x0, y0, x1, y1 );
			/* The budget is printed whether or not it refuses. */
			splatNote = QStringLiteral( "; %L1 land vertices counted before "
				"allocating, against the %L2 cap" )
				.arg( splatVerts ).arg( splatCap );
			/* Checked before the allocation: a splat emits one quad per contributing layer, so a heavily painted
			 * block costs a multiple of the mosaic. Refusing here leaves the mosaic to draw the rectangle. */
			if ( splatVerts > 0 && splatVerts <= splatCap ) {
				CellSplatBuild sb;
				QString serr;
				if ( cellBuildSplat( world, x0, y0, x1, y1, origin[0], origin[1],
					CELL_GROUND_TILING, sb, &serr ) && !sb.quads.empty() ) {
					landsDrawn = sb.cells;
					groundNote = cellSplatLegend( sb ) + splatNote;
					if ( soupAlb ) {
						/* The ground's albedo per 128-unit quad: each pass's map mean x its VCLR x the pass's mean share,
						 * summed (the engine's weighted sum). */
						std::vector<size_t> order( sb.quads.size() );
						for ( size_t qi = 0; qi < order.size(); qi++ )
							order[qi] = qi;
						std::stable_sort( order.begin(), order.end(), [&sb]( size_t a, size_t b ) {
							return sb.quads[a].bucket < sb.quads[b].bucket;
						} );
						for ( size_t qi : order ) {
							const CellSplatQuad & q = sb.quads[qi];
							if ( q.bucket < 0 || q.bucket >= sb.buckets.size() )
								continue;
							float m[3];
							if ( !probeAlb.meanGamma( sb.buckets.at( q.bucket ).diffuse, m ) )
								continue;
							float wv = 0, vc[3] = { 0, 0, 0 };
							for ( int k = 0; k < 4; k++ ) {
								wv += q.v[k].w * 0.25f;
								for ( int c = 0; c < 3; c++ )
									vc[c] += q.v[k].rgb[c] * 0.25f;
							}
							const qint64 gx = qint64( std::lround( ( q.v[0].p[0] + origin[0] ) / 128.0f ) );
							const qint64 gy = qint64( std::lround( ( q.v[0].p[1] + origin[1] ) / 128.0f ) );
							const qint64 key = ( gx << 32 ) ^ ( gy & 0xffffffffll );
							auto it = landAlb.find( key );
							if ( it == landAlb.end() )
								it = landAlb.insert( key, std::array<float, 3>{ { 0.0f, 0.0f, 0.0f } } );
							std::array<float, 3> & col = it.value();
							for ( int c = 0; c < 3; c++ )
								col[c] += m[c] * vc[c] * std::clamp( wv, 0.0f, 1.0f );
						}
					}
					splatNote.clear();
					groundBuckets.resize( sb.buckets.size() );
					for ( int bi = 0; bi < sb.buckets.size(); bi++ ) {
						Bucket & gbk = groundBuckets[bi];
						const CellSplatBucket & src = sb.buckets.at( bi );
						gbk.name = src.diffuse.isEmpty()
							? QStringLiteral( "landscape" )
							: QFileInfo( src.diffuse ).fileName();
						gbk.matString = src.diffuse;
						gbk.normalTex = src.normal;
						gbk.specTex = src.spec;	// lane DUNESAND1: slot 7, the LTEX's _s (cellsplat.cpp)
						gbk.groundSpec = src.specWant;
						gbk.withColour = true;
						/* A layer pass is added; a base pass is opaque and scaled by its share in the shader. */
						gbk.hasAlpha = src.blend;
						gbk.alphaThreshold = 0;
						gbk.landSplat = true;
					}
					for ( const CellSplatQuad & q : sb.quads ) {
						if ( q.bucket < 0 || q.bucket >= groundBuckets.size() )
							continue;
						Bucket & gbk = groundBuckets[q.bucket];
						const int base = int( gbk.verts.size() );
						for ( int k = 0; k < 4; k++ ) {
							OutVert o;
							o.pos = Vector3( q.v[k].p[0], q.v[k].p[1], q.v[k].p[2] );
							o.nrm = Vector3( q.v[k].n[0], q.v[k].n[1], q.v[k].n[2] );	// the vertex's VNML
							o.tan = Vector3( 1.0f, 0.0f, 0.0f );
							o.bit = Vector3::crossproduct( o.nrm, o.tan );
							if ( o.bit.length() < 1.0e-6f )
								o.bit = Vector3( 0.0f, 1.0f, 0.0f );
							o.uv = Vector2( q.v[k].uv[0], q.v[k].uv[1] );
							for ( int c = 0; c < 3; c++ )
								o.chan[c] = q.v[k].rgb[c];
							o.chan[3] = q.v[k].w;
							gbk.verts.push_back( o );
						}
						gbk.tris.push_back( BucketTri{ { quint32( base ), quint32( base + 1 ),
							quint32( base + 2 ) } } );
						gbk.tris.push_back( BucketTri{ { quint32( base ), quint32( base + 2 ),
							quint32( base + 3 ) } } );
					}
				}
			} else if ( splatVerts > splatCap ) {
				/* Carried in splatNote and prefixed onto the fallback's note, so the refusal is never silent. */
				splatNote = QStringLiteral( "ground: the BLEND REFUSED -- %L1 vertices "
					"is past the %L2 cap; the hard-edged mosaic was drawn instead. " )
					.arg( splatVerts ).arg( splatCap );
			}
		}
		// the hard-edged mosaic: the fallback for the blend above
		if ( spec.terrain && groundBuckets.isEmpty() ) {
			CellGroundBuild gb;
			QString gerr;
			if ( cellBuildGround( world, x0, y0, x1, y1, origin[0], origin[1],
					CELL_GROUND_TILING, gb, &gerr ) && !gb.quads.empty() ) {
				landsDrawn = gb.cells;
				groundNote = splatNote + cellGroundLegend( gb );
				groundBuckets.resize( gb.buckets.size() );
				for ( int bi = 0; bi < gb.buckets.size(); bi++ ) {
					Bucket & gbk = groundBuckets[bi];
					const CellGroundBucket & src = gb.buckets.at( bi );
					/* matString takes a `.bgsm` or a diffuse texture, the same slot the model buckets use; an empty one
					 * gets emitBucket's `#AARRGGBB` pseudo-texture rather than magenta. */
					gbk.name = src.diffuse.isEmpty()
						? QStringLiteral( "landscape" )
						: QFileInfo( src.diffuse ).fileName();
					gbk.matString = src.diffuse;
					gbk.normalTex = src.normal;
					gbk.specTex = src.spec;	// lane DUNESAND2: the mosaic binds the _s too
					gbk.groundSpec = src.specWant;
					gbk.withColour = true;
				}
				for ( const CellGroundQuad & q : gb.quads ) {
					if ( q.bucket < 0 || q.bucket >= groundBuckets.size() )
						continue;
					Bucket & gbk = groundBuckets[q.bucket];
					const int base = int( gbk.verts.size() );
					for ( int k = 0; k < 4; k++ ) {
						OutVert o;
						o.pos = Vector3( q.v[k].p[0], q.v[k].p[1], q.v[k].p[2] );
						o.nrm = Vector3( q.nrm[0], q.nrm[1], q.nrm[2] );
						o.tan = Vector3( 1.0f, 0.0f, 0.0f );
						o.bit = Vector3::crossproduct( o.nrm, o.tan );
						if ( o.bit.length() < 1.0e-6f )
							o.bit = Vector3( 0.0f, 1.0f, 0.0f );
						o.uv = Vector2( q.v[k].uv[0], q.v[k].uv[1] );
						for ( int c = 0; c < 3; c++ )
							o.chan[c] = q.v[k].rgb[c];
						gbk.verts.push_back( o );
					}
					// the same quint16 index pair appendQuad writes; emitBucket does
					// the splitting, on triangle boundaries
					gbk.tris.push_back( BucketTri{ { quint32( base ), quint32( base + 1 ),
						quint32( base + 2 ) } } );
					gbk.tris.push_back( BucketTri{ { quint32( base ), quint32( base + 2 ),
						quint32( base + 3 ) } } );
				}
			} else {
				groundNote = QStringLiteral( "ground: the painted mosaic REFUSED (%1) -- the vertex-colour sheet was drawn instead" )
					.arg( gerr.isEmpty() ? QStringLiteral( "no LAND in the rectangle" ) : gerr );
			}
		}

		for ( int y = y0; y <= y1; y++ ) {
			for ( int x = x0; x <= x1; x++ ) {
				EsmLand land;
				/* The painted ground owns the rectangle when it built anything; this vertex-color sheet is only the
				 * fallback, so the two are never drawn on top of each other. */
				const bool haveLand = spec.terrain && groundBuckets.isEmpty()
					&& world.land( x, y, land );
				if ( haveLand ) {
					landsDrawn++;
					const float ox = float( x ) * CELL_UNITS;
					const float oy = float( y ) * CELL_UNITS;
					const float step = CELL_UNITS / float( LAND_GRID - 1 );
					for ( int row = 0; row + 1 < LAND_GRID; row++ ) {
						for ( int col = 0; col + 1 < LAND_GRID; col++ ) {
							const float xs[2] = { ox + float( col ) * step,
								ox + float( col + 1 ) * step };
							const float ys[2] = { oy + float( row ) * step,
								oy + float( row + 1 ) * step };
							const Vector3 a( xs[0] - origin[0], ys[0] - origin[1],
								land.heights[row][col] );
							const Vector3 b2( xs[1] - origin[0], ys[0] - origin[1],
								land.heights[row][col + 1] );
							const Vector3 c( xs[1] - origin[0], ys[1] - origin[1],
								land.heights[row + 1][col + 1] );
							const Vector3 d( xs[0] - origin[0], ys[1] - origin[1],
								land.heights[row + 1][col] );
							float rgb[3] = { 0.5f, 0.5f, 0.5f };
							if ( land.hasColors ) {
								for ( int k = 0; k < 3; k++ )
									rgb[k] = float( land.colors[row][col][k] ) / 255.0f;
							}
							Vector3 n = Vector3::crossproduct( b2 - a, d - a );
							if ( n.length() > 1.0e-6f )
								n.normalize();
							else
								n = Vector3( 0.0f, 0.0f, 1.0f );
							appendQuad( ground, a, b2, c, d, n, rgb );
						}
					}
				}
				float wh = 0.0f;
				quint32 waterForm = 0;
				if ( spec.water && world.cellWater( x, y, wh, &waterForm ) ) {
					waterCells++;
					const float ox = float( x ) * CELL_UNITS - origin[0];
					const float oy = float( y ) * CELL_UNITS - origin[1];
					Bucket * wb = &waterB;   // the bucket of the cell's own WATR record
					if ( waterForm != 0 && waterForm != world.defaultWaterType() ) {
						auto rd = waterReadable.find( waterForm );
						if ( rd == waterReadable.end() ) {
							WwWaterRecord rec;
							const bool ok = world.waterRecord( waterForm, rec );
							rd = waterReadable.insert( waterForm, ok );
							if ( ok ) {
								Bucket & nb = waterByForm[waterForm];
								nb.name = QStringLiteral( "water %1" )
									.arg( waterForm, 8, 16, QLatin1Char( '0' ) ).toUpper();
								nb.withColour = true;
								nb.water = true;
								nb.waterRec = rec;
							}
						}
						if ( rd.value() )
							wb = &waterByForm[waterForm];
					}
					waterQuadOwner.push_back( wb == &waterB ? 0u : waterForm );
					waterCellAt.push_back( Vector3( ox, oy, wh ) );
				}
				if ( spec.grid ) {
					/* The cell border as four thin vertical curtains, so it reads from above and from inside the block
					 * (a flat line vanishes at eye level). Coordinates are in the notes and the pick panel. */
					const float ox = float( x ) * CELL_UNITS - origin[0];
					const float oy = float( y ) * CELL_UNITS - origin[1];
					float base = 0.0f;
					EsmLand l2;
					if ( world.land( x, y, l2 ) )
						base = l2.heights[0][0];
					const float h = 512.0f;
					const float rgb[3] = { 0.85f, 0.75f, 0.25f };
					const float c[4][2] = { { ox, oy }, { ox + CELL_UNITS, oy },
						{ ox + CELL_UNITS, oy + CELL_UNITS }, { ox, oy + CELL_UNITS } };
					for ( int e = 0; e < 4; e++ ) {
						const int f = ( e + 1 ) % 4;
						appendQuad( gridB,
							Vector3( c[e][0], c[e][1], base ),
							Vector3( c[f][0], c[f][1], base ),
							Vector3( c[f][0], c[f][1], base + h ),
							Vector3( c[e][0], c[e][1], base + h ),
							Vector3( 0.0f, 0.0f, 1.0f ), rgb );
					}
				}
			}
		}
		if ( !ground.verts.empty() )
			buckets.insert( QStringLiteral( "\x01ground" ), ground );
		for ( int bi = 0; bi < groundBuckets.size(); bi++ ) {
			if ( groundBuckets[bi].verts.empty() )
				continue;
			// sorted after the sheet and before the water, one shape per texture
			buckets.insert( QStringLiteral( "\x01land%1" )
				.arg( bi, 3, 10, QLatin1Char( '0' ) ), groundBuckets[bi] );
		}
		/* lane WATERLOOK1: each cell's water a 4 x 4 grid of 1024 u quads on shared vertices, so the displaced
		 * water's tessellator (at most 64 splits an edge) reaches 16 u steps near instead of 64 u. The same plane,
		 * corners (bit for bit) and so the same bounds; neighbouring cells meet vertex to vertex. Past one shape's
		 * vertices the grid would cut the water into more shapes (their bounds would move): one quad a cell then. */
		const int wn = waterCellAt.size() * 25 <= size_t( MAX_SHAPE_VERTS ) ? 4 : 1;
		const float rgbW[3] = { 0.18f, 0.32f, 0.42f };
		for ( const Vector3 & c : waterCellAt ) {
			waterVert0.push_back( quint32( waterAll.verts.size() ) );
			waterTri0.push_back( quint32( waterAll.tris.size() ) );
			if ( wn == 1 ) {
				appendQuad( waterAll,
					Vector3( c[0], c[1], c[2] ),
					Vector3( c[0] + CELL_UNITS, c[1], c[2] ),
					Vector3( c[0] + CELL_UNITS, c[1] + CELL_UNITS, c[2] ),
					Vector3( c[0], c[1] + CELL_UNITS, c[2] ),
					Vector3( 0.0f, 0.0f, 1.0f ), rgbW );
				continue;
			}
			const quint32 base = quint32( waterAll.verts.size() );
			for ( int j = 0; j <= wn; j++ )
				for ( int i = 0; i <= wn; i++ ) {
					OutVert v;
					v.pos = Vector3( i == wn ? c[0] + CELL_UNITS : c[0] + float( i ) * ( CELL_UNITS / float( wn ) ),
						j == wn ? c[1] + CELL_UNITS : c[1] + float( j ) * ( CELL_UNITS / float( wn ) ), c[2] );
					v.nrm = Vector3( 0.0f, 0.0f, 1.0f );
					v.tan = Vector3( 1.0f, 0.0f, 0.0f );
					v.bit = Vector3( 0.0f, 1.0f, 0.0f );
					v.uv = Vector2( float( i ) / float( wn ), float( j ) / float( wn ) );
					v.chan[0] = rgbW[0];
					v.chan[1] = rgbW[1];
					v.chan[2] = rgbW[2];
					waterAll.verts.push_back( v );
				}
			for ( int j = 0; j < wn; j++ )
				for ( int i = 0; i < wn; i++ ) {	// counter-clockwise from +Z, appendQuad's diagonal
					const quint32 a = base + quint32( j * ( wn + 1 ) + i ), b = a + 1;
					const quint32 d = a + quint32( wn + 1 ), e = d + 1;
					waterAll.tris.push_back( BucketTri{ { a, b, e } } );
					waterAll.tris.push_back( BucketTri{ { a, e, d } } );
				}
		}
		waterVert0.push_back( quint32( waterAll.verts.size() ) );
		waterTri0.push_back( quint32( waterAll.tris.size() ) );
		// every water bucket carries ALL the water quads' vertices, in the one order the single water bucket
		// had; a quad of another record keeps its vertices through zero-area triangles (no
		// fragment).
		auto waterFill = [&]( Bucket & wb, quint32 owner ) {
			wb.verts = waterAll.verts;
			wb.tris.clear();
			bool owns = false;
			for ( size_t q = 0; q < waterQuadOwner.size(); q++ ) {
				if ( waterQuadOwner[q] == owner ) {
					for ( quint32 t = waterTri0[q]; t < waterTri0[q + 1]; t++ )
						wb.tris.push_back( waterAll.tris[t] );
					owns = true;
				} else {
					const quint32 b = waterVert0[q], n = waterVert0[q + 1] - b;
					for ( quint32 v = 0; v < n; v += 2 ) {
						const quint32 w = b + qMin( v + 1, n - 1 );
						wb.tris.push_back( BucketTri{ { b + v, w, w } } );
					}
				}
			}
			return owns;
		};
		if ( waterFill( waterB, 0u ) )
			buckets.insert( QStringLiteral( "\x01water" ), waterB );
		for ( auto wf = waterByForm.begin(); wf != waterByForm.end(); ++wf )
			if ( waterFill( wf.value(), wf.key() ) )
				buckets.insert( QStringLiteral( "\x01water|%1" )
					.arg( wf.key(), 8, 16, QLatin1Char( '0' ) ), wf.value() );
		if ( !gridB.verts.empty() )
			buckets.insert( QStringLiteral( "\x01grid" ), gridB );
	}

	/* ---- The placed decals: each is clipped out of the opaque surfaces welded above (src/celldecal.h)
	 * and drawn blended with the Decal flag. They never enter the probe soup (the game bakes no decals). */
	CellDecalResult decalResult;
	if ( !decalRefs.empty() ) {
		std::vector<CellDecalReceiver> receivers;
		// in key order: a hash's order changes from run to run and would change which of two equal crossings
		// a decal's ray keeps
		QStringList receiverKeys = buckets.keys();
		std::sort( receiverKeys.begin(), receiverKeys.end() );
		for ( const QString & key : receiverKeys ) {
			const auto it = buckets.constFind( key );
			const Bucket & b = it.value();
			if ( b.blend || b.hasAlpha || b.billboard || b.refract || !b.effectMat.isEmpty()
				|| !b.effectBlock.isEmpty() || b.verts.empty() || b.tris.empty()
				|| it.key().startsWith( QLatin1String( "\x01water" ) ) || it.key() == QLatin1String( "\x01grid" )
				|| it.key().contains( QLatin1String( "|ACTOR" ) ) )
				continue;
			CellDecalReceiver rc;
			rc.pos = &b.verts[0].pos[0];
			rc.nrm = &b.verts[0].nrm[0];
			rc.stride = sizeof( OutVert );
			rc.numVerts = b.verts.size();
			rc.tris = &b.tris[0].v[0];
			rc.numTris = b.tris.size();
			receivers.push_back( rc );
		}
		const float org[3] = { origin[0], origin[1], origin[2] };
		cellProjectDecals( world, dataRoot, decalRefs, receivers, org, decalResult,
			QString::fromLocal8Bit( wwEnv( "WW_CELL_DECAL_DUMP" ) ) );
		for ( const CellDecalMesh & m : decalResult.meshes ) {
			if ( m.tris.empty() )
				continue;
			Bucket b;
			b.name = m.name;
			b.matString = m.diffuse;
			b.normalTex = m.normal;
			b.specTex = m.spec;
			b.heightTex = m.height;	// lane DECALS1
			b.pomScale = m.parallaxScale;
			b.pomPasses = m.parallaxPasses;
			b.decal = true;
			b.decalAngle = !decalResult.vertexAngle;   // lane DECALANGLE
			b.decalMapped = b.decalAngle && decalResult.mapped;   // lane DECALANGLE2
			b.hasAlpha = true;       // blended; the vertex alpha carries the angle fade (or its dot, decalAngle)
			b.alphaThreshold = 0;
			b.withColour = true;
			b.verts.reserve( m.verts.size() );
			for ( const CellDecalVert & v : m.verts ) {
				OutVert o;
				o.pos = Vector3( v.pos[0], v.pos[1], v.pos[2] );
				o.nrm = Vector3( v.nrm[0], v.nrm[1], v.nrm[2] );
				o.tan = Vector3( v.tan[0], v.tan[1], v.tan[2] );
				o.bit = Vector3( v.bit[0], v.bit[1], v.bit[2] );
				o.uv = Vector2( v.uv[0], v.uv[1] );
				o.chan[3] = b.decalAngle ? v.angle : v.alpha;
				for ( int c = 0; b.decalMapped && c < 3; c++ )   // lane DECALANGLE2: D as a signed byte
					o.chan[c] = celldecalangle::dirToColour( v.dir[c] );
				b.verts.push_back( o );
			}
			for ( size_t t = 0; t + 2 < m.tris.size(); t += 3 )
				b.tris.push_back( BucketTri{ { m.tris[t], m.tris[t + 1], m.tris[t + 2] } } );
			buckets.insert( QStringLiteral( "\x02" ) + m.name, b );
			/* Placed decals also fold into the bake's albedo (mean color and coverage at 10 points per triangle;
			 * coverage = texture alpha x angle fade, as the visible draw blends it). */
			if ( baking && decalFold ) {
				soupPlacedDecals += m.decals;
				for ( size_t t = 0; t + 2 < m.tris.size(); t += 3 ) {
					const CellDecalVert * dv[3];
					bool okTri = true;
					float w[9];
					for ( int k = 0; k < 3; k++ ) {
						const size_t vi = size_t( m.tris[t + size_t( k )] );
						okTri = okTri && vi < m.verts.size();
						if ( !okTri )
							break;
						dv[k] = &m.verts[vi];
						for ( int c = 0; c < 3; c++ )
							w[k * 3 + c] = dv[k]->pos[c] + origin[c];
					}
					if ( !okTri )
						continue;
					double sum[3] = { 0, 0, 0 }, sa = 0;
					int got = 0;
					for ( int i = 0; i < 4; i++ )
						for ( int j = 0; i + j < 4; j++ ) {
							const float b1 = ( float( i ) + 1.0f / 3.0f ) / 4.0f, b2 = ( float( j ) + 1.0f / 3.0f ) / 4.0f;
							const float bw[3] = { 1.0f - b1 - b2, b1, b2 };
							float uv[2], vc[3] = { 1, 1, 1 }, lin[3], ta = 1.0f;
							for ( int k = 0; k < 2; k++ )
								uv[k] = bw[0] * dv[0]->uv[k] + bw[1] * dv[1]->uv[k] + bw[2] * dv[2]->uv[k];
							const float va = bw[0] * dv[0]->alpha + bw[1] * dv[1]->alpha + bw[2] * dv[2]->alpha;
							if ( !probeAlb.sample( m.diffuse, uv[0], uv[1], vc, lin, &ta ) )
								continue;
							const double a = double( std::clamp( ta * va, 0.0f, 1.0f ) );
							for ( int k = 0; k < 3; k++ )
								sum[k] += lin[k] * a;
							sa += a;
							got++;
						}
					if ( !got || !( sa > 0 ) )
						continue;
					quint8 q[4];
					for ( int k = 0; k < 3; k++ )
						q[k] = quint8( std::lround( std::clamp( sum[k] / sa, 0.0, 1.0 ) * 255.0 ) );
					q[3] = quint8( std::lround( std::clamp( sa / got, 0.0, 1.0 ) * 255.0 ) );
					probeSoup.decal.insert( probeSoup.decal.end(), w, w + 9 );
					probeSoup.decalA.insert( probeSoup.decalA.end(), q, q + 4 );
					soupPlacedDecalTris++;
				}
			}
		}
		for ( size_t i = 0; i < decalRefs.size(); i++ ) {
			const CellDecalFate f = decalResult.fates[i];
			if ( f == CellDecalFate::NoDecalData )
				skippedByType[QStringLiteral( "TXST" )]++;   // a texture set that is not a decal
			refTable.setFate( decalRefs[i].refRow, f == CellDecalFate::Drawn ? CellRefFate::Projected
				: ( f == CellDecalFate::NoDecalData ? CellRefFate::NoModel : CellRefFate::Refused ) );
		}
	}

	// ---- place the probes, write them, draw them
	QString probeNotes;
	QString giBakeDir;      // the folder the bake just wrote, relit once the lights are read
	std::shared_ptr<const ProbeVolumes> volGi;   // lane VOLFIT1: the Space rooms for the GI (WW_CELL_VOLUMES_GI=1); shared with the kept sky spec
	bool volGiOn = false;
	if ( probing ) {
		if ( !spec.interior && !( chunk && chunk->largeRef ) ) {	// AIRPERF1 r4: a large-ref unit has no ground of its own
			// the ground is part of what a column ray meets, painted or not
			QFile landDumpFile;   // WW_CELL_BAKE_LAND_DUMP: the land (heights + raw VNML)
			if ( !landDump.isEmpty() && baking ) {
				landDumpFile.setFileName( landDump );
				if ( landDumpFile.open( QIODevice::WriteOnly ) )
					landDumpFile.write( "LND1", 4 );
			}
			for ( int y = y0; y <= y1; y++ )
				for ( int x = x0; x <= x1; x++ ) {
					EsmLand l;
					if ( !world.land( x, y, l ) )
						continue;
					// lane AIRPERF1 r5: the soup's frame is the world's, whatever the document's origin (rttracesetrule.h)
					const float ox = float( rttracesetrule::soupCellOrigin( x, double( origin[0] ) ) );
					const float oy = float( rttracesetrule::soupCellOrigin( y, double( origin[1] ) ) );
					const float st = CELL_UNITS / float( LAND_GRID - 1 );
					if ( landDumpFile.isOpen() ) {
						const qint32 xy[2] = { x, y };
						const quint8 hn = l.hasNormals ? 1 : 0;
						landDumpFile.write( reinterpret_cast<const char *>( xy ), sizeof xy );
						landDumpFile.write( reinterpret_cast<const char *>( &hn ), 1 );
						landDumpFile.write( reinterpret_cast<const char *>( &l.heights[0][0] ), sizeof l.heights );
						landDumpFile.write( reinterpret_cast<const char *>( l.normalsRaw ), sizeof l.normalsRaw );
					}
					/* the ground's vertex normals -- its VNML, or (a LAND without one) the heights'
					 * central differences -- so a terrain hit gets the game's smooth normal, not its quad's face */
					auto landN = [&]( int r, int c, float * o ) {
						if ( l.hasNormals ) {
							for ( int k = 0; k < 3; k++ )
								o[k] = l.normals[r][c][k];
							return;
						}
						const int c0 = qMax( c - 1, 0 ), c1 = qMin( c + 1, LAND_GRID - 1 );
						const int r0 = qMax( r - 1, 0 ), r1 = qMin( r + 1, LAND_GRID - 1 );
						const float gx = ( l.heights[r][c1] - l.heights[r][c0] ) / ( float( c1 - c0 ) * st );
						const float gy = ( l.heights[r1][c] - l.heights[r0][c] ) / ( float( r1 - r0 ) * st );
						const float n = std::sqrt( gx * gx + gy * gy + 1.0f );
						o[0] = -gx / n;
						o[1] = -gy / n;
						o[2] = 1.0f / n;
					};
					if ( baking && smoothOn ) {
						if ( l.hasNormals )
							soupLandVnml++;
						else
							soupLandDerived++;
					}
					for ( int r = 0; r + 1 < LAND_GRID; r++ )
						for ( int c = 0; c + 1 < LAND_GRID; c++ ) {
							const float a[3] = { ox + c * st, oy + r * st, l.heights[r][c] };
							const float b[3] = { ox + ( c + 1 ) * st, oy + r * st, l.heights[r][c + 1] };
							const float cc[3] = { ox + ( c + 1 ) * st, oy + ( r + 1 ) * st, l.heights[r + 1][c + 1] };
							const float d[3] = { ox + c * st, oy + ( r + 1 ) * st, l.heights[r + 1][c] };
							if ( soupAlb ) {
								/* the splat's composite; without one, a stated dirt tone (sRGB 110, 100, 85)
								 * times the cell's VCLR */
								const qint64 gx = qint64( std::lround( a[0] / 128.0f ) ), gy = qint64( std::lround( a[1] / 128.0f ) );
								const auto it = landAlb.constFind( ( gx << 32 ) ^ ( gy & 0xffffffffll ) );
								float g[3] = { 110.0f / 255.0f, 100.0f / 255.0f, 85.0f / 255.0f };
								if ( it != landAlb.constEnd() ) {
									for ( int k = 0; k < 3; k++ )
										g[k] = ( *it )[size_t( k )];
									albLandSplat++;
								} else {
									if ( l.hasColors )
										for ( int k = 0; k < 3; k++ )
											g[k] *= ( l.colors[r][c][k] + l.colors[r][c + 1][k] + l.colors[r + 1][c + 1][k]
												+ l.colors[r + 1][c][k] ) / ( 4.0f * 255.0f );
									albLandFlat++;
								}
								quint8 rgb[3];
								for ( int k = 0; k < 3; k++ )
									rgb[k] = quint8( std::lround( ProbeAlbedo::srgbToLinear( g[k] ) * 255.0f ) );
								probeSoup.addTri( a, b, cc, rgb );
								if ( baking && smoothOn ) {
									float vn9[9];
									landN( r, c, vn9 );
									landN( r, c + 1, vn9 + 3 );
									landN( r + 1, c + 1, vn9 + 6 );
									probeSoup.setLastNormals( vn9 );
								}
								probeSoup.addTri( a, cc, d, rgb );
								if ( baking && smoothOn ) {
									float vn9[9];
									landN( r, c, vn9 );
									landN( r + 1, c + 1, vn9 + 3 );
									landN( r + 1, c, vn9 + 6 );
									probeSoup.setLastNormals( vn9 );
								}
							} else {
								probeSoup.addTri( a, b, cc );
								probeSoup.addTri( a, cc, d );
							}
						}
				}
			/* The cells' water planes, kept apart from the triangles (they stop no ray): the placer splits a column
			 * at the line, the bake splits a ray at the surface. Kind 0 = the worldspace default record. */
			if ( bakeWater ) {
				auto typeOf = [&]( quint32 form, const WwWaterRecord & r ) {
					ProbeSoup::WaterType w;
					w.form = form;
					w.fresnel = r.fresnel;
					w.reflectivity = r.reflectivity;
					for ( int k = 0; k < 3; k++ )
						w.uw[k] = wwWaterLin( r.underwater[k] );
					w.fogAmount = r.uwFogAmount;
					w.fogNear = r.uwFogNear;
					w.fogFar = r.uwFogFar;
					return w;
				};
				WwWaterRecord def;
				const quint32 defForm = world.defaultWaterType();
				if ( defForm && world.waterRecord( defForm, def ) )
					probeSoup.waterTypes.push_back( typeOf( defForm, def ) );
				else
					probeSoup.waterTypes.push_back( ProbeSoup::WaterType() );
				QHash<quint32, quint16> kindOf;
				kindOf.insert( defForm, 0 );
				for ( int y = y0; y <= y1; y++ )
					for ( int x = x0; x <= x1; x++ ) {
						float wh = 0.0f;
						quint32 form = 0;
						if ( !world.cellWater( x, y, wh, &form ) )
							continue;
						auto kt = kindOf.find( form );
						if ( kt == kindOf.end() ) {
							WwWaterRecord r;
							quint16 k = 0;   // an unreadable record: the default's terms
							if ( world.waterRecord( form, r ) ) {
								k = quint16( probeSoup.waterTypes.size() );
								probeSoup.waterTypes.push_back( typeOf( form, r ) );
							}
							kt = kindOf.insert( form, k );
						}
						const float ox = float( x ) * CELL_UNITS, oy = float( y ) * CELL_UNITS;
						const float a[3] = { ox, oy, wh }, b[3] = { ox + CELL_UNITS, oy, wh };
						const float c[3] = { ox + CELL_UNITS, oy + CELL_UNITS, wh }, d[3] = { ox, oy + CELL_UNITS, wh };
						probeSoup.addWater( a, b, c, kt.value() );
						probeSoup.addWater( a, c, d, kt.value() );
						soupWaterCells++;
					}
				probeSoup.waterApart = baking;   // the far ring's water, kind 0
			}
		}
	}
	if ( probing && !chunk ) {	// lane AIRPERF1 r4: a streamed cell places no probes, its soup goes to the traced set
		ProbePlaceSpec ps;
		int ownCells[4] = { 0, 0, -1, -1 };   // the probed cells x0, y0, x1, y1 (exterior only)
		if ( spec.interior ) {
			float mn[2] = { 3.4e38f, 3.4e38f }, mx[2] = { -3.4e38f, -3.4e38f };
			for ( size_t i = 0; i < probeSoup.tris.size(); i += 3 )
				for ( int k = 0; k < 2; k++ ) {
					mn[k] = qMin( mn[k], probeSoup.tris[i + size_t( k )] );
					mx[k] = qMax( mx[k], probeSoup.tris[i + size_t( k )] );
				}
			ps.minX = mn[0];
			ps.minY = mn[1];
			ps.maxX = mx[0];
			ps.maxY = mx[1];
		} else {
			// the probed block: the middle N x N of what is loaded (default the center cell)
			// (the PRTP band's Place, with no variable set: the whole loaded block)
			int pn = wwEnvInt( "WW_CELL_PROBES_N" );
			pn = qBound( 1, pn > 0 ? pn : ( spec.probes ? specAsked.n : 1 ), qMax( 1, spec.n ) );
			const int ph = ( pn - 1 ) / 2;
			ps.minX = float( spec.cx - ph ) * CELL_UNITS;
			ps.maxX = float( spec.cx + ph + 1 ) * CELL_UNITS;
			ps.minY = float( spec.cy - ph ) * CELL_UNITS;
			ps.maxY = float( spec.cy + ph + 1 ) * CELL_UNITS;
			ownCells[0] = spec.cx - ph;
			ownCells[1] = spec.cy - ph;
			ownCells[2] = spec.cx + ph;
			ownCells[3] = spec.cy + ph;
		}
		const QByteArray sp = wwEnv( "WW_CELL_PROBES_SPACING" );
		if ( !sp.isEmpty() && sp.toFloat() > 1.0f )
			ps.spacing = sp.toFloat();
		ps.red = QString::fromLatin1( wwEnv( "WW_PROBE_RED" ) );
		if ( roomclampPin && ps.red.isEmpty() )
			ps.red = QStringLiteral( "floor" );   // WW_CELL_ROOMCLAMP_PIN: the old floors
		if ( !probeSoup.doorGeom.empty() ) {
			/* drop the triangles of a door that was never tagged (no drawn triangles), and keep
			 * only the masks the doors use (renumbered; the soup's own list stays as it is) */
			const ProbeSoup::DoorGeom g = std::move( probeSoup.doorGeom );
			ProbeSoup::DoorGeom & dg = probeSoup.doorGeom;
			dg = ProbeSoup::DoorGeom();
			const int nd = int( probeSoup.doors.size() );
			std::map<int, int> mapNew;
			for ( size_t i = 0; i < g.door.size(); i++ ) {
				if ( g.door[i] < 0 || g.door[i] >= nd ) {
					dgDropped++;
					continue;
				}
				dg.tris.insert( dg.tris.end(), g.tris.begin() + long( i * 9 ), g.tris.begin() + long( i * 9 + 9 ) );
				dg.door.push_back( g.door[i] );
				if ( i < g.amask.triOf.size() && g.amask.triOf[i] >= 0 ) {
					probebvh::AlphaMask::Tri mt = g.amask.tris[size_t( g.amask.triOf[i] )];
					auto it = mapNew.find( mt.map );
					if ( it == mapNew.end() ) {
						it = mapNew.emplace( mt.map, int( dg.amask.maps.size() ) ).first;
						dg.amask.maps.push_back( probeSoup.amask.maps[size_t( mt.map )] );
						dg.amask.mapNames.push_back( probeSoup.amask.mapNames[size_t( mt.map )] );
					}
					mt.map = it->second;
					dg.amask.triOf.resize( dg.door.size(), -1 );
					dg.amask.triOf.back() = int( dg.amask.tris.size() );
					dg.amask.tris.push_back( mt );
				}
			}
			for ( size_t i = 0; i < g.glassDoor.size(); i++ ) {
				if ( g.glassDoor[i] < 0 || g.glassDoor[i] >= nd ) {
					dgDropped++;
					continue;
				}
				dg.glass.insert( dg.glass.end(), g.glass.begin() + long( i * 9 ), g.glass.begin() + long( i * 9 + 9 ) );
				dg.glassT.insert( dg.glassT.end(), g.glassT.begin() + long( i * 3 ), g.glassT.begin() + long( i * 3 + 3 ) );
				dg.glassDoor.push_back( g.glassDoor[i] );
			}
		}
		ProbePlaceResult pr;
		const bool placed = probePlace( probeSoup, ps, &pr );
		// past the loaded block, out to the bake's ray reach, the LOD files' far soup (after placing, which
		// the loaded block decides; before the dump)
		const QString farLine = bakeExterior && placed ? cellBakeFarSoup( spec, dataRoot, blockRed, probeSoup, &world ) : QString();
		PassTime::memLog( "probe soup built" );	// lane PERF1
		const QByteArray soupDump = wwEnv( "WW_CELL_PROBE_SOUP" );
		QString perr;
		if ( !soupDump.isEmpty() && !probeSoupWrite( QString::fromLocal8Bit( soupDump ), probeSoup, &perr ) )
			qWarning() << "WW_CELL_PROBE_SOUP:" << perr;
		// lane VOLFIT1: the markers beside the soup, so the headless `volumes` command sees what the view saw
		if ( !soupDump.isEmpty() && !probeVolumesMarkersWrite( QString::fromLocal8Bit( soupDump ) + QStringLiteral( ".markers" ), volMarkers ) )
			qWarning() << "WW_CELL_PROBE_SOUP: cannot write the markers";
		// lane VOLFIT1: WW_CELL_VOLUMES=<bake root> runs the Space stage (rooms, thresholds) into <root>/<World>/<X>_<Y>
		const QByteArray volRoot = wwEnv( "WW_CELL_VOLUMES" );
		if ( placed && !volRoot.isEmpty() ) {
			QElapsedTimer vt;
			vt.start();
			std::vector<ProbeVolumeAperture> volAps;
			for ( const ProbePoint & p : pr.probes )
				if ( p.cls == ProbeClass::Aperture ) {
					ProbeVolumeAperture a;
					a.type = int( p.kind );
					for ( int c = 0; c < 3; c++ )
						a.pos[c] = p.pos[c];
					a.width = p.width;
					a.height = p.height;
					a.doorRef = p.doorRef;
					volAps.push_back( a );
				}
			ProbeVolumesStageSpec vs;
			vs.root = QDir::cleanPath( QString::fromLocal8Bit( volRoot ) );
			vs.interior = spec.interior;
			vs.byAnchor = !spec.interior;
			vs.spec.red = QString::fromLatin1( wwEnv( "WW_CELL_VOLUMES_RED" ) );
			QString recxName;
			if ( spec.interior ) {
				QString k = world.interior().edid.isEmpty() ? spec.interiorCell : world.interior().edid;
				k.replace( QRegularExpression( QStringLiteral( "[^A-Za-z0-9_+-]" ) ), QStringLiteral( "_" ) );
				vs.keys << ( k.isEmpty() ? QStringLiteral( "cell" ) : k );
				recxName = vs.keys.front();
			} else {
				vs.world = spec.world;
				vs.spec.clipLo[0] = ps.minX - 512.0f;   // the block plus a margin: an edge room is whole, kept by its anchor's cell
				vs.spec.clipLo[1] = ps.minY - 512.0f;
				vs.spec.clipHi[0] = ps.maxX + 512.0f;
				vs.spec.clipHi[1] = ps.maxY + 512.0f;
				for ( int y = ownCells[1]; y <= ownCells[3]; y++ )
					for ( int x = ownCells[0]; x <= ownCells[2]; x++ )
						vs.keys << QStringLiteral( "%1_%2" ).arg( x ).arg( y );
				recxName = spec.world;
			}
			/* hand fixes: WW_CELL_VOLUMES_RECX=<dir>, else Plugins/Fusion Shaders - Assets/Volumes/<World or EDID>.recx
			 * in the first .recx root that has it (lane WEATHERRECX1: the Assets mod, then Data); the old provider
			 * folder Plugins/FO4CS is still read for one release, with a warning */
			const QByteArray rxDir = wwEnv( "WW_CELL_VOLUMES_RECX" );
			QString rx = rxDir.isEmpty() ? QString()
				: QDir( QString::fromLocal8Bit( rxDir ) ).filePath( recxName + QStringLiteral( ".recx" ) );
			if ( rxDir.isEmpty() ) {
				for ( const QString & prov : { wwRecxProvider(), wwRecxOldProvider() } ) {
					for ( const QString & root : wwRecxRoots( QStringList(), dataRoot ) ) {
						const QString c = root + QStringLiteral( "/Plugins/" ) + prov + QStringLiteral( "/Volumes/" ) + recxName
							+ QStringLiteral( ".recx" );
						if ( QFileInfo::exists( c ) ) {
							rx = c;
							if ( prov == wwRecxOldProvider() )
								std::fprintf( stderr, "recx: WARNING volumes %s under the old provider \"FO4CS\": still read for one "
									"release; move it to Plugins/%s/Volumes\n", qPrintable( c ), qPrintable( wwRecxProvider() ) );
							break;
						}
					}
					if ( !rx.isEmpty() )
						break;
				}
			}
			if ( QFileInfo::exists( rx ) ) {
				vs.recxFile = rx;
				vs.recxName = recxName;
			}
			// lane ROOMFIT9: the stage's other inputs beside the soup dump (`volumes --like-cell` rebuilds these files exactly)
			if ( !soupDump.isEmpty() && !probeVolumesStageInWrite( QString::fromLocal8Bit( soupDump ) + QStringLiteral( ".spacein" ), volAps, vs ) )
				qWarning() << "WW_CELL_PROBE_SOUP: cannot write the Space stage inputs";
			ProbeVolumes vol;
			bool vok = false;
			const QString vlog = probeVolumesStage( probeSoup, volMarkers, volAps, vs, &vol, &vok );
			for ( const QString & l : vlog.split( '\n', Qt::SkipEmptyParts ) )
				probeNotes += QStringLiteral( "  %1\n" ).arg( l );
			probeNotes += QStringLiteral( "  space stage %1 ms (%2)\n" ).arg( vt.elapsed() ).arg( vok ? QStringLiteral( "ok" ) : QStringLiteral( "FAILED" ) );
			// lane VOLVIEW2: with WW_CELL_VOLUMES_GI=1 the GI's room labels are these rooms (the view colors probes by them)
			wwCellVolumeViewPublish( nif, vol, vok && wwEnv( "WW_CELL_VOLUMES_GI" ) == "1" );
			if ( vok && wwEnv( "WW_CELL_VOLUMES_GI" ) == "1" ) {
				volGi = std::make_shared<const ProbeVolumes>( std::move( vol ) );
				volGiOn = true;
			}
		}
		if ( !soupShapesPath.isEmpty() ) {
			QFile f( QString::fromLocal8Bit( soupShapesPath ) );
			if ( f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
				f.write( ( QStringLiteral( "first\tcount\tmodel\tmaterial\tmap\n" ) + soupShapes ).toUtf8() );
		}
		if ( placed && !probeOut.isEmpty() && !probeWriteTsv( probeOut, ps, pr, &perr ) )
			qWarning() << "WW_CELL_PROBES:" << perr;
		{
			QTextStream t( &probeNotes );
			t << "  probe rect " << ps.minX << "," << ps.minY << " .. " << ps.maxX << "," << ps.maxY
			  << ", spacing " << ps.spacing << ( ps.red.isEmpty() ? QString() : QStringLiteral( ", RED " ) + ps.red )
			  << "\n";
			if ( bakeExterior )
				t << "  bake block " << spec.n << "x" << spec.n << " (asked " << specAsked.n << "x" << specAsked.n
				  << ( blockRed.isEmpty() ? QString() : QStringLiteral( ", RED " ) + QString::fromLatin1( blockRed ) )
				  << "); " << farLine << "\n";
			t << "  probe soup refs " << soupRefs << ", doors " << int( probeSoup.doors.size() )
			  << ", load doors shut " << ( loadDoorRed ? 0 : soupLoadDoors ) << " of " << soupLoadDoors
			  << ( loadDoorRed ? " RED open" : "" )
			  << ", shapes left out (effect, glass, decal, leaves) " << soupShapesDropped << ", refs left out by type";
			QStringList sk = soupSkippedTypes.keys();
			std::sort( sk.begin(), sk.end() );
			for ( const QString & k : sk )
				t << " " << k << " " << soupSkippedTypes.value( k );
			t << "\n";
			// the alpha-test masks
			t << "  probe soup alpha-test masks" << ( alphaPin ? " PIN off (every face solid)" : "" ) << ": shapes masked "
			  << amShapes << ", triangles " << int( probeSoup.amask.tris.size() ) << ", maps " << int( probeSoup.amask.maps.size() )
			  << "; alpha-tested shapes left solid: map with no texel under the threshold " << amShapesNoHole
			  << ", map unread " << amShapesUnread << "; triangle colors read off a centroid hole " << amAlbMoved << "\n"
			  << amSolidList;
			// masks scaled by vertex alpha x material alpha
			t << "  probe soup alpha-test scale" << ( alphaNoScale ? " RED noscale" : "" ) << ": shapes scaled " << amShapesScaled
			  << ", shapes masked by the scale alone " << amShapesScaleOnly << ", triangles scaled " << amTrisScaled << "\n";
			if ( giDoorGeom )
				t << "  probe soup door geometry: shapes " << dgShapes << " (alpha-tested with a hole " << dgMasked << ", blended = glass "
				  << dgGlass << ", glass map unread " << dgGlassUnread << "), triangles " << int( probeSoup.doorGeom.door.size() )
				  << " (masked " << int( probeSoup.doorGeom.amask.tris.size() ) << ", maps " << int( probeSoup.doorGeom.amask.maps.size() )
				  << "), panes " << int( probeSoup.doorGeom.glassDoor.size() ) << ", dropped (door never tagged) " << dgDropped
				  << "; vertex-alpha scaled shapes " << dgScaled << ", triangles " << dgTrisScaled << "\n";   // lane GAPFIX1
			// the glowing surfaces
			t << "  probe soup emissive" << ( emitPin ? " PIN off (nothing glows)" : "" )
			  << ( emitRed.isEmpty() ? "" : " RED " ) << emitRed.constData() << ": shapes glowing " << emShapes
			  << " (placements " << emRefs.size() << ", with a placed light lit within 256 units " << emRefsNearLight.size()
			  << ", those lights " << emNearLights.size() << "), triangles " << int( probeSoup.glow.tris.size() )
			  << ", emitters " << int( probeSoup.glow.emitters.size() ) << ", glow maps " << int( probeSoup.glow.maps.size() )
			  << "; left dark: glow flag with no map " << emShapesBlack << ", map unread " << emShapesUnread << ", no UVs "
			  << emShapesNoUv << "; a color without Own-Emit " << emOffShapes << "; emittance colour (row "
			  << ( xemiGiOn ? "on" : "off" ) << ") " << emXemiShapes << "\n" << emModels;
			// the effect surfaces that glow
			t << "  probe soup emissive effects" << ( emitPin || emitRed == "noeffects" ? " OFF" : "" ) << ": shapes " << veilShapes
			  << " (placements " << veilRefs.size() << ", with a placed light lit within 256 units " << veilRefsNearLight.size()
			  << ", those lights " << veilNearLights.size() << "), triangles " << int( probeSoup.veil.count() ) << "; effect shapes left out:";
			for ( auto it = veilLeftOut.constBegin(); it != veilLeftOut.constEnd(); ++it )
				t << " " << it.key() << " " << it.value() << ";";
			t << "\n" << veilModels;
			/* lane GIBAKE2: placed weapons and placed particles, counted. A weapon is a pick-up item (BAKE4: left
			 * out); let in by WW_CELL_PROBE_SOUP_RED=items it carries its mod parts when the Weapon mod parts row is on.
			 * Particles stay out: a placed light within 256 units carries the fire's light (NEONGI1's rule). */
			{
				int wTotal = 0, wSoup = 0, wParts = 0, pfxRefs = 0, pfxNear = 0;
				QSet<QString> pfxModelSet;
				for ( const Placement & p : placements ) {
					if ( !p.actorKey.isEmpty() || p.disabled || p.cable )
						continue;
					const EsmLodBase & lb = world.lodBase( p.base );
					if ( CellPickTable::typeName( lb.type ) == QLatin1String( "WEAP" ) ) {
						wTotal++;
						wSoup += soupRole( QStringLiteral( "WEAP" ) ) == 1 ? 1 : 0;
						wParts += weapons.wants( p.base ) ? 1 : 0;
					}
					if ( lb.model.isEmpty() || !lodgenModelHasParticles( lb.model ) )
						continue;
					pfxRefs++;
					pfxModelSet.insert( lb.model.toLower() );
					for ( const EsmRefr & lr : lightRefs ) {
						const float dx = lr.pos[0] - p.pos[0], dy = lr.pos[1] - p.pos[1], dz = lr.pos[2] - p.pos[2];
						if ( dx * dx + dy * dy + dz * dz <= 256.0f * 256.0f && !startsDisabled( lr ) ) {
							pfxNear++;
							break;
						}
					}
				}
				t << "  probe soup placed weapons: " << wTotal << " (in the soup " << wSoup << ", with mod parts " << wParts
				  << ( wwLookOn( WwLook::WeaponParts ) ? "" : "; Weapon mod parts row off" ) << ")\n";
				t << "  probe soup placed particles left out: placements " << pfxRefs << " of " << pfxModelSet.size()
				  << " models (models loaded this build only), with a placed light lit within 256 units " << pfxNear << "\n";
			}
			// refraction-only shapes left out of the soup, per model
			t << "  probe soup water-shader shapes left out " << soupWaterShapes << " (" << soupWaterTris << " triangles)"
			  << ( waterSoupRed ? " RED: kept as surfaces" : "" ) << "\n";	// lane PRTP6
			t << "  probe soup refraction-only shapes left out " << soupRefractShapes << " (" << soupRefractTris
			  << " triangles)" << ( refractKeepRed ? " RED keep: kept as surfaces" : "" );
			for ( auto it = soupRefractModels.cbegin(); it != soupRefractModels.cend(); ++it )
				t << "; " << it.key() << " x" << it.value();
			t << "\n";
			if ( bakeLean )
				t << "  headless bake: " << leanSkipped << " placements the soup leaves out were not loaded\n";
			if ( baking ) {
				if ( soupWaterCells > 0 )   // WW_CELL_BAKE_WATER=0 prints nothing new
					t << "  bake water: " << soupWaterCells << " cell planes, " << int( probeSoup.waterTypes.size() )
					  << " records, " << int( probeSoup.water.size() / 9 ) << " triangles before the far ring\n";
				t << "  bake glass: " << soupGlassShapes << " panes, " << int( probeSoup.glassT.size() / 3 )
				  << " triangles\n";
				if ( decalFold )   // WW_CELL_BAKE_DECALS=0 prints nothing new
					t << "  bake decals: folded into the albedo, "
					  << soupDecalShapes << " shapes and " << soupPlacedDecals << " placed decals (" << soupPlacedDecalTris << " of their triangles), " << int( probeSoup.decalA.size() / 4 ) << " triangles\n";
				QFile gf( QString::fromLocal8Bit( glassDump ) );
				if ( !glassDump.isEmpty() && gf.open( QIODevice::WriteOnly ) )
					gf.write( glassCensus.toUtf8() );
				QFile rf( QString::fromLocal8Bit( soupRefDump ) );
				if ( !soupRefDump.isEmpty() && rf.open( QIODevice::WriteOnly ) )
					rf.write( soupRefList.toUtf8() );
			}
			if ( !placed )
				t << "  probes REFUSED: " << pr.error << "\n";
			else
				for ( const QString & line : probeCensusText( pr ).split( '\n', Qt::SkipEmptyParts ) )
					t << "  " << line << "\n";
			/* The bake goes into FO4CS's .tbk sector files, never the game's own folder: copying there is the
			 * user's choice. WW_CELL_GI_FROM=<bake folder> relights a bake already on disk instead. */
			if ( !baking && placed && cellGiFromWanted() )	// lane PRTOFF1: only under the PRT's red
				giBakeDir = QDir::cleanPath( QString::fromLocal8Bit( wwEnv( "WW_CELL_GI_FROM" ) ) );
			if ( baking && placed ) {
				QString dir =!bakeEnv.isEmpty() ? bakeEnv : !bakeDirEnv.isEmpty() ? bakeDirEnv : spec.bakeDir;
				if ( dir.isEmpty() ) {
					QString name = spec.interior ? spec.interiorCell : spec.world;
					name.replace( QRegularExpression( QStringLiteral( "[^A-Za-z0-9_+-]" ) ), QStringLiteral( "_" ) );
					dir = QCoreApplication::applicationDirPath() + QStringLiteral( "/prtp_bake/" )
						+ ( name.isEmpty() ? QStringLiteral( "cell" ) : name );
				}
				ProbeBakeSpec bs;
				// write only the probed cells' files (a sector is one cell); never a neighbour's
				bs.ownX0 = ownCells[0];
				bs.ownY0 = ownCells[1];
				bs.ownX1 = ownCells[2];
				bs.ownY1 = ownCells[3];
				const QByteArray br = wwEnv( "WW_CELL_PROBE_BAKE_RAYS" );
				if ( br.toInt() > 0 )
					bs.rays = br.toInt();
				bs.red = QString::fromLatin1( wwEnv( "WW_PROBE_BAKE_RED" ) );
				// WW_CELL_PROBE_BAKE_TBK: the .tbk file version to write (3..5)
				if ( wwEnv( "WW_CELL_PROBE_BAKE_TBK" ).toInt() >= 3 && wwEnv( "WW_CELL_PROBE_BAKE_TBK" ).toInt() <= 5 )
					bs.tbkVersion = wwEnv( "WW_CELL_PROBE_BAKE_TBK" ).toInt();
				if ( roomclampPin && bs.red.isEmpty() )
					bs.red = QStringLiteral( "backface" );   // WW_CELL_ROOMCLAMP_PIN: no probe moved
				// the outside-the-shell threshold (1 = off) and its dump list
				if ( wwEnvIsSet( "WW_CELL_PROBE_BACKMAX" ) )
					bs.backMax = wwEnvStr( "WW_CELL_PROBE_BACKMAX" ).toFloat();
				bs.backDump = wwEnvStr( "WW_CELL_PROBE_BACKDUMP" );
				// lane GIPROBE2: Probes out of walls (Show menu; the row reopens the cell, so this bake sees it)
				bs.probeClear = wwLookOn( WwLook::ProbeClear ) ? 32.0f : 0.0f;
				bs.clearDump = wwEnvStr( "WW_CELL_PROBE_CLEAR_DUMP" );
				bs.waterDump = wwEnvStr( "WW_CELL_WATER_BAKEDUMP" );
				for ( const QString & q : wwEnvStr( "WW_CELL_WATER_BAKEDUMP_PROBES" ).split( ';', Qt::SkipEmptyParts ) ) {
					const QStringList c = q.split( ',' );
					if ( c.size() != 3 )
						continue;
					int best = -1;
					double bd = 1e300;
					for ( size_t i = 0; i < pr.probes.size(); i++ ) {
						double dd = 0;
						for ( int k = 0; k < 3; k++ )
							dd += std::pow( double( pr.probes[i].pos[k] ) - c[k].toDouble(), 2 );
						if ( dd < bd ) {
							bd = dd;
							best = int( i );
						}
					}
					if ( best >= 0 )
						bs.waterDumpProbes.push_back( best );
				}
				// the most batches a noisy probe takes (1 = the base set alone)
				if ( wwEnvInt( "WW_CELL_PROBE_BAKE_ADAPT" ) > 0 )
					bs.adaptMax = wwEnvInt( "WW_CELL_PROBE_BAKE_ADAPT" );
				/* lane GAPBAKE1: WW_CELL_BAKE_ROOMSPLIT=1 keeps a surfel cell's rooms apart (a 70-unit cell straddling a
				 * thin wall no longer hands the lit room's floor to the dark room's probes); off = the old .tbk */
				bs.roomSplit = wwEnvStr( "WW_CELL_BAKE_ROOMSPLIT" ) == QLatin1String( "1" );
				// an interior's misses are void, never sky, unless its cell shows the sky
				bs.noSky = spec.interior && !( cellInteriorFlags( world.interior() ) & 0x0080u );
				if ( wantMat ) {   // the albedo way, its maps loaded once (the bake reads them from threads)
					bs.albedoWay = albWay;
					bs.albedoRed = albRed;
					const int cf = wwEnvInt( "WW_CELL_BAKE_CUBE_FACE" );
					if ( cf > 0 )
						bs.cubeFace = cf;
					probeSoup.mat.resize( size_t( probeSoup.triCount() ) );   // the ground: its tri value
					probeSoup.matTexPtr.clear();
					for ( const QString & tx : probeSoup.matTex )
						probeSoup.matTexPtr.push_back( probeAlb.loadFine( tx ) );
					bs.cubeDump = wwEnvStr( "WW_CELL_BAKE_CUBE_DUMP" );
					for ( const QString & q : wwEnvStr( "WW_CELL_BAKE_CUBE_PROBES" ).split( ';', Qt::SkipEmptyParts ) ) {
						const QStringList c = q.split( ',' );
						if ( c.size() != 3 )
							continue;
						int best = -1;
						double bd = 1e300;
						for ( size_t i = 0; i < pr.probes.size(); i++ ) {
							double dd = 0;
							for ( int k = 0; k < 3; k++ )
								dd += std::pow( double( pr.probes[i].pos[k] ) - c[k].toDouble(), 2 );
							if ( dd < bd ) {
								bd = dd;
								best = int( i );
							}
						}
						if ( best >= 0 )
							bs.cubeDumpProbes.push_back( best );
					}
					t << "  bake albedo way " << albWay << ( albRed.isEmpty() ? QString() : QStringLiteral( " RED " ) + albRed )
					  << ": " << probeSoup.matTex.size() << " maps, " << probeAlb.finesRead << " read at up to 512 texels; "
					  << probeSoup.cubeExtra.size() / 9 << " left-out triangles for the cube\n";
				}
				ProbeBakeResult bres;
				t << "  bake albedo: object triangles from their map " << albTextured << " (of them through a paint palette "
				  << albPalette << "), grey (no map read) "
				  << albUntextured << ", ground quads from the splat " << albLandSplat << ", flat tone x VCLR "
				  << albLandFlat << ", maps read " << probeAlb.texturesRead << ", missing " << probeAlb.texturesMissing
				  << "\n";
				{	// lane FIXPACK1 (PBRALBEDO1): written only when a .pbrm served (a vanilla bake's notes are unchanged)
					int served = 0;
					for ( auto it = bakePbrm.constBegin(); it != bakePbrm.constEnd(); ++it )
						served += it.value() ? 1 : 0;
					if ( served || pbrAlbRed )
						t << "  bake albedo pbrm: " << served << " of " << bakePbrm.size() << " materials served by a .pbrm, "
						  << albPbrm << " triangles read base x (1 - metallic)"
						  << ( pbrAlbRed ? " RED diffuse (every surface read its legacy diffuse slot)" : "" ) << "\n";
				}
				if ( !bakePbrmTracePath.isEmpty() ) {	// lane PBRALBEDO2: diagnosis only
					QFile tf( bakePbrmTracePath );
					if ( tf.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
						tf.write( ( QStringLiteral( "matName\troute\tpath\trefusal\ttried\n" )
							+ bakePbrmTrace.join( QChar( '\n' ) ) + QChar( '\n' ) ).toUtf8() );
				}
				// where the soup's vertex normals came from
				t << "  bake smooth normals " << ( smoothOn ? "on" : "OFF (WW_CELL_BAKE_SMOOTH=0)" ) << ", normal maps "
				  << ( nmapOn ? "on" : "OFF" ) << ": object triangles with NIF normals " << soupSmoothTris << ", ground cells from VNML "
				  << soupLandVnml << ", from the heights (no VNML) " << soupLandDerived << ", model-space normal maps left out "
				  << soupNmapModelSpace << "\n";
				// lane GAPBAKE1: the room split's rooms, the soup's grid (the GI's rule) before the bake
				ProbeRooms splitRooms;
				if ( bs.roomSplit ) {
					ProbeRoomSpec rsp;
					rsp.red = QString::fromLatin1( wwEnv( "WW_CELL_ROOMS_RED" ) ).trimmed();
					if ( probeBakeRoomGrid( probeSoup, pr.probes, rsp, &splitRooms ) )
						bs.roomGrid = &splitRooms;
				}
				// the placer's room boxes go into the `.tbk` v4 files
				if ( !probeBake( probeSoup, pr.probes, bs, QDir::cleanPath( dir ), &bres, &pr.roomBoxes ) ) {
					t << "  bake REFUSED: " << bres.error << "\n";
				} else {
					for ( const QString & line : probeBakeCensusText( bres ).split( '\n', Qt::SkipEmptyParts ) )
						t << "  " << line << "\n";
					t << "  bake folder " << QDir::toNativeSeparators( QDir::cleanPath( dir ) ) << "\n";
					giBakeDir = QDir::cleanPath( dir );
					/* lane PGI0: the .pgi ("Precomputed GI", src/features/gi/pgi_format.h) beside the .tbk, from the files this bake
					 * just wrote (no new tracing): exterior <X>_<Y>.pgi a cell, interior <Cell EditorID>.pgi */
					if ( bs.tbkVersion == 5 && bs.red.isEmpty() ) {
						PgiWriteSpec ps;
						ps.interior = spec.interior;
						ps.world = spec.world;
						ps.interiorName = spec.interiorCell;
						ps.interiorName.replace( QRegularExpression( QStringLiteral( "[^A-Za-z0-9_+-]" ) ), QStringLiteral( "_" ) );
						ps.options = QStringLiteral( "rays %1 maxLinks %2 cell %3 tbk %4 albedo %5 noSky %6 adapt %7" )
							.arg( bs.rays ).arg( bs.maxLinks ).arg( double( bs.surfelCell ) ).arg( bs.tbkVersion )
							.arg( bs.albedoWay ).arg( int( bs.noSky ) ).arg( bs.adaptMax ).toUtf8();
						PgiWriteResult pres;
						pgiWriteFromTbk( bres.files, ps, QDir::cleanPath( dir ), &pres );
						t << "  " << pgiWriteCensusText( pres ) << "\n";
					}
					/* lane BAKEINCR1: what this bake read, beside what it wrote (src/features/gi/probeincr.h). The
					 * far line is its own ring read again into an empty soup -- warm, about a second. */
					if ( incrRecord ) {
						ProbeIncr::stopRecording();
						QElapsedTimer rt;
						rt.start();
						const int half = ( spec.n - 1 ) / 2;
						const QString recs = ProbeIncr::recordsDigest( world, spec.cx, spec.cy, half );
						const QString recs1 = ProbeIncr::recordsDigest( world, spec.cx, spec.cy, 0 );
						const QString far = cellBakeFarDigest( spec.world, dataRoot, spec.cx, spec.cy, half, &world );
						QString rerr;
						// lane FARLIGHTMAP1: a far-light bake's record holds its lights too (light moves no .tbk byte)
						const QString lights = qEnvironmentVariableIsEmpty( "WW_CELL_FARLIGHT" ) ? QString()
							: ProbeIncr::lightsDigest( world, spec.cx, spec.cy, half );
						if ( ProbeIncr::writeRecord( QDir::cleanPath( dir ), spec.world, spec.cx, spec.cy, half, recs, recs1, far, &rerr, lights ) )
							t << "  bake record " << ProbeIncr::recordName() << ": " << ProbeIncr::recorded().size()
							  << " assets, records " << recs.left( 12 ) << ", far " << far.left( 12 ) << ", "
							  << rt.elapsed() << " ms\n";
						else
							t << "  bake record REFUSED: " << rerr << "\n";
					}
				}
			}
		}
		// the markers (placed and counted always; drawn with the PRTP band's Show probes on)
		if ( spec.probesShow && wwEnvIsEmpty( "WW_CELL_PROBES_HIDE" ) )	// MODULES1 item 6: a streamed chunk follows a live hide
			cellProbeMarkerBuckets( pr.probes, origin, buckets );
		if ( !chunk )
			liveProbes = pr.probes;	// lane LIVESET1
	}

	/* lane NIFXLIGHT1: the placed fixtures whose model has a .nifx (src/gl/celllights.cpp reads and applies it live).
	 * NIFXLIGHT3: every placed model is kept (model null without one), so a .nifx made later is found live. */
	QVector<WwNifxFixture> nifxFix;
	{
		QHash<QString, std::shared_ptr<const WwNifxModel>> models;
		for ( const Placement & p : placements ) {
			const QString model = p.disabled || !p.actorKey.isEmpty() ? QString() : world.lodBase( p.base ).model;
			if ( model.isEmpty() )
				continue;
			auto it = models.constFind( model.toLower() );
			if ( it == models.cend() )
				it = models.insert( model.toLower(), cellNifxModel( dataRoot, model ) );
			WwNifxFixture f;
			f.model = *it;
			f.modelPath = model;
			f.dataRoot = dataRoot;
			for ( int r = 0; r < 3; r++ ) {
				f.pos[r] = p.pos[r];
				for ( int c = 0; c < 3; c++ )
					f.rot[r][c] = p.rot( r, c );
			}
			f.scale = p.scale;
			f.ref = p.ref;
			nifxFix.append( f );
		}
	}
	// lane NIFXCAL1: the pick panel reads out each light under its own ref and under the smallest box holding it
	// (+ 32 units: a bulb's light sits just off the fixture's mesh)
	for ( const EsmRefr & r : lightRefs ) {
		const EsmLight & b = world.light( r.base );
		if ( !b.exists )
			continue;
		CellPickLight pl;
		pl.ref = r.formID;
		pl.base = r.base;
		pl.edid = b.edid;
		for ( int k = 0; k < 3; k++ )
			pl.color[k] = b.color[k];
		pl.fade = b.fade + ( r.xligCount >= 2 ? r.xlig[1] : 0.0f );
		pl.fov = b.fov + ( r.xligCount >= 1 ? r.xlig[0] : 0.0f );
		pl.radius = float( b.radius ) + ( r.hasRadius ? r.radius : 0.0f );
		pl.flags = b.flags;
		pl.box = r.lightBox != 0;
		int best = -1;
		float bestVol = 0.0f;
		for ( int i = 0; i < picks.size(); i++ ) {
			const CellPickEntry & e = picks.at( i );
			if ( e.refForm == r.formID ) {
				picks.addLight( i, pl );
				continue;
			}
			bool in = true;
			for ( int k = 0; k < 3 && in; k++ )
				in = r.pos[k] >= e.bmin[k] - 32.0f && r.pos[k] <= e.bmax[k] + 32.0f;
			const float vol = ( e.bmax[0] - e.bmin[0] + 64.0f ) * ( e.bmax[1] - e.bmin[1] + 64.0f ) * ( e.bmax[2] - e.bmin[2] + 64.0f );
			if ( in && ( best < 0 || vol < bestVol ) ) {
				best = i;
				bestVol = vol;
			}
		}
		if ( best >= 0 && picks.at( best ).lights.size() < 8 )
			picks.addLight( best, pl );
	}

	// ---- emit
	CellSpeed::mark( "ground, water, lights, probes" );
	if ( chunk ) {	// lane CELLSTREAM1: a streamed cell stops here; src/cellstream.cpp writes it in slices
		if ( chunkSoup )	// lane AIRPERF1 r4: what the ray-traced GI traces of this cell
			chunk->soup = rtTraceSetIntern( std::move( probeSoup ) );
		cellPublishLighting( nullptr, world, spec, lightRefs, primRefs, origin, &chunk->lights, &lightStartOff, &nifxFix );
		chunk->buckets = std::make_shared<CellChunkBuckets>();
		chunk->buckets->keys = buckets.keys();
		std::sort( chunk->buckets->keys.begin(), chunk->buckets->keys.end() );
		chunk->buckets->buckets = std::move( buckets );
		for ( const Placement & p : placements ) {	// lane LIVESET3 (STREAMPSYS1): the particle step's filter below
			if ( !p.actorKey.isEmpty() || p.disabled )
				continue;
			const QString model = world.lodBase( p.base ).model;
			if ( !model.isEmpty() && ( pfxFindRed ? lodgenModelHasParticles( model ) : lodgenModelHasParticlesRead( dataRoot, model ) ) )
				chunk->pfx.push_back( { model, p.pos - pfxShift, p.rot, p.scale } );	// lane FIREFX1: the world's frame
		}
		chunk->ok = true;
		return true;
	}
	qint64 shapes = 0, verts = 0, tris = 0;
	bool ok = true;
	QStringList keys = buckets.keys();
	std::sort( keys.begin(), keys.end() );
	/* The ground's own ordered node, created lazily only when there is a land bucket. It must come before
	 * the first land shape: the sort it enables is by block number, and the sorted "\x01land%03d" keys
	 * create the land shapes in paint order. */
	// how many buckets needed the 32-bit BucketTri (more than 16-bit indices hold)
	int bucketsWide = 0;
	size_t bucketMaxVerts = 0;
	for ( const QString & k : keys ) {
		const size_t nvb = buckets.value( k ).verts.size();
		bucketsWide += nvb > 65536 ? 1 : 0;
		bucketMaxVerts = qMax( bucketMaxVerts, nvb );
	}
	QPersistentModelIndex iGround;
	// lane LARGEREF4 (LARGEREF-FIXEDOPEN-MIXED): the blocks a fixed-open large ref's own buckets write
	quint32 lrKeyRef = 0;
	int lrKeyAt = -1;
	auto lrKeyClose = [&]() {
		if ( lrKeyRef )
			for ( int bl = lrKeyAt; bl < nif->getBlockCount(); bl++ )
				largeFixedBlocks[lrKeyRef].push_back( bl );
		lrKeyRef = 0;
	};
	// lane LIVESET3: where the probe markers' buckets go (shown or not), so a live Show probes puts them there
	int liveMarkersAt = -1, liveMarkersEnd = -1;
	for ( const QString & k : keys ) {
		const bool markerKey = k.startsWith( QLatin1String( "\x01probes" ) );
		lrKeyClose();
		if ( !largeFixedCell.isEmpty() ) {
			const int lrAt = k.indexOf( QLatin1String( "|\x03LR" ) );
			if ( lrAt >= 0 ) {
				lrKeyRef = k.mid( lrAt + 4, 8 ).toUInt( nullptr, 16 );
				lrKeyAt = nif->getBlockCount();
			}
		}
		if ( liveMarkersAt < 0 && ( markerKey || k.compare( QLatin1String( "\x01probes" ) ) > 0 ) )
			liveMarkersAt = nif->getBlockCount();
		if ( liveMarkersAt >= 0 && liveMarkersEnd < 0 && !markerKey )
			liveMarkersEnd = nif->getBlockCount();
		QModelIndex iParent = iRoot;
		if ( k.startsWith( QLatin1String( "\x01land" ) ) ) {
			if ( !iGround.isValid() ) {
				QModelIndex iG = nif->insertNiBlock( QStringLiteral( "BSOrderedNode" ) );
				nif->set<QString>( iG, "Name", QStringLiteral( "ground" ) );
				nif->set<quint32>( iG, "Flags", 14 );
				nif->set<float>( iG, "Scale", 1.0f );
				addLink( nif, iRoot, QStringLiteral( "Children" ),
					nif->getBlockNumber( iG ) );
				iGround = iG;
			}
			iParent = iGround;
		}
		const Bucket & bk = buckets[k];
		if ( bk.billboard ) {   // its own node at the card's pivot, no rotation
			QModelIndex iB = nif->insertNiBlock( QStringLiteral( "NiBillboardNode" ) );
			nif->set<QString>( iB, "Name", QStringLiteral( "billboard " ) + bk.name );
			nif->set<quint32>( iB, "Flags", 14 );
			nif->set<Vector3>( iB, "Translation", bk.bbPos );
			nif->set<float>( iB, "Scale", bk.bbScale );
			nif->set<int>( iB, "Billboard Mode", bk.bbMode );
			addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iB ) );
			if ( !emitBucket( nif, iB, bk, Vector3( 0.0f, 0.0f, 0.0f ), shapes, verts, tris, error ) ) {
				ok = false;
				break;
			}
			continue;
		}
		if ( !emitBucket( nif, iParent, bk, origin, shapes, verts, tris, error ) ) {
			ok = false;
			break;
		}
	}
	lrKeyClose();
	if ( liveMarkersAt < 0 )
		liveMarkersAt = nif->getBlockCount();
	if ( liveMarkersEnd < 0 )
		liveMarkersEnd = nif->getBlockCount();

	/* The particles: the weld takes triangle shapes only, so with the Particles row on each placed model's
	 * particle systems are copied in under the reference's transform (cellCopyParticleBranch) and simulated
	 * by the viewer. Disabled references and actors carry none; WW_CELL_PARTICLES_MAX (512) caps the copies. */
	if ( ok && !bakeLean ) {
		if ( wwCellParticlesOn() ) {
			WW_SWITCH_STATIC( int, cap, wwEnvIsSet( "WW_CELL_PARTICLES_MAX" )
				? wwEnvInt( "WW_CELL_PARTICLES_MAX" ) : 512 );
			QHash<QString, std::shared_ptr<NifModel>> pfxSrc;	// one parse a model; null = unusable
			QPersistentModelIndex iPfx;
			int pfxCopies = 0, pfxSystems = 0, pfxModels = 0, pfxRefused = 0, pfxCapped = 0;
			int pfxRead = 0, pfxRefs = 0, pfxPcmbRefs = 0;	// lane PARTFX1: models read for the question; refs with systems
			int pfxLitSystems = 0, pfxLitModels = 0, pfxLitCapped = 0;
			int pfxXemiSystems = 0, pfxXemiNoFlag = 0, pfxXemiLit = 0;	// lane LIGHTS3 (XEMI-PARTICLES)
			QHash<QString, bool> pfxBgemLit;	// a BGEM path (lower case) -> lit
			QString pfxWhy;
			for ( const Placement & p : placements ) {
				if ( !p.actorKey.isEmpty() || p.disabled )
					continue;
				const QString model = world.lodBase( p.base ).model;
				bool readNow = false;
				if ( model.isEmpty() || !( pfxFindRed ? lodgenModelHasParticles( model )
						: lodgenModelHasParticlesRead( dataRoot, model, &readNow ) ) ) {
					pfxRead += readNow ? 1 : 0;
					continue;
				}
				pfxRead += readNow ? 1 : 0;
				pfxRefs++;
				pfxPcmbRefs += p.pcmbMesh >= 0 ? 1 : 0;
				if ( pfxCopies >= cap ) {
					pfxCapped++;
					continue;
				}
				const QString key = model.toLower();
				auto it = pfxSrc.find( key );
				if ( it == pfxSrc.end() ) {
					auto m = std::make_shared<NifModel>();
					QByteArray bytes;
					QBuffer dev( &bytes );
					bool good = lodgenReadModelBytes( dataRoot, model, bytes ) && dev.open( QIODevice::ReadOnly )
						&& m->load( dev, model.toLocal8Bit().constData() );
					if ( good ) {
						m->resetState();
						good = m->getVersionNumber() == nif->getVersionNumber() && m->getBSVersion() == nif->getBSVersion();
					}
					if ( !good ) {
						m.reset();
						pfxRefused++;
						pfxWhy = QStringLiteral( "%1 unreadable or not this version" ).arg( model );
					} else {
						pfxModels++;
					}
					it = pfxSrc.insert( key, m );
				}
				if ( !it.value() )
					continue;
				if ( !iPfx.isValid() ) {
					QModelIndex iP = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
					nif->set<QString>( iP, "Name", QStringLiteral( "particles" ) );
					nif->set<quint32>( iP, "Flags", 14 );
					nif->set<float>( iP, "Scale", 1.0f );
					addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iP ) );
					iPfx = iP;
				}
				QVector<CellPfxSystem> copied;
				const int n = cellCopyParticleBranch( nif, QModelIndex( iPfx ), *it.value(), p.pos - pfxShift, p.rot, p.scale,
					&pfxWhy, &copied );
				/* A lit particle: the effect property's lighting flag makes the game light it with the same four placed
				 * lights as a lit effect card, so a copied system whose effect property is lit joins the lit-effect table
				 * as one more placed model, its bound the merge of its lit systems' spheres. */
				if ( n > 0 && fxLitOn ) {
					NifModel & sm = *it.value();
					int serial = -1;
					float all[4] = { 0.0f, 0.0f, 0.0f, -1.0f };
					QVector<qint32> litBlocks;
					for ( const CellPfxSystem & f : copied ) {
						const QModelIndex iSh = sm.getBlockIndex( f.srcShader );
						if ( !iSh.isValid() || !sm.blockInherits( iSh, "BSEffectShaderProperty" ) )
							continue;
						const QString mat = sm.get<QString>( iSh, "Name" );
						bool lit;
						if ( mat.endsWith( QStringLiteral( ".bgem" ), Qt::CaseInsensitive ) ) {
							const QString mk = mat.toLower();
							auto bl = pfxBgemLit.constFind( mk );
							if ( bl == pfxBgemLit.constEnd() )
								bl = pfxBgemLit.insert( mk, lodgenEffectMaterialLit( dataRoot, mat ) );
							lit = bl.value();
						} else {
							lit = ( sm.get<quint32>( iSh, "Shader Flags 2" ) & 0x40000000U )
								&& sm.get<quint8>( iSh, "Lighting Influence" ) > 0;
						}
						if ( !lit )
							continue;
						const float one[4] = { f.center[0], f.center[1], f.center[2], f.radius };
						wwCellFxLitMerge( all, one );
						litBlocks.append( f.block );
					}
					if ( !litBlocks.isEmpty() && fxLitModels >= fxLitCap ) {
						pfxLitCapped++;
					} else if ( !litBlocks.isEmpty() ) {
						const Vector3 wc = p.pos + p.rot * ( Vector3( all[0], all[1], all[2] ) * p.scale );
						WwFxLitModel m;
						for ( int k = 0; k < 3; k++ )
							m.center[k] = wc[k];
						m.radius = std::max( all[3], 0.0f ) * p.scale;
						m.ref = p.ref;
						m.model = model;
						serial = wwCellFxLitModel( nif, m );
						fxLitModels++;
						pfxLitModels++;
						for ( const qint32 b : litBlocks )
							wwCellFxLitShape( nif, b, serial );
						pfxLitSystems += litBlocks.size();
					}
				}
				/* lane LIGHTS3 (XEMI-PARTICLES): an UNLIT system with External Emittance (SF1 bit 29) takes the placement's
				 * emittance as an unlit effect card does; the game's lit effect variants never read it. */
				if ( n > 0 && p.xemi && xemiBuild ) {	// lane LIGHTS4: the particle row is read at draw time (bit 0x04000000)
					NifModel & sm = *it.value();
					for ( const CellPfxSystem & f : copied ) {
						const QModelIndex iSh = sm.getBlockIndex( f.srcShader );
						if ( !iSh.isValid() || !sm.blockInherits( iSh, "BSEffectShaderProperty" ) )
							continue;
						if ( !( sm.get<quint32>( iSh, "Shader Flags 1" ) & ( 1U << 29 ) ) ) {
							pfxXemiNoFlag++;
							continue;
						}
						const QString mat = sm.get<QString>( iSh, "Name" );
						const bool lit = mat.endsWith( QStringLiteral( ".bgem" ), Qt::CaseInsensitive )
							? lodgenEffectMaterialLit( dataRoot, mat )
							: ( ( sm.get<quint32>( iSh, "Shader Flags 2" ) & 0x40000000U )
								&& sm.get<quint8>( iSh, "Lighting Influence" ) > 0 );
						if ( lit ) {
							pfxXemiLit++;
							continue;
						}
						wwCellXemiShape( nif, f.block, p.xemi | 0x04000000U );
						pfxXemiSystems++;
					}
				}
				if ( n > 0 ) {
					pfxCopies++;
					pfxSystems += n;
				} else if ( n < 0 ) {
					pfxRefused++;
				}
			}
			fprintf( stderr, "cell particles: %d systems in %d copies of %d models (%d refused%s%s, %d past the cap of %d)\n",
				pfxSystems, pfxCopies, pfxModels, pfxRefused, pfxWhy.isEmpty() ? "" : ": last ",
				qPrintable( pfxWhy ), pfxCapped, cap );
			// lane PARTFX1: which question found them (red WW_CELL_PFX_FIND_RED=noted: only models parsed this process)
			fprintf( stderr, "cell particles found: %d placed refs carry systems (%d of them drawn by a precombined mesh), "
				"%d models read for the question (%s)\n", pfxRefs, pfxPcmbRefs, pfxRead,
				pfxFindRed ? "red: parsed models only" : "every placed model" );
			wwCellPfxFoundSet( nif, pfxSystems, pfxCopies, pfxModels );
			fprintf( stderr, "cell particles lit: %d systems of %d placed models registered with their placed lights%s (%d past the lit cap)\n",
				pfxLitSystems, pfxLitModels, fxLitOn ? ( spec.interior ? " (interior)" : " (exterior: the sun is the base)" )
					: " (off: overlay)", pfxLitCapped );
			fprintf( stderr, "cell particles emittance: %s, %d unlit systems take their placement's colour (%d lack External "
				"Emittance, %d lit: the game's lit variants never read it)\n",
				wwLookOn( WwLook::ParticleEmittance ) ? "on" : "off", pfxXemiSystems, pfxXemiNoFlag, pfxXemiLit );
		} else {
			fprintf( stderr, "cell particles: off (the Particles row)\n" );
		}
	}

	/* lane DOORLIVE1: THE LIVE DOOR. The placement WW_CELL_DOOR_ANIM names is left out of the weld above and its model
	 * copied in whole (shapes, nodes, controllers, sequences; no collision, no lights) under a node carrying the
	 * placement, so its own Open / Close sequence moves it (src/celldoorlive.h). */
	if ( ok && doorLiveRef ) {
		QString why;
		qint32 wrapper = -1, root = -1, count = 0;
		QString model;
		for ( const Placement & p : placements ) {
			if ( p.ref != doorLiveRef || !p.actorKey.isEmpty() )
				continue;
			model = world.lodBase( p.base ).model;
			auto m = std::make_shared<NifModel>();
			QByteArray bytes;
			QBuffer dev( &bytes );
			bool good = !model.isEmpty() && lodgenReadModelBytes( dataRoot, model, bytes ) && dev.open( QIODevice::ReadOnly )
				&& m->load( dev, model.toLocal8Bit().constData() );
			if ( good ) {
				m->resetState();
				good = m->getVersionNumber() == nif->getVersionNumber() && m->getBSVersion() == nif->getBSVersion();
			}
			if ( !good )
				why = QStringLiteral( "%1 unreadable or not this version" ).arg( model );
			else
				count = cellCopyDoorBranch( nif, iRoot, *m, p.pos - copyShift, p.rot, p.scale, p.ref, &wrapper, &root, &why );
			break;
		}
		if ( model.isEmpty() && why.isEmpty() )
			why = QStringLiteral( "no placement with that ref in the cell" );
		const QString note = count > 0 ? QStringLiteral( "%1 blocks copied, %2 welded shapes left out" ).arg( count ).arg( doorLiveShapes )
			: QStringLiteral( "not copied: %1" ).arg( why );
		wwDoorLiveSetBranch( nif, doorLiveRef, model, count > 0 ? wrapper : -1, count > 0 ? root : -1, count, note );
		fprintf( stderr, "door live: ref %08x model %s: %s\n", doorLiveRef, qPrintable( model ), qPrintable( note ) );
	}

	/* lane FXPARITY2: THE ANIMATED OBJECTS, copied whole under nodes carrying their placements (cellCopyDoorBranch with
	 * animLoop); the world clock binds each copy's looping sequence and runs its free controllers (cellworldanim.cpp). */
	if ( ok && nif && !chunk ) {
		QVector<WwAnimObjRoot> roots;
		if ( animObjOn ) {
			QHash<QString, std::shared_ptr<NifModel>> srcs;	// one parse a model; null = unusable
			int blocks = 0, refused = 0, looping = 0;
			QString why;
			for ( const Placement & p : placements ) {
				if ( !animObjRefs.contains( p.ref ) || !p.actorKey.isEmpty() )
					continue;
				const QString model = world.lodBase( p.base ).model;
				const QString key = model.toLower();
				auto it = srcs.find( key );
				if ( it == srcs.end() ) {
					auto m = std::make_shared<NifModel>();
					QByteArray bytes;
					QBuffer dev( &bytes );
					bool good = !model.isEmpty() && lodgenReadModelBytes( dataRoot, model, bytes ) && dev.open( QIODevice::ReadOnly )
						&& m->load( dev, model.toLocal8Bit().constData() );
					if ( good ) {
						m->resetState();
						good = m->getVersionNumber() == nif->getVersionNumber() && m->getBSVersion() == nif->getBSVersion();
					}
					if ( !good ) {
						m.reset();
						why = QStringLiteral( "%1 unreadable or not this version" ).arg( model );
					}
					it = srcs.insert( key, m );
				}
				if ( !it.value() ) {
					refused++;
					continue;
				}
				qint32 wrapper = -1, root = -1;
				QString loop;
				const int n = cellCopyDoorBranch( nif, iRoot, *it.value(), p.pos - copyShift, p.rot, p.scale, p.ref, &wrapper,
					&root, &why, &loop );
				if ( n <= 0 ) {
					refused++;
					continue;
				}
				WwAnimObjRoot r;
				r.root = root;
				r.loopSeq = loop;
				r.model = model;	// lane FIREFX1: the draw census names it
				roots.append( r );
				blocks += n;
				looping += loop.isEmpty() ? 0 : 1;
			}
			fprintf( stderr, "cell animated objects: %d copies of %d models (%d blocks, %d with a looping sequence), %d welded shapes"
				" left out, %d refused%s%s, %d past the cap of %d\n", int( roots.size() ), int( srcs.size() ), blocks, looping,
				animObjShapes, refused, why.isEmpty() ? "" : ": last ", qPrintable( why ), int( animObjCapped.size() ), animObjCap );
		}
		wwCellAnimObjSet( nif, roots );
	}
	{	// lane MUSGI1: census of the fake air cards (hidden while our air is on; WW_CELL_FAKEAIR_RED=keep draws them)
		QStringList names;
		for ( auto it = fakeAirModels.constBegin(); it != fakeAirModels.constEnd(); ++it )
			names << QStringLiteral( "%1 x%2" ).arg( it.key() ).arg( it.value() );
		fprintf( stderr, "cell fake air: %d effect shapes of %d models tagged (hidden while our air is on%s)%s%s\n",
			fakeAirShapes, int( fakeAirModels.size() ), wwFakeAirRed() ? ", red keep: drawn" : "",
			names.isEmpty() ? "" : ": ", qPrintable( names.join( QStringLiteral( ", " ) ) ) );
		/* MODULES1 part 30 (bungo 11-09 "the effect is gone"): the gate line for the light-beam cards. "drawn" unless
		 * the red hides them; a hold row at a lamp fails when it reads 0 shapes or "hidden" without the red */
		QStringList beams;
		for ( auto it = beamModels.constBegin(); it != beamModels.constEnd(); ++it )
			beams << QStringLiteral( "%1 x%2" ).arg( it.key() ).arg( it.value() );
		fprintf( stderr, "cell fake air beams: %d light-beam shapes of %d models %s%s%s\n", beamShapes, int( beamModels.size() ),
			wwEnvInt( "WW_CELL_FAKEAIR_BEAM_RED" ) == 1 ? "hidden (red WW_CELL_FAKEAIR_BEAM_RED=1)" : "drawn",
			beams.isEmpty() ? "" : ": ", qPrintable( beams.join( QStringLiteral( ", " ) ) ) );
	}

	/* The pick highlight: created once here and moved on every click (src/cellclick.h), since the welded
	 * scene leaves nothing to highlight; twelve edge bars of the picked box, as document geometry. Forget
	 * first: the previous shape went with its document. */
	cellHighlightForget();
	{
		const float hlOrigin[3] = { origin[0], origin[1], origin[2] };
		cellHighlightCreate( nif, iRoot, hlOrigin );
	}
	CellSpeed::mark( "welded shapes written to the document" );

	/* the far field around the block (cellfarlod.h) -- the Far LOD row, ships off */
	QString farLodNotes;
	CellFarStream farStream;   // lane CELLSTREAM1: ring 0 uncut over the roam area, a shape a cell
	if ( wwEnvIsSet( "WW_CELL_STREAM_ROAM" ) )
		farStream.roam = qBound( 2, wwEnvInt( "WW_CELL_STREAM_ROAM" ), 16 );
	const int liveFarFirst = chunk ? -1 : nif->getBlockCount();	// lane LIVESET1: where the far section starts
	QString liveFarLodl;
	if ( !spec.interior && cellFarLodWanted() ) {
		QStringList farSearched;
		const QString lodWs = cellLodWs( spec.world, &world );	// lane LANDSPEC4: a child draws its parent's rings
		if ( lodWs != spec.world )
			std::fprintf( stderr, "far lod: %s draws the far LOD of %s\n", qPrintable( spec.world ), qPrintable( lodWs ) );
		const QString farLodl = cellFarLodl( lodWs, dataRoot, farSearched );
		liveFarLodl = farLodl;
		farLodNotes = farStackNote + cellFarLodAppend( nif, iRoot, world, lodWs, spec.cx, spec.cy, spec.n, farLodl, origin,
			streamInit ? &farStream : nullptr );
		CellSpeed::mark( "far LOD appended" );
		if ( !largeFixedCell.isEmpty() ) {	// lane LARGEREF4 (LARGEREF-FIXEDOPEN-MIXED): the build's map, per placed large ref
			LargeRef::FarMap lrMap;
			const bool lrHave = cellFarLodLargeRefMap( nif, lrMap );
			const bool lrFlatDouble = wwEnv( "WW_CELL_LARGEREFS_RED" ) == "flatdouble";
			QVector<quint32> lrKept;
			int lrHidden = 0, lrHiddenBlocks = 0, lrBare = 0;
			for ( auto it = largeFixedCell.constBegin(); it != largeFixedCell.constEnd(); ++it ) {
				if ( LargeRef::fixedFull( true, lrHave ? &lrMap : nullptr, it.value().first, it.value().second, lrFlatDouble,
						false, LargeRef::Far( largeRefFar ) ) ) {
					lrKept << it.key();
					continue;
				}
				lrHidden++;
				const QVector<qint32> bl = largeFixedBlocks.value( it.key() );
				lrBare += bl.isEmpty() ? 1 : 0;
				for ( const qint32 b : bl ) {
					const QModelIndex ib = nif->getBlockIndex( b );
					if ( ib.isValid() && nif->blockInherits( ib, "NiAVObject" ) ) {
						nif->set<quint32>( ib, "Flags", nif->get<quint32>( ib, "Flags" ) | 1u );
						lrHiddenBlocks++;
					}
				}
			}
			CellFarHide::setExtraRefs( nif, lrKept );
			fprintf( stderr, "cell large refs: far map %s: %d kept full, %d hidden over a flat far field (%d blocks; %d with "
				"no blocks of their own)\n", lrHave ? "read after the far build" : "absent, the mode decides",
				int( lrKept.size() ), lrHidden, lrHiddenBlocks, lrBare );
		}
	}
	if ( !chunk ) {	// lane WATERDATA1: the worldspace's baked water planes, far LOD on or off ("" = interior)
		QStringList infoSearched;
		wwCellWaterInfoSet( nif, spec.interior ? QString() : !liveFarLodl.isEmpty() ? liveFarLodl
			: cellFarLodl( cellLodWs( spec.world, &world ), dataRoot, infoSearched ) );
	}

	nif->holdUpdates( false );
	nif->updateModel();
	CellSpeed::mark( "document updateModel" );
	// lane LIVESET1: what a live set of the far LOD or the probe markers rebuilds from
	liveKeep( nif, spec, worldOwn, liveFarLodl, liveFarFirst, origin, nif->getBlockNumber( iRoot ), streamInit, std::move( liveProbes ),
		liveMarkersAt, liveMarkersEnd - liveMarkersAt, liveAsked, liveStack );
	// "Mods differ from the far LOD bake", over the view, for as long as this document is the cell
	cellModPickSetViewNote( nif, modPickViewNote );
	{
		static QSet<const void *> hooked;
		if ( !hooked.contains( nif ) ) {
			hooked.insert( nif );
			const void * key = nif;
			QObject::connect( nif, &QAbstractItemModel::modelReset, nif, [nif, key]() {
				if ( nif->getBlockCount() == 0 )
					cellModPickSetViewNote( key, QString() );
			} );
			QObject::connect( nif, &QObject::destroyed, [key]() {
				cellModPickSetViewNote( key, QString() );
				hooked.remove( key );
			} );
		}
	}

	// the renderer lights this document with the cell's own lights (the Cell lights row)
	cellPublishLighting( nif, world, spec, lightRefs, primRefs, origin, nullptr, &lightStartOff, &nifxFix,
		spawnAt ? spawnXY : nullptr );
	cellAirZonePublish( nif, world, spec );	// lane AIRZONE1: the cells whose hand-placed volumes this view reads
	{	/* lane OBJFADE1 LOCMULT: the location's "Actor Fade Mult" (LCTN ANAM) of the cell the view opened (the game
		 * takes the player's current location; the view rules the opened cell stands in) */
		float actorFadeMult = 0.0f;
		ESMFile * fesm = world.plugin();
		const quint32 fcell = spec.interior ? world.interior().cellForm : world.cellForm( spec.cx, spec.cy );
		const std::vector<std::uint32_t> floc = fesm && fcell ? wwSkyPlaceLocationChain( *fesm, fcell ) : std::vector<std::uint32_t>();
		if ( const ESMFile::ESMRecord * lr = floc.empty() ? nullptr : fesm->findRecord( floc.front() ) ) {
			if ( *lr == "LCTN" ) {
				ESMFile::ESMField f( *fesm, *lr );
				while ( f.next() )
					if ( f == "ANAM" && f.size() >= 4 ) {
						actorFadeMult = f.readFloat();
						break;
					}
			}
		}
		wwCellObjFadeSetLocation( nif, actorFadeMult );
	}
	{	// lane INTSKY1: the sun's place (the worldspace's climate .recx location, the vanilla table, the parent, Boston)
		QStringList plugins;
		for ( const QString & pl : world.pluginList().split( QLatin1Char( ',' ), Qt::SkipEmptyParts ) )
			plugins << pl.trimmed();
		const quint32 icf = spec.interior ? world.interior().cellForm : 0u;
		const quint32 idx = ( icf && world.plugin() ) ? world.plugin()->getFormIDFile( icf ) : 0u;
		wwSkyPlaceSetCell( world.plugin(), plugins, EsmWeather::gameDataDir(), spec.interior ? 0u : world.worldspace(), icf,
			icf && idx < quint32( plugins.size() ) ? QFileInfo( plugins.at( int( idx ) ) ).fileName() : QString() );
	}
	wwCellFxLitPick( nif );   // each lit effect model's four placed lights
	if ( streamInit ) {	// lane CELLSTREAM1: the cells themselves come from the streamer, round the camera
		seed.origin = origin;
		seed.rootBlock = nif->getBlockNumber( iRoot );
		seed.cx = spec.cx;
		seed.cy = spec.cy;
		seed.roam = farStream.roam;
		seed.fixedWorld = LandLodSpec::fixedWorld( world.worldFlags() );	// lane LANDSPEC6: the block stays on WCTR
		seed.fixedX = world.fixedCentreX();
		seed.fixedY = world.fixedCentreY();
		if ( const WwCellLighting * L = wwCellLightsFor( nif ) )
			seed.base = *L;
		seed.farHand = farStream.handBlocks;
		seed.farLand = farStream.landBlocks;
		cellStreamStart( nif, seedPtr );
	}

	/* the bake just written, relit by those lights (src/features/gi/probegi.h), for the GI row.
	 * WW_CELL_GI_DUMP=<folder> writes the gate's copies; WW_CELL_GI_RED=<red> its refuters.
	 * only under the PRT's red; a bake written here (the tool) is not relit without it. */
	if ( !giBakeDir.isEmpty() && wwCellPrtOn() ) {
		if ( const WwCellLighting * L = wwCellLightsFor( nif ) ) {
			ProbeGiSpec gs;
			gs.red = QString::fromLatin1( wwEnv( "WW_CELL_GI_RED" ) ).trimmed();
			if ( gs.red.isEmpty() && wwEnv( "WW_CELL_ROOMCLAMP_PIN" ).trimmed() == "off" )
				gs.red = QStringLiteral( "prelane" );   // WW_CELL_ROOMCLAMP_PIN: no rooms, no eye fallbacks
			// WW_CELL_GI_BRICKS=1: the probes gather the deck's 4 m bricks; WW_CELL_GI_BRICK_RED are debug controls
			gs.bricks = wwEnvInt( "WW_CELL_GI_BRICKS" ) == 1;
			gs.brickRed = QString::fromLatin1( wwEnv( "WW_CELL_GI_BRICK_RED" ) ).trimmed();
			gs.emissiveGrid = wwCellEmissiveGridOn();	// lane EMISSIVEGRID1: the fine boxes round bright glow
			gs.emissiveGridRed = QString::fromLatin1( qgetenv( "WW_CELL_EMISSIVEGRID_RED" ) ).trimmed();
			// WW_CELL_GI_BRICK_EDGE=<game units> sizes the bricks (unset: 4 m)
			if ( wwEnvIsSet( "WW_CELL_GI_BRICK_EDGE" ) )
				gs.brickEdge = wwEnvStr( "WW_CELL_GI_BRICK_EDGE" ).toFloat();
			gs.passes = wwEnvInt( "WW_CELL_GI_PASSES" );   // lane BOUNCE2: a gate's pin (1 = one bounce)
			gs.lightPhys = wwLightPhysParams();   // lane LIGHTPHYS2: the bounce takes the surfaces' falloff and intensity curve
			gs.rooms.red = QString::fromLatin1( wwEnv( "WW_CELL_ROOMS_RED" ) ).trimmed();   // lane ROOMCLAMP1: the rooms' refuters
			gs.space = volGiOn ? volGi : nullptr;   // lane VOLFIT1: WW_CELL_VOLUMES_GI=1, the Space rooms are the GI's rooms
			// lane GPURELIGHT1 (10-23): Probe sharing (Show menu); a later tick relights through probesky.cpp
			gs.share = wwLookOn( WwLook::ProbeShare ) || wwLookOn( WwLook::ProbeShareWide );   // GIPROBE2: wide implies sharing
			gs.shareRed = wwEnvStr( "WW_CELL_GI_SHARE_RED" ).trimmed();
			// Wide probe sharing (3 steps) and Probe depth visibility, both relit live by probesky.cpp
			gs.sharePasses = wwLookOn( WwLook::ProbeShareWide ) ? 3 : 1;
			gs.depthVis = wwLookOn( WwLook::ProbeDepthVis );
			gs.depthVisRed = wwEnvStr( "WW_CELL_GI_DEPTHVIS_RED" ).trimmed();
			// outdoors, the weather's sky and sun (src/features/gi/probesky.h); WW_CELL_SKY_RED its refuters
			// and an interior whose cell shows the sky (the sun where Use Sky Lighting + Sunlight Shadows)
			const quint16 cf = spec.interior ? cellInteriorFlags( world.interior() ) : quint16( 0 );
			gs.interiorSky = ( cf & 0x0080u ) != 0;
			if ( probeSoup.glow.hasAlt() )   // lane LIGHTS5: the bake keeps the other emittance state for a live flip
				gs.emitBaked = gs.emitWant = xemiGiOn ? 1 : 0;
			gs.interiorSun = gs.interiorSky && ( cf & 0x0900u ) == 0x0900u;
			if ( !spec.interior || gs.interiorSky ) {
				gs.sky = probeSkyLightNow();
				gs.skyRed = QString::fromLatin1( wwEnv( "WW_CELL_SKY_RED" ) ).trimmed();
				if ( !gs.sky.on )
					probeNotes += QStringLiteral( "  gi sky: none (the view is not weather-lit; Scene mode Lookdev lights it with the weather)\n" );
			}
			/* WW_CELL_GI_GPU=1 records the relight's operators, relights from them on CPU and GPU with doors open
			 * and closed, and states timings; WW_CELL_GI_RECORDS=<folder> writes the shared light record. */
			const bool giGpu = wwCellGiGpuOn();
			/* WW_CELL_FARLIGHT=<folder> records the operators too, writes the light record and the far light's
			 * layers there (src/features/far-lod/farlight.h), and publishes the far tables for the Far light row */
			const QString farDir = QString::fromLocal8Bit( wwEnv( "WW_CELL_FARLIGHT" ) );
			const bool giRec = giGpu || !farDir.isEmpty() || wwDoorLiveWantsGi();
			bool farBaked = false;
			ProbeRelightOps relOps;
			QStringList relPlugins;
			if ( giRec ) {
				for ( const QString & pl : world.pluginList().split( QLatin1Char( ',' ), Qt::SkipEmptyParts ) )
					relPlugins << QFileInfo( pl.trimmed() ).fileName();
				QHash<quint32, const EsmRefr *> refOf;
				for ( const EsmRefr & r : lightRefs )
					refOf.insert( r.formID, &r );
				// group key: ALWAYS 0 | PARENT 1 (root, parity) | SELF 2 (a light switched itself)
				auto keyOf = [&]( quint32 ref ) -> quint64 {
					const auto it = refOf.constFind( ref );
					if ( !ref || it == refOf.constEnd() )
						return 0;
					const EsmRefr & r = **it;
					auto pack = []( quint64 kind, quint32 form, bool parity ) {
						return ( kind << 62 ) | ( quint64( parity ? 1 : 0 ) << 40 ) | ( quint64( ( form >> 24 ) & 0xFFFFu ) << 24 )
							| quint64( form & 0xFFFFFFu );
					};
#ifdef ESM_HAS_CELL_FIELDS
					if ( r.enableParent ) {
						bool parity = r.enableParentOpposite;
						quint32 root = r.enableParent;
						for ( int hop = 0; hop < 16; hop++ ) {
							const auto f = enableFacts.constFind( root );
							if ( f == enableFacts.constEnd() || !f->parent )
								break;
							parity ^= f->opposite;
							root = f->parent;
						}
						return pack( 1, root, parity );
					}
#endif
					const EsmLight & b = world.light( r.base );
					if ( r.initiallyDisabled || ( b.exists && ( b.flags & 0x20 ) ) )
						return pack( 2, ref, false );
					return 0;
				};
				gs.record = &relOps;
				gs.recordExtra = L->offLights;
				for ( const QVector<WwCellLight> * v : { &L->lights, &L->offLights } )
					for ( const WwCellLight & l : *v ) {
						gs.recordRef.push_back( l.ref );
						gs.recordGroup.push_back( keyOf( l.ref ) );
					}
			}
			// the copies' volumes (read or baked), so the relight also builds the copy-free grid
			std::shared_ptr<const AoDecalSet> aoSet;
			if ( aoBuild.on() ) {
				aoSet = aoBuild.finish( dataRoot );
				probeNotes += aoBuild.census();
				if ( aoSet && !aoSet->copies.empty() )
					gs.aoDecals = aoSet;
			}
			if ( wwEnvInt( "WW_CELL_GI_STATICCACHE_WARM" ) == 1 ) {
				/* WW_CELL_GI_STATICCACHE_WARM=1: relight once first under another sun, so the relight below takes the
				 * placed lights from the cache. */
				ProbeGiSpec gw = gs;
				const float x = gw.sky.sunTo[0], y = gw.sky.sunTo[1];
				gw.sky.sunTo[0] = -y;
				gw.sky.sunTo[1] = x;
				for ( float & c : gw.sky.sun )
					c *= 0.5f;
				ProbeGiResult grw;
				probeGiRelight( probeSoup, giBakeDir, *L, gw, &grw );
			}
			ProbeGiResult gr;
			const bool ok = probeGiRelight( probeSoup, giBakeDir, *L, gs, &gr );
			probeNotes += QStringLiteral( "  %1\n" ).arg( probeGiCensusText( gr ) );
			if ( giGpu && ok && relOps.built ) {
				probeNotes += QStringLiteral( "  %1\n" ).arg( probeRelightCensusText( relOps ) );
				ProbeRelightState open, shut;
				shut.doorClosed.assign( relOps.doorRefs.size(), 1 );
				open.share = shut.share = gs.share;   // lane GPURELIGHT1: the timings with Probe sharing as drawn
				ProbeRelightOut co, cs, go, gsh;
				QString why;
				const bool cok = probeRelightCpu( relOps, open, &co, &why ) && probeRelightCpu( relOps, shut, &cs, &why );
				ProbeRelightGpu gpu;
				const bool gok = cok && gpu.init( &why ) && gpu.upload( relOps, &why ) && gpu.run( open, &go, &why )
					&& gpu.run( shut, &gsh, &why ) && gpu.run( open, &go, &why ) && gpu.run( shut, &gsh, &why );   // warm, then timed
				auto rel = []( const std::vector<float> & a, const std::vector<float> & b ) {
					double m = 0, d = 0;
					for ( size_t i = 0; i < a.size() && i < b.size(); i++ ) {
						m = std::max( m, std::fabs( double( b[i] ) ) );
						d = std::max( d, std::fabs( double( a[i] ) - double( b[i] ) ) );
					}
					return m > 0 ? d / m : d;
				};
				auto sum = []( const std::vector<float> & a ) {
					double s = 0;
					for ( float v : a )
						s += v;
					return s;
				};
				if ( !cok || !gok )
					probeNotes += QStringLiteral( "  gi relight FAILED: %1\n" ).arg( why );
				else
					probeNotes += QStringLiteral( "  gi relight (GPURELIGHT1, %1): doors open CPU %2 ms %3 passes, GPU %4 ms %5 passes "
						"(gather %6 ms; upload once %7 ms), GPU vs CPU B %8; all %9 doors closed CPU %10 ms, GPU %11 ms, GPU vs CPU B %12, "
						"slots emptied %13, sum B closed / open %14\n" )
						.arg( gpu.renderer() ).arg( co.ms, 0, 'f', 1 ).arg( co.passes ).arg( go.ms, 0, 'f', 1 ).arg( go.passes )
						.arg( go.msKernel[1], 0, 'f', 1 ).arg( gpu.msUpload(), 0, 'f', 1 ).arg( rel( go.B, co.B ), 0, 'g', 3 )
						.arg( relOps.doorRefs.size() ).arg( cs.ms, 0, 'f', 1 ).arg( gsh.ms, 0, 'f', 1 ).arg( rel( gsh.B, cs.B ), 0, 'g', 3 )
						.arg( cs.slotsEmptied ).arg( sum( cs.B ) / std::max( sum( co.B ), 1e-30 ), 0, 'f', 4 );
				if ( cok && gok && gs.share )
					probeNotes += QStringLiteral( "  gi relight share (GPURELIGHT1): GPU %1 ms, CPU %2 ms, mean nu %3, E moved %4 %, GPU vs CPU E %5\n" )
						.arg( go.msShare, 0, 'f', 2 ).arg( co.msShare, 0, 'f', 1 ).arg( co.shareNuMean, 0, 'f', 4 )
						.arg( 100.0 * co.shareMoved, 0, 'f', 3 ).arg( rel( go.E, co.E ), 0, 'g', 3 );
				const QString recDir = QString::fromLocal8Bit( wwEnv( "WW_CELL_GI_RECORDS" ) );
				if ( !recDir.isEmpty() ) {
					QString rerr, rcensus;
					probeNotes += probeRelightWriteRecords( relOps, recDir, relPlugins, &rerr, &rcensus )
						? QStringLiteral( "  %1\n" ).arg( rcensus ) : QStringLiteral( "  gi records FAILED: %1\n" ).arg( rerr );
				}
			}
			cellFarLive() = CellFarLive();	// lane LIGHTPHYS4: a new cell's far light replaces the kept one
			if ( !farDir.isEmpty() && ok && relOps.built ) {	// the dots, the light record, the layers
				relOps.interior = spec.interior;
				QString fc, ferr;
				farLightDots( probeSoup, relOps, 48.0f, &fc );
				probeNotes += QStringLiteral( "  %1\n" ).arg( fc );
				QDir().mkpath( farDir );
				QString rc;
				if ( !probeRelightWriteRecords( relOps, farDir, relPlugins, &ferr, &rc ) ) {
					probeNotes += QStringLiteral( "  far light record FAILED: %1\n" ).arg( ferr );
				} else {
					probeNotes += QStringLiteral( "  %1\n" ).arg( rc );
					FarLightBakeSpec fs;
					fs.red = QString::fromLatin1( wwEnv( "WW_CELL_FARLIGHT_RED" ) ).trimmed();
					fs.dump = !wwEnv( "WW_CELL_FARLIGHT_DUMP" ).isEmpty();
					fs.lightPhys = gs.lightPhys;	// lane LIGHTPHYS4: the far light bounces on the near bounce's curve
					FarLightBakeOut fo;
					farBaked = farLightBake( relOps, farDir, fs, &fo, &ferr );
					if ( farBaked ) {
						CellFarLive & fl = cellFarLive();
						fl.nif = nif;
						fl.ops.reset( new ProbeRelightOps( relOps ) );
						fl.dir = farDir;
						fl.fs = fs;
					}
					probeNotes += farBaked ? QStringLiteral( "  %1\n" ).arg( fo.census ) : QStringLiteral( "  far light bake FAILED: %1\n" ).arg( ferr );
				}
			}
			if ( ok ) {
				WwCellGi gi;
				for ( int k = 0; k < 3; k++ ) {
					gi.origin[k] = gr.origin[k];
					gi.dims[k] = gr.dims[k];
				}
				gi.voxel = gr.voxel;
				gi.pad = gr.pad;
				gi.summary = QStringLiteral( "grid %1x%2x%3 voxel %4" ).arg( gr.dims[0] ).arg( gr.dims[1] ).arg( gr.dims[2] )
					.arg( double( gr.voxel ), 0, 'f', 1 );
				const QString dump = QString::fromLocal8Bit( wwEnv( "WW_CELL_GI_DUMP" ) );
				QString derr;
				if ( !dump.isEmpty() && !probeGiDump( gr, gs, dump, &derr ) )
					probeNotes += QStringLiteral( "  gi dump FAILED: %1\n" ).arg( derr );
				if ( !dump.isEmpty() && !probeGiDumpLights( *L, gs, dump, &derr ) )	// lane DECK1
					probeNotes += QStringLiteral( "  gi lights dump FAILED: %1\n" ).arg( derr );
				if ( !gr.aoGate.isEmpty() )
					probeNotes += QStringLiteral( "  %1\n" ).arg( gr.aoGate );
				probeGiAoFreeSwap( gr );	// the decals darken; the grid no longer does it twice
				gi.rgba = std::move( gr.grid );
				// an interior keeps its own ambient, so its grid never stands in for the weather's
				gi.skyLit = gr.skyLit && !spec.interior && gs.skyRed != QLatin1String( "keepamb" );
				gi.sky = std::move( gr.gridSky );	// the Pass drop-down's Sky visibility
				if ( volGiOn ) {   // the Space rooms as the GI's volumes (the room grid now carries their ids)
					const ProbeVolumesGi vg = probeVolumesToGi( *volGi, gr.rooms, 0.2f, QString::fromLatin1( wwEnv( "WW_CELL_VOLUMES_GI_RED" ) ) );
					probeNotes += QStringLiteral( "  %1\n" ).arg( vg.census );
					for ( const QString & l : vg.log )
						probeNotes += QStringLiteral( "  space to GI: %1\n" ).arg( l );
					if ( !wwVolumesIntoGi( gr, vg, 0 ) )
						probeNotes += QStringLiteral( "  space to GI: this build's GI takes no volume set (lane PERF1 not merged); not fed\n" );
					else if ( vg.shapes.empty() )
						probeNotes += QStringLiteral( "  space to GI: no room mapped; the GI keeps its stand-in\n" );
				}
				// lane AIRZONE1: the hand-placed volumes' gi blocks (src/features/air/airzone.h): today's set kept for the converter, then the
				// cells' volumes merged in; WW_CELL_AIRZONE_EXPORT=<Data root> writes today's set into each cell's file
				const QByteArray azExport = wwEnv( "WW_CELL_AIRZONE_EXPORT" );
				if ( gr.roomsOn && ( wwAirZonesOn() || !azExport.isEmpty() ) ) {
					if ( gr.volumes.shapes.empty() && gr.volumes.thresholds.empty() )
						gr.volumes = giVolumesFromRooms( gr.rooms );	// the stand-in probeGiRoomsInto would take (the same call)
					const QString azLine = wwAirZoneGiApply( nif, gr.volumes, wwAirZonesOn() );
					if ( !azLine.isEmpty() )
						probeNotes += QStringLiteral( "  %1\n" ).arg( azLine );
					if ( !azExport.isEmpty() ) {
						QString azErr;
						const QStringList azFiles = wwAirZoneGiExport( nif, QString::fromLocal8Bit( azExport ),
							QString::fromLocal8Bit( wwEnv( "WW_CELL_AIRZONE_PROVIDER" ) ), &azErr );
						probeNotes += QStringLiteral( "  air zones gi export: %1 file(s)%2\n" ).arg( azFiles.size() )
							.arg( azErr.isEmpty() ? QString() : QStringLiteral( " FAILED: %1" ).arg( azErr ) );
					}
				}
				probeGiRoomsInto( gr, gi );   // lane ROOMCLAMP1: the second slots and the rooms
				wwCellGiPublish( nif, gi );
				if ( wwDoorLiveWantsGi() ) {   // lane DOORLIVE1: the live door's GI follows from these operators
					if ( relOps.built ) {
						std::vector<WwDoorLiveBox> boxes;
						for ( const ProbeSoup::Door & d : probeSoup.doors ) {
							WwDoorLiveBox bx;
							bx.ref = d.ref;
							for ( int k = 0; k < 3; k++ ) {
								bx.lo[k] = d.lo[k];
								bx.hi[k] = d.hi[k];
							}
							boxes.push_back( bx );
						}
						probeNotes += wwDoorLiveKeepGi( nif, relOps, gi, boxes );
					} else {
						probeNotes += QStringLiteral( "  door live: no relight operators recorded; the GI does not follow\n" );
					}
				}
				wwCellAoDecalPublish( nif, gs.aoDecals );	// lane AODECAL1 (null: no decals)
				if ( farBaked ) {	// the far tables for the group state, and the GI's placed share
					// the GI grid relit by the placed lights alone, at the grid's own pass count: no sky, sun, directional or glow
					ProbeGiSpec gp = gs;
					gp.record = nullptr;
					gp.recordExtra.clear();
					gp.recordRef.clear();
					gp.recordGroup.clear();
					gp.sky = ProbeSkyLight();
					gp.skyRed.clear();
					gp.interiorSky = gp.interiorSun = false;
					gp.noGlow = true;
					gp.passes = gr.passes;
					WwCellLighting lp = *L;
					lp.hasDirectional = false;
					probeNotes += cellFarLightPublish( nif, farDir, probeSoup, giBakeDir, lp, gp );
					cellFarLive().gp = gp;	// lane LIGHTPHYS4
					cellFarLive().lp = lp;
				}
				// a later change of weather (sky-lit cells) or of Probe sharing (every cell, lane GPURELIGHT1) relights it; lane LIGHTS5: so does the emittance row (gs.emitBaked); lane LIGHTPHYS2: and the light rows
				probeSkyKeep( nif, probeSoup, giBakeDir, gs, !spec.interior || gs.interiorSky );
				PassTime::memLog( "GI relit" );	// lane PERF1
				WwCellProbeView pv;	// the surfel and probe previews
				pv.surfelCell = gr.surfelCell;
				pv.probesShown = spec.probesShow;
				pv.surfels = std::move( gr.surfelOut );
				pv.surfelBrick = std::move( gr.surfelBrick );
				pv.probes = std::move( gr.probeCube );
				pv.probeSky = std::move( gr.probeSky );
				pv.linkStart = std::move( gr.probeLinkStart );
				pv.links = std::move( gr.probeLinks );
				wwCellProbeViewPublish( nif, pv );
			}
		}
	}
	/* lane PRTOFF1: no PRT relight keeps the soup now, so the ray-traced GI's is kept here, with the sky flags that relight
	 * kept (probesky.cpp hands the volume the weather's sky as it is now while the PRT is off) */
	if ( rtSoup && !probeSoup.tris.empty() ) {
		ProbeGiSpec ks;
		ks.interiorSky = spec.interior && ( cellInteriorFlags( world.interior() ) & 0x0080u ) != 0;
		probeSkyKeep( nif, probeSoup, QString(), ks, !spec.interior || ks.interiorSky );
		probeNotes += QStringLiteral( "  ray-traced GI soup kept: %1 triangles (the PRT is off: no bake loaded, none relit), albedo %2\n" )
			.arg( probeSoup.triCount() ).arg( probeSoup.alb.empty() ? QStringLiteral( "grey 0.5 (WW_SOUPALB_RED)" )
				: QStringLiteral( "per surface (SOUPALB1)" ) );
	}

	// ---- the census
	if ( notes ) {
		QString n;
		QTextStream s( &n );
		if ( spec.interior ) {
			const EsmInteriorCell & ic = world.interior();
			s << "cell view interior " << ic.edid << " form 0x"
			  << QString::number( ic.cellForm, 16 ).rightJustified( 8, '0' )
			  << " (no LAND, no grid; XCLL " << ( ic.xcll.isEmpty() ? QStringLiteral( "absent" )
			     : QStringLiteral( "%1 bytes" ).arg( ic.xcll.size() ) )
			  << ", lighting template 0x" << QString::number( ic.lightingTemplate, 16 ).rightJustified( 8, '0' )
			  << ", inherits 0x" << QString::number( ic.inherits, 16 ) << ")\n";
			const quint16 cf = cellInteriorFlags( ic );
			s << "  cell flags 0x" << QString::number( ic.flags, 16 ).rightJustified( 4, '0' ) << ": Show Sky "
			  << ( ( cf & 0x0080u ) ? "yes" : "no" ) << ", Use Sky Lighting " << ( ( cf & 0x0100u ) ? "yes" : "no" )
			  << ", Sunlight Shadows " << ( ( cf & 0x0800u ) ? "yes" : "no" )
			  << ( cf != ic.flags ? QStringLiteral( " (RED %1)" ).arg( QString::fromLatin1( wwEnv( "WW_CELL_SKYINT_RED" ) ) ) : QString() )
			  << "\n";
		} else {
			s << "cell view " << spec.world << " " << spec.cx << "," << spec.cy
			  << " block " << spec.n << "x" << spec.n
			  << " (cells " << x0 << "," << y0 << " .. " << x1 << "," << y1 << ")\n";
		}
		s << "  plugins: " << spec.plugins << "\n";
		s << "  data root: " << ( dataRoot.isEmpty() ? QStringLiteral( "(none)" ) : dataRoot )
		  << " -- from " << dataRootSource << "\n";
		s << "  cells with data: " << cellsWithData << " of " << ( spec.n * spec.n ) << "\n";

		/* The loaded cells by name, one line per cell in walk order; a cell with no EDID prints its grid
		 * coords alone. */
		{
			const CellRefTable & cellsModel = cellRefTable();
			for ( int ci = 0; ci < cellsModel.cellCount(); ci++ ) {
				const CellBlockEntry & c = cellsModel.cellAt( ci );
				s << "  cell " << cellBlockLabel( c )
				  << " form 0x" << QString::number( c.cellForm, 16 ).rightJustified( 8, '0' )
				  << " references " << c.references << ", drawn " << c.drawn << "\n";
			}
		}
		s << "  refrs read " << refsRead << ", placements " << placements.size() - actorPlacements
		  << ", drawn " << drawn << "\n";
		s << "  hidden: disabled " << refsHidden << ", markers " << refsMarker
		  << ", deleted " << refsDeleted << ", no base " << refsNoBase << "\n";
		if ( !boothRefs.isEmpty() ) {	// lane LIGHTBOOTH1: what the booth kept, and every asked id it never met
			QStringList kept, missing;
			for ( quint32 id : std::as_const( boothRefs ) )
				( boothSeen.contains( id ) ? kept : missing ).append( QStringLiteral( "%1" ).arg( id, 8, 16, QLatin1Char( '0' ) ) );
			kept.sort();
			missing.sort();
			s << "  booth: kept " << kept.size() << " of " << boothRefs.size() << " asked (" << kept.join( QLatin1Char( ',' ) )
			  << "), missing " << missing.size() << ( missing.isEmpty() ? QString() : QStringLiteral( " (%1)" ).arg( missing.join( QLatin1Char( ',' ) ) ) )
			  << ", dropped " << boothDropped << " other references\n";
		}
		{
			// the lights census as read (the cell lighting line follows)
			QMap<QString, int> byType;
			int withXrds = 0, withXlig = 0, off = 0;
			for ( const EsmRefr & r : lightRefs ) {
				byType[world.light( r.base ).typeName()]++;
				withXrds += r.hasRadius ? 1 : 0;
				withXlig += r.xligCount > 0 ? 1 : 0;
				off += r.initiallyDisabled ? 1 : 0;
			}
			QStringList bt;
			for ( auto it = byType.constBegin(); it != byType.constEnd(); ++it )
				bt.append( QStringLiteral( "%1 %2" ).arg( it.key() ).arg( it.value() ) );
			s << "  lights: " << lightRefs.size() << " placed (" << bt.join( QLatin1String( ", " ) )
			  << "); XRDS " << withXrds << ", XLIG " << withXlig << ", initially disabled " << off << "\n";
			if ( const WwCellLighting * cl = wwCellLightsFor( nif ) )
				s << "  cell lighting: " << cl->summary << "\n";
		}
		if ( !skippedByType.isEmpty() ) {
			QStringList sk;
			QStringList st = skippedByType.keys();
			std::sort( st.begin(), st.end() );
			for ( const QString & t : st )
				sk.append( QStringLiteral( "%1 %2" ).arg( t ).arg( skippedByType.value( t ) ) );
			s << "  skipped, no model on the base: " << sk.join( QLatin1String( ", " ) ) << "\n";
		}
		s << cellDecalCensusLine( decalResult );
		s << actors.censusLine();
		s << weapons.censusLine();   // lane MISS1 (GAPLOOK2)
		actors.dump( QString::fromLocal8Bit( wwEnv( "WW_CELL_ACTOR_DUMP" ) ) );
		s << "  buckets over 65,536 vertices " << bucketsWide << " (largest " << qulonglong( bucketMaxVerts )
		  << "), shapes drawn with their own vertex colors " << shapesVertexColor
		  << ", placements drawn with a material swap " << placementsSwapped
		  << ", shapes repainted by a CNAM " << shapesRepainted
		  << ", CNAMs on a material with no palette " << cnamNoPalette
		  << ", shapes painted by their base's MODC " << modcShapes
		  << ", sky cards hidden " << skyCardsHidden << "\n";
		s << "  " << cableLine << "\n";   // lane CABLES1
		s << "  distinct models loaded " << modelLoads << ", failed to load "
		  << modelsFailed.size() << "\n";
		if ( !modelsFailed.isEmpty() ) {   // their names, for the cell census
			QStringList mf( modelsFailed.cbegin(), modelsFailed.cend() );
			std::sort( mf.begin(), mf.end() );
			s << "  models failed: " << mf.mid( 0, 12 ).join( QLatin1String( ", " ) ) << "\n";
		}
		s << "  source triangles " << srcTris << ", welded shapes " << shapes
		  << ", vertices " << verts << ", triangles " << tris << "\n";
		/* Magenta means only a texture the renderer did not find; every other surface failure is stated
		 * here as a number. */
		s << "  materials: " << shapesFromEffectMat
		  << " shapes textured from a `.bgem` effect material, "
		  << shapesUnreadableMat << " drawn neutral grey because a named material "
		     "resolved to nothing, " << blendBuckets << " blended (glass) buckets, "
		  << effectBuckets << " drawn by the effect shader (BGEM), "
		  << inlineFxBuckets << " by the effect shader as the NIF sets it (lane EFX1), "
		  << refractBuckets << " refraction buckets (lane EFX1), "
		  << decalFlagBuckets << " lighting buckets with the model's decal flag from " << decalFlagShapes << " shapes"
		  << ( fxdNoFlag ? " RED noflag" : "" ) << " (lane GAPFIX1)";
		if ( !unreadableMatNames.isEmpty() )
			s << " (" << unreadableMatNames.join( QLatin1String( ", " ) ) << ")";
		s << "\n";
		// editor-only shapes the loader left out (per distinct model loaded)
		s << "  editor markers left out: " << lodgenEditorMarkerCount( -1 ) << " shapes named EditorMarker*, "
		  << lodgenEditorMarkerCount( -2 ) << " with the word inside the name, in "
		  << lodgenEditorMarkerInsideModels().size() << " models ("
		  << lodgenEditorMarkerInsideModels().join( QLatin1String( "; " ) ) << ")\n";
		s << "  billboards: " << billboardShapes << " shapes turned to the camera, "
		  << billboardFlat << " welded flat" << ( glowRed ? " (WW_CELL_GLOW_RED)" : "" ) << "\n";
		s << "  tree wind: " << ( treeWindOn ? "on" : "off (WW_CELL_TREEWIND)" ) << ", " << treeWindShapes
		  << " Tree_Anim shapes of " << treeWindModels << " placements (" << treeWindLeaf << " with a BSLeafAnimNode root)\n";
		s << "  lit effects: " << fxLitShapes << " shapes of " << fxLitModels
		  << " placed models take their four placed lights"
		  << ( spec.interior ? "" : fxLitOn ? " (exterior: the sun is the base)" : " (exterior off: RED=indoors)" ) << "\n";
		// lane LIGHTS2 (XEMI1)
		s << "  placement emittance: " << ( xemiOn ? "on" : "off" ) << ", " << xemiRefs << " placements carry XEMI ("
		  << xemiLigh << " a light, " << xemiRegn << " a region (region emittance " << ( xemiRegnOn ? "on" : "off" )
		  << "), " << xemiOther << " other: not drawn); " << xemiShapesLit << " lighting + "
		  << xemiShapesFx << " unlit effect shapes take it, " << xemiNoFlag << " shapes lack External Emittance, "
		  << xemiLitFx << " lit effect shapes skip it (the game's lit effect never reads it)\n";
		if ( groundNote.isEmpty() ) {
			s << "  ground: " << landsDrawn << " LAND cells, vertex colour only"
			  << " (the splat layers are NOT sampled -- that is the terrain bake's compositor)\n";
		} else {
			s << "  " << groundNote << "\n";
		}
		s << "  water: " << waterCells << " cells\n";
		// the surfaces the game's water terms draw, and the placed water meshes among them
		s << "  " << wwCellWaterEcho( nif ) << "; placed water shapes " << placedWaterShapes << "\n";
		s << "  " << wwCellWaterInfoEcho( nif ) << "\n";   // lane WATERDATA1
		s << "  " << wwCellGrassEcho( nif ) << "\n";
		/* WW_CELL_WATER_DUMP_FORMS=<hex,...> describes each form into WW_CELL_WATER_DUMP + ".forms"
		 * (a form that is no WATR: "WATR <form> NONE"). */
		const QString dumpForms = wwEnvStr( "WW_CELL_WATER_DUMP_FORMS" );
		if ( !dumpForms.isEmpty() && wwEnvIsSet( "WW_CELL_WATER_DUMP" ) ) {
			QFile ff( wwEnvStr( "WW_CELL_WATER_DUMP" ) + QStringLiteral( ".forms" ) );
			if ( ff.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
				QTextStream fo( &ff );
				for ( const QString & h : dumpForms.split( ',', Qt::SkipEmptyParts ) ) {
					const quint32 form = h.trimmed().toUInt( nullptr, 16 );
					WwWaterRecord r;
					if ( world.waterRecord( form, r ) )
						fo << wwWaterDescribe( r ) << "\n";
					else
						fo << "WATR " << QString::number( form, 16 ).rightJustified( 8, QLatin1Char( '0' ) ) << " NONE\n";
				}
			}
		}
		if ( !identityCensus.path.isEmpty() || !identityError.isEmpty() ) {
			s << "  " << cellIdentityLegend( identityCensus );
			if ( !identityError.isEmpty() )
				s << " -- REFUSED: " << identityError;
			s << "\n";
		}
		s << "  overlay: " << ( spec.overlay == CellOverlay::None
			? QStringLiteral( "none" ) : cellOverlayName( spec.overlay ) );
		if ( spec.overlay == CellOverlay::Identity && identity.isEmpty() )
			s << " -- REFUSED: " << ( identityError.isEmpty()
				? QStringLiteral( "no `.lodi` bake is loaded (WW_CELL_LODI), so every placement is grey" )
				: identityError );
		else if ( spec.overlay == CellOverlay::Precombined )
			s << " -- REFUSED: this build does not read XCRI, so every placement is grey";
#ifndef ESM_HAS_CELL_FIELDS
		else if ( spec.overlay == CellOverlay::Layer )
			s << " -- REFUSED: this build does not read XLYR, so every placement is grey";
#endif
		s << "\n";
		if ( !overlayLegend.isEmpty() ) {
			s << "  legend: " << overlayLegend.size() << " buckets\n";
			QList<quint64> lk = overlayLegend.keys();
			std::sort( lk.begin(), lk.end() );
			for ( quint64 k : lk ) {
				float rgb[3];
				/* The same function the draw site calls, so the legend cannot disagree with the picture. */
				overlayKeyColour( k, rgb );
				const QString label = overlayKeyLabel( k );
				s << "    key 0x" << QString::number( k, 16 ) << "  "
				  << overlayLegend.value( k ) << " placements  rgb "
				  << QString::number( rgb[0], 'f', 2 ) << ","
				  << QString::number( rgb[1], 'f', 2 ) << ","
				  << QString::number( rgb[2], 'f', 2 );
				if ( !label.isEmpty() )
					s << "  " << label;
				s << "\n";
			}
		}
		s << "  pick table " << picks.size() << " entries\n";
		/* The reference model read back: the size of the table the list shows and its fates by walking it,
		 * so a disagreement with the counters above is visible. */
		const CellRefTable & refModel = cellRefTable();
		s << "  reference model " << refModel.size() << " entries (drawn "
		  << refModel.countOfFate( CellRefFate::Drawn ) << ", no model "
		  << refModel.countOfFate( CellRefFate::NoModel ) << ", marker "
		  << refModel.countOfFate( CellRefFate::Marker ) << ", disabled "
		  << refModel.countOfFate( CellRefFate::Disabled ) << ", deleted "
		  << refModel.countOfFate( CellRefFate::Deleted ) << ", no base "
		  << refModel.countOfFate( CellRefFate::NoBase ) << ")\n";
		s << probeNotes;   // empty unless WW_CELL_PROBES
		s << farLodNotes;  // empty unless the Far LOD row
		s << modPickNote;  // exteriors
		s << spawnNote;    // lane CELLSPAWN1
		s << "  built in " << clock.elapsed() << " ms\n";
#ifndef ESM_HAS_CELL_FIELDS
		s << "  NOTE: built without the esmdata cell fields (XLYR, XESP, editor ids and "
		     "the MODL of MSTT/FURN/CONT/DOOR/ACTI/FLOR/LIGH). Those records are counted "
		     "as skipped above rather than drawn.\n";
#endif
		*notes = n;
	}
	if ( CellSpeed::on() ) {   // what was shared, in numbers
		CellSpeed::count( "placements", placements.size() );
		CellSpeed::count( "placements drawn", drawn );
		CellSpeed::count( "model loads", modelLoads );
		CellSpeed::count( "models failed", modelsFailed.size() );
		CellSpeed::count( "shapes written", shapes );
		CellSpeed::count( "vertices written", verts );
		CellSpeed::count( "triangles written", tris );
		CellSpeed::count( "document blocks", nif->getBlockCount() );
		CellSpeed::mark( "lighting, GI, census" );
	}
	cellMeshSaveIfAsked( nif );   // WW_CELL_SPEED_SAVE: save the built document

	// ---- the placement dump: placements cannot be counted in welded geometry
	const QByteArray dump = wwEnv( "WW_CELL_DUMP" );
	if ( !dump.isEmpty() ) {
		QFile f( QString::fromLocal8Bit( dump ) );
		if ( f.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
			QTextStream s( &f );
			/* The AABB is in the dump on purpose: it depends on the rotation convention and the scale, so a
			 * recomputation from the model's bounds checks the transform, not just the parse. */
			s << "# ref base type part cellX cellY x y z rx ry rz scale tris "
			     "bminx bminy bminz bmaxx bmaxy bmaxz model\n";
			for ( int i = 0; i < picks.size(); i++ ) {
				const CellPickEntry & e = picks.at( i );
				if ( std::memcmp( &e.baseType, "NPC_", 4 ) == 0 || std::memcmp( &e.baseType, "LVLN", 4 ) == 0 )
					continue;   // a placed actor has its own dump (WW_CELL_ACTOR_DUMP)
				s << CellPickTable::formName( e.refForm ) << " "
				  << CellPickTable::formName( e.baseForm ) << " "
				  << CellPickTable::typeName( e.baseType ) << " " << e.scolPart << " "
				  << e.cellX << " " << e.cellY << " "
				  << QString::number( e.pos[0], 'f', 3 ) << " "
				  << QString::number( e.pos[1], 'f', 3 ) << " "
				  << QString::number( e.pos[2], 'f', 3 ) << " "
				  << QString::number( e.rot[0], 'f', 6 ) << " "
				  << QString::number( e.rot[1], 'f', 6 ) << " "
				  << QString::number( e.rot[2], 'f', 6 ) << " "
				  << QString::number( e.scale, 'f', 4 ) << " "
				  << e.triangles << " "
				  << QString::number( e.bmin[0], 'f', 3 ) << " "
				  << QString::number( e.bmin[1], 'f', 3 ) << " "
				  << QString::number( e.bmin[2], 'f', 3 ) << " "
				  << QString::number( e.bmax[0], 'f', 3 ) << " "
				  << QString::number( e.bmax[1], 'f', 3 ) << " "
				  << QString::number( e.bmax[2], 'f', 3 ) << " "
				  << e.model << "\n";
			}
		} else {
			qWarning() << "WW_CELL_DUMP: could not write" << dump;
		}
	}

	/* WW_CELL_LIGHTS: one row per placed light, sorted by ref form. */
	const QByteArray lightDump = wwEnv( "WW_CELL_LIGHTS" );
	if ( !lightDump.isEmpty() ) {
		QFile f( QString::fromLocal8Bit( lightDump ) );
		if ( f.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
			QTextStream s( &f );
			s << "ref\tbase\tbaseEdid\tx\ty\tz\tradius\txrds\txlig\tinitDisabled\ttype\tcolor\n";
			QVector<EsmRefr> sorted = lightRefs;
			std::sort( sorted.begin(), sorted.end(),
				[]( const EsmRefr & a, const EsmRefr & b ) { return a.formID < b.formID; } );
			auto hex8 = []( quint32 v ) { return QString::number( v, 16 ).toUpper().rightJustified( 8, '0' ); };
			for ( const EsmRefr & r : sorted ) {
				const EsmLight & L = world.light( r.base );
				s << hex8( r.formID ) << "\t" << hex8( r.base ) << "\t" << L.edid << "\t"
				  << QString::number( r.pos[0], 'f', 1 ) << "\t" << QString::number( r.pos[1], 'f', 1 ) << "\t"
				  << QString::number( r.pos[2], 'f', 1 ) << "\t" << L.radius << "\t"
				  << ( r.hasRadius ? QString::number( r.radius, 'f', 1 ) : QString() ) << "\t"
				  << ( r.xligCount > 0 ? 1 : 0 ) << "\t" << ( r.initiallyDisabled ? 1 : 0 ) << "\t"
				  << L.typeName() << "\t" << L.color[0] << "," << L.color[1] << "," << L.color[2] << "\n";
			}
		} else {
			qWarning() << "WW_CELL_LIGHTS: could not write" << lightDump;
		}
	}

	/* WW_CELL_REFDUMP: the reference model, one line per REFR the plugin returned, with the builder's reason
	 * when it is not drawn (WW_CELL_DUMP above is one line per pickable thing: an SCOL is several, a light none). */
	const QByteArray refdump = wwEnv( "WW_CELL_REFDUMP" );
	if ( !refdump.isEmpty() ) {
		QFile f( QString::fromLocal8Bit( refdump ) );
		if ( f.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
			QTextStream s( &f );
			const CellRefTable & rt = cellRefTable();
			for ( int i = 0; i < rt.cellCount(); i++ ) {
				const CellBlockEntry & c = rt.cellAt( i );
				s << "# cell " << cellBlockLabel( c ) << " form 0x"
				  << QString::number( c.cellForm, 16 ).rightJustified( 8, '0' )
				  << " references " << c.references << " drawn " << c.drawn << "\n";
			}
			s << "# ref base type cellX cellY state edid model\n";
			for ( int i = 0; i < rt.size(); i++ ) {
				const CellRefEntry & e = rt.at( i );
				s << CellPickTable::formName( e.refForm ) << " "
				  << CellPickTable::formName( e.baseForm ) << " "
				  << CellPickTable::typeName( e.baseType ) << " "
				  << e.cellX << " " << e.cellY << " "
				  << CellRefTable::fateName( e.fate ).replace( QLatin1Char( ' ' ),
					QLatin1Char( '-' ) ) << " "
				  << ( e.baseEdid.isEmpty() ? QStringLiteral( "-" ) : e.baseEdid ) << " "
				  << ( e.model.isEmpty() ? QStringLiteral( "-" ) : e.model ) << "\n";
			}
		} else {
			qWarning() << "WW_CELL_REFDUMP: could not write" << refdump;
		}
	}

	return ok;
}

bool nifCreateCellScene( NifModel * nif, const CellSceneSpec & spec, QString * error, QString * notes )
{
	return cellBuild( nif, spec, nullptr, error, notes );
}

// lane CELLSTREAM1: one streamed cell, on the streamer's worker thread
void cellChunkBuild( CellChunk & c )
{
	CellSceneSpec spec = c.seed->spec;
	spec.cx = c.cx;
	spec.cy = c.cy;
	spec.n = 1;
	QString notes;
	QElapsedTimer t;
	t.start();
	c.ok = false;
	if ( !cellBuild( nullptr, spec, &c, &c.error, &notes ) )
		c.ok = false;
	if ( c.ok && c.buckets )   // the shapes' vertex split here, off the drawing thread
		for ( Bucket & b : c.buckets->buckets ) {
			b.nVerts = b.verts.size();
			b.nTris = b.tris.size();
			if ( b.verts.empty() || b.tris.empty() )
				continue;
			splitBucket( b, b.parts );
			std::vector<OutVert>().swap( b.verts );
			std::vector<BucketTri>().swap( b.tris );
		}
	c.buildMs = t.elapsed();
}

/* lane LIVESET3 (STREAMPSYS1): a streamed cell's particle systems, copied as the open copies its own (the particle
 * step in cellBuild): one "particles" node under the cell and WW_CELL_PARTICLES_MAX over the whole stream. The
 * effect-light table (FXLIT1) stays as an exterior open leaves it: off outdoors. */
static void cellChunkParticles( NifModel * nif, CellChunk & c, CellBlockSource & src, const QModelIndex & iCell )
{
	c.pfxDone = true;
	QHash<QString, std::shared_ptr<NifModel>> * cache = src.pfxModels();
	/* FARWATER1 late item 5 (bungo b71: the ground fog gone after a goto jump, 5 systems in 25 cells): one line per
	 * attach: what the cell placed, copied and refused, and the stream's cap left after it */
	QString why;
	int pfxUnread = 0, pfxEmpty = 0, pfxCapped = 0;
	const auto say = [&]( const char * stop ) {
		std::fprintf( stderr, "cell stream particles: %s: %d systems placed (refs with a particle model), %d copied, refused %d "
			"(model unread or another version) + %d (the copy wrote nothing%s%s) + %d (over the cap); cap left %d of "
			"WW_CELL_PARTICLES_MAX%s\n", qPrintable( nif->get<QString>( iCell, "Name" ) ), int( c.pfx.size() ), c.pfxCopies,
			pfxUnread, pfxEmpty, why.isEmpty() ? "" : ": ", qPrintable( why ), pfxCapped, src.pfxRoom() - c.pfxCopies, stop );
	};
	if ( c.pfx.empty() || !cache || !wwCellParticlesOn() ) {
		say( c.pfx.empty() ? "" : !cache ? "; no model cache" : "; the particles row is off" );
		return;
	}
	QVector<qint32> written;	// lane LIVESET4: taken from the stream's pool (it records them for the cell)
	QPersistentModelIndex iPfx;
	int pfxAt = 0;
	for ( const CellChunk::Pfx & p : c.pfx ) {
		if ( c.pfxCopies >= src.pfxRoom() ) {
			pfxCapped = int( c.pfx.size() ) - pfxAt;
			break;
		}
		pfxAt++;
		const QString key = p.model.toLower();
		auto it = cache->find( key );
		if ( it == cache->end() ) {
			auto m = std::make_shared<NifModel>();
			QByteArray bytes;
			QBuffer dev( &bytes );
			bool good = lodgenReadModelBytes( c.seed->dataRoot, p.model, bytes ) && dev.open( QIODevice::ReadOnly )
				&& m->load( dev, p.model.toLocal8Bit().constData() );
			if ( good ) {
				m->resetState();
				good = m->getVersionNumber() == nif->getVersionNumber() && m->getBSVersion() == nif->getBSVersion();
			}
			if ( !good )
				m.reset();
			it = cache->insert( key, m );
		}
		if ( !it.value() ) {
			pfxUnread++;
			continue;
		}
		if ( !iPfx.isValid() ) {
			QModelIndex iP = src.take( nif, QStringLiteral( "NiNode" ) );
			if ( !iP.isValid() )
				break;
			written.append( nif->getBlockNumber( iP ) );
			nif->set<QString>( iP, "Name", QStringLiteral( "particles" ) );
			nif->set<quint32>( iP, "Flags", 14 );
			nif->set<float>( iP, "Scale", 1.0f );
			addLink( nif, iCell, QStringLiteral( "Children" ), nif->getBlockNumber( iP ) );
			iPfx = iP;
		}
		if ( cellCopyParticleBranch( nif, QModelIndex( iPfx ), *it.value(), p.at, p.rot, p.scale, &why, nullptr, &src, &written ) > 0 )
			c.pfxCopies++;
		else
			pfxEmpty++;
	}
	for ( const qint32 b : written )
		nif->updateBlockLinks( b );
	say( "" );
}

// lane CELLSTREAM1: the cell's buckets written under its node, as the open writes them, a slice at a time
bool cellChunkEmit( NifModel * nif, CellChunk & c, CellBlockSource & src, const QModelIndex & iCell,
	double budgetMs, QString * error )
{
	if ( !c.buckets )
		return true;
	QElapsedTimer t;
	t.start();
	g_cellBlockSource = &src;
	g_cellChunkEmit = &c;
	CellChunkBuckets & B = *c.buckets;
	const Vector3 origin = c.seed->origin;
	bool ok = true;
	while ( ok && c.next < B.keys.size() ) {
		const QString k = B.keys.at( c.next++ );
		auto it = B.buckets.find( k );
		if ( it == B.buckets.end() )
			continue;
		const Bucket & bk = it.value();
		QModelIndex iParent = iCell;
		if ( k.startsWith( QLatin1String( "\x01land" ) ) ) {
			if ( !c.iGround.isValid() ) {
				QModelIndex iG = src.take( nif, QStringLiteral( "BSOrderedNode" ) );
				nif->set<QString>( iG, "Name", QStringLiteral( "ground" ) );
				nif->set<quint32>( iG, "Flags", 14 );
				nif->set<float>( iG, "Scale", 1.0f );
				addLink( nif, iCell, QStringLiteral( "Children" ), nif->getBlockNumber( iG ) );
				c.iGround = iG;
			}
			iParent = c.iGround;
		}
		if ( bk.billboard ) {
			QModelIndex iB = src.take( nif, QStringLiteral( "NiBillboardNode" ) );
			nif->set<QString>( iB, "Name", QStringLiteral( "billboard " ) + bk.name );
			nif->set<quint32>( iB, "Flags", 14 );
			nif->set<Vector3>( iB, "Translation", bk.bbPos );
			nif->set<float>( iB, "Scale", bk.bbScale );
			nif->set<int>( iB, "Billboard Mode", bk.bbMode );
			addLink( nif, iCell, QStringLiteral( "Children" ), nif->getBlockNumber( iB ) );
			ok = emitBucket( nif, iB, bk, Vector3( 0.0f, 0.0f, 0.0f ), c.shapes, c.verts, c.tris, error );
		} else {
			ok = emitBucket( nif, iParent, bk, origin, c.shapes, c.verts, c.tris, error );
		}
		if ( double( t.nsecsElapsed() ) > ( budgetMs + 3.0 ) * 1.0e6 )   // WW_CELL_STREAM_TRACE: what overran
			cellStreamTrace( QStringLiteral( "slow bucket %1: %2 ms, %3 tris %4 verts%5%6 (remap %7 take %8 runs %9 shape %10 mesh %11 mat %12)" ).arg( bk.name )
				.arg( double( t.nsecsElapsed() ) * 1.0e-6, 0, 'f', 1 ).arg( bk.nTris ).arg( bk.nVerts )
				.arg( bk.billboard ? " billboard" : "" ).arg( bk.effectBlock.isEmpty() ? "" : " effect" )
				.arg( g_emitSecMs[0], 0, 'f', 1 ).arg( g_emitSecMs[1], 0, 'f', 1 ).arg( g_emitSecMs[2], 0, 'f', 1 )
				.arg( g_emitSecMs[3], 0, 'f', 1 ).arg( g_emitSecMs[4], 0, 'f', 1 ).arg( g_emitSecMs[5], 0, 'f', 1 ) );
		B.buckets.erase( it );   // its vertices are in the side arrays now
		if ( double( t.nsecsElapsed() ) * 1.0e-6 + src.wireOwedMs() > budgetMs )
			break;
	}
	g_cellBlockSource = nullptr;
	g_cellChunkEmit = nullptr;
	if ( !ok ) {
		c.ok = false;
		return true;
	}
	if ( c.next >= B.keys.size() ) {
		if ( !c.pfxDone )
			cellChunkParticles( nif, c, src, iCell );
		c.buckets.reset();
		return true;
	}
	return false;
}

// lane CELLSPAWN1: the marker test for src/cellspawn.cpp (isMarkerModel lives in this file's anonymous namespace)
bool cellIsMarkerModel( const QString & model )
{
	return isMarkerModel( model );
}
