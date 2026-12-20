#include "lodsdf.h"
#include "lodifile.h"
#include "lodofile.h"
#include "lodtfile.h"
#include "lodvfile.h"

#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

namespace {

struct SolidBox {
	float cx, cy, cz;
	float hx, hy, hz;
};

inline float sdBox( float px, float py, float pz, const SolidBox & b )
{
	const float qx = std::fabs( px - b.cx ) - b.hx;
	const float qy = std::fabs( py - b.cy ) - b.hy;
	const float qz = std::fabs( pz - b.cz ) - b.hz;
	const float ox = std::max( qx, 0.0f );
	const float oy = std::max( qy, 0.0f );
	const float oz = std::max( qz, 0.0f );
	const float outD = std::sqrt( ox * ox + oy * oy + oz * oz );
	const float inD = std::min( std::max( { qx, qy, qz } ), 0.0f );
	return outD + inD;
}

inline qint8 encodeSnorm8( float dist, float maxDist )
{
	if ( maxDist <= 1e-4f ) return 0;
	const float n = std::clamp( dist / maxDist, -1.0f, 1.0f );
	return qint8( std::clamp( int( std::lround( n * 127.0f ) ), -127, 127 ) );
}

inline float decodeSnorm8( qint8 v, float maxDist )
{
	return ( float( v ) / 127.0f ) * maxDist;
}

} // namespace

bool lodSdfBake( const QString & lodlPath, const LodoLibrary * optLodo, const LodiTable * optLodi,
	const LodSdfConfig & cfg, LodClipmapSdf & outSdf, QString * errorOut, const LodiHeader * optLodiHdr )
{
	outSdf = LodClipmapSdf{};
	LodtFile lodl;
	if ( !lodl.open( lodlPath, errorOut ) )
		return false;
	lodl.setBlockCacheSize( 64 );

	const int cellsX = lodl.cellsX();
	const int cellsY = lodl.cellsY();
	const int spc = lodl.samplesPerCell();
	if ( cellsX <= 0 || cellsY <= 0 || spc <= 0 ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodSdfBake: empty .lodl" );
		return false;
	}

	// Fast 1-sample-per-cell terrain height cache
	std::vector<float> cellH( size_t( cellsX ) * size_t( cellsY ), 0.0f );
	for ( int cy = 0; cy < cellsY; cy++ ) {
		const int gy = std::min( cellsY * spc - 1, cy * spc + spc / 2 );
		for ( int cx = 0; cx < cellsX; cx++ ) {
			const int gx = std::min( cellsX * spc - 1, cx * spc + spc / 2 );
			cellH[size_t( cy ) * size_t( cellsX ) + size_t( cx )] = lodl.height( gx, gy );
		}
	}
	const float worldMinX = float( lodl.cellMinX() ) * 4096.0f;
	const float worldMinY = float( lodl.cellMinY() ) * 4096.0f;
	float centerX = cfg.centerX;
	float centerY = cfg.centerY;
	float centerZ = cfg.centerZ;
	if ( cfg.autoCenter ) {
		centerX = worldMinX + 0.5f * float( cellsX ) * 4096.0f;
		centerY = worldMinY + 0.5f * float( cellsY ) * 4096.0f;
		std::vector<float> sortedH = cellH;
		std::nth_element( sortedH.begin(), sortedH.begin() + sortedH.size() / 2u, sortedH.end() );
		centerZ = sortedH[sortedH.size() / 2u] + 512.0f;
	}
	auto sampleTerrainZ = [&]( float wx, float wy ) -> float {
		const float fx = ( wx - worldMinX ) / 4096.0f - 0.5f;
		const float fy = ( wy - worldMinY ) / 4096.0f - 0.5f;
		const int x0 = std::clamp( int( std::floor( fx ) ), 0, cellsX - 1 );
		const int y0 = std::clamp( int( std::floor( fy ) ), 0, cellsY - 1 );
		const int x1 = std::min( cellsX - 1, x0 + 1 );
		const int y1 = std::min( cellsY - 1, y0 + 1 );
		const float tx = std::clamp( fx - float( x0 ), 0.0f, 1.0f );
		const float ty = std::clamp( fy - float( y0 ), 0.0f, 1.0f );
		const float h00 = cellH[size_t( y0 * cellsX + x0 )];
		const float h10 = cellH[size_t( y0 * cellsX + x1 )];
		const float h01 = cellH[size_t( y1 * cellsX + x0 )];
		const float h11 = cellH[size_t( y1 * cellsX + x1 )];
		return ( h00 * ( 1.0f - tx ) + h10 * tx ) * ( 1.0f - ty )
			+ ( h01 * ( 1.0f - tx ) + h11 * tx ) * ty;
	};

	// Collect major building / bridge / overpass solid proxies from .lodo + .lodi
	std::vector<SolidBox> boxes;
	if ( optLodo && optLodi ) {
		lodiForEachWorldInstance( optLodiHdr, *optLodi, [&]( const LodiInstance & inst, const float xyz[3], float sc ) {
			if ( inst.baseId >= optLodo->bases.size() ) return;
			const float r = optLodo->bases[inst.baseId].boundRadius * sc;
			if ( r < 384.0f ) return; // keep major landmarks, buildings, bridges, overpasses
			const float h = r * 0.65f;
			boxes.push_back( { xyz[0], xyz[1], xyz[2] + h * 0.5f, h, h, h * 0.5f } );
		} );
	}

	const int dx = std::clamp( cfg.dimX, 16, 128 );
	const int dy = std::clamp( cfg.dimY, 16, 128 );
	const int dz = std::clamp( cfg.dimZ, 8, 64 );
	const int clips = std::clamp( cfg.clipCount, 1, 4 );
	const size_t clipVol = size_t( dx ) * size_t( dy ) * size_t( dz );

	outSdf.header.magic = FsLod::kClipmapSdfMagic;
	outSdf.header.version = FsLod::kClipmapSdfVersion;
	outSdf.header.centerWorld[0] = centerX;
	outSdf.header.centerWorld[1] = centerY;
	outSdf.header.centerWorld[2] = centerZ;
	outSdf.header.baseVoxelSizeFo4 = std::max( 32.0f, cfg.baseVoxelSizeFo4 );
	outSdf.header.dimX = quint16( dx );
	outSdf.header.dimY = quint16( dy );
	outSdf.header.dimZ = quint16( dz );
	outSdf.header.clipCount = quint16( clips );
	outSdf.header.maxDistMultiplier = std::max( 1.0f, cfg.maxDistMultiplier );
	outSdf.header.payloadBytes = quint32( clipVol * size_t( clips ) );
	outSdf.header.reserved = 0u;
	outSdf.voxels.assign( clipVol * size_t( clips ), 127 );

	for ( int c = 0; c < clips; c++ ) {
		const float vStep = outSdf.header.baseVoxelSizeFo4 * std::pow( 4.0f, float( c ) );
		const float maxDist = vStep * outSdf.header.maxDistMultiplier;
		const float halfX = 0.5f * float( dx ) * vStep;
		const float halfY = 0.5f * float( dy ) * vStep;
		const float halfZ = 0.5f * float( dz ) * vStep;
		const float ox = centerX - halfX;
		const float oy = centerY - halfY;
		const float oz = centerZ - halfZ;

		// Pre-filter solid boxes overlapping this clipmap's expanded AABB
		std::vector<SolidBox> localBoxes;
		for ( const SolidBox & b : boxes ) {
			if ( b.cx + b.hx + maxDist < ox || b.cx - b.hx - maxDist > ox + 2.0f * halfX ) continue;
			if ( b.cy + b.hy + maxDist < oy || b.cy - b.hy - maxDist > oy + 2.0f * halfY ) continue;
			if ( b.cz + b.hz + maxDist < oz || b.cz - b.hz - maxDist > oz + 2.0f * halfZ ) continue;
			localBoxes.push_back( b );
		}

		// Wave 306: Build 2D spatial column grid (dx x dy) so each voxel only tests overlapping buildings (50x+ speedup!)
		std::vector<std::vector<quint32>> colBoxes( size_t( dx ) * size_t( dy ) );
		const float invStep = 1.0f / vStep;
		for ( quint32 bi = 0; bi < quint32( localBoxes.size() ); bi++ ) {
			const SolidBox & b = localBoxes[bi];
			const int x0 = std::clamp( int( std::floor( ( b.cx - b.hx - maxDist - ox ) * invStep ) ), 0, dx - 1 );
			const int x1 = std::clamp( int( std::floor( ( b.cx + b.hx + maxDist - ox ) * invStep ) ), 0, dx - 1 );
			const int y0 = std::clamp( int( std::floor( ( b.cy - b.hy - maxDist - oy ) * invStep ) ), 0, dy - 1 );
			const int y1 = std::clamp( int( std::floor( ( b.cy + b.hy + maxDist - oy ) * invStep ) ), 0, dy - 1 );
			for ( int cy = y0; cy <= y1; cy++ )
				for ( int cx = x0; cx <= x1; cx++ )
					colBoxes[size_t( cy ) * size_t( dx ) + size_t( cx )].push_back( bi );
		}

		qint8 * dstClip = outSdf.voxels.data() + size_t( c ) * clipVol;
		const unsigned int hwThreads = std::max( 1u, std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( dy ) ) );
		std::atomic<quint64> clipSolid{ 0u };
		std::atomic<quint64> clipBldg{ 0u };
		auto worker = [&]( int yBegin, int yEnd ) {
			quint64 locSolid = 0u, locBldg = 0u;
			const float gradStep = std::max( 512.0f, vStep );
			const float inv2Grad = 0.5f / gradStep;
			for ( int vy = yBegin; vy < yEnd; vy++ ) {
				const float wy = oy + ( float( vy ) + 0.5f ) * vStep;
				for ( int vx = 0; vx < dx; vx++ ) {
					const float wx = ox + ( float( vx ) + 0.5f ) * vStep;
					const float tz = sampleTerrainZ( wx, wy );
					// Wave 306: 1-Lipschitz terrain SDF scaling using central-difference slope
					const float gx = ( sampleTerrainZ( wx + gradStep, wy ) - sampleTerrainZ( wx - gradStep, wy ) ) * inv2Grad;
					const float gy = ( sampleTerrainZ( wx, wy + gradStep ) - sampleTerrainZ( wx, wy - gradStep ) ) * inv2Grad;
					const float invSlope = 1.0f / std::sqrt( 1.0f + gx * gx + gy * gy );
					const auto & cList = colBoxes[size_t( vy ) * size_t( dx ) + size_t( vx )];
					for ( int vz = 0; vz < dz; vz++ ) {
						const float wz = oz + ( float( vz ) + 0.5f ) * vStep;
						float d = ( wz - tz ) * invSlope;
						bool hitBldg = false;
						for ( quint32 bi : cList ) {
							const float bd = sdBox( wx, wy, wz, localBoxes[bi] );
							if ( bd < d ) { d = bd; hitBldg = true; }
						}
						const qint8 enc = encodeSnorm8( d, maxDist );
						dstClip[size_t( vz * dy + vy ) * size_t( dx ) + size_t( vx )] = enc;
						if ( enc <= 0 ) {
							locSolid++;
							if ( hitBldg ) locBldg++;
						}
					}
				}
			}
			clipSolid.fetch_add( locSolid, std::memory_order_relaxed );
			clipBldg.fetch_add( locBldg, std::memory_order_relaxed );
		};
		if ( hwThreads <= 1u ) {
			worker( 0, dy );
		} else {
			std::vector<std::thread> threads;
			threads.reserve( hwThreads );
			for ( unsigned int t = 0; t < hwThreads; t++ ) {
				const int y0 = int( ( size_t( dy ) * t ) / hwThreads );
				const int y1 = int( ( size_t( dy ) * ( t + 1u ) ) / hwThreads );
				if ( y0 < y1 )
					threads.emplace_back( worker, y0, y1 );
			}
			for ( auto & th : threads ) th.join();
		}
		outSdf.solidVoxels += clipSolid.load( std::memory_order_relaxed );
		outSdf.buildingVoxels += clipBldg.load( std::memory_order_relaxed );
	}

	outSdf.header.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( outSdf.voxels.data() ), outSdf.header.payloadBytes );
	return true;
}

float lodSdfSample( const LodClipmapSdf & sdf, float wx, float wy, float wz )
{
	if ( sdf.voxels.empty() || sdf.header.dimX == 0u ) return 1e6f;
	const size_t clipVol = size_t( sdf.header.dimX ) * size_t( sdf.header.dimY ) * size_t( sdf.header.dimZ );
	for ( int c = 0; c < int( sdf.header.clipCount ); c++ ) {
		const float vStep = sdf.header.baseVoxelSizeFo4 * std::pow( 4.0f, float( c ) );
		const float halfX = 0.5f * float( sdf.header.dimX ) * vStep;
		const float halfY = 0.5f * float( sdf.header.dimY ) * vStep;
		const float halfZ = 0.5f * float( sdf.header.dimZ ) * vStep;
		const float fx = ( wx - ( sdf.header.centerWorld[0] - halfX ) ) / vStep - 0.5f;
		const float fy = ( wy - ( sdf.header.centerWorld[1] - halfY ) ) / vStep - 0.5f;
		const float fz = ( wz - ( sdf.header.centerWorld[2] - halfZ ) ) / vStep - 0.5f;
		if ( fx >= 0.0f && fx < float( sdf.header.dimX - 1 )
			&& fy >= 0.0f && fy < float( sdf.header.dimY - 1 )
			&& fz >= 0.0f && fz < float( sdf.header.dimZ - 1 ) ) {
			const int x0 = int( std::floor( fx ) );
			const int y0 = int( std::floor( fy ) );
			const int z0 = int( std::floor( fz ) );
			const float tx = fx - float( x0 ), ty = fy - float( y0 ), tz = fz - float( z0 );
			const float maxDist = vStep * sdf.header.maxDistMultiplier;
			const qint8 * cv = sdf.voxels.data() + size_t( c ) * clipVol;
			auto at = [&]( int x, int y, int z ) -> float {
				return decodeSnorm8( cv[size_t( z * sdf.header.dimY + y ) * size_t( sdf.header.dimX ) + size_t( x )], maxDist );
			};
			const float c000 = at( x0, y0, z0 ), c100 = at( x0 + 1, y0, z0 );
			const float c010 = at( x0, y0 + 1, z0 ), c110 = at( x0 + 1, y0 + 1, z0 );
			const float c001 = at( x0, y0, z0 + 1 ), c101 = at( x0 + 1, y0, z0 + 1 );
			const float c011 = at( x0, y0 + 1, z0 + 1 ), c111 = at( x0 + 1, y0 + 1, z0 + 1 );
			const float c00 = c000 * ( 1.0f - tx ) + c100 * tx;
			const float c10 = c010 * ( 1.0f - tx ) + c110 * tx;
			const float c01 = c001 * ( 1.0f - tx ) + c101 * tx;
			const float c11 = c011 * ( 1.0f - tx ) + c111 * tx;
			const float c0 = c00 * ( 1.0f - ty ) + c10 * ty;
			const float c1 = c01 * ( 1.0f - ty ) + c11 * ty;
			return c0 * ( 1.0f - tz ) + c1 * tz;
		}
	}
	return 1e6f;
}

float lodSdfTraceSoftShadow( const LodClipmapSdf & sdf, float ox, float oy, float oz,
	float dx, float dy, float dz, float maxDistFo4, float kSoftness )
{
	const float len = std::sqrt( dx * dx + dy * dy + dz * dz );
	if ( len < 1e-6f ) return 1.0f;
	dx /= len; dy /= len; dz /= len;

	float res = 1.0f;
	float t = sdf.header.baseVoxelSizeFo4 * 0.5f;
	for ( int i = 0; i < 48 && t < maxDistFo4; i++ ) {
		const float h = lodSdfSample( sdf, ox + dx * t, oy + dy * t, oz + dz * t );
		if ( h <= 1.0f ) return 0.0f;
		res = std::min( res, kSoftness * h / t );
		t += std::max( h, sdf.header.baseVoxelSizeFo4 * 0.25f );
	}
	return std::clamp( res, 0.0f, 1.0f );
}

bool lodSdfWrite( const QString & outPath, const LodClipmapSdf & sdf, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	if ( sdf.voxels.empty() ) return fail( QStringLiteral( "lodsdf empty" ) );
	FsLod::ClipmapSdfHeader hdr = sdf.header;
	hdr.magic = FsLod::kClipmapSdfMagic;
	hdr.version = FsLod::kClipmapSdfVersion;
	hdr.payloadBytes = quint32( sdf.voxels.size() );
	hdr.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( sdf.voxels.data() ), sdf.voxels.size() );
	QByteArray buf( qsizetype( sizeof( hdr ) + sdf.voxels.size() ), Qt::Uninitialized );
	std::memcpy( buf.data(), &hdr, sizeof( hdr ) );
	std::memcpy( buf.data() + sizeof( hdr ), sdf.voxels.data(), sdf.voxels.size() );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() ) return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodSdfRead( const QString & inPath, LodClipmapSdf & outSdf, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FsLod::ClipmapSdfHeader ) ) return fail( QStringLiteral( "lodsdf truncated" ) );
	FsLod::ClipmapSdfHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( hdr ) );
	if ( hdr.magic != FsLod::kClipmapSdfMagic || hdr.version != FsLod::kClipmapSdfVersion )
		return fail( QStringLiteral( "lodsdf bad header" ) );
	if ( size_t( buf.size() ) != sizeof( hdr ) + size_t( hdr.payloadBytes ) )
		return fail( QStringLiteral( "lodsdf size mismatch" ) );
	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), hdr.payloadBytes );
	if ( crc != hdr.crc32 ) return fail( QStringLiteral( "lodsdf CRC32 mismatch" ) );
	outSdf = LodClipmapSdf{};
	outSdf.header = hdr;
	outSdf.voxels.resize( hdr.payloadBytes );
	if ( hdr.payloadBytes ) std::memcpy( outSdf.voxels.data(), buf.constData() + sizeof( hdr ), hdr.payloadBytes );
	return true;
}

int lodSdfRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Synthetic 3D clipmap SDF with a highway overpass slab floating at Z=[400..600] over open ground Z=0!
	LodClipmapSdf sdf;
	sdf.header.magic = FsLod::kClipmapSdfMagic;
	sdf.header.version = FsLod::kClipmapSdfVersion;
	sdf.header.centerWorld[0] = 0.0f; sdf.header.centerWorld[1] = 0.0f; sdf.header.centerWorld[2] = 400.0f;
	sdf.header.baseVoxelSizeFo4 = 64.0f;
	sdf.header.dimX = 32; sdf.header.dimY = 32; sdf.header.dimZ = 16;
	sdf.header.clipCount = 1;
	sdf.header.maxDistMultiplier = 4.0f;
	const size_t vol = 32u * 32u * 16u;
	sdf.voxels.resize( vol );
	const SolidBox overpass{ 0.0f, 0.0f, 500.0f, 300.0f, 300.0f, 100.0f };
	const float maxDist = 64.0f * 4.0f;
	for ( int vz = 0; vz < 16; vz++ ) {
		const float wz = ( 400.0f - 512.0f ) + ( float( vz ) + 0.5f ) * 64.0f;
		for ( int vy = 0; vy < 32; vy++ ) {
			const float wy = -1024.0f + ( float( vy ) + 0.5f ) * 64.0f;
			for ( int vx = 0; vx < 32; vx++ ) {
				const float wx = -1024.0f + ( float( vx ) + 0.5f ) * 64.0f;
				const float d = std::min( wz, sdBox( wx, wy, wz, overpass ) );
				sdf.voxels[size_t( vz * 32 + vy ) * 32u + size_t( vx )] = encodeSnorm8( d, maxDist );
			}
		}
	}
	sdf.header.payloadBytes = quint32( vol );

	const float shUnder = lodSdfTraceSoftShadow( sdf, 0.0f, 0.0f, 80.0f, 0.0f, 0.0f, 1.0f, 2000.0f, 8.0f );
	const float shOpen  = lodSdfTraceSoftShadow( sdf, 700.0f, 0.0f, 80.0f, 0.0f, 0.0f, 1.0f, 2000.0f, 8.0f );
	check( shUnder < 0.05f && shOpen > 0.95f,
		"lodSdfTraceSoftShadow casts soft shadow under floating overpass (0.0) and leaves open ground lit (1.0)" );

	const QString p = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.lodsdf" );
	LodClipmapSdf rd; QString err;
	check( lodSdfWrite( p, sdf, &err ) && lodSdfRead( p, rd, &err ) && rd.voxels == sdf.voxels,
		".lodsdf v1 3D clipmap SDF CRC32 round-trip PASS" );
	QFile::remove( p );
	return fails;
}
