#include "lodoccluder.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace {

constexpr quint32 kLodOccMagic = 0x434F3446u; // "F4OC" little-endian
constexpr quint32 kLodOccVersion = 1u;
constexpr int kLodOccHeaderBytes = 32;
constexpr int kLodOccCellRecordBytes = 44;

const char * const kExcludedModelTokens[] = {
	"/effects/", "/fx/", "/particles/", "marker", "collision", "_lod", "/lod/", "/lodsettings/", "/sky/",
	"/trees/", "/flora/", "/plants/", "/grass/", "shrub", "bush", "vine", "ivy", "leaf", "leaves",
	"foliage", "branch", "fern", "weed", "hedge",
	"glass", "window", "wire", "fence", "chainlink", "grate", "railing", "scaffold", "decal", "water",
	"/clutter/", "/props/", "/furniture/", "trash", "debris", "rubble", "paper", "cloth", "curtain",
	"flag", "banner", "sign", "lamp", "lightfixture"
};

struct WeldKey {
	qint64 x, y, z;
	bool operator==( const WeldKey & o ) const { return x == o.x && y == o.y && z == o.z; }
};

struct WeldKeyHash {
	size_t operator()( const WeldKey & k ) const noexcept
	{
		quint64 h = quint64( k.x ) * 0x9E3779B97F4A7C15ULL;
		h ^= quint64( k.y ) * 0xBF58476D1CE4E5B9ULL + 0x9E3779B97F4A7C15ULL + ( h << 6 ) + ( h >> 2 );
		h ^= quint64( k.z ) * 0x94D049BB133111EBULL + 0x9E3779B97F4A7C15ULL + ( h << 6 ) + ( h >> 2 );
		return size_t( h );
	}
};

inline bool isFinite3( float x, float y, float z )
{
	return std::isfinite( x ) && std::isfinite( y ) && std::isfinite( z );
}

inline WeldKey quantiseVert( float x, float y, float z, float invQuantum )
{
	if ( invQuantum > 0.0f ) {
		return {
			qint64( std::llround( double( x ) * double( invQuantum ) ) ),
			qint64( std::llround( double( y ) * double( invQuantum ) ) ),
			qint64( std::llround( double( z ) * double( invQuantum ) ) )
		};
	}
	quint32 bx = 0, by = 0, bz = 0;
	std::memcpy( &bx, &x, 4 );
	std::memcpy( &by, &y, 4 );
	std::memcpy( &bz, &z, 4 );
	return { qint64( bx ), qint64( by ), qint64( bz ) };
}

quint32 crc32Bytes( const uchar * data, size_t len )
{
	quint32 crc = 0xFFFFFFFFu;
	for ( size_t i = 0; i < len; i++ ) {
		crc ^= quint32( data[i] );
		for ( int b = 0; b < 8; b++ )
			crc = ( crc >> 1 ) ^ ( 0xEDB88320u & ( 0u - ( crc & 1u ) ) );
	}
	return ~crc;
}

template <typename T>
void putLE( QByteArray & buf, int off, T v )
{
	qToLittleEndian<T>( v, reinterpret_cast<uchar *>( buf.data() + off ) );
}

template <typename T>
T getLE( const uchar * p )
{
	return qFromLittleEndian<T>( p );
}

inline void putFloatLE( QByteArray & buf, int off, float v )
{
	quint32 u = 0;
	std::memcpy( &u, &v, 4 );
	putLE<quint32>( buf, off, u );
}

inline float getFloatLE( const uchar * p )
{
	const quint32 u = getLE<quint32>( p );
	float v = 0.0f;
	std::memcpy( &v, &u, 4 );
	return v;
}

} // namespace

bool lodOccluderIsEligibleModelPath( const QString & modelPath )
{
	const QString trimmed = modelPath.trimmed();
	if ( trimmed.isEmpty() )
		return false;
	QString norm = trimmed;
	norm.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
	while ( norm.startsWith( QLatin1Char( '/' ) ) )
		norm.remove( 0, 1 );
	norm.prepend( QLatin1Char( '/' ) );
	norm = norm.toLower();
	for ( const char * tok : kExcludedModelTokens ) {
		if ( norm.contains( QLatin1StringView( tok ) ) )
			return false;
	}
	return true;
}

bool lodOccluderIsEligibleRef( const LodOccluderRefInput & input )
{
	if ( !input.initiallyEnabled || input.editorMarker || input.lodProxy || input.hasLight
		|| input.hasWater || input.hasTeleport || input.hasDecal || input.hasFoliage )
		return false;

	const bool isStat = input.baseType.compare( QLatin1String( "STAT" ), Qt::CaseInsensitive ) == 0
		|| input.baseType.compare( QLatin1String( "Static" ), Qt::CaseInsensitive ) == 0;
	const bool isScol = input.baseType.compare( QLatin1String( "SCOL" ), Qt::CaseInsensitive ) == 0
		|| input.baseType.compare( QLatin1String( "StaticCollection" ), Qt::CaseInsensitive ) == 0;
	if ( !isStat && !isScol )
		return false;

	if ( isScol && input.modelPath.trimmed().isEmpty() )
		return true;

	if ( !std::isfinite( input.boundsRadiusFo4 ) || input.boundsRadiusFo4 < LodOccluderConfig::kMinBoundsRadiusFo4 )
		return false;

	return lodOccluderIsEligibleModelPath( input.modelPath );
}

bool lodOccluderIsEligibleOpaqueMaterial( bool alphaTested, bool transmissive )
{
	return !alphaTested && !transmissive;
}

LodOccluderMesh lodOccluderBuildMesh( const std::vector<float> & triCornersXyz, const LodOccluderConfig & cfg )
{
	LodOccluderMesh out;
	const int rawTriCount = int( triCornersXyz.size() / 9 );
	if ( rawTriCount < cfg.minTrianglesToEmit || cfg.maxTriangles <= 0 || cfg.maxVertices < 3 )
		return out;

	const int maxVerts = std::min( cfg.maxVertices, 65535 );

	struct Cand {
		int triIdx;
		float area;
	};
	std::vector<Cand> cands;
	cands.reserve( std::min( rawTriCount, cfg.maxTriangles ) );

	for ( int t = 0; t < rawTriCount; t++ ) {
		const float * p = triCornersXyz.data() + size_t( t ) * 9;
		if ( !isFinite3( p[0], p[1], p[2] ) || !isFinite3( p[3], p[4], p[5] ) || !isFinite3( p[6], p[7], p[8] ) )
			continue;
		const float abx = p[3] - p[0], aby = p[4] - p[1], abz = p[5] - p[2];
		const float acx = p[6] - p[0], acy = p[7] - p[1], acz = p[8] - p[2];
		const float cx = aby * acz - abz * acy;
		const float cy = abz * acx - abx * acz;
		const float cz = abx * acy - aby * acx;
		const float area = 0.5f * std::sqrt( cx * cx + cy * cy + cz * cz );
		if ( area >= cfg.minTriangleAreaSqFo4 )
			cands.push_back( { t, area } );
	}

	if ( int( cands.size() ) < cfg.minTrianglesToEmit )
		return out;

	if ( int( cands.size() ) > cfg.maxTriangles ) {
		std::nth_element( cands.begin(), cands.begin() + cfg.maxTriangles, cands.end(),
			[]( const Cand & a, const Cand & b ) { return a.area > b.area; } );
		cands.resize( size_t( cfg.maxTriangles ) );
		std::sort( cands.begin(), cands.end(),
			[]( const Cand & a, const Cand & b ) { return a.area > b.area; } );
	}

	const float invQuantum = ( std::isfinite( cfg.weldQuantumFo4 ) && cfg.weldQuantumFo4 > 0.0f )
		? ( 1.0f / cfg.weldQuantumFo4 ) : 0.0f;

	std::unordered_map<WeldKey, quint16, WeldKeyHash> vertMap;
	vertMap.reserve( std::min( int( cands.size() * 2 ), maxVerts ) );
	out.vertices.reserve( size_t( std::min( int( cands.size() * 2 ), maxVerts ) ) * 3 );
	out.indices.reserve( cands.size() * 3 );

	for ( const Cand & c : cands ) {
		const float * p = triCornersXyz.data() + size_t( c.triIdx ) * 9;
		const WeldKey ka = quantiseVert( p[0], p[1], p[2], invQuantum );
		const WeldKey kb = quantiseVert( p[3], p[4], p[5], invQuantum );
		const WeldKey kc = quantiseVert( p[6], p[7], p[8], invQuantum );
		if ( ka == kb || kb == kc || kc == ka )
			continue;

		int newVerts = 0;
		if ( vertMap.find( ka ) == vertMap.end() ) newVerts++;
		if ( vertMap.find( kb ) == vertMap.end() ) newVerts++;
		if ( vertMap.find( kc ) == vertMap.end() ) newVerts++;
		if ( out.vertexCount() + newVerts > maxVerts )
			break;

		auto intern = [&]( const WeldKey & k, float x, float y, float z ) -> quint16 {
			auto it = vertMap.find( k );
			if ( it != vertMap.end() )
				return it->second;
			const quint16 id = quint16( out.vertexCount() );
			out.vertices.push_back( x );
			out.vertices.push_back( y );
			out.vertices.push_back( z );
			vertMap.emplace( k, id );
			return id;
		};

		const quint16 ia = intern( ka, p[0], p[1], p[2] );
		const quint16 ib = intern( kb, p[3], p[4], p[5] );
		const quint16 ic = intern( kc, p[6], p[7], p[8] );
		if ( ia == ib || ib == ic || ic == ia )
			continue;

		out.indices.push_back( ia );
		out.indices.push_back( ib );
		out.indices.push_back( ic );
	}

	if ( out.triangleCount() < cfg.minTrianglesToEmit ) {
		out.vertices.clear();
		out.indices.clear();
	}
	return out;
}

bool lodOccluderWrite( const QString & path, const std::vector<LodOccluderCellEntry> & cells, QString * errorOut )
{
	auto fail = [&]( const QString & msg ) {
		if ( errorOut ) *errorOut = msg;
		return false;
	};

	quint32 totalVerts = 0;
	quint32 totalIndices = 0;
	for ( const LodOccluderCellEntry & c : cells ) {
		totalVerts += quint32( c.mesh.vertexCount() );
		totalIndices += quint32( c.mesh.indices.size() );
	}

	const qsizetype payloadBytes = qsizetype( cells.size() ) * kLodOccCellRecordBytes
		+ qsizetype( totalVerts ) * 12
		+ qsizetype( totalIndices ) * 2;
	QByteArray buf( kLodOccHeaderBytes + payloadBytes, '\0' );

	int dirOff = kLodOccHeaderBytes;
	int vertOff = dirOff + int( cells.size() ) * kLodOccCellRecordBytes;
	int idxOff = vertOff + int( totalVerts ) * 12;

	quint32 curVert = 0;
	quint32 curIdx = 0;
	for ( const LodOccluderCellEntry & c : cells ) {
		const quint32 nv = quint32( c.mesh.vertexCount() );
		const quint32 ni = quint32( c.mesh.indices.size() );
		float bmin[3] = { c.aabbMin[0], c.aabbMin[1], c.aabbMin[2] };
		float bmax[3] = { c.aabbMax[0], c.aabbMax[1], c.aabbMax[2] };
		if ( nv > 0 && bmin[0] == 0.0f && bmax[0] == 0.0f && bmin[1] == 0.0f && bmax[1] == 0.0f ) {
			bmin[0] = bmax[0] = c.mesh.vertices[0];
			bmin[1] = bmax[1] = c.mesh.vertices[1];
			bmin[2] = bmax[2] = c.mesh.vertices[2];
			for ( quint32 v = 1; v < nv; v++ ) {
				for ( int k = 0; k < 3; k++ ) {
					const float val = c.mesh.vertices[size_t( v ) * 3 + k];
					if ( val < bmin[k] ) bmin[k] = val;
					if ( val > bmax[k] ) bmax[k] = val;
				}
			}
		}

		putLE<qint16>( buf, dirOff + 0, c.cellX );
		putLE<qint16>( buf, dirOff + 2, c.cellY );
		putFloatLE( buf, dirOff + 4, bmin[0] );
		putFloatLE( buf, dirOff + 8, bmin[1] );
		putFloatLE( buf, dirOff + 12, bmin[2] );
		putFloatLE( buf, dirOff + 16, bmax[0] );
		putFloatLE( buf, dirOff + 20, bmax[1] );
		putFloatLE( buf, dirOff + 24, bmax[2] );
		putLE<quint32>( buf, dirOff + 28, curVert );
		putLE<quint32>( buf, dirOff + 32, nv );
		putLE<quint32>( buf, dirOff + 36, curIdx );
		putLE<quint32>( buf, dirOff + 40, ni );
		dirOff += kLodOccCellRecordBytes;

		for ( quint32 v = 0; v < nv; v++ ) {
			putFloatLE( buf, vertOff + 0, c.mesh.vertices[size_t( v ) * 3 + 0] );
			putFloatLE( buf, vertOff + 4, c.mesh.vertices[size_t( v ) * 3 + 1] );
			putFloatLE( buf, vertOff + 8, c.mesh.vertices[size_t( v ) * 3 + 2] );
			vertOff += 12;
		}
		for ( quint32 i = 0; i < ni; i++ ) {
			putLE<quint16>( buf, idxOff, c.mesh.indices[i] );
			idxOff += 2;
		}
		curVert += nv;
		curIdx += ni;
	}

	const quint32 crc = crc32Bytes( reinterpret_cast<const uchar *>( buf.constData() ) + kLodOccHeaderBytes,
		size_t( payloadBytes ) );
	putLE<quint32>( buf, 0, kLodOccMagic );
	putLE<quint32>( buf, 4, kLodOccVersion );
	putLE<quint32>( buf, 8, quint32( cells.size() ) );
	putLE<quint32>( buf, 12, totalVerts );
	putLE<quint32>( buf, 16, totalIndices );
	putLE<quint32>( buf, 20, crc );
	putLE<quint32>( buf, 24, 0u );
	putLE<quint32>( buf, 28, 0u );

	QFile f( path );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QStringLiteral( "cannot open %1 for write" ).arg( path ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write on %1" ).arg( path ) );
	return true;
}

bool lodOccluderRead( const QString & path, std::vector<LodOccluderCellEntry> & cellsOut, QString * errorOut )
{
	cellsOut.clear();
	auto fail = [&]( const QString & msg ) {
		if ( errorOut ) *errorOut = msg;
		return false;
	};

	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QStringLiteral( "cannot open %1 for read" ).arg( path ) );
	const QByteArray buf = f.readAll();
	if ( buf.size() < kLodOccHeaderBytes )
		return fail( QStringLiteral( "%1 truncated header" ).arg( path ) );

	const uchar * base = reinterpret_cast<const uchar *>( buf.constData() );
	if ( getLE<quint32>( base + 0 ) != kLodOccMagic )
		return fail( QStringLiteral( "%1 bad magic" ).arg( path ) );
	if ( getLE<quint32>( base + 4 ) != kLodOccVersion )
		return fail( QStringLiteral( "%1 unsupported version" ).arg( path ) );

	const quint32 cellCount = getLE<quint32>( base + 8 );
	const quint32 totalVerts = getLE<quint32>( base + 12 );
	const quint32 totalIndices = getLE<quint32>( base + 16 );
	const quint32 storedCrc = getLE<quint32>( base + 20 );

	const qsizetype expectedSize = kLodOccHeaderBytes
		+ qsizetype( cellCount ) * kLodOccCellRecordBytes
		+ qsizetype( totalVerts ) * 12
		+ qsizetype( totalIndices ) * 2;
	if ( buf.size() != expectedSize )
		return fail( QStringLiteral( "%1 size mismatch (%2 != %3)" ).arg( path ).arg( buf.size() ).arg( expectedSize ) );

	const quint32 actualCrc = crc32Bytes( base + kLodOccHeaderBytes, size_t( expectedSize - kLodOccHeaderBytes ) );
	if ( actualCrc != storedCrc )
		return fail( QStringLiteral( "%1 CRC mismatch" ).arg( path ) );

	const uchar * dirBase = base + kLodOccHeaderBytes;
	const uchar * vertBase = dirBase + qsizetype( cellCount ) * kLodOccCellRecordBytes;
	const uchar * idxBase = vertBase + qsizetype( totalVerts ) * 12;

	cellsOut.resize( cellCount );
	for ( quint32 ci = 0; ci < cellCount; ci++ ) {
		const uchar * rec = dirBase + qsizetype( ci ) * kLodOccCellRecordBytes;
		LodOccluderCellEntry & e = cellsOut[ci];
		e.cellX = getLE<qint16>( rec + 0 );
		e.cellY = getLE<qint16>( rec + 2 );
		e.aabbMin[0] = getFloatLE( rec + 4 );
		e.aabbMin[1] = getFloatLE( rec + 8 );
		e.aabbMin[2] = getFloatLE( rec + 12 );
		e.aabbMax[0] = getFloatLE( rec + 16 );
		e.aabbMax[1] = getFloatLE( rec + 20 );
		e.aabbMax[2] = getFloatLE( rec + 24 );
		const quint32 firstVert = getLE<quint32>( rec + 28 );
		const quint32 nv = getLE<quint32>( rec + 32 );
		const quint32 firstIdx = getLE<quint32>( rec + 36 );
		const quint32 ni = getLE<quint32>( rec + 40 );
		if ( firstVert + nv > totalVerts || firstIdx + ni > totalIndices )
			return fail( QStringLiteral( "%1 cell %2 range out of bounds" ).arg( path ).arg( ci ) );

		e.mesh.vertices.resize( size_t( nv ) * 3 );
		for ( quint32 v = 0; v < nv; v++ ) {
			const uchar * vp = vertBase + qsizetype( firstVert + v ) * 12;
			e.mesh.vertices[size_t( v ) * 3 + 0] = getFloatLE( vp + 0 );
			e.mesh.vertices[size_t( v ) * 3 + 1] = getFloatLE( vp + 4 );
			e.mesh.vertices[size_t( v ) * 3 + 2] = getFloatLE( vp + 8 );
		}
		e.mesh.indices.resize( ni );
		for ( quint32 i = 0; i < ni; i++ )
			e.mesh.indices[i] = getLE<quint16>( idxBase + qsizetype( firstIdx + i ) * 2 );
	}
	return true;
}

int lodOccluderRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// 1. Eligibility filters
	LodOccluderRefInput bldg;
	bldg.baseType = QStringLiteral( "STAT" );
	bldg.modelPath = QStringLiteral( "Architecture\\Buildings\\BldWall01.nif" );
	bldg.boundsRadiusFo4 = 512.0f;
	check( lodOccluderIsEligibleRef( bldg ), "eligible opaque STAT building" );

	LodOccluderRefInput fence = bldg;
	fence.modelPath = QStringLiteral( "SetDressing\\ChainlinkFence01.nif" );
	check( !lodOccluderIsEligibleRef( fence ), "reject chainlink fence" );

	LodOccluderRefInput tree = bldg;
	tree.modelPath = QStringLiteral( "Landscape\\Trees\\TreeMaple01.nif" );
	check( !lodOccluderIsEligibleRef( tree ), "reject tree foliage" );

	LodOccluderRefInput smallProp = bldg;
	smallProp.boundsRadiusFo4 = 50.0f;
	check( !lodOccluderIsEligibleRef( smallProp ), "reject small static < 2.5m" );

	check( lodOccluderIsEligibleOpaqueMaterial( false, false ), "opaque material accepted" );
	check( !lodOccluderIsEligibleOpaqueMaterial( true, false ), "alpha-tested material rejected" );
	check( !lodOccluderIsEligibleOpaqueMaterial( false, true ), "transmissive material rejected" );

	// 2. Build mesh: 12-triangle box (1000 u cube) + tiny sliver triangle that must be filtered out
	std::vector<float> tris;
	auto pushTri = [&]( float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2, float z2 ) {
		tris.insert( tris.end(), { x0, y0, z0, x1, y1, z1, x2, y2, z2 } );
	};
	const float s = 1000.0f;
	// 6 faces * 2 tris = 12 tris, with slight 0.1 u jitter that must weld cleanly on 1.4 u grid to 8 verts
	pushTri( 0, 0, 0, s, 0, 0, s, s, 0 );       pushTri( 0.1f, 0, 0, s, s, 0, 0, s, 0 );
	pushTri( 0, 0, s, s, s, s, s, 0, s );       pushTri( 0, 0, s, 0, s, s, s, s, s );
	pushTri( 0, 0, 0, 0, 0, s, s, 0, s );       pushTri( 0, 0, 0, s, 0, s, s, 0, 0 );
	pushTri( 0, s, 0, s, s, s, 0, s, s );       pushTri( 0, s, 0, s, s, 0, s, s, s );
	pushTri( 0, 0, 0, 0, s, s, 0, 0, s );       pushTri( 0, 0, 0, 0, s, 0, 0, s, s );
	pushTri( s, 0, 0, s, 0, s, s, s, s );       pushTri( s, 0, 0, s, s, s, s, s, 0 );
	// Tiny sliver (< 0.04 m^2)
	pushTri( 500, 500, 500, 501, 500, 500, 500, 501, 500 );

	const LodOccluderMesh mesh = lodOccluderBuildMesh( tris );
	check( mesh.triangleCount() == 12, "box preserves 12 large tris and drops sliver" );
	check( mesh.vertexCount() == 8, "0.1u jitter welds to 8 cube corners" );

	// 3. Budget cap test
	LodOccluderConfig tightCfg;
	tightCfg.maxTriangles = 6;
	const LodOccluderMesh capped = lodOccluderBuildMesh( tris, tightCfg );
	check( capped.triangleCount() == 6, "maxTriangles cap enforced" );

	// 4. Binary .lodocc write + read roundtrip + CRC verification
	QTemporaryDir tmp;
	check( tmp.isValid(), "temp dir valid" );
	const QString occPath = tmp.path() + QStringLiteral( "/test.lodocc" );
	std::vector<LodOccluderCellEntry> inCells( 1 );
	inCells[0].cellX = -5;
	inCells[0].cellY = 12;
	inCells[0].mesh = mesh;
	QString err;
	check( lodOccluderWrite( occPath, inCells, &err ), "lodOccluderWrite ok" );
	std::vector<LodOccluderCellEntry> outCells;
	check( lodOccluderRead( occPath, outCells, &err ), "lodOccluderRead ok" );
	check( outCells.size() == 1 && outCells[0].cellX == -5 && outCells[0].cellY == 12
		&& outCells[0].mesh.vertices == mesh.vertices && outCells[0].mesh.indices == mesh.indices,
		"lodocc roundtrip bit-exact" );

	// 5. Corrupt byte triggers CRC failure
	{
		QFile f( occPath );
		if ( f.open( QIODevice::ReadWrite ) ) {
			f.seek( kLodOccHeaderBytes + 2 );
			char b = 0;
			f.read( &b, 1 );
			b ^= 0x55;
			f.seek( kLodOccHeaderBytes + 2 );
			f.write( &b, 1 );
			f.close();
		}
		std::vector<LodOccluderCellEntry> bad;
		QString badErr;
		check( !lodOccluderRead( occPath, bad, &badErr ), "corrupted lodocc rejected by CRC" );
	}

	logOut += ( fails == 0 ) ? QStringLiteral( "PASS lodOccluderRunSelfTest\n" ) : QStringLiteral( "FAIL lodOccluderRunSelfTest\n" );
	return fails == 0 ? 0 : 1;
}
