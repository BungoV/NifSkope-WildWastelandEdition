#include "lodenvprobe.h"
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

inline quint16 floatToHalf( float f )
{
	quint32 x = 0;
	std::memcpy( &x, &f, 4 );
	const quint32 sign = ( x >> 16 ) & 0x8000u;
	int exp = int( ( x >> 23 ) & 0xFFu ) - 127 + 15;
	quint32 mant = x & 0x007FFFFFu;
	if ( exp <= 0 ) return quint16( sign );
	if ( exp >= 31 ) return quint16( sign | 0x7BFFu );
	return quint16( sign | ( quint32( exp ) << 10 ) | ( mant >> 13 ) );
}

inline float halfToFloat( quint16 h )
{
	const quint32 sign = quint32( h & 0x8000u ) << 16;
	const quint32 exp = ( h >> 10 ) & 0x1Fu;
	const quint32 mant = h & 0x03FFu;
	quint32 out = 0;
	if ( exp == 0u ) {
		out = sign;
	} else if ( exp == 31u ) {
		out = sign | 0x7F800000u | ( mant << 13 );
	} else {
		out = sign | ( ( exp + 112u ) << 23 ) | ( mant << 13 );
	}
	float f = 0.0f;
	std::memcpy( &f, &out, 4 );
	return f;
}

// Full-sphere octahedral UV in [0..1]^2 -> unit direction (dx, dy, dz)
inline void octUvToDir( float u, float v, float & dx, float & dy, float & dz )
{
	float ox = u * 2.0f - 1.0f;
	float oy = v * 2.0f - 1.0f;
	float oz = 1.0f - std::fabs( ox ) - std::fabs( oy );
	if ( oz < 0.0f ) {
		const float oldX = ox;
		ox = ( 1.0f - std::fabs( oy ) ) * ( oldX >= 0.0f ? 1.0f : -1.0f );
		oy = ( 1.0f - std::fabs( oldX ) ) * ( oy >= 0.0f ? 1.0f : -1.0f );
	}
	const float len = std::sqrt( ox * ox + oy * oy + oz * oz );
	if ( len > 1e-6f ) { dx = ox / len; dy = oy / len; dz = oz / len; }
	else { dx = 0.0f; dy = 0.0f; dz = 1.0f; }
}

// Unit direction (dx, dy, dz) -> full-sphere octahedral UV in [0..1]^2
inline void dirToOctUv( float dx, float dy, float dz, float & u, float & v )
{
	const float l1 = std::fabs( dx ) + std::fabs( dy ) + std::fabs( dz );
	if ( l1 < 1e-6f ) { u = 0.5f; v = 0.5f; return; }
	float ox = dx / l1;
	float oy = dy / l1;
	if ( dz < 0.0f ) {
		const float oldX = ox;
		ox = ( 1.0f - std::fabs( oy ) ) * ( oldX >= 0.0f ? 1.0f : -1.0f );
		oy = ( 1.0f - std::fabs( oldX ) ) * ( oy >= 0.0f ? 1.0f : -1.0f );
	}
	u = std::clamp( ox * 0.5f + 0.5f, 0.0f, 1.0f );
	v = std::clamp( oy * 0.5f + 0.5f, 0.0f, 1.0f );
}

struct SkylineColumn {
	float cx, cy, baseZ, topZ, radius;
	float rgb[3];
};

void buildMipChainForProbe( quint16 * probeBase, int probeDim, int mipCount )
{
	std::vector<float> cur( size_t( probeDim * probeDim ) * 4u );
	for ( size_t i = 0; i < cur.size(); i++ )
		cur[i] = halfToFloat( probeBase[i] );

	size_t dstTexelOff = size_t( probeDim * probeDim );
	int dim = probeDim;
	for ( int m = 1; m < mipCount; m++ ) {
		const int nextDim = std::max( 1, dim >> 1 );
		std::vector<float> next( size_t( nextDim * nextDim ) * 4u, 0.0f );
		for ( int y = 0; y < nextDim; y++ ) {
			for ( int x = 0; x < nextDim; x++ ) {
				float acc[4] = { 0, 0, 0, 0 };
				for ( int dy = 0; dy < 2; dy++ ) {
					const int sy = std::min( dim - 1, y * 2 + dy );
					for ( int dx = 0; dx < 2; dx++ ) {
						const int sx = std::min( dim - 1, x * 2 + dx );
						const size_t si = size_t( sy * dim + sx ) * 4u;
						for ( int c = 0; c < 4; c++ ) acc[c] += cur[si + size_t( c )];
					}
				}
				const size_t di = size_t( y * nextDim + x ) * 4u;
				for ( int c = 0; c < 4; c++ ) {
					const float v = acc[c] * 0.25f;
					next[di + size_t( c )] = v;
					probeBase[( dstTexelOff + size_t( y * nextDim + x ) ) * 4u + size_t( c )] = floatToHalf( v );
				}
			}
		}
		dstTexelOff += size_t( nextDim * nextDim );
		dim = nextDim;
		cur = std::move( next );
	}
}

void computeMipLayout( int probeDim, quint16 & outMipCount, quint32 & outTexelsPerProbe )
{
	outMipCount = 0;
	outTexelsPerProbe = 0;
	int d = probeDim;
	while ( d >= 1 ) {
		outMipCount++;
		outTexelsPerProbe += quint32( d * d );
		if ( d == 1 ) break;
		d >>= 1;
	}
}

void sampleProbeMip( const quint16 * probeBase, int probeDim, int mip, float u, float v, float outRgba[4] )
{
	size_t off = 0;
	int d = probeDim;
	for ( int m = 0; m < mip && d > 1; m++ ) {
		off += size_t( d * d );
		d >>= 1;
	}
	const float fx = std::clamp( u * float( d ) - 0.5f, 0.0f, float( d - 1 ) );
	const float fy = std::clamp( v * float( d ) - 0.5f, 0.0f, float( d - 1 ) );
	const int x0 = int( std::floor( fx ) );
	const int y0 = int( std::floor( fy ) );
	const int x1 = std::min( d - 1, x0 + 1 );
	const int y1 = std::min( d - 1, y0 + 1 );
	const float tx = fx - float( x0 );
	const float ty = fy - float( y0 );

	auto readPx = [&]( int x, int y, float rgba[4] ) {
		const size_t idx = ( off + size_t( y * d + x ) ) * 4u;
		for ( int c = 0; c < 4; c++ ) rgba[c] = halfToFloat( probeBase[idx + size_t( c )] );
	};
	float c00[4], c10[4], c01[4], c11[4];
	readPx( x0, y0, c00 ); readPx( x1, y0, c10 );
	readPx( x0, y1, c01 ); readPx( x1, y1, c11 );
	for ( int c = 0; c < 4; c++ ) {
		const float a = c00[c] * ( 1.0f - tx ) + c10[c] * tx;
		const float b = c01[c] * ( 1.0f - tx ) + c11[c] * tx;
		outRgba[c] = a * ( 1.0f - ty ) + b * ty;
	}
}

} // namespace

bool lodEnvProbeBake( const QString & lodlPath, const LodoLibrary * optLodo, const LodiTable * optLodi,
	const LodEnvProbeConfig & cfg, LodEnvProbeGrid & outGrid, QString * errorOut, const LodiHeader * optLodiHdr )
{
	outGrid = LodEnvProbeGrid{};
	LodtFile lodl;
	if ( !lodl.open( lodlPath, errorOut ) )
		return false;
	lodl.setBlockCacheSize( 64 );

	const int cellsX = lodl.cellsX();
	const int cellsY = lodl.cellsY();
	const int spc = lodl.samplesPerCell();
	if ( cellsX <= 0 || cellsY <= 0 || spc <= 0 ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodEnvProbeBake: empty .lodl" );
		return false;
	}

	// Build a fast 1-sample-per-cell coarse heightfield cache for horizon raymarching (microseconds per probe!)
	const int hfW = cellsX;
	const int hfH = cellsY;
	std::vector<float> cellH( size_t( hfW * hfH ), 0.0f );
	for ( int cy = 0; cy < hfH; cy++ ) {
		const int gy = std::min( cellsY * spc - 1, cy * spc + spc / 2 );
		for ( int cx = 0; cx < hfW; cx++ ) {
			const int gx = std::min( cellsX * spc - 1, cx * spc + spc / 2 );
			cellH[size_t( cy * hfW + cx )] = lodl.height( gx, gy );
		}
	}
	const float waterZ = lodl.hasDefaultWater() ? lodl.defaultWaterHeight() : -1e30f;
	const float worldMinX = float( lodl.cellMinX() ) * 4096.0f;
	const float worldMinY = float( lodl.cellMinY() ) * 4096.0f;

	auto sampleTerrainZ = [&]( float wx, float wy ) -> float {
		const float fx = ( wx - worldMinX ) / 4096.0f - 0.5f;
		const float fy = ( wy - worldMinY ) / 4096.0f - 0.5f;
		const int x0 = std::clamp( int( std::floor( fx ) ), 0, hfW - 1 );
		const int y0 = std::clamp( int( std::floor( fy ) ), 0, hfH - 1 );
		const int x1 = std::min( hfW - 1, x0 + 1 );
		const int y1 = std::min( hfH - 1, y0 + 1 );
		const float tx = std::clamp( fx - float( x0 ), 0.0f, 1.0f );
		const float ty = std::clamp( fy - float( y0 ), 0.0f, 1.0f );
		const float h00 = cellH[size_t( y0 * hfW + x0 )];
		const float h10 = cellH[size_t( y0 * hfW + x1 )];
		const float h01 = cellH[size_t( y1 * hfW + x0 )];
		const float h11 = cellH[size_t( y1 * hfW + x1 )];
		return ( h00 * ( 1.0f - tx ) + h10 * tx ) * ( 1.0f - ty )
			+ ( h01 * ( 1.0f - tx ) + h11 * tx ) * ty;
	};

	// Extract major skyline silhouettes (buildings/towers with boundRadius >= 512 u) into a coarse 2D cell grid
	// so distant reflection probes capture downtown Boston skyscrapers & bridges!
	std::vector<float> skylineTopZ( size_t( hfW * hfH ), -1e30f );
	bool hasSkyline = false;
	if ( optLodo && optLodi && !optLodi->instances.empty() ) {
		lodiForEachWorldInstance( optLodiHdr, *optLodi, [&]( const LodiInstance & inst, const float xyz[3], float sc ) {
			if ( inst.baseId >= optLodo->bases.size() ) return;
			const float r = optLodo->bases[inst.baseId].boundRadius * sc;
			if ( r < 512.0f ) return;
			const int cx = int( std::floor( ( xyz[0] - worldMinX ) / 4096.0f ) );
			const int cy = int( std::floor( ( xyz[1] - worldMinY ) / 4096.0f ) );
			if ( cx < 0 || cx >= hfW || cy < 0 || cy >= hfH ) return;
			const float top = xyz[2] + r * 0.85f;
			float & slot = skylineTopZ[size_t( cy * hfW + cx )];
			if ( top > slot ) { slot = top; hasSkyline = true; }
		} );
	}

	const int stepCells = std::clamp( cfg.cellStep, 2, 32 );
	const int gridW = std::max( 1, ( cellsX + stepCells - 1 ) / stepCells );
	const int gridH = std::max( 1, ( cellsY + stepCells - 1 ) / stepCells );
	int probeDim = 32;
	if ( cfg.probeDim == 16 || cfg.probeDim == 32 || cfg.probeDim == 64 )
		probeDim = cfg.probeDim;

	quint16 mipCount = 0;
	quint32 texelsPerProbe = 0;
	computeMipLayout( probeDim, mipCount, texelsPerProbe );

	outGrid.header.magic = FsLod::kEnvProbeMagic;
	outGrid.header.version = FsLod::kEnvProbeVersion;
	outGrid.header.originWorldX = worldMinX + 0.5f * float( stepCells ) * 4096.0f;
	outGrid.header.originWorldY = worldMinY + 0.5f * float( stepCells ) * 4096.0f;
	outGrid.header.spacingWorld = float( stepCells ) * 4096.0f;
	outGrid.header.probeHeightOffset = cfg.probeHeightOffset;
	outGrid.header.gridW = quint16( gridW );
	outGrid.header.gridH = quint16( gridH );
	outGrid.header.probeDim = quint16( probeDim );
	outGrid.header.mipCount = mipCount;
	outGrid.header.texelsPerProbe = texelsPerProbe;
	outGrid.header.flags = 1u | ( hasSkyline ? 2u : 0u ); // bit 0: alphaIsSkyMask

	const size_t totalProbes = size_t( gridW ) * size_t( gridH );
	outGrid.rgba16f.assign( totalProbes * size_t( texelsPerProbe ) * 4u, 0u );

	// Precompute logarithmic march distances
	const int nSteps = std::clamp( cfg.raySteps, 8, 96 );
	std::vector<float> stepDist( static_cast<size_t>( nSteps ), 0.0f );
	for ( int s = 0; s < nSteps; s++ ) {
		const float t = float( s + 1 ) / float( nSteps );
		stepDist[size_t( s )] = 2048.0f + ( cfg.maxRayDistFo4 - 2048.0f ) * ( t * t );
	}

	// Wave 306: Parallelize probe rows across hardware threads
	std::atomic<quint64> totSky{ 0u }, totTerr{ 0u }, totSkyline{ 0u };
	auto bakeRows = [&]( int yBegin, int yEnd ) {
		quint64 locSky = 0u, locTerr = 0u, locSkyline = 0u;
		for ( int py = yBegin; py < yEnd; py++ ) {
			const float wy = outGrid.header.originWorldY + float( py ) * outGrid.header.spacingWorld;
			for ( int px = 0; px < gridW; px++ ) {
				const float wx = outGrid.header.originWorldX + float( px ) * outGrid.header.spacingWorld;
				const float groundZ = std::max( sampleTerrainZ( wx, wy ), waterZ );
				const float wz = groundZ + cfg.probeHeightOffset;
				quint16 * probeBase = outGrid.rgba16f.data() + ( size_t( py * gridW + px ) * size_t( texelsPerProbe ) ) * 4u;

				for ( int ty = 0; ty < probeDim; ty++ ) {
					const float v = ( float( ty ) + 0.5f ) / float( probeDim );
					for ( int tx = 0; tx < probeDim; tx++ ) {
						const float u = ( float( tx ) + 0.5f ) / float( probeDim );
						float dx, dy, dz;
						octUvToDir( u, v, dx, dy, dz );

						float rgb[3] = { 0.0f, 0.0f, 0.0f };
						float skyMask = 1.0f;

						if ( dz < -0.02f ) {
							const bool isWater = ( sampleTerrainZ( wx, wy ) <= waterZ + 8.0f );
							if ( isWater ) { rgb[0] = 0.09f; rgb[1] = 0.14f; rgb[2] = 0.17f; }
							else           { rgb[0] = 0.18f; rgb[1] = 0.16f; rgb[2] = 0.13f; }
							skyMask = 0.0f;
							locTerr++;
						} else {
							bool hit = false;
							for ( int s = 0; s < nSteps; s++ ) {
								const float d = stepDist[size_t( s )];
								const float rx = wx + dx * d;
								const float ry = wy + dy * d;
								const float rz = wz + dz * d;
								const float tz = sampleTerrainZ( rx, ry );

								const int icx = std::clamp( int( std::floor( ( rx - worldMinX ) / 4096.0f ) ), 0, hfW - 1 );
								const int icy = std::clamp( int( std::floor( ( ry - worldMinY ) / 4096.0f ) ), 0, hfH - 1 );
								const float bTop = skylineTopZ[size_t( icy * hfW + icx )];

								if ( bTop > tz && rz <= bTop ) {
									const float atten = 1.0f - 0.35f * ( d / cfg.maxRayDistFo4 );
									rgb[0] = 0.24f * atten; rgb[1] = 0.22f * atten; rgb[2] = 0.20f * atten;
									skyMask = 0.0f;
									locSkyline++;
									hit = true;
									break;
								}
								if ( rz <= std::max( tz, waterZ ) ) {
									const bool isWater = ( tz <= waterZ + 8.0f );
									const float atten = 1.0f - 0.35f * ( d / cfg.maxRayDistFo4 );
									if ( isWater ) {
										rgb[0] = 0.10f * atten; rgb[1] = 0.15f * atten; rgb[2] = 0.18f * atten;
									} else {
										rgb[0] = 0.20f * atten; rgb[1] = 0.18f * atten; rgb[2] = 0.14f * atten;
									}
									skyMask = 0.0f;
									locTerr++;
									hit = true;
									break;
								}
							}
							if ( !hit ) {
								rgb[0] = 0.45f; rgb[1] = 0.58f; rgb[2] = 0.72f;
								skyMask = 1.0f;
								locSky++;
							}
						}

						const size_t dstIdx = size_t( ty * probeDim + tx ) * 4u;
						probeBase[dstIdx + 0u] = floatToHalf( rgb[0] );
						probeBase[dstIdx + 1u] = floatToHalf( rgb[1] );
						probeBase[dstIdx + 2u] = floatToHalf( rgb[2] );
						probeBase[dstIdx + 3u] = floatToHalf( skyMask );
					}
				}

				buildMipChainForProbe( probeBase, probeDim, mipCount );
			}
		}
		totSky.fetch_add( locSky, std::memory_order_relaxed );
		totTerr.fetch_add( locTerr, std::memory_order_relaxed );
		totSkyline.fetch_add( locSkyline, std::memory_order_relaxed );
	};
	const unsigned int hwThreads = std::max( 1u, std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( gridH ) ) );
	if ( hwThreads <= 1u || gridH < 2 ) {
		bakeRows( 0, gridH );
	} else {
		std::vector<std::thread> threads;
		threads.reserve( hwThreads );
		for ( unsigned int t = 0; t < hwThreads; t++ ) {
			const int y0 = int( ( size_t( gridH ) * t ) / hwThreads );
			const int y1 = int( ( size_t( gridH ) * ( t + 1u ) ) / hwThreads );
			if ( y0 < y1 )
				threads.emplace_back( bakeRows, y0, y1 );
		}
		for ( auto & th : threads ) th.join();
	}
	outGrid.skyTexels = totSky.load( std::memory_order_relaxed );
	outGrid.terrainHitTexels = totTerr.load( std::memory_order_relaxed );
	outGrid.skylineHitTexels = totSkyline.load( std::memory_order_relaxed );

	outGrid.header.payloadBytes = quint32( outGrid.rgba16f.size() * sizeof( quint16 ) );
	outGrid.header.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( outGrid.rgba16f.data() ), outGrid.header.payloadBytes );
	return true;
}

void lodEnvProbeSample( const LodEnvProbeGrid & grid, float worldX, float worldY,
	float dx, float dy, float dz, float roughness, float outRgba[4] )
{
	outRgba[0] = outRgba[1] = outRgba[2] = 0.0f; outRgba[3] = 1.0f;
	if ( grid.rgba16f.empty() || grid.header.gridW == 0u || grid.header.gridH == 0u || grid.header.spacingWorld <= 0.0f )
		return;

	float u = 0.5f, v = 0.5f;
	dirToOctUv( dx, dy, dz, u, v );
	const float mipF = std::clamp( roughness, 0.0f, 1.0f ) * float( std::max<int>( 0, int( grid.header.mipCount ) - 1 ) );
	const int m0 = int( std::floor( mipF ) );
	const int m1 = std::min<int>( int( grid.header.mipCount ) - 1, m0 + 1 );
	const float tm = mipF - float( m0 );

	const float gx = std::clamp( ( worldX - grid.header.originWorldX ) / grid.header.spacingWorld, 0.0f, float( grid.header.gridW - 1 ) );
	const float gy = std::clamp( ( worldY - grid.header.originWorldY ) / grid.header.spacingWorld, 0.0f, float( grid.header.gridH - 1 ) );
	const int x0 = int( std::floor( gx ) );
	const int y0 = int( std::floor( gy ) );
	const int x1 = std::min<int>( int( grid.header.gridW ) - 1, x0 + 1 );
	const int y1 = std::min<int>( int( grid.header.gridH ) - 1, y0 + 1 );
	const float tx = gx - float( x0 );
	const float ty = gy - float( y0 );

	auto evalProbe = [&]( int px, int py, float rgba[4] ) {
		const quint16 * base = grid.rgba16f.data()
			+ ( size_t( py ) * size_t( grid.header.gridW ) + size_t( px ) ) * size_t( grid.header.texelsPerProbe ) * 4u;
		float a[4], b[4];
		sampleProbeMip( base, grid.header.probeDim, m0, u, v, a );
		if ( m1 == m0 ) {
			for ( int c = 0; c < 4; c++ ) rgba[c] = a[c];
		} else {
			sampleProbeMip( base, grid.header.probeDim, m1, u, v, b );
			for ( int c = 0; c < 4; c++ ) rgba[c] = a[c] * ( 1.0f - tm ) + b[c] * tm;
		}
	};

	float p00[4], p10[4], p01[4], p11[4];
	evalProbe( x0, y0, p00 ); evalProbe( x1, y0, p10 );
	evalProbe( x0, y1, p01 ); evalProbe( x1, y1, p11 );
	for ( int c = 0; c < 4; c++ ) {
		const float a = p00[c] * ( 1.0f - tx ) + p10[c] * tx;
		const float b = p01[c] * ( 1.0f - tx ) + p11[c] * tx;
		outRgba[c] = a * ( 1.0f - ty ) + b * ty;
	}
}

bool lodEnvProbeWrite( const QString & outPath, const LodEnvProbeGrid & grid, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	if ( grid.rgba16f.empty() ) return fail( QStringLiteral( "lodprb empty" ) );
	// Wave 299: .lodprb v2 packs RGBA8_UNORM (4 B/texel, 2x smaller on disk & GPU VRAM vs RGBA16F;
	// RGB mapped from [0..2.0] HDR horizon radiance, A = 8-bit sky hit mask [0..1]).
	const size_t nCh = grid.rgba16f.size();
	std::vector<quint8> rgba8( nCh );
	for ( size_t i = 0; i < nCh; i++ ) {
		const float f = halfToFloat( grid.rgba16f[i] );
		const bool isAlpha = ( ( i & 3u ) == 3u );
		const float norm = isAlpha ? f : ( f * 0.5f );
		rgba8[i] = quint8( std::clamp( int( std::lround( norm * 255.0f ) ), 0, 255 ) );
	}
	const size_t payload = rgba8.size();
	FsLod::EnvProbeGridHeader hdr = grid.header;
	hdr.magic = FsLod::kEnvProbeMagic;
	hdr.version = FsLod::kEnvProbeVersion;
	hdr.payloadBytes = quint32( payload );
	hdr.crc32 = lodvCrc32( rgba8.data(), payload );

	QByteArray buf( qsizetype( sizeof( hdr ) + payload ), Qt::Uninitialized );
	std::memcpy( buf.data(), &hdr, sizeof( hdr ) );
	std::memcpy( buf.data() + sizeof( hdr ), rgba8.data(), payload );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodEnvProbeRead( const QString & inPath, LodEnvProbeGrid & outGrid, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FsLod::EnvProbeGridHeader ) )
		return fail( QStringLiteral( "lodprb truncated" ) );
	FsLod::EnvProbeGridHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( hdr ) );
	if ( hdr.magic != FsLod::kEnvProbeMagic
		|| ( hdr.version != FsLod::kEnvProbeVersionV1 && hdr.version != FsLod::kEnvProbeVersion ) )
		return fail( QStringLiteral( "lodprb bad header" ) );
	if ( size_t( buf.size() ) != sizeof( hdr ) + size_t( hdr.payloadBytes ) )
		return fail( QStringLiteral( "lodprb size mismatch" ) );
	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), hdr.payloadBytes );
	if ( crc != hdr.crc32 )
		return fail( QStringLiteral( "lodprb CRC32 mismatch" ) );

	outGrid = LodEnvProbeGrid{};
	outGrid.header = hdr;
	if ( hdr.version == FsLod::kEnvProbeVersion ) {
		const auto * src = reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) );
		outGrid.rgba16f.resize( hdr.payloadBytes );
		for ( size_t i = 0; i < hdr.payloadBytes; i++ ) {
			const bool isAlpha = ( ( i & 3u ) == 3u );
			const float v = ( float( src[i] ) / 255.0f ) * ( isAlpha ? 1.0f : 2.0f );
			outGrid.rgba16f[i] = floatToHalf( v );
		}
	} else {
		outGrid.rgba16f.resize( hdr.payloadBytes / sizeof( quint16 ) );
		if ( hdr.payloadBytes )
			std::memcpy( outGrid.rgba16f.data(), buf.constData() + sizeof( hdr ), hdr.payloadBytes );
	}
	return true;
}

int lodEnvProbeRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Build a synthetic 2x2 grid of 32x32 octahedral probes (upper hemisphere sky=1, lower hemisphere ground=0)
	LodEnvProbeGrid grid;
	quint16 mipCount = 0;
	quint32 texelsPerProbe = 0;
	computeMipLayout( 32, mipCount, texelsPerProbe );
	grid.header.magic = FsLod::kEnvProbeMagic;
	grid.header.version = FsLod::kEnvProbeVersion;
	grid.header.originWorldX = 0.0f;
	grid.header.originWorldY = 0.0f;
	grid.header.spacingWorld = 32768.0f;
	grid.header.probeHeightOffset = 768.0f;
	grid.header.gridW = 2;
	grid.header.gridH = 2;
	grid.header.probeDim = 32;
	grid.header.mipCount = mipCount;
	grid.header.texelsPerProbe = texelsPerProbe;
	grid.header.flags = 1u;
	grid.rgba16f.assign( 4u * size_t( texelsPerProbe ) * 4u, 0u );

	for ( int p = 0; p < 4; p++ ) {
		quint16 * base = grid.rgba16f.data() + size_t( p ) * size_t( texelsPerProbe ) * 4u;
		for ( int ty = 0; ty < 32; ty++ ) {
			const float v = ( float( ty ) + 0.5f ) / 32.0f;
			for ( int tx = 0; tx < 32; tx++ ) {
				const float u = ( float( tx ) + 0.5f ) / 32.0f;
				float dx, dy, dz;
				octUvToDir( u, v, dx, dy, dz );
				const size_t i = size_t( ty * 32 + tx ) * 4u;
				if ( dz >= 0.0f ) {
					base[i + 0] = floatToHalf( 0.45f ); base[i + 1] = floatToHalf( 0.60f );
					base[i + 2] = floatToHalf( 0.80f ); base[i + 3] = floatToHalf( 1.0f );
				} else {
					base[i + 0] = floatToHalf( 0.20f ); base[i + 1] = floatToHalf( 0.16f );
					base[i + 2] = floatToHalf( 0.12f ); base[i + 3] = floatToHalf( 0.0f );
				}
			}
		}
		buildMipChainForProbe( base, 32, mipCount );
	}
	grid.header.payloadBytes = quint32( grid.rgba16f.size() * sizeof( quint16 ) );

	float upRgba[4], dnRgba[4], roughRgba[4];
	lodEnvProbeSample( grid, 16384.0f, 16384.0f, 0.0f, 0.0f, 1.0f, 0.0f, upRgba );
	lodEnvProbeSample( grid, 16384.0f, 16384.0f, 0.0f, 0.0f, -1.0f, 0.0f, dnRgba );
	lodEnvProbeSample( grid, 16384.0f, 16384.0f, 0.0f, 0.0f, 1.0f, 1.0f, roughRgba );
	check( upRgba[3] > 0.95f && dnRgba[3] < 0.05f,
		"lodEnvProbeSample sharp mip0 distinguishes open sky (A=1) vs ground bounce (A=0)" );
	check( roughRgba[3] > 0.35f && roughRgba[3] < 0.65f,
		"lodEnvProbeSample roughness=1.0 mip integrates hemispherical bounce + sky smoothly" );

	const QString prbPath = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.lodprb" );
	LodEnvProbeGrid readGrid;
	QString err;
	float rdUp[4] = {}, rdDn[4] = {};
	const bool prbOk = lodEnvProbeWrite( prbPath, grid, &err ) && lodEnvProbeRead( prbPath, readGrid, &err )
		&& readGrid.header.version == FsLod::kEnvProbeVersion && readGrid.header.mipCount == 6u
		&& readGrid.header.payloadBytes == grid.rgba16f.size(); // 4 B/texel RGBA8 (2x smaller than RGBA16F)
	if ( prbOk ) {
		lodEnvProbeSample( readGrid, 16384.0f, 16384.0f, 0.0f, 0.0f, 1.0f, 0.0f, rdUp );
		lodEnvProbeSample( readGrid, 16384.0f, 16384.0f, 0.0f, 0.0f, -1.0f, 0.0f, rdDn );
	}
	check( prbOk && std::fabs( rdUp[3] - upRgba[3] ) < 0.02f && std::fabs( rdDn[3] - dnRgba[3] ) < 0.02f,
		".lodprb v2 32x32 RGBA8 6-mip probe grid (2x smaller) CRC32 round-trip PASS" );
	QFile::remove( prbPath );

	return fails;
}
