#include "lodbundle.h"
#include "lodofile.h"
#include "lodvfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <cstring>
#include <zstd.h>

namespace {

inline quint64 alignUp4096( quint64 v )
{
	return ( v + 4095ULL ) & ~4095ULL;
}

//! Lossless 16-bit byte-plane transpose: splits [b0,b1,b2,b3,...] into [b0,b2,...][b1,b3,...]
//! so 16-bit height/position arrays group high bytes together for tighter Zstd compression.
QByteArray transpose16Forward( const QByteArray & in )
{
	const size_t n = size_t( in.size() );
	const size_t half = n / 2u;
	const size_t oddBase = n - half; // ceil(n/2)
	QByteArray out( in.size(), Qt::Uninitialized );
	const uchar * src = reinterpret_cast<const uchar *>( in.constData() );
	uchar * dstEven = reinterpret_cast<uchar *>( out.data() );
	uchar * dstOdd = dstEven + oddBase;
	for ( size_t i = 0; i < half; i++ ) {
		dstEven[i] = src[i * 2u];
		dstOdd[i] = src[i * 2u + 1u];
	}
	if ( n & 1u )
		dstEven[half] = src[n - 1u];
	return out;
}

QByteArray transpose16Inverse( const QByteArray & in )
{
	const size_t n = size_t( in.size() );
	const size_t half = n / 2u;
	const size_t oddBase = n - half;
	QByteArray out( in.size(), Qt::Uninitialized );
	const uchar * srcEven = reinterpret_cast<const uchar *>( in.constData() );
	const uchar * srcOdd = srcEven + oddBase;
	uchar * dst = reinterpret_cast<uchar *>( out.data() );
	for ( size_t i = 0; i < half; i++ ) {
		dst[i * 2u] = srcEven[i];
		dst[i * 2u + 1u] = srcOdd[i];
	}
	if ( n & 1u )
		dst[n - 1u] = srcEven[half];
	return out;
}

bool readFileIfPresent( const QString & dirA, const QString & dirB, const QString & fileName,
	QByteArray & outBytes, quint64 & legacyAcc )
{
	QString p = QDir( dirA ).filePath( fileName );
	if ( !QFileInfo::exists( p ) && !dirB.isEmpty() )
		p = QDir( dirB ).filePath( fileName );
	if ( !QFileInfo::exists( p ) )
		return false;
	QFile f( p );
	if ( !f.open( QIODevice::ReadOnly ) )
		return false;
	outBytes = f.readAll();
	f.close();
	legacyAcc += quint64( outBytes.size() );
	return !outBytes.isEmpty();
}

// Extract compact `.lodo` metadata (materials + bases + string blob ONLY — drops redundant 16-tri vertices/clusters
// because `MSLT` .lodml v3 already carries all self-contained 64-tri VisBuffer meshlets + DAG + BVH8!)
bool buildCompactLodoMetadata( const QString & lodoPath, QByteArray & outBytes, quint64 & legacyLodoBytes )
{
	QFileInfo fi( lodoPath );
	if ( !fi.exists() ) return false;
	legacyLodoBytes += quint64( fi.size() );

	LodoHeader oh{}; LodoLibrary lib; QString e;
	if ( !lodoRead( lodoPath, &oh, &lib, false, &e ) )
		return false;

	const quint32 matCount = quint32( lib.materials.size() );
	const quint32 baseCount = quint32( lib.bases.size() );
	const quint32 strBytes = quint32( lib.strings.size() );
	const size_t szMat = lib.materials.size() * sizeof( LodoMaterial );
	const size_t szBase = lib.bases.size() * sizeof( LodoBase );
	outBytes.resize( qsizetype( 12u + szMat + szBase + strBytes ) );
	char * dst = outBytes.data();
	std::memcpy( dst + 0, &matCount, 4 );
	std::memcpy( dst + 4, &baseCount, 4 );
	std::memcpy( dst + 8, &strBytes, 4 );
	dst += 12;
	if ( szMat )  { std::memcpy( dst, lib.materials.data(), szMat ); dst += szMat; }
	if ( szBase ) { std::memcpy( dst, lib.bases.data(), szBase ); dst += szBase; }
	if ( strBytes ) { std::memcpy( dst, lib.strings.constData(), strBytes ); }
	return true;
}

} // namespace

void LodTaggedBundle::clear( quint32 bundleKind )
{
	header = FsLod::TaggedBundleHeader{};
	header.magic = FsLod::kBundleMagic;
	header.version = FsLod::kBundleVersion;
	header.bundleKind = bundleKind;
	header.flags = 1u;
	sections.clear();
	m_pending.clear();
	filePath.clear();
}

void LodTaggedBundle::addSection( quint32 tag4cc, const QByteArray & payload, quint32 flags )
{
	m_pending.push_back( { tag4cc, flags, payload } );
}

bool LodTaggedBundle::write( const QString & outPath, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	sections.clear();
	sections.resize( m_pending.size() );
	std::vector<QByteArray> stored( m_pending.size() );

	quint64 curOff = alignUp4096( sizeof( FsLod::TaggedBundleHeader )
		+ quint64( sections.size() ) * sizeof( FsLod::TaggedSectionEntry ) );
	ZSTD_CCtx * cctx = ZSTD_createCCtx();
	if ( cctx ) {
		ZSTD_CCtx_setParameter( cctx, ZSTD_c_compressionLevel, 9 );
		ZSTD_CCtx_setParameter( cctx, ZSTD_c_enableLongDistanceMatching, 1 );
		ZSTD_CCtx_setParameter( cctx, ZSTD_c_nbWorkers, 4 );
	}
	for ( size_t i = 0; i < m_pending.size(); i++ ) {
		const QByteArray & raw = m_pending[i].bytes;
		const size_t rawLen = size_t( raw.size() );
		quint32 secFlags = m_pending[i].flags & ~3u;
		QByteArray outPayload = raw;

		// Compress section with Zstd-9 + Long-Distance Matching (and auto-test lossless 16-bit byte-plane transpose
		// on 16-bit heavy sections like LODL/LODI/LOCC, picking whichever is smaller!)
		if ( rawLen >= 256u ) {
			const size_t bound = ZSTD_compressBound( rawLen );
			QByteArray comp( qsizetype( bound ), Qt::Uninitialized );
			const size_t csz = cctx
				? ZSTD_compress2( cctx, comp.data(), bound, raw.constData(), rawLen )
				: ZSTD_compress( comp.data(), bound, raw.constData(), rawLen, 9 );
			size_t bestSz = ( !ZSTD_isError( csz ) && csz * 100u < rawLen * 95u ) ? csz : 0u;
			if ( bestSz > 0u ) {
				comp.resize( qsizetype( bestSz ) );
				outPayload = std::move( comp );
				secFlags |= 1u;
			}
			const quint32 tag = m_pending[i].tag;
			if ( ( tag == FsLod::kTagLodl || tag == FsLod::kTagLodi || tag == FsLod::kTagLocc ) && rawLen >= 4096u ) {
				const QByteArray tr = transpose16Forward( raw );
				QByteArray compT( qsizetype( bound ), Qt::Uninitialized );
				const size_t cszT = cctx
					? ZSTD_compress2( cctx, compT.data(), bound, tr.constData(), rawLen )
					: ZSTD_compress( compT.data(), bound, tr.constData(), rawLen, 9 );
				const size_t cmpAgainst = ( bestSz > 0u ) ? bestSz : ( rawLen * 95u / 100u );
				if ( !ZSTD_isError( cszT ) && cszT < cmpAgainst ) {
					compT.resize( qsizetype( cszT ) );
					outPayload = std::move( compT );
					secFlags |= 3u; // bit 0 = Zstd, bit 1 = 16-bit byte-plane transpose
				}
			}
		}

		FsLod::TaggedSectionEntry & se = sections[i];
		se.tag = m_pending[i].tag;
		se.flags = secFlags;
		se.dataOffset = curOff;
		se.dataSize = quint64( outPayload.size() );
		se.dataCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( raw.constData() ), rawLen );
		se.rawSize = quint32( rawLen );
		curOff = alignUp4096( curOff + se.dataSize );
		stored[i] = std::move( outPayload );
	}
	if ( cctx ) ZSTD_freeCCtx( cctx );

	header.magic = FsLod::kBundleMagic;
	header.version = FsLod::kBundleVersion;
	header.sectionCount = quint32( sections.size() );
	header.flags = 1u;
	header.tocCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( sections.data() ),
		sections.size() * sizeof( FsLod::TaggedSectionEntry ) );

	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	const QByteArray zeroPad( 4096, '\0' );
	if ( f.write( reinterpret_cast<const char *>( &header ), sizeof( header ) ) != sizeof( header ) )
		return fail( QStringLiteral( "short header write" ) );
	if ( !sections.empty() ) {
		const qint64 tocBytes = qint64( sections.size() * sizeof( FsLod::TaggedSectionEntry ) );
		if ( f.write( reinterpret_cast<const char *>( sections.data() ), tocBytes ) != tocBytes )
			return fail( QStringLiteral( "short toc write" ) );
	}
	for ( size_t i = 0; i < stored.size(); i++ ) {
		const qint64 pos = f.pos();
		const qint64 want = qint64( sections[i].dataOffset );
		if ( want > pos && f.write( zeroPad.constData(), want - pos ) != ( want - pos ) )
			return fail( QStringLiteral( "short pad write" ) );
		const QByteArray & b = stored[i];
		if ( !b.isEmpty() && f.write( b ) != b.size() )
			return fail( QStringLiteral( "short section write" ) );
	}
	f.close();
	filePath = outPath;
	return true;
}

bool LodTaggedBundle::open( const QString & inPath, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QString( "cannot open %1" ).arg( inPath ) );
	FsLod::TaggedBundleHeader hdr{};
	if ( f.read( reinterpret_cast<char *>( &hdr ), sizeof( hdr ) ) != sizeof( hdr ) )
		return fail( QStringLiteral( "fslod header truncated" ) );
	if ( hdr.magic != FsLod::kBundleMagic || hdr.version != FsLod::kBundleVersion )
		return fail( QStringLiteral( "fslod bad header" ) );
	std::vector<FsLod::TaggedSectionEntry> secs( hdr.sectionCount );
	const qint64 szToc = qint64( secs.size() * sizeof( FsLod::TaggedSectionEntry ) );
	if ( szToc > 0 && f.read( reinterpret_cast<char *>( secs.data() ), szToc ) != szToc )
		return fail( QStringLiteral( "fslod toc truncated" ) );
	f.close();
	if ( lodvCrc32( reinterpret_cast<const quint8 *>( secs.data() ), size_t( szToc ) ) != hdr.tocCrc32 )
		return fail( QStringLiteral( "fslod toc CRC32 mismatch" ) );
	filePath = inPath;
	header = hdr;
	sections = std::move( secs );
	return true;
}

const FsLod::TaggedSectionEntry * LodTaggedBundle::findSection( quint32 tag4cc ) const
{
	for ( const FsLod::TaggedSectionEntry & s : sections )
		if ( s.tag == tag4cc ) return &s;
	return nullptr;
}

bool LodTaggedBundle::readSection( quint32 tag4cc, QByteArray & outBytes, QString * errorOut ) const
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const FsLod::TaggedSectionEntry * se = findSection( tag4cc );
	if ( !se ) return fail( QStringLiteral( "section not found" ) );
	QFile f( filePath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QStringLiteral( "cannot reopen fslod" ) );
	if ( !f.seek( qint64( se->dataOffset ) ) ) return fail( QStringLiteral( "seek failed" ) );
	QByteArray diskBytes = f.read( qint64( se->dataSize ) );
	f.close();
	if ( quint64( diskBytes.size() ) != se->dataSize ) return fail( QStringLiteral( "short section read" ) );
	if ( se->flags & 1u ) {
		outBytes.resize( qsizetype( se->rawSize ) );
		const size_t res = ZSTD_decompress( outBytes.data(), se->rawSize, diskBytes.constData(), size_t( diskBytes.size() ) );
		if ( ZSTD_isError( res ) || res != se->rawSize )
			return fail( QStringLiteral( "section Zstd decompress failed" ) );
	} else {
		outBytes = std::move( diskBytes );
	}
	if ( se->flags & 2u )
		outBytes = transpose16Inverse( outBytes );
	if ( lodvCrc32( reinterpret_cast<const quint8 *>( outBytes.constData() ), size_t( outBytes.size() ) ) != se->dataCrc32 )
		return fail( QStringLiteral( "section CRC32 mismatch" ) );
	return true;
}

bool lodConsolidateWorldspace( const QString & worldDir, const QString & edid,
	const QString & outDir, const QString & optSidecarDir,
	LodConsolidateStats * statsOut, QString * errorOut )
{
	QDir().mkpath( outDir );
	LodConsolidateStats st{};
	QByteArray buf;

	// 1) <edid>.world.fslod: LODL + LERR + LSDF + LPRB
	LodTaggedBundle bWorld;
	bWorld.clear( FsLod::kBundleKindWorld );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodl" ), buf, st.legacyTotalBytes ) )
		bWorld.addSection( FsLod::kTagLodl, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".loderr" ), buf, st.legacyTotalBytes ) )
		bWorld.addSection( FsLod::kTagLerr, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodsdf" ), buf, st.legacyTotalBytes ) )
		bWorld.addSection( FsLod::kTagLsdf, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodprb" ), buf, st.legacyTotalBytes ) )
		bWorld.addSection( FsLod::kTagLprb, buf );
	const QString worldOut = QDir( outDir ).filePath( edid + QStringLiteral( ".world.fslod" ) );
	if ( !bWorld.write( worldOut, errorOut ) ) return false;
	st.worldFileBytes = quint64( QFileInfo( worldOut ).size() );
	st.worldSections = quint32( bWorld.sections.size() );

	// 2) <edid>.geom.fslod: LOMD (compact .lodo metadata ONLY, 0 dup 16-tri verts!) + MSLT (.lodml v3) + optional LGEO
	LodTaggedBundle bGeom;
	bGeom.clear( FsLod::kBundleKindGeom );
	const QString lodoPath = QDir( worldDir ).filePath( edid + QStringLiteral( ".lodo" ) );
	if ( buildCompactLodoMetadata( lodoPath, buf, st.legacyTotalBytes ) )
		bGeom.addSection( FsLod::kTagLomd, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodml" ), buf, st.legacyTotalBytes ) )
		bGeom.addSection( FsLod::kTagMslt, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodgeo" ), buf, st.legacyTotalBytes ) )
		bGeom.addSection( FsLod::kTagLgeo, buf );
	const QString geomOut = QDir( outDir ).filePath( edid + QStringLiteral( ".geom.fslod" ) );
	if ( !bGeom.write( geomOut, errorOut ) ) return false;
	st.geomFileBytes = quint64( QFileInfo( geomOut ).size() );
	st.geomSections = quint32( bGeom.sections.size() );

	// 3) <edid>.place.fslod: LODI + LOCC + LOEM + LDEP
	LodTaggedBundle bPlace;
	bPlace.clear( FsLod::kBundleKindPlace );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodi" ), buf, st.legacyTotalBytes ) )
		bPlace.addSection( FsLod::kTagLodi, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodocc" ), buf, st.legacyTotalBytes ) )
		bPlace.addSection( FsLod::kTagLocc, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".lodem" ), buf, st.legacyTotalBytes ) )
		bPlace.addSection( FsLod::kTagLoem, buf );
	if ( readFileIfPresent( worldDir, optSidecarDir, edid + QStringLiteral( ".loddep" ), buf, st.legacyTotalBytes ) )
		bPlace.addSection( FsLod::kTagLdep, buf );
	const QString placeOut = QDir( outDir ).filePath( edid + QStringLiteral( ".place.fslod" ) );
	if ( !bPlace.write( placeOut, errorOut ) ) return false;
	st.placeFileBytes = quint64( QFileInfo( placeOut ).size() );
	st.placeSections = quint32( bPlace.sections.size() );

	if ( statsOut ) *statsOut = st;
	return true;
}

bool lodSweepLegacyScratchToBackup( const QString & worldDir, const QString & edid,
	quint32 * movedCountOut, quint64 * movedBytesOut, QString * errorOut )
{
	if ( movedCountOut ) *movedCountOut = 0;
	if ( movedBytesOut ) *movedBytesOut = 0;
	QDir dir( worldDir );
	if ( !dir.exists() ) {
		if ( errorOut ) *errorOut = QStringLiteral( "worldDir does not exist" );
		return false;
	}
	const QString backupPath = dir.filePath( QStringLiteral( "_legacy_backup" ) );
	const QStringList patterns = {
		edid + QStringLiteral( ".*.lodj" ),
		edid + QStringLiteral( ".*.BTO.manifest.txt" ),
		edid + QStringLiteral( ".flat_objects_report.txt" )
	};
	const QFileInfoList files = dir.entryInfoList( patterns, QDir::Files | QDir::NoSymLinks );
	if ( files.isEmpty() )
		return true;
	if ( !QDir().mkpath( backupPath ) ) {
		if ( errorOut ) *errorOut = QStringLiteral( "cannot create _legacy_backup" );
		return false;
	}
	quint32 moved = 0;
	quint64 bytes = 0;
	for ( const QFileInfo & fi : files ) {
		const QString dst = QDir( backupPath ).filePath( fi.fileName() );
		if ( QFile::exists( dst ) ) QFile::remove( dst );
		if ( QFile::rename( fi.absoluteFilePath(), dst ) ) {
			moved++;
			bytes += quint64( fi.size() );
		}
	}
	if ( movedCountOut ) *movedCountOut = moved;
	if ( movedBytesOut ) *movedBytesOut = bytes;
	return true;
}

int lodBundleRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	const QString p = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.geom.fslod" );
	LodTaggedBundle w, r; QString err;
	w.clear( FsLod::kBundleKindGeom );
	w.addSection( FsLod::kTagLomd, QByteArray( "COMPACT_META_NO_16TRI_DUP" ) );
	QByteArray bigMeshlet( 32768, 'M' );
	for ( int i = 0; i < bigMeshlet.size(); i++ ) bigMeshlet[i] = char( ( i / 32 ) & 0x7F );
	w.addSection( FsLod::kTagMslt, bigMeshlet );
	check( w.write( p, &err ) && r.open( p, &err ) && r.sections.size() == 2u
		&& r.header.bundleKind == FsLod::kBundleKindGeom,
		".fslod v1 unified tagged-section container write/open CRC32 PASS" );

	bool aligned = true;
	for ( const auto & s : r.sections )
		if ( ( s.dataOffset % 4096u ) != 0u ) aligned = false;
	const auto * msltSec = r.findSection( FsLod::kTagMslt );
	QByteArray d1, d2;
	check( aligned && msltSec && ( msltSec->flags & 1u ) && msltSec->dataSize < quint64( bigMeshlet.size() ) / 4u
		&& r.readSection( FsLod::kTagLomd, d1, &err ) && d1 == "COMPACT_META_NO_16TRI_DUP"
		&& r.readSection( FsLod::kTagMslt, d2, &err ) && d2 == bigMeshlet,
		".fslod v1 per-section Zstd compression (>4x) + 4096-aligned CRC32 readback PASS" );
	QFile::remove( p );
	return fails;
}
