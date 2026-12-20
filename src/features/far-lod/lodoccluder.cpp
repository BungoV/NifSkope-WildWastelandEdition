#include "lodoccluder.h"
#include "include/fslod_format.h"
#include "lodofile.h"
#include "lodifile.h"
#include "lodvfile.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>
#include <unordered_map>

namespace {

constexpr quint32 kLodOccMagic = FsLod::kLodOccMagic;
constexpr quint32 kLodOccVersionV1 = FsLod::kLodOccVersionV1;
constexpr quint32 kLodOccVersionV2 = FsLod::kLodOccVersionV2;
constexpr quint32 kLodOccVersion = FsLod::kLodOccVersion;
constexpr qsizetype kLodOccHeaderBytes = qsizetype( sizeof( FsLod::LodOccHeader ) );
constexpr qsizetype kLodOccCellRecordBytes = qsizetype( sizeof( FsLod::LodOccCellRecord ) );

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

inline quint32 crc32Bytes( const uchar * data, size_t len )
{
	return lodvCrc32( data, qsizetype( len ) );
}

template <typename T>
void putLE( QByteArray & buf, qsizetype off, T v )
{
	qToLittleEndian<T>( v, reinterpret_cast<uchar *>( buf.data() + off ) );
}

template <typename T>
T getLE( const uchar * p )
{
	return qFromLittleEndian<T>( p );
}

inline void putFloatLE( QByteArray & buf, qsizetype off, float v )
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

bool lodOccluderIsEligibleModelPath( const QString & modelPath, bool allowLodPath )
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
		if ( allowLodPath && ( std::strcmp( tok, "_lod" ) == 0 || std::strcmp( tok, "/lod/" ) == 0 || std::strcmp( tok, "/lodsettings/" ) == 0 ) )
			continue;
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
		return out;
	}

	// Conservative inward-normal shrinking (-0.08 m default) so thin walls/parapets
	// never peek outside the true silhouette and cause false Hi-Z occlusion at oblique angles.
	if ( cfg.inwardShrinkFo4 > 0.0f && out.vertexCount() > 0 && out.triangleCount() > 0 ) {
		const int nv = out.vertexCount();
		const int nt = out.triangleCount();
		std::vector<float> vnorm( size_t( nv ) * 3u, 0.0f );
		for ( int t = 0; t < nt; t++ ) {
			const int ia = int( out.indices[size_t( t ) * 3u + 0u] );
			const int ib = int( out.indices[size_t( t ) * 3u + 1u] );
			const int ic = int( out.indices[size_t( t ) * 3u + 2u] );
			const float * a = out.vertices.data() + size_t( ia ) * 3u;
			const float * b = out.vertices.data() + size_t( ib ) * 3u;
			const float * c = out.vertices.data() + size_t( ic ) * 3u;
			const float abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
			const float acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
			const float nx = aby * acz - abz * acy;
			const float ny = abz * acx - abx * acz;
			const float nz = abx * acy - aby * acx;
			for ( int idx : { ia, ib, ic } ) {
				vnorm[size_t( idx ) * 3u + 0u] += nx;
				vnorm[size_t( idx ) * 3u + 1u] += ny;
				vnorm[size_t( idx ) * 3u + 2u] += nz;
			}
		}
		for ( int v = 0; v < nv; v++ ) {
			const float nx = vnorm[size_t( v ) * 3u + 0u];
			const float ny = vnorm[size_t( v ) * 3u + 1u];
			const float nz = vnorm[size_t( v ) * 3u + 2u];
			const float len = std::sqrt( nx * nx + ny * ny + nz * nz );
			if ( len > 1e-6f ) {
				const float s = cfg.inwardShrinkFo4 / len;
				out.vertices[size_t( v ) * 3u + 0u] -= nx * s;
				out.vertices[size_t( v ) * 3u + 1u] -= ny * s;
				out.vertices[size_t( v ) * 3u + 2u] -= nz * s;
			}
		}
	}
	return out;
}

bool lodOccluderWrite( const QString & path, const std::vector<LodOccluderCellEntry> & cells, QString * errorOut )
{
	auto fail = [&]( const QString & msg ) {
		if ( errorOut ) *errorOut = msg;
		return false;
	};

	struct EncodedCell {
		qint16 cellX = 0;
		qint16 cellY = 0;
		float bmin[3] = { 0.0f, 0.0f, 0.0f };
		float bmax[3] = { 0.0f, 0.0f, 0.0f };
		std::vector<quint16> deltaVerts; // 3 * nv mod-65536 deltas in first-use order
		std::vector<quint8> varintIdx;   // high-water-mark LEB128 varint indices
		quint32 nv = 0;
		quint32 ni = 0;
	};

	std::vector<EncodedCell> encoded;
	encoded.reserve( cells.size() );
	quint32 totalVerts = 0;
	quint32 totalIndices = 0;
	quint32 totalIdxBytes = 0;

	for ( const LodOccluderCellEntry & c : cells ) {
		EncodedCell ec;
		ec.cellX = c.cellX;
		ec.cellY = c.cellY;
		const quint32 origNv = quint32( c.mesh.vertexCount() );
		const quint32 ni = quint32( c.mesh.indices.size() );
		ec.ni = ni;

		// Reorder vertices into monotonic first-use order along triangle indices
		std::vector<qint32> remap( origNv, -1 );
		std::vector<quint32> order;
		order.reserve( origNv );
		std::vector<quint16> remappedIdx;
		remappedIdx.reserve( ni );
		for ( quint32 i = 0; i < ni; i++ ) {
			const quint16 oldIdx = c.mesh.indices[i];
			if ( oldIdx >= origNv )
				return fail( QStringLiteral( "occluder vertex index out of range" ) );
			qint32 mapped = remap[oldIdx];
			if ( mapped < 0 ) {
				mapped = qint32( order.size() );
				remap[oldIdx] = mapped;
				order.push_back( oldIdx );
			}
			remappedIdx.push_back( quint16( mapped ) );
		}
		const quint32 nv = quint32( order.size() );
		ec.nv = nv;

		ec.bmin[0] = c.aabbMin[0]; ec.bmin[1] = c.aabbMin[1]; ec.bmin[2] = c.aabbMin[2];
		ec.bmax[0] = c.aabbMax[0]; ec.bmax[1] = c.aabbMax[1]; ec.bmax[2] = c.aabbMax[2];
		if ( nv > 0 ) {
			const quint32 v0 = order[0];
			for ( int k = 0; k < 3; k++ )
				ec.bmin[k] = ec.bmax[k] = c.mesh.vertices[size_t( v0 ) * 3 + k];
			for ( quint32 v = 1; v < nv; v++ ) {
				const quint32 ov = order[v];
				for ( int k = 0; k < 3; k++ ) {
					const float val = c.mesh.vertices[size_t( ov ) * 3 + k];
					if ( val < ec.bmin[k] ) ec.bmin[k] = val;
					if ( val > ec.bmax[k] ) ec.bmax[k] = val;
				}
			}
		}

		// Quantize vertices to uint16 cell-local AABB + lossless mod-65536 delta from previous vertex
		ec.deltaVerts.resize( size_t( nv ) * 3u );
		const float ext[3] = { ec.bmax[0] - ec.bmin[0], ec.bmax[1] - ec.bmin[1], ec.bmax[2] - ec.bmin[2] };
		quint16 prev[3] = { 0u, 0u, 0u };
		for ( quint32 v = 0; v < nv; v++ ) {
			const quint32 ov = order[v];
			for ( int k = 0; k < 3; k++ ) {
				const float val = c.mesh.vertices[size_t( ov ) * 3 + k];
				const quint16 q = ( ext[k] > 1e-6f )
					? quint16( std::clamp( int( std::lround( ( ( val - ec.bmin[k] ) / ext[k] ) * 65535.0f ) ), 0, 65535 ) )
					: 0u;
				ec.deltaVerts[size_t( v ) * 3u + k] = quint16( q - prev[k] );
				prev[k] = q;
			}
		}

		// High-water-mark delta + unsigned LEB128 varint index encoding (100% lossless)
		ec.varintIdx.reserve( ni + ni / 4u );
		quint32 highWater = 0u;
		for ( quint32 i = 0; i < ni; i++ ) {
			const quint32 idx = remappedIdx[i];
			quint32 code = 0u;
			if ( idx == highWater ) {
				code = 0u;
				highWater++;
			} else {
				code = highWater - idx;
			}
			while ( code >= 0x80u ) {
				ec.varintIdx.push_back( quint8( ( code & 0x7Fu ) | 0x80u ) );
				code >>= 7;
			}
			ec.varintIdx.push_back( quint8( code ) );
		}

		totalVerts += nv;
		totalIndices += ni;
		totalIdxBytes += quint32( ec.varintIdx.size() );
		encoded.push_back( std::move( ec ) );
	}

	const qsizetype payloadBytes = qsizetype( encoded.size() ) * kLodOccCellRecordBytes
		+ qsizetype( totalVerts ) * 6
		+ qsizetype( totalIdxBytes );
	QByteArray buf( kLodOccHeaderBytes + payloadBytes, '\0' );

	qsizetype dirOff = kLodOccHeaderBytes;
	qsizetype vertOff = dirOff + qsizetype( encoded.size() ) * kLodOccCellRecordBytes;
	qsizetype idxOff = vertOff + qsizetype( totalVerts ) * 6;

	quint32 curVert = 0;
	quint32 curIdxByte = 0;
	for ( const EncodedCell & ec : encoded ) {
		putLE<qint16>( buf, dirOff + 0, ec.cellX );
		putLE<qint16>( buf, dirOff + 2, ec.cellY );
		putFloatLE( buf, dirOff + 4, ec.bmin[0] );
		putFloatLE( buf, dirOff + 8, ec.bmin[1] );
		putFloatLE( buf, dirOff + 12, ec.bmin[2] );
		putFloatLE( buf, dirOff + 16, ec.bmax[0] );
		putFloatLE( buf, dirOff + 20, ec.bmax[1] );
		putFloatLE( buf, dirOff + 24, ec.bmax[2] );
		putLE<quint32>( buf, dirOff + 28, curVert );
		putLE<quint32>( buf, dirOff + 32, ec.nv );
		putLE<quint32>( buf, dirOff + 36, curIdxByte );
		putLE<quint32>( buf, dirOff + 40, ec.ni );
		dirOff += kLodOccCellRecordBytes;

		for ( quint32 v = 0; v < ec.nv; v++ ) {
			for ( int k = 0; k < 3; k++ )
				putLE<quint16>( buf, vertOff + k * 2, ec.deltaVerts[size_t( v ) * 3u + k] );
			vertOff += 6;
		}
		if ( !ec.varintIdx.empty() ) {
			std::memcpy( buf.data() + idxOff, ec.varintIdx.data(), ec.varintIdx.size() );
			idxOff += qsizetype( ec.varintIdx.size() );
		}
		curVert += ec.nv;
		curIdxByte += quint32( ec.varintIdx.size() );
	}

	const quint32 crc = crc32Bytes( reinterpret_cast<const uchar *>( buf.constData() ) + kLodOccHeaderBytes,
		size_t( payloadBytes ) );
	putLE<quint32>( buf, 0, kLodOccMagic );
	putLE<quint32>( buf, 4, kLodOccVersion );
	putLE<quint32>( buf, 8, quint32( encoded.size() ) );
	putLE<quint32>( buf, 12, totalVerts );
	putLE<quint32>( buf, 16, totalIndices );
	putLE<quint32>( buf, 20, crc );
	putLE<quint32>( buf, 24, totalIdxBytes );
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
	const quint32 ver = getLE<quint32>( base + 4 );
	if ( ver != kLodOccVersionV1 && ver != kLodOccVersionV2 && ver != kLodOccVersion )
		return fail( QStringLiteral( "%1 unsupported version" ).arg( path ) );
	const qsizetype vertStride = ( ver >= kLodOccVersionV2 ) ? 6 : 12;

	const quint32 cellCount = getLE<quint32>( base + 8 );
	const quint32 totalVerts = getLE<quint32>( base + 12 );
	const quint32 totalIndices = getLE<quint32>( base + 16 );
	const quint32 storedCrc = getLE<quint32>( base + 20 );
	const qsizetype idxSectionBytes = ( ver == kLodOccVersion )
		? qsizetype( getLE<quint32>( base + 24 ) )
		: qsizetype( totalIndices ) * 2;

	const qsizetype expectedSize = kLodOccHeaderBytes
		+ qsizetype( cellCount ) * kLodOccCellRecordBytes
		+ qsizetype( totalVerts ) * vertStride
		+ idxSectionBytes;
	if ( buf.size() != expectedSize )
		return fail( QStringLiteral( "%1 size mismatch (%2 != %3)" ).arg( path ).arg( buf.size() ).arg( expectedSize ) );

	const quint32 actualCrc = crc32Bytes( base + kLodOccHeaderBytes, size_t( expectedSize - kLodOccHeaderBytes ) );
	if ( actualCrc != storedCrc )
		return fail( QStringLiteral( "%1 CRC mismatch" ).arg( path ) );

	const uchar * dirBase = base + kLodOccHeaderBytes;
	const uchar * vertBase = dirBase + qsizetype( cellCount ) * kLodOccCellRecordBytes;
	const uchar * idxBase = vertBase + qsizetype( totalVerts ) * vertStride;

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
		if ( firstVert + nv > totalVerts )
			return fail( QStringLiteral( "%1 cell %2 vert range out of bounds" ).arg( path ).arg( ci ) );

		e.mesh.vertices.resize( size_t( nv ) * 3 );
		if ( ver == kLodOccVersion ) {
			const float ext[3] = { e.aabbMax[0] - e.aabbMin[0], e.aabbMax[1] - e.aabbMin[1], e.aabbMax[2] - e.aabbMin[2] };
			quint16 acc[3] = { 0u, 0u, 0u };
			for ( quint32 v = 0; v < nv; v++ ) {
				const uchar * vp = vertBase + qsizetype( firstVert + v ) * 6;
				for ( int k = 0; k < 3; k++ ) {
					acc[k] = quint16( acc[k] + getLE<quint16>( vp + k * 2 ) );
					e.mesh.vertices[size_t( v ) * 3 + k] = e.aabbMin[k] + ( float( acc[k] ) / 65535.0f ) * ext[k];
				}
			}
		} else if ( ver == kLodOccVersionV2 ) {
			const float ext[3] = { e.aabbMax[0] - e.aabbMin[0], e.aabbMax[1] - e.aabbMin[1], e.aabbMax[2] - e.aabbMin[2] };
			for ( quint32 v = 0; v < nv; v++ ) {
				const uchar * vp = vertBase + qsizetype( firstVert + v ) * 6;
				for ( int k = 0; k < 3; k++ )
					e.mesh.vertices[size_t( v ) * 3 + k] = e.aabbMin[k] + ( float( getLE<quint16>( vp + k * 2 ) ) / 65535.0f ) * ext[k];
			}
		} else {
			for ( quint32 v = 0; v < nv; v++ ) {
				const uchar * vp = vertBase + qsizetype( firstVert + v ) * 12;
				e.mesh.vertices[size_t( v ) * 3 + 0] = getFloatLE( vp + 0 );
				e.mesh.vertices[size_t( v ) * 3 + 1] = getFloatLE( vp + 4 );
				e.mesh.vertices[size_t( v ) * 3 + 2] = getFloatLE( vp + 8 );
			}
		}

		e.mesh.indices.resize( ni );
		if ( ver == kLodOccVersion ) {
			qsizetype pos = qsizetype( firstIdx );
			quint32 highWater = 0u;
			for ( quint32 i = 0; i < ni; i++ ) {
				quint32 code = 0u;
				quint32 shift = 0u;
				while ( true ) {
					if ( pos >= idxSectionBytes || shift > 28u )
						return fail( QStringLiteral( "%1 cell %2 truncated varint index" ).arg( path ).arg( ci ) );
					const quint8 b = idxBase[pos++];
					code |= quint32( b & 0x7Fu ) << shift;
					if ( ( b & 0x80u ) == 0u ) break;
					shift += 7u;
				}
				quint32 idx = 0u;
				if ( code == 0u ) {
					idx = highWater++;
				} else {
					if ( code > highWater )
						return fail( QStringLiteral( "%1 cell %2 corrupt HWM index" ).arg( path ).arg( ci ) );
					idx = highWater - code;
				}
				if ( idx >= nv )
					return fail( QStringLiteral( "%1 cell %2 decoded index out of bounds" ).arg( path ).arg( ci ) );
				e.mesh.indices[i] = quint16( idx );
			}
		} else {
			if ( firstIdx + ni > totalIndices )
				return fail( QStringLiteral( "%1 cell %2 idx range out of bounds" ).arg( path ).arg( ci ) );
			for ( quint32 i = 0; i < ni; i++ )
				e.mesh.indices[i] = getLE<quint16>( idxBase + qsizetype( firstIdx + i ) * 2 );
		}
	}
	return true;
}

bool lodOccluderBakeFromFiles( const QString & lodoPath, const QString & lodiPath, const QString & outPath,
	const LodOccluderConfig & cfg, QString * summaryOut, QString * errorOut )
{
	LodoHeader oh;
	LodoLibrary lib;
	QString err;
	if ( !lodoRead( lodoPath, &oh, &lib, false, &err ) ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodoRead failed: %1" ).arg( err );
		return false;
	}
	LodiHeader ih;
	LodiTable table;
	if ( !lodiRead( lodiPath, &ih, &table, false, &err ) ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodiRead failed: %1" ).arg( err );
		return false;
	}

	// Precompute per-mesh eligibility and decoded level-0 opaque triangle list
	const size_t nMeshes = lib.meshes.size();
	std::vector<std::vector<float>> meshTris( nMeshes );
	std::vector<bool> meshEligible( nMeshes, false );
	for ( size_t mi = 0; mi < nMeshes; mi++ ) {
		const LodoMesh & m = lib.meshes[mi];
		QString modelPath;
		if ( m.modelStringOffset < lib.strings.size() )
			modelPath = QString::fromUtf8( lib.strings.constData() + m.modelStringOffset );
		if ( !modelPath.isEmpty() && !lodOccluderIsEligibleModelPath( modelPath, true ) )
			continue;
		const quint32 cCount = m.clusterCount;
		auto & tris = meshTris[mi];
		for ( quint32 c = 0; c < cCount && ( m.clusterFirst + c ) < lib.clusters.size(); c++ ) {
			const quint32 ci = m.clusterFirst + c;
			// Wave 302: Check level == 0 per cluster instead of assuming all L0 clusters precede L1+ across multi-material meshes
			if ( ci < lib.clusterLods.size() && lib.clusterLods[ci].level != 0 )
				continue;
			const LodoCluster & cl = lib.clusters[ci];
			if ( cl.materialId < lib.materials.size() ) {
				const LodoMaterial & mat = lib.materials[cl.materialId];
				if ( mat.alphaThreshold != 0 || ( mat.flags & LODO_MAT_TREE ) )
					continue;
			}
			const quint32 idxBase = ci * quint32( LODO_CLUSTER_MAX_TRIS ) * 3u;
			for ( quint32 t = 0; t < cl.triangleCount; t++ ) {
				if ( idxBase + t * 3u + 2u >= lib.localIndices.size() )
					break;
				quint32 vis[3];
				bool triOk = true;
				for ( int k = 0; k < 3; k++ ) {
					vis[k] = cl.vertexBase + lib.localIndices[idxBase + t * 3u + k];
					if ( vis[k] >= lib.vertices.size() ) { triOk = false; break; }
				}
				if ( !triOk ) continue;
				for ( int k = 0; k < 3; k++ ) {
					const LodoVertex & lv = lib.vertices[vis[k]];
					tris.push_back( m.aabbMin[0] + ( float( lv.pos[0] ) / 65535.0f ) * m.aabbExtent[0] );
					tris.push_back( m.aabbMin[1] + ( float( lv.pos[1] ) / 65535.0f ) * m.aabbExtent[1] );
					tris.push_back( m.aabbMin[2] + ( float( lv.pos[2] ) / 65535.0f ) * m.aabbExtent[2] );
				}
			}
		}
		if ( tris.size() >= 9 )
			meshEligible[mi] = true;
	}

	const int cols = int( ih.chunkEast ) - int( ih.chunkWest ) + 1;
	const int rows = int( ih.chunkNorth ) - int( ih.chunkSouth ) + 1;
	struct CellKey {
		qint16 x, y;
		bool operator==( const CellKey & o ) const { return x == o.x && y == o.y; }
	};
	struct CellKeyHash {
		size_t operator()( const CellKey & k ) const noexcept
		{
			return size_t( ( quint32( quint16( k.x ) ) << 16 ) | quint32( quint16( k.y ) ) );
		}
	};
	std::unordered_map<CellKey, std::vector<float>, CellKeyHash> cellTris;
	quint64 instVisited = 0, instEligible = 0;

	for ( int r = 0; r < rows; r++ ) {
		const int cy = int( ih.chunkNorth ) - r;
		for ( int c = 0; c < cols; c++ ) {
			const int cx = int( ih.chunkWest ) + c;
			const size_t ci = size_t( r ) * size_t( cols ) + size_t( c );
			if ( ci >= table.chunks.size() )
				continue;
			const LodiChunk & ch = table.chunks[ci];
			if ( ch.instanceCount == 0 )
				continue;
			const float chunkOriginX = float( cx ) * LODI_CHUNK_UNITS;
			const float chunkOriginY = float( cy ) * LODI_CHUNK_UNITS;
			for ( quint32 i = 0; i < ch.instanceCount; i++ ) {
				const quint32 ii = ch.instanceFirst + i;
				if ( ii >= table.instances.size() )
					break;
				instVisited++;
				const LodiInstance & inst = table.instances[ii];
				if ( inst.seed != 0 || inst.baseId >= lib.bases.size() )
					continue;
				const LodoBase & base = lib.bases[inst.baseId];
				if ( base.flags & LODO_BASE_TREE )
					continue;
				const float scale = lodiScaleValue( inst.scale, inst.flags );
				if ( base.boundRadius * scale < LodOccluderConfig::kMinBoundsRadiusFo4 )
					continue;
				quint16 mid = LODO_NO_MESH;
				for ( int s = 0; s < 4 && mid == LODO_NO_MESH; s++ )
					if ( base.rep[s] != LODO_NO_MESH )
						mid = base.rep[s];
				if ( mid == LODO_NO_MESH || mid >= nMeshes || !meshEligible[mid] )
					continue;
				instEligible++;

				const float wx = chunkOriginX + ( float( inst.pos[0] ) / 65535.0f ) * LODI_CHUNK_UNITS;
				const float wy = chunkOriginY + ( float( inst.pos[1] ) / 65535.0f ) * LODI_CHUNK_UNITS;
				const float wz = ch.zMin + ( float( inst.pos[2] ) / 65535.0f ) * ch.zExtent;
				float q[4], rot[9];
				lodiUnpackRotation( inst.rot, q, rot );

				const qint16 cellX = qint16( std::floor( wx / 4096.0f ) );
				const qint16 cellY = qint16( std::floor( wy / 4096.0f ) );
				auto & dst = cellTris[{ cellX, cellY }];
				const auto & src = meshTris[mid];
				const size_t baseOff = dst.size();
				dst.resize( baseOff + src.size() );
				for ( size_t p = 0; p + 2 < src.size(); p += 3 ) {
					const float lx = src[p + 0] * scale;
					const float ly = src[p + 1] * scale;
					const float lz = src[p + 2] * scale;
					dst[baseOff + p + 0] = rot[0] * lx + rot[1] * ly + rot[2] * lz + wx;
					dst[baseOff + p + 1] = rot[3] * lx + rot[4] * ly + rot[5] * lz + wy;
					dst[baseOff + p + 2] = rot[6] * lx + rot[7] * ly + rot[8] * lz + wz;
				}
			}
		}
	}

	// Wave 306: Parallelize per-cell occluder mesh building across hardware threads
	struct CellWork {
		CellKey key;
		std::vector<float> * tris;
		LodOccluderMesh built;
	};
	std::vector<CellWork> work;
	work.reserve( cellTris.size() );
	for ( auto & kv : cellTris )
		work.push_back( { kv.first, &kv.second, {} } );

	const unsigned int hwThreads = std::max( 1u, std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( work.size() ) ) );
	auto runRange = [&]( size_t i0, size_t i1 ) {
		for ( size_t i = i0; i < i1; i++ )
			work[i].built = lodOccluderBuildMesh( *work[i].tris, cfg );
	};
	if ( hwThreads <= 1u || work.size() < 4u ) {
		runRange( 0, work.size() );
	} else {
		std::vector<std::thread> threads;
		threads.reserve( hwThreads );
		for ( unsigned int t = 0; t < hwThreads; t++ ) {
			const size_t i0 = ( work.size() * t ) / hwThreads;
			const size_t i1 = ( work.size() * ( t + 1u ) ) / hwThreads;
			if ( i0 < i1 )
				threads.emplace_back( runRange, i0, i1 );
		}
		for ( auto & th : threads ) th.join();
	}

	std::vector<LodOccluderCellEntry> cells;
	cells.reserve( work.size() );
	quint64 totalTris = 0, totalVerts = 0;
	for ( auto & w : work ) {
		if ( w.built.empty() )
			continue;
		totalTris += quint64( w.built.triangleCount() );
		totalVerts += quint64( w.built.vertexCount() );
		LodOccluderCellEntry e;
		e.cellX = w.key.x;
		e.cellY = w.key.y;
		e.mesh = std::move( w.built );
		cells.push_back( std::move( e ) );
	}
	std::sort( cells.begin(), cells.end(), []( const LodOccluderCellEntry & a, const LodOccluderCellEntry & b ) {
		return a.cellY != b.cellY ? a.cellY < b.cellY : a.cellX < b.cellX;
	} );

	if ( !lodOccluderWrite( outPath, cells, errorOut ) )
		return false;

	if ( summaryOut ) {
		*summaryOut = QStringLiteral( "lodocc: cells=%1 tris=%2 verts=%3 inst=%4/%5 out=%6" )
			.arg( cells.size() ).arg( totalTris ).arg( totalVerts )
			.arg( instEligible ).arg( instVisited ).arg( outPath );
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
	bool vertsClose = ( outCells.size() == 1 && outCells[0].mesh.vertices.size() == mesh.vertices.size() );
	if ( vertsClose ) {
		for ( size_t vi = 0; vi < mesh.vertices.size(); vi++ )
			if ( std::fabs( outCells[0].mesh.vertices[vi] - mesh.vertices[vi] ) > 0.02f ) { vertsClose = false; break; }
	}
	check( outCells.size() == 1 && outCells[0].cellX == -5 && outCells[0].cellY == 12
		&& vertsClose && outCells[0].mesh.indices == mesh.indices,
		"lodocc v2 uint16 quantized roundtrip accurate (<0.02 u) & index-exact" );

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
