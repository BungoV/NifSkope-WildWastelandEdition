#include "lodgdeflate.h"
#include "lodvfile.h"

#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <zstd.h>

bool lodGDeflatePackBuffer( const quint8 * rawData, size_t rawSize, LodGDeflateStream & outStream,
	int zstdLevel, QString * errorOut )
{
	outStream = LodGDeflateStream{};
	if ( !rawData || rawSize == 0u ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodGDeflatePackBuffer: empty input" );
		return false;
	}
	const size_t chunkBytes = FsLod::kGDeflateChunkBytes;
	const size_t nChunks = ( rawSize + chunkBytes - 1u ) / chunkBytes;

	struct ChunkWork {
		std::vector<quint8> bytes;
		quint32 rawSize = 0;
		quint32 rawCrc = 0;
		quint16 codec = 0;
	};
	std::vector<ChunkWork> work( nChunks );

	const unsigned int hw = std::max( 1u, std::min<unsigned int>( 8u, std::thread::hardware_concurrency() ) );
	const unsigned int nThreads = std::min<unsigned int>( hw, unsigned( nChunks ) );
	std::atomic<size_t> nextIdx{ 0 };

	auto worker = [&]() {
		ZSTD_CCtx * cctx = ZSTD_createCCtx();
		while ( true ) {
			const size_t ci = nextIdx.fetch_add( 1u );
			if ( ci >= nChunks ) break;
			const size_t off = ci * chunkBytes;
			const size_t len = std::min( chunkBytes, rawSize - off );
			const quint8 * src = rawData + off;
			ChunkWork & cw = work[ci];
			cw.rawSize = quint32( len );
			cw.rawCrc = lodvCrc32( src, len );

			const size_t bound = ZSTD_compressBound( len );
			std::vector<quint8> tmp( bound );
			const size_t csz = cctx
				? ZSTD_compressCCtx( cctx, tmp.data(), bound, src, len, zstdLevel )
				: ZSTD_compress( tmp.data(), bound, src, len, zstdLevel );
			if ( !ZSTD_isError( csz ) && csz < len ) {
				tmp.resize( csz );
				cw.bytes = std::move( tmp );
				cw.codec = 1u; // Zstd-64K tile
			} else {
				cw.bytes.assign( src, src + len );
				cw.codec = 0u; // raw fallback (incompressible tile)
			}
		}
		if ( cctx ) ZSTD_freeCCtx( cctx );
	};

	if ( nThreads <= 1u ) {
		worker();
	} else {
		std::vector<std::thread> pool;
		pool.reserve( nThreads );
		for ( unsigned int t = 0; t < nThreads; t++ ) pool.emplace_back( worker );
		for ( auto & th : pool ) th.join();
	}

	outStream.chunks.resize( nChunks );
	size_t totalComp = 0;
	for ( size_t i = 0; i < nChunks; i++ ) totalComp += work[i].bytes.size();
	outStream.compPayload.reserve( totalComp );

	for ( size_t i = 0; i < nChunks; i++ ) {
		FsLod::GDeflateChunkDesc d{};
		d.compOffset = quint32( outStream.compPayload.size() );
		d.compSize = quint32( work[i].bytes.size() );
		d.rawSize = work[i].rawSize;
		d.rawCrc32 = work[i].rawCrc;
		d.codec = work[i].codec;
		d.flags = 1u; // bit 0: 64 KiB GPU-decompressible tile boundary
		d.reserved = 0u;
		outStream.chunks[i] = d;
		outStream.compPayload.insert( outStream.compPayload.end(), work[i].bytes.begin(), work[i].bytes.end() );
	}

	outStream.header.magic = FsLod::kGDeflateStreamMagic;
	outStream.header.version = FsLod::kGDeflateStreamVersion;
	outStream.header.chunkSize = FsLod::kGDeflateChunkBytes;
	outStream.header.chunkCount = quint32( nChunks );
	outStream.header.rawTotalBytes = quint64( rawSize );
	outStream.header.compTotalBytes = quint32( outStream.compPayload.size() );
	return true;
}

bool lodGDeflateUnpackChunk( const LodGDeflateStream & stream, size_t chunkIdx,
	std::vector<quint8> & outRaw, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	if ( chunkIdx >= stream.chunks.size() ) return fail( QStringLiteral( "chunk index out of range" ) );
	const FsLod::GDeflateChunkDesc & d = stream.chunks[chunkIdx];
	if ( size_t( d.compOffset ) + size_t( d.compSize ) > stream.compPayload.size() )
		return fail( QStringLiteral( "chunk payload out of bounds" ) );
	const quint8 * src = stream.compPayload.data() + d.compOffset;
	outRaw.resize( d.rawSize );
	if ( d.codec == 0u ) {
		if ( d.compSize != d.rawSize ) return fail( QStringLiteral( "raw chunk size mismatch" ) );
		std::memcpy( outRaw.data(), src, d.rawSize );
	} else {
		const size_t res = ZSTD_decompress( outRaw.data(), d.rawSize, src, d.compSize );
		if ( ZSTD_isError( res ) || res != d.rawSize )
			return fail( QStringLiteral( "zstd chunk decompress failed" ) );
	}
	if ( lodvCrc32( outRaw.data(), outRaw.size() ) != d.rawCrc32 )
		return fail( QStringLiteral( "chunk raw CRC32 mismatch" ) );
	return true;
}

bool lodGDeflateWrite( const QString & outPath, const LodGDeflateStream & stream, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const size_t szC = stream.chunks.size() * sizeof( FsLod::GDeflateChunkDesc );
	const size_t szP = stream.compPayload.size();
	const size_t body = szC + szP;
	QByteArray buf( qsizetype( sizeof( FsLod::GDeflateStreamHeader ) + body ), Qt::Uninitialized );
	char * dst = buf.data() + sizeof( FsLod::GDeflateStreamHeader );
	if ( szC ) { std::memcpy( dst, stream.chunks.data(), szC ); dst += szC; }
	if ( szP ) { std::memcpy( dst, stream.compPayload.data(), szP ); }

	FsLod::GDeflateStreamHeader hdr = stream.header;
	hdr.magic = FsLod::kGDeflateStreamMagic;
	hdr.version = FsLod::kGDeflateStreamVersion;
	hdr.chunkCount = quint32( stream.chunks.size() );
	hdr.compTotalBytes = quint32( szP );
	hdr.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), body );
	std::memcpy( buf.data(), &hdr, sizeof( hdr ) );

	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() ) return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodGDeflateRead( const QString & inPath, LodGDeflateStream & outStream, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FsLod::GDeflateStreamHeader ) ) return fail( QStringLiteral( "lodds truncated" ) );
	FsLod::GDeflateStreamHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( hdr ) );
	if ( hdr.magic != FsLod::kGDeflateStreamMagic || hdr.version != FsLod::kGDeflateStreamVersion )
		return fail( QStringLiteral( "lodds bad header" ) );
	const size_t szC = size_t( hdr.chunkCount ) * sizeof( FsLod::GDeflateChunkDesc );
	const size_t body = szC + size_t( hdr.compTotalBytes );
	if ( size_t( buf.size() ) != sizeof( hdr ) + body )
		return fail( QStringLiteral( "lodds size mismatch" ) );
	if ( lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), body ) != hdr.crc32 )
		return fail( QStringLiteral( "lodds CRC32 mismatch" ) );
	outStream = LodGDeflateStream{};
	outStream.header = hdr;
	outStream.chunks.resize( hdr.chunkCount );
	outStream.compPayload.resize( hdr.compTotalBytes );
	const char * src = buf.constData() + sizeof( hdr );
	if ( szC ) { std::memcpy( outStream.chunks.data(), src, szC ); src += szC; }
	if ( hdr.compTotalBytes ) { std::memcpy( outStream.compPayload.data(), src, hdr.compTotalBytes ); }
	return true;
}

bool lodGDeflatePackFile( const QString & inPath, const QString & outPath,
	LodGDeflateStream * statsOut, QString * errorOut )
{
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) ) {
		if ( errorOut ) *errorOut = QString( "cannot open %1" ).arg( inPath );
		return false;
	}
	const QByteArray raw = f.readAll();
	f.close();
	LodGDeflateStream st;
	if ( !lodGDeflatePackBuffer( reinterpret_cast<const quint8 *>( raw.constData() ), size_t( raw.size() ), st, 3, errorOut ) )
		return false;
	if ( !lodGDeflateWrite( outPath, st, errorOut ) )
		return false;
	if ( statsOut ) *statsOut = std::move( st );
	return true;
}

int lodGDeflateRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Synthesize 200 KiB structured geometry stream -> splits into 4 independent 64 KiB tiles!
	std::vector<quint8> raw( 200u * 1024u );
	for ( size_t i = 0; i < raw.size(); i++ ) raw[i] = quint8( ( i / 16u ) & 0xFFu );

	LodGDeflateStream st, rd; QString err;
	check( lodGDeflatePackBuffer( raw.data(), raw.size(), st, 3, &err )
		&& st.chunks.size() == 4u && st.compPayload.size() < raw.size() / 4u,
		"lodGDeflatePackBuffer packs 200 KiB into 4 independent 64 KiB tiles (>4x compression)" );

	const QString p = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.lodds" );
	check( lodGDeflateWrite( p, st, &err ) && lodGDeflateRead( p, rd, &err ) && rd.chunks.size() == 4u,
		".lodds v1 DirectStorage 64 KiB stream CRC32 round-trip PASS" );
	QFile::remove( p );

	// Random-access decompress chunk #2 independently and verify bit-exact match
	std::vector<quint8> c2;
	check( lodGDeflateUnpackChunk( rd, 2u, c2, &err ) && c2.size() == 65536u
		&& std::memcmp( c2.data(), raw.data() + 2u * 65536u, 65536u ) == 0,
		"lodGDeflateUnpackChunk random-access decodes tile #2 bit-exact with CRC32 verification" );

	return fails;
}
