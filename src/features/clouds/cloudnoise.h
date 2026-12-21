#ifndef WW_CLOUDNOISE_H
#define WW_CLOUDNOISE_H

/* lane CLOUD2: the volume clouds' two tiling noise volumes (Schneider & Vos, "The Real-time Volumetric Cloudscapes
 * of Horizon Zero Dawn", SIGGRAPH 2015): shape 128^3 = Perlin-Worley, detail 32^3 = Worley fBm, each packed to one
 * channel. Pure C++ (no GL, no Qt): the exe builds them once on first use; tests/features/clouds/cloudvol/cloudvol_dump.cpp writes the
 * same bytes for the offline gates.
 *
 * The recipe (cell counts, octave weights, the Perlin-Worley remap and the packing) is adapted from
 * TileableVolumeNoise, https://github.com/sebh/TileableVolumeNoise, whose licence follows:
 *
 * MIT License
 *
 * Copyright(c) 2017 Sebastien Hillaire
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
 * WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * This port uses an integer hash in place of the original's glm noise, so the bytes differ from the original's. */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace WwCloudNoise
{

constexpr int kShapeN = 128, kDetailN = 32;

inline std::uint32_t hash3( int x, int y, int z, std::uint32_t seed )
{
	std::uint32_t h = std::uint32_t( x ) * 0x8da6b343u ^ std::uint32_t( y ) * 0xd8163841u ^ std::uint32_t( z ) * 0xcb1ab31fu
		^ ( seed + 1u ) * 0x9e3779b9u;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	h ^= h >> 16;
	return h;
}

inline std::uint32_t mix32( std::uint32_t h )
{
	h ^= h >> 16;
	h *= 0x85ebca6bu;
	h ^= h >> 13;
	h *= 0xc2b2ae35u;
	h ^= h >> 16;
	return h;
}

inline float unit( std::uint32_t h )
{
	return float( h >> 8 ) * ( 1.0f / 16777216.0f );
}

inline int wrap( int i, int n )
{
	const int r = i % n;
	return r < 0 ? r + n : r;
}

//! squared distance to the nearest feature point (one a cell, n cells per period 1), clamped to [0, 1]
inline float worley( float x, float y, float z, int n, std::uint32_t seed )
{
	const float px = x * float( n ), py = y * float( n ), pz = z * float( n );
	const int ix = int( std::floor( px ) ), iy = int( std::floor( py ) ), iz = int( std::floor( pz ) );
	float d = 1e10f;
	for ( int dz = -1; dz <= 1; dz++ )
		for ( int dy = -1; dy <= 1; dy++ )
			for ( int dx = -1; dx <= 1; dx++ ) {
				const int cx = ix + dx, cy = iy + dy, cz = iz + dz;
				const std::uint32_t h = hash3( wrap( cx, n ), wrap( cy, n ), wrap( cz, n ), seed );
				const std::uint32_t h2 = mix32( h ), h3 = mix32( h2 );
				const float fx = float( cx ) + unit( h ) - px, fy = float( cy ) + unit( h2 ) - py, fz = float( cz ) + unit( h3 ) - pz;
				d = std::min( d, fx * fx + fy * fy + fz * fz );
			}
	return std::clamp( d, 0.0f, 1.0f );
}

inline float fade( float t )
{
	return t * t * t * ( t * ( t * 6.0f - 15.0f ) + 10.0f );
}

inline float grad( std::uint32_t h, float x, float y, float z )
{
	switch ( h % 12u ) {	// the 12 cube-edge directions (Perlin 2002)
	case 0: return x + y;
	case 1: return -x + y;
	case 2: return x - y;
	case 3: return -x - y;
	case 4: return x + z;
	case 5: return -x + z;
	case 6: return x - z;
	case 7: return -x - z;
	case 8: return y + z;
	case 9: return -y + z;
	case 10: return y - z;
	default: return -y - z;
	}
}

//! gradient noise with period n lattice cells over [0, 1), about -1..1
inline float perlin( float x, float y, float z, int n, std::uint32_t seed )
{
	const float px = x * float( n ), py = y * float( n ), pz = z * float( n );
	const int ix = int( std::floor( px ) ), iy = int( std::floor( py ) ), iz = int( std::floor( pz ) );
	const float fx = px - float( ix ), fy = py - float( iy ), fz = pz - float( iz );
	const float u = fade( fx ), v = fade( fy ), w = fade( fz );
	float c[8];
	for ( int k = 0; k < 8; k++ ) {
		const int ox = k & 1, oy = ( k >> 1 ) & 1, oz = ( k >> 2 ) & 1;
		const std::uint32_t h = hash3( wrap( ix + ox, n ), wrap( iy + oy, n ), wrap( iz + oz, n ), seed );
		c[k] = grad( h, fx - float( ox ), fy - float( oy ), fz - float( oz ) );
	}
	const float x0 = c[0] + ( c[1] - c[0] ) * u, x1 = c[2] + ( c[3] - c[2] ) * u;
	const float x2 = c[4] + ( c[5] - c[4] ) * u, x3 = c[6] + ( c[7] - c[6] ) * u;
	const float y0 = x0 + ( x1 - x0 ) * v, y1 = x2 + ( x3 - x2 ) * v;
	return y0 + ( y1 - y0 ) * w;
}

//! Perlin fBm, base frequency freq (cells per period), weights 1/2, 1/4, ... normalised, mapped to [0, 1]
inline float perlinFbm( float x, float y, float z, int freq, int octaves, std::uint32_t seed )
{
	float sum = 0.0f, wsum = 0.0f, w = 0.5f;
	for ( int o = 0; o < octaves; o++ ) {
		sum += perlin( x, y, z, freq, seed + std::uint32_t( o ) * 101u ) * w;
		wsum += w;
		w *= 0.5f;
		freq *= 2;
	}
	return std::clamp( sum / wsum * 0.5f + 0.5f, 0.0f, 1.0f );
}

inline float remap( float v, float lo, float hi, float nlo, float nhi )
{
	return nlo + ( v - lo ) / ( hi - lo ) * ( nhi - nlo );
}

//! one texel of the shape volume: Perlin-Worley eroded by the low Worley fBm (TileableVolumeNoise's packing)
inline float shapeAt( float x, float y, float z )
{
	const float perl = perlinFbm( x, y, z, 8, 3, 7u );
	const float w0 = 1.0f - worley( x, y, z, 8, 11u ), w1 = 1.0f - worley( x, y, z, 32, 12u ), w2 = 1.0f - worley( x, y, z, 56, 13u );
	const float wfbm = w0 * 0.625f + w1 * 0.25f + w2 * 0.125f;
	const float pw = remap( perl, 0.0f, 1.0f, wfbm, 1.0f );
	const float g0 = 1.0f - worley( x, y, z, 8, 21u ), g1 = 1.0f - worley( x, y, z, 16, 22u ), g2 = 1.0f - worley( x, y, z, 32, 23u );
	const float g3 = 1.0f - worley( x, y, z, 64, 24u );
	const float fbm0 = g0 * 0.625f + g1 * 0.25f + g2 * 0.125f;
	const float fbm1 = g1 * 0.625f + g2 * 0.25f + g3 * 0.125f;
	const float fbm2 = g2 * 0.75f + g3 * 0.25f;
	const float low = fbm0 * 0.625f + fbm1 * 0.25f + fbm2 * 0.125f;
	return std::clamp( remap( pw, -( 1.0f - low ), 1.0f, 0.0f, 1.0f ), 0.0f, 1.0f );
}

//! one texel of the detail (erosion) volume: three Worley fBm packed 0.625 / 0.25 / 0.125
inline float detailAt( float x, float y, float z )
{
	const float w0 = 1.0f - worley( x, y, z, 2, 31u ), w1 = 1.0f - worley( x, y, z, 4, 32u ), w2 = 1.0f - worley( x, y, z, 8, 33u );
	const float w3 = 1.0f - worley( x, y, z, 16, 34u );
	const float f0 = w0 * 0.625f + w1 * 0.25f + w2 * 0.125f;
	const float f1 = w1 * 0.625f + w2 * 0.25f + w3 * 0.125f;
	const float f2 = w2 * 0.75f + w3 * 0.25f;
	return std::clamp( f0 * 0.625f + f1 * 0.25f + f2 * 0.125f, 0.0f, 1.0f );
}

//! an n^3 R8 volume, x fastest, texel centres at (i + 0.5) / n; built on all cores (a slab of z a thread)
template <typename F>
std::vector<std::uint8_t> build( int n, F f )
{
	std::vector<std::uint8_t> v( static_cast<size_t>( n ) * size_t( n ) * size_t( n ) );
	const int nt = std::clamp( int( std::thread::hardware_concurrency() ), 1, 32 );
	std::vector<std::thread> ts;
	for ( int t = 0; t < nt; t++ )
		ts.emplace_back( [&, t]() {
			for ( int z = t; z < n; z += nt )
				for ( int y = 0; y < n; y++ )
					for ( int x = 0; x < n; x++ ) {
						const float s = f( ( float( x ) + 0.5f ) / float( n ), ( float( y ) + 0.5f ) / float( n ), ( float( z ) + 0.5f ) / float( n ) );
						v[( size_t( z ) * size_t( n ) + size_t( y ) ) * size_t( n ) + size_t( x )] = std::uint8_t( std::lround( s * 255.0f ) );
					}
		} );
	for ( std::thread & th : ts )
		th.join();
	return v;
}

inline std::vector<std::uint8_t> shapeVolume()
{
	return build( kShapeN, shapeAt );
}

inline std::vector<std::uint8_t> detailVolume()
{
	return build( kDetailN, detailAt );
}

/* Milestone A (Fusion Shaders origin/bungo1): verbatim port of f4fs::volclouds::noise (VolumetricCloudsNoise.h)
 * plus CPU Evolution (512^2 RGBA8) & Development (128^2 RG16F) twins of VolumetricCloudsEvolutionCS.hlsl. */
namespace Bungo1
{
inline constexpr int kBaseN = 128, kDetailN = 64, kMapN = 2048, kDispN = 128, kLutH = 64, kLutT = 16;
inline constexpr int kEvoN = 512, kDevN = 128;
inline constexpr float kBaseGGain = 1.25f;
inline constexpr int kCellFreqs[6] = { 3, 5, 8, 13, 21, 34 };
inline constexpr float kCellMean = 0.475f, kCellSpread = 0.11f;

inline std::uint8_t byteVal( float v )
{
	return std::uint8_t( std::lround( std::clamp( v, 0.0f, 1.0f ) * 255.0f ) );
}

inline std::uint16_t floatToHalf( float v )
{
	std::uint32_t f = 0;
	std::memcpy( &f, &v, sizeof( f ) );
	const std::uint32_t sign = ( f >> 16 ) & 0x8000u;
	const std::int32_t exp = int( ( f >> 23 ) & 0xFFu ) - 127 + 15;
	std::uint32_t mant = f & 0x7FFFFFu;
	if ( exp <= 0 ) {
		if ( exp < -10 )
			return std::uint16_t( sign );
		mant = ( mant | 0x800000u ) >> ( 1 - exp );
		return std::uint16_t( sign | ( ( mant + 0x1000u ) >> 13 ) );
	}
	if ( exp >= 31 )
		return std::uint16_t( sign | 0x7C00u );
	return std::uint16_t( sign | ( std::uint32_t( exp ) << 10 ) | ( ( mant + 0x1000u ) >> 13 ) );
}

template <typename F>
inline void parallelRows( int rows, F f )
{
	const int nt = std::clamp( int( std::thread::hardware_concurrency() ), 1, 32 );
	std::vector<std::thread> ts;
	for ( int t = 0; t < nt; t++ )
		ts.emplace_back( [&, t]() {
			for ( int r = t; r < rows; r += nt )
				f( r );
		} );
	for ( auto & th : ts )
		th.join();
}

inline float perlinFbm2( float x, float y, int freq, int octaves, std::uint32_t seed )
{
	return WwCloudNoise::perlinFbm( x, y, 0.37f, freq, octaves, seed );
}

// Inverted single-point Worley (1 at feature, 0 at distance >= 1).
inline float worleyInv( float x, float y, float z, int n, std::uint32_t seed )
{
	const float px = x * float( n ), py = y * float( n ), pz = z * float( n );
	const int ix = int( std::floor( px ) ), iy = int( std::floor( py ) ), iz = int( std::floor( pz ) );
	float d = 1e10f;
	for ( int dz = -1; dz <= 1; dz++ )
		for ( int dy = -1; dy <= 1; dy++ )
			for ( int dx = -1; dx <= 1; dx++ ) {
				const int cx = ix + dx, cy = iy + dy, cz = iz + dz;
				const std::uint32_t h = hash3( wrap( cx, n ), wrap( cy, n ), wrap( cz, n ), seed );
				const std::uint32_t h2 = mix32( h ), h3 = mix32( h2 );
				const float fx = float( cx ) + unit( h ) - px, fy = float( cy ) + unit( h2 ) - py, fz = float( cz ) + unit( h3 ) - pz;
				d = std::min( d, fx * fx + fy * fy + fz * fz );
			}
	return 1.0f - std::clamp( std::sqrt( d ), 0.0f, 1.0f );
}

// Variable-point Worley: 0 / 1 / 2 feature points per cell (20 / 50 / 30 %), peak a in [0.5, 1].
inline float worleyVar( float x, float y, float z, int n, std::uint32_t seed )
{
	const float px = x * float( n ), py = y * float( n ), pz = z * float( n );
	const int ix = int( std::floor( px ) ), iy = int( std::floor( py ) ), iz = int( std::floor( pz ) );
	float best = 0.0f;
	for ( int dz = -1; dz <= 1; dz++ )
		for ( int dy = -1; dy <= 1; dy++ )
			for ( int dx = -1; dx <= 1; dx++ ) {
				const int cx = ix + dx, cy = iy + dy, cz = iz + dz;
				std::uint32_t h = hash3( wrap( cx, n ), wrap( cy, n ), wrap( cz, n ), seed );
				const float k = unit( h );
				const int count = k < 0.2f ? 0 : k < 0.7f ? 1 : 2;
				for ( int p = 0; p < count; ++p ) {
					h = mix32( h );
					const float fx = float( cx ) + unit( h ) - px;
					h = mix32( h );
					const float fy = float( cy ) + unit( h ) - py;
					h = mix32( h );
					const float fz = float( cz ) + unit( h ) - pz;
					h = mix32( h );
					const float a = 0.5f + 0.5f * unit( h );
					const float d = std::sqrt( fx * fx + fy * fy + fz * fz );
					best = std::max( best, a * ( 1.0f - std::min( d, 1.0f ) ) );
				}
			}
	return best;
}

inline float worleyFbm( float x, float y, float z, int n, std::uint32_t seed, bool variant )
{
	auto w = [&]( int m, std::uint32_t s ) { return variant ? worleyVar( x, y, z, m, s ) : worleyInv( x, y, z, m, s ); };
	return 0.625f * w( n, seed ) + 0.25f * w( 2 * n, seed + 1u ) + 0.125f * w( 4 * n, seed + 2u );
}

inline std::array<float, 4> baseAt( float x, float y, float z )
{
	const float g = std::min( worleyFbm( x, y, z, 4, 41u, true ) * kBaseGGain, 1.0f );
	const float b = worleyFbm( x, y, z, 8, 51u, true );
	const float a = worleyFbm( x, y, z, 16, 61u, true );
	const float perl = perlinFbm( x, y, z, 4, 4, 31u );
	const float r = std::clamp( remap( perl, 0.0f, 1.0f, g, 1.0f ), 0.0f, 1.0f );
	return { r, g, b, a };
}

inline std::array<float, 4> detailAt( float x, float y, float z )
{
	return { worleyFbm( x, y, z, 2, 71u, false ), worleyFbm( x, y, z, 4, 81u, false ), worleyFbm( x, y, z, 8, 91u, false ), 1.0f };
}

template <typename F>
inline std::vector<std::uint8_t> buildVolumeRgba( int n, F f )
{
	std::vector<std::uint8_t> v( std::size_t( n ) * n * n * 4u );
	parallelRows( n, [&]( int z ) {
		for ( int y = 0; y < n; y++ )
			for ( int x = 0; x < n; x++ ) {
				const auto c = f( ( float( x ) + 0.5f ) / float( n ), ( float( y ) + 0.5f ) / float( n ), ( float( z ) + 0.5f ) / float( n ) );
				const std::size_t i = ( ( std::size_t( z ) * n + y ) * n + x ) * 4u;
				for ( int k = 0; k < 4; ++k )
					v[i + k] = byteVal( c[k] );
			}
	} );
	return v;
}

inline std::vector<std::uint8_t> baseVolume() { return buildVolumeRgba( kBaseN, baseAt ); }
inline std::vector<std::uint8_t> detailVolume() { return buildVolumeRgba( kDetailN, detailAt ); }

inline float cellAmplitude( int f ) { return std::pow( float( f ) / 3.0f, -0.7f ); }

inline float cellFieldRaw( float u, float v )
{
	const float wx = 0.02f * perlin( u, v, 0.37f, 6, 211u ), wy = 0.02f * perlin( u, v, 0.37f, 6, 223u );
	float s = 0.0f;
	for ( int i = 0; i < 6; ++i )
		s += cellAmplitude( kCellFreqs[i] ) * perlin( u + wx, v + wy, 0.37f, kCellFreqs[i], 101u + 7u * std::uint32_t( i ) );
	return s;
}

inline std::vector<std::uint8_t> cloudMap( int n = kMapN )
{
	const std::size_t count = std::size_t( n ) * n;
	std::vector<float> cell( count );
	std::vector<std::uint8_t> out( count * 4u );
	parallelRows( n, [&]( int y ) {
		for ( int x = 0; x < n; ++x ) {
			const float u = ( float( x ) + 0.5f ) / float( n ), v = ( float( y ) + 0.5f ) / float( n );
			cell[std::size_t( y ) * n + x] = cellFieldRaw( u, v );
			const std::size_t i = ( std::size_t( y ) * n + x ) * 4u;
			const float g = perlinFbm2( u, v, 4, 5, 307u );
			out[i + 1] = byteVal( 0.5f + ( g - 0.5f ) * 1.8f );
			out[i + 2] = byteVal( perlinFbm2( u, v, 2, 3, 401u ) );
			out[i + 3] = byteVal( perlinFbm2( u, v, 2, 3, 503u ) );
		}
	} );
	double s1 = 0.0, s2 = 0.0;
	for ( float c : cell ) {
		s1 += c;
		s2 += double( c ) * c;
	}
	const double mean = s1 / double( count ), sd = std::sqrt( std::max( s2 / double( count ) - mean * mean, 1e-12 ) );
	for ( std::size_t i = 0; i < count; ++i )
		out[i * 4u] = byteVal( kCellMean + float( ( cell[i] - mean ) / sd ) * kCellSpread );
	return out;
}

inline std::vector<std::uint8_t> displacementMap()
{
	std::vector<std::uint8_t> out( std::size_t( kDispN ) * kDispN * 4u );
	parallelRows( kDispN, [&]( int y ) {
		for ( int x = 0; x < kDispN; ++x ) {
			const float u = ( float( x ) + 0.5f ) / float( kDispN ), v = ( float( y ) + 0.5f ) / float( kDispN );
			const std::size_t i = ( std::size_t( y ) * kDispN + x ) * 4u;
			for ( int k = 0; k < 4; ++k )
				out[i + k] = byteVal( perlinFbm2( u, v, 4, 4, 601u + 37u * std::uint32_t( k ) ) );
		}
	} );
	return out;
}

inline float smooth01( float a, float b, float x )
{
	const float t = std::clamp( ( x - a ) / ( b - a ), 0.0f, 1.0f );
	return t * t * ( 3.0f - 2.0f * t );
}

inline std::array<float, 4> heightLutAt( float h, float y )
{
	const float top = 0.35f + 0.65f * y;
	const float ramp = 0.10f + ( 0.04f - 0.10f ) * y;
	const float x0 = 0.20f + ( 0.06f - 0.20f ) * y;
	const float rise = std::pow( std::clamp( h / top, 0.0f, 1.0f ), 1.0f + 0.7f * y );
	const float x = std::max( 1.0f + ( x0 - 1.0f ) * smooth01( 0.0f, ramp, h ), x0 + ( 1.0f - x0 ) * rise );
	return { x, x + 0.34f + ( 0.26f - 0.34f ) * y, ( 0.35f + 0.25f * y ) * ( 0.6f + 0.4f * h ), 0.0f };
}

inline std::vector<float> heightLut()
{
	std::vector<float> out( std::size_t( kLutH ) * kLutT * 4u );
	for ( int t = 0; t < kLutT; ++t )
		for ( int h = 0; h < kLutH; ++h ) {
			const auto c = heightLutAt( ( float( h ) + 0.5f ) / float( kLutH ), ( float( t ) + 0.5f ) / float( kLutT ) );
			for ( int k = 0; k < 4; ++k )
				out[( std::size_t( t ) * kLutH + h ) * 4u + k] = c[k];
		}
	return out;
}

inline float sampleRgbaWrap( const std::uint8_t * img, int n, float u, float v, int ch )
{
	const float fx = ( u - std::floor( u ) ) * float( n ) - 0.5f;
	const float fy = ( v - std::floor( v ) ) * float( n ) - 0.5f;
	const int x0 = wrap( int( std::floor( fx ) ), n ), y0 = wrap( int( std::floor( fy ) ), n );
	const int x1 = ( x0 + 1 ) % n, y1 = ( y0 + 1 ) % n;
	const float tx = fx - std::floor( fx ), ty = fy - std::floor( fy );
	auto at = [&]( int x, int y ) { return float( img[( std::size_t( y ) * n + x ) * 4u + ch] ) * ( 1.0f / 255.0f ); };
	const float a = at( x0, y0 ) + ( at( x1, y0 ) - at( x0, y0 ) ) * tx;
	const float b = at( x0, y1 ) + ( at( x1, y1 ) - at( x0, y1 ) ) * tx;
	return a + ( b - a ) * ty;
}

inline std::array<float, 2> cycleOffset( float k, float salt )
{
	const std::uint32_t h = std::uint32_t( int( k ) * 747796405 + int( salt * 1013.0f ) ) * 2891336453u;
	const std::uint32_t h2 = ( h ^ ( h >> 15 ) ) * 2246822519u;
	return { float( h & 0xFFFFu ) / 65536.0f, float( h2 & 0xFFFFu ) / 65536.0f };
}

//! CPU twin of VolumetricCloudsEvolutionCS.hlsl Evolve (512^2 RGBA8)
inline std::vector<std::uint8_t> evolveMap( const std::uint8_t * mapRgba, int mapN, int evoN, float lifePhase )
{
	std::vector<std::uint8_t> out( std::size_t( evoN ) * evoN * 4u );
	auto lifeCycle = [&]( float u, float v, float type, float shift ) {
		const float t = lifePhase + 3.0f * type + shift;
		const float k = std::floor( t ), f = t - k;
		const auto oA = cycleOffset( k, shift );
		const auto oB = cycleOffset( k + 1.0f, shift );
		const float A = sampleRgbaWrap( mapRgba, mapN, u + oA[0], v + oA[1], 0 );
		const float B = sampleRgbaWrap( mapRgba, mapN, u + oB[0], v + oB[1], 0 );
		return std::clamp( 0.475f + ( A - 0.475f ) * std::cos( 1.5707963f * f ) + ( B - 0.475f ) * std::sin( 1.5707963f * f ), 0.0f, 1.0f );
	};
	auto water = [&]( float u, float v, float salt ) {
		const auto o1 = cycleOffset( salt, 7.0f );
		const auto o2 = cycleOffset( salt, 13.0f );
		const float r = sampleRgbaWrap( mapRgba, mapN, u * 8.0f + o1[0], v * 8.0f + o1[1], 0 );
		const float g = sampleRgbaWrap( mapRgba, mapN, u * 4.0f + o2[0], v * 4.0f + o2[1], 0 );
		const float w = 0.6f * std::clamp( ( r - 0.30f ) / 0.37f, 0.0f, 1.0f ) + 0.4f * std::clamp( ( g - 0.30f ) / 0.37f, 0.0f, 1.0f );
		return ( 0.3f + ( 1.3f - 0.3f ) * w ) / 1.3f;
	};
	parallelRows( evoN, [&]( int y ) {
		const float v = ( float( y ) + 0.5f ) / float( evoN );
		for ( int x = 0; x < evoN; ++x ) {
			const float u = ( float( x ) + 0.5f ) / float( evoN );
			const float mb = sampleRgbaWrap( mapRgba, mapN, u, v, 2 );
			const float ma = sampleRgbaWrap( mapRgba, mapN, u, v, 3 );
			const std::size_t i = ( std::size_t( y ) * evoN + x ) * 4u;
			out[i + 0] = byteVal( lifeCycle( u, v, mb, 0.0f ) );
			out[i + 1] = byteVal( lifeCycle( u, v, ma, 0.5f ) );
			out[i + 2] = byteVal( water( u, v, 1.0f ) );
			out[i + 3] = byteVal( water( u, v, 2.0f ) );
		}
	} );
	return out;
}

//! CPU twin of VolumetricCloudsEvolutionCS.hlsl Develop + DevelopMax (128^2 RG16F)
inline std::vector<std::uint16_t> developMap( const std::uint8_t * evoRgba, int evoN, const std::uint8_t * mapRgba, int mapN,
	float mainCover, float mainType, float closure )
{
	constexpr int N = kDevN;
	std::vector<float> eGrid( std::size_t( N ) * N, 0.0f );
	float w9[9][9];
	float wSum = 0.0f;
	for ( int j = -4; j <= 4; ++j )
		for ( int i = -4; i <= 4; ++i ) {
			const float w = std::exp( -float( i * i + j * j ) * 250.0f * 250.0f / ( 2.0f * 550.0f * 550.0f ) );
			w9[j + 4][i + 4] = w;
			wSum += w;
		}
	const float c = std::clamp( mainCover, 0.02f, 0.98f );
	const float q = 0.475f + 0.0606f * std::log( ( 1.0f - c ) / c );
	const float invW = 1.0f / wSum;
	// Downsample evo.r onto 128^2 grid first
	std::vector<float> evo128( std::size_t( N ) * N );
	for ( int y = 0; y < N; ++y )
		for ( int x = 0; x < N; ++x )
			evo128[std::size_t( y ) * N + x] = sampleRgbaWrap( evoRgba, evoN, ( float( x ) + 0.5f ) / float( N ), ( float( y ) + 0.5f ) / float( N ), 0 );
	for ( int y = 0; y < N; ++y ) {
		const float v = ( float( y ) + 0.5f ) / float( N );
		for ( int x = 0; x < N; ++x ) {
			const float u = ( float( x ) + 0.5f ) / float( N );
			float s = 0.0f;
			for ( int j = -4; j <= 4; ++j ) {
				const int py = ( y + j ) & ( N - 1 );
				for ( int i = -4; i <= 4; ++i ) {
					const int px = ( x + i ) & ( N - 1 );
					s += w9[j + 4][i + 4] * evo128[std::size_t( py ) * N + px];
				}
			}
			const float zB = ( s * invW - q ) / 0.11f;
			const float type = sampleRgbaWrap( mapRgba, mapN, u, v, 2 );
			const float mixType = type + ( mainType - type ) * 0.45f;
			eGrid[std::size_t( y ) * N + x] = smooth01( 1.0f, 2.0f, zB ) * smooth01( 0.35f, 0.8f, mixType ) * ( 1.0f - closure );
		}
	}
	// Separable 17x17 max
	std::vector<float> hMax( std::size_t( N ) * N, 0.0f );
	for ( int y = 0; y < N; ++y )
		for ( int x = 0; x < N; ++x ) {
			float m = 0.0f;
			for ( int i = -8; i <= 8; ++i )
				m = std::max( m, eGrid[std::size_t( y ) * N + ( ( x + i ) & ( N - 1 ) )] );
			hMax[std::size_t( y ) * N + x] = m;
		}
	std::vector<std::uint16_t> out( std::size_t( N ) * N * 2u );
	for ( int y = 0; y < N; ++y )
		for ( int x = 0; x < N; ++x ) {
			float m = 0.0f;
			for ( int j = -8; j <= 8; ++j )
				m = std::max( m, hMax[std::size_t( ( y + j ) & ( N - 1 ) ) * N + x] );
			const std::size_t idx = std::size_t( y ) * N + x;
			out[idx * 2u + 0] = floatToHalf( eGrid[idx] );
			out[idx * 2u + 1] = floatToHalf( m );
		}
	return out;
}

} // namespace Bungo1

} // namespace WwCloudNoise

#endif
