#include "lodmiptail.h"
#include "lodvfile.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <cstring>

namespace {

constexpr quint32 kDdsMagic = 0x20534444u; // 'D','D','S',' '
constexpr quint32 kFourCcDxt1 = 0x31545844u;
constexpr quint32 kFourCcDxt3 = 0x33545844u;
constexpr quint32 kFourCcDxt5 = 0x35545844u;
constexpr quint32 kFourCcAti1 = 0x31495441u;
constexpr quint32 kFourCcAti2 = 0x32495441u;
constexpr quint32 kFourCcDx10 = 0x30315844u;

struct DdsInfo {
	quint32 width = 0;
	quint32 height = 0;
	quint32 mipCount = 1;
	quint32 arraySize = 1;
	quint32 dxgiFormat = 0;
	quint32 blockBytes = 0; // >0 for BCn 4x4 block formats, 0 for uncompressed
	quint32 bytesPerPx = 0; // >0 for uncompressed
	size_t dataOffset = 0;
	quint32 flags = 0;
};

bool dxgiBlockInfo( quint32 dxgi, quint32 & blockBytes, quint32 & bpp, quint32 & flags )
{
	blockBytes = 0; bpp = 0; flags = 0;
	switch ( dxgi ) {
	case 71: blockBytes = 8;  return true; // BC1_UNORM
	case 72: blockBytes = 8;  flags |= 1u; return true; // BC1_UNORM_SRGB
	case 74: blockBytes = 16; flags |= 2u; return true; // BC2_UNORM
	case 75: blockBytes = 16; flags |= 3u; return true; // BC2_UNORM_SRGB
	case 77: blockBytes = 16; flags |= 2u; return true; // BC3_UNORM
	case 78: blockBytes = 16; flags |= 3u; return true; // BC3_UNORM_SRGB
	case 80: case 81: blockBytes = 8;  return true; // BC4
	case 83: case 84: blockBytes = 16; return true; // BC5
	case 95: case 96: blockBytes = 16; return true; // BC6H
	case 98: blockBytes = 16; flags |= 2u; return true; // BC7_UNORM
	case 99: blockBytes = 16; flags |= 3u; return true; // BC7_UNORM_SRGB
	case 28: case 87: bpp = 4; flags |= 2u; return true; // R8G8B8A8 / B8G8R8A8 UNORM
	case 29: case 91: bpp = 4; flags |= 3u; return true; // sRGB
	case 10: bpp = 8; flags |= 2u; return true; // RGBA16F
	case 61: bpp = 1; return true; // R8_UNORM
	default: return false;
	}
}

bool parseDdsHeader( const quint8 * data, size_t size, DdsInfo & out )
{
	if ( !data || size < 128u )
		return false;
	quint32 magic = 0;
	std::memcpy( &magic, data, 4 );
	if ( magic != kDdsMagic )
		return false;
	quint32 hdrSize = 0, h = 0, w = 0, mips = 0, pfFlags = 0, fourCc = 0, rgbBits = 0;
	std::memcpy( &hdrSize, data + 4, 4 );
	std::memcpy( &h, data + 12, 4 );
	std::memcpy( &w, data + 16, 4 );
	std::memcpy( &mips, data + 28, 4 );
	std::memcpy( &pfFlags, data + 80, 4 );
	std::memcpy( &fourCc, data + 84, 4 );
	std::memcpy( &rgbBits, data + 88, 4 );
	if ( hdrSize != 124u || w == 0u || h == 0u )
		return false;

	out.width = w;
	out.height = h;
	out.mipCount = std::max<quint32>( 1u, mips );
	out.arraySize = 1u;
	out.dataOffset = 128u;

	if ( ( pfFlags & 4u ) && fourCc == kFourCcDx10 ) {
		if ( size < 148u ) return false;
		quint32 dxgi = 0, arr = 1;
		std::memcpy( &dxgi, data + 128, 4 );
		std::memcpy( &arr, data + 140, 4 );
		out.dxgiFormat = dxgi;
		out.arraySize = std::max<quint32>( 1u, arr );
		out.dataOffset = 148u;
	} else if ( pfFlags & 4u ) {
		switch ( fourCc ) {
		case kFourCcDxt1: out.dxgiFormat = 71u; break;
		case kFourCcDxt3: out.dxgiFormat = 74u; break;
		case kFourCcDxt5: out.dxgiFormat = 77u; break;
		case kFourCcAti1: out.dxgiFormat = 80u; break;
		case kFourCcAti2: out.dxgiFormat = 83u; break;
		default: return false;
		}
	} else if ( rgbBits == 32u ) {
		out.dxgiFormat = 28u;
	} else if ( rgbBits == 8u ) {
		out.dxgiFormat = 61u;
	} else {
		return false;
	}

	return dxgiBlockInfo( out.dxgiFormat, out.blockBytes, out.bytesPerPx, out.flags );
}

size_t mipSurfaceBytes( quint32 w, quint32 h, const DdsInfo & info )
{
	if ( info.blockBytes > 0u ) {
		const size_t bx = std::max<size_t>( 1u, ( size_t( w ) + 3u ) / 4u );
		const size_t by = std::max<size_t>( 1u, ( size_t( h ) + 3u ) / 4u );
		return bx * by * size_t( info.blockBytes );
	}
	return size_t( w ) * size_t( h ) * size_t( info.bytesPerPx );
}

} // namespace

quint64 lodMipTailHashPath( const QString & relPath )
{
	QString norm = relPath.toLower();
	norm.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
	const QByteArray utf8 = norm.toUtf8();
	quint64 h = 14695981039346656037ULL;
	for ( char ch : utf8 ) {
		h ^= quint64( quint8( ch ) );
		h *= 1099511628211ULL;
	}
	return h;
}

bool lodMipTailAppendDds( LodMipTailPack & pack, const QString & relPath,
	const quint8 * ddsData, size_t ddsSize, quint32 maxTailDim )
{
	DdsInfo info;
	if ( !parseDdsHeader( ddsData, ddsSize, info ) )
		return false;

	// Compute byte offsets for each mip inside a single array slice
	std::vector<size_t> mipSize( info.mipCount );
	quint32 firstTailMip = info.mipCount - 1u;
	bool foundTail = false;
	quint32 mw = info.width, mh = info.height;
	size_t sliceBytes = 0;
	for ( quint32 m = 0; m < info.mipCount; m++ ) {
		mipSize[m] = mipSurfaceBytes( mw, mh, info );
		if ( !foundTail && mw <= maxTailDim && mh <= maxTailDim ) {
			firstTailMip = m;
			foundTail = true;
		}
		sliceBytes += mipSize[m];
		mw = std::max<quint32>( 1u, mw >> 1 );
		mh = std::max<quint32>( 1u, mh >> 1 );
	}
	if ( info.dataOffset + sliceBytes * size_t( info.arraySize ) > ddsSize )
		return false;

	size_t skipBytesInSlice = 0;
	for ( quint32 m = 0; m < firstTailMip; m++ )
		skipBytesInSlice += mipSize[m];
	const size_t tailBytesPerSlice = sliceBytes - skipBytesInSlice;
	const size_t totalTailBytes = tailBytesPerSlice * size_t( info.arraySize );
	if ( totalTailBytes == 0u )
		return false;

	const quint32 tailW = std::max<quint32>( 1u, info.width >> firstTailMip );
	const quint32 tailH = std::max<quint32>( 1u, info.height >> firstTailMip );

	FsLod::MipTailEntry e{};
	e.pathHash = lodMipTailHashPath( relPath );
	e.dataOffset = quint32( pack.payload.size() );
	e.dataSize = quint32( totalTailBytes );
	e.width = quint16( std::min<quint32>( 65535u, tailW ) );
	e.height = quint16( std::min<quint32>( 65535u, tailH ) );
	e.mipCount = quint16( info.mipCount - firstTailMip );
	e.arrayLayers = quint16( std::min<quint32>( 65535u, info.arraySize ) );
	e.dxgiFormat = info.dxgiFormat;
	e.flags = info.flags;

	pack.payload.reserve( pack.payload.size() + totalTailBytes );
	for ( quint32 a = 0; a < info.arraySize; a++ ) {
		const size_t srcOff = info.dataOffset + size_t( a ) * sliceBytes + skipBytesInSlice;
		pack.payload.insert( pack.payload.end(), ddsData + srcOff, ddsData + srcOff + tailBytesPerSlice );
	}
	pack.entries.push_back( e );
	pack.sourceTotalBytes += quint64( ddsSize );
	return true;
}

bool lodMipTailBuildFromDir( const QString & lodDir, LodMipTailPack & outPack,
	quint32 maxTailDim, QString * errorOut )
{
	outPack = LodMipTailPack{};
	QDir root( lodDir );
	if ( !root.exists() ) {
		if ( errorOut ) *errorOut = QString( "lodMipTailBuildFromDir: directory not found: %1" ).arg( lodDir );
		return false;
	}

	QDirIterator it( lodDir, { QStringLiteral( "*.dds" ) }, QDir::Files, QDirIterator::Subdirectories );
	std::vector<QString> paths;
	while ( it.hasNext() )
		paths.push_back( it.next() );
	std::sort( paths.begin(), paths.end() );

	for ( const QString & full : paths ) {
		QFile f( full );
		if ( !f.open( QIODevice::ReadOnly ) ) {
			outPack.skippedFiles++;
			continue;
		}
		// Wave 306: Seek-only header + mip-tail read (avoids reading 4+ GB of mip 0..N from disk!)
		const qint64 fileSize = f.size();
		quint8 hdrBuf[148];
		const qint64 hdrRead = f.read( reinterpret_cast<char *>( hdrBuf ), sizeof( hdrBuf ) );
		DdsInfo info;
		if ( hdrRead < 128 || !parseDdsHeader( hdrBuf, size_t( hdrRead ), info ) ) {
			outPack.skippedFiles++;
			continue;
		}
		std::vector<size_t> mipSize( info.mipCount );
		quint32 firstTailMip = info.mipCount - 1u;
		bool foundTail = false;
		quint32 mw = info.width, mh = info.height;
		size_t sliceBytes = 0;
		for ( quint32 m = 0; m < info.mipCount; m++ ) {
			mipSize[m] = mipSurfaceBytes( mw, mh, info );
			if ( !foundTail && mw <= maxTailDim && mh <= maxTailDim ) {
				firstTailMip = m;
				foundTail = true;
			}
			sliceBytes += mipSize[m];
			mw = std::max<quint32>( 1u, mw >> 1 );
			mh = std::max<quint32>( 1u, mh >> 1 );
		}
		if ( info.dataOffset + sliceBytes * size_t( info.arraySize ) > size_t( fileSize ) ) {
			outPack.skippedFiles++;
			continue;
		}
		size_t skipBytesInSlice = 0;
		for ( quint32 m = 0; m < firstTailMip; m++ )
			skipBytesInSlice += mipSize[m];
		const size_t tailBytesPerSlice = sliceBytes - skipBytesInSlice;
		const size_t totalTailBytes = tailBytesPerSlice * size_t( info.arraySize );
		if ( totalTailBytes == 0u ) {
			outPack.skippedFiles++;
			continue;
		}
		const size_t baseOff = outPack.payload.size();
		outPack.payload.resize( baseOff + totalTailBytes );
		bool readOk = true;
		for ( quint32 a = 0; a < info.arraySize; a++ ) {
			const qint64 srcOff = qint64( info.dataOffset + size_t( a ) * sliceBytes + skipBytesInSlice );
			if ( !f.seek( srcOff )
				|| f.read( reinterpret_cast<char *>( outPack.payload.data() + baseOff + size_t( a ) * tailBytesPerSlice ),
					qint64( tailBytesPerSlice ) ) != qint64( tailBytesPerSlice ) ) {
				readOk = false;
				break;
			}
		}
		f.close();
		if ( !readOk ) {
			outPack.payload.resize( baseOff );
			outPack.skippedFiles++;
			continue;
		}
		const QString rel = root.relativeFilePath( full );
		const quint32 tailW = std::max<quint32>( 1u, info.width >> firstTailMip );
		const quint32 tailH = std::max<quint32>( 1u, info.height >> firstTailMip );
		FsLod::MipTailEntry e{};
		e.pathHash = lodMipTailHashPath( rel );
		e.dataOffset = quint32( baseOff );
		e.dataSize = quint32( totalTailBytes );
		e.width = quint16( std::min<quint32>( 65535u, tailW ) );
		e.height = quint16( std::min<quint32>( 65535u, tailH ) );
		e.mipCount = quint16( info.mipCount - firstTailMip );
		e.arrayLayers = quint16( std::min<quint32>( 65535u, info.arraySize ) );
		e.dxgiFormat = info.dxgiFormat;
		e.flags = info.flags;
		outPack.entries.push_back( e );
		outPack.sourceTotalBytes += quint64( fileSize );
	}

	// Sort entries by pathHash for O(log N) binary search at runtime
	std::sort( outPack.entries.begin(), outPack.entries.end(),
		[]( const FsLod::MipTailEntry & a, const FsLod::MipTailEntry & b ) {
			return a.pathHash < b.pathHash;
		} );

	outPack.header.magic = FsLod::kMipTailMagic;
	outPack.header.version = FsLod::kMipTailVersion;
	outPack.header.entryCount = quint32( outPack.entries.size() );
	outPack.header.maxTailDim = maxTailDim;
	outPack.header.payloadBytes = quint32( outPack.payload.size() );
	return true;
}

const FsLod::MipTailEntry * lodMipTailFind( const LodMipTailPack & pack, const QString & relPath )
{
	const quint64 h = lodMipTailHashPath( relPath );
	auto it = std::lower_bound( pack.entries.begin(), pack.entries.end(), h,
		[]( const FsLod::MipTailEntry & e, quint64 key ) { return e.pathHash < key; } );
	if ( it != pack.entries.end() && it->pathHash == h )
		return &(*it);
	return nullptr;
}

bool lodMipTailWrite( const QString & outPath, const LodMipTailPack & pack, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const size_t szE = pack.entries.size() * sizeof( FsLod::MipTailEntry );
	const size_t szP = pack.payload.size();
	const size_t totalBody = szE + szP;

	QByteArray buf( qsizetype( sizeof( FsLod::MipTailHeader ) + totalBody ), Qt::Uninitialized );
	char * dst = buf.data() + sizeof( FsLod::MipTailHeader );
	if ( szE ) { std::memcpy( dst, pack.entries.data(), szE ); dst += szE; }
	if ( szP ) { std::memcpy( dst, pack.payload.data(), szP ); }

	FsLod::MipTailHeader hdr = pack.header;
	hdr.magic = FsLod::kMipTailMagic;
	hdr.version = FsLod::kMipTailVersion;
	hdr.entryCount = quint32( pack.entries.size() );
	hdr.payloadBytes = quint32( szP );
	hdr.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), totalBody );
	std::memcpy( buf.data(), &hdr, sizeof( hdr ) );

	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodMipTailRead( const QString & inPath, LodMipTailPack & outPack, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FsLod::MipTailHeader ) )
		return fail( QStringLiteral( "lodmt truncated" ) );
	FsLod::MipTailHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( hdr ) );
	if ( hdr.magic != FsLod::kMipTailMagic || hdr.version != FsLod::kMipTailVersion )
		return fail( QStringLiteral( "lodmt bad header" ) );
	const size_t szE = size_t( hdr.entryCount ) * sizeof( FsLod::MipTailEntry );
	const size_t totalBody = szE + size_t( hdr.payloadBytes );
	if ( size_t( buf.size() ) != sizeof( hdr ) + totalBody )
		return fail( QStringLiteral( "lodmt size mismatch" ) );
	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), totalBody );
	if ( crc != hdr.crc32 )
		return fail( QStringLiteral( "lodmt CRC32 mismatch" ) );

	outPack = LodMipTailPack{};
	outPack.header = hdr;
	outPack.entries.resize( hdr.entryCount );
	outPack.payload.resize( hdr.payloadBytes );
	const char * src = buf.constData() + sizeof( hdr );
	if ( szE ) { std::memcpy( outPack.entries.data(), src, szE ); src += szE; }
	if ( hdr.payloadBytes ) { std::memcpy( outPack.payload.data(), src, hdr.payloadBytes ); }
	return true;
}

int lodMipTailRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Synthesize a 256x256 BC7 DX10 Texture2DArray (2 layers, 9 mips: 256..1) and extract <=64x64 mip tail!
	std::vector<quint8> dds( 148u, 0u );
	auto putU32 = [&]( size_t off, quint32 v ) { std::memcpy( dds.data() + off, &v, 4 ); };
	putU32( 0, kDdsMagic );
	putU32( 4, 124u );
	putU32( 12, 256u ); // height
	putU32( 16, 256u ); // width
	putU32( 28, 9u );   // mipCount: 256,128,64,32,16,8,4,2,1
	putU32( 80, 4u );   // DDPF_FOURCC
	putU32( 84, kFourCcDx10 );
	putU32( 128, 98u ); // DXGI_FORMAT_BC7_UNORM
	putU32( 132, 3u );  // D3D10_RESOURCE_DIMENSION_TEXTURE2D
	putU32( 140, 2u );  // arraySize = 2

	size_t sliceBytes = 0;
	for ( int m = 0; m < 9; m++ ) {
		const quint32 dim = std::max<quint32>( 1u, 256u >> m );
		const size_t blk = std::max<size_t>( 1u, ( dim + 3u ) / 4u );
		sliceBytes += blk * blk * 16u;
	}
	dds.resize( 148u + sliceBytes * 2u, 0x5Au );

	LodMipTailPack pack;
	pack.header.maxTailDim = 64u;
	check( lodMipTailAppendDds( pack, QStringLiteral( "Commonwealth/Atlas_bc.dds" ), dds.data(), dds.size(), 64u )
		&& pack.entries.size() == 1u
		&& pack.entries[0].width == 64u && pack.entries[0].height == 64u
		&& pack.entries[0].mipCount == 7u && pack.entries[0].arrayLayers == 2u
		&& pack.payload.size() < dds.size() / 10u,
		"lodMipTailAppendDds slices <=64x64 mip tail from 256x256 BC7 Texture2DArray (>10x smaller)" );

	const FsLod::MipTailEntry * found = lodMipTailFind( pack, QStringLiteral( "commonwealth\\atlas_bc.dds" ) );
	check( found != nullptr && found->dxgiFormat == 98u,
		"lodMipTailFind case/slash-normalized FNV-1a lookup hits exact entry" );

	const QString mtPath = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.lodmt" );
	LodMipTailPack readPack;
	QString err;
	check( lodMipTailWrite( mtPath, pack, &err ) && lodMipTailRead( mtPath, readPack, &err )
		&& readPack.entries.size() == 1u && readPack.payload == pack.payload,
		".lodmt v1 write/read CRC32 round-trip PASS" );
	QFile::remove( mtPath );

	return fails;
}
