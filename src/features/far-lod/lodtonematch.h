/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef LODTONEMATCH_H
#define LODTONEMATCH_H

#include <QtGlobal>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

/*! Wave 312: Full-vs-LOD Automatic Albedo Tone-Matching.
 *  Eliminates brightness & chromaticity pops at the LOD swap distance by comparing
 *  the linear-light mean albedo of full-detail source textures against the baked/remeshed
 *  LOD albedo, solving a luminance-guarded per-channel tint, and painting albedo-less
 *  white LOD surfaces with their full model's mean colour. */
namespace LodToneMatch
{

struct MeanRgb
{
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
	quint64 samples = 0;
	bool valid = false;
};

struct TintResult
{
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;
	float lumRatio = 1.0f;
	bool luminanceClamped = false;
	bool applied = false;
};

inline double srgbToLinear( quint8 v )
{
	const double s = double( v ) * ( 1.0 / 255.0 );
	return ( s <= 0.04045 ) ? ( s / 12.92 ) : std::pow( ( s + 0.055 ) / 1.055, 2.4 );
}

inline quint8 linearToSrgb( double l )
{
	l = std::clamp( l, 0.0, 1.0 );
	const double s = ( l <= 0.0031308 ) ? ( l * 12.92 ) : ( 1.055 * std::pow( l, 1.0 / 2.4 ) - 0.055 );
	return quint8( std::clamp( int( std::lround( s * 255.0 ) ), 0, 255 ) );
}

inline double luminance( double r, double g, double b )
{
	return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

//! Compute linear-light mean RGB over covered texels of an 0xAARRGGBB (QRgb) buffer.
inline MeanRgb computeMeanLinearRgb( const quint32 * argbPx, size_t count,
	const quint8 * optCovMask = nullptr, quint8 alphaMin = 128 )
{
	MeanRgb out;
	if ( !argbPx || count == 0 )
		return out;
	double sr = 0.0, sg = 0.0, sb = 0.0;
	quint64 n = 0;
	for ( size_t i = 0; i < count; i++ ) {
		if ( optCovMask ) {
			if ( !optCovMask[i] )
				continue;
		} else if ( quint8( argbPx[i] >> 24 ) < alphaMin ) {
			continue;
		}
		const quint32 p = argbPx[i];
		sr += srgbToLinear( quint8( ( p >> 16 ) & 0xFF ) );
		sg += srgbToLinear( quint8( ( p >> 8 ) & 0xFF ) );
		sb += srgbToLinear( quint8( p & 0xFF ) );
		n++;
	}
	if ( n == 0 )
		return out;
	const double inv = 1.0 / double( n );
	out.r = sr * inv;
	out.g = sg * inv;
	out.b = sb * inv;
	out.samples = n;
	out.valid = true;
	return out;
}

//! Compute a luminance-guarded linear RGB tint that matches `lodMean` to `fullMean`.
inline TintResult computeTintFromMeans( const MeanRgb & fullMean, const MeanRgb & lodMean,
	float minGain = 0.65f, float maxGain = 1.55f )
{
	TintResult res;
	if ( !fullMean.valid || !lodMean.valid )
		return res;
	const double kEps = 1e-4;
	const double fullLum = luminance( fullMean.r, fullMean.g, fullMean.b );
	const double lodLum = luminance( lodMean.r, lodMean.g, lodMean.b );
	if ( fullLum < kEps || lodLum < kEps )
		return res;

	double gr = ( lodMean.r > kEps ) ? ( fullMean.r / lodMean.r ) : ( fullLum / lodLum );
	double gg = ( lodMean.g > kEps ) ? ( fullMean.g / lodMean.g ) : ( fullLum / lodLum );
	double gb = ( lodMean.b > kEps ) ? ( fullMean.b / lodMean.b ) : ( fullLum / lodLum );

	// Clamp individual channel chroma divergence before overall luminance clamp
	const double lumR = fullLum / lodLum;
	const double maxChroma = 1.35;
	gr = std::clamp( gr, lumR / maxChroma, lumR * maxChroma );
	gg = std::clamp( gg, lumR / maxChroma, lumR * maxChroma );
	gb = std::clamp( gb, lumR / maxChroma, lumR * maxChroma );

	// Preserve chromaticity when overall luminance ratio exceeds [minGain, maxGain]
	double clampedLum = lumR;
	if ( clampedLum < double( minGain ) ) {
		const double scale = double( minGain ) / clampedLum;
		gr *= scale; gg *= scale; gb *= scale;
		clampedLum = double( minGain );
		res.luminanceClamped = true;
	} else if ( clampedLum > double( maxGain ) ) {
		const double scale = double( maxGain ) / clampedLum;
		gr *= scale; gg *= scale; gb *= scale;
		clampedLum = double( maxGain );
		res.luminanceClamped = true;
	}

	res.r = float( std::clamp( gr, 0.25, 4.0 ) );
	res.g = float( std::clamp( gg, 0.25, 4.0 ) );
	res.b = float( std::clamp( gb, 0.25, 4.0 ) );
	res.lumRatio = float( clampedLum );
	const float dev = std::max( { std::fabs( res.r - 1.0f ), std::fabs( res.g - 1.0f ), std::fabs( res.b - 1.0f ) } );
	res.applied = ( dev > 0.01f );
	return res;
}

//! Apply a linear RGB tint in-place to an 0xAARRGGBB image (preserving alpha).
inline void applyTintToArgbImage( std::vector<quint32> & argbPx, const TintResult & tint,
	const quint8 * optCovMask = nullptr )
{
	if ( !tint.applied || argbPx.empty() )
		return;
	const double tr = double( tint.r );
	const double tg = double( tint.g );
	const double tb = double( tint.b );
	for ( size_t i = 0; i < argbPx.size(); i++ ) {
		if ( optCovMask && !optCovMask[i] )
			continue;
		const quint32 p = argbPx[i];
		const quint8 r = linearToSrgb( srgbToLinear( quint8( ( p >> 16 ) & 0xFF ) ) * tr );
		const quint8 g = linearToSrgb( srgbToLinear( quint8( ( p >> 8 ) & 0xFF ) ) * tg );
		const quint8 b = linearToSrgb( srgbToLinear( quint8( p & 0xFF ) ) * tb );
		argbPx[i] = ( p & 0xFF000000U ) | ( quint32( r ) << 16 ) | ( quint32( g ) << 8 ) | quint32( b );
	}
}

//! Paint an albedo-less default-white LOD surface's RGBA8 vertex colour array with its full model's mean colour.
inline bool paintDefaultWhiteVertexColors( std::vector<quint8> & rgbaVerts, const MeanRgb & fullMean )
{
	if ( !fullMean.valid || rgbaVerts.size() < 4 )
		return false;
	const double mr = double( linearToSrgb( fullMean.r ) ) * ( 1.0 / 255.0 );
	const double mg = double( linearToSrgb( fullMean.g ) ) * ( 1.0 / 255.0 );
	const double mb = double( linearToSrgb( fullMean.b ) ) * ( 1.0 / 255.0 );
	for ( size_t v = 0; v + 3 < rgbaVerts.size(); v += 4 ) {
		rgbaVerts[v + 0] = quint8( std::clamp( int( std::lround( double( rgbaVerts[v + 0] ) * mr ) ), 0, 255 ) );
		rgbaVerts[v + 1] = quint8( std::clamp( int( std::lround( double( rgbaVerts[v + 1] ) * mg ) ), 0, 255 ) );
		rgbaVerts[v + 2] = quint8( std::clamp( int( std::lround( double( rgbaVerts[v + 2] ) * mb ) ), 0, 255 ) );
	}
	return true;
}

//! Deterministic self-test for `lodplan-selftest`. Returns 0 on PASS, 1 on FAIL.
inline int runToneMatchSelfTest( QString & logOut )
{
	int fails = 0;
	auto chk = [&]( bool ok, const char * msg ) {
		logOut += ok ? QStringLiteral( "OK: " ) : QStringLiteral( "FAIL: " );
		logOut += QLatin1String( msg ) + QLatin1Char( '\n' );
		if ( !ok ) fails++;
	};

	// 1. Neutral identity when full == lod
	std::vector<quint32> fullImg( 64, 0xFF907050U );
	std::vector<quint32> lodSame( 64, 0xFF907050U );
	const MeanRgb mFull = computeMeanLinearRgb( fullImg.data(), fullImg.size() );
	const MeanRgb mSame = computeMeanLinearRgb( lodSame.data(), lodSame.size() );
	const TintResult tSame = computeTintFromMeans( mFull, mSame );
	chk( mFull.valid && !tSame.applied && std::fabs( tSame.r - 1.0f ) < 1e-4f,
		"LodToneMatch neutral identity when full == lod" );

	// 2. Darkened LOD recovers full-model brightness accurately (within unclamped gain window)
	std::vector<quint32> lodDark( 64, 0xFF7E6246U );
	const MeanRgb mDark = computeMeanLinearRgb( lodDark.data(), lodDark.size() );
	const TintResult tDark = computeTintFromMeans( mFull, mDark );
	applyTintToArgbImage( lodDark, tDark );
	const MeanRgb mAfter = computeMeanLinearRgb( lodDark.data(), lodDark.size() );
	chk( tDark.applied && !tDark.luminanceClamped
		&& std::fabs( mAfter.r - mFull.r ) < 0.015 && std::fabs( mAfter.g - mFull.g ) < 0.015,
		"LodToneMatch lifts darkened LOD mean albedo back to full-detail linear mean" );

	// 3. Extreme luminance mismatch is safely clamped without blowing out
	std::vector<quint32> lodTiny( 64, 0xFF141414U );
	const MeanRgb mTiny = computeMeanLinearRgb( lodTiny.data(), lodTiny.size() );
	const TintResult tClamp = computeTintFromMeans( mFull, mTiny, 0.65f, 1.55f );
	chk( tClamp.luminanceClamped && tClamp.lumRatio <= 1.551f,
		"LodToneMatch clamps extreme luminance ratio cleanly" );

	// 4. Default-white vertex color painting for albedo-less LOD surfaces
	std::vector<quint8> vcol = { 255, 255, 255, 255, 128, 128, 128, 200 };
	const bool painted = paintDefaultWhiteVertexColors( vcol, mFull );
	chk( painted && vcol[0] == 0x90 && vcol[1] == 0x70 && vcol[2] == 0x50 && vcol[3] == 255 && vcol[7] == 200,
		"LodToneMatch paints albedo-less white LOD vertex colors with full mean & preserves alpha" );

	return fails == 0 ? 0 : 1;
}

} // namespace LodToneMatch

#endif // LODTONEMATCH_H
