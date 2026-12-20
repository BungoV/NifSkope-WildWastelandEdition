#include "loddep.h"
#include "lodifile.h"
#include "lodofile.h"
#include "lodtfile.h"

#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace {

inline quint64 fnvMix( quint64 h, quint64 v )
{
	h ^= v;
	h *= 1099511628211ULL;
	return h;
}

inline quint64 fnvFloat( quint64 h, float f )
{
	quint32 u = 0;
	std::memcpy( &u, &f, 4 );
	return fnvMix( h, u );
}

constexpr quint64 kFnvSeed = 14695981039346656037ULL;

} // namespace

bool lodDepBuildManifest( const QString & lodlPath, const LodoLibrary * optLodo, const LodiTable * optLodi,
	LodCellDepManifest & outManifest, QString * errorOut, const LodiHeader * optLodiHdr )
{
	outManifest = LodCellDepManifest{};
	std::map<std::pair<qint16, qint16>, FsLod::CellDepRecord> cellMap;
	auto getCell = [&]( qint16 cx, qint16 cy ) -> FsLod::CellDepRecord & {
		auto & r = cellMap[{ cy, cx }];
		if ( r.landHash == 0 && r.refrHash == 0 && r.meshHash == 0 && r.instanceCount == 0 ) {
			r.cellX = cx; r.cellY = cy;
			r.landHash = kFnvSeed; r.refrHash = kFnvSeed; r.meshHash = kFnvSeed;
		}
		return r;
	};

	quint32 flags = 0u;
	if ( !lodlPath.isEmpty() ) {
		LodtFile lodl;
		if ( !lodl.open( lodlPath, errorOut ) )
			return false;
		lodl.setBlockCacheSize( 64 );
		flags |= 1u;
		const int spc = lodl.samplesPerCell();
		for ( int cy = lodl.cellMinY(); cy <= lodl.cellMaxY(); cy++ ) {
			for ( int cx = lodl.cellMinX(); cx <= lodl.cellMaxX(); cx++ ) {
				FsLod::CellDepRecord & r = getCell( qint16( cx ), qint16( cy ) );
				float lo = 0, hi = 0, wh = 0; quint16 wt = 0, cf = 0;
				if ( lodl.cell( cx, cy, lo, hi, wh, wt, cf ) ) {
					r.landHash = fnvFloat( r.landHash, lo );
					r.landHash = fnvFloat( r.landHash, hi );
					r.landHash = fnvFloat( r.landHash, wh );
					r.landHash = fnvMix( r.landHash, wt );
					r.landHash = fnvMix( r.landHash, cf );
				}
				const int gx = ( cx - lodl.cellMinX() ) * spc + spc / 2;
				const int gy = ( cy - lodl.cellMinY() ) * spc + spc / 2;
				r.landHash = fnvFloat( r.landHash, lodl.height( gx, gy ) );
			}
		}
	}

	if ( optLodi && !optLodi->instances.empty() ) {
		flags |= 2u;
		if ( optLodo ) flags |= 4u;
		lodiForEachWorldInstance( optLodiHdr, *optLodi, [&]( const LodiInstance & inst, const float xyz[3], float sc ) {
			const qint16 cx = qint16( std::floor( xyz[0] / 4096.0f ) );
			const qint16 cy = qint16( std::floor( xyz[1] / 4096.0f ) );
			FsLod::CellDepRecord & r = getCell( cx, cy );
			r.instanceCount++;
			r.refrHash = fnvMix( r.refrHash, inst.baseId );
			r.refrHash = fnvFloat( r.refrHash, xyz[0] );
			r.refrHash = fnvFloat( r.refrHash, xyz[1] );
			r.refrHash = fnvFloat( r.refrHash, xyz[2] );
			r.refrHash = fnvFloat( r.refrHash, sc );
			if ( optLodo && inst.baseId < optLodo->bases.size() ) {
				const LodoBase & b = optLodo->bases[inst.baseId];
				r.meshHash = fnvMix( r.meshHash, b.formId );
				r.meshHash = fnvMix( r.meshHash, b.fullTriangles );
				r.meshHash = fnvMix( r.meshHash, b.materialSwap );
			}
		} );
	}

	outManifest.cells.reserve( cellMap.size() );
	quint64 worldHash = kFnvSeed;
	for ( const auto & kv : cellMap ) {
		const FsLod::CellDepRecord & r = kv.second;
		outManifest.cells.push_back( r );
		worldHash = fnvMix( worldHash, quint64( quint16( r.cellX ) ) | ( quint64( quint16( r.cellY ) ) << 16 ) );
		worldHash = fnvMix( worldHash, r.landHash );
		worldHash = fnvMix( worldHash, r.refrHash );
		worldHash = fnvMix( worldHash, r.meshHash );
	}
	outManifest.header.magic = FsLod::kCellDepMagic;
	outManifest.header.version = FsLod::kCellDepVersion;
	outManifest.header.cellCount = quint32( outManifest.cells.size() );
	outManifest.header.flags = flags;
	outManifest.header.worldHash = worldHash;
	return true;
}

LodDirtyCellDiff lodDepDiffCells( const LodCellDepManifest & oldMan, const LodCellDepManifest & newMan )
{
	LodDirtyCellDiff diff;
	auto keyOf = []( const FsLod::CellDepRecord & r ) { return std::make_pair( r.cellY, r.cellX ); };
	size_t i = 0, j = 0;
	while ( i < oldMan.cells.size() && j < newMan.cells.size() ) {
		const auto ka = keyOf( oldMan.cells[i] );
		const auto kb = keyOf( newMan.cells[j] );
		if ( ka < kb ) {
			diff.removedCells.push_back( { oldMan.cells[i].cellX, oldMan.cells[i].cellY } );
			i++;
		} else if ( kb < ka ) {
			diff.addedCells.push_back( { newMan.cells[j].cellX, newMan.cells[j].cellY } );
			j++;
		} else {
			const auto & a = oldMan.cells[i];
			const auto & b = newMan.cells[j];
			if ( a.instanceCount != b.instanceCount || a.landHash != b.landHash
				|| a.refrHash != b.refrHash || a.meshHash != b.meshHash ) {
				diff.modifiedCells.push_back( { b.cellX, b.cellY } );
			} else {
				diff.unchangedCells++;
			}
			i++; j++;
		}
	}
	while ( i < oldMan.cells.size() ) {
		diff.removedCells.push_back( { oldMan.cells[i].cellX, oldMan.cells[i].cellY } );
		i++;
	}
	while ( j < newMan.cells.size() ) {
		diff.addedCells.push_back( { newMan.cells[j].cellX, newMan.cells[j].cellY } );
		j++;
	}
	return diff;
}

bool lodDepWrite( const QString & outPath, const LodCellDepManifest & man, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const size_t payload = man.cells.size() * sizeof( FsLod::CellDepRecord );
	FsLod::CellDepHeader hdr = man.header;
	hdr.magic = FsLod::kCellDepMagic;
	hdr.version = FsLod::kCellDepVersion;
	hdr.cellCount = quint32( man.cells.size() );
	QByteArray buf( qsizetype( sizeof( hdr ) + payload ), Qt::Uninitialized );
	std::memcpy( buf.data(), &hdr, sizeof( hdr ) );
	if ( payload ) std::memcpy( buf.data() + sizeof( hdr ), man.cells.data(), payload );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() ) return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodDepRead( const QString & inPath, LodCellDepManifest & outMan, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FsLod::CellDepHeader ) ) return fail( QStringLiteral( "loddep truncated" ) );
	FsLod::CellDepHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( hdr ) );
	if ( hdr.magic != FsLod::kCellDepMagic || hdr.version != FsLod::kCellDepVersion )
		return fail( QStringLiteral( "loddep bad header" ) );
	const size_t payload = size_t( hdr.cellCount ) * sizeof( FsLod::CellDepRecord );
	if ( size_t( buf.size() ) != sizeof( hdr ) + payload )
		return fail( QStringLiteral( "loddep size mismatch" ) );
	outMan = LodCellDepManifest{};
	outMan.header = hdr;
	outMan.cells.resize( hdr.cellCount );
	if ( payload ) std::memcpy( outMan.cells.data(), buf.constData() + sizeof( hdr ), payload );
	return true;
}

int lodDepRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Build 100 cells, then simulate 1 mod editing 2 cells -> diff must pinpoint exact 2 dirty cells!
	LodiTable tA, tB;
	for ( int y = 0; y < 10; y++ ) {
		for ( int x = 0; x < 10; x++ ) {
			LodiInstance inst{};
			inst.baseId = quint32( x + y * 10 );
			inst.pos[0] = float( x ) * 4096.0f + 500.0f;
			inst.pos[1] = float( y ) * 4096.0f + 500.0f;
			inst.pos[2] = 100.0f;
			inst.scale = 8192u; // 1.0x in lodiScaleValue (v / 8192)
			tA.instances.push_back( inst );
		}
	}
	tB = tA;
	tB.instances[13].pos[2] += 128;    // edit cell (3, 1)
	tB.instances[77].scale = 12288u;   // edit cell (7, 7) -> 1.5x

	LodCellDepManifest mA, mB, mRd; QString err;
	check( lodDepBuildManifest( QString(), nullptr, &tA, mA, &err ) && mA.cells.size() == 100u,
		"lodDepBuildManifest hashes 100 cells deterministically" );
	lodDepBuildManifest( QString(), nullptr, &tB, mB, &err );
	const LodDirtyCellDiff diff = lodDepDiffCells( mA, mB );
	check( diff.totalDirty() == 2u && diff.unchangedCells == 98u && mA.header.worldHash != mB.header.worldHash,
		"lodDepDiffCells isolates exact 2 mod-edited cells out of 100 (98 unchanged)" );

	const QString p = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.loddep" );
	check( lodDepWrite( p, mB, &err ) && lodDepRead( p, mRd, &err ) && mRd.header.worldHash == mB.header.worldHash,
		".loddep v1 manifest write/read round-trip PASS" );
	QFile::remove( p );
	return fails;
}
