/* Wave 150C.2: Pure-Vulkan 1.2 Full Fallout 4 Single-NIF / .BTO Scene Bridge (zero OpenGL, zero QOpenGLContext).
 * Intended to be #included into a Qt-enabled translation unit (e.g., src/glview.cpp). */
#include "features/vkframe/vkdirect_scene.h"
#include "features/vkframe/vkobjmesh.h"
#include "features/vkframe/vkedovl.h"

#include "gl/glscene.h"
#include "gl/glshape.h"
#include "gl/glproperty.h"
#include "gl/glnode.h"
#include "gl/controllers.h"
#include "gl/scenelighting.h"
#include "gl/glasspanerules.h"
#include "features/particles/glparticles.h"
#include "features/shared/cellpasstime.h"
#include "cellsplat.h"
#include "io/material.h"
#include "io/pbrmfile.h"
#include "model/nifmodel.h"

#include <gli.hpp>

#include <QApplication>
#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

constexpr std::uint32_t kVkFmtR8Unorm = 9u;
constexpr std::uint32_t kVkFmtR8G8Unorm = 16u;
constexpr std::uint32_t kVkFmtR8G8B8A8Unorm = 37u;
constexpr std::uint32_t kVkFmtR8G8B8A8Srgb = 43u;
constexpr std::uint32_t kVkFmtB8G8R8A8Unorm = 44u;
constexpr std::uint32_t kVkFmtB8G8R8A8Srgb = 50u;
constexpr std::uint32_t kVkFmtR16G16B16A16Sfloat = 97u;
constexpr std::uint32_t kVkFmtR32G32B32A32Sfloat = 109u;
constexpr std::uint32_t kVkFmtBc1RgbUnorm = 131u;
constexpr std::uint32_t kVkFmtBc1RgbSrgb = 132u;
constexpr std::uint32_t kVkFmtBc1RgbaUnorm = 133u;
constexpr std::uint32_t kVkFmtBc1RgbaSrgb = 134u;
constexpr std::uint32_t kVkFmtBc2Unorm = 135u;
constexpr std::uint32_t kVkFmtBc2Srgb = 136u;
constexpr std::uint32_t kVkFmtBc3Unorm = 137u;
constexpr std::uint32_t kVkFmtBc3Srgb = 138u;
constexpr std::uint32_t kVkFmtBc4Unorm = 139u;
constexpr std::uint32_t kVkFmtBc4Snorm = 140u;
constexpr std::uint32_t kVkFmtBc5Unorm = 141u;
constexpr std::uint32_t kVkFmtBc5Snorm = 142u;
constexpr std::uint32_t kVkFmtBc6hUfloat = 143u;
constexpr std::uint32_t kVkFmtBc6hSfloat = 144u;
constexpr std::uint32_t kVkFmtBc7Unorm = 145u;
constexpr std::uint32_t kVkFmtBc7Srgb = 146u;

inline std::uint64_t fnv1a64( const void * data, std::size_t bytes, std::uint64_t h = 14695981039346656037ULL )
{
	const auto * p = static_cast<const std::uint8_t *>( data );
	for ( std::size_t i = 0; i < bytes; i++ ) {
		h ^= std::uint64_t( p[i] );
		h *= 1099511628211ULL;
	}
	return h;
}

inline std::uint32_t glBlendToVk( GLenum f )
{
	switch ( f ) {
	case 0x0000: return 0u;  // GL_ZERO -> VK_BLEND_FACTOR_ZERO
	case 0x0001: return 1u;  // GL_ONE -> VK_BLEND_FACTOR_ONE
	case 0x0300: return 2u;  // GL_SRC_COLOR
	case 0x0301: return 3u;  // GL_ONE_MINUS_SRC_COLOR
	case 0x0306: return 4u;  // GL_DST_COLOR
	case 0x0307: return 5u;  // GL_ONE_MINUS_DST_COLOR
	case 0x0302: return 6u;  // GL_SRC_ALPHA
	case 0x0303: return 7u;  // GL_ONE_MINUS_SRC_ALPHA
	case 0x0304: return 8u;  // GL_DST_ALPHA
	case 0x0305: return 9u;  // GL_ONE_MINUS_DST_ALPHA
	case 0x8001: return 10u; // GL_CONSTANT_COLOR
	case 0x8002: return 11u; // GL_ONE_MINUS_CONSTANT_COLOR
	case 0x8003: return 12u; // GL_CONSTANT_ALPHA
	case 0x8004: return 13u; // GL_ONE_MINUS_CONSTANT_ALPHA
	case 0x0308: return 14u; // GL_SRC_ALPHA_SATURATE
	default:     return 6u;
	}
}

inline std::uint32_t nifBlendToVk( unsigned int idx )
{
	// NIF / BGSM / BGEM blend index 0..10 (matches renderer.cpp blendMap[11])
	static const std::uint32_t kMap[11] = {
		1u,  // 0: ONE
		0u,  // 1: ZERO
		2u,  // 2: SRC_COLOR
		3u,  // 3: ONE_MINUS_SRC_COLOR
		4u,  // 4: DST_COLOR
		5u,  // 5: ONE_MINUS_DST_COLOR
		6u,  // 6: SRC_ALPHA
		7u,  // 7: ONE_MINUS_SRC_ALPHA
		8u,  // 8: DST_ALPHA
		9u,  // 9: ONE_MINUS_DST_ALPHA
		14u  // 10: SRC_ALPHA_SATURATE
	};
	return idx < 11u ? kMap[idx] : 1u;
}

inline std::uint32_t glDepthToVk( GLenum f )
{
	// Reverse-Z [0,1]: near=1.0, far=0.0 -> flip LESS/LEQUAL <-> GREATER/GEQUAL
	switch ( f ) {
	case 0x0200: return 0u; // GL_NEVER
	case 0x0201: return 4u; // GL_LESS -> VK_COMPARE_OP_GREATER
	case 0x0202: return 2u; // GL_EQUAL
	case 0x0203: return 6u; // GL_LEQUAL -> VK_COMPARE_OP_GREATER_OR_EQUAL
	case 0x0204: return 1u; // GL_GREATER -> VK_COMPARE_OP_LESS
	case 0x0205: return 5u; // GL_NOTEQUAL
	case 0x0206: return 3u; // GL_GEQUAL -> VK_COMPARE_OP_LESS_OR_EQUAL
	case 0x0207: return 7u; // GL_ALWAYS
	default:     return 6u; // GEQUAL
	}
}

inline std::uint8_t clampModeByte( TexClampMode m )
{
	switch ( m ) {
	case TexClampMode::CLAMP_S_CLAMP_T: return 0u;
	case TexClampMode::CLAMP_S_WRAP_T:  return 1u;
	case TexClampMode::WRAP_S_CLAMP_T:  return 2u;
	case TexClampMode::WRAP_S_WRAP_T:   return 3u;
	case TexClampMode::MIRRORED_S_MIRRORED_T: return 4u;
	case TexClampMode::BORDER_S_BORDER_T:     return 5u;
	default: return 3u;
	}
}

// Map GLI format to native Vulkan format + explicit component swizzle (never pass gli's BGRA swizzle onto VK_FORMAT_B8G8R8A8_*!)
struct DirectVkFmtInfo
{
	std::uint32_t vkFmt = 0u;
	bool useSwz = false;
	std::uint8_t swz[4] = { 0, 0, 0, 0 }; // 0=identity, 1=zero, 2=one, 3=R, 4=G, 5=B, 6=A
};

DirectVkFmtInfo gliFormatToVkInfo( gli::format fmt )
{
	switch ( fmt ) {
	case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8:  return { kVkFmtBc1RgbUnorm, true, { 3, 4, 5, 2 } };
	case gli::FORMAT_RGB_DXT1_SRGB_BLOCK8:   return { kVkFmtBc1RgbSrgb, true, { 3, 4, 5, 2 } };
	case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8: return { kVkFmtBc1RgbaUnorm, false, {} };
	case gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8:  return { kVkFmtBc1RgbaSrgb, false, {} };
	case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16: return { kVkFmtBc2Unorm, false, {} };
	case gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16:  return { kVkFmtBc2Srgb, false, {} };
	case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16: return { kVkFmtBc3Unorm, false, {} };
	case gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16:  return { kVkFmtBc3Srgb, false, {} };
	case gli::FORMAT_R_ATI1N_UNORM_BLOCK8:   return { kVkFmtBc4Unorm, true, { 3, 3, 3, 2 } };
	case gli::FORMAT_R_ATI1N_SNORM_BLOCK8:   return { kVkFmtBc4Snorm, true, { 3, 3, 3, 2 } };
	case gli::FORMAT_RG_ATI2N_UNORM_BLOCK16: return { kVkFmtBc5Unorm, false, {} };
	case gli::FORMAT_RG_ATI2N_SNORM_BLOCK16: return { kVkFmtBc5Snorm, false, {} };
	case gli::FORMAT_RGB_BP_UFLOAT_BLOCK16:  return { kVkFmtBc6hUfloat, false, {} };
	case gli::FORMAT_RGB_BP_SFLOAT_BLOCK16:  return { kVkFmtBc6hSfloat, false, {} };
	case gli::FORMAT_RGBA_BP_UNORM_BLOCK16:  return { kVkFmtBc7Unorm, false, {} };
	case gli::FORMAT_RGBA_BP_SRGB_BLOCK16:   return { kVkFmtBc7Srgb, false, {} };
	case gli::FORMAT_RGBA8_UNORM_PACK8:      return { kVkFmtR8G8B8A8Unorm, false, {} };
	case gli::FORMAT_RGBA8_SRGB_PACK8:       return { kVkFmtR8G8B8A8Srgb, false, {} };
	case gli::FORMAT_BGRA8_UNORM_PACK8:      return { kVkFmtB8G8R8A8Unorm, false, {} };
	case gli::FORMAT_BGRA8_SRGB_PACK8:       return { kVkFmtB8G8R8A8Srgb, false, {} };
	case gli::FORMAT_R8_UNORM_PACK8:         return { kVkFmtR8Unorm, true, { 3, 3, 3, 2 } };
	case gli::FORMAT_L8_UNORM_PACK8:         return { kVkFmtR8Unorm, true, { 3, 3, 3, 2 } };
	case gli::FORMAT_A8_UNORM_PACK8:         return { kVkFmtR8Unorm, true, { 1, 1, 1, 3 } };
	case gli::FORMAT_RG8_UNORM_PACK8:        return { kVkFmtR8G8Unorm, false, {} };
	case gli::FORMAT_LA8_UNORM_PACK8:        return { kVkFmtR8G8Unorm, true, { 3, 3, 3, 4 } };
	case gli::FORMAT_RGBA16_SFLOAT_PACK16:   return { kVkFmtR16G16B16A16Sfloat, false, {} };
	case gli::FORMAT_RGBA32_SFLOAT_PACK32:   return { kVkFmtR32G32B32A32Sfloat, false, {} };
	default: return {};
	}
}

// CPU-convert legacy Bethesda uncompressed DDS formats to RGBA8_UNORM when Vulkan lacks a native format
bool convertUncompressedDdsMipToRgba8( gli::format fmt, const void * src, int w, int h, std::vector<std::uint8_t> & out )
{
	const std::size_t pxCount = std::size_t( std::max( w, 1 ) ) * std::size_t( std::max( h, 1 ) );
	out.resize( pxCount * 4u );
	const auto * s8 = static_cast<const std::uint8_t *>( src );
	const auto * s16 = static_cast<const std::uint16_t *>( src );
	std::uint8_t * d = out.data();
	switch ( fmt ) {
	case gli::FORMAT_BGR8_UNORM_PACK8:
	case gli::FORMAT_BGR8_SRGB_PACK8:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			d[i * 4 + 0] = s8[i * 3 + 2]; d[i * 4 + 1] = s8[i * 3 + 1]; d[i * 4 + 2] = s8[i * 3 + 0]; d[i * 4 + 3] = 255u;
		}
		return true;
	case gli::FORMAT_RGB8_UNORM_PACK8:
	case gli::FORMAT_RGB8_SRGB_PACK8:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			d[i * 4 + 0] = s8[i * 3 + 0]; d[i * 4 + 1] = s8[i * 3 + 1]; d[i * 4 + 2] = s8[i * 3 + 2]; d[i * 4 + 3] = 255u;
		}
		return true;
	case gli::FORMAT_BGRA4_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint16_t v = s16[i];
			d[i * 4 + 0] = std::uint8_t( ( ( v >> 8 ) & 0xFu ) * 17u );
			d[i * 4 + 1] = std::uint8_t( ( ( v >> 4 ) & 0xFu ) * 17u );
			d[i * 4 + 2] = std::uint8_t( ( v & 0xFu ) * 17u );
			d[i * 4 + 3] = std::uint8_t( ( ( v >> 12 ) & 0xFu ) * 17u );
		}
		return true;
	case gli::FORMAT_RGBA4_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint16_t v = s16[i];
			d[i * 4 + 0] = std::uint8_t( ( ( v >> 12 ) & 0xFu ) * 17u );
			d[i * 4 + 1] = std::uint8_t( ( ( v >> 8 ) & 0xFu ) * 17u );
			d[i * 4 + 2] = std::uint8_t( ( ( v >> 4 ) & 0xFu ) * 17u );
			d[i * 4 + 3] = std::uint8_t( ( v & 0xFu ) * 17u );
		}
		return true;
	case gli::FORMAT_B5G6R5_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint16_t v = s16[i];
			d[i * 4 + 0] = std::uint8_t( ( ( v >> 11 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 1] = std::uint8_t( ( ( v >> 5 ) & 0x3Fu ) * 255u / 63u );
			d[i * 4 + 2] = std::uint8_t( ( v & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 3] = 255u;
		}
		return true;
	case gli::FORMAT_R5G6B5_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint16_t v = s16[i];
			d[i * 4 + 2] = std::uint8_t( ( ( v >> 11 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 1] = std::uint8_t( ( ( v >> 5 ) & 0x3Fu ) * 255u / 63u );
			d[i * 4 + 0] = std::uint8_t( ( v & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 3] = 255u;
		}
		return true;
	case gli::FORMAT_BGR5A1_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint16_t v = s16[i];
			d[i * 4 + 0] = std::uint8_t( ( ( v >> 10 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 1] = std::uint8_t( ( ( v >> 5 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 2] = std::uint8_t( ( v & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 3] = ( v & 0x8000u ) ? 255u : 0u;
		}
		return true;
	case gli::FORMAT_RGB5A1_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint16_t v = s16[i];
			d[i * 4 + 0] = std::uint8_t( ( ( v >> 11 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 1] = std::uint8_t( ( ( v >> 6 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 2] = std::uint8_t( ( ( v >> 1 ) & 0x1Fu ) * 255u / 31u );
			d[i * 4 + 3] = ( v & 1u ) ? 255u : 0u;
		}
		return true;
	case gli::FORMAT_R16_UNORM_PACK16:
	case gli::FORMAT_L16_UNORM_PACK16:
		for ( std::size_t i = 0; i < pxCount; i++ ) {
			const std::uint8_t g = std::uint8_t( s16[i] >> 8 );
			d[i * 4 + 0] = g; d[i * 4 + 1] = g; d[i * 4 + 2] = g; d[i * 4 + 3] = 255u;
		}
		return true;
	default:
		out.clear();
		return false;
	}
}

QHash<QString, std::uint64_t> & directTexPathCache()
{
	static QHash<QString, std::uint64_t> cache;
	return cache;
}

QHash<std::uint64_t, bool> & directTexSrgbCache()
{
	static QHash<std::uint64_t, bool> cache;
	return cache;
}

bool directTexIsSrgb( std::uint64_t h )
{
	const auto & c = directTexSrgbCache();
	auto it = c.constFind( h );
	return it != c.constEnd() && it.value();
}

std::unordered_set<std::uint64_t> & directMeshHandleCache()
{
	static std::unordered_set<std::uint64_t> cache;
	return cache;
}

// SRGBTAG1: 2D textures upload with skipSrgb=true (raw UNORM view matching FO4 GL wwFo4SrgbTagAsUnorm);
// cubemaps keep native format (skipSrgb=false). Supports procedural "#AARRGGBB" / "#AARRGGBBc" solid colors.
std::uint64_t directTexForPath( const NifModel * nif, const QString & rawPath, bool expectCube = false )
{
	if ( rawPath.trimmed().isEmpty() )
		return 0u;
	QString norm = rawPath.trimmed().toLower();
	norm.replace( QChar( '\\' ), QChar( '/' ) );
	const QString cacheKey = norm + ( expectCube ? QStringLiteral( "|c" ) : QStringLiteral( "|2" ) );
	auto & cache = directTexPathCache();
	auto it = cache.constFind( cacheKey );
	if ( it != cache.constEnd() )
		return it.value();

	const QByteArray keyUtf8 = cacheKey.toUtf8();
	const std::uint64_t texHash = fnv1a64( keyUtf8.constData(), std::size_t( keyUtf8.size() ) );
	std::uint64_t handle = 0u;
	std::string why;

	// Procedural solid color "#AARRGGBB" or solid cubemap "#AARRGGBBc"
	if ( norm.startsWith( QChar( '#' ) ) && norm.size() >= 9 ) {
		const bool isCube = expectCube || norm.endsWith( QChar( 'c' ) );
		bool ok = false;
		const std::uint32_t argb = norm.mid( 1, 8 ).toUInt( &ok, 16 );
		if ( ok ) {
			const std::uint8_t px[4] = {
				std::uint8_t( ( argb >> 16 ) & 0xFFu ),
				std::uint8_t( ( argb >> 8 ) & 0xFFu ),
				std::uint8_t( argb & 0xFFu ),
				std::uint8_t( ( argb >> 24 ) & 0xFFu )
			};
			const int faces = isCube ? 6 : 1;
			WwVkPresent::DirectTexMip mips[6];
			for ( int f = 0; f < faces; f++ )
				mips[f] = WwVkPresent::DirectTexMip{ px, 4u, 1, 1 };
			handle = WwVkPresent::directTexUpload( texHash, kVkFmtR8G8B8A8Unorm, 1, 1, 1, isCube,
				mips, std::size_t( faces ), nullptr, !isCube, why );
		}
		cache.insert( cacheKey, handle );
		return handle;
	}

	if ( !nif ) {
		cache.insert( cacheKey, 0u );
		return 0u;
	}

	QByteArray raw;
	bool found = nif->getResourceFile( raw, rawPath, "textures", "" );
	if ( !found && !norm.endsWith( QLatin1String( ".dds" ) ) )
		found = nif->getResourceFile( raw, rawPath, "textures", ".dds" );
	if ( !found || raw.isEmpty() ) {
		cache.insert( cacheKey, 0u );
		return 0u;
	}

	const bool dump = ( std::getenv( "WW_VK_PURE_DUMP" ) != nullptr && std::getenv( "WW_VK_PURE_DUMP" )[0] == '1' );
	if ( raw.size() >= 4 && std::memcmp( raw.constData(), "DDS ", 4 ) == 0 ) {
		// FO4 cubemaps ship with dwCaps2 == 0; normalise header so gli reads all 6 faces
		if ( expectCube )
			wwStudioCubeNormalise( raw, nullptr );
		gli::texture tex = gli::load_dds( raw.constData(), std::size_t( raw.size() ) );
		if ( !tex.empty() ) {
			const DirectVkFmtInfo fi = gliFormatToVkInfo( tex.format() );
			const bool isCube = ( tex.target() == gli::TARGET_CUBE );
			const int faces = isCube ? 6 : 1;
			const int levels = std::max( 1, int( tex.levels() ) );
			const auto ext0 = tex.extent( 0 );
			if ( dump ) {
				std::fprintf( stderr, "  [tex] '%s' raw=%d gliFmt=%d vkFmt=%u cube=%d %dx%d lv=%d useSwz=%d(%u,%u,%u,%u)\n",
					qPrintable( rawPath ), int( raw.size() ), int( tex.format() ), fi.vkFmt,
					int( isCube ), int( ext0.x ), int( ext0.y ), levels, int( fi.useSwz ),
					fi.swz[0], fi.swz[1], fi.swz[2], fi.swz[3] );
			}
			if ( fi.vkFmt != 0u ) {
				std::vector<WwVkPresent::DirectTexMip> mips;
				mips.reserve( std::size_t( faces ) * std::size_t( levels ) );
				for ( int f = 0; f < faces; f++ ) {
					for ( int l = 0; l < levels; l++ ) {
						const auto e = tex.extent( std::size_t( l ) );
						WwVkPresent::DirectTexMip m;
						m.data = tex.data( 0, std::size_t( f ), std::size_t( l ) );
						m.bytes = tex.size( std::size_t( l ) );
						m.w = std::max( 1, int( e.x ) );
						m.h = std::max( 1, int( e.y ) );
						mips.push_back( m );
					}
				}
				handle = WwVkPresent::directTexUpload( texHash, fi.vkFmt, int( ext0.x ), int( ext0.y ),
					levels, isCube, mips.data(), mips.size(), fi.useSwz ? fi.swz : nullptr, !isCube, why );
				if ( handle != 0u && isCube ) {
					const bool fmtSrgb = ( fi.vkFmt == kVkFmtBc1RgbSrgb || fi.vkFmt == kVkFmtBc1RgbaSrgb
						|| fi.vkFmt == kVkFmtBc2Srgb || fi.vkFmt == kVkFmtBc3Srgb || fi.vkFmt == kVkFmtBc7Srgb
						|| fi.vkFmt == kVkFmtR8G8B8A8Srgb || fi.vkFmt == kVkFmtB8G8R8A8Srgb );
					directTexSrgbCache().insert( handle, fmtSrgb );
				}
				if ( dump && handle == 0u )
					std::fprintf( stderr, "  [tex] UPLOAD FAIL '%s': %s\n", qPrintable( rawPath ), why.c_str() );
			} else {
				// Fallback CPU-convert legacy Bethesda uncompressed DDS formats to RGBA8_UNORM
				std::vector<std::vector<std::uint8_t>> convBufs;
				std::vector<WwVkPresent::DirectTexMip> mips;
				convBufs.reserve( std::size_t( faces ) * std::size_t( levels ) );
				mips.reserve( std::size_t( faces ) * std::size_t( levels ) );
				bool okConv = true;
				for ( int f = 0; f < faces && okConv; f++ ) {
					for ( int l = 0; l < levels && okConv; l++ ) {
						const auto e = tex.extent( std::size_t( l ) );
						const int mw = std::max( 1, int( e.x ) );
						const int mh = std::max( 1, int( e.y ) );
						std::vector<std::uint8_t> buf;
						if ( !convertUncompressedDdsMipToRgba8( tex.format(), tex.data( 0, std::size_t( f ), std::size_t( l ) ), mw, mh, buf ) ) {
							okConv = false;
							break;
						}
						convBufs.push_back( std::move( buf ) );
						mips.push_back( WwVkPresent::DirectTexMip{ convBufs.back().data(), convBufs.back().size(), mw, mh } );
					}
				}
				if ( okConv && !mips.empty() ) {
					handle = WwVkPresent::directTexUpload( texHash, kVkFmtR8G8B8A8Unorm, int( ext0.x ), int( ext0.y ),
						levels, isCube, mips.data(), mips.size(), nullptr, !isCube, why );
				}
			}
		} else if ( dump ) {
			std::fprintf( stderr, "  [tex] gli::load_dds EMPTY '%s' raw=%d\n", qPrintable( rawPath ), int( raw.size() ) );
		}
	} else if ( dump ) {
		std::fprintf( stderr, "  [tex] non-DDS '%s' raw=%d\n", qPrintable( rawPath ), int( raw.size() ) );
	}

	if ( handle == 0u && !expectCube ) {
		QImage img = QImage::fromData( raw );
		if ( !img.isNull() ) {
			img = img.convertToFormat( QImage::Format_RGBA8888 );
			WwVkPresent::DirectTexMip m{ img.constBits(), std::size_t( img.sizeInBytes() ), img.width(), img.height() };
			handle = WwVkPresent::directTexUpload( texHash, kVkFmtR8G8B8A8Unorm, m.w, m.h, 1, false,
				&m, 1, nullptr, true, why );
		}
	}

	cache.insert( cacheKey, handle );
	if ( handle != 0u )
		PassTime::cacheCounts().texMade++;
	return handle;
}

QString defaultCubePathFor( unsigned short bsVersion )
{
	if ( bsVersion >= 130u )
		return QStringLiteral( "textures/shared/cubemaps/mipblur_defaultoutside1.dds" );
	return QStringLiteral( "textures/cubemaps/ore_iron_e.dds" );
}

struct DirectTwinLayout
{
	bool valid = false;
	std::vector<WwVkPresent::DirectUniformMember> psMembers;
	std::uint32_t psBytes = 0;
	std::vector<WwVkPresent::DirectUniformMember> vsMembers;
	std::uint32_t vsBytes = 0;
	std::unordered_map<std::string, std::size_t> psIndex;
	std::unordered_map<std::string, std::size_t> vsIndex;
};

const DirectTwinLayout & directLayoutForTwin( int twin )
{
	static std::unordered_map<int, DirectTwinLayout> cache;
	auto it = cache.find( twin );
	if ( it != cache.end() )
		return it->second;
	DirectTwinLayout lay;
	if ( WwVkPresent::directLooseLayout( twin, lay.psMembers, lay.psBytes, &lay.vsMembers, &lay.vsBytes ) ) {
		lay.valid = true;
		for ( std::size_t i = 0; i < lay.psMembers.size(); i++ )
			lay.psIndex.emplace( lay.psMembers[i].name, i );
		for ( std::size_t i = 0; i < lay.vsMembers.size(); i++ )
			lay.vsIndex.emplace( lay.vsMembers[i].name, i );
	}
	return cache.emplace( twin, std::move( lay ) ).first->second;
}

struct LoosePacker
{
	const std::vector<WwVkPresent::DirectUniformMember> & members;
	const std::unordered_map<std::string, std::size_t> & index;
	std::vector<std::uint8_t> buf;

	LoosePacker( const std::vector<WwVkPresent::DirectUniformMember> & m,
		const std::unordered_map<std::string, std::size_t> & ix, std::uint32_t totalBytes )
		: members( m ), index( ix ), buf( std::size_t( totalBytes ), std::uint8_t( 0 ) )
	{
	}

	const WwVkPresent::DirectUniformMember * find( const char * name ) const
	{
		auto it = index.find( name );
		return it == index.end() ? nullptr : &members[it->second];
	}

	void setFloat( const char * name, float v )
	{
		if ( const auto * m = find( name ); m && m->offset + 4u <= buf.size() )
			std::memcpy( buf.data() + m->offset, &v, 4u );
	}

	void setInt( const char * name, std::int32_t v )
	{
		if ( const auto * m = find( name ); m && m->offset + 4u <= buf.size() )
			std::memcpy( buf.data() + m->offset, &v, 4u );
	}

	void setBool( const char * name, bool v ) { setInt( name, v ? 1 : 0 ); }

	void setVec2( const char * name, float x, float y )
	{
		if ( const auto * m = find( name ); m && m->offset + 8u <= buf.size() ) {
			const float v[2] = { x, y };
			std::memcpy( buf.data() + m->offset, v, 8u );
		}
	}

	void setVec3( const char * name, float x, float y, float z )
	{
		if ( const auto * m = find( name ); m && m->offset + 12u <= buf.size() ) {
			const float v[3] = { x, y, z };
			std::memcpy( buf.data() + m->offset, v, 12u );
		}
	}

	void setVec4( const char * name, float x, float y, float z, float w )
	{
		if ( const auto * m = find( name ); m && m->offset + 16u <= buf.size() ) {
			const float v[4] = { x, y, z, w };
			std::memcpy( buf.data() + m->offset, v, 16u );
		}
	}

	void setUVec4( const char * name, std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t w )
	{
		if ( const auto * m = find( name ); m && m->offset + 16u <= buf.size() ) {
			const std::uint32_t v[4] = { x, y, z, w };
			std::memcpy( buf.data() + m->offset, v, 16u );
		}
	}

	void setVec3Arr( const char * name, int idx, float x, float y, float z )
	{
		const auto * m = find( name );
		if ( !m )
			return;
		const std::uint32_t elemStride = m->stride >= 12u ? m->stride : 16u;
		const std::uint32_t off = m->offset + std::uint32_t( idx ) * elemStride;
		if ( off + 12u <= buf.size() ) {
			const float v[3] = { x, y, z };
			std::memcpy( buf.data() + off, v, 12u );
		}
	}

	void setVec4Arr( const char * name, int idx, float x, float y, float z, float w )
	{
		const auto * m = find( name );
		if ( !m )
			return;
		const std::uint32_t elemStride = m->stride >= 16u ? m->stride : 16u;
		const std::uint32_t off = m->offset + std::uint32_t( idx ) * elemStride;
		if ( off + 16u <= buf.size() ) {
			const float v[4] = { x, y, z, w };
			std::memcpy( buf.data() + off, v, 16u );
		}
	}

	void setMat3( const char * name, const Matrix & mat )
	{
		const auto * m = find( name );
		if ( !m )
			return;
		const std::uint32_t colStride = m->matStride >= 12u ? m->matStride : 16u;
		const float * d = mat.data();
		for ( std::uint32_t c = 0; c < 3u; c++ ) {
			const std::uint32_t off = m->offset + c * colStride;
			if ( off + 12u <= buf.size() )
				std::memcpy( buf.data() + off, d + c * 3u, 12u );
		}
	}

	void setMat4( const char * name, const Matrix4 & mat )
	{
		const auto * m = find( name );
		if ( !m )
			return;
		const std::uint32_t colStride = m->matStride >= 16u ? m->matStride : 16u;
		const float * d = mat.data();
		for ( std::uint32_t c = 0; c < 4u; c++ ) {
			const std::uint32_t off = m->offset + c * colStride;
			if ( off + 16u <= buf.size() )
				std::memcpy( buf.data() + off, d + c * 4u, 16u );
		}
	}
};

inline float srgbToLinearScalar( float c )
{
	return c <= 0.04045f ? ( c / 12.92f ) : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
}

// Compute alpha/blend/depth/decal/X-ray state for a Shape (1:1 with renderer.cpp)
struct DirectAlphaState
{
	bool blendOn = false;
	std::uint32_t srcColor = 6u;
	std::uint32_t dstColor = 7u;
	std::uint32_t srcAlpha = 1u;
	std::uint32_t dstAlpha = 7u;
	bool useBlendConst = false;
	float blendConst[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	bool depthTest = true;
	bool depthWrite = true;
	std::uint32_t depthFunc = 6u;
	bool depthBias = false;
	bool twoSided = false;
	int alphaFlags = 0;
	float alphaThreshold = 0.0f;
};

DirectAlphaState resolveShapeAlphaState( const Scene * scene, const Shape * sh, int twin )
{
	DirectAlphaState st;
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	const Material * mat = ( sp && sp->getMaterial() && sp->getMaterial()->isValid() ) ? sp->getMaterial() : nullptr;
	const AlphaProperty * ap = sh->findProperty<AlphaProperty>();
	const ZBufferProperty * zb = sh->findProperty<ZBufferProperty>();

	st.twoSided = sh->wwDoubleSided() || ( mat && mat->isTwoSided() ) || ( sp && sp->isDoubleSided );
	st.depthTest = sp ? sp->depthTest : true;
	st.depthWrite = sp ? sp->depthWrite : true;
	st.depthBias = sh->wwSurfaceDecal() || ( mat && mat->hasDecal() );

	if ( zb ) {
		st.depthTest = zb->test();
		st.depthWrite = zb->mask();
		st.depthFunc = glDepthToVk( zb->depthFunction() );
	}

	const bool allowBlend = !scene || scene->hasOption( Scene::DoBlending );

	/* Wave 317h (bungo's Sanctuary wedge): a blended-ground layer takes the cell build's AlphaProperty (additive
	 * SRC_ALPHA, ONE) on the .pbrm route too. A landscape .pbrm (Vanilla PBR, BNS PBR, True Grass PBR) is
	 * composed opaque, so its composition drew every LTEX layer as a solid depth-writing quad scaled by its share:
	 * quad-sized dark blocks, raised slabs and the black wedge. WW_PBRM_LANDBLEND_RED=pbrm is the old state. */
	static const bool landBlendRed = qEnvironmentVariable( "WW_PBRM_LANDBLEND_RED" ) == QLatin1String( "pbrm" );
	const bool landSplatShape = !landBlendRed && scene && wwCellLandIs( scene->nifModel, sh->id() );

	// 1. PBRM composition rules
	if ( sp && twin == 4 && !landSplatShape ) {
		const PbrmMaterial & m = sp->pbrm;
		st.twoSided = st.twoSided || m.twoSided;
		st.depthWrite = m.depthWrite;
		if ( allowBlend ) {
			switch ( m.composition ) {
			case 2: // Alpha Blend
			case 6: // Physical Transmission
			case 7: // Water
				st.blendOn = true;
				st.srcColor = 6u; st.dstColor = 7u; st.srcAlpha = 1u; st.dstAlpha = 7u;
				st.depthWrite = false;
				break;
			case 3: // Premultiplied
				st.blendOn = true;
				st.srcColor = 1u; st.dstColor = 7u; st.srcAlpha = 1u; st.dstAlpha = 7u;
				st.depthWrite = false;
				break;
			case 4: // Additive
				st.blendOn = true;
				st.srcColor = 6u; st.dstColor = 1u; st.srcAlpha = 1u; st.dstAlpha = 1u;
				st.depthWrite = false;
				break;
			case 5: // Multiply
				st.blendOn = true;
				st.srcColor = 4u; st.dstColor = 0u; st.srcAlpha = 4u; st.dstAlpha = 0u;
				st.depthWrite = false;
				break;
			default:
				break;
			}
		}
	} else {
		// 2. .bgsm / .bgem Material override precedence over NiAlphaProperty
		// ALLON2 (renderer.cpp:3240): blended landscape splat layers take the cell build's AlphaProperty, never mat!
		const bool landSplatPass = scene && wwCellLandIs( scene->nifModel, sh->id() );
		if ( !landSplatPass && mat ) {
			const quint32 f = mat->commonShaderFlags1();
			st.depthWrite = ( f & 0x0010U ) != 0;
			st.depthTest = ( f & 0x0020U ) != 0;
			if ( mat->hasAlphaBlend() && allowBlend ) {
				st.blendOn = true;
				st.srcColor = nifBlendToVk( mat->alphaSourceBlend() );
				st.dstColor = nifBlendToVk( mat->alphaDestinationBlend() );
				st.srcAlpha = 1u;
				st.dstAlpha = st.dstColor;
				st.alphaFlags |= 8;
				st.depthWrite = false;
			}
			if ( mat->hasAlphaTest() && allowBlend ) {
				st.alphaFlags |= 4; // GL_GREATER
				st.alphaThreshold = float( mat->alphaTestThreshold() ) / 255.0f;
				if ( const int treeDial = wwLodlTreeDial( mat ) )
					st.alphaThreshold = float( treeDial ) / 255.0f;
			}
		} else if ( ap ) {
			if ( ap->hasAlphaBlend() && allowBlend ) {
				st.blendOn = true;
				st.srcColor = glBlendToVk( ap->alphaSourceFactor() );
				st.dstColor = glBlendToVk( ap->alphaDestFactor() );
				st.srcAlpha = 1u;
				st.dstAlpha = st.dstColor;
				st.alphaFlags |= 8;
				st.depthWrite = false;
			}
			if ( ap->hasAlphaTest() && allowBlend && ap->alphaTestFunc() >= 0 ) {
				st.alphaFlags |= ap->alphaTestFunc();
				st.alphaThreshold = float( ap->alphaThreshold );
			}
		}
		if ( !st.blendOn && allowBlend && sh->wwBlendedAsDrawn() ) {
			st.blendOn = true;
			st.srcColor = 6u; st.dstColor = 7u; st.srcAlpha = 1u; st.dstAlpha = 7u;
			st.alphaFlags |= 8;
			st.depthWrite = false;
		}
	}

	// X-Ray / Ghosted mode (CONSTANT_ALPHA = 12, ONE_MINUS_CONSTANT_ALPHA = 13)
	if ( ( scene && sh->wwSceneXRay() ) || sh->isGhosted() ) {	// Wave 317o: X-ray never reaches the far field
		st.blendOn = true;
		st.srcColor = 12u;
		st.dstColor = 13u;
		st.srcAlpha = 12u;
		st.dstAlpha = 13u;
		st.useBlendConst = true;
		st.blendConst[0] = st.blendConst[1] = st.blendConst[2] = 1.0f;
		st.blendConst[3] = 0.45f;
		st.depthWrite = false;
	}

	return st;
}

std::uint64_t uploadShapeMesh( const Shape * sh, bool forceTransient, std::string & why )
{
	const std::size_t nv = std::size_t( sh->verts.size() );
	const bool useIdx32 = !sh->indices32.isEmpty();
	const std::size_t ni = useIdx32 ? std::size_t( sh->indices32.size() ) : ( std::size_t( sh->triangles.size() ) * 3u );
	if ( nv == 0 || ni == 0 )
		return 0u;

	const float * attrs[16] = {};
	sh->wwVertexAttrs( attrs );

	// True GPU bone skinning: upload static bind-pose vertices + boneWeights0/1 into DEVICE_LOCAL VRAM
	// and pass sh->wwBoneTransforms() via skinningUniforms (b1) per frame!
	WwVkPresent::DirectMeshDesc desc;
	desc.verts = attrs[0];
	desc.colors = attrs[1];
	desc.norms = attrs[2];
	desc.tangents = attrs[3];
	desc.bitangents = attrs[4];
	desc.boneWeights = attrs[5];
	desc.boneIdx = attrs[6];
	desc.uv0 = attrs[7];
	desc.uv1 = attrs[8];
	desc.vertCount = nv;
	if ( useIdx32 ) {
		desc.indices32 = reinterpret_cast<const std::uint32_t *>( sh->indices32.constData() );
	} else {
		desc.indices = reinterpret_cast<const std::uint16_t *>( sh->triangles.constData() );
	}
	desc.indexCount = ni;

	if ( forceTransient )
		return WwVkPresent::directMeshTransient( desc, why );

	std::uint64_t h = fnv1a64( &sh, sizeof( sh ) );
	const std::uint64_t gen = sh->wwDataGen;
	h = fnv1a64( &gen, sizeof( gen ), h );
	h = fnv1a64( &nv, sizeof( nv ), h );
	h = fnv1a64( &ni, sizeof( ni ), h );
	h = fnv1a64( &sh->verts.first(), sizeof( Vector3 ), h );
	h = fnv1a64( &sh->verts.last(), sizeof( Vector3 ), h );
	if ( nv > 2 )
		h = fnv1a64( &sh->verts[int( nv / 2 )], sizeof( Vector3 ), h );
	if ( nv > 4 ) {
		h = fnv1a64( &sh->verts[int( nv / 4 )], sizeof( Vector3 ), h );
		h = fnv1a64( &sh->verts[int( ( nv * 3 ) / 4 )], sizeof( Vector3 ), h );
	}
	h &= ~( 1ULL << 63 );
	if ( !h )
		h = 1ULL;
	auto & mcache = directMeshHandleCache();
	if ( mcache.find( h ) != mcache.end() )
		return h;
	const std::uint64_t uploaded = WwVkPresent::directMeshUpload( h, desc, why );
	if ( uploaded != 0u ) {
		mcache.insert( uploaded );
		PassTime::cacheCounts().made++;
	}
	return uploaded;
}

int pickDirectTwin( const Shape * sh )
{
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	if ( !sp )
		return 15;
	if ( sp->pbrmValid && pbrmMode() != PbrmModeLegacy )
		return 4;
	if ( dynamic_cast<const BSEffectShaderProperty *>( sp ) != nullptr )
		return 16;
	if ( const auto * lsp = sh->wwLightingShader() ) {
		if ( lsp->bsVersion >= 155u )
			return 12;
		if ( lsp->bsVersion >= 130u )
			return 11;
		if ( lsp->bsVersion >= 83u )
			return 13;
	}
	return 15;
}

FloatVector4 computeVertexColorOverride( const Scene * scene, const Shape * sh, const BSShaderLightingProperty * sp, int twin )
{
	const auto * lsp = dynamic_cast<const BSLightingShaderProperty *>( sp );
	const unsigned short nifVersion = sp ? sp->bsVersion : 0u;
	// CRITICAL (bsshape.cpp:142 & renderer.cpp:3140,3649): BSShape::updateData pre-fills colors with opaque black
	// (0,0,0,1) even when hasVertexColors == false! MUST check sh->wwHasVertexColors(), never colors.size() alone.
	const bool hasVc = sh->wwHasVertexColors() && !sh->colors.isEmpty() && sh->colors.size() >= sh->verts.size();
	// Q14 (renderer.cpp:2462): PBRM gates vertex colors on SLSF2_Vertex_Colors
	if ( twin == 4 ) {
		const bool pbrmVc = hasVc && ( !scene || scene->hasOption( Scene::DoVertexColors ) )
			&& sp && const_cast<BSShaderLightingProperty *>( sp )->hasSF2( ShaderFlags::SLSF2_Vertex_Colors );
		if ( scene && scene->hasVisMode( Scene::VisVertexColors ) )
			return hasVc ? FloatVector4( 0.0f ) : FloatVector4( 1.0f );
		return pbrmVc ? FloatVector4( 0.0f ) : FloatVector4( 1.0f );
	}
	bool doVCs = hasVc && ( !scene || scene->hasOption( Scene::DoVertexColors ) );
	if ( nifVersion < 130u && sp && !const_cast<BSShaderLightingProperty *>( sp )->hasSF2( ShaderFlags::SLSF2_Vertex_Colors ) )
		doVCs = false;

	FloatVector4 c( 0.0f );
	if ( !doVCs ) {
		c = FloatVector4( 1.0f );
		if ( nifVersion < 130u && !sh->wwHasVertexColors() && lsp && lsp->hasVertexColors
			&& ( !scene || scene->hasOption( Scene::DoVertexColors ) ) )
		{
			c.blendValues( FloatVector4( 1.0e-15f ), 0x07 );
		}
	} else if ( ( scene && !scene->hasOption( Scene::DoVertexAlpha ) ) || sh->wwTreeAnim()
		|| ( nifVersion < 130u && lsp && !const_cast<BSLightingShaderProperty *>( lsp )->hasSF1( ShaderFlags::SLSF1_Vertex_Alpha ) ) )
	{
		c[3] = 1.0f;
	}
	if ( scene && scene->hasVisMode( Scene::VisVertexColors ) )
		c = hasVc ? FloatVector4( 0.0f ) : FloatVector4( 1.0f );
	else if ( lsp && lsp->greyscaleColor && scene && !scene->hasOption( Scene::DoMaterialTint ) )
		c[0] = 1.0f;
	return c;
}

void emitDirectShape( const Scene * scene, const Shape * sh,
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, const DirectAlphaState & ast, int twin, std::string & why )
{
	const std::uint64_t meshHandle = uploadShapeMesh( sh, false, why );
	if ( meshHandle == 0u )
		return;

	const DirectTwinLayout & lay = directLayoutForTwin( twin );
	if ( !lay.valid )
		return;

	LoosePacker vsPack( lay.vsMembers, lay.vsIndex, lay.vsBytes );
	LoosePacker psPack( lay.psMembers, lay.psIndex, lay.psBytes );

	const Transform mvTrans = sh->viewTrans();
	vsPack.setMat4( "modelViewMatrix", mvTrans.toMatrix4() );
	vsPack.setMat3( "normalMatrix", mvTrans.rotation );
	psPack.setMat3( "normalMatrix", mvTrans.rotation ); // fo4_default_ps reads normalMatrix for _msn model-space normals

	// True GPU bone skinning palette (256 x 3x4 row-major = 12,288 bytes, padded with identity)
	std::vector<FloatVector4> bonePalette;
	if ( sh->wwGpuSkinned() ) {
		const auto & src = sh->wwBoneTransforms();
		bonePalette.resize( 256u * 3u, FloatVector4( 0.0f ) );
		for ( std::size_t bi = 0; bi < 256u; bi++ ) {
			bonePalette[bi * 3u + 0u] = FloatVector4( 1.0f, 0.0f, 0.0f, 0.0f );
			bonePalette[bi * 3u + 1u] = FloatVector4( 0.0f, 1.0f, 0.0f, 0.0f );
			bonePalette[bi * 3u + 2u] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
		}
		const std::size_t copyVecs = std::min<std::size_t>( src.size(), 256u * 3u );
		if ( copyVecs > 0 )
			std::memcpy( bonePalette.data(), src.data(), copyVecs * sizeof( FloatVector4 ) );
	}

	WwVkPresent::DirectDraw d;
	d.twin = twin;
	d.meshHandle = meshHandle;
	d.firstIndex = 0u;
	d.indexCount = !sh->indices32.isEmpty() ? std::uint32_t( sh->indices32.size() ) : ( std::uint32_t( sh->triangles.size() ) * 3u );
	d.globalUbo = &globalUbo;
	d.globalBytes = sizeof( globalUbo );
	if ( !bonePalette.empty() ) {
		d.boneUbo = bonePalette.data();
		d.boneBytes = bonePalette.size() * sizeof( FloatVector4 );
	}
	d.twoSided = ast.twoSided;
	d.depthTest = ast.depthTest;
	d.depthWrite = ast.depthWrite;
	d.depthFunc = ast.depthFunc;
	d.depthBias = ast.depthBias;
	d.blendOn = ast.blendOn;
	d.srcColor = ast.srcColor;
	d.dstColor = ast.dstColor;
	d.srcAlpha = ast.srcAlpha;
	d.dstAlpha = ast.dstAlpha;
	d.useBlendConst = ast.useBlendConst;
	std::memcpy( d.blendConst, ast.blendConst, sizeof( d.blendConst ) );
	d.wireframe = false;

	const NifModel * nif = scene->nifModel;
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	const std::uint8_t defClamp = sp ? clampModeByte( sp->clampMode ) : 3u;

	auto addTex = [&]( const char * name, const QString & path, std::uint8_t clamp, bool cube = false ) -> bool {
		const std::uint64_t h = directTexForPath( nif, path, cube );
		if ( h != 0u ) {
			d.textures.push_back( WwVkPresent::DirectTexBind{ name, h, clamp } );
			return true;
		}
		return false;
	};

	const FloatVector4 vco = computeVertexColorOverride( scene, sh, sp, twin );
	vsPack.setVec4( "vertexColorOverride", vco[0], vco[1], vco[2], vco[3] );
	psPack.setVec4( "vertexColorOverride", vco[0], vco[1], vco[2], vco[3] );
	psPack.setInt( "alphaFlags", ast.alphaFlags );
	psPack.setFloat( "alphaThreshold", ast.alphaThreshold );
	psPack.setBool( "doubleSided", ast.twoSided );

	const bool doLight = !scene || scene->hasOption( Scene::DoLighting );
	const bool doSpec = !scene || scene->hasOption( Scene::DoSpecular );
	const bool doGlow = !scene || scene->hasOption( Scene::DoGlow );

	const bool forceWhiteDiff = scene && ( !scene->hasOption( Scene::DoDiffuse )
		|| ( scene->hasOption( Scene::DoLighting )
			&& ( scene->hasVisMode( Scene::VisNormalsOnly ) || scene->hasVisMode( Scene::VisVertexColors ) ) ) );

	if ( sp && twin == 4 ) {
		const PbrmMaterial & m = sp->pbrm;
		if ( m.isV7 ) {
			// Wave 279: Bind canonical v7 textures[0..5] directly onto the 6 PBRM texture slots
			static const char * const kV7SlotNames[6] = {
				"BaseMap", "NormalMap", "RmaosMap", "EmissiveMap", "SpecColorMap", "TintMaskMap"
			};
			for ( int ti = 0; ti < PbrmMaterial::kV7MaxTextures; ti++ ) {
				if ( ti < m.v7TextureCount && m.v7Textures[ti].enabled && !m.v7Textures[ti].lookupPath.isEmpty() ) {
					if ( forceWhiteDiff && ( ( m.v7Routing0[1] & 0xFFu ) != 0xFFu ) && int( m.v7Routing0[1] & 15u ) == ti )
						addTex( kV7SlotNames[ti], QStringLiteral( "#FFFFFFFF" ), defClamp );
					else
						addTex( kV7SlotNames[ti], m.v7Textures[ti].lookupPath, defClamp );
				}
			}
		} else {
			if ( forceWhiteDiff )
				addTex( "BaseMap", QStringLiteral( "#FFFFFFFF" ), defClamp );
			else if ( m.baseColor.enabled && !m.baseColor.lookupPath.isEmpty() )
				addTex( "BaseMap", m.baseColor.lookupPath, defClamp );
			if ( m.normal.enabled && !m.normal.lookupPath.isEmpty() )
				addTex( "NormalMap", m.normal.lookupPath, defClamp );
			if ( m.rmaos.enabled && !m.rmaos.lookupPath.isEmpty() )
				addTex( "RmaosMap", m.rmaos.lookupPath, defClamp );
			if ( m.emissive.enabled && !m.emissive.lookupPath.isEmpty() )
				addTex( "EmissiveMap", m.emissive.lookupPath, defClamp );
			if ( m.specularColor.enabled && !m.specularColor.lookupPath.isEmpty() )
				addTex( "SpecColorMap", m.specularColor.lookupPath, defClamp );
			if ( m.tintMask.enabled && !m.tintMask.lookupPath.isEmpty() )
				addTex( "TintMaskMap", m.tintMask.lookupPath, defClamp );
		}
		const bool hasSkyVis = m.hlodSkyVis.enabled && m.hlodSkyVis.pathValid && !m.hlodSkyVis.lookupPath.isEmpty()
			&& addTex( "HlodSkyVisMap", m.hlodSkyVis.lookupPath, defClamp );

		QString cubePath = sp->fileName( 4 );
		if ( cubePath.isEmpty() )
			cubePath = defaultCubePathFor( sp->bsVersion );
		const bool hasCube = addTex( "CubeMap", cubePath, 0u, true );

		const int sceneMode = wwSceneMode();
		bool hasStudio = ( sceneMode == WwSceneStudio || sceneMode == WwSceneLookdev );
		if ( hasStudio ) {
			const QString studioPath = wwStudioCubePath();
			hasStudio = !studioPath.isEmpty() && addTex( "StudioCube", studioPath, 0u, true );
			if ( hasStudio )
				addTex( "IrradianceMap", studioPath, 0u, true );
		}

		psPack.setInt( "pbrFeatures", std::int32_t( m.features ) );
		psPack.setInt( "pbrV7Swizzle", std::int32_t( m.v7Swizzle ) );
		psPack.setUVec4( "pbrV7Routing0", m.v7Routing0[0], m.v7Routing0[1], m.v7Routing0[2], m.v7Routing0[3] );
		psPack.setUVec4( "pbrV7Routing1", m.v7Routing1[0], m.v7Routing1[1], m.v7Routing1[2], m.v7Routing1[3] );
		psPack.setVec4( "pbrCoatParams", m.coatWeight, m.coatRoughness, m.coatIor, m.coatDarkening );
		psPack.setVec3( "pbrCoatColor", srgbToLinearScalar( m.coatColor[0] ),
			srgbToLinearScalar( m.coatColor[1] ), srgbToLinearScalar( m.coatColor[2] ) );
		psPack.setFloat( "pbrBaseWeight", m.baseWeight );
		psPack.setVec4( "pbrFuzzParams", srgbToLinearScalar( m.fuzzColor[0] ),
			srgbToLinearScalar( m.fuzzColor[1] ), srgbToLinearScalar( m.fuzzColor[2] ), m.fuzzWeight );
		psPack.setFloat( "pbrFuzzRoughness", m.fuzzRoughness );
		psPack.setBool( "pbrSpecV6", true );
		psPack.setFloat( "pbrSpecWeight", m.specularWeight );
		psPack.setFloat( "pbrF0", std::min( pbrmIorF0( m.specularIor ), 1.0f ) );
		psPack.setVec3( "pbrSpecTint", srgbToLinearScalar( m.specularTint[0] ),
			srgbToLinearScalar( m.specularTint[1] ), srgbToLinearScalar( m.specularTint[2] ) );
		psPack.setFloat( "pbrIorMax", m.specularIorMax );
		psPack.setFloat( "pbrDiffuseRoughness", m.diffuseRoughness );
		const float bcR = ( m.isV7 ? srgbToLinearScalar( m.baseColorTint[0] ) : 1.0f ) * ( ( m.isV7 && !m.overrideColor ) ? 1.0f : srgbToLinearScalar( m.baseColorRGB[0] ) );
		const float bcG = ( m.isV7 ? srgbToLinearScalar( m.baseColorTint[1] ) : 1.0f ) * ( ( m.isV7 && !m.overrideColor ) ? 1.0f : srgbToLinearScalar( m.baseColorRGB[1] ) );
		const float bcB = ( m.isV7 ? srgbToLinearScalar( m.baseColorTint[2] ) : 1.0f ) * ( ( m.isV7 && !m.overrideColor ) ? 1.0f : srgbToLinearScalar( m.baseColorRGB[2] ) );
		psPack.setVec3( "pbrBaseColor", m.isV7 ? bcR : m.baseColorRGB[0], m.isV7 ? bcG : m.baseColorRGB[1], m.isV7 ? bcB : m.baseColorRGB[2] );
		psPack.setFloat( "pbrOpacity", m.opacity );
		psPack.setFloat( "pbrRoughness", m.roughness );
		psPack.setFloat( "pbrMetallic", m.metallic );
		psPack.setFloat( "pbrAo", m.ao );
		psPack.setFloat( "pbrNormalStrength", m.normalStrength );
		psPack.setBool( "hasHlodBentNormalBA", m.hlodBentNormalInNormalBA );
		psPack.setBool( "hasHlodSkyVisMap", hasSkyVis );
		psPack.setVec3( "pbrEmissiveColor", m.emissiveRGB[0], m.emissiveRGB[1], m.emissiveRGB[2] );
		psPack.setFloat( "pbrEmissiveIntensity", m.emissiveIntensity );
		psPack.setFloat( "pbrEmissiveMask", m.emissiveMask );
		psPack.setBool( "pbrEmissiveMapColor", !m.overrideEmissiveColor );
		psPack.setBool( "pbrEmissiveMapMask", !m.overrideEmissiveMask );
		int useTex = 0;
		for ( int c = 0; c < 4; c++ )
			useTex |= ( m.tintUseTexture[c] ? ( 1 << c ) : 0 );
		psPack.setBool( "pbrTintEnabled", m.tintEnabled );
		psPack.setInt( "pbrTintUseTex", m.tintEnabled ? useTex : 0 );
		psPack.setVec4( "pbrTintMasks", m.tintMaskConst[0], m.tintMaskConst[1], m.tintMaskConst[2], m.tintMaskConst[3] );
		for ( int c = 0; c < 4; c++ )
			psPack.setVec3Arr( "pbrTintColors", c, m.tintColor[c][0], m.tintColor[c][1], m.tintColor[c][2] );
		psPack.setInt( "pbrTintMode", m.tintOverlap );
		psPack.setInt( "pbrComposition", std::clamp( m.composition, 0, 7 ) );
		psPack.setFloat( "pbrGlobalOpacity", m.globalOpacity );
		psPack.setFloat( "pbrAlphaThreshold", m.alphaThreshold );
		psPack.setBool( "pbrAlphaConst", m.alphaSourceConstant );
		psPack.setInt( "r4Red", wwR4RedBits() );
		// SRGBTAG1: 2D textures uploaded as raw UNORM, so shader decodes sRGB cleanly
		psPack.setBool( "baseIsSrgbTex", false );
		psPack.setBool( "emissiveIsSrgbTex", false );
		psPack.setBool( "specIsSrgbTex", false );
		psPack.setInt( "sceneMode", sceneMode );
		psPack.setBool( "hasStudioCube", hasStudio );
		psPack.setFloat( "sceneExposure", wwSceneExposureScale() );
		psPack.setInt( "viewTransform", wwSceneViewTransform() );
		psPack.setFloat( "studioProbe", wwStudioProbe() );
		psPack.setFloat( "studioSun", wwStudioSunScale() );
		psPack.setInt( "r3Term", wwR3Term() );
		psPack.setInt( "r3Red", wwR3RedBits() );
		psPack.setBool( "hasCubeMap", hasCube && ( !scene || ( scene->hasOption( Scene::DoCubeMapping ) && scene->hasOption( Scene::DoLighting ) ) ) && ( sh->wwLightingShader() && sh->wwLightingShader()->hasEnvironmentMap ) );
		psPack.setFloat( "envReflection", sp->environmentReflection );
		psPack.setVec2( "uvScale", sp->uvScale.x, sp->uvScale.y );
		psPack.setVec2( "uvOffset", sp->uvOffset.x, sp->uvOffset.y );
		const auto * lsp = sh->wwLightingShader();
		const bool doNormal = doLight && ( !scene || scene->hasOption( Scene::DoNormalMap ) );
		psPack.setBool( "hasModelSpaceNormals", doNormal && lsp
			&& const_cast<BSLightingShaderProperty *>( lsp )->hasSF1( ShaderFlags::SLSF1_Model_Space_Normals ) );
		psPack.setFloat( "alpha", lsp ? lsp->alpha : 1.0f );
		psPack.setFloat( "wwSplitX", g_wwVkSplitX );
		psPack.setInt( "wwFlatChannel", g_wwVkFlatChannel );
	} else if ( const auto * lsp = sh->wwLightingShader() ) {
		auto * lspMut = const_cast<BSLightingShaderProperty *>( lsp );
		addTex( "BaseMap", forceWhiteDiff ? QStringLiteral( "#FFFFFFFF" ) : lsp->fileName( 0 ), defClamp );
		addTex( "NormalMap", lsp->fileName( 1 ), defClamp );
		if ( lsp->hasGlowMap )
			addTex( "GlowMap", lsp->fileName( 2 ), defClamp );
		if ( lsp->bsVersion >= 155u )
			addTex( "LightMask", lsp->fileName( 2 ), defClamp );
		if ( lsp->greyscaleColor )
			addTex( "GreyscaleMap", lsp->fileName( 3 ), 0u );
		if ( lsp->hasDetailMask )
			addTex( "DetailMask", lsp->fileName( 3 ), defClamp );
		if ( lsp->hasHeightMap )
			addTex( "HeightMap", lsp->fileName( 3 ), defClamp );
		QString cubePath = lsp->fileName( 4 );
		if ( cubePath.isEmpty() && ( lsp->hasEnvironmentMap || lsp->bsVersion >= 130u ) )
			cubePath = defaultCubePathFor( lsp->bsVersion );
		const bool hasCube = !cubePath.isEmpty() && addTex( "CubeMap", cubePath, 0u, true );
		const bool hasEnvMask = lsp->useEnvironmentMask && addTex( "EnvironmentMap", lsp->fileName( 5 ), defClamp );
		if ( lsp->hasTintMask )
			addTex( "TintMask", lsp->fileName( 6 ), defClamp );
		if ( lsp->hasMultiLayerParallax )
			addTex( "InnerMap", lsp->fileName( 6 ), defClamp );
		const bool hasSpec = addTex( "SpecularMap", lsp->fileName( 7 ), defClamp );
		if ( lsp->hasBacklight )
			addTex( "BacklightMap", lsp->fileName( 7 ), defClamp );

		const bool useMaterialTint = !scene || scene->hasOption( Scene::DoMaterialTint );
		const bool useDetailTextures = !scene || scene->hasOption( Scene::DoDetailTextures );
		const bool doNormal = doLight && ( !scene || scene->hasOption( Scene::DoNormalMap ) );
		const bool doCube = doLight && ( !scene || scene->hasOption( Scene::DoCubeMapping ) );
		const bool doParallax = !scene || scene->hasOption( Scene::DoParallax );
		const bool doGloss = !scene || scene->hasOption( Scene::DoGloss );

		psPack.setVec2( "uvScale", lsp->uvScale.x, lsp->uvScale.y );
		psPack.setVec2( "uvOffset", lsp->uvOffset.x, lsp->uvOffset.y );
		psPack.setFloat( "wwSplitX", g_wwVkSplitX );
		psPack.setInt( "wwFlatChannel", g_wwVkFlatChannel );
		psPack.setBool( "hasModelSpaceNormals", doNormal && lspMut->hasSF1( ShaderFlags::SLSF1_Model_Space_Normals ) );
		psPack.setBool( "hasGlowMap", lsp->hasGlowMap );
		psPack.setBool( "hasEmit", lsp->hasEmittance );
		psPack.setBool( "hasSoftlight", lsp->hasSoftlight );
		psPack.setBool( "hasBacklight", lsp->hasBacklight );
		psPack.setBool( "hasRimlight", lsp->hasRimlight );
		psPack.setBool( "hasTintColor", lsp->hasTintColor && useMaterialTint );
		psPack.setBool( "hasDetailMask", lsp->hasDetailMask && useDetailTextures );
		psPack.setBool( "hasTintMask", lsp->hasTintMask && useMaterialTint );
		psPack.setBool( "hasCubeMap", hasCube && doCube && ( lsp->hasEnvironmentMap || lsp->bsVersion >= 151u ) );
		psPack.setBool( "hasEnvMask", lsp->useEnvironmentMask );
		psPack.setBool( "hasSpecularMap", lsp->hasSpecularMap );
		psPack.setBool( "hasHeightMap", lsp->hasHeightMap && doParallax );
		psPack.setBool( "greyscaleColor", lsp->greyscaleColor && useMaterialTint );
		psPack.setBool( "useGloss", doGloss );
		psPack.setVec3( "specColor", lsp->specularColor.red(), lsp->specularColor.green(), lsp->specularColor.blue() );
		psPack.setFloat( "specGlossiness", lsp->specularGloss );
		psPack.setFloat( "specStrength", ( doSpec && doLight ) ? lsp->specularStrength : 0.0f );
		psPack.setFloat( "fresnelPower", lsp->fresnelPower );
		psPack.setFloat( "paletteScale", lsp->paletteScale );
		psPack.setFloat( "subsurfaceRolloff", lsp->lightingEffect1 );
		psPack.setFloat( "rimPower", lsp->rimPower );
		psPack.setFloat( "backlightPower", lsp->hasBacklight ? lsp->backlightPower : 0.0f );
		psPack.setFloat( "lightingEffect1", lsp->lightingEffect1 );
		psPack.setFloat( "lightingEffect2", lsp->lightingEffect2 );
		psPack.setVec3( "glowColor", lsp->emissiveColor.red(), lsp->emissiveColor.green(), lsp->emissiveColor.blue() );
		const float effGlow = ( doGlow && doLight && ( lsp->hasEmittance || lsp->bsVersion >= 151u ) ) ? lsp->emissiveMult : 0.0f;
		psPack.setFloat( "glowMult", effGlow );
		if ( lsp->hasTintColor && useMaterialTint )
			psPack.setVec3( "tintColor", lsp->tintColor.red(), lsp->tintColor.green(), lsp->tintColor.blue() );
		psPack.setFloat( "envReflection", lsp->bsVersion < 151u ? lsp->environmentReflection : 1.0f );
		psPack.setFloat( "alpha", lsp->alpha );
		psPack.setBool( "editorBrdf", scene && scene->editorBrdf );
		psPack.setBool( "lodTreeAnim", sh->wwTreeAnim() );
		vsPack.setBool( "lodTreeAnim", sh->wwTreeAnim() );
		const bool doRefr = lsp->hasRefraction && scene && scene->showRefraction && !scene->selecting;
		psPack.setBool( "doRefraction", doRefr );
		if ( doRefr ) {
			psPack.setFloat( "refractionStrength", lsp->refractionStrength );
			d.needsRefractionCopy = true;
		}
		if ( lsp->hasMultiLayerParallax && useDetailTextures ) {
			psPack.setVec2( "innerScale", lsp->innerTextureScale.x, lsp->innerTextureScale.y );
			psPack.setFloat( "innerThickness", lsp->innerThickness );
			psPack.setFloat( "outerRefraction", lsp->outerRefractionStrength );
			psPack.setFloat( "outerReflection", lsp->outerReflectionStrength );
		}
		( void ) hasEnvMask;
		( void ) hasSpec;
	} else if ( const auto * esp = dynamic_cast<const BSEffectShaderProperty *>( sp ) ) {
		const bool hasSrc = esp->hasSourceTexture && addTex( "BaseMap", esp->fileName( 0 ), defClamp );
		const bool hasGs = esp->hasGreyscaleMap && addTex( "GreyscaleMap", esp->fileName( 1 ), 0u );
		QString cubePath = esp->fileName( 2 );
		if ( cubePath.isEmpty() && esp->hasEnvironmentMap )
			cubePath = defaultCubePathFor( esp->bsVersion );
		const bool hasCube = esp->hasEnvironmentMap && !cubePath.isEmpty() && addTex( "CubeMap", cubePath, 0u, true );
		const bool hasNrm = esp->hasNormalMap && addTex( "NormalMap", esp->fileName( 3 ), defClamp );
		const bool hasEnvM = esp->hasEnvironmentMask && addTex( "SpecularMap", esp->fileName( 4 ), defClamp );
		const bool useMaterialTint = !scene || scene->hasOption( Scene::DoMaterialTint );
		const bool doNormal = doLight && ( !scene || scene->hasOption( Scene::DoNormalMap ) );
		const bool doCube = doLight && ( !scene || scene->hasOption( Scene::DoCubeMapping ) );
		const WwFxEnvMask envMaskMode = wwFxEnvMaskRule( std::getenv( "WW_FX_ENVMASK_RED" ) );
		const bool envNormAlpha = wwFxEnvNormalAlphaRule( std::getenv( "WW_FX_NORMALA_RED" ) );
		const float effRefl = ( esp->hasEnvironmentMap && doCube && envMaskMode != WwFxEnvMask::None )
			? esp->environmentReflection : 0.0f;

		psPack.setVec2( "uvScale", esp->uvScale.x, esp->uvScale.y );
		psPack.setVec2( "uvOffset", esp->uvOffset.x, esp->uvOffset.y );
		psPack.setBool( "hasSourceTexture", esp->hasSourceTexture && hasSrc );
		psPack.setBool( "hasGreyscaleMap", esp->hasGreyscaleMap && hasGs );
		psPack.setBool( "hasCubeMap", esp->hasEnvironmentMap && hasCube );
		psPack.setBool( "hasNormalMap", esp->hasNormalMap && doNormal && hasNrm );
		psPack.setBool( "hasEnvMask", esp->hasEnvironmentMask && hasEnvM );
		psPack.setBool( "greyscaleAlpha", esp->greyscaleAlpha );
		psPack.setBool( "greyscaleColor", esp->greyscaleColor && useMaterialTint );
		psPack.setBool( "useFalloff", esp->useFalloff );
		psPack.setBool( "hasRGBFalloff", esp->hasRGBFalloff );
		psPack.setBool( "hasWeaponBlood", esp->hasWeaponBlood );
		psPack.setVec4( "glowColor", esp->emissiveColor.red(), esp->emissiveColor.green(),
			esp->emissiveColor.blue(), esp->emissiveColor.alpha() );
		psPack.setFloat( "glowMult", doGlow ? esp->emissiveMult : 0.0f );
		psPack.setVec4( "falloffParams", esp->falloff.startAngle, esp->falloff.stopAngle,
			esp->falloff.startOpacity, esp->falloff.stopOpacity );
		psPack.setFloat( "falloffDepth", esp->falloff.softDepth );
		psPack.setFloat( "lightingInfluence", esp->lightingInfluence );
		psPack.setFloat( "envReflection", effRefl );
		psPack.setBool( "envMaskR", envMaskMode == WwFxEnvMask::R );
		psPack.setBool( "envNormalAlphaRed", !envNormAlpha );
		psPack.setFloat( "fLumEmittance", esp->lumEmittance );
		psPack.setFloat( "alpha", esp->getAlpha() );
	} else if ( twin == 15 ) {
		// Legacy default.frag: initialize textures[0] safely (textureUnit is 1-based -> 0 = unused)
		if ( const auto * tp = sh->findProperty<TexturingProperty>() ) {
			const QString basePath = tp->fileName( 0 );
			if ( !basePath.isEmpty() && addTex( "textureUnits[0]", basePath, 3u ) ) {
				psPack.setVec2( "textures[0].uvCenter", 0.5f, 0.5f );
				psPack.setVec2( "textures[0].uvScale", 1.0f, 1.0f );
				psPack.setVec2( "textures[0].uvOffset", 0.0f, 0.0f );
				psPack.setFloat( "textures[0].uvRotation", 0.0f );
				psPack.setInt( "textures[0].coordSet", 0 );
				psPack.setInt( "textures[0].textureUnit", 1 );
			}
		}
	}

	d.vsLooseUbo = vsPack.buf.empty() ? nullptr : vsPack.buf.data();
	d.vsLooseBytes = vsPack.buf.size();
	d.looseUbo = psPack.buf.empty() ? nullptr : psPack.buf.data();
	d.looseBytes = psPack.buf.size();
	static const bool sDumpShapes = ( std::getenv( "WW_VK_PURE_DUMP" ) != nullptr && std::getenv( "WW_VK_PURE_DUMP" )[0] == '1' );
	static int sDumpFrames = 0;
	if ( sDumpShapes && sDumpFrames < 200 ) {
		sDumpFrames++;
		const Vector3 v0 = sh->verts.isEmpty() ? Vector3() : sh->verts[0];
		const Vector3 sv0 = sh->wwGpuSkinned() ? sh->skinVertex( 0, v0 ) : v0;
		std::fprintf( stderr, "  [shape] '%s' twin=%d nv=%d nt=%d skin=%d v0=(%.1f,%.1f,%.1f) sv0=(%.1f,%.1f,%.1f) mvT=(%.1f,%.1f,%.1f) s=%.2f vco=(%.1f,%.1f,%.1f,%.1f) af=%d at=%.2f bl=%d(%u/%u) 2s=%d dt=%d dw=%d texs=%zu",
			qPrintable( sh->getName() ), twin, int( sh->verts.size() ), int( sh->triangles.size() ), int( sh->wwGpuSkinned() ),
			double( v0[0] ), double( v0[1] ), double( v0[2] ), double( sv0[0] ), double( sv0[1] ), double( sv0[2] ),
			double( mvTrans.translation[0] ), double( mvTrans.translation[1] ), double( mvTrans.translation[2] ), double( mvTrans.scale ),
			double( vco[0] ), double( vco[1] ), double( vco[2] ), double( vco[3] ),
			ast.alphaFlags, double( ast.alphaThreshold ), int( ast.blendOn ), ast.srcColor, ast.dstColor,
			int( ast.twoSided ), int( ast.depthTest ), int( ast.depthWrite ), d.textures.size() );
		if ( sp && twin == 4 ) {
			std::fprintf( stderr, " pbr(feat=0x%x comp=%d op=%.2f gop=%.2f thr=%.2f aconst=%d bc=(%.2f,%.2f,%.2f) base='%s')",
				sp->pbrm.features, sp->pbrm.composition, double( sp->pbrm.opacity ), double( sp->pbrm.globalOpacity ),
				double( sp->pbrm.alphaThreshold ), int( sp->pbrm.alphaSourceConstant ),
				double( sp->pbrm.baseColorRGB[0] ), double( sp->pbrm.baseColorRGB[1] ), double( sp->pbrm.baseColorRGB[2] ),
				qPrintable( sp->pbrm.baseColor.lookupPath ) );
		} else if ( const auto * lsp = sh->wwLightingShader() ) {
			std::fprintf( stderr, " lsp(gs=%d tint=%d(%.2f,%.2f,%.2f) spec=%d/%.2f base='%s' gs='%s' alpha=%.2f)",
				int( lsp->greyscaleColor ), int( lsp->hasTintColor ),
				double( lsp->tintColor.red() ), double( lsp->tintColor.green() ), double( lsp->tintColor.blue() ),
				int( lsp->hasSpecularMap ), double( lsp->specularStrength ),
				qPrintable( lsp->fileName( 0 ) ), qPrintable( lsp->fileName( 3 ) ), double( lsp->alpha ) );
		} else if ( const auto * esp = dynamic_cast<const BSEffectShaderProperty *>( sp ) ) {
			std::fprintf( stderr, " esp(src=%d gs=%d gsa=%d gsc=%d fall=%d glow=(%.2f,%.2f,%.2f,%.2f)*%.2f a=%.2f base='%s')",
				int( esp->hasSourceTexture ), int( esp->hasGreyscaleMap ), int( esp->greyscaleAlpha ), int( esp->greyscaleColor ),
				int( esp->useFalloff ), double( esp->emissiveColor.red() ), double( esp->emissiveColor.green() ),
				double( esp->emissiveColor.blue() ), double( esp->emissiveColor.alpha() ), double( esp->emissiveMult ),
				double( esp->getAlpha() ), qPrintable( esp->fileName( 0 ) ) );
		}
		std::fprintf( stderr, "\n" );
		std::fflush( stderr );
	}
	WwVkPresent::directDraw( d );
}

int emitDirectParticles( const Scene * scene, Particles * p,
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, std::string & why, bool hdrStencil = false, float fxUnlitK = 1.0f )
{
	const QVector<Vector3> & pVerts = p->particleVerts();
	const int n = std::min<int>( p->liveCount(), int( pVerts.size() ) );
	if ( n <= 0 )
		return 0;

	const DirectTwinLayout & lay = directLayoutForTwin( 18 );
	if ( !lay.valid )
		return 0;

	const QVector<Color4> & pCols = p->particleColors();
	const QVector<float> & pSizes = p->particleSizes();
	const QVector<float> & pAngles = p->particleAngles();
	const QVector<Vector2> & pUvOff = p->particleUvOffsets();
	const Vector2 uvCell = p->particleSpriteCell();
	const float baseSize = p->particleBaseSize() > 0.0f ? p->particleBaseSize() : 1.0f;
	const Transform vt = p->viewTrans();

	std::vector<Vector3> qVerts;
	std::vector<Vector3> qNorms;
	std::vector<Color4> qCols;
	std::vector<Vector2> qUvs;
	std::vector<std::uint16_t> qIdx;
	const int cap = std::min( n, 16380 ); // uint16 index limit (4 verts/sprite)
	qVerts.reserve( std::size_t( cap ) * 4u );
	qNorms.reserve( std::size_t( cap ) * 4u );
	qCols.reserve( std::size_t( cap ) * 4u );
	qUvs.reserve( std::size_t( cap ) * 4u );
	qIdx.reserve( std::size_t( cap ) * 6u );

	for ( int i = 0; i < cap; i++ ) {
		const Vector3 c = vt * pVerts[i];
		const float rad = ( i < pSizes.size() ? pSizes[i] : 1.0f ) * baseSize * vt.scale;
		const float ang = i < pAngles.size() ? pAngles[i] : 0.0f;
		const float ca = std::cos( ang ) * rad;
		const float sa = std::sin( ang ) * rad;
		Color4 col = i < pCols.size() ? pCols[i] : Color4( 1.0f, 1.0f, 1.0f, 1.0f );
		const Vector2 u0 = i < pUvOff.size() ? pUvOff[i] : Vector2( 0.0f, 0.0f );

		const std::uint16_t baseV = std::uint16_t( qVerts.size() );
		qVerts.push_back( Vector3( c[0] - ca + sa, c[1] - sa - ca, c[2] ) );
		qVerts.push_back( Vector3( c[0] + ca + sa, c[1] + sa - ca, c[2] ) );
		qVerts.push_back( Vector3( c[0] + ca - sa, c[1] + sa + ca, c[2] ) );
		qVerts.push_back( Vector3( c[0] - ca - sa, c[1] - sa + ca, c[2] ) );
		for ( int k = 0; k < 4; k++ ) {
			qNorms.push_back( Vector3( 0.0f, 0.0f, 1.0f ) );
			qCols.push_back( col );
		}
		qUvs.push_back( Vector2( u0[0], u0[1] + uvCell[1] ) );
		qUvs.push_back( Vector2( u0[0] + uvCell[0], u0[1] + uvCell[1] ) );
		qUvs.push_back( Vector2( u0[0] + uvCell[0], u0[1] ) );
		qUvs.push_back( Vector2( u0[0], u0[1] ) );

		qIdx.push_back( baseV + 0u ); qIdx.push_back( baseV + 1u ); qIdx.push_back( baseV + 2u );
		qIdx.push_back( baseV + 0u ); qIdx.push_back( baseV + 2u ); qIdx.push_back( baseV + 3u );
	}

	WwVkPresent::DirectMeshDesc desc;
	desc.verts = &( qVerts[0][0] );
	desc.norms = &( qNorms[0][0] );
	desc.colors = reinterpret_cast<const float *>( qCols.data() );
	desc.uv0 = &( qUvs[0][0] );
	desc.vertCount = qVerts.size();
	desc.indices = qIdx.data();
	desc.indexCount = qIdx.size();
	const std::uint64_t mh = WwVkPresent::directMeshTransient( desc, why );
	if ( mh == 0u )
		return 0;

	LoosePacker vsPack( lay.vsMembers, lay.vsIndex, lay.vsBytes );
	LoosePacker psPack( lay.psMembers, lay.psIndex, lay.psBytes );
	vsPack.setMat4( "modelViewMatrix", Matrix4() );
	vsPack.setVec4( "vertexColorOverride", 0.0f, 0.0f, 0.0f, 0.0f );

	WwVkPresent::DirectDraw d;
	d.twin = 18;
	d.meshHandle = mh;
	d.indexCount = std::uint32_t( qIdx.size() );
	d.globalUbo = &globalUbo;
	d.globalBytes = sizeof( globalUbo );
	d.twoSided = true;
	d.depthTest = true;
	d.depthWrite = false;
	d.blendOn = true;
	d.srcColor = 6u; d.dstColor = 1u; d.srcAlpha = 1u; d.dstAlpha = 1u; // SRC_ALPHA, ONE fallback
	if ( hdrStencil ) {
		// glparticles.cpp:475-478: HDR linear frame uses stencil 1 (tonemapped + bloomed; NEVER 2 which dumps raw un-exposed linear!)
		d.stencilTest = true;
		d.stencilRef = 1u;
		d.stencilWriteMask = 0x03u;
		d.stencilCompareMask = 0xFFu;
		d.stencilCompareOp = 7u; // VK_COMPARE_OP_ALWAYS
		d.stencilPassOp = 2u;    // VK_STENCIL_OP_REPLACE
	}

	const NifModel * nif = scene->nifModel;
	if ( const AlphaProperty * ap = p->findProperty<AlphaProperty>(); ap && ap->hasAlphaBlend() ) {
		d.srcColor = glBlendToVk( ap->alphaSourceFactor() );
		d.dstColor = glBlendToVk( ap->alphaDestFactor() );
		d.srcAlpha = 1u;
		d.dstAlpha = d.dstColor;
	} else if ( p->alphaProperty().isValid() ) {
		const int flags = nif->get<int>( p->alphaProperty(), "Flags" );
		if ( flags & 1 ) {
			d.srcColor = nifBlendToVk( unsigned( ( flags >> 1 ) & 0xf ) );
			d.dstColor = nifBlendToVk( unsigned( ( flags >> 5 ) & 0xf ) );
			d.srcAlpha = 1u;
			d.dstAlpha = d.dstColor;
		}
	}

	auto * esp = p->findProperty<BSEffectShaderProperty>();
	if ( !esp && p->shaderProperty().isValid() )
		esp = dynamic_cast<BSEffectShaderProperty *>( const_cast<Scene *>( scene )->getProperty( nif, p->shaderProperty() ) );

	// CRITICAL: particles_ps.hlsl indexes textureUnits[textures[0].textureUnit - 1] — must be 1 (never 0 -> -1 GPU fault!)
	psPack.setVec2( "textures[0].uvCenter", 0.5f, 0.5f );
	psPack.setVec2( "textures[0].uvScale", 1.0f, 1.0f );
	psPack.setVec2( "textures[0].uvOffset", 0.0f, 0.0f );
	psPack.setFloat( "textures[0].uvRotation", 0.0f );
	psPack.setInt( "textures[0].coordSet", 0 );
	psPack.setInt( "textures[0].textureUnit", 1 );

	auto addTex = [&]( const char * name, const QString & path, std::uint8_t clamp, bool cube = false ) -> bool {
		const std::uint64_t h = directTexForPath( nif, path, cube );
		if ( h != 0u ) {
			d.textures.push_back( WwVkPresent::DirectTexBind{ name, h, clamp } );
			return true;
		}
		return false;
	};

	const float hdrScaleVal = ( hdrStencil && fxUnlitK > 0.0f ) ? fxUnlitK : 0.0f;
	psPack.setFloat( "hdrScale", hdrScaleVal );
	psPack.setBool( "doRefraction", false );
	psPack.setFloat( "refractionStrength", 0.0f );
	if ( esp ) {
		const std::uint8_t cl = clampModeByte( esp->clampMode );
		const bool hasSrc = addTex( "BaseMap", esp->fileName( 0 ), cl );
		if ( hasSrc )
			addTex( "textureUnits[0]", esp->fileName( 0 ), cl );
		else
			addTex( "textureUnits[0]", QStringLiteral( "#FFFFFFFF" ), cl );
		const bool hasGs = esp->hasGreyscaleMap && addTex( "GreyscaleMap", esp->fileName( 1 ), 0u );
		const bool hasNrm = esp->hasNormalMap && addTex( "NormalMap", esp->fileName( 3 ), cl );
		QString cubePath = esp->fileName( 2 );
		if ( cubePath.isEmpty() && esp->hasEnvironmentMap )
			cubePath = defaultCubePathFor( esp->bsVersion );
		const bool hasCube = esp->hasEnvironmentMap && !cubePath.isEmpty() && addTex( "CubeMap", cubePath, 0u, true );
		float gcR = esp->emissiveColor.red(), gcG = esp->emissiveColor.green(),
			gcB = esp->emissiveColor.blue(), gcA = esp->emissiveColor.alpha();
		float gm = esp->emissiveMult;
		const int pfxGame = esp->bsVersion >= 130u ? 1 : 0;
		if ( !( pfxGame & 1 ) && ( gcR + gcG + gcB < 0.02f ) ) {
			gcR = gcG = gcB = 1.0f;
			gm = 1.0f;
		}
		// Wave 279L: Keep glowColor & glowMult in sRGB so GreyscaleMap palette lookup (bc.r * C.r)
		// uses exact sRGB coordinates; particles_ps.hlsl linearizes & multiplies by hdrScale after palette lookup.
		psPack.setVec4( "glowColor", gcR, gcG, gcB, gcA );
		psPack.setFloat( "glowMult", ( pfxGame & 1 ) ? gm : std::min( std::max( gm, 0.0f ), 4.0f ) );
		psPack.setBool( "greyscaleColor", esp->greyscaleColor );
		psPack.setBool( "greyscaleAlpha", esp->greyscaleAlpha );
		psPack.setBool( "useFalloff", esp->useFalloff );
		psPack.setBool( "hasRGBFalloff", esp->hasRGBFalloff );
		psPack.setVec4( "falloffParams", esp->falloff.startAngle, esp->falloff.stopAngle,
			esp->falloff.startOpacity, esp->falloff.stopOpacity );
		psPack.setFloat( "envReflection", esp->environmentReflection );
		psPack.setBool( "hasNormalMap", hasNrm );
		psPack.setBool( "hasGreyscaleMap", hasGs );
		psPack.setBool( "hasCubeMap", hasCube );
		psPack.setInt( "pfxGame", pfxGame );
		if ( esp->hasRefraction && scene->showRefraction ) {
			d.needsRefractionCopy = true;
			d.srcColor = 6u; d.dstColor = 7u; d.srcAlpha = 1u; d.dstAlpha = 7u; // SRC_ALPHA, ONE_MINUS_SRC_ALPHA
			psPack.setBool( "doRefraction", true );
			psPack.setFloat( "refractionStrength", esp->refractionStrength );
		}
	} else {
		auto * lsp = p->findProperty<BSLightingShaderProperty>();
		if ( !lsp && p->shaderProperty().isValid() )
			lsp = dynamic_cast<BSLightingShaderProperty *>( const_cast<Scene *>( scene )->getProperty( nif, p->shaderProperty() ) );
		if ( lsp ) {
			const std::uint8_t cl = clampModeByte( lsp->clampMode );
			const bool hasSrc = addTex( "BaseMap", lsp->fileName( 0 ), cl );
			if ( hasSrc )
				addTex( "textureUnits[0]", lsp->fileName( 0 ), cl );
			else
				addTex( "textureUnits[0]", QStringLiteral( "#FFFFFFFF" ), cl );
			const bool hasNrm = addTex( "NormalMap", lsp->fileName( 1 ), cl );
			psPack.setBool( "hasNormalMap", hasNrm );
			psPack.setVec4( "glowColor", 1.0f, 1.0f, 1.0f, lsp->alpha );
			psPack.setFloat( "glowMult", 1.0f );
			if ( lsp->hasRefraction && scene->showRefraction ) {
				d.needsRefractionCopy = true;
				d.srcColor = 6u; d.dstColor = 7u; d.srcAlpha = 1u; d.dstAlpha = 7u;
				psPack.setBool( "doRefraction", true );
				psPack.setFloat( "refractionStrength", lsp->refractionStrength );
			}
		} else {
			addTex( "textureUnits[0]", QStringLiteral( "#FFFFFFFF" ), 3u );
			psPack.setVec4( "glowColor", 1.0f, 1.0f, 1.0f, 1.0f );
			psPack.setFloat( "glowMult", 1.0f );
		}
	}

	d.vsLooseUbo = vsPack.buf.empty() ? nullptr : vsPack.buf.data();
	d.vsLooseBytes = vsPack.buf.size();
	d.looseUbo = psPack.buf.empty() ? nullptr : psPack.buf.data();
	d.looseBytes = psPack.buf.size();
	WwVkPresent::directDraw( d );
	return cap;
}

bool emitDirectBolt( Scene * scene, ProcLightningController * pl, const Matrix4 & viewMat,
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, std::string & why, bool hdrStencil = false, float fxUnlitK = 1.0f )
{
	if ( !pl || !pl->isVisible() )
		return false;
	const DirectTwinLayout & lay = directLayoutForTwin( 19 );
	if ( !lay.valid )
		return false;

	QVector<Vector3> tris;
	QVector<Vector2> uvs;
	QVector<FloatVector4> cols;
	Color4 tint;
	const Vector3 viewFwd = scene->view.rotation.inverted() * Vector3( 0.0f, 0.0f, 1.0f );
	if ( !pl->bakeRibbon( viewFwd, tris, uvs, tint, &cols ) || tris.size() < 3 )
		return false;

	const std::size_t nv = std::min<std::size_t>( std::size_t( tris.size() ), 65532u );
	std::vector<std::uint16_t> idx( nv );
	for ( std::size_t i = 0; i < nv; i++ )
		idx[i] = std::uint16_t( i );

	WwVkPresent::DirectMeshDesc desc;
	desc.verts = &( tris.constData()[0][0] );
	if ( cols.size() >= qsizetype( nv ) )
		desc.colors = &( cols.constData()[0][0] );
	if ( uvs.size() >= qsizetype( nv ) )
		desc.uv0 = &( uvs.constData()[0][0] );
	desc.vertCount = nv;
	desc.indices = idx.data();
	desc.indexCount = nv;
	const std::uint64_t mh = WwVkPresent::directMeshTransient( desc, why );
	if ( mh == 0u )
		return false;

	LoosePacker vsPack( lay.vsMembers, lay.vsIndex, lay.vsBytes );
	LoosePacker psPack( lay.psMembers, lay.psIndex, lay.psBytes );
	vsPack.setMat4( "modelViewMatrix", viewMat );

	WwVkPresent::DirectDraw d;
	d.twin = 19;
	d.meshHandle = mh;
	d.indexCount = std::uint32_t( nv );
	d.globalUbo = &globalUbo;
	d.globalBytes = sizeof( globalUbo );
	d.twoSided = true;
	d.depthTest = true;
	d.depthWrite = false;
	d.blendOn = true;
	d.srcColor = 6u; d.dstColor = 1u; d.srcAlpha = 1u; d.dstAlpha = 1u;
	if ( hdrStencil ) {
		d.stencilTest = true;
		d.stencilRef = 1u;
		d.stencilWriteMask = 0x03u;
		d.stencilCompareMask = 0xFFu;
		d.stencilCompareOp = 7u;
		d.stencilPassOp = 2u;
	}

	const NifModel * nif = scene->nifModel;
	BSShaderLightingProperty * sp = nullptr;
	if ( pl->shaderPropIndex().isValid() )
		sp = dynamic_cast<BSShaderLightingProperty *>( scene->getProperty( nif, pl->shaderPropIndex() ) );
	if ( sp ) {
		const std::uint64_t h0 = directTexForPath( nif, sp->fileName( 0 ), false );
		if ( h0 != 0u )
			d.textures.push_back( WwVkPresent::DirectTexBind{ "boltTexture", h0, 3u } );
		bool palColor = false, palAlpha = false;
		const auto * esp = dynamic_cast<const BSEffectShaderProperty *>( sp );
		if ( h0 != 0u && esp && esp->hasGreyscaleMap && scene->hasOption( Scene::DoMaterialTint )
			&& ( esp->greyscaleColor || esp->greyscaleAlpha ) && !esp->fileName( 1 ).isEmpty() )
		{
			const std::uint64_t h1 = directTexForPath( nif, esp->fileName( 1 ), false );
			if ( h1 != 0u ) {
				d.textures.push_back( WwVkPresent::DirectTexBind{ "GreyscaleMap", h1, 0u } );
				palColor = esp->greyscaleColor;
				palAlpha = esp->greyscaleAlpha;
			}
		}
		psPack.setBool( "greyscaleColor", palColor );
		psPack.setBool( "greyscaleAlpha", palAlpha );
		psPack.setFloat( "paletteRow", esp ? esp->emissiveColor[0] : 1.0f );
	}
	psPack.setFloat( "hdrScale", ( hdrStencil && fxUnlitK > 0.0f ) ? fxUnlitK : 0.0f );

	d.vsLooseUbo = vsPack.buf.empty() ? nullptr : vsPack.buf.data();
	d.vsLooseBytes = vsPack.buf.size();
	d.looseUbo = psPack.buf.empty() ? nullptr : psPack.buf.data();
	d.looseBytes = psPack.buf.size();
	WwVkPresent::directDraw( d );
	return true;
}

void emitDirectSkybox( const Scene * scene, const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, std::string & why )
{
	if ( globalUbo.cubeBgndMipLevel < 0 || !scene || !scene->nifModel || scene->nifModel->getBSVersion() < 151u
		|| scene->selecting || scene->hasVisMode( Scene::VisSilhouette ) )
		return;
	const DirectTwinLayout & lay = directLayoutForTwin( 17 );
	if ( !lay.valid )
		return;
	static const std::uint16_t kIdx[36] = {
		1, 5, 3,  3, 5, 7,  0, 2, 4,  4, 2, 6,  // +X, -X
		2, 3, 6,  6, 3, 7,  0, 4, 1,  1, 4, 5,  // +Y, -Y
		4, 6, 5,  5, 6, 7,  0, 1, 2,  2, 1, 3   // +Z, -Z
	};
	static const float kVerts[24] = {
		-1.125f, -1.125f, -1.125f,   1.125f, -1.125f, -1.125f,  -1.125f,  1.125f, -1.125f,   1.125f,  1.125f, -1.125f,
		-1.125f, -1.125f,  1.125f,   1.125f, -1.125f,  1.125f,  -1.125f,  1.125f,  1.125f,   1.125f,  1.125f,  1.125f
	};
	constexpr std::uint64_t kDirectSkyboxMeshHash = 0x534B59424F583031ULL;
	auto & mcache = directMeshHandleCache();
	std::uint64_t mh = kDirectSkyboxMeshHash;
	if ( mcache.find( mh ) == mcache.end() ) {
		WwVkPresent::DirectMeshDesc desc;
		desc.verts = kVerts;
		desc.vertCount = 8u;
		desc.indices = kIdx;
		desc.indexCount = 36u;
		mh = WwVkPresent::directMeshUpload( kDirectSkyboxMeshHash, desc, why );
		if ( mh == 0u )
			return;
		mcache.insert( mh );
	}

	const quint32 bsVersion = scene->nifModel->getBSVersion();
	const bool doCube = scene->hasOption( Scene::DoCubeMapping ) && scene->hasOption( Scene::DoLighting );
	QString cubePath = ( bsVersion < 170u )
		? QStringLiteral( "textures/shared/cubemaps/mipblur_defaultoutside1.dds" )
		: QStringLiteral( "textures/cubemaps/cell_cityplazacube.dds" );
	const std::uint64_t hCube = doCube ? directTexForPath( scene->nifModel, cubePath, true ) : 0u;

	LoosePacker vsPack( lay.vsMembers, lay.vsIndex, lay.vsBytes );
	LoosePacker psPack( lay.psMembers, lay.psIndex, lay.psBytes );
	vsPack.setBool( "invertZAxis", bsVersion < 170u );
	psPack.setBool( "hasCubeMap", hCube != 0u );

	WwVkPresent::DirectDraw d;
	d.twin = 17;
	d.meshHandle = mh;
	d.indexCount = 36u;
	d.globalUbo = &globalUbo;
	d.globalBytes = sizeof( globalUbo );
	d.vsLooseUbo = vsPack.buf.empty() ? nullptr : vsPack.buf.data();
	d.vsLooseBytes = vsPack.buf.size();
	d.looseUbo = psPack.buf.empty() ? nullptr : psPack.buf.data();
	d.looseBytes = psPack.buf.size();
	d.twoSided = false;
	d.depthTest = false;
	d.depthWrite = false;
	d.depthFunc = 7u; // ALWAYS
	d.blendOn = false;
	if ( hCube != 0u )
		d.textures.push_back( WwVkPresent::DirectTexBind{ "CubeMap", hCube, 0u } );
	WwVkPresent::directDraw( d );
}

std::uint64_t ensureDirectGroundQuadMesh( std::string & why )
{
	static const float kPos[12] = {
		-1.0f, -1.0f, 0.0f,
		 1.0f, -1.0f, 0.0f,
		 1.0f,  1.0f, 0.0f,
		-1.0f,  1.0f, 0.0f
	};
	static const float kNorm[12] = {
		0.0f, 0.0f, 1.0f,
		0.0f, 0.0f, 1.0f,
		0.0f, 0.0f, 1.0f,
		0.0f, 0.0f, 1.0f
	};
	static const float kTan[12] = {
		1.0f, 0.0f, 0.0f,
		1.0f, 0.0f, 0.0f,
		1.0f, 0.0f, 0.0f,
		1.0f, 0.0f, 0.0f
	};
	static const float kBitan[12] = {
		0.0f, 1.0f, 0.0f,
		0.0f, 1.0f, 0.0f,
		0.0f, 1.0f, 0.0f,
		0.0f, 1.0f, 0.0f
	};
	static const float kUv[8] = {
		0.0f, 0.0f,
		1.0f, 0.0f,
		1.0f, 1.0f,
		0.0f, 1.0f
	};
	static const std::uint16_t kIdx[6] = { 0, 1, 2, 0, 2, 3 };
	constexpr std::uint64_t kGroundMeshHash = 0x47524F554E445031ULL;
	auto & mcache = directMeshHandleCache();
	if ( mcache.find( kGroundMeshHash ) != mcache.end() )
		return kGroundMeshHash;
	WwVkPresent::DirectMeshDesc desc;
	desc.verts = kPos;
	desc.norms = kNorm;
	desc.tangents = kTan;
	desc.bitangents = kBitan;
	desc.uv0 = kUv;
	desc.vertCount = 4u;
	desc.indices = kIdx;
	desc.indexCount = 6u;
	const std::uint64_t mh = WwVkPresent::directMeshUpload( kGroundMeshHash, desc, why );
	if ( mh != 0u )
		mcache.insert( mh );
	return mh;
}

float directGroundPlaneHalf( const Scene * scene )
{
	const float baseHalf = ( scene && scene->nifModel && scene->nifModel->getBSVersion() >= 170u ) ? 16.0f : 1024.0f;
	return baseHalf * wwLookdevGroundScale();
}

void emitDirectGroundPlane( const Scene * scene, const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, std::string & why )
{
	if ( !scene || !wwLookdevGround() || scene->selecting || scene->hasVisMode( Scene::VisSilhouette ) )
		return;
	const DirectTwinLayout & lay = directLayoutForTwin( 4 );
	if ( !lay.valid )
		return;
	const std::uint64_t mh = ensureDirectGroundQuadMesh( why );
	if ( mh == 0u )
		return;

	const float half = directGroundPlaneHalf( scene );
	Transform gt;
	gt.scale = half;
	gt.translation = Vector3( 0.0f, 0.0f, -0.05f );
	const Transform mvTrans = scene->view * gt;

	LoosePacker vsPack( lay.vsMembers, lay.vsIndex, lay.vsBytes );
	LoosePacker psPack( lay.psMembers, lay.psIndex, lay.psBytes );
	vsPack.setMat4( "modelViewMatrix", mvTrans.toMatrix4() );
	vsPack.setMat3( "normalMatrix", scene->view.rotation );
	psPack.setMat3( "normalMatrix", scene->view.rotation );
	vsPack.setVec4( "vertexColorOverride", 1.0f, 1.0f, 1.0f, 1.0f );
	psPack.setVec4( "vertexColorOverride", 1.0f, 1.0f, 1.0f, 1.0f );

	float grgb[3] = { 0.34f, 0.35f, 0.37f };
	wwLookdevGroundColor( grgb );
	psPack.setInt( "pbrFeatures", 0 );
	psPack.setInt( "pbrV7Swizzle", 0 );
	psPack.setBool( "pbrSpecV6", true );
	psPack.setFloat( "pbrSpecWeight", 0.35f );
	psPack.setFloat( "pbrF0", 0.04f );
	psPack.setVec3( "pbrSpecTint", 1.0f, 1.0f, 1.0f );
	psPack.setFloat( "pbrIorMax", 1.5f );
	psPack.setFloat( "pbrDiffuseRoughness", 0.0f );
	psPack.setVec3( "pbrBaseColor", srgbToLinearScalar( grgb[0] ), srgbToLinearScalar( grgb[1] ), srgbToLinearScalar( grgb[2] ) );
	psPack.setFloat( "pbrOpacity", 1.0f );
	psPack.setFloat( "pbrRoughness", 0.85f );
	psPack.setFloat( "pbrMetallic", 0.0f );
	psPack.setFloat( "pbrAo", 1.0f );
	psPack.setFloat( "pbrNormalStrength", 1.0f );
	psPack.setFloat( "pbrGlobalOpacity", 1.0f );
	psPack.setFloat( "pbrAlphaThreshold", 0.0f );
	psPack.setBool( "pbrAlphaConst", true );
	psPack.setInt( "pbrComposition", 0 );
	psPack.setInt( "sceneMode", wwSceneMode() );
	psPack.setFloat( "sceneExposure", wwSceneExposureScale() );
	psPack.setInt( "viewTransform", wwSceneViewTransform() );
	psPack.setFloat( "studioProbe", wwStudioProbe() );
	psPack.setFloat( "studioSun", wwStudioSunScale() );
	psPack.setVec2( "uvScale", 1.0f, 1.0f );
	psPack.setVec2( "uvOffset", 0.0f, 0.0f );
	psPack.setFloat( "alpha", 1.0f );
	psPack.setBool( "doubleSided", true );
	psPack.setBool( "hasCubeMap", false );
	psPack.setBool( "hasStudioCube", false );

	WwVkPresent::DirectDraw d;
	d.twin = 4;
	d.meshHandle = mh;
	d.indexCount = 6u;
	d.globalUbo = &globalUbo;
	d.globalBytes = sizeof( globalUbo );
	d.vsLooseUbo = vsPack.buf.empty() ? nullptr : vsPack.buf.data();
	d.vsLooseBytes = vsPack.buf.size();
	d.looseUbo = psPack.buf.empty() ? nullptr : psPack.buf.data();
	d.looseBytes = psPack.buf.size();
	d.twoSided = true;
	d.depthTest = true;
	d.depthWrite = true;
	d.depthFunc = 6u; // GEQUAL (Reverse-Z)
	d.blendOn = false;
	if ( scene->nifModel ) {
		const QString studioPath = wwStudioCubePath();
		if ( !studioPath.isEmpty() ) {
			const std::uint64_t hStudio = directTexForPath( scene->nifModel, studioPath, true );
			if ( hStudio != 0u ) {
				psPack.setBool( "hasStudioCube", true );
				d.textures.push_back( WwVkPresent::DirectTexBind{ "StudioCube", hStudio, 0u } );
				d.textures.push_back( WwVkPresent::DirectTexBind{ "IrradianceMap", hStudio, 0u } );
			}
		}
	}
	WwVkPresent::directDraw( d );
}

// Wave 164C: Cached O(1) lookup of the owning GLView for reading Viewport Shading Popover properties
GLView * findDirectGlViewForScene( const Scene * scene )
{
	if ( !scene )
		return nullptr;
	static const Scene * sLastScene = nullptr;
	static QPointer<GLView> sLastView;
	if ( sLastScene == scene && sLastView && sLastView->getScene() == scene )
		return sLastView.data();
	for ( QWidget * w : QApplication::topLevelWidgets() ) {
		if ( !w )
			continue;
		if ( auto * gv = qobject_cast<GLView *>( w ) ) {
			if ( gv->getScene() == scene ) {
				sLastScene = scene;
				sLastView = gv;
				return gv;
			}
		}
		const auto views = w->findChildren<GLView *>();
		for ( GLView * gv : views ) {
			if ( gv && gv->getScene() == scene ) {
				sLastScene = scene;
				sLastView = gv;
				return gv;
			}
		}
	}
	return nullptr;
}

void fillDirectPathTraceSky( GLView * gv, WwVkPresent::PathTraceFrame & frame )
{
	const double hour = ( gv && gv->property( "wwSkyHour" ).isValid() )
		? std::clamp( gv->property( "wwSkyHour" ).toDouble(), 0.0, 24.0 ) : 14.0;
	const int weather = ( gv && gv->property( "wwSkyWeather" ).isValid() )
		? std::clamp( gv->property( "wwSkyWeather" ).toInt(), 0, 5 ) : 0;

	// Wave 278R: Sync Path Tracer sun direction from wwLookdevLight() when Physical Sky / Lookdev is active
	// so direct sunlight, shadows, and specular highlights match Real-Time mode (instead of backlighting the model).
	float sx = 0.0f, sy = 0.0f, sz = 0.0f;
	bool haveLookdevSun = false;
	if ( wwLookdevActive() ) {
		float ldDir[3] = {}, ldDiff[4] = {}, ldAmb[4] = {};
		wwLookdevLight( ldDir, ldDiff, ldAmb );
		const float l2 = ldDir[0] * ldDir[0] + ldDir[1] * ldDir[1] + ldDir[2] * ldDir[2];
		if ( l2 > 1e-4f ) {
			const float invL = 1.0f / std::sqrt( l2 );
			sx = ldDir[0] * invL;
			sy = ldDir[1] * invL;
			sz = ldDir[2] * invL;
			haveLookdevSun = true;
		}
	}
	const double sunAngle = ( hour - 6.0 ) * ( 3.14159265359 / 12.0 );
	const double elev = haveLookdevSun ? double( sz ) : std::sin( sunAngle );
	if ( !haveLookdevSun ) {
		const double azim = std::cos( sunAngle );
		sx = float( azim * 0.82 );
		sy = float( -0.52 );
		sz = float( std::max( elev, 0.08 ) );
		const float slen = std::sqrt( sx * sx + sy * sy + sz * sz );
		if ( slen > 1e-5f ) { sx /= slen; sy /= slen; sz /= slen; }
		const float envRotDeg = wwLookdevEnvRotation();
		if ( std::fabs( envRotDeg ) > 1e-4f ) {
			const float rad = envRotDeg * 0.017453292519943295f;
			const float cs = std::cos( rad ), sn = std::sin( rad );
			const float rx = sx * cs - sy * sn;
			const float ry = sx * sn + sy * cs;
			sx = rx; sy = ry;
		}
	}
	frame.sunDir[0] = sx;
	frame.sunDir[1] = sy;
	frame.sunDir[2] = sz;

	const bool night = ( elev < -0.05 );
	const bool golden = ( weather == 5 ) || ( !night && elev < 0.28 );
	if ( night ) {
		frame.sunIntensity = 0.8f;
		frame.sunColor[0] = 0.55f; frame.sunColor[1] = 0.68f; frame.sunColor[2] = 0.95f;
		frame.skyZenith[0] = 0.02f; frame.skyZenith[1] = 0.04f; frame.skyZenith[2] = 0.09f;
		frame.skyHorizon[0] = 0.06f; frame.skyHorizon[1] = 0.09f; frame.skyHorizon[2] = 0.16f;
		frame.groundColor[0] = 0.04f; frame.groundColor[1] = 0.04f; frame.groundColor[2] = 0.05f;
		frame.envExposure = 0.8f;
	} else if ( golden ) {
		frame.sunIntensity = 5.2f;
		frame.sunColor[0] = 1.00f; frame.sunColor[1] = 0.68f; frame.sunColor[2] = 0.36f;
		frame.skyZenith[0] = 0.16f; frame.skyZenith[1] = 0.24f; frame.skyZenith[2] = 0.48f;
		frame.skyHorizon[0] = 0.92f; frame.skyHorizon[1] = 0.54f; frame.skyHorizon[2] = 0.30f;
		frame.groundColor[0] = 0.16f; frame.groundColor[1] = 0.13f; frame.groundColor[2] = 0.11f;
		frame.envExposure = 1.0f;
	} else if ( weather == 2 || weather == 3 ) {
		frame.sunIntensity = 1.2f;
		frame.sunColor[0] = 0.92f; frame.sunColor[1] = 0.94f; frame.sunColor[2] = 0.96f;
		frame.skyZenith[0] = 0.42f; frame.skyZenith[1] = 0.46f; frame.skyZenith[2] = 0.52f;
		frame.skyHorizon[0] = 0.64f; frame.skyHorizon[1] = 0.67f; frame.skyHorizon[2] = 0.70f;
		frame.groundColor[0] = 0.18f; frame.groundColor[1] = 0.18f; frame.groundColor[2] = 0.18f;
		frame.envExposure = 1.0f;
	} else if ( weather == 4 ) {
		frame.sunIntensity = 1.6f;
		frame.sunColor[0] = 0.68f; frame.sunColor[1] = 0.92f; frame.sunColor[2] = 0.42f;
		frame.skyZenith[0] = 0.10f; frame.skyZenith[1] = 0.22f; frame.skyZenith[2] = 0.08f;
		frame.skyHorizon[0] = 0.34f; frame.skyHorizon[1] = 0.48f; frame.skyHorizon[2] = 0.22f;
		frame.groundColor[0] = 0.12f; frame.groundColor[1] = 0.14f; frame.groundColor[2] = 0.09f;
		frame.envExposure = 0.95f;
	} else {
		// Physical ~7:1 sun-to-sky daylight contrast so metals, roughness, and shadows read crisply
		frame.sunIntensity = ( weather == 1 ) ? 5.5f : 9.0f;
		frame.sunColor[0] = 1.00f; frame.sunColor[1] = 0.96f; frame.sunColor[2] = 0.88f;
		frame.skyZenith[0] = 0.09f; frame.skyZenith[1] = 0.24f; frame.skyZenith[2] = 0.58f;
		frame.skyHorizon[0] = 0.42f; frame.skyHorizon[1] = 0.56f; frame.skyHorizon[2] = 0.74f;
		frame.groundColor[0] = 0.12f; frame.groundColor[1] = 0.11f; frame.groundColor[2] = 0.10f;
		frame.envExposure = 1.0f;
	}
}

}  // namespace

void wwVkDirectSceneClearCache()
{
	directTexPathCache().clear();
	directTexSrgbCache().clear();
	directMeshHandleCache().clear();
	WwVkPresent::directTexFreeAll();
	WwVkPresent::directMeshFreeAll();
	WwVkPresent::directPathTraceReset();
}

bool wwVkDirectPaintScene( GLView * directView, Scene * scene, const Matrix4 & proj, const Matrix4 & viewMat,
	const Vector3 & viewPos, const float clearRgba[4],
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, std::string & why )
{
	( void ) viewPos;
	if ( !scene || !scene->nifModel ) {
		why = "no active scene or NIF model";
		return false;
	}
	static std::uint64_t sSeenDirectCacheGen = 0u;
	const std::uint64_t curGen = WwVkPresent::directCacheGen();
	if ( sSeenDirectCacheGen != curGen ) {
		directTexPathCache().clear();
		directTexSrgbCache().clear();
		directMeshHandleCache().clear();
		sSeenDirectCacheGen = curGen;
	}

	struct ShapeItem
	{
		Shape * sh = nullptr;
		int twin = 15;
		DirectAlphaState ast;
	};
	std::vector<ShapeItem> opaque;
	std::vector<ShapeItem> blended;
	std::vector<Particles *> particles;
	std::vector<ProcLightningController *> bolts;

	for ( Node * node : scene->nodes.list() ) {
		if ( !node || node->isHidden() )
			continue;
		if ( ProcLightningController * pl = node->lightning() )
			bolts.push_back( pl );
		if ( auto * sh = dynamic_cast<Shape *>( node ) ) {
			// Match bsshape.cpp:326 / BSMesh.cpp:38: flatGrey skips textured shapes so overlays.cpp draws uniform grey
			if ( scene->flatGrey && !scene->selecting )
				continue;
			if ( sh->verts.isEmpty() || ( sh->triangles.isEmpty() && sh->indices32.isEmpty() ) )
				continue;
			if ( !scene->hasOption( Scene::ShowMarkers ) && sh->getName().contains( QLatin1StringView( "EditorMarker" ) ) )
				continue;
			const int twin = pickDirectTwin( sh );
			const DirectAlphaState ast = resolveShapeAlphaState( scene, sh, twin );
			const auto * lsp = sh->wwLightingShader();
			const bool isRefr = lsp && lsp->hasRefraction && scene->showRefraction && !scene->selecting;
			if ( ast.blendOn || isRefr )
				blended.push_back( ShapeItem{ sh, twin, ast } );
			else
				opaque.push_back( ShapeItem{ sh, twin, ast } );
		} else if ( scene->showParticles ) {
			if ( auto * p = dynamic_cast<Particles *>( node ); p && p->liveCount() > 0 )
				particles.push_back( p );
		}
	}

	std::sort( blended.begin(), blended.end(), []( const ShapeItem & a, const ShapeItem & b ) {
		return a.sh->viewTrans().translation[2] < b.sh->viewTrans().translation[2];
	} );

	// Wave 164C: Progressive Vulkan 1.2 VK_KHR_ray_query Path Traced mode (wwShadingMode == 2).
	// Real-Time (1) and Flat (0) skip this block completely with zero overhead!
	GLView * ptView = scene->selecting ? nullptr : ( directView ? directView : findDirectGlViewForScene( scene ) );
	const int ptShadeMode = ( ptView && ptView->property( "wwShadingMode" ).isValid() )
		? ptView->property( "wwShadingMode" ).toInt() : 1;
	const bool ptRequested = ( ptShadeMode == 2 && !scene->selecting && proj.data()[15] == 0.0f
		&& ( !opaque.empty() || !blended.empty() ) && WwVkPresent::directPathTraceAvailable() );
	{
		static int sPtDiag = -1;
		const int diagKey = ( ptShadeMode & 7 ) | ( ptView ? 8 : 0 ) | ( ( proj.data()[15] == 0.0f ) ? 16 : 0 )
			| ( ( !opaque.empty() || !blended.empty() ) ? 32 : 0 ) | ( WwVkPresent::directPathTraceAvailable() ? 64 : 0 );
		if ( diagKey != sPtDiag ) {
			sPtDiag = diagKey;
			std::fprintf( stderr, "vk pathtrace gate: ptView=%d mode=%d proj15=%g shapes=%zu rtAvail=%d -> requested=%d\n",
				ptView ? 1 : 0, ptShadeMode, double( proj.data()[15] ), opaque.size() + blended.size(),
				WwVkPresent::directPathTraceAvailable() ? 1 : 0, ptRequested ? 1 : 0 );
		}
	}
	const bool ptSplitOn = ptRequested && ptView && ptView->property( "wwSplitView" ).toBool()
		&& g_wwVkSplitX > 0.0f && g_wwVkSplitX < 1.0e8f;

	bool ptRenderedFull = false;
	if ( ptRequested ) {
		// Compute a fast structural + transform + material hash so BLAS/TLAS rebuilds ONLY on scene changes
		std::uint64_t ptHash = 14695981039346656037ULL;
		const std::uintptr_t mdlKey = reinterpret_cast<std::uintptr_t>( scene->nifModel );
		ptHash = fnv1a64( &mdlKey, sizeof( mdlKey ), ptHash );
		const std::size_t totalShapes = opaque.size() + blended.size();
		ptHash = fnv1a64( &totalShapes, sizeof( totalShapes ), ptHash );

		std::vector<WwVkPresent::PathTraceMesh> ptMeshes;
		std::vector<const Shape *> ptMeshShapes;
		std::vector<std::vector<float>> ptColorBufs;
		std::vector<std::vector<float>> ptVertBufs;
		std::vector<std::vector<float>> ptNormBufs;
		std::vector<std::vector<float>> ptTanBufs;
		std::vector<std::vector<float>> ptBitanBufs;
		ptMeshes.reserve( totalShapes );
		ptMeshShapes.reserve( totalShapes );
		ptColorBufs.reserve( totalShapes );
		ptVertBufs.reserve( totalShapes );
		ptNormBufs.reserve( totalShapes );
		ptTanBufs.reserve( totalShapes );
		ptBitanBufs.reserve( totalShapes );

		auto appendPtShape = [&]( const ShapeItem & it ) {
			Shape * sh = it.sh;
			if ( !sh || sh->verts.isEmpty() )
				return;
			const bool has32 = !sh->indices32.isEmpty();
			const std::size_t idxCnt = has32 ? std::size_t( sh->indices32.size() ) : std::size_t( sh->triangles.size() ) * 3u;
			if ( idxCnt < 3u )
				return;

			WwVkPresent::PathTraceMesh pm {};
			pm.verts = &( sh->verts[0][0] );
			pm.vertCount = std::size_t( sh->verts.size() );
			if ( sh->norms.size() == sh->verts.size() )
				pm.norms = &( sh->norms[0][0] );
			if ( sh->tangents.size() == sh->verts.size() && sh->bitangents.size() == sh->verts.size() ) {
				pm.tangents = &( sh->tangents[0][0] );
				pm.bitangents = &( sh->bitangents[0][0] );
			}
			if ( !sh->coords.isEmpty() && sh->coords[0].size() == sh->verts.size() )
				pm.uv0 = &( sh->coords[0][0][0] );
			const auto * sp = sh->wwShaderLighting();
			const auto * lsp = sh->wwLightingShader();
			const bool useVertCols = ( lsp ? lsp->hasVertexColors : ( sp ? sp->hasVertexColors : false ) );
			if ( useVertCols && sh->colors.size() == sh->verts.size() ) {
				ptColorBufs.emplace_back( std::size_t( sh->colors.size() ) * 4u );
				float * dstC = ptColorBufs.back().data();
				for ( int vi = 0; vi < sh->colors.size(); vi++ ) {
					dstC[vi * 4 + 0] = sh->colors[vi][0];
					dstC[vi * 4 + 1] = sh->colors[vi][1];
					dstC[vi * 4 + 2] = sh->colors[vi][2];
					dstC[vi * 4 + 3] = sh->colors[vi][3];
				}
				pm.colors = dstC;
			}
			if ( has32 )
				pm.indices32 = sh->indices32.constData();
			else
				pm.indices = reinterpret_cast<const std::uint16_t *>( sh->triangles.constData() );
			pm.indexCount = idxCnt;

			const Matrix4 wt = sh->worldTrans().toMatrix4();
			pm.hasTransform = true;
			std::memcpy( pm.transform, wt.data(), sizeof( pm.transform ) );

			std::uint32_t mFlags = it.ast.twoSided ? 1u : 0u;
			const NifModel * ptNif = scene->nifModel;
			if ( sp ) {
				pm.mat.uvScale[0] = ( std::fabs( sp->uvScale.x ) > 1e-6f ) ? sp->uvScale.x : 1.0f;
				pm.mat.uvScale[1] = ( std::fabs( sp->uvScale.y ) > 1e-6f ) ? sp->uvScale.y : 1.0f;
				pm.mat.uvOffset[0] = sp->uvOffset.x;
				pm.mat.uvOffset[1] = sp->uvOffset.y;
			}
			// Extract PBR material constants + BaseColor/RMAOS/Normal/Emissive textures from PBRM or legacy BSLightingShaderProperty
			if ( sp && sp->pbrmValid ) {
				const auto & m = sp->pbrm;
				if ( m.twoSided )
					mFlags |= 1u;
				pm.mat.baseWeight = m.baseWeight;
				pm.mat.coatParams[0] = m.coatWeight;
				pm.mat.coatParams[1] = m.coatRoughness;
				pm.mat.coatParams[2] = m.coatIor;
				pm.mat.coatParams[3] = m.coatDarkening;
				pm.mat.coatColor[0] = srgbToLinearScalar( m.coatColor[0] );
				pm.mat.coatColor[1] = srgbToLinearScalar( m.coatColor[1] );
				pm.mat.coatColor[2] = srgbToLinearScalar( m.coatColor[2] );
				pm.mat.fuzzColor[0] = srgbToLinearScalar( m.fuzzColor[0] );
				pm.mat.fuzzColor[1] = srgbToLinearScalar( m.fuzzColor[1] );
				pm.mat.fuzzColor[2] = srgbToLinearScalar( m.fuzzColor[2] );
				pm.mat.fuzzWeight = m.fuzzWeight;
				pm.mat.specularIorMax = m.specularIorMax;
				if ( m.isV7 ) {
					// Wave 279: Canonical 6-slot v7 routing table in Path Tracer (slots 0..5 -> base/normal/rmaos/emissive/tex4/tex5)
					std::uint64_t * slotHandles[6] = {
						&pm.mat.baseTexHandle, &pm.mat.normalTexHandle, &pm.mat.rmaosTexHandle,
						&pm.mat.emissiveTexHandle, &pm.mat.extraTex4Handle, &pm.mat.extraTex5Handle
					};
					for ( int ti = 0; ti < PbrmMaterial::kV7MaxTextures; ti++ ) {
						if ( ptNif && ti < m.v7TextureCount && m.v7Textures[ti].enabled && !m.v7Textures[ti].lookupPath.isEmpty() )
							*slotHandles[ti] = directTexForPath( ptNif, m.v7Textures[ti].lookupPath, false );
					}
					std::memcpy( pm.mat.v7Routing0, m.v7Routing0, sizeof( pm.mat.v7Routing0 ) );
					std::memcpy( pm.mat.v7Routing1, m.v7Routing1, sizeof( pm.mat.v7Routing1 ) );
					const bool hasBaseRoute = ( ( m.v7Routing0[1] & 0xFFu ) != 0xFFu );
					const bool hasOpRoute   = ( ( ( m.v7Routing0[1] >> 8u ) & 0xFFu ) != 0xFFu );
					const bool hasEmColRoute = ( ( m.v7Routing0[3] & 0xFFu ) != 0xFFu );
					const float tintR = srgbToLinearScalar( m.baseColorTint[0] );
					const float tintG = srgbToLinearScalar( m.baseColorTint[1] );
					const float tintB = srgbToLinearScalar( m.baseColorTint[2] );
					if ( hasBaseRoute ) {
						pm.mat.baseColor[0] = tintR;
						pm.mat.baseColor[1] = tintG;
						pm.mat.baseColor[2] = tintB;
					} else {
						pm.mat.baseColor[0] = srgbToLinearScalar( m.baseColorRGB[0] ) * tintR;
						pm.mat.baseColor[1] = srgbToLinearScalar( m.baseColorRGB[1] ) * tintG;
						pm.mat.baseColor[2] = srgbToLinearScalar( m.baseColorRGB[2] ) * tintB;
					}
					pm.mat.opacity = m.opacity * m.globalOpacity;
					if ( m.composition == 1 && hasOpRoute && !m.alphaSourceConstant ) {
						mFlags |= 4096u;
						pm.mat.alphaThreshold = std::clamp( m.alphaThreshold, 0.0f, 1.0f );
					}
					const float emisMask = ( ( ( m.v7Routing0[3] >> 8u ) & 0xFFu ) != 0xFFu ) ? 1.0f : m.emissiveMask;
					if ( hasEmColRoute ) {
						pm.mat.emissive[0] = m.emissiveIntensity * emisMask;
						pm.mat.emissive[1] = m.emissiveIntensity * emisMask;
						pm.mat.emissive[2] = m.emissiveIntensity * emisMask;
					} else {
						pm.mat.emissive[0] = srgbToLinearScalar( m.emissiveRGB[0] ) * m.emissiveIntensity * emisMask;
						pm.mat.emissive[1] = srgbToLinearScalar( m.emissiveRGB[1] ) * m.emissiveIntensity * emisMask;
						pm.mat.emissive[2] = srgbToLinearScalar( m.emissiveRGB[2] ) * m.emissiveIntensity * emisMask;
					}
					pm.mat.roughness = std::clamp( m.roughness, 0.045f, 1.0f );
					pm.mat.metallic = std::clamp( m.metallic, 0.0f, 1.0f );
					pm.mat.specWeight = std::clamp( m.specularWeight, 0.0f, 2.0f );
					pm.mat.ior = m.specularIor > 1.0f ? m.specularIor : 1.5f;
					pm.mat.specTint[0] = srgbToLinearScalar( m.specularTint[0] );
					pm.mat.specTint[1] = srgbToLinearScalar( m.specularTint[1] );
					pm.mat.specTint[2] = srgbToLinearScalar( m.specularTint[2] );
					pm.mat.normalStrength = std::clamp( m.normalStrength, 0.0f, 4.0f );
					pm.mat.ao = std::clamp( m.ao, 0.0f, 1.0f );
				} else {
					if ( ptNif && m.baseColor.enabled && !m.overrideColor && !m.baseColor.lookupPath.isEmpty() ) {
						pm.mat.baseTexHandle = directTexForPath( ptNif, m.baseColor.lookupPath, false );
						if ( pm.mat.baseTexHandle != 0u )
							mFlags |= 2u;
					}
					if ( ptNif && m.rmaos.enabled && !m.rmaos.lookupPath.isEmpty() ) {
						pm.mat.rmaosTexHandle = directTexForPath( ptNif, m.rmaos.lookupPath, false );
						if ( pm.mat.rmaosTexHandle != 0u ) {
							mFlags |= 4u;
							if ( !m.overrideRoughness )
								mFlags |= 256u;
							if ( !m.overrideMetallic )
								mFlags |= 512u;
							if ( !m.overrideAo )
								mFlags |= 1024u;
							if ( !m.overrideSpecularWeight && m.alphaCarries == QLatin1String( "Specular Weight" ) )
								mFlags |= 128u;
						}
					}
					if ( ptNif && m.normal.enabled && !m.overrideNormal && !m.normal.lookupPath.isEmpty() ) {
						pm.mat.normalTexHandle = directTexForPath( ptNif, m.normal.lookupPath, false );
						if ( pm.mat.normalTexHandle != 0u )
							mFlags |= 32u;
					}
					if ( ptNif && m.emissive.enabled && m.emissiveIntensity > 0.0f && !m.emissive.lookupPath.isEmpty()
						&& ( !m.overrideEmissiveColor || !m.overrideEmissiveMask ) )
					{
						pm.mat.emissiveTexHandle = directTexForPath( ptNif, m.emissive.lookupPath, false );
						if ( pm.mat.emissiveTexHandle != 0u ) {
							if ( !m.overrideEmissiveColor )
								mFlags |= 64u;
							if ( !m.overrideEmissiveMask )
								mFlags |= 2048u;
						}
					}
					if ( ( mFlags & 2u ) != 0u ) {
						pm.mat.baseColor[0] = pm.mat.baseColor[1] = pm.mat.baseColor[2] = 1.0f;
					} else {
						pm.mat.baseColor[0] = srgbToLinearScalar( m.baseColorRGB[0] );
						pm.mat.baseColor[1] = srgbToLinearScalar( m.baseColorRGB[1] );
						pm.mat.baseColor[2] = srgbToLinearScalar( m.baseColorRGB[2] );
					}
					pm.mat.opacity = m.opacity * m.globalOpacity;
					if ( m.composition == 1 && ( mFlags & 2u ) != 0u && !m.overrideOpacity && !m.alphaSourceConstant ) {
						mFlags |= 4096u;
						pm.mat.alphaThreshold = std::clamp( m.alphaThreshold, 0.0f, 1.0f );
					}
					const float emisMask = ( ( mFlags & 2048u ) != 0u ) ? 1.0f : m.emissiveMask;
					if ( ( mFlags & 64u ) != 0u ) {
						pm.mat.emissive[0] = m.emissiveIntensity * emisMask;
						pm.mat.emissive[1] = m.emissiveIntensity * emisMask;
						pm.mat.emissive[2] = m.emissiveIntensity * emisMask;
					} else {
						pm.mat.emissive[0] = srgbToLinearScalar( m.emissiveRGB[0] ) * m.emissiveIntensity * emisMask;
						pm.mat.emissive[1] = srgbToLinearScalar( m.emissiveRGB[1] ) * m.emissiveIntensity * emisMask;
						pm.mat.emissive[2] = srgbToLinearScalar( m.emissiveRGB[2] ) * m.emissiveIntensity * emisMask;
					}
					pm.mat.roughness = std::clamp( m.roughness, 0.045f, 1.0f );
					pm.mat.metallic = std::clamp( m.metallic, 0.0f, 1.0f );
					pm.mat.specWeight = std::clamp( m.specularWeight, 0.0f, 2.0f );
					pm.mat.ior = m.specularIor > 1.0f ? m.specularIor : 1.5f;
					pm.mat.specTint[0] = srgbToLinearScalar( m.specularTint[0] );
					pm.mat.specTint[1] = srgbToLinearScalar( m.specularTint[1] );
					pm.mat.specTint[2] = srgbToLinearScalar( m.specularTint[2] );
					pm.mat.normalStrength = std::clamp( m.normalStrength, 0.0f, 4.0f );
					pm.mat.ao = std::clamp( m.ao, 0.0f, 1.0f );
				}
			} else if ( lsp ) {
				if ( ptNif ) {
					const QString diffPath = lsp->fileName( 0 );
					if ( !diffPath.isEmpty() ) {
						pm.mat.baseTexHandle = directTexForPath( ptNif, diffPath, false );
						if ( pm.mat.baseTexHandle != 0u )
							mFlags |= 2u;
					}
					const QString specPath = lsp->fileName( 7 );
					if ( !specPath.isEmpty() ) {
						pm.mat.rmaosTexHandle = directTexForPath( ptNif, specPath, false );
						if ( pm.mat.rmaosTexHandle != 0u )
							mFlags |= 16u;
					}
					const QString normPath = lsp->fileName( 1 );
					if ( !normPath.isEmpty() ) {
						pm.mat.normalTexHandle = directTexForPath( ptNif, normPath, false );
						if ( pm.mat.normalTexHandle != 0u )
							mFlags |= 32u;
					}
					if ( lsp->hasGlowMap && lsp->hasEmittance && lsp->emissiveMult > 0.0f ) {
						const QString glowPath = lsp->fileName( 2 );
						if ( !glowPath.isEmpty() ) {
							pm.mat.emissiveTexHandle = directTexForPath( ptNif, glowPath, false );
							if ( pm.mat.emissiveTexHandle != 0u )
								mFlags |= 64u;
						}
					}
				}
				const float tintMax = std::max( { lsp->tintColor.red(), lsp->tintColor.green(), lsp->tintColor.blue() } );
				if ( lsp->hasTintColor && tintMax > 1e-3f ) {
					pm.mat.baseColor[0] = srgbToLinearScalar( lsp->tintColor.red() );
					pm.mat.baseColor[1] = srgbToLinearScalar( lsp->tintColor.green() );
					pm.mat.baseColor[2] = srgbToLinearScalar( lsp->tintColor.blue() );
				} else if ( ( mFlags & 2u ) != 0u ) {
					pm.mat.baseColor[0] = 1.0f;
					pm.mat.baseColor[1] = 1.0f;
					pm.mat.baseColor[2] = 1.0f;
				} else {
					pm.mat.baseColor[0] = 0.72f;
					pm.mat.baseColor[1] = 0.72f;
					pm.mat.baseColor[2] = 0.72f;
				}
				pm.mat.opacity = lsp->alpha;
				if ( ( it.ast.alphaFlags & 7 ) != 0 && ( mFlags & 2u ) != 0u ) {
					mFlags |= 4096u;
					pm.mat.alphaThreshold = std::clamp( it.ast.alphaThreshold, 0.0f, 1.0f );
				}
				if ( lsp->hasEmittance && lsp->emissiveMult > 0.0f ) {
					pm.mat.emissive[0] = srgbToLinearScalar( lsp->emissiveColor.red() ) * lsp->emissiveMult;
					pm.mat.emissive[1] = srgbToLinearScalar( lsp->emissiveColor.green() ) * lsp->emissiveMult;
					pm.mat.emissive[2] = srgbToLinearScalar( lsp->emissiveColor.blue() ) * lsp->emissiveMult;
				}
				const float smooth = ( lsp->specularGloss > 1.0f )
					? std::clamp( std::log2( lsp->specularGloss ) * ( 1.0f / 8.0f ), 0.0f, 1.0f )
					: std::clamp( lsp->specularGloss, 0.0f, 1.0f );
				pm.mat.roughness = std::clamp( 1.0f - smooth, 0.045f, 1.0f );
				pm.mat.metallic = 0.0f;
				pm.mat.specWeight = std::clamp( lsp->specularStrength, 0.0f, 4.0f );
				pm.mat.ior = 1.5f;
				const float scMax = std::max( { lsp->specularColor.red(), lsp->specularColor.green(), lsp->specularColor.blue() } );
				if ( scMax > 1e-3f ) {
					pm.mat.specTint[0] = srgbToLinearScalar( lsp->specularColor.red() );
					pm.mat.specTint[1] = srgbToLinearScalar( lsp->specularColor.green() );
					pm.mat.specTint[2] = srgbToLinearScalar( lsp->specularColor.blue() );
				}
			} else {
				pm.mat.baseColor[0] = 0.72f;
				pm.mat.baseColor[1] = 0.72f;
				pm.mat.baseColor[2] = 0.72f;
				pm.mat.roughness = 0.55f;
				pm.mat.metallic = 0.0f;
			}
			pm.mat.flags = mFlags;

			const std::uintptr_t shKey = reinterpret_cast<std::uintptr_t>( sh );
			ptHash = fnv1a64( &shKey, sizeof( shKey ), ptHash );
			ptHash = fnv1a64( &pm.vertCount, sizeof( pm.vertCount ), ptHash );
			ptHash = fnv1a64( &pm.indexCount, sizeof( pm.indexCount ), ptHash );
			ptHash = fnv1a64( pm.transform, sizeof( pm.transform ), ptHash );
			ptHash = fnv1a64( &pm.mat, sizeof( pm.mat ), ptHash );
			if ( sh->wwGpuSkinned() && !sh->wwBoneTransforms().empty() ) {
				const auto & bt = sh->wwBoneTransforms();
				ptHash = fnv1a64( bt.data(), bt.size() * sizeof( bt[0] ), ptHash );
			}
			ptMeshes.push_back( pm );
			ptMeshShapes.push_back( sh );
		};

		for ( const ShapeItem & it : opaque )
			appendPtShape( it );
		for ( const ShapeItem & it : blended )
			appendPtShape( it );

		// Wave 278O/R: Skin animated skeletal vertices AND normals into BLAS buffers when pose/scene hash changes.
		static std::uint64_t sLastPtSkinHash = 0;
		if ( ptHash != sLastPtSkinHash ) {
			for ( std::size_t mi = 0; mi < ptMeshes.size(); mi++ ) {
				const Shape * sh = ptMeshShapes[mi];
				if ( sh && sh->wwGpuSkinned() ) {
					const int vc = sh->verts.size();
					const bool hasN = ( sh->norms.size() == vc );
					const bool hasTB = ( sh->tangents.size() == vc && sh->bitangents.size() == vc );
					ptVertBufs.emplace_back( std::size_t( vc ) * 3u );
					float * dstV = ptVertBufs.back().data();
					float * dstN = nullptr;
					float * dstT = nullptr;
					float * dstB = nullptr;
					if ( hasN ) {
						ptNormBufs.emplace_back( std::size_t( vc ) * 3u );
						dstN = ptNormBufs.back().data();
					}
					if ( hasTB ) {
						ptTanBufs.emplace_back( std::size_t( vc ) * 3u );
						ptBitanBufs.emplace_back( std::size_t( vc ) * 3u );
						dstT = ptTanBufs.back().data();
						dstB = ptBitanBufs.back().data();
					}
					for ( int vi = 0; vi < vc; vi++ ) {
						const Vector3 sv = sh->skinVertex( vi, sh->verts[vi] );
						dstV[vi * 3 + 0] = sv[0];
						dstV[vi * 3 + 1] = sv[1];
						dstV[vi * 3 + 2] = sv[2];
						if ( dstN ) {
							Vector3 sn = sh->skinVertex( vi, sh->verts[vi] + sh->norms[vi] ) - sv;
							const float nl = sn.length();
							if ( nl > 1e-6f ) sn /= nl;
							else sn = sh->norms[vi];
							dstN[vi * 3 + 0] = sn[0];
							dstN[vi * 3 + 1] = sn[1];
							dstN[vi * 3 + 2] = sn[2];
						}
						if ( dstT && dstB ) {
							Vector3 st = sh->skinVertex( vi, sh->verts[vi] + sh->tangents[vi] ) - sv;
							const float tl = st.length();
							if ( tl > 1e-6f ) st /= tl;
							else st = sh->tangents[vi];
							dstT[vi * 3 + 0] = st[0]; dstT[vi * 3 + 1] = st[1]; dstT[vi * 3 + 2] = st[2];
							Vector3 sb = sh->skinVertex( vi, sh->verts[vi] + sh->bitangents[vi] ) - sv;
							const float bl = sb.length();
							if ( bl > 1e-6f ) sb /= bl;
							else sb = sh->bitangents[vi];
							dstB[vi * 3 + 0] = sb[0]; dstB[vi * 3 + 1] = sb[1]; dstB[vi * 3 + 2] = sb[2];
						}
					}
					ptMeshes[mi].verts = dstV;
					if ( dstN )
						ptMeshes[mi].norms = dstN;
					if ( dstT && dstB ) {
						ptMeshes[mi].tangents = dstT;
						ptMeshes[mi].bitangents = dstB;
					}
				}
			}
			sLastPtSkinHash = ptHash;
		}

		static const float kPtGroundVerts[12] = { -1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f };
		static const float kPtGroundNorms[12] = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
		static const std::uint16_t kPtGroundIdx[6] = { 0, 1, 2, 0, 2, 3 };
		if ( wwLookdevGround() ) {
			WwVkPresent::PathTraceMesh gpm {};
			gpm.verts = kPtGroundVerts;
			gpm.norms = kPtGroundNorms;
			gpm.vertCount = 4u;
			gpm.indices = kPtGroundIdx;
			gpm.indexCount = 6u;
			Transform gt;
			gt.scale = directGroundPlaneHalf( scene );
			gt.translation = Vector3( 0.0f, 0.0f, -0.05f );
			const Matrix4 gwt = gt.toMatrix4();
			gpm.hasTransform = true;
			std::memcpy( gpm.transform, gwt.data(), sizeof( gpm.transform ) );
			float grgb[3] = { 0.34f, 0.35f, 0.37f };
			wwLookdevGroundColor( grgb );
			gpm.mat.baseColor[0] = srgbToLinearScalar( grgb[0] );
			gpm.mat.baseColor[1] = srgbToLinearScalar( grgb[1] );
			gpm.mat.baseColor[2] = srgbToLinearScalar( grgb[2] );
			gpm.mat.opacity = 1.0f;
			gpm.mat.roughness = 0.85f;
			gpm.mat.metallic = 0.0f;
			gpm.mat.specWeight = 0.35f;
			gpm.mat.ior = 1.5f;
			gpm.mat.flags = 1u;
			ptHash = fnv1a64( gpm.transform, sizeof( gpm.transform ), ptHash );
			ptHash = fnv1a64( &gpm.mat, sizeof( gpm.mat ), ptHash );
			ptMeshes.push_back( gpm );
		}

		std::string ptWhy;
		if ( !ptMeshes.empty() && WwVkPresent::directPathTraceSetScene( ptHash, ptMeshes.data(), ptMeshes.size(), ptWhy ) ) {
			// If A|B split view is enabled in Path Traced mode, rasterize the Flat channel left half first
			bool splitBaseOk = true;
			if ( ptSplitOn ) {
				if ( WwVkPresent::directBegin( clearRgba, why ) ) {
					if ( globalUbo.cubeBgndMipLevel >= 0 && proj( 3, 3 ) == 0.0f )
						emitDirectSkybox( scene, globalUbo, why );
					for ( const ShapeItem & it : opaque )
						emitDirectShape( scene, it.sh, globalUbo, it.ast, it.twin, why );
					for ( const ShapeItem & it : blended )
						emitDirectShape( scene, it.sh, globalUbo, it.ast, it.twin, why );
					splitBaseOk = WwVkPresent::directEnd( why );
				} else {
					splitBaseOk = false;
				}
			}

			if ( splitBaseOk ) {
				const float p00 = std::max( std::fabs( proj.data()[0] ), 1e-4f );
				const float p11 = std::max( std::fabs( proj.data()[5] ), 1e-4f );
				const float halfW = 1.0f / p00;
				const float halfH = 1.0f / p11;
				const Matrix4 invV = viewMat.inverted();
				const float * iv = invV.data();

				WwVkPresent::PathTraceFrame ptFrame {};
				ptFrame.camPos[0] = iv[12]; ptFrame.camPos[1] = iv[13]; ptFrame.camPos[2] = iv[14];
				ptFrame.camForward[0] = -iv[8];  ptFrame.camForward[1] = -iv[9];  ptFrame.camForward[2] = -iv[10];
				ptFrame.camRight[0]   =  iv[0] * halfW; ptFrame.camRight[1]   =  iv[1] * halfW; ptFrame.camRight[2]   =  iv[2] * halfW;
				// Negate worldUp for bottom-up ViewSlot::color (vkPart flips Y onto swapchain -> right-side-up & 1:1 with overlays)
				ptFrame.camUp[0]      = -iv[4] * halfH; ptFrame.camUp[1]      = -iv[5] * halfH; ptFrame.camUp[2]      = -iv[6] * halfH;
				ptFrame.exposure = std::max( wwSceneExposureScale(), 0.05f );
				ptFrame.tonemapMode = static_cast<std::uint32_t>( wwSceneViewTransform() );
				fillDirectPathTraceSky( ptView, ptFrame );
				ptFrame.bounces = ( ptView && ptView->property( "wwPtBounces" ).isValid() )
					? std::clamp( ptView->property( "wwPtBounces" ).toInt(), 1, 8 ) : 3;
				ptFrame.spp = ( ptView && ptView->property( "wwPtSpp" ).isValid() )
					? std::clamp( ptView->property( "wwPtSpp" ).toInt(), 1, 4 ) : 1;
				ptFrame.splitStartX = ptSplitOn ? std::max( 1, int( std::round( g_wwVkSplitX ) ) ) : 0;

				if ( WwVkPresent::directPathTraceDraw( ptFrame, ptWhy ) ) {
					ptRenderedFull = true;
					// Schedule fast progressive convergence while under 128 accumulated frames (2 ms timer: ~250-500 FPS -> <0.5 s to 128 SPP)
					if ( ptView && WwVkPresent::directPathTraceFrames() < 128u ) {
						QPointer<GLView> safeView( ptView );
						QTimer::singleShot( 2, ptView, [safeView]() {
							if ( safeView && safeView->property( "wwShadingMode" ).toInt() == 2 )
								safeView->update();
						} );
					}
				} else if ( !ptWhy.empty() ) {
					std::fprintf( stderr, "vk pathtrace fallback to raster: %s\n", ptWhy.c_str() );
				}
			}
		} else if ( !ptWhy.empty() ) {
			std::fprintf( stderr, "vk pathtrace scene fallback to raster: %s\n", ptWhy.c_str() );
		}
	}

	int totalSprites = 0;
	int boltsDrawn = 0;
	if ( !ptRenderedFull ) {
		if ( !WwVkPresent::directBegin( clearRgba, why ) )
			return false;

		if ( globalUbo.cubeBgndMipLevel >= 0 && proj( 3, 3 ) == 0.0f )
			emitDirectSkybox( scene, globalUbo, why );
		emitDirectGroundPlane( scene, globalUbo, why );

		for ( const ShapeItem & it : opaque )
			emitDirectShape( scene, it.sh, globalUbo, it.ast, it.twin, why );
		for ( const ShapeItem & it : blended )
			emitDirectShape( scene, it.sh, globalUbo, it.ast, it.twin, why );

		for ( Particles * p : particles )
			totalSprites += emitDirectParticles( scene, p, globalUbo, why );

		for ( ProcLightningController * pl : bolts ) {
			if ( emitDirectBolt( scene, pl, viewMat, globalUbo, why ) )
				boltsDrawn++;
		}
		scene->pendingBolts.clear();

		if ( !WwVkPresent::directEnd( why ) )
			return false;

		// Wave 271+272: Draw far tree impostor cards in Flat / Wireframe / Direct views too (insideHdr==hdrFrame==false)
		if ( !scene->selecting )
			wwCellFarLodCards( scene, false, false );

		// Wave 238A + 272: Draw .lodh camera-facing additive Gaussian light dot sprites into ViewSlot (zero GL).
		// In full Flat channel inspection mode, only draw light dots when inspecting Emissive (channel 6).
		if ( !scene->selecting && !( g_wwVkSplitX >= 1.0e8f && g_wwVkFlatChannel != 6 )
			&& wwCellFarDotsHasLodh( scene->nifModel ) )
			wwCellFarDotsDraw( scene );
	} else {
		scene->pendingBolts.clear();
	}

	if ( !scene->selecting ) {
		WwVkPresent::edOvlBegin( proj.data(), scene->currentGLPointSize );
		scene->vkEdOvlActive = true;
		scene->drawGrid();
		scene->drawOverlays();
		scene->vkEdOvlActive = false;
		std::string ovlWhy;
		WwVkPresent::edOvlFlush( ovlWhy );
	}

	// Unconditional first-frame (and on-change) telemetry
	static const NifModel * sLastModel = nullptr;
	static int sLastO = -1, sLastB = -1, sLastP = -1, sLastSp = -1, sLastBo = -1;
	const int nO = int( opaque.size() ), nB = int( blended.size() ), nP = int( particles.size() );
	if ( scene->nifModel != sLastModel || nO != sLastO || nB != sLastB
		|| nP != sLastP || totalSprites != sLastSp || boltsDrawn != sLastBo )
	{
		sLastModel = scene->nifModel;
		sLastO = nO; sLastB = nB; sLastP = nP; sLastSp = totalSprites; sLastBo = boltsDrawn;
		std::fprintf( stderr, "vk pure: painted %d shapes (%d opaque, %d blended), %d particles (%d sprites), %d bolts, 0 GL calls\n",
			nO + nB, nO, nB, nP, totalSprites, boltsDrawn );
		std::fflush( stderr );
	}

	return true;
}
