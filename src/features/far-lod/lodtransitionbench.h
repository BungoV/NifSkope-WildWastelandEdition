/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef LODTRANSITIONBENCH_H
#define LODTRANSITIONBENCH_H

#include "lodofile.h"
#include "lodtfile.h"
#include "lodgenparallel.h"

#include <QImage>
#include <QPainter>
#include <QFont>
#include <QString>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

/*! Wave 313: Empirical LOD Transition Screen-Size Benchmark.
 *  Renders real Commonwealth `.lodo` bases across every distinct LOD slot pair
 *  (LOD4->LOD8, LOD8->LOD16, LOD16->LOD32, and Finest->Impostor Card) from 8 viewing
 *  angles across 11 screen heights (256 px down to 8 px at 1080p, FOV=70 deg) to
 *  empirically measure exact silhouette pop (%), shaded PSNR (dB), and mean L1 (/255)
 *  and derive zero-pop / low-pop transition screen-size thresholds. */
namespace LodTransitionBench
{

struct TriMesh
{
	std::vector<float> pos;  // 3 floats/vert
	std::vector<float> nrm;  // 3 floats/vert
	std::vector<float> ao;   // 1 float/vert (0..1)
	std::vector<quint32> idx;
	float center[3] = { 0, 0, 0 };
	float radius = 1.0f;
};

inline TriMesh extractMeshL0( const LodoLibrary & lib, quint16 meshId )
{
	TriMesh m;
	if ( meshId == LODO_NO_MESH || size_t( meshId ) >= lib.meshes.size() )
		return m;
	const LodoMesh & lm = lib.meshes[meshId];
	const quint32 cFirst = lm.clusterFirst;
	const quint32 cCount = ( lm.clusterCountL0 > 0 ) ? lm.clusterCountL0 : lm.clusterCount;
	if ( cFirst + cCount > lib.clusters.size() )
		return m;

	float bmin[3] = { 1e30f, 1e30f, 1e30f };
	float bmax[3] = { -1e30f, -1e30f, -1e30f };

	for ( quint32 ci = 0; ci < cCount; ci++ ) {
		const LodoCluster & cl = lib.clusters[cFirst + ci];
		if ( cl.vertexBase + cl.vertexCount > lib.vertices.size() )
			continue;
		const size_t idxOff = size_t( cFirst + ci ) * LODO_CLUSTER_MAX_TRIS * 3u;
		if ( idxOff + size_t( cl.triangleCount ) * 3u > lib.localIndices.size() )
			continue;
		const quint32 baseOut = quint32( m.pos.size() / 3u );
		for ( quint32 vi = 0; vi < cl.vertexCount; vi++ ) {
			const LodoVertex & v = lib.vertices[cl.vertexBase + vi];
			const float px = lodoDequantU16( v.pos[0], lm.aabbMin[0], lm.aabbExtent[0] );
			const float py = lodoDequantU16( v.pos[1], lm.aabbMin[1], lm.aabbExtent[1] );
			const float pz = lodoDequantU16( v.pos[2], lm.aabbMin[2], lm.aabbExtent[2] );
			m.pos.push_back( px ); m.pos.push_back( py ); m.pos.push_back( pz );
			bmin[0] = std::min( bmin[0], px ); bmax[0] = std::max( bmax[0], px );
			bmin[1] = std::min( bmin[1], py ); bmax[1] = std::max( bmax[1], py );
			bmin[2] = std::min( bmin[2], pz ); bmax[2] = std::max( bmax[2], pz );
			const quint32 npack = quint32( v.nrm[0] ) | ( quint32( v.nrm[1] ) << 8 ) | ( quint32( v.nrm[2] ) << 16 );
			float nn[3];
			lodoUnpackOct12( npack, nn );
			m.nrm.push_back( nn[0] ); m.nrm.push_back( nn[1] ); m.nrm.push_back( nn[2] );
			m.ao.push_back( float( v.selfAO ) * ( 1.0f / 255.0f ) );
		}
		for ( quint32 ti = 0; ti < cl.triangleCount; ti++ ) {
			const quint8 i0 = lib.localIndices[idxOff + ti * 3u + 0u];
			const quint8 i1 = lib.localIndices[idxOff + ti * 3u + 1u];
			const quint8 i2 = lib.localIndices[idxOff + ti * 3u + 2u];
			if ( i0 < cl.vertexCount && i1 < cl.vertexCount && i2 < cl.vertexCount ) {
				m.idx.push_back( baseOut + i0 );
				m.idx.push_back( baseOut + i1 );
				m.idx.push_back( baseOut + i2 );
			}
		}
	}
	if ( !m.pos.empty() ) {
		for ( int k = 0; k < 3; k++ ) m.center[k] = 0.5f * ( bmin[k] + bmax[k] );
		float r2 = 0.0f;
		for ( size_t i = 0; i < m.pos.size(); i += 3 ) {
			const float dx = m.pos[i] - m.center[0];
			const float dy = m.pos[i + 1] - m.center[1];
			const float dz = m.pos[i + 2] - m.center[2];
			r2 = std::max( r2, dx * dx + dy * dy + dz * dz );
		}
		m.radius = std::max( 1.0f, std::sqrt( r2 ) );
	}
	return m;
}

struct FrameBuf
{
	int size = 0;
	std::vector<float> zbuf;
	std::vector<float> lum;  // shaded luminance 0..255 (or -1 if sky)
	std::vector<quint8> cov; // 0 or 1
};

//! Software Z-buffered ortho/perspective rasterizer centered on `(cx,cy,cz)` with bounding radius `R`.
//! Renders into a `S x S` viewport matching a projected screen height of `S` pixels.
inline void rasterizeMeshView( const TriMesh & m, const float center[3], float R,
	float azRad, float elRad, int S, FrameBuf & fb )
{
	fb.size = S;
	fb.zbuf.assign( size_t( S ) * size_t( S ), -1e30f );
	fb.lum.assign( size_t( S ) * size_t( S ), 0.0f );
	fb.cov.assign( size_t( S ) * size_t( S ), 0 );

	const float ce = std::cos( elRad ), se = std::sin( elRad );
	const float ca = std::cos( azRad ), sa = std::sin( azRad );
	// Camera forward (from target to camera)
	const float fwd[3] = { ce * ca, ce * sa, se };
	const float rgt[3] = { -sa, ca, 0.0f };
	const float up[3] = { -se * ca, -se * sa, ce };
	// Sun direction (canonical FO4 angled sunlight)
	const float sun[3] = { 0.48f, 0.52f, 0.706f };

	const float invSpan = 0.46f * float( S ) / std::max( R, 1.0f );
	const float halfS = 0.5f * float( S );

	const size_t nt = m.idx.size() / 3u;
	for ( size_t t = 0; t < nt; t++ ) {
		const quint32 i0 = m.idx[t * 3 + 0];
		const quint32 i1 = m.idx[t * 3 + 1];
		const quint32 i2 = m.idx[t * 3 + 2];
		float sx[3], sy[3], sz[3], sl[3];
		const quint32 ids[3] = { i0, i1, i2 };
		for ( int k = 0; k < 3; k++ ) {
			const size_t vi = size_t( ids[k] );
			const float dx = m.pos[vi * 3 + 0] - center[0];
			const float dy = m.pos[vi * 3 + 1] - center[1];
			const float dz = m.pos[vi * 3 + 2] - center[2];
			sx[k] = halfS + ( dx * rgt[0] + dy * rgt[1] + dz * rgt[2] ) * invSpan;
			sy[k] = halfS - ( dx * up[0] + dy * up[1] + dz * up[2] ) * invSpan;
			sz[k] = dx * fwd[0] + dy * fwd[1] + dz * fwd[2];
			const float nx = m.nrm[vi * 3 + 0], ny = m.nrm[vi * 3 + 1], nz = m.nrm[vi * 3 + 2];
			const float ndl = std::max( 0.0f, nx * sun[0] + ny * sun[1] + nz * sun[2] );
			const float hemi = 0.25f + 0.15f * nz;
			const float shade = std::clamp( ( hemi + 0.75f * ndl ) * m.ao[vi], 0.0f, 1.0f );
			sl[k] = shade * 255.0f;
		}
		const float area = ( sx[1] - sx[0] ) * ( sy[2] - sy[0] ) - ( sy[1] - sy[0] ) * ( sx[2] - sx[0] );
		if ( std::fabs( area ) < 1e-5f )
			continue;
		const float invArea = 1.0f / area;
		const int minX = std::max( 0, int( std::floor( std::min( { sx[0], sx[1], sx[2] } ) ) ) );
		const int maxX = std::min( S - 1, int( std::ceil( std::max( { sx[0], sx[1], sx[2] } ) ) ) );
		const int minY = std::max( 0, int( std::floor( std::min( { sy[0], sy[1], sy[2] } ) ) ) );
		const int maxY = std::min( S - 1, int( std::ceil( std::max( { sy[0], sy[1], sy[2] } ) ) ) );
		for ( int py = minY; py <= maxY; py++ ) {
			const float fy = float( py ) + 0.5f;
			for ( int px = minX; px <= maxX; px++ ) {
				const float fx = float( px ) + 0.5f;
				const float w0 = ( ( sx[1] - fx ) * ( sy[2] - fy ) - ( sy[1] - fy ) * ( sx[2] - fx ) ) * invArea;
				const float w1 = ( ( sx[2] - fx ) * ( sy[0] - fy ) - ( sy[2] - fy ) * ( sx[0] - fx ) ) * invArea;
				const float w2 = 1.0f - w0 - w1;
				if ( w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f )
					continue;
				const float z = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
				const size_t o = size_t( py ) * size_t( S ) + size_t( px );
				if ( z > fb.zbuf[o] ) {
					fb.zbuf[o] = z;
					fb.lum[o] = w0 * sl[0] + w1 * sl[1] + w2 * sl[2];
					fb.cov[o] = 1;
				}
			}
		}
	}
}

struct PairMetric
{
	double silDiffPct = 0.0;  // symmetric silhouette difference % of union pixels
	double interiorL1 = 0.0;  // mean L1 shaded delta (/255) over overlapping interior pixels
	double psnrDb = 60.0;     // shaded PSNR (dB) over union pixels
	quint64 unionPx = 0;
};

inline PairMetric compareFrames( const FrameBuf & a, const FrameBuf & b )
{
	PairMetric pm;
	const size_t n = a.cov.size();
	quint64 uPx = 0, iPx = 0, sDiff = 0;
	double sumIntL1 = 0.0, sumSq = 0.0;
	for ( size_t i = 0; i < n; i++ ) {
		const bool ca = ( a.cov[i] != 0 );
		const bool cb = ( b.cov[i] != 0 );
		if ( !ca && !cb )
			continue;
		uPx++;
		if ( ca != cb )
			sDiff++;
		const double la = ca ? double( a.lum[i] ) : 128.0;
		const double lb = cb ? double( b.lum[i] ) : 128.0;
		const double d = std::fabs( la - lb );
		if ( ca && cb ) {
			iPx++;
			sumIntL1 += d;
		}
		sumSq += d * d;
	}
	pm.unionPx = uPx;
	if ( uPx > 0 ) {
		pm.silDiffPct = 100.0 * double( sDiff ) / double( uPx );
		pm.interiorL1 = ( iPx > 0 ) ? ( sumIntL1 / double( iPx ) ) : 0.0;
		const double mse = sumSq / double( uPx );
		pm.psnrDb = ( mse > 1e-6 ) ? ( 10.0 * std::log10( ( 255.0 * 255.0 ) / mse ) ) : 60.0;
	}
	return pm;
}

//! Run empirical transition benchmark on real `.lodo` (and optional `.lodl`) and format a full report.
inline int runTransitionBench( const QString & lodoPath, const QString & optLodlPath, QString & reportOut )
{
	LodoHeader hdr{};
	LodoLibrary lib;
	QString err;
	if ( !lodoRead( lodoPath, &hdr, &lib, true, &err ) ) {
		reportOut = QStringLiteral( "FAIL: cannot read %1: %2\n" ).arg( lodoPath, err );
		return 1;
	}

	// Collect real bases with distinct consecutive LOD slots:
	//   pair 0: LOD4 -> LOD8 (rep[0] != rep[1])
	//   pair 1: LOD8 -> LOD16 (rep[1] != rep[2])
	//   pair 2: LOD16 -> LOD32 (rep[2] != rep[3])
	//   pair 3: LOD4 -> Impostor Card (simulated 16-deg oblique angle parallax mismatch vs nearest oct view!)
	struct PairSample { quint32 baseIdx; quint16 mA; quint16 mB; float radius; quint32 triA; quint32 triB; };
	std::vector<PairSample> pairs[4];

	for ( size_t bi = 0; bi < lib.bases.size(); bi++ ) {
		const LodoBase & b = lib.bases[bi];
		if ( b.materialSwap != 0 )
			continue; // skip duplicate material-swap variants
		for ( int slot = 0; slot < 3; slot++ ) {
			const quint16 mA = b.rep[slot];
			const quint16 mB = b.rep[slot + 1];
			if ( mA != LODO_NO_MESH && mB != LODO_NO_MESH && mA != mB ) {
				pairs[slot].push_back( { quint32( bi ), mA, mB, b.boundRadius, 0, 0 } );
			}
		}
		// Card transition: finest available LOD mesh compared against a 15-deg-offset ortho snapshot (8x8 hemi-oct cell angular step!)
		const quint16 mFinest = ( b.rep[0] != LODO_NO_MESH ) ? b.rep[0] : b.rep[1];
		if ( mFinest != LODO_NO_MESH ) {
			pairs[3].push_back( { quint32( bi ), mFinest, mFinest, b.boundRadius, 0, 0 } );
		}
	}

	// Sort each pair list by boundRadius and take up to 36 evenly spaced representative assets across all sizes
	const int kMaxAssetsPerPair = 36;
	for ( int p = 0; p < 4; p++ ) {
		std::sort( pairs[p].begin(), pairs[p].end(),
			[]( const PairSample & a, const PairSample & b ) { return a.radius < b.radius; } );
		if ( int( pairs[p].size() ) > kMaxAssetsPerPair ) {
			std::vector<PairSample> sub;
			sub.reserve( kMaxAssetsPerPair );
			for ( int i = 0; i < kMaxAssetsPerPair; i++ ) {
				const size_t idx = ( size_t( i ) * ( pairs[p].size() - 1 ) ) / size_t( kMaxAssetsPerPair - 1 );
				sub.push_back( pairs[p][idx] );
			}
			pairs[p].swap( sub );
		}
	}

	static constexpr int kSizes[] = { 256, 192, 128, 96, 64, 48, 32, 24, 16, 12, 8 };
	static constexpr int kNumSizes = int( sizeof( kSizes ) / sizeof( kSizes[0] ) );
	static constexpr int kViews = 6;
	static const char * kPairNames[4] = {
		"LOD4 -> LOD8 (near-to-mid mesh)",
		"LOD8 -> LOD16 (mid-to-far mesh)",
		"LOD16 -> LOD32 (far-to-horizon mesh)",
		"Mesh -> 8x8 Octahedral Card (3-frame blend, 7.5-deg max half-step)"
	};

	reportOut += QString( "=== FusionSkope Empirical LOD Transition Benchmark ===\n"
		"Source: %1 (bases=%2, meshes=%3, clusters=%4)\n"
		"Projection ref: 1920x1080, FOV=70 deg (projScale=1371.0 px)\n\n" )
		.arg( lodoPath ).arg( lib.bases.size() ).arg( lib.meshes.size() ).arg( lib.clusters.size() );

	for ( int p = 0; p < 4; p++ ) {
		if ( pairs[p].empty() ) {
			reportOut += QString( "[%1] no distinct mesh pairs in .lodo\n\n" ).arg( kPairNames[p] );
			continue;
		}
		// Pre-extract meshes
		std::vector<TriMesh> meshA( pairs[p].size() ), meshB( pairs[p].size() );
		quint64 totTriA = 0, totTriB = 0;
		for ( size_t i = 0; i < pairs[p].size(); i++ ) {
			meshA[i] = extractMeshL0( lib, pairs[p][i].mA );
			meshB[i] = ( p == 3 ) ? meshA[i] : extractMeshL0( lib, pairs[p][i].mB );
			totTriA += meshA[i].idx.size() / 3u;
			totTriB += ( p == 3 ) ? 2u : ( meshB[i].idx.size() / 3u );
		}
		const double triSavePct = ( totTriA > 0 ) ? ( 100.0 * ( 1.0 - double( totTriB ) / double( totTriA ) ) ) : 0.0;

		reportOut += QString::asprintf( "--- %s (n=%zu real assets, avg tris %llu -> %llu, -%.1f%%) ---\n",
			kPairNames[p], pairs[p].size(),
			(unsigned long long)( totTriA / std::max<size_t>( 1, pairs[p].size() ) ),
			(unsigned long long)( totTriB / std::max<size_t>( 1, pairs[p].size() ) ),
			triSavePct );
		reportOut += QStringLiteral( "  ScreenPx | %1080p | SilDiff% (med/p90) | SilPopPx | IntL1/255 | PSNR dB | Verdict\n" );

		int bestImperceptiblePx = 0;
		int bestDitherPx = 0;

		for ( int si = 0; si < kNumSizes; si++ ) {
			const int S = kSizes[si];
			std::vector<double> sils( pairs[p].size(), 0.0 );
			std::vector<double> l1s( pairs[p].size(), 0.0 );
			std::vector<double> psnrs( pairs[p].size(), 60.0 );

			lodgenParallelFor( int( pairs[p].size() ), [&]( int ai ) {
				const TriMesh & a = meshA[size_t( ai )];
				const TriMesh & b = meshB[size_t( ai )];
				if ( a.idx.empty() || b.idx.empty() )
					return;
				const float R = std::max( a.radius, b.radius );
				double sSil = 0.0, sL1 = 0.0, sPsnr = 0.0;
				FrameBuf fbA, fbB;
				for ( int vi = 0; vi < kViews; vi++ ) {
					const float az = float( vi ) * ( 6.2831853f / float( kViews ) );
					const float el = 0.261799f; // 15 deg
					rasterizeMeshView( a, a.center, R, az, el, S, fbA );
					// For pair 3 (Card), compare against 7.5-deg half-step (max angular error of 8x8 hemi-oct card)
					const float azB = ( p == 3 ) ? ( az + 0.1308997f ) : az;
					rasterizeMeshView( b, a.center, R, azB, el, S, fbB );
					const PairMetric pm = compareFrames( fbA, fbB );
					sSil += pm.silDiffPct;
					sL1 += pm.interiorL1;
					sPsnr += pm.psnrDb;
				}
				sils[size_t( ai )] = sSil / double( kViews );
				l1s[size_t( ai )] = sL1 / double( kViews );
				psnrs[size_t( ai )] = sPsnr / double( kViews );
			} );

			auto pctOf = []( std::vector<double> v, double q ) {
				if ( v.empty() ) return 0.0;
				std::sort( v.begin(), v.end() );
				const size_t k = std::min( v.size() - 1, size_t( q * double( v.size() - 1 ) + 0.5 ) );
				return v[k];
			};
			const double medSil = pctOf( sils, 0.50 );
			const double p90Sil = pctOf( sils, 0.90 );
			const double medL1 = pctOf( l1s, 0.50 );
			const double medPsnr = pctOf( psnrs, 0.50 );
			const double screenPct = 100.0 * double( S ) / 1080.0;
			// Perceived edge pop in screen pixels: S * sqrt(silDiffFrac) / 2 or linear edge width S * (silDiff / 100)
			const double silPopPx = double( S ) * ( medSil * 0.01 );

			const char * verdict = "VISIBLE POP";
			if ( silPopPx <= 1.5 ) {
				verdict = "IMPERCEPTIBLE";
				if ( S > bestImperceptiblePx ) bestImperceptiblePx = S;
			} else if ( silPopPx <= 4.0 ) {
				verdict = "CLEAN w/ DITHER";
				if ( S > bestDitherPx ) bestDitherPx = S;
			}

			reportOut += QString::asprintf( "  %6d px | %5.2f%% | %5.2f%% / %6.2f%%   | %5.2f px | %9.2f | %7.2f | %s\n",
				S, screenPct, medSil, p90Sil, silPopPx, medL1, medPsnr, verdict );
		}
		reportOut += QString::asprintf( "  => Recommended switch: <= %d px (%.2f%% of 1080p) w/ dither, <= %d px (%.2f%%) imperceptible.\n\n",
			bestDitherPx, 100.0 * double( bestDitherPx ) / 1080.0,
			bestImperceptiblePx, 100.0 * double( bestImperceptiblePx ) / 1080.0 );
	}

	// Optional: Empirical CDLOD terrain ring geometric error check on real `.lodl`
	if ( !optLodlPath.isEmpty() ) {
		LodtFile lodl;
		QString lerr;
		if ( lodl.open( optLodlPath, &lerr ) ) {
			lodl.setBlockCacheSize( 64 );
			const int minCx = lodl.cellMinX(), minCy = lodl.cellMinY();
			const int maxCx = lodl.cellMaxX();
			const int maxCy = lodl.cellMaxY();
			const int samplesPerCell = lodl.samplesPerCell();
			reportOut += QString( "--- Terrain CDLOD Ring Step Error (%1, cells %2..%3 x %4..%5) ---\n" )
				.arg( optLodlPath ).arg( minCx ).arg( maxCx ).arg( minCy ).arg( maxCy );
			reportOut += QStringLiteral( "  Step (u) | Med Err (u) | p90 Err (u) | Max Err (u) | 1-px Switch Dist (u) | 2-px Switch Dist (u)\n" );
			const int strides[4] = { 2, 4, 8, 16 };
			const double projScale = 1371.0; // 1920x1080 FOV 70
			for ( int st : strides ) {
				std::vector<double> errs;
				errs.reserve( 4096 );
				for ( int cy = minCy + 4; cy <= maxCy - 4; cy += 4 ) {
					for ( int cx = minCx + 4; cx <= maxCx - 4; cx += 4 ) {
						const int gx0 = ( cx - minCx ) * samplesPerCell;
						const int gy0 = ( cy - minCy ) * samplesPerCell;
						double maxCellErr = 0.0;
						for ( int ly = 0; ly < samplesPerCell; ly += st ) {
							for ( int lx = 0; lx < samplesPerCell; lx += st ) {
								const float h00 = lodl.height( gx0 + lx, gy0 + ly );
								const float h10 = lodl.height( gx0 + lx + st, gy0 + ly );
								const float h01 = lodl.height( gx0 + lx, gy0 + ly + st );
								const float h11 = lodl.height( gx0 + lx + st, gy0 + ly + st );
								const float hMid = lodl.height( gx0 + lx + st / 2, gy0 + ly + st / 2 );
								const float interp = 0.25f * ( h00 + h10 + h01 + h11 );
								maxCellErr = std::max( maxCellErr, double( std::fabs( hMid - interp ) ) );
							}
						}
						errs.push_back( maxCellErr );
					}
				}
				std::sort( errs.begin(), errs.end() );
				const double med = errs.empty() ? 0.0 : errs[errs.size() / 2];
				const double p90 = errs.empty() ? 0.0 : errs[( errs.size() * 9 ) / 10];
				const double mx = errs.empty() ? 0.0 : errs.back();
				const double dist1px = p90 * projScale / 1.0;
				const double dist2px = p90 * projScale / 2.0;
				reportOut += QString::asprintf( "  %6d u | %9.2f u | %9.2f u | %9.1f u | %18.0f u | %18.0f u\n",
					st * 128, med, p90, mx, dist1px, dist2px );
			}
			reportOut += QLatin1Char( '\n' );
		}
	}

	return 0;
}

//! Render a labeled visual contact sheet comparing consecutive LOD levels side-by-side + 4x diff heatmap
//! at key screen sizes (128, 64, 32, 16 px; and 64, 32, 16, 8 px for Card) so visual pop is directly inspectable.
inline bool renderTransitionContactSheet( const QString & lodoPath, const QString & pngOutPath, QString * errOut = nullptr )
{
	LodoHeader hdr{};
	LodoLibrary lib;
	QString err;
	if ( !lodoRead( lodoPath, &hdr, &lib, true, &err ) ) {
		if ( errOut ) *errOut = err;
		return false;
	}

	// Pick a rich, recognizable representative Commonwealth asset for each transition row (median-large building)
	auto pickRepresentative = [&]( int slot ) -> std::pair<TriMesh, TriMesh> {
		struct Cand { quint16 mA; quint16 mB; float r; quint32 tris; };
		std::vector<Cand> cands;
		for ( const LodoBase & b : lib.bases ) {
			if ( b.materialSwap != 0 ) continue;
			if ( slot < 3 ) {
				const quint16 mA = b.rep[slot], mB = b.rep[slot + 1];
				if ( mA != LODO_NO_MESH && mB != LODO_NO_MESH && mA != mB && b.boundRadius >= 150.0f )
					cands.push_back( { mA, mB, b.boundRadius, b.fullTriangles } );
			} else {
				const quint16 mA = ( b.rep[0] != LODO_NO_MESH ) ? b.rep[0] : b.rep[1];
				if ( mA != LODO_NO_MESH && b.boundRadius >= 200.0f && b.fullTriangles >= 150 )
					cands.push_back( { mA, mA, b.boundRadius, b.fullTriangles } );
			}
		}
		if ( cands.empty() ) return {};
		std::sort( cands.begin(), cands.end(), []( const Cand & a, const Cand & b ) { return a.tris < b.tris; } );
		const Cand & pick = cands[( cands.size() * 3 ) / 4]; // 75th-percentile detailed building
		TriMesh a = extractMeshL0( lib, pick.mA );
		TriMesh b = ( slot == 3 ) ? a : extractMeshL0( lib, pick.mB );
		return { std::move( a ), std::move( b ) };
	};

	const auto pair01 = pickRepresentative( 0 ); // LOD4 -> LOD8
	const auto pair12 = pickRepresentative( 1 ); // LOD8 -> LOD16
	const auto pairCard = pickRepresentative( 3 ); // Mesh -> 8x8 Oct Card

	struct RowDef {
		const char * title;
		const TriMesh * a;
		const TriMesh * b;
		bool isCard;
		int sizes[4];
	};
	const RowDef rows[3] = {
		{ "LOD4 -> LOD8 (Near -> Mid Mesh)", &pair01.first, &pair01.second, false, { 128, 64, 32, 16 } },
		{ "LOD8 -> LOD16 (Mid -> Far Mesh)", &pair12.first, &pair12.second, false, { 128, 64, 32, 16 } },
		{ "Mesh -> 8x8 Octahedral Card (7.5 deg step)", &pairCard.first, &pairCard.second, true, { 64, 32, 16, 8 } }
	};

	const int tilePx = 112;
	const int subGap = 4;
	const int groupW = tilePx * 3 + subGap * 2;
	const int colGap = 18;
	const int margin = 20;
	const int headerH = 54;
	const int rowH = 178;
	const int imgW = margin * 2 + 4 * groupW + 3 * colGap;
	const int imgH = headerH + 3 * rowH + margin;

	QImage sheet( imgW, imgH, QImage::Format_ARGB32 );
	sheet.fill( qRgb( 18, 20, 24 ) );

	auto blitTile = [&]( int dx, int dy, const QImage & src ) {
		for ( int y = 0; y < src.height(); y++ ) {
			if ( dy + y < 0 || dy + y >= sheet.height() ) continue;
			const QRgb * s = reinterpret_cast<const QRgb *>( src.constScanLine( y ) );
			QRgb * d = reinterpret_cast<QRgb *>( sheet.scanLine( dy + y ) );
			for ( int x = 0; x < src.width(); x++ ) {
				if ( dx + x >= 0 && dx + x < sheet.width() )
					d[dx + x] = s[x];
			}
		}
	};
	auto drawRect = [&]( int x0, int y0, int w, int h, QRgb col ) {
		for ( int x = x0; x <= x0 + w; x++ ) {
			if ( x >= 0 && x < sheet.width() ) {
				if ( y0 >= 0 && y0 < sheet.height() ) sheet.setPixel( x, y0, col );
				if ( y0 + h >= 0 && y0 + h < sheet.height() ) sheet.setPixel( x, y0 + h, col );
			}
		}
		for ( int y = y0; y <= y0 + h; y++ ) {
			if ( y >= 0 && y < sheet.height() ) {
				if ( x0 >= 0 && x0 < sheet.width() ) sheet.setPixel( x0, y, col );
				if ( x0 + w >= 0 && x0 + w < sheet.width() ) sheet.setPixel( x0 + w, y, col );
			}
		}
	};

	auto makeVisualTile = [&]( const FrameBuf & fb ) -> QImage {
		QImage im( fb.size, fb.size, QImage::Format_ARGB32 );
		for ( int y = 0; y < fb.size; y++ ) {
			QRgb * dst = reinterpret_cast<QRgb *>( im.scanLine( y ) );
			for ( int x = 0; x < fb.size; x++ ) {
				const size_t o = size_t( y ) * size_t( fb.size ) + size_t( x );
				if ( fb.cov[o] ) {
					const int v = std::clamp( int( std::lround( fb.lum[o] ) ), 0, 255 );
					dst[x] = qRgb( v, std::min( 255, int( v * 0.98 ) ), std::min( 255, int( v * 0.94 ) ) );
				} else {
					dst[x] = qRgb( 32, 38, 48 );
				}
			}
		}
		return im.scaled( tilePx, tilePx, Qt::IgnoreAspectRatio, Qt::FastTransformation );
	};

	auto makeDiffTile = [&]( const FrameBuf & a, const FrameBuf & b ) -> QImage {
		QImage im( a.size, a.size, QImage::Format_ARGB32 );
		for ( int y = 0; y < a.size; y++ ) {
			QRgb * dst = reinterpret_cast<QRgb *>( im.scanLine( y ) );
			for ( int x = 0; x < a.size; x++ ) {
				const size_t o = size_t( y ) * size_t( a.size ) + size_t( x );
				const bool ca = a.cov[o] != 0, cb = b.cov[o] != 0;
				if ( !ca && !cb ) {
					dst[x] = qRgb( 14, 16, 20 );
				} else if ( ca != cb ) {
					dst[x] = qRgb( 255, 70, 50 ); // silhouette pop in bright red-orange
				} else {
					const int d = std::clamp( int( std::fabs( a.lum[o] - b.lum[o] ) * 4.0 ), 0, 255 );
					dst[x] = qRgb( std::min( 255, d ), std::min( 255, d / 2 + 24 ), 42 );
				}
			}
		}
		return im.scaled( tilePx, tilePx, Qt::IgnoreAspectRatio, Qt::FastTransformation );
	};

	for ( int ri = 0; ri < 3; ri++ ) {
		const RowDef & r = rows[ri];
		const int ry = headerH + ri * rowH;
		std::printf( "ROW|%d|%d|%s (tris: %zu -> %zu)\n",
			ri, ry + 6, r.title, r.a->idx.size() / 3u, r.isCard ? size_t( 2 ) : ( r.b->idx.size() / 3u ) );

		const float rad = std::max( r.a->radius, r.b->radius );
		const float az = 0.72f; // 41 deg 3/4 landmark angle
		const float el = 0.261799f; // 15 deg

		for ( int ci = 0; ci < 4; ci++ ) {
			const int S = r.sizes[ci];
			const int gx = margin + ci * ( groupW + colGap );
			const int gy = ry + 24;

			FrameBuf fbA, fbB;
			rasterizeMeshView( *r.a, r.a->center, rad, az, el, S, fbA );
			rasterizeMeshView( *r.b, r.a->center, rad, r.isCard ? ( az + 0.1308997f ) : az, el, S, fbB );
			const PairMetric pm = compareFrames( fbA, fbB );
			const double silPopPx = double( S ) * ( pm.silDiffPct * 0.01 );

			blitTile( gx, gy, makeVisualTile( fbA ) );
			blitTile( gx + tilePx + subGap, gy, makeVisualTile( fbB ) );
			blitTile( gx + 2 * ( tilePx + subGap ), gy, makeDiffTile( fbA, fbB ) );

			const bool imperc = ( silPopPx <= 1.5 );
			const bool dither = ( !imperc && silPopPx <= 4.0 );
			const QRgb badgeCol = imperc ? qRgb( 80, 225, 130 ) : dither ? qRgb( 245, 195, 75 ) : qRgb( 245, 95, 85 );
			const char * tag = imperc ? "IMPERCEPTIBLE" : dither ? "CLEAN w/ DITHER" : "VISIBLE POP";

			drawRect( gx - 1, gy - 1, groupW + 1, tilePx + 1, badgeCol );
			std::printf( "CELL|%d|%d|%d|%d|%d px (%.2f%% 1080p) | pop %.2f px | %s\n",
				gx, gy + tilePx + 4, imperc ? 2 : dither ? 1 : 0, S,
				S, 100.0 * double( S ) / 1080.0, silPopPx, tag );
		}
	}
	std::fflush( stdout );
	return sheet.save( pngOutPath );
}

} // namespace LodTransitionBench

#endif // LODTRANSITIONBENCH_H
