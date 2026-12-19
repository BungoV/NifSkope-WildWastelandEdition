#ifndef WW_CLOUDBOLT_H
#define WW_CLOUDBOLT_H

/* Wave 282D: the drawn lightning channel of a cloud-to-ground strike (Fusion VolumetricCloudsBoltVSPS.hlsl and
 * VolumetricCloudsModel.h BuildBolt / BoltSegments, origin/main; atmosphere-parity spec 10 section 4.15.6). No GL, no Qt.
 * - PORTED term for term: the channel (6 midpoint-displacement passes, jitter 0.35 x the segment length, half width
 *   1.5 m, a branch's tip 0.15 of its root's brightness), 2..4 branches (0.6 m, half the root's brightness, 0.15..0.4 of
 *   the main length, never rising), the ground end within +-300 m of the strike, the 30 % cloud-to-ground share
 *   (Fusion's RECX default), each segment a camera-facing strip whose end edges take their side from the neighbouring
 *   nodes, the core max(half width, 1.5 px x lerp(0.45, 1, brightness)), the strip 3 x the core, the across profile
 *   exp(-2.77 rc^2) + 0.05 exp(-0.31 rc^2), the colour (0.56, 0.52, 1.0) and the radiance 40 x the pulse
 *   (Fusion: BoltParams.x = kFlashIntensity 4 x 10 x the pulse, in the key's units).
 * - DIFFERENT (ours): the strips are expanded on the CPU (Fusion: in the VS from a segment buffer), the profile is a
 *   texture across the strip (vkbolt's boltstrip_ps: tex x colour); Fusion's halo (rain haze, 60 m) and its 6-sample
 *   cloud occlusion are not drawn (a camera below the deck sees the channel, which hangs below the deck, through no
 *   cloud); the pulse is our clock's flash level (cloudlightning.h), the seed the strike's start. */

#include "cloudlightning.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace WwCloudBolt
{

constexpr float kCloudToGround = 0.3f;	// Fusion: bolt.cloudToGround >= 0 ? it : 0.3f
constexpr float kRadiance = 40.0f;	// Fusion: s.flash.I x 10, I = kFlashIntensity (4) x the pulse
constexpr float kMinPx = 1.5f;	// Fusion: BoltParams.y
constexpr float kColour[3] = { 0.56f, 0.52f, 1.0f };
constexpr int kProfileN = 64;	// the across profile's texels, rc -3 .. 3

struct Node
{
	float p[3] = {};
	float halfWidth = 1.0f;
	float brightness = 1.0f;
};

//! Fusion model::Rand (an LCG)
inline float rnd( std::uint32_t & h )
{
	h = h * 1664525u + 1013904223u;
	return float( h >> 8 ) * ( 1.0f / 16777216.0f );
}

//! the strike's key: its start on the clouds' clock (ms), so one strike keeps one channel through its strokes
inline std::uint32_t keyOf( double startS )
{
	const std::uint64_t ms = std::uint64_t( std::max( startS, 0.0 ) * 1000.0 + 0.5 );
	return WwCloudLightning::hash( std::uint32_t( ms ) ^ WwCloudLightning::hash( std::uint32_t( ms >> 32 ) + 0x2545f491u ) );
}

//! a strike draws a channel (cloud to ground) with Fusion's share
inline bool groundStrike( std::uint32_t key )
{
	std::uint32_t h = key ^ 0x6a09e667u;
	return rnd( h ) < kCloudToGround;
}

//! Fusion BuildBolt: a jagged channel from a to b and a few branches fading to their tips (metres, any frame with z up)
inline void build( const float from[3], const float to[3], std::uint32_t seed, std::vector<std::vector<Node>> & out )
{
	std::uint32_t h = seed;
	auto channel = [&]( const float * a, const float * b, float width, float bright, int depth ) {
		std::vector<Node> nodes( 2 );
		for ( int k = 0; k < 3; k++ ) {
			nodes[0].p[k] = a[k];
			nodes[1].p[k] = b[k];
		}
		nodes[0].halfWidth = nodes[1].halfWidth = width;
		nodes[0].brightness = bright;
		nodes[1].brightness = bright * ( depth > 0 ? 0.15f : 1.0f );
		for ( int pass = 0; pass < 6; pass++ ) {
			std::vector<Node> next;
			for ( std::size_t i = 0; i + 1 < nodes.size(); i++ ) {
				next.push_back( nodes[i] );
				Node m;
				float len = 0.0f;
				for ( int k = 0; k < 3; k++ ) {
					m.p[k] = 0.5f * ( nodes[i].p[k] + nodes[i + 1].p[k] );
					len += ( nodes[i + 1].p[k] - nodes[i].p[k] ) * ( nodes[i + 1].p[k] - nodes[i].p[k] );
				}
				len = std::sqrt( len );
				for ( int k = 0; k < 3; k++ )
					m.p[k] += ( rnd( h ) - 0.5f ) * 0.35f * len;
				m.halfWidth = 0.5f * ( nodes[i].halfWidth + nodes[i + 1].halfWidth );
				m.brightness = 0.5f * ( nodes[i].brightness + nodes[i + 1].brightness );
				next.push_back( m );
			}
			next.push_back( nodes.back() );
			nodes = std::move( next );
		}
		return nodes;
	};
	out.clear();
	out.push_back( channel( from, to, 1.5f, 1.0f, 0 ) );
	const std::vector<Node> main = out[0];
	const int branches = 2 + int( rnd( h ) * 3.0f );
	for ( int b = 0; b < branches && main.size() > 4; b++ ) {
		const std::size_t at = 1 + std::size_t( rnd( h ) * float( main.size() - 3 ) );
		float end[3];
		float len = 0.0f;
		for ( int k = 0; k < 3; k++ )
			len += ( to[k] - from[k] ) * ( to[k] - from[k] );
		len = std::sqrt( len ) * ( 0.15f + 0.25f * rnd( h ) );
		for ( int k = 0; k < 3; k++ )
			end[k] = main[at].p[k] + ( rnd( h ) - 0.5f ) * len;
		end[2] = std::min( end[2], main[at].p[2] );
		out.push_back( channel( main[at].p, end, 0.6f, 0.5f * main[at].brightness, 1 ) );
	}
}

//! Fusion's ground end: the strike's x, y +- 300 m at height 0 (uses the seed's stream after build's)
inline void groundEnd( const float strikeM[2], std::uint32_t key, float out[3] )
{
	std::uint32_t h = key ^ 0xbb67ae85u;
	out[0] = strikeM[0] + ( rnd( h ) - 0.5f ) * 600.0f;
	out[1] = strikeM[1] + ( rnd( h ) - 0.5f ) * 600.0f;
	out[2] = 0.0f;
}

//! the across profile (Fusion BoltPSMain's core, no halo), normalised to 1 at the axis: texel i at rc = -3 + 6 (i + 0.5) / N
inline float profileAt( float rc )
{
	const float p0 = 1.0f + 0.05f;
	return ( std::exp( -2.77f * rc * rc ) + 0.05f * std::exp( -0.31f * rc * rc ) ) / p0;
}

inline void profileTexels( std::uint8_t out[kProfileN * 4] )
{
	for ( int i = 0; i < kProfileN; i++ ) {
		const float rc = -3.0f + 6.0f * ( float( i ) + 0.5f ) / float( kProfileN );
		const std::uint8_t v = std::uint8_t( std::clamp( profileAt( rc ) * 255.0f + 0.5f, 0.0f, 255.0f ) );
		out[4 * i] = out[4 * i + 1] = out[4 * i + 2] = v;
		out[4 * i + 3] = 255;
	}
}

/* Fusion BoltVSMain on the CPU: every segment of every channel as two triangles in VIEW space (the eye at the origin).
 * toView maps a world point (metres, camera-relative) to view space (the caller's scale and rotation). pixAngle = the
 * full-resolution pixel's angle (rad). The colour is kColour x radiance x the node's brightness, alpha 1; u runs across
 * the strip (0 .. 1 = rc -3 .. 3), v 0.5. Returns the vertex count (a multiple of 3). */
template <class ToView>
inline int strips( const std::vector<std::vector<Node>> & channels, ToView toView, float metresToView, float pixAngle,
	float radiance, std::vector<float> & pos, std::vector<float> & col, std::vector<float> & uv )
{
	pos.clear();
	col.clear();
	uv.clear();
	auto sub = []( const float * a, const float * b, float * o ) {
		for ( int k = 0; k < 3; k++ )
			o[k] = a[k] - b[k];
	};
	auto norm = []( float * v ) {
		const float l = std::sqrt( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
		if ( l > 1e-20f )
			for ( int k = 0; k < 3; k++ )
				v[k] /= l;
		return l;
	};
	for ( const std::vector<Node> & c : channels ) {
		std::vector<Node> v( c.size() );	// the nodes in view space (width in view units)
		for ( std::size_t i = 0; i < c.size(); i++ ) {
			toView( c[i].p, v[i].p );
			v[i].halfWidth = c[i].halfWidth * metresToView;
			v[i].brightness = c[i].brightness;
		}
		for ( std::size_t i = 0; i + 1 < v.size(); i++ ) {
			const Node & p = v[i > 0 ? i - 1 : i];
			const Node & a = v[i];
			const Node & b = v[i + 1];
			const Node & n = v[i + 2 < v.size() ? i + 2 : i + 1];
			float corner[2][2][3];
			float bright[2];
			for ( int e = 0; e < 2; e++ ) {	// e 0 = the start edge, 1 = the end edge
				const Node & node = e ? b : a;
				float t[3], d[3], side[3];
				if ( e )
					sub( n.p, a.p, t );
				else
					sub( b.p, p.p, t );
				norm( t );
				for ( int k = 0; k < 3; k++ )
					d[k] = node.p[k];
				const float dist = std::max( norm( d ), metresToView );
				side[0] = t[1] * d[2] - t[2] * d[1];
				side[1] = t[2] * d[0] - t[0] * d[2];
				side[2] = t[0] * d[1] - t[1] * d[0];
				if ( norm( side ) <= 1e-10f ) {
					side[0] = 1.0f;
					side[1] = side[2] = 0.0f;
				}
				bright[e] = node.brightness;
				const float core = std::max( node.halfWidth, kMinPx * pixAngle * dist * ( 0.45f + 0.55f * node.brightness ) );
				const float strip = 3.0f * core;
				for ( int s = 0; s < 2; s++ ) {
					const float sg = s ? 1.0f : -1.0f;
					for ( int k = 0; k < 3; k++ )
						corner[e][s][k] = node.p[k] + side[k] * strip * sg;
				}
			}
			static const int kCorner[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };	// (end, side)
			for ( const auto & q : kCorner ) {
				const float * x = corner[q[0]][q[1]];
				pos.insert( pos.end(), { x[0], x[1], x[2] } );
				const float k = radiance * bright[q[0]];
				col.insert( col.end(), { kColour[0] * k, kColour[1] * k, kColour[2] * k, 1.0f } );
				uv.insert( uv.end(), { q[1] ? 1.0f : 0.0f, 0.5f } );
			}
		}
	}
	return int( pos.size() / 3 );
}

} // namespace WwCloudBolt

#endif
