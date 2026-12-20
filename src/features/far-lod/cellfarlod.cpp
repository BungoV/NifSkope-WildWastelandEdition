/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENSE BLOCK *****/

#include "cellfarlod.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "cellworldanim.h"	// MODULES1: the cell world clock (live in test windows too)

#include "features/far-ground/btdterrain.h"
#include "cellfarstackrule.h"	// lane CELLUNI5: the bake stack's refusals
#include "cellfarvanilla.h"
#include "largeref.h"	// lane LARGEREF3: the far objects' kind for the large refs
#include "cellmodsource.h"	// lane FARPRESET1: the game's ini chain (cellGameIniFloat)
#include "farringdist.h"	// lane FARPRESET1: the ring distances of the player's preset
#include "esmdata.h"
#include "features/water/esmwater.h"
#include "impostorchunk.h"
#include "cellmesh.h"
#include "lodinative.h"
#include "lodgen.h"
#include "gamemanager.h"
#include "harnesswindow.h"	// lane GAPFIX1
#include "features/exposure/cellhdr.h"
#include "features/shared/cellpasstime.h"	// MODULES1 part 27: the early cards keep their FarCards zone
#include "features/shared/camunired.h"	// lane EMPTY240 R12-1: the planes' pins and line kept
#if __has_include( "features/near/cellcull.h" )	// lane PERFLOAD1 11-10: the old path "gl/cellcull.h" left the runs unregistered since 11-05
#include "features/near/cellcull.h"   // the cell cull table, when merged
#define FARLOD1_HAVE_CULL 1
#endif
#include "features/water/cellwater.h"
#include "features/water/endlesssea.h"	// lane FARSEA1: the endless sea past the bake
#include "features/near/cellbindless.h"	// lane BINDLESS2FIX: the sway reaches the bindless twins
#include "features/far-lod/cellfarinst.h"	// lane FARLOOK1101: and the far splat twins
#include "features/vkframe/vkpresent.h"	// Wave 150D.3C: viewIsNative() zero-GL guard
#include "features/far-lod/lodpreview.h"	// lane PERFLOAD1 P8: the LOD preview's forced slot
#include "features/far-lod/farskymap.h"	// lane FARSKYMAP1: the far sky-visibility map
#include "features/far-ground/cellfarground.h"	// lane FARDRAW1: the far ring 0's live ground
#include "features/far-ground/cellfgcut.h"	// lane VKFAR14: streamed opens prepare it too
#include "gl/glscene.h"
#include "gl/glshape.h"
#include "gl/renderer.h"
#include "model/nifmodel.h"
#include "spells/blocks.h"

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QSettings>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#endif

// see cellfarlod.h

namespace
{

constexpr float kCell = 4096.0f;
/* Bytes one far-object triangle costs when its ring keeps its arrays beside the document (src/cellmesh.h);
 * measured on the largest ring, rounded up. */
constexpr double kSideBytesPerTri = 560.0;	// largest measured ring, rounded up
/* lane FAR3 (FARGAP1): one shape per material, not per (base, material): the ~43 KB of document blocks a shape
 * was most of that cost. farobjcensus, Concord rings 0-2: 210 / 159 / 199 B a triangle (per base 430 / 247 / 769) */
constexpr double kMergedBytesPerTri = 256.0;

//! What one cell document's far field is, for the draw (keyed by the document).
struct FarDoc
{
	float reach = 0.0f;           //!< scene units from the scene origin to the farthest built ring corner
	float origin[3] = { 0.0f, 0.0f, 0.0f };
	int bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;
	int cards = 0;
	int fx0 = 0, fy0 = 0, fx1 = -1, fy1 = -1;   //!< the outermost built ring's footprint, cells (the far field's edge)
	mutable float topZ = 3.4e38f; //!< lane PERFLOAD1: the drawn far field's highest point, scene units (wwCellFarLodNearCap)
	mutable bool topAsked = false; //!< topZ measured from the scene's far shapes (once a far document)
	std::shared_ptr<const FarSkyMap::Map> sky;   //!< lane FARSKYMAP1: <ws>.farsky beside the .lodl; null = none baked
};

QHash<const void *, FarDoc> & docs()
{
	static QHash<const void *, FarDoc> d;
	return d;
}

//! lane LARGEREF4: the far kind cell by cell as the last build made it, per document (largeref.h LargeRef::FarMap)
QHash<const void *, LargeRef::FarMap> & largeRefMaps()
{
	static QHash<const void *, LargeRef::FarMap> d;
	return d;
}

QSet<const void *> & hooked()
{
	static QSet<const void *> h;
	return h;
}

void memNow( double & wsMB, double & peakMB )
{
	wsMB = peakMB = 0.0;
#ifdef Q_OS_WIN
	PROCESS_MEMORY_COUNTERS pmc;
	if ( GetProcessMemoryInfo( GetCurrentProcess(), &pmc, sizeof( pmc ) ) ) {
		wsMB = double( pmc.WorkingSetSize ) / ( 1024.0 * 1024.0 );
		peakMB = double( pmc.PeakWorkingSetSize ) / ( 1024.0 * 1024.0 );
	}
#endif
}

int envInt( const char * name, int fallback )
{
	bool ok = false;
	const int v = wwEnvInt( name, &ok );
	return ok ? v : fallback;
}

float envFloat( const char * name, float fallback )
{
	bool ok = false;
	const float v = wwEnvStr( name ).toFloat( &ok );
	return ok ? v : fallback;
}

/* lane FARPRESET1 (GFXR-GEO G2): the rings reach the player's preset distances, [TerrainManager]
 * fBlockLevel0/1/2Distance + fBlockMaximumDistance from the game's ini chain (the preset writes them into
 * Fallout4Prefs.ini; Low 15000/25000/75000/100000 .. Ultra 60000/90000/110000/250000), as the game does. A key no ini
 * sets keeps today's Ultra value. Pin WW_CELL_FARLOD_PRESET=low|medium|high|ultra (the game's preset ini values);
 * red WW_CELL_FARLOD_PRESET_RED=1 = Ultra on every preset (the old rule). WW_CELL_FARLOD_L0/L1/L2/MAX still win
 * per ring. Read at each far build (a live set rebuilds the section). */
struct FarRingCfg
{
	FarRingDist::Dist d;
	QString from;
};

FarRingCfg farRingCfg()
{
	FarRingCfg c;
	const QByteArray pin = wwEnv( "WW_CELL_FARLOD_PRESET" ).trimmed();
	const int pinned = pin.isEmpty() ? -1 : FarRingDist::presetByName( pin.toStdString() );
	if ( wwEnv( "WW_CELL_FARLOD_PRESET_RED" ).trimmed() == "1" ) {
		c.from = QStringLiteral( "RED: Ultra on every preset" );
	} else if ( pinned >= 0 ) {
		c.d = FarRingDist::preset( pinned );
		c.from = QStringLiteral( "pinned WW_CELL_FARLOD_PRESET=%1" ).arg( QString::fromLatin1( pin ) );
	} else {
		QStringList from;
		QString f;
		auto rd = [&]( const char * key, float & v ) {
			f.clear();
			v = cellGameIniFloat( "[TerrainManager]", key, v, &f );
			if ( !f.isEmpty() && !from.contains( f ) )
				from << f;
		};
		rd( "fBlockLevel0Distance", c.d.l0 );
		rd( "fBlockLevel1Distance", c.d.l1 );
		rd( "fBlockLevel2Distance", c.d.l2 );
		rd( "fBlockMaximumDistance", c.d.max );
		c.d = FarRingDist::ordered( c.d );
		c.from = from.isEmpty() ? QStringLiteral( "unset in the inis: Ultra" ) : from.join( QStringLiteral( ", " ) );
	}
	QStringList over;
	auto env = [&]( const char * n, float & v ) {
		if ( wwEnvIsSet( n ) ) {
			v = envFloat( n, v );
			over << QString::fromLatin1( n );
		}
	};
	env( "WW_CELL_FARLOD_L0", c.d.l0 );
	env( "WW_CELL_FARLOD_L1", c.d.l1 );
	env( "WW_CELL_FARLOD_L2", c.d.l2 );
	env( "WW_CELL_FARLOD_MAX", c.d.max );
	if ( !over.isEmpty() )
		c.from += QStringLiteral( "; pinned %1" ).arg( over.join( QLatin1Char( ',' ) ) );
	return c;
}

int floorDiv( int a, int b )
{
	return ( a >= 0 ) ? a / b : -( ( -a + b - 1 ) / b );
}

//! The far sway's amplitude in units (0 = off): WW_CELL_FARLOD_SWAY, default 10.
float swayAmp()
{
	return std::max( 0.0f, envFloat( "WW_CELL_FARLOD_SWAY", 10.0f ) );
}

bool swayMoving = false;   //!< lane GAPFIX1: the last frame set a sway that moves with the clock

//! Seconds for the sway: WW_CELL_FARLOD_SWAYTIME pins it (a still picture), else the session clock.
float swayTime()
{
	bool ok = false;
	const float pinned = wwEnvStr( "WW_CELL_FARLOD_SWAYTIME" ).toFloat( &ok );
	if ( ok )
		return pinned;
	static QElapsedTimer clock;
	if ( !clock.isValid() )
		clock.start();
	return float( double( clock.elapsed() ) / 1000.0 );
}

const FarDoc * farFor( const Scene * scene )
{
	if ( !scene || !scene->nifModel )
		return nullptr;
	auto it = docs().constFind( scene->nifModel );
	return it == docs().constEnd() ? nullptr : &*it;
}

} // namespace

/* lane PERFFIX4 (11-01): the far field ships ON (bungo: "Off by default is NOT fixed"). A new key, so the old
 * shipped-off value saved by an earlier build does not stick (the BINDLESSPERF1 precedent). The red
 * WW_CELL_FARLOD_DEFRED=1 reads the old key with the old default. */
bool cellFarLodWanted()
{
	// the environment wins, and only for a measuring run (a harness never writes the user's settings)
	if ( wwEnvIsSet( "WW_CELL_FARLOD" ) )
		return wwEnvInt( "WW_CELL_FARLOD" ) != 0;
	if ( wwEnvInt( "WW_CELL_FARLOD_DEFRED" ) == 1 )
		return QSettings().value( QStringLiteral( "CellView/FarLod" ), false ).toBool();
	return QSettings().value( QStringLiteral( "CellView/FarLod2" ), true ).toBool();
}

void cellFarLodSetWanted( bool on )
{
	QSettings().setValue( QStringLiteral( "CellView/FarLod2" ), on );
}

bool g_wwFarLodHidden = false;

// lane LODLIVE1: the LOD coloration's legend: each ring's start (scene units from the block centre) and the view's fov
static float g_ringStart[LodPreview::kRings] = {};
static int g_ringCount = 0;
static double g_tanHalfFovY = 0.0;

void cellFarLodSetHidden( bool on )
{
	if ( on == g_wwFarLodHidden )
		return;
	g_wwFarLodHidden = on;
	qInfo().noquote() << ( on ? QStringLiteral( "far lod: hidden in place (data kept, a draw-time skip; nothing cut, nothing reopened)" )
		: QStringLiteral( "far lod: shown again (the kept data, nothing rebuilt)" ) );
}

namespace
{
int & farlod1LastType()
{
	static int t = WwFarLodFo4cs;
	return t;
}

//! The type this build takes, and why (env pin, the setting, or auto on whether our files exist).
int farlod1TypeFor( bool oursFound, QString * why )
{
	const QByteArray env = wwEnv( "WW_CELL_FARLOD_TYPE" ).toLower();
	if ( env == "vanilla" || env == "fo4cs" ) {
		*why = QStringLiteral( "WW_CELL_FARLOD_TYPE" );
		return env == "vanilla" ? WwFarLodVanilla : WwFarLodFo4cs;
	}
	const int pinned = cellFarLodTypePinned();
	if ( pinned != WwFarLodAuto ) {
		*why = QStringLiteral( "setting" );
		return pinned;
	}
	*why = oursFound ? QStringLiteral( "auto, our files found" ) : QStringLiteral( "auto, no FSLOD files" );
	return oursFound ? WwFarLodFo4cs : WwFarLodVanilla;
}

/* Far shapes are single welds, so a whole-shape test culls nothing: cut each into runs of <= 256
 * triangles (new run past 2048 units from its first), each with a bounding sphere for frustum culling. */
QString farlod1CullRegister( NifModel * nif, int firstBlock )
{
#ifdef FARLOD1_HAVE_CULL
	if ( wwEnv( "WW_CELL_FARLOD_RED" ) == "nocullruns" )	// lane PERFLOAD1: far shapes drawn whole, as 11-05 to 11-10
		return QStringLiteral( "far lod: cull runs not registered (WW_CELL_FARLOD_RED=nocullruns: far shapes are drawn whole)" );
	const auto cullT0 = std::chrono::steady_clock::now();
	int shapes = 0, runsAll = 0;
	for ( int b = firstBlock + 1; b < nif->getBlockCount(); b++ ) {
		const QModelIndex iB = nif->getBlockIndex( b );
		if ( !nif->blockInherits( iB, "BSTriShape" ) )
			continue;
		if ( !nif->get<QString>( iB, "Name" ).startsWith( QLatin1String( "FarLOD" ) ) )
			continue;
		if ( nif->get<quint32>( iB, "Flags" ) & 1u )
			continue;
		/* Far object shapes keep their arrays beside the document; looking rows up by name would
		 * WRITE them and undo that representation. */
		int nv = 0;
		std::vector<Vector3> p;
		QVector<Triangle> tris;
		if ( const QSharedPointer<CellMesh> cm = cellMeshFor( nif, iB ) ) {
			if ( cm->inst )
				continue;   // lane FARDRAW1: instanced rings cull their own tiles (gl/cellfarinst)
			nv = cm->verts.size();
			p.assign( cm->verts.cbegin(), cm->verts.cend() );
			tris = cm->triangles;
		} else {
			const QModelIndex iVD = nif->getIndex( iB, "Vertex Data" );
			const QModelIndex iTri = nif->getIndex( iB, "Triangles" );
			if ( !iVD.isValid() || !iTri.isValid() )
				continue;
			const bool fullPrec = ( ( nif->get<BSVertexDesc>( iB, "Vertex Desc" ).Value() >> 44 ) & VF_FULLPREC ) != 0;
			nv = nif->rowCount( iVD );
			p.resize( size_t( std::max( nv, 0 ) ) );
			for ( int v = 0; v < nv; v++ )
				p[size_t( v )] = fullPrec ? nif->get<Vector3>( nif->index( v, 0, iVD ), "Vertex" )
					: Vector3( nif->get<HalfVector3>( nif->index( v, 0, iVD ), "Vertex" ) );
			tris = nif->getArray<Triangle>( iTri );
		}
		std::vector<WwCullRun> runs;
		Vector3 first, lo, hi;
		std::vector<std::uint32_t> member;   // the triangles of the open run, for its radius
		auto close = [&]() {
			if ( member.empty() )
				return;
			WwCullRun r;
			r.first = member.front();
			r.count = std::uint32_t( member.size() );
			r.center = ( lo + hi ) * 0.5f;
			float rad = 0.0f;
			for ( std::uint32_t t : member ) {
				const Triangle & tr = tris[int( t )];
				for ( int k = 0; k < 3; k++ ) {
					const int vi = k == 0 ? tr.v1() : ( k == 1 ? tr.v2() : tr.v3() );
					if ( vi < nv )
						rad = std::max( rad, ( p[size_t( vi )] - r.center ).length() );
				}
			}
			r.radius = rad;
			runs.push_back( r );
			member.clear();
		};
		for ( int t = 0; t < tris.size(); t++ ) {
			const Triangle & tr = tris[t];
			const bool ok = tr.v1() < nv && tr.v2() < nv && tr.v3() < nv;
			const Vector3 c = ok ? ( p[tr.v1()] + p[tr.v2()] + p[tr.v3()] ) / 3.0f : Vector3();
			if ( !member.empty() && ( member.size() >= 256 || ( ok && ( c - first ).length() > 2048.0f ) ) )
				close();
			if ( member.empty() ) {
				first = c;
				lo = hi = c;
			}
			member.push_back( std::uint32_t( t ) );
			if ( ok ) {
				for ( const Vector3 & q : { p[tr.v1()], p[tr.v2()], p[tr.v3()] } ) {
					for ( int a = 0; a < 3; a++ ) {
						lo[a] = std::min( lo[a], q[a] );
						hi[a] = std::max( hi[a], q[a] );
					}
				}
			}
		}
		close();
		if ( runs.size() < 2 )
			continue;   // one run: nothing to cull inside the shape
		shapes++;
		runsAll += int( runs.size() );
		wwCellCullShape( nif, b, std::move( runs ) );
	}
	return QStringLiteral( "far lod: cull runs %1 over %2 shapes (camera cull + cascade casters, SUNCELL1), registered in "
		"%3 ms; WW_CELL_FARLOD_RED=nocullruns draws the far shapes whole" ).arg( runsAll ).arg( shapes )
		.arg( std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - cullT0 ).count(), 0, 'f', 1 );
#else
	Q_UNUSED( nif );
	Q_UNUSED( firstBlock );
	return QStringLiteral( "far lod: cull not registered (no SUNCELL1 culling in this build)" );
#endif
}
} // namespace

int cellFarLodTypePinned()
{
	const QString v = QSettings().value( QStringLiteral( "CellView/FarLodType" ) ).toString().toLower();
	return v == QLatin1String( "vanilla" ) ? WwFarLodVanilla : v == QLatin1String( "fo4cs" ) ? WwFarLodFo4cs : WwFarLodAuto;
}

void cellFarLodSetType( int type )
{
	QSettings cfg;
	if ( type == WwFarLodVanilla || type == WwFarLodFo4cs )
		cfg.setValue( QStringLiteral( "CellView/FarLodType" ),
			type == WwFarLodVanilla ? QStringLiteral( "vanilla" ) : QStringLiteral( "fo4cs" ) );
	else
		cfg.remove( QStringLiteral( "CellView/FarLodType" ) );
}

int cellFarLodLastType()
{
	return farlod1LastType();
}

int cellFarLodObjectsFar( bool lodlFound, QString * why )
{
	QString typeWhy;
	const int type = farlod1TypeFor( lodlFound, &typeWhy );
	const QByteArray red = wwEnv( "WW_CELL_FARLOD_RED" );
	const bool ours = type == WwFarLodFo4cs && lodlFound;
	const bool inst = red != "flat" && red != "perbase" && cellMeshOn();	// the rings' own test (objects, ring by ring)
	const LargeRef::Far f = LargeRef::farOf( cellFarLodWanted(), wwEnvInt( "WW_CELL_FARLOD_NEARONLY" ) != 0, ours,
		red == "noobjects", inst );
	if ( why )
		*why = f == LargeRef::Far::None ? QStringLiteral( "no far objects" )
			: f == LargeRef::Far::ByRef ? QStringLiteral( "our instanced rings (%1)" ).arg( typeWhy )
			: ours ? QStringLiteral( "our rings flattened" ) : QStringLiteral( "the game's .bto (%1)" ).arg( typeWhy );
	return int( f );
}

void cellFarLodForget( const void * nif )
{
	if ( docs().remove( nif ) )
		ImpostorChunk::forgetCellFar();
	CellFarGround::forget( nif );
	largeRefMaps().remove( nif );	// lane LARGEREF4
}

bool cellFarLodLargeRefMap( const void * nif, LargeRef::FarMap & out )
{
	auto it = largeRefMaps().constFind( nif );
	if ( it == largeRefMaps().constEnd() )
		return false;
	out = it.value();
	return true;
}

QString cellFarLodAppend( NifModel * nif, const QModelIndex & iRoot, const EsmWorld & world,
	const QString & ws, int cx, int cy, int n, const QString & lodlPath, const Vector3 & origin,
	CellFarStream * stream )
{
	largeRefMaps().remove( nif );	// lane LARGEREF4: an early return leaves no stale map
	QStringList L;
	auto say = [&L]( const QString & line ) {
		L << line;
		qInfo().noquote() << line;
	};
	QElapsedTimer clock;
	clock.start();
	docs().remove( nif );
	ImpostorChunk::forgetCellFar();
	CellFarGround::forget( nif );

	// the gates' red controls: nocut | nosnap | watercut | nowater (cardsafter, nocardcull, pbrnosway act at draw)
	const QByteArray red = wwEnv( "WW_CELL_FARLOD_RED" );
	const bool noCut = red == "nocut";
	const bool noSnap = red == "nosnap";
	const bool waterCut = red == "watercut";
	const bool noWater = red == "nowater";
	const bool vanBoth = red == "vanboth";   // the vanilla fill drawn over our chunks too (the mixed gate's red)
	const bool perBaseRed = red == "perbase";   // lane FAR3: the far objects' old per-base shapes and charge
	// lane SHORE1: the far water's old texel-grid shore (red watergrid, or the switch off)
	const bool waterGrid = lodlFarWaterGridEnv();	// lane SHORE2: one reader with the farwatercensus CLI
	const bool flatRed = red == "flat";   // lane FARDRAW1: the flattened rings and their budget refusals
	// lane GEOLOD1 (LODMAPS-OFFKEYS): one off key per far map, for the lodmap rows
	const bool noTerrainRed = red == "noterrain";   // terrain built (the rings' cuts stand), every terrain shape hidden
	const bool noObjectsRed = red == "noobjects";   // ours not built, the game's .bto objects hidden
	const bool noCardsRed = red == "nocards";   // the tree cards not armed
	// lane PERFLOAD1 P3 reds: cardstay = the last build's cards stay when ours is off; cardslim = cards ignore WW_CELL_FARLOD_OURS
	const bool cardsStayRed = red == "cardstay";
	const bool cardsLimRed = red == "cardslim";
	const bool vanWaterRed = red == "vanwaterdef";	// the game's water shapes take the worldspace default only
	const int h = std::max( 0, ( n - 1 ) / 2 );
	const int bx0 = cx - h, by0 = cy - h, bx1 = cx + h, by1 = cy + h;
	// lane CELLSTREAM1: objects and cards leave out every cell a 5x5 round any roam position can load
	const int sr = stream ? std::max( 0, stream->roam ) + h : 0;
	const int ox0 = stream ? cx - sr : bx0, oy0 = stream ? cy - sr : by0;
	const int ox1 = stream ? cx + sr : bx1, oy1 = stream ? cy + sr : by1;
	if ( stream ) {
		stream->handBlocks.clear();
		stream->objX0 = ox0;
		stream->objY0 = oy0;
		stream->objX1 = ox1;
		stream->objY1 = oy1;
	}

	/* WW_CELL_FARLOD_NEARONLY=1: the far field's planes only, no shapes or cards. */
	if ( wwEnvInt( "WW_CELL_FARLOD_NEARONLY" ) != 0 && nif ) {
		FarDoc fd;
		fd.origin[0] = origin[0];
		fd.origin[1] = origin[1];
		fd.origin[2] = origin[2];
		fd.bx0 = bx0;
		fd.by0 = by0;
		fd.bx1 = bx1;
		fd.by1 = by1;
		fd.reach = farRingCfg().d.max;	// lane FARPRESET1: the preset's fBlockMaximumDistance
		fd.topZ = -3.4e38f, fd.topAsked = true;	// lane PERFLOAD1: nothing far is drawn, nothing to clip
		docs().insert( nif, fd );
		say( QStringLiteral( "far lod: NEARONLY -- the planes alone, reach %1 units, near %2" )
			.arg( double( fd.reach ), 0, 'f', 0 ).arg( wwCellFarLodNear( 0.0 ), 0, 'f', 2 ) );
		return L.join( QLatin1Char( '\n' ) ) + QLatin1Char( '\n' );
	}

	/* THE TYPE: FO4CS (ours, the game's chunks filling any we lack) or Vanilla (the game's alone) */
	QString typeWhy;
	const int type = farlod1TypeFor( !lodlPath.isEmpty(), &typeWhy );
	farlod1LastType() = type;
	const bool ours = type == WwFarLodFo4cs && !lodlPath.isEmpty();
	const QString typeName = type == WwFarLodVanilla ? QStringLiteral( "vanilla" ) : QStringLiteral( "fo4cs" );
	say( QStringLiteral( "far lod: source type %1 (%2): %3" ).arg( typeName ).arg( typeWhy )
		.arg( lodlPath.isEmpty() ? QStringLiteral( "no FSLOD/%1/%1.lodl found, the game's LOD everywhere" ).arg( ws )
			: ours ? QStringLiteral( "ours from %1, the game's where we have no chunk" ).arg( QDir::toNativeSeparators( lodlPath ) )
				: QStringLiteral( "our files found and NOT used" ) ) );
	if ( !nif || !iRoot.isValid() ) {
		say( QStringLiteral( "far lod: NONE -- no cell document" ) );
		return L.join( QLatin1Char( '\n' ) ) + QLatin1Char( '\n' );
	}

	/* The game's distances: fBlockLevel0/1/2Distance, fBlockMaximumDistance of the player's preset. Each ring reaches
	 * its level's distance in cells from the block center. */
	const FarRingCfg ringCfg = farRingCfg();
	const float d0 = ringCfg.d.l0;
	const float d1 = ringCfg.d.l1;
	const float d2 = ringCfg.d.l2;
	const float dMax = ringCfg.d.max;
	say( QStringLiteral( "far lod: ring distances %1 / %2 / %3 / max %4 (%5)" ).arg( double( d0 ), 0, 'f', 0 )
		.arg( double( d1 ), 0, 'f', 0 ).arg( double( d2 ), 0, 'f', 0 ).arg( double( dMax ), 0, 'f', 0 ).arg( ringCfg.from ) );
	/* No tree cut by default: fTreeLoadDistance is the FULL trees' reach, the game's tree LOD lives in the
	 * .bto out to fBlockMaximumDistance. WW_CELL_FARLOD_TREE_DIST=<units> puts a cut back; 0 = none. */
	const float treeDist = std::max( 0.0f, envFloat( "WW_CELL_FARLOD_TREE_DIST", 0.0f ) );
	const QString treeCut = treeDist > 0.0f ? QStringLiteral( "past %1" ).arg( double( treeDist ), 0, 'f', 0 )
		: QStringLiteral( "cut (none: the game's reach)" );
	auto cellsTo = []( float d ) { return int( std::ceil( d / kCell ) ); };

	struct RingDef { int lod, sheetDim, reach, slot; };
	std::vector<RingDef> defs = {
		/* the band at the block: 32 samples a cell, the LAND's own 128-unit lattice, so the seam
		 * meets every LAND vertex (16 a cell left it open between them). */
		{ noSnap ? 1 : 0, 8, std::max( h + 1, 3 ), 0 },
		{ 2, 8, std::max( h + 2, cellsTo( d0 ) ), 0 },   // LOD4 objects
		{ 3, 16, cellsTo( d1 ), 1 },                     // LOD8
		{ 4, 16, cellsTo( d2 ), 2 },                     // LOD16
		{ 5, 32, cellsTo( dMax ), 3 },                   // LOD32
	};
	if ( stream )
		defs[0].reach = sr + 1;   // lane CELLSTREAM1: one cell past the farthest a 5x5 can load
	const int ringsWanted = qBound( 1, envInt( "WW_CELL_FARLOD_RINGS", int( defs.size() ) ), int( defs.size() ) );
	defs.resize( size_t( ringsWanted ) );
	for ( size_t i = 1; i < defs.size(); i++ )
		defs[i].reach = std::max( defs[i].reach, defs[i - 1].reach + 1 );
	/* lane LODLIVE1: the map level (WW_CELL_LOD_LEVEL, the "LOD map level" row): one level on every ring past the band,
	 * its terrain sheets, object slot and the game's chunk level; the reaches stay the preset's */
	const int mapLevel = LodPreview::level();
	if ( mapLevel >= 0 ) {
		static const int kLevelLod[4] = { 2, 3, 4, 5 }, kLevelDim[4] = { 8, 16, 16, 32 };
		for ( size_t i = 1; i < defs.size(); i++ ) {
			defs[i].lod = kLevelLod[mapLevel];
			defs[i].sheetDim = kLevelDim[mapLevel];
			defs[i].slot = mapLevel;
		}
		say( QStringLiteral( "lod level: %1 forced on rings 1-%2 (terrain lod %3, sheets of %4 cells, object slot %5, the "
			"game's level %6); the band ring keeps its own" ).arg( LodPreview::mapLevelName( mapLevel ) )
			.arg( int( defs.size() ) - 1 ).arg( kLevelLod[mapLevel] ).arg( kLevelDim[mapLevel] ).arg( mapLevel ).arg( 4 << mapLevel ) );
	}
	for ( size_t i = 0; i < defs.size() && i < size_t( LodPreview::kRings ); i++ )	// lane LODLIVE1: the legend's distances
		g_ringStart[i] = float( ( i == 0 ? h : defs[i - 1].reach ) ) * kCell;
	g_ringCount = int( std::min( defs.size(), size_t( LodPreview::kRings ) ) );

	// the far field's own memory budget, default 2 GB
	const double budgetMB = std::max( 64, envInt( "WW_CELL_FARLOD_BUDGET_MB", 2048 ) );
	constexpr double kBytesPerVert = 1536.0;   // a BSTriShape vertex row in the document + its GL copy, measured order
	const qint64 maxVerts = qint64( budgetMB * 1024.0 * 1024.0 / kBytesPerVert );

	double ws0 = 0, pk0 = 0;
	memNow( ws0, pk0 );

	// the node every far shape hangs from: its name keeps it out of the scene bounds (glscene.cpp)
	const QModelIndex iFar = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
	nif->set<QString>( iFar, "Name", QStringLiteral( "FarLOD" ) );
	nif->set<quint32>( iFar, "Flags", 14 );
	nif->set<float>( iFar, "Scale", 1.0f );
	addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iFar ) );
	const int firstFarBlock = nif->getBlockNumber( iFar );

	// ---- the loaded LAND, for ring 0's inner edge (bilinear in a cell: exact along a cell edge)
	auto lands = std::make_shared<std::map<std::pair<int, int>, std::shared_ptr<EsmLand>>>();
	const EsmWorld * W = &world;
	auto innerZ = [lands, W, bx0, by0, bx1, by1]( float wx, float wy, float * z ) -> bool {
		const int lx = qBound( bx0, int( std::floor( wx / kCell ) ), bx1 );
		const int ly = qBound( by0, int( std::floor( wy / kCell ) ), by1 );
		auto key = std::make_pair( lx, ly );
		auto it = lands->find( key );
		if ( it == lands->end() ) {
			auto land = std::make_shared<EsmLand>();
			if ( !W->land( lx, ly, *land ) || !land->valid )
				land.reset();
			it = lands->emplace( key, land ).first;
		}
		if ( !it->second )
			return false;
		const EsmLand & Ld = *it->second;
		const float fx = qBound( 0.0f, ( wx - float( lx ) * kCell ) / 128.0f, 32.0f );
		const float fy = qBound( 0.0f, ( wy - float( ly ) * kCell ) / 128.0f, 32.0f );
		const int i0 = std::min( int( fx ), 31 ), j0 = std::min( int( fy ), 31 );
		const float tx = fx - float( i0 ), ty = fy - float( j0 );
		const float a = Ld.heights[j0][i0] * ( 1.0f - tx ) + Ld.heights[j0][i0 + 1] * tx;
		const float b = Ld.heights[j0 + 1][i0] * ( 1.0f - tx ) + Ld.heights[j0 + 1][i0 + 1] * tx;
		*z = a * ( 1.0f - ty ) + b * ty;
		return true;
	};

	// the LAND anywhere: the vanilla fill's seam (its clip lines stand on it)
	auto landZ = [lands, W]( float wx, float wy, float * z ) -> bool {
		const int lx = int( std::floor( wx / kCell ) ), ly = int( std::floor( wy / kCell ) );
		auto key = std::make_pair( lx, ly );
		auto it = lands->find( key );
		if ( it == lands->end() ) {
			auto land = std::make_shared<EsmLand>();
			if ( !W->land( lx, ly, *land ) || !land->valid )
				land.reset();
			it = lands->emplace( key, land ).first;
		}
		if ( !it->second )
			return false;
		const EsmLand & Ld = *it->second;
		const float fx = qBound( 0.0f, ( wx - float( lx ) * kCell ) / 128.0f, 32.0f );
		const float fy = qBound( 0.0f, ( wy - float( ly ) * kCell ) / 128.0f, 32.0f );
		const int i0 = std::min( int( fx ), 31 ), j0 = std::min( int( fy ), 31 );
		const float tx = fx - float( i0 ), ty = fy - float( j0 );
		const float a = Ld.heights[j0][i0] * ( 1.0f - tx ) + Ld.heights[j0][i0 + 1] * tx;
		const float b = Ld.heights[j0 + 1][i0] * ( 1.0f - tx ) + Ld.heights[j0 + 1][i0 + 1] * tx;
		*z = a * ( 1.0f - ty ) + b * ty;
		return true;
	};

	/* WW_CELL_FARLOD_OURS=x0,y0,x1,y1 cells: our files cover that rectangle only, the game's chunks the rest */
	int lim[4] = { 0, 0, -1, -1 };
	{
		const QStringList p = wwEnvStr( "WW_CELL_FARLOD_OURS" ).split( QLatin1Char( ',' ) );
		if ( p.size() == 4 )
			for ( int k = 0; k < 4; k++ )
				lim[k] = p[k].trimmed().toInt();
	}
	const bool haveLim = lim[2] >= lim[0] && lim[3] >= lim[1];

	/* ---- terrain rings, one call each: ring i's FOOTPRINT is what it was asked, what we built of it and the
	 * footprint inside; the next ring cuts the whole footprint, so ours and the game's chunks of one ring
	 * stand side by side and never under the next ring */
	std::vector<LodlFarRing> rings( defs.size() );
	std::vector<std::array<int, 4>> foot( defs.size() );
	std::vector<WwFarVanRing> van;
	/* No shift: the cell scene is in WORLD units (every welded shape carries Translation = origin). */
	const float shift[3] = { 0.0f, 0.0f, 0.0f };
	QString terr;
	bool terrOk = true;
	qint64 runVerts = 0;
	static const int kVanLevel[5] = { 4, 4, 8, 16, 32 };   // the game's authored level a ring's distance takes
	int fx0 = bx0, fy0 = by0, fx1 = bx1, fy1 = by1;
	for ( size_t i = 0; i < defs.size(); i++ ) {
		LodlFarRing & r = rings[i];
		r.lod = defs[i].lod;
		r.sheetDim = defs[i].sheetDim;
		r.x0 = cx - defs[i].reach;
		r.y0 = cy - defs[i].reach;
		r.x1 = cx + defs[i].reach;
		r.y1 = cy + defs[i].reach;
		r.cx0 = fx0;
		r.cy0 = fy0;
		r.cx1 = fx1;
		r.cy1 = fy1;
		r.cutGiven = true;
		r.nextLod = i + 1 < defs.size() ? defs[i + 1].lod : 0;
		if ( haveLim ) {
			r.lx0 = lim[0];
			r.ly0 = lim[1];
			r.lx1 = lim[2];
			r.ly1 = lim[3];
		}
		r.noCut = noCut && i == 0;
		r.exact = i == 0;	// ring 0 at the LAND's rate only as far as its reach
		r.snapInner = !noSnap;
		if ( i == 0 )
			r.innerZ = innerZ;
		r.prefix = QStringLiteral( "FarLOD terrain r%1" ).arg( int( i ) );
		if ( stream && i == 0 ) {	// lane CELLSTREAM1: uncut, a shape a cell, on the LAND edge for edge
			r.noCut = true;
			r.perCell = true;
			r.snapAll = true;
			r.innerZ = landZ;
		}
		// lane SEAMCLOUD1: cell-line walls on every ring a streamed cell can load over (ring 0 is on the LAND lattice)
		r.seamSkirt = stream && wwEnv( "WW_CELL_FARLOD_RED" ) != "noseam";
		if ( stream && !r.seamSkirt )
			r.notes << QStringLiteral( "far seam: RED noseam (no cell-line walls)" );
		if ( ours && terrOk ) {
			std::vector<LodlFarRing> one( 1, r );
			const qint64 left = maxVerts > 0 ? std::max<qint64>( 1, maxVerts - runVerts ) : 0;
			const int blocksBefore = nif->getBlockCount();
			if ( !nifAppendLodlFarRings( nif, iFar, lodlPath, shift, one, left, &terr ) ) {
				terrOk = false;
				say( QStringLiteral( "far lod: terrain REFUSED -- %1" ).arg( terr ) );
			} else {
				r = one[0];
				// lane FARDRAW1: ring 0's live ground (the Far ground row); lane VKFAR14: streamed opens too, uncut (cellfgcut.h)
				if ( i == 0 && CellFarGround::streamPrepares( stream != nullptr, r.built, noTerrainRed, wwEnv( "WW_CELL_FARGROUND_RED" ).constData() ) ) {
					QStringList fg;
					CellFarGround::prepare( nif, world, lodlPath, blocksBefore, nif->getBlockCount(),
						std::max( r.x0, r.ox0 ), std::max( r.y0, r.oy0 ), std::min( r.x1, r.ox1 ), std::min( r.y1, r.oy1 ),
						r.cx0, r.cy0, r.cx1, r.cy1, stream != nullptr, &fg );
					for ( const QString & l : fg )
						say( l );
				}
				if ( r.built )
					runVerts += r.verts;
				if ( stream && i == 0 ) {
					stream->handBlocks.insert( stream->handBlocks.end(), r.cellBlocks.begin(), r.cellBlocks.end() );
					stream->landBlocks = int( stream->handBlocks.size() );
				}
			}
		}
		int nx0 = std::min( r.x0, fx0 ), ny0 = std::min( r.y0, fy0 );
		int nx1 = std::max( r.x1, fx1 ), ny1 = std::max( r.y1, fy1 );
		if ( r.built ) {
			nx0 = std::min( nx0, r.ox0 );
			ny0 = std::min( ny0, r.oy0 );
			nx1 = std::max( nx1, r.ox1 );
			ny1 = std::max( ny1, r.oy1 );
		}
		WwFarVanRing v;
		v.level = mapLevel >= 0 && i > 0 ? 4 << mapLevel : kVanLevel[std::min( i, size_t( 4 ) )];	// lane LODLIVE1
		/* A ring we did not build is the game's: whole chunks of its level, as the game draws them. */
		if ( !r.built ) {
			const int L = v.level;
			auto fl = [L]( int a ) { return ( a >= 0 ? a / L : -( ( -a + L - 1 ) / L ) ) * L; };
			nx0 = fl( nx0 );
			ny0 = fl( ny0 );
			nx1 = fl( nx1 ) + L - 1;
			ny1 = fl( ny1 ) + L - 1;
		}
		v.x0 = nx0;
		v.y0 = ny0;
		v.x1 = nx1;
		v.y1 = ny1;
		v.cx0 = fx0;
		v.cy0 = fy0;
		v.cx1 = fx1;
		v.cy1 = fy1;
		if ( r.built ) {
			v.ux0 = r.ox0;
			v.uy0 = r.oy0;
			v.ux1 = r.ox1;
			v.uy1 = r.oy1;
		}
		v.noOursCut = vanBoth;
		v.noCut = noCut && i == 0;
		v.tag = QStringLiteral( "r%1" ).arg( int( i ) );
		van.push_back( v );
		foot[i] = { nx0, ny0, nx1, ny1 };
		fx0 = nx0;
		fy0 = ny0;
		fx1 = nx1;
		fy1 = ny1;
	}

	// ---- the game's chunks where ours are not (all of them for the Vanilla type)
	{
		/* lane LIVESET2: the far field's own estimate (our built rings' vertices, the vanilla triangles appended so far),
		 * never the working set: a live rebuild reuses freed pages and placed more chunks than a fresh open.
		 * WW_CELL_FARLOD_VANBUDGET_RED=1: the working set as before */
		WW_SWITCH_STATIC( bool, vanBudgetRed, wwEnvInt( "WW_CELL_FARLOD_VANBUDGET_RED" ) == 1 );
		auto overBudget = [ws0, budgetMB, &rings, &van, ours, red = vanBudgetRed]() {
			if ( red ) {
				double w = 0, p = 0;
				memNow( w, p );
				return w - ws0 > budgetMB;
			}
			double mb = 0.0;
			for ( size_t i = 0; ours && i < rings.size(); i++ )
				if ( rings[i].built )
					mb += double( rings[i].verts ) * kBytesPerVert / ( 1024.0 * 1024.0 );
			/* lane FIX1101A lodch r2 (LATE ITEM 23): the chunks' arrays beside the document are charged at the arrays'
			 * rate, the rows left at 2.4 KB a triangle (cellfarvanilla.h wwFarVanChargeMB, unit tests/vanbudget) */
			for ( const WwFarVanRing & v : van )
				mb += wwFarVanChargeMB( v.terrainTris + v.objectTris + v.skirtTris, v.sideTerrainTris + v.sideObjectTris );
			return mb > budgetMB;
		};
		QString verr;
		if ( !wwFarVanAppend( nif, iFar, ws, shift, van, landZ, overBudget, &verr ) )
			say( QStringLiteral( "far lod: vanilla REFUSED -- %1" ).arg( verr ) );
		WwWaterRecord vdef;
		const bool haveVdef = world.defaultWaterType() != 0 && world.waterRecord( world.defaultWaterType(), vdef );
		/* lane PERFLOAD1 P3: the game's .btr water shapes carry no WATR form, and the Commonwealth has no default
		 * water ("endless sea: NONE"), so none was drawn as the cell's water: they kept the flat stand-in shader.
		 * Each takes the water its chunk's cells use (the most cells with a readable record), the worldspace's
		 * default only where no cell of the chunk names one. Red vanwaterdef: the default only. */
		QHash<QString, int> vanStemRec;	// chunk stem -> index in vanRecs, -1 none
		QVector<WwWaterRecord> vanRecs;
		qint64 vwOwn = 0, vwDef = 0, vwNone = 0;
		auto vanWaterRec = [&]( int b ) -> const WwWaterRecord * {
			if ( !vanWaterRed ) {
				const QStringList nm = nif->get<QString>( nif->getBlockIndex( b ), "Name" ).split( QLatin1Char( ' ' ) );
				const QString stem = nm.size() > 4 ? nm.at( 4 ) : QString();
				auto it = vanStemRec.find( stem );
				if ( it == vanStemRec.end() ) {
					int at = -1;
					const QStringList p = stem.split( QLatin1Char( '.' ) );
					bool ok1 = false, ok2 = false, ok3 = false;
					const int lv = p.size() >= 4 ? p.at( p.size() - 3 ).toInt( &ok1 ) : 0;
					const int x0 = p.size() >= 4 ? p.at( p.size() - 2 ).toInt( &ok2 ) : 0;
					const int y0 = p.size() >= 4 ? p.at( p.size() - 1 ).toInt( &ok3 ) : 0;
					if ( ok1 && ok2 && ok3 && lv > 0 && lv <= 64 ) {
						QHash<quint32, int> n;
						for ( int y = y0; y < y0 + lv; y++ )
							for ( int x = x0; x < x0 + lv; x++ ) {
								float h = 0.0f;
								quint32 form = 0;
								if ( world.cellWater( x, y, h, &form ) && form != 0 )
									n[form]++;
							}
						quint32 best = 0;
						int bestN = 0;
						for ( auto f = n.cbegin(); f != n.cend(); ++f )
							if ( f.value() > bestN || ( f.value() == bestN && f.key() < best ) ) {
								WwWaterRecord r;
								if ( world.waterRecord( f.key(), r ) ) {
									best = f.key();
									bestN = f.value();
								}
							}
						WwWaterRecord r;
						if ( best != 0 && world.waterRecord( best, r ) ) {
							vanRecs << r;
							at = vanRecs.size() - 1;
						}
					}
					it = vanStemRec.insert( stem, at );
				}
				if ( it.value() >= 0 ) {
					vwOwn++;
					return &vanRecs.at( it.value() );
				}
			}
			if ( haveVdef ) {
				vwDef++;
				return &vdef;
			}
			vwNone++;
			return nullptr;
		};
		qint64 sOurs = 0, sVan = 0, sNone = 0, sBoth = 0;
		for ( size_t i = 0; i < van.size(); i++ ) {
			const WwFarVanRing & v = van[i];
			int wReg = 0;
			for ( int b : v.waterBlocks )
				if ( const WwWaterRecord * rec = vanWaterRec( b ) ) {
					wwCellWaterShape( nif, b, *rec );
					wReg++;
				}
			say( QStringLiteral( "far lod: source ring %1 level %2 type %3 cells %4: chunks ours %5, vanilla %6, none %7, both %8" )
				.arg( int( i ) ).arg( v.level ).arg( typeName )
				.arg( QStringLiteral( "%1,%2..%3,%4" ).arg( v.x0 ).arg( v.y0 ).arg( v.x1 ).arg( v.y1 ) )
				.arg( v.chunksOurs ).arg( v.chunksVanilla ).arg( v.chunksNone ).arg( v.chunksBoth )
				+ QStringLiteral( " -- vanilla %1 shapes, %2 terrain tris (%3 from clips), %4 object tris, %5 dropped, "
					"%6 seam vertices to the LAND (max step %7), %8 water shapes (%9 as the cell's water)" )
					.arg( v.shapes ).arg( v.terrainTris ).arg( v.clipTris ).arg( v.objectTris ).arg( v.droppedTris )
					.arg( v.snapped ).arg( v.snapMax, 0, 'f', 1 ).arg( int( v.waterBlocks.size() ) ).arg( wReg )
					+ QStringLiteral( ", %1 land shaders LOD landscape -> default, %2 skirt tris on the clip lines" ).arg( v.landRetyped ).arg( v.skirtTris )
					// lane PERFLOAD1 P9: the water skirt and the gaps the 16-bit cap leaves
					+ QStringLiteral( ", %1 water skirt tris%2, %3 skirt edges and %4 clip pieces over the 16-bit cap" )
						.arg( v.waterSkirtTris ).arg( wwEnvInt( "WW_CELL_FARLOD_SKIRT_RED" ) == 1 ? QStringLiteral( " (RED: unskirted)" ) : QString() )
						.arg( v.skirtCapped ).arg( v.clipCapped )
					+ QStringLiteral( ", arrays beside the document: %1 terrain + %2 object tris%3" ).arg( v.sideTerrainTris )
						.arg( v.sideObjectTris ).arg( wwEnv( "WW_CELL_FARLOD_RED" ) == "vanrows"
							? QStringLiteral( " (RED vanrows: document rows)" ) : QString() )
				+ ( v.btoSwayShapes < 0 ? QString() : QStringLiteral( ", bto sway: %1 trees in %2 shapes (%3 skipped: shared shader)" )
					.arg( v.btoSwayTrees ).arg( v.btoSwayShapes ).arg( v.btoSwayShared ) )
				+ ( v.notes.isEmpty() ? QString() : QStringLiteral( " -- " ) + v.notes.join( QLatin1String( "; " ) ) ) );
			sOurs += v.chunksOurs;
			sVan += v.chunksVanilla;
			sNone += v.chunksNone;
			sBoth += v.chunksBoth;
		}
		if ( vwOwn + vwDef + vwNone > 0 )
			say( QStringLiteral( "far lod: the game's water shapes: %1 take their chunk's own WATR, %2 the worldspace default, "
				"%3 none (not drawn as water)%4" ).arg( vwOwn ).arg( vwDef ).arg( vwNone )
				.arg( vanWaterRed ? QStringLiteral( " (RED vanwaterdef)" ) : QString() ) );
		say( QStringLiteral( "far lod: source total type %1: chunks ours %2, vanilla %3, none %4, both %5%6" )
			.arg( typeName ).arg( sOurs ).arg( sVan ).arg( sNone ).arg( sBoth )
			.arg( haveLim ? QStringLiteral( " (ours limited to %1,%2..%3,%4, WW_CELL_FARLOD_OURS)" )
				.arg( lim[0] ).arg( lim[1] ).arg( lim[2] ).arg( lim[3] ) : QString() )
			+ ( vanBoth ? QStringLiteral( " (RED vanboth: the game's drawn over ours)" ) : QString() ) );
	}

	qint64 tVerts = 0, tTris = 0, tCut = 0, tShapes = 0, tEst = 0;
	for ( size_t i = 0; ours && i < rings.size(); i++ ) {
		const LodlFarRing & r = rings[i];
		say( QStringLiteral( "far lod: ring %1 lod %2 (%3 a cell) %4 cells %5,%6..%7,%8: %9" )
			.arg( int( i ) ).arg( r.lod ).arg( r.n ).arg( r.built ? QStringLiteral( "built" ) : QStringLiteral( "NOT BUILT" ) )
			.arg( r.ox0 ).arg( r.oy0 ).arg( r.ox1 ).arg( r.oy1 )
			.arg( QStringLiteral( "%1 shapes, %2 verts (est %3), %4 tris, %5 cut tris, sheet %6 x%7 tiles%8" )
				.arg( r.shapes ).arg( r.verts ).arg( r.estVerts ).arg( r.tris ).arg( r.cutTris )
				.arg( r.sheetFile.isEmpty() ? QStringLiteral( "none" ) : r.sheetFile ).arg( r.sheetTiles )
				.arg( QStringLiteral( ", %1 skirt tris (%2 edges over the 16-bit cap)%3" ).arg( r.skirtTris ).arg( r.skirtCapped )
					.arg( wwEnvInt( "WW_CELL_FARLOD_SKIRT_RED" ) == 1 ? QStringLiteral( " (RED: unskirted)" ) : QString() )
					+ ( r.notes.isEmpty() ? QString() : QStringLiteral( " -- " ) + r.notes.join( QLatin1String( "; " ) ) ) ) ) );
		if ( r.built )	// lane LODLIVE1: which texture each chunk of the ring samples
			say( QStringLiteral( "far lod: ground texture ring %1: %2 distinct baked colour tiles for %3 chunks (%4 .. %5)%6" )
				.arg( int( i ) ).arg( r.sheetNames.size() ).arg( r.sheetTiles )
				.arg( r.sheetNames.isEmpty() ? QStringLiteral( "none" ) : r.sheetNames.first() )
				.arg( r.sheetNames.isEmpty() ? QStringLiteral( "none" ) : r.sheetNames.last() )
				.arg( qgetenv( "WW_LANDSPEC_RED" ).trimmed() == "farnoise"
					? QStringLiteral( "; x noise.dds + detail normals (RED farnoise)" )
					: QStringLiteral( "; drawn alone, no world-tiled noise.dds or detail normals" ) ) );
		if ( r.built ) {
			tVerts += r.verts;
			tTris += r.tris;
			tCut += r.cutTris;
			tShapes += r.shapes;
			tEst += r.estVerts;
		}
	}
	if ( ours && !rings.empty() ) {
		const LodlFarRing & r0 = rings[0];
		say( QStringLiteral( "far lod: seam before max %1 mean %2, after max %3 mean %4 (%5 samples, snap %6)" )
			.arg( r0.seamBeforeMax, 0, 'f', 2 ).arg( r0.seamBeforeMean, 0, 'f', 2 )
			.arg( r0.seamAfterMax, 0, 'f', 2 ).arg( r0.seamAfterMean, 0, 'f', 2 )
			.arg( r0.seamSamples ).arg( noSnap ? QStringLiteral( "off (RED nosnap)" ) : QStringLiteral( "on" ) ) );
	}

	/* ---- the far WATER: the .lodl's water bodies over each built ring (the ring inside left dry), each shape
	 * registered with its WATR record so the cell's water program draws it. */
	qint64 wQuads = 0, wShapes = 0, wRegistered = 0;
	QSet<quint16> wBodies;
	if ( noWater ) {
		say( QStringLiteral( "far lod: water NONE (RED nowater)" ) );
	} else if ( ours && terrOk ) {
		static const int kWaterTexels[5] = { 8, 4, 2, 2, 1 };
		std::vector<LodlFarWater> wr;
		int hx0 = bx0, hy0 = by0, hx1 = bx1, hy1 = by1;
		for ( size_t i = 0; i < rings.size(); i++ ) {
			const LodlFarRing & r = rings[i];
			if ( !r.built ) {
				hx0 = foot[i][0];
				hy0 = foot[i][1];
				hx1 = foot[i][2];
				hy1 = foot[i][3];
				continue;
			}
			LodlFarWater w;
			w.x0 = r.ox0;
			w.y0 = r.oy0;
			w.x1 = r.ox1;
			w.y1 = r.oy1;
			w.cx0 = hx0;
			w.cy0 = hy0;
			w.cx1 = hx1;
			w.cy1 = hy1;
			w.noCut = waterCut && i == 0;
			if ( stream && i == 0 ) {	// lane CELLSTREAM1: uncut, split at cell edges
				w.noCut = true;
				w.perCell = true;
			}
			w.texels = kWaterTexels[std::min( i, size_t( 4 ) )];
			w.gridLaw = waterGrid;
			wr.push_back( w );
			hx0 = foot[i][0];
			hy0 = foot[i][1];
			hx1 = foot[i][2];
			hy1 = foot[i][3];
		}
		QString werr;
		const bool water0 = !rings.empty() && rings[0].built;
		if ( !nifAppendLodlFarWater( nif, iFar, lodlPath, shift, wr, &werr ) ) {
			say( QStringLiteral( "far lod: water NONE -- %1" ).arg( werr ) );
		} else {
			if ( stream && water0 && !wr.empty() )
				stream->handBlocks.insert( stream->handBlocks.end(), wr[0].cellBlocks.begin(), wr[0].cellBlocks.end() );
			WwWaterRecord def;
			const bool haveDef = world.defaultWaterType() != 0 && world.waterRecord( world.defaultWaterType(), def );
			QHash<quint32, int> recOk;   // 1 its own record, 0 the default's, -1 none
			QHash<quint32, WwWaterRecord> recs;
			for ( size_t i = 0; i < wr.size(); i++ ) {
				const LodlFarWater & w = wr[i];
				for ( const auto & [block, form] : w.blocks ) {
					if ( !recOk.contains( form ) ) {
						WwWaterRecord rec;
						if ( form != 0 && world.waterRecord( form, rec ) ) {
							recs.insert( form, rec );
							recOk.insert( form, 1 );
						} else {
							recOk.insert( form, haveDef ? 0 : -1 );
						}
					}
					const int how = recOk.value( form );
					if ( how < 0 )
						continue;
					wwCellWaterShape( nif, block, how > 0 ? recs.value( form ) : def, !waterGrid );	// lane SHORE2: dry mask
					wRegistered++;
				}
				say( QStringLiteral( "far lod: water ring %1 (%2 a cell) cells %3,%4..%5,%6: %7 quads, %8 shapes, %9" )
					.arg( int( i ) ).arg( w.rate ).arg( w.x0 ).arg( w.y0 ).arg( w.x1 ).arg( w.y1 ).arg( w.quads ).arg( w.shapes )
					.arg( QStringLiteral( "%1 bodies, %2 wet texels, %3 grown onto the shore, cut %4,%5..%6,%7%8" )
						.arg( w.bodies.size() ).arg( w.wetTexels ).arg( w.grownTexels )
						.arg( w.cx0 ).arg( w.cy0 ).arg( w.cx1 ).arg( w.cy1 )
						.arg( ( w.noCut ? QStringLiteral( " (RED watercut: not cut)" ) : QString() )
							+ ( w.gridLaw ? QStringLiteral( ", shore law OFF (texel grid)" )
								: QStringLiteral( ", shore law: %1 coast texels per sample" ).arg( w.splitTexels ) ) ) ) );
				wQuads += w.quads;
				wShapes += w.shapes;
				wBodies.unite( w.bodies );
			}
			int own = 0, viaDef = 0, none = 0;
			for ( auto it = recOk.cbegin(); it != recOk.cend(); ++it )
				( it.value() > 0 ? own : it.value() == 0 ? viaDef : none )++;
			say( QStringLiteral( "far lod: water %1 quads, %2 shapes (%3 drawn as the cell's water), %4 bodies, "
				"%5 WATR forms: %6 their own record, %7 the worldspace default, %8 none" )
				.arg( wQuads ).arg( wShapes ).arg( wRegistered ).arg( wBodies.size() )
				.arg( recOk.size() ).arg( own ).arg( viaDef ).arg( none ) );
			/* MODULES1 R6-2: the sea's record is the worldspace's own default, else its parent's (a child
			 * worldspace without a NAM2 had no endless sea: the water ended at the bake's box). */
			WwWaterRecord sea = def;
			bool haveSea = haveDef
				|| ( world.seaWaterType() != 0 && world.waterRecord( world.seaWaterType(), sea ) );
			/* lane SKYSEA1: the sheet draws with the record the baked sea draws with (its body's WATR), so both sides
			 * of the seam shade alike; red WW_ENDLESS_SEA_RED=worldrec keeps the worldspace default. */
			const quint32 seaForm = wwEndlessSeaBodyForm( lodlPath );
			QString seaRecSaid = QStringLiteral( "; sheet record: the worldspace default (sea body form %1)" )
				.arg( seaForm, 8, 16, QChar( '0' ) );
			if ( seaForm != 0 && recOk.value( seaForm, -1 ) > 0 ) {
				sea = recs.value( seaForm );
				haveSea = true;
				seaRecSaid = QStringLiteral( "; sheet record: the sea body's own %1 (as the baked sea; lane SKYSEA1)" )
					.arg( seaForm, 8, 16, QChar( '0' ) );
			}
			// lane STREAMGN1: the far water rings' footprint (union of the rings), where the sheet starts
			int drawn[4] = { 0, 0, -1, -1 };
			for ( const LodlFarWater & w : wr ) {
				if ( w.x1 < w.x0 || w.y1 < w.y0 )
					continue;
				const bool first = drawn[2] < drawn[0];
				drawn[0] = first ? w.x0 : std::min( drawn[0], w.x0 );
				drawn[1] = first ? w.y0 : std::min( drawn[1], w.y0 );
				drawn[2] = first ? w.x1 : std::max( drawn[2], w.x1 );
				drawn[3] = first ? w.y1 : std::max( drawn[3], w.y1 );
			}
			if ( haveSea )	// lane FARSEA1: the endless sea past the bake, at the worldspace's sea level
				say( wwEndlessSeaAppend( nif, iFar, sea, world.defaultWaterHeight(), lodlPath, drawn )
					+ QStringLiteral( "; sea record %1 from %2" ).arg( world.seaWaterType(), 8, 16, QChar( '0' ) )
						.arg( haveDef ? QStringLiteral( "the worldspace's own default" ) : world.seaWaterFrom() )
					+ seaRecSaid );
			else
				say( QStringLiteral( "endless sea: NONE (no default water in the worldspace or its parents%1)" )
					.arg( wwEnvIsSet( "WW_CELL_PARENTWATER_RED" ) ? QStringLiteral( "; WW_CELL_PARENTWATER_RED" ) : QString() ) );
		}
	}

	/* Double ground, read back from the document: far terrain (and water) triangles whose center lies over
	 * the loaded block. 0 means the cut works. Wave 303: gated behind WW_CELL_FARLOD_CRACK_AUDIT=1 so normal
	 * cell loads do not pay for an unconditional CPU software rasterization of every far-terrain triangle. */
	qint64 doubleGround = 0, readTris = 0, waterOver = 0, waterTris = 0, vanOver = 0, vanTris = 0;
	QMap<QString, QString> vanWhere;   // the shapes a vanilla-over-ours count comes from, with their centres' box
	QHash<QString, std::array<float, 5>> vanBox;
	if ( wwEnvIsSet( "WW_CELL_FARLOD_CRACK_AUDIT" ) ) {
		// where OUR terrain draws, ring by ring: our built rect minus the footprint inside
		auto oursDraws = [&]( float x, float y ) {
			for ( size_t j = 0; j < rings.size(); j++ ) {
				const LodlFarRing & r = rings[j];
				if ( !r.built )
					continue;
				const bool inO = x > float( r.ox0 ) * kCell && x < float( r.ox1 + 1 ) * kCell
					&& y > float( r.oy0 ) * kCell && y < float( r.oy1 + 1 ) * kCell;
				const int p0 = j ? foot[j - 1][0] : bx0, q0 = j ? foot[j - 1][1] : by0;
				const int p1 = j ? foot[j - 1][2] : bx1, q1 = j ? foot[j - 1][3] : by1;
				const bool inP = x > float( p0 ) * kCell && x < float( p1 + 1 ) * kCell
					&& y > float( q0 ) * kCell && y < float( q1 + 1 ) * kCell;
				if ( inO && !inP )
					return true;
			}
			return false;
		};
		const float wx0 = float( bx0 ) * kCell, wy0 = float( by0 ) * kCell;
		const float wx1 = float( bx1 + 1 ) * kCell, wy1 = float( by1 + 1 ) * kCell;
		/* Plan cracks: an 8-unit grid over the block grown by one cell; each far terrain triangle marks the
		 * points it covers from above. A bare point is a crack. */
		const float gs = 8.0f, gx0 = wx0 - kCell, gy0 = wy0 - kCell;
		const int gw = int( ( wx1 - wx0 + 2.0f * kCell ) / gs ), gh = int( ( wy1 - wy0 + 2.0f * kCell ) / gs );
		std::vector<quint8> cover( size_t( gw ) * size_t( gh ), 0 );
		/* and finer along every cell line (chunk seams and clip lines lie on them) */
		const float seamOff[6] = { -3.0f, -1.0f, -0.25f, 0.25f, 1.0f, 3.0f };
		const int nLx = int( ( wx1 - wx0 ) / kCell ) + 3, nLy = int( ( wy1 - wy0 ) / kCell ) + 3;
		const int alongX = int( ( wy1 - wy0 + 2.0f * kCell ) / 2.0f ), alongY = int( ( wx1 - wx0 + 2.0f * kCell ) / 2.0f );
		std::vector<quint8> seamX( size_t( nLx ) * 6 * size_t( alongX ), 0 ), seamY( size_t( nLy ) * 6 * size_t( alongY ), 0 );
		auto planMark = [&]( const Vector3 & a, const Vector3 & b2, const Vector3 & c2 ) {
			const float area = ( b2[0] - a[0] ) * ( c2[1] - a[1] ) - ( c2[0] - a[0] ) * ( b2[1] - a[1] );
			if ( std::fabs( area ) < 1e-3f )
				return;
			{
				const float sg0 = area > 0.0f ? 1.0f : -1.0f, tol0 = -1e-3f * std::fabs( area );
				auto inTri = [&]( float x, float y ) {
					const float e0 = sg0 * ( ( b2[0] - a[0] ) * ( y - a[1] ) - ( x - a[0] ) * ( b2[1] - a[1] ) );
					const float e1 = sg0 * ( ( c2[0] - b2[0] ) * ( y - b2[1] ) - ( x - b2[0] ) * ( c2[1] - b2[1] ) );
					const float e2 = sg0 * ( ( a[0] - c2[0] ) * ( y - c2[1] ) - ( x - c2[0] ) * ( a[1] - c2[1] ) );
					return e0 >= tol0 && e1 >= tol0 && e2 >= tol0;
				};
				const float mnx = std::min( { a[0], b2[0], c2[0] } ), mxx = std::max( { a[0], b2[0], c2[0] } );
				const float mny = std::min( { a[1], b2[1], c2[1] } ), mxy = std::max( { a[1], b2[1], c2[1] } );
				for ( int l = 0; l < nLx; l++ ) {
					const float lx = gx0 + float( l ) * kCell;
					if ( lx < mnx - 4.0f || lx > mxx + 4.0f )
						continue;
					const int k0 = std::max( 0, int( ( mny - gy0 ) / 2.0f ) - 1 ), k1 = std::min( alongX - 1, int( ( mxy - gy0 ) / 2.0f ) + 1 );
					for ( int o = 0; o < 6; o++ )
						for ( int k = k0; k <= k1; k++ )
							if ( inTri( lx + seamOff[o], gy0 + ( float( k ) + 0.5f ) * 2.0f ) )
								seamX[( size_t( l ) * 6 + size_t( o ) ) * size_t( alongX ) + size_t( k )] = 1;
				}
				for ( int l = 0; l < nLy; l++ ) {
					const float ly = gy0 + float( l ) * kCell;
					if ( ly < mny - 4.0f || ly > mxy + 4.0f )
						continue;
					const int k0 = std::max( 0, int( ( mnx - gx0 ) / 2.0f ) - 1 ), k1 = std::min( alongY - 1, int( ( mxx - gx0 ) / 2.0f ) + 1 );
					for ( int o = 0; o < 6; o++ )
						for ( int k = k0; k <= k1; k++ )
							if ( inTri( gx0 + ( float( k ) + 0.5f ) * 2.0f, ly + seamOff[o] ) )
								seamY[( size_t( l ) * 6 + size_t( o ) ) * size_t( alongY ) + size_t( k )] = 1;
				}
			}
			const int i0 = std::max( 0, int( std::floor( ( std::min( { a[0], b2[0], c2[0] } ) - gx0 ) / gs - 0.5f ) ) );
			const int i1 = std::min( gw - 1, int( std::ceil( ( std::max( { a[0], b2[0], c2[0] } ) - gx0 ) / gs - 0.5f ) ) );
			const int j0 = std::max( 0, int( std::floor( ( std::min( { a[1], b2[1], c2[1] } ) - gy0 ) / gs - 0.5f ) ) );
			const int j1 = std::min( gh - 1, int( std::ceil( ( std::max( { a[1], b2[1], c2[1] } ) - gy0 ) / gs - 0.5f ) ) );
			const float sg = area > 0.0f ? 1.0f : -1.0f, tol = -1e-3f * std::fabs( area );
			for ( int j = j0; j <= j1; j++ )
				for ( int i = i0; i <= i1; i++ ) {
					const float x = gx0 + ( float( i ) + 0.5f ) * gs, y = gy0 + ( float( j ) + 0.5f ) * gs;
					const float e0 = sg * ( ( b2[0] - a[0] ) * ( y - a[1] ) - ( x - a[0] ) * ( b2[1] - a[1] ) );
					const float e1 = sg * ( ( c2[0] - b2[0] ) * ( y - b2[1] ) - ( x - b2[0] ) * ( c2[1] - b2[1] ) );
					const float e2 = sg * ( ( a[0] - c2[0] ) * ( y - c2[1] ) - ( x - c2[0] ) * ( a[1] - c2[1] ) );
					if ( e0 >= tol && e1 >= tol && e2 >= tol )
						cover[size_t( j ) * size_t( gw ) + size_t( i )] = 1;
				}
		};
		for ( int b = firstFarBlock + 1; b < nif->getBlockCount(); b++ ) {
			const QModelIndex iB = nif->getBlockIndex( b );
			if ( !nif->blockInherits( iB, "BSTriShape" ) )
				continue;
			const QString bn = nif->get<QString>( iB, "Name" );
			const bool isWater = bn.startsWith( QLatin1String( "FarLOD water" ) );
			if ( nif->get<quint32>( iB, "Flags" ) & 1u )
				continue;   // hidden (a game chunk's shape dropped whole)
			// the game's chunks keep their own vertex layout (half precision is possible)
			const bool fullPrec = ( ( nif->get<BSVertexDesc>( iB, "Vertex Desc" ).Value() >> 44 ) & VF_FULLPREC ) != 0;
			if ( !isWater && !bn.startsWith( QLatin1String( "FarLOD terrain" ) ) )
				continue;
			const Transform xf( nif, iB );   // FarLOD's own transform is the identity
			const bool isVan = bn.startsWith( QLatin1String( "FarLOD terrain v " ) );
			/* lane FIX1101A lodch r2: the game's land waits beside the document (cellmesh.h); asking for its rows by
			 * name would write them back, so the arrays are read where they wait */
			QVector<Triangle> tris;
			int nv = 0;
			std::vector<Vector3> p;
			if ( const QSharedPointer<CellMesh> cm = cellMeshFor( nif, iB ) ) {
				if ( cm->inst )
					continue;
				tris = cm->triangles;
				nv = int( cm->verts.size() );
				p.assign( cm->verts.cbegin(), cm->verts.cend() );
			} else {
				const QModelIndex iVD = nif->getIndex( iB, "Vertex Data" );
				const QModelIndex iTri = nif->getIndex( iB, "Triangles" );
				if ( !iVD.isValid() || !iTri.isValid() )
					continue;
				tris = nif->getArray<Triangle>( iTri );
				nv = nif->rowCount( iVD );
				p.resize( size_t( std::max( nv, 0 ) ) );
				for ( int v = 0; v < nv; v++ )
					p[size_t( v )] = fullPrec ? nif->get<Vector3>( nif->index( v, 0, iVD ), "Vertex" )
						: Vector3( nif->get<HalfVector3>( nif->index( v, 0, iVD ), "Vertex" ) );
			}
			for ( const Triangle & tr : tris ) {
				if ( tr.v1() >= nv || tr.v2() >= nv || tr.v3() >= nv )
					continue;
				( isWater ? waterTris : readTris )++;
				const Vector3 c = xf * ( ( p[tr.v1()] + p[tr.v2()] + p[tr.v3()] ) / 3.0f );   // world units (no shift)
				if ( !isWater )
					planMark( xf * p[tr.v1()], xf * p[tr.v2()], xf * p[tr.v3()] );
				if ( c[0] > wx0 && c[0] < wx1 && c[1] > wy0 && c[1] < wy1 )
					( isWater ? waterOver : doubleGround )++;
				if ( isVan ) {
					vanTris++;
					if ( oursDraws( c[0], c[1] ) ) {
						vanOver++;
						if ( vanWhere.contains( bn ) || vanWhere.size() < 6 ) {
							std::array<float, 5> & e = vanBox[bn];
							if ( e[4] == 0.0f )
								e = { c[0], c[1], c[0], c[1], 0.0f };
							e[0] = std::min( e[0], c[0] );
							e[1] = std::min( e[1], c[1] );
							e[2] = std::max( e[2], c[0] );
							e[3] = std::max( e[3], c[1] );
							e[4] += 1.0f;
							vanWhere.insert( bn, QStringLiteral( "%1 x%2 centres in cells %3,%4..%5,%6" ).arg( bn ).arg( double( e[4] ), 0, 'f', 0 )
								.arg( double( e[0] / kCell ), 0, 'f', 3 ).arg( double( e[1] / kCell ), 0, 'f', 3 )
								.arg( double( e[2] / kCell ), 0, 'f', 3 ).arg( double( e[3] / kCell ), 0, 'f', 3 ) );
						}
					}
				}
			}
		}
		qint64 bare = 0, pts = 0;
		QStringList bareAt;
		for ( int j = 0; j < gh; j++ )
			for ( int i = 0; i < gw; i++ ) {
				const float x = gx0 + ( float( i ) + 0.5f ) * gs, y = gy0 + ( float( j ) + 0.5f ) * gs;
				if ( x > wx0 && x < wx1 && y > wy0 && y < wy1 )
					continue;   // the loaded block draws its own LAND
				pts++;
				if ( cover[size_t( j ) * size_t( gw ) + size_t( i )] )
					continue;
				bare++;
				if ( bareAt.size() < 8 )
					bareAt << QStringLiteral( "(%1,%2)" ).arg( double( x / kCell ), 0, 'f', 4 ).arg( double( y / kCell ), 0, 'f', 4 );
			}
		auto inBlock = [&]( float x, float y ) { return x > wx0 && x < wx1 && y > wy0 && y < wy1; };
		auto bareSeam = [&]( float x, float y ) {
			bare++;
			if ( bareAt.size() < 8 )
				bareAt << QStringLiteral( "(%1,%2)" ).arg( double( x / kCell ), 0, 'f', 5 ).arg( double( y / kCell ), 0, 'f', 5 );
		};
		for ( int l = 0; l < nLx; l++ )
			for ( int o = 0; o < 6; o++ )
				for ( int k = 0; k < alongX; k++ ) {
					const float x = gx0 + float( l ) * kCell + seamOff[o], y = gy0 + ( float( k ) + 0.5f ) * 2.0f;
					if ( inBlock( x, y ) || x < gx0 || x > gx0 + float( gw ) * gs )
						continue;
					pts++;
					if ( !seamX[( size_t( l ) * 6 + size_t( o ) ) * size_t( alongX ) + size_t( k )] )
						bareSeam( x, y );
				}
		for ( int l = 0; l < nLy; l++ )
			for ( int o = 0; o < 6; o++ )
				for ( int k = 0; k < alongY; k++ ) {
					const float x = gx0 + ( float( k ) + 0.5f ) * 2.0f, y = gy0 + float( l ) * kCell + seamOff[o];
					if ( inBlock( x, y ) || y < gy0 || y > gy0 + float( gh ) * gs )
						continue;
					pts++;
					if ( !seamY[( size_t( l ) * 6 + size_t( o ) ) * size_t( alongY ) + size_t( k )] )
						bareSeam( x, y );
				}
		say( QStringLiteral( "far lod: plan cracks %1 of %2 grid points within a cell of the block (8 units, and 0.25-3 units either side of each cell line; far terrain seen from above)%3" )
			.arg( bare ).arg( pts ).arg( bareAt.isEmpty() ? QString() : QStringLiteral( "; at cells %1" ).arg( bareAt.join( QLatin1Char( ' ' ) ) ) ) );
	}
	say( QStringLiteral( "far lod: double ground %1 of %2 far terrain triangles over the loaded block %3,%4..%5,%6%7" )
		.arg( doubleGround ).arg( readTris ).arg( bx0 ).arg( by0 ).arg( bx1 ).arg( by1 )
		.arg( noCut ? QStringLiteral( " (RED nocut)" ) : QString() ) );
	say( QStringLiteral( "far lod: water over block %1 of %2 far water triangles%3" ).arg( waterOver ).arg( waterTris )
		.arg( waterCut ? QStringLiteral( " (RED watercut)" ) : QString() ) );
	say( QStringLiteral( "far lod: vanilla over ours %1 of %2 vanilla terrain triangles%3%4" ).arg( vanOver ).arg( vanTris )
		.arg( vanBoth ? QStringLiteral( " (RED vanboth)" ) : QString() )
		.arg( vanWhere.isEmpty() ? QString() : QStringLiteral( "; from %1" ).arg( QStringList( vanWhere.values() ).join( QStringLiteral( ", " ) ) ) ) );

	double ws1 = 0, pk1 = 0;
	memNow( ws1, pk1 );
	say( QStringLiteral( "far lod: terrain %1 shapes, %2 verts, %3 tris, %4 cut tris; memory est %5 MB, "
		"working set %6 -> %7 MB" ).arg( tShapes ).arg( tVerts ).arg( tTris ).arg( tCut )
		.arg( double( tEst ) * kBytesPerVert / ( 1024.0 * 1024.0 ), 0, 'f', 0 )
		.arg( ws0, 0, 'f', 0 ).arg( ws1, 0, 'f', 0 ) );

	// ---- the tree cards: the chunk manifests (dim 8) around the block, out to the tree distance
	const QFileInfo li( lodlPath );
	const float ctrX = origin[0], ctrY = origin[1];
	QSet<quint32> cardRefs;
	int cards = 0;
	// lane PERFLOAD1 P1: every far tree whose form the bake photographed draws as its octahedral impostor
	const bool treeMeshRed = red == "treemesh";	// red: the rings draw every tree as its mesh (before 11-10)
	QHash<quint32, int> treeLayer;
	QVector<LodiTreeCard> treeCardsOut;
	QHash<quint32, qint64> treeMeshForms;
	if ( ours && noCardsRed )
		say( QStringLiteral( "far lod: cards OFF (red nocards)" ) );
	if ( ours && !noCardsRed ) {
		const int R = cellsTo( treeDist > 0.0f ? treeDist : dMax ) + 1;
		const int dim = 8;
		QStringList chunks;
		for ( int y = floorDiv( cy - R, dim ) * dim; y <= cy + R; y += dim )
			for ( int x = floorDiv( cx - R, dim ) * dim; x <= cx + R; x += dim ) {
				const QString base = li.absoluteDir().filePath(
					QStringLiteral( "%1.%2.%3.%4.BTO" ).arg( ws ).arg( dim ).arg( x ).arg( y ) );
				if ( QFileInfo::exists( base + QStringLiteral( ".manifest.txt" ) ) )
					chunks << base;
			}
		QStringList cn;
		QVector<QRect> oursRings;	// lane PERFLOAD1 P3: the rings we built, when our files are limited
		for ( const LodlFarRing & r : rings )
			if ( r.built && r.ox1 >= r.ox0 && r.oy1 >= r.oy0 )
				oursRings << QRect( QPoint( r.ox0, r.oy0 ), QPoint( r.ox1, r.oy1 ) );
		cards = ImpostorChunk::armCellFar( nif, chunks, shift, ctrX, ctrY, treeDist, ox0, oy0, ox1, oy1,
			&cardRefs, &cn, haveLim && !cardsLimRed ? &oursRings : nullptr );
		for ( const QString & c : cn )
			say( c.startsWith( QLatin1String( "far lod:" ) ) ? c : QStringLiteral( "far lod: cards: " ) + c );
		if ( treeMeshRed ) {
			say( QStringLiteral( "far lod: tree impostors OFF for the rings' meshes (WW_CELL_FARLOD_RED=treemesh)" ) );
		} else {
			QStringList tn;
			ImpostorChunk::cellFarTreeForms( li.absoluteDir().filePath( QStringLiteral( "Objects" ) ), ws, &treeLayer, &tn );
			for ( const QString & c : tn )
				say( c );
		}
	} else if ( !cardsStayRed ) {
		/* lane PERFLOAD1 P3: no cards of ours this build (the game's LOD, or red nocards): the last build's cards
		 * must not stay drawn over the game's .bto trees (11-10 flight: 8492 of 20030 stayed after "ours off") */
		ImpostorChunk::armCellFar( nif, QStringList(), shift, ctrX, ctrY, treeDist, ox0, oy0, ox1, oy1, nullptr, nullptr );
		say( QStringLiteral( "far lod: cards 0 -- %1, the last build's cards cleared" )
			.arg( ours ? QStringLiteral( "red nocards" ) : QStringLiteral( "the game's LOD (type %1)" ).arg( typeName ) ) );
	}

	// ---- objects, ring by ring: the authored slot of each, the ring inside cut out
	const QString lodi = li.absoluteDir().filePath( li.completeBaseName() + QStringLiteral( ".lodi" ) );
	qint64 oPlaced = 0, oTris = 0, oSway = 0, oDropped = 0, oRefs = 0, oTreeCards = 0, oTreeMismatch = 0, oTreeLadder = 0, oTreeLadderRows = 0;
	// lane LIVESET1: the budget charges the far field's own estimate, never the process working set (a live
	// rebuild reuses freed pages, so a measured delta built ring 1 there and not at the open)
	double usedMB = double( tVerts ) * kBytesPerVert / ( 1024.0 * 1024.0 );
	// per ring, for the census against the game's object LOD in the same region
	std::vector<qint64> ringTris( rings.size(), 0 ), ringPlaced( rings.size(), 0 );
	std::vector<QString> ringState( rings.size(), QStringLiteral( "not reached" ) );
	std::vector<std::array<int, 8>> ringRegion( rings.size(), std::array<int, 8>{ { 0, 0, -1, -1, 0, 0, -1, -1 } } );
	{	// every ring's rectangle and hole, whether or not its objects get built (the hole chain of the loop below)
		int gx0 = ox0, gy0 = oy0, gx1 = ox1, gy1 = oy1;
		for ( size_t i = 0; i < rings.size(); i++ ) {
			if ( rings[i].built )
				ringRegion[i] = { { rings[i].ox0, rings[i].oy0, rings[i].ox1, rings[i].oy1, gx0, gy0, gx1, gy1 } };
			gx0 = foot[i][0];
			gy0 = foot[i][1];
			gx1 = foot[i][2];
			gy1 = foot[i][3];
		}
	}
	if ( !ours ) {
		say( QStringLiteral( "far lod: objects ours off (type %1): the game's .bto only" ).arg( typeName ) );
	} else if ( noObjectsRed ) {
		say( QStringLiteral( "far lod: objects ours OFF (red noobjects)" ) );
	} else if ( !QFileInfo( lodi ).isFile() ) {
		say( QStringLiteral( "far lod: objects NONE -- no %1" ).arg( QDir::toNativeSeparators( lodi ) ) );
	} else {
		int hx0 = ox0, hy0 = oy0, hx1 = ox1, hy1 = oy1;
		for ( size_t i = 0; i < rings.size(); i++ ) {
			const LodlFarRing & r = rings[i];
			if ( !r.built ) {
				hx0 = foot[i][0];
				hy0 = foot[i][1];
				hx1 = foot[i][2];
				hy1 = foot[i][3];
				continue;
			}
			double wsR = 0, pkR = 0;
			memNow( wsR, pkR );
			// lane FARDRAW1: one GPU copy per base mesh + a 64-byte row a placement; every ring is built
			const bool inst = !flatRed && !perBaseRed && cellMeshOn();
			if ( !inst && usedMB > budgetMB ) {
				say( QStringLiteral( "far lod: objects ring %1 NOT BUILT -- the far field's estimate %2 MB is past its "
					"budget of %3 MB" ).arg( int( i ) ).arg( usedMB, 0, 'f', 0 ).arg( budgetMB, 0, 'f', 0 ) );
				ringState[i] = QStringLiteral( "NOT BUILT (budget)" );
				break;
			}
			LodiSceneSpec os;
			os.x0 = r.ox0;
			os.y0 = r.oy0;
			os.x1 = r.ox1;
			os.y1 = r.oy1;
			os.haveRegion = true;
			os.level = 0;
			os.valid = true;
			os.haveHole = true;
			os.hx0 = hx0;
			os.hy0 = hy0;
			os.hx1 = hx1;
			os.hy1 = hy1;
			// lane PERFLOAD1 P8: the LOD preview's forced level pins every ring to its slot (nearest when empty)
			os.slot = LodPreview::objectSlot() >= 0 ? LodPreview::objectSlot() : defs[i].slot;
			os.slotNearest = LodPreview::objectSlot() >= 0;
			/* Wave 316: the last ring asks MNAM slot 3 (LOD32), which almost no base authors (26 of 5165 on the
			 * Commonwealth bake, all near the middle), so every placement past the third ring drew nothing -- 0 tris
			 * in ring 4 on every view. The stock chunk builder never picks slot 3 either; a base's distance model
			 * is its slot 2 (LOD16). WW_CELL_FARLOD_SLOT3_FALLBACK=0 is the way back (strict slot 3). */
			if ( LodPreview::objectSlot() < 0 && defs[i].slot == 3
				&& !( wwEnvIsSet( "WW_CELL_FARLOD_SLOT3_FALLBACK" ) && wwEnvInt( "WW_CELL_FARLOD_SLOT3_FALLBACK" ) == 0 ) )
				os.slotFallback = 2;
			os.namePrefix = QStringLiteral( "FarLOD r%1 " ).arg( int( i ) );
			os.shift[0] = shift[0];
			os.shift[1] = shift[1];
			os.shift[2] = shift[2];
			os.dropTreesBeyond = treeDist;   // 0 = no cut
			os.sideMesh = true;              // arrays beside the document, not rows
			os.mergeBases = !perBaseRed;     // lane FAR3: one shape per material
			os.instanced = inst;
			os.dropX = ctrX;
			os.dropY = ctrY;
			os.sway = swayAmp() > 0.0f;
			os.skipRefs = &cardRefs;
			os.treeCardLayer = treeLayer.isEmpty() ? nullptr : &treeLayer;
			os.treeCardsOut = &treeCardsOut;
			os.treeMeshForms = &treeMeshForms;
			os.treeLadder = red != "edgecut";	// lane PERFLOAD1 P7: red = P1's cut at the loaded-cell edge
			/* The ring's triangles are counted before the document grows; a ring that would exceed the
			 * budget is not written. */
			const bool sideMesh = cellMeshOn();
			const double kBytesPerTri = !sideMesh ? 2560.0 : perBaseRed ? kSideBytesPerTri : kMergedBytesPerTri;
			const double leftMB = budgetMB - usedMB;
			os.maxTris = std::max<qint64>( 1, qint64( leftMB * 1024.0 * 1024.0 / kBytesPerTri ) );
			LodiAppendCounts oc;
			QString oerr, onotes;
			if ( !nifAppendLodiObjects( nif, iFar, lodi, os, &oerr, &onotes, &oc ) ) {
				say( QStringLiteral( "far lod: objects ring %1 REFUSED -- %2" ).arg( int( i ) ).arg( oerr ) );
				ringState[i] = QStringLiteral( "REFUSED" );
				break;
			}
			if ( oc.overBudget ) {
				say( QStringLiteral( "far lod: objects ring %1 NOT BUILT -- %2 tris (about %3 MB) would take the far "
					"field past its budget of %4 MB (%5 MB left)" ).arg( int( i ) ).arg( oc.tris )
					.arg( double( oc.tris ) * kBytesPerTri / ( 1024.0 * 1024.0 ), 0, 'f', 0 )
					.arg( budgetMB, 0, 'f', 0 ).arg( leftMB, 0, 'f', 0 ) );
				ringState[i] = QStringLiteral( "NOT BUILT (budget)" );
				break;
			}
			double wsA = 0, pkA = 0;
			memNow( wsA, pkA );
			say( QStringLiteral( "far lod: objects ring %1 slot %2: %3 placed, %4 in the hole, %5 trees %6, "
				"%7 drawn as cards, %8 tris, %9" ).arg( int( i ) ).arg( os.slot ).arg( oc.placed ).arg( oc.holeSkipped )
				.arg( oc.treesDropped ).arg( treeCut ).arg( oc.refsSkipped ).arg( oc.tris )
				.arg( QStringLiteral( "%1 sway verts, working set %2 -> %3 MB (%4 B a triangle measured, %5 %6)" )
					.arg( oc.swayVerts ).arg( wsR, 0, 'f', 0 ).arg( wsA, 0, 'f', 0 )
					.arg( oc.tris > 0 ? ( wsA - wsR ) * 1024.0 * 1024.0 / double( oc.tris ) : 0.0, 0, 'f', 0 )
					.arg( sideMesh ? QStringLiteral( "arrays beside the document" ) : QStringLiteral( "document rows" ) )
					.arg( QStringLiteral( "estimate %1" ).arg( kBytesPerTri, 0, 'f', 0 ) ) ) );
			// Wave 316: the rectangles the placements were read against, so an all-hole ring names why
			say( QStringLiteral( "far lod: objects ring %1 region cells %2,%3..%4,%5, hole %6,%7..%8,%9; %10 with no mesh "
				"at slot %11 (fallback slot %12)" ).arg( int( i ) )
				.arg( os.x0 ).arg( os.y0 ).arg( os.x1 ).arg( os.y1 ).arg( os.hx0 ).arg( os.hy0 ).arg( os.hx1 ).arg( os.hy1 )
				.arg( oc.noMesh ).arg( os.slot ).arg( os.slotFallback ) );
			if ( oc.instanced )
				say( QStringLiteral( "far lod: objects ring %1 instanced: %2 placements, %3 rows drawn, %4 tris drawn; "
					"unique copy %5 verts %6 tris; geometry %7 MB + placement rows %8 MB" ).arg( int( i ) ).arg( oc.placed )
					.arg( oc.instancesDrawn ).arg( oc.tris ).arg( oc.uniqueVerts ).arg( oc.uniqueTris )
					.arg( double( oc.geoBytes ) / ( 1024.0 * 1024.0 ), 0, 'f', 2 )
					.arg( double( oc.instBytes ) / ( 1024.0 * 1024.0 ), 0, 'f', 2 ) );
			// lane PERFLOAD1 P8: the LOD preview's per-level census of this ring's placements
			say( QStringLiteral( "lod preview: objects ring %1 level %2 (slot %3): rep0 %4, rep1 %5, rep2 %6, rep3 %7; "
				"%8 drawn at their nearest level" ).arg( int( i ) ).arg( LodPreview::levelName( LodPreview::force() ) )
				.arg( os.slot ).arg( oc.slotRows[0] ).arg( oc.slotRows[1] ).arg( oc.slotRows[2] ).arg( oc.slotRows[3] )
				.arg( oc.slotNearest ) );
			// lane FIX1101A lodch: which of the bake's channels this ring USED (the census line the unit and the rows read)
			say( QStringLiteral( "far lod: objects ring %1 channels: AO %2 (%3 placements from the per-vertex stream, %4 from "
				"self x placement AO, stream mean %5), sky %6 (%7 placements, %8 vertices, factor mean %9, raw byte mean %10); "
				"%11 stream texels (%12 MB, 2 B a vertex a copy), ground contact %13 (%14 placements, %15 vertices)" )
				.arg( int( i ) )
				.arg( lodlAoOn() ? QStringLiteral( "on" ) : QStringLiteral( "off" ) )
				.arg( oc.aoStreamPlacements ).arg( oc.aoFallbackPlacements )
				.arg( oc.aoBytes ? oc.aoSum / double( oc.aoBytes ) : 255.0, 0, 'f', 1 )
				.arg( lodlSkyMode() == 0 ? QStringLiteral( "off" ) : lodlSkyMode() == 2 ? QStringLiteral( "raw (red)" )
					: QStringLiteral( "on" ) )
				.arg( oc.skyPlacements ).arg( oc.skyBytes )
				.arg( oc.skyBytes ? oc.skySum / double( oc.skyBytes ) : 1.0, 0, 'f', 3 )
				.arg( oc.skyBytes ? oc.skyRawSum / double( oc.skyBytes ) : 255.0, 0, 'f', 1 )
				.arg( oc.streamTexels )
				.arg( double( oc.streamTexels ) * 2.0 / ( 1024.0 * 1024.0 ), 0, 'f', 2 )
				.arg( lodlGroundOn() ? QStringLiteral( "on" ) : QStringLiteral( "off" ) )
				.arg( oc.groundPlacements ).arg( oc.groundBytes ) );
			ringTris[i] = oc.tris;
			ringPlaced[i] = oc.placed;
			ringState[i] = QStringLiteral( "built" );
			usedMB += oc.instanced ? double( oc.geoBytes + oc.instBytes ) / ( 1024.0 * 1024.0 )
				: double( oc.tris ) * kBytesPerTri / ( 1024.0 * 1024.0 );
			oPlaced += oc.placed;
			oTris += oc.tris;
			oSway += oc.swayVerts;
			oDropped += oc.treesDropped;
			oRefs += oc.refsSkipped;
			oTreeCards += oc.treeCards;
			oTreeMismatch += oc.treeLayerMismatch;
			oTreeLadder += oc.treeLadder;
			oTreeLadderRows += oc.treeLadderRows;
			hx0 = foot[i][0];
			hy0 = foot[i][1];
			hx1 = foot[i][2];
			hy1 = foot[i][3];
		}
	}

	/* lane PERFLOAD1 P1: the trees the rings handed to the impostors join the far cards, then the honest count of how
	 * every far tree draws. Gate: "forms with an impostor drawn as mesh: 0 placements". */
	if ( !treeCardsOut.isEmpty() )
		cards += ImpostorChunk::addCellFarTrees( treeCardsOut );
	if ( ours && ( cards > 0 || !treeMeshForms.isEmpty() ) ) {
		int octN = 0, ringN = 0, flatN = 0;
		ImpostorChunk::cellFarCensus( &octN, &ringN, &flatN );
		qint64 meshTrees = 0, meshWithImp = 0;
		int formsWithImp = 0;
		QVector<QPair<qint64, quint32>> top;
		for ( auto it = treeMeshForms.cbegin(); it != treeMeshForms.cend(); ++it ) {
			meshTrees += it.value();
			if ( treeLayer.contains( it.key() ) ) {
				meshWithImp += it.value();
				formsWithImp++;
			}
			top << qMakePair( it.value(), it.key() );
		}
		std::sort( top.begin(), top.end(), []( const QPair<qint64, quint32> & a, const QPair<qint64, quint32> & b ) {
			return a.first > b.first;
		} );
		QStringList topW;
		for ( int k = 0; k < std::min<int>( 8, top.size() ); k++ )
			topW << QStringLiteral( "%1 x%2" ).arg( QString::number( top[k].second, 16 ).rightJustified( 8, QLatin1Char( '0' ) ) )
				.arg( top[k].first );
		say( QStringLiteral( "far lod: trees %1 drawn as octahedral impostors (%2 handed over by the object rings, the rest "
			"from the chunks' C lines), %3 as flat cards, %4 as horizon ring cards, %5 as authored mesh in %6 forms "
			"(most: %7); forms with an impostor drawn as mesh: %8 placements in %9 forms, %10 layer mismatches%11" )
			.arg( octN ).arg( oTreeCards ).arg( flatN ).arg( ringN ).arg( meshTrees ).arg( treeMeshForms.size() )
			.arg( topW.isEmpty() ? QStringLiteral( "none" ) : topW.join( QStringLiteral( ", " ) ) )
			.arg( meshWithImp ).arg( formsWithImp ).arg( oTreeMismatch )
			.arg( treeMeshRed ? QStringLiteral( " (RED treemesh)" ) : QString() ) );
		say( QStringLiteral( "far lod: tree ladder (docs/FO4CS_IMPROVED_LOD_PLAN.md R3 4-5): %1 of the %2 handed trees keep "
			"their MNAM mesh row and switch to the impostor by screen size; %4 more rows for their other MNAM slots (one a "
			"distinct mesh, every step a row)%3" ).arg( oTreeLadder ).arg( oTreeCards )
			.arg( red == "edgecut" ? QStringLiteral( " (RED edgecut: every handed tree an impostor from the loaded-cell edge)" )
				: QString() ).arg( oTreeLadderRows ) );
	}

	/* Census: every object ring against the game's own object LOD (.bto) over the same region, naming
	 * any ring the game fills and we leave empty. */
	if ( ours && QFileInfo( lodi ).isFile() ) {
		static const int kGameLevel[5] = { 4, 4, 8, 16, 32 };
		for ( size_t i = 0; i < rings.size(); i++ ) {
			const std::array<int, 8> & g = ringRegion[i];
			int chunksRead = 0;
			const qint64 game = g[2] < g[0] ? 0 : wwFarVanObjectCensus( ws, kGameLevel[std::min( i, size_t( 4 ) )],
				g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], &chunksRead );
			say( QStringLiteral( "far lod: census ring %1: ours %2 tris %3 placed (%4) | the game's .bto %5 tris from %6 chunks "
				"at level %7, same region%8" ).arg( int( i ) ).arg( ringTris[i] ).arg( ringPlaced[i] ).arg( ringState[i] )
				.arg( game ).arg( chunksRead ).arg( kGameLevel[std::min( i, size_t( 4 ) )] )
				.arg( game > 0 && ringTris[i] == 0 ? QStringLiteral( " -- MISSING: the game draws objects here, we draw none" )
					: QString() ) );
		}
	}

	/* lane LARGEREF4 (LARGEREF-FLAT-MIXED, LARGEREF-BUDGET): the far kind cell by cell as built, for the stream's large
	 * refs: the hole round the open, then per ring ours (its object ring's kind as built: instanced = by ref, flattened
	 * = flat, refused or not reached = none), the game's chunks that loaded a .bto (flat), the rest of the ring's
	 * footprint (no far objects). Red noobjects hides ours and the game's: none everywhere. */
	if ( nif ) {
		LargeRef::FarMap fm;
		const bool instMap = !flatRed && !perBaseRed && cellMeshOn();
		const bool oursObjects = ours && !noObjectsRed && QFileInfo( lodi ).isFile();
		fm.add( ox0, oy0, ox1, oy1, LargeRef::Far::None );
		int btoChunks = 0;
		for ( size_t i = 0; !noObjectsRed && i < rings.size(); i++ ) {
			const std::array<int, 8> & g = ringRegion[i];
			if ( g[2] >= g[0] )
				fm.add( g[0], g[1], g[2], g[3], oursObjects && ringState[i] == QLatin1String( "built" )
					? ( instMap ? LargeRef::Far::ByRef : LargeRef::Far::Flat ) : LargeRef::Far::None );
			if ( i < van.size() )
				for ( const std::array<int, 4> & c : van[i].objectChunks ) {
					fm.add( std::max( c[0], van[i].x0 ), std::max( c[1], van[i].y0 ), std::min( c[2], van[i].x1 ),
						std::min( c[3], van[i].y1 ), LargeRef::Far::Flat );
					btoChunks++;
				}
			fm.add( foot[i][0], foot[i][1], foot[i][2], foot[i][3], LargeRef::Far::None );
		}
		largeRefMaps().insert( nif, fm );
		const bool mixed = fm.count( LargeRef::Far::ByRef ) > 0 && fm.count( LargeRef::Far::Flat ) > 0;
		say( QStringLiteral( "far lod: large-ref map %1 rectangles: %2 ours by ref, %3 flat (%4 of the game's .bto chunks), "
			"%5 none%6" ).arg( int( fm.size() ) ).arg( fm.count( LargeRef::Far::ByRef ) ).arg( fm.count( LargeRef::Far::Flat ) )
			.arg( btoChunks ).arg( fm.count( LargeRef::Far::None ) )
			.arg( mixed ? QStringLiteral( " -- MIXED: the kind is read per ref" ) : QString() ) );
	}

	if ( stream )
		say( QStringLiteral( "far lod: stream hand-over %1 ring-0 shapes (one a cell), %2 vertices on the LAND, objects and cards out of cells %3,%4..%5,%6" )
			.arg( int( stream->handBlocks.size() ) ).arg( rings.empty() ? 0 : rings[0].snappedAll )
			.arg( ox0 ).arg( oy0 ).arg( ox1 ).arg( oy1 ) );

	if ( noTerrainRed || noObjectsRed ) {	// lane GEOLOD1: the map's shapes stay in the document, hidden
		int hid = 0;
		for ( int b = firstFarBlock + 1; b < nif->getBlockCount(); b++ ) {
			const QModelIndex iB = nif->getBlockIndex( b );
			if ( !nif->blockInherits( iB, "BSTriShape" ) )
				continue;
			const QString bn = nif->get<QString>( iB, "Name" );
			if ( ( noTerrainRed && bn.startsWith( QLatin1String( "FarLOD terrain" ) ) )
				|| ( noObjectsRed && bn.startsWith( QLatin1String( "FarLOD v " ) ) ) ) {
				nif->set<quint32>( iB, "Flags", nif->get<quint32>( iB, "Flags" ) | 1u );
				hid++;
			}
		}
		say( QStringLiteral( "far lod: map OFF (red %1): %2 far shapes hidden" ).arg( QString::fromLatin1( red ) ).arg( hid ) );
	}

	// ---- the draw's view of it
	FarDoc fd;
	fd.origin[0] = origin[0];
	fd.origin[1] = origin[1];
	fd.origin[2] = origin[2];
	fd.bx0 = bx0;
	fd.by0 = by0;
	fd.bx1 = bx1;
	fd.by1 = by1;
	fd.cards = cards;
	int outer = -1;
	for ( size_t i = 0; i < rings.size(); i++ )
		if ( rings[i].built || van[i].chunksVanilla + van[i].chunksBoth > 0 )
			outer = int( i );
	if ( outer >= 0 ) {
		const std::array<int, 4> & r = foot[size_t( outer )];
		float m = 0.0f;
		for ( int c = 0; c < 4; c++ ) {
			const float x = float( ( c & 1 ) ? r[2] + 1 : r[0] ) * kCell - origin[0];
			const float y = float( ( c & 2 ) ? r[3] + 1 : r[1] ) * kCell - origin[1];
			m = std::max( m, std::sqrt( x * x + y * y ) );
		}
		fd.reach = m;
		fd.fx0 = r[0];
		fd.fy0 = r[1];
		fd.fx1 = r[2];
		fd.fy1 = r[3];
	}
	say( farlod1CullRegister( nif, firstFarBlock ) );   // the cull table, when merged
	/* lane FARSKYMAP1 (deck D6 s57-58): the far sky-visibility map probefar baked from its per-cell probes, one texel
	 * a cell, read by every ring alike (world-positioned). No switch of its own: it draws while probe GI draws
	 * (gl/celllights.cpp), else the per-vertex byte as before. */
	if ( ours ) {
		const QString skyPath = QFileInfo( lodlPath ).absoluteDir().filePath( ws + QStringLiteral( ".farsky" ) );
		auto sky = std::make_shared<FarSkyMap::Map>();
		if ( !QFileInfo::exists( skyPath ) )
			say( QStringLiteral( "far sky map: none baked (%1): the per-vertex byte" ).arg( QDir::toNativeSeparators( skyPath ) ) );
		else if ( !FarSkyMap::load( *sky, QFile::encodeName( QDir::toNativeSeparators( skyPath ) ).toStdString() ) || sky->empty() )
			say( QStringLiteral( "far sky map: REFUSED %1 (not an FSKY v%2 map): the per-vertex byte" )
				.arg( QDir::toNativeSeparators( skyPath ) ).arg( FarSkyMap::kFileVersion ) );
		else {
			fd.sky = sky;
			say( QStringLiteral( "far sky map: %1 -- %2; drawn while probe GI draws, else the per-vertex byte" )
				.arg( QDir::toNativeSeparators( skyPath ), QString::fromStdString( FarSkyMap::census( *sky ) ) ) );
		}
	}
	docs().insert( nif, fd );
	if ( !hooked().contains( nif ) ) {
		hooked().insert( nif );
		const void * key = nif;
		// another file opened in this window empties the document: its far field goes with it
		QObject::connect( nif, &QAbstractItemModel::modelReset, nif, [nif, key]() {
			if ( nif->getBlockCount() == 0 && docs().remove( key ) )
				ImpostorChunk::forgetCellFar();
			if ( nif->getBlockCount() == 0 )
				largeRefMaps().remove( key );	// lane LARGEREF4
		} );
		QObject::connect( nif, &QObject::destroyed, [key]() {
			docs().remove( key );
			largeRefMaps().remove( key );	// lane LARGEREF4
			hooked().remove( key );
		} );
	}

	double ws2 = 0, pk2 = 0;
	memNow( ws2, pk2 );
	say( QStringLiteral( "far lod: total %1 rings, reach %2 units, terrain %3 verts, objects %4 placed %5 tris "
		"(%6 sway verts, %7 trees past the tree distance, %8 as cards), cards %9" )
		.arg( outer + 1 ).arg( double( fd.reach ), 0, 'f', 0 ).arg( tVerts ).arg( oPlaced ).arg( oTris )
		.arg( oSway ).arg( oDropped ).arg( oRefs ).arg( cards ) );
	say( QStringLiteral( "far lod: memory budget %1 MB, working set %2 -> %3 MB (+%4), peak %5 MB, %6 ms" )
		.arg( budgetMB, 0, 'f', 0 ).arg( ws0, 0, 'f', 0 ).arg( ws2, 0, 'f', 0 ).arg( ws2 - ws0, 0, 'f', 0 )
		.arg( pk2, 0, 'f', 0 ).arg( clock.elapsed() ) );

	QString out;
	for ( const QString & l : std::as_const( L ) )
		out += QStringLiteral( "  " ) + l + QLatin1Char( '\n' );
	return out;
}

CellFarStack cellFarLodStackFor( const QString & ws, const QString & lodlPath, const QString & nearPlugins )
{
	CellFarStack r;
	QString why;
	const int type = farlod1TypeFor( !lodlPath.isEmpty(), &why );
	const QStringList nearList = nearPlugins.split( QLatin1Char( ',' ), Qt::SkipEmptyParts );
	if ( type != WwFarLodFo4cs || lodlPath.isEmpty() ) {
		r.line = QStringLiteral( "far lod: stack not checked -- type %1 (%2): the near cells keep their load order (%3 plugins)" )
			.arg( type == WwFarLodVanilla ? QStringLiteral( "vanilla" ) : QStringLiteral( "fo4cs, no %1.lodl" ).arg( ws ) )
			.arg( why ).arg( nearList.size() );
		return r;
	}
	const QFileInfo li( lodlPath );
	const QString lodb = li.absoluteDir().filePath( li.completeBaseName() + QStringLiteral( ".lodb" ) );
	LodgenLedger led;
	QString lerr;
	if ( !QFileInfo( lodb ).isFile() || !lodgenReadLedger( lodb, &led, &lerr ) || led.plugins.isEmpty() ) {
		r.line = QStringLiteral( "far lod: stack MISMATCH UNKNOWN -- NOT adopted: the bake records no load order (%1%2); "
			"the near cells keep theirs (%3 plugins)" ).arg( QDir::toNativeSeparators( lodb ) )
			.arg( lerr.isEmpty() ? QString() : QStringLiteral( ": " ) + lerr ).arg( nearList.size() );
		return r;
	}
	r.lodb = lodb;
	for ( const LodbPlugin & p : std::as_const( led.plugins ) )
		if ( QFileInfo( p.path ).isFile() )
			r.bakePresent << p.path;
	// what moved: names in order (cheap -- the byte hashes are the bake record's own business)
	QStringList nearNames, bakeNames;
	for ( const QString & p : nearList )
		nearNames << QFileInfo( p.trimmed() ).fileName().toLower();
	for ( const LodbPlugin & p : std::as_const( led.plugins ) )
		bakeNames << p.name.toLower();
	QStringList moved;
	for ( const QString & n : bakeNames )
		if ( !nearNames.contains( n ) )
			moved << QStringLiteral( "%1 missing from the near cells" ).arg( n );
	for ( const QString & n : nearNames )
		if ( !bakeNames.contains( n ) )
			moved << QStringLiteral( "%1 not in the bake" ).arg( n );
	if ( moved.isEmpty() && nearNames != bakeNames )
		moved << QStringLiteral( "the same plugins in another order" );
	QStringList bakeRes;
	for ( const LodbResource & res : std::as_const( led.resources ) )
		bakeRes << res.path;
	const QStringList nowRes = lodgenResources();
	const bool resSame = bakeRes.isEmpty() || nowRes == bakeRes;
	if ( moved.isEmpty() && resSame ) {
		r.line = QStringLiteral( "far lod: stack match -- near and far from one load order: %1 plugins, %2 resource roots "
			"(the bake's record %3)" ).arg( bakeNames.size() ).arg( nowRes.size() ).arg( QDir::toNativeSeparators( lodb ) );
		return r;
	}
	const QString what = QStringLiteral( "the near cells load %1 plugins, the far LOD was baked from %2 (%3%4)%5" )
		.arg( nearNames.size() ).arg( bakeNames.size() ).arg( moved.size() ).arg( moved.isEmpty() ? QString()
			: QStringLiteral( " differences: " ) + QStringList( moved.mid( 0, 4 ) ).join( QStringLiteral( "; " ) )
				+ ( moved.size() > 4 ? QStringLiteral( "; ..." ) : QString() ) )
		.arg( resSame ? QString() : QStringLiteral( "; resource stack %1 roots now, %2 in the bake" ).arg( nowRes.size() ).arg( bakeRes.size() ) );
	// lane CELLUNI5: the refusals in one rule (cellfarstackrule.h): FARLOD3's red, and the near gate's arm (NEARONLY)
	const CellFarStackRefusal refusal = cellFarStackRefusal( wwEnv( "WW_CELL_FARLOD_RED" ).constData(),
		wwEnvInt( "WW_CELL_FARLOD_NEARONLY" ) );
	if ( refusal == CellFarStackRefusal::RedOwnStack ) {
		r.line = QStringLiteral( "far lod: stack MISMATCH -- %1; NOT adopted (RED ownstack)" ).arg( what );
		return r;
	}
	if ( refusal == CellFarStackRefusal::NearOnly ) {
		r.line = QStringLiteral( "far lod: stack MISMATCH -- %1; NOT adopted (NEARONLY: the far planes alone, the near cells "
			"keep their load order)" ).arg( what );
		return r;
	}
	/* The near cells load the BAKE's stack (never the live profile) minus files that are gone, each logged,
	 * so near and far trees match. WW_CELL_FARLOD_RED=refusemissing: refuse adoption instead. */
	QStringList paths, missing, keptRes;
	for ( const LodbPlugin & p : std::as_const( led.plugins ) ) {
		if ( !QFileInfo( p.path ).isFile() )
			missing << QDir::toNativeSeparators( p.path );
		else
			paths << p.path;
	}
	for ( const LodbResource & res : std::as_const( led.resources ) ) {
		if ( !QFileInfo::exists( res.path ) )
			missing << QDir::toNativeSeparators( res.path );
		else
			keptRes << res.path;
	}
	if ( !missing.isEmpty() && ( wwEnv( "WW_CELL_FARLOD_RED" ) == "refusemissing" || paths.isEmpty() ) ) {
		r.line = QStringLiteral( "far lod: stack MISMATCH -- %1; NOT adopted: %2 of the bake's files are gone (%3)" )
			.arg( what ).arg( missing.size() ).arg( QStringList( missing.mid( 0, 3 ) ).join( QStringLiteral( "; " ) ) );
		// the near cells keep their stack, but the far field still needs its own assets
		for ( const LodbResource & res : std::as_const( led.resources ) )
			if ( QFileInfo( res.path ).isDir() )
				r.bakeRoots << res.path;
		return r;
	}
	r.adopt = true;
	r.plugins = paths.join( QLatin1Char( ',' ) );
	r.resources = keptRes;
	/* WW_CELL_FARLOD_RED=nobakeroots: adopt the bake's plugins but NOT its resource roots. */
	const bool redNoRoots = wwEnv( "WW_CELL_FARLOD_RED" ) == "nobakeroots";
	if ( redNoRoots )
		r.resources.clear();
	r.line = QStringLiteral( "far lod: stack ADOPTED -- %1; the near cells now load the bake's %2 plugins and %3 resource "
		"roots (%4)%5" ).arg( what ).arg( paths.size() ).arg( redNoRoots ? 0 : keptRes.size() ).arg( QDir::toNativeSeparators( lodb ) )
		.arg( missing.isEmpty() ? QString() : QStringLiteral( "; skipped %1 of the bake's files that are gone, "
			"each on a \"far lod: stack skips\" line" ).arg( missing.size() ) );
	for ( const QString & m : std::as_const( missing ) )
		r.line += QStringLiteral( "\n  far lod: stack skips %1 (gone from disk)" ).arg( m );
	if ( redNoRoots )
		r.line += QStringLiteral( "\n  far lod: stack RED nobakeroots -- the bake's %1 resource roots NOT adopted" )
			.arg( keptRes.size() );
	return r;
}

void cellFarLodAdoptResources( const QStringList & resources )
{
	if ( resources.isEmpty() || lodgenResources() == resources )
		return;
	lodgenSetResources( resources );
	QStringList view = lodgenResourceSearchPaths();
	for ( const QString & f : Game::GameManager::folders( Game::FALLOUT_4 ) )
		if ( !view.contains( f, Qt::CaseInsensitive ) )
			view.append( f );
	Game::GameManager::update_folders( Game::FALLOUT_4, view );
	Game::GameManager::close_resources();
}

QString cellFarLodLendRoots( const QStringList & bakeRoots )
{
	if ( bakeRoots.isEmpty() )
		return QString();
	if ( wwEnv( "WW_CELL_FARLOD_RED" ) == "nobakeroots" )
		return QStringLiteral( "far lod: resources -- lent NONE of the bake's %1 roots on disk (RED nobakeroots): the far "
			"field's own materials resolve only through the session's stack" ).arg( bakeRoots.size() );
	if ( !Game::GameManager::status( Game::FALLOUT_4 ) )
		return QStringLiteral( "far lod: resources -- lent 0: Fallout 4 resources are switched off in the settings" );
	QStringList view = Game::GameManager::folders( Game::FALLOUT_4 );
	auto norm = []( const QString & p ) { return QDir::cleanPath( QDir::fromNativeSeparators( p ) ).toLower(); };
	QStringList have;
	for ( const QString & f : std::as_const( view ) )
		have << norm( f );
	QStringList lent;
	for ( const QString & r : bakeRoots ) {
		const QString n = norm( r );
		if ( have.contains( n ) )
			continue;
		have << n;
		lent << QDir::toNativeSeparators( r );
	}
	if ( lent.isEmpty() )
		return QStringLiteral( "far lod: resources -- lent 0: the bake's %1 roots on disk are all on the session's stack" )
			.arg( bakeRoots.size() );
	const int before = view.size();
	view.append( lent );
	Game::GameManager::update_folders( Game::FALLOUT_4, view );
	Game::GameManager::close_resources();
	return QStringLiteral( "far lod: resources -- lent %1 of the bake's %2 roots on disk to the far field's own assets, "
		"AFTER the session's %3 (the near cells' files still win; first lent: %4)" )
		.arg( lent.size() ).arg( bakeRoots.size() ).arg( before ).arg( lent.first() );
}

float wwCellFarLodReach( const Scene * scene )
{
	const FarDoc * f = farFor( scene );
	return f ? f->reach : 0.0f;
}

Vector3 wwCellFarLodOrigin( const Scene * scene )
{
	const FarDoc * f = farFor( scene );
	return f ? Vector3( f->origin[0], f->origin[1], f->origin[2] ) : Vector3();
}

std::shared_ptr<const FarSkyMap::Map> wwCellFarSkyMap( const Scene * scene )
{
	const FarDoc * f = farFor( scene );
	return f ? f->sky : nullptr;
}

quint64 wwGlPaintCount();	// glview.cpp

WwFarSway wwCellFarLodSway( Scene * scene )
{
	// lane SHADOWSHIMMER2: one sample a paint (the sun pass runs before the colour pass's wwCellFarLodFrame)
	static WwFarSway memo;
	static const Scene * memoScene = nullptr;
	static quint64 memoPaint = ~quint64( 0 );
	if ( !scene )
		return WwFarSway();
	const quint64 paint = wwGlPaintCount();
	if ( scene == memoScene && paint == memoPaint )
		return memo;
	WwFarSway o;
	const FarDoc * f = farFor( scene );
	o.amp = ( f && f->reach > 0.0f ) ? swayAmp() : 0.0f;
	o.time = swayTime();
	/* the loaded block, in view space: the sway is the FAR field's, so the cell's own tree-animation shapes inside
	 * the block stand as they did with the row off (g10 measured them swaying: 68,366 sky-band px on the eye view) */
	if ( f ) {
		const float kC = 4096.0f;
		const Vector3 w( float( f->bx0 + f->bx1 + 1 ) * 0.5f * kC, float( f->by0 + f->by1 + 1 ) * 0.5f * kC, 0.0f );
		const Vector3 c = scene->view * w;
		o.block[0] = c[0]; o.block[1] = c[1]; o.block[2] = c[2];
		o.world[0] = w[0];
		o.world[1] = w[1];
		o.world[2] = float( std::max( f->bx1 - f->bx0, f->by1 - f->by0 ) + 1 ) * 0.5f * kC;
		o.block[3] = o.world[2] * scene->view.scale;
	}
	memo = o;
	memoScene = scene;
	memoPaint = paint;
	return o;
}

/* lane LODLIVE1: the LOD coloration's line, one frame after it turns on or changes (the cards and rows counted by then):
 * the document shapes per band (near = full mesh, far by ring), the cards and rows, the legend */
static void lodViewSay( Scene * scene )
{
	static quint64 said = 0, armed = 0;
	if ( !LodPreview::tint() ) {
		said = armed = 0;
		return;
	}
	if ( said == LodPreview::gen() )
		return;
	if ( armed != LodPreview::gen() ) {
		armed = LodPreview::gen();
		return;
	}
	said = armed;
	int shapes[LodPreview::kBands] = {}, farOther = 0;
	for ( const Shape * s : std::as_const( scene->shapes ) ) {
		if ( !s || s->isHidden() )
			continue;
		int b = LodPreview::Full;
		bool isFar = false;	// not "far": a Windows macro
		for ( const Node * p = s; p; p = p->parentNode() ) {
			const int pb = LodPreview::bandOfFarName( p->getName() );
			if ( pb >= 0 ) {
				b = pb;
				isFar = true;
				break;
			}
			isFar = isFar || p->getName().startsWith( QLatin1String( "FarLOD" ) );
		}
		if ( isFar && b == LodPreview::Full )
			farOther++;
		else
			shapes[b]++;
	}
	qInfo().noquote() << QStringLiteral( "lod view: on (WW_CELL_LOD_TINT, live), map level %1, object level %2; drawn shapes "
		"full mesh %3, LOD4 %4, LOD8 %5, LOD16 %6, LOD32 %7 (far shapes with no ring, untinted bands: %8); %9" )
		.arg( LodPreview::mapLevelName( LodPreview::level() ) ).arg( LodPreview::levelName( LodPreview::force() ) )
		.arg( shapes[0] ).arg( shapes[1] ).arg( shapes[2] ).arg( shapes[3] ).arg( shapes[4] ).arg( farOther )
		.arg( LodPreview::viewCounts() );
	qInfo().noquote() << QStringLiteral( "lod view: legend " ) + LodPreview::viewLegend( g_ringStart, g_ringCount, g_tanHalfFovY );
}

void wwCellFarLodFrame( Scene * scene )
{
	static bool wasSet = false;
	if ( !scene )
		return;
	lodViewSay( scene );
	const WwFarSway fs = wwCellFarLodSway( scene );	// lane SHADOWSHIMMER2: the sample the sun casters take too
	const float amp = fs.amp;
	if ( !scene->renderer || WwVkPresent::viewIsNative() ) {
		static const bool stillRed = wwEnv( "WW_CELL_FARLOD_RED" ) == "swaystill";
		bool pinned = false;
		wwEnvStr( "WW_CELL_FARLOD_SWAYTIME" ).toFloat( &pinned );
		swayMoving = amp > 0.0f && !pinned && !stillRed;
		return;
	}
	if ( amp <= 0.0f && !wasSet )
		return;   // nothing ever set: not one GL call (the off path)
	Renderer * r = scene->renderer;
	const float t = fs.time;
	/* every program on fo4_default.vert a far shape can draw with: the legacy path, the PBR path, and SUNCELL1's
	 * cascade variants (absent before that merge: useProgram returns null and the name is skipped) */
	const float * blk = fs.block;
	QStringList set;
	std::vector<const char *> swayProgs = { "fo4_cell.prog", "fo4_default.prog", "fo4_fog.prog", "pbrm_cell.prog",
		"pbrm_default.prog", "pbrm_csm.prog", "fo4_cellcsm.prog", "fo4_csm.prog", "fo4_fogcsm.prog", "pbrm_cellcsm.prog" };
	if ( WwBl::on() && WwBl::red() != 4 ) {	// lane BINDLESS2FIX: the twins draw the cell while Bindless draws is on
		swayProgs.push_back( "fo4_cellbl.prog" );
		swayProgs.push_back( "fo4_cellcsmbl.prog" );
	}
	if ( CellFarInst::splatPx() > 0.0f ) {	// lane FARLOOK1101: the far splat twins draw the far rings
		swayProgs.push_back( "fo4_cellfs.prog" );
		swayProgs.push_back( "fo4_cellcsmfs.prog" );
	}
	for ( const char * name : swayProgs ) {
		if ( auto prog = r->useProgram( name ) ) {
			prog->uni1f( "farSwayAmp", amp );
			prog->uni1f( "farSwayTime", t );
			prog->uni4f( "farSwayBlock", FloatVector4( blk[0], blk[1], blk[2], blk[3] ) );
			if ( prog->uniLocation( "farSwayAmp" ) >= 0 )
				set << QString::fromLatin1( name );
		}
	}
	r->stopProgram();
	wasSet = amp > 0.0f;
	/* lane GAPFIX1: a moving sway needs frames of its own (it moved only when something else repainted). The
	 * line says whether it would, a harness included; red WW_CELL_FARLOD_RED=swaystill */
	static const bool stillRed = wwEnv( "WW_CELL_FARLOD_RED" ) == "swaystill";
	bool pinned = false;
	wwEnvStr( "WW_CELL_FARLOD_SWAYTIME" ).toFloat( &pinned );
	swayMoving = amp > 0.0f && !pinned && !stillRed;
	static QString said;
	const QString line = QStringLiteral( "far lod: sway amp %1 on %2 programs: %3; repaints itself %4" ).arg( double( amp ), 0, 'f', 1 )
		.arg( set.size() ).arg( set.join( QLatin1Char( ' ' ) ) ).arg( swayMoving ? ( !wwCellClockLive() ? "1 (held: harness)" : "1" ) : "0" );
	if ( line != said ) {
		said = line;
		qInfo().noquote() << line;
	}
}

bool wwCellFarLodWantsRepaint()
{
	const bool want = swayMoving && wwCellClockLive();
	swayMoving = false;
	return want;
}

int wwCellFarLodCards( Scene * scene, bool insideHdr, bool hdrFrame )
{
	const FarDoc * f = farFor( scene );
	const bool hasLodhCards = !f && ImpostorChunk::cellFarCount() > 0;
	if ( ( !hasLodhCards && ( !f || f->cards <= 0 ) ) || cellFarLodHidden() )	// lane LODLIVE1: far off set live
		return 0;
	// the red control: the Phase 1 path, after the resolve and lit by the viewer alone
	const bool redAfter = wwEnv( "WW_CELL_FARLOD_RED" ) == "cardsafter";
	if ( redAfter ? insideHdr : ( insideHdr != hdrFrame ) )
		return 0;
	ImpostorDraw::Options o;
	o.cellLit = !redAfter;
	o.slider = 0.65f;	// Wave 249: sharpened 3-frame depth-blended octahedral transition (less outer fringe)
	/* WW_CELL_FARLOD_CARDSWAY=0: the cards stand still (they sway on their own path). */
	const float amp = wwEnv( "WW_CELL_FARLOD_CARDSWAY" ) == "0" ? 0.0f : swayAmp();
	if ( amp > 0.0f ) {
		// the card's own sway is a UV shear (impostordraw.h), a fraction, not units
		o.swayAmplitude = std::min( 0.05f, amp * 0.002f );
		o.swayPhase = swayTime() * 1.3f;
	}
	if ( insideHdr && wwCellHdrActive() && scene->renderer && !WwVkPresent::viewIsNative() ) {
		/* the HDR frame sorts pixels by stencil (gl/cellhdr.h): 1 = linear light toned at the resolve.
		 * The cards write linear light, so they mark 1. */
		auto fn = scene->renderer->fn;
		fn->glEnable( GL_STENCIL_TEST );
		fn->glStencilMask( 0x03 );
		fn->glStencilFunc( GL_ALWAYS, 1, 0xFF );
		fn->glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
	}
	const int drawn = ImpostorChunk::drawCellFar( scene, o );
	static QString said;
	const QString line = QStringLiteral( "far lod: cards pass %1 -- %2 drawn, %3, %4" )
		.arg( redAfter ? QStringLiteral( "AFTER the frame (RED cardsafter)" ) : QStringLiteral( "lit" ) )
		.arg( drawn )
		.arg( o.cellLit ? QStringLiteral( "impostor_cell (cell lights, fog, imagespace)" ) : QStringLiteral( "impostor_oct (viewer light)" ) )
		.arg( insideHdr ? QStringLiteral( "inside the HDR frame" ) : ( hdrFrame ? QStringLiteral( "after the HDR resolve" )
			: QStringLiteral( "no HDR frame" ) ) );
	extern bool wwFrameLog();	// lane FLYFIX1 (gl/cellcull.cpp): WW_FRAME_LOG=0 keeps this per-camera line out
	if ( line != said && wwFrameLog() ) {
		said = line;
		qInfo().noquote() << line;
	}
	return drawn;
}

static bool earlyArmed = false, earlyDrew = false;

void wwCellFarLodArmEarly( bool hdrFrame )
{
	earlyArmed = hdrFrame && wwEnv( "WW_CELL_FARLOD_LATE" ) != "1";
	earlyDrew = false;
}

void wwCellFarLodEarly( Scene * scene )
{
	if ( !earlyArmed || !scene || !scene->renderer || !wwCellHdrActive() )
		return;
	earlyArmed = false;
	// the sorted pass after this sets its own blend per draw, but not always its depth and stencil: kept as found
	auto fn = scene->renderer->fn;
	GLboolean depthTest = fn->glIsEnabled( GL_DEPTH_TEST ), stencilTest = fn->glIsEnabled( GL_STENCIL_TEST );
	GLboolean blend = fn->glIsEnabled( GL_BLEND ), cull = fn->glIsEnabled( GL_CULL_FACE ), depthMask = GL_TRUE;
	GLint depthFunc = GL_LEQUAL, sFunc = GL_ALWAYS, sRef = 0, sMask = 0xFF, sWrite = 0xFF, sFail = GL_KEEP, sZFail = GL_KEEP, sPass = GL_KEEP, prog = 0;
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	fn->glGetIntegerv( GL_DEPTH_FUNC, &depthFunc );
	fn->glGetIntegerv( GL_STENCIL_FUNC, &sFunc );
	fn->glGetIntegerv( GL_STENCIL_REF, &sRef );
	fn->glGetIntegerv( GL_STENCIL_VALUE_MASK, &sMask );
	fn->glGetIntegerv( GL_STENCIL_WRITEMASK, &sWrite );
	fn->glGetIntegerv( GL_STENCIL_FAIL, &sFail );
	fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_FAIL, &sZFail );
	fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_PASS, &sPass );
	fn->glGetIntegerv( GL_CURRENT_PROGRAM, &prog );
	PassTime::begin( PassTime::FarCards );
	PassTime::subBegin( PassTime::FarCardsLit );
	const int drawn = wwCellFarLodCards( scene, true, true );
	PassTime::subEnd( PassTime::FarCardsLit );
	PassTime::end( PassTime::FarCards );
	earlyDrew = true;
	auto set = [fn]( GLenum cap, GLboolean on ) { on ? fn->glEnable( cap ) : fn->glDisable( cap ); };
	set( GL_DEPTH_TEST, depthTest );
	set( GL_STENCIL_TEST, stencilTest );
	set( GL_BLEND, blend );
	set( GL_CULL_FACE, cull );
	fn->glDepthMask( depthMask );
	fn->glDepthFunc( GLenum( depthFunc ) );
	fn->glStencilFunc( GLenum( sFunc ), sRef, GLuint( sMask ) );
	fn->glStencilMask( GLuint( sWrite ) );
	fn->glStencilOp( GLenum( sFail ), GLenum( sZFail ), GLenum( sPass ) );
	fn->glUseProgram( GLuint( prog ) );
	static bool said = false;
	if ( !said && drawn > 0 ) {
		said = true;
		qInfo().noquote() << QStringLiteral( "far lod: cards drawn between the opaque and the sorted pass (%1 cards; "
			"smoke and effects land over them; red WW_CELL_FARLOD_LATE=1: after the scene)" ).arg( drawn );
	}
}

bool wwCellFarLodDrewEarly()
{
	earlyArmed = false;
	return earlyDrew;
}

//! lane EMPTY240 R12-1: WW_CELL_FARLOD_NEAR read once per switch generation (red WW_CAMUNI_RED=envkeys: per call)
static float farNearPin()
{
	WW_SWITCH_STATIC( float, pin, envFloat( "WW_CELL_FARLOD_NEAR", 0.0f ) );
	return wwCamUniRed( "envkeys" ) ? envFloat( "WW_CELL_FARLOD_NEAR", 0.0f ) : pin;
}

double wwCellFarLodNear( double nr )
{
	const float forced = farNearPin();
	return forced > 0.0f ? double( forced ) : std::max( nr, 16.0 );
}

/* lane PERFLOAD1: the drawn far field's highest point in scene units (its shapes' own vertices through their world
 * transform; an instanced ring by its tiles' spheres), one tree card's height on top. -3.4e38: no far shape drawn yet. */
static float farLandTop( const Scene * scene, int n[4], float by[3] )
{
	float top = -3.4e38f;
	const NifModel * nif = scene->nifModel;
	if ( !nif )
		return top;
	for ( Node * node : scene->nodes.list() ) {
		if ( !node->getName().startsWith( QLatin1String( "FarLOD" ) ) || !node->index().isValid()
			|| !nif->blockInherits( node->index(), "BSTriShape" ) )
			continue;
		const Transform & wt = node->worldTrans();
		const QSharedPointer<CellMesh> cm = cellMeshFor( nif, node->index() );
		if ( cm && cm->inst ) {
			for ( const CellMeshInst::Tile & tl : cm->inst->tiles )
				by[1] = std::max( by[1], ( wt * tl.centre )[2] + tl.radius * wt.scale );
			n[1]++;
		} else if ( cm && !cm->verts.isEmpty() ) {
			for ( const Vector3 & q : cm->verts )
				by[0] = std::max( by[0], ( wt * q )[2] );
			n[0]++;
		} else if ( !cm && nif->get<int>( node->index(), "Num Vertices" ) > 0 ) {
			const Shape * sh = dynamic_cast<const Shape *>( node );
			if ( sh && !sh->verts.isEmpty() ) {	// its arrays are in the document: the drawn copy's vertices
				for ( const Vector3 & q : sh->verts )
					by[0] = std::max( by[0], ( wt * q )[2] );
				n[0]++;
			} else {
				const BoundSphere b = node->bounds();	// not read for drawing yet: its whole sphere (never too low)
				if ( b.radius > 0.0f )
					by[2] = std::max( by[2], b.center[2] + b.radius );
				n[2]++;
			}
		} else {
			n[3]++;	// an empty ring's shape draws nothing: nothing to clip (its declared sphere is the whole ring)
		}
	}
	top = std::max( by[0], std::max( by[1], by[2] ) );
	return top > -3.0e38f ? top + 2048.0f : top;
}

/* lane PERFLOAD1 (11-10): the loaded block's own near plane (its centre's depth less 1.5 radii) rises past 16 as soon
 * as the camera stands away from the block, and far land nearer than that plane was clipped (sky in its place).
 * Nothing of the far field is higher than topZ, so every far point is at least (eye z - topZ) away and, inside the
 * frustum, at least that times the cosine of the frustum's corner angle deep: the plane may rise to there, no further.
 * Red WW_CELL_FARLOD_NEAR_RED=bounds: the loaded block's plane alone. */
double wwCellFarLodNearCap( const Scene * scene, double nr, double tanHalfFovY, double aspect )
{
	g_tanHalfFovY = tanHalfFovY;	// lane LODLIVE1: the coloration legend's screen sizes
	const FarDoc * f = farFor( scene );
	if ( !f || nr <= 16.0 || farNearPin() > 0.0f )
		return nr;
	WW_SWITCH_STATIC( bool, redKept, wwEnv( "WW_CELL_FARLOD_NEAR_RED" ) == "bounds" );	// lane EMPTY240 R12-1
	const bool red = wwCamUniRed( "envkeys" ) ? wwEnv( "WW_CELL_FARLOD_NEAR_RED" ) == "bounds" : redKept;
	if ( !f->topAsked ) {
		int n[4] = { 0, 0, 0, 0 };
		float by[3] = { -3.4e38f, -3.4e38f, -3.4e38f };
		static int tries = 0;
		const float top = farLandTop( scene, n, by );
		// the far shapes are in the scene: measured once (a shape not read for drawing yet is asked again, 8 frames at most)
		if ( top > -3.0e38f && ( n[2] == 0 || ++tries >= 8 ) ) {
			f->topZ = top;
			f->topAsked = true;
			tries = 0;
			qInfo().noquote() << QStringLiteral( "far lod: far land top z %1 (one tree card's height counted; %2 shapes by "
				"their vertices: top %3, %4 by their tiles' spheres: top %5, %6 by their own sphere: top %7, %8 empty); the "
				"near plane stays under the camera's height over it" ).arg( double( top ), 0, 'f', 0 )
				.arg( n[0] ).arg( double( by[0] ), 0, 'g', 6 ).arg( n[1] ).arg( double( by[1] ), 0, 'g', 6 )
				.arg( n[2] ).arg( double( by[2] ), 0, 'g', 6 ).arg( n[3] );
		}
	}
	const Vector3 eye = scene->view.rotation.inverted() * ( Vector3() - scene->view.translation ) / scene->view.scale;
	const double gap = double( eye[2] ) - double( f->topZ );	// not measured yet: topZ 3.4e38, the plane stays 16
	const double tx = tanHalfFovY * aspect;
	const double room = gap > 0.0 ? 0.98 * gap / std::sqrt( 1.0 + tx * tx + tanHalfFovY * tanHalfFovY ) : 0.0;
	const double cap = std::max( room, 16.0 );
	const int state = red ? 2 : ( cap < nr ? 1 : 0 );
	static int said = -1;
	static double saidCap = -1.0;
	if ( state != said || ( state == 1 && std::abs( cap - saidCap ) > 0.25 * std::max( saidCap, 16.0 ) ) ) {
		said = state;
		saidCap = cap;
		qInfo().noquote() << QStringLiteral( "far lod: near plane %1 (the loaded block asked %2, the far land allows %3: "
			"camera z %4, far land top %5; WW_CELL_FARLOD_NEAR_RED=bounds is the old plane)" )
			.arg( state == 2 ? QStringLiteral( "by the loaded block alone, RED" )
				: state == 1 ? QStringLiteral( "held under the far land" ) : QStringLiteral( "by the loaded block" ) )
			.arg( nr, 0, 'f', 2 ).arg( cap, 0, 'f', 2 ).arg( double( eye[2] ), 0, 'f', 0 ).arg( double( f->topZ ), 0, 'g', 6 );
	}
	return red ? nr : std::min( nr, cap );
}

void wwCellFarLodPlanes( double nearPlane, double farPlane )
{
	static QString said;
	// lane EMPTY240 R12-1: the line is formatted only when a plane moved (red WW_CAMUNI_RED=farplanes: every frame)
	static double lastNear = -1.0, lastFar = -1.0;
	if ( nearPlane == lastNear && farPlane == lastFar && !wwCamUniRed( "farplanes" ) )
		return;
	lastNear = nearPlane;
	lastFar = farPlane;
	/* The depth step of a 24-bit buffer at distance d under this perspective: d^2 (f - n) / (n f 2^24). */
	auto step = [nearPlane, farPlane]( double d ) {
		return d * d * ( farPlane - nearPlane ) / ( nearPlane * farPlane * 16777216.0 );
	};
	const QString line = QStringLiteral( "far lod: planes near %1 far %2, depth step %3 at 1000, %4 at 10000, %5 at 100000" )
		.arg( nearPlane, 0, 'f', 2 ).arg( farPlane, 0, 'f', 0 )
		.arg( step( 1000.0 ), 0, 'f', 4 ).arg( step( 10000.0 ), 0, 'f', 3 ).arg( step( 100000.0 ), 0, 'f', 1 );
	if ( line != said ) {
		said = line;
		qInfo().noquote() << line;
	}
}

void wwCellFarLodSkyCensus( Scene * scene )
{
	if ( !wwEnvIsSet( "WW_CELL_FARLOD_SKYCENSUS" ) || !scene || !scene->renderer || WwVkPresent::viewIsNative() )
		return;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	static QString said;
	auto say = []( const QString & line ) {
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
	};
	const float P00 = r->globalUniforms->projectionMatrix[0][0];
	const float P11 = r->globalUniforms->projectionMatrix[1][1];
	if ( r->globalUniforms->projectionMatrix[3][3] == 1.0f || P00 == 0.0f || P11 == 0.0f ) {
		say( QStringLiteral( "far lod: sky census UNREADABLE (not a perspective view)" ) );
		return;
	}
	while ( fn->glGetError() != GL_NO_ERROR ) {}

	GLint vp[4] = { 0, 0, 1, 1 }, prevDraw = 0, prevRead = 0;
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	GLfloat clearDepth = 1.0f;
	fn->glGetFloatv( GL_DEPTH_CLEAR_VALUE, &clearDepth );
	GLint depthBits = 0, stencilBits = 0, compType = 0;
	const GLenum att = prevDraw ? GL_DEPTH_ATTACHMENT : GL_DEPTH;
	fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits );
	fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, prevDraw ? GL_STENCIL_ATTACHMENT : GL_STENCIL,
		GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &stencilBits );
	fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &compType );
	GLenum fmt = 0;
	if ( depthBits == 24 && compType != GL_FLOAT )
		fmt = stencilBits == 8 ? GL_DEPTH24_STENCIL8 : GL_DEPTH_COMPONENT24;
	else if ( depthBits == 32 && compType == GL_FLOAT )
		fmt = stencilBits == 8 ? GL_DEPTH32F_STENCIL8 : GL_DEPTH_COMPONENT32F;
	else if ( depthBits == 16 )
		fmt = GL_DEPTH_COMPONENT16;
	if ( !fmt ) {
		say( QStringLiteral( "far lod: sky census UNREADABLE (depth %1 bits, stencil %2)" ).arg( depthBits ).arg( stencilBits ) );
		return;
	}
	const int Wd = vp[0] + vp[2], Ht = vp[1] + vp[3];
	GLuint fbo = 0, rb = 0;
	fn->glGenFramebuffers( 1, &fbo );
	fn->glGenRenderbuffers( 1, &rb );
	fn->glBindRenderbuffer( GL_RENDERBUFFER, rb );
	fn->glRenderbufferStorage( GL_RENDERBUFFER, fmt, Wd, Ht );
	fn->glBindRenderbuffer( GL_RENDERBUFFER, 0 );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, fbo );
	fn->glFramebufferRenderbuffer( GL_DRAW_FRAMEBUFFER,
		stencilBits == 8 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb );
	fn->glDrawBuffer( GL_NONE );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBlitFramebuffer( 0, 0, Wd, Ht, 0, 0, Wd, Ht, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, fbo );
	fn->glReadBuffer( GL_NONE );
	std::vector<float> depth( size_t( vp[2] ) * size_t( vp[3] ), 0.0f );
	fn->glReadPixels( vp[0], vp[1], vp[2], vp[3], GL_DEPTH_COMPONENT, GL_FLOAT, depth.data() );
	const GLenum err = fn->glGetError();
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glDeleteRenderbuffers( 1, &rb );
	fn->glDeleteFramebuffers( 1, &fbo );
	if ( err != GL_NO_ERROR ) {
		say( QStringLiteral( "far lod: sky census UNREADABLE (GL error 0x%1)" ).arg( err, 0, 16 ) );
		return;
	}

	// a pixel is below the horizon when its view ray points down in the world (more than 1 degree)
	const Matrix toWorld = scene->view.rotation.inverted();
	/* An empty ray reaching sea level past the far field's footprint passed over all of it (the game draws
	 * no LOD there either): sky, not a hole. One reaching z 0 inside the footprint is a hole. Counted apart. */
	const FarDoc * fdoc = farFor( scene );
	const float vs = scene->view.scale != 0.0f ? scene->view.scale : 1.0f;
	const Vector3 eye = toWorld * ( Vector3( 0, 0, 0 ) - scene->view.translation ) / vs;
	const bool haveFoot = fdoc && fdoc->fx1 >= fdoc->fx0 && fdoc->fy1 >= fdoc->fy0;
	const float kC = 4096.0f;
	qint64 pastEdge = 0;
	QStringList inside;
	float px0 = 1e30f, py0 = 1e30f, px1 = -1e30f, py1 = -1e30f;
	const float down = -std::sin( 3.14159265f / 180.0f );
	qint64 below = 0, empty = 0, emptyAbove = 0;
	int bx0 = vp[2], by0 = vp[3], bx1 = -1, by1 = -1;	// where the empty below-horizon pixels are (top-left origin)
	const QByteArray maskPath = wwEnv( "WW_CELL_FARLOD_SKYMASK" );
	std::vector<unsigned char> mask( maskPath.isEmpty() ? 0 : size_t( vp[2] ) * size_t( vp[3] ), 0 );
	for ( int y = 0; y < vp[3]; y++ ) {
		const float ndcY = ( float( y ) + 0.5f ) / float( vp[3] ) * 2.0f - 1.0f;
		for ( int x = 0; x < vp[2]; x++ ) {
			const float ndcX = ( float( x ) + 0.5f ) / float( vp[2] ) * 2.0f - 1.0f;
			const Vector3 d = toWorld * Vector3( ndcX / P00, ndcY / P11, -1.0f );
			const float len = d.length();
			const bool isEmpty = depth[size_t( y ) * size_t( vp[2] ) + size_t( x )] >= clearDepth;
			if ( len > 0.0f && d[2] / len < down ) {
				below++;
				if ( isEmpty ) {
					empty++;
					if ( haveFoot && d[2] < 0.0f ) {
						const float tz = -eye[2] / d[2];
						const float hx = eye[0] + d[0] * tz, hy = eye[1] + d[1] * tz;
						if ( tz > 0.0f && ( hx < float( fdoc->fx0 ) * kC || hx >= float( fdoc->fx1 + 1 ) * kC
								|| hy < float( fdoc->fy0 ) * kC || hy >= float( fdoc->fy1 + 1 ) * kC ) ) {
							pastEdge++;
							px0 = std::min( px0, hx / kC ); px1 = std::max( px1, hx / kC );
							py0 = std::min( py0, hy / kC ); py1 = std::max( py1, hy / kC );
						} else if ( tz > 0.0f && inside.size() < 6 ) {	// a hole: where (sea-level cells, to locate it)
							/* and where the ground AROUND it is: the nearest drawn pixel within 3, unprojected. */
							QString around;
							const float P22 = r->globalUniforms->projectionMatrix[2][2];
							const float P32 = r->globalUniforms->projectionMatrix[3][2];
							for ( int rad = 1; rad <= 3 && around.isEmpty(); rad++ )
								for ( int oy = -rad; oy <= rad && around.isEmpty(); oy++ )
									for ( int ox = -rad; ox <= rad && around.isEmpty(); ox++ ) {
										const int qx = x + ox, qy = y + oy;
										if ( qx < 0 || qy < 0 || qx >= vp[2] || qy >= vp[3] )
											continue;
										const float dd = depth[size_t( qy ) * size_t( vp[2] ) + size_t( qx )];
										if ( dd >= clearDepth )
											continue;
										const float ze = -P32 / ( 2.0f * dd - 1.0f + P22 );
										const float qnx = ( float( qx ) + 0.5f ) / float( vp[2] ) * 2.0f - 1.0f;
										const float qny = ( float( qy ) + 0.5f ) / float( vp[3] ) * 2.0f - 1.0f;
										const Vector3 w = eye + toWorld * ( Vector3( qnx / P00, qny / P11, -1.0f ) * -ze ) / vs;
										around = QStringLiteral( " by ground at %1,%2 z %3" ).arg( double( w[0] / kC ), 0, 'f', 4 )
											.arg( double( w[1] / kC ), 0, 'f', 4 ).arg( double( w[2] ), 0, 'f', 1 );
									}
							inside << QStringLiteral( "(%1,%2%3)" ).arg( double( hx / kC ), 0, 'f', 3 ).arg( double( hy / kC ), 0, 'f', 3 ).arg( around );
						}
					}
					const int ty = vp[3] - 1 - y;
					bx0 = std::min( bx0, x ); bx1 = std::max( bx1, x );
					by0 = std::min( by0, ty ); by1 = std::max( by1, ty );
					if ( !mask.empty() )
						mask[size_t( ty ) * size_t( vp[2] ) + size_t( x )] = 255;
				}
			} else if ( isEmpty ) {
				emptyAbove++;
			}
		}
	}
	const FarDoc * f = farFor( scene );
	if ( !mask.empty() ) {	// a harness picture of WHERE: white = empty below the horizon (binary PGM)
		// whole or not at all: the shot's exit can land mid-write, so a temp file renamed over the last one
		const QString maskFile = QString::fromLocal8Bit( maskPath ), tmp = maskFile + QStringLiteral( ".part" );
		QFile mf( tmp );
		if ( mf.open( QIODevice::WriteOnly ) ) {
			mf.write( QStringLiteral( "P5 %1 %2 255\n" ).arg( vp[2] ).arg( vp[3] ).toLatin1() );
			mf.write( reinterpret_cast<const char *>( mask.data() ), qint64( mask.size() ) );
			if ( mf.flush() ) {
				mf.close();
				QFile::remove( maskFile );
				QFile::rename( tmp, maskFile );
			}
		}
	}
	say( QStringLiteral( "far lod: sky census %1 empty below-horizon pixels of %2 below (%3 empty above), far field %4%5" )
		.arg( empty ).arg( below ).arg( emptyAbove ).arg( f ? QStringLiteral( "ON" ) : QStringLiteral( "off" ) )
		.arg( empty ? QStringLiteral( "; empty box x %1..%2 y %3..%4 of %5x%6" ).arg( bx0 ).arg( bx1 ).arg( by0 ).arg( by1 )
				.arg( vp[2] ).arg( vp[3] ) : QString() )
		+ ( haveFoot ? QStringLiteral( "; %1 of them meet sea level past the far field's edge (footprint cells %2,%3..%4,%5%6)" )
				.arg( pastEdge ).arg( fdoc->fx0 ).arg( fdoc->fy0 ).arg( fdoc->fx1 ).arg( fdoc->fy1 )
				.arg( pastEdge ? QStringLiteral( "; they land at cells x %1..%2 y %3..%4" ).arg( double( px0 ), 0, 'f', 1 )
					.arg( double( px1 ), 0, 'f', 1 ).arg( double( py0 ), 0, 'f', 1 ).arg( double( py1 ), 0, 'f', 1 ) : QString() )
				+ ( inside.isEmpty() ? QString() : QStringLiteral( "; inside at cells %1" ).arg( inside.join( QLatin1Char( ' ' ) ) ) )
			: QString() ) );
}
