#include "features/far-lod/lodhfile.h"

#include "cellmesh.h"
#include "model/nifmodel.h"
#include "spells/blocks.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSharedPointer>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{

constexpr float kTwoPi = 6.28318530717958647692f;

std::uint32_t lodhCrc32( const void * data, std::size_t len )
{
	static std::uint32_t table[256];
	static bool ready = false;
	if ( !ready ) {
		for ( std::uint32_t i = 0; i < 256; i++ ) {
			std::uint32_t c = i;
			for ( int b = 0; b < 8; b++ )
				c = ( c & 1u ) ? ( 0xEDB88320u ^ ( c >> 1 ) ) : ( c >> 1 );
			table[i] = c;
		}
		ready = true;
	}
	const auto * bytes = static_cast<const std::uint8_t *>( data );
	std::uint32_t crc = 0xFFFFFFFFu;
	for ( std::size_t i = 0; i < len; i++ )
		crc = table[( crc ^ bytes[i] ) & 0xFFu] ^ ( crc >> 8 );
	return crc ^ 0xFFFFFFFFu;
}

inline std::uint64_t alignUp( std::uint64_t v, std::uint64_t align )
{
	return ( v + align - 1u ) & ~( align - 1u );
}

inline void normalize3( float & x, float & y, float & z, float fx, float fy, float fz )
{
	const float len = std::sqrt( x * x + y * y + z * z );
	if ( std::isfinite( len ) && len > 1e-8f ) {
		const float inv = 1.0f / len;
		x *= inv;
		y *= inv;
		z *= inv;
	} else {
		x = fx;
		y = fy;
		z = fz;
	}
}

inline void makeTangentBasis( float nx, float ny, float nz,
	float & ux, float & uy, float & uz,
	float & vx, float & vy, float & vz )
{
	const float upx = ( std::fabs( nz ) < 0.999f ) ? 0.0f : 1.0f;
	const float upy = 0.0f;
	const float upz = ( std::fabs( nz ) < 0.999f ) ? 1.0f : 0.0f;
	// refU = normalize(cross(up, N))
	ux = upy * nz - upz * ny;
	uy = upz * nx - upx * nz;
	uz = upx * ny - upy * nx;
	normalize3( ux, uy, uz, 1.0f, 0.0f, 0.0f );
	// refV = cross(N, refU)
	vx = ny * uz - nz * uy;
	vy = nz * ux - nx * uz;
	vz = nx * uy - ny * ux;
	normalize3( vx, vy, vz, 0.0f, 1.0f, 0.0f );
}

inline bool setErr( QString * errorOut, const QString & msg )
{
	if ( errorOut )
		*errorOut = msg;
	return false;
}

} // namespace

void lodhPackNormalOct12( float nx, float ny, float nz, std::uint8_t out[3] )
{
	normalize3( nx, ny, nz, 0.0f, 0.0f, 1.0f );
	const float l1 = std::fabs( nx ) + std::fabs( ny ) + std::fabs( nz );
	float ox = ( l1 > 1e-8f ) ? ( nx / l1 ) : 0.0f;
	float oy = ( l1 > 1e-8f ) ? ( ny / l1 ) : 0.0f;
	if ( nz < 0.0f ) {
		const float tx = ( 1.0f - std::fabs( oy ) ) * ( ox >= 0.0f ? 1.0f : -1.0f );
		const float ty = ( 1.0f - std::fabs( ox ) ) * ( oy >= 0.0f ? 1.0f : -1.0f );
		ox = tx;
		oy = ty;
	}
	const auto qx = static_cast<std::uint32_t>(
		std::clamp( static_cast<int>( std::lround( ( ox * 0.5f + 0.5f ) * 4095.0f ) ), 0, 4095 ) );
	const auto qy = static_cast<std::uint32_t>(
		std::clamp( static_cast<int>( std::lround( ( oy * 0.5f + 0.5f ) * 4095.0f ) ), 0, 4095 ) );
	const std::uint32_t packed = qx | ( qy << 12 );
	out[0] = static_cast<std::uint8_t>( packed & 0xFFu );
	out[1] = static_cast<std::uint8_t>( ( packed >> 8 ) & 0xFFu );
	out[2] = static_cast<std::uint8_t>( ( packed >> 16 ) & 0xFFu );
}

void lodhUnpackNormalOct12( const std::uint8_t in[3], float & nx, float & ny, float & nz )
{
	const std::uint32_t packed = static_cast<std::uint32_t>( in[0] )
		| ( static_cast<std::uint32_t>( in[1] ) << 8 )
		| ( static_cast<std::uint32_t>( in[2] ) << 16 );
	float ox = static_cast<float>( packed & 0xFFFu ) * ( 2.0f / 4095.0f ) - 1.0f;
	float oy = static_cast<float>( ( packed >> 12 ) & 0xFFFu ) * ( 2.0f / 4095.0f ) - 1.0f;
	float oz = 1.0f - std::fabs( ox ) - std::fabs( oy );
	if ( oz < 0.0f ) {
		const float tx = ( 1.0f - std::fabs( oy ) ) * ( ox >= 0.0f ? 1.0f : -1.0f );
		const float ty = ( 1.0f - std::fabs( ox ) ) * ( oy >= 0.0f ? 1.0f : -1.0f );
		ox = tx;
		oy = ty;
	}
	nx = ox;
	ny = oy;
	nz = oz;
	normalize3( nx, ny, nz, 0.0f, 0.0f, 1.0f );
}

std::uint8_t lodhPackTangentRoll( float nx, float ny, float nz,
	float tx, float ty, float tz,
	float bx, float by, float bz )
{
	normalize3( nx, ny, nz, 0.0f, 0.0f, 1.0f );
	float ux, uy, uz, vx, vy, vz;
	makeTangentBasis( nx, ny, nz, ux, uy, uz, vx, vy, vz );

	const float dotNT = nx * tx + ny * ty + nz * tz;
	tx -= nx * dotNT;
	ty -= ny * dotNT;
	tz -= nz * dotNT;
	normalize3( tx, ty, tz, ux, uy, uz );

	const float c = tx * ux + ty * uy + tz * uz;
	const float s = tx * vx + ty * vy + tz * vz;
	float angle = std::atan2( s, c );
	if ( angle < 0.0f )
		angle += kTwoPi;
	const int q = static_cast<int>( std::lround( angle * ( 128.0f / kTwoPi ) ) ) & 127;

	// Expected bitangent = cross(N, T)
	const float ex = ny * tz - nz * ty;
	const float ey = nz * tx - nx * tz;
	const float ez = nx * ty - ny * tx;
	const bool flipped = ( ex * bx + ey * by + ez * bz ) < 0.0f;
	return static_cast<std::uint8_t>( q | ( flipped ? 0x80 : 0 ) );
}

void lodhUnpackTangentRoll( float nx, float ny, float nz, std::uint8_t packed,
	float & tx, float & ty, float & tz,
	float & bx, float & by, float & bz )
{
	normalize3( nx, ny, nz, 0.0f, 0.0f, 1.0f );
	float ux, uy, uz, vx, vy, vz;
	makeTangentBasis( nx, ny, nz, ux, uy, uz, vx, vy, vz );

	const float angle = static_cast<float>( packed & 0x7Fu ) * ( kTwoPi / 128.0f );
	const float ca = std::cos( angle );
	const float sa = std::sin( angle );
	tx = ux * ca + vx * sa;
	ty = uy * ca + vy * sa;
	tz = uz * ca + vz * sa;
	normalize3( tx, ty, tz, ux, uy, uz );

	const float sign = ( packed & 0x80u ) ? -1.0f : 1.0f;
	bx = ( ny * tz - nz * ty ) * sign;
	by = ( nz * tx - nx * tz ) * sign;
	bz = ( nx * ty - ny * tx ) * sign;
	normalize3( bx, by, bz, vx * sign, vy * sign, vz * sign );
}

bool lodhWrite( const QString & filePath, const LodhChunkData & data, QString * errorOut )
{
	if ( data.dim != 4 && data.dim != 8 && data.dim != 16 && data.dim != 32 )
		return setErr( errorOut, QStringLiteral( "lodhWrite: invalid dim %1" ).arg( data.dim ) );
	const QByteArray edidBytes = data.worldEdid.toLatin1();
	if ( edidBytes.isEmpty() || edidBytes.size() >= 32 )
		return setErr( errorOut, QStringLiteral( "lodhWrite: worldEdid must be 1..31 ASCII bytes" ) );
	if ( ( data.flags & ~kLodhFlagsKnown ) != 0u )
		return setErr( errorOut, QStringLiteral( "lodhWrite: unknown header flags 0x%1" ).arg( data.flags, 0, 16 ) );
	if ( data.vertices.size() > 0xFFFFFFFFu || data.indices.size() > 0xFFFFFFFFu
		|| data.groups.size() > 0xFFFFFFFFu || data.lightDots.size() > 0xFFFFFFFFu )
		return setErr( errorOut, QStringLiteral( "lodhWrite: table count exceeds uint32_t" ) );

	for ( std::size_t gi = 0; gi < data.groups.size(); gi++ ) {
		const LodhGroup & g = data.groups[gi];
		if ( std::uint64_t( g.firstIndex ) + std::uint64_t( g.indexCount ) > data.indices.size() )
			return setErr( errorOut, QStringLiteral( "lodhWrite: group %1 index range out of bounds" ).arg( gi ) );
	}

	QByteArray strBlob;
	auto appendStr = [&]( const QString & s ) -> std::uint32_t {
		if ( s.isEmpty() )
			return kLodhPathAbsent;
		const std::uint32_t off = static_cast<std::uint32_t>( strBlob.size() );
		strBlob.append( s.toUtf8() );
		strBlob.append( '\0' );
		return off;
	};

	LodhHeader hdr;
	std::memset( &hdr, 0, sizeof( hdr ) );
	hdr.magic = kLodhMagic;
	hdr.version = kLodhVersion;
	hdr.flags = data.lightDots.empty()
		? ( data.flags & ~kLodhFlagHasLightDots )
		: ( data.flags | kLodhFlagHasLightDots );
	hdr.dim = data.dim;
	hdr.cx = data.cx;
	hdr.cy = data.cy;
	std::memcpy( hdr.chunkOrigin, data.chunkOrigin, sizeof( hdr.chunkOrigin ) );
	std::memcpy( hdr.aabbMin, data.aabbMin, sizeof( hdr.aabbMin ) );
	std::memcpy( hdr.aabbMax, data.aabbMax, sizeof( hdr.aabbMax ) );
	std::memcpy( hdr.worldEdid, edidBytes.constData(), static_cast<std::size_t>( edidBytes.size() ) );

	hdr.diffPathOff = appendStr( data.diffPath );
	hdr.nrmPathOff = appendStr( data.nrmPath );
	hdr.rmaosPathOff = appendStr( data.rmaosPath );
	hdr.emisPathOff = appendStr( data.emisPath );
	hdr.pbrmPathOff = appendStr( data.pbrmPath );
	hdr.skyVisPathOff = appendStr( data.skyVisPath );

	hdr.vertexCount = static_cast<std::uint32_t>( data.vertices.size() );
	hdr.indexCount = static_cast<std::uint32_t>( data.indices.size() );
	hdr.groupCount = static_cast<std::uint32_t>( data.groups.size() );
	hdr.stringBytes = static_cast<std::uint32_t>( strBlob.size() );
	hdr.lightDotCount = static_cast<std::uint32_t>( data.lightDots.size() );

	const std::uint64_t vertBytes = static_cast<std::uint64_t>( data.vertices.size() ) * sizeof( LodhVertex );
	const std::uint64_t idxBytes = static_cast<std::uint64_t>( data.indices.size() ) * sizeof( std::uint32_t );
	const std::uint64_t grpBytes = static_cast<std::uint64_t>( data.groups.size() ) * sizeof( LodhGroup );
	const std::uint64_t strBytes = static_cast<std::uint64_t>( strBlob.size() );
	const std::uint64_t dotBytes = static_cast<std::uint64_t>( data.lightDots.size() ) * sizeof( LodhLightDot );

	std::uint64_t cursor = alignUp( sizeof( LodhHeader ), kLodhPayloadAlign );
	hdr.verticesOffset = cursor;
	cursor = alignUp( cursor + vertBytes, kLodhPayloadAlign );
	hdr.indicesOffset = cursor;
	cursor = alignUp( cursor + idxBytes, kLodhPayloadAlign );
	hdr.groupsOffset = cursor;
	cursor = alignUp( cursor + grpBytes, kLodhPayloadAlign );
	hdr.stringsOffset = cursor;
	cursor += strBytes;
	if ( dotBytes > 0 ) {
		cursor = alignUp( cursor, kLodhPayloadAlign );
		hdr.lightDotsOffset = cursor;
		cursor += dotBytes;
	} else {
		hdr.lightDotsOffset = 0u;
	}
	const std::uint64_t totalSize = cursor;

	std::vector<std::uint8_t> buf( static_cast<std::size_t>( totalSize ), 0u );
	if ( vertBytes > 0 )
		std::memcpy( buf.data() + hdr.verticesOffset, data.vertices.data(), static_cast<std::size_t>( vertBytes ) );
	if ( idxBytes > 0 )
		std::memcpy( buf.data() + hdr.indicesOffset, data.indices.data(), static_cast<std::size_t>( idxBytes ) );
	if ( grpBytes > 0 )
		std::memcpy( buf.data() + hdr.groupsOffset, data.groups.data(), static_cast<std::size_t>( grpBytes ) );
	if ( strBytes > 0 )
		std::memcpy( buf.data() + hdr.stringsOffset, strBlob.constData(), static_cast<std::size_t>( strBytes ) );
	if ( dotBytes > 0 )
		std::memcpy( buf.data() + hdr.lightDotsOffset, data.lightDots.data(), static_cast<std::size_t>( dotBytes ) );

	hdr.payloadCrc32 = lodhCrc32( buf.data() + sizeof( LodhHeader ),
		static_cast<std::size_t>( totalSize - sizeof( LodhHeader ) ) );
	const auto * hdrBytes = reinterpret_cast<const std::uint8_t *>( &hdr );
	hdr.headerCrc32 = lodhCrc32( hdrBytes + 0x10u, sizeof( LodhHeader ) - 0x10u );
	std::memcpy( buf.data(), &hdr, sizeof( LodhHeader ) );

	QDir().mkpath( QFileInfo( filePath ).absolutePath() );
	QFile f( filePath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return setErr( errorOut, QStringLiteral( "lodhWrite: cannot open '%1' for write" ).arg( filePath ) );
	const qint64 written = f.write( reinterpret_cast<const char *>( buf.data() ), static_cast<qint64>( buf.size() ) );
	if ( written != static_cast<qint64>( buf.size() ) )
		return setErr( errorOut, QStringLiteral( "lodhWrite: short write on '%1'" ).arg( filePath ) );
	f.close();
	return true;
}

bool lodhRead( const QString & filePath, LodhChunkData & out, QString * errorOut )
{
	QFile f( filePath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return setErr( errorOut, QStringLiteral( "lodhRead: cannot open '%1'" ).arg( filePath ) );
	const QByteArray raw = f.readAll();
	f.close();

	if ( static_cast<std::size_t>( raw.size() ) < sizeof( LodhHeader ) )
		return setErr( errorOut, QStringLiteral( "lodhRead: file too small (%1 bytes)" ).arg( raw.size() ) );

	LodhHeader hdr;
	std::memcpy( &hdr, raw.constData(), sizeof( LodhHeader ) );

	if ( hdr.magic != kLodhMagic )
		return setErr( errorOut, QStringLiteral( "lodhRead: bad magic 0x%1 (expected 0x%2)" )
			.arg( hdr.magic, 8, 16, QChar( '0' ) ).arg( kLodhMagic, 8, 16, QChar( '0' ) ) );
	if ( hdr.version != kLodhVersion )
		return setErr( errorOut, QStringLiteral( "lodhRead: unsupported version %1 (expected %2)" )
			.arg( hdr.version ).arg( kLodhVersion ) );
	if ( ( hdr.flags & ~kLodhFlagsKnown ) != 0u )
		return setErr( errorOut, QStringLiteral( "lodhRead: unknown header flags 0x%1" ).arg( hdr.flags, 0, 16 ) );

	for ( std::size_t i = 0; i < sizeof( hdr.reserved ); i++ ) {
		if ( hdr.reserved[i] != 0u )
			return setErr( errorOut, QStringLiteral( "lodhRead: non-zero reserved byte at header+0x%1" )
				.arg( static_cast<unsigned>( 0xB8u + i ), 0, 16 ) );
	}

	const auto * rawBytes = reinterpret_cast<const std::uint8_t *>( raw.constData() );
	const std::uint32_t calcHdrCrc = lodhCrc32( rawBytes + 0x10u, sizeof( LodhHeader ) - 0x10u );
	if ( calcHdrCrc != hdr.headerCrc32 )
		return setErr( errorOut, QStringLiteral( "lodhRead: header CRC-32 mismatch (got 0x%1, expected 0x%2)" )
			.arg( calcHdrCrc, 8, 16, QChar( '0' ) ).arg( hdr.headerCrc32, 8, 16, QChar( '0' ) ) );

	const std::uint64_t fileSize = static_cast<std::uint64_t>( raw.size() );
	const std::uint32_t calcPayCrc = lodhCrc32( rawBytes + sizeof( LodhHeader ),
		static_cast<std::size_t>( fileSize - sizeof( LodhHeader ) ) );
	if ( calcPayCrc != hdr.payloadCrc32 )
		return setErr( errorOut, QStringLiteral( "lodhRead: payload CRC-32 mismatch (got 0x%1, expected 0x%2)" )
			.arg( calcPayCrc, 8, 16, QChar( '0' ) ).arg( hdr.payloadCrc32, 8, 16, QChar( '0' ) ) );

	if ( hdr.dim != 4 && hdr.dim != 8 && hdr.dim != 16 && hdr.dim != 32 )
		return setErr( errorOut, QStringLiteral( "lodhRead: invalid dim %1" ).arg( hdr.dim ) );

	// Validate worldEdid NUL termination
	std::size_t edidLen = 0;
	while ( edidLen < sizeof( hdr.worldEdid ) && hdr.worldEdid[edidLen] != '\0' )
		edidLen++;
	if ( edidLen == 0 || edidLen >= sizeof( hdr.worldEdid ) )
		return setErr( errorOut, QStringLiteral( "lodhRead: invalid worldEdid" ) );

	const std::uint64_t vertBytes = static_cast<std::uint64_t>( hdr.vertexCount ) * sizeof( LodhVertex );
	const std::uint64_t idxBytes = static_cast<std::uint64_t>( hdr.indexCount ) * sizeof( std::uint32_t );
	const std::uint64_t grpBytes = static_cast<std::uint64_t>( hdr.groupCount ) * sizeof( LodhGroup );
	const std::uint64_t strBytes = static_cast<std::uint64_t>( hdr.stringBytes );

	auto checkSection = [&]( const char * name, std::uint64_t off, std::uint64_t bytes ) -> bool {
		if ( ( off % kLodhPayloadAlign ) != 0u )
			return setErr( errorOut, QStringLiteral( "lodhRead: %1 offset 0x%2 is not 4096-aligned" )
				.arg( QLatin1String( name ) ).arg( off, 0, 16 ) );
		if ( off < sizeof( LodhHeader ) || off > fileSize || bytes > fileSize - off )
			return setErr( errorOut, QStringLiteral( "lodhRead: %1 section out of bounds" ).arg( QLatin1String( name ) ) );
		return true;
	};
	if ( !checkSection( "vertices", hdr.verticesOffset, vertBytes )
		|| !checkSection( "indices", hdr.indicesOffset, idxBytes )
		|| !checkSection( "groups", hdr.groupsOffset, grpBytes )
		|| !checkSection( "strings", hdr.stringsOffset, strBytes ) )
		return false;

	auto readStr = [&]( std::uint32_t off, QString & dst ) -> bool {
		if ( off == kLodhPathAbsent ) {
			dst.clear();
			return true;
		}
		if ( off >= hdr.stringBytes )
			return setErr( errorOut, QStringLiteral( "lodhRead: string offset %1 out of bounds (%2)" )
				.arg( off ).arg( hdr.stringBytes ) );
		const char * base = raw.constData() + hdr.stringsOffset + off;
		const std::uint32_t maxLen = hdr.stringBytes - off;
		std::uint32_t n = 0;
		while ( n < maxLen && base[n] != '\0' )
			n++;
		if ( n >= maxLen )
			return setErr( errorOut, QStringLiteral( "lodhRead: unterminated string at offset %1" ).arg( off ) );
		dst = QString::fromUtf8( base, static_cast<int>( n ) );
		return true;
	};

	LodhChunkData tmp;
	tmp.dim = hdr.dim;
	tmp.cx = hdr.cx;
	tmp.cy = hdr.cy;
	tmp.flags = hdr.flags;
	std::memcpy( tmp.chunkOrigin, hdr.chunkOrigin, sizeof( tmp.chunkOrigin ) );
	std::memcpy( tmp.aabbMin, hdr.aabbMin, sizeof( tmp.aabbMin ) );
	std::memcpy( tmp.aabbMax, hdr.aabbMax, sizeof( tmp.aabbMax ) );
	tmp.worldEdid = QString::fromLatin1( hdr.worldEdid, static_cast<int>( edidLen ) );

	if ( !readStr( hdr.diffPathOff, tmp.diffPath )
		|| !readStr( hdr.nrmPathOff, tmp.nrmPath )
		|| !readStr( hdr.rmaosPathOff, tmp.rmaosPath )
		|| !readStr( hdr.emisPathOff, tmp.emisPath )
		|| !readStr( hdr.pbrmPathOff, tmp.pbrmPath ) )
		return false;
	// Wave 229: Backward compatible with pre-Wave 229 .lodh files where skyVisPathOff bytes were zeroed reserved[0..3]
	if ( hdr.skyVisPathOff != 0u && hdr.skyVisPathOff != kLodhPathAbsent ) {
		if ( !readStr( hdr.skyVisPathOff, tmp.skyVisPath ) )
			return false;
	}

	tmp.vertices.resize( hdr.vertexCount );
	if ( vertBytes > 0 )
		std::memcpy( tmp.vertices.data(), raw.constData() + hdr.verticesOffset, static_cast<std::size_t>( vertBytes ) );

	tmp.indices.resize( hdr.indexCount );
	if ( idxBytes > 0 )
		std::memcpy( tmp.indices.data(), raw.constData() + hdr.indicesOffset, static_cast<std::size_t>( idxBytes ) );

	for ( std::size_t i = 0; i < tmp.indices.size(); i++ ) {
		if ( tmp.indices[i] >= hdr.vertexCount )
			return setErr( errorOut, QStringLiteral( "lodhRead: index %1 (%2) >= vertexCount (%3)" )
				.arg( i ).arg( tmp.indices[i] ).arg( hdr.vertexCount ) );
	}

	tmp.groups.resize( hdr.groupCount );
	if ( grpBytes > 0 )
		std::memcpy( tmp.groups.data(), raw.constData() + hdr.groupsOffset, static_cast<std::size_t>( grpBytes ) );

	for ( std::size_t gi = 0; gi < tmp.groups.size(); gi++ ) {
		const LodhGroup & g = tmp.groups[gi];
		if ( std::uint64_t( g.firstIndex ) + std::uint64_t( g.indexCount ) > hdr.indexCount )
			return setErr( errorOut, QStringLiteral( "lodhRead: group %1 index range out of bounds" ).arg( gi ) );
	}

	// Wave 237: Optional LodhLightDot array (100% backwards-compatible with pre-Wave 237 .lodh files)
	if ( ( hdr.flags & kLodhFlagHasLightDots ) != 0u && hdr.lightDotCount > 0u ) {
		const std::uint64_t dotBytes = static_cast<std::uint64_t>( hdr.lightDotCount ) * sizeof( LodhLightDot );
		if ( !checkSection( "lightDots", hdr.lightDotsOffset, dotBytes ) )
			return false;
		tmp.lightDots.resize( hdr.lightDotCount );
		std::memcpy( tmp.lightDots.data(), raw.constData() + hdr.lightDotsOffset, static_cast<std::size_t>( dotBytes ) );
	}

	out = std::move( tmp );
	return true;
}

int lodhAttachLightDotSprites( NifModel * nif, const QModelIndex & iRoot, const LodhChunkData & chunk )
{
	if ( !nif || !iRoot.isValid() || chunk.lightDots.empty() )
		return 0;

	// Build ONE batched BSTriShape of smooth radial-falloff additive glow spheres (1 draw call for all light dots).
	// Using a back-face culled UV sphere with BSEffectShaderProperty Use_Falloff (abs(dot(N, V))) + flat normal map
	// produces a rotation-invariant, camera-facing radial glow sprite from every angle with zero X-plane seams!
	constexpr int kSegs = 8;
	constexpr int kRings = 4; // 3 interior latitude rings + 2 poles => 26 verts, 48 tris per light dot
	constexpr float kPi = 3.14159265358979323846f;

	// Precompute unit sphere template (positions == outward normals, plus orthonormal tangents & bitangents)
	struct UnitVert {
		float nx, ny, nz;
		float tx, ty, tz;
		float bx, by, bz;
		float u, v;
	};
	std::vector<UnitVert> tplVerts;
	tplVerts.reserve( 2 + ( kRings - 1 ) * kSegs );
	auto makeVert = []( float nx, float ny, float nz, float u, float v ) -> UnitVert {
		float ux, uy, uz, vx, vy, vz;
		makeTangentBasis( nx, ny, nz, ux, uy, uz, vx, vy, vz );
		return UnitVert{ nx, ny, nz, ux, uy, uz, vx, vy, vz, u, v };
	};
	// Index 0: North pole (+Z)
	tplVerts.push_back( makeVert( 0.0f, 0.0f, 1.0f, 0.5f, 0.0f ) );
	for ( int r = 1; r < kRings; r++ ) {
		const float phi = kPi * float( r ) / float( kRings );
		const float sp = std::sin( phi );
		const float cp = std::cos( phi );
		for ( int s = 0; s < kSegs; s++ ) {
			const float theta = kTwoPi * float( s ) / float( kSegs );
			tplVerts.push_back( makeVert( sp * std::cos( theta ), sp * std::sin( theta ), cp,
				float( s ) / float( kSegs ), float( r ) / float( kRings ) ) );
		}
	}
	// Last index: South pole (-Z)
	const std::uint32_t southPoleIdx = static_cast<std::uint32_t>( tplVerts.size() );
	tplVerts.push_back( makeVert( 0.0f, 0.0f, -1.0f, 0.5f, 1.0f ) );

	std::vector<std::uint32_t> tplIdx;
	tplIdx.reserve( size_t( kSegs ) * size_t( kRings - 1 ) * 6u );
	// Top cap (CCW outward)
	for ( int s = 0; s < kSegs; s++ ) {
		const std::uint32_t a = 1u + static_cast<std::uint32_t>( s );
		const std::uint32_t b = 1u + static_cast<std::uint32_t>( ( s + 1 ) % kSegs );
		tplIdx.push_back( 0u );
		tplIdx.push_back( a );
		tplIdx.push_back( b );
	}
	// Middle quads
	for ( int r = 0; r < kRings - 2; r++ ) {
		const std::uint32_t r0 = 1u + static_cast<std::uint32_t>( r * kSegs );
		const std::uint32_t r1 = 1u + static_cast<std::uint32_t>( ( r + 1 ) * kSegs );
		for ( int s = 0; s < kSegs; s++ ) {
			const std::uint32_t sn = static_cast<std::uint32_t>( ( s + 1 ) % kSegs );
			const std::uint32_t v00 = r0 + static_cast<std::uint32_t>( s );
			const std::uint32_t v01 = r0 + sn;
			const std::uint32_t v10 = r1 + static_cast<std::uint32_t>( s );
			const std::uint32_t v11 = r1 + sn;
			tplIdx.push_back( v00 ); tplIdx.push_back( v10 ); tplIdx.push_back( v11 );
			tplIdx.push_back( v00 ); tplIdx.push_back( v11 ); tplIdx.push_back( v01 );
		}
	}
	// Bottom cap
	const std::uint32_t lastRing = 1u + static_cast<std::uint32_t>( ( kRings - 2 ) * kSegs );
	for ( int s = 0; s < kSegs; s++ ) {
		const std::uint32_t a = lastRing + static_cast<std::uint32_t>( s );
		const std::uint32_t b = lastRing + static_cast<std::uint32_t>( ( s + 1 ) % kSegs );
		tplIdx.push_back( a );
		tplIdx.push_back( southPoleIdx );
		tplIdx.push_back( b );
	}

	const std::size_t nDots = chunk.lightDots.size();
	const int totalVerts = static_cast<int>( nDots * tplVerts.size() );
	const int totalIdx = static_cast<int>( nDots * tplIdx.size() );

	QSharedPointer<CellMesh> cm( new CellMesh );
	cm->withColour = true;
	cm->verts.resize( totalVerts );
	cm->norms.resize( totalVerts );
	cm->tangents.resize( totalVerts );
	cm->bitangents.resize( totalVerts );
	cm->coords.resize( totalVerts );
	cm->colors.resize( totalVerts );
	cm->indices32.resize( totalIdx );

	Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f );
	Vector3 hi( -3.4e38f, -3.4e38f, -3.4e38f );
	int vCursor = 0;
	int iCursor = 0;
	for ( std::size_t di = 0; di < nDots; di++ ) {
		const LodhLightDot & dot = chunk.lightDots[di];
		const bool isHero = ( dot.flags & 4u ) != 0u;
		const float rVis = isHero
			? std::clamp( dot.radius * 0.11f, 36.0f, 140.0f )
			: std::clamp( dot.radius * 0.08f, 18.0f, 96.0f );
		const float cr = static_cast<float>( dot.rgb[0] ) * ( 1.0f / 255.0f );
		const float cg = static_cast<float>( dot.rgb[1] ) * ( 1.0f / 255.0f );
		const float cb = static_cast<float>( dot.rgb[2] ) * ( 1.0f / 255.0f );
		const float ca = std::clamp( dot.intensity * ( isHero ? 0.60f : 0.45f ), 0.25f, 1.0f );
		const Color4 col( cr, cg, cb, ca );

		const quint32 baseV = static_cast<quint32>( vCursor );
		for ( const UnitVert & uv : tplVerts ) {
			const Vector3 p(
				dot.pos[0] + uv.nx * rVis,
				dot.pos[1] + uv.ny * rVis,
				dot.pos[2] + uv.nz * rVis );
			for ( int k = 0; k < 3; k++ ) {
				lo[k] = std::min( lo[k], p[k] );
				hi[k] = std::max( hi[k], p[k] );
			}
			cm->verts[vCursor] = p;
			cm->norms[vCursor] = Vector3( uv.nx, uv.ny, uv.nz );
			cm->tangents[vCursor] = Vector3( uv.tx, uv.ty, uv.tz );
			cm->bitangents[vCursor] = Vector3( uv.bx, uv.by, uv.bz );
			cm->coords[vCursor] = Vector2( uv.u, uv.v );
			cm->colors[vCursor] = col;
			vCursor++;
		}
		for ( std::uint32_t ti : tplIdx )
			cm->indices32[iCursor++] = baseV + ti;
	}

	// Additive BSEffectShaderProperty with view-angle radial falloff + NiAlphaProperty (SRC_ALPHA, ONE)
	QModelIndex iShader = nif->insertNiBlock( QStringLiteral( "BSEffectShaderProperty" ) );
	// SF1: ZBuffer_Test (1<<31) | Use_Falloff (1<<6) | Vertex_Alpha (1<<3)
	nif->set<quint32>( iShader, "Shader Flags 1", 0x80000048u );
	// SF2: Vertex_Colors (1<<5); ZBuffer_Write OFF, Double_Sided OFF (front-hemisphere radial glow)
	nif->set<quint32>( iShader, "Shader Flags 2", 0x00000020u );
	nif->set<Vector2>( iShader, "UV Scale", Vector2( 1.0f, 1.0f ) );
	nif->set<Vector2>( iShader, "UV Offset", Vector2( 0.0f, 0.0f ) );
	nif->set<QString>( iShader, "Source Texture", QStringLiteral( "#FFFFFFFF" ) );
	nif->set<QString>( iShader, "Normal Texture", QStringLiteral( "#8080FFFF" ) );
	nif->set<Color4>( iShader, "Base Color", Color4( 1.0f, 1.0f, 1.0f, 1.0f ) );
	nif->set<float>( iShader, "Base Color Scale", 1.6f );
	nif->set<float>( iShader, "Falloff Start Angle", 0.08f );
	nif->set<float>( iShader, "Falloff Stop Angle", 0.92f );
	nif->set<float>( iShader, "Falloff Start Opacity", 0.0f );
	nif->set<float>( iShader, "Falloff Stop Opacity", 1.0f );

	QModelIndex iAlpha = nif->insertNiBlock( QStringLiteral( "NiAlphaProperty" ) );
	// Flags 0x200D: alphaBlend=1, src=GL_SRC_ALPHA (6), dst=GL_ONE (0), no-sort (0x2000)
	nif->set<quint16>( iAlpha, "Flags", 0x200Du );
	nif->set<quint8>( iAlpha, "Threshold", 0u );

	// Full-precision FO4 BSTriShape descriptor: VF_VERTEX | VF_UV | VF_NORMALS | VF_TANGENTS | VF_COLORS
	BSVertexDesc vertexDesc( 0x0041B00000650407ULL );
	vertexDesc.SetFlag( VertexFlags::VF_COLORS );
	vertexDesc.ResetAttributeOffsets( 130 );

	QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
	nif->set<QString>( iShape, "Name", QStringLiteral( "LodhLightDots" ) );
	nif->set<quint32>( iShape, "Flags", 14 );
	nif->set<float>( iShape, "Scale", 1.0f );
	nif->set<Vector3>( iShape, "Translation", Vector3( 0.0f, 0.0f, 0.0f ) );
	nif->set<BSVertexDesc>( iShape, "Vertex Desc", vertexDesc );
	nif->set<quint32>( iShape, "Num Vertices", 0u );
	nif->set<quint32>( iShape, "Num Triangles", 0u );
	nif->set<quint32>( iShape, "Data Size", 0u );

	QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
	if ( iBound.isValid() ) {
		const Vector3 center = ( lo + hi ) * 0.5f;
		nif->set<Vector3>( iBound, "Center", center );
		nif->set<float>( iBound, "Radius", ( hi - center ).length() );
	}

	cellMeshPut( nif, iShape, cm );
	nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );
	nif->setLink( iShape, "Alpha Property", nif->getBlockNumber( iAlpha ) );
	addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );

	return static_cast<int>( nDots );
}
