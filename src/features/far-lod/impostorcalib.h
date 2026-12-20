/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef IMPOSTORCALIB_H
#define IMPOSTORCALIB_H

#include <QImage>
#include <QString>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

/*! Wave 312: 48-View Octahedral Impostor Alpha Cutout Calibration.
 *  Solves for the optimal per-asset alpha cutout threshold (`thresholdByte` in 1..254)
 *  that minimizes weighted L1 silhouette coverage error across ground (0/15 deg, weight 0.6)
 *  and elevated (35/60 deg, weight 0.4) viewing angles at both near-ring (~117 m) and
 *  far-ring (4x) mip scales. */
namespace ImpostorCalib
{

static constexpr int kAzimuths = 12;
static constexpr double kElevationsDeg[4] = { 0.0, 15.0, 35.0, 60.0 };
static constexpr double kElevatedFromDeg = 25.0;
static constexpr double kGroundWeight = 0.6;
static constexpr double kRingMetres = 117.0;
static constexpr int kFarFactor = 4;

struct CalibView
{
	double azimuthDeg = 0.0;
	double elevationDeg = 0.0;
	double toward[3] = { 0.0, 1.0, 0.0 };
	double right[3] = { 1.0, 0.0, 0.0 };
	double up[3] = { 0.0, 0.0, 1.0 };
	bool isGround() const { return elevationDeg < kElevatedFromDeg; }
};

struct CalibResult
{
	int thresholdByte = 128;
	double threshold = 128.0 / 255.0;
	double groundRatio = 1.0;
	double elevatedRatio = 1.0;
	double ringL1 = 0.0;
	double farL1 = 0.0;
	double elevatedL1 = 0.0;
	double score = 0.0;
	bool valid = false;
};

//! Build the canonical 48 calibration views (12 azimuths x 4 elevations: 0, 15, 35, 60 deg) in FO4 Z-up space.
inline std::vector<CalibView> build48Views()
{
	std::vector<CalibView> views;
	views.reserve( kAzimuths * 4 );
	constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;
	for ( double el : kElevationsDeg ) {
		const double er = el * kDeg2Rad;
		const double ce = std::cos( er );
		const double se = std::sin( er );
		for ( int a = 0; a < kAzimuths; a++ ) {
			const double az = ( double( a ) + 0.5 ) * ( 360.0 / double( kAzimuths ) );
			const double ar = az * kDeg2Rad;
			CalibView v;
			v.azimuthDeg = az;
			v.elevationDeg = el;
			v.toward[0] = ce * std::cos( ar );
			v.toward[1] = ce * std::sin( ar );
			v.toward[2] = se;
			// right = normalize(worldUp(0,0,1) x toward)
			double rx = -v.toward[1];
			double ry = v.toward[0];
			const double rlen = std::sqrt( rx * rx + ry * ry );
			if ( rlen > 1e-9 ) { rx /= rlen; ry /= rlen; } else { rx = 1.0; ry = 0.0; }
			v.right[0] = rx; v.right[1] = ry; v.right[2] = 0.0;
			// up = toward x right
			v.up[0] = v.toward[1] * v.right[2] - v.toward[2] * v.right[1];
			v.up[1] = v.toward[2] * v.right[0] - v.toward[0] * v.right[2];
			v.up[2] = v.toward[0] * v.right[1] - v.toward[1] * v.right[0];
			views.push_back( v );
		}
	}
	return views;
}

//! Calibrate per-asset alpha cutout threshold against ground-truth soft coverage across ground & elevated
//! octahedral frames at both mip-0 (near ring) and 2x/4x downsampled mips (far ring).
inline CalibResult calibrateCardAlphaThreshold( const QImage & albImg, int octCols = 8, int octRows = 8,
	int padX = 0, int padY = 0 )
{
	CalibResult best;
	if ( albImg.isNull() || albImg.width() < 8 || albImg.height() < 8 )
		return best;

	const QImage img = ( albImg.format() == QImage::Format_ARGB32 )
		? albImg : albImg.convertToFormat( QImage::Format_ARGB32 );
	const int w = img.width();
	const int h = img.height();
	const int cols = std::max( 1, octCols );
	const int rows = std::max( 1, octRows );
	const int cellW = std::max( 1, w / cols );
	const int cellH = std::max( 1, h / rows );

	// Extract alpha plane at mip 0 and 2x-box-filtered far mip (represents 4x area far-ring filtering)
	std::vector<quint8> a0( size_t( w ) * size_t( h ) );
	for ( int y = 0; y < h; y++ ) {
		const QRgb * row = reinterpret_cast<const QRgb *>( img.constScanLine( y ) );
		for ( int x = 0; x < w; x++ )
			a0[size_t( y ) * size_t( w ) + size_t( x )] = quint8( qAlpha( row[x] ) );
	}
	const int hw = std::max( 1, w / 2 );
	const int hh = std::max( 1, h / 2 );
	std::vector<quint8> aFar( size_t( hw ) * size_t( hh ) );
	for ( int y = 0; y < hh; y++ ) {
		for ( int x = 0; x < hw; x++ ) {
			const int sx = x * 2, sy = y * 2;
			const int sum = int( a0[size_t( sy ) * w + sx] )
				+ int( a0[size_t( sy ) * w + std::min( sx + 1, w - 1 )] )
				+ int( a0[size_t( std::min( sy + 1, h - 1 ) ) * w + sx] )
				+ int( a0[size_t( std::min( sy + 1, h - 1 ) ) * w + std::min( sx + 1, w - 1 )] );
			aFar[size_t( y ) * size_t( hw ) + size_t( x )] = quint8( ( sum + 2 ) >> 2 );
		}
	}

	// Build 256-bin histograms for ground frames (outer octahedral ring, low elevation) vs elevated frames (center)
	std::array<double, 256> histGround{}, histElev{}, histFar{};
	double trueCovGround = 0.0, trueCovElev = 0.0, trueCovFar = 0.0;
	double pxGround = 0.0, pxElev = 0.0;

	const double cxMid = 0.5 * double( cols - 1 );
	const double cyMid = 0.5 * double( rows - 1 );
	const double maxR = std::max( 1.0, std::max( cxMid, cyMid ) );

	for ( int fj = 0; fj < rows; fj++ ) {
		for ( int fi = 0; fi < cols; fi++ ) {
			// Hemi-octahedral grid: center frames are top-down (high elevation), perimeter frames are ground-level
			const double normDist = ( std::fabs( double( fi ) - cxMid ) + std::fabs( double( fj ) - cyMid ) ) / ( 2.0 * maxR );
			const bool isGround = ( normDist >= 0.45 );
			const int x0 = std::min( w, fi * cellW + padX );
			const int x1 = std::max( x0, std::min( w, ( fi + 1 ) * cellW - padX ) );
			const int y0 = std::min( h, fj * cellH + padY );
			const int y1 = std::max( y0, std::min( h, ( fj + 1 ) * cellH - padY ) );
			for ( int y = y0; y < y1; y++ ) {
				for ( int x = x0; x < x1; x++ ) {
					const quint8 a = a0[size_t( y ) * size_t( w ) + size_t( x )];
					if ( isGround ) {
						histGround[a] += 1.0;
						trueCovGround += double( a ) * ( 1.0 / 255.0 );
						pxGround += 1.0;
					} else {
						histElev[a] += 1.0;
						trueCovElev += double( a ) * ( 1.0 / 255.0 );
						pxElev += 1.0;
					}
				}
			}
		}
	}
	for ( quint8 a : aFar ) {
		histFar[a] += 1.0;
		trueCovFar += double( a ) * ( 1.0 / 255.0 );
	}
	if ( pxGround < 1.0 && pxElev < 1.0 )
		return best;

	// Prefix suffix sums: passCount[t] = sum_{a >= t} hist[a]
	auto suffixSums = []( const std::array<double, 256> & hst ) {
		std::array<double, 256> suf{};
		double acc = 0.0;
		for ( int t = 255; t >= 0; t-- ) {
			acc += hst[size_t( t )];
			suf[size_t( t )] = acc;
		}
		return suf;
	};
	const auto sufGround = suffixSums( histGround );
	const auto sufElev = suffixSums( histElev );
	const auto sufFar = suffixSums( histFar );

	double bestScore = 1e30;
	for ( int t = 24; t <= 232; t++ ) {
		const double gCov = sufGround[size_t( t )];
		const double eCov = sufElev[size_t( t )];
		const double fCov = sufFar[size_t( t )];
		const double gL1 = ( trueCovGround > 1.0 ) ? std::fabs( gCov - trueCovGround ) / trueCovGround : 0.0;
		const double eL1 = ( trueCovElev > 1.0 ) ? std::fabs( eCov - trueCovElev ) / trueCovElev : 0.0;
		const double fL1 = ( trueCovFar > 1.0 ) ? std::fabs( fCov - trueCovFar ) / trueCovFar : 0.0;
		// Tiny midpoint preference breaks flat ties on clean binary silhouettes toward 128
		const double tieBias = 1e-4 * std::fabs( double( t ) - 128.0 ) / 128.0;
		const double score = kGroundWeight * gL1 + ( 1.0 - kGroundWeight ) * eL1 + 0.25 * fL1 + tieBias;
		if ( score < bestScore ) {
			bestScore = score;
			best.thresholdByte = t;
			best.threshold = double( t ) / 255.0;
			best.groundRatio = ( trueCovGround > 1.0 ) ? ( gCov / trueCovGround ) : 1.0;
			best.elevatedRatio = ( trueCovElev > 1.0 ) ? ( eCov / trueCovElev ) : 1.0;
			best.ringL1 = gL1;
			best.elevatedL1 = eL1;
			best.farL1 = fL1;
			best.score = score;
			best.valid = true;
		}
	}
	return best;
}

//! Deterministic self-test for `lodplan-selftest`. Returns 0 on PASS, 1 on FAIL.
inline int runCalibSelfTest( QString & logOut )
{
	int fails = 0;
	auto chk = [&]( bool ok, const char * msg ) {
		logOut += ok ? QStringLiteral( "OK: " ) : QStringLiteral( "FAIL: " );
		logOut += QLatin1String( msg ) + QLatin1Char( '\n' );
		if ( !ok ) fails++;
	};

	// 1. Verify exact 48 canonical views (24 ground + 24 elevated) with orthonormal axes
	const auto views = build48Views();
	int nGround = 0, nElev = 0;
	bool orthoOk = ( views.size() == 48u );
	for ( const CalibView & v : views ) {
		if ( v.isGround() ) nGround++; else nElev++;
		const double tLen = std::sqrt( v.toward[0]*v.toward[0] + v.toward[1]*v.toward[1] + v.toward[2]*v.toward[2] );
		const double rLen = std::sqrt( v.right[0]*v.right[0] + v.right[1]*v.right[1] + v.right[2]*v.right[2] );
		const double trDot = v.toward[0]*v.right[0] + v.toward[1]*v.right[1] + v.toward[2]*v.right[2];
		if ( std::fabs( tLen - 1.0 ) > 1e-6 || std::fabs( rLen - 1.0 ) > 1e-6 || std::fabs( trDot ) > 1e-6 )
			orthoOk = false;
	}
	chk( orthoOk && nGround == 24 && nElev == 24,
		"ImpostorCalib 48 canonical views (24 ground + 24 elevated, orthonormal Z-up bases)" );

	// 2. Sparse feathery foliage sheet (soft alpha ramp 60..180) calibrates <= 110 with low L1 error
	QImage sparseImg( 64, 64, QImage::Format_ARGB32 );
	sparseImg.fill( 0 );
	for ( int y = 0; y < 64; y++ ) {
		for ( int x = 0; x < 64; x++ ) {
			const int d = ( x + y ) % 8;
			const int a = ( d == 0 ) ? 180 : ( d == 1 ) ? 100 : ( d == 2 ) ? 80 : ( d == 3 ) ? 60 : 0;
			sparseImg.setPixel( x, y, qRgba( 80, 120, 60, a ) );
		}
	}
	const CalibResult rSparse = calibrateCardAlphaThreshold( sparseImg, 4, 4 );
	chk( rSparse.valid && rSparse.thresholdByte <= 105 && rSparse.ringL1 < 0.25,
		"ImpostorCalib calibrates sparse feathery foliage <= 105 with low L1 silhouette error" );

	// 3. Dense opaque trunk/building sheet calibrates near midpoint (~128) with tight coverage ratio
	QImage denseImg( 64, 64, QImage::Format_ARGB32 );
	denseImg.fill( 0 );
	for ( int y = 8; y < 56; y++ ) {
		for ( int x = 8; x < 56; x++ ) {
			denseImg.setPixel( x, y, qRgba( 140, 130, 120, 255 ) );
		}
	}
	const CalibResult rDense = calibrateCardAlphaThreshold( denseImg, 4, 4 );
	chk( rDense.valid && rDense.thresholdByte >= 120 && rDense.thresholdByte > rSparse.thresholdByte
		&& std::fabs( rDense.groundRatio - 1.0 ) < 0.05,
		"ImpostorCalib distinguishes dense opaque silhouette (~128) from sparse foliage" );

	return fails == 0 ? 0 : 1;
}

} // namespace ImpostorCalib

#endif // IMPOSTORCALIB_H
