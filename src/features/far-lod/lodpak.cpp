#include "lodpak.h"
#include "lodvfile.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <cstring>

namespace {

inline quint64 alignUp4096( quint64 v )
{
	return ( v + ( FsLod::kLodPakPageAlign - 1u ) ) & ~quint64( FsLod::kLodPakPageAlign - 1u );
}

bool matchesFilter( const QString & lowerRel, LodPakFilter filter )
{
	if ( lowerRel.endsWith( QLatin1String( ".lodpak" ) ) )
		return false;
	const bool isTex = lowerRel.endsWith( QLatin1String( ".dds" ) );
	switch ( filter ) {
	case LodPakFilter::TexturesOnly:
		return isTex;
	case LodPakFilter::GeometryAndSidecars:
		return !isTex && (
			lowerRel.endsWith( QLatin1String( ".lodl" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodo" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodi" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodml" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodocc" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodgeo" ) )
			|| lowerRel.endsWith( QLatin1String( ".loderr" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodprb" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodsdf" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodem" ) )
			|| lowerRel.endsWith( QLatin1String( ".loddep" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodmt" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodds" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodm" ) )
			|| lowerRel.endsWith( QLatin1String( ".lodh" ) ) );
	case LodPakFilter::AllFiles:
	default:
		return true;
	}
}

} // namespace

quint64 lodPakHashPath( const QString & relPath )
{
	QString norm = relPath.toLower();
	norm.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
	while ( norm.startsWith( QLatin1Char( '/' ) ) ) norm.remove( 0, 1 );
	const QByteArray utf8 = norm.toUtf8();
	quint64 h = 14695981039346656037ULL;
	for ( char ch : utf8 ) {
		h ^= quint64( quint8( ch ) );
		h *= 1099511628211ULL;
	}
	return h;
}

bool lodPakWriteEntries( const QString & outPath,
	const std::vector<std::pair<QString, QByteArray>> & items,
	quint32 headerFlags, LodPakBuildStats * statsOut, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };

	struct SortedItem {
		quint64 hash;
		QByteArray nameUtf8;
		size_t srcIdx;
	};
	std::vector<SortedItem> order;
	order.reserve( items.size() );
	for ( size_t i = 0; i < items.size(); i++ ) {
		QString norm = items[i].first;
		norm.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
		order.push_back( { lodPakHashPath( norm ), norm.toUtf8(), i } );
	}
	std::sort( order.begin(), order.end(), []( const SortedItem & a, const SortedItem & b ) {
		return a.hash < b.hash;
	} );

	QByteArray nameTable;
	std::vector<FsLod::LodPakEntry> entries( order.size() );
	for ( size_t i = 0; i < order.size(); i++ ) {
		entries[i].pathHash = order[i].hash;
		entries[i].nameOffset = quint32( nameTable.size() );
		entries[i].nameLength = quint32( order[i].nameUtf8.size() );
		entries[i].flags = 0u;
		nameTable.append( order[i].nameUtf8 );
		nameTable.append( '\0' );
	}

	const quint64 entriesOff = sizeof( FsLod::LodPakHeader );
	const quint64 namesOff = entriesOff + quint64( entries.size() ) * sizeof( FsLod::LodPakEntry );
	quint64 curDataOff = alignUp4096( namesOff + quint64( nameTable.size() ) );
	quint64 rawTotal = 0;

	for ( size_t i = 0; i < order.size(); i++ ) {
		const QByteArray & bytes = items[order[i].srcIdx].second;
		entries[i].dataOffset = curDataOff;
		entries[i].dataSize = quint64( bytes.size() );
		entries[i].dataCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( bytes.constData() ), size_t( bytes.size() ) );
		rawTotal += quint64( bytes.size() );
		curDataOff = alignUp4096( curDataOff + quint64( bytes.size() ) );
	}

	// Compute TOC CRC32 over LodPakEntry[] + nameTable
	QByteArray tocBuf( qsizetype( entries.size() * sizeof( FsLod::LodPakEntry ) + size_t( nameTable.size() ) ), Qt::Uninitialized );
	if ( !entries.empty() )
		std::memcpy( tocBuf.data(), entries.data(), entries.size() * sizeof( FsLod::LodPakEntry ) );
	if ( !nameTable.isEmpty() )
		std::memcpy( tocBuf.data() + entries.size() * sizeof( FsLod::LodPakEntry ), nameTable.constData(), size_t( nameTable.size() ) );

	FsLod::LodPakHeader hdr{};
	hdr.magic = FsLod::kLodPakMagic;
	hdr.version = FsLod::kLodPakVersion;
	hdr.entryCount = quint32( entries.size() );
	hdr.flags = headerFlags;
	hdr.namesOffset = namesOff;
	hdr.namesBytes = quint32( nameTable.size() );
	hdr.tocCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( tocBuf.constData() ), size_t( tocBuf.size() ) );

	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );

	const QByteArray zeroPad( FsLod::kLodPakPageAlign, '\0' );
	if ( f.write( reinterpret_cast<const char *>( &hdr ), sizeof( hdr ) ) != sizeof( hdr ) )
		return fail( QStringLiteral( "short header write" ) );
	if ( !tocBuf.isEmpty() && f.write( tocBuf ) != tocBuf.size() )
		return fail( QStringLiteral( "short toc write" ) );

	for ( size_t i = 0; i < order.size(); i++ ) {
		const qint64 pos = f.pos();
		const qint64 want = qint64( entries[i].dataOffset );
		if ( want > pos ) {
			const qint64 pad = want - pos;
			if ( f.write( zeroPad.constData(), pad ) != pad )
				return fail( QStringLiteral( "short align pad write" ) );
		}
		const QByteArray & bytes = items[order[i].srcIdx].second;
		if ( !bytes.isEmpty() && f.write( bytes ) != bytes.size() )
			return fail( QStringLiteral( "short entry data write" ) );
	}
	const quint64 finalSize = quint64( f.pos() );
	f.close();

	if ( statsOut ) {
		statsOut->fileCount = quint32( entries.size() );
		statsOut->rawPayloadBytes = rawTotal;
		statsOut->archiveBytes = finalSize;
	}
	return true;
}

bool lodPakBuildFromDir( const QString & sourceDir, const QString & outPath,
	LodPakFilter filter, bool isDeltaOverlay,
	LodPakBuildStats * statsOut, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QDir root( sourceDir );
	if ( !root.exists() )
		return fail( QString( "lodPakBuildFromDir: directory not found: %1" ).arg( sourceDir ) );

	// Wave 306: 2-pass streaming writer (peak RAM ~4 MB instead of loading 4..12 GB of files into RAM!)
	struct FileItem {
		quint64 hash;
		QByteArray nameUtf8;
		QString fullPath;
		quint64 size;
	};
	std::vector<FileItem> items;
	QDirIterator it( sourceDir, QDir::Files, QDirIterator::Subdirectories );
	while ( it.hasNext() ) {
		const QString full = it.next();
		QString rel = root.relativeFilePath( full );
		if ( !matchesFilter( rel.toLower(), filter ) )
			continue;
		rel.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
		const qint64 sz = QFileInfo( full ).size();
		if ( sz < 0 ) continue;
		items.push_back( { lodPakHashPath( rel ), rel.toUtf8(), full, quint64( sz ) } );
	}
	std::sort( items.begin(), items.end(), []( const FileItem & a, const FileItem & b ) {
		return a.hash < b.hash;
	} );

	quint32 headerFlags = 0u;
	if ( filter == LodPakFilter::GeometryAndSidecars || filter == LodPakFilter::AllFiles ) headerFlags |= 1u;
	if ( filter == LodPakFilter::TexturesOnly || filter == LodPakFilter::AllFiles ) headerFlags |= 2u;
	if ( isDeltaOverlay ) headerFlags |= 4u;

	QByteArray nameTable;
	std::vector<FsLod::LodPakEntry> entries( items.size() );
	for ( size_t i = 0; i < items.size(); i++ ) {
		entries[i].pathHash = items[i].hash;
		entries[i].nameOffset = quint32( nameTable.size() );
		entries[i].nameLength = quint32( items[i].nameUtf8.size() );
		entries[i].flags = 0u;
		nameTable.append( items[i].nameUtf8 );
		nameTable.append( '\0' );
	}

	const quint64 entriesOff = sizeof( FsLod::LodPakHeader );
	const quint64 namesOff = entriesOff + quint64( entries.size() ) * sizeof( FsLod::LodPakEntry );
	quint64 curDataOff = alignUp4096( namesOff + quint64( nameTable.size() ) );
	quint64 rawTotal = 0;
	for ( size_t i = 0; i < items.size(); i++ ) {
		entries[i].dataOffset = curDataOff;
		entries[i].dataSize = items[i].size;
		entries[i].dataCrc32 = 0u;
		rawTotal += items[i].size;
		curDataOff = alignUp4096( curDataOff + items[i].size );
	}

	QFile out( outPath );
	if ( !out.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );

	// Reserve header + TOC space up front; back-filled once streaming CRCs finish
	const QByteArray zeroPad( FsLod::kLodPakPageAlign, '\0' );
	const quint64 tocSize = entries.size() * sizeof( FsLod::LodPakEntry ) + quint64( nameTable.size() );
	const quint64 firstDataOff = alignUp4096( sizeof( FsLod::LodPakHeader ) + tocSize );
	{
		quint64 rem = firstDataOff;
		while ( rem > 0 ) {
			const qint64 chunk = qint64( std::min<quint64>( rem, FsLod::kLodPakPageAlign ) );
			if ( out.write( zeroPad.constData(), chunk ) != chunk )
				return fail( QStringLiteral( "short placeholder write" ) );
			rem -= quint64( chunk );
		}
	}

	QByteArray copyBuf( 4 * 1024 * 1024, Qt::Uninitialized );
	for ( size_t i = 0; i < items.size(); i++ ) {
		const qint64 pos = out.pos();
		const qint64 want = qint64( entries[i].dataOffset );
		if ( want > pos ) {
			const qint64 pad = want - pos;
			if ( out.write( zeroPad.constData(), pad ) != pad )
				return fail( QStringLiteral( "short align pad write" ) );
		}
		QFile in( items[i].fullPath );
		if ( !in.open( QIODevice::ReadOnly ) )
			return fail( QString( "cannot read %1" ).arg( items[i].fullPath ) );
		quint32 crc = 0u;
		quint64 written = 0;
		while ( written < items[i].size ) {
			const qint64 wantRead = qint64( std::min<quint64>( items[i].size - written, quint64( copyBuf.size() ) ) );
			const qint64 got = in.read( copyBuf.data(), wantRead );
			if ( got <= 0 ) break;
			crc = lodvCrc32( reinterpret_cast<const quint8 *>( copyBuf.constData() ), size_t( got ), crc );
			if ( out.write( copyBuf.constData(), got ) != got )
				return fail( QStringLiteral( "short entry data write" ) );
			written += quint64( got );
		}
		in.close();
		if ( written != items[i].size )
			return fail( QString( "short read on %1" ).arg( items[i].fullPath ) );
		entries[i].dataCrc32 = crc;
	}
	const quint64 finalSize = quint64( out.pos() );

	QByteArray tocBuf( qsizetype( tocSize ), Qt::Uninitialized );
	if ( !entries.empty() )
		std::memcpy( tocBuf.data(), entries.data(), entries.size() * sizeof( FsLod::LodPakEntry ) );
	if ( !nameTable.isEmpty() )
		std::memcpy( tocBuf.data() + entries.size() * sizeof( FsLod::LodPakEntry ), nameTable.constData(), size_t( nameTable.size() ) );

	FsLod::LodPakHeader hdr{};
	hdr.magic = FsLod::kLodPakMagic;
	hdr.version = FsLod::kLodPakVersion;
	hdr.entryCount = quint32( entries.size() );
	hdr.flags = headerFlags;
	hdr.namesOffset = namesOff;
	hdr.namesBytes = quint32( nameTable.size() );
	hdr.tocCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( tocBuf.constData() ), size_t( tocBuf.size() ) );

	if ( !out.seek( 0 )
		|| out.write( reinterpret_cast<const char *>( &hdr ), sizeof( hdr ) ) != sizeof( hdr )
		|| ( !tocBuf.isEmpty() && out.write( tocBuf ) != tocBuf.size() ) )
		return fail( QStringLiteral( "short final header/toc write" ) );
	out.close();

	if ( statsOut ) {
		statsOut->fileCount = quint32( entries.size() );
		statsOut->rawPayloadBytes = rawTotal;
		statsOut->archiveBytes = finalSize;
	}
	return true;
}

int lodPakMovePackedLooseToBackup( const QString & sourceDir, const QString & archivePath, QString * errorOut )
{
	LodPakArchive arc;
	if ( !arc.open( archivePath, errorOut ) )
		return -1;
	QDir root( sourceDir );
	const QString backupRoot = root.filePath( QStringLiteral( "_loose_backup" ) );
	int moved = 0;
	for ( const FsLod::LodPakEntry & e : arc.entries ) {
		if ( size_t( e.nameOffset ) + size_t( e.nameLength ) > size_t( arc.nameTable.size() ) )
			continue;
		const QString rel = QString::fromUtf8( arc.nameTable.constData() + e.nameOffset, qsizetype( e.nameLength ) );
		const QString srcPath = root.filePath( rel );
		if ( !QFileInfo::exists( srcPath ) )
			continue;
		const QString dstPath = QDir( backupRoot ).filePath( rel );
		QDir().mkpath( QFileInfo( dstPath ).absolutePath() );
		if ( QFileInfo::exists( dstPath ) )
			QFile::remove( dstPath );
		if ( QFile::rename( srcPath, dstPath ) )
			moved++;
	}
	return moved;
}

bool LodPakArchive::open( const QString & path, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QString( "cannot open %1" ).arg( path ) );
	if ( f.size() < qint64( sizeof( FsLod::LodPakHeader ) ) ) return fail( QStringLiteral( "lodpak truncated" ) );
	FsLod::LodPakHeader hdr{};
	if ( f.read( reinterpret_cast<char *>( &hdr ), sizeof( hdr ) ) != sizeof( hdr ) )
		return fail( QStringLiteral( "lodpak header read failed" ) );
	if ( hdr.magic != FsLod::kLodPakMagic || hdr.version != FsLod::kLodPakVersion )
		return fail( QStringLiteral( "lodpak bad header" ) );

	const size_t szE = size_t( hdr.entryCount ) * sizeof( FsLod::LodPakEntry );
	const size_t szToc = szE + size_t( hdr.namesBytes );
	QByteArray tocBuf = f.read( qint64( szToc ) );
	f.close();
	if ( size_t( tocBuf.size() ) != szToc ) return fail( QStringLiteral( "lodpak toc truncated" ) );
	if ( lodvCrc32( reinterpret_cast<const quint8 *>( tocBuf.constData() ), szToc ) != hdr.tocCrc32 )
		return fail( QStringLiteral( "lodpak toc CRC32 mismatch" ) );

	filePath = path;
	header = hdr;
	entries.resize( hdr.entryCount );
	if ( szE ) std::memcpy( entries.data(), tocBuf.constData(), szE );
	nameTable = tocBuf.mid( qsizetype( szE ), qsizetype( hdr.namesBytes ) );
	return true;
}

const FsLod::LodPakEntry * LodPakArchive::find( const QString & relPath ) const
{
	const quint64 h = lodPakHashPath( relPath );
	auto it = std::lower_bound( entries.begin(), entries.end(), h,
		[]( const FsLod::LodPakEntry & e, quint64 key ) { return e.pathHash < key; } );
	if ( it != entries.end() && it->pathHash == h )
		return &(*it);
	return nullptr;
}

bool LodPakArchive::readEntry( const QString & relPath, QByteArray & outBytes, QString * errorOut ) const
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const FsLod::LodPakEntry * e = find( relPath );
	if ( !e ) return fail( QStringLiteral( "entry not found" ) );
	QFile f( filePath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QStringLiteral( "cannot reopen lodpak" ) );
	if ( !f.seek( qint64( e->dataOffset ) ) ) return fail( QStringLiteral( "seek failed" ) );
	outBytes = f.read( qint64( e->dataSize ) );
	f.close();
	if ( quint64( outBytes.size() ) != e->dataSize ) return fail( QStringLiteral( "short entry read" ) );
	if ( lodvCrc32( reinterpret_cast<const quint8 *>( outBytes.constData() ), size_t( outBytes.size() ) ) != e->dataCrc32 )
		return fail( QStringLiteral( "entry data CRC32 mismatch" ) );
	return true;
}

bool LodPakMount::mountBase( const QString & basePakPath, QString * errorOut )
{
	m_hasBase = m_base.open( basePakPath, errorOut );
	return m_hasBase;
}

bool LodPakMount::mountDelta( const QString & deltaPakPath, QString * errorOut )
{
	m_hasDelta = m_delta.open( deltaPakPath, errorOut );
	return m_hasDelta;
}

void LodPakMount::setLooseOverrideDir( const QString & dirPath )
{
	m_looseDir = dirPath;
}

bool LodPakMount::readFile( const QString & relPath, QByteArray & outBytes,
	QString * sourceLayerOut, QString * errorOut ) const
{
	// 1. Loose file on disk ALWAYS wins (zero-friction dev/mod override)
	if ( !m_looseDir.isEmpty() ) {
		const QString looseFull = QDir( m_looseDir ).filePath( relPath );
		if ( QFileInfo::exists( looseFull ) ) {
			QFile f( looseFull );
			if ( f.open( QIODevice::ReadOnly ) ) {
				outBytes = f.readAll();
				f.close();
				if ( sourceLayerOut ) *sourceLayerOut = QStringLiteral( "loose" );
				return true;
			}
		}
	}
	// 2. Delta overlay .lodpak (partial mod rebake patch)
	if ( m_hasDelta && m_delta.find( relPath ) != nullptr ) {
		if ( m_delta.readEntry( relPath, outBytes, errorOut ) ) {
			if ( sourceLayerOut ) *sourceLayerOut = QStringLiteral( "delta" );
			return true;
		}
		return false;
	}
	// 3. Base .lodpak
	if ( m_hasBase && m_base.find( relPath ) != nullptr ) {
		if ( m_base.readEntry( relPath, outBytes, errorOut ) ) {
			if ( sourceLayerOut ) *sourceLayerOut = QStringLiteral( "base" );
			return true;
		}
		return false;
	}
	if ( errorOut ) *errorOut = QString( "lodpak: %1 not found in any layer" ).arg( relPath );
	return false;
}

int lodPakRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	const QString tmp = QStandardPaths::writableLocation( QStandardPaths::TempLocation );
	const QString baseP = tmp + QStringLiteral( "/fusionskope_base.lodpak" );
	const QString deltaP = tmp + QStringLiteral( "/fusionskope_delta.lodpak" );
	const QString looseDir = tmp + QStringLiteral( "/fusionskope_loose_test" );
	QDir().mkpath( looseDir );

	const std::vector<std::pair<QString, QByteArray>> baseItems = {
		{ QStringLiteral( "Commonwealth.lodo" ), QByteArray( "BASE_LODO_V10" ) },
		{ QStringLiteral( "Commonwealth.lodocc" ), QByteArray( "BASE_LODOCC_V1" ) },
		{ QStringLiteral( "Commonwealth.lodprb" ), QByteArray( "BASE_LODPRB_V1" ) }
	};
	const std::vector<std::pair<QString, QByteArray>> deltaItems = {
		{ QStringLiteral( "Commonwealth.lodocc" ), QByteArray( "DELTA_PATCHED_LODOCC" ) }
	};
	LodPakBuildStats stB{}, stD{}; QString err;
	check( lodPakWriteEntries( baseP, baseItems, 1u, &stB, &err ) && stB.fileCount == 3u,
		"lodPakWriteEntries builds base .lodpak v1 archive" );
	check( lodPakWriteEntries( deltaP, deltaItems, 5u, &stD, &err ) && stD.fileCount == 1u,
		"lodPakWriteEntries builds delta overlay .lodpak v1 archive" );

	LodPakArchive chkArc;
	bool allAligned = chkArc.open( baseP, &err ) && chkArc.entries.size() == 3u;
	for ( const auto & e : chkArc.entries )
		if ( ( e.dataOffset % FsLod::kLodPakPageAlign ) != 0u ) allAligned = false;
	check( allAligned, ".lodpak v1 aligns every entry to 4096-byte OS/DirectStorage page boundary" );

	// Write one loose override file
	{
		QFile lf( looseDir + QStringLiteral( "/Commonwealth.lodprb" ) );
		lf.open( QIODevice::WriteOnly | QIODevice::Truncate );
		lf.write( "LOOSE_OVERRIDE_LODPRB" );
		lf.close();
	}

	LodPakMount mount;
	mount.mountBase( baseP, &err );
	mount.mountDelta( deltaP, &err );
	mount.setLooseOverrideDir( looseDir );

	QByteArray d1, d2, d3; QString l1, l2, l3;
	const bool ok1 = mount.readFile( QStringLiteral( "Commonwealth.lodo" ), d1, &l1, &err );
	const bool ok2 = mount.readFile( QStringLiteral( "Commonwealth.lodocc" ), d2, &l2, &err );
	const bool ok3 = mount.readFile( QStringLiteral( "Commonwealth.lodprb" ), d3, &l3, &err );
	check( ok1 && l1 == QLatin1String( "base" ) && d1 == "BASE_LODO_V10"
		&& ok2 && l2 == QLatin1String( "delta" ) && d2 == "DELTA_PATCHED_LODOCC"
		&& ok3 && l3 == QLatin1String( "loose" ) && d3 == "LOOSE_OVERRIDE_LODPRB",
		"LodPakMount layered override priority (loose > delta > base) + CRC32 PASS" );

	// Verify archive-only safe backup move (moves verified packed loose file into _loose_backup/)
	const int movedCnt = lodPakMovePackedLooseToBackup( looseDir, baseP, &err );
	const QString backedUp = looseDir + QStringLiteral( "/_loose_backup/Commonwealth.lodprb" );
	check( movedCnt == 1 && !QFileInfo::exists( looseDir + QStringLiteral( "/Commonwealth.lodprb" ) )
		&& QFileInfo::exists( backedUp ),
		"lodPakMovePackedLooseToBackup moves packed loose files to _loose_backup/ cleanly" );

	QFile::remove( baseP );
	QFile::remove( deltaP );
	QFile::remove( backedUp );
	QDir().rmdir( looseDir + QStringLiteral( "/_loose_backup" ) );
	QDir().rmdir( looseDir );
	return fails;
}
