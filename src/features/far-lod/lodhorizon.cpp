#include "lodhorizon.h"

#include <algorithm>
#include <cmath>

namespace {

inline float smoothstep01( float t )
{
	t = std::clamp( t, 0.0f, 1.0f );
	return t * t * ( 3.0f - 2.0f * t );
}

// Deterministic low-frequency ridge modulation in [-1, 1] so the filled rim doesn't look ruler-flat
inline float ridgeNoise( float x, float y )
{
	const float a = std::sin( x * 0.0173f + y * 0.0119f );
	const float b = std::cos( x * 0.0089f - y * 0.0231f );
	return 0.5f * ( a * b );
}

} // namespace

LodHorizonFillStats lodHorizonFillGrid( std::vector<float> & heights, int gridW, int gridH,
	const LodHorizonFillConfig & cfg )
{
	LodHorizonFillStats stats;
	if ( gridW < 4 || gridH < 4 || int( heights.size() ) < gridW * gridH )
		return stats;

	const int maxScanX = std::min( cfg.maxRimSamples, gridW / 3 );
	const int maxScanY = std::min( cfg.maxRimSamples, gridH / 3 );
	auto at = [&]( int x, int y ) -> float & { return heights[size_t( y ) * size_t( gridW ) + size_t( x )]; };
	std::vector<quint8> filledMask( size_t( gridW ) * size_t( gridH ), 0u );

	// 1. West rim: scan inward from x = 0 on each row until land rises above seabedCeilingFo4
	for ( int y = 0; y < gridH; y++ ) {
		if ( at( 0, y ) > cfg.seabedCeilingFo4 )
			continue;
		int landX = -1;
		for ( int x = 1; x < maxScanX; x++ ) {
			if ( at( x, y ) > cfg.waterLevelFo4 ) {
				landX = x;
				break;
			}
		}
		if ( landX <= 1 )
			continue;
		const float floorH = cfg.waterLevelFo4 + 128.0f;
		const float borderH = at( landX, y );
		const float outerH = std::max( floorH + 128.0f, borderH * cfg.outerEdgeHeightRatio );
		for ( int x = 0; x < landX; x++ ) {
			const float u = float( landX - x ) / float( landX ); // 0 at land edge -> 1 at outer rim
			const float t = std::pow( smoothstep01( u ), cfg.falloffExponent );
			const float mod = ridgeNoise( float( x ), float( y ) ) * 220.0f * u;
			const float h = std::max( floorH, borderH + ( outerH - borderH ) * t + mod );
			if ( h > at( x, y ) ) {
				at( x, y ) = h;
				filledMask[size_t( y ) * size_t( gridW ) + size_t( x )] = 1u;
				stats.westFilled++;
				stats.samplesFilled++;
			}
		}
	}

	// 2. North rim (row 0 in north-up layout): scan southward
	const int xLimit = cfg.preserveEastCoast ? ( gridW * 2 / 3 ) : gridW;
	for ( int x = 0; x < xLimit; x++ ) {
		if ( at( x, 0 ) > cfg.seabedCeilingFo4 )
			continue;
		int landY = -1;
		for ( int y = 1; y < maxScanY; y++ ) {
			if ( at( x, y ) > cfg.waterLevelFo4 ) {
				landY = y;
				break;
			}
		}
		if ( landY <= 1 )
			continue;
		const float floorH = cfg.waterLevelFo4 + 128.0f;
		const float borderH = at( x, landY );
		const float outerH = std::max( floorH + 128.0f, borderH * cfg.outerEdgeHeightRatio );
		for ( int y = 0; y < landY; y++ ) {
			const float u = float( landY - y ) / float( landY );
			const float t = std::pow( smoothstep01( u ), cfg.falloffExponent );
			const float mod = ridgeNoise( float( x ), float( y ) ) * 220.0f * u;
			const float h = std::max( floorH, borderH + ( outerH - borderH ) * t + mod );
			if ( h > at( x, y ) ) {
				at( x, y ) = h;
				filledMask[size_t( y ) * size_t( gridW ) + size_t( x )] = 1u;
				stats.northFilled++;
				stats.samplesFilled++;
			}
		}
	}

	// 3. South rim (row gridH - 1 in north-up layout): scan northward
	for ( int x = 0; x < xLimit; x++ ) {
		if ( at( x, gridH - 1 ) > cfg.seabedCeilingFo4 )
			continue;
		int landY = -1;
		for ( int step = 1; step < maxScanY; step++ ) {
			const int y = gridH - 1 - step;
			if ( at( x, y ) > cfg.waterLevelFo4 ) {
				landY = y;
				break;
			}
		}
		if ( landY < 0 || landY >= gridH - 2 )
			continue;
		const float floorH = cfg.waterLevelFo4 + 128.0f;
		const float borderH = at( x, landY );
		const float outerH = std::max( floorH + 128.0f, borderH * cfg.outerEdgeHeightRatio );
		const int span = ( gridH - 1 ) - landY;
		for ( int y = landY + 1; y < gridH; y++ ) {
			const float u = float( y - landY ) / float( span );
			const float t = std::pow( smoothstep01( u ), cfg.falloffExponent );
			const float mod = ridgeNoise( float( x ), float( y ) ) * 220.0f * u;
			const float h = std::max( floorH, borderH + ( outerH - borderH ) * t + mod );
			if ( h > at( x, y ) ) {
				at( x, y ) = h;
				filledMask[size_t( y ) * size_t( gridW ) + size_t( x )] = 1u;
				stats.southFilled++;
				stats.samplesFilled++;
			}
		}
	}

	// 4. Multi-pass Laplacian smoothing over filled rim samples ONLY (zero mutation of playable land or east ocean)
	if ( stats.samplesFilled > 0 ) {
		std::vector<float> scratch = heights;
		for ( int pass = 0; pass < 6; pass++ ) {
			for ( int y = 0; y < gridH; y++ ) {
				const int y0 = std::max( 0, y - 1 );
				const int y1 = std::min( gridH - 1, y + 1 );
				for ( int x = 0; x < gridW; x++ ) {
					const size_t idx = size_t( y ) * size_t( gridW ) + size_t( x );
					if ( !filledMask[idx] )
						continue;
					const int x0 = std::max( 0, x - 1 );
					const int x1 = std::min( gridW - 1, x + 1 );
					const float avg = 0.25f * ( heights[size_t( y ) * size_t( gridW ) + size_t( x0 )]
						+ heights[size_t( y ) * size_t( gridW ) + size_t( x1 )]
						+ heights[size_t( y0 ) * size_t( gridW ) + size_t( x )]
						+ heights[size_t( y1 ) * size_t( gridW ) + size_t( x )] );
					scratch[idx] = 0.5f * heights[idx] + 0.5f * avg;
				}
			}
			heights.swap( scratch );
		}
	}

	return stats;
}

LodHorizonSkirtMesh lodHorizonBuildSkirt( const std::vector<float> & heights, int gridW, int gridH,
	float originX, float originY, float sampleSpacingFo4,
	float outerExtendFo4, float outerZ, int ringSubdiv, int edgeStride )
{
	LodHorizonSkirtMesh mesh;
	if ( gridW < 2 || gridH < 2 || int( heights.size() ) < gridW * gridH || ringSubdiv < 1 || edgeStride < 1 )
		return mesh;

	auto sampleH = [&]( int x, int y ) -> float {
		x = std::clamp( x, 0, gridW - 1 );
		y = std::clamp( y, 0, gridH - 1 );
		return heights[size_t( y ) * size_t( gridW ) + size_t( x )];
	};

	struct PerimeterPt {
		float x, y, z;
		float nx, ny; // outward normal in XY
	};
	std::vector<PerimeterPt> ring0;
	auto addPt = [&]( int gx, int gy, float nx, float ny ) {
		const float wx = originX + float( gx ) * sampleSpacingFo4;
		// North-up grid: gy = 0 is north (originY + (gridH-1)*spacing), gy = gridH-1 is south (originY)
		const float wy = originY + float( gridH - 1 - gy ) * sampleSpacingFo4;
		ring0.push_back( { wx, wy, sampleH( gx, gy ), nx, ny } );
	};

	// Walk perimeter counter-clockwise: North (W->E), East (N->S), South (E->W), West (S->N)
	for ( int x = 0; x < gridW - 1; x += edgeStride ) addPt( x, 0, 0.0f, 1.0f );
	for ( int y = 0; y < gridH - 1; y += edgeStride ) addPt( gridW - 1, y, 1.0f, 0.0f );
	for ( int x = gridW - 1; x > 0; x -= edgeStride ) addPt( x, gridH - 1, 0.0f, -1.0f );
	for ( int y = gridH - 1; y > 0; y -= edgeStride ) addPt( 0, y, -1.0f, 0.0f );

	const int nPerim = int( ring0.size() );
	if ( nPerim < 4 )
		return mesh;

	// Normalize corner directions for smooth outward expansion
	for ( int i = 0; i < nPerim; i++ ) {
		const PerimeterPt & prev = ring0[( i + nPerim - 1 ) % nPerim];
		const PerimeterPt & next = ring0[( i + 1 ) % nPerim];
		float dx = ring0[i].nx + 0.25f * ( prev.nx + next.nx );
		float dy = ring0[i].ny + 0.25f * ( prev.ny + next.ny );
		const float len = std::sqrt( dx * dx + dy * dy );
		if ( len > 1e-5f ) {
			ring0[i].nx = dx / len;
			ring0[i].ny = dy / len;
		}
	}

	const int rings = ringSubdiv + 1;
	mesh.vertices.reserve( size_t( rings * nPerim ) * 3u );
	for ( int r = 0; r < rings; r++ ) {
		const float u = float( r ) / float( ringSubdiv );
		const float dist = outerExtendFo4 * ( u * u ); // denser near the border, coarser toward horizon
		const float zT = smoothstep01( u );
		for ( int i = 0; i < nPerim; i++ ) {
			const PerimeterPt & p = ring0[i];
			mesh.vertices.push_back( p.x + p.nx * dist );
			mesh.vertices.push_back( p.y + p.ny * dist );
			mesh.vertices.push_back( p.z + ( outerZ - p.z ) * zT );
		}
	}

	// Perimeter walks clockwise (N: W->E, E: N->S, S: E->W, W: S->N), so
	// (r0+i -> r0+j) x (r0+i -> r1+i) = (+X) x (+Y) = +Z (CCW upward-facing).
	mesh.indices.reserve( size_t( ringSubdiv * nPerim ) * 6u );
	for ( int r = 0; r < ringSubdiv; r++ ) {
		const quint32 r0 = quint32( r * nPerim );
		const quint32 r1 = quint32( ( r + 1 ) * nPerim );
		for ( int i = 0; i < nPerim; i++ ) {
			const quint32 j = quint32( ( i + 1 ) % nPerim );
			mesh.indices.push_back( r0 + quint32( i ) );
			mesh.indices.push_back( r1 + j );
			mesh.indices.push_back( r1 + quint32( i ) );

			mesh.indices.push_back( r0 + quint32( i ) );
			mesh.indices.push_back( r0 + j );
			mesh.indices.push_back( r1 + j );
		}
	}
	return mesh;
}

int lodHorizonRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Synthetic 64x64 grid: flat -352 u seabed on outer 10 samples W/N/S, real Atlantic ocean on E (x >= 48), land = 2000 u inside
	const int W = 64, H = 64;
	std::vector<float> grid( size_t( W * H ), -352.0f );
	for ( int y = 10; y < H - 10; y++ )
		for ( int x = 10; x < 48; x++ )
			grid[size_t( y * W + x )] = 2000.0f;

	const LodHorizonFillStats st = lodHorizonFillGrid( grid, W, H );
	check( st.westFilled > 0 && st.northFilled > 0 && st.southFilled > 0, "W/N/S false-sea rims filled" );
	check( grid[size_t( 32 * W + 0 )] > 450.0f, "west outer edge lifted above water" );
	check( grid[size_t( 0 * W + 24 )] > 450.0f, "north outer edge lifted above water" );
	check( grid[size_t( ( H - 1 ) * W + 24 )] > 450.0f, "south outer edge lifted above water" );
	check( grid[size_t( 32 * W + ( W - 1 ) )] == -352.0f, "east Atlantic coast preserved untouched" );
	check( grid[size_t( 32 * W + 24 )] == 2000.0f, "interior playable land untouched" );

	const LodHorizonSkirtMesh skirt = lodHorizonBuildSkirt( grid, W, H, -393216.0f, -393216.0f, 128.0f, 200000.0f, 0.0f, 4, 4 );
	check( skirt.vertexCount() > 0 && skirt.triangleCount() == ( skirt.vertexCount() / 5 ) * 4 * 2,
		"horizon skirt mesh closed ring topology" );

	logOut += ( fails == 0 ) ? QStringLiteral( "PASS lodHorizonRunSelfTest\n" ) : QStringLiteral( "FAIL lodHorizonRunSelfTest\n" );
	return fails == 0 ? 0 : 1;
}
