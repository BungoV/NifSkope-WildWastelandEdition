/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "nativeemit.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "features/far-lod/lodbfile.h"
#include "features/far-lod/lodifile.h"
#include "features/far-lod/lodmegabuffer.h"
#include "features/far-lod/lodpplace.h"
#include "features/far-lod/lodgen.h"
#include "features/near/cellpcmb.h"
#include "features/near/cellprevisrule.h"
#include "esmdata.h"
#include "features/far-lod/lodgenlayout.h"
#include "features/far-lod/lodgenparallel.h"
#include "features/far-lod/lodgenao.h"
#include "features/far-lod/lodmfile.h"
#include <array>
#include <atomic>
#include <limits>

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QMutex>
#include <QThread>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <functional>
#include <tuple>

namespace
{

QString foldPath( const QString & s )
{
	QString t = s.toLower();
	t.replace( QChar( '/' ), QChar( '\\' ) );
	return t;
}

struct Arrival
{
	NativePlacement p;
	double aoSum = 0.0, skySum = 0.0, groundSum = 0.0;
	int litVerts = 0;
	int litDim = 0;          //!< the ring the lighting came from; the finest wins
	/*! v5, lane NATIVE1c: PLACEMENT AO -- one ray cast straight up from just
	 *  above this placement's drawn top, against the assembled chunk and the
	 *  heightfield. Not the same quantity as `aoSum`: that is the mean over the
	 *  placement's OWN lit chunk-mesh vertices, which a card-drawn placement
	 *  never has (`litVerts == 0`). Same finest-ring-wins rule. */
	double paoSum = 0.0;
	int paoRays = 0;
	int paoDim = 0;
	/* WHICH CHUNK LIT IT (lane INCR1, 2026-09-17). An arrival is keyed
	 * `(refForm, scolPart)` across the whole region, so two chunks CAN
	 * both light one -- and then its sums are built from both, and the
	 * per-chunk cache cannot reproduce the addition order. Counted here
	 * so the incremental driver can refuse on it instead of writing a
	 * pair that is nearly right. */
	int litCx = 0, litCy = 0;
	bool litSeen = false;
	bool shared = false;
};

struct State
{
	bool active = false;
	const EsmWorld * world = nullptr;
	QString outDir;
	NativeModelLoader loader = nullptr;
	void * user = nullptr;
	QString meshReport;          //!< --native-mesh-report: one line per library mesh, or empty
	//! v3, the two exact ways back (`--native-no-ladder`, `--native-no-occluders`)
	bool ladder = true;
	bool occluders = true;
	/*! v4 (lane NATIVE1c). `libraryNear` builds each base's level 0 from its own
	 *  NEAR `MODL` and pushes its four `MNAM` LOD slots ONE RUNG DOWN the `rep`
	 *  array, so the library's full detail is the real mesh and Bethesda's
	 *  authored LOD mesh is a level below it rather than the top. It is bungo's
	 *  ruling of 2026-09-16 11:1x ("Also do the parked") on the finding of
	 *  docs 3.5.4: the v3 ladder was correct and barely selectable because
	 *  "full detail" in the file was already a 47.7-triangle LOD mesh with
	 *  nothing left to remove.
	 *
	 *  `--library mnam` is the EXACT way back and writes the v3 geometry
	 *  choice byte for byte (at the v4 header, which is a format change and not
	 *  a behaviour change). `ladderFoliage` and `silhouetteMin` are the other
	 *  two knobs; they travel to `LodoLibrary` unchanged. */
	bool libraryNear = false;   // bungo 2026-09-17: authored LODs only
	bool proxyFallback = false; // §10.1 #4: near MODL fallback for modded statics missing MNAM _LOD.nif
	bool megabuffer = false; // §10.2 #2/#3 Phase B: 36B quantized megabuffer + 64 KiB page-pool `.lodo` v10
	bool ladderFoliage = LODO_LADDER_FOLIAGE_DEFAULT;
	float silhouetteMin = LODO_SILHOUETTE_MIN_DEFAULT;
	/*! v5 (lane NATIVE1c), the placement-AO module. `--native-no-placement-ao`
	 *  is the exact way back: with it false not one byte of the `.lodi` moves
	 *  and the file stays at version 3 or 4 (CONSTITUTION 10). */
	bool placementAo = true;
	/*! v6 (2026-09-18): the vertex-AO stream. `--native-no-vertex-ao` is the
	 *  exact way back: the `.lodi` stays at version 5, byte for byte. */
	bool vertexAo = true;
	/*! v7 (2026-09-18): the group table AND the per-vertex sky stream, one
	 *  switch because they are one version word. `--lodi-v6` is the exact way
	 *  back: the `.lodi` stays at version 6, byte for byte, with a 256-byte
	 *  header block and nothing at 0x100. */
	bool lodiV7 = true;
	bool patchCharts = false;     //!< LODP1: write the .lodo v8 chart stream
	/*! v9 (lane HORIZON3, 2026-09-19; kept by lane HORIZONOUT when the rest of
	 *  that lane's work was dropped): mark the placements a player can scrap at
	 *  a workshop, `LODI_INST_SCRAPPABLE`. It is what excludes a workshop-owned
	 *  caster from the runtime far shadow map, which is the identity route's
	 *  own need and outlived the baked-horizon route it was written beside.
	 *  OFF by default, and off is the exact way back -- no bit, `.lodi`
	 *  version 7, byte for byte. */
	bool scrappable = false;
	/*! v7 grouping, the PROXIMITY JOIN (bungo's ruling 2026-09-19). `legacy`
	 *  is the exact way back to the shipped architecture/box rule. */
	bool identityJoinLegacy = false;
	float identityJoinGap = 64.0f;
	/*! IDENT1 (2026-09-27): the CONTACT join (touching triangles, SCOL, a size
	 *  cap) and the one-box-per-building occluder. `--identity-join proximity`
	 *  and `--occluders piece` are the exact ways back. */
	bool identityJoinContact = true;
	bool occluderBuilding = true;
	bool objectBased = true;         //!< v14 `"Object-based"` mode (PCMB + building clusters, default ON)
	QString hlodPlanPath;            //!< optional HLOD cluster merge-plan JSON output (`--hlod-plan`)
	QHash<QPair<quint32, int>, int> byKey;        //!< (ref, part) -> arrival index
	std::vector<Arrival> arrivals;
	std::map<std::tuple<int, int, int, int>, int> byObject;   //!< (chunkX, chunkY, dim, objectIndex) -> arrival
	quint64 arrivalsSeen = 0;
	int sharedArrivals = 0;      //!< placements more than one chunk lit
	/* v4, the aggregate module (bungo 2026-09-11 08:3x). Unarmed by default;
	 * `aggArmed` false means not one byte of the .lodi moves. */
	bool aggArmed = false;
	LodgenAggOptions aggOpts;
	QHash<quint32, LodgenAggCard> aggCards;
	QVector<LodgenAggSet> aggSets;
	LodgenAggStats aggStats;
	/* THE CARD LINK (lane CARDLINK1, 2026-09-24). Filled by
	 * `lodgenNativeLinkCards` from the card arrays' `.lodm` files and the
	 * chunks' `C` lines; empty -- and `cardsLinked` false -- on every bake
	 * that did not call it, which writes what it always wrote: cardLayer
	 * 0xFFFF, cardCount 0, cardCorpusHash 0, no FORCE_CARD bit. */
	bool cardsLinked = false;
	quint64 cardHash = 0;                         //!< the proposed R19 hash, docs 3 `cardCorpusHash`
	int cardArrays = 0, cardLayers = 0;
	quint64 cardLines = 0, cardLinesLinked = 0;  //!< `C` lines read, and those that name an array layer
	QHash<quint32, quint16> cardLayerOf;          //!< base formId -> (set << 11) | layer
	QHash<quint32, float> cardRadiusOf;           //!< base formId -> the card's bound radius at scale 1
	std::set<std::tuple<int, int, int, int>> cardPlaced;   //!< (chunkX, chunkY, dim, objectIndex) standing on a card
};

State & st()
{
	static State s;
	return s;
}

/*! The v4/v5 knobs, held OUTSIDE `State` because `lodgenNativeBegin` resets
 *  `State` wholesale and both callers (the command line and the GUI manager)
 *  set their options while they are parsing, before the bake begins. Sticky:
 *  set once, every later `Begin` in this process starts from them. */
struct NativeLadderOptions
{
	bool libraryNear = false;   // bungo 2026-09-17: authored LODs only
	bool proxyFallback = false; // §10.1 #4: near MODL fallback for modded statics missing MNAM _LOD.nif
	bool megabuffer = false; // §10.2 #2/#3 Phase B: 36B quantized megabuffer + 64 KiB page-pool `.lodo` v10
	bool ladderFoliage = LODO_LADDER_FOLIAGE_DEFAULT;
	float silhouetteMin = LODO_SILHOUETTE_MIN_DEFAULT;
	bool placementAo = true;
	bool vertexAo = true;
	bool lodiV7 = true;
	bool scrappable = false;            //!< v9: mark workshop-scrappable placements; off = .lodi v7
	bool patchCharts = false;          //!< LODP1: the .lodo v8 chart stream; off = the .lodo as before, byte for byte
	bool identityJoinLegacy = false;    //!< v7 grouping: the pre-2026-09-19 architecture/box rule
	float identityJoinGap = 64.0f;      //!< v7 grouping: the MESH-to-MESH gap two placements join at
	bool identityJoinContact = true;    //!< IDENT1: the contact join (off = the proximity rule above)
	bool occluderBuilding = true;       //!< IDENT1: one occluder a building group (off = one a piece)
	bool objectBased = true;            //!< `"Object-based"` bake mode (`--lod-mode object`, default ON; `--lod-mode cell` opts out)
	QString hlodPlanPath;               //!< optional HLOD cluster merge-plan JSON output (`--hlod-plan`)
};

NativeLadderOptions & ladderOpts()
{
	static NativeLadderOptions o;
	return o;
}

//! FNV-1a over a POD value, little-endian by construction on this target.
template <typename T> quint64 fnv( quint64 h, const T & v )
{
	return lodoFnv1a64( &v, sizeof( T ), h );
}
quint64 fnvStr( quint64 h, const QString & s )
{
	const QByteArray b = s.toUtf8();
	return lodoFnv1a64( b.constData(), size_t( b.size() ), h );
}

/*! Every material the .lodo library names, as the arrays stage reads a source
 *  (12-05, the grey far objects: a swap variant's material is only ever in the
 *  library, never in a chunk, so the arrays pass before the write never saw it). */
std::vector<LodgenArraySource> & nativeArraySources()
{
	static std::vector<LodgenArraySource> v;
	return v;
}

//! The material key the chunk builder buckets by (lodgen.cpp, `ObjBucket & bucket = buckets[...]`).
QString materialKey( const NativeSrcShape & s )
{
	return s.tex0.toLower() + QChar( '|' ) + s.tex1.toLower() + QChar( '|' ) + s.tex7.toLower() + QChar( '|' )
		+ s.matName.toLower() + QString( "|%1|%2" ).arg( double( s.smoothness ) ).arg( double( s.specMult ) )
		+ QString( "|%1|%2|%3|%4|%5" ).arg( double( s.emitColor[0] ) ).arg( double( s.emitColor[1] ) )
			.arg( double( s.emitColor[2] ) ).arg( double( s.emitMult ) ).arg( s.ownEmit ? 1 : 0 )
		+ ( s.hasAlpha ? QStringLiteral( "|at" ) : QString() );
}

/* ---- v3, the precomputed occluders (bungo 2026-09-11 08:2x, "2 sounds good":
 *      "a few boxes per cell for buildings and hills, baked from the meshes") ----
 *
 * The rule that shapes every constant below: A BOX THAT STICKS OUT OF ITS
 * OBJECT HIDES THINGS WRONGLY, WHICH IS WORSE THAN NO OCCLUDER. So the fit is
 * deliberately timid: only a WATERTIGHT mesh (ray parity means nothing on an
 * open one), only an object big enough to be worth rejecting behind, the
 * largest all-interior voxel box, then a whole voxel shaved off every side,
 * then a hundred points inside the result tested against the mesh itself. Any
 * of those refuses and the object simply contributes no occluder, which the
 * census counts by reason. */
constexpr int NATIVE_OCC_GRID = 16;             //!< voxels an axis over the mesh AABB
constexpr float NATIVE_OCC_MIN_DIAG = 256.0f;   //!< model units at scale 1: below this, not worth a row
constexpr float NATIVE_OCC_MIN_FILL = 0.02f;    //!< the box must be this fraction of the AABB's volume
constexpr int NATIVE_OCC_PROBES = 100;          //!< the writer's own inside-the-mesh check

//! Why a mesh yielded no occluder box. Every one of these is counted and printed.
enum NativeOccRefusal
{
	NATIVE_OCC_OK = 0,
	NATIVE_OCC_NOT_WATERTIGHT,
	NATIVE_OCC_TOO_SMALL,
	NATIVE_OCC_NO_INTERIOR,
	NATIVE_OCC_TOO_THIN,
	NATIVE_OCC_PROBE_FAILED
};

/*! Crossings of the ray (origin, +X) with one triangle, Moeller-Trumbore
 *  specialised to the X axis. Returns false when the ray misses or is parallel;
 *  `tOut` is the crossing's X coordinate. */
bool rayXTri( const float o[3], const float a[3], const float b[3], const float c[3], float * tOut )
{
	float e1[3], e2[3];
	for ( int k = 0; k < 3; k++ ) {
		e1[k] = b[k] - a[k];
		e2[k] = c[k] - a[k];
	}
	// d = (1,0,0); p = d x e2 = (0*e2[2]-0*e2[1], 0*e2[0]-1*e2[2], 1*e2[1]-0*e2[0])
	const float p[3] = { 0.0f, -e2[2], e2[1] };
	const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
	if ( std::fabs( det ) < 1.0e-12f )
		return false;
	const float inv = 1.0f / det;
	float tv[3];
	for ( int k = 0; k < 3; k++ )
		tv[k] = o[k] - a[k];
	const float u = ( tv[0] * p[0] + tv[1] * p[1] + tv[2] * p[2] ) * inv;
	if ( u < 0.0f || u > 1.0f )
		return false;
	const float q[3] = { tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0] };
	const float v = ( q[0] ) * inv;      // dot(d, q) with d = (1,0,0)
	if ( v < 0.0f || u + v > 1.0f )
		return false;
	const float t = ( e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2] ) * inv;
	if ( t <= 0.0f )
		return false;
	*tOut = o[0] + t;
	return true;
}

//! Is the point inside the (watertight) triangle soup? Ray parity along +X.
bool pointInSoup( const float pt[3], const std::vector<float> & pos, const std::vector<quint32> & tris )
{
	int crossings = 0;
	for ( size_t t = 0; t + 2 < tris.size(); t += 3 ) {
		float x = 0.0f;
		if ( rayXTri( pt, &pos[size_t( tris[t] ) * 3], &pos[size_t( tris[t + 1] ) * 3],
			&pos[size_t( tris[t + 2] ) * 3], &x ) )
			crossings++;
	}
	return ( crossings & 1 ) != 0;
}

/*! Fit the largest axis-aligned box that lies INSIDE the soup, in the soup's own
 *  space. Returns the refusal reason; on NATIVE_OCC_OK, `centre` and `half`
 *  carry the box. */
NativeOccRefusal fitOccluderBox( const std::vector<float> & pos, const std::vector<quint32> & tris,
	bool watertight, float centre[3], float half[3] )
{
	if ( !watertight )
		return NATIVE_OCC_NOT_WATERTIGHT;
	if ( pos.size() < 9 || tris.size() < 9 )
		return NATIVE_OCC_TOO_SMALL;
	float mn[3] = { 3.4e38f, 3.4e38f, 3.4e38f }, mx[3] = { -3.4e38f, -3.4e38f, -3.4e38f };
	for ( size_t v = 0; v + 2 < pos.size(); v += 3 )
		for ( int k = 0; k < 3; k++ ) {
			mn[k] = std::min( mn[k], pos[v + k] );
			mx[k] = std::max( mx[k], pos[v + k] );
		}
	float ext[3], d[3];
	double aabbVol = 1.0;
	for ( int k = 0; k < 3; k++ ) {
		ext[k] = mx[k] - mn[k];
		d[k] = ext[k] / float( NATIVE_OCC_GRID );
		aabbVol *= double( ext[k] );
		if ( !( ext[k] > 0.0f ) )
			return NATIVE_OCC_TOO_SMALL;
	}
	const float diag = std::sqrt( ext[0] * ext[0] + ext[1] * ext[1] + ext[2] * ext[2] );
	if ( diag < NATIVE_OCC_MIN_DIAG )
		return NATIVE_OCC_TOO_SMALL;

	/* The interior grid: ONE ray a (y, z) row rather than one a voxel, so the
	 * cost is 256 rays a mesh and not 4,096. */
	const int G = NATIVE_OCC_GRID;
	std::vector<unsigned char> inside( size_t( G ) * G * G, 0 );
	std::vector<float> xs;
	for ( int iz = 0; iz < G; iz++ ) {
		for ( int iy = 0; iy < G; iy++ ) {
			const float o[3] = { mn[0] - std::max( 1.0f, ext[0] ),
				mn[1] + ( float( iy ) + 0.5f ) * d[1], mn[2] + ( float( iz ) + 0.5f ) * d[2] };
			xs.clear();
			for ( size_t t = 0; t + 2 < tris.size(); t += 3 ) {
				float x = 0.0f;
				if ( rayXTri( o, &pos[size_t( tris[t] ) * 3], &pos[size_t( tris[t + 1] ) * 3],
					&pos[size_t( tris[t + 2] ) * 3], &x ) )
					xs.push_back( x );
			}
			if ( xs.empty() )
				continue;
			std::sort( xs.begin(), xs.end() );
			for ( int ix = 0; ix < G; ix++ ) {
				const float cx = mn[0] + ( float( ix ) + 0.5f ) * d[0];
				const size_t before = size_t( std::lower_bound( xs.begin(), xs.end(), cx ) - xs.begin() );
				if ( before & 1 )
					inside[( size_t( iz ) * G + iy ) * G + ix] = 1;
			}
		}
	}
	// 3D prefix sums, so "is this whole sub-box interior" is four lookups a plane
	std::vector<int> pre( size_t( G + 1 ) * ( G + 1 ) * ( G + 1 ), 0 );
	auto P = [&]( int x, int y, int z ) -> int & { return pre[( size_t( z ) * ( G + 1 ) + y ) * ( G + 1 ) + x]; };
	for ( int z = 1; z <= G; z++ )
		for ( int y = 1; y <= G; y++ )
			for ( int x = 1; x <= G; x++ )
				P( x, y, z ) = inside[( size_t( z - 1 ) * G + ( y - 1 ) ) * G + ( x - 1 )]
					+ P( x - 1, y, z ) + P( x, y - 1, z ) + P( x, y, z - 1 )
					- P( x - 1, y - 1, z ) - P( x - 1, y, z - 1 ) - P( x, y - 1, z - 1 )
					+ P( x - 1, y - 1, z - 1 );
	auto boxSum = [&]( int x0, int x1, int y0, int y1, int z0, int z1 ) {
		return P( x1 + 1, y1 + 1, z1 + 1 ) - P( x0, y1 + 1, z1 + 1 ) - P( x1 + 1, y0, z1 + 1 ) - P( x1 + 1, y1 + 1, z0 )
			+ P( x0, y0, z1 + 1 ) + P( x0, y1 + 1, z0 ) + P( x1 + 1, y0, z0 ) - P( x0, y0, z0 );
	};
	int bx0 = -1, bx1 = -1, by0 = -1, by1 = -1, bz0 = -1, bz1 = -1;
	double bestVol = 0.0;
	for ( int x0 = 0; x0 < G; x0++ )
		for ( int x1 = x0; x1 < G; x1++ )
			for ( int y0 = 0; y0 < G; y0++ )
				for ( int y1 = y0; y1 < G; y1++ ) {
					const int area = ( x1 - x0 + 1 ) * ( y1 - y0 + 1 );
					int run = 0;
					for ( int z = 0; z < G; z++ ) {
						if ( boxSum( x0, x1, y0, y1, z, z ) == area ) {
							run++;
							const double vol = double( x1 - x0 + 1 ) * d[0] * double( y1 - y0 + 1 ) * d[1] * double( run ) * d[2];
							if ( vol > bestVol ) {
								bestVol = vol;
								bx0 = x0; bx1 = x1; by0 = y0; by1 = y1; bz0 = z - run + 1; bz1 = z;
							}
						} else {
							run = 0;
						}
					}
				}
	if ( bx0 < 0 )
		return NATIVE_OCC_NO_INTERIOR;

	/* Shave a WHOLE voxel off every side. The grid only says a voxel's CENTRE
	 * is interior, so the surface may be half a voxel away; a whole voxel is
	 * that plus the same again. */
	float lo[3], hi[3];
	const int i0[3] = { bx0, by0, bz0 }, i1[3] = { bx1, by1, bz1 };
	for ( int k = 0; k < 3; k++ ) {
		lo[k] = mn[k] + float( i0[k] ) * d[k] + d[k];
		hi[k] = mn[k] + float( i1[k] + 1 ) * d[k] - d[k];
		if ( !( hi[k] > lo[k] ) )
			return NATIVE_OCC_TOO_THIN;
		centre[k] = 0.5f * ( lo[k] + hi[k] );
		half[k] = 0.5f * ( hi[k] - lo[k] );
	}
	if ( 8.0 * double( half[0] ) * double( half[1] ) * double( half[2] ) < NATIVE_OCC_MIN_FILL * aabbVol )
		return NATIVE_OCC_TOO_THIN;

	/* THE WRITER'S OWN GATE, and it is the same test the harness runs: a hundred
	 * points inside the box must be inside the mesh. The sequence is a fixed
	 * additive-recurrence one, so it is the same hundred points every bake and
	 * two writes stay byte-identical. */
	for ( int i = 0; i < NATIVE_OCC_PROBES; i++ ) {
		const double a1 = 0.7548776662466927, a2 = 0.5698402909980532, a3 = 0.4331362575972949;
		const double fx = std::fmod( a1 * double( i + 1 ), 1.0 );
		const double fy = std::fmod( a2 * double( i + 1 ), 1.0 );
		const double fz = std::fmod( a3 * double( i + 1 ), 1.0 );
		const float pt[3] = { lo[0] + float( fx ) * ( hi[0] - lo[0] ),
			lo[1] + float( fy ) * ( hi[1] - lo[1] ), lo[2] + float( fz ) * ( hi[2] - lo[2] ) };
		if ( !pointInSoup( pt, pos, tris ) )
			return NATIVE_OCC_PROBE_FAILED;
	}
	return NATIVE_OCC_OK;
}

/* ---- IDENT1 (2026-09-27): the EXACT triangle-to-triangle distance, for the
 * CONTACT join. Two triangles that do not cross are nearest either between two
 * edges or between a corner and the other face (Ericson, Real-Time Collision
 * Detection 5.1.5 and 5.1.9); two that cross have an edge of one through the
 * face of the other. Doubles, because a placed Boston vertex is 1e5 u from the
 * origin and a float there resolves 0.008 u. */
inline void dsub( const double a[3], const double b[3], double o[3] ) { o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2]; }
inline double ddot( const double a[3], const double b[3] ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline double dclamp01( double v ) { return v < 0.0 ? 0.0 : ( v > 1.0 ? 1.0 : v ); }

//! Squared distance between segments p1q1 and p2q2.
double segSegDist2( const double p1[3], const double q1[3], const double p2[3], const double q2[3] )
{
	double d1[3], d2[3], r[3];
	dsub( q1, p1, d1 ); dsub( q2, p2, d2 ); dsub( p1, p2, r );
	const double a = ddot( d1, d1 ), e = ddot( d2, d2 ), f = ddot( d2, r );
	double s = 0.0, t = 0.0;
	const double EPS = 1e-12;
	if ( a <= EPS && e <= EPS ) {
		s = t = 0.0;
	} else if ( a <= EPS ) {
		s = 0.0; t = dclamp01( f / e );
	} else {
		const double c = ddot( d1, r );
		if ( e <= EPS ) {
			t = 0.0; s = dclamp01( -c / a );
		} else {
			const double b = ddot( d1, d2 ), den = a * e - b * b;
			s = ( den > EPS ) ? dclamp01( ( b * f - c * e ) / den ) : 0.0;
			t = ( b * s + f ) / e;
			if ( t < 0.0 ) { t = 0.0; s = dclamp01( -c / a ); }
			else if ( t > 1.0 ) { t = 1.0; s = dclamp01( ( b - c ) / a ); }
		}
	}
	double c1[3], c2[3], w[3];
	for ( int k = 0; k < 3; k++ ) { c1[k] = p1[k] + d1[k] * s; c2[k] = p2[k] + d2[k] * t; }
	dsub( c1, c2, w );
	return ddot( w, w );
}

//! Squared distance from p to triangle abc.
double pointTriDist2( const double p[3], const double a[3], const double b[3], const double c[3] )
{
	double ab[3], ac[3], ap[3], q[3];
	dsub( b, a, ab ); dsub( c, a, ac ); dsub( p, a, ap );
	auto out = [&]( const double x[3] ) { double w[3]; dsub( p, x, w ); return ddot( w, w ); };
	const double d1 = ddot( ab, ap ), d2 = ddot( ac, ap );
	if ( d1 <= 0.0 && d2 <= 0.0 ) return out( a );
	double bp[3]; dsub( p, b, bp );
	const double d3 = ddot( ab, bp ), d4 = ddot( ac, bp );
	if ( d3 >= 0.0 && d4 <= d3 ) return out( b );
	const double vc = d1 * d4 - d3 * d2;
	if ( vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0 ) {
		const double v = d1 / ( d1 - d3 );
		for ( int k = 0; k < 3; k++ ) q[k] = a[k] + v * ab[k];
		return out( q );
	}
	double cp[3]; dsub( p, c, cp );
	const double d5 = ddot( ab, cp ), d6 = ddot( ac, cp );
	if ( d6 >= 0.0 && d5 <= d6 ) return out( c );
	const double vb = d5 * d2 - d1 * d6;
	if ( vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0 ) {
		const double w = d2 / ( d2 - d6 );
		for ( int k = 0; k < 3; k++ ) q[k] = a[k] + w * ac[k];
		return out( q );
	}
	const double va = d3 * d6 - d5 * d4;
	if ( va <= 0.0 && ( d4 - d3 ) >= 0.0 && ( d5 - d6 ) >= 0.0 ) {
		const double w = ( d4 - d3 ) / ( ( d4 - d3 ) + ( d5 - d6 ) );
		for ( int k = 0; k < 3; k++ ) q[k] = b[k] + w * ( c[k] - b[k] );
		return out( q );
	}
	const double den = 1.0 / ( va + vb + vc );
	const double v = vb * den, w = vc * den;
	for ( int k = 0; k < 3; k++ ) q[k] = a[k] + ab[k] * v + ac[k] * w;
	return out( q );
}

//! Does segment pq pass through triangle abc (endpoints included)?
bool segThroughTri( const double p[3], const double q[3], const double a[3], const double b[3], const double c[3] )
{
	double d[3], e1[3], e2[3], h[3], sv[3], qv[3];
	dsub( q, p, d ); dsub( b, a, e1 ); dsub( c, a, e2 );
	h[0] = d[1] * e2[2] - d[2] * e2[1]; h[1] = d[2] * e2[0] - d[0] * e2[2]; h[2] = d[0] * e2[1] - d[1] * e2[0];
	const double det = ddot( e1, h );
	if ( std::fabs( det ) < 1e-12 )
		return false;           // parallel: a coplanar crossing is caught by the edge-edge distance
	const double inv = 1.0 / det;
	dsub( p, a, sv );
	const double u = ddot( sv, h ) * inv;
	if ( u < 0.0 || u > 1.0 )
		return false;
	qv[0] = sv[1] * e1[2] - sv[2] * e1[1]; qv[1] = sv[2] * e1[0] - sv[0] * e1[2]; qv[2] = sv[0] * e1[1] - sv[1] * e1[0];
	const double v = ddot( d, qv ) * inv;
	if ( v < 0.0 || u + v > 1.0 )
		return false;
	const double t = ddot( e2, qv ) * inv;
	return t >= 0.0 && t <= 1.0;
}

//! Squared distance between two triangles given as nine floats each; 0 when they cross.
double triTriDist2( const float * A, const float * B )
{
	double a[3][3], b[3][3];
	for ( int v = 0; v < 3; v++ )
		for ( int k = 0; k < 3; k++ ) { a[v][k] = A[v * 3 + k]; b[v][k] = B[v * 3 + k]; }
	for ( int e = 0; e < 3; e++ ) {
		if ( segThroughTri( a[e], a[( e + 1 ) % 3], b[0], b[1], b[2] ) )
			return 0.0;
		if ( segThroughTri( b[e], b[( e + 1 ) % 3], a[0], a[1], a[2] ) )
			return 0.0;
	}
	double best = 1e300;
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ )
			best = std::min( best, segSegDist2( a[i], a[( i + 1 ) % 3], b[j], b[( j + 1 ) % 3] ) );
	for ( int v = 0; v < 3; v++ ) {
		best = std::min( best, pointTriDist2( a[v], b[0], b[1], b[2] ) );
		best = std::min( best, pointTriDist2( b[v], a[0], a[1], a[2] ) );
	}
	return best;
}

/* ---- IDENT1 (2026-09-27): ONE OCCLUDER BOX A BUILDING.
 *
 * The box is fitted in the building's own frame (turned by `yaw` about +Z)
 * over a voxel grid of the group's placed triangles:
 *   1. SURFACE voxels: every triangle sampled at half a voxel.
 *   2. ENCLOSED voxels: a voxel with, along every direction `rays` names, a
 *      surface voxel somewhere beyond it (x/X = +/-X, y/Y = +/-Y, z/Z = up/down).
 *   3. SOLID = surface or enclosed; the largest solid box by volume
 *      (every z-slab range, the largest rectangle of their AND);
 *   4. one whole voxel shaved off every face, because a surface voxel is only
 *      partly inside.
 *   5. THE PROBE (IDENT1 resume, 2026-09-28): the voxels are coarse (16 u or
 *      more), so a box of whole voxels can still stand partly outside the
 *      walls -- 84 of 599 boxes did by more than 1 percent in the Boston box.
 *      The box is checked against the TRIANGLES the way the file's gate
 *      (tests/features/far-lod/lodi_occluder_building.py) checks it: a 9 x 9 x 9 lattice
 *      over the box, faces and corners included, and a point is inside when a
 *      ray along every named direction meets a triangle. Over half a percent
 *      outside, every face comes in by half a voxel and the box is probed
 *      again, BLD_OCC_PROBE_ROUNDS times; still out, the box is refused.
 *   6. SEAMS AND THE FILE'S ROUNDING (IDENT2, 2026-09-29): 5 of 511 boxes
 *      still poked out by more than 1 percent in the FILE, though the probe
 *      passed them here. The file rounds each placement (0.25 u steps on X/Y)
 *      and the box, and that opens hairline gaps where two pieces meet; with a
 *      symmetric box the lattice's middle plane sits exactly on the seam of
 *      stacked pieces, and every ray along it slips through. So the probe now
 *      (a) counts a hit within BLD_OCC_SEAM_U of an OPEN triangle edge (an edge
 *      no other triangle OF THE SAME PLACEMENT shares -- two stacked pieces
 *      often share the seam's exact end points, and the file's rounding still
 *      parts them) as a miss, and (b) probes TWO lattices, both of which must
 *      pass: the box exactly as the file will store it (every half-extent
 *      x 0.999, lodifile.cpp) -- the gate's own points -- and the box grown by
 *      BLD_OCC_SEAM_U on every face (a face lying on a wall is out). A grown
 *      lattice alone is NOT enough: its points are other points, and it passed
 *      a box whose top slab stood 0.5 u above three of its walls.
 *      When every symmetric shrink still fails, ONE face of the box comes in by
 *      a quarter, then a half voxel (it moves the lattice off the seam), from
 *      each shrink round in turn; the first that passes is kept and counted
 *      NUDGED; none passes, the box is refused.
 * A building whose walls do not close gets nothing: its solid is a shell one
 * voxel thick, and the shave removes it. */
enum BuildingOccResult { BLD_OCC_OK = 0, BLD_OCC_NO_SOLID, BLD_OCC_TOO_THIN, BLD_OCC_PROBE_FAILED };
static const int BLD_OCC_PROBE_GRID = 9;                // the gate's lattice, 729 points
static const double BLD_OCC_PROBE_MAX_OUT = 0.005;      // half the gate's 1 percent: room for the file's quantisation
static const int BLD_OCC_PROBE_ROUNDS = 4;
static const double BLD_OCC_SEAM_U = 0.5;               // IDENT2: twice the file's 0.25 u X/Y step

/*! The share of the box [lo, hi] (the fit's own frame) whose lattice points
 *  are NOT enclosed by the triangles `f` along every direction in needMask
 *  (bit 2 axis = +axis, bit 2 axis + 1 = -axis). The lattice's points share
 *  columns along each axis, so one pass over the triangles per column gives
 *  the nearest surface on both sides of every point in it. */
static double bldProbeLattice( const std::vector<double> & f, size_t nt, const double lo[3], const double hi[3], int needMask,
	const std::vector<unsigned char> & openEdges )
{
	const int G = BLD_OCC_PROBE_GRID;
	auto lat = [&]( int k, int i ) { return lo[k] + ( hi[k] - lo[k] ) * double( i ) / double( G - 1 ); };
	std::vector<unsigned char> ok( size_t( G ) * G * G, 1 );
	for ( int ax = 0; ax < 3; ax++ ) {
		const bool wantPos = ( needMask & ( 1 << ( 2 * ax ) ) ) != 0, wantNeg = ( needMask & ( 1 << ( 2 * ax + 1 ) ) ) != 0;
		if ( !wantPos && !wantNeg )
			continue;
		const int o1 = ( ax + 1 ) % 3, o2 = ( ax + 2 ) % 3;
		std::vector<size_t> keep;
		for ( size_t t = 0; t < nt; t++ ) {
			const double * A = &f[t * 9], * B = &f[t * 9 + 3], * C = &f[t * 9 + 6];
			const double d = ( B[o1] - A[o1] ) * ( C[o2] - A[o2] ) - ( C[o1] - A[o1] ) * ( B[o2] - A[o2] );
			if ( std::fabs( d ) <= 1e-9 )
				continue;
			if ( std::max( { A[o1], B[o1], C[o1] } ) < lo[o1] || std::min( { A[o1], B[o1], C[o1] } ) > hi[o1]
				|| std::max( { A[o2], B[o2], C[o2] } ) < lo[o2] || std::min( { A[o2], B[o2], C[o2] } ) > hi[o2] )
				continue;
			keep.push_back( t );
		}
		for ( int i1 = 0; i1 < G; i1++ )
			for ( int i2 = 0; i2 < G; i2++ ) {
				const double px = lat( o1, i1 ), py = lat( o2, i2 );
				double tMin = 1e300, tMax = -1e300;
				for ( size_t t : keep ) {
					const double * A = &f[t * 9], * B = &f[t * 9 + 3], * C = &f[t * 9 + 6];
					const double d = ( B[o1] - A[o1] ) * ( C[o2] - A[o2] ) - ( C[o1] - A[o1] ) * ( B[o2] - A[o2] );
					const double w1 = ( ( B[o1] - px ) * ( C[o2] - py ) - ( C[o1] - px ) * ( B[o2] - py ) ) / d;
					const double w2 = ( ( C[o1] - px ) * ( A[o2] - py ) - ( A[o1] - px ) * ( C[o2] - py ) ) / d;
					const double w3 = 1.0 - w1 - w2;
					if ( w1 < 0.0 || w2 < 0.0 || w3 < 0.0 )
						continue;
					// IDENT2: a hit within BLD_OCC_SEAM_U of an open edge is a miss (the file's rounding opens the seam);
					// edge 0 = AB (weight w3 = C's), 1 = BC (w1 = A's), 2 = CA (w2 = B's); distance = w * |d| / |edge|
					if ( const unsigned char oe = openEdges[t] ) {
						auto len2d = [&]( const double * P, const double * Q ) { return std::hypot( Q[o1] - P[o1], Q[o2] - P[o2] ); };
						const double ad = std::fabs( d );
						if ( ( ( oe & 1 ) && w3 * ad < BLD_OCC_SEAM_U * len2d( A, B ) )
							|| ( ( oe & 2 ) && w1 * ad < BLD_OCC_SEAM_U * len2d( B, C ) )
							|| ( ( oe & 4 ) && w2 * ad < BLD_OCC_SEAM_U * len2d( C, A ) ) )
							continue;
					}
					const double tv = w1 * A[ax] + w2 * B[ax] + w3 * C[ax];
					tMin = std::min( tMin, tv );
					tMax = std::max( tMax, tv );
				}
				for ( int ia = 0; ia < G; ia++ ) {
					const double pa = lat( ax, ia );
					int p[3];
					p[ax] = ia; p[o1] = i1; p[o2] = i2;
					if ( ( wantPos && !( tMax > pa ) ) || ( wantNeg && !( tMin < pa ) ) )
						ok[( size_t( p[2] ) * G + p[1] ) * G + p[0]] = 0;
				}
			}
	}
	size_t out = 0;
	for ( unsigned char o : ok )
		out += o ? 0 : 1;
	return double( out ) / double( ok.size() );
}

/*! IDENT2: the larger out-share of the two lattices -- the box as the file
 *  stores it (half-extents x 0.999 about the same centre) and the box grown
 *  by BLD_OCC_SEAM_U a face. */
static double bldProbeOutside( const std::vector<double> & f, size_t nt, const double lo[3], const double hi[3], int needMask,
	const std::vector<unsigned char> & openEdges )
{
	double fl[3], fh[3], gl[3], gh[3];
	for ( int k = 0; k < 3; k++ ) {
		const double c = 0.5 * ( lo[k] + hi[k] ), h = 0.5 * ( hi[k] - lo[k] );
		fl[k] = c - 0.999 * h; fh[k] = c + 0.999 * h;
		gl[k] = lo[k] - BLD_OCC_SEAM_U; gh[k] = hi[k] + BLD_OCC_SEAM_U;
	}
	const double a = bldProbeLattice( f, nt, fl, fh, needMask, openEdges );
	if ( a > BLD_OCC_PROBE_MAX_OUT )
		return a;
	return std::max( a, bldProbeLattice( f, nt, gl, gh, needMask, openEdges ) );
}

int fitBuildingBox( const std::vector<float> & tris, double yaw, const QByteArray & rays,
	float centre[3], float half[3], float rot[9], int * shrinkRounds = nullptr, int * nudged = nullptr,
	const std::vector<quint32> * triPiece = nullptr )
{
	if ( tris.size() < 9 )
		return BLD_OCC_NO_SOLID;
	const double c = std::cos( yaw ), s = std::sin( yaw );
	const double px = tris[0], py = tris[1], pz = tris[2];     // pivot, for precision
	const size_t nt = tris.size() / 9;
	std::vector<double> f( tris.size() );
	double mn[3] = { 1e300, 1e300, 1e300 }, mx[3] = { -1e300, -1e300, -1e300 };
	for ( size_t v = 0; v < nt * 3; v++ ) {
		const double x = double( tris[v * 3] ) - px, y = double( tris[v * 3 + 1] ) - py, z = double( tris[v * 3 + 2] ) - pz;
		f[v * 3] = c * x + s * y;
		f[v * 3 + 1] = -s * x + c * y;
		f[v * 3 + 2] = z;
		for ( int k = 0; k < 3; k++ ) { mn[k] = std::min( mn[k], f[v * 3 + k] ); mx[k] = std::max( mx[k], f[v * 3 + k] ); }
	}
	const double maxExt = std::max( { mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2] } );
	const double vs = std::max( maxExt / 64.0, 16.0 );
	int n[3];
	for ( int k = 0; k < 3; k++ )
		n[k] = std::max( 1, std::min( 64, int( std::ceil( ( mx[k] - mn[k] ) / vs ) ) ) );
	if ( n[0] < 3 || n[1] < 3 || n[2] < 3 )
		return BLD_OCC_TOO_THIN;
	const int NX = n[0], NY = n[1], NZ = n[2];
	auto at = [&]( int x, int y, int z ) { return ( size_t( z ) * NY + y ) * NX + x; };
	std::vector<unsigned char> surf( size_t( NX ) * NY * NZ, 0 );
	auto cellOf = [&]( double v, int k ) { return std::max( 0, std::min( n[k] - 1, int( std::floor( ( v - mn[k] ) / vs ) ) ) ); };
	for ( size_t t = 0; t < nt; t++ ) {
		const double * A = &f[t * 9], * B = &f[t * 9 + 3], * C = &f[t * 9 + 6];
		double e = 0.0;
		for ( int k = 0; k < 3; k++ )
			e = std::max( { e, std::fabs( B[k] - A[k] ), std::fabs( C[k] - A[k] ), std::fabs( C[k] - B[k] ) } );
		const int m = std::max( 1, int( std::ceil( e / ( 0.5 * vs ) ) ) );
		for ( int a = 0; a <= m; a++ )
			for ( int b = 0; b <= m - a; b++ ) {
				const double fa = double( a ) / m, fb = double( b ) / m;
				int ix[3];
				for ( int k = 0; k < 3; k++ )
					ix[k] = cellOf( A[k] + ( B[k] - A[k] ) * fa + ( C[k] - A[k] ) * fb, k );
				surf[at( ix[0], ix[1], ix[2] )] = 1;
			}
	}
	// ENCLOSED: per direction, "a surface voxel lies strictly beyond"
	std::vector<unsigned char> need( surf.size(), 0 ), got( surf.size(), 0 );
	struct Dir { char ch; int axis; int sign; };
	const Dir dirs[6] = { { 'x', 0, 1 }, { 'X', 0, -1 }, { 'y', 1, 1 }, { 'Y', 1, -1 }, { 'z', 2, 1 }, { 'Z', 2, -1 } };
	int needMask = 0;
	for ( int d = 0; d < 6; d++ )
		if ( rays.contains( dirs[d].ch ) )
			needMask |= 1 << d;
	std::vector<unsigned char> hits( surf.size(), 0 );
	for ( int d = 0; d < 6; d++ ) {
		if ( !( needMask & ( 1 << d ) ) )
			continue;
		const int ax = dirs[d].axis, sg = dirs[d].sign;
		const int o1 = ( ax + 1 ) % 3, o2 = ( ax + 2 ) % 3;
		for ( int j2 = 0; j2 < n[o2]; j2++ )
			for ( int j1 = 0; j1 < n[o1]; j1++ ) {
				bool seen = false;
				for ( int step = 0; step < n[ax]; step++ ) {
					const int i = ( sg > 0 ) ? n[ax] - 1 - step : step;
					int p[3];
					p[ax] = i; p[o1] = j1; p[o2] = j2;
					const size_t idx = at( p[0], p[1], p[2] );
					if ( seen )
						hits[idx] |= quint8( 1 << d );
					if ( surf[idx] )
						seen = true;
				}
			}
	}
	std::vector<unsigned char> solid( surf.size(), 0 );
	for ( size_t i = 0; i < surf.size(); i++ )
		solid[i] = ( surf[i] || ( needMask && ( hits[i] & needMask ) == needMask ) ) ? 1 : 0;
	// the largest solid box: every z range, the largest rectangle of the slabs' AND
	std::vector<unsigned char> andm( size_t( NX ) * NY );
	std::vector<int> hgt( NX + 1 );
	double bestVol = 0.0;
	int b0[3] = { 0, 0, 0 }, b1[3] = { -1, -1, -1 };
	for ( int z0 = 0; z0 < NZ; z0++ ) {
		for ( int y = 0; y < NY; y++ )
			for ( int x = 0; x < NX; x++ )
				andm[size_t( y ) * NX + x] = 1;
		for ( int z1 = z0; z1 < NZ; z1++ ) {
			bool any = false;
			for ( int y = 0; y < NY; y++ )
				for ( int x = 0; x < NX; x++ ) {
					unsigned char & m = andm[size_t( y ) * NX + x];
					m = m & solid[at( x, y, z1 )];
					any = any || m;
				}
			if ( !any )
				break;
			const int dz = z1 - z0 + 1;
			if ( double( NX ) * NY * dz <= bestVol )
				continue;           // cannot beat the best even if the whole slab were solid
			std::fill( hgt.begin(), hgt.end(), 0 );
			for ( int y = 0; y < NY; y++ ) {
				for ( int x = 0; x < NX; x++ )
					hgt[x] = andm[size_t( y ) * NX + x] ? hgt[x] + 1 : 0;
				// largest rectangle in the histogram hgt[0..NX-1] (stack method)
				std::vector<int> st;
				for ( int x = 0; x <= NX; x++ ) {
					const int h = ( x < NX ) ? hgt[x] : 0;
					while ( !st.empty() && hgt[st.back()] >= h ) {
						const int top = st.back();
						st.pop_back();
						const int ht = hgt[top];
						if ( ht == 0 )
							continue;
						const int left = st.empty() ? 0 : st.back() + 1;
						const int w = x - left;
						const double vol = double( w ) * ht * dz;
						if ( vol > bestVol ) {
							bestVol = vol;
							b0[0] = left; b1[0] = x - 1;
							b0[1] = y - ht + 1; b1[1] = y;
							b0[2] = z0; b1[2] = z1;
						}
					}
					if ( x < NX )
						st.push_back( x );
				}
			}
		}
	}
	if ( b1[0] < 0 )
		return BLD_OCC_NO_SOLID;
	double lo[3], hi[3];
	for ( int k = 0; k < 3; k++ ) {
		lo[k] = mn[k] + double( b0[k] + 1 ) * vs;
		hi[k] = mn[k] + double( b1[k] ) * vs;
		if ( !( hi[k] > lo[k] ) )
			return BLD_OCC_TOO_THIN;
	}
	// 6 (IDENT2). open edges: an edge (the placement it belongs to + its two end points, exactly) that no other
	// triangle OF THAT PLACEMENT uses; a seam two pieces share is open in each of them
	std::vector<unsigned char> openEdges( nt, 0 );
	{
		auto less3 = []( const float * p, const float * q ) {
			return p[0] != q[0] ? p[0] < q[0] : p[1] != q[1] ? p[1] < q[1] : p[2] < q[2]; };
		std::vector<std::pair<std::array<float, 7>, quint32>> ed;      // ((piece, P, Q), tri * 4 + edge)
		ed.reserve( nt * 3 );
		for ( size_t t = 0; t < nt; t++ )
			for ( int e = 0; e < 3; e++ ) {
				const float * P = &tris[t * 9 + e * 3], * Q = &tris[t * 9 + ( ( e + 1 ) % 3 ) * 3];
				if ( less3( Q, P ) )
					std::swap( P, Q );
				const float pc = ( triPiece && t < triPiece->size() ) ? float( ( *triPiece )[t] ) : 0.0f;
				ed.push_back( { { { pc, P[0], P[1], P[2], Q[0], Q[1], Q[2] } }, quint32( t * 4 + e ) } );
			}
		std::sort( ed.begin(), ed.end(), []( const std::pair<std::array<float, 7>, quint32> & x,
			const std::pair<std::array<float, 7>, quint32> & y ) { return x.first < y.first; } );
		for ( size_t i = 0; i < ed.size(); ) {
			size_t j = i + 1;
			while ( j < ed.size() && ed[j].first == ed[i].first )
				j++;
			if ( j - i == 1 )
				openEdges[ed[i].second / 4] |= (unsigned char)( 1u << ( ed[i].second % 4 ) );
			i = j;
		}
	}
	// 5. the probe against the triangles; shrink by half a voxel a face; then (IDENT2) one face in; or refuse
	{
		std::vector<std::array<double, 6>> rounds;     // the box at every symmetric round
		int round = 0;
		bool pass = false;
		for ( ;; ) {
			rounds.push_back( { { lo[0], lo[1], lo[2], hi[0], hi[1], hi[2] } } );
			if ( bldProbeOutside( f, nt, lo, hi, needMask, openEdges ) <= BLD_OCC_PROBE_MAX_OUT ) { pass = true; break; }
			if ( ++round > BLD_OCC_PROBE_ROUNDS )
				break;
			for ( int k = 0; k < 3; k++ )
				if ( hi[k] - lo[k] - vs >= 16.0 ) {     // never thinner than the voxel floor
					lo[k] += 0.5 * vs;
					hi[k] -= 0.5 * vs;
				}
		}
		if ( !pass ) {
			// one face in by a quarter, then a half voxel, from the largest box first; z (the stacking axis) first
			static const int axOrder[3] = { 2, 0, 1 };
			static const double fracs[2] = { 0.25, 0.5 };
			for ( size_t r = 0; r < rounds.size() && !pass; r++ )
				for ( int fi = 0; fi < 2 && !pass; fi++ )
					for ( int ai = 0; ai < 3 && !pass; ai++ )
						for ( int side = 0; side < 2 && !pass; side++ ) {
							const int k = axOrder[ai];
							const double step = fracs[fi] * vs;
							double l2[3] = { rounds[r][0], rounds[r][1], rounds[r][2] };
							double h2[3] = { rounds[r][3], rounds[r][4], rounds[r][5] };
							if ( h2[k] - l2[k] - step < 16.0 )
								continue;
							if ( side )
								h2[k] -= step;
							else
								l2[k] += step;
							if ( bldProbeOutside( f, nt, l2, h2, needMask, openEdges ) <= BLD_OCC_PROBE_MAX_OUT ) {
								pass = true;
								round = int( r );
								for ( int q = 0; q < 3; q++ ) { lo[q] = l2[q]; hi[q] = h2[q]; }
								if ( nudged )
									*nudged = 1;
							}
						}
		}
		if ( !pass )
			return BLD_OCC_PROBE_FAILED;
		if ( shrinkRounds )
			*shrinkRounds = round;
	}
	const double cu = 0.5 * ( lo[0] + hi[0] ), cv = 0.5 * ( lo[1] + hi[1] ), cw = 0.5 * ( lo[2] + hi[2] );
	centre[0] = float( px + c * cu - s * cv );
	centre[1] = float( py + s * cu + c * cv );
	centre[2] = float( pz + cw );
	for ( int k = 0; k < 3; k++ )
		half[k] = float( 0.5 * ( hi[k] - lo[k] ) );
	const float R[9] = { float( c ), float( -s ), 0.0f, float( s ), float( c ), 0.0f, 0.0f, 0.0f, 1.0f };
	std::memcpy( rot, R, sizeof( R ) );
	return BLD_OCC_OK;
}

bool shapeEmits( const NativeSrcShape & s )
{
	return s.ownEmit && ( s.emitColor[0] > 0.0f || s.emitColor[1] > 0.0f || s.emitColor[2] > 0.0f );
}

/*! THE OBJECT CENSUS AND ITS HASH, in one place because `--native-verify`
 *  re-runs it against the plugin. The hash law, stated exactly (docs 5, 8):
 *  FNV-1a 64 over, in ascending cell order and then the persistent cell,
 *  (REFR formId, base formId, DATA position, DATA rotation, XSCL, a flag byte
 *  of initially-disabled | deleted) for EVERY reference the walk reads; then,
 *  over the LOD-bearing bases in ascending formId order, (base formId, the
 *  four MNAM slot paths case-folded); then, over the SCOL bases in ascending
 *  formId order, (SCOL formId, each part's base formId, each placement's
 *  position, rotation and scale). Nothing else -- the LOAD ORDER is a separate
 *  u64 beside it (EsmWorld::loadOrderHash). */
/*! Lane SWAP1: THE EFFECTIVE MATERIAL SWAP of one placement, one rule for the
 *  census walk and for the instance writer. `xmsp` is the REFR's own XMSP,
 *  `nameBase` the REFR's NAME (the SCOL for a SCOL part), `partBase` the part's
 *  own base (0 when the placement is not a SCOL part). First nonzero wins:
 *    1. the REFR's XMSP;
 *    2. the MODS of the REFR's base (for a SCOL part: the SCOL's MODS);
 *    3. a SCOL part only: the MODS of the part's own base.
 *  `clause` receives 1..3, or 0 when there is no swap. */
quint32 nativeEffectiveSwap( const EsmWorld & world, quint32 xmsp, quint32 nameBase, quint32 partBase, int * clause )
{
	int c = 0;
	quint32 w = 0;
	if ( xmsp ) {
		c = 1; w = xmsp;
	} else if ( nameBase && world.lodBase( nameBase ).materialSwap ) {
		c = 2; w = world.lodBase( nameBase ).materialSwap;
	} else if ( partBase && partBase != nameBase && world.lodBase( partBase ).materialSwap ) {
		c = 3; w = world.lodBase( partBase ).materialSwap;
	}
	if ( clause )
		*clause = c;
	return w;
}

/*! Lane SWAP1: the (LOD base, effective MSWP) pairs the census walk met, the
 *  set the library builds its variant rows from. Pure function of the plugins,
 *  like the base census itself, so a reused library and a fresh one agree. */
typedef std::set<std::pair<quint32, quint32>> NativeSwapPairs;

bool nativeObjectCensus( const EsmWorld & world, std::vector<quint32> * baseIdsOut,
	quint64 * objHashOut, quint64 * censusRefsOut, QString * error, NativeSwapPairs * swapPairsOut = nullptr )
{
	auto fail = [&]( const QString & m ) {
		if ( error )
			*error = QStringLiteral( "native: " ) + m;
		return false;
	};
	int minX, minY, maxX, maxY;
	world.cellBounds( minX, minY, maxX, maxY );
	QSet<quint32> baseSet;
	QSet<quint32> scolSeen;
	quint64 objHash = Q_UINT64_C( 0xCBF29CE484222325 );
	quint64 censusRefs = 0;
	NativeSwapPairs swapPairs;
	std::set<quint32> swapForms;         //!< SWAP1: every nonzero MSWP the hashed data names
	auto takeRef = [&]( const EsmRefr & r ) {
		objHash = fnv( objHash, r.formID );
		objHash = fnv( objHash, r.base );
		objHash = lodoFnv1a64( r.pos, sizeof( r.pos ), objHash );
		objHash = lodoFnv1a64( r.rot, sizeof( r.rot ), objHash );
		objHash = fnv( objHash, r.scale );
		const quint8 fl = quint8( ( r.initiallyDisabled ? 1 : 0 ) | ( r.deleted ? 2 : 0 ) );
		objHash = fnv( objHash, fl );
		/* SWAP1: the REFR's XMSP joins the hash ONLY when it is set AND the
		 * reference can reach the library (enabled, not deleted, a SCOL or a
		 * LOD-bearing base), so a worldspace whose swaps never touch a LOD
		 * placement keeps the hash it had before v6. */
		const bool reachesLibrary = !r.initiallyDisabled && !r.deleted && r.base
			&& ( std::memcmp( &r.baseType, "SCOL", 4 ) == 0 || world.lodBase( r.base ).hasLod );
		if ( r.materialSwap && reachesLibrary ) {
			objHash = fnv( objHash, quint32( 0x50534D58U ) );    // 'XMSP'
			objHash = fnv( objHash, r.materialSwap );
			swapForms.insert( r.materialSwap );
		}
		if ( r.initiallyDisabled || r.deleted || !r.base )
			return;
		censusRefs++;
		if ( std::memcmp( &r.baseType, "SCOL", 4 ) == 0 ) {
			for ( const EsmScolPart & part : world.scolParts( r.base ) )
				if ( world.lodBase( part.base ).hasLod ) {
					baseSet.insert( part.base );
					if ( const quint32 w = nativeEffectiveSwap( world, r.materialSwap, r.base, part.base, nullptr ) )
						swapPairs.insert( std::make_pair( part.base, w ) );
				}
			scolSeen.insert( r.base );
		} else if ( world.lodBase( r.base ).hasLod ) {
			baseSet.insert( r.base );
			if ( const quint32 w = nativeEffectiveSwap( world, r.materialSwap, r.base, 0, nullptr ) )
				swapPairs.insert( std::make_pair( r.base, w ) );
		}
	};
	for ( int cy = minY; cy <= maxY; cy++ )
		for ( int cx = minX; cx <= maxX; cx++ )
			if ( world.hasCell( cx, cy ) )
				for ( const EsmRefr & r : world.refrs( cx, cy ) )
					takeRef( r );
	for ( const EsmRefr & r : world.persistentRefrsIn( float( minX ) * 4096.0f, float( minY ) * 4096.0f,
		float( maxX + 1 ) * 4096.0f, float( maxY + 1 ) * 4096.0f ) )
		takeRef( r );
	std::vector<quint32> baseIds( baseSet.begin(), baseSet.end() );
	std::sort( baseIds.begin(), baseIds.end() );
	if ( baseIds.size() > size_t( LODI_BASE_MAX ) + 1 )
		return fail( QString( "the worldspace census names %1 LOD-bearing bases; the u16 baseId holds 65,536 (the last is 0x%2)" )
			.arg( baseIds.size() ).arg( baseIds.back(), 8, 16, QChar( '0' ) ) );
	for ( quint32 b : baseIds ) {
		const EsmLodBase & lb = world.lodBase( b );
		objHash = fnv( objHash, b );
		for ( int k = 0; k < 4; k++ )
			objHash = fnvStr( objHash, foldPath( lb.models[k] ) );
		if ( lb.materialSwap ) {         // SWAP1: only when set (see XMSP above)
			objHash = fnv( objHash, quint32( 0x53444F4DU ) );    // 'MODS'
			objHash = fnv( objHash, lb.materialSwap );
			swapForms.insert( lb.materialSwap );
		}
	}
	std::vector<quint32> scols( scolSeen.begin(), scolSeen.end() );
	std::sort( scols.begin(), scols.end() );
	for ( quint32 sc : scols ) {
		objHash = fnv( objHash, sc );
		if ( const quint32 w = world.lodBase( sc ).materialSwap ) {     // SWAP1: the SCOL's MODS, only when set
			objHash = fnv( objHash, quint32( 0x53444F4DU ) );
			objHash = fnv( objHash, w );
			swapForms.insert( w );
		}
		for ( const EsmScolPart & part : world.scolParts( sc ) ) {
			objHash = fnv( objHash, part.base );
			for ( const EsmScolPlacement & pl : part.placements ) {
				objHash = lodoFnv1a64( pl.pos, sizeof( pl.pos ), objHash );
				objHash = lodoFnv1a64( pl.rot, sizeof( pl.rot ), objHash );
				objHash = fnv( objHash, pl.scale );
			}
		}
	}
	/* SWAP1: the swap records themselves, ascending, only when any is named:
	 * an edited MSWP moves the hash, so a reused library cannot keep a stale
	 * colourway. Part MODS reached only through clause 3 are named here too. */
	for ( const auto & pr : swapPairs )
		swapForms.insert( pr.second );
	for ( quint32 w : swapForms ) {
		const EsmMaterialSwap & m = world.materialSwap( w );
		objHash = fnv( objHash, w );
		objHash = fnv( objHash, quint32( m.exists ? m.rows.size() : 0xFFFFFFFFU ) );
		for ( const EsmMaterialSubst & row : m.rows ) {
			objHash = fnvStr( objHash, foldPath( row.original ) );
			objHash = fnvStr( objHash, foldPath( row.replacement ) );
			objHash = fnv( objHash, row.hasColorRemap ? row.colorRemap : -1.0f );
		}
	}
	if ( swapPairsOut )
		*swapPairsOut = swapPairs;
	if ( baseIdsOut )
		*baseIdsOut = baseIds;
	if ( objHashOut )
		*objHashOut = objHash;
	if ( censusRefsOut )
		*censusRefsOut = censusRefs;
	return true;
}

} // namespace

const std::vector<LodgenArraySource> & lodgenNativeArraySources()
{
	return nativeArraySources();
}

/* ---------------------------------------------------------------- arming */

void lodgenNativeBegin( const EsmWorld * world, const QString & outDir, NativeModelLoader loader, void * user,
	const QString & meshReportPath, bool buildLadder, bool buildOccluders )
{
	State & s = st();
	s = State();
	s.active = world != nullptr && loader != nullptr;
	s.world = world;
	s.outDir = outDir;
	s.loader = loader;
	s.user = user;
	s.meshReport = meshReportPath;
	s.ladder = buildLadder;
	s.occluders = buildOccluders;
	const NativeLadderOptions & o = ladderOpts();
	s.libraryNear = o.libraryNear;
	s.proxyFallback = o.proxyFallback;
	s.ladderFoliage = o.ladderFoliage;
	s.silhouetteMin = o.silhouetteMin;
	s.placementAo = o.placementAo;
	s.vertexAo = o.vertexAo;
	s.lodiV7 = o.lodiV7;
	s.scrappable = o.scrappable;
	s.patchCharts = o.patchCharts;
	s.identityJoinLegacy = o.identityJoinLegacy;
	s.identityJoinGap = o.identityJoinGap;
	s.identityJoinContact = o.identityJoinContact && !o.identityJoinLegacy;
	s.occluderBuilding = o.occluderBuilding;
	s.objectBased = o.objectBased;
	s.hlodPlanPath = o.hlodPlanPath;
}

void lodgenNativeLadderOptions( bool libraryNear, bool ladderFoliage, float silhouetteMin, bool placementAo )
{
	NativeLadderOptions & o = ladderOpts();
	o.libraryNear = libraryNear;
	o.ladderFoliage = ladderFoliage;
	o.silhouetteMin = silhouetteMin;
	o.placementAo = placementAo;
}

void lodgenNativeProxyFallback( bool enabled )
{
	ladderOpts().proxyFallback = enabled;
}

void lodgenNativeMegabuffer( bool enabled )
{
	ladderOpts().megabuffer = enabled;
}

void lodgenNativeVertexAoOption( bool on )
{
	ladderOpts().vertexAo = on;
}

void lodgenNativeLodiV7Option( bool on )
{
	ladderOpts().lodiV7 = on;
}

/*! v9 (lane HORIZON3, kept by lane HORIZONOUT): the workshop-scrappable bit.
 *  OFF by default, and off is the exact way back -- no bit is written and the
 *  `.lodi` stays at version 7, byte for byte.
 *
 *  It ships OFF because it has not been flown. bungo's standing rule of
 *  2026-09-17 is that an owed ruling never ships as a default. */
void lodgenNativeScrappableOption( bool scrappable )
{
	ladderOpts().scrappable = scrappable;
}

/*! LOD PRTP step 1 (lane LODP1, 2026-10-15): the `.lodo` v8 CHART STREAM,
 *  one byte a cluster triangle naming the patch chart it belongs to
 *  (src/features/far-lod/lodpplace.h). OFF by default and off is the exact way back: no
 *  stream, the `.lodo` stays v6/v7 byte for byte. */
void lodgenNativePatchChartsOption( bool on )
{
	ladderOpts().patchCharts = on;
}

void lodgenNativeIdentityJoinOption( bool legacy, float gapWorld )
{
	ladderOpts().identityJoinLegacy = legacy;
	if ( gapWorld > 0.0f )
		ladderOpts().identityJoinGap = gapWorld;
}

void lodgenNativeIdentityContactOption( bool contact, bool occluderBuilding )
{
	ladderOpts().identityJoinContact = contact;
	ladderOpts().occluderBuilding = occluderBuilding;
}

void lodgenNativeObjectBasedOption( bool objectBased )
{
	ladderOpts().objectBased = objectBased;
}

void lodgenNativeHlodPlanOption( const QString & jsonPath )
{
	ladderOpts().hlodPlanPath = jsonPath;
}

bool lodgenNativeActive()
{
	return st().active;
}

/* THE LIBRARY-REUSE OFFER (lane PERF1, step 5). The `--incremental` driver
 * offers; `lodgenNativeWrite` decides and CONSUMES, so one arming buys one
 * write and a second write in the same process rebuilds rather than inheriting
 * a stale yes. A function-local static, like `st()` and `ladderOpts()` above
 * it, because the decision reads it from a translation unit whose statics are
 * all spelled that way. No file, no format field, no default moved: a full bake
 * never arms it and behaves exactly as it did. */
static NativeReuseOffer & reuseOffer()
{
	static NativeReuseOffer o;
	return o;
}

void lodgenNativeOfferLibraryReuse( const NativeReuseOffer & offer )
{
	reuseOffer() = offer;
}

/* THE CARD LINK (lane CARDLINK1, 2026-09-24). The contract, in full, is docs
 * LODGEN_NATIVE_LODO_LODI.md 4.13; the code below is its only implementation.
 *
 *   1. The chunks' manifests are read: the header gives (dim, chunk X, chunk
 *      Y), the rows give index -> base, and a `C` line with TWELVE tokens is
 *      one the card-arrays pass linked (`... <array .lodm> <layer>`); ten
 *      tokens is a card that is in no array.
 *   2. The arrays are the DISTINCT array `.lodm` files those lines name -- not
 *      a directory listing, so a stale array left in the folder by an older
 *      bake is never linked. A set's index is its rank in ascending order of
 *      the lower-cased file name's UTF-8 bytes; at most 32 sets (the 5 high
 *      bits of `cardLayer`), at most 2048 layers a set (the low 11).
 *   3. cardCorpusHash = FNV-1a 64 from the offset basis over, for each set in
 *      that order, its five files in the order .lodm, colour, normal, mask,
 *      emissive: the lower-cased file name's UTF-8 bytes, the file size as a
 *      little-endian u64, then every byte of the file. A set that names no
 *      emissive sheet (black everywhere, lane TIDY1) hashes the first four.
 *      A lodm 3 set of BOTH families (LODMNAME1) then hashes the pbr colour,
 *      mask and (when named) emissive; the first family is legacy.
 *   4. Every layer's `id` is the base's formID in 8 hex digits; a base in two
 *      layers is refused, and so is a `C` line whose (array, layer) is not
 *      the layer its base's id names. */
bool lodgenNativeLinkCards( const QStringList & btoPaths, const QString & cardArrayBase, QString * error )
{
	State & s = st();
	auto fail = [&]( const QString & m ) {
		if ( error )
			*error = QStringLiteral( "native card link: " ) + m;
		return false;
	};
	if ( !s.active )
		return fail( QStringLiteral( "the emitter is not armed" ) );
	s.cardsLinked = false;
	s.cardHash = 0;
	s.cardArrays = s.cardLayers = 0;
	s.cardLines = s.cardLinesLinked = 0;
	s.cardLayerOf.clear();
	s.cardRadiusOf.clear();
	s.cardPlaced.clear();
	auto lastComponent = []( QString p ) {
		p.replace( QChar( 92 ), QChar( '/' ) );
		return p.mid( p.lastIndexOf( QChar( '/' ) ) + 1 );
	};
	const QFileInfo baseInfo( cardArrayBase );
	const QDir dir = baseInfo.absoluteDir();
	const QString stemLower = baseInfo.fileName().toLower() + QChar( '.' );

	// 1. the manifests
	struct CLine { int cx, cy, dim, idx; quint32 base; QString arrayLower; int layer; QString where; };
	std::vector<CLine> lines;
	QMap<QByteArray, QString> arrayNames;    // lower-case UTF-8 name -> the name as the line spells it
	for ( const QString & bto : btoPaths ) {
		const QString mpath = bto + QStringLiteral( ".manifest.txt" );
		QFile mf( mpath );
		if ( !mf.open( QIODevice::ReadOnly | QIODevice::Text ) )
			return fail( QString( "%1: no manifest beside the chunk" ).arg( mpath ) );
		const QString mname = QFileInfo( mpath ).fileName();
		int dim = -1, cx = 0, cy = 0;
		bool header = false;
		QHash<int, quint32> baseOfRow;
		std::vector<CLine> mine;
		while ( !mf.atEnd() ) {
			const QString line = QString::fromUtf8( mf.readLine() ).trimmed();
			if ( line.isEmpty() )
				continue;
			const QStringList t = line.split( QChar( ' ' ), Qt::SkipEmptyParts );
			if ( line.startsWith( QLatin1String( "# lodgen manifest" ) ) ) {
				for ( int i = 0; i + 1 < t.size(); i++ ) {
					if ( t[i] == QLatin1String( "dim" ) )
						dim = t[i + 1].toInt();
					if ( t[i] == QLatin1String( "chunk" ) && i + 2 < t.size() ) {
						cx = t[i + 1].toInt();
						cy = t[i + 2].toInt();
						header = true;
					}
				}
				continue;
			}
			if ( line.startsWith( QChar( '#' ) ) )
				continue;
			if ( t[0] == QLatin1String( "C" ) ) {
				s.cardLines++;
				if ( t.size() == 10 )
					continue;         // a card in no array: nothing to link
				if ( t.size() != 12 )
					return fail( QString( "%1: a C line with %2 tokens (10 or 12 expected): %3" )
						.arg( mname ).arg( t.size() ).arg( line ) );
				CLine c;
				c.idx = t[1].toInt();
				c.base = 0;
				const QString an = lastComponent( t[10] );
				c.arrayLower = an.toLower();
				arrayNames.insert( c.arrayLower.toUtf8(), an );
				bool ok = false;
				c.layer = t[11].toInt( &ok );
				if ( !ok || c.layer < 0 )
					return fail( QString( "%1: C line for row %2 names layer '%3'" ).arg( mname ).arg( t[1] ).arg( t[11] ) );
				c.where = mname;
				mine.push_back( c );
				continue;
			}
			bool ok = false;
			const int idx = t[0].toInt( &ok );
			if ( ok && t.size() >= 2 )
				baseOfRow.insert( idx, t[1].toUInt( nullptr, 16 ) );
		}
		if ( !header || dim < 0 )
			return fail( QString( "%1: no '# lodgen manifest' header naming dim and chunk" ).arg( mname ) );
		for ( CLine & c : mine ) {
			auto b = baseOfRow.constFind( c.idx );
			if ( b == baseOfRow.constEnd() )
				return fail( QString( "%1: C line for row %2, which the manifest has no row for" ).arg( mname ).arg( c.idx ) );
			c.base = b.value();
			c.cx = cx; c.cy = cy; c.dim = dim;
			lines.push_back( c );
		}
	}
	if ( arrayNames.isEmpty() )
		return true;          // no C line names an array: nothing linked, the bake writes no card

	// 2 + 3. the arrays, in the documented order, hashed
	if ( arrayNames.size() > 32 )
		return fail( QString( "%1 card arrays; cardLayer's 5 set bits hold 32" ).arg( arrayNames.size() ) );
	quint64 h = Q_UINT64_C( 0xCBF29CE484222325 );
	auto hashFile = [&]( const QString & name, QString * why ) -> bool {
		QFile f( dir.filePath( name ) );
		if ( !f.open( QIODevice::ReadOnly ) ) {
			*why = QString( "%1 is not on disk beside the array base %2" ).arg( name ).arg( dir.absolutePath() );
			return false;
		}
		const QByteArray bytes = f.readAll();
		const QByteArray lower = name.toLower().toUtf8();
		h = lodoFnv1a64( lower.constData(), size_t( lower.size() ), h );
		const quint64 n = quint64( bytes.size() );
		unsigned char le[8];
		for ( int i = 0; i < 8; i++ )
			le[i] = static_cast<unsigned char>( ( n >> ( 8 * i ) ) & 0xFF );
		h = lodoFnv1a64( le, 8, h );
		h = lodoFnv1a64( bytes.constData(), size_t( bytes.size() ), h );
		return true;
	};
	QHash<QString, int> setOf;     // lower-case array name -> set index
	int set = 0;
	for ( auto it = arrayNames.constBegin(); it != arrayNames.constEnd(); ++it, ++set ) {
		const QString name = it.value();
		if ( !name.toLower().startsWith( stemLower ) )
			return fail( QString( "a C line names %1, which is not an array of %2" ).arg( name ).arg( cardArrayBase ) );
		QFile lf( dir.filePath( name ) );
		if ( !lf.open( QIODevice::ReadOnly ) )
			return fail( QString( "%1 is not on disk beside the array base %2" ).arg( name ).arg( dir.absolutePath() ) );
		const LodmMaterial m = lodmParse( lf.readAll() );
		lf.close();
		if ( !m.ok || m.kind != QLatin1String( "cardArray" ) )
			return fail( QString( "%1 does not parse as a cardArray .lodm (kind '%2')" ).arg( name ).arg( m.kind ) );
		QString why;
		if ( !hashFile( name, &why ) )
			return fail( why );
		/* A lodm 3 set holding both families hashes the second family's colour,
		 * mask and emissive after the first's four, so a one-family set hashes
		 * exactly the files and order it always did (lane LODMNAME1). */
		const bool second = m.mixed;
		const QString sheets[7] = { m.color, m.normal, m.mask, m.emissive,
			second ? m.fam[1].color : QString(), second ? m.fam[1].mask : QString(),
			second ? m.fam[1].emissive : QString() };
		static const char * const sheetRole[7] = { "colour", "normal", "mask", "emissive",
			"pbr colour", "pbr mask", "pbr emissive" };
		for ( int k = 0; k < ( second ? 7 : 4 ); k++ ) {
			/* A set whose emissive is black on every layer names no emissive
			 * sheet (lane TIDY1, 2026-09-27; vanilla LOD has no glow source):
			 * it hashes four files, not five. Colour, normal and mask stay
			 * required. */
			if ( ( k == 3 || k == 6 ) && sheets[k].isEmpty() )
				continue;
			if ( sheets[k].isEmpty() )
				return fail( QString( "%1 names no %2 sheet" ).arg( name ).arg( QLatin1String( sheetRole[k] ) ) );
			if ( !hashFile( lastComponent( sheets[k] ), &why ) )
				return fail( why );
		}
		const QJsonArray layers = m.root.value( QStringLiteral( "array" ) ).toObject()
			.value( QStringLiteral( "layers" ) ).toArray();
		if ( layers.isEmpty() )
			return fail( QString( "%1 has no layers" ).arg( name ) );
		if ( layers.size() > int( LODO_LAYER_CAP ) )
			return fail( QString( "%1 has %2 layers; cardLayer's 11 layer bits hold %3" )
				.arg( name ).arg( layers.size() ).arg( LODO_LAYER_CAP ) );
		for ( int li = 0; li < layers.size(); li++ ) {
			const QJsonObject o = layers[li].toObject();
			const QString id = o.value( QStringLiteral( "id" ) ).toString();
			bool ok = false;
			const quint32 form = id.toUInt( &ok, 16 );
			if ( id.size() != 8 || !ok )
				return fail( QString( "%1 layer %2: id '%3' is not a formID in 8 hex digits" ).arg( name ).arg( li ).arg( id ) );
			const quint16 packed = quint16( ( set << 11 ) | li );
			if ( packed == LODO_NO_CARD )
				return fail( QString( "%1 layer %2 packs to 0xFFFF, the no-card value" ).arg( name ).arg( li ) );
			if ( s.cardLayerOf.contains( form ) )
				return fail( QString( "base 0x%1 has a layer in two places (0x%2 and 0x%3)" )
					.arg( form, 8, 16, QChar( '0' ) ).arg( s.cardLayerOf.value( form ), 4, 16, QChar( '0' ) )
					.arg( packed, 4, 16, QChar( '0' ) ) );
			s.cardLayerOf.insert( form, packed );
			const QJsonArray half = o.value( QStringLiteral( "half" ) ).toArray();
			const QJsonArray ctr = o.value( QStringLiteral( "center" ) ).toArray();
			const double hw = half.size() > 0 ? half[0].toDouble() : 0.0, hh = half.size() > 1 ? half[1].toDouble() : 0.0;
			double c2 = 0.0;
			for ( int k = 0; k < 3 && k < ctr.size(); k++ )
				c2 += ctr[k].toDouble() * ctr[k].toDouble();
			s.cardRadiusOf.insert( form, float( std::sqrt( c2 ) + std::sqrt( 2.0 * hw * hw + hh * hh ) ) );
		}
		s.cardLayers += int( layers.size() );
		setOf.insert( QString::fromUtf8( it.key() ), set );
	}

	// 4. every linked C line agrees with the layer its base's id names
	for ( const CLine & c : lines ) {
		const int cs = setOf.value( c.arrayLower, -1 );
		const quint16 want = quint16( ( cs << 11 ) | c.layer );
		auto got = s.cardLayerOf.constFind( c.base );
		if ( cs < 0 || got == s.cardLayerOf.constEnd() || got.value() != want )
			return fail( QString( "%1: row %2 (base 0x%3) stands on layer %4 of %5, but that array's layer "
				"%4 is not this base's card" ).arg( c.where ).arg( c.idx ).arg( c.base, 8, 16, QChar( '0' ) )
				.arg( c.layer ).arg( c.arrayLower ) );
		s.cardPlaced.insert( std::make_tuple( c.cx, c.cy, c.dim, c.idx ) );
		s.cardLinesLinked++;
	}
	s.cardArrays = int( arrayNames.size() );
	s.cardHash = h;
	s.cardsLinked = true;
	return true;
}

void lodgenNativeEnd()
{
	st() = State();
}

void lodgenNativeSetAggregate( const LodgenAggOptions & opts,
	const QHash<quint32, LodgenAggCard> & cards )
{
	State & s = st();
	s.aggArmed = true;
	s.aggOpts = opts;
	s.aggCards = cards;
	s.aggSets.clear();
	s.aggStats = LodgenAggStats();
}

const QVector<LodgenAggSet> & lodgenNativeAggregateSets()
{
	return st().aggSets;
}

const LodgenAggStats & lodgenNativeAggregateStats()
{
	return st().aggStats;
}

/* ------------------------------------------------------------- journals */

/*! One recorded call. `lighting` says which of the two it was; the placement
 *  and the six lighting arguments ride together because a journal holds both
 *  kinds IN ONE SEQUENCE -- the order between them is exactly what has to
 *  survive the fan-out. */
enum LodgenNativeEventKind { LNE_PLACEMENT = 0, LNE_LIGHTING = 1, LNE_PLACEMENT_AO = 2 };

struct LodgenNativeJournalEvent
{
	int kind = LNE_PLACEMENT;
	NativePlacement p;
	int chunkX = 0, chunkY = 0, dim = 0, objectIndex = 0;
	float ao = 0.0f, sky = 0.0f, ground = 0.0f;
};

struct LodgenNativeJournal
{
	std::vector<LodgenNativeJournalEvent> events;
};

namespace
{
thread_local LodgenNativeJournal * tlsJournal = nullptr;
}

LodgenNativeJournal * lodgenNativeJournalBegin()
{
	if ( !st().active )
		return nullptr;
	tlsJournal = new LodgenNativeJournal;
	return tlsJournal;
}

void lodgenNativeJournalEnd()
{
	tlsJournal = nullptr;
}

int lodgenNativeJournalSize( const LodgenNativeJournal * j )
{
	return j ? int( j->events.size() ) : 0;
}

void lodgenNativeJournalDestroy( LodgenNativeJournal * j )
{
	delete j;
}

// lane BAKESPEED1: the raw events, bit for bit, for the chunk resume ledger
QByteArray lodgenNativeJournalSave( const LodgenNativeJournal * j )
{
	QByteArray b;
	if ( !j )
		return b;
	QDataStream s( &b, QIODevice::WriteOnly );
	s.setFloatingPointPrecision( QDataStream::SinglePrecision );
	s << quint64( j->events.size() );
	for ( const LodgenNativeJournalEvent & e : j->events ) {
		s << qint8( e.kind );
		if ( e.kind == LNE_PLACEMENT ) {
			const NativePlacement & p = e.p;
			s << p.baseForm << p.refForm << qint32( p.scolPart );
			for ( float v : p.pos )
				s << v;
			for ( float v : p.rot )
				s << v;
			s << p.scale << qint32( p.slot ) << p.model << p.isTree << p.mirrorU << p.treeHash << p.hasAlpha
			  << p.emits << qint32( p.objectIndex ) << qint32( p.chunkX ) << qint32( p.chunkY ) << qint32( p.dim );
		} else {
			s << qint32( e.chunkX ) << qint32( e.chunkY ) << qint32( e.dim ) << qint32( e.objectIndex ) << e.ao;
			if ( e.kind == LNE_LIGHTING )
				s << e.sky << e.ground;
		}
	}
	return b;
}

LodgenNativeJournal * lodgenNativeJournalLoad( const QByteArray & bytes )
{
	QDataStream s( bytes );
	s.setFloatingPointPrecision( QDataStream::SinglePrecision );
	quint64 n = 0;
	s >> n;
	if ( s.status() != QDataStream::Ok || n > quint64( bytes.size() ) )
		return nullptr;
	auto * j = new LodgenNativeJournal;
	j->events.resize( size_t( n ) );
	for ( LodgenNativeJournalEvent & e : j->events ) {
		qint8 kind = 0;
		qint32 a = 0, b = 0, c = 0, d = 0;
		s >> kind;
		e.kind = kind;
		if ( kind == LNE_PLACEMENT ) {
			NativePlacement & p = e.p;
			s >> p.baseForm >> p.refForm >> a;
			p.scolPart = a;
			for ( float & v : p.pos )
				s >> v;
			for ( float & v : p.rot )
				s >> v;
			s >> p.scale >> a >> p.model >> p.isTree >> p.mirrorU >> p.treeHash >> p.hasAlpha >> p.emits;
			p.slot = a;
			s >> a >> b >> c >> d;
			p.objectIndex = a; p.chunkX = b; p.chunkY = c; p.dim = d;
		} else {
			s >> a >> b >> c >> d >> e.ao;
			e.chunkX = a; e.chunkY = b; e.dim = c; e.objectIndex = d;
			if ( kind == LNE_LIGHTING )
				s >> e.sky >> e.ground;
		}
		if ( s.status() != QDataStream::Ok )
			break;
	}
	if ( s.status() != QDataStream::Ok ) {
		delete j;
		return nullptr;
	}
	return j;
}

void lodgenNativeAddPlacement( const NativePlacement & p );
void lodgenNativeLighting( int chunkX, int chunkY, int dim, int objectIndex, float ao, float sky, float ground );
void lodgenNativePlacementAo( int chunkX, int chunkY, int dim, int objectIndex, float ao );

/* ---- THE PER-CHUNK NATIVE CACHE (`.lodj`, lane INCR1, 2026-09-17) -------
 *
 * The format, and why every float is a hex bit pattern: the whole point of
 * the file is that the arrivals it rebuilds are BIT-IDENTICAL to the ones the
 * chunk made, and a decimal round trip is not. It is otherwise the tree's own
 * plain-text shape -- UTF-8, LF, `key<TAB>fields` -- so `lodj_read.py` is a
 * dozen lines and the gates never need a binary reader.
 *
 *   lodj<TAB>1<TAB><ws><TAB><dim><TAB><cx><TAB><cy>
 *   placements<TAB><n>
 *   p<TAB>base<TAB>ref<TAB>scolPart<TAB>pos*3<TAB>rot*9<TAB>scale<TAB>slot
 *     <TAB>isTree<TAB>mirrorU<TAB>treeHash<TAB>hasAlpha<TAB>emits
 *     <TAB>objectIndex<TAB>model
 *   lit<TAB><n>
 *   l<TAB>objectIndex<TAB>aoSum<TAB>skySum<TAB>groundSum<TAB>verts
 *   pao<TAB><n>
 *   a<TAB>objectIndex<TAB>paoSum<TAB>rays
 *   end<TAB><placements><TAB><lit><TAB><pao>
 *
 * The rows keep FIRST-APPEARANCE order and each row's sums are accumulated in
 * the order the events arrived, which is the order the accumulator itself
 * would have added them in. */

static int g_cacheLastPlacements = 0;

static QString f32hex( float v )
{
	quint32 b = 0;
	std::memcpy( &b, &v, 4 );
	return QString::number( b, 16 ).rightJustified( 8, QChar( '0' ) );
}

static float hexf32( const QString & s )
{
	const quint32 b = s.toUInt( nullptr, 16 );
	float v = 0.0f;
	std::memcpy( &v, &b, 4 );
	return v;
}

static QString f64hex( double v )
{
	quint64 b = 0;
	std::memcpy( &b, &v, 8 );
	return QString::number( b, 16 ).rightJustified( 16, QChar( '0' ) );
}

static double hexf64( const QString & s )
{
	const quint64 b = s.toULongLong( nullptr, 16 );
	double v = 0.0;
	std::memcpy( &v, &b, 8 );
	return v;
}

int lodgenNativeSharedArrivals()
{
	return st().sharedArrivals;
}

int lodgenNativeCacheLastPlacements()
{
	return g_cacheLastPlacements;
}

//! The bulk form of `lodgenNativeLighting`: the chunk's whole contribution to
//! one arrival at once, under the same finest-ring-wins rule.
static void lightingBulk( int cx, int cy, int dim, int objectIndex,
	double ao, double sky, double ground, int verts )
{
	State & s = st();
	auto it = s.byObject.find( std::make_tuple( cx, cy, dim, objectIndex ) );
	if ( it == s.byObject.end() )
		return;
	Arrival & a = s.arrivals[size_t( it->second )];
	if ( a.litVerts && a.litDim != dim ) {
		if ( dim > a.litDim )
			return;
		a.aoSum = a.skySum = a.groundSum = 0.0;
		a.litVerts = 0;
	}
	if ( !a.litSeen ) {
		a.litSeen = true;
		a.litCx = cx;
		a.litCy = cy;
	} else if ( ( a.litCx != cx || a.litCy != cy ) && !a.shared ) {
		a.shared = true;
		s.sharedArrivals++;
	}
	a.litDim = dim;
	a.aoSum += ao;
	a.skySum += sky;
	a.groundSum += ground;
	a.litVerts += verts;
}

static void placementAoBulk( int cx, int cy, int dim, int objectIndex, double ao, int rays )
{
	State & s = st();
	if ( !s.placementAo )
		return;
	auto it = s.byObject.find( std::make_tuple( cx, cy, dim, objectIndex ) );
	if ( it == s.byObject.end() )
		return;
	Arrival & a = s.arrivals[size_t( it->second )];
	if ( a.paoRays && a.paoDim != dim ) {
		if ( dim > a.paoDim )
			return;
		a.paoSum = 0.0;
		a.paoRays = 0;
	}
	a.paoDim = dim;
	a.paoSum += ao;
	a.paoRays += rays;
}

namespace
{
struct CacheRow
{
	int objectIndex = 0;
	double ao = 0.0, sky = 0.0, ground = 0.0;
	int n = 0;
};
}

bool lodgenNativeJournalWriteCache( const LodgenNativeJournal * j, const QString & path,
	const QString & wsEdid, int dim, int cx, int cy, QString * error )
{
	auto fail = [&]( const QString & m ) { if ( error ) *error = m; return false; };
	if ( !j )
		return fail( QStringLiteral( "no journal for chunk (%1,%2): the chunk pass was not asked to record one" ).arg( cx ).arg( cy ) );

	QVector<NativePlacement> ps;
	QVector<CacheRow> lit, pao;
	QHash<int, int> litAt, paoAt;
	for ( const LodgenNativeJournalEvent & e : j->events ) {
		if ( e.kind == LNE_PLACEMENT ) {
			if ( e.p.chunkX != cx || e.p.chunkY != cy || e.p.dim != dim )
				return fail( QStringLiteral( "chunk (%1,%2) dim %3 journal carries a placement from (%4,%5) dim %6" ).arg( cx ).arg( cy ).arg( dim )
					.arg( e.p.chunkX ).arg( e.p.chunkY ).arg( e.p.dim ) );
			ps.append( e.p );
			continue;
		}
		if ( e.chunkX != cx || e.chunkY != cy || e.dim != dim )
			return fail( QStringLiteral( "chunk (%1,%2) dim %3 journal carries lighting from (%4,%5) dim %6" ).arg( cx ).arg( cy ).arg( dim )
				.arg( e.chunkX ).arg( e.chunkY ).arg( e.dim ) );
		QVector<CacheRow> & rows = ( e.kind == LNE_LIGHTING ) ? lit : pao;
		QHash<int, int> & at = ( e.kind == LNE_LIGHTING ) ? litAt : paoAt;
		auto f = at.constFind( e.objectIndex );
		int idx;
		if ( f == at.constEnd() ) {
			idx = rows.size();
			CacheRow r;
			r.objectIndex = e.objectIndex;
			rows.append( r );
			at.insert( e.objectIndex, idx );
		} else {
			idx = f.value();
		}
		CacheRow & r = rows[idx];
		r.ao += e.ao;
		if ( e.kind == LNE_LIGHTING ) {
			r.sky += e.sky;
			r.ground += e.ground;
		}
		r.n++;
	}

	QDir().mkpath( QFileInfo( path ).absolutePath() );
	QFile f( path );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QStringLiteral( "cannot write the chunk cache %1" ).arg( path ) );
	QByteArray o;
	const QChar T( '\t' );
	auto line = [&]( const QString & s ) { o += s.toUtf8(); o += '\n'; };
	line( QStringLiteral( "lodj" ) + T + QStringLiteral( "1" ) + T + wsEdid + T
		+ QString::number( dim ) + T + QString::number( cx ) + T + QString::number( cy ) );
	line( QStringLiteral( "placements" ) + T + QString::number( ps.size() ) );
	for ( const NativePlacement & p : ps ) {
		QString s = QStringLiteral( "p" );
		s += T + QString::number( p.baseForm, 16 );
		s += T + QString::number( p.refForm, 16 );
		s += T + QString::number( p.scolPart );
		for ( int k = 0; k < 3; k++ )
			s += T + f32hex( p.pos[k] );
		for ( int k = 0; k < 9; k++ )
			s += T + f32hex( p.rot[k] );
		s += T + f32hex( p.scale );
		s += T + QString::number( p.slot );
		s += T + QString::number( p.isTree ? 1 : 0 );
		s += T + QString::number( p.mirrorU ? 1 : 0 );
		s += T + QString::number( p.treeHash, 16 );
		s += T + QString::number( p.hasAlpha ? 1 : 0 );
		s += T + QString::number( p.emits ? 1 : 0 );
		s += T + QString::number( p.objectIndex );
		s += T + p.model;
		line( s );
	}
	line( QStringLiteral( "lit" ) + T + QString::number( lit.size() ) );
	for ( const CacheRow & r : lit )
		line( QStringLiteral( "l" ) + T + QString::number( r.objectIndex ) + T
			+ f64hex( r.ao ) + T + f64hex( r.sky ) + T + f64hex( r.ground ) + T
			+ QString::number( r.n ) );
	line( QStringLiteral( "pao" ) + T + QString::number( pao.size() ) );
	for ( const CacheRow & r : pao )
		line( QStringLiteral( "a" ) + T + QString::number( r.objectIndex ) + T
			+ f64hex( r.ao ) + T + QString::number( r.n ) );
	line( QStringLiteral( "end" ) + T + QString::number( ps.size() ) + T
		+ QString::number( lit.size() ) + T + QString::number( pao.size() ) );
	if ( f.write( o ) != o.size() || !f.flush() )
		return fail( QStringLiteral( "short write on the chunk cache %1" ).arg( path ) );
	f.close();
	lodgenNoteLayoutFile( path );
	g_cacheLastPlacements = ps.size();
	return true;
}

bool lodgenNativeReplayCache( const QString & path, QString * error )
{
	auto fail = [&]( const QString & m ) { if ( error ) *error = m; return false; };
	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QStringLiteral( "the chunk cache %1 is not there" ).arg( path ) );
	const QStringList lines = QString::fromUtf8( f.readAll() )
		.split( QChar( '\n' ), Qt::SkipEmptyParts );
	f.close();
	if ( lines.isEmpty() || !lines.at( 0 ).startsWith( QLatin1String( "lodj\t1\t" ) ) )
		return fail( QStringLiteral( "%1 is not a version 1 chunk cache" ).arg( path ) );
	const QStringList h = lines.at( 0 ).split( QChar( '\t' ) );
	if ( h.size() < 6 )
		return fail( QStringLiteral( "%1 has a short header line" ).arg( path ) );
	const int dim = h.at( 3 ).toInt(), cx = h.at( 4 ).toInt(), cy = h.at( 5 ).toInt();
	int np = 0, nl = 0, na = 0, sawP = 0, sawL = 0, sawA = 0;
	QVector<NativePlacement> ps;
	for ( int i = 1; i < lines.size(); i++ ) {
		const QStringList fd = lines.at( i ).split( QChar( '\t' ) );
		const QString & k = fd.at( 0 );
		if ( k == QLatin1String( "placements" ) ) { np = fd.value( 1 ).toInt(); continue; }
		if ( k == QLatin1String( "lit" ) ) { nl = fd.value( 1 ).toInt(); continue; }
		if ( k == QLatin1String( "pao" ) ) { na = fd.value( 1 ).toInt(); continue; }
		if ( k == QLatin1String( "end" ) ) {
			if ( fd.value( 1 ).toInt() != sawP || fd.value( 2 ).toInt() != sawL
				|| fd.value( 3 ).toInt() != sawA )
				return fail( QStringLiteral( "%1 is truncated: its end line says %2/%3/%4 and it carries %5/%6/%7" ).arg( path ).arg( fd.value( 1 ) ).arg( fd.value( 2 ) )
					.arg( fd.value( 3 ) ).arg( sawP ).arg( sawL ).arg( sawA ) );
			continue;
		}
		if ( k == QLatin1String( "p" ) ) {
			if ( fd.size() < 25 )   /* p + 3 ids + 3 pos + 9 rot + scale + slot + 5 flags + index + model */
				return fail( QStringLiteral( "%1 line %2: a placement row of %3 fields" )
					.arg( path ).arg( i + 1 ).arg( fd.size() ) );
			NativePlacement p;
			int c = 1;
			p.baseForm = fd.at( c++ ).toUInt( nullptr, 16 );
			p.refForm = fd.at( c++ ).toUInt( nullptr, 16 );
			p.scolPart = fd.at( c++ ).toInt();
			for ( int k2 = 0; k2 < 3; k2++ )
				p.pos[k2] = hexf32( fd.at( c++ ) );
			for ( int k2 = 0; k2 < 9; k2++ )
				p.rot[k2] = hexf32( fd.at( c++ ) );
			p.scale = hexf32( fd.at( c++ ) );
			p.slot = fd.at( c++ ).toInt();
			p.isTree = fd.at( c++ ).toInt() != 0;
			p.mirrorU = fd.at( c++ ).toInt() != 0;
			p.treeHash = fd.at( c++ ).toUInt( nullptr, 16 );
			p.hasAlpha = fd.at( c++ ).toInt() != 0;
			p.emits = fd.at( c++ ).toInt() != 0;
			p.objectIndex = fd.at( c++ ).toInt();
			/* the model path is the LAST field and may hold anything a path may,
			 * so it is what is left of the line rather than one split field. */
			p.model = QStringList( fd.mid( c ) ).join( QChar( '\t' ) );
			p.chunkX = cx;
			p.chunkY = cy;
			p.dim = dim;
			ps.append( p );
			sawP++;
			continue;
		}
		if ( k == QLatin1String( "l" ) ) { sawL++; continue; }
		if ( k == QLatin1String( "a" ) ) { sawA++; continue; }
	}
	if ( sawP != np || sawL != nl || sawA != na )
		return fail( QStringLiteral( "%1 promises %2/%3/%4 rows and carries %5/%6/%7" )
			.arg( path ).arg( np ).arg( nl ).arg( na ).arg( sawP ).arg( sawL ).arg( sawA ) );

	/* THE REPLAY, in the file's own order: every placement first, exactly as
	 * the chunk emitted them, then the sums. A row lands on the arrival
	 * `byObject` names, so the order among rows cannot move a value. */
	for ( const NativePlacement & p : ps )
		lodgenNativeAddPlacement( p );
	for ( int i = 1; i < lines.size(); i++ ) {
		const QStringList fd = lines.at( i ).split( QChar( '\t' ) );
		if ( fd.at( 0 ) == QLatin1String( "l" ) && fd.size() >= 6 )
			lightingBulk( cx, cy, dim, fd.at( 1 ).toInt(), hexf64( fd.at( 2 ) ),
				hexf64( fd.at( 3 ) ), hexf64( fd.at( 4 ) ), fd.at( 5 ).toInt() );
		else if ( fd.at( 0 ) == QLatin1String( "a" ) && fd.size() >= 4 )
			placementAoBulk( cx, cy, dim, fd.at( 1 ).toInt(), hexf64( fd.at( 2 ) ),
				fd.at( 3 ).toInt() );
	}
	g_cacheLastPlacements = ps.size();
	return true;
}
void lodgenNativeJournalReplay( LodgenNativeJournal * j )
{
	if ( !j )
		return;
	/* The replay thread must not be recording, or the events would go
	 * straight back into a journal. */
	LodgenNativeJournal * saved = tlsJournal;
	tlsJournal = nullptr;
	for ( const LodgenNativeJournalEvent & e : j->events ) {
		if ( e.kind == LNE_LIGHTING )
			lodgenNativeLighting( e.chunkX, e.chunkY, e.dim, e.objectIndex, e.ao, e.sky, e.ground );
		else if ( e.kind == LNE_PLACEMENT_AO )
			lodgenNativePlacementAo( e.chunkX, e.chunkY, e.dim, e.objectIndex, e.ao );
		else
			lodgenNativeAddPlacement( e.p );
	}
	tlsJournal = saved;
}

void lodgenNativeAddPlacement( const NativePlacement & p )
{
	State & s = st();
	if ( !s.active )
		return;
	if ( tlsJournal ) {
		LodgenNativeJournalEvent e;
		e.kind = LNE_PLACEMENT;
		e.p = p;
		tlsJournal->events.push_back( e );
		return;
	}
	s.arrivalsSeen++;
	const QPair<quint32, int> key( p.refForm, p.scolPart );
	auto it = s.byKey.find( key );
	int idx;
	if ( it == s.byKey.end() ) {
		idx = int( s.arrivals.size() );
		Arrival a;
		a.p = p;
		s.arrivals.push_back( a );
		s.byKey.insert( key, idx );
	} else {
		idx = it.value();
	}
	s.byObject[std::make_tuple( p.chunkX, p.chunkY, p.dim, p.objectIndex )] = idx;
}

void lodgenNativeLighting( int chunkX, int chunkY, int dim, int objectIndex, float ao, float sky, float ground )
{
	State & s = st();
	if ( !s.active )
		return;
	if ( tlsJournal ) {
		LodgenNativeJournalEvent e;
		e.kind = LNE_LIGHTING;
		e.chunkX = chunkX; e.chunkY = chunkY; e.dim = dim; e.objectIndex = objectIndex;
		e.ao = ao; e.sky = sky; e.ground = ground;
		tlsJournal->events.push_back( e );
		return;
	}
	auto it = s.byObject.find( std::make_tuple( chunkX, chunkY, dim, objectIndex ) );
	if ( it == s.byObject.end() )
		return;
	Arrival & a = s.arrivals[size_t( it->second )];
	if ( a.litVerts && a.litDim != dim ) {
		if ( dim > a.litDim )
			return;                 // a coarser ring: the finer one already spoke
		a.aoSum = a.skySum = a.groundSum = 0.0;   // a finer ring arrived: start over
		a.litVerts = 0;
	}
	/* THE SHARING COUNT (lane INCR1): the first chunk to light this
	 * arrival puts its name on it; a second one is counted once. */
	if ( !a.litSeen ) {
		a.litSeen = true;
		a.litCx = chunkX;
		a.litCy = chunkY;
	} else if ( ( a.litCx != chunkX || a.litCy != chunkY ) && !a.shared ) {
		a.shared = true;
		s.sharedArrivals++;
	}
	a.litDim = dim;
	a.aoSum += ao;
	a.skySum += sky;
	a.groundSum += ground;
	a.litVerts++;
}

void lodgenNativePlacementAo( int chunkX, int chunkY, int dim, int objectIndex, float ao )
{
	State & s = st();
	if ( !s.active || !s.placementAo )
		return;
	if ( tlsJournal ) {
		LodgenNativeJournalEvent e;
		e.kind = LNE_PLACEMENT_AO;
		e.chunkX = chunkX; e.chunkY = chunkY; e.dim = dim; e.objectIndex = objectIndex;
		e.ao = ao;
		tlsJournal->events.push_back( e );
		return;
	}
	auto it = s.byObject.find( std::make_tuple( chunkX, chunkY, dim, objectIndex ) );
	if ( it == s.byObject.end() )
		return;
	Arrival & a = s.arrivals[size_t( it->second )];
	if ( a.paoRays && a.paoDim != dim ) {
		if ( dim > a.paoDim )
			return;                 // a coarser ring: the finer one already spoke
		a.paoSum = 0.0;             // a finer ring arrived: start over
		a.paoRays = 0;
	}
	a.paoDim = dim;
	a.paoSum += ao;
	a.paoRays++;
}

/* ---------------------------------------------------------------- write */

/* ---- THE LIBRARY BUILD'S OWN SPLIT (lane PERF1, 2026-09-17) -------------
 *
 * Seven wall-clock reads inside `lodgenNativeWrite`, one per stage, so the
 * `stage times:` line can say WHERE the seconds went instead of putting the
 * whole call in `meshes`. Written on the calling thread only -- this function
 * is called once, from the region driver, after the chunk queue has joined --
 * so no atomic and no lock. Read back by `lodgenNativeLibrarySplit()`.
 *
 * `armed` is false until a write completes, so a stock bake (which never calls
 * this function) appends nothing and keeps the four-figure line it always had.
 */
namespace
{
struct NativeStageMs
{
	qint64 census = 0, models = 0, ladder = 0, bases = 0, lodo = 0, instances = 0, lodi = 0;
	int modelWorkers = 0;               //!< distinct threads SEEN loading models
	int ladderWorkers = 0;              //!< distinct threads SEEN laddering meshes
	bool armed = false;
};
NativeStageMs g_nativeStage;

//! The model-loading fan-out's worker ceiling; see the fan-out for the numbers.
constexpr int NATIVE_MODEL_WORKER_CAP = 4;

/* THE WORKER COUNT IS MEASURED, NOT ASKED (lane PERF1). `lodgenThreadCount()`
 * says what was permitted; this says how many threads actually ran a model job,
 * because that is the only number that can make the parallel gate non-vacuous.
 * One insert per job -- thousands of them against a 60-second pass -- so the
 * lock is free, and `--threads 1` reports 1, which is what the gate wants to
 * see when it checks that the way back really is the way back. */
QMutex g_nativeWorkerMutex;
QSet<quintptr> g_nativeWorkerIds;

void nativeNoteWorker()
{
	const quintptr id = quintptr( QThread::currentThreadId() );
	QMutexLocker lock( &g_nativeWorkerMutex );
	g_nativeWorkerIds.insert( id );
}
}

QString lodgenNativeLibrarySplit()
{
	if ( !g_nativeStage.armed )
		return QString();
	auto s = []( qint64 ms ) { return QString::number( double( ms ) / 1000.0, 'f', 1 ); };
	return QStringLiteral( "library: census %1 s, models %2 s, ladder %3 s, bases %4 s, "
		"lodo write %5 s, instances %6 s, lodi write %7 s, model workers %8, ladder workers %9" )
		.arg( s( g_nativeStage.census ) ).arg( s( g_nativeStage.models ) )
		.arg( s( g_nativeStage.ladder ) ).arg( s( g_nativeStage.bases ) )
		.arg( s( g_nativeStage.lodo ) ).arg( s( g_nativeStage.instances ) )
		.arg( s( g_nativeStage.lodi ) ).arg( g_nativeStage.modelWorkers )
		.arg( g_nativeStage.ladderWorkers );
}

/*! v7 grouping: THE KNOBS, in one place, because the rule is a PROPOSAL and
 *  ruling on it must be a matter of changing four numbers. Read by the
 *  placement loop (which placements are eligible) and by the grouping block
 *  (how they merge). */
struct GroupKnobs
{
	/*! Which placements are allowed to merge at all. Bethesda's houses live
	 *  under an Architecture folder; a tree, a car and a fence do not, and a
	 *  rule that merged anything touching anything would weld a street into
	 *  one id. Matched as a path COMPONENT, not a prefix -- see the census
	 *  note at the placement loop for the measurement that forced that. */
	const char * archComponent = "architecture";
	/*! How far apart two boxes may be and still count as one object, in
	 *  WORLD units. 16 is a quarter of a 64-unit Bethesda grid step: wide
	 *  enough for a wall kit whose pieces are authored with a seam, narrow
	 *  enough that two houses across a street (thousands of units) cannot
	 *  reach each other. */
	float touchTolerance = 16.0f;
	/*! The DRAWN MESH's local AABB, placed and re-bounded axis-aligned in
	 *  world -- not the base's bound SPHERE. `LodoBase` carries only
	 *  `boundRadius`, and a sphere of that radius around a long wall's
	 *  centre reaches halfway across the street; `LodoMesh` carries
	 *  `aabbMin`/`aabbExtent`, which is the geometry that is actually
	 *  drawn. Set false to measure the sphere rule instead. */
	bool useBox = true;
	//! Spatial-hash cell, world units. 33k instances makes the O(n^2) pair walk impossible.
	float gridCell = 1024.0f;
	/*! IDENT1 (2026-09-27), the CONTACT join: two pieces are one building when
	 *  their placed level-0 TRIANGLES come within this many world units of each
	 *  other (0 = they cross or touch). Chosen 2026-09-28 from the Boston-box
	 *  sweep (lane IDENT1 DONE.md, "R1"): abutting pieces touch at 0 u, so the
	 *  tolerance only decides whether trim floating off a wall joins it. The
	 *  Hub towers are 53 / 44 groups at 2 u, 9 / 6 at 16 u, 1 / 4 at 32 u,
	 *  and the pieces joined into the landmarks from outside them do not grow
	 *  from 8 u to 32 u. 32 is also the widest distance the pair walk
	 *  measures (the dump's `measure 32`). */
	float contactTol = 32.0f;
	/*! IDENT1: no group grows wider than this on X or Y (world axis-aligned
	 *  box of its pieces' triangles), so a street of touching houses cannot
	 *  become one building. 0 = no cap. Chosen 2026-09-28: with no cap the
	 *  contact join welds 1,507 pieces over 22,810 x 22,283 u; 3,840 u is the
	 *  first cap that leaves every landmark's joined core whole (Hub tower
	 *  west is 3,781 u wide), and 4,096 u is one exterior cell. Above it the
	 *  Diamond City groups take in pieces that are not Diamond City. */
	float groupCap = 4096.0f;
	/*! IDENT1, the building occluder's fill test: a voxel counts as solid
	 *  when a ray along EVERY direction named here meets the building's own
	 *  surface (x = +X, X = -X, y, Y, z = up, Z = down). */
	QByteArray occRays = "xXyYz";

	/*! The knobs are also readable from the environment, and that is a
	 *  MEASURING surface, not a feature: the rule is a proposal, so the table
	 *  of what each knob does to a chunk has to come from bakes of the SHIPPED
	 *  code rather than from a re-implementation of it that could be wrong in
	 *  its own way. Nothing set here changes a default -- an unset variable
	 *  leaves the value above exactly as written. */
	GroupKnobs()
	{
		const QByteArray c = wwEnv( "WW_LODI_GROUP_COMPONENT" );
		if ( !c.isEmpty() ) {
			// lane LIVESET3: every value kept for good, so an older knob set read by a running bake stays valid
			static std::set<QByteArray> held;
			static std::mutex heldMutex;
			std::lock_guard<std::mutex> lock( heldMutex );
			archComponent = held.insert( c ).first->constData();
		}
		bool okv = false;
		const float t = wwEnv( "WW_LODI_GROUP_TOLERANCE" ).toFloat( &okv );
		if ( okv )
			touchTolerance = t;
		const QByteArray b = wwEnv( "WW_LODI_GROUP_SHAPE" );
		if ( b == "sphere" )
			useBox = false;
		else if ( b == "box" )
			useBox = true;
		const float g = wwEnv( "WW_LODI_GROUP_GRID" ).toFloat( &okv );
		if ( okv && g > 0.0f )
			gridCell = g;
		const float ct = wwEnv( "WW_LODI_CONTACT_TOL" ).toFloat( &okv );
		if ( okv && ct >= 0.0f )
			contactTol = ct;
		const float cap = wwEnv( "WW_LODI_GROUP_CAP" ).toFloat( &okv );
		if ( okv && cap >= 0.0f )
			groupCap = cap;
		const QByteArray rays = wwEnv( "WW_LODI_OCC_RAYS" );
		if ( !rays.isEmpty() )
			occRays = rays;
	}
};
//! The one instance. Every knob turned here, nowhere else. lane LIVESET3: read again after a switch set
static const GroupKnobs & groupKnobs()
{
	WW_SWITCH_STATIC( GroupKnobs, k, GroupKnobs() );
	return k;
}
#define KNOB groupKnobs()

/* ---- IDENT2 (2026-09-29): THE NAMED LANDMARKS. bungo's ruling during MERGE1
 * (HANDOFF top block, item 1): Diamond City -> "Landmark rule". The contact
 * join's cap (4,096 u) is right for the city blocks -- without it a street of
 * touching houses is one building -- and wrong for a building wider than the
 * cap: Diamond City (about 9,000 x 10,100 u) came out in 15 groups. A LANDMARK
 * is a named list of model-path prefixes (and optionally a centre and radius);
 * every eligible placement it matches is joined into ONE group before any
 * contact pair is looked at, with no cap, the way SCOL parts are. The list is
 * data (res/lodgen_landmarks.txt, built into the exe), not code. */
namespace {
struct LandmarkRule
{
	QString name;
	QStringList prefixes;       //!< normalised: lower case, '/', no leading "meshes/" or "lod/"
	bool hasCentre = false;
	double cx = 0.0, cy = 0.0, radius = 0.0;
};
//! "" = the list built into the exe; "none" = no landmarks; anything else = that file
QString & landmarkFileOpt()
{
	static QString f;
	return f;
}
QString landmarkNormalisePath( QString p )
{
	p = p.trimmed().toLower();
	p.replace( QChar( '\\' ), QChar( '/' ) );
	while ( p.startsWith( QChar( '/' ) ) )
		p.remove( 0, 1 );
	if ( p.startsWith( QLatin1String( "meshes/" ) ) )
		p.remove( 0, 7 );
	if ( p.startsWith( QLatin1String( "lod/" ) ) )
		p.remove( 0, 4 );
	return p;
}
/*! Reads the list. `source` names where it came from, `digest` is the SHA-1
 *  of the normalised RULE lines only (so a comment edit moves nothing), and
 *  every line that is not a rule is named in `problems`. */
bool landmarkLoad( std::vector<LandmarkRule> & out, QString * source, QString * digest, QStringList * problems )
{
	out.clear();
	const QString opt = landmarkFileOpt();
	if ( opt.compare( QLatin1String( "none" ), Qt::CaseInsensitive ) == 0 ) {
		if ( source ) *source = QStringLiteral( "none (--landmarks none)" );
		if ( digest ) *digest = QStringLiteral( "none" );
		return true;
	}
	const QString path = opt.isEmpty() ? QStringLiteral( ":/lodgen/landmarks.txt" ) : opt;
	if ( source ) *source = opt.isEmpty() ? QStringLiteral( "built in (:/lodgen/landmarks.txt)" ) : opt;
	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly | QIODevice::Text ) ) {
		if ( problems ) problems->append( QStringLiteral( "cannot open %1" ).arg( path ) );
		if ( digest ) *digest = QStringLiteral( "unreadable" );
		return false;
	}
	QByteArray canon;
	int lineNo = 0;
	while ( !f.atEnd() ) {
		const QString line = QString::fromUtf8( f.readLine() ).trimmed();
		lineNo++;
		if ( line.isEmpty() || line.startsWith( QChar( '#' ) ) )
			continue;
		const QStringList fl = line.split( QChar( '|' ) );
		LandmarkRule r;
		r.name = fl.value( 0 ).trimmed();
		for ( const QString & p : fl.value( 1 ).split( QChar( ';' ), Qt::SkipEmptyParts ) ) {
			const QString n = landmarkNormalisePath( p );
			if ( !n.isEmpty() )
				r.prefixes.append( n );
		}
		const QStringList c = fl.value( 2 ).simplified().split( QChar( ' ' ), Qt::SkipEmptyParts );
		bool ok = ( fl.size() >= 2 && fl.size() <= 3 && !r.name.isEmpty() && !r.prefixes.isEmpty() );
		if ( ok && c.size() == 3 ) {
			bool a = false, b = false, d = false;
			r.cx = c[0].toDouble( &a ); r.cy = c[1].toDouble( &b ); r.radius = c[2].toDouble( &d );
			ok = a && b && d && r.radius > 0.0;
			r.hasCentre = true;
		} else if ( !c.isEmpty() ) {
			ok = false;
		}
		if ( !ok ) {
			if ( problems ) problems->append( QStringLiteral( "line %1 is not `name | prefix[;prefix] | [x y radius]`: %2" ).arg( lineNo ).arg( line ) );
			continue;
		}
		canon += r.name.toUtf8() + '|' + r.prefixes.join( QChar( ';' ) ).toUtf8() + '|'
			+ ( r.hasCentre ? QString( "%1 %2 %3" ).arg( r.cx, 0, 'g', 12 ).arg( r.cy, 0, 'g', 12 ).arg( r.radius, 0, 'g', 12 ).toUtf8() : QByteArray() )
			+ '\n';
		out.push_back( r );
	}
	if ( digest )
		*digest = QString::fromLatin1( QCryptographicHash::hash( canon, QCryptographicHash::Sha1 ).toHex().left( 12 ) );
	return true;
}
//! The LOD model path inside an instance's `baseName`, "0x<form> (<model>)", normalised.
QString landmarkModelOf( const QString & baseName )
{
	const int a = baseName.indexOf( QLatin1String( " (" ) );
	if ( a < 0 || !baseName.endsWith( QChar( ')' ) ) )
		return QString();
	return landmarkNormalisePath( baseName.mid( a + 2, baseName.size() - a - 3 ) );
}
} // namespace

void lodgenNativeLandmarksOption( const QString & file )
{
	landmarkFileOpt() = file;
}

QString lodgenNativeLandmarksDigest()
{
	QString digest;
	std::vector<LandmarkRule> rules;
	landmarkLoad( rules, nullptr, &digest, nullptr );
	return digest;
}


namespace
{

struct ParsedPcmbPoint
{
	float t[3] = { 0.0f, 0.0f, 0.0f };
	float centre[3] = { 0.0f, 0.0f, 0.0f };
	float radius = 0.0f;
};

struct ParsedPcmbShape
{
	quint16 shapeIndex = 0;
	quint16 flags = 0;
	quint64 shapeNameHash = 0;
	float aabbMin[3] = { 0.0f, 0.0f, 0.0f };
	float aabbMax[3] = { 0.0f, 0.0f, 0.0f };
	std::vector<ParsedPcmbPoint> pcd;
};

struct ObjectModeStats
{
	quint64 kitJoins = 0;
	quint64 pcmbJoins = 0;
	quint32 xcriCells = 0;
	quint32 xcriMeshes = 0;
	quint32 nifLoaded = 0;
	quint32 nifStale = 0;
	quint32 nifMissing = 0;
};

bool readNifStrings( const std::uint8_t * d, std::size_t n, std::vector<std::string> & strings, std::uint32_t & bsVer )
{
	strings.clear();
	bsVer = 0;
	std::size_t nl = 0;
	while ( nl < n && nl < 64 && d[nl] != '\n' )
		nl++;
	if ( nl >= n || d[nl] != '\n' )
		return false;
	WwPcmb::detail::Rd r{ d, n, nl + 1 };
	r.u32(); // version
	r.skip( 1 ); // endian
	r.u32(); // user version
	const std::uint32_t nb = r.u32();
	bsVer = r.u32();
	r.shortString();
	r.shortString();
	r.shortString();
	if ( bsVer >= 130 )
		r.shortString();
	const std::uint16_t nt = r.u16();
	for ( std::uint16_t k = 0; k < nt && r.ok; k++ )
		r.skip( r.u32() );
	if ( !r.ok || nb > n )
		return false;
	r.skip( std::size_t( nb ) * 2 ); // block type indices
	r.skip( std::size_t( nb ) * 4 ); // block sizes
	const std::uint32_t ns = r.u32();
	r.u32(); // max string length
	if ( !r.ok || ns > n )
		return false;
	strings.resize( ns );
	for ( std::uint32_t k = 0; k < ns && r.ok; k++ ) {
		const std::uint32_t len = r.u32();
		if ( !r.need( len ) )
			return false;
		strings[k].assign( reinterpret_cast<const char *>( d + r.o ), len );
		r.o += len;
	}
	return r.ok;
}

bool isNifNodeType( const std::string & t )
{
	return t == "NiNode" || t == "BSFadeNode" || t == "BSMultiBoundNode"
		|| t == "BSOrderedNode" || t == "NiSwitchNode"
		|| t == "BSLeafAnimNode" || t == "BSTreeNode";
}

bool isNifTriShapeType( const std::string & t )
{
	return t == "BSTriShape" || t == "BSMeshLODTriShape" || t == "BSSubIndexTriShape";
}

void mulMat3Vec3( const float R[9], const float v[3], float out[3] )
{
	out[0] = R[0] * v[0] + R[1] * v[1] + R[2] * v[2];
	out[1] = R[3] * v[0] + R[4] * v[1] + R[5] * v[2];
	out[2] = R[6] * v[0] + R[7] * v[1] + R[8] * v[2];
}

void composeTransform( const float pt[3], const float pR[9], float ps,
	const float lt[3], const float lR[9], float ls,
	float wt[3], float wR[9], float & ws )
{
	float rlt[3] = {};
	mulMat3Vec3( pR, lt, rlt );
	for ( int k = 0; k < 3; k++ )
		wt[k] = pt[k] + ps * rlt[k];
	for ( int r = 0; r < 3; r++ )
		for ( int c = 0; c < 3; c++ )
			wR[r * 3 + c] = pR[r * 3 + 0] * lR[0 * 3 + c]
				+ pR[r * 3 + 1] * lR[1 * 3 + c]
				+ pR[r * 3 + 2] * lR[2 * 3 + c];
	ws = ps * ls;
}

bool parsePcmbNifShapes( const QByteArray & nifBytes, quint32 cellForm24, quint32 meshKey,
	std::vector<ParsedPcmbShape> & out )
{
	out.clear();
	if ( nifBytes.isEmpty() )
		return false;
	const std::uint8_t * d = reinterpret_cast<const std::uint8_t *>( nifBytes.constData() );
	const std::size_t n = std::size_t( nifBytes.size() );
	std::vector<WwPcmb::BlockSpan> spans;
	if ( !WwPcmb::nifBlockSpans( d, n, spans ) || spans.empty() )
		return false;
	std::vector<std::string> strings;
	std::uint32_t bsVer = 0;
	if ( !readNifStrings( d, n, strings, bsVer ) || bsVer < 130 )
		return false;

	auto strAt = [&]( qint32 idx ) -> std::string_view {
		return ( idx >= 0 && std::size_t( idx ) < strings.size() )
			? std::string_view( strings[std::size_t( idx )] )
			: std::string_view();
	};
	const std::string fallbackStem = QStringLiteral( "%1_%2_oc" )
		.arg( cellForm24, 8, 16, QLatin1Char( '0' ) )
		.arg( meshKey, 8, 16, QLatin1Char( '0' ) ).toLower().toStdString();

	struct NodeInfo
	{
		qint32 nameIdx = -1;
		float t[3] = { 0.0f, 0.0f, 0.0f };
		float R[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
		float scale = 1.0f;
		std::vector<qint32> children;
		bool valid = false;
	};
	const size_t nb = spans.size();
	std::vector<NodeInfo> nodes( nb );
	std::vector<bool> hasParent( nb, false );
	for ( size_t bi = 0; bi < nb; bi++ ) {
		if ( !isNifNodeType( spans[bi].type ) )
			continue;
		WwPcmb::detail::Rd r{ d, spans[bi].off + spans[bi].size, spans[bi].off };
		NodeInfo & ni = nodes[bi];
		ni.nameIdx = qint32( r.u32() );
		const std::uint32_t numExtra = r.u32();
		r.skip( std::size_t( numExtra ) * 4 );
		r.u32(); // controller
		r.u32(); // flags (FO4 u32)
		for ( int k = 0; k < 3; k++ ) ni.t[k] = r.f32();
		for ( int k = 0; k < 9; k++ ) ni.R[k] = r.f32();
		ni.scale = r.f32();
		r.u32(); // collision object
		const std::uint32_t nc = r.u32();
		if ( !r.ok || std::size_t( nc ) * 4 > spans[bi].size )
			continue;
		ni.children.reserve( nc );
		for ( std::uint32_t c = 0; c < nc; c++ ) {
			const qint32 child = qint32( r.u32() );
			ni.children.push_back( child );
			if ( child >= 0 && std::size_t( child ) < nb )
				hasParent[std::size_t( child )] = true;
		}
		ni.valid = r.ok;
	}

	auto readShape = [&]( size_t bi, const float pt[3], const float pR[9], float ps, std::string_view inheritedName ) {
		if ( out.size() >= 65535 )
			return;
		WwPcmb::detail::Rd r{ d, spans[bi].off + spans[bi].size, spans[bi].off };
		const qint32 nameIdx = qint32( r.u32() );
		const std::uint32_t numExtra = r.u32();
		if ( !r.ok || std::size_t( numExtra ) * 4 > spans[bi].size )
			return;
		std::vector<qint32> extras;
		extras.reserve( numExtra );
		for ( std::uint32_t e = 0; e < numExtra; e++ )
			extras.push_back( qint32( r.u32() ) );
		r.u32(); // controller
		r.u32(); // flags
		float lt[3] = {}, lR[9] = {};
		for ( int k = 0; k < 3; k++ ) lt[k] = r.f32();
		for ( int k = 0; k < 9; k++ ) lR[k] = r.f32();
		const float lS = r.f32();
		r.u32(); // collision
		float bCenter[3] = {};
		for ( int k = 0; k < 3; k++ ) bCenter[k] = r.f32();
		const float bRad = r.f32();
		r.u32(); // skin
		r.u32(); // shader
		r.u32(); // alpha
		const std::uint64_t vdesc = r.u64();
		const std::uint32_t numTris = r.u32();
		(void) numTris;
		const std::uint16_t numVerts = r.u16();
		const std::uint32_t dataSize = r.u32();
		if ( !r.ok )
			return;

		float wt[3] = {}, wR[9] = {};
		float ws = 1.0f;
		composeTransform( pt, pR, ps, lt, lR, lS, wt, wR, ws );

		ParsedPcmbShape sh;
		sh.shapeIndex = quint16( out.size() );
		const std::string_view ownName = strAt( nameIdx );
		if ( !ownName.empty() ) {
			sh.flags = LODI_PCMB_OWN_SHAPE_NAME;
			sh.shapeNameHash = lodiShapeNameHash( ownName );
		} else if ( !inheritedName.empty() ) {
			sh.flags = 0;
			sh.shapeNameHash = lodiShapeNameHash( inheritedName );
		} else {
			sh.flags = 0;
			sh.shapeNameHash = lodiShapeNameHash( fallbackStem );
		}

		bool hasBounds = false;
		auto expandPoint = [&]( float x, float y, float z, float pad ) {
			if ( !std::isfinite( x ) || !std::isfinite( y ) || !std::isfinite( z ) || !std::isfinite( pad ) )
				return;
			const float p = std::max( 0.0f, pad );
			if ( !hasBounds ) {
				sh.aabbMin[0] = x - p; sh.aabbMin[1] = y - p; sh.aabbMin[2] = z - p;
				sh.aabbMax[0] = x + p; sh.aabbMax[1] = y + p; sh.aabbMax[2] = z + p;
				hasBounds = true;
			} else {
				sh.aabbMin[0] = std::min( sh.aabbMin[0], x - p );
				sh.aabbMin[1] = std::min( sh.aabbMin[1], y - p );
				sh.aabbMin[2] = std::min( sh.aabbMin[2], z - p );
				sh.aabbMax[0] = std::max( sh.aabbMax[0], x + p );
				sh.aabbMax[1] = std::max( sh.aabbMax[1], y + p );
				sh.aabbMax[2] = std::max( sh.aabbMax[2], z + p );
			}
		};

		for ( qint32 eb : extras ) {
			if ( eb < 0 || std::size_t( eb ) >= nb )
				continue;
			if ( spans[std::size_t( eb )].type != "BSPackedCombinedSharedGeomDataExtra" )
				continue;
			WwPcmb::Packed packed;
			if ( !WwPcmb::parsePackedShared( d, n, spans[std::size_t( eb )].off, spans[std::size_t( eb )].size, packed ) )
				continue;
			for ( const WwPcmb::Object & ob : packed.objs ) {
				for ( const WwPcmb::Instance & inst : ob.inst ) {
					ParsedPcmbPoint pp;
					for ( int k = 0; k < 3; k++ ) {
						pp.t[k] = inst.t[k];
						pp.centre[k] = inst.centre[k];
					}
					pp.radius = std::max( 0.0f, inst.radius );
					sh.pcd.push_back( pp );
					if ( pp.radius > 0.0f )
						expandPoint( pp.centre[0], pp.centre[1], pp.centre[2], pp.radius );
					else
						expandPoint( pp.t[0], pp.t[1], pp.t[2], 0.0f );
				}
			}
		}

		if ( dataSize > 0 && numVerts > 0 ) {
			const std::size_t stride = std::size_t( ( vdesc & 0xFu ) * 4u );
			const bool full = ( ( vdesc >> 44 ) & 0x400u ) != 0;
			const std::size_t posBytes = full ? 12u : 6u;
			if ( stride >= posBytes && r.need( std::size_t( numVerts ) * stride ) ) {
				for ( std::uint16_t v = 0; v < numVerts; v++ ) {
					const std::uint8_t * vp = d + r.o + std::size_t( v ) * stride;
					float lp[3] = {};
					if ( full ) {
						for ( int k = 0; k < 3; k++ )
							std::memcpy( &lp[k], vp + k * 4, 4 );
					} else {
						for ( int k = 0; k < 3; k++ ) {
							std::uint16_t h = 0;
							std::memcpy( &h, vp + k * 2, 2 );
							lp[k] = WwPcmb::detail::half( h );
						}
					}
					float rp[3] = {};
					mulMat3Vec3( wR, lp, rp );
					expandPoint( wt[0] + ws * rp[0], wt[1] + ws * rp[1], wt[2] + ws * rp[2], 0.0f );
				}
			}
		}

		if ( !hasBounds && std::isfinite( bRad ) && bRad > 0.0f ) {
			float rb[3] = {};
			mulMat3Vec3( wR, bCenter, rb );
			expandPoint( wt[0] + ws * rb[0], wt[1] + ws * rb[1], wt[2] + ws * rb[2], bRad * std::fabs( ws ) );
		}
		if ( !hasBounds )
			return;
		out.push_back( std::move( sh ) );
	};

	std::vector<bool> visited( nb, false );
	std::function<void( size_t, const float[3], const float[9], float, std::string_view )> dfs =
		[&]( size_t bi, const float pt[3], const float pR[9], float ps, std::string_view inheritedName ) {
		if ( bi >= nb || visited[bi] )
			return;
		visited[bi] = true;
		if ( isNifTriShapeType( spans[bi].type ) ) {
			readShape( bi, pt, pR, ps, inheritedName );
			return;
		}
		if ( !nodes[bi].valid )
			return;
		const NodeInfo & ni = nodes[bi];
		const std::string_view ownName = strAt( ni.nameIdx );
		const std::string_view nextName = ownName.empty() ? inheritedName : ownName;
		float wt[3] = {}, wR[9] = {};
		float ws = 1.0f;
		composeTransform( pt, pR, ps, ni.t, ni.R, ni.scale, wt, wR, ws );
		for ( qint32 child : ni.children )
			if ( child >= 0 && std::size_t( child ) < nb )
				dfs( std::size_t( child ), wt, wR, ws, nextName );
	};

	const float idT[3] = { 0.0f, 0.0f, 0.0f };
	const float idR[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	for ( size_t bi = 0; bi < nb; bi++ ) {
		if ( !hasParent[bi] && ( nodes[bi].valid || isNifTriShapeType( spans[bi].type ) ) )
			dfs( bi, idT, idR, 1.0f, std::string_view() );
	}
	return !out.empty();
}

bool isModularBuildingKit( const QString & baseName )
{
	const QString lo = baseName.toLower();
	return lo.contains( QStringLiteral( "architecture" ) )
		|| lo.contains( QStringLiteral( "\\buildings\\" ) )
		|| lo.contains( QStringLiteral( "/buildings/" ) )
		|| lo.contains( QStringLiteral( "\\interiors\\" ) )
		|| lo.contains( QStringLiteral( "/interiors/" ) )
		|| lo.contains( QStringLiteral( "\\bld" ) )
		|| lo.contains( QStringLiteral( "/bld" ) )
		|| lo.contains( QStringLiteral( "\\shack" ) )
		|| lo.contains( QStringLiteral( "/shack" ) )
		|| lo.contains( QStringLiteral( "\\warehouse" ) )
		|| lo.contains( QStringLiteral( "/warehouse" ) )
		|| lo.contains( QStringLiteral( "\\skyline" ) )
		|| lo.contains( QStringLiteral( "/skyline" ) );
}

} // namespace

bool lodgenNativeWrite( QString * report, QString * error )
{
	State & s = st();
	auto fail = [&]( const QString & m ) {
		if ( error )
			*error = QStringLiteral( "native: " ) + m;
		return false;
	};
	if ( !s.active || !s.world )
		return fail( QStringLiteral( "not armed" ) );
	if ( s.objectBased && !s.lodiV7 )
		return fail( QStringLiteral( "Object-based mode (--lod-mode object) requires the v7+ group table (cannot combine with --lodi-v6)" ) );
	const EsmWorld & world = *s.world;
	g_nativeStage = NativeStageMs();
	{
		QMutexLocker lock( &g_nativeWorkerMutex );
		g_nativeWorkerIds.clear();
	}
	QElapsedTimer stageTimer;
	stageTimer.start();

	/* 1. The FULL census: every LOD-bearing base a placement of this
	 *    worldspace reaches, and the object corpus hash over exactly what the
	 *    object walk reads (spec 8.6), in ascending cell order. */
	std::vector<quint32> baseIds;
	quint64 objHash = 0, censusRefs = 0;
	NativeSwapPairs swapPairs;      // SWAP1: (base, effective MSWP) over the whole worldspace
	if ( !nativeObjectCensus( world, &baseIds, &objHash, &censusRefs, error, &swapPairs ) )
		return false;
	int minX, minY, maxX, maxY;
	world.cellBounds( minX, minY, maxX, maxY );
	QHash<quint32, quint32> baseIndex;
	for ( size_t i = 0; i < baseIds.size(); i++ )
		baseIndex.insert( baseIds[i], quint32( i ) );
	g_nativeStage.census = stageTimer.restart();

	/* ---- THE LIBRARY IS NOT REBUILT FOR NOTHING (lane PERF1, step 5) -----
	 *
	 * The `.lodo` is a pure function of four things: the base census, the three
	 * corpus hashes the bake record stores (load order, plugin corpus, object
	 * corpus) and the switch digest. The `--incremental` driver already REFUSES
	 * the whole run when the switch digest moves (src/nifcli.cpp), so by the
	 * time a write is offered the digest is known equal; the three hashes are
	 * compared here against the hex the record wrote last time, and the previous
	 * file is opened with a FULL payload check before one byte of it is trusted.
	 * The `.lodi` is still assembled from replay plus the dirty chunks either
	 * way -- only the library build is skipped.
	 *
	 * Two refusals are worth naming here rather than in a document:
	 *
	 *   occluders. The per-model occluder box the library build computes lives
	 *   in NEITHER file (the `.lodi` keeps only the writer's per-cell selection,
	 *   in world space, quantised), so a reused library has no box to offer and
	 *   the `.lodi` would differ. Occluders default ON, so the ruled pipeline
	 *   REBUILDS and says so; reuse pays on an occluders-off bake until the one
	 *   `.lodo` v5 field asked for in the lane report lands.
	 *
	 *   models. A mesh file edited on disk with no plugin change moves
	 *   `modelCorpusHash`, and NOTHING in the three recorded hashes sees it.
	 *   Reuse is keyed on the plugins, not on the meshes. Said plainly because
	 *   it is the hole a reader would otherwise find the hard way.
	 *
	 * The offer is consumed by the write that follows it: one arming, one
	 * write, and a second `lodgenNativeWrite` in the same process rebuilds. */
	QDir().mkpath( s.outDir );
	const QString ws = world.worldspaceEdid();
	const QString lodoPath = s.outDir + QChar( '/' ) + ws + QStringLiteral( ".lodo" );
	const QString lodiPath = s.outDir + QChar( '/' ) + ws + QStringLiteral( ".lodi" );
	/* The pair's directory is composed by the caller through
	 * lodgenFo4csWorldDir() (lane LAYOUT1, 2026-09-16); the census clause reads
	 * the root back out of the paths that were actually opened. */
	lodgenNoteLayoutFile( lodoPath );
	lodgenNoteLayoutFile( lodiPath );
	LodoHeader lh;
	QString err;

	/* What the library build fills and the tail reads, hoisted so that a REUSED
	 * library can fill the same names from the file instead of from the work. */
	LodoLibrary lib;
	std::vector<LodoMeshStats> meshStats;      // staged meshes; EMPTY under reuse
	std::vector<QString> meshStatPath;
	QHash<quint32, quint16> baseRow;           // formId -> row in the WRITTEN table
	//! SWAP1 (v6): (formId, MSWP) -> the variant row in the WRITTEN table
	QHash<QPair<quint32, quint32>, quint16> variantRow;
	/* SWAP1 census, filled by the library build (zero under reuse). */
	int swapPairsHit = 0, swapVariantMeshes = 0, swapVariantRows = 0, swapVariantLoadFailed = 0;
	int swapMissingRecord = 0, swapCnamRows = 0, swapUnreadable = 0, swapRefusedLoader = 0;
	/* Lane FIX1: the CNAM rows as the GAME applies them. The engine (1.10.155,
	 * when it applies an MSWP material swap) takes a row's colour-remap
	 * index only when it is below FLT_MAX, and writes it to the material's
	 * fLookupScale (the grayscale-to-palette row) only on a property with
	 * SLSF1 Greyscale_To_PaletteColor. So a CNAM on a material without that
	 * flag changes nothing on screen. `swapCnamApplied` counts the rows the
	 * game WOULD apply -- a palette-row change the library cannot carry (its
	 * materials have no palette path) and the census names as a defect;
	 * `swapCnamNoPalette` the rows the game ignores. */
	int swapCnamApplied = 0, swapCnamNoPalette = 0, swapCnamUnset = 0;
	/* Lane AO2 (overlay casters): per WRITTEN material row, how its shapes
	 * treat what is behind them. 0 = solid, 1 = OVERLAY (every shape on the
	 * row blends, or is a decal that tests: a stain sheet, a skybridge's glass;
	 * its texture alpha decides where it blocks a ray), 2 = alpha-TESTED only
	 * (fences, cards: solid, and since LODOPTIN1 only when their texture does not
	 * load or WW_AO_TEST_SOLID=1; otherwise row 1 at their own ref). Built from the shapes' own
	 * material facts -- the NIF alpha property and the BGSM/BGEM switches --
	 * never from a name. In memory only: the .lodo does not carry it, so a
	 * vertex-AO bake does not reuse a previous library (the reuse test below). */
	std::vector<quint8> matCaster;
	std::vector<const LodgenAoAlpha *> matAlpha;    //!< per row: the see-through row's alpha, else null
	int matOverlayRows = 0, matOverlayMixed = 0, matTestOnlyRows = 0, matOverlayModels = 0, matOverlayNoTex = 0;
	int matTestAlphaRows = 0, matTestNoTex = 0;   // LODOPTIN1: alpha-tested rows cast by texel / kept solid (no texture)
	QHash<QString, QSet<QString>> modelSwapKeys;     // plain model key -> its shapes' folded material keys
	int modelsLoaded = 0, modelsFailed = 0, modelsEmpty = 0;
	int basesWritten = 0, basesWithoutMesh = 0;
	int cardOnlyBases = 0;     //!< CARDLINK1: bases written with a card and no mesh
	QStringList failedModels, emptyModels;

	bool libraryReused = false;
	QString libraryWhy;
	{
		auto hex16 = []( quint64 v ) { return QString( "%1" ).arg( v, 16, 16, QChar( '0' ) ); };
		const NativeReuseOffer offer = reuseOffer();
		reuseOffer() = NativeReuseOffer();
		if ( !offer.armed )
			libraryWhy = QStringLiteral( "not offered: this is not an incremental bake" );
		else if ( s.occluders )
			libraryWhy = QStringLiteral( "occluders are on and the per-model box is in neither file" );
		else if ( s.vertexAo && s.placementAo && s.world && wwEnvStr( "WW_AO_OVERLAY_CASTERS" ) != QStringLiteral( "1" ) )
			libraryWhy = QStringLiteral( "vertex AO is on and which materials are see-through (blend, or a decal that tests) is in neither file" );
		else if ( offer.loadOrderHex != hex16( world.loadOrderHash() ) )
			libraryWhy = QStringLiteral( "the load order moved" );
		else if ( offer.pluginCorpusHex != hex16( world.vhgtCorpusHash() ) )
			libraryWhy = QStringLiteral( "the plugin corpus moved" );
		else if ( offer.objectCorpusHex != hex16( objHash ) )
			libraryWhy = QStringLiteral( "the object census moved" );
		else if ( !QFileInfo::exists( lodoPath ) )
			libraryWhy = QStringLiteral( "no previous .lodo beside the one this bake would write" );
		else if ( !lodoRead( lodoPath, &lh, &lib, true, &err ) )
			libraryWhy = QStringLiteral( "the previous .lodo did not read back: " ) + err;
		else if ( lh.loadOrderHash != world.loadOrderHash()
			|| lh.pluginCorpusHash != world.vhgtCorpusHash()
			|| lh.objectCorpusHash != objHash )
			libraryWhy = QStringLiteral( "the previous .lodo's own header disagrees with the record" );
		else if ( lh.cardCorpusHash != ( s.cardsLinked ? s.cardHash : 0 ) )
			libraryWhy = QStringLiteral( "the card arrays moved" );
		else if ( lib.chartStream.empty() == s.patchCharts )
			libraryWhy = s.patchCharts ? QStringLiteral( "--patch-charts is on and the previous .lodo has no chart stream" )
				: QStringLiteral( "--patch-charts is off and the previous .lodo carries a chart stream" );
		else
			libraryReused = true;
		if ( libraryReused ) {
			/* The base table is the read file's, so the row numbers the `.lodi`
			 * writes are the read file's row numbers, which is the whole point. */
			basesWritten = int( lib.bases.size() );
			for ( size_t i = 0; i < lib.bases.size(); i++ ) {
				if ( lib.bases[i].materialSwap )       // SWAP1: a variant row
					variantRow.insert( qMakePair( lib.bases[i].formId, lib.bases[i].materialSwap ), quint16( i ) );
				else
					baseRow.insert( lib.bases[i].formId, quint16( i ) );
			}
		} else {
			lib = LodoLibrary();
			lh = LodoHeader();
			err.clear();
		}
	}
	/* The reuse read is not free (a payload-checked open of the whole library),
	 * so it is BOOKED -- in the `models` cell, where the model load it replaces
	 * would have been. Under reuse `ladder` reads 0.0 s because no mesh was
	 * staged: an honest zero, not a missing number. */
	if ( libraryReused )
		g_nativeStage.models = stageTimer.restart();

	/* 2. Every model the bases name, loaded once, in path order. Tree-ness is
	 *    the chunk builder's own test (lodgenIsTreeModel, plus a TREE record)
	 *    so one definition of "tree" decides the sway channel. */
	struct Model
	{
		QString path;
		std::vector<NativeSrcShape> shapes;
		bool loaded = false;
		bool authoredEmpty = false;	//!< the NIF read and holds no geometry (vanilla's 262-byte lean-to LODs): nothing to draw, not a failure
		bool tree = false;
		float maxDist = 0.0f;
		bool anyAlpha = false, anyEmit = false;
		quint16 meshId = LODO_NO_MESH;
		/*! SWAP1 (v6): a MATERIAL-SWAP VARIANT of the model at `srcPath` -- the same
		 *  file loaded with `swap` applied to its shapes' materials. `path` then
		 *  carries the `|mswp:<8 hex>` suffix, so the mesh string says what it is. */
		bool variant = false;
		QString srcPath;
		LodgenMaterialSubst swap;
		//! v3: the occluder box fitted inside this model, in MODEL space at scale 1
		bool occOk = false;
		float occCentre[3] = { 0.0f, 0.0f, 0.0f };
		float occHalf[3] = { 0.0f, 0.0f, 0.0f };
		int occRefusal = NATIVE_OCC_NOT_WATERTIGHT;
	};
	/* v4 (lane NATIVE1c): THE FOUR MODEL SLOTS OF A BASE, in one place so the
	 * enumeration below and the base row further down cannot disagree about
	 * what the library is built from.
	 *
	 *   --library near (default): [ near MODL, MNAM 0, MNAM 1, MNAM 2 ]
	 *   --library mnam:           [ MNAM 0, MNAM 1, MNAM 2, MNAM 3 ]
	 *
	 * Under `near` the MNAM slots move ONE RUNG DOWN and MNAM 3 -- the coarsest
	 * authored LOD, which the stock bake draws only in the far ring -- falls off
	 * the end. That is the trade stated: the rung that was coarsest is given up
	 * for a rung that is the real mesh, and the ladder now has the room docs
	 * 3.5.4 measured it as lacking. A base with no near model keeps its MNAM
	 * slots in place rather than losing one, so nothing REGRESSES against the
	 * mnam arm; that case is counted (`basesWithoutNear`). */
	auto slotModels = [&]( const EsmLodBase & lb, QString out[4] ) {
		const bool haveNear = s.libraryNear && !lb.model.isEmpty();
		if ( haveNear ) {
			out[0] = lb.model;
			for ( int k = 1; k < 4; k++ )
				out[k] = lb.models[k - 1];
		} else {
			bool anyMnam = false;
			for ( int k = 0; k < 4; k++ ) {
				out[k] = lb.models[k];
				if ( !out[k].isEmpty() ) anyMnam = true;
			}
			if ( !anyMnam && s.proxyFallback && !lb.model.isEmpty() ) {
				out[0] = lb.model;
				return true;
			}
		}
		return haveNear;
	};

	QMap<QString, Model> models;      // key = folded path: the mesh table's sort order
	int basesWithoutNear = 0;
	if ( !libraryReused ) {
		for ( quint32 b : baseIds ) {
			const EsmLodBase & lb = world.lodBase( b );
			const bool treeRecord = std::memcmp( &lb.type, "TREE", 4 ) == 0;
			QString slot[4];
			if ( !slotModels( lb, slot ) && s.libraryNear )
				basesWithoutNear++;
			for ( int k = 0; k < 4; k++ ) {
				if ( slot[k].isEmpty() )
					continue;
				Model & m = models[foldPath( slot[k] )];
				if ( m.path.isEmpty() )
					m.path = slot[k];
				if ( treeRecord || lodgenIsTreeModel( slot[k] ) )
					m.tree = true;
			}
		}
		quint64 modelHash = Q_UINT64_C( 0xCBF29CE484222325 );
		QMap<QString, LodoMaterial> materialRows;          // key -> row (layer unassigned in v1)
		nativeArraySources().clear();
		QMap<QString, QString> materialString;

		/* ---- THE OBJECT PASS, FANNED OUT (lane PERF1, 2026-09-17) -------------
		 *
		 * Measured first, on the exe at launch: of an 81.2 s nine-chunk FO4CS bake,
		 * the library build is 62.8 s, and `models` -- this loop, which is a NIF
		 * parse and a vertex walk per model -- is 24.2 s of it. Nothing here reads
		 * another model, so the parse and the per-model arithmetic go wide.
		 *
		 * WHAT IS RETIRED IN JOB ORDER, and why each has to be:
		 *   * `modelHash`, an FNV-1a CHAIN over the folded path and then every
		 *     shape's vertex/triangle counts and position bytes. A chain is not
		 *     associative; folding per-model digests instead would give a different
		 *     number and that number is `modelCorpusHash` in the .lodo header, which
		 *     the bake record reads back. So the chain stays exactly where it was:
		 *     on one thread, in QMap order.
		 *   * `materialRows` / `materialString`, which are FIRST-WINS. A worker
		 *     cannot know what won globally, so it records the first use WITHIN its
		 *     own model, in shape order, and the retire does the global test in map
		 *     order. Same winner, same row, same string, every time.
		 *   * `modelsLoaded` / `modelsFailed` / `failedModels`, counters and a list
		 *     whose first eight entries are reported by path.
		 *
		 * What the worker owns outright is its own `Model`: the loaded shapes, the
		 * radius, the alpha and emit flags and the sway channel. The shared caches
		 * it reads -- `models` itself (by pointer, never by QMap::operator[], which
		 * would insert), the loader's data root -- are fixed before the fan-out and
		 * not written by anyone during it. The loader's own model cache is per
		 * THREAD as of this lane (src/features/far-lod/lodgen.cpp lodgenNativeLoadModel).
		 *
		 * The way back: `--threads 1`, where lodgenParallelFor is the plain loop. */
		struct ModelJob
		{
			const QString * key = nullptr;
			Model * m = nullptr;
			std::vector<QString> matKey;     // first use, in shape order, this model only
			std::vector<LodoMaterial> matRow;
			std::vector<QString> matStr;
			std::vector<LodgenArraySource> matSrc;   // what the arrays rerun needs to compose the layer
		};
		std::vector<ModelJob> modelJobs;
		modelJobs.reserve( size_t( models.size() ) );
		for ( auto it = models.begin(); it != models.end(); ++it ) {
			ModelJob j;
			j.key = &it.key();
			j.m = &it.value();
			modelJobs.push_back( std::move( j ) );
		}

		/* THE CAP, AND WHY IT IS FOUR. This stage is a NIF parse per model, and a
		 * parse is millions of small allocations against one process heap; measured
		 * on the nine-chunk region (seconds, `--threads`): 24.2 at 1, 18.8 at 2,
		 * 19.1 at 4, 24.0 at 6, 27.1 at 8, 33.9 at 16. Past four workers the stage
		 * is slower than the serial loop it replaced, so four is where it stops
		 * asking. The ladder pass below takes every thread it is given, because the
		 * same models measured 36.3, 19.7, 12.6, 10.4, 9.2, 8.3 there.
		 *
		 * The number is measured on ONE machine (bungo's: 16 logical cores, 31 GB).
		 * It is a ceiling, never a floor -- `--threads 1` is still one -- and the
		 * mechanism behind the curve is not proven, only its shape; report section
		 * 12 carries the row that asks whether it should be a switch. */
		auto loadJob = [&]( ModelJob & j ) {
			Model & m = *j.m;
			nativeNoteWorker();
			/* SWAP1: a variant loads its SOURCE file with the substitution applied
			 * before the material is resolved; only the stack loader knows how. */
			bool read = false;
			if ( m.variant )
				read = s.loader == lodgenNativeLoadModel
					&& lodgenNativeLoadModelSwapped( s.user, m.srcPath, m.swap, &m.shapes );
			else
				read = s.loader( s.user, m.path, &m.shapes );
			m.loaded = read && !m.shapes.empty();
			m.authoredEmpty = read && m.shapes.empty();
			if ( !m.loaded )
				return;
			/* THE OPT-INS (lane LODOPTIN1 / Wave 304): honor authored NIF/BGSM emission by default so
			 * emissive windows, signs, and streetlights emit into .lodo/.lodm far-emitters without
			 * requiring hand-authored per-material .lodm overrides; .lodm opt-ins can still add glow/sway. */
			for ( NativeSrcShape & sh : m.shapes ) {
				if ( s.loader == lodgenNativeLoadModel && s.user ) {
					const LodgenOptIns oi = lodgenSourceOptIns( *static_cast<const QString *>( s.user ), sh.matName, sh.tex0 );
					sh.ownEmit = sh.ownEmit || oi.glow;
					sh.glowFlag = sh.glowFlag || oi.glow;
					sh.optSway = oi.sway;
				} else {
					sh.optSway = true;
				}
			}
			for ( NativeSrcShape & sh : m.shapes ) {
				const quint32 nv = quint32( sh.geom.pos.size() / 3 );
				for ( quint32 v = 0; v < nv; v++ ) {
					const float * p = &sh.geom.pos[v * 3];
					m.maxDist = std::max( m.maxDist, std::sqrt( p[0] * p[0] + p[1] * p[1] + p[2] * p[2] ) );
				}
				m.anyAlpha = m.anyAlpha || sh.hasAlpha;
				m.anyEmit = m.anyEmit || shapeEmits( sh );
				const QString key = materialKey( sh );
				bool seenHere = false;
				for ( const QString & k : j.matKey )
					if ( k == key ) { seenHere = true; break; }
				if ( !seenHere ) {
					LodoMaterial row;
					std::memset( &row, 0, sizeof( row ) );
					row.arrayClass = 0;
					row.arraySet = 0;
					row.layer = LODO_NO_LAYER;          // the arrays pass (lane OBJM) assigns these
					row.family = LODO_FAMILY_LEGACY;
					row.alphaThreshold = sh.hasAlpha ? sh.alphaThreshold : 0;
					row.flags = quint8( ( shapeEmits( sh ) ? LODO_MAT_EMITS : 0 ) | ( m.tree ? LODO_MAT_TREE : 0 ) );
					row.emissiveScale = shapeEmits( sh ) ? sh.emitMult : 0.0f;
					j.matKey.push_back( key );
					j.matRow.push_back( row );
					// v1: the string is the SOURCE material, or the diffuse when the shape names none
					j.matStr.push_back( sh.matName.isEmpty() ? sh.tex0 : sh.matName );
					LodgenArraySource src;
					src.material = sh.matName; src.tex0 = sh.tex0; src.tex1 = sh.tex1; src.tex7 = sh.tex7;
					src.smoothness = sh.smoothness; src.specMult = sh.specMult;
					for ( int c = 0; c < 3; c++ )
						src.emitColor[c] = sh.emitColor[c];
					src.emitMult = sh.emitMult; src.ownEmit = sh.ownEmit; src.alphaTested = sh.hasAlpha;
					j.matSrc.push_back( src );
				}
			}
			// sway, the chunk builder's law, over ALL the model's shapes in its own space
			float zMin = 3.4e38f, zMax = -3.4e38f, radius = 0.0f;
			for ( const NativeSrcShape & sh : m.shapes )
				for ( size_t v = 0; v + 2 < sh.geom.pos.size(); v += 3 ) {
					zMin = std::min( zMin, sh.geom.pos[v + 2] );
					zMax = std::max( zMax, sh.geom.pos[v + 2] );
					radius = std::max( radius, std::sqrt( sh.geom.pos[v] * sh.geom.pos[v] + sh.geom.pos[v + 1] * sh.geom.pos[v + 1] ) );
				}
			const float span = zMax - zMin;
			for ( NativeSrcShape & sh : m.shapes ) {
				const size_t nv = sh.geom.pos.size() / 3;
				sh.geom.sway.assign( nv, 0 );
				if ( !m.tree || span <= 1.0e-4f || !sh.optSway )
					continue;
				for ( size_t v = 0; v < nv; v++ ) {
					const float * p = &sh.geom.pos[v * 3];
					const float hF = std::clamp( ( p[2] - zMin ) / span, 0.0f, 1.0f );
					const float rF = radius > 1.0e-4f ? std::clamp( std::sqrt( p[0] * p[0] + p[1] * p[1] ) / radius, 0.0f, 1.0f ) : 0.0f;
					sh.geom.sway[v] = quint8( std::clamp( int( std::lround( hF * hF * ( 0.35f + 0.65f * rF ) * 255.0f ) ), 0, 255 ) );
				}
			}
		};
		lodgenParallelFor( int( modelJobs.size() ), [&]( int i ) {
			loadJob( modelJobs[size_t( i )] );
		}, NATIVE_MODEL_WORKER_CAP );

		/* ---- SWAP1 (v6): THE MATERIAL-SWAP VARIANTS -------------------------
		 *
		 * bungo 2026-09-25: "these towers still look grey, compare the vanilla
		 * lod towers to these". The Creation Kit applies a placement's material
		 * swap to its LOD model when it bakes the atlas (lane TOWER1), so one kit
		 * piece stands in the stock LOD in several colourways; the library had one.
		 *
		 * For every (base, MSWP) pair the census met, in ascending (MSWP, base)
		 * order: a slot whose LOADED plain model has a shape whose material an
		 * MSWP row names (BNAM, folded after `materials\`) gets a VARIANT model --
		 * the same file loaded with those rows applied -- keyed
		 * `<folded path>|mswp:<8 hex>` with the LOWEST MSWP giving that exact
		 * substitution, so two swaps that do the same thing to a model share one
		 * mesh. A pair with at least one hit slot gets a variant base row. A
		 * worldspace with no hit adds nothing here, and every byte below is
		 * the v5 build's. */
		std::map<quint32, std::vector<std::pair<quint32, std::array<QString, 4>>>> variantsOf;
		std::vector<ModelJob> variantJobs;
		QHash<QString, QPair<QString, float>> cnamRowsForGame;
		{
			for ( auto it = models.begin(); it != models.end(); ++it ) {
				if ( !it.value().loaded )
					continue;
				QSet<QString> & ks = modelSwapKeys[it.key()];
				for ( const NativeSrcShape & sh : it.value().shapes )
					if ( !sh.matName.isEmpty() )
						ks.insert( lodgenMaterialSwapKey( sh.matName ) );
			}
			std::vector<std::pair<quint32, quint32>> order;       // (MSWP, base)
			for ( const auto & pr : swapPairs )
				order.push_back( std::make_pair( pr.second, pr.first ) );
			std::sort( order.begin(), order.end() );
			QHash<QString, QString> variantBySig;
			QSet<QString> cnamHit;
			QHash<QString, QPair<QString, float>> cnamHitRow;   // hit -> (replacement key, CNAM)
			std::vector<QString> newVariantKeys;
			for ( const auto & ow : order ) {
				const quint32 w = ow.first, b = ow.second;
				const EsmMaterialSwap & mw = world.materialSwap( w );
				if ( !mw.exists ) {
					swapMissingRecord++;
					continue;
				}
				QMap<QString, QString> subst;       // folded BNAM -> SNAM as stored; the first row wins
				QHash<QString, float> cnamKeys;
				for ( const EsmMaterialSubst & row : mw.rows ) {
					const QString k = lodgenMaterialSwapKey( row.original );
					if ( k.isEmpty() || row.replacement.isEmpty() || subst.contains( k ) )
						continue;
					subst.insert( k, row.replacement );
					if ( row.hasColorRemap )
						cnamKeys.insert( k, row.colorRemap );
				}
				QString slot[4];
				slotModels( world.lodBase( b ), slot );
				std::array<QString, 4> keys;
				bool anyHit = false;
				for ( int k = 0; k < 4; k++ ) {
					if ( slot[k].isEmpty() )
						continue;
					const QString pk = foldPath( slot[k] );
					keys[size_t( k )] = pk;
					auto mk = modelSwapKeys.constFind( pk );
					if ( mk == modelSwapKeys.constEnd() )
						continue;               // the plain model did not load: nothing to vary
					LodgenMaterialSubst hits;
					QString sig;
					for ( auto sit = subst.constBegin(); sit != subst.constEnd(); ++sit ) {
						if ( !mk->contains( sit.key() ) )
							continue;
						/* CNAM is counted on every row naming a LOD material, a row naming
						 * itself (a colour-remap-only row) included: that colour is dropped. */
						const QString rk = lodgenMaterialSwapKey( sit.value() );
						if ( cnamKeys.contains( sit.key() ) ) {
							const QString hk = QString( "%1:%2" ).arg( w, 8, 16, QChar( '0' ) ).arg( sit.key() );
							cnamHit.insert( hk );
							cnamHitRow.insert( hk, qMakePair( rk, cnamKeys.value( sit.key() ) ) );
						}
						if ( rk == sit.key() )
							continue;           // a row naming itself changes no material
						hits.append( qMakePair( sit.key(), sit.value() ) );
						sig += sit.key() + QChar( '>' ) + rk + QChar( '\n' );
					}
					if ( hits.isEmpty() )
						continue;
					anyHit = true;
					const QString sigKey = pk + QChar( '\n' ) + sig;
					auto vb = variantBySig.constFind( sigKey );
					if ( vb != variantBySig.constEnd() ) {
						keys[size_t( k )] = vb.value();
						continue;
					}
					const QString suffix = QString( "|mswp:%1" ).arg( w, 8, 16, QChar( '0' ) );
					const QString vk = pk + suffix;
					const auto pm = models.constFind( pk );
					Model vm;
					vm.variant = true;
					vm.srcPath = pm.value().path;
					vm.path = pm.value().path + suffix;
					vm.swap = hits;
					vm.tree = pm.value().tree;
					models.insert( vk, vm );
					variantBySig.insert( sigKey, vk );
					newVariantKeys.push_back( vk );
					keys[size_t( k )] = vk;
				}
				if ( !anyHit )
					continue;
				swapPairsHit++;
				variantsOf[b].push_back( std::make_pair( w, keys ) );
			}
			swapCnamRows = cnamHit.size();
			cnamRowsForGame = cnamHitRow;
			swapVariantMeshes = int( newVariantKeys.size() );
			variantJobs.reserve( newVariantKeys.size() );
			for ( const QString & vk : newVariantKeys ) {
				auto it = models.find( vk );
				ModelJob j;
				j.key = &it.key();
				j.m = &it.value();
				variantJobs.push_back( std::move( j ) );
			}
		}
		if ( !variantJobs.empty() )
			lodgenParallelFor( int( variantJobs.size() ), [&]( int i ) {
				loadJob( variantJobs[size_t( i )] );
			}, NATIVE_MODEL_WORKER_CAP );
		for ( const ModelJob & j : variantJobs ) {
			const Model & m = *j.m;
			if ( !m.loaded ) {
				swapVariantLoadFailed++;
				if ( s.loader != lodgenNativeLoadModel )
					swapRefusedLoader++;
				continue;
			}
			/* a replacement that did not resolve: the shape kept a material
			 * name it could not read, so it draws the fallback */
			QSet<QString> replaced;
			for ( const auto & h : m.swap )
				replaced.insert( lodgenMaterialSwapKey( h.second ) );
			for ( const NativeSrcShape & sh : m.shapes )
				if ( sh.matUnreadable && replaced.contains( lodgenMaterialSwapKey( sh.matName ) ) )
					swapUnreadable++;
		}

		/* Lane FIX1: each CNAM hit against the game's rule. The replacement
		 * material's flag is read from the loaded shapes (plain and variant) that
		 * carry it; a material no loaded shape carries counts as unflagged. */
		if ( !cnamRowsForGame.isEmpty() ) {
			QSet<QString> g2pMats;
			for ( auto it = models.cbegin(); it != models.cend(); ++it )
				if ( it.value().loaded )
					for ( const NativeSrcShape & sh : it.value().shapes )
						if ( sh.g2p && !sh.matName.isEmpty() )
							g2pMats.insert( lodgenMaterialSwapKey( sh.matName ) );
			for ( auto it = cnamRowsForGame.cbegin(); it != cnamRowsForGame.cend(); ++it ) {
				if ( !( it.value().second < std::numeric_limits<float>::max() ) )
					swapCnamUnset++;
				else if ( g2pMats.contains( it.value().first ) )
					swapCnamApplied++;
				else
					swapCnamNoPalette++;
			}
		}

		/* retired in MAP order (which was job order before SWAP1, and still is
		 * for a worldspace with no variant): the hash chain, the first-wins
		 * material table, the counters */
		QHash<const Model *, const ModelJob *> jobOf;
		for ( const ModelJob & j : modelJobs )
			jobOf.insert( j.m, &j );
		for ( const ModelJob & j : variantJobs )
			jobOf.insert( j.m, &j );
		for ( auto mit = models.cbegin(); mit != models.cend(); ++mit ) {
			const ModelJob & j = *jobOf.value( &mit.value() );
			const Model & m = *j.m;
			if ( !m.loaded ) {
				if ( m.authoredEmpty ) {
					modelsEmpty++;
					if ( emptyModels.size() < 8 )
						emptyModels << m.path;
				} else {
					modelsFailed++;
					if ( failedModels.size() < 8 )
						failedModels << m.path;
				}
				continue;
			}
			modelsLoaded++;
			modelHash = fnvStr( modelHash, *j.key );
			for ( const NativeSrcShape & sh : m.shapes ) {
				const quint32 nv = quint32( sh.geom.pos.size() / 3 ), nt = quint32( sh.geom.tris.size() / 3 );
				modelHash = fnv( modelHash, nv );
				modelHash = fnv( modelHash, nt );
				modelHash = lodoFnv1a64( sh.geom.pos.data(), sh.geom.pos.size() * sizeof( float ), modelHash );
			}
			for ( size_t k = 0; k < j.matKey.size(); k++ ) {
				if ( materialRows.contains( j.matKey[k] ) )
					continue;
				materialRows.insert( j.matKey[k], j.matRow[k] );
				materialString.insert( j.matKey[k], j.matStr[k] );
				nativeArraySources().push_back( j.matSrc[k] );
			}
		}

		{
			QMutexLocker lock( &g_nativeWorkerMutex );
			g_nativeStage.modelWorkers = g_nativeWorkerIds.size();
			g_nativeWorkerIds.clear();          // the ladder pass is counted on its own
		}
		g_nativeStage.models = stageTimer.restart();

		/* 3. The library: materials sorted by (family, class, set, layer, string),
		 *    then meshes in path order. */
		// v2: every emitted mesh is in GPU cache order (bungo 2026-09-11 08:2x).
		lib.flags |= LODO_FLAG_CACHE_ORDER;
		// v3: the cluster ladder, unless the exact way back asked for one level
		if ( s.ladder )
			lib.flags |= LODO_FLAG_LADDER;
		// v4: the two ladder knobs travel to the library unchanged (lane NATIVE1c)
		lib.ladderFoliage = s.ladderFoliage;
		lib.silhouetteMin = s.silhouetteMin;
		lib.worldspaceEdid = world.worldspaceEdid();
		lib.loadOrderHash = world.loadOrderHash();
		lib.pluginCorpusHash = world.vhgtCorpusHash();
		lib.objectCorpusHash = objHash;
		lib.modelCorpusHash = modelHash;
		// CARDLINK1: the proposed R19 hash over the linked arrays, 0 when none were linked
	lib.cardCorpusHash = s.cardsLinked ? s.cardHash : 0;
		lib.addString( QString() );
		{
			std::vector<QString> keys;
			for ( auto it = materialRows.constBegin(); it != materialRows.constEnd(); ++it )
				keys.push_back( it.key() );
			std::sort( keys.begin(), keys.end(), [&]( const QString & a, const QString & b ) {
				const LodoMaterial & A = materialRows[a];
				const LodoMaterial & B = materialRows[b];
				return std::make_tuple( A.family, A.arrayClass, A.arraySet, A.layer, foldPath( materialString[a] ) )
					< std::make_tuple( B.family, B.arrayClass, B.arraySet, B.layer, foldPath( materialString[b] ) );
			} );
			if ( keys.size() > 0xFFFF )
				return fail( QString( "%1 distinct materials; the u16 materialId holds 65,535" ).arg( keys.size() ) );
			QHash<QString, quint16> materialId;
			for ( size_t i = 0; i < keys.size(); i++ ) {
				LodoMaterial row = materialRows[keys[i]];
				row.lodmStringOffset = lib.addString( materialString[keys[i]] );
				lib.materials.push_back( row );
				materialId.insert( keys[i], quint16( i ) );
			}
			/* ---- THE LADDER PASS, FANNED OUT (lane PERF1, 2026-09-17) --------
			 *
			 * Step 1 measured this at 36.4 s of a 62.8 s library build -- the single
			 * biggest stage of an FO4CS bake. It is per-mesh work: welding, cluster
			 * formation, the ladder's simplification and the occluder fit all read
			 * ONE model's shapes and the library's fixed head (flags, the two ladder
			 * knobs, the finished material table).
			 *
			 * `lodoAppendMesh` cannot be called from a worker, because it appends
			 * into the six shared tables and its ids are positions in them. So the
			 * worker calls `lodoStageMesh`, which runs the identical code against a
			 * PRIVATE library carrying that same fixed head, and the retire calls
			 * `lodoMergeStagedMesh`, which rebases the staged rows (cluster range,
			 * vertex base, parent range, mesh id, the model string) into `lib` in
			 * ascending job order. Mesh ids, append order and the string table are
			 * therefore what the serial loop produced, byte for byte.
			 *
			 * IN BATCHES, because a staged library is held until it is merged:
			 * staging all ~3,000 meshes at once would hold the whole .lodo twice for
			 * no gain, while a batch holds a few dozen megabytes. The batch is also
			 * where the shadow-caster refusal and the alpha flag are applied, in
			 * order, so the FIRST failing model in map order is the one that speaks
			 * -- as it was when the loop was serial.
			 *
			 * `proto` is a COPY taken before the fan-out. A worker must not read
			 * `lib` while the retire writes it, and the staged build needs only the
			 * head, never a row another mesh put there. */
			LodoLibrary proto;
			proto.flags = lib.flags;
			proto.ladderFoliage = lib.ladderFoliage;
			proto.silhouetteMin = lib.silhouetteMin;
			proto.materials = lib.materials;
			proto.worldspaceEdid = lib.worldspaceEdid;

			std::vector<Model *> ladderModels;
			for ( auto it = models.begin(); it != models.end(); ++it )
				if ( it.value().loaded )
					ladderModels.push_back( &it.value() );

			/* Lane AO2 (overlay casters): which rows are SEE-THROUGH, serially,
			 * before the fan-out. A shape is see-through when its material blends
			 * (NIF alpha property bit 0, or the BGSM/BGEM switch) or is a decal that
			 * tests; its diffuse alpha then decides, texel by texel, where it blocks
			 * a ray (src/features/far-lod/lodgenao.h, LodgenAoAlpha). One row can gather shapes of
			 * several models (the key has no blend bit), so a row is see-through only
			 * when EVERY shape on it is; a row with both kinds stays solid and is
			 * counted. A row whose texture does not load stays solid and is counted. */
			const bool overlayCastLib = wwEnvStr( "WW_AO_OVERLAY_CASTERS" ) == QStringLiteral( "1" );
			const bool testSolidLib = overlayCastLib || wwEnvStr( "WW_AO_TEST_SOLID" ) == QStringLiteral( "1" );
			{
				std::vector<quint8> anyOver( lib.materials.size(), 0 ), anySolid( lib.materials.size(), 0 ), anyTest( lib.materials.size(), 0 );
				std::vector<quint8> anyPlain( lib.materials.size(), 0 );   // LODOPTIN1: a shape that neither blends nor tests
				std::vector<const NativeSrcShape *> first( lib.materials.size(), nullptr ), firstTest( lib.materials.size(), nullptr );
				for ( const Model * pm : ladderModels )
					for ( const NativeSrcShape & sh : pm->shapes ) {
						const quint16 mid = materialId.value( materialKey( sh ), 0xFFFF );
						if ( mid >= lib.materials.size() )
							continue;
						const NearShapeFacts & f = sh.nearFacts;
						if ( f.alphaBlend || ( f.decal && f.alphaTest ) ) {
							anyOver[mid] = 1;
							if ( !first[mid] )
								first[mid] = &sh;
						} else {
							anySolid[mid] = 1;
							if ( !f.alphaTest )
								anyPlain[mid] = 1;
						}
						if ( f.alphaTest ) {
							anyTest[mid] = 1;
							if ( !firstTest[mid] )
								firstTest[mid] = &sh;
						}
					}
				const QString * dataRoot = s.loader == lodgenNativeLoadModel ? static_cast<const QString *>( s.user ) : nullptr;
				matCaster.assign( lib.materials.size(), 0 );
				matAlpha.assign( lib.materials.size(), nullptr );
				for ( size_t i = 0; i < lib.materials.size(); i++ ) {
					if ( anyOver[i] && !anySolid[i] ) {
						const NativeSrcShape & sh = *first[i];
						const QString tex = sh.tex0.isEmpty() ? sh.effectTex0 : sh.tex0;
						const quint8 ref = sh.nearFacts.alphaTest ? sh.nearFacts.alphaRef : quint8( 128 );
						matAlpha[i] = ( dataRoot && !overlayCastLib ) ? lodgenAoAlphaMap( *dataRoot, tex, ref ) : nullptr;
						if ( matAlpha[i] ) {
							matCaster[i] = 1;
							matOverlayRows++;
							continue;
						}
						if ( !overlayCastLib )
							matOverlayNoTex++;
					} else if ( anyOver[i] ) {
						matOverlayMixed++;
					}
					/* LODOPTIN1 (12-06): an alpha-TESTED row (every shape on it tests, none blends or is plain
					 * opaque: the pylon's lattice cards) blocks a ray only where its diffuse alpha passes the test,
					 * at the shape's own ref, like the see-through rows above. Cast solid, a lattice tower hid its
					 * own sky: baked min(AO, sky) 0.25 on the far pylons against 0.87 on the trees beside them, and
					 * the sides turned from the sun drew near black. WW_AO_TEST_SOLID=1 casts them solid (refuter). */
					if ( anyTest[i] && !anyOver[i] && !anyPlain[i] && !testSolidLib && dataRoot && firstTest[i] ) {
						const NativeSrcShape & sh = *firstTest[i];
						const QString tex = sh.tex0.isEmpty() ? sh.effectTex0 : sh.tex0;
						matAlpha[i] = lodgenAoAlphaMap( *dataRoot, tex, sh.nearFacts.alphaRef );
						if ( matAlpha[i] ) {
							matCaster[i] = 1;
							matTestAlphaRows++;
							continue;
						}
						matTestNoTex++;
					}
					if ( anyTest[i] ) {
						matCaster[i] = 2;
						matTestOnlyRows++;
					}
				}
				// the models whose own selfAO the rule reaches: see-through AND solid shapes in one model
				for ( const Model * pm : ladderModels ) {
					bool o = false, so = false;
					for ( const NativeSrcShape & sh : pm->shapes ) {
						const quint16 mid = materialId.value( materialKey( sh ), 0xFFFF );
						( mid < matCaster.size() && matCaster[mid] == 1 ? o : so ) = true;
					}
					if ( o && so )
						matOverlayModels++;
				}
			}

			struct LadderJob
			{
				LodoLibrary staged;
				LodoMeshStats ms;
				QString err;
				bool ok = false;
			};
			const size_t batchCap = 256;
			std::vector<LadderJob> batch;
			for ( size_t base = 0; base < ladderModels.size(); base += batchCap ) {
				const size_t count = std::min( batchCap, ladderModels.size() - base );
				batch.clear();
				batch.resize( count );
				lodgenParallelFor( int( count ), [&]( int i ) {
					Model & m = *ladderModels[base + size_t( i )];
					LadderJob & j = batch[size_t( i )];
					nativeNoteWorker();
					std::vector<LodoSrcShape> src;
					src.reserve( m.shapes.size() );
					for ( NativeSrcShape & sh : m.shapes ) {
						sh.geom.materialId = materialId.value( materialKey( sh ) );
						// lane AO2: a see-through row blocks the model's own selfAO rays only where it is opaque
						sh.geom.aoAlpha = sh.geom.materialId < matAlpha.size() ? matAlpha[sh.geom.materialId] : nullptr;
						src.push_back( sh.geom );
					}
					j.ok = lodoStageMesh( j.staged, proto, src, m.path, &j.err, &j.ms );
					if ( !j.ok )
						return;
					/* v3: THE OCCLUDER BOX for this model, in its own space at scale 1.
					 * `ms.boundarySource == 0` is the watertight test -- the same
					 * boundary-edge count the shadow-caster rule reads, so one
					 * measurement serves both -- and it is the gate that keeps ray
					 * parity meaningful. */
					if ( s.occluders ) {
						std::vector<float> soupPos;
						std::vector<quint32> soupTris;
						for ( const LodoSrcShape & sh : src ) {
							const quint32 vbase = quint32( soupPos.size() / 3 );
							soupPos.insert( soupPos.end(), sh.pos.begin(), sh.pos.end() );
							for ( quint32 t : sh.tris )
								soupTris.push_back( vbase + t );
						}
						m.occRefusal = fitOccluderBox( soupPos, soupTris, j.ms.boundarySource == 0,
							m.occCentre, m.occHalf );
						m.occOk = ( m.occRefusal == NATIVE_OCC_OK );
					}
				} );
				for ( size_t i = 0; i < count; i++ ) {
					Model & m = *ladderModels[base + i];
					LadderJob & j = batch[i];
					if ( !j.ok )
						return fail( j.err );
					QString mergeErr;
					if ( !lodoMergeStagedMesh( lib, j.staged, m.path, &m.meshId, &mergeErr ) )
						return fail( mergeErr );
					meshStats.push_back( j.ms );
					meshStatPath.push_back( m.path );
					/* THE SHADOW-CASTER REFUSAL (bungo 2026-09-11 08:3x). The emitter
					 * does not decimate, so the emitted silhouette must equal the
					 * source's exactly; anything else means a triangle was lost between
					 * the loader and the clusters, and a lost triangle is a hole a far
					 * shadow leaks through. */
					if ( j.ms.boundaryEmitted > j.ms.boundarySource )
						return fail( QString( "%1: the emitted mesh has %2 boundary edges against the source's %3 -- "
							"the emit opened the silhouette and this object is a shadow caster" )
							.arg( m.path ).arg( j.ms.boundaryEmitted ).arg( j.ms.boundarySource ) );
					LodoMesh & row = lib.meshes.back();
					if ( m.anyAlpha )
						row.flags |= LODO_MESH_ANY_ALPHA;
				}
			}
			batch.clear();
		}
		g_nativeStage.ladder = stageTimer.restart();
		/* SWAP1: ONE ROW BUILDER for the plain row and its variants. `keys` are
		 * the `models` keys of the four slots (empty = none): the folded slot
		 * paths for the plain row, the variant meshes where a variant's slot was
		 * hit. False = the row is not written (no mesh and no card); `cardOnly`
		 * says a card stood in for a mesh. The plain path is the v5 code. */
		auto fillRow = [&]( quint32 b, const EsmLodBase & lb, quint32 modelOff, const QString keys[4],
			LodoBase & row, bool & cardOnly ) -> bool {
			std::memset( &row, 0, sizeof( row ) );
			cardOnly = false;
			row.formId = b;
			row.modelStringOffset = modelOff;
			row.cardLayer = s.cardLayerOf.value( b, LODO_NO_CARD );
			bool any = false, tree = std::memcmp( &lb.type, "TREE", 4 ) == 0, alpha = false;
			float radius = 0.0f;
			for ( int k = 0; k < 4; k++ ) {
				row.rep[k] = LODO_NO_MESH;
				if ( keys[k].isEmpty() )
					continue;
				const auto mi = models.constFind( keys[k] );
				if ( mi == models.constEnd() || !mi.value().loaded )
					continue;
				const Model & m = mi.value();
				row.rep[k] = m.meshId;
				any = true;
				tree = tree || m.tree;
				alpha = alpha || m.anyAlpha;
				radius = std::max( radius, m.maxDist );
			}
			/* v4, THE FIRST HEADER WORD (plan 5 row 2, census 6.3 item 2): the
			 * base's FULL-DETAIL triangle count, over the DISTINCT meshes its slots
			 * name -- a base whose four slots all resolve to one mesh counts that
			 * mesh once, which is why this is not a sum over `k`. Level-0 clusters
			 * only: the ladder's coarse levels are not full detail. The reader
			 * RECOUNTS it from the rows rather than believing it. */
			row.fullTriangles = 0;
			{
				quint16 seen[4] = { LODO_NO_MESH, LODO_NO_MESH, LODO_NO_MESH, LODO_NO_MESH };
				int ns = 0;
				for ( int k = 0; k < 4; k++ ) {
					if ( row.rep[k] == LODO_NO_MESH )
						continue;
					bool dup = false;
					for ( int j = 0; j < ns; j++ )
						dup = dup || seen[j] == row.rep[k];
					if ( dup )
						continue;
					seen[ns++] = row.rep[k];
					const LodoMesh & bm = lib.meshes[row.rep[k]];
					for ( quint32 c = bm.clusterFirst; c < bm.clusterFirst + bm.clusterCount; c++ )
						if ( lib.clusterLods[c].level == 0 )
							row.fullTriangles += lib.clusters[c].triangleCount;
				}
			}
			/* THE CARD (lane CARDLINK1): the layer the link found for this base,
			 * or 0xFFFF. A base whose slots loaded nothing but which has a card is
			 * WRITTEN -- docs 4.4's "no mesh in any slot must have a cardLayer" --
			 * with the card's own bound radius; without a card it is left out as
			 * before. A variant row keeps its base's card: the card shows the
			 * unswapped colours (SWAP1, reported). */
			if ( row.cardLayer != LODO_NO_CARD && !( radius > 0.0f ) ) {
				radius = s.cardRadiusOf.value( b, 0.0f );
				if ( !any && radius > 0.0f )
					cardOnly = true;
			}
			if ( ( !any && row.cardLayer == LODO_NO_CARD ) || !( radius > 0.0f ) )
				return false;
			row.flags = quint16( ( tree ? LODO_BASE_TREE : 0 ) | ( alpha ? LODO_BASE_ANY_ALPHA : 0 ) | ( any ? LODO_BASE_ANY_MESH : 0 ) );
			row.boundRadius = radius;
			return true;
		};
		for ( quint32 b : baseIds ) {
			const EsmLodBase & lb = world.lodBase( b );
			QString slot[4], keys[4];
			slotModels( lb, slot );
			for ( int k = 0; k < 4; k++ )
				if ( !slot[k].isEmpty() )
					keys[k] = foldPath( slot[k] );
			LodoBase row;
			bool cardOnly = false;
			const quint32 modelOff = lib.addString( lb.model );
			if ( !fillRow( b, lb, modelOff, keys, row, cardOnly ) ) {
				basesWithoutMesh++;         // no slot loaded: the stock bake draws nothing for it either
				continue;
			}
			if ( cardOnly )
				cardOnlyBases++;
			baseRow.insert( b, quint16( lib.bases.size() ) );
			lib.bases.push_back( row );
			basesWritten++;
			/* SWAP1 (v6): the base's variant rows, right after it, ascending MSWP. */
			const auto vo = variantsOf.find( b );
			if ( vo == variantsOf.end() )
				continue;
			for ( const auto & v : vo->second ) {
				QString vkeys[4];
				for ( int k = 0; k < 4; k++ ) {
					vkeys[k] = v.second[size_t( k )];
					const auto vm = models.constFind( vkeys[k] );
					if ( !vkeys[k].isEmpty() && ( vm == models.constEnd() || !vm.value().loaded ) )
						vkeys[k] = keys[k];     // the variant did not load: that slot stays plain
				}
				LodoBase vrow;
				bool vCardOnly = false;
				if ( !fillRow( b, lb, modelOff, vkeys, vrow, vCardOnly ) )
					continue;
				if ( std::memcmp( vrow.rep, row.rep, sizeof( row.rep ) ) == 0 )
					continue;                   // every hit slot fell back: the plain row serves
				vrow.materialSwap = v.first;
				vrow.flags |= LODO_BASE_SWAPPED;
				variantRow.insert( qMakePair( b, v.first ), quint16( lib.bases.size() ) );
				lib.bases.push_back( vrow );
				swapVariantRows++;
			}
		}
		if ( lib.bases.size() > size_t( LODI_BASE_MAX ) + 1 )
			return fail( QString( "%1 base rows (%2 of them material-swap variants); the u16 baseId holds 65,536" )
				.arg( lib.bases.size() ).arg( swapVariantRows ) );
	}
	if ( lib.bases.empty() )
		return fail( QStringLiteral( "no base of the census loaded a LOD model; nothing to write" ) );

	/* THE DRAW RANK (bungo 2026-09-11 08:1x, "5 sounds good" -- instances
	 * pre-sorted by mesh then material). One rank per DISTINCT (primary mesh,
	 * that mesh's first material) pair, ascending, so the rank orders
	 * instances by mesh and then by material exactly as he asked. The primary
	 * mesh is `rep[0]`, the finest slot the base fills, because that is what a
	 * near-field consumer binds; a base whose rep[0] is empty takes its first
	 * filled slot, and one with no mesh at all sorts last (0xFFFF, 0xFFFF).
	 * It is a pure function of baseId, which is what lets the `.lodi` reader
	 * check the sort without opening the `.lodo`. */
	std::vector<quint16> baseDrawKey( lib.bases.size(), 0 );
	{
		std::vector<std::pair<quint16, quint16>> pairs( lib.bases.size() );
		for ( size_t i = 0; i < lib.bases.size(); i++ ) {
			quint16 mid = LODO_NO_MESH;
			for ( int k = 0; k < 4 && mid == LODO_NO_MESH; k++ )
				mid = lib.bases[i].rep[k];
			quint16 mat = 0xFFFF;
			if ( mid != LODO_NO_MESH ) {
				const LodoMesh & m = lib.meshes[mid];
				if ( m.clusterCount )
					mat = lib.clusters[m.clusterFirst].materialId;
			}
			pairs[i] = std::make_pair( mid, mat );
		}
		std::vector<std::pair<quint16, quint16>> distinct = pairs;
		std::sort( distinct.begin(), distinct.end() );
		distinct.erase( std::unique( distinct.begin(), distinct.end() ), distinct.end() );
		if ( distinct.size() > 0xFFFF )
			return fail( QString( "%1 distinct (mesh, material) draw pairs; the u16 drawKey holds 65,535" )
				.arg( distinct.size() ) );
		for ( size_t i = 0; i < pairs.size(); i++ )
			baseDrawKey[i] = quint16( std::lower_bound( distinct.begin(), distinct.end(), pairs[i] ) - distinct.begin() );
	}
	g_nativeStage.bases = stageTimer.restart();
	/* Under reuse the previous file IS the new file: not rewritten, not
	 * touched, not even opened again -- `lh` is the header the reuse read
	 * gave back, so every census clause below reads the same numbers it
	 * would have read from a fresh write. */
	/* LODP1: the chart stream, cut from the finished library just before it
	 * is written. Under reuse the read file already carries it (the reuse
	 * chain refused a file that disagrees with the switch). */
	quint64 pcMeshes = 0, pcCharts = 0, pcTreeMeshes = 0, pcMaxCharts = 0;
	if ( s.patchCharts && !libraryReused ) {
		std::vector<quint8> meshCharts;
		if ( !lodpChartStream( lib, &lib.chartStream, &meshCharts, &err ) )
			return fail( QStringLiteral( "patch charts: " ) + err );
	}
	if ( s.patchCharts ) {
		for ( quint32 mi = 0; mi < lib.meshes.size(); mi++ ) {
			const LodoMesh & m = lib.meshes[mi];
			int top = -1;
			bool tree = false;
			for ( quint32 c = m.clusterFirst; c < m.clusterFirst + m.clusterCount; c++ )
				for ( int t = 0; t < lib.clusters[c].triangleCount; t++ ) {
					quint8 v = lib.chartStream[size_t( c ) * LODO_CHART_STRIDE + size_t( t )];
					if ( v == LODP_CHART_FOLIAGE )
						tree = true;
					else if ( v <= LODP_CHART_MAX )
						top = std::max( top, int( v ) );
				}
			pcMeshes++;
			pcCharts += quint64( top + 1 );
			pcMaxCharts = std::max( pcMaxCharts, quint64( top + 1 ) );
			if ( tree )
				pcTreeMeshes++;
		}
	}
	/* Wave 101 (.lodo v9): populate parallel per-base world-unit geometric errors
	 * (`errorWorld[3]` for LOD4/LOD8/LOD16) from measured cluster-ladder geometricError
	 * when available, else clean monotone boundRadius proxy so ImprovedLODPixelError.h
	 * has real non-zero errorWorld[3] on every v9 bake. */
	/* Wave 101 + §10.1 #4 (Wave 283C): populate v9 parallel LodoBaseError table.
	 * Uses cluster-ladder max geometricError when present, else calibrated AABB half-diagonal
	 * baseline (fixing the 3.7x LOD4 understatement of the old boundRadius heuristic) plus
	 * measured symmetric p99 vertex deviation whenever a coarser slot carries a distinct mesh.
	 * Slots sharing the exact same mesh ID keep equal error. */
	if ( !libraryReused ) {
		auto meshHalfDiag = [&]( quint16 mid ) -> float {
			if ( mid == LODO_NO_MESH || mid >= lib.meshes.size() )
				return 0.0f;
			const LodoMesh & m = lib.meshes[mid];
			const float ex = m.aabbExtent[0], ey = m.aabbExtent[1], ez = m.aabbExtent[2];
			return 0.5f * std::sqrt( ex * ex + ey * ey + ez * ez );
		};
		auto sampleMeshPoints = [&]( quint16 mid, std::vector<float> & pts ) {
			pts.clear();
			if ( mid == LODO_NO_MESH || mid >= lib.meshes.size() )
				return;
			const LodoMesh & m = lib.meshes[mid];
			const quint32 cCount = m.clusterCountL0 > 0 ? m.clusterCountL0 : m.clusterCount;
			quint32 totalV = 0;
			for ( quint32 c = 0; c < cCount && ( m.clusterFirst + c ) < lib.clusters.size(); c++ )
				totalV += lib.clusters[m.clusterFirst + c].vertexCount;
			if ( totalV == 0 )
				return;
			const quint32 stride = std::max<quint32>( 1u, totalV / 256u );
			pts.reserve( std::min<quint32>( totalV, 320u ) * 3u );
			quint32 seen = 0;
			for ( quint32 c = 0; c < cCount && ( m.clusterFirst + c ) < lib.clusters.size(); c++ ) {
				const LodoCluster & cl = lib.clusters[m.clusterFirst + c];
				for ( quint32 v = 0; v < cl.vertexCount; v++ ) {
					if ( ( seen++ % stride ) != 0 )
						continue;
					const quint32 vi = cl.vertexBase + v;
					if ( vi >= lib.vertices.size() )
						continue;
					const LodoVertex & lv = lib.vertices[vi];
					pts.push_back( m.aabbMin[0] + ( float( lv.pos[0] ) / 65535.0f ) * m.aabbExtent[0] );
					pts.push_back( m.aabbMin[1] + ( float( lv.pos[1] ) / 65535.0f ) * m.aabbExtent[1] );
					pts.push_back( m.aabbMin[2] + ( float( lv.pos[2] ) / 65535.0f ) * m.aabbExtent[2] );
				}
			}
		};
		auto symP99 = []( const std::vector<float> & a, const std::vector<float> & b ) -> float {
			const size_t na = a.size() / 3, nb = b.size() / 3;
			if ( na == 0 || nb == 0 )
				return 0.0f;
			auto oneWayP99 = []( const std::vector<float> & src, size_t ns, const std::vector<float> & dst, size_t nd ) {
				std::vector<float> d2s( ns );
				for ( size_t i = 0; i < ns; i++ ) {
					const float sx = src[i * 3], sy = src[i * 3 + 1], sz = src[i * 3 + 2];
					float best = 3.4e38f;
					for ( size_t j = 0; j < nd; j++ ) {
						const float dx = sx - dst[j * 3];
						const float dy = sy - dst[j * 3 + 1];
						const float dz = sz - dst[j * 3 + 2];
						const float d2 = dx * dx + dy * dy + dz * dz;
						if ( d2 < best ) best = d2;
					}
					d2s[i] = best;
				}
				const size_t idx99 = std::min( ns - 1, size_t( double( ns - 1 ) * 0.99 ) );
				std::nth_element( d2s.begin(), d2s.begin() + idx99, d2s.end() );
				return std::sqrt( std::max( 0.0f, d2s[idx99] ) );
			};
			return std::max( oneWayP99( a, na, b, nb ), oneWayP99( b, nb, a, na ) );
		};

		lib.baseErrors.resize( lib.bases.size() );
		// Empirically calibrated against Commonwealth MNAM p99 medians (LOD4 23.5 u, LOD8 24.8 u, LOD16 46.0 u)
		static const float kCalibFrac[3] = { 0.080f, 0.080f, 0.120f };
		static const float kCalibMin[3] = { 8.0f, 8.0f, 16.0f };
		std::vector<float> ptsBase, ptsSlot;
		for ( size_t bi = 0; bi < lib.bases.size(); bi++ ) {
			const LodoBase & b = lib.bases[bi];
			LodoBaseError & be = lib.baseErrors[bi];
			quint16 baseMid = LODO_NO_MESH;
			for ( int s = 0; s < 3 && baseMid == LODO_NO_MESH; s++ )
				if ( b.rep[s] != LODO_NO_MESH )
					baseMid = b.rep[s];
			bool baseSampled = false;
			float prev = 0.0f;
			quint16 prevMid = LODO_NO_MESH;
			for ( int k = 0; k < 3; k++ ) {
				const quint16 mid = ( b.rep[k] != LODO_NO_MESH ) ? b.rep[k] : ( prevMid != LODO_NO_MESH ? prevMid : baseMid );
				if ( k > 0 && mid == prevMid && prev > 0.0f ) {
					be.err[k] = prev;
					continue;
				}
				float errW = 0.0f;
				if ( mid != LODO_NO_MESH && mid < lib.meshes.size() ) {
					const LodoMesh & m = lib.meshes[mid];
					for ( quint32 c = m.clusterFirst; c < m.clusterFirst + m.clusterCount && c < lib.clusterLods.size(); c++ ) {
						const float ge = lib.clusterLods[c].geometricError;
						if ( std::isfinite( ge ) && ge > errW )
							errW = ge;
					}
				}
				if ( !( errW > 0.0f ) ) {
					const float hd = meshHalfDiag( mid );
					const float sizeRef = ( hd > 1e-3f ) ? hd : b.boundRadius;
					errW = std::max( kCalibMin[k], sizeRef * kCalibFrac[k] );
					if ( k > 0 && baseMid != LODO_NO_MESH && mid != LODO_NO_MESH && mid != baseMid ) {
						if ( !baseSampled ) {
							sampleMeshPoints( baseMid, ptsBase );
							baseSampled = true;
						}
						sampleMeshPoints( mid, ptsSlot );
						const float delta = symP99( ptsBase, ptsSlot );
						if ( std::isfinite( delta ) && delta > 0.0f )
							errW = std::max( errW, prev + delta );
					}
				}
				errW = std::min( 1e5f, std::max( errW, prev ) );
				be.err[k] = errW;
				prev = errW;
				prevMid = mid;
			}
		}
	}
	if ( !libraryReused && ladderOpts().megabuffer ) {
		LodoMegabufferStats mst{};
		QString megaErr;
		if ( !lodoMegabufferBuild( lib, lib.megabuffer, &mst, &megaErr ) )
			return fail( QString( "megabuffer build failed: %1" ).arg( megaErr ) );
	}
	if ( !libraryReused && !lodoWrite( lodoPath, lib, &lh, &err ) )
		return fail( err );
	g_nativeStage.lodo = stageTimer.restart();

	/* 4. The instances: one per (ref, part), the finest ring's lighting. */
	LodiSrcSet set;
	set.worldspaceEdid = ws;
	set.pluginCorpusHash = lib.pluginCorpusHash;
	set.objectCorpusHash = lib.objectCorpusHash;
	set.lodoIdentity = lodoIdentityOf( lh.headerCrc32, lh.modelCorpusHash, lh.objectCorpusHash );
	set.loadOrderHash = lib.loadOrderHash;
	int droppedNoBase = 0, unlit = 0, noIdentity = 0, paoUnmeasured = 0;
	//! v9 census: how many placements the three-clause workshop rule marked.
	quint32 scrappablePlacements = 0;
	//! CARDLINK1 census: instances given FORCE_CARD, and which clause gave it
	quint32 forcedCard = 0, forcedEmptySlot = 0, forcedByLine = 0;
	std::vector<std::array<int, 3>> instChunk;   //!< v6: (chunkX, chunkY, dim) that lit each instance, parallel to set.instances
	std::vector<quint8> instArch;   //!< v7: 1 when the base model path is under the architecture folder
	quint32 archPlacements = 0;     //!< v7 census: how many placements the path prefix catches
	/*! v7 grouping, the PROXIMITY JOIN's own census: what it was given, what it
	 *  measured and what it cost. Declared here, beside `archPlacements`, because
	 *  the census line that prints them is written long after the block that
	 *  fills them has closed. */
	quint32 joinEligible = 0;
	quint64 joinSamples = 0, joinPairs = 0;
	qint64 joinMs = 0;
	//! IDENT1: the CONTACT join's own census (candidate pairs, touching pairs, unions the cap refused)
	quint64 contactCandidates = 0, contactTouching = 0, contactCapRefused = 0, contactTriTests = 0;
	//! IDENT1: the building occluders' census
	quint32 bldOccSplitGroups = 0, bldOccSplitParts = 0;
	float bldOccSplitU = 0.0f;
	quint32 bldOccGroups = 0, bldOccFitted = 0, bldOccNoSolid = 0, bldOccTooThin = 0, bldOccProbeFailed = 0, bldOccShrunk = 0;
	qint64 bldOccMs = 0;
	std::vector<float> bldOccThin;      //!< each fitted box's smallest full extent, world units
	//! IDENT2: one line a landmark (and one a list problem), printed on the census's `native-landmarks` prefix
	QStringList landmarkLog;
	QString landmarkSource = QStringLiteral( "not read (the contact join did not run)" ), landmarkDigest = QStringLiteral( "-" );
	quint32 landmarkRules = 0, landmarkPieces = 0, landmarkConflicts = 0, landmarkFootprint = 0;
	//! IDENT2: building boxes the seam-aware probe moved off a seam (asymmetric inset) to pass
	quint32 bldOccNudged = 0;
	ObjectModeStats objModeStats;
	set.placementAo = s.placementAo;
	QVector<LodgenAggTree> aggTrees;
	/* SWAP1 census over the placements this write is given (docs 3.9):
	 * carrying a swap by clause, sent to a variant row, and TOWER1's own count
	 * (REFR from Fallout4.esm, XMSP else its NAME base's MODS, a row naming a
	 * material of the slot-0 plain model) so the number can be held to 21,064. */
	quint64 swapRead = 0, swapCarry[4] = { 0, 0, 0, 0 }, swapPlaced = 0, swapTower1 = 0, swapNoVariant = 0;
	QHash<QPair<quint32, quint32>, bool> tower1Memo;
	auto tower1Hit = [&]( quint32 b, quint32 w ) {
		const auto key = qMakePair( b, w );
		auto it = tower1Memo.constFind( key );
		if ( it != tower1Memo.constEnd() )
			return it.value();
		bool hit = false;
		QString slot[4];
		slotModels( world.lodBase( b ), slot );
		const auto mk = slot[0].isEmpty() ? modelSwapKeys.constEnd() : modelSwapKeys.constFind( foldPath( slot[0] ) );
		if ( mk != modelSwapKeys.constEnd() )
			for ( const EsmMaterialSubst & row : world.materialSwap( w ).rows )
				hit = hit || mk->contains( lodgenMaterialSwapKey( row.original ) );
		tower1Memo.insert( key, hit );
		return hit;
	};
	for ( const Arrival & a : s.arrivals ) {
		const NativePlacement & p = a.p;
		swapRead++;
		auto br = baseRow.find( p.baseForm );
		/* SWAP1: the placement's effective material swap (the census rule,
		 * nativeEffectiveSwap) picks its variant row when the library has one. */
		quint32 xmsp = 0, nameBase = 0;
		if ( !world.refrMaterialSwap( p.refForm, &xmsp, &nameBase ) || !nameBase )
			nameBase = p.baseForm;
		int swapClause = 0;
		const quint32 effSwap = nativeEffectiveSwap( world, xmsp, nameBase, p.scolPart >= 0 ? p.baseForm : 0, &swapClause );
		swapCarry[swapClause]++;
		if ( ( p.refForm >> 24 ) == 0 && br != baseRow.end() && lib.bases[br.value()].rep[0] != LODO_NO_MESH ) {
			const quint32 tw = xmsp ? xmsp : world.lodBase( nameBase ).materialSwap;
			if ( tw && tower1Hit( p.baseForm, tw ) )
				swapTower1++;
		}
		if ( br == baseRow.end() ) {
			droppedNoBase++;
			continue;
		}
		quint16 rowId = br.value();
		if ( effSwap ) {
			const auto vr = variantRow.constFind( qMakePair( p.baseForm, effSwap ) );
			if ( vr != variantRow.constEnd() ) {
				rowId = vr.value();
				swapPlaced++;
			} else {
				swapNoVariant++;
			}
		}
		LodiSrcInstance r;
		for ( int k = 0; k < 3; k++ )
			r.pos[k] = p.pos[k];
		for ( int k = 0; k < 9; k++ )
			r.rot[k] = p.rot[k];
		r.scale = p.scale;
		r.baseId = rowId;
		r.refFormId = p.refForm;
		r.scolPart = qint16( p.scolPart );
		if ( a.litVerts ) {
			r.ao = quint8( std::clamp( int( std::lround( a.aoSum / a.litVerts * 255.0 ) ), 0, 255 ) );
			r.sky = quint8( std::clamp( int( std::lround( a.skySum / a.litVerts * 255.0 ) ), 0, 255 ) );
			r.ground = quint8( std::clamp( int( std::lround( a.groundSum / a.litVerts * 255.0 ) ), 0, 255 ) );
		} else {
			unlit++;
			r.ao = 255; r.sky = 255; r.ground = 0;
		}
		r.drawKey = baseDrawKey[rowId];
		/* IDENTITY (bungo 2026-09-11 08:4x: the far-shadow pass keys on the
		 * colour id). The stock bake's own identity index for this placement,
		 * the manifest's `index` column, R + G*256 of the .bto vertex colour.
		 * -1 means the chunk builder never gave this placement one -- with
		 * --no-identity, say -- and the record then carries 0 and the census
		 * line COUNTS it, so a zero is never mistaken for "index 0". */
		if ( p.objectIndex < 0 || p.objectIndex > 0xFFFF ) {
			noIdentity++;
			r.identity = 0;
		} else {
			r.identity = quint16( p.objectIndex );
		}
		/* v5: the PLACEMENT AO byte and the MNAM slot this placement was drawn
		 * at. 0xFF is NOT AO 255 here, it is NOT MEASURED -- a placement whose
		 * chunk was baked with --no-ao, or which no probe reached, says so
		 * rather than claiming full daylight. */
		if ( s.placementAo ) {
			if ( a.paoRays )
				r.placementAo = quint8( std::clamp( int( std::lround( a.paoSum / a.paoRays * double( LODI_PLACEMENT_AO_MAX ) ) ),
					0, int( LODI_PLACEMENT_AO_MAX ) ) );
			else
				paoUnmeasured++;
		}
		r.mnamSlot = quint8( std::clamp( p.slot, 0, 3 ) );
		r.seed = quint8( p.treeHash & 0xFF );
		r.flags = quint16( ( p.mirrorU ? LODI_INST_MIRRORED : 0 ) | ( p.hasAlpha ? LODI_INST_ALPHA_TESTED : 0 )
			| ( p.emits ? LODI_INST_EMITS : 0 ) | ( p.scolPart >= 0 ? LODI_INST_SCOL_PART : 0 ) );
		/* FORCE_CARD (lane CARDLINK1, 2026-09-24): the base has a card layer AND
		 * this placement's own ring -- the MNAM slot of the arrival the record
		 * keeps -- either has no mesh, or its chunk's `C` line stood it on its
		 * card (`--impostors-from-level`). Never set without a card layer, so a
		 * bake that linked no cards writes the bit nowhere. */
		if ( lib.bases[r.baseId].cardLayer != LODO_NO_CARD ) {
			const bool emptySlot = lib.bases[r.baseId].rep[r.mnamSlot] == LODO_NO_MESH;
			const bool byLine = s.cardPlaced.count( std::make_tuple( p.chunkX, p.chunkY, p.dim, p.objectIndex ) ) > 0;
			if ( emptySlot || byLine ) {
				r.flags |= LODI_INST_FORCE_CARD;
				forcedCard++;
				forcedEmptySlot += emptySlot ? 1 : 0;
				forcedByLine += byLine ? 1 : 0;
			}
		}
		/* v9, THE SCRAPPABLE BIT (lane HORIZON3, 2026-09-19). The rule is read
		 * out of the plugin, not guessed from the model path: the base must be
		 * the target of a workshop SCRAP recipe, the placement must stand
		 * inside a workshop BUILD AREA, and the base must not refuse to be
		 * scrapped (`EsmScrapIndex`, src/esmdata.h). The index behind it is
		 * built once, on the first call here, so a bake that never asks never
		 * walks the plugin for it.
		 *
		 * THE POSITION IS THE PLACEMENT'S OWN, not the chunk's and not the
		 * base's: a build area is a box a few thousand units across and a
		 * settlement's edge runs through the middle of object rows. A
		 * per-chunk answer would mark whole streets. */
		if ( s.scrappable && s.world && s.world->scrappable( p.baseForm, p.pos ) ) {
			r.flags = quint16( r.flags | quint16( LODI_INST_SCRAPPABLE ) );
			scrappablePlacements++;
		}
		r.boundRadius = lib.bases[rowId].boundRadius;   // at scale 1; lodiWrite applies the quantised scale
		/* v3: the occluder box of the mesh this placement actually DREW -- not
		 * of its finest slot -- because the box has to lie inside the geometry
		 * the file carries for it. The writer picks which boxes survive per
		 * cell; the emitter only offers. */
		if ( s.occluders ) {
			auto mi = models.constFind( foldPath( p.model ) );
			if ( mi != models.constEnd() && mi.value().occOk && mi.value().meshId != LODO_NO_MESH ) {
				r.hasOccluder = true;
				for ( int k = 0; k < 3; k++ ) {
					r.occCentre[k] = mi.value().occCentre[k];
					r.occHalf[k] = mi.value().occHalf[k];
				}
				r.occMeshId = mi.value().meshId;
			}
		}
		r.baseName = QString( "0x%1 (%2)" ).arg( p.baseForm, 8, 16, QChar( '0' ) ).arg( p.model );
		set.instances.push_back( r );
		instChunk.push_back( { p.chunkX, p.chunkY, p.dim } );
		/* v7: the path test, taken HERE because this is the only place both the
		 * placement and its base row are in hand.
		 *
		 * The string asked is the BASE ROW'S model -- `lb.model`, the near MODL,
		 * the one `lib.addString` already put in the .lodo -- and not `p.model`,
		 * the model this placement DREW. Two measurements forced that, both on
		 * chunk 4.4.-12's own bake and both before this line was written:
		 *
		 *   - the brief's literal "starts with architecture\" caught 0 of 2,449;
		 *   - a path-COMPONENT test on the DRAWN model caught 238 of 2,449,
		 *     because the drawn model of a far placement is the authored LOD and
		 *     Bethesda files those by NEIGHBOURHOOD, not by kind:
		 *     `LOD\Neighborhoods\Cambridge\Cambridge10_Bld01LOD.nif`. Exactly 1 of
		 *     the 314 LOD-rooted paths in this .lodo carries an `architecture`
		 *     component; the other 313 are houses filed under a place name.
		 *
		 * The base's SOURCE path does carry the kind -- `Architecture\Buildings\
		 * BldgBrick7Story3x5FreeComEntA.nif` -- and catches 1,877 of 2,449. It is
		 * also the string the .lodo SHIPS (`bases[].modelStringOffset`), so a
		 * refuter reading the file judges the identical bytes this rule judged
		 * rather than a paraphrase of them. Both separators, because a path from
		 * an ESM and a path from a loose file do not agree on which one Bethesda
		 * used. */
		{
			const QString bp = lib.stringAt( lib.bases[rowId].modelStringOffset );
			bool arch = false;
			int from = 0;
			while ( from <= bp.size() ) {
				int sep = from;
				while ( sep < bp.size() && bp[sep] != QLatin1Char( '\\' ) && bp[sep] != QLatin1Char( '/' ) )
					sep++;
				if ( QStringView( bp ).mid( from, sep - from ).compare( QLatin1String( KNOB.archComponent ), Qt::CaseInsensitive ) == 0 ) {
					arch = true;
					break;
				}
				from = sep + 1;
			}
			instArch.push_back( arch ? 1 : 0 );
			if ( arch )
				archPlacements++;
		}
		/* v4: the aggregate's source list, gathered HERE because `srcIndex` is
		 * the index in `set.instances` and nowhere else knows it. The rotation
		 * is the DRAWN one and `mirrorU` the repetition breaker's own bit --
		 * bungo's *"with the same rotation and mirror the repetition breaking
		 * would give them"*. */
		if ( s.aggArmed && p.isTree ) {
			LodgenAggTree t;
			t.srcIndex = quint32( set.instances.size() - 1 );
			t.baseId = p.baseForm;
			for ( int k = 0; k < 3; k++ )
				t.pos[k] = p.pos[k];
			for ( int k = 0; k < 9; k++ )
				t.rot[k] = p.rot[k];
			t.scale = p.scale;
			t.mirrorU = p.mirrorU;
			aggTrees.append( t );
		}
	}
	/* ---- v6: THE VERTEX-AO STREAM (2026-09-18; bungo: "where is the vertex AO we
	 * had?" / "The AO on the objects was from the objects themselves, from objects
	 * amongst each other, and with the objects and terrain and with objects on
	 * nearby chunks too").
	 *
	 * The .BTO route casts scene occlusion at every chunk vertex; the v5 byte
	 * above is that cast's mean per placement, and a mean painted flat over a
	 * house is a black storey. The per-vertex value cannot live in the shared
	 * .lodo (it differs per copy), so it is cast HERE, per instance, over the
	 * library's own vertices in the library's own order, and streamed into the
	 * .lodi. The scene is the chunk pass's: the ESM heightfield of the chunk
	 * plus one skirt cell each way (128-unit samples), every instance whose
	 * origin lies inside that field -- the chunk's own and the apron from the
	 * neighbours -- and the same LodgenAoScene caster with the same 8 rays and
	 * the same reach (300 miniature units = 300 x dim world units). One scene a
	 * chunk and RING (lane AO2: a receiver drawn from MNAM slot s sees the slot-s
	 * meshes only), cast across each face, not at the bare vertex; the law is at
	 * the cast below. Chunks in parallel. A card-drawn instance, a base with no mesh in
	 * its slot, or a chunk with no land record leaves its range EMPTY, which the
	 * census counts. */
	int vaoInstances = 0, vaoEmpty = 0, vaoChunks = 0, vaoNoLand = 0;
	quint64 vaoBytes = 0, vaoDark = 0;
	double vaoSum = 0.0;
	int vskyInstances = 0;
	quint64 vskyBytes = 0, vskyOpen = 0;
	double vskySum = 0.0;
	// v12 (lane GROUND1): the ground-contact stream's census
	int vgndInstances = 0, vgndSpan = 0;
	quint64 vgndBytes = 0, vgndFull = 0, vgndZero = 0;
	double vgndSum = 0.0;
	// lane AO2: the face cast's census
	bool vaoWeldAcross = false;
	float vaoFaceStep = 0.0f, vskyReach = 0.0f, vaoWeldDeg = -1.0f, vaoUnderTol = -1.0f, vaoPatchDeg = -1.0f;
	bool vaoPatchSamples = false, vaoOverlayCast = false;
	int vaoFaceMax = 0, vaoScenes = 0;
	double vaoCastSeconds = 0.0;
	quint64 vaoSamples = 0, vaoBuried = 0, vaoAtVertex = 0, vaoRingLeftOut = 0, vaoWelded = 0, vaoAcross = 0, vaoTJoin = 0, vaoOverTris = 0, vaoOverInst = 0, vaoTestTris = 0, vaoTestInst = 0, vaoUnder = 0, vaoPatches = 0, vaoPatchTris = 0, vaoPatchSampleFit = 0;
	std::array<quint64, 8> vskyHist{};
	if ( s.vertexAo && s.placementAo && s.world ) {
		set.vertexAo = true;
		// v7: the sky stream rides the SAME loop, the same scene, the same reach
		set.vertexSky = s.lodiV7;
		/* v12 (lane GROUND1): the per-vertex ground-contact stream rides the same
		 * loop and reads the same ESM heightfield. ON by default; the env switch is
		 * the byte-identity gate's way back and nothing else. */
		set.vertexGround = s.lodiV7 && wwEnvStr( "WW_LODGEN_NO_VERTEX_GROUND" ) != QStringLiteral( "1" );
		// the library meshes decoded once: vertex range, positions, normals, level-0 triangles
		struct DecodedMesh {
			quint32 first = 0, count = 0;
			bool contiguous = true;
			std::vector<float> pos, nrm;      // 3 a vertex, mesh space at scale 1
			std::vector<quint32> tris;        // level-0 triangles, indices into the range
			std::vector<quint8> cast;         // per triangle: its row's matCaster (0 solid, 1 see-through, 2 alpha-tested)
			std::vector<const LodgenAoAlpha *> alpha;   // per triangle: the see-through row's alpha, else null
			std::vector<float> uv;            // 2 a vertex, filled only for a mesh with a see-through triangle
		};
		std::vector<DecodedMesh> dm( lib.meshes.size() );
		for ( size_t m = 0; m < lib.meshes.size(); m++ ) {
			const LodoMesh & mesh = lib.meshes[m];
			DecodedMesh & d = dm[m];
			quint32 lo = 0xFFFFFFFFu, hi = 0, sum = 0;
			for ( quint32 c = mesh.clusterFirst; c < mesh.clusterFirst + mesh.clusterCount && c < lib.clusters.size(); c++ ) {
				const LodoCluster & cl = lib.clusters[c];
				lo = std::min( lo, cl.vertexBase );
				hi = std::max( hi, cl.vertexBase + cl.vertexCount );
				sum += cl.vertexCount;
			}
			if ( hi <= lo || hi > lib.vertices.size() )
				continue;
			d.first = lo;
			d.count = hi - lo;
			d.contiguous = ( sum == d.count );
			if ( !d.contiguous )
				return fail( QString( "mesh %1 (%2): its clusters cover %3 vertices over a range of %4; the vertex-AO stream needs one contiguous range" )
					.arg( m ).arg( lib.stringAt( mesh.modelStringOffset ) ).arg( sum ).arg( d.count ) );
			d.pos.resize( size_t( d.count ) * 3 );
			d.nrm.resize( size_t( d.count ) * 3 );
			for ( quint32 v = 0; v < d.count; v++ ) {
				const LodoVertex & lv = lib.vertices[lo + v];
				for ( int k = 0; k < 3; k++ )
					d.pos[size_t( v ) * 3 + k] = lodoDequantU16( lv.pos[k], mesh.aabbMin[k], mesh.aabbExtent[k] );
				lodoUnpackOct12( quint32( lv.nrm[0] ) | ( quint32( lv.nrm[1] ) << 8 ) | ( quint32( lv.nrm[2] ) << 16 ), &d.nrm[size_t( v ) * 3] );
			}
			for ( quint32 c = mesh.clusterFirst; c < mesh.clusterFirst + mesh.clusterCount && c < lib.clusters.size(); c++ ) {
				if ( c < lib.clusterLods.size() && lib.clusterLods[c].level != 0 )
					continue;
				const LodoCluster & cl = lib.clusters[c];
				const size_t li = size_t( c ) * LODO_LOCAL_INDEX_BYTES;
				for ( int t = 0; t < int( cl.triangleCount ) && li + size_t( t ) * 3 + 2 < lib.localIndices.size(); t++ ) {
					const quint8 a = lib.localIndices[li + size_t( t ) * 3], b = lib.localIndices[li + size_t( t ) * 3 + 1],
						cc = lib.localIndices[li + size_t( t ) * 3 + 2];
					if ( a == LODO_LOCAL_INDEX_NONE || b == LODO_LOCAL_INDEX_NONE || cc == LODO_LOCAL_INDEX_NONE )
						continue;
					d.tris.push_back( cl.vertexBase + a - lo );
					d.tris.push_back( cl.vertexBase + b - lo );
					d.tris.push_back( cl.vertexBase + cc - lo );
					d.cast.push_back( cl.materialId < matCaster.size() ? matCaster[cl.materialId] : quint8( 0 ) );
					d.alpha.push_back( cl.materialId < matAlpha.size() ? matAlpha[cl.materialId] : nullptr );
				}
			}
			if ( std::any_of( d.alpha.begin(), d.alpha.end(), []( const LodgenAoAlpha * a ) { return a != nullptr; } ) ) {
				d.uv.resize( size_t( d.count ) * 2 );
				for ( quint32 v = 0; v < d.count; v++ )
					for ( int k = 0; k < 2; k++ )
						d.uv[size_t( v ) * 2 + k] = lodoDequantU16( lib.vertices[lo + v].uv[k], mesh.uvMin[k], mesh.uvExtent[k] );
			}
		}
		// which mesh each instance draws, and which chunk lit it
		const size_t ni = set.instances.size();
		std::vector<quint16> instMesh( ni, LODO_NO_MESH );
		for ( size_t i = 0; i < ni; i++ ) {
			const LodiSrcInstance & r = set.instances[i];
			if ( r.baseId < lib.bases.size() && r.mnamSlot < 4 )
				instMesh[i] = lib.bases[r.baseId].rep[r.mnamSlot];
		}
		std::vector<std::tuple<int, int, int>> chunkKeys;
		std::vector<std::vector<quint32>> chunkInst;
		{
			std::map<std::tuple<int, int, int>, size_t> at;
			for ( size_t i = 0; i < ni; i++ ) {
				const std::tuple<int, int, int> key( instChunk[i][0], instChunk[i][1], instChunk[i][2] );
				auto f = at.find( key );
				if ( f == at.end() ) {
					f = at.emplace( key, chunkKeys.size() ).first;
					chunkKeys.push_back( key );
					chunkInst.emplace_back();
				}
				chunkInst[f->second].push_back( quint32( i ) );
			}
		}
		std::vector<int> chunkNoLand( chunkKeys.size(), 0 );
		/* ONE reader, many workers (lane BAKE1, 2026-09-25): `s.world` is shared, and
		 * libfo76utils decompresses a record IN the reader on its first read
		 * (`ESMFile::uncompressRecord`: `zlibBuf.back()` resized, a new buffer
		 * emplaced, the record's flags and data pointer rewritten). Two workers
		 * reaching two never-read LAND records at once corrupt each other; on the
		 * whole Commonwealth a pool thread threw and the bake died in terminate().
		 * The read is serialized; the heights copy and the rays stay parallel, and
		 * the bytes cannot move. */
		QMutex landLock;
		/* ---- lane AO2 (2026-09-26): WHAT THE STREAMS ARE CAST FROM, AND WHERE ----
		 * bungo on the Boston oblique: "isn't the vertex AO kind of strong and placed
		 * not in the right places?". Measured (scratchpad/ao2_20260926/DONE.md):
		 *
		 * 1. ONE RING A SCENE. The scene used to hold every placement's OWN kept-slot
		 *    mesh. A building's far-ring stand-in (rep[0] empty, rep[2] = the whole
		 *    building) then sat in the SAME scene as the near-ring kit pieces it
		 *    replaces, and its lid 72 u above the Prudential's kit roof took 136 of
		 *    136 rays. MNAM slot k is what ring k draws (an empty slot = not drawn at
		 *    that distance, docs/LODGEN_NATIVE_LODO_LODI.md), so a receiver drawn from
		 *    slot s is now cast against the slot-s mesh of every placement in the
		 *    field, and a placement with no slot-s mesh is not in that scene.
		 *
		 * 2. ACROSS THE FACE (bungo: "Sample across the face sounds good"; "it is fine
		 *    if the two corners would get equalized with also the whole face's
		 *    context"). One cast per VERTEX drew a 1024 x 512 wall at the value of
		 *    its four corners, and every corner stood inside a corner tower. Each
		 *    triangle is now cut into k x k equal-area pieces (k = the longest edge /
		 *    faceStep world units, 1..faceMax), each piece's centroid is cast with the
		 *    interpolated normal, and a vertex takes the area x barycentric weighted
		 *    mean of the samples of every triangle it belongs to. A vertex on no
		 *    level-0 triangle is cast where it stands. Fixed pattern, fixed order,
		 *    one chunk per thread and one placement per chunk: deterministic.
		 *
		 * 3. The v7 sky byte is the horizon-aware law (LodgenAoScene::skyVisibilityFace),
		 *    cast at the same samples, reach skyReach world units.
		 *
		 * WW_AO_FACE_STEP / WW_AO_FACE_MAX / WW_SKY_REACH are research knobs for the
		 * measurements that chose the defaults (DONE.md s2); WW_AO_FACE_STEP=0 casts
		 * at the vertex alone. WW_AO_PROBE=x,y,z,r logs every SAMPLE within r world
		 * units of (x,y,z): its AO rays, what each met (terrain, or which triangle of
		 * which placement, front or back) and how far, to stderr. No byte depends on
		 * the probe. */
		float faceStep = 256.0f;
		int faceMax = 4;
		float skyReach = 10000.0f;
		if ( wwEnvIsSet( "WW_AO_FACE_STEP" ) )
			faceStep = qMax( 0.0f, wwEnvStr( "WW_AO_FACE_STEP" ).toFloat() );
		if ( wwEnvIsSet( "WW_AO_FACE_MAX" ) )
			faceMax = qBound( 1, wwEnvStr( "WW_AO_FACE_MAX" ).toInt(), 16 );
		if ( wwEnvIsSet( "WW_SKY_REACH" ) )
			skyReach = qMax( 1.0f, wwEnvStr( "WW_SKY_REACH" ).toFloat() );
		float weldDeg = 30.0f;   // step 4 below; < 0 = off
		if ( wwEnvIsSet( "WW_AO_WELD_DEG" ) )
			weldDeg = qMin( 180.0f, wwEnvStr( "WW_AO_WELD_DEG" ).toFloat() );
		vaoWeldDeg = weldDeg;
		const bool weldAcross = wwEnvStr( "WW_AO_WELD_ACROSS" ) != QStringLiteral( "0" );
		vaoWeldAcross = weldAcross;
		const bool overlayCast = wwEnvStr( "WW_AO_OVERLAY_CASTERS" ) == QStringLiteral( "1" );
		vaoOverlayCast = overlayCast;
		/* A sample more than underTol world u below the chunk's ground (the ESM
		 * heightfield the rays march) is on a part of the mesh the terrain hides:
		 * a foundation or the buried foot of a wall. All its rays meet the ground
		 * within a few units, so it read ~0.26 and pulled the visible foot vertex
		 * dark (lane AO2, the lone box on grass: its foot samples 1248-1479 u were
		 * every one TERRAIN@32). Such samples are set aside: a vertex uses them only
		 * when it has no sample above the ground (a vertex wholly buried), so it
		 * still takes one welded value and never a per-copy cast; < 0 keeps them. */
		float underTol = 32.0f;
		if ( wwEnvIsSet( "WW_AO_UNDER_TOL" ) )
			underTol = wwEnvStr( "WW_AO_UNDER_TOL" ).toFloat();
		vaoUnderTol = underTol;
		float patchDeg = 1.0f;   // step 5 below; < 0 = off. Measured: 44% of the edge area between adjacent
		                          // triangles of the Boston library meshes lies within 0.1 deg (flat faces)
		if ( wwEnvIsSet( "WW_AO_PATCH_DEG" ) )
			patchDeg = qMin( 89.0f, wwEnvStr( "WW_AO_PATCH_DEG" ).toFloat() );
		vaoPatchDeg = patchDeg;
		const bool patchSamples = wwEnvStr( "WW_AO_PATCH_FIT" ) == QStringLiteral( "samples" );
		vaoPatchSamples = patchSamples;
		vaoFaceStep = faceStep;
		vaoFaceMax = faceMax;
		vskyReach = skyReach;
		std::vector<std::vector<float>> samplePattern( size_t( faceMax ) + 1 );
		for ( int k = 1; k <= faceMax; k++ )
			LodgenAoScene::faceSamples( k, samplePattern[size_t( k )] );
		float probe[4] = { 0, 0, 0, -1 };
		{
			const QStringList pl = wwEnvStr( "WW_AO_PROBE" ).split( ',' );
			if ( pl.size() == 4 )
				for ( int k = 0; k < 4; k++ )
					probe[k] = pl[k].toFloat();
		}
		QMutex probeLock;
		std::atomic<quint64> aAcross{ 0 }, aTJoin{ 0 }, aOverTris{ 0 }, aOverInst{ 0 }, aTestTris{ 0 }, aTestInst{ 0 }, aSamples{ 0 }, aBuried{ 0 }, aAtVertex{ 0 }, aRingLeftOut{ 0 }, aWelded{ 0 }, aUnder{ 0 }, aPatches{ 0 }, aPatchTris{ 0 }, aPatchSampleFit{ 0 };
		std::atomic<int> aScenes{ 0 };
		std::array<std::atomic<quint64>, 8> aSkyHist;
		for ( auto & h : aSkyHist )
			h = 0;
		// Wave 308: Spatial 2D cell grid for all instances (replaces O(Chunks*Slots*AllInstances) ~270M-check loop!)
		auto cellGridKey = []( int gx, int gy ) -> quint64 {
			return ( quint64( quint32( gx ) ) << 32 ) | quint64( quint32( gy ) );
		};
		std::unordered_map<quint64, std::vector<quint32>> instByCell;
		instByCell.reserve( ni / 8u + 64u );
		for ( size_t i = 0; i < ni; i++ ) {
			const LodiSrcInstance & r = set.instances[i];
			const int gx = int( std::floor( r.pos[0] / 4096.0f ) );
			const int gy = int( std::floor( r.pos[1] / 4096.0f ) );
			instByCell[cellGridKey( gx, gy )].push_back( quint32( i ) );
		}
		QElapsedTimer castClock;
		castClock.start();
		// lane BAKESPEED2: the chunks on a pool whose threads may fan their receivers out (red: as before)
		lodgenParallelForOuter( int( chunkKeys.size() ), [&]( int ci ) {
			if ( lodgenBakeSpeedRed() )   // the outer pool's threads are not the fan-out the census counts
				nativeNoteWorker();
			const int cx = std::get<0>( chunkKeys[size_t( ci )] ), cy = std::get<1>( chunkKeys[size_t( ci )] );
			const int dim = std::max( 1, std::get<2>( chunkKeys[size_t( ci )] ) );
			constexpr int SKIRT = 1;
			const int cells = dim + 2 * SKIRT;
			/* The scene is built in the CHUNK'S MINIATURE units (world x 1/dim), as
			 * the .BTO colour-B cast was (src/features/far-lod/lodgen.cpp ~3940, invDim): the caster's
			 * 2-unit ray-start offset and its 300-unit reach are then the same
			 * fraction of the geometry they were there. In world units the offset
			 * was 2 u, and an overpass whose road-surface layer floats 3-5 u above
			 * its slab got the slab top darkened by its own second layer (bungo
			 * 2026-09-18, "why is this area so dark on the AO?"). */
			const float inv = 1.0f / float( dim );
			LodgenAoScene ground;
			ground.hn = cells * 32 + 1;
			ground.hSpacing = 128.0f * inv;
			ground.ox = float( cx - SKIRT ) * 4096.0f * inv;
			ground.oy = float( cy - SKIRT ) * 4096.0f * inv;
			ground.span = float( cells ) * 4096.0f * inv;
			ground.hgt.assign( size_t( ground.hn ) * size_t( ground.hn ), s.world->defaultLandHeight() * inv );
			int landCells = 0;
			{
				EsmLand land;
				for ( int ly = 0; ly < cells; ly++ )
					for ( int lx = 0; lx < cells; lx++ ) {
						bool got;
						{
							QMutexLocker lock( &landLock );
							got = s.world->land( cx - SKIRT + lx, cy - SKIRT + ly, land );
						}
						if ( got ) {
							landCells++;
							for ( int row = 0; row < 33; row++ )
								for ( int col = 0; col < 33; col++ )
									ground.hgt[size_t( ly * 32 + row ) * size_t( ground.hn ) + size_t( lx * 32 + col )] = land.heights[row][col] * inv;
						}
					}
			}
			if ( landCells == 0 ) {
				chunkNoLand[size_t( ci )] = 1;
				return;
			}
			ground.prepareGround();
			// every instance whose origin lies in the field: the chunk's own and the apron
			const float x0 = ground.ox, x1 = ground.ox + ground.span, y0 = ground.oy, y1 = ground.oy + ground.span;  // miniature
			auto placed = [&]( const LodiSrcInstance & r, const DecodedMesh & d, std::vector<Vector3> & wp ) {
				wp.resize( d.count );
				for ( quint32 v = 0; v < d.count; v++ ) {
					const float * lp = &d.pos[size_t( v ) * 3];
					const float sx = lp[0] * r.scale, sy = lp[1] * r.scale, sz = lp[2] * r.scale;
					wp[v] = Vector3( ( r.rot[0] * sx + r.rot[1] * sy + r.rot[2] * sz + r.pos[0] ) * inv,
						( r.rot[3] * sx + r.rot[4] * sy + r.rot[5] * sz + r.pos[1] ) * inv,
						( r.rot[6] * sx + r.rot[7] * sy + r.rot[8] * sz + r.pos[2] ) * inv );
				}
			};
			auto meshOk = [&]( quint16 mid ) { return mid != LODO_NO_MESH && mid < dm.size() && dm[mid].count > 0; };
			// the receivers of this chunk, by the ring (MNAM slot) they are drawn from
			std::map<int, std::vector<quint32>> bySlot;
			for ( quint32 i : chunkInst[size_t( ci )] )
				if ( meshOk( instMesh[i] ) )
					bySlot[int( set.instances[i].mnamSlot )].push_back( i );
			const float maxT = 300.0f;            // miniature units = 300 x dim world units, as the .BTO cast
			const float skyT = skyReach * inv;    // the sky reach, world units -> miniature
			quint64 hist[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
			for ( const auto & slotRecv : bySlot ) {
				const int slot = slotRecv.first;
				LodgenAoScene scene = ground;
				aScenes++;
				std::vector<quint32> triOwner;   // WW_AO_PROBE only
				std::vector<Vector3> wp;
				const int cellX0 = int( std::floor( ( x0 * float( dim ) ) / 4096.0f ) );
				const int cellX1 = int( std::floor( ( x1 * float( dim ) ) / 4096.0f ) );
				const int cellY0 = int( std::floor( ( y0 * float( dim ) ) / 4096.0f ) );
				const int cellY1 = int( std::floor( ( y1 * float( dim ) ) / 4096.0f ) );
				std::vector<quint32> candInst;
				for ( int gy = cellY0; gy <= cellY1; gy++ ) {
					for ( int gx = cellX0; gx <= cellX1; gx++ ) {
						const auto cit = instByCell.find( cellGridKey( gx, gy ) );
						if ( cit != instByCell.end() )
							candInst.insert( candInst.end(), cit->second.begin(), cit->second.end() );
					}
				}
				std::sort( candInst.begin(), candInst.end() );
				for ( quint32 i : candInst ) {
					const LodiSrcInstance & r = set.instances[i];
					if ( r.pos[0] * inv < x0 || r.pos[0] * inv >= x1 || r.pos[1] * inv < y0 || r.pos[1] * inv >= y1 )
						continue;
					if ( r.baseId >= lib.bases.size() )
						continue;
					const quint16 mid = lib.bases[r.baseId].rep[slot];
					if ( !meshOk( mid ) ) {
						if ( meshOk( instMesh[i] ) )
							aRingLeftOut++;
						continue;
					}
					const DecodedMesh & d = dm[mid];
					placed( r, d, wp );
					/* Lane AO2 (overlay casters): a triangle on a SEE-THROUGH row (it blends,
					 * or is a decal that tests: the stain sheet 5 u in front of a wall) blocks
					 * a ray only where its texture is opaque at the hit. It is still a receiver
					 * below. Alpha-TESTED rows cast as solid, as before, and are counted.
					 * WW_AO_OVERLAY_CASTERS=1 casts every row as solid (the refuter). */
					quint64 over = 0, tested = 0;
					if ( probe[3] > 0 )
						triOwner.resize( scene.tri.size() / 9 + d.tris.size() / 3, quint32( i ) );
					for ( size_t t = 0; t + 2 < d.tris.size(); t += 3 ) {
						const size_t k = t / 3;
						const LodgenAoAlpha * al = k < d.alpha.size() && !d.uv.empty() ? d.alpha[k] : nullptr;
						if ( al ) {
							over++;
							scene.addTriangleAlpha( wp[d.tris[t]], wp[d.tris[t + 1]], wp[d.tris[t + 2]], &d.uv[size_t( d.tris[t] ) * 2],
								&d.uv[size_t( d.tris[t + 1] ) * 2], &d.uv[size_t( d.tris[t + 2] ) * 2], al );
							continue;
						}
						if ( k < d.cast.size() && d.cast[k] == 2 )
							tested++;
						scene.addTriangle( wp[d.tris[t]], wp[d.tris[t + 1]], wp[d.tris[t + 2]] );
					}
					if ( over ) {
						aOverTris += over;
						aOverInst++;
					}
					if ( tested ) {
						aTestTris += tested;
						aTestInst++;
					}
				}
				const bool wantSky = set.vertexSky;
				std::vector<Vector3> wn;
				std::vector<double> aoAcc, skyAcc, wAcc, aoU, skyU, wU;
				// steps 4-5 run over EVERY receiver of this chunk and ring at once (lane AO2, the tower round):
				// their corners, triangles, sums and samples are appended here, receiver after receiver
				std::vector<Vector3> cP, cN;
				std::vector<quint32> cT, cOwner, cRecv, cFirst;
				std::vector<double> cAo, cSk, cW, cAoU, cSkU, cWU;
				std::vector<size_t> cSTri;
				std::vector<Vector3> cSP;
				std::vector<float> cSAo, cSSk;
				std::vector<double> cSW;
				// step 5's fit data: the above-ground samples of each triangle, [sTri[t], sTri[t + 1])
				std::vector<size_t> sTri;
				std::vector<Vector3> sP;
				std::vector<float> sAo, sSk;
				std::vector<double> sW;
				/* lane BAKESPEED2: the receivers cast on the pool, each into its own slot, and join below in
				 * receiver order, so the bytes are the serial loop's; the red casts them one after another */
				struct RecvCast {
					std::vector<Vector3> wp, wn, sP;
					std::vector<double> aoAcc, skyAcc, wAcc, aoU, skyU, wU, sW;
					std::vector<size_t> sTri;
					std::vector<float> sAo, sSk;
					quint64 hist[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
				};
				const std::vector<quint32> & recvList = slotRecv.second;
				std::vector<RecvCast> recvOut( recvList.size() );
				auto castRecv = [&]( int ri ) {
					const quint32 i = recvList[size_t( ri )];
					RecvCast & ro = recvOut[size_t( ri )];
					std::vector<Vector3> & wp = ro.wp, & wn = ro.wn, & sP = ro.sP;
					std::vector<double> & aoAcc = ro.aoAcc, & skyAcc = ro.skyAcc, & wAcc = ro.wAcc, & aoU = ro.aoU,
						& skyU = ro.skyU, & wU = ro.wU, & sW = ro.sW;
					std::vector<size_t> & sTri = ro.sTri;
					std::vector<float> & sAo = ro.sAo, & sSk = ro.sSk;
					/* Wave 317: the blocked-ray distance histogram (census only) needs each blocked sky ray's NEAREST hit; without it a sky ray stops at
					 * its first hit (any-hit). The histogram is OPT-IN (WW_LODGEN_SKY_HIST=1); the bytes do not move either way. Measured
					 * -32,0,-1,31: cast 93.7 s with it, 63.8 s without, 272 of 272 files equal. */
					static const bool skyHist = qEnvironmentVariableIntValue( "WW_LODGEN_SKY_HIST" ) != 0;
					quint64 * hist = skyHist ? ro.hist : nullptr;
					LodiSrcInstance & r = set.instances[i];
					const DecodedMesh & d = dm[instMesh[i]];
					placed( r, d, wp );
					wn.resize( d.count );
					for ( quint32 v = 0; v < d.count; v++ ) {
						const float * ln = &d.nrm[size_t( v ) * 3];
						Vector3 n( r.rot[0] * ln[0] + r.rot[1] * ln[1] + r.rot[2] * ln[2],
							r.rot[3] * ln[0] + r.rot[4] * ln[1] + r.rot[5] * ln[2],
							r.rot[6] * ln[0] + r.rot[7] * ln[1] + r.rot[8] * ln[2] );
						n.normalize();
						wn[v] = n;
					}
					aoAcc.assign( d.count, 0.0 );
					skyAcc.assign( d.count, 0.0 );
					wAcc.assign( d.count, 0.0 );
					aoU.assign( d.count, 0.0 );
					skyU.assign( d.count, 0.0 );
					wU.assign( d.count, 0.0 );
					sTri.assign( d.tris.size() / 3 + 1, 0 );
					sP.clear();
					sAo.clear();
					sSk.clear();
					sW.clear();
					auto probeSample = [&]( const Vector3 & p, const Vector3 & n, float ao, float sk, bool buried ) {
						if ( !( probe[3] > 0 ) || std::fabs( p[0] * dim - probe[0] ) >= probe[3]
							|| std::fabs( p[1] * dim - probe[1] ) >= probe[3] || std::fabs( p[2] * dim - probe[2] ) >= probe[3] )
							return;
						static const float pd[8][3] = {
							{ 0.7f, 0.0f, 0.7f }, { -0.7f, 0.0f, 0.7f }, { 0.0f, 0.7f, 0.7f }, { 0.0f, -0.7f, 0.7f },
							{ 0.5f, 0.5f, 0.7f }, { -0.5f, 0.5f, 0.7f }, { 0.5f, -0.5f, 0.7f }, { -0.5f, -0.5f, 0.7f } };
						QString line = QString( "AOPROBE chunk %1,%2,%3 slot %4 inst %5 %6 p %7,%8,%9 n %10,%11,%12 ao %13 sky %14%15:" )
							.arg( cx ).arg( cy ).arg( dim ).arg( slot ).arg( i ).arg( r.baseName )
							.arg( p[0] * dim, 0, 'f', 0 ).arg( p[1] * dim, 0, 'f', 0 ).arg( p[2] * dim, 0, 'f', 0 )
							.arg( n[0], 0, 'f', 2 ).arg( n[1], 0, 'f', 2 ).arg( n[2], 0, 'f', 2 )
							.arg( ao, 0, 'f', 3 ).arg( sk, 0, 'f', 3 ).arg( buried ? " BURIED" : "" );
						const Vector3 o = p + n * 2.0f;
						for ( const auto & dv : pd ) {
							Vector3 dd( dv[0], dv[1], dv[2] );
							dd = dd + n * 0.6f;
							dd.normalize();
							if ( Vector3::dotproduct( dd, n ) < 0.05f ) {
								line += " skip";
								continue;
							}
							LodgenAoScene::FaceHit h;
							if ( !scene.rayHitFace( o, dd, maxT, &h ) )
								line += " open";
							else if ( h.tri < 0 )
								line += QString( " TERRAIN@%1" ).arg( h.t * dim, 0, 'f', 0 );
							else {
								const quint32 own = h.tri < int( triOwner.size() ) ? triOwner[size_t( h.tri )] : 0xFFFFFFFFu;
								line += QString( " TRI@%1(inst %2 %3 %4)" ).arg( h.t * dim, 0, 'f', 0 ).arg( own )
									.arg( own < set.instances.size() ? set.instances[own].baseName.section( QChar( 92 ), -1 ) : QString( "?" ) )
									.arg( h.back ? "back" : "front" );
							}
						}
						QMutexLocker pk( &probeLock );
						fprintf( stderr, "%s%c", line.toUtf8().constData(), 10 );
					};
					if ( faceStep > 0.0f ) {
						for ( size_t t = 0; t + 2 < d.tris.size(); t += 3 ) {
							sTri[t / 3] = sP.size();
							const quint32 ia = d.tris[t], ib = d.tris[t + 1], ic = d.tris[t + 2];
							const Vector3 & pa = wp[ia], & pb = wp[ib], & pc = wp[ic];
							Vector3 fn = Vector3::crossproduct( pb - pa, pc - pa );
							const float twice = fn.length();
							if ( !( twice > 1e-12f ) )
								continue;
							fn = fn / twice;
							const float edge = std::max( { ( pb - pa ).length(), ( pc - pb ).length(), ( pa - pc ).length() } ) * float( dim );
							const int k = qBound( 1, int( std::ceil( edge / faceStep ) ), faceMax );
							const std::vector<float> & pat = samplePattern[size_t( k )];
							const double w = 0.5 * double( twice ) / double( k * k );
							for ( size_t sI = 0; sI + 2 < pat.size(); sI += 3 ) {
								const float wa = pat[sI], wb = pat[sI + 1], wc = pat[sI + 2];
								const Vector3 p = pa * wa + pb * wb + pc * wc;
								Vector3 n = wn[ia] * wa + wn[ib] * wb + wn[ic] * wc;
								if ( n.length() < 1e-4f )
									n = fn;
								n.normalize();
								const bool under = underTol >= 0.0f && scene.hn
									&& p[2] < scene.groundHeight( p[0], p[1] ) - underTol / float( dim );
								bool buried = false;
								const float ao = scene.ambientOcclusionFace( p, n, maxT, &buried, true );
								const float sk = wantSky ? scene.skyVisibilityFace( p, n, skyT, float( dim ), hist ) : 0.0f;
								if ( under ) {
									// kept apart: used only by a vertex with no sample above the ground
									aUnder++;
									const quint32 vs[3] = { ia, ib, ic };
									const float ws[3] = { wa, wb, wc };
									for ( int c = 0; c < 3; c++ ) {
										aoU[vs[c]] += w * ws[c] * ao;
										skyU[vs[c]] += w * ws[c] * sk;
										wU[vs[c]] += w * ws[c];
									}
									continue;
								}
								aSamples++;
								if ( buried )
									aBuried++;
								probeSample( p, n, ao, sk, buried );
								sP.push_back( p );
								sAo.push_back( ao );
								sSk.push_back( sk );
								sW.push_back( w );
								const quint32 vs[3] = { ia, ib, ic };
								const float ws[3] = { wa, wb, wc };
								for ( int c = 0; c < 3; c++ ) {
									aoAcc[vs[c]] += w * ws[c] * ao;
									skyAcc[vs[c]] += w * ws[c] * sk;
									wAcc[vs[c]] += w * ws[c];
								}
							}
						}
					}
					sTri[d.tris.size() / 3] = sP.size();
				};
				if ( lodgenBakeSpeedRed() )
					for ( int ri = 0; ri < int( recvList.size() ); ri++ )
						castRecv( ri );
				else
					lodgenParallelFor( int( recvList.size() ), castRecv );
				for ( size_t ri = 0; ri < recvList.size(); ri++ ) {
					const quint32 i = recvList[ri];
					const DecodedMesh & d = dm[instMesh[i]];
					RecvCast & ro = recvOut[ri];
					for ( int b = 0; b < 8; b++ )
						hist[b] += ro.hist[b];
					const std::vector<Vector3> & wp = ro.wp, & wn = ro.wn, & sP = ro.sP;
					const std::vector<double> & aoAcc = ro.aoAcc, & skyAcc = ro.skyAcc, & wAcc = ro.wAcc, & aoU = ro.aoU,
						& skyU = ro.skyU, & wU = ro.wU, & sW = ro.sW;
					const std::vector<size_t> & sTri = ro.sTri;
					const std::vector<float> & sAo = ro.sAo, & sSk = ro.sSk;
					{
						const quint32 base = quint32( cP.size() );
						const size_t sBase = cSP.size();
						cRecv.push_back( i );
						cFirst.push_back( base );
						for ( quint32 v = 0; v < d.count; v++ ) {
							cP.push_back( wp[v] );
							cN.push_back( wn[v] );
							cOwner.push_back( quint32( cRecv.size() - 1 ) );
							cAo.push_back( aoAcc[v] );
							cSk.push_back( skyAcc[v] );
							cW.push_back( wAcc[v] );
							cAoU.push_back( aoU[v] );
							cSkU.push_back( skyU[v] );
							cWU.push_back( wU[v] );
						}
						for ( quint32 x : d.tris )
							cT.push_back( base + x );
						for ( size_t t = 0; t < d.tris.size() / 3; t++ )
							cSTri.push_back( sBase + sTri[t] );
						cSP.insert( cSP.end(), sP.begin(), sP.end() );
						cSAo.insert( cSAo.end(), sAo.begin(), sAo.end() );
						cSSk.insert( cSSk.end(), sSk.begin(), sSk.end() );
						cSW.insert( cSW.end(), sW.begin(), sW.end() );
					}
					ro = RecvCast();
				}
				/* Steps 4 and 5 over the whole chunk and ring (lane AO2, bungo 2026-09-26 on the
				 * right round tower: "a hard AO cutoff, then the next face is totally white").
				 * A wall built of kit pieces is several placements; each piece averaged only its
				 * own samples, so two pieces meeting at one corner drew two values (136 bytes
				 * apart there). Corners of DIFFERENT placements at one point now pool as the
				 * copies inside one mesh do (0.5 u, within weldDeg). A flat patch still grows
				 * inside one placement only, so a street or a roof of many tiles keeps its
				 * detail; the final re-pool makes the pieces agree at every shared corner.
				 * WW_AO_WELD_ACROSS=0 keeps the pooling inside each placement (the refuter). */
				if ( !cRecv.empty() ) {
					cSTri.push_back( cSP.size() );
					struct { quint32 count; std::vector<quint32> tris; } d;
					d.count = quint32( cP.size() );
					d.tris.swap( cT );
					wp.swap( cP );
					wn.swap( cN );
					aoAcc.swap( cAo );
					skyAcc.swap( cSk );
					wAcc.swap( cW );
					aoU.swap( cAoU );
					skyU.swap( cSkU );
					wU.swap( cWU );
					sTri.swap( cSTri );
					// weldNodes over each placement's own corners, as before this round
					auto weldSlices = [&]( float cosW, std::vector<quint32> & out ) {
						out.resize( d.count );
						quint64 pooled = 0;
						std::vector<Vector3> sp, sn;
						std::vector<quint32> so;
						for ( size_t k = 0; k < cRecv.size(); k++ ) {
							const quint32 b0 = cFirst[k], b1 = k + 1 < cRecv.size() ? cFirst[k + 1] : d.count;
							sp.assign( wp.begin() + b0, wp.begin() + b1 );
							sn.assign( wn.begin() + b0, wn.begin() + b1 );
							pooled += LodgenAoScene::weldNodes( sp, sn, double( dim ) * 2.0, cosW, so );
							for ( quint32 v = 0; v < b1 - b0; v++ )
								out[b0 + v] = b0 + so[v];
						}
						return pooled;
					};
					sP.swap( cSP );
					sAo.swap( cSAo );
					sSk.swap( cSSk );
					sW.swap( cSW );
					/* 4. ONE VALUE PER SURFACE POINT (lane AO2, bungo 2026-09-26: "These
					 * split lines", on the ballpark roof, the tower faces and a lone box).
					 * A mesh splits a corner into copies for its UVs or its smoothing;
					 * step 2 gave each copy the mean of ITS OWN triangles only, so two
					 * copies at one point on one flat face drew two values, and the
					 * rasteriser a hard step between the triangles (Boston: 101,050
					 * co-located pairs with equal normals, mean jump 0 -> 25 bytes,
					 * 48% above 16). Copies at the same position (0.5 world u) whose
					 * normals lie within weldDeg pool their samples and share one value.
					 * 30 deg = Blender's auto-smooth default; across a crease of angle a
					 * the two hemispheres differ by a lune of a/180 of the hemisphere, so
					 * pooling below 30 deg moves at most 1/6 of the rays. Copies across a
					 * sharper crease keep their own values. WW_AO_WELD_DEG=-1 turns the
					 * pooling off (the refuter: bytes as ee52efc0). */
					std::vector<quint32> node;
					if ( weldDeg >= 0.0f && d.count > 1 ) {
						const float cosW = std::cos( weldDeg * 3.14159265f / 180.0f );
						if ( weldAcross ) {
							aWelded += LodgenAoScene::weldNodes( wp, wn, double( dim ) * 2.0, cosW, node );
							for ( quint32 v = 0; v < d.count; v++ )
								if ( cOwner[node[v]] != cOwner[v] )
									aAcross++;
						} else
							aWelded += weldSlices( cosW, node );
						std::vector<double> aoN( d.count, 0.0 ), skyN( d.count, 0.0 ), wN( d.count, 0.0 );
						std::vector<double> aoUN( d.count, 0.0 ), skyUN( d.count, 0.0 ), wUN( d.count, 0.0 );
						for ( quint32 v = 0; v < d.count; v++ ) {
							aoN[node[v]] += aoAcc[v];
							skyN[node[v]] += skyAcc[v];
							wN[node[v]] += wAcc[v];
							aoUN[node[v]] += aoU[v];
							skyUN[node[v]] += skyU[v];
							wUN[node[v]] += wU[v];
						}
						for ( quint32 v = 0; v < d.count; v++ ) {
							aoAcc[v] = aoN[node[v]];
							skyAcc[v] = skyN[node[v]];
							wAcc[v] = wN[node[v]];
							aoU[v] = aoUN[node[v]];
							skyU[v] = skyUN[node[v]];
							wU[v] = wUN[node[v]];
						}
					}
					std::vector<float> aoV( d.count, 0.0f ), skV( d.count, 0.0f );
					for ( quint32 v = 0; v < d.count; v++ ) {
						float ao, sk = 0.0f;
						if ( wAcc[v] > 0.0 ) {
							ao = float( aoAcc[v] / wAcc[v] );
							sk = float( skyAcc[v] / wAcc[v] );
						} else if ( wU[v] > 0.0 ) {
							// every sample under the ground: their mean, still one value per welded point
							ao = float( aoU[v] / wU[v] );
							sk = float( skyU[v] / wU[v] );
						} else {
							// on no triangle (or WW_AO_FACE_STEP=0): cast where it stands
							bool buried = false;
							ao = scene.ambientOcclusionFace( wp[v], wn[v], maxT, &buried, true );
							if ( wantSky )
								sk = scene.skyVisibilityFace( wp[v], wn[v], skyT, float( dim ), hist );
							aAtVertex++;
							if ( buried )
								aBuried++;
						}
						aoV[v] = ao;
						skV[v] = sk;
					}
					/* 5. FLAT PATCHES (lane AO2; bungo 2026-09-26: "The answer would be, to
					 * merge flat geometry"). The mesh is not edited (authored LOD meshes are
					 * never changed, and its split copies exist for their UVs): the VALUES
					 * are merged. Triangles joined through shared corner positions whose face
					 * normals lie within patchDeg of the seed triangle's, with every corner
					 * within 2 world u of its plane, form one flat patch. A patch takes ONE
					 * linear field a + b u + c v in its plane: the area-weighted least-squares
					 * fit to its corners' values, clamped to their range. Any triangulation
					 * draws a linear field exactly, so no single corner can draw a diagonal
					 * across a flat face, and a corner's copies on one patch get one value.
					 * Creases (normals further apart than patchDeg) are patch borders and keep
					 * their own values. A corner on several patches, or also on a loose
					 * triangle, takes the area-weighted mean; copies are then pooled again as
					 * in step 4. WW_AO_PATCH_DEG < 0 turns this off (bytes as step 4 alone). */
					const size_t nt = d.tris.size() / 3;
					if ( patchDeg >= 0.0f && nt >= 2 ) {
						std::vector<quint32> pnode;
						weldSlices( -2.0f, pnode );
						std::vector<Vector3> fnT( nt );
						std::vector<double> arT( nt, 0.0 );
						for ( size_t t = 0; t < nt; t++ ) {
							const Vector3 & pa = wp[d.tris[3 * t]], & pb = wp[d.tris[3 * t + 1]], & pc = wp[d.tris[3 * t + 2]];
							Vector3 fn = Vector3::crossproduct( pb - pa, pc - pa );
							const float len = fn.length();
							if ( len > 1e-12f ) {
								fnT[t] = fn / len;
								arT[t] = 0.5 * double( len ) * double( dim ) * double( dim );
							}
						}
						std::vector<std::pair<quint64, quint32>> edges;
						edges.reserve( nt * 3 );
						for ( size_t t = 0; t < nt; t++ )
							for ( size_t e = 0; e < 3; e++ ) {
								const quint32 a = pnode[d.tris[3 * t + e]], b = pnode[d.tris[3 * t + ( e + 1 ) % 3]];
								if ( a != b )
									edges.push_back( { ( quint64( std::min( a, b ) ) << 32 ) | quint64( std::max( a, b ) ), quint32( t ) } );
							}
						std::sort( edges.begin(), edges.end() );
						std::vector<std::vector<quint32>> nbr( nt );
						for ( size_t e0 = 0; e0 < edges.size(); ) {
							size_t e1 = e0 + 1;
							while ( e1 < edges.size() && edges[e1].first == edges[e0].first )
								e1++;
							for ( size_t x = e0; x < e1; x++ )
								for ( size_t y = e0; y < e1; y++ )
									if ( x != y && edges[x].second != edges[y].second )
										nbr[edges[x].second].push_back( edges[y].second );
							e0 = e1;
						}
						const float cosP = std::cos( patchDeg * 3.14159265f / 180.0f );
						const float tolD = 2.0f / float( dim );
						std::vector<qint32> patch( nt, -1 );
						std::vector<quint8> fitted( nt, 0 );
						std::vector<double> fAo( d.count, 0.0 ), fSk( d.count, 0.0 ), fW( d.count, 0.0 );
						std::vector<quint32> members, stack;
						for ( size_t t0 = 0; t0 < nt; t0++ ) {
							if ( patch[t0] >= 0 || !( arT[t0] > 0.0 ) )
								continue;
							const Vector3 n0 = fnT[t0];
							const Vector3 o = wp[d.tris[3 * t0]];
							members.clear();
							stack.assign( 1, quint32( t0 ) );
							patch[t0] = qint32( t0 );
							while ( !stack.empty() ) {
								const quint32 t = stack.back();
								stack.pop_back();
								members.push_back( t );
								for ( quint32 t2 : nbr[t] ) {
									if ( patch[t2] >= 0 || !( arT[t2] > 0.0 ) || cOwner[d.tris[3 * size_t( t2 )]] != cOwner[d.tris[3 * t0]]
										|| Vector3::dotproduct( fnT[t2], n0 ) < cosP )
										continue;
									bool onPlane = true;
									for ( size_t c = 0; c < 3; c++ )
										if ( std::fabs( Vector3::dotproduct( wp[d.tris[3 * size_t( t2 ) + c]] - o, n0 ) ) > tolD )
											onPlane = false;
									if ( !onPlane )
										continue;
									patch[t2] = qint32( t0 );
									stack.push_back( t2 );
								}
							}
							if ( members.size() < 2 )
								continue;   // one triangle draws its own linear field already
							Vector3 u = std::fabs( n0[0] ) < 0.9f ? Vector3::crossproduct( n0, Vector3( 1, 0, 0 ) )
								: Vector3::crossproduct( n0, Vector3( 0, 1, 0 ) );
							u.normalize();
							const Vector3 vv = Vector3::crossproduct( n0, u );
							auto coords = [&]( quint32 vi, double x[3] ) {
								const Vector3 q = wp[vi] - o;
								x[0] = 1.0;
								x[1] = double( Vector3::dotproduct( q, u ) ) * double( dim );
								x[2] = double( Vector3::dotproduct( q, vv ) ) * double( dim );
							};
							auto det3 = []( const double m[3][3] ) {
								return m[0][0] * ( m[1][1] * m[2][2] - m[1][2] * m[2][1] ) - m[0][1] * ( m[1][0] * m[2][2] - m[1][2] * m[2][0] )
									+ m[0][2] * ( m[1][0] * m[2][1] - m[1][1] * m[2][0] );
							};
							double M[3][3], bA[3], bS[3], loA, hiA, loS, hiS, det = 0.0;
							auto clearFit = [&]() {
								for ( int i = 0; i < 3; i++ ) {
									bA[i] = bS[i] = 0.0;
									for ( int j = 0; j < 3; j++ )
										M[i][j] = 0.0;
								}
								loA = loS = 1e9;
								hiA = hiS = -1e9;
							};
							auto addFit = [&]( const double x[3], double w, double a, double sv ) {
								for ( int i = 0; i < 3; i++ ) {
									for ( int j = 0; j < 3; j++ )
										M[i][j] += w * x[i] * x[j];
									bA[i] += w * x[i] * a;
									bS[i] += w * x[i] * sv;
								}
								loA = std::min( loA, a );
								hiA = std::max( hiA, a );
								loS = std::min( loS, sv );
								hiS = std::max( hiS, sv );
							};
							auto solvable = [&]() {
								det = det3( M );
								return std::fabs( det ) > 1e-9 * std::fabs( M[0][0] * M[1][1] * M[2][2] );
							};
							bool ok = false;
							if ( patchSamples ) {
								/* Fit the SAMPLES, not the corner values: the corner values are
								 * hat-weighted means that flatten a gradient (a wall foot read 12 bytes
								 * under its top against 33 at the corners before AO2); the samples' own
								 * least-squares plane keeps it. bungo 2026-09-26: "You can try more
								 * darkening at the bottom". Research only: WW_AO_PATCH_FIT=samples. */
								clearFit();
								for ( quint32 t : members )
									for ( size_t k = sTri[t]; k < sTri[size_t( t ) + 1]; k++ ) {
										const Vector3 q = sP[k] - o;
										const double x[3] = { 1.0, double( Vector3::dotproduct( q, u ) ) * double( dim ),
											double( Vector3::dotproduct( q, vv ) ) * double( dim ) };
										addFit( x, sW[k], double( sAo[k] ), double( sSk[k] ) );
									}
								ok = solvable();
								if ( ok ) {
									aPatchSampleFit++;
									// the samples lie inside the patch and its corners outside them: clamping the corners to
									// the samples' range would bend the plane there (a kink), so only 0..1 applies
									loA = loS = 0.0;
									hiA = hiS = 1.0;
								}
							}
							if ( !ok ) {
								clearFit();
								for ( quint32 t : members )
									for ( size_t c = 0; c < 3; c++ ) {
										const quint32 vi = d.tris[3 * size_t( t ) + c];
										double x[3];
										coords( vi, x );
										addFit( x, arT[t] / 3.0, double( aoV[vi] ), double( skV[vi] ) );
									}
								ok = solvable();
							}
							if ( !ok )
								continue;   // corners on one line: no plane to fit, keep the values
							auto solve = [&]( const double b[3], double cf[3] ) {
								for ( int k = 0; k < 3; k++ ) {
									double Mk[3][3];
									for ( int i = 0; i < 3; i++ )
										for ( int j = 0; j < 3; j++ )
											Mk[i][j] = j == k ? b[i] : M[i][j];
									cf[k] = det3( Mk ) / det;
								}
							};
							double cA[3], cS[3];
							solve( bA, cA );
							solve( bS, cS );
							aPatches++;
							aPatchTris += members.size();
							for ( quint32 t : members ) {
								fitted[t] = 1;
								for ( size_t c = 0; c < 3; c++ ) {
									const quint32 vi = d.tris[3 * size_t( t ) + c];
									double x[3];
									coords( vi, x );
									const double w = arT[t] / 3.0;
									fAo[vi] += w * std::clamp( cA[0] + cA[1] * x[1] + cA[2] * x[2], loA, hiA );
									fSk[vi] += w * std::clamp( cS[0] + cS[1] * x[1] + cS[2] * x[2], loS, hiS );
									fW[vi] += w;
								}
							}
						}
						// a corner also on loose (unfitted) triangles keeps their share of its own value
						for ( size_t t = 0; t < nt; t++ ) {
							if ( fitted[t] || !( arT[t] > 0.0 ) )
								continue;
							for ( size_t c = 0; c < 3; c++ ) {
								const quint32 vi = d.tris[3 * t + c];
								const double w = arT[t] / 3.0;
								fAo[vi] += w * double( aoV[vi] );
								fSk[vi] += w * double( skV[vi] );
								fW[vi] += w;
							}
						}
						if ( !node.empty() ) {
							std::vector<double> aoN( d.count, 0.0 ), skN( d.count, 0.0 ), wN( d.count, 0.0 );
							for ( quint32 v = 0; v < d.count; v++ ) {
								aoN[node[v]] += fAo[v];
								skN[node[v]] += fSk[v];
								wN[node[v]] += fW[v];
							}
							for ( quint32 v = 0; v < d.count; v++ ) {
								fAo[v] = aoN[node[v]];
								fSk[v] = skN[node[v]];
								fW[v] = wN[node[v]];
							}
						}
						for ( quint32 v = 0; v < d.count; v++ )
							if ( fW[v] > 0.0 ) {
								aoV[v] = float( fAo[v] / fW[v] );
								skV[v] = float( fSk[v] / fW[v] );
							}
					}
					/* 6. T-JUNCTIONS BETWEEN PLACEMENTS (lane AO2, the same tower). After step 4 the
					 * kit pieces agree at every corner they share, but a long piece often has no corner
					 * where a short neighbour's corner touches its edge (the tall wall panel beside a
					 * stack of two window panels). Its edge draws the straight line between its own two
					 * corners while the short piece's corner there draws its own value (63 bytes apart
					 * at the tower): a hard step along the panel boundary. The long piece cannot gain a
					 * vertex (authored meshes are never edited), so the corner lying on the edge takes
					 * the edge's value, the usual repair of a T-junction in baked vertex values. Only a
					 * coplanar contact counts: the corner within 0.5 world u of the edge and off both of
					 * its ends, its normal within 1 deg of the other face.
					 * Off with WW_AO_WELD_ACROSS=0. */
					if ( weldAcross && nt >= 1 ) {
						const float cell = 256.0f / float( dim ), tolT = 0.5f / float( dim );
						const float cosT = std::cos( 1.0f * 3.14159265f / 180.0f );
						auto cellOf = [&]( float x ) { return qint64( std::floor( x / cell ) ); };
						auto key = []( qint64 x, qint64 y, qint64 z ) {
							return ( quint64( x + ( 1 << 20 ) ) << 42 ) | ( quint64( y + ( 1 << 20 ) ) << 21 ) | quint64( z + ( 1 << 20 ) );
						};
						std::unordered_map<quint64, std::vector<quint32>> grid;
						std::vector<Vector3> fnJ( nt );
						for ( size_t t = 0; t < nt; t++ ) {
							const Vector3 & pa = wp[d.tris[3 * t]], & pb = wp[d.tris[3 * t + 1]], & pc = wp[d.tris[3 * t + 2]];
							Vector3 fn = Vector3::crossproduct( pb - pa, pc - pa );
							const float len = fn.length();
							if ( !( len > 1e-12f ) )
								continue;
							fnJ[t] = fn / len;
							qint64 lo[3], hi[3];
							for ( int a = 0; a < 3; a++ ) {
								lo[a] = cellOf( std::min( { pa[a], pb[a], pc[a] } ) - tolT );
								hi[a] = cellOf( std::max( { pa[a], pb[a], pc[a] } ) + tolT );
							}
							for ( qint64 x = lo[0]; x <= hi[0]; x++ )
								for ( qint64 y = lo[1]; y <= hi[1]; y++ )
									for ( qint64 z = lo[2]; z <= hi[2]; z++ )
										grid[key( x, y, z )].push_back( quint32( t ) );
						}
						// the contacts once: corner (its welded representative) on edge a-b at s
						struct TJoin { quint32 v, a, b; float s; };
						std::vector<TJoin> joins;
						auto rep = [&]( quint32 x ) { return node.empty() ? x : node[x]; };
						for ( quint32 v = 0; v < d.count; v++ ) {
							if ( rep( v ) != v )
								continue;
							const Vector3 & p = wp[v];
							const auto it = grid.find( key( cellOf( p[0] ), cellOf( p[1] ), cellOf( p[2] ) ) );
							if ( it == grid.end() )
								continue;
							for ( quint32 t : it->second ) {
								const quint32 * tv = &d.tris[3 * size_t( t )];
								if ( cOwner[tv[0]] == cOwner[v] || Vector3::dotproduct( fnJ[t], wn[v] ) < cosT
										|| std::fabs( Vector3::dotproduct( p - wp[tv[0]], fnJ[t] ) ) > tolT )
									continue;
								for ( int e = 0; e < 3; e++ ) {
									const quint32 a = tv[e], b = tv[( e + 1 ) % 3];
									const Vector3 ab = wp[b] - wp[a];
									const float L2 = Vector3::dotproduct( ab, ab );
									if ( !( L2 > 16.0f * tolT * tolT ) )
										continue;
									const float s = Vector3::dotproduct( p - wp[a], ab ) / L2, L = std::sqrt( L2 );
									if ( s * L <= tolT || ( 1.0f - s ) * L <= tolT || ( p - wp[a] - ab * s ).length() > tolT )
										continue;
									joins.push_back( { v, rep( a ), rep( b ), s } );
								}
							}
						}
						/* A corner on an edge whose own end is on a third piece's edge forms a chain;
							 * the values are settled in place (Gauss-Seidel) until no corner moves by more
							 * than a tenth of a byte, at most 64 sweeps. */
						if ( !joins.empty() ) {
							std::vector<quint8> jN( d.count, 0 );
							for ( int sweep = 0; sweep < 64; sweep++ ) {
								float moved = 0.0f;
								for ( size_t j0 = 0; j0 < joins.size(); ) {
									size_t j1 = j0;
									double sa = 0.0, ss = 0.0;
									for ( ; j1 < joins.size() && joins[j1].v == joins[j0].v; j1++ ) {
										const TJoin & J = joins[j1];
										sa += double( aoV[J.a] + J.s * ( aoV[J.b] - aoV[J.a] ) );
										ss += double( skV[J.a] + J.s * ( skV[J.b] - skV[J.a] ) );
									}
									const quint32 v = joins[j0].v;
									const float na = float( sa / double( j1 - j0 ) ), ns = float( ss / double( j1 - j0 ) );
									moved = std::max( moved, std::fabs( na - aoV[v] ) );
									aoV[v] = na;
									skV[v] = ns;
									j0 = j1;
								}
								if ( moved * 255.0f < 0.1f )
									break;
							}
							for ( const TJoin & J : joins )
								jN[J.v] = 1;
							for ( quint32 v = 0; v < d.count; v++ ) {
								const quint32 r = rep( v );
								if ( jN[r] ) {
									aoV[v] = aoV[r];
									skV[v] = skV[r];
									if ( r == v )
										aTJoin++;
								}
							}
						}
					}
					for ( size_t k = 0; k < cRecv.size(); k++ ) {
						LodiSrcInstance & r = set.instances[cRecv[k]];
						const quint32 b0 = cFirst[k], n = ( k + 1 < cRecv.size() ? cFirst[k + 1] : d.count ) - b0;
						r.vertexAo.resize( n );
						if ( wantSky )
							r.vertexSky.resize( n );
						if ( set.vertexGround )
							r.vertexGround.resize( n );
						for ( quint32 v = 0; v < n; v++ ) {
							r.vertexAo[v] = quint8( std::lround( std::min( 1.0f, std::max( 0.0f, aoV[b0 + v] ) ) * 255.0f ) );
							if ( wantSky )
								r.vertexSky[v] = quint8( std::lround( std::min( 1.0f, std::max( 0.0f, skV[b0 + v] ) ) * 255.0f ) );
							if ( set.vertexGround ) {
								/* v12: the stock ground-contact law at THIS vertex (src/features/far-lod/lodgen.cpp,
								 * CONTACT_RANGE): 1 at or below the bilinear ESM surface, 0 by
								 * 256 world u above it. The vertex's own placed position, not
								 * the across-face samples the AO pools: the ramp is geometry,
								 * not a cast, and has nothing to average. Miniature units. */
								const Vector3 & q = wp[b0 + v];
								const float g = ground.groundHeight( q[0], q[1] );
								const float gb = std::min( 1.0f, std::max( 0.0f, 1.0f - ( q[2] - g ) / ( 256.0f * inv ) ) );
								r.vertexGround[v] = quint8( std::lround( gb * 255.0f ) );
							}
						}
					}
				}
			}
			for ( int b = 0; b < 8; b++ )
				aSkyHist[size_t( b )] += hist[b];
		} );
		vaoCastSeconds = double( castClock.elapsed() ) / 1000.0;
		vaoSamples = aSamples;
		vaoBuried = aBuried;
		vaoAtVertex = aAtVertex;
		vaoRingLeftOut = aRingLeftOut;
		vaoWelded = aWelded;
		vaoAcross = aAcross;
		vaoTJoin = aTJoin;
		vaoOverTris = aOverTris;
		vaoOverInst = aOverInst;
		vaoTestTris = aTestTris;
		vaoTestInst = aTestInst;
		vaoUnder = aUnder;
		vaoPatches = aPatches;
		vaoPatchTris = aPatchTris;
		vaoPatchSampleFit = aPatchSampleFit;
		vaoScenes = aScenes;
		for ( int b = 0; b < 8; b++ )
			vskyHist[size_t( b )] = aSkyHist[size_t( b )];
		vaoChunks = int( chunkKeys.size() );
		for ( int x : chunkNoLand )
			vaoNoLand += x;
		for ( const LodiSrcInstance & r : set.instances ) {
			if ( r.vertexAo.empty() ) {
				vaoEmpty++;
				continue;
			}
			vaoInstances++;
			vaoBytes += r.vertexAo.size();
			for ( quint8 v : r.vertexAo ) {
				vaoSum += v;
				if ( v < 128 )
					vaoDark++;
			}
		}
		for ( const LodiSrcInstance & r : set.instances ) {
			if ( r.vertexSky.empty() )
				continue;
			vskyInstances++;
			vskyBytes += r.vertexSky.size();
			for ( quint8 v : r.vertexSky ) {
				vskySum += v;
				if ( v >= 128 )
					vskyOpen++;
			}
		}
		for ( const LodiSrcInstance & r : set.instances ) {
			if ( r.vertexGround.empty() )
				continue;
			vgndInstances++;
			vgndBytes += r.vertexGround.size();
			quint8 lo = 255, hi = 0;
			for ( quint8 v : r.vertexGround ) {
				vgndSum += v;
				vgndFull += ( v == 255 );
				vgndZero += ( v == 0 );
				lo = std::min( lo, v );
				hi = std::max( hi, v );
			}
			if ( hi - lo >= 128 )
				vgndSpan++;   // the placements one flat byte could never draw: half the ramp or more inside them
		}
	}
	/* ---- v7: THE GROUPING. bungo 2026-09-18: "The houses should be one object
	 * each though, for identity".
	 *
	 * THIS RULE IS A PROPOSAL. Every knob it turns is in `GroupKnobs` above
	 * this file's one emit function, so that ruling on it is a matter of
	 * changing four numbers rather than reading the loop. `identity` is NOT
	 * touched: it stays the stock bake's unique per-placement index, and the
	 * group is a SECOND word beside it (docs s4.9). */
	if ( s.lodiV7 ) {
		set.group = true;
		set.objectBased = s.objectBased;
		/* v13 (lane IDENT2, 2026-09-29): the writer makes the group ids FILE-WIDE
		 * (a u32 a placement), so a group cut by a chunk line keeps one id.
		 * WW_LODI_GROUPS_PER_CHUNK=1 is the exact way back: v7..v12's u16 per chunk. */
		set.groupPerChunk = wwEnvStr( "WW_LODI_GROUPS_PER_CHUNK" ) == QStringLiteral( "1" );
		const size_t ni = set.instances.size();
		std::vector<quint32> uf( ni );
		for ( size_t i = 0; i < ni; i++ )
			uf[i] = quint32( i );
		std::function<quint32( quint32 )> find = [&]( quint32 a ) {
			while ( uf[a] != a ) { uf[a] = uf[uf[a]]; a = uf[a]; }
			return a;
		};
		auto join = [&]( quint32 a, quint32 b ) {
			a = find( a ); b = find( b );
			if ( a != b )
				uf[std::max( a, b )] = std::min( a, b );
		};
		/* (i) A SCOL part's group is its SCOL reference's group. The parts of
		 * one static collection ARE one object and always were -- the stock
		 * bake split them only so each could carry its own draw key. */
		{
			std::unordered_map<quint32, quint32> scolFirst;
			for ( size_t i = 0; i < ni; i++ ) {
				if ( set.instances[i].scolPart < 0 )
					continue;
				auto f = scolFirst.find( set.instances[i].refFormId );
				if ( f == scolFirst.end() )
					scolFirst.emplace( set.instances[i].refFormId, quint32( i ) );
				else
					join( f->second, quint32( i ) );
			}
		}
		/* (ii) THE JOIN. Two rules live here and the command line picks one.
		 *
		 * PROXIMITY (the default since bungo's ruling of 2026-09-19): every
		 * placement that is NOT a tree and HAS a drawn LOD mesh joins a connected
		 * component with every other one whose MESH comes within
		 * `--identity-join-gap` world units (64 by default). Trees and card-only
		 * placements stay singletons.
		 *
		 * LEGACY (`--identity-join legacy`): the shipped rule -- only a placement
		 * whose BASE model path carries an `architecture` component joins, and it
		 * joins when the two WORLD AXIS-ALIGNED boxes are within 16 u on every
		 * axis. It is kept because it is the exact way back and because it is the
		 * red control of the gate: it must reproduce 588 groups on chunk 4.4.-12.
		 *
		 * WHY THE MEASURE CHANGED AND NOT ONLY THE NUMBER (lane IDENTPROX,
		 * scratchpad/identprox_20260919/RECOMMENDATION.txt): the box rule at 16 u
		 * ALREADY welds 286 placements across 9 Creation Kit layers into one
		 * 18,121-unit identity, because the elevated highway deck's axis-aligned
		 * box hangs over four South Boston city blocks. No gap fixes that; only
		 * the measure does. With the mesh measure the only identity above the
		 * 6,110 u threshold anywhere in the chunk, at every gap from 16 to 128 u,
		 * is the highway itself. */
		const bool legacyJoin = s.identityJoinLegacy;
		struct Box { float lo[3], hi[3]; };
		std::vector<Box> box( ni );
		std::vector<quint32> arch;          //!< the placements THIS rule lets join
		std::vector<quint16> meshOf( ni, quint16( LODO_NO_MESH ) );
		arch.reserve( archPlacements );
		for ( size_t i = 0; i < ni; i++ ) {
			const LodiSrcInstance & r = set.instances[i];
			Box & b = box[i];
			for ( int k = 0; k < 3; k++ ) { b.lo[k] = r.pos[k]; b.hi[k] = r.pos[k]; }
			quint16 mid = LODO_NO_MESH;
			if ( r.baseId < lib.bases.size() && r.mnamSlot < 4 )
				mid = lib.bases[r.baseId].rep[r.mnamSlot];
			meshOf[i] = mid;
			const bool hasMesh = ( mid != LODO_NO_MESH && mid < lib.meshes.size() );
			/* A TREE NEVER JOINS. Not a taste: a tree's far shadow is cast from its
			 * own authored LOD mesh with alpha test, and an identity shared with the
			 * wall it grows against would exclude that wall from the tree's shadow.
			 * The flag is the library's own (`LODO_BASE_TREE`), which is what the
			 * card baker and the foliage refusal already read. */
			const bool isTree = ( r.baseId < lib.bases.size() )
				&& ( lib.bases[r.baseId].flags & LODO_BASE_TREE ) != 0;
			const bool eligible = legacyJoin
				? ( i < instArch.size() && instArch[i] != 0 )
				: ( !isTree && hasMesh );
			if ( !eligible )
				continue;
			if ( KNOB.useBox && mid != LODO_NO_MESH && mid < lib.meshes.size() ) {
				// the mesh's eight local corners, placed, then re-bounded axis-aligned
				const LodoMesh & me = lib.meshes[mid];
				bool first = true;
				for ( int c = 0; c < 8; c++ ) {
					float lp[3];
					for ( int k = 0; k < 3; k++ )
						lp[k] = ( me.aabbMin[k] + ( ( c >> k ) & 1 ? me.aabbExtent[k] : 0.0f ) ) * r.scale;
					const float wx = r.rot[0] * lp[0] + r.rot[1] * lp[1] + r.rot[2] * lp[2] + r.pos[0];
					const float wy = r.rot[3] * lp[0] + r.rot[4] * lp[1] + r.rot[5] * lp[2] + r.pos[1];
					const float wz = r.rot[6] * lp[0] + r.rot[7] * lp[1] + r.rot[8] * lp[2] + r.pos[2];
					const float w[3] = { wx, wy, wz };
					for ( int k = 0; k < 3; k++ ) {
						b.lo[k] = first ? w[k] : std::min( b.lo[k], w[k] );
						b.hi[k] = first ? w[k] : std::max( b.hi[k], w[k] );
					}
					first = false;
				}
			} else {
				// the way back: the base's bound sphere at the quantised scale
				const float rad = r.boundRadius * r.scale;
				for ( int k = 0; k < 3; k++ ) { b.lo[k] = r.pos[k] - rad; b.hi[k] = r.pos[k] + rad; }
			}
			arch.push_back( quint32( i ) );
		}
		/* IDENT1 (2026-09-27): every non-tree placement's PLACED level-0
		 * triangles, nine floats each, with a bound per triangle, for the contact
		 * join and the building occluders. Built only when one of them runs, so
		 * the two ways back cost what they always cost. */
		const bool wantPlaced = s.identityJoinContact || ( s.occluders && s.occluderBuilding );
		std::vector<quint32> ptFirst( ni, 0 ), ptCount( ni, 0 );
		std::vector<float> ptw, ptb;            // 9 floats a triangle; 6 a triangle (lo xyz, hi xyz)
		std::vector<Box> tbox( ni );
		if ( wantPlaced ) {
			std::unordered_map<quint32, std::vector<float>> meshTri;
			auto localTris = [&]( quint16 mid ) -> const std::vector<float> & {
				auto it = meshTri.find( quint32( mid ) );
				if ( it != meshTri.end() )
					return it->second;
				std::vector<float> out;
				const LodoMesh & me = lib.meshes[mid];
				const quint32 c1 = me.clusterFirst + me.clusterCount;
				for ( quint32 cc = me.clusterFirst; cc < c1 && cc < lib.clusters.size(); cc++ ) {
					if ( cc >= lib.clusterLods.size() || lib.clusterLods[cc].level != 0 )
						continue;
					const LodoCluster & cl = lib.clusters[cc];
					float lv[48][3];
					int nv = 0;
					for ( int n = 0; n < int( cl.vertexCount ) && n < 48; n++ ) {
						const size_t vi = size_t( cl.vertexBase ) + size_t( n );
						if ( vi >= lib.vertices.size() )
							break;
						const LodoVertex & vv = lib.vertices[vi];
						for ( int k = 0; k < 3; k++ )
							lv[n][k] = me.aabbMin[k] + float( vv.pos[k] ) / 65535.0f * me.aabbExtent[k];
						nv++;
					}
					const size_t li = size_t( cc ) * 48;
					for ( int t = 0; t < int( cl.triangleCount ); t++ ) {
						if ( li + size_t( t ) * 3 + 2 >= lib.localIndices.size() )
							break;
						const int ix[3] = { lib.localIndices[li + size_t( t ) * 3 + 0],
							lib.localIndices[li + size_t( t ) * 3 + 1], lib.localIndices[li + size_t( t ) * 3 + 2] };
						if ( ix[0] >= nv || ix[1] >= nv || ix[2] >= nv )
							continue;
						for ( int v = 0; v < 3; v++ )
							for ( int k = 0; k < 3; k++ )
								out.push_back( lv[ix[v]][k] );
					}
				}
				return meshTri.emplace( quint32( mid ), std::move( out ) ).first->second;
			};
			for ( size_t i = 0; i < ni; i++ ) {
				const LodiSrcInstance & r = set.instances[i];
				const quint16 mid = meshOf[i];
				if ( mid == LODO_NO_MESH || mid >= lib.meshes.size() )
					continue;
				if ( r.baseId < lib.bases.size() && ( lib.bases[r.baseId].flags & LODO_BASE_TREE ) != 0 )
					continue;
				const std::vector<float> & lt = localTris( mid );
				ptFirst[i] = quint32( ptw.size() / 9 );
				Box & b = tbox[i];
				bool first = true;
				for ( size_t p = 0; p + 2 < lt.size(); p += 3 ) {
					// the same placement arithmetic as the join's samples: scale, rotation, position
					const float x = lt[p] * r.scale, y = lt[p + 1] * r.scale, z = lt[p + 2] * r.scale;
					const float w[3] = { r.rot[0] * x + r.rot[1] * y + r.rot[2] * z + r.pos[0],
						r.rot[3] * x + r.rot[4] * y + r.rot[5] * z + r.pos[1],
						r.rot[6] * x + r.rot[7] * y + r.rot[8] * z + r.pos[2] };
					for ( int k = 0; k < 3; k++ ) {
						ptw.push_back( w[k] );
						b.lo[k] = first ? w[k] : std::min( b.lo[k], w[k] );
						b.hi[k] = first ? w[k] : std::max( b.hi[k], w[k] );
					}
					first = false;
				}
				ptCount[i] = quint32( ptw.size() / 9 ) - ptFirst[i];
			}
			ptb.resize( ptw.size() / 9 * 6 );
			for ( size_t t = 0; t < ptw.size() / 9; t++ )
				for ( int k = 0; k < 3; k++ ) {
					ptb[t * 6 + k] = std::min( { ptw[t * 9 + k], ptw[t * 9 + 3 + k], ptw[t * 9 + 6 + k] } );
					ptb[t * 6 + 3 + k] = std::max( { ptw[t * 9 + k], ptw[t * 9 + 3 + k], ptw[t * 9 + 6 + k] } );
				}
		}
		if ( legacyJoin ) {
			const float T = KNOB.touchTolerance, G = KNOB.gridCell;
			std::unordered_map<quint64, std::vector<quint32>> grid;
			auto keyOf = []( int gx, int gy ) {
				return ( quint64( quint32( gx ) ) << 32 ) | quint32( gy );
			};
			for ( quint32 i : arch ) {
				const Box & b = box[i];
				const int gx0 = int( std::floor( ( b.lo[0] - T ) / G ) ), gx1 = int( std::floor( ( b.hi[0] + T ) / G ) );
				const int gy0 = int( std::floor( ( b.lo[1] - T ) / G ) ), gy1 = int( std::floor( ( b.hi[1] + T ) / G ) );
				for ( int gy = gy0; gy <= gy1; gy++ )
					for ( int gx = gx0; gx <= gx1; gx++ )
						grid[keyOf( gx, gy )].push_back( i );
			}
			for ( auto & cellIt : grid ) {
				std::vector<quint32> & v = cellIt.second;
				for ( size_t a = 0; a < v.size(); a++ )
					for ( size_t b2 = a + 1; b2 < v.size(); b2++ ) {
						const Box & A = box[v[a]];
						const Box & B = box[v[b2]];
						bool touch = true;
						for ( int k = 0; k < 3 && touch; k++ )
							if ( A.lo[k] - B.hi[k] > T || B.lo[k] - A.hi[k] > T )
								touch = false;
						if ( touch )
							join( v[a], v[b2] );
					}
			}
		} else if ( s.identityJoinContact ) {
			/* THE CONTACT JOIN (lane IDENT1, 2026-09-27; bungo: "object id needs to
			 * be per building"). Two pieces are one building when their PLACED
			 * level-0 triangles come within `KNOB.contactTol` of each other -- the
			 * exact triangle-to-triangle distance, 0 when they cross -- and the
			 * union does not make the group wider than `KNOB.groupCap` on X or Y.
			 * SCOL parts joined above, before any cap.
			 *
			 * THE ORDER IS THE RULE when the cap bites: the touching pairs are
			 * taken nearest first, then by the two placement indices, so the same
			 * set always makes the same groups. */
			QElapsedTimer joinClock;
			joinClock.start();
			const float TOL = KNOB.contactTol, CAP = KNOB.groupCap;
			const QByteArray dumpPath = wwEnv( "WW_LODI_GROUP_DUMP" );
			// the dump measures every pair out to 32 u, so the tolerance can be chosen from it
			const float MEAS = dumpPath.isEmpty() ? TOL : std::max( TOL, 32.0f );
			joinEligible = quint32( arch.size() );
			joinSamples = quint64( ptw.size() / 9 );
			const float G = KNOB.gridCell;
			auto gapOk = [MEAS]( const float * alo, const float * ahi, const float * blo, const float * bhi ) {
				for ( int k = 0; k < 3; k++ )
					if ( blo[k] - ahi[k] > MEAS || alo[k] - bhi[k] > MEAS )
						return false;
				return true;
			};
			std::unordered_map<quint64, std::vector<quint32>> grid;
			auto keyOf = []( int gx, int gy ) {
				return ( quint64( quint32( gx ) ) << 32 ) | quint32( gy );
			};
			for ( quint32 i : arch ) {
				if ( !ptCount[i] )
					continue;
				const Box & b = tbox[i];
				const float h = MEAS * 0.5f + 0.01f;
				const int gx0 = int( std::floor( ( b.lo[0] - h ) / G ) ), gx1 = int( std::floor( ( b.hi[0] + h ) / G ) );
				const int gy0 = int( std::floor( ( b.lo[1] - h ) / G ) ), gy1 = int( std::floor( ( b.hi[1] + h ) / G ) );
				for ( int gy = gy0; gy <= gy1; gy++ )
					for ( int gx = gx0; gx <= gx1; gx++ )
						grid[keyOf( gx, gy )].push_back( i );
			}
			std::vector<quint64> cand;
			for ( auto & cellIt : grid ) {
				const std::vector<quint32> & v = cellIt.second;
				for ( size_t a = 0; a < v.size(); a++ )
					for ( size_t b2 = a + 1; b2 < v.size(); b2++ ) {
						const quint32 i = std::min( v[a], v[b2] ), j = std::max( v[a], v[b2] );
						if ( gapOk( tbox[i].lo, tbox[i].hi, tbox[j].lo, tbox[j].hi ) )
							cand.push_back( ( quint64( i ) << 32 ) | j );
					}
			}
			std::sort( cand.begin(), cand.end() );
			cand.erase( std::unique( cand.begin(), cand.end() ), cand.end() );
			contactCandidates = cand.size();
			struct Ct { float d; quint32 i, j; };
			std::vector<Ct> near;
			{
				/* One pair per task, spread over the cores; each pair's answer is a
				 * pure function of the two triangle lists, so the thread count
				 * cannot change a byte. */
				std::vector<float> dist( cand.size(), -1.0f );
				std::atomic<quint64> tests( 0 );
				lodgenParallelFor( int( cand.size() ), [&]( int ci ) {
					const quint32 i = quint32( cand[size_t( ci )] >> 32 ), j = quint32( cand[size_t( ci )] & 0xFFFFFFFFu );
					std::vector<quint32> fa, fb;
					for ( quint32 t = ptFirst[i]; t < ptFirst[i] + ptCount[i]; t++ )
						if ( gapOk( &ptb[size_t( t ) * 6], &ptb[size_t( t ) * 6 + 3], tbox[j].lo, tbox[j].hi ) )
							fa.push_back( t );
					if ( fa.empty() )
						return;
					for ( quint32 t = ptFirst[j]; t < ptFirst[j] + ptCount[j]; t++ )
						if ( gapOk( &ptb[size_t( t ) * 6], &ptb[size_t( t ) * 6 + 3], tbox[i].lo, tbox[i].hi ) )
							fb.push_back( t );
					if ( fb.empty() )
						return;
					double best2 = double( MEAS ) * double( MEAS );
					bool found = false;
					quint64 n = 0;
					for ( size_t a = 0; a < fa.size() && !( found && best2 == 0.0 ); a++ ) {
						const float * A = &ptb[size_t( fa[a] ) * 6];
						for ( size_t b = 0; b < fb.size(); b++ ) {
							const float * B = &ptb[size_t( fb[b] ) * 6];
							double g2 = 0.0;
							for ( int k = 0; k < 3; k++ ) {
								const double g = std::max( { 0.0, double( B[k] ) - double( A[3 + k] ), double( A[k] ) - double( B[3 + k] ) } );
								g2 += g * g;
							}
							if ( g2 > best2 )
								continue;
							n++;
							const double d2 = triTriDist2( &ptw[size_t( fa[a] ) * 9], &ptw[size_t( fb[b] ) * 9] );
							if ( d2 <= best2 ) {
								best2 = d2;
								found = true;
								if ( best2 == 0.0 )
									break;
							}
						}
					}
					tests += n;
					if ( found )
						dist[size_t( ci )] = float( std::sqrt( best2 ) );
				} );
				contactTriTests = tests.load();
				for ( size_t ci = 0; ci < cand.size(); ci++ )
					if ( dist[ci] >= 0.0f )
						near.push_back( { dist[ci], quint32( cand[ci] >> 32 ), quint32( cand[ci] & 0xFFFFFFFFu ) } );
			}
			std::sort( near.begin(), near.end(), []( const Ct & a, const Ct & b ) {
				return a.d != b.d ? a.d < b.d : ( a.i != b.i ? a.i < b.i : a.j < b.j );
			} );
			/* IDENT2 (2026-09-29): THE NAMED LANDMARKS, joined before any contact
			 * pair and under no cap (bungo: "Landmark rule"). A placement belongs to
			 * the FIRST landmark whose prefix and circle it matches; one matched by
			 * a later landmark too is counted as a conflict and left with the first.
			 * The contact pass below still runs over the landmark's group: a union
			 * with it is refused like any other when the merged box passes the cap,
			 * so a landmark wider than the cap takes in no foreign piece, and one
			 * narrower than the cap (a Hub tower) joins what touches it as before. */
			std::vector<int> landmarkOf( ni, -1 );
			std::vector<LandmarkRule> rules;
			{
				QStringList problems;
				landmarkLoad( rules, &landmarkSource, &landmarkDigest, &problems );
				landmarkRules = quint32( rules.size() );
				for ( const QString & p : problems )
					landmarkLog.append( QStringLiteral( "list problem: " ) + p );
				for ( size_t i = 0; i < ni && !rules.empty(); i++ ) {
					if ( !ptCount[i] )
						continue;
					const QString model = landmarkModelOf( set.instances[i].baseName );
					if ( model.isEmpty() )
						continue;
					for ( size_t li = 0; li < rules.size(); li++ ) {
						const LandmarkRule & lr = rules[li];
						bool hit = false;
						for ( const QString & p : lr.prefixes )
							if ( model.startsWith( p ) ) { hit = true; break; }
						if ( hit && lr.hasCentre ) {
							const double dx = double( set.instances[i].pos[0] ) - lr.cx, dy = double( set.instances[i].pos[1] ) - lr.cy;
							hit = dx * dx + dy * dy <= lr.radius * lr.radius;
						}
						if ( !hit )
							continue;
						if ( landmarkOf[i] < 0 )
							landmarkOf[i] = int( li );
						else
							landmarkConflicts++;
					}
				}
				std::vector<qint64> firstOf( rules.size(), -1 );
				for ( size_t i = 0; i < ni; i++ ) {
					if ( landmarkOf[i] < 0 )
						continue;
					landmarkPieces++;
					qint64 & f0 = firstOf[size_t( landmarkOf[i] )];
					if ( f0 < 0 )
						f0 = qint64( i );
					else
						join( quint32( f0 ), quint32( i ) );
				}
			}
			/* IDENT2 follow-up (2026-09-29; bungo on the after pictures: "the
			 * landmarks are not whole yet"): THE FOOTPRINT. A landmark is its name
			 * prefixes PLUS the ground they cover. Its OUTLINE is the convex hull,
			 * on X/Y, of the name-matched pieces' placed boxes -- derived, not
			 * written by hand: Diamond City's hull follows the stadium walls, where
			 * its bounding box would take in the street blocks at its corners.
			 * Every other drawn piece whose box overlaps the outline and leaves it
			 * by no more than LANDMARK_FOOTPRINT_MARGIN joins the landmark, whatever
			 * its name, before the contact pass and under no cap; trees and plants
			 * never join, and a piece crossing out farther is refused and logged.
			 * The rule is PER PIECE, as bungo's words have it: a street block whose
			 * edge pieces stand inside the stadium (a shack wall, a window bay) gives
			 * those pieces to the landmark and keeps the rest -- the contact pass
			 * below cannot join the two halves back, because a landmark wider than
			 * the cap takes in nothing by contact. The margin sits in the gap the
			 * Boston bake measured: the pieces inside the outlines leave it by at
			 * most 319 u (box corners of rotated billboards and roof pieces), the
			 * nearest piece outside by 1,460 u (a whole-block LOD shell). */
			QStringList footDump;
			{
				const double LANDMARK_FOOTPRINT_MARGIN = 512.0;
				typedef std::array<double, 2> P2;
				auto cornersOf = [&]( size_t i, P2 c[4] ) {
					const Box & b = tbox[i];
					c[0] = { b.lo[0], b.lo[1] }; c[1] = { b.hi[0], b.lo[1] };
					c[2] = { b.hi[0], b.hi[1] }; c[3] = { b.lo[0], b.hi[1] };
				};
				auto isVeg = [&]( size_t i ) {
					const LodiSrcInstance & r = set.instances[i];
					if ( r.baseId < lib.bases.size() && ( lib.bases[r.baseId].flags & LODO_BASE_TREE ) != 0 )
						return true;
					const QString m = landmarkModelOf( r.baseName );
					return m.startsWith( QLatin1String( "landscape/trees/" ) ) || m.startsWith( QLatin1String( "landscape/plants/" ) )
						|| m.startsWith( QLatin1String( "landscape/vines/" ) ) || m.startsWith( QLatin1String( "landscape/grass/" ) );
				};
				std::vector<char> footTaken( ni, 0 );
				for ( size_t li = 0; li < rules.size(); li++ ) {
					std::vector<P2> pts;
					qint64 first = -1;
					for ( size_t i = 0; i < ni; i++ ) {
						if ( landmarkOf[i] != int( li ) )
							continue;
						if ( first < 0 )
							first = qint64( i );
						P2 c[4];
						cornersOf( i, c );
						pts.insert( pts.end(), c, c + 4 );
					}
					if ( first < 0 )
						continue;
					// Andrew's monotone chain, counter-clockwise, collinear points dropped
					std::sort( pts.begin(), pts.end() );
					pts.erase( std::unique( pts.begin(), pts.end() ), pts.end() );
					auto cross = []( const P2 & o, const P2 & a, const P2 & b ) {
						return ( a[0] - o[0] ) * ( b[1] - o[1] ) - ( a[1] - o[1] ) * ( b[0] - o[0] );
					};
					std::vector<P2> H( 2 * pts.size() + 1 );
					size_t k = 0;
					for ( size_t i = 0; i < pts.size(); i++ ) {
						while ( k >= 2 && cross( H[k - 2], H[k - 1], pts[i] ) <= 0.0 ) k--;
						H[k++] = pts[i];
					}
					for ( size_t i = pts.size() - 1, t = k + 1; i > 0; i-- ) {
						while ( k >= t && cross( H[k - 2], H[k - 1], pts[i - 1] ) <= 0.0 ) k--;
						H[k++] = pts[i - 1];
					}
					H.resize( k > 1 ? k - 1 : k );
					if ( H.size() < 3 ) {
						landmarkLog.append( QString( "%1: footprint skipped, the named pieces make no outline" ).arg( rules[li].name ) );
						continue;
					}
					{
						QString hl = QString( "# landmark-hull %1 margin %2" ).arg( rules[li].name ).arg( LANDMARK_FOOTPRINT_MARGIN, 0, 'f', 0 );
						for ( const P2 & h : H )
							hl += QString( " %1,%2" ).arg( h[0], 0, 'f', 1 ).arg( h[1], 0, 'f', 1 );
						footDump.append( hl );
					}
					// signed distance past the outline (<= 0 inside): the largest over the edges
					auto outside = [&H]( const P2 & q ) {
						double d = -1e300;
						for ( size_t e = 0; e < H.size(); e++ ) {
							const P2 & a = H[e], & b = H[( e + 1 ) % H.size()];
							const double ex = b[0] - a[0], ey = b[1] - a[1], L = std::sqrt( ex * ex + ey * ey );
							d = std::max( d, ( ( q[0] - a[0] ) * ey - ( q[1] - a[1] ) * ex ) / L );
						}
						return d;
					};
					double hx0 = 1e300, hy0 = 1e300, hx1 = -1e300, hy1 = -1e300;
					for ( const P2 & h : H ) {
						hx0 = std::min( hx0, h[0] ); hy0 = std::min( hy0, h[1] );
						hx1 = std::max( hx1, h[0] ); hy1 = std::max( hy1, h[1] );
					}
					// box vs convex outline, separating axes: the box's two, then the outline's edges
					auto overlaps = [&]( const Box & b, const P2 c[4] ) {
						if ( b.hi[0] < hx0 || b.lo[0] > hx1 || b.hi[1] < hy0 || b.lo[1] > hy1 )
							return false;
						for ( size_t e = 0; e < H.size(); e++ ) {
							const P2 & a = H[e], & bb = H[( e + 1 ) % H.size()];
							const double nx = bb[1] - a[1], ny = -( bb[0] - a[0] );
							double m = 1e300;
							for ( int q = 0; q < 4; q++ )
								m = std::min( m, ( c[q][0] - a[0] ) * nx + ( c[q][1] - a[1] ) * ny );
							if ( m > 0.0 )
								return false;
						}
						return true;
					};
					quint32 joined = 0, refused = 0, veg = 0;
					double worstIn = 0.0;
					for ( size_t i = 0; i < ni; i++ ) {
						if ( landmarkOf[i] >= 0 || footTaken[i] )
							continue;
						const LodiSrcInstance & r = set.instances[i];
						Box pb;
						if ( ptCount[i] )
							pb = tbox[i];
						else
							for ( int q = 0; q < 3; q++ )
								pb.lo[q] = pb.hi[q] = r.pos[q];
						P2 c[4] = { { pb.lo[0], pb.lo[1] }, { pb.hi[0], pb.lo[1] }, { pb.hi[0], pb.hi[1] }, { pb.lo[0], pb.hi[1] } };
						if ( !overlaps( pb, c ) )
							continue;
						if ( isVeg( i ) ) {
							veg++;	// trees and plants never join (a count, not a line each)
							continue;
						}
						if ( !ptCount[i] )
							continue;	// nothing drawn: no identity to give
						double w = -1e300;
						for ( int q = 0; q < 4; q++ )
							w = std::max( w, outside( c[q] ) );
						const QString m = landmarkModelOf( r.baseName );
						if ( w > LANDMARK_FOOTPRINT_MARGIN ) {
							refused++;
							landmarkLog.append( QString( "%1: footprint REFUSED %2 (ref %3): it crosses the outline by %4 u (margin %5 u)" )
								.arg( rules[li].name, m, QString::number( r.refFormId, 16 ) ).arg( w, 0, 'f', 0 ).arg( LANDMARK_FOOTPRINT_MARGIN, 0, 'f', 0 ) );
							footDump.append( QString( "# landmark-refused %1 i %2 over %3 %4" ).arg( rules[li].name ).arg( i ).arg( w, 0, 'f', 0 ).arg( m ) );
							continue;
						}
						footTaken[i] = 1;
						join( quint32( first ), quint32( i ) );
						joined++;
						worstIn = std::max( worstIn, w );
						footDump.append( QString( "# landmark-footprint %1 i %2 over %3 %4" ).arg( rules[li].name ).arg( i ).arg( w, 0, 'f', 0 ).arg( m ) );
					}
					landmarkFootprint += joined;
					landmarkLog.append( QString( "%1: footprint = convex hull of %2 point(s) around the named pieces' boxes, margin %3 u: "
						"%4 piece(s) inside joined (farthest out %5 u), %6 refused, %7 tree/plant placement(s) inside left alone" )
						.arg( rules[li].name ).arg( H.size() ).arg( LANDMARK_FOOTPRINT_MARGIN, 0, 'f', 0 ).arg( joined )
						.arg( worstIn, 0, 'f', 0 ).arg( refused ).arg( veg ) );
				}
			}
			// each group's world X/Y extent, carried on its root, for the cap
			std::vector<float> gb( ni * 4 );
			for ( size_t i = 0; i < ni; i++ ) {
				const bool hasT = ptCount[i] != 0;
				const LodiSrcInstance & r = set.instances[i];
				gb[i * 4 + 0] = hasT ? tbox[i].lo[0] : r.pos[0];
				gb[i * 4 + 1] = hasT ? tbox[i].lo[1] : r.pos[1];
				gb[i * 4 + 2] = hasT ? tbox[i].hi[0] : r.pos[0];
				gb[i * 4 + 3] = hasT ? tbox[i].hi[1] : r.pos[1];
			}
			for ( size_t i = 0; i < ni; i++ ) {
				const quint32 rt = find( quint32( i ) );
				if ( rt == i )
					continue;
				gb[rt * 4 + 0] = std::min( gb[rt * 4 + 0], gb[i * 4 + 0] );
				gb[rt * 4 + 1] = std::min( gb[rt * 4 + 1], gb[i * 4 + 1] );
				gb[rt * 4 + 2] = std::max( gb[rt * 4 + 2], gb[i * 4 + 2] );
				gb[rt * 4 + 3] = std::max( gb[rt * 4 + 3], gb[i * 4 + 3] );
			}
			std::vector<char> joinedEdge( near.size(), 0 );
			for ( size_t e = 0; e < near.size(); e++ ) {
				if ( near[e].d > TOL )
					break;
				contactTouching++;
				const quint32 ra = find( near[e].i ), rb = find( near[e].j );
				if ( ra == rb )
					continue;
				const float x0 = std::min( gb[ra * 4 + 0], gb[rb * 4 + 0] ), y0 = std::min( gb[ra * 4 + 1], gb[rb * 4 + 1] );
				const float x1 = std::max( gb[ra * 4 + 2], gb[rb * 4 + 2] ), y1 = std::max( gb[ra * 4 + 3], gb[rb * 4 + 3] );
				if ( CAP > 0.0f && ( x1 - x0 > CAP || y1 - y0 > CAP ) ) {
					contactCapRefused++;
					joinedEdge[e] = 2;
					continue;
				}
				join( ra, rb );
				const quint32 nr = std::min( ra, rb );
				gb[nr * 4 + 0] = x0; gb[nr * 4 + 1] = y0; gb[nr * 4 + 2] = x1; gb[nr * 4 + 3] = y1;
				joinPairs++;
				joinedEdge[e] = 1;
			}
			joinMs = joinClock.elapsed();
			/* IDENT2: one census line a landmark, after the contact pass, so it states
			 * the group the file gets: its pieces, what else joined it, its size, and
			 * the CHUNKS it spans. The .lodi group word is dense PER CHUNK (docs 4.9,
			 * u16), so a landmark over a chunk line is one group in the emitter and
			 * one id per chunk in the file -- the line says so rather than hiding it. */
			for ( size_t li = 0; li < rules.size(); li++ ) {
				const LandmarkRule & lr = rules[li];
				quint32 n = 0;
				std::set<quint32> roots;
				float x0 = 3.4e38f, y0 = 3.4e38f, x1 = -3.4e38f, y1 = -3.4e38f;
				for ( size_t i = 0; i < ni; i++ ) {
					if ( landmarkOf[i] != int( li ) )
						continue;
					n++;
					roots.insert( find( quint32( i ) ) );
					x0 = std::min( x0, tbox[i].lo[0] ); y0 = std::min( y0, tbox[i].lo[1] );
					x1 = std::max( x1, tbox[i].hi[0] ); y1 = std::max( y1, tbox[i].hi[1] );
				}
				QString where = lr.hasCentre
					? QString( " within %1 u of (%2, %3)" ).arg( lr.radius, 0, 'f', 0 ).arg( lr.cx, 0, 'f', 0 ).arg( lr.cy, 0, 'f', 0 )
					: QString();
				if ( !n ) {
					landmarkLog.append( QString( "%1: 0 pieces match `%2`%3 -- not in this bake" )
						.arg( lr.name, lr.prefixes.join( QChar( ';' ) ), where ) );
					continue;
				}
				const quint32 root = *roots.begin();
				quint32 members = 0;
				std::map<std::pair<int, int>, quint32> chunks;
				for ( size_t i = 0; i < ni; i++ )
					if ( find( quint32( i ) ) == root ) {
						members++;
						chunks[{ lodiChunkOf( set.instances[i].pos[0] ), lodiChunkOf( set.instances[i].pos[1] ) }]++;
					}
				QStringList cl;
				for ( const auto & c : chunks )
					cl.append( QString( "(%1,%2):%3" ).arg( c.first.first ).arg( c.first.second ).arg( c.second ) );
				landmarkLog.append( QString( "%1: %2 pieces match `%3`%4 -> %5 group(s); the group holds %6 "
					"(%7 not in the landmark), landmark extent %8 x %9 u; chunks %10 [%11]%12" )
					.arg( lr.name ).arg( n ).arg( lr.prefixes.join( QChar( ';' ) ), where ).arg( roots.size() )
					.arg( members ).arg( members - n )
					.arg( double( x1 - x0 ), 0, 'f', 0 ).arg( double( y1 - y0 ), 0, 'f', 0 )
					.arg( chunks.size() ).arg( cl.join( QChar( ' ' ) ) )
					.arg( chunks.size() > 1
						? ( set.groupPerChunk
							? QStringLiteral( " -- CROSSES A CHUNK LINE: the per-chunk u16 group word (WW_LODI_GROUPS_PER_CHUNK=1) gives it one id in each chunk" )
							: QStringLiteral( " -- crosses a chunk line; the v13 file-wide group word keeps it one id" ) )
						: QString() ) );
			}
			/* THE DUMP, a measuring surface and not a feature: one `P` line a
			 * placement and one `C` line a pair whose triangles come within 32 u,
			 * so the tolerance and the cap are chosen from data. */
			if ( !dumpPath.isEmpty() ) {
				QFile df( QString::fromLocal8Bit( dumpPath ) );
				if ( df.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) {
					QTextStream ts( &df );
					ts << "# IDENT1 group dump v1: tol " << TOL << " cap " << CAP << " measure " << MEAS << "\n";
					ts << "# P i ref part base tree tris x y z lox loy loz hix hiy hiz root name\n";
					ts << "# C i j dist joined(1 joined, 2 refused by the cap, 0 already one or past tol)\n";
					ts << "# landmarks " << landmarkSource << " digest " << landmarkDigest << " rules " << landmarkRules
					   << " pieces " << landmarkPieces << "\n";
					for ( const QString & fl : footDump )
						ts << fl << "\n";
					for ( size_t i = 0; i < ni; i++ ) {
						const LodiSrcInstance & r = set.instances[i];
						const quint32 bf = r.baseId < lib.bases.size() ? lib.bases[r.baseId].formId : 0u;
						const bool tree = r.baseId < lib.bases.size() && ( lib.bases[r.baseId].flags & LODO_BASE_TREE ) != 0;
						const Box & b = tbox[i];
						ts << "P " << i << ' ' << QString::number( r.refFormId, 16 ) << ' ' << r.scolPart << ' '
						   << QString::number( bf, 16 ) << ' ' << ( tree ? 1 : 0 ) << ' ' << ptCount[i] << ' '
						   << QString::number( r.pos[0], 'f', 1 ) << ' ' << QString::number( r.pos[1], 'f', 1 ) << ' '
						   << QString::number( r.pos[2], 'f', 1 );
						for ( int k = 0; k < 3; k++ )
							ts << ' ' << QString::number( ptCount[i] ? b.lo[k] : r.pos[k], 'f', 1 );
						for ( int k = 0; k < 3; k++ )
							ts << ' ' << QString::number( ptCount[i] ? b.hi[k] : r.pos[k], 'f', 1 );
						ts << ' ' << find( quint32( i ) ) << ' ' << r.baseName << "\n";
					}
					for ( size_t e = 0; e < near.size(); e++ )
						ts << "C " << near[e].i << ' ' << near[e].j << ' ' << QString::number( near[e].d, 'f', 3 )
						   << ' ' << int( joinedEdge[e] ) << "\n";
				}
			}
		} else {
			/* THE MESH-TO-MESH JOIN, in three steps and no approximation of the
			 * third one.
			 *
			 * THE MEASURE is the one lane IDENTPROX measured and named `mesh`: the
			 * minimum distance between two SAMPLE SETS, each the placed level-0 LOD
			 * vertices PLUS every level-0 triangle's three edge midpoints and its
			 * centroid. It is a point-set measure, so it NEVER reports less than the
			 * true surface-to-surface distance and reports at most that distance
			 * plus the two sample sets' covering radii -- and the covering radius of
			 * {vertices, edge midpoints, centroid} over a triangle is at most half
			 * its longest edge. It therefore joins CONSERVATIVELY: a pair it joins
			 * is genuinely within the gap, and the only error it can make is to
			 * leave a pair apart that a point-to-triangle measure would join. That
			 * is the same arithmetic the Python sweep ran, which is why the two
			 * counts are comparable at all (root MISTAKES: a refuter that shares the
			 * producer's code measures agreement, not correctness -- here the
			 * sharing is a DEFINITION and the two implementations are independent).
			 *
			 * THE COST is one pass over the samples, not a pair walk: every sample
			 * of every eligible placement goes into one uniform grid whose cell IS
			 * the gap, and each sample then looks at its own cell and the 26 around
			 * it. Two placements already in one set cost a `find` and nothing else,
			 * which is what keeps a 205-placement building cheap. */
			QElapsedTimer joinClock;
			joinClock.start();
			const float T = ( s.identityJoinGap > 0.0f ) ? s.identityJoinGap : 64.0f;
			/* One sample set per MESH, in LOCAL units, built on first use: a region
			 * draws a few hundred meshes and tens of thousands of placements. */
			std::unordered_map<quint32, std::vector<float>> meshPts;
			auto samplesOf = [&]( quint16 mid ) -> const std::vector<float> & {
				auto it = meshPts.find( quint32( mid ) );
				if ( it != meshPts.end() )
					return it->second;
				std::vector<float> out;
				const LodoMesh & me = lib.meshes[mid];
				const quint32 c1 = me.clusterFirst + me.clusterCount;
				for ( quint32 cc = me.clusterFirst; cc < c1 && cc < lib.clusters.size(); cc++ ) {
					if ( cc >= lib.clusterLods.size() || lib.clusterLods[cc].level != 0 )
						continue;
					const LodoCluster & cl = lib.clusters[cc];
					float lv[48][3];
					int nv = 0;
					for ( int n = 0; n < int( cl.vertexCount ) && n < 48; n++ ) {
						const size_t vi = size_t( cl.vertexBase ) + size_t( n );
						if ( vi >= lib.vertices.size() )
							break;
						const LodoVertex & vv = lib.vertices[vi];
						for ( int k = 0; k < 3; k++ )
							lv[n][k] = me.aabbMin[k] + float( vv.pos[k] ) / 65535.0f * me.aabbExtent[k];
						out.push_back( lv[n][0] ); out.push_back( lv[n][1] ); out.push_back( lv[n][2] );
						nv++;
					}
					const size_t li = size_t( cc ) * 48;
					for ( int t = 0; t < int( cl.triangleCount ); t++ ) {
						if ( li + size_t( t ) * 3 + 2 >= lib.localIndices.size() )
							break;
						const int ia = lib.localIndices[li + size_t( t ) * 3 + 0];
						const int ib = lib.localIndices[li + size_t( t ) * 3 + 1];
						const int ic = lib.localIndices[li + size_t( t ) * 3 + 2];
						if ( ia >= nv || ib >= nv || ic >= nv )
							continue;
						for ( int k = 0; k < 3; k++ ) out.push_back( 0.5f * ( lv[ia][k] + lv[ib][k] ) );
						for ( int k = 0; k < 3; k++ ) out.push_back( 0.5f * ( lv[ib][k] + lv[ic][k] ) );
						for ( int k = 0; k < 3; k++ ) out.push_back( 0.5f * ( lv[ic][k] + lv[ia][k] ) );
						for ( int k = 0; k < 3; k++ )
							out.push_back( ( lv[ia][k] + lv[ib][k] + lv[ic][k] ) / 3.0f );
					}
				}
				/* A mesh whose level-0 clusters this reader could not walk keeps ONE
				 * sample -- the centre of its own AABB -- rather than none, so it is
				 * still a placement that can join something instead of silently
				 * becoming a singleton for a reason no line of the census states. */
				if ( out.empty() )
					for ( int k = 0; k < 3; k++ )
						out.push_back( me.aabbMin[k] + me.aabbExtent[k] * 0.5f );
				return meshPts.emplace( quint32( mid ), std::move( out ) ).first->second;
			};
			std::vector<float> pts;
			std::vector<quint32> owner;
			for ( quint32 i : arch ) {
				if ( meshOf[i] == LODO_NO_MESH || meshOf[i] >= lib.meshes.size() )
					continue;
				const LodiSrcInstance & r = set.instances[i];
				const std::vector<float> & lp = samplesOf( meshOf[i] );
				/* No reserve( size() + n ) here: an exact reserve per placement defeats the
				 * vector's doubling, so every placement copied the whole array again --
				 * 42,306 copies of up to 23 MB, ~100 s of Boston's 103 s join (lane GPU1,
				 * measured offline on the bake's own join input: the walk is 0.5 s). */
				for ( size_t p = 0; p + 2 < lp.size(); p += 3 ) {
					/* The SAME placement arithmetic the box above uses: scale on the
					 * local point, then the row-major rotation, then the position. */
					const float x = lp[p] * r.scale, y = lp[p + 1] * r.scale, z = lp[p + 2] * r.scale;
					pts.push_back( r.rot[0] * x + r.rot[1] * y + r.rot[2] * z + r.pos[0] );
					pts.push_back( r.rot[3] * x + r.rot[4] * y + r.rot[5] * z + r.pos[1] );
					pts.push_back( r.rot[6] * x + r.rot[7] * y + r.rot[8] * z + r.pos[2] );
					owner.push_back( i );
				}
			}
			joinEligible = quint32( arch.size() );
			joinSamples = quint64( owner.size() );
			/* The cell key packs three signed cell indices into 21 bits each. At a
			 * 64-unit cell that is +/- 67 million world units an axis, five hundred
			 * times the widest Bethesda worldspace, so two different cells cannot
			 * share a key and no join can come from an aliased bucket. */
			auto cellOf = [T]( float v ) { return int( std::floor( double( v ) / double( T ) ) ); };
			auto keyOf3 = []( int gx, int gy, int gz ) {
				return ( ( quint64( quint32( gx ) ) & 0x1FFFFFull ) << 42 )
					| ( ( quint64( quint32( gy ) ) & 0x1FFFFFull ) << 21 )
					| ( quint64( quint32( gz ) ) & 0x1FFFFFull );
			};
			/* GROUPED BY (CELL, PLACEMENT) (lane GPU1, 2026-09-26). The first walk
			 * went sample by sample: every sample looked at every sample of the 27
			 * cells around it and paid a `find` on each one of another placement --
			 * 1,330 s of the whole-map bake, the largest single stage after the
			 * terrain pyramid. The samples of one placement in one cell are now ONE
			 * group, and the walk goes group pair by group pair: one `find` per pair,
			 * a box test that can only ever SKIP pairs no sample pair of which is
			 * within the gap (it keeps a margin, so rounding cannot make it skip a
			 * pair the sample test would join), then the same sample test as before
			 * until the first hit.
			 *
			 * WHY THE BYTES CANNOT MOVE. The groups a bake writes are the connected
			 * components of "some sample of A is within the gap of some sample of B".
			 * The old walk and this one test the same sample pairs with the same
			 * float expression, differ only in which pairs they skip because the two
			 * placements are ALREADY in one set (which never changes a component),
			 * and the union keeps the smaller index as the root whatever the order.
			 * `joinPairs` counts successful unions, which is (placements joined) minus
			 * (components they form) in any order. */
			struct Smp { quint64 key; quint32 own; quint32 p; };
			std::vector<Smp> smp( owner.size() );
			for ( size_t p = 0; p < owner.size(); p++ )
				smp[p] = { keyOf3( cellOf( pts[p * 3] ), cellOf( pts[p * 3 + 1] ), cellOf( pts[p * 3 + 2] ) ),
					owner[p], quint32( p ) };
			std::sort( smp.begin(), smp.end(), []( const Smp & a, const Smp & b ) {
				return a.key != b.key ? a.key < b.key : ( a.own != b.own ? a.own < b.own : a.p < b.p );
			} );
			struct Grp { quint64 key; quint32 own, first, count; float lo[3], hi[3]; int gx, gy, gz; };
			std::vector<Grp> grp;
			std::vector<quint32> cellFirst;      // per cell: its first group; cellFirst.back() = end
			std::unordered_map<quint64, quint32> cellIndex;
			for ( size_t a = 0; a < smp.size(); ) {
				size_t b = a;
				while ( b < smp.size() && smp[b].key == smp[a].key && smp[b].own == smp[a].own )
					b++;
				if ( grp.empty() || grp.back().key != smp[a].key ) {
					cellIndex.emplace( smp[a].key, quint32( cellFirst.size() ) );
					cellFirst.push_back( quint32( grp.size() ) );
				}
				Grp g;
				g.key = smp[a].key; g.own = smp[a].own; g.first = quint32( a ); g.count = quint32( b - a );
				const quint32 p0 = smp[a].p;
				for ( int k = 0; k < 3; k++ ) { g.lo[k] = pts[size_t( p0 ) * 3 + k]; g.hi[k] = g.lo[k]; }
				for ( size_t c = a + 1; c < b; c++ )
					for ( int k = 0; k < 3; k++ ) {
						const float v = pts[size_t( smp[c].p ) * 3 + k];
						g.lo[k] = std::min( g.lo[k], v ); g.hi[k] = std::max( g.hi[k], v );
					}
				g.gx = cellOf( pts[size_t( p0 ) * 3] ); g.gy = cellOf( pts[size_t( p0 ) * 3 + 1] );
				g.gz = cellOf( pts[size_t( p0 ) * 3 + 2] );
				grp.push_back( g );
				a = b;
			}
			cellFirst.push_back( quint32( grp.size() ) );
			const float T2 = T * T;
			const float boxSkip = T * 1.001f + 0.001f;     // a gap past this is past T for every sample pair
			for ( size_t gi = 0; gi < grp.size(); gi++ ) {
				const Grp & A = grp[gi];
				for ( int dz = -1; dz <= 1; dz++ )
					for ( int dy = -1; dy <= 1; dy++ )
						for ( int dx = -1; dx <= 1; dx++ ) {
							auto cit = cellIndex.find( keyOf3( A.gx + dx, A.gy + dy, A.gz + dz ) );
							if ( cit == cellIndex.end() )
								continue;
							const quint32 h1 = cellFirst[cit->second + 1];
							for ( quint32 hi = std::max( cellFirst[cit->second], quint32( gi + 1 ) ); hi < h1; hi++ ) {
								const Grp & B = grp[hi];      // every unordered pair once: B after A
								if ( B.own == A.own )
									continue;
								bool far = false;
								for ( int k = 0; k < 3 && !far; k++ )
									far = ( B.lo[k] - A.hi[k] > boxSkip ) || ( A.lo[k] - B.hi[k] > boxSkip );
								if ( far || find( A.own ) == find( B.own ) )
									continue;
								bool hit = false;
								for ( quint32 ia = A.first; ia < A.first + A.count && !hit; ia++ ) {
									const size_t p = smp[ia].p;
									for ( quint32 ib = B.first; ib < B.first + B.count; ib++ ) {
										const size_t q = smp[ib].p;
										const float ex = pts[p * 3] - pts[q * 3];
										const float ey = pts[p * 3 + 1] - pts[q * 3 + 1];
										const float ez = pts[p * 3 + 2] - pts[q * 3 + 2];
										if ( ex * ex + ey * ey + ez * ez <= T2 ) { hit = true; break; }
									}
								}
								if ( hit ) {
									join( A.own, B.own );
									joinPairs++;
								}
							}
						}
			}
			joinMs = joinClock.elapsed();
		}
		if ( s.objectBased ) {
			/* v14 OBJECT-BASED MODE (lane objectlod1, opt-in):
			 * 1) Group touching modular building-kit pieces within 64 u (bridging
			 *    modular kit seams / simplified LOD0 gaps) capped by KNOB.groupCap.
			 * 2) Collect each cell's XCRI PreCombined refs + _oc.nif shape hashes & AABBs,
			 *    match exact instances into set.pcmb, and group co-combined building parts
			 *    within 96..128 u under KNOB.groupCap so buildings swap 100% atomically. */
			const QString dataRoot = ( s.loader == lodgenNativeLoadModel && s.user )
				? *static_cast<const QString *>( s.user ) : QString();
			std::vector<Box> pbox( ni );
			std::vector<bool> instTree( ni, false );
			std::vector<bool> instEligibleKit( ni, false );
			std::vector<float> gb( ni * 4, 0.0f );
			for ( size_t i = 0; i < ni; i++ ) {
				const LodiSrcInstance & r = set.instances[i];
				const LodoBase * bp = r.baseId < lib.bases.size() ? &lib.bases[r.baseId] : nullptr;
				const bool isTree = bp && ( bp->flags & LODO_BASE_TREE ) != 0;
				instTree[i] = isTree;
				if ( ptCount[i] != 0 ) {
					pbox[i] = tbox[i];
				} else if ( box[i].hi[0] > box[i].lo[0] || box[i].hi[1] > box[i].lo[1] || box[i].hi[2] > box[i].lo[2] ) {
					pbox[i] = box[i];
				} else {
					const float hr = std::max( 1.0f, r.boundRadius * lodiScaleQuantised( r.scale ) );
					for ( int k = 0; k < 3; k++ ) {
						pbox[i].lo[k] = r.pos[k] - hr;
						pbox[i].hi[k] = r.pos[k] + hr;
					}
				}
				const bool hasMesh = bp && ( ( r.mnamSlot < 4 && bp->rep[r.mnamSlot] != LODO_NO_MESH )
					|| bp->rep[0] != LODO_NO_MESH || bp->rep[1] != LODO_NO_MESH
					|| bp->rep[2] != LODO_NO_MESH || bp->rep[3] != LODO_NO_MESH );
				const bool isKit = !isTree && hasMesh && ( ( i < instArch.size() && instArch[i] != 0 )
					|| isModularBuildingKit( r.baseName ) || r.scolPart >= 0 );
				instEligibleKit[i] = isKit;
				gb[i * 4 + 0] = pbox[i].lo[0];
				gb[i * 4 + 1] = pbox[i].lo[1];
				gb[i * 4 + 2] = pbox[i].hi[0];
				gb[i * 4 + 3] = pbox[i].hi[1];
			}
			for ( size_t i = 0; i < ni; i++ ) {
				const quint32 rt = find( quint32( i ) );
				if ( rt == i )
					continue;
				gb[rt * 4 + 0] = std::min( gb[rt * 4 + 0], gb[i * 4 + 0] );
				gb[rt * 4 + 1] = std::min( gb[rt * 4 + 1], gb[i * 4 + 1] );
				gb[rt * 4 + 2] = std::max( gb[rt * 4 + 2], gb[i * 4 + 2] );
				gb[rt * 4 + 3] = std::max( gb[rt * 4 + 3], gb[i * 4 + 3] );
			}
			const float CAP = KNOB.groupCap;
			auto boxGapSq = []( const Box & a, const Box & b ) -> float {
				float d2 = 0.0f;
				for ( int k = 0; k < 3; k++ ) {
					const float g = std::max( { 0.0f, a.lo[k] - b.hi[k], b.lo[k] - a.hi[k] } );
					d2 += g * g;
				}
				return d2;
			};
			auto tryJoinCapped = [&]( quint32 a, quint32 b ) -> bool {
				const quint32 ra = find( a ), rb = find( b );
				if ( ra == rb )
					return false;
				const float x0 = std::min( gb[ra * 4 + 0], gb[rb * 4 + 0] );
				const float y0 = std::min( gb[ra * 4 + 1], gb[rb * 4 + 1] );
				const float x1 = std::max( gb[ra * 4 + 2], gb[rb * 4 + 2] );
				const float y1 = std::max( gb[ra * 4 + 3], gb[rb * 4 + 3] );
				if ( CAP > 0.0f && ( x1 - x0 > CAP || y1 - y0 > CAP ) )
					return false;
				join( ra, rb );
				const quint32 nr = std::min( ra, rb );
				gb[nr * 4 + 0] = x0; gb[nr * 4 + 1] = y0; gb[nr * 4 + 2] = x1; gb[nr * 4 + 3] = y1;
				return true;
			};

			// (1) Modular building-kit seam bridge (up to 64 u between building kit pieces)
			{
				constexpr float KIT_GAP = 64.0f;
				constexpr float KIT_GRID = 128.0f;
				std::unordered_map<qint64, std::vector<quint32>> grid;
				auto cellKey = []( int gx, int gy ) -> qint64 {
					return ( qint64( gx ) << 32 ) ^ quint32( gy );
				};
				for ( size_t i = 0; i < ni; i++ ) {
					if ( !instEligibleKit[i] )
						continue;
					const int x0 = int( std::floor( ( pbox[i].lo[0] - KIT_GAP ) / KIT_GRID ) );
					const int x1 = int( std::floor( ( pbox[i].hi[0] + KIT_GAP ) / KIT_GRID ) );
					const int y0 = int( std::floor( ( pbox[i].lo[1] - KIT_GAP ) / KIT_GRID ) );
					const int y1 = int( std::floor( ( pbox[i].hi[1] + KIT_GAP ) / KIT_GRID ) );
					for ( int gx = x0; gx <= x1; gx++ )
						for ( int gy = y0; gy <= y1; gy++ )
							grid[cellKey( gx, gy )].push_back( quint32( i ) );
				}
				struct CandPair { float d2; quint32 a, b; };
				std::vector<CandPair> pairs;
				std::set<quint64> seenPair;
				const float maxD2 = KIT_GAP * KIT_GAP;
				for ( const auto & kv : grid ) {
					const std::vector<quint32> & v = kv.second;
					if ( v.size() < 2 )
						continue;
					for ( size_t a = 0; a < v.size(); a++ ) {
						for ( size_t b = a + 1; b < v.size(); b++ ) {
							const quint32 ia = std::min( v[a], v[b] ), ib = std::max( v[a], v[b] );
							if ( ia == ib || find( ia ) == find( ib ) )
								continue;
							const float d2 = boxGapSq( pbox[ia], pbox[ib] );
							if ( d2 > maxD2 )
								continue;
							const quint64 pk = ( quint64( ia ) << 32 ) | ib;
							if ( seenPair.insert( pk ).second )
								pairs.push_back( { d2, ia, ib } );
						}
					}
				}
				std::sort( pairs.begin(), pairs.end(), []( const CandPair & x, const CandPair & y ) {
					return std::tie( x.d2, x.a, x.b ) < std::tie( y.d2, y.a, y.b );
				} );
				for ( const CandPair & cp : pairs )
					if ( tryJoinCapped( cp.a, cp.b ) )
						objModeStats.kitJoins++;
			}

			// (2) XCRI PreCombined -> .lodi mapping (PCMB) + precombined cluster grouping
			{
				std::unordered_map<quint32, std::vector<quint32>> refToInsts;
				refToInsts.reserve( ni );
				std::set<std::pair<int, int>> activeCells;
				for ( size_t i = 0; i < ni; i++ ) {
					const quint32 rf = set.instances[i].refFormId;
					if ( !rf )
						continue;
					refToInsts[rf].push_back( quint32( i ) );
					const int cx = int( std::floor( set.instances[i].pos[0] / LODI_CELL_UNITS ) );
					const int cy = int( std::floor( set.instances[i].pos[1] / LODI_CELL_UNITS ) );
					for ( int dx = -1; dx <= 1; dx++ )
						for ( int dy = -1; dy <= 1; dy++ )
							activeCells.insert( { cx + dx, cy + dy } );
				}

				struct PcmbMeshJob
				{
					qint16 cellX = 0, cellY = 0;
					quint32 cellForm24 = 0, meshKey = 0;
					QString relPath;
					std::vector<quint32> candInsts;
					std::vector<ParsedPcmbShape> shapes;
					bool nifOk = false;
				};
				std::vector<PcmbMeshJob> jobs;
				for ( const auto & cc : activeCells ) {
					const quint32 cellForm = world.cellForm( cc.first, cc.second );
					if ( !cellForm )
						continue;
					const EsmCellPrevis cp = world.cellPrevis( cellForm );
					if ( !cp.exists || cp.combinedMeshKeys.isEmpty()
						|| cp.combinedRefKeys.size() != cp.combinedRefIds.size() )
						continue;
					bool anyRefHit = false;
					for ( quint32 rid : cp.combinedRefIds ) {
						if ( refToInsts.find( rid ) != refToInsts.end() ) {
							anyRefHit = true;
							break;
						}
					}
					if ( !anyRefHit )
						continue;

					objModeStats.xcriCells++;
					const QVector<EsmRefSource> rs = world.refSources( world.cellChildGroups( cc.first, cc.second ) );
					QHash<quint32, EsmRefSource> srcOf;
					srcOf.reserve( rs.size() );
					for ( const EsmRefSource & r : rs )
						srcOf.insert( r.form, r );

					const std::vector<std::uint32_t> keys( cp.combinedMeshKeys.begin(), cp.combinedMeshKeys.end() );
					const std::vector<std::uint32_t> pairKey( cp.combinedRefKeys.begin(), cp.combinedRefKeys.end() );
					std::vector<bool> pairStale( pairKey.size(), false );
					const std::vector<bool> fileOk( keys.size(), true );
					for ( int k = 0; k < cp.combinedRefIds.size(); k++ ) {
						const auto it = srcOf.constFind( cp.combinedRefIds[k] );
						if ( it == srcOf.constEnd() )
							continue;
						const quint32 settled = it->settled == WwPrevisRule::RefSrc::kUnknown ? it->src : it->settled;
						pairStale[size_t( k )] = it->owner <= cp.srcFile && settled > cp.srcFile;
					}
					const WwPcmb::Plan pl = WwPcmb::plan( keys, pairKey, pairStale, fileOk, false );
					objModeStats.xcriMeshes += quint32( keys.size() );
					objModeStats.nifStale += quint32( pl.staleMeshes );

					std::vector<std::vector<quint32>> perMesh( keys.size() );
					for ( size_t k = 0; k < pairKey.size(); k++ ) {
						if ( !pl.skipRef[k] )
							continue;
						const auto rit = refToInsts.find( cp.combinedRefIds[int( k )] );
						if ( rit == refToInsts.end() )
							continue;
						for ( size_t m = 0; m < keys.size(); m++ ) {
							if ( keys[m] == pairKey[k] ) {
								perMesh[m].insert( perMesh[m].end(), rit->second.begin(), rit->second.end() );
								break;
							}
						}
					}

					for ( size_t m = 0; m < keys.size(); m++ ) {
						if ( !pl.meshDrawn[m] || perMesh[m].empty() )
							continue;
						std::sort( perMesh[m].begin(), perMesh[m].end() );
						perMesh[m].erase( std::unique( perMesh[m].begin(), perMesh[m].end() ), perMesh[m].end() );
						PcmbMeshJob job;
						job.cellX = qint16( cc.first );
						job.cellY = qint16( cc.second );
						job.cellForm24 = cellForm & 0xFFFFFFu;
						job.meshKey = quint32( keys[m] );
						job.relPath = QStringLiteral( "meshes/precombined/%1_%2_oc.nif" )
							.arg( job.cellForm24, 8, 16, QLatin1Char( '0' ) )
							.arg( job.meshKey, 8, 16, QLatin1Char( '0' ) );
						job.candInsts = std::move( perMesh[m] );
						jobs.push_back( std::move( job ) );
					}
				}

				if ( !jobs.empty() ) {
					QMutex readMutex;
					auto runJob = [&]( int ji ) {
						PcmbMeshJob & job = jobs[size_t( ji )];
						QByteArray bytes;
						{
							QMutexLocker l( &readMutex );
							if ( !lodgenReadModelBytes( dataRoot, job.relPath, bytes ) )
								return;
						}
						job.nifOk = parsePcmbNifShapes( bytes, job.cellForm24, job.meshKey, job.shapes );
					};
					// Pre-warm archive handles single-threaded on job 0 before fanning out remaining jobs
					runJob( 0 );
					if ( jobs.size() > 1 ) {
						lodgenParallelFor( int( jobs.size() ) - 1, [&]( int idx ) {
							runJob( idx + 1 );
						} );
					}
				}

				struct CandPair { float d2; quint32 a, b; };
				std::vector<CandPair> pcmbEdges;
				std::set<quint64> seenEdge;
				auto addPcmbEdge = [&]( quint32 ia, quint32 ib, float maxDist ) {
					if ( ia == ib || instTree[ia] || instTree[ib] || find( ia ) == find( ib ) )
						return;
					const float d2 = boxGapSq( pbox[ia], pbox[ib] );
					if ( d2 > maxDist * maxDist )
						return;
					const quint32 a = std::min( ia, ib ), b = std::max( ia, ib );
					if ( seenEdge.insert( ( quint64( a ) << 32 ) | b ).second )
						pcmbEdges.push_back( { d2, a, b } );
				};

				for ( const PcmbMeshJob & job : jobs ) {
					if ( !job.nifOk || job.shapes.empty() ) {
						objModeStats.nifMissing++;
						for ( size_t a = 0; a < job.candInsts.size(); a++ )
							for ( size_t b = a + 1; b < job.candInsts.size(); b++ )
								addPcmbEdge( job.candInsts[a], job.candInsts[b], 96.0f );
						continue;
					}
					objModeStats.nifLoaded++;
					const size_t ns = job.shapes.size();
					std::vector<std::vector<quint32>> matched( ns );
					std::vector<bool> anyMatched( job.candInsts.size(), false );

					// Wave 308: 1-to-1 best sub-shape match per instance (eliminates 5-20x PCMB fan-out in .lodi!)
					for ( size_t ci = 0; ci < job.candInsts.size(); ci++ ) {
						const quint32 sidx = job.candInsts[ci];
						const LodiSrcInstance & inst = set.instances[sidx];
						const float ir = std::max( 1.0f, inst.boundRadius * lodiScaleQuantised( inst.scale ) );
						size_t bestSi = ns;
						int bestTier = 3; // 0 = exact pivot <= 4u, 1 = pcd sphere, 2 = AABB
						float bestDist2 = std::numeric_limits<float>::max();
						for ( size_t si = 0; si < ns; si++ ) {
							const ParsedPcmbShape & sh = job.shapes[si];
							if ( !sh.pcd.empty() ) {
								for ( const ParsedPcmbPoint & pp : sh.pcd ) {
									const float dtx = inst.pos[0] - pp.t[0];
									const float dty = inst.pos[1] - pp.t[1];
									const float dtz = inst.pos[2] - pp.t[2];
									const float dt2 = dtx * dtx + dty * dty + dtz * dtz;
									if ( dt2 <= 4.0f ) {
										if ( bestTier > 0 || dt2 < bestDist2 ) {
											bestTier = 0; bestDist2 = dt2; bestSi = si;
										}
										break;
									}
									if ( pp.radius > 0.0f && bestTier >= 1 ) {
										const float dcx = inst.pos[0] - pp.centre[0];
										const float dcy = inst.pos[1] - pp.centre[1];
										const float dcz = inst.pos[2] - pp.centre[2];
										const float dc2 = dcx * dcx + dcy * dcy + dcz * dcz;
										const float lim = pp.radius + ir + 2.0f;
										if ( dc2 <= lim * lim && ( bestTier > 1 || dc2 < bestDist2 ) ) {
											bestTier = 1; bestDist2 = dc2; bestSi = si;
										}
									}
								}
							} else if ( ns == 1 ) {
								bestTier = 0; bestDist2 = 0.0f; bestSi = 0;
							} else if ( bestTier >= 2 ) {
								const float pad = std::max( 16.0f, ir );
								if ( inst.pos[0] >= sh.aabbMin[0] - pad && inst.pos[0] <= sh.aabbMax[0] + pad
									&& inst.pos[1] >= sh.aabbMin[1] - pad && inst.pos[1] <= sh.aabbMax[1] + pad
									&& inst.pos[2] >= sh.aabbMin[2] - pad && inst.pos[2] <= sh.aabbMax[2] + pad ) {
									const float mx = 0.5f * ( sh.aabbMin[0] + sh.aabbMax[0] ) - inst.pos[0];
									const float my = 0.5f * ( sh.aabbMin[1] + sh.aabbMax[1] ) - inst.pos[1];
									const float mz = 0.5f * ( sh.aabbMin[2] + sh.aabbMax[2] ) - inst.pos[2];
									const float d2 = mx * mx + my * my + mz * mz;
									if ( bestTier > 2 || d2 < bestDist2 ) {
										bestTier = 2; bestDist2 = d2; bestSi = si;
									}
								}
							}
						}
						if ( bestSi < ns ) {
							matched[bestSi].push_back( sidx );
							anyMatched[ci] = true;
						}
					}
					// Rescue any unplaced candidate (e.g. pivot offset outside sub-shape) onto nearest shape AABB
					for ( size_t ci = 0; ci < job.candInsts.size(); ci++ ) {
						if ( anyMatched[ci] )
							continue;
						const quint32 sidx = job.candInsts[ci];
						const LodiSrcInstance & inst = set.instances[sidx];
						const float ir = std::max( 1.0f, inst.boundRadius * lodiScaleQuantised( inst.scale ) );
						size_t bestSi = 0;
						float bestD2 = std::numeric_limits<float>::max();
						for ( size_t si = 0; si < ns; si++ ) {
							const ParsedPcmbShape & sh = job.shapes[si];
							float d2 = 0.0f;
							for ( int k = 0; k < 3; k++ ) {
								const float g = std::max( { 0.0f, sh.aabbMin[k] - inst.pos[k], inst.pos[k] - sh.aabbMax[k] } );
								d2 += g * g;
							}
							if ( d2 < bestD2 ) {
								bestD2 = d2;
								bestSi = si;
							}
						}
						const float rescueLim = ir + 64.0f;
						if ( ns == 1 || bestD2 <= rescueLim * rescueLim )
							matched[bestSi].push_back( sidx );
					}

					for ( size_t si = 0; si < ns; si++ ) {
						std::vector<quint32> & sl = matched[si];
						if ( sl.empty() )
							continue;
						std::sort( sl.begin(), sl.end() );
						sl.erase( std::unique( sl.begin(), sl.end() ), sl.end() );

						LodiSrcSet::LodiSrcPcmbEntry pe;
						pe.cellX = job.cellX;
						pe.cellY = job.cellY;
						pe.meshKey = job.meshKey;
						pe.shapeIndex = job.shapes[si].shapeIndex;
						pe.flags = job.shapes[si].flags;
						pe.shapeNameHash = job.shapes[si].shapeNameHash;
						for ( int k = 0; k < 3; k++ ) {
							pe.aabbMin[k] = job.shapes[si].aabbMin[k];
							pe.aabbMax[k] = job.shapes[si].aabbMax[k];
						}
						pe.sourceInstances = sl;
						set.pcmb.push_back( std::move( pe ) );

						const ParsedPcmbShape & sh = job.shapes[si];
						const bool compactShape = ( sh.aabbMax[0] - sh.aabbMin[0] <= 512.0f )
							&& ( sh.aabbMax[1] - sh.aabbMin[1] <= 512.0f );
						const float intraTol = compactShape ? 512.0f : 128.0f;
						for ( size_t a = 0; a < sl.size(); a++ )
							for ( size_t b = a + 1; b < sl.size(); b++ )
								addPcmbEdge( sl[a], sl[b], intraTol );
					}
					for ( size_t a = 0; a < job.candInsts.size(); a++ )
						for ( size_t b = a + 1; b < job.candInsts.size(); b++ )
							addPcmbEdge( job.candInsts[a], job.candInsts[b], 96.0f );
				}

				std::sort( pcmbEdges.begin(), pcmbEdges.end(), []( const CandPair & x, const CandPair & y ) {
					return std::tie( x.d2, x.a, x.b ) < std::tie( y.d2, y.a, y.b );
				} );
				for ( const CandPair & cp : pcmbEdges )
					if ( tryJoinCapped( cp.a, cp.b ) )
						objModeStats.pcmbJoins++;
			}
		}
		/* The key the writer sees. A placement that ended up alone gets the
		 * SENTINEL rather than its own index, so "alone" is a stated state and
		 * not a coincidence of numbering. */
		std::vector<quint32> members( ni, 0 );
		for ( size_t i = 0; i < ni; i++ )
			members[find( quint32( i ) )]++;
		for ( size_t i = 0; i < ni; i++ ) {
			const quint32 root = find( quint32( i ) );
			set.instances[i].groupKey = ( members[root] <= 1 ) ? LODI_GROUP_ALONE : root;
		}
		/* IDENT1 (2026-09-27): ONE OCCLUDER BOX A BUILDING GROUP, replacing the
		 * box a piece (median 5 u thick in the audit: a wall slab hides nothing).
		 * The box turns with the building -- the group's dominant piece yaw,
		 * folded to a quarter turn, weighted by footprint -- and is fitted inside
		 * the group's enclosed volume (fitBuildingBox). It rides on the member
		 * nearest its centre, whose cell lists it. Trees are no part of any. */
		if ( s.occluders && s.occluderBuilding ) {
			QElapsedTimer oc;
			oc.start();
			for ( LodiSrcInstance & r : set.instances )
				r.hasOccluder = false;
			std::map<quint32, std::vector<quint32>> byRoot;
			for ( size_t i = 0; i < ni; i++ )
				if ( ptCount[i] )
					byRoot[find( quint32( i ) )].push_back( quint32( i ) );
			/* IDENT2 (2026-09-29): MORE THAN ONE BOX A LANDMARK. A group wider than
			 * the cap on X or Y -- which only a landmark can be, the contact join
			 * refuses every other -- is fitted as SEVERAL boxes: its members are cut
			 * by a world grid of cap-sized squares (by the centre of each member's
			 * placed box) and each square's members are fitted on their own, riding
			 * on their own carrier. So no box is wider than a group the cap allows,
			 * which is what every other building's box already is; one box a ring
			 * (Diamond City) fitted less than its fragments did (docs s4.5.4). The
			 * IDENTITY is untouched: every part's carrier is in the one group.
			 * WW_LODI_OCC_SPLIT=<u> moves the square (measuring only). */
			float splitU = KNOB.groupCap > 0.0f ? KNOB.groupCap : 4096.0f;
			{
				bool ok = false;
				const float e = wwEnvStr( "WW_LODI_OCC_SPLIT" ).toFloat( &ok );
				if ( ok && e >= 256.0f )
					splitU = e;
			}
			bldOccSplitU = splitU;
			std::vector<std::pair<quint32, std::vector<quint32>>> jobs;
			for ( auto & kv : byRoot ) {
				float x0 = 3.4e38f, y0 = 3.4e38f, x1 = -3.4e38f, y1 = -3.4e38f;
				for ( quint32 m : kv.second ) {
					x0 = std::min( x0, tbox[m].lo[0] ); y0 = std::min( y0, tbox[m].lo[1] );
					x1 = std::max( x1, tbox[m].hi[0] ); y1 = std::max( y1, tbox[m].hi[1] );
				}
				if ( kv.second.size() < 2 || ( x1 - x0 <= splitU && y1 - y0 <= splitU ) ) {
					jobs.push_back( kv );
					continue;
				}
				std::map<std::pair<qint64, qint64>, std::vector<quint32>> cut;
				for ( quint32 m : kv.second ) {
					const double cx = 0.5 * ( double( tbox[m].lo[0] ) + double( tbox[m].hi[0] ) );
					const double cy = 0.5 * ( double( tbox[m].lo[1] ) + double( tbox[m].hi[1] ) );
					cut[{ qint64( std::floor( cx / splitU ) ), qint64( std::floor( cy / splitU ) ) }].push_back( m );
				}
				bldOccSplitGroups++;
				bldOccSplitParts += quint32( cut.size() );
				for ( auto & c : cut )
					jobs.push_back( { kv.first, std::move( c.second ) } );
			}
			struct Fit { int res = BLD_OCC_NO_SOLID; float c[3], h[3], R[9]; quint32 carrier = 0; int shrink = 0; int nudge = 0; };
			std::vector<Fit> fits( jobs.size() );
			lodgenParallelFor( int( jobs.size() ), [&]( int gi ) {
				const std::vector<quint32> & mem = jobs[size_t( gi )].second;
				std::vector<float> gt;
				std::vector<quint32> gp;        // IDENT2: each triangle's member ordinal (open edges are per placement)
				double hist[90] = { 0.0 };
				std::vector<std::pair<double, double>> yw;     // (folded yaw degrees, weight)
				for ( quint32 m : mem ) {
					gt.insert( gt.end(), ptw.begin() + size_t( ptFirst[m] ) * 9,
						ptw.begin() + size_t( ptFirst[m] + ptCount[m] ) * 9 );
					gp.insert( gp.end(), size_t( ptCount[m] ), quint32( gp.empty() ? 0 : gp.back() + 1 ) );
					const LodiSrcInstance & r = set.instances[m];
					double yd = std::atan2( double( r.rot[3] ), double( r.rot[0] ) ) * 57.29577951308232;
					yd = std::fmod( std::fmod( yd, 90.0 ) + 90.0, 90.0 );
					const double w = 1.0 + double( tbox[m].hi[0] - tbox[m].lo[0] ) * double( tbox[m].hi[1] - tbox[m].lo[1] );
					hist[int( yd ) % 90] += w;
					yw.push_back( { yd, w } );
				}
				int peak = 0;
				for ( int b = 1; b < 90; b++ )
					if ( hist[b] > hist[peak] )
						peak = b;
				// refine: the weighted mean of the yaws within 1.5 degrees of the peak bin's centre, on the circle of 90
				const double pc = peak + 0.5;
				double sw = 0.0, sd = 0.0;
				for ( const auto & p : yw ) {
					double d = p.first - pc;
					d -= 90.0 * std::round( d / 90.0 );
					if ( std::fabs( d ) <= 1.5 ) { sw += p.second; sd += p.second * d; }
				}
				const double yaw = ( pc + ( sw > 0.0 ? sd / sw : 0.0 ) ) / 57.29577951308232;
				Fit & f = fits[size_t( gi )];
				f.res = fitBuildingBox( gt, yaw, KNOB.occRays, f.c, f.h, f.R, &f.shrink, &f.nudge, &gp );
				if ( f.res != BLD_OCC_OK )
					return;
				double bestD = 1e300;
				for ( quint32 m : mem ) {
					const double dx = double( set.instances[m].pos[0] ) - f.c[0], dy = double( set.instances[m].pos[1] ) - f.c[1];
					const double d = dx * dx + dy * dy;
					if ( d < bestD ) { bestD = d; f.carrier = m; }
				}
			} );
			for ( size_t gi = 0; gi < jobs.size(); gi++ ) {
				bldOccGroups++;
				const Fit & f = fits[gi];
				if ( f.res == BLD_OCC_NO_SOLID ) { bldOccNoSolid++; continue; }
				if ( f.res == BLD_OCC_TOO_THIN ) { bldOccTooThin++; continue; }
				if ( f.res == BLD_OCC_PROBE_FAILED ) { bldOccProbeFailed++; continue; }
				if ( f.shrink > 0 )
					bldOccShrunk++;
				if ( f.nudge )
					bldOccNudged++;
				LodiSrcInstance & r = set.instances[f.carrier];
				r.hasOccluder = true;
				r.occWorld = true;
				for ( int k = 0; k < 3; k++ ) { r.occCentre[k] = f.c[k]; r.occHalf[k] = f.h[k]; }
				std::memcpy( r.occWorldRot, f.R, sizeof( f.R ) );
				r.occMeshId = meshOf[f.carrier];
				bldOccFitted++;
				bldOccThin.push_back( 2.0f * std::min( { f.h[0], f.h[1], f.h[2] } ) );
			}
			bldOccMs = oc.elapsed();
		}
	}
	// a region bake is PARTIAL when its chunks do not span the worldspace's cells
	{
		int w = 0, e = 0, so = 0, no = 0;
		bool first = true;
		for ( const LodiSrcInstance & r : set.instances ) {
			const int cx = lodiChunkOf( r.pos[0] ), cy = lodiChunkOf( r.pos[1] );
			if ( first ) { w = e = cx; so = no = cy; first = false; }
			w = std::min( w, cx ); e = std::max( e, cx ); so = std::min( so, cy ); no = std::max( no, cy );
		}
		const int wsW = minX >> 2, wsE = maxX >> 2, wsS = minY >> 2, wsN = maxY >> 2;
		if ( first || w > wsW || e < wsE || so > wsS || no < wsN )
			set.flags |= LODI_FLAG_PARTIAL;
	}
	/* ---- v4: THE AGGREGATE RING-3 IMPOSTORS, before the .lodi is written.
	 *
	 * One card set per forested cell, composited from the cell's own trees'
	 * cards at the rotation and mirror the repetition breaker gives them
	 * (bungo 08:3x). The rows go into the same LodiSrcSet, so the writer's one
	 * sort law and its own refusals cover them; the SHEETS go back to the
	 * caller, which owns the DDS writer and the frame dilation.
	 *
	 * Unarmed, not one line of this runs and the file is written at version 3. */
	if ( s.aggArmed && !aggTrees.isEmpty() ) {
		QString aggErr;
		if ( !lodgenAggregateBuild( aggTrees, s.aggCards, s.aggOpts, &s.aggSets, &s.aggStats, &aggErr ) )
			return fail( aggErr );
		for ( const LodgenAggSet & a : s.aggSets ) {
			LodiSrcAggregate row;
			for ( int k = 0; k < 3; k++ )
				row.centre[k] = a.centre[k];
			row.half[0] = a.half[0];
			row.half[1] = a.half[1];
			row.depthSpan = a.depthSpan;
			row.boundRadius = a.boundRadius;
			row.cellX = a.cellX;
			row.cellY = a.cellY;
			row.views = quint16( a.views );
			row.flags = quint16( LODI_AGG_HEIGHT | ( a.anyMirrored ? LODI_AGG_MIRRORED : 0 ) );
			row.covered = a.covered;
			set.aggregates.push_back( row );
		}
	}

	g_nativeStage.instances = stageTimer.restart();
	LodiHeader ih;
	LodiWriteStats stats;
	if ( !lodiWrite( lodiPath, set, &ih, &stats, &err ) )
		return fail( err );

	std::vector<LodiHlodClusterCandidate> hlodCandidates;
	quint32 hlodTotalClusters = 0;
	quint32 hlodSingletons = 0;
	quint32 hlodTreeExcluded = 0;
	quint64 hlodSourceTris = 0;
	quint64 hlodTargetTris = 0;
	quint64 hlodPlacements = 0;
	quint64 hlodDrawCallsSaved = 0;
	QString hlodPlanWrittenPath;
	if ( s.objectBased ) {
		LodiHeader hlodHdr;
		LodiTable hlodTab;
		QString hlodErr;
		if ( !lodiRead( lodiPath, &hlodHdr, &hlodTab, false, &hlodErr ) )
			return fail( hlodErr );
		const size_t ng = hlodTab.clusterBounds.size();
		hlodTotalClusters = quint32( ng );
		struct ClusterAccum
		{
			quint32 memberCount = 0;
			quint32 meshMembers = 0;
			quint32 treeMembers = 0;
			quint64 srcTris = 0;
			float lo[3] = { 3.4e38f, 3.4e38f, 3.4e38f };
			float hi[3] = { -3.4e38f, -3.4e38f, -3.4e38f };
			std::vector<quint16> meshIds;
		};
		// Under --incremental (libraryReused == true), meshStats is empty; recover exact L0 triangle counts
		// from lib.meshes/lib.clusters so HLOD candidates and --hlod-plan match a fresh build identically.
		std::vector<quint32> meshTriCounts( lib.meshes.size(), 0u );
		for ( size_t mi = 0; mi < lib.meshes.size(); mi++ ) {
			if ( mi < meshStats.size() ) {
				meshTriCounts[mi] = meshStats[mi].triangles;
			} else {
				const LodoMesh & lm = lib.meshes[mi];
				const quint32 cEnd = std::min<quint32>( quint32( lib.clusters.size() ),
					lm.clusterFirst + quint32( lm.clusterCountL0 ) );
				quint32 tris = 0;
				for ( quint32 ci = lm.clusterFirst; ci < cEnd; ci++ )
					tris += lib.clusters[ci].triangleCount;
				meshTriCounts[mi] = tris;
			}
		}
		std::vector<ClusterAccum> acc( ng );
		for ( size_t ci = 0; ci < hlodTab.chunks.size(); ci++ ) {
			const LodiChunk & ch = hlodTab.chunks[ci];
			for ( quint32 ii = ch.instanceFirst; ii < ch.instanceFirst + ch.instanceCount; ii++ ) {
				const quint32 gid = hlodTab.group[ii];
				if ( gid == LODI_GROUP_ALONE || gid >= ng )
					continue;
				ClusterAccum & ca = acc[gid];
				ca.memberCount++;
				const LodiInstance & inst = hlodTab.instances[ii];
				const LodoBase * bp = inst.baseId < lib.bases.size() ? &lib.bases[inst.baseId] : nullptr;
				if ( bp && ( bp->flags & LODO_BASE_TREE ) )
					ca.treeMembers++;
				quint16 bestMid = LODO_NO_MESH;
				if ( bp ) {
					for ( int k = 0; k < 4; k++ ) {
						if ( bp->rep[k] != LODO_NO_MESH ) {
							bestMid = bp->rep[k];
							break;
						}
					}
				}
				if ( bestMid != LODO_NO_MESH && bestMid < meshTriCounts.size() ) {
					ca.meshMembers++;
					ca.srcTris += meshTriCounts[bestMid];
					ca.meshIds.push_back( bestMid );
				}
				float upos[3] = {};
				lodiDecodePosition( hlodHdr, quint32( ci ), ch, inst, upos );
				const float br = bp ? bp->boundRadius : 0.0f;
				const float ur = std::max( 1.0f, br * lodiScaleValue( inst.scale, inst.flags ) );
				for ( int k = 0; k < 3; k++ ) {
					ca.lo[k] = std::min( ca.lo[k], upos[k] - ur );
					ca.hi[k] = std::max( ca.hi[k], upos[k] + ur );
				}
			}
		}
		for ( size_t gid = 0; gid < ng; gid++ ) {
			ClusterAccum & ca = acc[gid];
			if ( ca.memberCount < 2 ) {
				hlodSingletons++;
				continue;
			}
			if ( ca.treeMembers > 0 || ca.meshMembers < 2 ) {
				hlodTreeExcluded++;
				continue;
			}
			const float sx = ca.hi[0] - ca.lo[0];
			const float sy = ca.hi[1] - ca.lo[1];
			const float sz = ca.hi[2] - ca.lo[2];
			if ( ca.srcTris < 32 || ( KNOB.groupCap > 0.0f && ( sx > KNOB.groupCap || sy > KNOB.groupCap ) ) )
				continue;
			std::sort( ca.meshIds.begin(), ca.meshIds.end() );
			ca.meshIds.erase( std::unique( ca.meshIds.begin(), ca.meshIds.end() ), ca.meshIds.end() );

			LodiHlodClusterCandidate cand;
			cand.clusterId = quint32( gid );
			cand.memberCount = ca.memberCount;
			cand.sourceTriangles = ca.srcTris;
			cand.distinctMeshes = quint64( ca.meshIds.size() );
			const LodiClusterBound & cb = hlodTab.clusterBounds[gid];
			for ( int k = 0; k < 3; k++ )
				cand.centre[k] = cb.centre[k];
			cand.radius = cb.radius;
			cand.spanX = sx;
			cand.spanY = sy;
			cand.spanZ = sz;
			cand.estDrawCallsSaved = ca.memberCount - 1;
			cand.suggestedQemTargetTris = quint32( std::clamp<quint64>( ca.srcTris / 4, 64, std::min<quint64>( ca.srcTris, 512 ) ) );
			hlodSourceTris += cand.sourceTriangles;
			hlodTargetTris += cand.suggestedQemTargetTris;
			hlodPlacements += cand.memberCount;
			hlodDrawCallsSaved += cand.estDrawCallsSaved;
			hlodCandidates.push_back( cand );
		}
		std::sort( hlodCandidates.begin(), hlodCandidates.end(),
			[]( const LodiHlodClusterCandidate & a, const LodiHlodClusterCandidate & b ) {
				return std::tie( b.estDrawCallsSaved, b.sourceTriangles, a.clusterId )
					< std::tie( a.estDrawCallsSaved, a.sourceTriangles, b.clusterId );
			} );

		QString planOut = s.hlodPlanPath;
		if ( planOut.isEmpty() )
			planOut = wwEnvStr( "WW_LOD_HLOD_PLAN" );
		if ( !planOut.isEmpty() ) {
			const QFileInfo pfi( planOut );
			if ( !pfi.dir().exists() )
				QDir().mkpath( pfi.dir().path() );
			QJsonObject root;
			root.insert( QStringLiteral( "worldspace" ), ws );
			root.insert( QStringLiteral( "planVersion" ), 1 );
			root.insert( QStringLiteral( "lodiVersion" ), int( ih.version ) );
			root.insert( QStringLiteral( "pcmbEntries" ), qint64( ih.pcmbCount ) );
			QJsonObject cf;
			cf.insert( QStringLiteral( "bandLo" ), double( LODI_CROSSFADE_BAND_LO ) );
			cf.insert( QStringLiteral( "bandHi" ), double( LODI_CROSSFADE_BAND_HI ) );
			cf.insert( QStringLiteral( "shaderFunction" ), QStringLiteral( "FarFadeClip" ) );
			cf.insert( QStringLiteral( "pattern" ), QStringLiteral( "IGN_complementary" ) );
			root.insert( QStringLiteral( "crossFade" ), cf );
			QJsonObject sum;
			sum.insert( QStringLiteral( "totalClusters" ), qint64( hlodTotalClusters ) );
			sum.insert( QStringLiteral( "eligibleClusters" ), qint64( hlodCandidates.size() ) );
			sum.insert( QStringLiteral( "singletonsExcluded" ), qint64( hlodSingletons ) );
			sum.insert( QStringLiteral( "treeOrNonMeshExcluded" ), qint64( hlodTreeExcluded ) );
			sum.insert( QStringLiteral( "coveredPlacements" ), qint64( hlodPlacements ) );
			sum.insert( QStringLiteral( "sourceTriangles" ), qint64( hlodSourceTris ) );
			sum.insert( QStringLiteral( "suggestedHlodTriangles" ), qint64( hlodTargetTris ) );
			sum.insert( QStringLiteral( "estDrawCallsSaved" ), qint64( hlodDrawCallsSaved ) );
			root.insert( QStringLiteral( "summary" ), sum );
			QJsonArray cands;
			for ( const LodiHlodClusterCandidate & cand : hlodCandidates ) {
				QJsonObject o;
				o.insert( QStringLiteral( "clusterId" ), qint64( cand.clusterId ) );
				o.insert( QStringLiteral( "memberCount" ), qint64( cand.memberCount ) );
				o.insert( QStringLiteral( "distinctMeshes" ), qint64( cand.distinctMeshes ) );
				o.insert( QStringLiteral( "sourceTriangles" ), qint64( cand.sourceTriangles ) );
				o.insert( QStringLiteral( "suggestedQemTargetTris" ), qint64( cand.suggestedQemTargetTris ) );
				o.insert( QStringLiteral( "estDrawCallsSaved" ), qint64( cand.estDrawCallsSaved ) );
				o.insert( QStringLiteral( "radius" ), double( cand.radius ) );
				o.insert( QStringLiteral( "spanX" ), double( cand.spanX ) );
				o.insert( QStringLiteral( "spanY" ), double( cand.spanY ) );
				o.insert( QStringLiteral( "spanZ" ), double( cand.spanZ ) );
				QJsonArray ctr;
				ctr.append( double( cand.centre[0] ) );
				ctr.append( double( cand.centre[1] ) );
				ctr.append( double( cand.centre[2] ) );
				o.insert( QStringLiteral( "centre" ), ctr );
				cands.append( o );
			}
			root.insert( QStringLiteral( "candidates" ), cands );
			QFile pf( planOut );
			if ( !pf.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
				return fail( QString( "cannot write HLOD plan JSON %1" ).arg( planOut ) );
			const QByteArray bytes = QJsonDocument( root ).toJson( QJsonDocument::Indented );
			if ( pf.write( bytes ) != bytes.size() )
				return fail( QString( "short write to HLOD plan JSON %1" ).arg( planOut ) );
			pf.close();
			hlodPlanWrittenPath = planOut;
		}
	}
	g_nativeStage.lodi = stageTimer.restart();
	{
		QMutexLocker lock( &g_nativeWorkerMutex );
		g_nativeStage.ladderWorkers = g_nativeWorkerIds.size();
	}
	g_nativeStage.armed = true;

	/* THE PER-MESH REPORT. The cache-order and silhouette numbers are per
	 * mesh and there are thousands of them, so they go to a file beside the
	 * pair and the census line carries only the summary.
	 * tests/features/far-lod/lodgen_native_fields.py is the gate that reads it. */
	double acmrB = 0.0, acmrA = 0.0, atvrB = 0.0, atvrA = 0.0;
	quint64 triW = 0, srcVerts = 0, emitVerts = 0;
	quint32 opened = 0, acmrWorse = 0;
	for ( const LodoMeshStats & ms : meshStats ) {
		acmrB += double( ms.acmrBefore ) * ms.triangles;
		acmrA += double( ms.acmrAfter ) * ms.triangles;
		atvrB += double( ms.atvrBefore ) * ms.triangles;
		atvrA += double( ms.atvrAfter ) * ms.triangles;
		triW += ms.triangles;
		srcVerts += ms.srcVertices;
		emitVerts += ms.emittedVertices;
		if ( ms.boundaryEmitted > ms.boundarySource )
			opened++;
		if ( ms.acmrAfter > ms.acmrBefore + 1.0e-6f )
			acmrWorse++;
	}

	/* ---- v3 aggregates: the ladder and the occluders, every word WRITTEN and
	 *      MOVING, and every refusal counted by its own name ---- */
	quint32 meshesWithLadder = 0, meshesNoLadder = 0, meshesNoLadderTiny = 0;
	quint32 groupsFormed = 0, gRefSmall = 0, gRefNoCut = 0, gRefFlat = 0, eExact = 0, eBounded = 0;
	quint32 gRefSil = 0;
	// v4 (lane NATIVE1c): the two new refusals, by their own names
	quint32 gRefFoliage = 0, lvRefSil = 0, meshesSilLimited = 0;
	float silWorstAll = 1.0f;
	quint64 weldedV = 0, uvConf = 0;
	quint32 coarserBoundaryGrew = 0;
	float errMaxAll = 0.0f;
	for ( const LodoMeshStats & ms : meshStats ) {
		if ( ms.levelCount > 1 ) {
			meshesWithLadder++;
		} else {
			meshesNoLadder++;
			if ( ms.triangles <= LODO_CLUSTER_MAX_TRIS )
				meshesNoLadderTiny++;
		}
		groupsFormed += ms.groupsFormed;
		gRefSmall += ms.groupsRefusedSmall;
		gRefNoCut += ms.groupsRefusedNoCut;
		gRefFlat += ms.groupsRefusedFlatErr;
		gRefSil += ms.groupsRefusedSilhouette;
		gRefFoliage += ms.groupsRefusedFoliage;
		lvRefSil += ms.levelsRefusedSilhouette;
		if ( ms.levelsRefusedSilhouette )
			meshesSilLimited++;
		silWorstAll = std::min( silWorstAll, ms.silhouetteWorst );
		eExact += ms.errorsExact;
		eBounded += ms.errorsBounded;
		weldedV += ms.weldedVertices;
		uvConf += ms.weldUvConflicts;
		errMaxAll = std::max( errMaxAll, ms.maxError );
		if ( ms.boundaryCoarsest > ms.boundaryEmitted )
			coarserBoundaryGrew++;
	}
	std::vector<quint64> lvClusters( size_t( lh.levelMax ) + 1, 0 ), lvTris( size_t( lh.levelMax ) + 1, 0 );
	std::vector<double> lvErr( size_t( lh.levelMax ) + 1, 0.0 );
	quint64 coneOpen = 0, roots = 0, rootSourceTris = 0;
	for ( size_t i = 0; i < lib.clusters.size(); i++ ) {
		const LodoClusterLod & cl = lib.clusterLods[i];
		if ( size_t( cl.level ) < lvClusters.size() ) {
			lvClusters[cl.level]++;
			lvTris[cl.level] += lib.clusters[i].triangleCount;
			lvErr[cl.level] += double( cl.geometricError );
		}
		if ( lib.clusters[i].flags & LODO_CLUSTER_CONE_OPEN )
			coneOpen++;
		if ( cl.parentFirst == LODO_NO_PARENT ) {
			roots++;
			rootSourceTris += cl.sourceTriangles;
		}
	}
	// the occluder refusals, by reason, over the models that carry a mesh
	quint32 occFit = 0, occNotWatertight = 0, occTooSmall = 0, occNoInterior = 0, occTooThin = 0, occProbeFailed = 0;
	for ( auto it = models.constBegin(); it != models.constEnd(); ++it ) {
		if ( !it.value().loaded )
			continue;
		switch ( it.value().occRefusal ) {
		case NATIVE_OCC_OK: occFit++; break;
		case NATIVE_OCC_TOO_SMALL: occTooSmall++; break;
		case NATIVE_OCC_NO_INTERIOR: occNoInterior++; break;
		case NATIVE_OCC_TOO_THIN: occTooThin++; break;
		case NATIVE_OCC_PROBE_FAILED: occProbeFailed++; break;
		default: occNotWatertight++; break;
		}
	}
	/* THE PER-SOURCE CASTER COUNTS (bungo 2026-09-11 14:4x, "the census counts
	 * casters per source"; FO4CS plan section 5 row 17).  Every LOD object is a
	 * shadow caster (NATIVE 3.4) and his ruling is that a placement has exactly
	 * ONE shadow representation at a time -- so these four are a PARTITION of the
	 * instance table, in this priority, and the line states the sum law and
	 * whether it holds rather than leaving a reader to add it up:
	 *   tree   base carries LODO_BASE_TREE (its far caster is the tree rep);
	 *   card   no mesh at all, but a card layer or the force-card flag;
	 *   mesh   a mesh rep and not a tree;
	 *   none   no representation of any kind -- a caster that casts nothing.
	 * `meshSlotCasters` is the same count at MESH granularity: each instance
	 * counted once per DISTINCT mesh its base names, which is exactly what the
	 * sidecar's `casterInstances` column sums to. */
	quint64 castTree = 0, castCard = 0, castMesh = 0, castNone = 0, castMeshSlots = 0;
	std::vector<quint64> meshCasters( lib.meshes.size(), 0 );
	for ( const LodiSrcInstance & r : set.instances ) {
		const LodoBase * bp = ( size_t( r.baseId ) < lib.bases.size() ) ? &lib.bases[r.baseId] : nullptr;
		quint16 distinct[4];
		int nd = 0;
		if ( bp ) {
			for ( int k = 0; k < 4; k++ ) {
				if ( bp->rep[k] == LODO_NO_MESH )
					continue;
				bool seen = false;
				for ( int j = 0; j < nd; j++ )
					seen = seen || distinct[j] == bp->rep[k];
				if ( !seen )
					distinct[nd++] = bp->rep[k];
			}
			for ( int j = 0; j < nd; j++ )
				if ( size_t( distinct[j] ) < meshCasters.size() )
					meshCasters[distinct[j]]++;
			castMeshSlots += quint64( nd );
		}
		const bool isTree = bp && ( bp->flags & LODO_BASE_TREE );
		const bool hasMesh = nd > 0;
		const bool hasCard = ( r.flags & LODI_INST_FORCE_CARD )
			|| ( bp && bp->cardLayer != LODO_NO_CARD );
		if ( isTree )
			castTree++;
		else if ( !hasMesh && hasCard )
			castCard++;
		else if ( hasMesh )
			castMesh++;
		else
			castNone++;
	}

	if ( !s.meshReport.isEmpty() ) {
		QFile mf( s.meshReport );
		if ( !mf.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
			return fail( QString( "cannot write the mesh report %1" ).arg( s.meshReport ) );
		QByteArray outBytes;
		/* Report version 4.  Every new column is inserted BEFORE `model`,
		 * because the model path is the only token that may hold a space and
		 * must stay the line's remainder.  v3 added the thirteen ladder
		 * columns; v4 adds `casterInstances`, the per-source caster count at
		 * mesh granularity (bungo 2026-09-11 14:4x); v6 (2026-09-18) adds
		 * `selfAoMean` and `selfAoDark`, the cast self-occlusion the library
		 * vertices now carry (bungo: "we needed vertex AO bakes for the lod
		 * objects"). */
		outBytes += "# lodgen native mesh report 6 ws ";
		outBytes += world.worldspaceEdid().toUtf8();
		outBytes += " columns meshId triangles srcVerts emitVerts acmrBefore acmrAfter atvrBefore atvrAfter "
			"boundarySrc boundaryEmitted levels clustersL0 clustersLadder maxError groupsFormed refSmall "
			"refNoCut refFlat refSilhouette errExact errBounded weldedVerts uvConflicts boundaryCoarsest "
			"casterInstances refFoliage refLevelSilhouette silhouetteWorst selfAoMean selfAoDark model\n";
		for ( size_t i = 0; i < meshStats.size(); i++ ) {
			const LodoMeshStats & ms = meshStats[i];
			outBytes += QString( "%1 %2 %3 %4 %5 %6 %7 %8 %9 %10 %11 %12 %13 %14 %15 %16 %17 %18 %19 %20 %21 %22 %23 %24 %25 %26 %27 %28 %29 %30 %31\n" )
				.arg( i ).arg( ms.triangles ).arg( ms.srcVertices ).arg( ms.emittedVertices )
				.arg( double( ms.acmrBefore ), 0, 'f', 5 ).arg( double( ms.acmrAfter ), 0, 'f', 5 )
				.arg( double( ms.atvrBefore ), 0, 'f', 5 ).arg( double( ms.atvrAfter ), 0, 'f', 5 )
				.arg( ms.boundarySource ).arg( ms.boundaryEmitted )
				.arg( ms.levelCount ).arg( ms.clustersL0 ).arg( ms.clustersLadder )
				.arg( double( ms.maxError ), 0, 'f', 5 )
				.arg( ms.groupsFormed ).arg( ms.groupsRefusedSmall ).arg( ms.groupsRefusedNoCut )
				.arg( ms.groupsRefusedFlatErr ).arg( ms.groupsRefusedSilhouette )
				.arg( ms.errorsExact ).arg( ms.errorsBounded )
				.arg( ms.weldedVertices ).arg( ms.weldUvConflicts ).arg( ms.boundaryCoarsest )
				.arg( i < meshCasters.size() ? meshCasters[i] : quint64( 0 ) )
				.arg( ms.groupsRefusedFoliage ).arg( ms.levelsRefusedSilhouette )
				.arg( double( ms.silhouetteWorst ), 0, 'f', 5 )
				.arg( double( ms.selfAoMean ), 0, 'f', 4 ).arg( ms.selfAoDark )
				.arg( meshStatPath[i] ).toUtf8();
		}
		if ( mf.write( outBytes ) != outBytes.size() )
			return fail( QString( "short write to %1" ).arg( s.meshReport ) );
		mf.close();
	}

	if ( report ) {
		quint64 tris = 0;
		for ( const LodoCluster & c : lib.clusters )
			tris += c.triangleCount;
		QString line = QString( "native: %1.lodo %2 bytes (bases %3 of %4 in the census, %5 without a loadable model; "
			"models %6 loaded %7 failed; meshes %8 clusters %9 triangles %10 vertices %11 materials %12); "
			"%1.lodi %13 bytes (instances %14 from %15 arrivals over %16 census refs, %17 dropped for a base outside the table, "
			"%18 unlit, %26 without a stock identity; chunks %19 present of %20 dense, max %21 a chunk, "
			"max scale %22, max baseId %23%24); %25 B a placement; "
			"cacheOrder acmr %27 -> %28, overfetch %29 -> %30, verts %31 -> %32; "
			"silhouette %33 meshes, %34 opened, %35 read worse after the reorder" )
			.arg( ws ).arg( lh.fileBytes ).arg( basesWritten ).arg( baseIds.size() ).arg( basesWithoutMesh )
			.arg( modelsLoaded ).arg( modelsFailed ).arg( lh.meshCount ).arg( lh.clusterCount ).arg( tris ).arg( lh.vertexCount ).arg( lh.materialCount )
			.arg( ih.fileBytes ).arg( stats.instances ).arg( s.arrivalsSeen ).arg( censusRefs ).arg( droppedNoBase ).arg( unlit )
			.arg( stats.presentChunks ).arg( stats.chunks ).arg( stats.maxInstancesPerChunk ).arg( double( stats.maxScale ), 0, 'f', 4 ).arg( stats.maxBaseId )
			.arg( ( set.flags & LODI_FLAG_PARTIAL ) ? QStringLiteral( ", PARTIAL" ) : QString() )
			.arg( stats.instances ? double( lh.fileBytes + ih.fileBytes ) / double( stats.instances ) : 0.0, 0, 'f', 1 )
			.arg( noIdentity )
			.arg( triW ? acmrB / double( triW ) : 0.0, 0, 'f', 4 ).arg( triW ? acmrA / double( triW ) : 0.0, 0, 'f', 4 )
			.arg( triW ? atvrB / double( triW ) : 0.0, 0, 'f', 4 ).arg( triW ? atvrA / double( triW ) : 0.0, 0, 'f', 4 )
			.arg( srcVerts ).arg( emitVerts )
			.arg( meshStats.size() ).arg( opened ).arg( acmrWorse );
		if ( !failedModels.isEmpty() )
			line += QStringLiteral( "; failed models: " ) + failedModels.join( QStringLiteral( ", " ) );
		if ( modelsEmpty )
			line += QStringLiteral( "; %1 model(s) authored empty (the NIF reads and holds no geometry, as the game ships it; "
				"drawn as nothing, as in game): " ).arg( modelsEmpty ) + emptyModels.join( QStringLiteral( ", " ) );

		/* The v3 rows go on their OWN lines rather than into the sentence above:
		 * the census line is already at the edge of readable, and a reader
		 * greps one prefix a subject. Each row names its serving arm and counts
		 * its refusals, so a zero can never be mistaken for "nothing to say". */
		QString ladderLine = QString( "native-ladder: %1 (group %2, exact-error budget %3 tris); levels 0..%4; "
			"meshes %5 with a ladder, %6 without (%7 of those are <= %8 triangles); groups %9 formed, "
			"refused %10 too small, %11 no triangle removed, %12 error did not grow, %22 opened a silhouette; "
			"errors %13 measured against full detail, %14 chain-bounded; welded verts %15, uv conflicts %16; "
			"maxError %17; coneOpen %18 clusters; roots %19 covering %20 full-detail triangles; "
			"coarsest level opened a silhouette on %21 meshes" )
			.arg( s.ladder ? QStringLiteral( "ON" ) : QStringLiteral( "OFF (--native-no-ladder)" ) )
			.arg( LODO_LADDER_GROUP ).arg( LODO_ERROR_EXACT_TRIS ).arg( lh.levelMax )
			.arg( meshesWithLadder ).arg( meshesNoLadder ).arg( meshesNoLadderTiny ).arg( LODO_CLUSTER_MAX_TRIS )
			.arg( groupsFormed ).arg( gRefSmall ).arg( gRefNoCut ).arg( gRefFlat )
			.arg( eExact ).arg( eBounded ).arg( weldedV ).arg( uvConf )
			.arg( double( errMaxAll ), 0, 'f', 4 ).arg( coneOpen ).arg( roots ).arg( rootSourceTris )
			.arg( coarserBoundaryGrew ).arg( gRefSil );
		for ( size_t lv = 0; lv < lvClusters.size(); lv++ )
			ladderLine += QString( "; level %1 clusters %2 triangles %3 meanError %4" )
				.arg( lv ).arg( lvClusters[lv] ).arg( lvTris[lv] )
				.arg( lvClusters[lv] ? lvErr[lv] / double( lvClusters[lv] ) : 0.0, 0, 'f', 4 );
		/* v4 (lane NATIVE1c), on its own prefix so a region without a single
		 * tree reads a plain 0 and a region full of them does not: the foliage
		 * refusal, the silhouette-fraction gate, and where level 0 came from. */
		ladderLine += QString( "\n  native-ladder-refused: foliage %1 clusters (alpha-tested tree material; "
			"%2 = --native-ladder-foliage turns the refusal off); silhouette %3 levels on %4 meshes "
			"(floor %5 of level 0's horizon outline, %6 views x %7 px; worst kept fraction %8)" )
			.arg( gRefFoliage )
			.arg( s.ladderFoliage ? QStringLiteral( "ON, laddering them" ) : QStringLiteral( "OFF" ) )
			.arg( lvRefSil ).arg( meshesSilLimited )
			.arg( double( s.silhouetteMin ), 0, 'f', 2 )
			.arg( LODO_SILHOUETTE_VIEWS ).arg( LODO_SILHOUETTE_GRID )
			.arg( double( silWorstAll ), 0, 'f', 4 );
		ladderLine += QString( "\n  native-library: level 0 from %1; %2 bases had no near MODL and kept their MNAM slots in place; "
			"placement AO %3" )
			.arg( s.libraryNear ? QStringLiteral( "the base's near MODL (--library near)" )
				: QStringLiteral( "the base's MNAM LOD slots (--library mnam)" ) )
			.arg( basesWithoutNear )
			.arg( s.placementAo ? QString( "ON: %1 measured, %2 not measured (0x%3)" )
				.arg( int( stats.instances ) - paoUnmeasured ).arg( paoUnmeasured )
				.arg( LODI_PLACEMENT_AO_UNMEASURED, 2, 16, QChar( '0' ) )
				: QStringLiteral( "OFF (--native-no-placement-ao)" ) );
		if ( s.patchCharts )
			ladderLine += QString( "; patch charts ON (.lodo v8): %1 meshes, %2 charts (at most %3 a mesh), %4 meshes with foliage, "
				"stream %5 bytes" )
				.arg( pcMeshes ).arg( pcCharts ).arg( pcMaxCharts ).arg( pcTreeMeshes )
				.arg( quint64( lib.chartStream.size() ) );
		ladderLine += QString( "; vertex AO %1" )
			.arg( s.vertexAo && s.placementAo ? QString( "ON: %1 instances streamed (%2 bytes, mean %3, %4 below 128), %5 empty, %6 chunk(s) cast, %7 without land" )
				.arg( vaoInstances ).arg( vaoBytes ).arg( vaoBytes ? vaoSum / double( vaoBytes ) : 0.0, 0, 'f', 1 ).arg( vaoDark )
				.arg( vaoEmpty ).arg( vaoChunks ).arg( vaoNoLand )
				+ QString( "; face cast (lane AO2): %1 ring scene(s), %2 placement(s) left out of a ring they have no mesh in, "
					"%3 sample(s) across the faces (k x k a triangle, k = longest edge / %4 u, 1..%5), %6 vertex(es) on no triangle cast where they stand, "
					"%7 buried (every ray met a back face), cast %8 s; %9" )
					.arg( vaoScenes ).arg( vaoRingLeftOut ).arg( vaoSamples )
					.arg( double( vaoFaceStep ), 0, 'f', 0 ).arg( vaoFaceMax ).arg( vaoAtVertex ).arg( vaoBuried )
					.arg( vaoCastSeconds, 0, 'f', 1 )
					.arg( ( vaoWeldDeg >= 0.0f ? QString( "%1 split vertex copies pooled with a co-located copy within %2 deg (one value a surface point)" )
							.arg( vaoWelded ).arg( double( vaoWeldDeg ), 0, 'f', 0 )
							+ ( vaoWeldAcross ? QString( ", %1 of them joined to another placement's corner (kit pieces), %2 corner(s) on another placement's edge took that edge's value" ).arg( vaoAcross ).arg( vaoTJoin )
								: QStringLiteral( ", inside each placement only (WW_AO_WELD_ACROSS=0)" ) )
						: QStringLiteral( "split copies NOT pooled (WW_AO_WELD_DEG < 0)" ) )
						+ ( vaoUnderTol >= 0.0f ? QString( "; %1 sample(s) more than %2 u under the ground set aside" )
							.arg( vaoUnder ).arg( double( vaoUnderTol ), 0, 'f', 0 )
						: QStringLiteral( "; samples under the ground KEPT (WW_AO_UNDER_TOL < 0)" ) )
						+ ( vaoPatchDeg >= 0.0f ? QString( "; %1 flat patch(es) of %2 triangles given one linear field each (normals within %3 deg)" )
							.arg( vaoPatches ).arg( vaoPatchTris ).arg( double( vaoPatchDeg ), 0, 'f', 1 )
							+ ( vaoPatchSamples ? QString( ", %1 fitted to their samples, the rest to their corners" ).arg( vaoPatchSampleFit )
								: QStringLiteral( ", fitted to their corners" ) )
						: QStringLiteral( "; flat patches NOT fitted (WW_AO_PATCH_DEG < 0)" ) )
						+ QString( "; casters: %1 see-through material row(s) (alpha-blended, or a decal that tests; %2 mixed row(s) kept solid; %7 model(s) mix see-through and solid shapes in their own selfAO), %3 alpha-tested row(s)%4, "
							"%5 alpha-tested triangle(s) of %6 placement-ring(s) cast" )
							.arg( matOverlayRows ).arg( matOverlayMixed ).arg( matTestOnlyRows )
							.arg( vaoOverlayCast ? QStringLiteral( "; every row cast as solid (WW_AO_OVERLAY_CASTERS=1)" )
								: QString( "; %1 see-through triangle(s) of %2 placement-ring(s) block rays only where their texture is opaque"
									" (%3 see-through row(s) without a loadable texture kept solid)" ).arg( vaoOverTris ).arg( vaoOverInst ).arg( matOverlayNoTex ) )
							.arg( vaoTestTris ).arg( vaoTestInst ).arg( matOverlayModels )
						+ QString( "; %1 alpha-tested row(s) cast by texel at their own ref (%2 kept solid: no loadable texture)%3" )
							.arg( matTestAlphaRows ).arg( matTestNoTex )
							.arg( wwEnvStr( "WW_AO_TEST_SOLID" ) == QStringLiteral( "1" ) ? QStringLiteral( "; WW_AO_TEST_SOLID=1: none" ) : QString() ) )
				: QStringLiteral( "OFF (--native-no-vertex-ao)" ) );
		/* v7 (2026-09-18, lane LODIV7). Both halves state their OFF value by
		 * the switch that turns them off, so a reader of the census never has
		 * to guess whether a zero means "measured none" or "never ran". */
		ladderLine += QString( "; vertex sky %1" )
			.arg( s.lodiV7 && s.vertexAo && s.placementAo
				? QString( "ON: %1 placements streamed (%2 bytes, mean %3, %4 at or above 128); horizon-aware, %5 rays "
					"(%6 rings x %7 azimuths, irradiance-weighted), reach %8 u; %9" )
					.arg( vskyInstances ).arg( vskyBytes )
					.arg( vskyBytes ? vskySum / double( vskyBytes ) : 0.0, 0, 'f', 1 ).arg( vskyOpen )
					.arg( LodgenAoScene::SKY_RINGS * LodgenAoScene::RING_AZ ).arg( LodgenAoScene::SKY_RINGS ).arg( LodgenAoScene::RING_AZ )
					.arg( double( vskyReach ), 0, 'f', 0 )
					.arg( qEnvironmentVariableIntValue( "WW_LODGEN_SKY_HIST" ) != 0
						? QString( "blocked rays by nearest hit (world u) <250 %1, <500 %2, <1000 %3, <2000 %4, <4000 %5, <8000 %6, <16000 %7, beyond %8" )
							.arg( vskyHist[0] ).arg( vskyHist[1] ).arg( vskyHist[2] ).arg( vskyHist[3] )
							.arg( vskyHist[4] ).arg( vskyHist[5] ).arg( vskyHist[6] ).arg( vskyHist[7] )
						: QStringLiteral( "blocked-ray histogram off (any-hit rays; WW_LODGEN_SKY_HIST=1 counts it)" ) )
				: QStringLiteral( "OFF (--lodi-v6)" ) );
		/* v12 (lane GROUND1): named only when it ran, so the report of a bake with
		 * the stream off is the report it was before this lane, word for word. */
		if ( vgndInstances || vgndBytes )
			ladderLine += QString( "; vertex ground contact ON: %1 placements streamed (%2 bytes, mean %3, %4 at the terrain = 255, "
				"%5 at 256 u or more above it = 0, %6 placement(s) spanning half the ramp or more)" )
				.arg( vgndInstances ).arg( vgndBytes )
				.arg( vgndBytes ? vgndSum / double( vgndBytes ) : 0.0, 0, 'f', 1 )
				.arg( vgndFull ).arg( vgndZero ).arg( vgndSpan );
		ladderLine += QString( "; groups %1" )
			.arg( s.lodiV7
				? QString( "%1 over %2 placements (%3 grouped, largest %4, %5 singleton), %6 placement(s) whose BASE model path has a `%7` component" )
					.arg( stats.groups ).arg( stats.instances ).arg( stats.groupedPlacements )
					.arg( stats.largestGroup ).arg( stats.singletonGroups ).arg( archPlacements )
					.arg( QLatin1String( KNOB.archComponent ) )
				: QStringLiteral( "OFF (--lodi-v6)" ) );
		/* v7 grouping, THE JOIN RULE, on its own words and with its cost, because
		 * the rule is bungo's ruling of 2026-09-19 and a bake that silently ran
		 * the other one would be indistinguishable from a bake that ran this one
		 * badly. The gate reads `groups` above against lane IDENTPROX's Python
		 * count (chunk 4.4.-12: 588 under `legacy`, 167 under the ruled rule) and
		 * the legacy switch is its red control. */
		ladderLine += QString( "\n  native-identity-join: %1" )
			.arg( !s.lodiV7
				? QStringLiteral( "OFF (--lodi-v6); no group table is written" )
				: ( s.identityJoinLegacy
					? QString( "LEGACY (--identity-join legacy): the pre-2026-09-19 rule -- an `%1` "
						"path component and a WORLD AXIS-ALIGNED BOX gap of %2 u. %3 eligible placement(s)." )
						.arg( QLatin1String( KNOB.archComponent ) )
						.arg( double( KNOB.touchTolerance ), 0, 'f', 1 ).arg( archPlacements )
					: s.identityJoinContact
					? QString( "CONTACT (the default since lane IDENT1; --identity-join proximity is the way back): "
						"every NON-TREE placement with a drawn LOD mesh joins another whose placed level-0 "
						"TRIANGLES come within %1 u, SCOL parts always, no group wider than %2 u on X or Y. "
						"%3 eligible placement(s), %L4 placed triangle(s), %L5 candidate pair(s), %L6 triangle "
						"pair test(s), %L7 touching pair(s), %L8 union(s), %L9 refused by the cap, %10 ms." )
						.arg( double( KNOB.contactTol ), 0, 'f', 1 )
						.arg( KNOB.groupCap > 0.0f ? QString::number( double( KNOB.groupCap ), 'f', 0 ) : QStringLiteral( "(no cap)" ) )
						.arg( joinEligible ).arg( joinSamples ).arg( contactCandidates ).arg( contactTriTests )
						.arg( contactTouching ).arg( joinPairs ).arg( contactCapRefused ).arg( joinMs )
					: QString( "PROXIMITY (the default; --identity-join legacy is the way back): every "
						"NON-TREE placement with a drawn LOD mesh, MESH-TO-MESH gap %1 u "
						"(--identity-join-gap). %2 eligible placement(s), %L3 mesh sample point(s) "
						"(level-0 vertices + edge midpoints + centroids, placed), %L4 sample pair(s) "
						"inside the gap, %5 ms. The measure never reports LESS than the true "
						"surface distance, so every join it made is real." )
						.arg( double( s.identityJoinGap ), 0, 'f', 1 ).arg( joinEligible )
						.arg( joinSamples ).arg( joinPairs ).arg( joinMs ) ) );
		/* IDENT2: the named landmarks, one line each, on their own prefix. */
		if ( s.lodiV7 && s.identityJoinContact && !s.identityJoinLegacy ) {
			ladderLine += QString( "\n  native-landmarks: list %1, digest %2, %3 rule(s), %4 piece(s) matched, %5 matched "
				"by a second landmark (left with the first), %6 more piece(s) joined by the footprint" )
				.arg( landmarkSource, landmarkDigest ).arg( landmarkRules ).arg( landmarkPieces ).arg( landmarkConflicts ).arg( landmarkFootprint );
			for ( const QString & l : landmarkLog )
				ladderLine += QStringLiteral( "\n  native-landmark: " ) + l;
		}
		if ( s.objectBased ) {
			// Note: stats counts total entries/instances written into v14 .lodi
			ladderLine += QString( "\n  native-object-mode: ON (Object-based, .lodi v%1); "
				"modular-kit joins %2, xcri-pcmb joins %3; XCRI cells %4, meshes %5 "
				"(%6 loaded, %7 stale, %8 missing); PCMB entries %9, mapped instances %10; "
				"cluster bounds %11" )
				.arg( stats.version )
				.arg( objModeStats.kitJoins ).arg( objModeStats.pcmbJoins )
				.arg( objModeStats.xcriCells ).arg( objModeStats.xcriMeshes )
				.arg( objModeStats.nifLoaded ).arg( objModeStats.nifStale ).arg( objModeStats.nifMissing )
				.arg( stats.pcmbEntries ).arg( stats.pcmbInstances )
				.arg( stats.clusterBounds );
			ladderLine += QString( "\n  native-hlod-plan: clusters %1 eligible of %2 (%3 source triangles across %4 placements -> "
				"%5 est draw calls saved, %6 est HLOD triangles; %7 singleton, %8 tree/non-mesh excluded); crossFade [%9..%10]; json %11" )
				.arg( hlodCandidates.size() ).arg( hlodTotalClusters ).arg( hlodSourceTris ).arg( hlodPlacements )
				.arg( hlodDrawCallsSaved ).arg( hlodTargetTris ).arg( hlodSingletons ).arg( hlodTreeExcluded )
				.arg( double( LODI_CROSSFADE_BAND_LO ), 0, 'f', 2 ).arg( double( LODI_CROSSFADE_BAND_HI ), 0, 'f', 2 )
				.arg( hlodPlanWrittenPath.isEmpty() ? QStringLiteral( "OFF (--hlod-plan)" ) : hlodPlanWrittenPath );
		}
		/* v6 .lodo (lane SWAP1, 2026-09-25): the material-swap census. The gate
		 * number is `tower1Rule`: 21,064 on the whole Commonwealth (TOWER1's
		 * lodswap_census.py over the installed dim-4 manifests). */
		ladderLine += QString( "\n  native-material-swaps: placements %1; carrying a swap %2 (REFR XMSP %3, base or "
			"SCOL MODS %4, SCOL part's own MODS %5); sent to a variant row %6; swap names no LOD material %7; "
			"tower1Rule %8%9; census pairs %10, pairs with a LOD hit %11, variant rows %12, variant meshes %13 "
			"(%14 failed to load, %15 loader refused), swap records missing %16, CNAM rows hit %17 (game-applied "
			"%20 -- a palette row the library cannot carry; ignored by the game, no Greyscale_To_PaletteColor %21; "
			"index unset %22), unreadable replacement shapes %18; .lodo version %19" )
			.arg( swapRead ).arg( swapCarry[1] + swapCarry[2] + swapCarry[3] ).arg( swapCarry[1] )
			.arg( swapCarry[2] ).arg( swapCarry[3] ).arg( swapPlaced ).arg( swapNoVariant )
			.arg( swapTower1 ).arg( libraryReused ? QStringLiteral( " (library reused: not measured)" ) : QString() )
			.arg( quint64( swapPairs.size() ) ).arg( swapPairsHit ).arg( libraryReused ? int( variantRow.size() ) : swapVariantRows )
			.arg( swapVariantMeshes ).arg( swapVariantLoadFailed ).arg( swapRefusedLoader )
			.arg( swapMissingRecord ).arg( swapCnamRows ).arg( swapUnreadable ).arg( lh.version )
			.arg( swapCnamApplied ).arg( swapCnamNoPalette ).arg( swapCnamUnset );
		/* v10 (lane BAKE2, 2026-09-25): placements above the old 7.99988 line,
		 * written with instance flag bit 7. 0 = the file is the v7/v9 file it
		 * always was; any other number = version 10. */
		ladderLine += QString( "\n  native-wide-scale: %1 of %2 placements above %3 (flag bit 7); max scale %4; "
			".lodi version %5" )
			.arg( stats.wideScaleInstances ).arg( stats.instances ).arg( double( LODI_SCALE_MAX ), 0, 'f', 5 )
			.arg( double( stats.maxScale ), 0, 'f', 4 ).arg( stats.version );
		/* v9 (lane HORIZON3, 2026-09-19), on its own prefix. THE GATE NUMBER IS
		 * 14: that is what the three-clause rule counted on the measured urban
		 * region's 33,123 placements (0.04%), read out of Fallout4.esm by
		 * `scratchpad/horizon3_20260919/scrap_rule.py` and re-derived from the
		 * written file, without calling any of this code, by
		 * `tests/features/far-lod/lodgen_scrappable.sh`. A bake whose number is not
		 * 14 on that region has changed the rule, whether or not anyone meant
		 * to. The index's own counts are printed beside it so a disagreement
		 * says WHICH clause moved instead of only that one did. */
		static const EsmScrapIndex kScrapNever;     //!< what an OFF bake reports: nothing
		const EsmScrapIndex & sx = ( s.scrappable && s.world ) ? s.world->scrapIndex() : kScrapNever;
		ladderLine += QString( "\n  native-scrappable: %1" )
			.arg( s.scrappable
				? QString( "ON: %1 of %2 placements (%3 percent); clause 1 %4 scrap recipes over %5 COBJ "
					"(%6 FormLists expanded) -> %7 bases; clause 2 %8 build areas from %9 primitives "
					"(%10 not a box, %11 not linked to a workshop, %12 workshop REFRs, %13 tilted); "
					"clause 3 %14 bases refuse to be scrapped, %15 of them in clause 1; "
					"scrappablePlacements %16" )
					.arg( scrappablePlacements ).arg( stats.instances )
					.arg( stats.instances ? 100.0 * double( scrappablePlacements ) / double( stats.instances ) : 0.0,
						0, 'f', 2 )
					.arg( sx.cobjScrapRecipes ).arg( sx.cobjRecords ).arg( sx.formListsExpanded )
					.arg( sx.scrapBases.size() )
					.arg( sx.buildAreas.size() ).arg( sx.primitivesSeen ).arg( sx.primitivesNotBox )
					.arg( sx.primitivesUnlinked ).arg( sx.workshopRefrs ).arg( sx.tiltedAreas )
					.arg( sx.unscrappable.size() ).arg( sx.clause1And3 )
					//! the word the gate greps for; 14 on the measured urban region
					.arg( scrappablePlacements )
				: QStringLiteral( "OFF (--scrappable, the default); no bit is written and the .lodi "
					"stays at version 7, byte for byte; scrappablePlacements 0" ) );
		/* THE CARD LINK (lane CARDLINK1, 2026-09-24), on its own prefix. OFF is
		 * every bake that did not call `lodgenNativeLinkCards`: cardLayer 0xFFFF,
		 * cardCount 0, cardCorpusHash 0 and no FORCE_CARD bit, byte for byte
		 * what the emitter wrote before the lane. */
		{
			quint32 cardBases = 0;
			for ( const LodoBase & b : lib.bases )
				if ( b.cardLayer != LODO_NO_CARD )
					cardBases++;
			int cardOutside = 0;
			for ( auto it = s.cardLayerOf.constBegin(); it != s.cardLayerOf.constEnd(); ++it )
				if ( !baseRow.contains( it.key() ) )
					cardOutside++;
			ladderLine += QString( "\n  native-cards: %1" )
				.arg( s.cardsLinked
					? QString( "LINKED: cardCount %1 of %2 bases over %3 array(s) of %4 layer(s), cardCorpusHash 0x%5; "
						"card-only bases %6; card sets whose base is not in the table %7; FORCE_CARD on %8 of %9 "
						"instances (%10 whose ring slot has no mesh, %11 on a card by a C line); C lines %12 read, "
						"%13 linked" )
						.arg( cardBases ).arg( lib.bases.size() ).arg( s.cardArrays ).arg( s.cardLayers )
						.arg( lib.cardCorpusHash, 16, 16, QChar( '0' ) )
						.arg( cardOnlyBases ).arg( cardOutside )
						.arg( forcedCard ).arg( stats.instances ).arg( forcedEmptySlot ).arg( forcedByLine )
						.arg( s.cardLines ).arg( s.cardLinesLinked )
					: QString( "OFF (no card arrays linked); cardCount %1, cardCorpusHash 0x%2, FORCE_CARD on %3 instances" )
						.arg( cardBases ).arg( lib.cardCorpusHash, 16, 16, QChar( '0' ) ).arg( forcedCard ) );
		}
		/* THE PER-SOURCE CASTER COUNTS, on their own prefix.  The four are a
		 * PARTITION of the instance table (bungo 2026-09-11 14:4x: "every
		 * placement has exactly ONE shadow representation at a time"), so the
		 * line states the sum law and whether it holds, rather than leaving a
		 * reader to add four numbers up and guess.  `none` is a fault word:
		 * an instance with no representation of any kind casts nothing. */
		QString castLine = QString( "native-casters: per source, of %1 instances: "
			"tree %2, card %3, mesh %4, none %5; sum %6 == instances %7 == %8; "
			"mesh-slot casters %9 over %10 meshes (each instance once per distinct mesh its base names); "
			"terrain march: runtime, FO4CS measures it" )
			.arg( stats.instances ).arg( castTree ).arg( castCard ).arg( castMesh ).arg( castNone )
			.arg( castTree + castCard + castMesh + castNone ).arg( stats.instances )
			.arg( ( castTree + castCard + castMesh + castNone ) == quint64( stats.instances )
				? QStringLiteral( "AGREE" ) : QStringLiteral( "DISAGREE" ) )
			.arg( castMeshSlots ).arg( lib.meshes.size() );
		QString occLine = QString( "native-occluders: %1; boxes %2 written from %3 offered, %4 dropped (cap %5 a cell); "
			"cells %6 of %7 populated have one (%8 percent), %9 with none; "
			"models fitted %10, refused %11 not watertight, %12 too small (< %13 u diagonal), "
			"%14 no interior voxel, %15 too thin (< %16 percent of the box), %17 failed the %18-point probe" )
			.arg( s.occluders ? QStringLiteral( "ON" ) : QStringLiteral( "OFF (--native-no-occluders)" ) )
			.arg( stats.occluders ).arg( stats.occluderCandidates ).arg( stats.occludersDropped ).arg( LODI_OCCLUDERS_PER_CELL )
			.arg( stats.cellsWithOccluder ).arg( stats.cellsPopulated )
			.arg( stats.cellsPopulated ? 100.0 * double( stats.cellsWithOccluder ) / double( stats.cellsPopulated ) : 0.0, 0, 'f', 1 )
			.arg( stats.cellsPopulated - stats.cellsWithOccluder )
			.arg( occFit ).arg( occNotWatertight ).arg( occTooSmall ).arg( double( NATIVE_OCC_MIN_DIAG ), 0, 'f', 0 )
			.arg( occNoInterior ).arg( occTooThin ).arg( double( NATIVE_OCC_MIN_FILL * 100.0f ), 0, 'f', 0 )
			.arg( occProbeFailed ).arg( NATIVE_OCC_PROBES );
		if ( s.occluders && s.occluderBuilding && s.lodiV7 ) {
			std::vector<float> th = bldOccThin;
			std::sort( th.begin(), th.end() );
			occLine += QString( "\n  native-occluders-building: ON (lane IDENT1; --occluder-fit piece is the way back): "
				"one box a building group -- the per-piece fits above are NOT offered; groups %1, fitted %2, "
				"no solid volume %3, too thin %4, %10 still out of the walls after %11 half-voxel shrinks "
				"(%12 of the fitted shrunk to pass the %13-point probe, <= %14 percent out; IDENT2: a hit within %15 u of an open "
				"edge is a miss; the box as stored (x 0.999) and the box %15 u larger a face must both pass; %16 boxes passed only with one face moved in); fill rays `%5`; "
				"smallest full extent median %6 u (min %7, max %8); %9 ms" )
				.arg( bldOccGroups ).arg( bldOccFitted ).arg( bldOccNoSolid ).arg( bldOccTooThin )
				.arg( QString::fromLatin1( KNOB.occRays ) )
				.arg( th.empty() ? 0.0 : double( th[th.size() / 2] ), 0, 'f', 1 )
				.arg( th.empty() ? 0.0 : double( th.front() ), 0, 'f', 1 )
				.arg( th.empty() ? 0.0 : double( th.back() ), 0, 'f', 1 ).arg( bldOccMs )
				.arg( bldOccProbeFailed ).arg( BLD_OCC_PROBE_ROUNDS ).arg( bldOccShrunk )
				.arg( BLD_OCC_PROBE_GRID * BLD_OCC_PROBE_GRID * BLD_OCC_PROBE_GRID ).arg( BLD_OCC_PROBE_MAX_OUT * 100.0, 0, 'f', 1 )
				.arg( BLD_OCC_SEAM_U, 0, 'f', 2 ).arg( bldOccNudged );
			occLine += QString( "; IDENT2: %1 group(s) wider than %2 u cut by a %2 u world grid into %3 part(s), "
				"each fitted as its own box (the `groups` count above counts parts)" )
				.arg( bldOccSplitGroups ).arg( double( bldOccSplitU ), 0, 'f', 0 ).arg( bldOccSplitParts );
		}
		quint64 aggCovered = 0, aggTexels = 0;
		int hSpanMin = 0, hSpanMax = 0;
		double hSpanSum = 0.0;
		for ( int i = 0; i < s.aggSets.size(); i++ ) {
			const LodgenAggSet & a = s.aggSets[i];
			aggCovered += a.covered.size();
			aggTexels += quint64( a.views ) * a.frameW * a.frameH;
			const int hs = a.heightMax - a.heightMin;
			hSpanMin = i ? std::min( hSpanMin, hs ) : hs;
			hSpanMax = std::max( hSpanMax, hs );
			hSpanSum += hs;
		}
		QString aggLine = QString( "native-aggregate: %1; cells %2 seen with trees, %3 forested at >= %4, "
			"%5 aggregated, %6 refused because every one of their trees was; trees %7 photographed, "
			"refused %8 with no card set, %9 baked through a perspective camera, %10 whose sheet would not load; "
			"views %11 azimuths, tile %12 px; sheet texels %13; height channel span min %14 max %15 mean %16 of 255" )
			.arg( s.aggArmed ? QStringLiteral( "ON" ) : QStringLiteral( "OFF (--aggregate turns it on; off is byte-identical)" ) )
			.arg( s.aggStats.cellsSeen ).arg( s.aggStats.cellsForested ).arg( s.aggOpts.minTrees )
			.arg( s.aggStats.cellsAggregated ).arg( s.aggStats.cellsRefusedAllTreesLost )
			.arg( s.aggStats.treesPhotographed ).arg( s.aggStats.treesRefusedNoCard )
			.arg( s.aggStats.treesRefusedNotOrtho ).arg( s.aggStats.treesRefusedNoImage )
			.arg( s.aggOpts.views ).arg( s.aggOpts.tile ).arg( aggTexels )
			.arg( hSpanMin ).arg( hSpanMax )
			.arg( s.aggSets.isEmpty() ? 0.0 : hSpanSum / double( s.aggSets.size() ), 0, 'f', 1 );
		aggLine += QString( "; count identity photographed %1 == file covered %2 == %3" )
			.arg( s.aggStats.treesPhotographed ).arg( stats.coveredInstances )
			.arg( ( quint64( s.aggStats.treesPhotographed ) == aggCovered
				&& aggCovered == quint64( stats.coveredInstances ) )
				? QStringLiteral( "AGREE" ) : QStringLiteral( "DISAGREE" ) );
		aggLine += QString( "; .lodi version %1, rows %2, switchPx %3, band x%4" )
			.arg( stats.version ).arg( stats.aggregates )
			.arg( double( ih.aggSwitchPx ), 0, 'f', 1 ).arg( double( ih.aggBandRatio ), 0, 'f', 2 );
		for ( const QString & r : s.aggStats.refusals )
			aggLine += QStringLiteral( "\n  native-aggregate refused: " ) + r;
		/* `native-library-build:` -- its OWN census keyword, registered in
		 * g_censusKeywords[] (src/features/far-lod/lodbfile.cpp) and in the gate's copy of the
		 * list (tests/features/far-lod/lodgen_bakerec_gate.py). It is NOT hung off the
		 * existing `native-library:`, which already carries where level 0 came
		 * from: every keyword in that list appears exactly once in a record,
		 * and a reader greps by keyword. So the record carries this without a
		 * new FIELD, and `ww-census-contract` reads it. It says REUSED or
		 * REBUILT and, when rebuilt, the ONE reason that decided it -- first
		 * refusal wins, in the order the chain tests them. */
		const QString libLine = libraryReused
			? QStringLiteral( "native-library-build: reused (previous .lodo kept; base census, load order, "
				"plugin corpus and object corpus unmoved, payload checked)" )
			: QStringLiteral( "native-library-build: rebuilt (" ) + libraryWhy + QChar( ')' );
		*report = line + QChar( '\n' ) + ladderLine + QChar( '\n' ) + occLine
			+ QChar( '\n' ) + castLine
			+ QChar( '\n' ) + aggLine
			+ QChar( '\n' ) + libLine;
	}
	return true;
}

/* ---------------------------------------------------------------- verify */

/*! NAME THE PLUGIN, not just the hash (lane BAKEREC1, 2026-09-17).
 *
 *  bungo, 2026-09-16: "each bake needs to know plugins used or what's
 *  different". A `loadOrderHash` or `pluginCorpusHash` mismatch says a bake is
 *  stale and says nothing about WHICH of thirty plugins did it -- the hash is a
 *  fold over the whole list and cannot be un-folded. The bake record beside the
 *  pair carries the list itself, so when one is there the refusal names the
 *  file, its index, and whether it was added, removed, reordered, resized or
 *  EDITED IN PLACE at the same size -- the last of which the load-order hash
 *  cannot see at all.
 *
 *  Without a record the message is exactly what it was, and says so. */
static QString lodbNameTheStalePlugin( const QString & lodoPath, const EsmWorld * world )
{
	if ( !world )
		return QString();
	const QString rec = lodbPathBeside( lodoPath );
	if ( rec.isEmpty() )
		return QStringLiteral( "\n  (no .lodb bake record beside this pair, so the plugin that moved "
			"cannot be named -- re-bake once with this build and it will be)" );
	QVector<LodbPlugin> recorded;
	QString rerr;
	if ( !lodbReadPlugins( rec, &recorded, &rerr ) )
		return QStringLiteral( "\n  (the bake record beside this pair could not be read: " ) + rerr + QChar( ')' );
	const QStringList moved = lodbDiffPlugins( recorded, world->pluginList() );
	if ( moved.isEmpty() )
		return QStringLiteral( "\n  (the bake record lists " ) + QString::number( recorded.size() )
			+ QStringLiteral( " plugin(s) and NONE of them moved -- so the staleness is in the "
				"records, not in the load order)" );
	QString s = QStringLiteral( "\n  the bake record names what moved:" );
	for ( const QString & m : moved )
		s += QStringLiteral( "\n    " ) + m;
	return s;
}

bool lodgenNativeVerify( const QString & lodoPath, const QString & lodiPath, QString * report, QString * error,
	const EsmWorld * world )
{
	auto fail = [&]( const QString & m ) {
		if ( error )
			*error = m;
		return false;
	};
	LodoHeader lh;
	LodoLibrary lib;
	QString err;
	if ( !lodoRead( lodoPath, &lh, &lib, true, &err ) )
		return fail( err );
	LodiHeader ih;
	LodiTable tab;
	if ( !lodiRead( lodiPath, &ih, &tab, true, &err ) )
		return fail( err );
	QStringList out;
	for ( const QString & l : lodoDescribe( lh, &lib ) )
		out << QStringLiteral( "lodo " ) + l;
	for ( const QString & l : lodiDescribe( ih, &tab ) )
		out << QStringLiteral( "lodi " ) + l;
	if ( ih.worldspaceEdid != lh.worldspaceEdid )
		return fail( QString( "pairing: .lodi is for %1, .lodo for %2" ).arg( ih.worldspaceEdid, lh.worldspaceEdid ) );
	if ( ih.pluginCorpusHash != lh.pluginCorpusHash )
		return fail( QStringLiteral( "pairing: pluginCorpusHash differs between the two files" ) );
	if ( ih.objectCorpusHash != lh.objectCorpusHash )
		return fail( QStringLiteral( "pairing: objectCorpusHash differs between the two files" ) );
	if ( ih.loadOrderHash != lh.loadOrderHash )
		return fail( QString( "pairing: loadOrderHash 0x%1 in %2 but 0x%3 in %4" )
			.arg( ih.loadOrderHash, 16, 16, QChar( '0' ) ).arg( lodiPath )
			.arg( lh.loadOrderHash, 16, 16, QChar( '0' ) ).arg( lodoPath ) );
	const quint64 want = lodoIdentityOf( lh.headerCrc32, lh.modelCorpusHash, lh.objectCorpusHash );
	if ( !( ih.flags & LODI_FLAG_NOLIB ) && ih.lodoIdentity != want )
		return fail( QString( "pairing: lodoIdentity 0x%1 does not name this .lodo (0x%2)" )
			.arg( ih.lodoIdentity, 16, 16, QChar( '0' ) ).arg( want, 16, 16, QChar( '0' ) ) );

	/* THE STALENESS CHECK, when the caller handed us the plugin. Each of the
	 * three is recomputed and refused BY NAME, naming the file, so the reason a
	 * bake is rejected is never "something changed". */
	if ( world ) {
		quint64 objHash = 0, censusRefs = 0;
		if ( !nativeObjectCensus( *world, nullptr, &objHash, &censusRefs, error ) )
			return false;
		const quint64 plugHash = world->vhgtCorpusHash();
		const quint64 loadHash = world->loadOrderHash();
		/* An EDITED plugin whose edit reached no record this pair carries
		 * leaves every hash equal, and that is CORRECT -- the pair is not
		 * stale. The record can still see it, so the census says so rather
		 * than staying silent about a file that changed under the bake. */
		{
			const QString rec = lodbPathBeside( lodoPath );
			QVector<LodbPlugin> recorded;
			QString rerr;
			if ( !rec.isEmpty() && lodbReadPlugins( rec, &recorded, &rerr ) ) {
				const QStringList moved = lodbDiffPlugins( recorded, world->pluginList() );
				out << QString( "bake record %1 plugin(s), %2 moved since the bake" )
					.arg( recorded.size() ).arg( moved.size() );
				for ( const QString & m : moved )
					out << QStringLiteral( "bake record: " ) + m;
			} else {
				out << QStringLiteral( "bake record none beside this pair" );
			}
		}
		out << QString( "recomputed objectCorpusHash 0x%1" ).arg( objHash, 16, 16, QChar( '0' ) )
			<< QString( "recomputed pluginCorpusHash 0x%1" ).arg( plugHash, 16, 16, QChar( '0' ) )
			<< QString( "recomputed loadOrderHash 0x%1" ).arg( loadHash, 16, 16, QChar( '0' ) )
			<< QString( "recomputed over %1 census refs of %2" ).arg( censusRefs ).arg( world->pluginList() );
		if ( objHash != lh.objectCorpusHash )
			return fail( QString( "%1 is STALE: objectCorpusHash 0x%2 in the file, 0x%3 from %4 -- a placement, a "
				"base's MNAM or a SCOL part changed since the bake" )
				.arg( lodoPath ).arg( lh.objectCorpusHash, 16, 16, QChar( '0' ) ).arg( objHash, 16, 16, QChar( '0' ) )
				.arg( world->pluginList() )
				/* ...and NAME the plugin, as the other two staleness branches below do.
				 * This is the branch an edited REFR takes -- the common case, and
				 * the one `lodgen_bakerec.sh` leg (e) exercises -- and it was the
				 * one of the three that did not call it (lane INCR1, 2026-09-17). */
				+ lodbNameTheStalePlugin( lodoPath, world ) );
		if ( plugHash != lh.pluginCorpusHash )
			return fail( QString( "%1 is STALE: pluginCorpusHash 0x%2 in the file, 0x%3 from %4 -- the terrain changed" )
				.arg( lodoPath ).arg( lh.pluginCorpusHash, 16, 16, QChar( '0' ) ).arg( plugHash, 16, 16, QChar( '0' ) )
				.arg( world->pluginList() ) + lodbNameTheStalePlugin( lodoPath, world ) );
		if ( loadHash != lh.loadOrderHash )
			return fail( QString( "%1 is STALE: loadOrderHash 0x%2 in the file, 0x%3 from %4 -- a plugin was added, "
				"removed, reordered or resized since the bake" )
				.arg( lodoPath ).arg( lh.loadOrderHash, 16, 16, QChar( '0' ) ).arg( loadHash, 16, 16, QChar( '0' ) )
				.arg( world->pluginList() ) + lodbNameTheStalePlugin( lodoPath, world ) );
	}
	/* The drawKey law, checked against the library the record points at: the
	 * rank of the base's (primary mesh, first material) pair among every base
	 * in this .lodo. The .lodi reader alone can only see that the ranks are
	 * ordered; THIS is where the rank is checked to be the right number. */
	std::vector<quint16> wantKey( lib.bases.size(), 0 );
	{
		std::vector<std::pair<quint16, quint16>> pairs( lib.bases.size() );
		for ( size_t i = 0; i < lib.bases.size(); i++ ) {
			quint16 mid = LODO_NO_MESH;
			for ( int k = 0; k < 4 && mid == LODO_NO_MESH; k++ )
				mid = lib.bases[i].rep[k];
			quint16 mat = 0xFFFF;
			if ( mid != LODO_NO_MESH && mid < lib.meshes.size() ) {
				const LodoMesh & m = lib.meshes[mid];
				if ( m.clusterCount && m.clusterFirst < lib.clusters.size() )
					mat = lib.clusters[m.clusterFirst].materialId;
			}
			pairs[i] = std::make_pair( mid, mat );
		}
		std::vector<std::pair<quint16, quint16>> distinct = pairs;
		std::sort( distinct.begin(), distinct.end() );
		distinct.erase( std::unique( distinct.begin(), distinct.end() ), distinct.end() );
		for ( size_t i = 0; i < pairs.size(); i++ )
			wantKey[i] = quint16( std::lower_bound( distinct.begin(), distinct.end(), pairs[i] ) - distinct.begin() );
	}
	quint32 withGeometry = 0, noGeometryNoCard = 0;
	QSet<quint16> identitySeen;
	for ( size_t i = 0; i < tab.instances.size(); i++ ) {
		const LodiInstance & r = tab.instances[i];
		if ( r.baseId >= lh.baseCount )
			return fail( QString( "instance %1: baseId %2 past baseCount %3" ).arg( i ).arg( r.baseId ).arg( lh.baseCount ) );
		if ( r.drawKey != wantKey[r.baseId] )
			return fail( QString( "instance %1 (ref 0x%2): drawKey %3 but base %4's (mesh, material) rank is %5" )
				.arg( i ).arg( tab.cold[i].refFormId, 8, 16, QChar( '0' ) ).arg( r.drawKey ).arg( r.baseId ).arg( wantKey[r.baseId] ) );
		identitySeen.insert( tab.cold[i].identity );
		const LodoBase & b = lib.bases[r.baseId];
		bool geometry = false;
		for ( int k = 0; k < 4 && !geometry; k++ )
			if ( b.rep[k] != LODO_NO_MESH ) {
				const LodoMesh & m = lib.meshes[b.rep[k]];
				for ( quint32 c = m.clusterFirst; c < m.clusterFirst + m.clusterCount && !geometry; c++ )
					geometry = lib.clusters[c].triangleCount > 0;
			}
		if ( geometry )
			withGeometry++;
		else if ( b.cardLayer == LODO_NO_CARD )
			noGeometryNoCard++;
	}
	/* v3: THE LADDER'S WHOLE-MESH STATEMENT, which no single row can make. The
	 * reader has already refused a child that deviates more than its parent;
	 * here every mesh's ROOT clusters must account for its level-0 triangles
	 * exactly -- that is the partition at an infinite tolerance, and it is the
	 * same arithmetic the reference selector runs at every finite one. */
	quint32 ladderedMeshes = 0;
	quint64 rootTrisAll = 0, l0TrisAll = 0;
	for ( size_t mi = 0; mi < lib.meshes.size(); mi++ ) {
		const LodoMesh & m = lib.meshes[mi];
		quint64 rt = 0, lt = 0;
		for ( quint64 c = m.clusterFirst; c < quint64( m.clusterFirst ) + m.clusterCount; c++ ) {
			const LodoClusterLod & cl = lib.clusterLods[size_t( c )];
			if ( cl.level == 0 )
				lt += lib.clusters[size_t( c )].triangleCount;
			if ( cl.parentFirst == LODO_NO_PARENT )
				rt += cl.sourceTriangles;
		}
		if ( rt != lt )
			return fail( QString( "mesh %1 (%2): its root clusters account for %3 full-detail triangles but the mesh "
				"has %4 at level 0 -- the ladder is not a partition of its own surface" )
				.arg( mi ).arg( lib.stringAt( m.modelStringOffset ) ).arg( rt ).arg( lt ) );
		if ( m.levelCount > 1 )
			ladderedMeshes++;
		rootTrisAll += rt;
		l0TrisAll += lt;
	}
	quint32 occInCell = 0;
	for ( const LodiOccluderRange & r : tab.occluderRanges )
		if ( r.occluderCount )
			occInCell++;

	if ( ih.version >= LODI_VERSION_OBJECT_BASED ) {
		if ( tab.clusterBounds.size() != ih.groupCount )
			return fail( QString( "v14 .lodi clusterBounds count %1 != groupCount %2" )
				.arg( tab.clusterBounds.size() ).arg( ih.groupCount ) );
		for ( size_t ci = 0; ci < tab.chunks.size(); ci++ ) {
			const LodiChunk & c = tab.chunks[ci];
			for ( quint32 i = c.instanceFirst; i < c.instanceFirst + c.instanceCount; i++ ) {
				const LodiInstance & inst = tab.instances[i];
				const quint32 gid = tab.group[i];
				const LodiClusterBound & cb = tab.clusterBounds[gid];
				float upos[3] = {};
				lodiDecodePosition( ih, quint32( ci ), c, inst, upos );
				const float br = inst.baseId < lib.bases.size() ? lib.bases[inst.baseId].boundRadius : 0.0f;
				const float ur = std::max( 0.01f, br * lodiScaleValue( inst.scale, inst.flags ) );
				const float dx = upos[0] - cb.centre[0];
				const float dy = upos[1] - cb.centre[1];
				const float dz = upos[2] - cb.centre[2];
				const float dist = std::sqrt( dx * dx + dy * dy + dz * dz );
				if ( dist + ur > cb.radius + 0.05f )
					return fail( QString( "v14 cluster %1 sphere (%2,%3,%4 r=%5) fails to enclose member %6 at (%7,%8,%9) r=%10 (dist+r=%11)" )
						.arg( gid ).arg( double( cb.centre[0] ) ).arg( double( cb.centre[1] ) )
						.arg( double( cb.centre[2] ) ).arg( double( cb.radius ) ).arg( i )
						.arg( double( upos[0] ) ).arg( double( upos[1] ) ).arg( double( upos[2] ) )
						.arg( double( ur ) ).arg( double( dist + ur ) ) );
			}
		}
		out << QString( "clusterBounds %1" ).arg( tab.clusterBounds.size() )
			<< QString( "pcmbEntries %1" ).arg( tab.pcmbEntries.size() )
			<< QString( "pcmbInstances %1" ).arg( tab.pcmbInstances.size() );
	}
	out << QString( "pair identity ok" ) << QString( "instancesWithGeometry %1" ).arg( withGeometry )
		<< QString( "instancesWithNeitherGeometryNorCard %1" ).arg( noGeometryNoCard )
		<< QString( "distinctStockIdentities %1" ).arg( identitySeen.size() )
		<< QString( "drawKeyRanksChecked %1" ).arg( tab.instances.size() )
		<< QString( "ladderMeshes %1 of %2" ).arg( ladderedMeshes ).arg( lib.meshes.size() )
		<< QString( "ladderRootTriangles %1" ).arg( rootTrisAll )
		<< QString( "ladderLevel0Triangles %1" ).arg( l0TrisAll )
		<< QString( "occluderBoxes %1" ).arg( tab.occluders.size() )
		<< QString( "occluderCells %1" ).arg( occInCell );
	if ( noGeometryNoCard )
		return fail( QString( "%1 instances have neither geometry nor a card" ).arg( noGeometryNoCard ) );
	if ( report )
		*report = out.join( QChar( '\n' ) );
	return true;
}
