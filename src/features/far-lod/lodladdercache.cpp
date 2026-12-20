#include "lodladdercache.h"
#include "lodvfile.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <cstring>

namespace {

#pragma pack( push, 1 )
struct CacheHeader {
	quint32 magic;
	quint32 version;
	quint64 contentHash;
	quint32 clusterCount;
	quint32 vertexCount;
	quint32 localIndexBytes;
	quint32 colourCount;
	quint32 payloadCrc32;
	quint32 reserved;
};
#pragma pack( pop )
static_assert( sizeof( CacheHeader ) == 40, "CacheHeader must be 40 bytes" );

QString entryPath( const QString & dir, quint64 key )
{
	return QDir( dir ).filePath( QString( "%1.lldc" ).arg( key, 16, 16, QChar( '0' ) ) );
}

} // namespace

quint64 lodLadderCacheComputeKey( const QString & modelPath,
	const void * srcVertBytes, size_t srcVertLen,
	const void * srcIdxBytes, size_t srcIdxLen,
	bool ladderFoliage, float silhouetteMin, quint8 ladderGroup )
{
	quint64 h = Q_UINT64_C( 0xCBF29CE484222325 );
	const QByteArray p = modelPath.toLower().toUtf8();
	h = lodoFnv1a64( p.constData(), size_t( p.size() ), h );
	if ( srcVertBytes && srcVertLen > 0 )
		h = lodoFnv1a64( srcVertBytes, srcVertLen, h );
	if ( srcIdxBytes && srcIdxLen > 0 )
		h = lodoFnv1a64( srcIdxBytes, srcIdxLen, h );
	const quint8 f = ladderFoliage ? 1u : 0u;
	h = lodoFnv1a64( &f, sizeof( f ), h );
	h = lodoFnv1a64( &silhouetteMin, sizeof( silhouetteMin ), h );
	h = lodoFnv1a64( &ladderGroup, sizeof( ladderGroup ), h );
	return h;
}

bool lodLadderCacheSave( const QString & cacheDir, const LodLadderCacheEntry & entry, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	if ( cacheDir.isEmpty() || entry.contentHash == 0 )
		return fail( QStringLiteral( "lodLadderCacheSave: empty dir or zero hash" ) );
	if ( entry.clusterLods.size() != entry.clusters.size() )
		return fail( QStringLiteral( "lodLadderCacheSave: clusterLods mismatch" ) );
	if ( !QDir().mkpath( cacheDir ) )
		return fail( QString( "lodLadderCacheSave: cannot create %1" ).arg( cacheDir ) );

	const size_t szMeta = sizeof( LodoMesh );
	const size_t szCl = entry.clusters.size() * sizeof( LodoCluster );
	const size_t szClLod = entry.clusterLods.size() * sizeof( LodoClusterLod );
	const size_t szIdx = entry.localIndices.size();
	const size_t szVert = entry.vertices.size() * sizeof( LodoVertex );
	const size_t szCol = entry.colours.size() * sizeof( quint32 );
	const size_t payloadBytes = szMeta + szCl + szClLod + szIdx + szVert + szCol;

	QByteArray buf( qsizetype( sizeof( CacheHeader ) + payloadBytes ), Qt::Uninitialized );
	char * p = buf.data() + sizeof( CacheHeader );
	std::memcpy( p, &entry.meshMeta, szMeta ); p += szMeta;
	if ( szCl ) { std::memcpy( p, entry.clusters.data(), szCl ); p += szCl; }
	if ( szClLod ) { std::memcpy( p, entry.clusterLods.data(), szClLod ); p += szClLod; }
	if ( szIdx ) { std::memcpy( p, entry.localIndices.data(), szIdx ); p += szIdx; }
	if ( szVert ) { std::memcpy( p, entry.vertices.data(), szVert ); p += szVert; }
	if ( szCol ) { std::memcpy( p, entry.colours.data(), szCol ); p += szCol; }

	CacheHeader hdr{};
	hdr.magic = LOD_LADDER_CACHE_MAGIC;
	hdr.version = LOD_LADDER_CACHE_VERSION;
	hdr.contentHash = entry.contentHash;
	hdr.clusterCount = quint32( entry.clusters.size() );
	hdr.vertexCount = quint32( entry.vertices.size() );
	hdr.localIndexBytes = quint32( entry.localIndices.size() );
	hdr.colourCount = quint32( entry.colours.size() );
	hdr.payloadCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( CacheHeader ) ), payloadBytes );
	hdr.reserved = 0;
	std::memcpy( buf.data(), &hdr, sizeof( CacheHeader ) );

	QFile f( entryPath( cacheDir, entry.contentHash ) );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( f.fileName() ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodLadderCacheLoad( const QString & cacheDir, quint64 contentHash, LodLadderCacheEntry & entryOut, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( entryPath( cacheDir, contentHash ) );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QStringLiteral( "cache miss" ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( CacheHeader ) + sizeof( LodoMesh ) )
		return fail( QStringLiteral( "cache entry truncated" ) );

	CacheHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( CacheHeader ) );
	if ( hdr.magic != LOD_LADDER_CACHE_MAGIC || hdr.version != LOD_LADDER_CACHE_VERSION
		|| hdr.contentHash != contentHash || hdr.reserved != 0 )
		return fail( QStringLiteral( "cache header mismatch" ) );

	const size_t szMeta = sizeof( LodoMesh );
	const size_t szCl = size_t( hdr.clusterCount ) * sizeof( LodoCluster );
	const size_t szClLod = size_t( hdr.clusterCount ) * sizeof( LodoClusterLod );
	const size_t szIdx = size_t( hdr.localIndexBytes );
	const size_t szVert = size_t( hdr.vertexCount ) * sizeof( LodoVertex );
	const size_t szCol = size_t( hdr.colourCount ) * sizeof( quint32 );
	const size_t wantPayload = szMeta + szCl + szClLod + szIdx + szVert + szCol;
	if ( size_t( buf.size() ) != sizeof( CacheHeader ) + wantPayload )
		return fail( QStringLiteral( "cache payload size mismatch" ) );

	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( CacheHeader ) ), wantPayload );
	if ( crc != hdr.payloadCrc32 )
		return fail( QStringLiteral( "cache payload CRC32 mismatch" ) );

	entryOut = LodLadderCacheEntry{};
	entryOut.contentHash = hdr.contentHash;
	const char * p = buf.constData() + sizeof( CacheHeader );
	std::memcpy( &entryOut.meshMeta, p, szMeta ); p += szMeta;
	entryOut.clusters.resize( hdr.clusterCount );
	if ( szCl ) { std::memcpy( entryOut.clusters.data(), p, szCl ); p += szCl; }
	entryOut.clusterLods.resize( hdr.clusterCount );
	if ( szClLod ) { std::memcpy( entryOut.clusterLods.data(), p, szClLod ); p += szClLod; }
	entryOut.localIndices.resize( hdr.localIndexBytes );
	if ( szIdx ) { std::memcpy( entryOut.localIndices.data(), p, szIdx ); p += szIdx; }
	entryOut.vertices.resize( hdr.vertexCount );
	if ( szVert ) { std::memcpy( entryOut.vertices.data(), p, szVert ); p += szVert; }
	entryOut.colours.resize( hdr.colourCount );
	if ( szCol ) { std::memcpy( entryOut.colours.data(), p, szCol ); p += szCol; }
	return true;
}

int lodLadderCacheRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	const float vA[3] = { 1.0f, 2.0f, 3.0f };
	const quint16 iA[3] = { 0, 1, 2 };
	const quint64 k1 = lodLadderCacheComputeKey( QStringLiteral( "meshes/test.nif" ), vA, sizeof( vA ), iA, sizeof( iA ), false, 0.70f, 4 );
	const quint64 k2 = lodLadderCacheComputeKey( QStringLiteral( "MESHES/TEST.NIF" ), vA, sizeof( vA ), iA, sizeof( iA ), false, 0.70f, 4 );
	const quint64 k3 = lodLadderCacheComputeKey( QStringLiteral( "meshes/test.nif" ), vA, sizeof( vA ), iA, sizeof( iA ), true, 0.70f, 4 );
	check( k1 == k2 && k1 != k3, "lodLadderCacheComputeKey case-insensitive & knob-sensitive" );

	const QString tmpDir = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_ladder_cache_test" );
	LodLadderCacheEntry e{};
	e.contentHash = k1;
	e.meshMeta.clusterCount = 1;
	e.meshMeta.levelCount = 2;
	e.clusters.resize( 1 );
	e.clusters[0].vertexCount = 3;
	e.clusterLods.resize( 1 );
	e.clusterLods[0].geometricError = 1.25f;
	e.localIndices.assign( LODO_LOCAL_INDEX_BYTES, LODO_LOCAL_INDEX_NONE );
	e.localIndices[0] = 0; e.localIndices[1] = 1; e.localIndices[2] = 2;
	e.vertices.resize( 3 );
	e.vertices[2].pos[0] = 42424u;

	QString err;
	check( lodLadderCacheSave( tmpDir, e, &err ), "lodLadderCacheSave writes CRC32-verified .lldc" );
	LodLadderCacheEntry loaded{};
	check( lodLadderCacheLoad( tmpDir, k1, loaded, &err ) && loaded.vertices.size() == 3 && loaded.vertices[2].pos[0] == 42424u,
		"lodLadderCacheLoad bit-exact cache hit" );

	// Tamper 1 byte -> must refuse
	QFile tf( entryPath( tmpDir, k1 ) );
	if ( tf.open( QIODevice::ReadWrite ) ) {
		QByteArray b = tf.readAll();
		b[b.size() - 1] = char( b[b.size() - 1] ^ 0x33u );
		tf.seek( 0 );
		tf.write( b );
		tf.close();
	}
	LodLadderCacheEntry bad{};
	check( !lodLadderCacheLoad( tmpDir, k1, bad, &err ), "lodLadderCacheLoad refuses CRC32-tampered .lldc" );
	QFile::remove( entryPath( tmpDir, k1 ) );
	return fails;
}
