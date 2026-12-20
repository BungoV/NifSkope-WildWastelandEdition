/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "hlodremesh.h"
#include "hlod_vk.h"
#include "lodgenbc7.h"
#include "features/far-lod/lodgenlayout.h"
#include "features/far-lod/lodhfile.h"
#include "xatlas/xatlas.h"

#include "ba2file.hpp"
#include "ddstxt16.hpp"
#include "data/niftypes.h"
#include "gamemanager.h"
#include "io/material.h"
#include "io/pbrmfile.h"
#include "meshoptimizer/src/meshoptimizer.h"
#include "model/nifmodel.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTextStream>
#include <QVector>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <list>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <string>
#include <queue>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{

static inline bool isFiniteVec3( const Vector3 & v )
{
	return std::isfinite( v[0] ) && std::isfinite( v[1] ) && std::isfinite( v[2] );
}

// ============================================================================
// 1. Minimal Resource Stack (Loose DataRoot + BA2 Archives) + Cross-Chunk LRU
// ============================================================================
struct GlobalHlodTexLru
{
	static constexpr size_t kMaxBytes = 1024ULL * 1024ULL * 1024ULL; // 1 GB bounded cross-chunk LRU
	struct Entry {
		std::shared_ptr<DDSTexture16> tex;
		size_t bytes = 0;
		std::list<std::string>::iterator lruIt;
	};
	std::mutex mtx;
	std::list<std::string> lru;
	std::unordered_map<std::string, Entry> map;
	size_t totalBytes = 0;

	static size_t estimateBytes( const std::shared_ptr<DDSTexture16> & tex )
	{
		if ( !tex )
			return 0;
		const size_t w = size_t( std::max( 1, tex->getWidth() ) );
		const size_t h = size_t( std::max( 1, tex->getHeight() ) );
		return ( w * h * 8ULL * 4ULL ) / 3ULL + 4096ULL;
	}

	bool get( const std::string & key, std::shared_ptr<DDSTexture16> & out )
	{
		std::lock_guard<std::mutex> lk( mtx );
		auto it = map.find( key );
		if ( it == map.end() )
			return false;
		lru.splice( lru.begin(), lru, it->second.lruIt );
		out = it->second.tex;
		return true;
	}

	void put( const std::string & key, const std::shared_ptr<DDSTexture16> & tex )
	{
		const size_t bytes = estimateBytes( tex );
		std::lock_guard<std::mutex> lk( mtx );
		auto it = map.find( key );
		if ( it != map.end() ) {
			totalBytes -= it->second.bytes;
			it->second.tex = tex;
			it->second.bytes = bytes;
			totalBytes += bytes;
			lru.splice( lru.begin(), lru, it->second.lruIt );
		} else {
			lru.push_front( key );
			map.emplace( key, Entry{ tex, bytes, lru.begin() } );
			totalBytes += bytes;
		}
		while ( totalBytes > kMaxBytes && lru.size() > 1 ) {
			const std::string & victim = lru.back();
			auto vit = map.find( victim );
			if ( vit != map.end() ) {
				totalBytes -= vit->second.bytes;
				map.erase( vit );
			}
			lru.pop_back();
		}
	}
};

static GlobalHlodTexLru & globalHlodTexLru()
{
	static GlobalHlodTexLru inst;
	return inst;
}

static inline quint8 classifyMacroSurfaceClass( const QString & matPath, const QString & tex0,
	bool isMetal, quint8 shapeCat )
{
	if ( shapeCat == 1 )
		return 3U; // rock
	if ( isMetal )
		return 2U; // metal
	const QString mp = ( matPath + QChar( ' ' ) + tex0 ).toLower();
	if ( mp.contains( QLatin1String( "rock" ) ) || mp.contains( QLatin1String( "cliff" ) )
		|| mp.contains( QLatin1String( "boulder" ) ) || mp.contains( QLatin1String( "rubble" ) ) )
		return 3U; // rock
	if ( mp.contains( QLatin1String( "wood" ) ) || mp.contains( QLatin1String( "plank" ) )
		|| mp.contains( QLatin1String( "shack" ) ) || mp.contains( QLatin1String( "barn" ) )
		|| mp.contains( QLatin1String( "timber" ) ) || mp.contains( QLatin1String( "lumber" ) )
		|| mp.contains( QLatin1String( "plywood" ) ) || mp.contains( QLatin1String( "shingle" ) )
		|| mp.contains( QLatin1String( "crate" ) ) )
		return 1U; // wood
	return 0U; // masonry / arch default
}

struct AssetStack
{
	QStringList dirs;
	std::vector<std::unique_ptr<BA2File>> ba2s;
	QHash<QString, std::shared_ptr<DDSTexture16>> texCache;
	QString cacheScopeKey;

	void init( const QString & dataRoot, const QStringList & resources )
	{
		QStringList scopeParts;
		auto addPath = [&]( const QString & p ) {
			if ( p.isEmpty() )
				return;
			QFileInfo fi( p );
			if ( fi.isDir() ) {
				const QString clean = QDir::cleanPath( p );
				dirs.append( clean );
				scopeParts.append( clean.toLower() );
				QDir d( p );
				const QStringList archives = d.entryList( QStringList() << QStringLiteral( "*.ba2" ), QDir::Files, QDir::Name );
				for ( const QString & a : archives ) {
					const QString lo = a.toLower();
					if ( lo.contains( QLatin1String( "texture" ) ) || lo.contains( QLatin1String( "material" ) )
						|| lo.contains( QLatin1String( "misc" ) ) ) {
						try {
							const QString fullA = d.filePath( a );
							const QByteArray u8 = fullA.toUtf8();
							ba2s.push_back( std::make_unique<BA2File>( u8.constData() ) );
						} catch ( ... ) {
						}
					}
				}
			} else if ( fi.isFile() && p.endsWith( QLatin1String( ".ba2" ), Qt::CaseInsensitive ) ) {
				try {
					scopeParts.append( QDir::cleanPath( p ).toLower() );
					const QByteArray u8 = p.toUtf8();
					ba2s.push_back( std::make_unique<BA2File>( u8.constData() ) );
				} catch ( ... ) {
				}
			}
		};
		for ( const QString & r : resources )
			addPath( r );
		if ( !dataRoot.isEmpty() )
			addPath( dataRoot );
		// Wave 158C: If --data-root was omitted or points to a non-existent default (e.g. DataUnpacked),
		// automatically pull all active GameManager folders/archives (registered via --resource or settings)!
		if ( dirs.isEmpty() && ba2s.empty() ) {
			QStringList gmFolders = Game::GameManager::folders( Game::FALLOUT_4 );
			if ( gmFolders.isEmpty() )
				gmFolders = Game::GameManager::folders( Game::FALLOUT_76 );
			for ( const QString & f : gmFolders )
				addPath( f );
		}
		cacheScopeKey = scopeParts.join( QChar( ';' ) );
	}

	static QString normalizeRel( QString p, const char * prefix, const char * ext )
	{
		p = p.trimmed();
		p.replace( QChar( '\\' ), QChar( '/' ) );
		while ( p.startsWith( QChar( '/' ) ) )
			p.remove( 0, 1 );
		if ( p.startsWith( QLatin1String( "data/" ), Qt::CaseInsensitive ) )
			p.remove( 0, 5 );
		const QString pref = QString::fromLatin1( prefix ) + QChar( '/' );
		if ( !p.isEmpty() && !p.startsWith( pref, Qt::CaseInsensitive ) )
			p.prepend( pref );
		if ( ext && *ext && !p.endsWith( QLatin1String( ext ), Qt::CaseInsensitive ) )
			p.append( QLatin1String( ext ) );
		return p;
	}

	bool readFile( const QString & relPath, const char * prefix, const char * ext, QByteArray & out ) const
	{
		if ( relPath.trimmed().isEmpty() )
			return false;
		// Wave 158: Support direct absolute paths (e.g. cascaded child .lodh sibling .pbrm/.dds atlases!)
		const QString trimmed = relPath.trimmed();
		if ( QFileInfo( trimmed ).isAbsolute() ) {
			QFile af( trimmed );
			if ( af.exists() && af.open( QIODevice::ReadOnly ) ) {
				out = af.readAll();
				return !out.isEmpty();
			}
			return false;
		}
		const QString rel = normalizeRel( relPath, prefix, ext );
		for ( const QString & dir : dirs ) {
			const QString full = dir + QChar( '/' ) + rel;
			QFile f( full );
			if ( f.exists() && f.open( QIODevice::ReadOnly ) ) {
				out = f.readAll();
				return !out.isEmpty();
			}
		}
		const QByteArray key = rel.toLower().toUtf8();
		const std::string_view sv( key.constData(), size_t( key.size() ) );
		for ( const auto & ba2 : ba2s ) {
			if ( !ba2 )
				continue;
			if ( ba2->findFile( sv ) ) {
				try {
					BA2File::UCharArray buf;
					ba2->extractFile( buf, sv );
					if ( buf.size > 0 ) {
						out = QByteArray( reinterpret_cast<const char *>( buf.data ), int( buf.size ) );
						return true;
					}
				} catch ( ... ) {
				}
			}
		}
		return false;
	}

	// Pass noSRGBExpand=true for diffuse/palette textures so BC1_UNORM_SRGB output never double-darkens!
	// Cap non-palette textures at <= 256px via DDS mipOffset (64x RAM cut: 40 GB -> < 600 MB in Boston!).
	// Wave 158: Thread-safe lookup + bounded <= 1 GB cross-chunk LRU cache!
	std::shared_ptr<DDSTexture16> loadTextureThreadSafe( const QString & texPath, bool noSRGBExpand, bool isPalette = false ) const
	{
		if ( texPath.trimmed().isEmpty() )
			return {};
		const QString trimmed = texPath.trimmed();
		const bool isAbs = QFileInfo( trimmed ).isAbsolute();
		const QString rel = isAbs ? QDir::cleanPath( trimmed ).toLower() : normalizeRel( trimmed, "textures", ".dds" ).toLower();
		const QString qKey = ( isAbs ? QStringLiteral( "abs|" ) : ( cacheScopeKey + QChar( '|' ) ) ) + rel
			+ ( noSRGBExpand ? QStringLiteral( "|raw" ) : QStringLiteral( "|lin" ) )
			+ ( isPalette ? QStringLiteral( "|pal" ) : QString() );
		const std::string key = qKey.toStdString();
		std::shared_ptr<DDSTexture16> tex;
		if ( globalHlodTexLru().get( key, tex ) )
			return tex;
		QByteArray bytes;
		const QString readTarget = isAbs ? trimmed : rel;
		if ( readFile( readTarget, "textures", ".dds", bytes ) && bytes.size() > 128 ) {
			int mipOffset = 0;
			const auto * raw = reinterpret_cast<const unsigned char *>( bytes.constData() );
			if ( !isPalette && std::memcmp( raw, "DDS ", 4 ) == 0 ) {
				auto le32 = [&]( int off ) -> quint32 {
					return quint32( raw[off] ) | ( quint32( raw[off + 1] ) << 8 )
						| ( quint32( raw[off + 2] ) << 16 ) | ( quint32( raw[off + 3] ) << 24 );
				};
				const quint32 h = le32( 12 );
				const quint32 w = le32( 16 );
				const quint32 mipCount = std::max<quint32>( 1U, le32( 28 ) );
				const quint32 maxDim = isAbs ? 1024U : 256U; // Keep cascaded child chunk atlases sharp (<=1024px)
				quint32 dim = std::max( w, h );
				while ( dim > maxDim && mipOffset + 1 < int( mipCount ) ) {
					dim >>= 1;
					mipOffset++;
				}
			}
			try {
				tex = std::make_shared<DDSTexture16>(
					raw, size_t( bytes.size() ), mipOffset, noSRGBExpand );
			} catch ( ... ) {
				tex.reset();
			}
		}
		if ( tex || !dirs.isEmpty() || !ba2s.empty() )
			globalHlodTexLru().put( key, tex );
		return tex;
	}

	std::shared_ptr<DDSTexture16> loadTexture( const QString & texPath, bool noSRGBExpand, bool isPalette = false )
	{
		return loadTextureThreadSafe( texPath, noSRGBExpand, isPalette );
	}
};

// ============================================================================
// 2. Source Scene Representation + 3D Median-Split BVH
// ============================================================================
struct SrcMaterial
{
	std::shared_ptr<DDSTexture16> diff;
	std::shared_ptr<DDSTexture16> nrm;
	std::shared_ptr<DDSTexture16> spec; // FO4 _s.dds or FO76 _l.dds
	std::shared_ptr<DDSTexture16> refl; // FO76 _r.dds (optional)
	std::shared_ptr<DDSTexture16> g2p;
	std::shared_ptr<DDSTexture16> rmaos; // Wave 123: source .pbrm RMAOS (optional)
	std::shared_ptr<DDSTexture16> glow;  // Wave 123: source emissive/glow map (optional)
	// Wave 145B: Deferred texture paths so NifModel is freed BEFORE decoding DDSTexture16s (cuts Boston peak RAM ~3x!)
	QString tex0Path, tex1Path, texSpecPath, texReflPath, g2pTexPath, texRmaosPath, texGlowPath;
	bool texLoaded = false;
	bool g2pFlag = false;
	float g2pScale = 1.0f;
	float smoothness = 0.5f;
	float specMult = 1.0f;
	bool isFo76Lighting = false;
	bool isPbrm = false;
	bool isLegacyMetal = false; // Wave 142B: conservative legacy .BGSM -> metallic heuristic
	bool isDecal = false;
	bool isAlphaTest = false; // Wave 137: alpha-cutout pass-through for obj-bakeonly buntings/fire escapes!
	bool ownEmit = false;
	Vector3 emitColor = Vector3( 0, 0, 0 );
	float emitMult = 0.0f;
	float roughConst = 0.82f;
	float metalConst = 0.0f;
	float aoConst = 1.0f;
	float specWConst = 1.0f;
	bool ovRough = false, ovMetal = false, ovAo = false, ovSpecW = false;
	quint8 macroClass = 0; // Wave 158: 0=masonry/arch, 1=wood, 2=metal, 3=rock
};

struct SrcTri
{
	Vector3 p[3];
	Vector3 n[3];
	Vector3 b[3]; // dP/du (Bitangent in FO4/FO76 convention, multiplied by normalMap.r)
	Vector3 t[3]; // dP/dv (Tangent in FO4/FO76 convention, multiplied by normalMap.g)
	Vector2 uv[3];
	Vector3 col[3];
	bool useVCol = false;
	int matId = 0;
	int clusterId = -1;  // Wave 145B: source cluster ID for Marmoset Match-by-Name ray isolation
	int protoId = -1;    // Wave 148: canonical repeated Prop/Rock prototype ID (>= 0 for shared-UV instancing)
	quint8 category = 0; // Wave 116+137: 0=Arch, 1=Rock, 2=Prop, 3=BakeOnly (projection-only, never voxelized!)
	quint64 xespKey = 0; // Wave 135: 0=static, else (parentFormId << 1) | opposite
	Vector3 faceN = Vector3( 0, 0, 1 ); // Wave 149B: precomputed unit face normal
	Vector3 bmin, bmax, centroid;
};

struct BvhNode
{
	Vector3 bmin, bmax;
	int left = -1;
	int right = -1;
	int first = 0;
	int count = 0;
};

struct TriBvh
{
	std::vector<SrcTri> tris;
	std::vector<int> order;
	std::vector<BvhNode> nodes;

	static inline float boxDistSq( const Vector3 & p, const Vector3 & bmin, const Vector3 & bmax )
	{
		float d2 = 0.0f;
		for ( int k = 0; k < 3; k++ ) {
			if ( p[k] < bmin[k] ) { const float d = bmin[k] - p[k]; d2 += d * d; }
			else if ( p[k] > bmax[k] ) { const float d = p[k] - bmax[k]; d2 += d * d; }
		}
		return d2;
	}

	static inline bool rayBox( const Vector3 & o, const Vector3 & invD, float tMin, float tMax,
		const Vector3 & bmin, const Vector3 & bmax )
	{
		for ( int k = 0; k < 3; k++ ) {
			const float t0 = ( bmin[k] - o[k] ) * invD[k];
			const float t1 = ( bmax[k] - o[k] ) * invD[k];
			const float lo = std::min( t0, t1 );
			const float hi = std::max( t0, t1 );
			tMin = std::max( tMin, lo );
			tMax = std::min( tMax, hi );
			if ( tMax < tMin )
				return false;
		}
		return true;
	}

	static inline bool rayBoxT( const Vector3 & o, const Vector3 & invD, float tMin, float tMax,
		const Vector3 & bmin, const Vector3 & bmax, float & outNear )
	{
		for ( int k = 0; k < 3; k++ ) {
			const float t0 = ( bmin[k] - o[k] ) * invD[k];
			const float t1 = ( bmax[k] - o[k] ) * invD[k];
			const float lo = std::min( t0, t1 );
			const float hi = std::max( t0, t1 );
			tMin = std::max( tMin, lo );
			tMax = std::min( tMax, hi );
			if ( tMax < tMin )
				return false;
		}
		outNear = tMin;
		return true;
	}

	static inline bool rayTri( const Vector3 & o, const Vector3 & d, float maxT, const SrcTri & tr,
		float & outT, float & outU, float & outV )
	{
		const Vector3 e1 = tr.p[1] - tr.p[0];
		const Vector3 e2 = tr.p[2] - tr.p[0];
		const Vector3 h = Vector3::crossproduct( d, e2 );
		const float a = Vector3::dotproduct( e1, h );
		if ( std::fabs( a ) < 1e-7f )
			return false;
		const float f = 1.0f / a;
		const Vector3 s = o - tr.p[0];
		const float u = f * Vector3::dotproduct( s, h );
		if ( u < -1e-4f || u > 1.0001f )
			return false;
		const Vector3 q = Vector3::crossproduct( s, e1 );
		const float v = f * Vector3::dotproduct( d, q );
		if ( v < -1e-4f || u + v > 1.0001f )
			return false;
		const float t = f * Vector3::dotproduct( e2, q );
		if ( t < 0.0f || t > maxT )
			return false;
		outT = t;
		outU = qBound( 0.0f, u, 1.0f );
		outV = qBound( 0.0f, v, 1.0f - outU );
		return true;
	}

	static inline Vector3 closestPointOnTri( const Vector3 & p, const SrcTri & tr, float & outU, float & outV )
	{
		const Vector3 a = tr.p[0], b = tr.p[1], c = tr.p[2];
		const Vector3 ab = b - a, ac = c - a, ap = p - a;
		const float d1 = Vector3::dotproduct( ab, ap );
		const float d2 = Vector3::dotproduct( ac, ap );
		if ( d1 <= 0.0f && d2 <= 0.0f ) { outU = 0.0f; outV = 0.0f; return a; }

		const Vector3 bp = p - b;
		const float d3 = Vector3::dotproduct( ab, bp );
		const float d4 = Vector3::dotproduct( ac, bp );
		if ( d3 >= 0.0f && d4 <= d3 ) { outU = 1.0f; outV = 0.0f; return b; }

		const float vc = d1 * d4 - d3 * d2;
		if ( vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f ) {
			const float den = d1 - d3;
			const float v = ( std::fabs( den ) > 1e-12f ) ? qBound( 0.0f, d1 / den, 1.0f ) : 0.0f;
			outU = v; outV = 0.0f;
			return a + ab * v;
		}

		const Vector3 cp = p - c;
		const float d5 = Vector3::dotproduct( ab, cp );
		const float d6 = Vector3::dotproduct( ac, cp );
		if ( d6 >= 0.0f && d5 <= d6 ) { outU = 0.0f; outV = 1.0f; return c; }

		const float vb = d5 * d2 - d1 * d6;
		if ( vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f ) {
			const float den = d2 - d6;
			const float w = ( std::fabs( den ) > 1e-12f ) ? qBound( 0.0f, d2 / den, 1.0f ) : 0.0f;
			outU = 0.0f; outV = w;
			return a + ac * w;
		}

		const float va = d3 * d6 - d5 * d4;
		if ( va <= 0.0f && ( d4 - d3 ) >= 0.0f && ( d5 - d6 ) >= 0.0f ) {
			const float den = ( d4 - d3 ) + ( d5 - d6 );
			const float w = ( std::fabs( den ) > 1e-12f ) ? qBound( 0.0f, ( d4 - d3 ) / den, 1.0f ) : 0.0f;
			outU = 1.0f - w; outV = w;
			return b + ( c - b ) * w;
		}

		const float sum = va + vb + vc;
		if ( std::fabs( sum ) <= 1e-12f ) {
			outU = 0.0f; outV = 0.0f;
			return a;
		}
		const float denom = 1.0f / sum;
		const float v = qBound( 0.0f, vb * denom, 1.0f );
		const float w = qBound( 0.0f, vc * denom, 1.0f - v );
		outU = v; outV = w;
		return a + ab * v + ac * w;
	}

	int buildNode( int first, int count )
	{
		const int idx = int( nodes.size() );
		nodes.push_back( BvhNode{} );
		Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f );
		Vector3 hi( -3.4e38f, -3.4e38f, -3.4e38f );
		Vector3 clo( 3.4e38f, 3.4e38f, 3.4e38f );
		Vector3 chi( -3.4e38f, -3.4e38f, -3.4e38f );
		for ( int i = 0; i < count; i++ ) {
			const SrcTri & tr = tris[size_t( order[size_t( first + i )] )];
			for ( int k = 0; k < 3; k++ ) {
				lo[k] = std::min( lo[k], tr.bmin[k] );
				hi[k] = std::max( hi[k], tr.bmax[k] );
				clo[k] = std::min( clo[k], tr.centroid[k] );
				chi[k] = std::max( chi[k], tr.centroid[k] );
			}
		}
		nodes[size_t( idx )].bmin = lo;
		nodes[size_t( idx )].bmax = hi;
		if ( count <= 6 ) {
			nodes[size_t( idx )].first = first;
			nodes[size_t( idx )].count = count;
			return idx;
		}
		const Vector3 ext = chi - clo;
		int axis = 0;
		if ( ext[1] > ext[axis] ) axis = 1;
		if ( ext[2] > ext[axis] ) axis = 2;
		const int mid = first + count / 2;
		std::nth_element( order.begin() + first, order.begin() + mid, order.begin() + first + count,
			[&]( int a, int b ) { return tris[size_t( a )].centroid[axis] < tris[size_t( b )].centroid[axis]; } );
		const int l = buildNode( first, mid - first );
		const int r = buildNode( mid, first + count - mid );
		nodes[size_t( idx )].left = l;
		nodes[size_t( idx )].right = r;
		return idx;
	}

	void build()
	{
		order.resize( tris.size() );
		std::iota( order.begin(), order.end(), 0 );
		nodes.clear();
		nodes.reserve( tris.size() * 2 );
		if ( !tris.empty() )
			buildNode( 0, int( tris.size() ) );
	}

	bool intersectRay( const Vector3 & o, const Vector3 & d, float maxT,
		int & outTri, float & outT, float & outU, float & outV ) const
	{
		if ( nodes.empty() )
			return false;
		const Vector3 invD(
			std::fabs( d[0] ) > 1e-12f ? ( 1.0f / d[0] ) : 1e12f,
			std::fabs( d[1] ) > 1e-12f ? ( 1.0f / d[1] ) : 1e12f,
			std::fabs( d[2] ) > 1e-12f ? ( 1.0f / d[2] ) : 1e12f );
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		bool hit = false;
		float bestT = maxT;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			if ( !rayBox( o, invD, 0.0f, bestT, n.bmin, n.bmax ) )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					float t, u, v;
					if ( rayTri( o, d, bestT, tris[size_t( ti )], t, u, v ) ) {
						bestT = t;
						outTri = ti;
						outT = t;
						outU = u;
						outV = v;
						hit = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				float tL = 0.0f, tR = 0.0f;
				const bool hitL = rayBoxT( o, invD, 0.0f, bestT, nodes[size_t( n.left )].bmin, nodes[size_t( n.left )].bmax, tL );
				const bool hitR = rayBoxT( o, invD, 0.0f, bestT, nodes[size_t( n.right )].bmin, nodes[size_t( n.right )].bmax, tR );
				if ( hitL && hitR ) {
					if ( tL < tR ) { stack[sp++] = n.right; stack[sp++] = n.left; }
					else           { stack[sp++] = n.left;  stack[sp++] = n.right; }
				} else if ( hitL ) {
					stack[sp++] = n.left;
				} else if ( hitR ) {
					stack[sp++] = n.right;
				}
			}
		}
		return hit;
	}

	// Simplygon-style CastFromOutside inward raycast: starts at inflated outer cage
	// (P + shellN * outerOffset) and shoots strictly inward along -shellN for t in [0, maxT].
	// Returns the FIRST (smallest t >= 0) front-facing hit (dot(shellN, srcFaceN) > 0.20),
	// falling back to the first any-facing inward hit only if no front-facing hit exists.
	bool intersectRayCastFromOutside( const Vector3 & P, const Vector3 & shellN,
		float outerOffset, float maxT, int & outTri, float & outU, float & outV,
		const std::vector<SrcMaterial> * mats = nullptr, bool * outDecalPrio = nullptr,
		bool outward = false, bool * outBakeOnlyHit = nullptr,
		int wantCluster = -1, quint64 wantXesp = 0ULL, bool * outIsoHit = nullptr,
		int * outBlendTri = nullptr, float * outBlendU = nullptr, float * outBlendV = nullptr,
		float * outBlendAlpha = nullptr,
		bool strictFrontFace = false, quint64 * outFrontRej = nullptr ) const
	{
		if ( outDecalPrio ) *outDecalPrio = false;
		if ( outBakeOnlyHit ) *outBakeOnlyHit = false;
		if ( outIsoHit ) *outIsoHit = false;
		if ( outBlendTri ) *outBlendTri = -1;
		if ( outBlendAlpha ) *outBlendAlpha = 0.0f;
		if ( nodes.empty() )
			return false;
		const Vector3 o = outward ? ( P - shellN * outerOffset ) : ( P + shellN * outerOffset );
		const Vector3 d = outward ? shellN : ( shellN * -1.0f );
		const Vector3 invD(
			std::fabs( d[0] ) > 1e-12f ? ( 1.0f / d[0] ) : 1e12f,
			std::fabs( d[1] ) > 1e-12f ? ( 1.0f / d[1] ) : 1e12f,
			std::fabs( d[2] ) > 1e-12f ? ( 1.0f / d[2] ) : 1e12f );
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		bool hasFront = false, hasIsoFront = false, hasDecal = false, hasBakeOnly = false, hasAny = false;
		float bestFrontT = maxT, bestIsoFrontT = maxT, bestDecalT = maxT, bestBakeOnlyT = maxT, bestAnyT = maxT;
		int fTri = -1, ifTri = -1, dTri = -1, bTri = -1, aTri = -1;
		float fU = 0, fV = 0, ifU = 0, ifV = 0, dU = 0, dV = 0, bU = 0, bV = 0, aU = 0, aV = 0;
		int blTri = -1; float blU = 0, blV = 0, blA = 0, bestBlT = maxT;
		constexpr float kDecalBand = 2.5f;
		constexpr float kBakeOnlyFrontBand = 40.0f;  // Wave 146: projecting exterior buntings/banners/fire-escapes/signs in front of wall
		constexpr float kBakeOnlyBehindBand = 12.0f; // Wave 146: recessed boards behind shell without leaking interior rooms
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			const float refFrontT = hasIsoFront ? bestIsoFrontT : bestFrontT;
			const float extraT = mats ? ( outward ? kBakeOnlyFrontBand : kBakeOnlyBehindBand ) : 0.0f;
			const float curMaxT = ( hasFront || hasIsoFront ) ? std::min( maxT, refFrontT + extraT ) : maxT;
			if ( !rayBox( o, invD, 0.0f, curMaxT, n.bmin, n.bmax ) )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					const SrcTri & tr = tris[size_t( ti )];
					float t, u, v;
					if ( !rayTri( o, d, curMaxT, tr, t, u, v ) )
						continue;
					// Wave 153: Marmoset Strict Front-Face Ray-Hit Rejection — reject opposing back-faces inside
					// BVH traversal on direct tight-cage passes so behind-dish truss pipes / back walls never win!
					if ( strictFrontFace && tr.category != 3 && Vector3::dotproduct( tr.faceN, shellN ) < 0.05f ) {
						if ( outFrontRej ) ( *outFrontRej )++;
						continue;
					}
					// Wave 137 + 145B: Alpha-cutout pass-through + Porter-Duff translucent overlay capture
					if ( mats && tr.matId >= 0 && size_t( tr.matId ) < mats->size() ) {
						const SrcMaterial & sm = (*mats)[size_t( tr.matId )];
						if ( ( tr.category == 3 || sm.isDecal ) && sm.isAlphaTest && sm.diff ) {
							const float hw0 = std::max( 0.0f, 1.0f - u - v );
							const float su = tr.uv[0][0] * hw0 + tr.uv[1][0] * u + tr.uv[2][0] * v;
							const float sv = tr.uv[0][1] * hw0 + tr.uv[1][1] * u + tr.uv[2][1] * v;
							const float alpha = sm.diff->getPixelT( su, sv, 0.0f )[3];
							if ( alpha <= 0.05f )
								continue;
							if ( alpha < 0.95f && outBlendTri ) {
								if ( t < bestBlT ) {
									bestBlT = t; blTri = ti; blU = u; blV = v; blA = alpha;
								}
								continue;
							}
							if ( tr.category == 3 && alpha < 0.5f )
								continue;
						}
					}
					const float ndot = Vector3::dotproduct( shellN, tr.faceN );
					if ( ndot > 0.20f || ( tr.category == 3 && std::fabs( ndot ) > 0.20f ) ) {
						if ( tr.category == 3 ) {
							if ( t < bestBakeOnlyT ) {
								bestBakeOnlyT = t;
								bTri = ti; bU = u; bV = v;
								hasBakeOnly = true;
							}
						} else {
							const bool isDec = ( mats && tr.matId >= 0 && size_t( tr.matId ) < mats->size()
								&& (*mats)[size_t( tr.matId )].isDecal );
							if ( isDec && t < bestDecalT ) {
								bestDecalT = t;
								dTri = ti; dU = u; dV = v;
								hasDecal = true;
							}
							const bool isoMatch = ( wantCluster >= 0 && tr.clusterId == wantCluster && tr.xespKey == wantXesp );
							if ( isoMatch && t < bestIsoFrontT ) {
								bestIsoFrontT = t;
								ifTri = ti; ifU = u; ifV = v;
								hasIsoFront = true;
							}
							if ( t < bestFrontT ) {
								bestFrontT = t;
								fTri = ti; fU = u; fV = v;
								hasFront = true;
							}
						}
					}
					if ( !hasFront && !hasIsoFront && t < bestAnyT ) {
						bestAnyT = t;
						aTri = ti; aU = u; aV = v;
						hasAny = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				float tL = 0.0f, tR = 0.0f;
				const bool hitL = rayBoxT( o, invD, 0.0f, curMaxT, nodes[size_t( n.left )].bmin, nodes[size_t( n.left )].bmax, tL );
				const bool hitR = rayBoxT( o, invD, 0.0f, curMaxT, nodes[size_t( n.right )].bmin, nodes[size_t( n.right )].bmax, tR );
				if ( hitL && hitR ) {
					if ( tL < tR ) { stack[sp++] = n.right; stack[sp++] = n.left; }
					else           { stack[sp++] = n.left;  stack[sp++] = n.right; }
				} else if ( hitL ) {
					stack[sp++] = n.left;
				} else if ( hitR ) {
					stack[sp++] = n.right;
				}
			}
		}
		const bool useIso = hasIsoFront;
		const float effFrontT = useIso ? bestIsoFrontT : bestFrontT;
		const bool anyFront = hasIsoFront || hasFront;
		if ( outBlendTri && blTri >= 0 && ( !anyFront || bestBlT <= effFrontT + kDecalBand ) ) {
			*outBlendTri = blTri;
			if ( outBlendU ) *outBlendU = blU;
			if ( outBlendV ) *outBlendV = blV;
			if ( outBlendAlpha ) *outBlendAlpha = blA;
		}
		// Wave 139 + 146: BakeOnly (category == 3: buntings, fire escapes, signs, plywood boards) gets asymmetric
		// exterior reach (+40u in front of wall for protruding balcony buntings/awnings, -12u behind shell for recessed
		// window boards without leaking interior rooms), while standard isDecal stays at +/-2.5u!
		const float bakeFrontDelta = outward ? ( bestBakeOnlyT - effFrontT ) : ( effFrontT - bestBakeOnlyT );
		if ( hasBakeOnly && ( !anyFront || ( bakeFrontDelta >= -kBakeOnlyBehindBand && bakeFrontDelta <= kBakeOnlyFrontBand ) ) ) {
			if ( outDecalPrio && anyFront )
				*outDecalPrio = true;
			if ( outBakeOnlyHit )
				*outBakeOnlyHit = true;
			outTri = bTri; outU = bU; outV = bV;
			return true;
		}
		// Wave 131: Marmoset Decal Priority — prefer Decal within +/-2.5u of wall!
		if ( hasDecal && ( !anyFront || bestDecalT <= effFrontT + kDecalBand ) ) {
			if ( outDecalPrio && anyFront && dTri != ( useIso ? ifTri : fTri ) && bestDecalT >= effFrontT - kDecalBand )
				*outDecalPrio = true;
			outTri = dTri; outU = dU; outV = dV;
			return true;
		}
		if ( useIso ) {
			if ( outIsoHit ) *outIsoHit = true;
			outTri = ifTri; outU = ifU; outV = ifV;
			return true;
		}
		if ( hasFront ) {
			outTri = fTri; outU = fU; outV = fV;
			return true;
		}
		if ( hasAny ) { outTri = aTri; outU = aU; outV = aV; return true; }
		return false;
	}

	// Wave 120 + 148: Zero-allocation early-out occlusion raycast (optional onlyClusterId for self-only proto AO).
	bool intersectAnyHit( const Vector3 & o, const Vector3 & d, float tMin, float tMax, int onlyClusterId = -1 ) const
	{
		if ( nodes.empty() )
			return false;
		const Vector3 invD(
			std::fabs( d[0] ) > 1e-12f ? ( 1.0f / d[0] ) : 1e12f,
			std::fabs( d[1] ) > 1e-12f ? ( 1.0f / d[1] ) : 1e12f,
			std::fabs( d[2] ) > 1e-12f ? ( 1.0f / d[2] ) : 1e12f );
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			if ( !rayBox( o, invD, tMin, tMax, n.bmin, n.bmax ) )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const SrcTri & tr = tris[size_t( order[size_t( n.first + i )] )];
					if ( onlyClusterId >= 0 && tr.clusterId != onlyClusterId )
						continue;
					float t, u, v;
					if ( rayTri( o, d, tMax, tr, t, u, v ) && t >= tMin )
						return true;
				}
			} else if ( sp + 2 <= 64 ) {
				stack[sp++] = n.left;
				stack[sp++] = n.right;
			}
		}
		return false;
	}

	// Wave 142A + 148: Closest-hit distance query (<= tMax) for distance-falloff AO & bent normals (optional self-only filter).
	bool intersectClosestDist( const Vector3 & o, const Vector3 & d, float tMin, float tMax, float & outDist, int onlyClusterId = -1 ) const
	{
		if ( nodes.empty() )
			return false;
		const Vector3 invD(
			std::fabs( d[0] ) > 1e-12f ? ( 1.0f / d[0] ) : 1e12f,
			std::fabs( d[1] ) > 1e-12f ? ( 1.0f / d[1] ) : 1e12f,
			std::fabs( d[2] ) > 1e-12f ? ( 1.0f / d[2] ) : 1e12f );
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		float bestT = tMax;
		bool hit = false;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			if ( !rayBox( o, invD, tMin, bestT, n.bmin, n.bmax ) )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const SrcTri & tr = tris[size_t( order[size_t( n.first + i )] )];
					if ( onlyClusterId >= 0 && tr.clusterId != onlyClusterId )
						continue;
					float t, u, v;
					if ( rayTri( o, d, bestT, tr, t, u, v ) && t >= tMin && t < bestT ) {
						bestT = t;
						hit = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				float tL = 0.0f, tR = 0.0f;
				const bool hitL = rayBoxT( o, invD, tMin, bestT, nodes[size_t( n.left )].bmin, nodes[size_t( n.left )].bmax, tL );
				const bool hitR = rayBoxT( o, invD, tMin, bestT, nodes[size_t( n.right )].bmin, nodes[size_t( n.right )].bmax, tR );
				if ( hitL && hitR ) {
					if ( tL < tR ) { stack[sp++] = n.right; stack[sp++] = n.left; }
					else           { stack[sp++] = n.left;  stack[sp++] = n.right; }
				} else if ( hitL ) {
					stack[sp++] = n.left;
				} else if ( hitR ) {
					stack[sp++] = n.right;
				}
			}
		}
		if ( hit ) outDist = bestT;
		return hit;
	}

	// Hermite edge raycast for Dual Contouring: shoots from air toward solid along dir,
	// returning the first hit point and outward-oriented unit face normal.
	bool intersectHermiteEdge( const Vector3 & o, const Vector3 & d, const Vector3 & outwardDir,
		float maxT, Vector3 & outPt, Vector3 & outNrm ) const
	{
		if ( nodes.empty() )
			return false;
		const Vector3 invD(
			std::fabs( d[0] ) > 1e-12f ? ( 1.0f / d[0] ) : 1e12f,
			std::fabs( d[1] ) > 1e-12f ? ( 1.0f / d[1] ) : 1e12f,
			std::fabs( d[2] ) > 1e-12f ? ( 1.0f / d[2] ) : 1e12f );
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		bool hasOut = false, hasAny = false;
		float bestOutT = maxT, bestAnyT = maxT;
		Vector3 oN( 0, 0, 1 ), aN( 0, 0, 1 );
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			const float curMaxT = hasOut ? bestOutT : maxT;
			if ( !rayBox( o, invD, 0.0f, curMaxT, n.bmin, n.bmax ) )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					const SrcTri & tr = tris[size_t( ti )];
					float t, u, v;
					if ( !rayTri( o, d, curMaxT, tr, t, u, v ) )
						continue;
					Vector3 fn = Vector3::crossproduct( tr.p[1] - tr.p[0], tr.p[2] - tr.p[0] );
					const float fl = fn.length();
					if ( fl <= 1e-8f )
						continue;
					fn *= ( 1.0f / fl );
					const float ndot = Vector3::dotproduct( fn, outwardDir );
					if ( ndot > 0.05f ) {
						if ( t < bestOutT ) {
							bestOutT = t;
							oN = fn;
							hasOut = true;
						}
					} else if ( !hasOut && t < bestAnyT ) {
						bestAnyT = t;
						aN = ( ndot < 0.0f ) ? ( fn * -1.0f ) : fn;
						hasAny = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				stack[sp++] = n.left;
				stack[sp++] = n.right;
			}
		}
		if ( hasOut ) { outPt = o + d * bestOutT; outNrm = oN; return true; }
		if ( hasAny ) { outPt = o + d * bestAnyT; outNrm = aN; return true; }
		return false;
	}

	// Normal-aligned nearest-triangle fallback: prefers triangles with dot(shellN, srcFaceN) > 0.25
	// so rays never grab dark undersides or interior beams behind thin exterior walls.
	bool nearestTriangleFrontBiased( const Vector3 & p, const Vector3 & shellN, float maxDist,
		int & outTri, float & outU, float & outV ) const
	{
		if ( nodes.empty() )
			return false;
		const float maxD2 = maxDist * maxDist;
		float bestFrontD2 = maxD2, bestAnyD2 = maxD2;
		bool hasFront = false, hasAny = false;
		int fTri = -1, aTri = -1;
		float fU = 0, fV = 0, aU = 0, aV = 0;
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			const float pruneD2 = hasFront ? bestFrontD2 : bestAnyD2;
			if ( boxDistSq( p, n.bmin, n.bmax ) > pruneD2 )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					const SrcTri & tr = tris[size_t( ti )];
					float u = 0.0f, v = 0.0f;
					const Vector3 cp = closestPointOnTri( p, tr, u, v );
					const Vector3 diff = cp - p;
					const float d2 = Vector3::dotproduct( diff, diff );
					if ( d2 >= maxD2 )
						continue;
					const float ndot = Vector3::dotproduct( shellN, tr.faceN );
					if ( ndot > 0.25f && d2 < bestFrontD2 ) {
						bestFrontD2 = d2; fTri = ti; fU = u; fV = v; hasFront = true;
					}
					if ( d2 < bestAnyD2 ) {
						bestAnyD2 = d2; aTri = ti; aU = u; aV = v; hasAny = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				const float dl = boxDistSq( p, nodes[size_t( n.left )].bmin, nodes[size_t( n.left )].bmax );
				const float dr = boxDistSq( p, nodes[size_t( n.right )].bmin, nodes[size_t( n.right )].bmax );
				if ( dl < dr ) {
					if ( dr <= pruneD2 ) stack[sp++] = n.right;
					if ( dl <= pruneD2 ) stack[sp++] = n.left;
				} else {
					if ( dl <= pruneD2 ) stack[sp++] = n.left;
					if ( dr <= pruneD2 ) stack[sp++] = n.right;
				}
			}
		}
		if ( hasFront ) { outTri = fTri; outU = fU; outV = fV; return true; }
		if ( hasAny ) { outTri = aTri; outU = aU; outV = aV; return true; }
		return false;
	}

	// Wave 158E: Guaranteed 3D nearest-surface fallback for missed covered surface texels.
	// Relaxes strict front-face rejection (always accepts any triangle within maxDist), while
	// gently preferring a front-facing triangle (dot(shellN, faceN) > 0.10) if within 2x distance
	// of the absolute closest hit so exterior walls beat interior backfaces without jumping across gaps.
	bool nearestTriangleFallback( const Vector3 & p, const Vector3 & shellN, float maxDist, int onlyCluster,
		int & outTri, float & outU, float & outV ) const
	{
		if ( nodes.empty() )
			return false;
		const float maxD2 = maxDist * maxDist;
		float bestFrontD2 = maxD2, bestAnyD2 = maxD2;
		bool hasFront = false, hasAny = false;
		int fTri = -1, aTri = -1;
		float fU = 0.0f, fV = 0.0f, aU = 0.0f, aV = 0.0f;
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			const float pruneD2 = hasFront ? std::min( bestFrontD2, bestAnyD2 * 4.0f )
				: ( hasAny ? std::min( maxD2, bestAnyD2 * 4.0f ) : maxD2 );
			if ( boxDistSq( p, n.bmin, n.bmax ) > pruneD2 )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					const SrcTri & tr = tris[size_t( ti )];
					if ( onlyCluster >= 0 && tr.clusterId != onlyCluster )
						continue;
					float u = 0.0f, v = 0.0f;
					const Vector3 cp = closestPointOnTri( p, tr, u, v );
					const Vector3 diff = cp - p;
					const float d2 = Vector3::dotproduct( diff, diff );
					if ( d2 >= maxD2 )
						continue;
					if ( d2 < bestAnyD2 ) {
						bestAnyD2 = d2; aTri = ti; aU = u; aV = v; hasAny = true;
					}
					if ( Vector3::dotproduct( shellN, tr.faceN ) > 0.10f && d2 < bestFrontD2 ) {
						bestFrontD2 = d2; fTri = ti; fU = u; fV = v; hasFront = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				const float dl = boxDistSq( p, nodes[size_t( n.left )].bmin, nodes[size_t( n.left )].bmax );
				const float dr = boxDistSq( p, nodes[size_t( n.right )].bmin, nodes[size_t( n.right )].bmax );
				if ( dl < dr ) {
					if ( dr <= pruneD2 ) stack[sp++] = n.right;
					if ( dl <= pruneD2 ) stack[sp++] = n.left;
				} else {
					if ( dl <= pruneD2 ) stack[sp++] = n.left;
					if ( dr <= pruneD2 ) stack[sp++] = n.right;
				}
			}
		}
		if ( hasFront && ( !hasAny || bestFrontD2 <= bestAnyD2 * 4.0f ) ) {
			outTri = fTri; outU = fU; outV = fV; return true;
		}
		if ( hasAny ) {
			outTri = aTri; outU = aU; outV = aV; return true;
		}
		return false;
	}

	bool nearestTriangle( const Vector3 & p, float maxDist,
		int & outTri, Vector3 & outPt, float & outU, float & outV, float & outDistSq,
		int onlyCluster = -1 ) const
	{
		if ( nodes.empty() )
			return false;
		float bestD2 = maxDist * maxDist;
		bool found = false;
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			if ( boxDistSq( p, n.bmin, n.bmax ) > bestD2 )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					if ( onlyCluster >= 0 && tris[size_t( ti )].clusterId != onlyCluster )
						continue;
					float u = 0.0f, v = 0.0f;
					const Vector3 cp = closestPointOnTri( p, tris[size_t( ti )], u, v );
					const Vector3 diff = cp - p;
					const float d2 = Vector3::dotproduct( diff, diff );
					if ( d2 < bestD2 ) {
						bestD2 = d2;
						outTri = ti;
						outPt = cp;
						outU = u;
						outV = v;
						found = true;
					}
				}
			} else if ( sp + 2 <= 64 ) {
				const float dl = boxDistSq( p, nodes[size_t( n.left )].bmin, nodes[size_t( n.left )].bmax );
				const float dr = boxDistSq( p, nodes[size_t( n.right )].bmin, nodes[size_t( n.right )].bmax );
				if ( dl < dr ) {
					if ( dr <= bestD2 ) stack[sp++] = n.right;
					if ( dl <= bestD2 ) stack[sp++] = n.left;
				} else {
					if ( dl <= bestD2 ) stack[sp++] = n.left;
					if ( dr <= bestD2 ) stack[sp++] = n.right;
				}
			}
		}
		outDistSq = bestD2;
		return found;
	}

	// Wave 121: visit every triangle whose closest point lies within maxDist of p.
	template <typename Fn>
	void forEachTriWithin( const Vector3 & p, float maxDist, Fn && fn ) const
	{
		if ( nodes.empty() )
			return;
		const float r2 = maxDist * maxDist;
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while ( sp > 0 ) {
			const BvhNode & n = nodes[size_t( stack[--sp] )];
			if ( boxDistSq( p, n.bmin, n.bmax ) > r2 )
				continue;
			if ( n.count > 0 ) {
				for ( int i = 0; i < n.count; i++ ) {
					const int ti = order[size_t( n.first + i )];
					const SrcTri & tr = tris[size_t( ti )];
					if ( boxDistSq( p, tr.bmin, tr.bmax ) > r2 )
						continue;
					float u = 0.0f, v = 0.0f;
					const Vector3 diff = closestPointOnTri( p, tr, u, v ) - p;
					if ( Vector3::dotproduct( diff, diff ) <= r2 )
						fn( ti );
				}
			} else if ( sp + 2 <= 64 ) {
				stack[sp++] = n.left;
				stack[sp++] = n.right;
			}
		}
	}
};

// ============================================================================
// 3. Minimal DDS Writers (BC1 / BC5_UNORM / BC5_SNORM with Full Mip Chains)
// ============================================================================
static inline void putU32( std::vector<quint8> & out, quint32 v )
{
	out.push_back( quint8( v & 0xFF ) );
	out.push_back( quint8( ( v >> 8 ) & 0xFF ) );
	out.push_back( quint8( ( v >> 16 ) & 0xFF ) );
	out.push_back( quint8( ( v >> 24 ) & 0xFF ) );
}

static inline quint16 pack565( int r, int g, int b )
{
	return quint16( ( ( qBound( 0, r, 255 ) >> 3 ) << 11 )
		| ( ( qBound( 0, g, 255 ) >> 2 ) << 5 )
		| ( qBound( 0, b, 255 ) >> 3 ) );
}

static void encodeBc1Block( const quint32 px[16], quint8 out[8] )
{
	int minR = 255, minG = 255, minB = 255;
	int maxR = 0, maxG = 0, maxB = 0;
	for ( int i = 0; i < 16; i++ ) {
		const int r = int( ( px[i] >> 16 ) & 0xFF );
		const int g = int( ( px[i] >> 8 ) & 0xFF );
		const int b = int( px[i] & 0xFF );
		minR = std::min( minR, r ); maxR = std::max( maxR, r );
		minG = std::min( minG, g ); maxG = std::max( maxG, g );
		minB = std::min( minB, b ); maxB = std::max( maxB, b );
	}
	const int insetR = ( maxR - minR ) >> 4;
	const int insetG = ( maxG - minG ) >> 4;
	const int insetB = ( maxB - minB ) >> 4;
	minR = std::min( 255, minR + insetR ); maxR = std::max( 0, maxR - insetR );
	minG = std::min( 255, minG + insetG ); maxG = std::max( 0, maxG - insetG );
	minB = std::min( 255, minB + insetB ); maxB = std::max( 0, maxB - insetB );

	quint16 c0 = pack565( maxR, maxG, maxB );
	quint16 c1 = pack565( minR, minG, minB );
	if ( c0 < c1 ) std::swap( c0, c1 );
	auto expand = []( quint16 c, int rgb[3] ) {
		const int r = ( c >> 11 ) & 31, g = ( c >> 5 ) & 63, b = c & 31;
		rgb[0] = ( r << 3 ) | ( r >> 2 );
		rgb[1] = ( g << 2 ) | ( g >> 4 );
		rgb[2] = ( b << 3 ) | ( b >> 2 );
	};
	int pal[4][3];
	expand( c0, pal[0] );
	expand( c1, pal[1] );
	if ( c0 == c1 ) {
		for ( int k = 0; k < 3; k++ ) { pal[2][k] = pal[0][k]; pal[3][k] = pal[0][k]; }
	} else {
		for ( int k = 0; k < 3; k++ ) {
			pal[2][k] = ( 2 * pal[0][k] + pal[1][k] + 1 ) / 3;
			pal[3][k] = ( pal[0][k] + 2 * pal[1][k] + 1 ) / 3;
		}
	}
	quint32 bits = 0;
	for ( int i = 0; i < 16; i++ ) {
		const int r = int( ( px[i] >> 16 ) & 0xFF );
		const int g = int( ( px[i] >> 8 ) & 0xFF );
		const int b = int( px[i] & 0xFF );
		int best = 0, bestD = INT_MAX;
		for ( int k = 0; k < 4; k++ ) {
			const int dr = r - pal[k][0], dg = g - pal[k][1], db = b - pal[k][2];
			const int d = dr * dr + dg * dg + db * db;
			if ( d < bestD ) { bestD = d; best = k; }
		}
		bits |= quint32( best ) << ( 2 * i );
	}
	out[0] = quint8( c0 & 0xFF ); out[1] = quint8( c0 >> 8 );
	out[2] = quint8( c1 & 0xFF ); out[3] = quint8( c1 >> 8 );
	out[4] = quint8( bits & 0xFF ); out[5] = quint8( ( bits >> 8 ) & 0xFF );
	out[6] = quint8( ( bits >> 16 ) & 0xFF ); out[7] = quint8( ( bits >> 24 ) & 0xFF );
}

static void encodeBc4BlockUnorm( const quint8 px[16], quint8 out[8] )
{
	quint8 lo = 255, hi = 0;
	for ( int i = 0; i < 16; i++ ) {
		lo = std::min( lo, px[i] );
		hi = std::max( hi, px[i] );
	}
	out[0] = hi;
	out[1] = lo;
	quint8 pal[8];
	pal[0] = hi;
	pal[1] = lo;
	if ( hi > lo ) {
		for ( int k = 0; k < 6; k++ )
			pal[2 + k] = quint8( ( ( 6 - k ) * int( hi ) + ( 1 + k ) * int( lo ) + 3 ) / 7 );
	} else {
		for ( int k = 0; k < 6; k++ )
			pal[2 + k] = hi;
	}
	quint64 bits = 0;
	for ( int i = 0; i < 16; i++ ) {
		int best = 0, bestD = 9999;
		for ( int k = 0; k < 8; k++ ) {
			const int d = std::abs( int( px[i] ) - int( pal[k] ) );
			if ( d < bestD ) { bestD = d; best = k; }
		}
		bits |= quint64( best ) << ( 3 * i );
	}
	for ( int k = 0; k < 6; k++ )
		out[2 + k] = quint8( ( bits >> ( 8 * k ) ) & 0xFF );
}

static void encodeBc4BlockSnorm( const qint8 px[16], quint8 out[8] )
{
	int lo = 127, hi = -127;
	for ( int i = 0; i < 16; i++ ) {
		const int v = qBound( -127, int( px[i] ), 127 );
		lo = std::min( lo, v );
		hi = std::max( hi, v );
	}
	out[0] = quint8( qint8( hi ) );
	out[1] = quint8( qint8( lo ) );
	int pal[8];
	pal[0] = hi;
	pal[1] = lo;
	if ( hi > lo ) {
		for ( int k = 0; k < 6; k++ ) {
			const int num = ( 6 - k ) * hi + ( 1 + k ) * lo;
			pal[2 + k] = ( num >= 0 ) ? ( ( num + 3 ) / 7 ) : ( ( num - 3 ) / 7 );
		}
	} else {
		for ( int k = 0; k < 6; k++ )
			pal[2 + k] = hi;
	}
	quint64 bits = 0;
	for ( int i = 0; i < 16; i++ ) {
		const int v = qBound( -127, int( px[i] ), 127 );
		int best = 0, bestD = 9999;
		for ( int k = 0; k < 8; k++ ) {
			const int d = std::abs( v - pal[k] );
			if ( d < bestD ) { bestD = d; best = k; }
		}
		bits |= quint64( best ) << ( 3 * i );
	}
	for ( int k = 0; k < 6; k++ )
		out[2 + k] = quint8( ( bits >> ( 8 * k ) ) & 0xFF );
}

static bool writeDdsDx10( const QString & path, int w, int h, quint32 dxgiFmt, int blockBytes,
	const std::vector<std::vector<quint8>> & mipData )
{
	QFileInfo fi( path );
	QDir().mkpath( fi.absolutePath() );
	QFile f( path );
	if ( !f.open( QIODevice::WriteOnly ) )
		return false;
	std::vector<quint8> hdr;
	hdr.reserve( 148 );
	hdr.push_back( 'D' ); hdr.push_back( 'D' ); hdr.push_back( 'S' ); hdr.push_back( ' ' );
	putU32( hdr, 124 );
	putU32( hdr, 0x000A1007U );
	putU32( hdr, quint32( h ) );
	putU32( hdr, quint32( w ) );
	putU32( hdr, quint32( std::max( 1, ( w + 3 ) / 4 ) * std::max( 1, ( h + 3 ) / 4 ) * blockBytes ) );
	putU32( hdr, 0 );
	putU32( hdr, quint32( mipData.size() ) );
	for ( int i = 0; i < 11; i++ ) putU32( hdr, 0 );
	putU32( hdr, 32 );
	putU32( hdr, 4 );
	hdr.push_back( 'D' ); hdr.push_back( 'X' ); hdr.push_back( '1' ); hdr.push_back( '0' );
	for ( int i = 0; i < 5; i++ ) putU32( hdr, 0 );
	putU32( hdr, 0x00401008U );
	for ( int i = 0; i < 4; i++ ) putU32( hdr, 0 );
	putU32( hdr, dxgiFmt );
	putU32( hdr, 3 );
	putU32( hdr, 0 );
	putU32( hdr, 1 );
	putU32( hdr, 0 );
	if ( f.write( reinterpret_cast<const char *>( hdr.data() ), qint64( hdr.size() ) ) != qint64( hdr.size() ) )
		return false;
	for ( const auto & m : mipData ) {
		if ( f.write( reinterpret_cast<const char *>( m.data() ), qint64( m.size() ) ) != qint64( m.size() ) )
			return false;
	}
	return true;
}

// Wave 123 + 145B + 158B: Chart-aware coverage-masked mipmap downsampling (with optional linear-space sRGB
// + premultiplied-alpha filtering so transparent gutters never bleed dark halos into fences/railings!) + 3-pass dilation.
static void downsampleArgbMasked( const std::vector<quint32> & src, const std::vector<quint8> * srcCov,
	int cw, int ch, std::vector<quint32> & dst, std::vector<quint8> & dstCov, int nw, int nh,
	bool srgb = false, bool premulAlpha = false )
{
	static const std::array<float, 256> kSrgbToLin = []() {
		std::array<float, 256> lut{};
		for ( int i = 0; i < 256; i++ ) {
			const float c = float( i ) * ( 1.0f / 255.0f );
			lut[size_t( i )] = ( c <= 0.04045f ) ? ( c / 12.92f ) : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
		}
		return lut;
	}();
	auto linToSrgbByte = []( float v ) -> quint32 {
		v = qBound( 0.0f, v, 1.0f );
		const float s = ( v <= 0.0031308f ) ? ( v * 12.92f ) : ( 1.055f * std::pow( v, 1.0f / 2.4f ) - 0.055f );
		return quint32( qBound( 0, int( s * 255.0f + 0.5f ), 255 ) );
	};
	dst.resize( static_cast<size_t>( nw ) * static_cast<size_t>( nh ) );
	dstCov.assign( static_cast<size_t>( nw ) * static_cast<size_t>( nh ), 0 );
	const bool useMask = ( srcCov != nullptr && srcCov->size() == static_cast<size_t>( cw ) * static_cast<size_t>( ch ) );
	for ( int y = 0; y < nh; y++ ) {
		for ( int x = 0; x < nw; x++ ) {
			int r = 0, g = 0, b = 0, a = 0, n = 0;
			int rAll = 0, gAll = 0, bAll = 0, aAll = 0;
			float lr = 0.0f, lg = 0.0f, lb = 0.0f, lrAll = 0.0f, lgAll = 0.0f, lbAll = 0.0f;
			float lrPrem = 0.0f, lgPrem = 0.0f, lbPrem = 0.0f, wPrem = 0.0f;
			float lrPremAll = 0.0f, lgPremAll = 0.0f, lbPremAll = 0.0f, wPremAll = 0.0f;
			for ( int dy = 0; dy < 2; dy++ ) {
				const int sy = std::min( ch - 1, y * 2 + dy );
				for ( int dx = 0; dx < 2; dx++ ) {
					const int sx = std::min( cw - 1, x * 2 + dx );
					const size_t si = size_t( sy ) * size_t( cw ) + size_t( sx );
					const quint32 p = src[si];
					const int pa = int( ( p >> 24 ) & 0xFF );
					const int pr = int( ( p >> 16 ) & 0xFF );
					const int pg = int( ( p >> 8 ) & 0xFF );
					const int pb = int( p & 0xFF );
					const float af = float( pa ) * ( 1.0f / 255.0f );
					aAll += pa;
					if ( srgb ) {
						const float sr = kSrgbToLin[size_t( pr )], sg = kSrgbToLin[size_t( pg )], sb = kSrgbToLin[size_t( pb )];
						lrAll += sr; lgAll += sg; lbAll += sb;
						if ( premulAlpha ) {
							lrPremAll += sr * af; lgPremAll += sg * af; lbPremAll += sb * af; wPremAll += af;
						}
					} else {
						rAll += pr; gAll += pg; bAll += pb;
					}
					if ( !useMask || (*srcCov)[si] ) {
						a += pa;
						if ( srgb ) {
							const float sr = kSrgbToLin[size_t( pr )], sg = kSrgbToLin[size_t( pg )], sb = kSrgbToLin[size_t( pb )];
							lr += sr; lg += sg; lb += sb;
							if ( premulAlpha ) {
								lrPrem += sr * af; lgPrem += sg * af; lbPrem += sb * af; wPrem += af;
							}
						} else {
							r += pr; g += pg; b += pb;
						}
						n++;
					}
				}
			}
			const size_t di = size_t( y ) * size_t( nw ) + size_t( x );
			if ( n > 0 ) {
				if ( srgb ) {
					const bool useP = premulAlpha && ( wPrem > 1e-4f );
					const float invW = useP ? ( 1.0f / wPrem ) : ( 1.0f / float( n ) );
					const float fr = ( useP ? lrPrem : lr ) * invW;
					const float fg = ( useP ? lgPrem : lg ) * invW;
					const float fb = ( useP ? lbPrem : lb ) * invW;
					dst[di] = ( quint32( ( a + n / 2 ) / n ) << 24 )
						| ( linToSrgbByte( fr ) << 16 )
						| ( linToSrgbByte( fg ) << 8 )
						| linToSrgbByte( fb );
				} else {
					dst[di] = ( quint32( ( a + n / 2 ) / n ) << 24 )
						| ( quint32( ( r + n / 2 ) / n ) << 16 )
						| ( quint32( ( g + n / 2 ) / n ) << 8 )
						| quint32( ( b + n / 2 ) / n );
				}
				dstCov[di] = 1;
			} else {
				if ( srgb ) {
					const bool useP = premulAlpha && ( wPremAll > 1e-4f );
					const float invW = useP ? ( 1.0f / wPremAll ) : 0.25f;
					const float fr = ( useP ? lrPremAll : lrAll ) * invW;
					const float fg = ( useP ? lgPremAll : lgAll ) * invW;
					const float fb = ( useP ? lbPremAll : lbAll ) * invW;
					dst[di] = ( quint32( ( aAll + 2 ) / 4 ) << 24 )
						| ( linToSrgbByte( fr ) << 16 )
						| ( linToSrgbByte( fg ) << 8 )
						| linToSrgbByte( fb );
				} else {
					dst[di] = ( quint32( ( aAll + 2 ) / 4 ) << 24 )
						| ( quint32( ( rAll + 2 ) / 4 ) << 16 )
						| ( quint32( ( gAll + 2 ) / 4 ) << 8 )
						| quint32( ( bAll + 2 ) / 4 );
				}
			}
		}
	}
	if ( useMask && nw > 1 && nh > 1 ) {
		std::vector<quint8> filled = dstCov;
		for ( int pass = 0; pass < 3; pass++ ) {
			std::vector<quint8> nextFilled = filled;
			bool any = false;
			for ( int y = 0; y < nh; y++ ) {
				for ( int x = 0; x < nw; x++ ) {
					const size_t i = size_t( y ) * size_t( nw ) + size_t( x );
					if ( filled[i] ) continue;
					int a = 0, r = 0, g = 0, b = 0, n = 0;
					const int offs[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
					for ( const auto & o : offs ) {
						const int sx = x + o[0], sy = y + o[1];
						if ( sx < 0 || sx >= nw || sy < 0 || sy >= nh ) continue;
						const size_t j = size_t( sy ) * size_t( nw ) + size_t( sx );
						if ( !filled[j] ) continue;
						const quint32 p = dst[j];
						a += int( ( p >> 24 ) & 0xFF ); r += int( ( p >> 16 ) & 0xFF );
						g += int( ( p >> 8 ) & 0xFF ); b += int( p & 0xFF ); n++;
					}
					if ( n > 0 ) {
						dst[i] = ( quint32( ( a + n / 2 ) / n ) << 24 )
							| ( quint32( ( r + n / 2 ) / n ) << 16 )
							| ( quint32( ( g + n / 2 ) / n ) << 8 )
							| quint32( ( b + n / 2 ) / n );
						nextFilled[i] = 1;
						any = true;
					}
				}
			}
			filled.swap( nextFilled );
			if ( !any ) break;
		}
	}
}

// Wave 158B (#10): Alpha-coverage-preserving scaling (clamped 1.0..1.45x) + mild 3x3 Kaiser-like sharpening
// on _d.dds mips 1..2 (strictly inside covered interior texels so chart gutters never ring!).
static void buildCutoutRegionMask( const std::vector<quint32> & argb, const std::vector<quint8> * cov,
	int w, int h, std::vector<quint8> & outMask, float & outRefFrac )
{
	outRefFrac = 0.0f;
	const size_t nPix = size_t( w ) * size_t( h );
	const bool useCov = ( cov && cov->size() == nPix );
	bool anyCutout = false;
	for ( size_t i = 0; i < nPix; i++ ) {
		if ( useCov && !(*cov)[i] ) continue;
		const quint8 a = quint8( ( argb[i] >> 24 ) & 0xFF );
		if ( a < 250 ) { anyCutout = true; break; }
	}
	if ( !anyCutout ) {
		outMask.clear();
		return;
	}
	std::vector<quint8> seed( nPix, 0 );
	for ( size_t i = 0; i < nPix; i++ ) {
		if ( useCov && !(*cov)[i] ) continue;
		if ( ( ( argb[i] >> 24 ) & 0xFF ) < 250 )
			seed[i] = 1;
	}
	outMask.assign( nPix, 0 );
	quint64 passCnt = 0, totCnt = 0;
	for ( int y = 0; y < h; y++ ) {
		for ( int x = 0; x < w; x++ ) {
			const size_t i = size_t( y ) * size_t( w ) + size_t( x );
			if ( useCov && !(*cov)[i] ) continue;
			bool nearCut = ( seed[i] != 0 );
			for ( int dy = -2; !nearCut && dy <= 2; dy++ ) {
				const int sy = y + dy;
				if ( sy < 0 || sy >= h ) continue;
				for ( int dx = -2; dx <= 2; dx++ ) {
					const int sx = x + dx;
					if ( sx < 0 || sx >= w ) continue;
					if ( seed[size_t( sy ) * size_t( w ) + size_t( sx )] ) { nearCut = true; break; }
				}
			}
			if ( nearCut ) {
				outMask[i] = 1;
				totCnt++;
				if ( ( ( argb[i] >> 24 ) & 0xFF ) >= 128 )
					passCnt++;
			}
		}
	}
	if ( totCnt == 0 ) {
		outMask.clear();
		return;
	}
	outRefFrac = float( double( passCnt ) / double( totCnt ) );
}

static void downsampleMask2x( const std::vector<quint8> & src, int cw, int ch,
	std::vector<quint8> & dst, int nw, int nh )
{
	if ( src.empty() ) { dst.clear(); return; }
	dst.assign( size_t( nw ) * size_t( nh ), 0 );
	for ( int y = 0; y < nh; y++ ) {
		for ( int x = 0; x < nw; x++ ) {
			quint8 v = 0;
			for ( int dy = 0; dy < 2 && !v; dy++ ) {
				const int sy = std::min( ch - 1, y * 2 + dy );
				for ( int dx = 0; dx < 2; dx++ ) {
					const int sx = std::min( cw - 1, x * 2 + dx );
					if ( src[size_t( sy ) * size_t( cw ) + size_t( sx )] ) { v = 1; break; }
				}
			}
			dst[size_t( y ) * size_t( nw ) + size_t( x )] = v;
		}
	}
}

static void applyDiffuseMipPolish( std::vector<quint32> & img, const std::vector<quint8> * cov,
	const std::vector<quint8> & cutoutMask, float refCutoutFrac, int w, int h )
{
	const size_t nPix = size_t( w ) * size_t( h );
	const bool useCov = ( cov && cov->size() == nPix );
	// 1. Alpha-coverage preservation (1.0..1.45x) on cutout texels so thin fences/railings never vanish at mips 1..2
	if ( cutoutMask.size() == nPix && refCutoutFrac > 0.01f ) {
		std::vector<size_t> cutIdx;
		cutIdx.reserve( nPix / 32 + 64 );
		for ( size_t i = 0; i < nPix; i++ ) {
			if ( cutoutMask[i] && ( !useCov || (*cov)[i] ) )
				cutIdx.push_back( i );
		}
		if ( !cutIdx.empty() ) {
			auto evalFrac = [&]( float sc ) -> float {
				quint64 pass = 0;
				for ( size_t i : cutIdx ) {
					const int a = int( ( img[i] >> 24 ) & 0xFF );
					if ( int( float( a ) * sc + 0.5f ) >= 128 )
						pass++;
				}
				return float( double( pass ) / double( cutIdx.size() ) );
			};
			if ( evalFrac( 1.0f ) < refCutoutFrac ) {
				float lo = 1.0f, hi = 1.45f;
				for ( int it = 0; it < 6; it++ ) {
					const float mid = 0.5f * ( lo + hi );
					if ( evalFrac( mid ) < refCutoutFrac ) lo = mid;
					else hi = mid;
				}
				const float bestSc = qBound( 1.0f, 0.5f * ( lo + hi ), 1.45f );
				for ( size_t i : cutIdx ) {
					const int a = int( ( img[i] >> 24 ) & 0xFF );
					if ( a > 0 && a < 255 ) {
						const quint32 na = quint32( qBound( 0, int( float( a ) * bestSc + 0.5f ), 255 ) );
						img[i] = ( img[i] & 0x00FFFFFFU ) | ( na << 24 );
					}
				}
			}
		}
	}
	// 2. Mild 3x3 Kaiser-like sharpening tap (center=1.32, 4-cardinal=-0.08 in linear sRGB) on covered interior pixels
	if ( w >= 8 && h >= 8 ) {
		static const std::array<float, 256> kS2L = []() {
			std::array<float, 256> lut{};
			for ( int i = 0; i < 256; i++ ) {
				const float c = float( i ) * ( 1.0f / 255.0f );
				lut[size_t( i )] = ( c <= 0.04045f ) ? ( c / 12.92f ) : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
			}
			return lut;
		}();
		auto l2s = []( float v ) -> quint32 {
			v = qBound( 0.0f, v, 1.0f );
			const float s = ( v <= 0.0031308f ) ? ( v * 12.92f ) : ( 1.055f * std::pow( v, 1.0f / 2.4f ) - 0.055f );
			return quint32( qBound( 0, int( s * 255.0f + 0.5f ), 255 ) );
		};
		std::vector<quint32> sharp = img;
		constexpr float kTap = 0.08f;
		constexpr float kCenter = 1.0f + 4.0f * kTap;
		for ( int y = 1; y < h - 1; y++ ) {
			const size_t row = size_t( y ) * size_t( w );
			for ( int x = 1; x < w - 1; x++ ) {
				const size_t i = row + size_t( x );
				const size_t iL = i - 1, iR = i + 1, iU = i - size_t( w ), iD = i + size_t( w );
				if ( useCov && ( !(*cov)[i] || !(*cov)[iL] || !(*cov)[iR] || !(*cov)[iU] || !(*cov)[iD] ) )
					continue;
				const quint32 pC = img[i], pL = img[iL], pR = img[iR], pU = img[iU], pD = img[iD];
				const float r = kCenter * kS2L[( pC >> 16 ) & 0xFF] - kTap * ( kS2L[( pL >> 16 ) & 0xFF] + kS2L[( pR >> 16 ) & 0xFF] + kS2L[( pU >> 16 ) & 0xFF] + kS2L[( pD >> 16 ) & 0xFF] );
				const float g = kCenter * kS2L[( pC >> 8 ) & 0xFF]  - kTap * ( kS2L[( pL >> 8 ) & 0xFF]  + kS2L[( pR >> 8 ) & 0xFF]  + kS2L[( pU >> 8 ) & 0xFF]  + kS2L[( pD >> 8 ) & 0xFF] );
				const float b = kCenter * kS2L[pC & 0xFF]           - kTap * ( kS2L[pL & 0xFF]           + kS2L[pR & 0xFF]           + kS2L[pU & 0xFF]           + kS2L[pD & 0xFF] );
				sharp[i] = ( pC & 0xFF000000U ) | ( l2s( r ) << 16 ) | ( l2s( g ) << 8 ) | l2s( b );
			}
		}
		img.swap( sharp );
	}
}

// Wave 158B (#9): 3D unit-vector normal + bent-normal mip downsampling with exact per-mip Toksvig sig2 output!
static void downsampleNormalBent3d( const std::vector<quint32> & src, const std::vector<quint8> * srcCov,
	int cw, int ch, std::vector<quint32> & dst, std::vector<quint8> & dstCov,
	std::vector<float> & outSig2, int nw, int nh )
{
	const size_t nDst = size_t( nw ) * size_t( nh );
	dst.resize( nDst );
	dstCov.assign( nDst, 0 );
	outSig2.assign( nDst, 0.0f );
	const bool useMask = ( srcCov != nullptr && srcCov->size() == size_t( cw ) * size_t( ch ) );
	auto unpack2DTo3D = []( quint8 cx, quint8 cy, float & ox, float & oy, float & oz ) {
		ox = float( cx ) * ( 2.0f / 255.0f ) - 1.0f;
		oy = float( cy ) * ( 2.0f / 255.0f ) - 1.0f;
		const float l2 = ox * ox + oy * oy;
		if ( l2 > 0.99f ) {
			const float inv = std::sqrt( 0.99f / l2 );
			ox *= inv; oy *= inv;
			oz = std::sqrt( 0.01f );
		} else {
			oz = std::sqrt( std::max( 0.0f, 1.0f - l2 ) );
		}
	};
	auto packXY = []( float x, float y, quint8 & ox, quint8 & oy ) {
		const float l2 = x * x + y * y;
		if ( l2 > 0.99f ) {
			const float inv = std::sqrt( 0.99f / l2 );
			x *= inv; y *= inv;
		}
		ox = quint8( qBound( 0, int( ( x * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
		oy = quint8( qBound( 0, int( ( y * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
	};
	for ( int y = 0; y < nh; y++ ) {
		for ( int x = 0; x < nw; x++ ) {
			float nxS = 0, nyS = 0, nzS = 0, bxS = 0, byS = 0, bzS = 0;
			float nxA = 0, nyA = 0, nzA = 0, bxA = 0, byA = 0, bzA = 0;
			int n = 0;
			for ( int dy = 0; dy < 2; dy++ ) {
				const int sy = std::min( ch - 1, y * 2 + dy );
				for ( int dx = 0; dx < 2; dx++ ) {
					const int sx = std::min( cw - 1, x * 2 + dx );
					const size_t si = size_t( sy ) * size_t( cw ) + size_t( sx );
					const quint32 p = src[si];
					float nx, ny, nz, bx, by, bz;
					unpack2DTo3D( quint8( ( p >> 16 ) & 0xFF ), quint8( ( p >> 8 ) & 0xFF ), nx, ny, nz );
					unpack2DTo3D( quint8( p & 0xFF ), quint8( ( p >> 24 ) & 0xFF ), bx, by, bz );
					nxA += nx; nyA += ny; nzA += nz;
					bxA += bx; byA += by; bzA += bz;
					if ( !useMask || (*srcCov)[si] ) {
						nxS += nx; nyS += ny; nzS += nz;
						bxS += bx; byS += by; bzS += bz;
						n++;
					}
				}
			}
			const size_t di = size_t( y ) * size_t( nw ) + size_t( x );
			const float inv = ( n > 0 ) ? ( 1.0f / float( n ) ) : 0.25f;
			const float anx = ( n > 0 ? nxS : nxA ) * inv;
			const float any = ( n > 0 ? nyS : nyA ) * inv;
			const float anz = ( n > 0 ? nzS : nzA ) * inv;
			const float lenN = std::sqrt( anx * anx + any * any + anz * anz );
			const float invLenN = 1.0f / std::max( lenN, 1e-4f );
			const float unx = anx * invLenN, uny = any * invLenN;
			const float sig2 = std::max( 0.0f, ( 1.0f - std::min( 1.0f, lenN ) ) / std::max( lenN, 0.05f ) );
			outSig2[di] = sig2;

			const float abx = ( n > 0 ? bxS : bxA ) * inv;
			const float aby = ( n > 0 ? byS : byA ) * inv;
			const float abz = ( n > 0 ? bzS : bzA ) * inv;
			const float lenB = std::sqrt( abx * abx + aby * aby + abz * abz );
			const float invLenB = 1.0f / std::max( lenB, 1e-4f );
			const float ubx = abx * invLenB, uby = aby * invLenB;

			quint8 r8, g8, b8, a8;
			packXY( unx, uny, r8, g8 );
			packXY( ubx, uby, b8, a8 );
			dst[di] = ( quint32( a8 ) << 24 ) | ( quint32( r8 ) << 16 ) | ( quint32( g8 ) << 8 ) | quint32( b8 );
			if ( n > 0 )
				dstCov[di] = 1;
		}
	}
	if ( useMask && nw > 1 && nh > 1 ) {
		std::vector<quint8> filled = dstCov;
		for ( int pass = 0; pass < 3; pass++ ) {
			std::vector<quint8> nextFilled = filled;
			bool any = false;
			for ( int y = 0; y < nh; y++ ) {
				for ( int x = 0; x < nw; x++ ) {
					const size_t i = size_t( y ) * size_t( nw ) + size_t( x );
					if ( filled[i] ) continue;
					int a = 0, r = 0, g = 0, b = 0, cnt = 0;
					float s2 = 0.0f;
					const int offs[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
					for ( const auto & o : offs ) {
						const int sx = x + o[0], sy = y + o[1];
						if ( sx < 0 || sx >= nw || sy < 0 || sy >= nh ) continue;
						const size_t j = size_t( sy ) * size_t( nw ) + size_t( sx );
						if ( !filled[j] ) continue;
						const quint32 p = dst[j];
						a += int( ( p >> 24 ) & 0xFF ); r += int( ( p >> 16 ) & 0xFF );
						g += int( ( p >> 8 ) & 0xFF ); b += int( p & 0xFF );
						s2 += outSig2[j];
						cnt++;
					}
					if ( cnt > 0 ) {
						dst[i] = ( quint32( ( a + cnt / 2 ) / cnt ) << 24 )
							| ( quint32( ( r + cnt / 2 ) / cnt ) << 16 )
							| ( quint32( ( g + cnt / 2 ) / cnt ) << 8 )
							| quint32( ( b + cnt / 2 ) / cnt );
						outSig2[i] = s2 / float( cnt );
						nextFilled[i] = 1;
						any = true;
					}
				}
			}
			filled.swap( nextFilled );
			if ( !any ) break;
		}
	}
}

// Wave 158B (#11) + Wave 235: Downsample HDR perceptual-encoded emissive (enc = sqrt(lin / 4.0)) in true linear HDR space
// while preserving luminance-weighted night-only fraction in alpha (0 = always-on source emissive, 255 = night-only chunkLights)!
static void downsampleHdrEmisMasked( const std::vector<quint32> & src, const std::vector<quint8> * srcCov,
	int cw, int ch, std::vector<quint32> & dst, std::vector<quint8> & dstCov, int nw, int nh )
{
	dst.resize( size_t( nw ) * size_t( nh ) );
	dstCov.assign( size_t( nw ) * size_t( nh ), 0 );
	const bool useMask = ( srcCov != nullptr && srcCov->size() == size_t( cw ) * size_t( ch ) );
	auto decLin = []( quint8 b ) -> float {
		const float f = float( b ) * ( 1.0f / 255.0f );
		return f * f * 4.0f;
	};
	auto encByte = []( float lin ) -> quint32 {
		const float e = std::sqrt( qBound( 0.0f, lin * 0.25f, 1.0f ) );
		return quint32( qBound( 0, int( e * 255.0f + 0.5f ), 255 ) );
	};
	for ( int y = 0; y < nh; y++ ) {
		for ( int x = 0; x < nw; x++ ) {
			float lr = 0, lg = 0, lb = 0, lrA = 0, lgA = 0, lbA = 0;
			float la = 0, lw = 0, aSum = 0, laA = 0, lwA = 0, aSumA = 0;
			int n = 0;
			for ( int dy = 0; dy < 2; dy++ ) {
				const int sy = std::min( ch - 1, y * 2 + dy );
				for ( int dx = 0; dx < 2; dx++ ) {
					const int sx = std::min( cw - 1, x * 2 + dx );
					const size_t si = size_t( sy ) * size_t( cw ) + size_t( sx );
					const quint32 p = src[si];
					const float af = float( ( p >> 24 ) & 0xFF ) * ( 1.0f / 255.0f );
					const float r = decLin( quint8( ( p >> 16 ) & 0xFF ) );
					const float g = decLin( quint8( ( p >> 8 ) & 0xFF ) );
					const float b = decLin( quint8( p & 0xFF ) );
					const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
					lrA += r; lgA += g; lbA += b;
					laA += af * lum; lwA += lum; aSumA += af;
					if ( !useMask || (*srcCov)[si] ) {
						lr += r; lg += g; lb += b;
						la += af * lum; lw += lum; aSum += af;
						n++;
					}
				}
			}
			const size_t di = size_t( y ) * size_t( nw ) + size_t( x );
			const float inv = ( n > 0 ) ? ( 1.0f / float( n ) ) : 0.25f;
			const float outA = ( n > 0 )
				? ( ( lw > 1e-6f ) ? ( la / lw ) : ( aSum * inv ) )
				: ( ( lwA > 1e-6f ) ? ( laA / lwA ) : ( aSumA * 0.25f ) );
			const quint32 aByte = quint32( qBound( 0, int( outA * 255.0f + 0.5f ), 255 ) );
			dst[di] = ( aByte << 24 )
				| ( encByte( ( n > 0 ? lr : lrA ) * inv ) << 16 )
				| ( encByte( ( n > 0 ? lg : lgA ) * inv ) << 8 )
				| encByte( ( n > 0 ? lb : lbA ) * inv );
			if ( n > 0 ) dstCov[di] = 1;
		}
	}
}

static bool writeDdsBc1( const QString & path, int w, int h, const std::vector<quint32> & argb, bool srgb,
	const std::vector<quint8> * covered = nullptr, bool hdrPerceptualEmis = false )
{
	std::vector<std::vector<quint8>> mips;
	std::vector<quint32> cur = argb;
	std::vector<quint8> curCov;
	if ( covered && covered->size() == argb.size() ) curCov = *covered;
	std::vector<quint8> curCutoutMask;
	float refCutoutFrac = 0.0f;
	if ( srgb && !hdrPerceptualEmis )
		buildCutoutRegionMask( cur, curCov.empty() ? nullptr : &curCov, w, h, curCutoutMask, refCutoutFrac );
	int cw = w, ch = h, mipIdx = 0;
	while ( true ) {
		const int bw = std::max( 1, ( cw + 3 ) / 4 );
		const int bh = std::max( 1, ( ch + 3 ) / 4 );
		std::vector<quint8> blk( static_cast<size_t>( bw ) * static_cast<size_t>( bh ) * 8 );
		for ( int by = 0; by < bh; by++ ) {
			for ( int bx = 0; bx < bw; bx++ ) {
				quint32 tile[16];
				for ( int dy = 0; dy < 4; dy++ ) {
					const int sy = std::min( ch - 1, by * 4 + dy );
					for ( int dx = 0; dx < 4; dx++ ) {
						const int sx = std::min( cw - 1, bx * 4 + dx );
						tile[dy * 4 + dx] = cur[size_t( sy ) * size_t( cw ) + size_t( sx )];
					}
				}
				encodeBc1Block( tile, blk.data() + ( size_t( by ) * size_t( bw ) + size_t( bx ) ) * 8 );
			}
		}
		mips.push_back( std::move( blk ) );
		if ( cw <= 1 && ch <= 1 )
			break;
		const int nw = std::max( 1, cw / 2 );
		const int nh = std::max( 1, ch / 2 );
		std::vector<quint32> next;
		std::vector<quint8> nextCov;
		if ( hdrPerceptualEmis ) {
			downsampleHdrEmisMasked( cur, curCov.empty() ? nullptr : &curCov, cw, ch, next, nextCov, nw, nh );
		} else {
			downsampleArgbMasked( cur, curCov.empty() ? nullptr : &curCov, cw, ch, next, nextCov, nw, nh, srgb, srgb );
			if ( srgb && mipIdx < 2 ) {
				std::vector<quint8> nextCutout;
				downsampleMask2x( curCutoutMask, cw, ch, nextCutout, nw, nh );
				curCutoutMask.swap( nextCutout );
				applyDiffuseMipPolish( next, nextCov.empty() ? nullptr : &nextCov, curCutoutMask, refCutoutFrac, nw, nh );
			}
		}
		cur.swap( next );
		if ( !curCov.empty() ) curCov.swap( nextCov );
		cw = nw; ch = nh; mipIdx++;
	}
	return writeDdsDx10( path, w, h, ( srgb && !hdrPerceptualEmis ) ? 72U : 71U, 8, mips );
}

// Wave 123: BC3_UNORM (DXT5) encoder for packed RGBA RMAOS maps (8B BC4 alpha + 8B BC1 RGB)
[[maybe_unused]] static bool writeDdsBc3( const QString & path, int w, int h, const std::vector<quint32> & argb,
	const std::vector<quint8> * covered = nullptr )
{
	std::vector<std::vector<quint8>> mips;
	std::vector<quint32> cur = argb;
	std::vector<quint8> curCov;
	if ( covered && covered->size() == argb.size() ) curCov = *covered;
	int cw = w, ch = h;
	while ( true ) {
		const int bw = std::max( 1, ( cw + 3 ) / 4 );
		const int bh = std::max( 1, ( ch + 3 ) / 4 );
		std::vector<quint8> blk( static_cast<size_t>( bw ) * static_cast<size_t>( bh ) * 16 );
		for ( int by = 0; by < bh; by++ ) {
			for ( int bx = 0; bx < bw; bx++ ) {
				quint32 tile[16];
				quint8 alpha[16];
				for ( int dy = 0; dy < 4; dy++ ) {
					const int sy = std::min( ch - 1, by * 4 + dy );
					for ( int dx = 0; dx < 4; dx++ ) {
						const int sx = std::min( cw - 1, bx * 4 + dx );
						const quint32 p = cur[size_t( sy ) * size_t( cw ) + size_t( sx )];
						tile[dy * 4 + dx] = p;
						alpha[dy * 4 + dx] = quint8( ( p >> 24 ) & 0xFF );
					}
				}
				quint8 * dst = blk.data() + ( size_t( by ) * size_t( bw ) + size_t( bx ) ) * 16;
				encodeBc4BlockUnorm( alpha, dst );
				encodeBc1Block( tile, dst + 8 );
			}
		}
		mips.push_back( std::move( blk ) );
		if ( cw <= 1 && ch <= 1 )
			break;
		const int nw = std::max( 1, cw / 2 );
		const int nh = std::max( 1, ch / 2 );
		std::vector<quint32> next;
		std::vector<quint8> nextCov;
		downsampleArgbMasked( cur, curCov.empty() ? nullptr : &curCov, cw, ch, next, nextCov, nw, nh );
		cur.swap( next );
		if ( !curCov.empty() ) curCov.swap( nextCov );
		cw = nw; ch = nh;
	}
	return writeDdsDx10( path, w, h, 77U, 16, mips ); // DXGI_FORMAT_BC3_UNORM (77)
}

// Wave 141A + 145B + 146: Multi-threaded deterministic BC7_UNORM / BC7_UNORM_SRGB (DXGI 98 / 99, 1.0 B/px)
// for unified .pbrm v6 _n.dds (NormalBent), dense LOD8 _d.dds (BaseColorSrgb), and _rmaos.dds (LinearRgba)!
enum class Bc7Kind { NormalBent, BaseColorSrgb, LinearRgba };

static bool writeDdsBc7( const QString & path, int w, int h, const std::vector<quint32> & argb,
	const std::vector<quint8> * covered = nullptr, Bc7Kind kind = Bc7Kind::NormalBent,
	qint64 * outMs = nullptr, bool * outUsedVk = nullptr,
	std::vector<std::vector<float>> * outToksvigMips = nullptr,
	const std::vector<std::vector<float>> * inToksvigMips = nullptr )
{
	QElapsedTimer tBc7;
	tBc7.start();
	const bool srgb = ( kind == Bc7Kind::BaseColorSrgb );
	const bool renorm3d = ( kind == Bc7Kind::NormalBent );
	if ( outToksvigMips )
		outToksvigMips->clear();
	std::vector<std::vector<quint8>> mips;
	std::vector<quint32> cur = argb;
	std::vector<quint8> curCov;
	if ( covered && covered->size() == argb.size() ) curCov = *covered;
	std::vector<quint8> curCutoutMask;
	float refCutoutFrac = 0.0f;
	if ( srgb )
		buildCutoutRegionMask( cur, curCov.empty() ? nullptr : &curCov, w, h, curCutoutMask, refCutoutFrac );
	int cw = w, ch = h, mipIdx = 0;
	static constexpr int kNormWt[4] = { 2, 2, 1, 1 };
	static constexpr int kColorWt[4] = { 2, 3, 1, 2 };
	static constexpr int kLinearWt[4] = { 2, 2, 2, 1 };
	const int * wt = ( kind == Bc7Kind::BaseColorSrgb ) ? kColorWt
		: ( kind == Bc7Kind::LinearRgba ) ? kLinearWt : kNormWt;
	const unsigned int nThreads = std::max( 1U, std::min( 16U, std::thread::hardware_concurrency() ) );
	const bool vkReady = hlodVkAvailable();
	while ( true ) {
		const int bw = std::max( 1, ( cw + 3 ) / 4 );
		const int bh = std::max( 1, ( ch + 3 ) / 4 );
		std::vector<quint8> blk( static_cast<size_t>( bw ) * static_cast<size_t>( bh ) * 16 );
		bool didVk = false;
		if ( vkReady && bw * bh >= 256 ) {
			didVk = hlodVkEncodeBc7( cur.data(), cw, ch, wt, blk.data() );
			if ( didVk && outUsedVk )
				*outUsedVk = true;
		}
		if ( !didVk ) {
			auto encBand = [&]( int by0, int by1 ) {
				for ( int by = by0; by < by1; by++ ) {
					for ( int bx = 0; bx < bw; bx++ ) {
						uint8_t tile[16][4];
						for ( int dy = 0; dy < 4; dy++ ) {
							const int sy = std::min( ch - 1, by * 4 + dy );
							for ( int dx = 0; dx < 4; dx++ ) {
								const int sx = std::min( cw - 1, bx * 4 + dx );
								const quint32 p = cur[size_t( sy ) * size_t( cw ) + size_t( sx )];
								tile[dy * 4 + dx][0] = uint8_t( ( p >> 16 ) & 0xFF );
								tile[dy * 4 + dx][1] = uint8_t( ( p >> 8 ) & 0xFF );
								tile[dy * 4 + dx][2] = uint8_t( p & 0xFF );
								tile[dy * 4 + dx][3] = uint8_t( ( p >> 24 ) & 0xFF );
							}
						}
						LodgenBc7::encodeBlock( tile, wt, blk.data() + ( size_t( by ) * size_t( bw ) + size_t( bx ) ) * 16 );
					}
				}
			};
			if ( nThreads <= 1U || bh < 16 ) {
				encBand( 0, bh );
			} else {
				std::vector<std::thread> workers;
				const unsigned int nt = std::min<unsigned int>( nThreads, unsigned( bh ) );
				workers.reserve( nt );
				for ( unsigned int i = 0; i < nt; i++ ) {
					const int by0 = int( ( size_t( bh ) * i ) / nt );
					const int by1 = int( ( size_t( bh ) * ( i + 1 ) ) / nt );
					workers.emplace_back( encBand, by0, by1 );
				}
				for ( auto & th : workers ) th.join();
			}
		}
		mips.push_back( std::move( blk ) );
		if ( cw <= 1 && ch <= 1 )
			break;
		const int nw = std::max( 1, cw / 2 );
		const int nh = std::max( 1, ch / 2 );
		std::vector<quint32> next;
		std::vector<quint8> nextCov;
		if ( renorm3d ) {
			// Wave 158B (#9): 3D unit-vector normal + bent-normal downsample & Toksvig sig2 pyramid!
			std::vector<float> sig2Mip;
			downsampleNormalBent3d( cur, curCov.empty() ? nullptr : &curCov, cw, ch, next, nextCov, sig2Mip, nw, nh );
			if ( outToksvigMips )
				outToksvigMips->push_back( std::move( sig2Mip ) );
		} else {
			downsampleArgbMasked( cur, curCov.empty() ? nullptr : &curCov, cw, ch, next, nextCov, nw, nh, srgb, srgb );
			if ( srgb && mipIdx < 2 ) {
				std::vector<quint8> nextCutout;
				downsampleMask2x( curCutoutMask, cw, ch, nextCutout, nw, nh );
				curCutoutMask.swap( nextCutout );
				applyDiffuseMipPolish( next, nextCov.empty() ? nullptr : &nextCov, curCutoutMask, refCutoutFrac, nw, nh );
			} else if ( kind == Bc7Kind::LinearRgba && inToksvigMips && size_t( mipIdx ) < inToksvigMips->size() ) {
				// Wave 158B (#9): Fold per-mip Toksvig/LEAN normal variance into _rmaos.dds R channel (roughness)!
				const std::vector<float> & sig2 = (*inToksvigMips)[size_t( mipIdx )];
				if ( sig2.size() == next.size() ) {
					for ( size_t i = 0; i < next.size(); i++ ) {
						const float rM = float( ( next[i] >> 16 ) & 0xFF ) * ( 1.0f / 255.0f );
						const float roughNew = std::sqrt( qBound( 0.04f, rM * rM + 0.5f * sig2[i], 1.0f ) );
						const quint32 rByte = quint32( qBound( 0, int( roughNew * 255.0f + 0.5f ), 255 ) );
						next[i] = ( next[i] & 0xFF00FFFFU ) | ( rByte << 16 );
					}
				}
			}
		}
		cur.swap( next );
		if ( !curCov.empty() ) curCov.swap( nextCov );
		cw = nw; ch = nh; mipIdx++;
	}
	const bool ok = writeDdsDx10( path, w, h, srgb ? 99U : 98U, 16, mips ); // DXGI_FORMAT_BC7_UNORM_SRGB (99) / BC7_UNORM (98)
	if ( outMs ) *outMs += tBc7.elapsed();
	return ok;
}

static bool writeDdsBc5( const QString & path, int w, int h,
	const std::vector<quint8> & chR, const std::vector<quint8> & chG, bool snorm,
	const std::vector<quint8> * covered = nullptr,
	std::vector<std::vector<float>> * outToksvigSig2Mips = nullptr )
{
	if ( outToksvigSig2Mips )
		outToksvigSig2Mips->clear();
	std::vector<std::vector<quint8>> mips;
	std::vector<quint8> curR = chR, curG = chG;
	std::vector<quint8> curCov;
	if ( covered && covered->size() == chR.size() ) curCov = *covered;
	int cw = w, ch = h;
	while ( true ) {
		const int bw = std::max( 1, ( cw + 3 ) / 4 );
		const int bh = std::max( 1, ( ch + 3 ) / 4 );
		std::vector<quint8> blk( static_cast<size_t>( bw ) * static_cast<size_t>( bh ) * 16 );
		for ( int by = 0; by < bh; by++ ) {
			for ( int bx = 0; bx < bw; bx++ ) {
				quint8 * dst = blk.data() + ( size_t( by ) * size_t( bw ) + size_t( bx ) ) * 16;
				if ( snorm ) {
					qint8 tr[16], tg[16];
					for ( int dy = 0; dy < 4; dy++ ) {
						const int sy = std::min( ch - 1, by * 4 + dy );
						for ( int dx = 0; dx < 4; dx++ ) {
							const int sx = std::min( cw - 1, bx * 4 + dx );
							const size_t idx = size_t( sy ) * size_t( cw ) + size_t( sx );
							const float fx = float( curR[idx] ) * ( 2.0f / 255.0f ) - 1.0f;
							const float fy = float( curG[idx] ) * ( 2.0f / 255.0f ) - 1.0f;
							tr[dy * 4 + dx] = qint8( qBound( -127, int( std::lround( fx * 127.0f ) ), 127 ) );
							tg[dy * 4 + dx] = qint8( qBound( -127, int( std::lround( fy * 127.0f ) ), 127 ) );
						}
					}
					encodeBc4BlockSnorm( tr, dst );
					encodeBc4BlockSnorm( tg, dst + 8 );
				} else {
					quint8 tr[16], tg[16];
					for ( int dy = 0; dy < 4; dy++ ) {
						const int sy = std::min( ch - 1, by * 4 + dy );
						for ( int dx = 0; dx < 4; dx++ ) {
							const int sx = std::min( cw - 1, bx * 4 + dx );
							const size_t idx = size_t( sy ) * size_t( cw ) + size_t( sx );
							tr[dy * 4 + dx] = curR[idx];
							tg[dy * 4 + dx] = curG[idx];
						}
					}
					encodeBc4BlockUnorm( tr, dst );
					encodeBc4BlockUnorm( tg, dst + 8 );
				}
			}
		}
		mips.push_back( std::move( blk ) );
		if ( cw <= 1 && ch <= 1 )
			break;
		const int nw = std::max( 1, cw / 2 );
		const int nh = std::max( 1, ch / 2 );
		std::vector<quint8> nR( static_cast<size_t>( nw ) * static_cast<size_t>( nh ) );
		std::vector<quint8> nG( static_cast<size_t>( nw ) * static_cast<size_t>( nh ) );
		std::vector<quint8> nextCov( static_cast<size_t>( nw ) * static_cast<size_t>( nh ), 0 );
		const bool useMask = !curCov.empty();
		std::vector<float> sig2Mip;
		if ( outToksvigSig2Mips )
			sig2Mip.assign( static_cast<size_t>( nw ) * static_cast<size_t>( nh ), 0.0f );
		for ( int y = 0; y < nh; y++ ) {
			for ( int x = 0; x < nw; x++ ) {
				const size_t di = size_t( y ) * size_t( nw ) + size_t( x );
				if ( outToksvigSig2Mips ) {
					float nxS = 0.0f, nyS = 0.0f, nzS = 0.0f;
					float nxA = 0.0f, nyA = 0.0f, nzA = 0.0f;
					int n = 0;
					for ( int dy = 0; dy < 2; dy++ ) {
						const int sy = std::min( ch - 1, y * 2 + dy );
						for ( int dx = 0; dx < 2; dx++ ) {
							const int sx = std::min( cw - 1, x * 2 + dx );
							const size_t idx = size_t( sy ) * size_t( cw ) + size_t( sx );
							float nx = float( curR[idx] ) * ( 2.0f / 255.0f ) - 1.0f;
							float ny = float( curG[idx] ) * ( 2.0f / 255.0f ) - 1.0f;
							const float l2 = nx * nx + ny * ny;
							float nz;
							if ( l2 > 0.99f ) {
								const float inv = std::sqrt( 0.99f / l2 );
								nx *= inv; ny *= inv;
								nz = std::sqrt( 0.01f );
							} else {
								nz = std::sqrt( std::max( 0.0f, 1.0f - l2 ) );
							}
							nxA += nx; nyA += ny; nzA += nz;
							if ( !useMask || curCov[idx] ) { nxS += nx; nyS += ny; nzS += nz; n++; }
						}
					}
					const float inv = ( n > 0 ) ? ( 1.0f / float( n ) ) : 0.25f;
					const float anx = ( n > 0 ? nxS : nxA ) * inv;
					const float any = ( n > 0 ? nyS : nyA ) * inv;
					const float anz = ( n > 0 ? nzS : nzA ) * inv;
					const float lenN = std::sqrt( anx * anx + any * any + anz * anz );
					const float invLenN = 1.0f / std::max( lenN, 1e-4f );
					float unx = anx * invLenN, uny = any * invLenN;
					const float ul2 = unx * unx + uny * uny;
					if ( ul2 > 0.99f ) {
						const float invU = std::sqrt( 0.99f / ul2 );
						unx *= invU; uny *= invU;
					}
					sig2Mip[di] = std::max( 0.0f, ( 1.0f - std::min( 1.0f, lenN ) ) / std::max( lenN, 0.05f ) );
					nR[di] = quint8( qBound( 0, int( ( unx * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
					nG[di] = quint8( qBound( 0, int( ( uny * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
					if ( n > 0 ) nextCov[di] = 1;
				} else {
					int sr = 0, sg = 0, n = 0, srAll = 0, sgAll = 0;
					for ( int dy = 0; dy < 2; dy++ ) {
						const int sy = std::min( ch - 1, y * 2 + dy );
						for ( int dx = 0; dx < 2; dx++ ) {
							const int sx = std::min( cw - 1, x * 2 + dx );
							const size_t idx = size_t( sy ) * size_t( cw ) + size_t( sx );
							srAll += curR[idx]; sgAll += curG[idx];
							if ( !useMask || curCov[idx] ) { sr += curR[idx]; sg += curG[idx]; n++; }
						}
					}
					if ( n > 0 ) {
						nR[di] = quint8( ( sr + n / 2 ) / n );
						nG[di] = quint8( ( sg + n / 2 ) / n );
						nextCov[di] = 1;
					} else {
						nR[di] = quint8( ( srAll + 2 ) / 4 );
						nG[di] = quint8( ( sgAll + 2 ) / 4 );
					}
				}
			}
		}
		if ( outToksvigSig2Mips )
			outToksvigSig2Mips->push_back( std::move( sig2Mip ) );
		if ( useMask && nw > 1 && nh > 1 ) {
			std::vector<quint8> filled = nextCov;
			for ( int pass = 0; pass < 3; pass++ ) {
				std::vector<quint8> nf = filled;
				bool any = false;
				for ( int y = 0; y < nh; y++ ) {
					for ( int x = 0; x < nw; x++ ) {
						const size_t i = size_t( y ) * size_t( nw ) + size_t( x );
						if ( filled[i] ) continue;
						int sr = 0, sg = 0, n = 0;
						const int offs[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
						for ( const auto & o : offs ) {
							const int sx = x + o[0], sy = y + o[1];
							if ( sx < 0 || sx >= nw || sy < 0 || sy >= nh ) continue;
							const size_t j = size_t( sy ) * size_t( nw ) + size_t( sx );
							if ( !filled[j] ) continue;
							sr += nR[j]; sg += nG[j]; n++;
						}
						if ( n > 0 ) {
							nR[i] = quint8( ( sr + n / 2 ) / n );
							nG[i] = quint8( ( sg + n / 2 ) / n );
							nf[i] = 1; any = true;
						}
					}
				}
				filled.swap( nf );
				if ( !any ) break;
			}
		}
		curR.swap( nR ); curG.swap( nG );
		if ( useMask ) curCov.swap( nextCov );
		cw = nw; ch = nh;
	}
	return writeDdsDx10( path, w, h, snorm ? 84U : 83U, 16, mips ); // BC5_SNORM (84) / BC5_UNORM (83)
}

static bool writeDdsBc4( const QString & path, int w, int h,
	const std::vector<quint8> & chR, const std::vector<quint8> * covered = nullptr )
{
	std::vector<std::vector<quint8>> mips;
	std::vector<quint8> curR = chR;
	std::vector<quint8> curCov;
	if ( covered && covered->size() == chR.size() ) curCov = *covered;
	int cw = w, ch = h;
	while ( true ) {
		const int bw = std::max( 1, ( cw + 3 ) / 4 );
		const int bh = std::max( 1, ( ch + 3 ) / 4 );
		std::vector<quint8> blk( static_cast<size_t>( bw ) * static_cast<size_t>( bh ) * 8 );
		for ( int by = 0; by < bh; by++ ) {
			for ( int bx = 0; bx < bw; bx++ ) {
				quint8 * dst = blk.data() + ( size_t( by ) * size_t( bw ) + size_t( bx ) ) * 8;
				quint8 tr[16];
				for ( int dy = 0; dy < 4; dy++ ) {
					const int sy = std::min( ch - 1, by * 4 + dy );
					for ( int dx = 0; dx < 4; dx++ ) {
						const int sx = std::min( cw - 1, bx * 4 + dx );
						tr[dy * 4 + dx] = curR[size_t( sy ) * size_t( cw ) + size_t( sx )];
					}
				}
				encodeBc4BlockUnorm( tr, dst );
			}
		}
		mips.push_back( std::move( blk ) );
		if ( cw <= 1 && ch <= 1 )
			break;
		const int nw = std::max( 1, cw / 2 );
		const int nh = std::max( 1, ch / 2 );
		std::vector<quint8> nR( static_cast<size_t>( nw ) * static_cast<size_t>( nh ) );
		std::vector<quint8> nextCov( static_cast<size_t>( nw ) * static_cast<size_t>( nh ), 0 );
		const bool useMask = !curCov.empty();
		for ( int y = 0; y < nh; y++ ) {
			for ( int x = 0; x < nw; x++ ) {
				int sr = 0, n = 0, srAll = 0;
				for ( int dy = 0; dy < 2; dy++ ) {
					const int sy = std::min( ch - 1, y * 2 + dy );
					for ( int dx = 0; dx < 2; dx++ ) {
						const int sx = std::min( cw - 1, x * 2 + dx );
						const size_t idx = size_t( sy ) * size_t( cw ) + size_t( sx );
						srAll += curR[idx];
						if ( !useMask || curCov[idx] ) { sr += curR[idx]; n++; }
					}
				}
				const size_t di = size_t( y ) * size_t( nw ) + size_t( x );
				if ( n > 0 ) {
					nR[di] = quint8( ( sr + n / 2 ) / n );
					nextCov[di] = 1;
				} else {
					nR[di] = quint8( ( srAll + 2 ) / 4 );
				}
			}
		}
		curR.swap( nR );
		if ( useMask ) curCov.swap( nextCov );
		cw = nw; ch = nh;
	}
	return writeDdsDx10( path, w, h, 80U, 8, mips ); // BC4_UNORM (DXGI_FORMAT_BC4_UNORM = 80)
}

// ============================================================================
// 4. NIF World-Transform Loader (FO4 bs_ver=130 & FO76 bs_ver=155)
// ============================================================================
static Transform worldTransformOf( const NifModel & nif, int block )
{
	std::vector<int> chain;
	int cur = block;
	for ( int guard = 0; cur >= 0 && guard < 64; guard++ ) {
		chain.push_back( cur );
		cur = nif.getParent( cur );
	}
	Transform xf;
	for ( int i = int( chain.size() ) - 1; i >= 0; i-- ) {
		const QModelIndex idx = nif.getBlockIndex( chain[size_t( i )] );
		if ( !idx.isValid() )
			continue;
		const QModelIndex iT = nif.getIndex( idx, "Translation" );
		const QModelIndex iR = nif.getIndex( idx, "Rotation" );
		const QModelIndex iS = nif.getIndex( idx, "Scale" );
		if ( !iT.isValid() && !iR.isValid() && !iS.isValid() )
			continue;
		Transform loc;
		if ( iT.isValid() ) loc.translation = nif.get<Vector3>( iT );
		if ( iR.isValid() ) loc.rotation = nif.get<Matrix>( iR );
		if ( iS.isValid() ) loc.scale = nif.get<float>( iS );
		xf = xf * loc;
	}
	return xf;
}

static bool loadSourceNif( const QString & nifPath, AssetStack & assets,
	std::vector<SrcMaterial> & materials, TriBvh & bvh,
	quint32 & outHeaderVer, quint32 & outUserVer, quint32 & outBsVer, QString * error,
	Vector3 * outFirstShapeOrigin = nullptr, int * outSidecarPbrm = nullptr )
{
	if ( outSidecarPbrm ) *outSidecarPbrm = 0;
	NifModel nif;
	if ( !nif.loadFromFile( nifPath ) ) {
		if ( error ) *error = QString( "failed to load input NIF: %1" ).arg( nifPath );
		return false;
	}
	outHeaderVer = nif.getVersionNumber();
	outUserVer = nif.getUserVersion();
	outBsVer = nif.getBSVersion();
	bool capturedOrigin = false;

	QHash<QString, int> matMap;
	struct MatDesc {
		QString tex0, tex1, texSpecOrL, texRefl, g2pTex, texRmaos, texGlow;
		bool g2pFlag = false, isFo76L = false, isPbrm = false, isLegacyMetal = false, isDecal = false, isAlphaTest = false, ownEmit = false;
		float g2pScale = 1.0f, smooth = 0.5f, specMult = 1.0f;
		Vector3 emitColor = Vector3( 0, 0, 0 );
		float emitMult = 0.0f;
		float roughConst = 0.82f, metalConst = 0.0f, aoConst = 1.0f, specWConst = 1.0f;
		bool ovRough = false, ovMetal = false, ovAo = false, ovSpecW = false;
		quint8 macroClass = 0;
	};
	auto getOrAddMat = [&]( const MatDesc & md ) -> int {
		const QString key = md.tex0.toLower() + QChar( '|' ) + md.tex1.toLower() + QChar( '|' )
			+ md.texSpecOrL.toLower() + QChar( '|' ) + md.texRefl.toLower()
			+ QChar( '|' ) + ( md.g2pFlag ? md.g2pTex.toLower() : QString() )
			+ QChar( '|' ) + md.texRmaos.toLower() + QChar( '|' ) + md.texGlow.toLower()
			+ QString( "|%1|%2|%3|%4|%5|%6|%7|%8|%9|%10|%11" )
				.arg( md.g2pFlag ? 1 : 0 ).arg( double( md.g2pScale ), 0, 'f', 3 )
				.arg( double( md.smooth ), 0, 'f', 2 ).arg( md.isFo76L ? 1 : 0 )
				.arg( md.isPbrm ? 1 : 0 ).arg( md.isLegacyMetal ? 1 : 0 )
				.arg( md.isDecal ? 1 : 0 ).arg( md.isAlphaTest ? 1 : 0 )
				.arg( md.ownEmit ? 1 : 0 ).arg( double( md.emitMult ), 0, 'f', 2 )
				.arg( int( md.macroClass ) );
		auto it = matMap.constFind( key );
		if ( it != matMap.constEnd() )
			return it.value();
		SrcMaterial m;
		// Wave 145B: Store paths only during loadSourceNif so NifModel is freed BEFORE DDSTexture16 decoding!
		m.tex0Path = md.tex0;
		m.tex1Path = md.tex1;
		m.texSpecPath = md.texSpecOrL;
		m.texReflPath = md.texRefl;
		m.texRmaosPath = md.texRmaos;
		m.texGlowPath = md.texGlow;
		m.g2pFlag = md.g2pFlag;
		m.g2pScale = md.g2pScale;
		if ( md.g2pFlag && !md.g2pTex.isEmpty() )
			m.g2pTexPath = md.g2pTex;
		m.smoothness = qBound( 0.05f, md.smooth, 1.0f );
		m.specMult = qBound( 0.0f, md.specMult, 2.0f );
		m.isFo76Lighting = md.isFo76L;
		m.isPbrm = md.isPbrm;
		m.isLegacyMetal = md.isLegacyMetal;
		m.isDecal = md.isDecal;
		m.isAlphaTest = md.isAlphaTest;
		m.ownEmit = md.ownEmit;
		m.emitColor = md.emitColor;
		m.emitMult = md.emitMult;
		m.roughConst = md.roughConst;
		m.metalConst = md.metalConst;
		m.aoConst = md.aoConst;
		m.specWConst = md.specWConst;
		m.ovRough = md.ovRough;
		m.ovMetal = md.ovMetal;
		m.ovAo = md.ovAo;
		m.ovSpecW = md.ovSpecW;
		m.macroClass = md.macroClass;
		const int id = int( materials.size() );
		materials.push_back( std::move( m ) );
		matMap.insert( key, id );
		return id;
	};

	// FO76 BSShaderCRC32 constants for non-BGSM Shader Property Data
	constexpr quint32 kCrcGreyscaleToPalette = 0x3D62E764U; // Greyscale_To_PaletteColor
	constexpr quint32 kCrcVertexColors = 0x8F8A3D58U;       // Vertex_Colors

	const int nb = nif.getBlockCount();
	for ( int b = 0; b < nb; b++ ) {
		const QModelIndex iShape = nif.getBlockIndex( b );
		if ( !nif.isNiBlock( iShape, "BSTriShape" ) && !nif.isNiBlock( iShape, "BSSubIndexTriShape" )
			&& !nif.isNiBlock( iShape, "BSMeshLODTriShape" ) )
			continue;
		if ( ( nif.get<quint32>( iShape, "Flags" ) & 1U ) != 0 )
			continue;
		const QString shapeNameLo = nif.get<QString>( iShape, "Name" ).toLower();
		const quint8 shapeCat = shapeNameLo.contains( QLatin1String( "-bakeonly" ) ) ? 3
			: shapeNameLo.contains( QLatin1String( "-rock" ) ) ? 1
			: shapeNameLo.contains( QLatin1String( "-prop" ) ) ? 2 : 0;
		const bool shapeHasAlpha = shapeNameLo.contains( QLatin1String( "-at" ) )
			|| nif.getBlockIndex( nif.getLink( iShape, "Alpha Property" ) ).isValid();
		quint64 shapeXespKey = 0;
		{
			const int xPos = shapeNameLo.indexOf( QLatin1String( "|xesp_" ) );
			if ( xPos >= 0 ) {
				const QString tail = shapeNameLo.mid( xPos + 6 );
				const int uPos = tail.indexOf( QChar( '_' ) );
				if ( uPos > 0 ) {
					bool okId = false, okOpp = false;
					const quint32 parentId = tail.left( uPos ).toUInt( &okId, 16 );
					const int opp = tail.mid( uPos + 1, 1 ).toInt( &okOpp );
					if ( okId && parentId != 0 )
						shapeXespKey = ( quint64( parentId ) << 1 ) | quint64( ( okOpp && opp != 0 ) ? 1ULL : 0ULL );
				}
			}
		}
		int shapeProtoId = -1;
		{
			const int pPos = shapeNameLo.indexOf( QLatin1String( "|proto_" ) );
			if ( pPos >= 0 ) {
				const QString pTail = shapeNameLo.mid( pPos + 7 );
				const int endBar = pTail.indexOf( QChar( '|' ) );
				bool okPid = false;
				const int pid = ( endBar >= 0 ? pTail.left( endBar ) : pTail ).toInt( &okPid );
				if ( okPid && pid >= 0 )
					shapeProtoId = pid;
			}
		}
		const int shLink = nif.getLink( iShape, "Shader Property" );
		const QModelIndex iShader = nif.getBlockIndex( shLink );
		if ( !iShader.isValid() || !nif.isNiBlock( iShader, "BSLightingShaderProperty" ) )
			continue;

		QString matPath = nif.get<QString>( iShader, "Name" ).trimmed();
		QString tex0, tex1, tex2, tex3, texSpec, texFo76Refl, texFo76Light, texRmaos;
		bool g2pFlag = false;
		bool useVCol = false;
		bool ownEmit = false;
		bool isPbrmMat = false;
		float g2pScale = 1.0f;
		float smooth = 0.5f;
		float specMult = 1.0f;
		Vector3 emitColor( 0, 0, 0 );
		float emitMult = 0.0f;
		float roughConst = 0.82f, metalConst = 0.0f, aoConst = 1.0f, specWConst = 1.0f;
		bool ovRough = false, ovMetal = false, ovAo = false, ovSpecW = false;

		const QModelIndex iSPData = ( outBsVer >= 155U ) ? nif.getIndex( iShader, "Shader Property Data" ) : QModelIndex();
		const QModelIndex iPropRoot = iSPData.isValid() ? iSPData : iShader;

		if ( outBsVer >= 155U && iSPData.isValid() ) {
			const auto sf1Arr = nif.getArray<quint32>( iSPData, "SF1" );
			const auto sf2Arr = nif.getArray<quint32>( iSPData, "SF2" );
			for ( quint32 crc : sf1Arr ) {
				if ( crc == kCrcGreyscaleToPalette ) g2pFlag = true;
			}
			for ( quint32 crc : sf2Arr ) {
				if ( crc == kCrcVertexColors ) useVCol = true;
			}
		} else {
			const quint32 sf1 = nif.get<quint32>( iShader, "Shader Flags 1" );
			g2pFlag = ( sf1 & ( 1U << 4 ) ) != 0;
			ownEmit = ( sf1 & ( 1U << 22 ) ) != 0;
			useVCol = ( nif.get<quint32>( iShader, "Shader Flags 2" ) & 0x20U ) != 0;
			if ( ownEmit ) {
				const Color3 ec = nif.get<Color3>( iShader, "Emissive Color" );
				emitColor = Vector3( ec.red(), ec.green(), ec.blue() );
				emitMult = nif.get<float>( iShader, "Emissive Multiple" );
				if ( !std::isfinite( emitMult ) || emitMult < 0.0f ) emitMult = 0.0f;
			}
		}
		g2pScale = nif.get<float>( iPropRoot, "Grayscale to Palette Scale" );
		if ( !std::isfinite( g2pScale ) || g2pScale < 0.0f ) g2pScale = 1.0f;
		smooth = nif.get<float>( iPropRoot, "Smoothness" );
		if ( !std::isfinite( smooth ) || smooth <= 0.0f ) smooth = 0.5f;
		specMult = nif.get<float>( iPropRoot, "Specular Strength" );
		if ( !std::isfinite( specMult ) || specMult <= 0.0f ) specMult = 1.0f;

		const QModelIndex iTexSet = nif.getBlockIndex( nif.getLink( iPropRoot, "Texture Set" ) );
		if ( iTexSet.isValid() ) {
			const QModelIndex iArr = nif.getIndex( iTexSet, "Textures" );
			const int nt = iArr.isValid() ? nif.rowCount( iArr ) : 0;
			if ( nt > 0 ) tex0 = nif.get<QString>( nif.index( 0, 0, iArr ) );
			if ( nt > 1 ) tex1 = nif.get<QString>( nif.index( 1, 0, iArr ) );
			if ( nt > 2 ) tex2 = nif.get<QString>( nif.index( 2, 0, iArr ) );
			if ( nt > 3 ) tex3 = nif.get<QString>( nif.index( 3, 0, iArr ) );
			if ( nt > 7 ) texSpec = nif.get<QString>( nif.index( 7, 0, iArr ) );
			if ( outBsVer >= 155U ) {
				if ( nt > 9 ) texFo76Refl = nif.get<QString>( nif.index( 9, 0, iArr ) );
				if ( nt > 10 ) texFo76Light = nif.get<QString>( nif.index( 10, 0, iArr ) );
			}
		}

		bool skipMat = false;
		bool matIsDecal = false;
		if ( iShader.isValid() && nif.blockInherits( iShader, "BSLightingShaderProperty" ) ) {
			const quint32 sf1Dec = nif.get<quint32>( iShader, "Shader Flags 1" );
			if ( ( sf1Dec & ( ( 1U << 26 ) | ( 1U << 27 ) ) ) != 0 )
				matIsDecal = true;
		}
		auto applyPbrmMat = [&]( const PbrmMaterial & pm ) {
			isPbrmMat = true;
			if ( pm.baseColor.enabled && pm.baseColor.pathValid ) tex0 = pm.baseColor.lookupPath;
			if ( pm.normal.enabled && pm.normal.pathValid ) tex1 = pm.normal.lookupPath;
			if ( pm.rmaos.enabled && pm.rmaos.pathValid ) texRmaos = pm.rmaos.lookupPath;
			if ( pm.emissive.enabled && pm.emissive.pathValid ) {
				tex2 = pm.emissive.lookupPath;
				ownEmit = true;
				emitColor = Vector3( pm.emissiveRGB[0], pm.emissiveRGB[1], pm.emissiveRGB[2] );
				emitMult = std::max( 0.0f, pm.emissiveIntensity );
			}
			roughConst = pm.roughness; ovRough = pm.overrideRoughness;
			metalConst = pm.metallic;  ovMetal = pm.overrideMetallic;
			aoConst = pm.ao;           ovAo = pm.overrideAo;
			specWConst = pm.specularWeight; ovSpecW = pm.overrideSpecularWeight;
		};
		if ( matPath.endsWith( QLatin1String( ".pbrm" ), Qt::CaseInsensitive ) ) {
			QByteArray pbytes;
			if ( assets.readFile( matPath, "materials", ".pbrm", pbytes ) ) {
				const PbrmMaterial pm = pbrmParse( pbytes );
				if ( pm.ok && !pm.unsupported )
					applyPbrmMat( pm );
			}
		} else if ( matPath.endsWith( QLatin1String( ".bgsm" ), Qt::CaseInsensitive ) ) {
			// Wave 141A: Sidecar .pbrm discovery — prefer modded sidecar .pbrm over vanilla .bgsm
			// so modded OpenPBR buildings and vanilla BGSM buildings mix onto 1 unified .pbrm v6 chunk atlas!
			bool loadedSidecar = false;
			const QString sidecarPath = matPath.left( matPath.size() - 5 ) + QStringLiteral( ".pbrm" );
			QByteArray pbytes;
			if ( assets.readFile( sidecarPath, "materials", ".pbrm", pbytes ) ) {
				const PbrmMaterial pm = pbrmParse( pbytes );
				if ( pm.ok && !pm.unsupported ) {
					applyPbrmMat( pm );
					loadedSidecar = true;
					if ( outSidecarPbrm ) (*outSidecarPbrm)++;
				}
			}
			QByteArray mbytes;
			if ( !loadedSidecar && assets.readFile( matPath, "materials", ".bgsm", mbytes ) ) {
				ShaderMaterial sm( mbytes );
				if ( sm.isValid() ) {
					const QString matLo = matPath.toLower();
					const bool isOpeningDecal = ( shapeCat == 3 )
						|| matLo.contains( QLatin1String( "window" ) )
						|| matLo.contains( QLatin1String( "door" ) )
						|| matLo.contains( QLatin1String( "shutter" ) )
						|| matLo.contains( QLatin1String( "glass" ) );
					// Wave 129+132: keep architectural window/door decal BGSMs (e.g. WindowFrameDecal01.BGSM)
					// so Museum of Freedom & townhouse windows bake cleanly into LOD8/LOD16 atlases!
					matIsDecal = matIsDecal || sm.hasDecal();
					if ( sm.hasAlphaBlend() || ( sm.hasDecal() && !isOpeningDecal ) )
						skipMat = true;
					// ShaderMaterial::textures() slot order:
					// [0]=diffuse, [1]=normal, [2]=FO4 specular (_s), [3]=greyscale (_g),
					// [6]=FO76 reflectivity (_r), [7]=FO76 lighting (_l)
					const QStringList & t = sm.textures();
					if ( t.size() > 0 && !t[0].isEmpty() ) tex0 = t[0];
					if ( t.size() > 1 && !t[1].isEmpty() ) tex1 = t[1];
					if ( t.size() > 2 && !t[2].isEmpty() ) texSpec = t[2];
					if ( t.size() > 3 && !t[3].isEmpty() ) tex3 = t[3];
					if ( outBsVer >= 155U ) {
						if ( t.size() > 6 && !t[6].isEmpty() ) texFo76Refl = t[6];
						if ( t.size() > 7 && !t[7].isEmpty() ) texFo76Light = t[7];
					}
					g2pFlag = sm.hasGrayscaleToPaletteColor();
					g2pScale = sm.grayscaleToPaletteScale();
					smooth = sm.smoothness();
					specMult = sm.specularStrength();
				}
			}
		}
		if ( skipMat || tex0.trimmed().isEmpty() )
			continue;
		const bool isFo76L = ( outBsVer >= 155U && !texFo76Light.isEmpty() );
		bool isLegacyMetal = false;
		if ( !isPbrmMat ) {
			const QString mp = ( matPath + QChar( ' ' ) + tex0 ).toLower();
			const bool nonMetal = mp.contains( QLatin1String( "brick" ) ) || mp.contains( QLatin1String( "wood" ) )
				|| mp.contains( QLatin1String( "concrete" ) ) || mp.contains( QLatin1String( "plaster" ) )
				|| mp.contains( QLatin1String( "stone" ) ) || mp.contains( QLatin1String( "dirt" ) )
				|| mp.contains( QLatin1String( "asphalt" ) ) || mp.contains( QLatin1String( "glass" ) );
			if ( !nonMetal ) {
				isLegacyMetal = mp.contains( QLatin1String( "metal" ) ) || mp.contains( QLatin1String( "steel" ) )
					|| mp.contains( QLatin1String( "wroughtiron" ) ) || mp.contains( QLatin1String( "castiron" ) )
					|| mp.contains( QLatin1String( "_iron" ) ) || mp.contains( QLatin1String( "chrome" ) )
					|| mp.contains( QLatin1String( "vertibird" ) ) || mp.contains( QLatin1String( "aluminum" ) )
					|| mp.contains( QLatin1String( "corrugated" ) ) || mp.contains( QLatin1String( "tinroof" ) )
					|| mp.contains( QLatin1String( "tincan" ) ) || mp.contains( QLatin1String( "sheetmetal" ) )
					|| mp.contains( QLatin1String( "industrial" ) ) || mp.contains( QLatin1String( "generator" ) )
					|| mp.contains( QLatin1String( "pipe" ) ) || mp.contains( QLatin1String( "tank" ) )
					|| mp.contains( QLatin1String( "machinery" ) );
			}
		}
		MatDesc md;
		md.tex0 = tex0; md.tex1 = tex1;
		md.texSpecOrL = isFo76L ? texFo76Light : texSpec;
		md.texRefl = texFo76Refl; md.g2pTex = tex3;
		md.texRmaos = texRmaos; md.texGlow = ownEmit ? tex2 : QString();
		md.g2pFlag = g2pFlag; md.g2pScale = g2pScale;
		md.smooth = smooth; md.specMult = specMult;
		md.isFo76L = isFo76L; md.isPbrm = isPbrmMat; md.isLegacyMetal = isLegacyMetal; md.isDecal = matIsDecal || ( shapeCat == 3 );
		md.isAlphaTest = shapeHasAlpha;
		md.ownEmit = ownEmit; md.emitColor = emitColor; md.emitMult = emitMult;
		md.roughConst = roughConst; md.metalConst = metalConst;
		md.aoConst = aoConst; md.specWConst = specWConst;
		md.ovRough = ovRough; md.ovMetal = ovMetal; md.ovAo = ovAo; md.ovSpecW = ovSpecW;
		md.macroClass = classifyMacroSurfaceClass( matPath, tex0, isLegacyMetal || ( isPbrmMat && metalConst >= 0.45f ), shapeCat );
		const int matId = getOrAddMat( md );

		const QModelIndex iVD = nif.getIndex( iShape, "Vertex Data" );
		const int nv = int( nif.get<quint32>( iShape, "Num Vertices" ) );
		if ( nv < 3 || !iVD.isValid() )
			continue;
		const QVector<Triangle> tris = nif.getArray<Triangle>( nif.getIndex( iShape, "Triangles" ) );
		if ( tris.isEmpty() )
			continue;

		const BSVertexDesc vdesc = nif.get<BSVertexDesc>( iShape, "Vertex Desc" );
		const bool fullPrec = ( ( vdesc.Value() >> 44 ) & 0x400 ) != 0;
		const QModelIndex row0 = nif.index( 0, 0, iVD );
		const bool hasUv = nif.getIndex( row0, "UV" ).isValid();
		const bool hasNrm = nif.getIndex( row0, "Normal" ).isValid();
		const bool hasTan = nif.getIndex( row0, "Tangent" ).isValid();
		const bool hasBitX = nif.getIndex( row0, "Bitangent X" ).isValid();
		const bool hasCol = nif.getIndex( row0, "Vertex Colors" ).isValid();
		const Transform xf = worldTransformOf( nif, b );
		if ( outFirstShapeOrigin && !capturedOrigin ) {
			const QModelIndex iT = nif.getIndex( iShape, "Translation" );
			if ( iT.isValid() ) {
				*outFirstShapeOrigin = nif.get<Vector3>( iT );
				capturedOrigin = true;
			}
		}

		std::vector<Vector3> pos( static_cast<size_t>( nv ) );
		std::vector<Vector3> nrm( static_cast<size_t>( nv ), Vector3( 0, 0, 1 ) );
		std::vector<Vector3> bitan( static_cast<size_t>( nv ), Vector3( 1, 0, 0 ) ); // dP/du
		std::vector<Vector3> tang( static_cast<size_t>( nv ), Vector3( 0, 1, 0 ) );  // dP/dv
		std::vector<Vector2> uv( static_cast<size_t>( nv ), Vector2( 0, 0 ) );
		std::vector<Vector3> col( static_cast<size_t>( nv ), Vector3( 1, 1, 1 ) );

		for ( int v = 0; v < nv; v++ ) {
			const QModelIndex row = nif.index( v, 0, iVD );
			const Vector3 lp = fullPrec ? nif.get<Vector3>( row, "Vertex" ) : Vector3( nif.get<HalfVector3>( row, "Vertex" ) );
			pos[size_t( v )] = xf * lp;
			if ( hasUv ) uv[size_t( v )] = Vector2( nif.get<HalfVector2>( row, "UV" ) );
			if ( hasNrm ) {
				Vector3 wn = xf.rotation * Vector3( nif.get<ByteVector3>( row, "Normal" ) );
				if ( wn.length() > 1e-6f ) wn.normalize(); else wn = Vector3( 0, 0, 1 );
				nrm[size_t( v )] = wn;
			}
			if ( hasTan ) {
				Vector3 wt = xf.rotation * Vector3( nif.get<ByteVector3>( row, "Tangent" ) );
				if ( wt.length() > 1e-6f ) wt.normalize();
				tang[size_t( v )] = wt;
			}
			if ( hasBitX ) {
				Vector3 wb = xf.rotation * Vector3( nif.get<float>( row, "Bitangent X" ),
					nif.get<float>( row, "Bitangent Y" ), nif.get<float>( row, "Bitangent Z" ) );
				if ( wb.length() > 1e-6f ) wb.normalize();
				bitan[size_t( v )] = wb;
			} else if ( hasTan ) {
				bitan[size_t( v )] = Vector3::crossproduct( tang[size_t( v )], nrm[size_t( v )] );
				if ( bitan[size_t( v )].length() > 1e-6f ) bitan[size_t( v )].normalize();
			}
			if ( hasCol && useVCol ) {
				const Color4 c = Color4( nif.get<ByteColor4>( row, "Vertex Colors" ) );
				col[size_t( v )] = Vector3( c.red(), c.green(), c.blue() );
			}
		}

		for ( const Triangle & t : tris ) {
			const int c0 = t.v1(), c1 = t.v2(), c2 = t.v3();
			if ( c0 >= nv || c1 >= nv || c2 >= nv )
				continue;
			const Vector3 & p0 = pos[size_t( c0 )];
			const Vector3 & p1 = pos[size_t( c1 )];
			const Vector3 & p2 = pos[size_t( c2 )];
			if ( !isFiniteVec3( p0 ) || !isFiniteVec3( p1 ) || !isFiniteVec3( p2 ) )
				continue;
			const Vector3 crossE = Vector3::crossproduct( p1 - p0, p2 - p0 );
			const float crossLen2 = Vector3::dotproduct( crossE, crossE );
			if ( crossLen2 <= 1e-10f )
				continue; // Drop zero-area / degenerate source triangles
			SrcTri st;
			st.p[0] = p0; st.p[1] = p1; st.p[2] = p2;
			st.faceN = crossE * ( 1.0f / std::sqrt( crossLen2 ) );
			st.n[0] = nrm[size_t( c0 )]; st.n[1] = nrm[size_t( c1 )]; st.n[2] = nrm[size_t( c2 )];
			st.b[0] = bitan[size_t( c0 )]; st.b[1] = bitan[size_t( c1 )]; st.b[2] = bitan[size_t( c2 )];
			st.t[0] = tang[size_t( c0 )]; st.t[1] = tang[size_t( c1 )]; st.t[2] = tang[size_t( c2 )];
			st.uv[0] = uv[size_t( c0 )]; st.uv[1] = uv[size_t( c1 )]; st.uv[2] = uv[size_t( c2 )];
			st.col[0] = col[size_t( c0 )]; st.col[1] = col[size_t( c1 )]; st.col[2] = col[size_t( c2 )];
			st.useVCol = hasCol && useVCol;
			st.matId = matId;
			st.protoId = shapeProtoId;
			st.category = shapeCat;
			st.xespKey = shapeXespKey;
			for ( int k = 0; k < 3; k++ ) {
				st.bmin[k] = std::min( p0[k], std::min( p1[k], p2[k] ) );
				st.bmax[k] = std::max( p0[k], std::max( p1[k], p2[k] ) );
				st.centroid[k] = ( p0[k] + p1[k] + p2[k] ) * ( 1.0f / 3.0f );
			}
			bvh.tris.push_back( st );
		}
	}
	if ( bvh.tris.empty() ) {
		if ( error ) *error = QStringLiteral( "no solid textured triangles found in input NIF" );
		return false;
	}
	bvh.build();
	return true;
}

// Wave 149B: Load source scene straight from in-memory HlodRawSource (zero NifModel DOM, zero fp16 BTO round-trip!).
static bool loadSourceFromRaw( HlodRawSource & raw, AssetStack & assets,
	std::vector<SrcMaterial> & materials, TriBvh & bvh,
	quint32 & outHeaderVer, quint32 & outUserVer, quint32 & outBsVer, QString * error,
	Vector3 * outFirstShapeOrigin = nullptr, int * outSidecarPbrm = nullptr )
{
	if ( outSidecarPbrm ) *outSidecarPbrm = 0;
	outHeaderVer = raw.headerVer ? raw.headerVer : 0x14020007U;
	outUserVer = raw.userVer ? raw.userVer : 12U;
	outBsVer = raw.bsVer ? raw.bsVer : 130U;
	if ( outFirstShapeOrigin )
		*outFirstShapeOrigin = Vector3( raw.chunkOrigin[0], raw.chunkOrigin[1], raw.chunkOrigin[2] );

	QHash<QString, int> matMap;
	struct MatDesc {
		QString tex0, tex1, texSpecOrL, texRefl, g2pTex, texRmaos, texGlow;
		bool g2pFlag = false, isFo76L = false, isPbrm = false, isLegacyMetal = false, isDecal = false, isAlphaTest = false, ownEmit = false;
		float g2pScale = 1.0f, smooth = 0.5f, specMult = 1.0f;
		Vector3 emitColor = Vector3( 0, 0, 0 );
		float emitMult = 0.0f;
		float roughConst = 0.82f, metalConst = 0.0f, aoConst = 1.0f, specWConst = 1.0f;
		bool ovRough = false, ovMetal = false, ovAo = false, ovSpecW = false;
		quint8 macroClass = 0;
	};
	auto getOrAddMat = [&]( const MatDesc & md ) -> int {
		const QString key = md.tex0.toLower() + QChar( '|' ) + md.tex1.toLower() + QChar( '|' )
			+ md.texSpecOrL.toLower() + QChar( '|' ) + md.texRefl.toLower()
			+ QChar( '|' ) + ( md.g2pFlag ? md.g2pTex.toLower() : QString() )
			+ QChar( '|' ) + md.texRmaos.toLower() + QChar( '|' ) + md.texGlow.toLower()
			+ QString( "|%1|%2|%3|%4|%5|%6|%7|%8|%9|%10|%11" )
				.arg( md.g2pFlag ? 1 : 0 ).arg( double( md.g2pScale ), 0, 'f', 3 )
				.arg( double( md.smooth ), 0, 'f', 2 ).arg( md.isFo76L ? 1 : 0 )
				.arg( md.isPbrm ? 1 : 0 ).arg( md.isLegacyMetal ? 1 : 0 )
				.arg( md.isDecal ? 1 : 0 ).arg( md.isAlphaTest ? 1 : 0 )
				.arg( md.ownEmit ? 1 : 0 ).arg( double( md.emitMult ), 0, 'f', 2 )
				.arg( int( md.macroClass ) );
		auto it = matMap.constFind( key );
		if ( it != matMap.constEnd() )
			return it.value();
		SrcMaterial m;
		m.tex0Path = md.tex0;
		m.tex1Path = md.tex1;
		m.texSpecPath = md.texSpecOrL;
		m.texReflPath = md.texRefl;
		m.texRmaosPath = md.texRmaos;
		m.texGlowPath = md.texGlow;
		m.g2pFlag = md.g2pFlag;
		m.g2pScale = md.g2pScale;
		if ( md.g2pFlag && !md.g2pTex.isEmpty() )
			m.g2pTexPath = md.g2pTex;
		m.smoothness = qBound( 0.05f, md.smooth, 1.0f );
		m.specMult = qBound( 0.0f, md.specMult, 2.0f );
		m.isFo76Lighting = md.isFo76L;
		m.isPbrm = md.isPbrm;
		m.isLegacyMetal = md.isLegacyMetal;
		m.isDecal = md.isDecal;
		m.isAlphaTest = md.isAlphaTest;
		m.ownEmit = md.ownEmit;
		m.emitColor = md.emitColor;
		m.emitMult = md.emitMult;
		m.roughConst = md.roughConst;
		m.metalConst = md.metalConst;
		m.aoConst = md.aoConst;
		m.specWConst = md.specWConst;
		m.ovRough = md.ovRough;
		m.ovMetal = md.ovMetal;
		m.ovAo = md.ovAo;
		m.ovSpecW = md.ovSpecW;
		m.macroClass = md.macroClass;
		const int id = int( materials.size() );
		materials.push_back( std::move( m ) );
		matMap.insert( key, id );
		return id;
	};

	size_t estTris = 0;
	for ( const HlodRawBucket & rb : raw.buckets )
		estTris += rb.idx.size() / 3;
	bvh.tris.reserve( estTris );

	for ( HlodRawBucket & rb : raw.buckets ) {
		const size_t nv = rb.pos.size() / 3;
		if ( nv < 3 || rb.idx.size() < 3 ) {
			rb = HlodRawBucket{};
			continue;
		}
		const QString catLo = rb.category.toLower();
		const quint8 shapeCat = ( catLo == QLatin1String( "bakeonly" ) ) ? 3
			: ( catLo == QLatin1String( "rock" ) ) ? 1
			: ( catLo == QLatin1String( "prop" ) ) ? 2 : 0;

		QString tex0 = rb.tex0;
		QString tex1 = rb.tex1;
		QString tex2 = ( rb.glowFlag && !rb.glowTex.isEmpty() ) ? rb.glowTex : QString();
		QString tex3 = ( rb.g2pFlag && !rb.g2pTex.isEmpty() ) ? rb.g2pTex : QString();
		QString texSpec = rb.tex7;
		QString texRmaos;
		bool g2pFlag = rb.g2pFlag && !rb.g2pTex.isEmpty();
		bool ownEmit = rb.ownEmit;
		bool isPbrmMat = false;
		float g2pScale = ( std::isfinite( rb.g2pScale ) && rb.g2pScale >= 0.0f ) ? rb.g2pScale : 1.0f;
		float smooth = ( std::isfinite( rb.smoothness ) && rb.smoothness > 0.0f ) ? rb.smoothness : 0.5f;
		float specMult = ( std::isfinite( rb.specMult ) && rb.specMult > 0.0f ) ? rb.specMult : 1.0f;
		Vector3 emitColor = ownEmit ? Vector3( rb.emitColor[0], rb.emitColor[1], rb.emitColor[2] ) : Vector3( 0, 0, 0 );
		float emitMult = ( ownEmit && std::isfinite( rb.emitMult ) && rb.emitMult >= 0.0f ) ? rb.emitMult : 0.0f;
		float roughConst = 0.82f, metalConst = 0.0f, aoConst = 1.0f, specWConst = 1.0f;
		bool ovRough = false, ovMetal = false, ovAo = false, ovSpecW = false;

		const QString matPath = rb.matName.trimmed();
		const bool matIsAbs = QFileInfo( matPath ).isAbsolute();
		const QString matDir = matIsAbs ? QFileInfo( matPath ).absolutePath() : QString();
		auto resolvePbrmTex = [&]( const QString & lp ) -> QString {
			if ( matIsAbs && !lp.isEmpty() ) {
				const QString sib = matDir + QChar( '/' ) + QFileInfo( QString( lp ).replace( QChar( '\\' ), QChar( '/' ) ) ).fileName();
				if ( QFileInfo::exists( sib ) )
					return sib;
			}
			return lp;
		};
		auto applyPbrmMat = [&]( const PbrmMaterial & pm ) {
			isPbrmMat = true;
			if ( pm.baseColor.enabled && pm.baseColor.pathValid ) tex0 = resolvePbrmTex( pm.baseColor.lookupPath );
			if ( pm.normal.enabled && pm.normal.pathValid ) tex1 = resolvePbrmTex( pm.normal.lookupPath );
			if ( pm.rmaos.enabled && pm.rmaos.pathValid ) texRmaos = resolvePbrmTex( pm.rmaos.lookupPath );
			if ( pm.emissive.enabled && pm.emissive.pathValid ) {
				tex2 = resolvePbrmTex( pm.emissive.lookupPath );
				ownEmit = true;
				emitColor = Vector3( pm.emissiveRGB[0], pm.emissiveRGB[1], pm.emissiveRGB[2] );
				emitMult = std::max( 0.0f, pm.emissiveIntensity );
			}
			roughConst = pm.roughness; ovRough = pm.overrideRoughness;
			metalConst = pm.metallic;  ovMetal = pm.overrideMetallic;
			aoConst = pm.ao;           ovAo = pm.overrideAo;
			specWConst = pm.specularWeight; ovSpecW = pm.overrideSpecularWeight;
		};

		if ( matPath.endsWith( QLatin1String( ".pbrm" ), Qt::CaseInsensitive ) ) {
			QByteArray pbytes;
			if ( assets.readFile( matPath, "materials", ".pbrm", pbytes ) ) {
				const PbrmMaterial pm = pbrmParse( pbytes );
				if ( pm.ok && !pm.unsupported )
					applyPbrmMat( pm );
			}
		} else if ( matPath.endsWith( QLatin1String( ".bgsm" ), Qt::CaseInsensitive ) ) {
			const QString sidecarPath = matPath.left( matPath.size() - 5 ) + QStringLiteral( ".pbrm" );
			QByteArray pbytes;
			if ( assets.readFile( sidecarPath, "materials", ".pbrm", pbytes ) ) {
				const PbrmMaterial pm = pbrmParse( pbytes );
				if ( pm.ok && !pm.unsupported ) {
					applyPbrmMat( pm );
					if ( outSidecarPbrm ) (*outSidecarPbrm)++;
				}
			}
		}

		if ( tex0.trimmed().isEmpty() ) {
			rb = HlodRawBucket{};
			continue;
		}
		bool isLegacyMetal = false;
		if ( !isPbrmMat ) {
			const QString mp = ( matPath + QChar( ' ' ) + tex0 ).toLower();
			const bool nonMetal = mp.contains( QLatin1String( "brick" ) ) || mp.contains( QLatin1String( "wood" ) )
				|| mp.contains( QLatin1String( "concrete" ) ) || mp.contains( QLatin1String( "plaster" ) )
				|| mp.contains( QLatin1String( "stone" ) ) || mp.contains( QLatin1String( "dirt" ) )
				|| mp.contains( QLatin1String( "asphalt" ) ) || mp.contains( QLatin1String( "glass" ) );
			if ( !nonMetal ) {
				isLegacyMetal = mp.contains( QLatin1String( "metal" ) ) || mp.contains( QLatin1String( "steel" ) )
					|| mp.contains( QLatin1String( "wroughtiron" ) ) || mp.contains( QLatin1String( "castiron" ) )
					|| mp.contains( QLatin1String( "_iron" ) ) || mp.contains( QLatin1String( "chrome" ) )
					|| mp.contains( QLatin1String( "vertibird" ) ) || mp.contains( QLatin1String( "aluminum" ) )
					|| mp.contains( QLatin1String( "corrugated" ) ) || mp.contains( QLatin1String( "tinroof" ) )
					|| mp.contains( QLatin1String( "tincan" ) ) || mp.contains( QLatin1String( "sheetmetal" ) )
					|| mp.contains( QLatin1String( "industrial" ) ) || mp.contains( QLatin1String( "generator" ) )
					|| mp.contains( QLatin1String( "pipe" ) ) || mp.contains( QLatin1String( "tank" ) )
					|| mp.contains( QLatin1String( "machinery" ) );
			}
		}

		MatDesc md;
		md.tex0 = tex0; md.tex1 = tex1;
		md.texSpecOrL = texSpec;
		md.g2pTex = tex3;
		md.texRmaos = texRmaos;
		md.texGlow = ( ownEmit || !tex2.isEmpty() ) ? tex2 : QString();
		md.g2pFlag = g2pFlag; md.g2pScale = g2pScale;
		md.smooth = smooth; md.specMult = specMult;
		md.isFo76L = false; md.isPbrm = isPbrmMat; md.isLegacyMetal = isLegacyMetal;
		md.isDecal = rb.isOpeningDecal || ( shapeCat == 3 );
		md.isAlphaTest = rb.hasAlpha;
		md.ownEmit = ownEmit; md.emitColor = emitColor; md.emitMult = emitMult;
		md.roughConst = roughConst; md.metalConst = metalConst;
		md.aoConst = aoConst; md.specWConst = specWConst;
		md.ovRough = ovRough; md.ovMetal = ovMetal; md.ovAo = ovAo; md.ovSpecW = ovSpecW;
		md.macroClass = classifyMacroSurfaceClass( matPath, tex0, isLegacyMetal || ( isPbrmMat && metalConst >= 0.45f ), shapeCat );
		const int matId = getOrAddMat( md );

		const bool hasNrm = ( rb.nrm.size() == nv * 3 );
		const bool hasTan = ( rb.tan.size() == nv * 3 );
		const bool hasUv  = ( rb.uv.size() == nv * 2 );
		const bool hasCol = ( rb.hasVCol && rb.col.size() == nv * 4 );

		const size_t nIdx = rb.idx.size();
		for ( size_t ii = 0; ii + 2 < nIdx; ii += 3 ) {
			const quint32 c0 = rb.idx[ii], c1 = rb.idx[ii + 1], c2 = rb.idx[ii + 2];
			if ( c0 >= nv || c1 >= nv || c2 >= nv )
				continue;
			const Vector3 p0( rb.pos[size_t( c0 ) * 3], rb.pos[size_t( c0 ) * 3 + 1], rb.pos[size_t( c0 ) * 3 + 2] );
			const Vector3 p1( rb.pos[size_t( c1 ) * 3], rb.pos[size_t( c1 ) * 3 + 1], rb.pos[size_t( c1 ) * 3 + 2] );
			const Vector3 p2( rb.pos[size_t( c2 ) * 3], rb.pos[size_t( c2 ) * 3 + 1], rb.pos[size_t( c2 ) * 3 + 2] );
			if ( !isFiniteVec3( p0 ) || !isFiniteVec3( p1 ) || !isFiniteVec3( p2 ) )
				continue;
			const Vector3 crossE = Vector3::crossproduct( p1 - p0, p2 - p0 );
			const float crossLen2 = Vector3::dotproduct( crossE, crossE );
			if ( crossLen2 <= 1e-10f )
				continue;
			SrcTri st;
			st.p[0] = p0; st.p[1] = p1; st.p[2] = p2;
			st.faceN = crossE * ( 1.0f / std::sqrt( crossLen2 ) );
			const quint32 cs[3] = { c0, c1, c2 };
			for ( int k = 0; k < 3; k++ ) {
				const size_t v = size_t( cs[k] );
				Vector3 wn = hasNrm ? Vector3( rb.nrm[v * 3], rb.nrm[v * 3 + 1], rb.nrm[v * 3 + 2] ) : st.faceN;
				if ( wn.length() > 1e-6f ) wn.normalize(); else wn = Vector3( 0, 0, 1 );
				Vector3 wt = hasTan ? Vector3( rb.tan[v * 3], rb.tan[v * 3 + 1], rb.tan[v * 3 + 2] ) : Vector3( 0, 1, 0 );
				if ( wt.length() > 1e-6f ) wt.normalize();
				Vector3 wb = Vector3::crossproduct( wn, wt ); // matches lodgen.cpp:6069 Bitangent X/Y/Z
				if ( wb.length() > 1e-6f ) wb.normalize();
				st.n[k] = wn;
				st.t[k] = wt;
				st.b[k] = wb;
				st.uv[k] = hasUv ? Vector2( rb.uv[v * 2], rb.uv[v * 2 + 1] ) : Vector2( 0, 0 );
				st.col[k] = hasCol
					? Vector3( float( rb.col[v * 4] ) * ( 1.0f / 255.0f ),
						float( rb.col[v * 4 + 1] ) * ( 1.0f / 255.0f ),
						float( rb.col[v * 4 + 2] ) * ( 1.0f / 255.0f ) )
					: Vector3( 1, 1, 1 );
			}
			st.useVCol = hasCol;
			st.matId = matId;
			st.protoId = rb.protoId;
			st.category = shapeCat;
			st.xespKey = rb.xespKey;
			for ( int k = 0; k < 3; k++ ) {
				st.bmin[k] = std::min( p0[k], std::min( p1[k], p2[k] ) );
				st.bmax[k] = std::max( p0[k], std::max( p1[k], p2[k] ) );
				st.centroid[k] = ( p0[k] + p1[k] + p2[k] ) * ( 1.0f / 3.0f );
			}
			bvh.tris.push_back( st );
		}
		rb = HlodRawBucket{}; // Release bucket RAM immediately as we populate bvh.tris
	}
	raw.buckets.clear();
	raw.buckets.shrink_to_fit();

	if ( bvh.tris.empty() ) {
		if ( error ) *error = QStringLiteral( "no solid textured triangles found in raw chunk source" );
		return false;
	}
	bvh.build();
	return true;
}

// ============================================================================
// 5. Stage 1 & 2: Voxelization + Exterior 6-Connected BFS + Surface Nets
// ============================================================================
struct ShellMesh
{
	std::vector<Vector3> pos;
	std::vector<Vector3> nrm;
	std::vector<Vector3> bitan; // dP/du -> written to Bitangent X/Y/Z (normalMap.r)
	std::vector<Vector3> tang;  // dP/dv -> written to Tangent (normalMap.g)
	std::vector<Vector2> uv;
	std::vector<float> ao; // Wave 120: per-vertex short-range exterior AO in [0.68, 1.0]
	std::vector<Vector3> cageNrm; // Wave 131: continuous smooth pre-crease cage normals for CastFromOutside!
	std::vector<unsigned int> idx;
};

static bool extractWatertightSurfaceNets( const TriBvh & bvh, float & voxelSize,
	int & outNx, int & outNy, int & outNz, ShellMesh & shell, QString * error,
	int maxGridAxis = 376, int closeRadius = 0,
	bool enableRayFill = false,
	const std::function<bool( float, float, float & )> * terrainZFn = nullptr,
	float skirtMargin = 0.0f,
	quint64 * rayFilledOut = nullptr,
	quint64 * skirtCappedOut = nullptr,
	quint64 * skirtOverhangSkippedOut = nullptr,
	unsigned int maxThreads = 0,
	float waterZ = -1e30f,
	quint64 * skirtWaterSkippedOut = nullptr,
	quint64 * sdfVertsOut = nullptr,
	quint64 * sdfTrimmedOut = nullptr )
{
	Vector3 bmin( 3.4e38f, 3.4e38f, 3.4e38f );
	Vector3 bmax( -3.4e38f, -3.4e38f, -3.4e38f );
	for ( const SrcTri & tr : bvh.tris ) {
		for ( int k = 0; k < 3; k++ ) {
			bmin[k] = std::min( bmin[k], tr.bmin[k] );
			bmax[k] = std::max( bmax[k], tr.bmax[k] );
		}
	}
	const Vector3 span = bmax - bmin;
	if ( !isFiniteVec3( span ) || !std::isfinite( voxelSize ) || voxelSize <= 0.0f ) {
		if ( error ) *error = QStringLiteral( "non-finite source bounds or voxelSize" );
		return false;
	}
	const float maxSpan = std::max( span[0], std::max( span[1], span[2] ) );
	if ( !( maxSpan > 1e-3f ) ) {
		if ( error ) *error = QStringLiteral( "degenerate zero-span source geometry" );
		return false;
	}
	const float minVoxForCap = maxSpan / float( std::max( 32, maxGridAxis ) );
	if ( voxelSize < minVoxForCap )
		voxelSize = minVoxForCap;

	const int cr = std::max( 0, closeRadius );
	const int pad = cr + 2;
	const int nx = std::max( 8, int( std::ceil( span[0] / voxelSize ) ) + 2 * pad + 1 );
	const int ny = std::max( 8, int( std::ceil( span[1] / voxelSize ) ) + 2 * pad + 1 );
	const int nz = std::max( 8, int( std::ceil( span[2] / voxelSize ) ) + 2 * pad + 1 );
	outNx = nx; outNy = ny; outNz = nz;
	const Vector3 origin = bmin - Vector3( voxelSize * float( pad ), voxelSize * float( pad ), voxelSize * float( pad ) );

	const size_t totalVox = size_t( nx ) * size_t( ny ) * size_t( nz );
	std::vector<quint8> grid( totalVox, 0 );
	auto vid = [&]( int x, int y, int z ) -> size_t {
		return ( size_t( z ) * size_t( ny ) + size_t( y ) ) * size_t( nx ) + size_t( x );
	};

	// Uncapped conservative triangle voxelization (step <= 0.5*voxelSize) so large tris never leak BFS!
	const float invV = 1.0f / voxelSize;
	const int maxSteps = std::max( nx, std::max( ny, nz ) ) * 2;
	for ( const SrcTri & tr : bvh.tris ) {
		const Vector3 e1 = tr.p[1] - tr.p[0];
		const Vector3 e2 = tr.p[2] - tr.p[0];
		const float l1 = e1.length() * invV;
		const float l2 = e2.length() * invV;
		const float l3 = ( tr.p[2] - tr.p[1] ).length() * invV;
		const int steps = std::max( 1, std::min( maxSteps, int( std::ceil( std::max( l1, std::max( l2, l3 ) ) * 2.0f ) ) ) );
		const float invS = 1.0f / float( steps );
		for ( int i = 0; i <= steps; i++ ) {
			const float u = float( i ) * invS;
			for ( int j = 0; j <= steps - i; j++ ) {
				const float v = float( j ) * invS;
				const Vector3 p = tr.p[0] + e1 * u + e2 * v;
				const int vx = qBound( 1, int( std::floor( ( p[0] - origin[0] ) * invV ) ), nx - 2 );
				const int vy = qBound( 1, int( std::floor( ( p[1] - origin[1] ) * invV ) ), ny - 2 );
				const int vz = qBound( 1, int( std::floor( ( p[2] - origin[2] ) * invV ) ), nz - 2 );
				grid[vid( vx, vy, vz )] = 1;
			}
		}
	}

	// Save original surface voxels so Stage 1c NEVER erases real wall/window/step voxels!
	std::vector<quint8> origSurf = grid;

	// Wave 116C + 151D Stage 1a: 6-Direction Ray-Enclosure Solid Interior Fill (O(totalVox) prefix scan).
	// A voxel is strictly interior when enclosed from above (+Z, bit 0) AND >= 3 of 4 horizontal rays (+/-X, +/-Y),
	// OR enclosed by BOTH roof (+Z, bit 0) AND floor (-Z, bit 5) plus >= 2 horizontal rays (seals open double-doorway
	// rooms like IndFreeRoomCorInDbDoorR01 without ever capping open-sky 4-walled pits/quarries/courtyards!).
	if ( enableRayFill ) {
		std::vector<quint8> rayMask( totalVox, 0 );
		// Wave 237: Cache-linear X-innermost sweeps (eliminates 228^3 strideZ/strideY L1/L2 thrashing; bit-identical!)
		// bit 0: +Z, bit 1: -X, bit 2: +X, bit 3: -Y, bit 4: +Y, bit 5: -Z
		const size_t sliceSize = size_t( ny ) * size_t( nx );
		std::vector<quint8> seenXY( sliceSize, 0 );
		for ( int z = nz - 2; z >= 1; z-- ) {
			const size_t zOff = size_t( z ) * sliceSize;
			for ( int y = 1; y < ny - 1; y++ ) {
				const size_t yOff = size_t( y ) * size_t( nx );
				const quint8 * gRow = grid.data() + zOff + yOff;
				quint8 * mRow = rayMask.data() + zOff + yOff;
				quint8 * sRow = seenXY.data() + yOff;
				for ( int x = 1; x < nx - 1; x++ ) {
					if ( gRow[x] ) sRow[x] = 1;
					else if ( sRow[x] ) mRow[x] |= 1U;
				}
			}
		}
		std::fill( seenXY.begin(), seenXY.end(), 0 );
		for ( int z = 1; z < nz - 1; z++ ) {
			const size_t zOff = size_t( z ) * sliceSize;
			for ( int y = 1; y < ny - 1; y++ ) {
				const size_t yOff = size_t( y ) * size_t( nx );
				const quint8 * gRow = grid.data() + zOff + yOff;
				quint8 * mRow = rayMask.data() + zOff + yOff;
				quint8 * sRow = seenXY.data() + yOff;
				for ( int x = 1; x < nx - 1; x++ ) {
					if ( gRow[x] ) sRow[x] = 1;
					else if ( sRow[x] ) mRow[x] |= 32U;
				}
			}
		}
		std::vector<quint8> seenX( size_t( nx ), 0 );
		for ( int z = 1; z < nz - 1; z++ ) {
			const size_t zOff = size_t( z ) * sliceSize;
			for ( int y = 1; y < ny - 1; y++ ) {
				const size_t rowBase = zOff + size_t( y ) * size_t( nx );
				const quint8 * gRow = grid.data() + rowBase;
				quint8 * mRow = rayMask.data() + rowBase;
				bool seen = false;
				for ( int x = 1; x < nx - 1; x++ ) {
					if ( gRow[x] ) seen = true;
					else if ( seen ) mRow[x] |= 2U;
				}
				seen = false;
				for ( int x = nx - 2; x >= 1; x-- ) {
					if ( gRow[x] ) seen = true;
					else if ( seen ) mRow[x] |= 4U;
				}
			}
			std::fill( seenX.begin(), seenX.end(), 0 );
			for ( int y = 1; y < ny - 1; y++ ) {
				const size_t rowBase = zOff + size_t( y ) * size_t( nx );
				const quint8 * gRow = grid.data() + rowBase;
				quint8 * mRow = rayMask.data() + rowBase;
				for ( int x = 1; x < nx - 1; x++ ) {
					if ( gRow[x] ) seenX[x] = 1;
					else if ( seenX[x] ) mRow[x] |= 8U;
				}
			}
			std::fill( seenX.begin(), seenX.end(), 0 );
			for ( int y = ny - 2; y >= 1; y-- ) {
				const size_t rowBase = zOff + size_t( y ) * size_t( nx );
				const quint8 * gRow = grid.data() + rowBase;
				quint8 * mRow = rayMask.data() + rowBase;
				for ( int x = 1; x < nx - 1; x++ ) {
					if ( gRow[x] ) seenX[x] = 1;
					else if ( seenX[x] ) mRow[x] |= 16U;
				}
			}
		}
		quint64 filled = 0;
		for ( size_t i = 0; i < totalVox; i++ ) {
			if ( grid[i] ) continue;
			const quint8 m = rayMask[i];
			const int h = int( ( m >> 1 ) & 1U ) + int( ( m >> 2 ) & 1U )
				+ int( ( m >> 3 ) & 1U ) + int( ( m >> 4 ) & 1U );
			if ( ( ( m & 1U ) && h >= 3 ) || ( ( m & 1U ) && ( m & 32U ) && h >= 2 ) ) {
				grid[i] = 1;
				filled++;
			}
		}
		if ( rayFilledOut ) *rayFilledOut += filled;
	}

	// Wave 116C + Wave 119: Terrain Foundation Skirt Seal (seals open building bottoms down to
	// terrainZ - skirtMargin ONLY for columns near ground level: worldMinZ <= tz + 256u, so
	// cantilevered skyscraper overhangs like Mass Fusion & elevated highways NEVER extrude skirts!)
	if ( terrainZFn && *terrainZFn ) {
		quint64 capped = 0, skippedOverhang = 0, skippedWater = 0;
		for ( int y = 1; y < ny - 1; y++ ) {
			const float wy = origin[1] + ( float( y ) + 0.5f ) * voxelSize;
			for ( int x = 1; x < nx - 1; x++ ) {
				int minZ = nz;
				for ( int z = 1; z < nz - 1; z++ ) {
					if ( grid[vid( x, y, z )] ) { minZ = z; break; }
				}
				if ( minZ >= nz ) continue;
				const float wx = origin[0] + ( float( x ) + 0.5f ) * voxelSize;
				float tz = 0.0f;
				if ( (*terrainZFn)( wx, wy, tz ) ) {
					// Wave 145B: Skip foundation skirts over water (Charles River / ocean piers & bridges!)
					if ( waterZ > -1e20f && tz < waterZ - 16.0f ) {
						skippedWater++;
						continue;
					}
					const float worldMinZ = origin[2] + ( float( minZ ) + 0.5f ) * voxelSize;
					if ( worldMinZ <= tz + 256.0f ) {
						const float floorWorld = ( waterZ > -1e20f ) ? std::max( tz - skirtMargin, waterZ ) : ( tz - skirtMargin );
						const int zFloor = qBound( 1, int( std::floor( ( floorWorld - origin[2] ) * invV ) ), nz - 2 );
						if ( zFloor < minZ ) {
							for ( int z = zFloor; z < minZ; z++ )
								grid[vid( x, y, z )] = 1;
							capped++;
						}
					} else {
						skippedOverhang++;
					}
				}
			}
		}
		if ( skirtCappedOut ) *skirtCappedOut += capped;
		if ( skirtOverhangSkippedOut ) *skirtOverhangSkippedOut += skippedOverhang;
		if ( skirtWaterSkippedOut ) *skirtWaterSkippedOut += skippedWater;
	}

	// Exterior 6-connected BFS from padded outer boundary -> seals all interior rooms watertight!
	std::vector<quint32> q;
	q.reserve( totalVox / 4 );
	auto enqueueAir = [&]( int x, int y, int z ) {
		const size_t idx = vid( x, y, z );
		if ( grid[idx] == 0 ) {
			grid[idx] = 2;
			q.push_back( quint32( idx ) );
		}
	};
	for ( int z = 0; z < nz; z++ ) {
		for ( int y = 0; y < ny; y++ ) { enqueueAir( 0, y, z ); enqueueAir( nx - 1, y, z ); }
		for ( int x = 0; x < nx; x++ ) { enqueueAir( x, 0, z ); enqueueAir( x, ny - 1, z ); }
	}
	for ( int y = 0; y < ny; y++ )
		for ( int x = 0; x < nx; x++ ) { enqueueAir( x, y, 0 ); enqueueAir( x, y, nz - 1 ); }

	const size_t strideY = size_t( nx );
	const size_t strideZ = size_t( nx ) * size_t( ny );
	for ( size_t head = 0; head < q.size(); head++ ) {
		const size_t idx = q[head];
		const size_t z = idx / strideZ;
		const size_t rem = idx - z * strideZ;
		const size_t y = rem / strideY;
		const size_t x = rem - y * strideY;
		if ( x > 0 && grid[idx - 1] == 0 ) { grid[idx - 1] = 2; q.push_back( quint32( idx - 1 ) ); }
		if ( x + 1 < size_t( nx ) && grid[idx + 1] == 0 ) { grid[idx + 1] = 2; q.push_back( quint32( idx + 1 ) ); }
		if ( y > 0 && grid[idx - strideY] == 0 ) { grid[idx - strideY] = 2; q.push_back( quint32( idx - strideY ) ); }
		if ( y + 1 < size_t( ny ) && grid[idx + strideY] == 0 ) { grid[idx + strideY] = 2; q.push_back( quint32( idx + strideY ) ); }
		if ( z > 0 && grid[idx - strideZ] == 0 ) { grid[idx - strideZ] = 2; q.push_back( quint32( idx - strideZ ) ); }
		if ( z + 1 < size_t( nz ) && grid[idx + strideZ] == 0 ) { grid[idx + strideZ] = 2; q.push_back( quint32( idx + strideZ ) ); }
	}

	// Stage 1b: Optional per-cluster cr-voxel morphological close (Simplygon HoleFilling:
	// dilate cr voxels -> exterior BFS -> erode cr voxels) seals broken windows & open doorways
	// (<= 2*cr voxels wide) into a 100% solid watertight building volume without bridging alleys!
	// pad = cr + 2 guarantees all cr dilations stay strictly inside [2..n-3] with zero OOB.
	std::vector<quint8> dilatedOnly;
	if ( cr > 0 ) {
		dilatedOnly.assign( totalVox, 0 );
		std::vector<quint8> cur( totalVox, 0 );
		std::vector<quint8> tmp( totalVox, 0 );
		for ( size_t i = 0; i < totalVox; i++ )
			cur[i] = ( grid[i] != 2 ) ? 1 : 0;
		for ( int pass = 0; pass < cr; pass++ ) {
			std::fill( tmp.begin(), tmp.end(), 0 );
			for ( int z = 1; z < nz - 1; z++ ) {
				for ( int y = 1; y < ny - 1; y++ ) {
					const size_t rowBase = ( size_t( z ) * size_t( ny ) + size_t( y ) ) * size_t( nx );
					for ( int x = 1; x < nx - 1; x++ ) {
						const size_t idx = rowBase + size_t( x );
						if ( cur[idx] || cur[idx - 1] || cur[idx + 1]
							|| cur[idx - strideY] || cur[idx + strideY]
							|| cur[idx - strideZ] || cur[idx + strideZ] )
						{
							tmp[idx] = 1;
						}
					}
				}
			}
			cur.swap( tmp );
		}
		q.clear();
		auto enqueueDilAir = [&]( int x, int y, int z ) {
			const size_t idx = vid( x, y, z );
			if ( cur[idx] == 0 ) {
				cur[idx] = 2;
				q.push_back( quint32( idx ) );
			}
		};
		for ( int z = 0; z < nz; z++ ) {
			for ( int y = 0; y < ny; y++ ) { enqueueDilAir( 0, y, z ); enqueueDilAir( nx - 1, y, z ); }
			for ( int x = 0; x < nx; x++ ) { enqueueDilAir( x, 0, z ); enqueueDilAir( x, ny - 1, z ); }
		}
		for ( int y = 0; y < ny; y++ )
			for ( int x = 0; x < nx; x++ ) { enqueueDilAir( x, y, 0 ); enqueueDilAir( x, y, nz - 1 ); }
		for ( size_t head = 0; head < q.size(); head++ ) {
			const size_t idx = q[head];
			const int x = int( idx % strideY );
			const int y = int( ( idx / strideY ) % size_t( ny ) );
			const int z = int( idx / strideZ );
			if ( x > 0 && cur[idx - 1] == 0 ) { cur[idx - 1] = 2; q.push_back( quint32( idx - 1 ) ); }
			if ( x + 1 < nx && cur[idx + 1] == 0 ) { cur[idx + 1] = 2; q.push_back( quint32( idx + 1 ) ); }
			if ( y > 0 && cur[idx - strideY] == 0 ) { cur[idx - strideY] = 2; q.push_back( quint32( idx - strideY ) ); }
			if ( y + 1 < ny && cur[idx + strideY] == 0 ) { cur[idx + strideY] = 2; q.push_back( quint32( idx + strideY ) ); }
			if ( z > 0 && cur[idx - strideZ] == 0 ) { cur[idx - strideZ] = 2; q.push_back( quint32( idx - strideZ ) ); }
			if ( z + 1 < nz && cur[idx + strideZ] == 0 ) { cur[idx + strideZ] = 2; q.push_back( quint32( idx + strideZ ) ); }
		}
		for ( size_t i = 0; i < totalVox; i++ )
			cur[i] = ( cur[i] != 2 ) ? 1 : 0;
		for ( int pass = 0; pass < cr; pass++ ) {
			std::fill( tmp.begin(), tmp.end(), 0 );
			for ( int z = 1; z < nz - 1; z++ ) {
				for ( int y = 1; y < ny - 1; y++ ) {
					const size_t rowBase = ( size_t( z ) * size_t( ny ) + size_t( y ) ) * size_t( nx );
					for ( int x = 1; x < nx - 1; x++ ) {
						const size_t idx = rowBase + size_t( x );
						if ( cur[idx] && cur[idx - 1] && cur[idx + 1]
							&& cur[idx - strideY] && cur[idx + strideY]
							&& cur[idx - strideZ] && cur[idx + strideZ] )
						{
							tmp[idx] = 1;
						}
					}
				}
			}
			cur.swap( tmp );
		}
		for ( size_t i = 0; i < totalVox; i++ ) {
			if ( cur[i] && grid[i] == 2 )
				dilatedOnly[i] = 1;
			grid[i] = cur[i] ? 1 : 2;
		}
	}

	// Stage 1c: 1-pass thin-greeble suppression on dilated-only voxels (NEVER erase origSurf wall/window/step voxels!)
	std::vector<quint8> solid( totalVox, 0 );
	for ( int z = 1; z < nz - 1; z++ ) {
		for ( int y = 1; y < ny - 1; y++ ) {
			const size_t rowBase = ( size_t( z ) * size_t( ny ) + size_t( y ) ) * size_t( nx );
			for ( int x = 1; x < nx - 1; x++ ) {
				const size_t idx = rowBase + size_t( x );
				if ( origSurf[idx] ) {
					solid[idx] = 1;
					continue;
				}
				if ( grid[idx] == 2 )
					continue;
				const int n6 = int( grid[idx - 1] != 2 ) + int( grid[idx + 1] != 2 )
					+ int( grid[idx - strideY] != 2 ) + int( grid[idx + strideY] != 2 )
					+ int( grid[idx - strideZ] != 2 ) + int( grid[idx + strideZ] != 2 );
				if ( n6 > 2 )
					solid[idx] = 1;
			}
		}
	}
	// Wave 158: Free Stage 1 dense grid & BFS queue immediately before Stage 2 (-45% voxel RAM!)
	std::vector<quint8>().swap( grid );
	std::vector<quint32>().swap( q );

	// Stage 1c: Pre-QEM voxel checkerboard repair (4 passes) so no 2x2 face has diagonally-opposite
	// solid voxels that would cause Dual Contouring to emit 4-way non-manifold quad edges.
	auto n6Solid = [&]( size_t idx ) -> int {
		return int( solid[idx - 1] ) + int( solid[idx + 1] )
			+ int( solid[idx - strideY] ) + int( solid[idx + strideY] )
			+ int( solid[idx - strideZ] ) + int( solid[idx + strideZ] );
	};
	auto repairCheckerboards = [&]() {
		for ( int pass = 0; pass < 4; pass++ ) {
			bool fixedAny = false;
			// XY faces (constant z)
			for ( int z = 1; z < nz - 1; z++ ) {
				for ( int y = 1; y < ny - 2; y++ ) {
					for ( int x = 1; x < nx - 2; x++ ) {
						const size_t i00 = vid( x, y, z );
						const size_t i10 = i00 + 1;
						const size_t i01 = i00 + strideY;
						const size_t i11 = i01 + 1;
						const quint8 s00 = solid[i00], s10 = solid[i10], s01 = solid[i01], s11 = solid[i11];
						if ( s00 == s11 && s10 == s01 && s00 != s10 ) {
							const size_t a = s00 ? i10 : i00;
							const size_t b = s00 ? i01 : i11;
							solid[n6Solid( a ) >= n6Solid( b ) ? a : b] = 1;
							fixedAny = true;
						}
					}
				}
			}
			// XZ faces (constant y)
			for ( int z = 1; z < nz - 2; z++ ) {
				for ( int y = 1; y < ny - 1; y++ ) {
					for ( int x = 1; x < nx - 2; x++ ) {
						const size_t i00 = vid( x, y, z );
						const size_t i10 = i00 + 1;
						const size_t i01 = i00 + strideZ;
						const size_t i11 = i01 + 1;
						const quint8 s00 = solid[i00], s10 = solid[i10], s01 = solid[i01], s11 = solid[i11];
						if ( s00 == s11 && s10 == s01 && s00 != s10 ) {
							const size_t a = s00 ? i10 : i00;
							const size_t b = s00 ? i01 : i11;
							solid[n6Solid( a ) >= n6Solid( b ) ? a : b] = 1;
							fixedAny = true;
						}
					}
				}
			}
			// YZ faces (constant x)
			for ( int z = 1; z < nz - 2; z++ ) {
				for ( int y = 1; y < ny - 2; y++ ) {
					for ( int x = 1; x < nx - 1; x++ ) {
						const size_t i00 = vid( x, y, z );
						const size_t i10 = i00 + strideY;
						const size_t i01 = i00 + strideZ;
						const size_t i11 = i01 + strideY;
						const quint8 s00 = solid[i00], s10 = solid[i10], s01 = solid[i01], s11 = solid[i11];
						if ( s00 == s11 && s10 == s01 && s00 != s10 ) {
							const size_t a = s00 ? i10 : i00;
							const size_t b = s00 ? i01 : i11;
							solid[n6Solid( a ) >= n6Solid( b ) ? a : b] = 1;
							fixedAny = true;
						}
					}
				}
			}
			if ( !fixedAny )
				break;
		}
	};
	repairCheckerboards();

	auto isSolid = [&]( int x, int y, int z ) -> bool { return solid[vid( x, y, z )] != 0; };

	// Stage 2: Wave 154 Narrow-Band Continuous SDF + Wave 157 Sub-Voxel Bloat Trim + Hermite Dual Contouring
	struct ActiveCell { int x, y, z, mask; };
	std::vector<ActiveCell> activeCells;
	std::vector<int> cellVert( totalVox, -1 );
	std::vector<quint8> bandMask( totalVox, 0 );
	std::vector<quint32> bandVerts;
	bandVerts.reserve( totalVox / 8 + 64 );
	shell.pos.clear();
	shell.idx.clear();
	for ( int z = 0; z < nz - 1; z++ ) {
		for ( int y = 0; y < ny - 1; y++ ) {
			for ( int x = 0; x < nx - 1; x++ ) {
				int mask = 0;
				for ( int c = 0; c < 8; c++ ) {
					if ( isSolid( x + ( c & 1 ), y + ( ( c >> 1 ) & 1 ), z + ( ( c >> 2 ) & 1 ) ) )
						mask |= ( 1 << c );
				}
				if ( mask == 0 || mask == 255 )
					continue;
				cellVert[vid( x, y, z )] = int( activeCells.size() );
				activeCells.push_back( { x, y, z, mask } );
				for ( int c = 0; c < 8; c++ ) {
					const size_t vi = vid( x + ( c & 1 ), y + ( ( c >> 1 ) & 1 ), z + ( ( c >> 2 ) & 1 ) );
					if ( !bandMask[vi] ) {
						bandMask[vi] = 1;
						bandVerts.push_back( quint32( vi ) );
					}
				}
			}
		}
	}

	const unsigned int hwThreads = std::max( 1u, std::thread::hardware_concurrency() );
	const unsigned int nThreads = ( maxThreads > 0 ) ? std::min( hwThreads, maxThreads ) : hwThreads;

	// Wave 154: Evaluate exact unsigned distance to source BVH on the narrow surface band (signed by solid[idx])
	std::vector<float> sdf( totalVox, 0.0f );
	const float sdfMaxDist = voxelSize * 1.75f;
	auto evalSdfList = [&]( const std::vector<quint32> & vList ) {
		const size_t nList = vList.size();
		auto evalRange = [&]( size_t b0, size_t b1 ) {
			for ( size_t bi = b0; bi < b1; bi++ ) {
				const size_t idx = size_t( vList[bi] );
				const int x = int( idx % strideY );
				const int y = int( ( idx / strideY ) % size_t( ny ) );
				const int z = int( idx / strideZ );
				const Vector3 p(
					origin[0] + ( float( x ) + 0.5f ) * voxelSize,
					origin[1] + ( float( y ) + 0.5f ) * voxelSize,
					origin[2] + ( float( z ) + 0.5f ) * voxelSize );
				int ti = -1;
				Vector3 cp;
				float u = 0.0f, v = 0.0f, d2 = 0.0f;
				bvh.nearestTriangle( p, sdfMaxDist, ti, cp, u, v, d2 );
				const float dist = ( ti >= 0 ) ? std::sqrt( std::max( 0.0f, d2 ) ) : voxelSize;
				sdf[idx] = solid[idx] ? -dist : dist;
			}
		};
		if ( nThreads <= 1u || nList < 256 ) {
			evalRange( 0, nList );
		} else {
			std::vector<std::thread> sdfWorkers;
			sdfWorkers.reserve( nThreads );
			for ( unsigned int t = 0; t < nThreads; t++ ) {
				const size_t b0 = nList * t / nThreads;
				const size_t b1 = nList * ( t + 1 ) / nThreads;
				if ( b0 < b1 )
					sdfWorkers.emplace_back( evalRange, b0, b1 );
			}
			for ( auto & w : sdfWorkers ) w.join();
		}
	};
	evalSdfList( bandVerts );

	// Wave 157: Continuous SDF sub-voxel bloat trim — trim ONLY Stage 1b dilation-added surface voxels
	// (dilatedOnly[idx] && !origSurf[idx]) whose distance to the nearest source triangle exceeds 0.70 * voxelSize,
	// then re-run checkerboard repair so raw_nm == 0 and qem_nm == 0 remain strictly guaranteed!
	quint64 sdfTrimmed = 0;
	if ( !dilatedOnly.empty() ) {
		const float trimThresh = -0.70f * voxelSize;
		for ( quint32 vi32 : bandVerts ) {
			const size_t idx = size_t( vi32 );
			if ( solid[idx] && dilatedOnly[idx] && !origSurf[idx] && sdf[idx] < trimThresh ) {
				solid[idx] = 0;
				sdf[idx] = -sdf[idx];
				sdfTrimmed++;
			}
		}
		if ( sdfTrimmed > 0 ) {
			repairCheckerboards();
			activeCells.clear();
			std::fill( cellVert.begin(), cellVert.end(), -1 );
			std::vector<quint32> newBandVerts;
			for ( int z = 0; z < nz - 1; z++ ) {
				for ( int y = 0; y < ny - 1; y++ ) {
					for ( int x = 0; x < nx - 1; x++ ) {
						int mask = 0;
						for ( int c = 0; c < 8; c++ ) {
							if ( isSolid( x + ( c & 1 ), y + ( ( c >> 1 ) & 1 ), z + ( ( c >> 2 ) & 1 ) ) )
								mask |= ( 1 << c );
						}
						if ( mask == 0 || mask == 255 )
							continue;
						cellVert[vid( x, y, z )] = int( activeCells.size() );
						activeCells.push_back( { x, y, z, mask } );
						for ( int c = 0; c < 8; c++ ) {
							const size_t vi = vid( x + ( c & 1 ), y + ( ( c >> 1 ) & 1 ), z + ( ( c >> 2 ) & 1 ) );
							if ( !bandMask[vi] ) {
								bandMask[vi] = 1;
								newBandVerts.push_back( quint32( vi ) );
							} else {
								// Sync sign in case repairCheckerboards flipped a trimmed voxel back to solid
								const float absD = std::fabs( sdf[vi] );
								sdf[vi] = solid[vi] ? -absD : absD;
							}
						}
					}
				}
			}
			if ( !newBandVerts.empty() ) {
				evalSdfList( newBandVerts );
				bandVerts.insert( bandVerts.end(), newBandVerts.begin(), newBandVerts.end() );
			}
		}
	}
	const size_t initBandCount = bandVerts.size();
	// Wave 237: Deduplicate all sign-change grid edges ONCE before Dual Contouring (each edge is shared by
	// 4 adjacent active cells -> eliminates 75% of BVH intersectHermiteEdge + nearestTriangle queries, bit-identical!)
	std::vector<quint64> edgeKeys;
	edgeKeys.reserve( bandVerts.size() * 2 + 64 );
	for ( quint32 vi32 : bandVerts ) {
		const size_t idx = size_t( vi32 );
		const quint8 s0 = solid[idx];
		const size_t z = idx / strideZ;
		const size_t rem = idx - z * strideZ;
		const size_t y = rem / strideY;
		const size_t x = rem - y * strideY;
		if ( x + 1 < size_t( nx ) && solid[idx + 1] != s0 )
			edgeKeys.push_back( ( quint64( idx ) << 2 ) | 0ULL );
		if ( y + 1 < size_t( ny ) && solid[idx + strideY] != s0 )
			edgeKeys.push_back( ( quint64( idx ) << 2 ) | 1ULL );
		if ( z + 1 < size_t( nz ) && solid[idx + strideZ] != s0 )
			edgeKeys.push_back( ( quint64( idx ) << 2 ) | 2ULL );
	}
	std::sort( edgeKeys.begin(), edgeKeys.end() );
	edgeKeys.erase( std::unique( edgeKeys.begin(), edgeKeys.end() ), edgeKeys.end() );

	// Wave 158: Release Stage 1/trim buffers immediately before Stage 2 DC allocates shell.pos/idx
	std::vector<quint8>().swap( origSurf );
	std::vector<quint8>().swap( dilatedOnly );
	std::vector<quint8>().swap( bandMask );
	std::vector<quint32>().swap( bandVerts );
	if ( sdfVertsOut )
		*sdfVertsOut = quint64( initBandCount );
	if ( sdfTrimmedOut )
		*sdfTrimmedOut = sdfTrimmed;

	struct HermiteEdgeSample { Vector3 hp, hn; };
	std::vector<HermiteEdgeSample> edgeSamples( edgeKeys.size() );
	auto evalHermiteEdge = [&]( size_t idxSolid, size_t idxAir, const Vector3 & solidPt, const Vector3 & airPt,
		Vector3 & outHp, Vector3 & outHn )
	{
		const Vector3 edgeDirToAir = ( airPt - solidPt ) * invV;
		const float sA = sdf[idxSolid], sB = sdf[idxAir];
		const float denom = sB - sA;
		const float tSdf = ( denom > 1e-6f ) ? qBound( 0.05f, -sA / denom, 0.95f ) : 0.5f;
		const Vector3 sdfZero = solidPt + ( airPt - solidPt ) * tSdf;

		Vector3 hp = sdfZero, hn = edgeDirToAir;
		const Vector3 rayO = airPt + edgeDirToAir * ( 0.25f * voxelSize );
		const Vector3 rayD = edgeDirToAir * -1.0f;
		if ( !bvh.intersectHermiteEdge( rayO, rayD, edgeDirToAir, 1.5f * voxelSize, hp, hn ) ) {
			int ti = -1; Vector3 cp; float u = 0, v = 0, d2 = 0;
			if ( bvh.nearestTriangle( sdfZero, voxelSize * 1.15f, ti, cp, u, v, d2 ) && ti >= 0 ) {
				const SrcTri & tr = bvh.tris[size_t( ti )];
				Vector3 fn = Vector3::crossproduct( tr.p[1] - tr.p[0], tr.p[2] - tr.p[0] );
				const float fl = fn.length();
				if ( fl > 1e-8f ) {
					fn *= ( 1.0f / fl );
					if ( Vector3::dotproduct( fn, edgeDirToAir ) < 0.0f )
						fn *= -1.0f;
					// Snap continuous SDF zero-crossing onto the nearest source plane (cp, fn)
					hp = sdfZero + fn * Vector3::dotproduct( cp - sdfZero, fn );
					hn = fn;
				}
			}
		}
		// Snap near-cardinal architectural normals (within ~8 deg: |c| > 0.99) to exact axes
		// so vertical walls & horizontal roofs solve dead-flat in the Hermite QEF!
		if ( std::fabs( hn[0] ) > 0.99f )
			hn = Vector3( hn[0] > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f );
		else if ( std::fabs( hn[1] ) > 0.99f )
			hn = Vector3( 0.0f, hn[1] > 0.0f ? 1.0f : -1.0f, 0.0f );
		else if ( std::fabs( hn[2] ) > 0.99f )
			hn = Vector3( 0.0f, 0.0f, hn[2] > 0.0f ? 1.0f : -1.0f );
		outHp = hp;
		outHn = hn;
	};
	{
		const size_t nEdges = edgeKeys.size();
		auto evalEdgeRange = [&]( size_t e0, size_t e1 ) {
			for ( size_t ei = e0; ei < e1; ei++ ) {
				const quint64 key = edgeKeys[ei];
				const size_t idx0 = size_t( key >> 2 );
				const int axis = int( key & 3ULL );
				const size_t idx1 = idx0 + ( axis == 0 ? 1u : ( axis == 1 ? strideY : strideZ ) );
				const size_t z = idx0 / strideZ;
				const size_t rem = idx0 - z * strideZ;
				const size_t y = rem / strideY;
				const size_t x = rem - y * strideY;
				const Vector3 p0(
					origin[0] + ( float( x ) + 0.5f ) * voxelSize,
					origin[1] + ( float( y ) + 0.5f ) * voxelSize,
					origin[2] + ( float( z ) + 0.5f ) * voxelSize );
				Vector3 p1 = p0;
				p1[axis] += voxelSize;
				const bool s0 = solid[idx0] != 0;
				evalHermiteEdge( s0 ? idx0 : idx1, s0 ? idx1 : idx0, s0 ? p0 : p1, s0 ? p1 : p0,
					edgeSamples[ei].hp, edgeSamples[ei].hn );
			}
		};
		if ( nThreads <= 1u || nEdges < 256 ) {
			evalEdgeRange( 0, nEdges );
		} else {
			std::vector<std::thread> eWorkers;
			eWorkers.reserve( nThreads );
			for ( unsigned int t = 0; t < nThreads; t++ ) {
				const size_t e0 = nEdges * t / nThreads;
				const size_t e1 = nEdges * ( t + 1 ) / nThreads;
				if ( e0 < e1 )
					eWorkers.emplace_back( evalEdgeRange, e0, e1 );
			}
			for ( auto & w : eWorkers ) w.join();
		}
	}

	const size_t nv = activeCells.size();
	shell.pos.resize( nv );

	auto solveCellRange = [&]( size_t a, size_t b ) {
		static const int kEdges[12][2] = {
			{0,1},{2,3},{4,5},{6,7}, {0,2},{1,3},{4,6},{5,7}, {0,4},{1,5},{2,6},{3,7}
		};
		static const int kEdgeAxis[12] = { 0,0,0,0, 1,1,1,1, 2,2,2,2 };
		constexpr float kLambda = 0.02f;
		for ( size_t ci = a; ci < b; ci++ ) {
			const ActiveCell & ac = activeCells[ci];
			const Vector3 cellMin(
				origin[0] + ( float( ac.x ) + 0.5f ) * voxelSize,
				origin[1] + ( float( ac.y ) + 0.5f ) * voxelSize,
				origin[2] + ( float( ac.z ) + 0.5f ) * voxelSize );
			const Vector3 cellMax(
				cellMin[0] + voxelSize, cellMin[1] + voxelSize, cellMin[2] + voxelSize );

			Vector3 pts[12], nrms[12];
			int nH = 0;
			Vector3 massPt( 0, 0, 0 );
			for ( int e = 0; e < 12; e++ ) {
				const int ca = kEdges[e][0], cb = kEdges[e][1];
				const bool sa = ( ( ac.mask >> ca ) & 1 ) != 0;
				const bool sb = ( ( ac.mask >> cb ) & 1 ) != 0;
				if ( sa == sb )
					continue;
				const size_t idxLow = vid( ac.x + ( ca & 1 ), ac.y + ( ( ca >> 1 ) & 1 ), ac.z + ( ( ca >> 2 ) & 1 ) );
				const quint64 eKey = ( quint64( idxLow ) << 2 ) | quint64( kEdgeAxis[e] );
				auto it = std::lower_bound( edgeKeys.begin(), edgeKeys.end(), eKey );
				Vector3 hp, hn;
				if ( it != edgeKeys.end() && *it == eKey ) {
					const HermiteEdgeSample & s = edgeSamples[size_t( it - edgeKeys.begin() )];
					hp = s.hp;
					hn = s.hn;
				} else {
					const Vector3 pA(
						cellMin[0] + float( ca & 1 ) * voxelSize,
						cellMin[1] + float( ( ca >> 1 ) & 1 ) * voxelSize,
						cellMin[2] + float( ( ca >> 2 ) & 1 ) * voxelSize );
					const Vector3 pB(
						cellMin[0] + float( cb & 1 ) * voxelSize,
						cellMin[1] + float( ( cb >> 1 ) & 1 ) * voxelSize,
						cellMin[2] + float( ( cb >> 2 ) & 1 ) * voxelSize );
					const size_t idxHigh = vid( ac.x + ( cb & 1 ), ac.y + ( ( cb >> 1 ) & 1 ), ac.z + ( ( cb >> 2 ) & 1 ) );
					evalHermiteEdge( sa ? idxLow : idxHigh, sa ? idxHigh : idxLow, sa ? pA : pB, sa ? pB : pA, hp, hn );
				}
				pts[nH] = hp;
				nrms[nH] = hn;
				massPt += hp;
				nH++;
			}

			if ( nH == 0 ) {
				shell.pos[ci] = ( cellMin + cellMax ) * 0.5f;
				continue;
			}
			massPt *= ( 1.0f / float( nH ) );

			// Regularized 3x3 symmetric QEF around mass-point m: (sum n_i n_i^T + lambda*I) dx = sum n_i * dot(n_i, p_i - m)
			float a00 = kLambda, a01 = 0.0f, a02 = 0.0f;
			float a11 = kLambda, a12 = 0.0f, a22 = kLambda;
			float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f;
			for ( int k = 0; k < nH; k++ ) {
				const float nxk = nrms[k][0], nyk = nrms[k][1], nzk = nrms[k][2];
				const float rhs = nxk * ( pts[k][0] - massPt[0] )
					+ nyk * ( pts[k][1] - massPt[1] )
					+ nzk * ( pts[k][2] - massPt[2] );
				a00 += nxk * nxk; a01 += nxk * nyk; a02 += nxk * nzk;
				a11 += nyk * nyk; a12 += nyk * nzk; a22 += nzk * nzk;
				b0 += nxk * rhs;  b1 += nyk * rhs;  b2 += nzk * rhs;
			}

			const float c00 = a11 * a22 - a12 * a12;
			const float c01 = a02 * a12 - a01 * a22;
			const float c02 = a01 * a12 - a02 * a11;
			const float c11 = a00 * a22 - a02 * a02;
			const float c12 = a01 * a02 - a00 * a12;
			const float c22 = a00 * a11 - a01 * a01;
			const float det = a00 * c00 + a01 * c01 + a02 * c02;

			Vector3 vp = massPt;
			if ( std::fabs( det ) > 1e-6f ) {
				const float invDet = 1.0f / det;
				const Vector3 cand(
					massPt[0] + ( c00 * b0 + c01 * b1 + c02 * b2 ) * invDet,
					massPt[1] + ( c01 * b0 + c11 * b1 + c12 * b2 ) * invDet,
					massPt[2] + ( c02 * b0 + c12 * b1 + c22 * b2 ) * invDet );
				if ( isFiniteVec3( cand ) )
					vp = cand;
			}
			vp[0] = qBound( cellMin[0], vp[0], cellMax[0] );
			vp[1] = qBound( cellMin[1], vp[1], cellMax[1] );
			vp[2] = qBound( cellMin[2], vp[2], cellMax[2] );
			shell.pos[ci] = vp;
		}
	};
	if ( nThreads <= 1u || nv < 512 ) {
		solveCellRange( 0, nv );
	} else {
		std::vector<std::thread> workers;
		workers.reserve( nThreads );
		for ( unsigned int t = 0; t < nThreads; t++ ) {
			const size_t a = nv * t / nThreads;
			const size_t b = nv * ( t + 1 ) / nThreads;
			if ( a < b )
				workers.emplace_back( solveCellRange, a, b );
		}
		for ( auto & w : workers ) w.join();
	}

	auto emitQuad = [&]( int v0, int v1, int v2, int v3, bool flip ) {
		if ( v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0 )
			return;
		if ( !flip ) {
			shell.idx.push_back( unsigned( v0 ) ); shell.idx.push_back( unsigned( v1 ) ); shell.idx.push_back( unsigned( v2 ) );
			shell.idx.push_back( unsigned( v0 ) ); shell.idx.push_back( unsigned( v2 ) ); shell.idx.push_back( unsigned( v3 ) );
		} else {
			shell.idx.push_back( unsigned( v0 ) ); shell.idx.push_back( unsigned( v2 ) ); shell.idx.push_back( unsigned( v1 ) );
			shell.idx.push_back( unsigned( v0 ) ); shell.idx.push_back( unsigned( v3 ) ); shell.idx.push_back( unsigned( v2 ) );
		}
	};

	for ( int z = 1; z < nz - 1; z++ ) {
		for ( int y = 1; y < ny - 1; y++ ) {
			for ( int x = 1; x < nx - 1; x++ ) {
				const bool s0 = isSolid( x, y, z );
				if ( x + 1 < nx - 1 ) {
					const bool s1 = isSolid( x + 1, y, z );
					if ( s0 != s1 )
						emitQuad( cellVert[vid( x, y - 1, z - 1 )], cellVert[vid( x, y, z - 1 )],
							cellVert[vid( x, y, z )], cellVert[vid( x, y - 1, z )], !s0 );
				}
				if ( y + 1 < ny - 1 ) {
					const bool s1 = isSolid( x, y + 1, z );
					if ( s0 != s1 )
						emitQuad( cellVert[vid( x - 1, y, z - 1 )], cellVert[vid( x - 1, y, z )],
							cellVert[vid( x, y, z )], cellVert[vid( x, y, z - 1 )], !s0 );
				}
				if ( z + 1 < nz - 1 ) {
					const bool s1 = isSolid( x, y, z + 1 );
					if ( s0 != s1 )
						emitQuad( cellVert[vid( x - 1, y - 1, z )], cellVert[vid( x, y - 1, z )],
							cellVert[vid( x, y, z )], cellVert[vid( x - 1, y, z )], !s0 );
				}
			}
		}
	}
	return true;
}

// Wave 154: MikkTSpace-compatible angle-weighted normals + area-weighted FO4/FO76 BTN basis
// (bitan = dP/du -> normalMap.r, tang = dP/dv -> normalMap.g, orthonormalized with preserved handedness)
static void computeNormalsAndBtn( ShellMesh & m )
{
	const size_t nv = m.pos.size();
	m.nrm.assign( nv, Vector3( 0, 0, 0 ) );
	for ( size_t i = 0; i + 2 < m.idx.size(); i += 3 ) {
		const unsigned int i0 = m.idx[i], i1 = m.idx[i + 1], i2 = m.idx[i + 2];
		const Vector3 e01 = m.pos[i1] - m.pos[i0];
		const Vector3 e02 = m.pos[i2] - m.pos[i0];
		const Vector3 e12 = m.pos[i2] - m.pos[i1];
		Vector3 fn = Vector3::crossproduct( e01, e02 );
		const float fnLen = fn.length();
		if ( fnLen <= 1e-10f )
			continue;
		fn *= ( 1.0f / fnLen );
		const float l01 = e01.length(), l02 = e02.length(), l12 = e12.length();
		if ( l01 > 1e-8f && l02 > 1e-8f ) {
			const float a0 = std::acos( qBound( -1.0f, Vector3::dotproduct( e01, e02 ) / ( l01 * l02 ), 1.0f ) );
			m.nrm[i0] += fn * a0;
		}
		if ( l01 > 1e-8f && l12 > 1e-8f ) {
			const float a1 = std::acos( qBound( -1.0f, Vector3::dotproduct( e01 * -1.0f, e12 ) / ( l01 * l12 ), 1.0f ) );
			m.nrm[i1] += fn * a1;
		}
		if ( l02 > 1e-8f && l12 > 1e-8f ) {
			const float a2 = std::acos( qBound( -1.0f, Vector3::dotproduct( e02, e12 ) / ( l02 * l12 ), 1.0f ) );
			m.nrm[i2] += fn * a2;
		}
	}
	for ( size_t v = 0; v < nv; v++ ) {
		if ( m.nrm[v].length() > 1e-8f ) m.nrm[v].normalize();
		else m.nrm[v] = Vector3( 0, 0, 1 );
	}
	m.bitan.assign( nv, Vector3( 1, 0, 0 ) );
	m.tang.assign( nv, Vector3( 0, 1, 0 ) );
	if ( m.uv.size() == nv ) {
		std::vector<Vector3> accU( nv, Vector3( 0, 0, 0 ) );
		std::vector<Vector3> accV( nv, Vector3( 0, 0, 0 ) );
		for ( size_t i = 0; i + 2 < m.idx.size(); i += 3 ) {
			const unsigned int i0 = m.idx[i], i1 = m.idx[i + 1], i2 = m.idx[i + 2];
			const Vector3 e1 = m.pos[i1] - m.pos[i0], e2 = m.pos[i2] - m.pos[i0];
			const float du1 = m.uv[i1][0] - m.uv[i0][0], dv1 = m.uv[i1][1] - m.uv[i0][1];
			const float du2 = m.uv[i2][0] - m.uv[i0][0], dv2 = m.uv[i2][1] - m.uv[i0][1];
			const float det = du1 * dv2 - du2 * dv1;
			if ( std::fabs( det ) > 1e-10f ) {
				const float sign = ( det >= 0.0f ) ? 1.0f : -1.0f;
				const Vector3 dPdu = ( e1 * dv2 - e2 * dv1 ) * sign;
				const Vector3 dPdv = ( e2 * du1 - e1 * du2 ) * sign;
				accU[i0] += dPdu; accU[i1] += dPdu; accU[i2] += dPdu;
				accV[i0] += dPdv; accV[i1] += dPdv; accV[i2] += dPdv;
			}
		}
		for ( size_t v = 0; v < nv; v++ ) {
			const Vector3 & n = m.nrm[v];
			Vector3 bu = accU[v] - n * Vector3::dotproduct( accU[v], n );
			if ( bu.length() > 1e-6f ) {
				bu.normalize();
			} else {
				const Vector3 up = ( std::fabs( n[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
				bu = Vector3::crossproduct( up, n );
				bu.normalize();
			}
			Vector3 tv = Vector3::crossproduct( n, bu );
			if ( tv.length() > 1e-6f ) tv.normalize();
			if ( Vector3::dotproduct( tv, accV[v] ) < 0.0f )
				tv *= -1.0f;
			m.bitan[v] = bu; // dP/du -> Bitangent X/Y/Z
			m.tang[v] = tv;  // dP/dv -> Tangent
		}
	}
}

// ============================================================================
// 6. Stage 3: Feature-Preserving Bilateral Plane-Snap + Manifold Garland-Heckbert QEM
// ============================================================================
static int countNonManifoldEdges( const ShellMesh & m )
{
	const size_t nt = m.idx.size() / 3;
	std::vector<quint64> edges;
	edges.reserve( nt * 3 );
	for ( size_t t = 0; t < nt; t++ ) {
		const unsigned int v[3] = { m.idx[t * 3], m.idx[t * 3 + 1], m.idx[t * 3 + 2] };
		for ( int k = 0; k < 3; k++ ) {
			const unsigned int a = std::min( v[k], v[( k + 1 ) % 3] );
			const unsigned int b = std::max( v[k], v[( k + 1 ) % 3] );
			edges.push_back( ( quint64( a ) << 32 ) | quint64( b ) );
		}
	}
	std::sort( edges.begin(), edges.end() );
	int nm = 0;
	for ( size_t i = 0; i < edges.size(); ) {
		size_t j = i + 1;
		while ( j < edges.size() && edges[j] == edges[i] ) j++;
		if ( j - i > 2 )
			nm++;
		i = j;
	}
	return nm;
}

static void bilateralPlaneSnapWalls( ShellMesh & m, int passes, float voxelSize )
{
	const size_t nv = m.pos.size();
	const size_t nt = m.idx.size() / 3;
	if ( nv == 0 || nt == 0 )
		return;
	const float maxStep = voxelSize * 0.35f;
	std::vector<Vector3> fN( nt ), fC( nt );
	std::vector<float> fA( nt );
	std::vector<Vector3> sumN( nv ), sumP( nv );
	std::vector<float> sumA( nv ), minDot( nv );
	for ( int pass = 0; pass < passes; pass++ ) {
		std::fill( sumN.begin(), sumN.end(), Vector3( 0, 0, 0 ) );
		std::fill( sumP.begin(), sumP.end(), Vector3( 0, 0, 0 ) );
		std::fill( sumA.begin(), sumA.end(), 0.0f );
		std::fill( minDot.begin(), minDot.end(), 1.0f );
		for ( size_t t = 0; t < nt; t++ ) {
			const unsigned int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
			const Vector3 & p0 = m.pos[i0], & p1 = m.pos[i1], & p2 = m.pos[i2];
			Vector3 cr = Vector3::crossproduct( p1 - p0, p2 - p0 );
			const float len = cr.length();
			const float area = 0.5f * len;
			fA[t] = area;
			fC[t] = ( p0 + p1 + p2 ) * ( 1.0f / 3.0f );
			if ( len > 1e-8f ) {
				fN[t] = cr * ( 1.0f / len );
				const Vector3 wn = fN[t] * area;
				const Vector3 wp = fC[t] * area;
				sumN[i0] += wn; sumN[i1] += wn; sumN[i2] += wn;
				sumP[i0] += wp; sumP[i1] += wp; sumP[i2] += wp;
				sumA[i0] += area; sumA[i1] += area; sumA[i2] += area;
			} else {
				fN[t] = Vector3( 0, 0, 0 );
			}
		}
		for ( size_t v = 0; v < nv; v++ ) {
			const float nl = sumN[v].length();
			if ( nl > 1e-8f ) sumN[v] *= ( 1.0f / nl );
			if ( sumA[v] > 1e-8f ) sumP[v] *= ( 1.0f / sumA[v] );
		}
		for ( size_t t = 0; t < nt; t++ ) {
			if ( fA[t] <= 1e-8f )
				continue;
			const unsigned int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
			minDot[i0] = std::min( minDot[i0], Vector3::dotproduct( fN[t], sumN[i0] ) );
			minDot[i1] = std::min( minDot[i1], Vector3::dotproduct( fN[t], sumN[i1] ) );
			minDot[i2] = std::min( minDot[i2], Vector3::dotproduct( fN[t], sumN[i2] ) );
		}
		for ( size_t v = 0; v < nv; v++ ) {
			// Only snap vertices strictly interior to flat walls/roofs (minDot > 0.85);
			// lock every 90-deg corner & architectural crease vertex, clamping step <= 0.35 * voxelSize!
			if ( sumA[v] > 1e-8f && minDot[v] > 0.85f ) {
				const float d = Vector3::dotproduct( m.pos[v] - sumP[v], sumN[v] );
				const float step = qBound( -maxStep, 0.5f * d, maxStep );
				m.pos[v] -= sumN[v] * step;
			}
		}
	}
}

struct SourceSnapStats
{
	quint64 snapped = 0;
	quint64 p1 = 0;
	quint64 p2 = 0;
	quint64 p3 = 0;
	quint64 rejFlip = 0;
	double sumDisp = 0.0;
	qint64 elapsedMs = 0;
};

// Wave 124: Post-QEM Exact Source-Plane Vertex Projection & Sharp-Crease Snapping.
// Eliminates residual voxel-grid quantization wobble on angled walls, pitched roofs, dormers,
// and 90-deg architectural corners/spires by solving a local regularized 3x3 QEF over distinct-normal
// source planes within 0.75 * voxelSize, followed by a sequential anti-flip / area-preservation gate.
static void projectShellToSourcePlanes( ShellMesh & m, const TriBvh & bvh, float voxelSize, SourceSnapStats * stats,
	unsigned int maxThreads = 0, const float * chunkBoundsXY = nullptr )
{
	const size_t nv = m.pos.size();
	const size_t nt = m.idx.size() / 3;
	if ( nv == 0 || nt == 0 || bvh.nodes.empty() || voxelSize <= 0.0f )
		return;
	QElapsedTimer tmr;
	tmr.start();

	// Build vertex-to-incident-tris CSR adjacency and area-weighted outward unit vertex normals
	std::vector<quint32> vDeg( nv, 0 );
	std::vector<Vector3> vN( nv, Vector3( 0, 0, 0 ) );
	for ( size_t t = 0; t < nt; t++ ) {
		const unsigned int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
		if ( i0 >= nv || i1 >= nv || i2 >= nv )
			continue;
		vDeg[i0]++; vDeg[i1]++; vDeg[i2]++;
		const Vector3 cr = Vector3::crossproduct( m.pos[i1] - m.pos[i0], m.pos[i2] - m.pos[i0] );
		vN[i0] += cr; vN[i1] += cr; vN[i2] += cr;
	}
	std::vector<quint32> vOff( nv + 1, 0 );
	for ( size_t v = 0; v < nv; v++ ) {
		vOff[v + 1] = vOff[v] + vDeg[v];
		const float nl = vN[v].length();
		vN[v] = ( nl > 1e-8f ) ? ( vN[v] * ( 1.0f / nl ) ) : Vector3( 0, 0, 0 );
	}
	std::vector<quint32> vTris( vOff[nv], 0 );
	std::fill( vDeg.begin(), vDeg.end(), 0 );
	for ( size_t t = 0; t < nt; t++ ) {
		const unsigned int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
		if ( i0 >= nv || i1 >= nv || i2 >= nv )
			continue;
		vTris[vOff[i0] + vDeg[i0]++] = quint32( t );
		vTris[vOff[i1] + vDeg[i1]++] = quint32( t );
		vTris[vOff[i2] + vDeg[i2]++] = quint32( t );
	}

	const float rSearch = 0.75f * voxelSize;
	const float rSearch2 = rSearch * rSearch;
	const float maxDisp = 0.60f * voxelSize;
	const float shallowGuard = 0.75f * voxelSize;
	const float minStep = 1e-3f * voxelSize;
	const float sigma = 0.40f * voxelSize;
	const float invTwoSig2 = 1.0f / std::max( 1e-6f, 2.0f * sigma * sigma );
	const float maxTriArea = voxelSize * voxelSize;

	std::vector<Vector3> candDx( nv, Vector3( 0, 0, 0 ) );
	std::vector<quint8> candPlanes( nv, 0 );

	auto computeRange = [&]( size_t vBegin, size_t vEnd ) {
		struct PlaneBucket {
			double nx = 0.0, ny = 0.0, nz = 0.0;
			double nd = 0.0;
			double w = 0.0;
			float bestD2 = 3.4e38f;
		};
		for ( size_t v = vBegin; v < vEnd; v++ ) {
			const Vector3 & vn = vN[v];
			if ( vn.length() < 0.5f )
				continue;
			const Vector3 & p = m.pos[v];
			PlaneBucket buckets[4];
			int nB = 0;
			int visited = 0;
			bvh.forEachTriWithin( p, rSearch, [&]( int ti ) {
				if ( visited >= 64 )
					return;
				const SrcTri & tr = bvh.tris[size_t( ti )];
				const Vector3 cr = Vector3::crossproduct( tr.p[1] - tr.p[0], tr.p[2] - tr.p[0] );
				const float fl = cr.length();
				if ( fl < 1e-6f )
					return;
				const Vector3 fn = cr * ( 1.0f / fl );
				// Front-facing filter: never snap an exterior facade vertex onto an interior backface
				if ( Vector3::dotproduct( fn, vn ) <= 0.20f )
					return;
				float u = 0.0f, w = 0.0f;
				const Vector3 cp = TriBvh::closestPointOnTri( p, tr, u, w );
				const Vector3 diff = cp - p;
				const float d2 = Vector3::dotproduct( diff, diff );
				if ( d2 > rSearch2 )
					return;
				visited++;
				const double wt = double( std::exp( -d2 * invTwoSig2 ) ) * double( std::min( 0.5f * fl, maxTriArea ) );
				if ( wt <= 1e-12 )
					return;
				const double planeD = double( fn[0] ) * double( diff[0] )
					+ double( fn[1] ) * double( diff[1] )
					+ double( fn[2] ) * double( diff[2] );
				int target = -1;
				for ( int bi = 0; bi < nB; bi++ ) {
					const double bl = std::sqrt( buckets[bi].nx * buckets[bi].nx
						+ buckets[bi].ny * buckets[bi].ny + buckets[bi].nz * buckets[bi].nz );
					if ( bl > 1e-12 ) {
						const double dp = ( buckets[bi].nx * double( fn[0] )
							+ buckets[bi].ny * double( fn[1] )
							+ buckets[bi].nz * double( fn[2] ) ) / bl;
						if ( dp > 0.96 ) {
							target = bi;
							break;
						}
					}
				}
				if ( target >= 0 ) {
					PlaneBucket & b = buckets[target];
					b.nx += wt * double( fn[0] );
					b.ny += wt * double( fn[1] );
					b.nz += wt * double( fn[2] );
					b.nd += wt * planeD;
					b.w += wt;
					if ( d2 < b.bestD2 ) b.bestD2 = d2;
				} else if ( nB < 4 ) {
					PlaneBucket & b = buckets[nB++];
					b.nx = wt * double( fn[0] );
					b.ny = wt * double( fn[1] );
					b.nz = wt * double( fn[2] );
					b.nd = wt * planeD;
					b.w = wt;
					b.bestD2 = d2;
				} else {
					int worst = 0;
					for ( int bi = 1; bi < 4; bi++ )
						if ( buckets[bi].w < buckets[worst].w ) worst = bi;
					if ( wt > buckets[worst].w ) {
						PlaneBucket & b = buckets[worst];
						b.nx = wt * double( fn[0] );
						b.ny = wt * double( fn[1] );
						b.nz = wt * double( fn[2] );
						b.nd = wt * planeD;
						b.w = wt;
						b.bestD2 = d2;
					}
				}
			} );
			if ( nB == 0 )
				continue;

			// Normalize distinct-normal buckets & build equal-weight regularized 3x3 QEF in local dx = x - p
			double pNx[4], pNy[4], pNz[4], pD[4];
			int nValid = 0;
			int bestIdx = 0;
			float bestD2 = 3.4e38f;
			for ( int bi = 0; bi < nB; bi++ ) {
				const PlaneBucket & b = buckets[bi];
				if ( b.w <= 1e-12 )
					continue;
				const double nl = std::sqrt( b.nx * b.nx + b.ny * b.ny + b.nz * b.nz );
				if ( nl <= 1e-12 )
					continue;
				pNx[nValid] = b.nx / nl;
				pNy[nValid] = b.ny / nl;
				pNz[nValid] = b.nz / nl;
				pD[nValid] = b.nd / b.w;
				if ( b.bestD2 < bestD2 ) {
					bestD2 = b.bestD2;
					bestIdx = nValid;
				}
				nValid++;
			}
			if ( nValid == 0 )
				continue;

			static constexpr double kLambda = 0.01;
			double a00 = kLambda, a01 = 0.0, a02 = 0.0;
			double a11 = kLambda, a12 = 0.0, a22 = kLambda;
			double b0 = 0.0, b1 = 0.0, b2 = 0.0;
			for ( int k = 0; k < nValid; k++ ) {
				const double nx = pNx[k], ny = pNy[k], nz = pNz[k], dk = pD[k];
				a00 += nx * nx; a01 += nx * ny; a02 += nx * nz;
				a11 += ny * ny; a12 += ny * nz; a22 += nz * nz;
				b0 += nx * dk;  b1 += ny * dk;  b2 += nz * dk;
			}
			const double c00 = a11 * a22 - a12 * a12;
			const double c01 = a02 * a12 - a01 * a22;
			const double c02 = a01 * a12 - a02 * a11;
			const double c11 = a00 * a22 - a02 * a02;
			const double c12 = a01 * a02 - a00 * a12;
			const double c22 = a00 * a11 - a01 * a01;
			const double det = a00 * c00 + a01 * c01 + a02 * c02;

			double dx0 = 0.0, dx1 = 0.0, dx2 = 0.0;
			bool okSolve = false;
			int usedPlanes = std::min( nValid, 3 );
			if ( std::fabs( det ) > 1e-12 ) {
				const double invDet = 1.0 / det;
				dx0 = ( c00 * b0 + c01 * b1 + c02 * b2 ) * invDet;
				dx1 = ( c01 * b0 + c11 * b1 + c12 * b2 ) * invDet;
				dx2 = ( c02 * b0 + c12 * b1 + c22 * b2 ) * invDet;
				const double dLen = std::sqrt( dx0 * dx0 + dx1 * dx1 + dx2 * dx2 );
				if ( std::isfinite( dLen ) && dLen <= double( shallowGuard ) )
					okSolve = true;
			}
			if ( !okSolve ) {
				// Shallow-angle intersection fallback: project purely onto the closest single source plane
				dx0 = pNx[bestIdx] * pD[bestIdx];
				dx1 = pNy[bestIdx] * pD[bestIdx];
				dx2 = pNz[bestIdx] * pD[bestIdx];
				usedPlanes = 1;
			}
			// Wave 154: Cross-chunk boundary lock — never pull chunk-seam vertices off their X/Y border plane
			if ( chunkBoundsXY ) {
				const float bTol = 1.5f * voxelSize;
				if ( std::fabs( p[0] - chunkBoundsXY[0] ) <= bTol || std::fabs( p[0] - chunkBoundsXY[1] ) <= bTol )
					dx0 = 0.0;
				if ( std::fabs( p[1] - chunkBoundsXY[2] ) <= bTol || std::fabs( p[1] - chunkBoundsXY[3] ) <= bTol )
					dx1 = 0.0;
			}
			const double dLen = std::sqrt( dx0 * dx0 + dx1 * dx1 + dx2 * dx2 );
			if ( !std::isfinite( dLen ) || dLen < double( minStep ) )
				continue;
			if ( dLen > double( maxDisp ) ) {
				const double sc = double( maxDisp ) / dLen;
				dx0 *= sc; dx1 *= sc; dx2 *= sc;
			}
			candDx[v] = Vector3( float( dx0 ), float( dx1 ), float( dx2 ) );
			candPlanes[v] = quint8( usedPlanes );
		}
	};

	const unsigned int autoThreads = ( nv >= 512 )
		? std::max( 1U, std::min( 8U, std::thread::hardware_concurrency() ) )
		: 1U;
	const unsigned int nThreads = ( maxThreads > 0 ) ? std::min( autoThreads, maxThreads ) : autoThreads;
	if ( nThreads <= 1U ) {
		computeRange( 0, nv );
	} else {
		std::vector<std::thread> workers;
		workers.reserve( nThreads );
		const size_t chunk = ( nv + nThreads - 1 ) / nThreads;
		for ( unsigned int t = 0; t < nThreads; t++ ) {
			const size_t b = size_t( t ) * chunk;
			const size_t e = std::min( nv, b + chunk );
			if ( b < e )
				workers.emplace_back( computeRange, b, e );
		}
		for ( auto & w : workers ) w.join();
	}

	// Phase 2: Sequential anti-flip & area-preservation accept (guarantees zero flipped or collapsed tris!)
	for ( size_t v = 0; v < nv; v++ ) {
		if ( candPlanes[v] == 0 )
			continue;
		const Vector3 pOld = m.pos[v];
		const Vector3 pNew = pOld + candDx[v];
		bool reject = false;
		for ( quint32 oi = vOff[v]; oi < vOff[v + 1]; oi++ ) {
			const quint32 t = vTris[oi];
			const unsigned int i0 = m.idx[size_t( t ) * 3];
			const unsigned int i1 = m.idx[size_t( t ) * 3 + 1];
			const unsigned int i2 = m.idx[size_t( t ) * 3 + 2];
			const Vector3 & o0 = m.pos[i0];
			const Vector3 & o1 = m.pos[i1];
			const Vector3 & o2 = m.pos[i2];
			const Vector3 crOld = Vector3::crossproduct( o1 - o0, o2 - o0 );
			const float lenOld = crOld.length();
			const Vector3 & n0 = ( i0 == v ) ? pNew : o0;
			const Vector3 & n1 = ( i1 == v ) ? pNew : o1;
			const Vector3 & n2 = ( i2 == v ) ? pNew : o2;
			const Vector3 crNew = Vector3::crossproduct( n1 - n0, n2 - n0 );
			const float lenNew = crNew.length();
			if ( lenNew < 2e-4f || ( lenOld > 1e-6f && ( lenNew < 0.15f * lenOld
				|| Vector3::dotproduct( crOld, crNew ) < 0.70f * lenOld * lenNew ) ) )
			{
				reject = true;
				break;
			}
		}
		if ( reject ) {
			if ( stats ) stats->rejFlip++;
		} else {
			m.pos[v] = pNew;
			if ( stats ) {
				stats->snapped++;
				if ( candPlanes[v] == 1 ) stats->p1++;
				else if ( candPlanes[v] == 2 ) stats->p2++;
				else stats->p3++;
				stats->sumDisp += double( candDx[v].length() );
			}
		}
	}
	if ( stats )
		stats->elapsedMs += tmr.elapsed();
}

struct SymQuadric
{
	double q[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	double areaW = 0.0;

	void addPlane( double nx, double ny, double nz, double d, double w )
	{
		q[0] += w * nx * nx; q[1] += w * nx * ny; q[2] += w * nx * nz; q[3] += w * nx * d;
		q[4] += w * ny * ny; q[5] += w * ny * nz; q[6] += w * ny * d;
		q[7] += w * nz * nz; q[8] += w * nz * d;
		q[9] += w * d * d;
		areaW += w;
	}

	void addWeightedPlane( double nx, double ny, double nz, double d, double w, double areaInc )
	{
		q[0] += w * nx * nx; q[1] += w * nx * ny; q[2] += w * nx * nz; q[3] += w * nx * d;
		q[4] += w * ny * ny; q[5] += w * ny * nz; q[6] += w * ny * d;
		q[7] += w * nz * nz; q[8] += w * nz * d;
		q[9] += w * d * d;
		areaW += areaInc;
	}

	SymQuadric operator+( const SymQuadric & o ) const
	{
		SymQuadric r;
		for ( int i = 0; i < 10; i++ ) r.q[i] = q[i] + o.q[i];
		r.areaW = areaW + o.areaW;
		return r;
	}

	double eval( double x, double y, double z ) const
	{
		return q[0] * x * x + 2.0 * q[1] * x * y + 2.0 * q[2] * x * z + 2.0 * q[3] * x
			+ q[4] * y * y + 2.0 * q[5] * y * z + 2.0 * q[6] * y
			+ q[7] * z * z + 2.0 * q[8] * z + q[9];
	}

	bool solveOptimal( double & ox, double & oy, double & oz ) const
	{
		const double a00 = q[0], a01 = q[1], a02 = q[2];
		const double a11 = q[4], a12 = q[5], a22 = q[7];
		const double c00 = a11 * a22 - a12 * a12;
		const double c01 = a02 * a12 - a01 * a22;
		const double c02 = a01 * a12 - a02 * a11;
		const double c11 = a00 * a22 - a02 * a02;
		const double c12 = a01 * a02 - a00 * a12;
		const double c22 = a00 * a11 - a01 * a01;
		const double det = a00 * c00 + a01 * c01 + a02 * c02;
		const double trace = std::fabs( a00 ) + std::fabs( a11 ) + std::fabs( a22 );
		if ( std::fabs( det ) <= 1e-3 * ( trace * trace * trace + 1e-12 ) )
			return false;
		const double invDet = -1.0 / det;
		ox = ( c00 * q[3] + c01 * q[6] + c02 * q[8] ) * invDet;
		oy = ( c01 * q[3] + c11 * q[6] + c12 * q[8] ) * invDet;
		oz = ( c02 * q[3] + c12 * q[6] + c22 * q[8] ) * invDet;
		return std::isfinite( ox ) && std::isfinite( oy ) && std::isfinite( oz );
	}
};

struct QemGateStats
{
	quint64 accepted = 0;
	quint64 rejLink = 0;
	quint64 rejBnd = 0;
	quint64 rejMergedDeg = 0;
	quint64 rejMaxErr = 0;
	quint64 rejFlip = 0;
};

static void simplifyShellManifoldQem( ShellMesh & m, int targetTris, float voxelSize = 24.0f,
	float maxErrorWorld = 0.0f, QemGateStats * statsOut = nullptr,
	const std::function<bool( float, float, float & )> * terrainZFn = nullptr,
	const float * chunkBoundsXY = nullptr, quint64 * borderLockOut = nullptr )
{
	const size_t nv = m.pos.size();
	const size_t nt = m.idx.size() / 3;
	const size_t targetCount = size_t( std::max( 4, targetTris ) );
	if ( nt <= targetCount || nv == 0 ) {
		computeNormalsAndBtn( m );
		return;
	}

	// Shift to local double coordinates around centroid for full 53-bit QEF precision at large world coords
	double cx = 0.0, cy = 0.0, cz = 0.0;
	for ( size_t v = 0; v < nv; v++ ) {
		cx += double( m.pos[v][0] );
		cy += double( m.pos[v][1] );
		cz += double( m.pos[v][2] );
	}
	cx /= double( nv ); cy /= double( nv ); cz /= double( nv );

	struct QVert {
		double x = 0, y = 0, z = 0;
		SymQuadric Q;
		std::vector<int> tris;
		int stamp = 0;
		bool alive = true;
	};
	struct QTri {
		int v[3] = { 0, 0, 0 };
		bool alive = true;
	};

	std::vector<QVert> verts( nv );
	std::vector<quint8> vGroundZone( nv, 0 ); // Wave 124B: 1 = above-ground (>= tz - 8u), 2 = deep skirt (< tz - 24u)
	std::vector<quint8> vBorderMask( nv, 0 ); // Wave 154: bit 0=minX, 1=maxX, 2=minY, 3=maxY chunk border lock
	const float bTol = 1.5f * voxelSize;
	quint64 borderLockCount = 0;
	for ( size_t v = 0; v < nv; v++ ) {
		verts[v].x = double( m.pos[v][0] ) - cx;
		verts[v].y = double( m.pos[v][1] ) - cy;
		verts[v].z = double( m.pos[v][2] ) - cz;
		verts[v].tris.reserve( 8 );
		if ( terrainZFn && *terrainZFn ) {
			float tz = 0.0f;
			if ( (*terrainZFn)( m.pos[v][0], m.pos[v][1], tz ) ) {
				if ( m.pos[v][2] >= tz - 8.0f ) vGroundZone[v] = 1;
				else if ( m.pos[v][2] < tz - 24.0f ) vGroundZone[v] = 2;
			}
		}
		if ( chunkBoundsXY ) {
			quint8 bm = 0;
			if ( std::fabs( m.pos[v][0] - chunkBoundsXY[0] ) <= bTol ) bm |= 1U;
			if ( std::fabs( m.pos[v][0] - chunkBoundsXY[1] ) <= bTol ) bm |= 2U;
			if ( std::fabs( m.pos[v][1] - chunkBoundsXY[2] ) <= bTol ) bm |= 4U;
			if ( std::fabs( m.pos[v][1] - chunkBoundsXY[3] ) <= bTol ) bm |= 8U;
			if ( bm != 0 ) {
				vBorderMask[v] = bm;
				borderLockCount++;
			}
		}
	}
	if ( borderLockOut )
		*borderLockOut += borderLockCount;

	std::vector<QTri> tris( nt );
	struct TriNrmD { double nx = 0, ny = 0, nz = 0, d = 0; bool ok = false; };
	std::vector<TriNrmD> initN( nt );
	for ( size_t t = 0; t < nt; t++ ) {
		const int i0 = int( m.idx[t * 3] );
		const int i1 = int( m.idx[t * 3 + 1] );
		const int i2 = int( m.idx[t * 3 + 2] );
		tris[t].v[0] = i0; tris[t].v[1] = i1; tris[t].v[2] = i2;
		if ( i0 == i1 || i1 == i2 || i2 == i0 ) {
			tris[t].alive = false;
			continue;
		}
		verts[size_t( i0 )].tris.push_back( int( t ) );
		verts[size_t( i1 )].tris.push_back( int( t ) );
		verts[size_t( i2 )].tris.push_back( int( t ) );

		const QVert & p0 = verts[size_t( i0 )], & p1 = verts[size_t( i1 )], & p2 = verts[size_t( i2 )];
		const double e1x = p1.x - p0.x, e1y = p1.y - p0.y, e1z = p1.z - p0.z;
		const double e2x = p2.x - p0.x, e2y = p2.y - p0.y, e2z = p2.z - p0.z;
		const double nx = e1y * e2z - e1z * e2y;
		const double ny = e1z * e2x - e1x * e2z;
		const double nz = e1x * e2y - e1y * e2x;
		const double len = std::sqrt( nx * nx + ny * ny + nz * nz );
		if ( len > 1e-12 ) {
			const double invL = 1.0 / len;
			const double unx = nx * invL, uny = ny * invL, unz = nz * invL;
			const double d = -( unx * p0.x + uny * p0.y + unz * p0.z );
			const double area = 0.5 * len;
			initN[t] = { unx, uny, unz, d, true };
			verts[size_t( i0 )].Q.addPlane( unx, uny, unz, d, area );
			verts[size_t( i1 )].Q.addPlane( unx, uny, unz, d, area );
			verts[size_t( i2 )].Q.addPlane( unx, uny, unz, d, area );
		}
	}

	// Wave 158: Tag skyline / convex rooftop ridge vertices (z >= colMaxZ - 2*voxelSize) for soft 4x QEM silhouette weight
	std::vector<quint8> vSkyline( nv, 0 );
	{
		const double invCol = 1.0 / std::max( 1.0, 2.0 * double( voxelSize ) );
		QHash<quint64, double> colMaxZ;
		colMaxZ.reserve( int( std::min<size_t>( nv, 65536 ) ) );
		auto colKey = [&]( double lx, double ly ) -> quint64 {
			const quint64 gx = quint64( quint32( qint32( std::floor( lx * invCol ) ) ) );
			const quint64 gy = quint64( quint32( qint32( std::floor( ly * invCol ) ) ) );
			return ( gx << 32 ) | gy;
		};
		for ( size_t v = 0; v < nv; v++ ) {
			const quint64 ck = colKey( verts[v].x, verts[v].y );
			auto it = colMaxZ.find( ck );
			if ( it == colMaxZ.end() )
				colMaxZ.insert( ck, verts[v].z );
			else if ( verts[v].z > it.value() )
				it.value() = verts[v].z;
		}
		const double skyBand = 2.0 * double( voxelSize );
		for ( size_t v = 0; v < nv; v++ ) {
			const quint64 ck = colKey( verts[v].x, verts[v].y );
			auto it = colMaxZ.constFind( ck );
			if ( it != colMaxZ.constEnd() && verts[v].z >= it.value() - skyBand )
				vSkyline[v] = 1;
		}
	}

	// Build unique undirected edges & add strong crease/boundary constraint quadrics (> 45-deg corners)
	struct EdgeInit { quint64 key; int tri; bool operator<( const EdgeInit & o ) const { return key < o.key; } };
	std::vector<EdgeInit> eList;
	eList.reserve( nt * 3 );
	for ( size_t t = 0; t < nt; t++ ) {
		if ( !tris[t].alive ) continue;
		for ( int k = 0; k < 3; k++ ) {
			const int a = std::min( tris[t].v[k], tris[t].v[( k + 1 ) % 3] );
			const int b = std::max( tris[t].v[k], tris[t].v[( k + 1 ) % 3] );
			eList.push_back( { ( quint64( unsigned( a ) ) << 32 ) | quint64( unsigned( b ) ), int( t ) } );
		}
	}
	std::sort( eList.begin(), eList.end() );

	std::vector<std::pair<int, int>> uniqueEdges;
	uniqueEdges.reserve( eList.size() / 2 );
	for ( size_t i = 0; i < eList.size(); ) {
		size_t j = i + 1;
		while ( j < eList.size() && eList[j].key == eList[i].key ) j++;
		const int a = int( eList[i].key >> 32 );
		const int b = int( eList[i].key & 0xFFFFFFFFULL );
		uniqueEdges.push_back( { a, b } );
		const size_t deg = j - i;
		const QVert & pa = verts[size_t( a )], & pb = verts[size_t( b )];
		const double ex = pb.x - pa.x, ey = pb.y - pa.y, ez = pb.z - pa.z;
		const double eLen = std::sqrt( ex * ex + ey * ey + ez * ez );
		if ( eLen > 1e-10 ) {
			const double dex = ex / eLen, dey = ey / eLen, dez = ez / eLen;
			const int t0 = eList[i].tri;
			if ( deg == 1 && initN[size_t( t0 )].ok ) {
				const TriNrmD & n0 = initN[size_t( t0 )];
				double cxn = dey * n0.nz - dez * n0.ny;
				double cyn = dez * n0.nx - dex * n0.nz;
				double czn = dex * n0.ny - dey * n0.nx;
				const double cl = std::sqrt( cxn * cxn + cyn * cyn + czn * czn );
				if ( cl > 1e-10 ) {
					cxn /= cl; cyn /= cl; czn /= cl;
					const double dc = -( cxn * pa.x + cyn * pa.y + czn * pa.z );
					const double w = 2.0 * eLen;
					verts[size_t( a )].Q.addPlane( cxn, cyn, czn, dc, w );
					verts[size_t( b )].Q.addPlane( cxn, cyn, czn, dc, w );
				}
			} else if ( deg == 2 ) {
				const int t1 = eList[i + 1].tri;
				if ( initN[size_t( t0 )].ok && initN[size_t( t1 )].ok ) {
					const TriNrmD & n0 = initN[size_t( t0 )], & n1 = initN[size_t( t1 )];
					const double dd = n0.nx * n1.nx + n0.ny * n1.ny + n0.nz * n1.nz;
					if ( dd < 0.50 ) { // > 60 deg architectural corner / ledge (Wave 117: avoid inflating rmsErr on 45-deg DC staircase bevels!)
						double ax = n0.nx + n1.nx, ay = n0.ny + n1.ny, az = n0.nz + n1.nz;
						double al = std::sqrt( ax * ax + ay * ay + az * az );
						if ( al < 1e-6 ) { ax = n0.nx; ay = n0.ny; az = n0.nz; al = 1.0; }
						ax /= al; ay /= al; az /= al;
						double cxn = dey * az - dez * ay;
						double cyn = dez * ax - dex * az;
						double czn = dex * ay - dey * ax;
						const double cl = std::sqrt( cxn * cxn + cyn * cyn + czn * czn );
						if ( cl > 1e-10 ) {
							cxn /= cl; cyn /= cl; czn /= cl;
							const double dc = -( cxn * pa.x + cyn * pa.y + czn * pa.z );
							const double baseW = 0.75 * eLen;
							double w = baseW;
							// Wave 158: Soft 4x quadric weight on convex rooftop/skyline ridges (NEVER hard-pinned!)
							if ( dd < 0.35 && vSkyline[size_t( a )] && vSkyline[size_t( b )] ) {
								const QTri & tr0 = tris[size_t( t0 )];
								int w0 = -1;
								for ( int k = 0; k < 3; k++ )
									if ( tr0.v[k] != a && tr0.v[k] != b ) { w0 = tr0.v[k]; break; }
								if ( w0 >= 0 ) {
									const QVert & pw0 = verts[size_t( w0 )];
									const double side = ( pw0.x - pa.x ) * n1.nx + ( pw0.y - pa.y ) * n1.ny + ( pw0.z - pa.z ) * n1.nz;
									if ( side < -1e-4 )
										w = 4.0 * baseW;
								}
							}
							verts[size_t( a )].Q.addWeightedPlane( cxn, cyn, czn, dc, w, baseW );
							verts[size_t( b )].Q.addWeightedPlane( cxn, cyn, czn, dc, w, baseW );
						}
					}
				}
			}
		}
		i = j;
	}

	auto isBoundaryVert = [&]( int v ) -> bool {
		// Check if any incident edge of v has only 1 alive triangle
		const auto & vtris = verts[size_t( v )].tris;
		int nbBuf[64], cntBuf[64];
		int nNb = 0;
		for ( int ti : vtris ) {
			if ( !tris[size_t( ti )].alive ) continue;
			for ( int k = 0; k < 3; k++ ) {
				const int w = tris[size_t( ti )].v[k];
				if ( w == v ) continue;
				int found = -1;
				for ( int j = 0; j < nNb; j++ ) { if ( nbBuf[j] == w ) { found = j; break; } }
				if ( found >= 0 ) cntBuf[found]++;
				else if ( nNb < 64 ) { nbBuf[nNb] = w; cntBuf[nNb] = 1; nNb++; }
			}
		}
		for ( int j = 0; j < nNb; j++ ) {
			if ( cntBuf[j] == 1 ) return true;
		}
		return false;
	};

	// Wave 237: Precompute exact conservative boundary-vertex flags once (closed manifold shells have 0 boundary
	// vertices -> skips millions of O(deg^2) isBoundaryVert scans in evalCollapse while preserving qem_nm == 0!)
	std::vector<quint8> vIsBoundary( nv, 0 );
	for ( size_t vi = 0; vi < nv; vi++ ) {
		if ( isBoundaryVert( int( vi ) ) )
			vIsBoundary[vi] = 1;
	}

	struct CollapseCand {
		double cost;
		int u, v, sU, sV;
		double px, py, pz;
		bool operator>( const CollapseCand & o ) const { return cost > o.cost; }
	};

	// Wave 158: Reusable scratch vectors outside evalCollapse & collapse loop (eliminates 43M+ heap allocs in Boston!)
	std::vector<int> scratchNbU, scratchNbV, scratchRingNb;
	scratchNbU.reserve( 64 );
	scratchNbV.reserve( 64 );
	scratchRingNb.reserve( 64 );

	auto evalCollapse = [&]( int u, int v, double minFlipDot, CollapseCand & out ) -> bool {
		if ( u == v || !verts[size_t( u )].alive || !verts[size_t( v )].alive )
			return false;
		// 1. Collect alive triangles incident to edge (u, v) and 1-ring neighbors of u and v
		int edgeTriCount = 0;
		auto & nbU = scratchNbU;
		auto & nbV = scratchNbV;
		nbU.clear();
		nbV.clear();
		for ( int ti : verts[size_t( u )].tris ) {
			if ( !tris[size_t( ti )].alive ) continue;
			const QTri & tr = tris[size_t( ti )];
			bool hasV = ( tr.v[0] == v || tr.v[1] == v || tr.v[2] == v );
			if ( hasV ) edgeTriCount++;
			for ( int k = 0; k < 3; k++ ) {
				const int w = tr.v[k];
				if ( w != u && w != v && std::find( nbU.begin(), nbU.end(), w ) == nbU.end() )
					nbU.push_back( w );
			}
		}
		if ( edgeTriCount == 0 || edgeTriCount > 2 )
			return false;
		// Wave 124B: never collapse an above-ground wall vertex into a deep underground skirt vertex
		// (prevents QEM from stretching buried foundation skirts diagonally up onto facades or into streets!)
		if ( ( vGroundZone[size_t( u )] == 1 && vGroundZone[size_t( v )] == 2 )
			|| ( vGroundZone[size_t( u )] == 2 && vGroundZone[size_t( v )] == 1 ) )
		{
			if ( statsOut ) statsOut->rejBnd++;
			return false;
		}
		for ( int ti : verts[size_t( v )].tris ) {
			if ( !tris[size_t( ti )].alive ) continue;
			const QTri & tr = tris[size_t( ti )];
			for ( int k = 0; k < 3; k++ ) {
				const int w = tr.v[k];
				if ( w != u && w != v && std::find( nbV.begin(), nbV.end(), w ) == nbV.end() )
					nbV.push_back( w );
			}
		}
		// 2. Strict Manifold Link Condition: |lk(u) intersect lk(v)| == edgeTriCount
		//    AND resulting merged edge degree (u, w) <= 2 for every common neighbor w!
		int common = 0;
		int commonVerts[4];
		for ( int w : nbU ) {
			if ( std::find( nbV.begin(), nbV.end(), w ) != nbV.end() ) {
				if ( common < 4 ) commonVerts[common] = w;
				common++;
			}
		}
		if ( common != edgeTriCount ) {
			if ( statsOut ) statsOut->rejLink++;
			return false;
		}
		if ( edgeTriCount == 2 && vIsBoundary[size_t( u )] && vIsBoundary[size_t( v )]
			&& isBoundaryVert( u ) && isBoundaryVert( v ) )
		{
			if ( statsOut ) statsOut->rejBnd++;
			return false;
		}
		for ( int ci = 0; ci < common; ci++ ) {
			const int w = commonVerts[ci];
			int mergedDeg = 0;
			for ( int ti : verts[size_t( u )].tris ) {
				if ( !tris[size_t( ti )].alive ) continue;
				const QTri & tr = tris[size_t( ti )];
				if ( tr.v[0] == v || tr.v[1] == v || tr.v[2] == v ) continue;
				if ( tr.v[0] == w || tr.v[1] == w || tr.v[2] == w ) mergedDeg++;
			}
			for ( int ti : verts[size_t( v )].tris ) {
				if ( !tris[size_t( ti )].alive ) continue;
				const QTri & tr = tris[size_t( ti )];
				if ( tr.v[0] == u || tr.v[1] == u || tr.v[2] == u ) continue;
				if ( tr.v[0] == w || tr.v[1] == w || tr.v[2] == w ) mergedDeg++;
			}
			if ( mergedDeg > 2 ) {
				if ( statsOut ) statsOut->rejMergedDeg++;
				return false;
			}
		}

		// Wave 274B: Thin-sheet anti-pinch guard — never merge a front-facing sheet vertex onto an
		// opposing back-facing sheet vertex (dot(nU, nV) < -0.5), which would kill a 1-voxel wall's
		// rim cap and allow QEM to zip the entire hollow wall away at 0 plane error!
		if ( maxErrorWorld > 0.0f ) {
			for ( int tiU : verts[size_t( u )].tris ) {
				if ( !tris[size_t( tiU )].alive || !initN[size_t( tiU )].ok ) continue;
				const QTri & trU = tris[size_t( tiU )];
				if ( trU.v[0] == v || trU.v[1] == v || trU.v[2] == v ) continue;
				const TriNrmD & nU = initN[size_t( tiU )];
				for ( int tiV : verts[size_t( v )].tris ) {
					if ( !tris[size_t( tiV )].alive || !initN[size_t( tiV )].ok ) continue;
					const QTri & trV = tris[size_t( tiV )];
					if ( trV.v[0] == u || trV.v[1] == u || trV.v[2] == u ) continue;
					const TriNrmD & nV = initN[size_t( tiV )];
					if ( nU.nx * nV.nx + nU.ny * nV.ny + nU.nz * nV.nz < -0.5 ) {
						if ( statsOut ) statsOut->rejFlip++;
						return false;
					}
				}
			}
		}

		// 3 & 4. Evaluate ALL candidate placements {opt, vu, vv, mid} sorted by ascending QEF error,
		//        picking the lowest-error placement that passes BOTH maxErrorWorld AND checkRing!
		//        (Wave 104 fix: previously only tested the single lowest-error point, discarding 50% of
		//        coplanar wall-to-corner edges when the reverse half-edge u->v or midpoint was 0-error & valid!)
		const QVert & vu = verts[size_t( u )], & vv = verts[size_t( v )];
		const SymQuadric Qsum = vu.Q + vv.Q;
		const double ex = vv.x - vu.x, ey = vv.y - vu.y, ez = vv.z - vu.z;
		const double eLenSq = ex * ex + ey * ey + ez * ez;
		const double mx = 0.5 * ( vu.x + vv.x ), my = 0.5 * ( vu.y + vv.y ), mz = 0.5 * ( vu.z + vv.z );
		const quint8 bmU = vBorderMask[size_t( u )];
		const quint8 bmV = vBorderMask[size_t( v )];
		if ( bmU != 0 && bmV != 0 && bmU != bmV
			&& ( ( bmU & bmV ) != bmV ) && ( ( bmU & bmV ) != bmU ) )
		{
			if ( statsOut ) statsOut->rejBnd++;
			return false;
		}

		struct CandPt { double x, y, z, err; };
		CandPt cands[4];
		int nCand = 0;
		const double errU = std::max( 0.0, Qsum.eval( vu.x, vu.y, vu.z ) );
		const double errV = std::max( 0.0, Qsum.eval( vv.x, vv.y, vv.z ) );
		if ( bmU != bmV ) {
			// Wave 154: keep the chunk-boundary (or corner superset) vertex fixed when absorbing an interior/edge neighbor
			if ( ( bmU & bmV ) == bmV )
				cands[nCand++] = { vu.x, vu.y, vu.z, errU };
			else
				cands[nCand++] = { vv.x, vv.y, vv.z, errV };
		} else {
			const double errM = std::max( 0.0, Qsum.eval( mx, my, mz ) );
			cands[nCand++] = { vu.x, vu.y, vu.z, errU };
			cands[nCand++] = { vv.x, vv.y, vv.z, errV };
			cands[nCand++] = { mx, my, mz, errM };
			double ox = 0, oy = 0, oz = 0;
			if ( Qsum.solveOptimal( ox, oy, oz ) ) {
				if ( bmU & 3U ) ox = mx;
				if ( bmU & 12U ) oy = my;
				const double dx = ox - mx, dy = oy - my, dz = oz - mz;
				if ( dx * dx + dy * dy + dz * dz <= 0.5625 * ( eLenSq + 1e-6 ) ) {
					const double errO = std::max( 0.0, Qsum.eval( ox, oy, oz ) );
					if ( errO < 0.95 * std::min( errU, errV ) )
						cands[nCand++] = { ox, oy, oz, errO };
				}
			}
		}
		for ( int i = 1; i < nCand; i++ ) {
			const CandPt key = cands[i];
			int j = i - 1;
			while ( j >= 0 && cands[j].err > key.err ) {
				cands[j + 1] = cands[j];
				j--;
			}
			cands[j + 1] = key;
		}

		const double microBevelLen = 1.25 * double( voxelSize ) * double( voxelSize );
		const double maxPlaneDev = ( maxErrorWorld > 0.0f )
			? std::max( double( maxErrorWorld ) * 1.5, double( voxelSize ) * 0.75 )
			: 0.0;
		auto checkRing = [&]( int owner, int other, double px, double py, double pz, double & ioMaxAR ) -> bool {
			for ( int ti : verts[size_t( owner )].tris ) {
				if ( !tris[size_t( ti )].alive ) continue;
				const QTri & tr = tris[size_t( ti )];
				if ( tr.v[0] == other || tr.v[1] == other || tr.v[2] == other )
					continue;
				// Wave 274: L-infinity per-triangle initial-plane deviation guard.
				// Prevents area-averaged QEM (sqrt(err/areaW)) from melting 1-voxel-thick hollow
				// walls inward when large wall faces dilute a tiny rim-cap triangle's plane error.
				if ( maxPlaneDev > 0.0 && initN[size_t( ti )].ok ) {
					const TriNrmD & in = initN[size_t( ti )];
					const double planeDev = std::fabs( in.nx * px + in.ny * py + in.nz * pz + in.d );
					if ( planeDev > maxPlaneDev )
						return false;
				}
				double oxp[3], oyp[3], ozp[3], nxp[3], nyp[3], nzp[3];
				for ( int k = 0; k < 3; k++ ) {
					const QVert & vk = verts[size_t( tr.v[k] )];
					oxp[k] = vk.x; oyp[k] = vk.y; ozp[k] = vk.z;
					if ( tr.v[k] == owner ) {
						nxp[k] = px; nyp[k] = py; nzp[k] = pz;
					} else {
						nxp[k] = vk.x; nyp[k] = vk.y; nzp[k] = vk.z;
					}
				}
				const double oe1x = oxp[1] - oxp[0], oe1y = oyp[1] - oyp[0], oe1z = ozp[1] - ozp[0];
				const double oe2x = oxp[2] - oxp[0], oe2y = oyp[2] - oyp[0], oe2z = ozp[2] - ozp[0];
				const double onx = oe1y * oe2z - oe1z * oe2y;
				const double ony = oe1z * oe2x - oe1x * oe2z;
				const double onz = oe1x * oe2y - oe1y * oe2x;
				const double oLen = std::sqrt( onx * onx + ony * ony + onz * onz );

				const double ne1x = nxp[1] - nxp[0], ne1y = nyp[1] - nyp[0], ne1z = nzp[1] - nzp[0];
				const double ne2x = nxp[2] - nxp[0], ne2y = nyp[2] - nyp[0], ne2z = nzp[2] - nzp[0];
				const double nnx = ne1y * ne2z - ne1z * ne2y;
				const double nny = ne1z * ne2x - ne1x * ne2z;
				const double nnz = ne1x * ne2y - ne1y * ne2x;
				const double nLen = std::sqrt( nnx * nnx + nny * nny + nnz * nnz );
				if ( nLen <= 1e-10 )
					return false;
				if ( oLen > 1e-2 ) {
					const double ndot = ( onx * nnx + ony * nny + onz * nnz ) / ( oLen * nLen );
					// Keep strict minFlipDot on real wall/roof tris; never allow backwards fold (< 0) on 1-voxel rims
					const double effMinDot = ( oLen < microBevelLen ) ? std::min( minFlipDot, 0.0 ) : minFlipDot;
					if ( ndot <= effMinDot )
						return false;
				}
				const double ne3x = nxp[2] - nxp[1], ne3y = nyp[2] - nyp[1], ne3z = nzp[2] - nzp[1];
				const double l1 = ne1x * ne1x + ne1y * ne1y + ne1z * ne1z;
				const double l2 = ne2x * ne2x + ne2y * ne2y + ne2z * ne2z;
				const double l3 = ne3x * ne3x + ne3y * ne3y + ne3z * ne3z;
				const double maxL2 = std::max( l1, std::max( l2, l3 ) );
				const double ar = maxL2 / ( nLen + 1e-10 );
				if ( ar > ioMaxAR ) ioMaxAR = ar;
			}
			return true;
		};

		bool accepted = false;
		bool anyBelowMaxErr = false;
		double bestX = mx, bestY = my, bestZ = mz, bestErr = 0.0, maxAR = 1.0;
		const double invAreaW = 1.0 / std::max( 1e-6, Qsum.areaW );
		for ( int ci = 0; ci < nCand; ci++ ) {
			if ( maxErrorWorld > 0.0f ) {
				const double rmsErr = std::sqrt( cands[ci].err * invAreaW );
				if ( rmsErr > double( maxErrorWorld ) )
					break; // sorted ascending -> all remaining exceed maxErrorWorld
			}
			anyBelowMaxErr = true;
			double candAR = 1.0;
			if ( checkRing( u, v, cands[ci].x, cands[ci].y, cands[ci].z, candAR )
				&& checkRing( v, u, cands[ci].x, cands[ci].y, cands[ci].z, candAR ) )
			{
				bestX = cands[ci].x; bestY = cands[ci].y; bestZ = cands[ci].z;
				bestErr = cands[ci].err; maxAR = candAR;
				accepted = true;
				break;
			}
		}
		if ( !accepted ) {
			if ( statsOut ) {
				if ( !anyBelowMaxErr ) statsOut->rejMaxErr++;
				else statsOut->rejFlip++;
			}
			return false;
		}

		out.cost = ( bestErr + 1e-9 * eLenSq ) * ( 1.0 + 2.0 * std::min( maxAR, 20.0 ) );
		out.u = u; out.v = v;
		out.sU = vu.stamp; out.sV = vv.stamp;
		out.px = bestX; out.py = bestY; out.pz = bestZ;
		return true;
	};

	size_t liveTris = 0;
	for ( const QTri & tr : tris ) if ( tr.alive ) liveTris++;

	const double flipPasses[4] = { 0.20, 0.08, 0.05, 0.02 };
	using CandHeap = std::priority_queue<CollapseCand, std::vector<CollapseCand>, std::greater<CollapseCand>>;
	auto compactHeap = [&]( CandHeap & hp ) {
		std::vector<CollapseCand> kept;
		kept.reserve( std::min<size_t>( hp.size(), liveTris * 4 + 1024 ) );
		while ( !hp.empty() ) {
			const CollapseCand c = hp.top();
			hp.pop();
			if ( verts[size_t( c.u )].alive && verts[size_t( c.v )].alive
				&& verts[size_t( c.u )].stamp == c.sU && verts[size_t( c.v )].stamp == c.sV )
			{
				kept.push_back( c );
			}
		}
		hp = CandHeap( std::greater<CollapseCand>(), std::move( kept ) );
	};

	for ( int pIdx = 0; pIdx < 4 && liveTris > targetCount; pIdx++ ) {
		if ( pIdx == 3 && liveTris <= targetCount * 125 / 100 )
			break;
		const size_t trisBeforePass = liveTris;
		const double minFlipDot = flipPasses[pIdx];
		CandHeap heap;
		if ( pIdx == 0 ) {
			for ( const auto & e : uniqueEdges ) {
				CollapseCand c;
				if ( evalCollapse( e.first, e.second, minFlipDot, c ) )
					heap.push( c );
			}
		} else {
			for ( size_t t = 0; t < nt; t++ ) {
				if ( !tris[t].alive ) continue;
				for ( int k = 0; k < 3; k++ ) {
					const int a = tris[t].v[k], b = tris[t].v[( k + 1 ) % 3];
					if ( a < b ) {
						CollapseCand c;
						if ( evalCollapse( a, b, minFlipDot, c ) )
							heap.push( c );
					}
				}
			}
		}

		while ( !heap.empty() && liveTris > targetCount ) {
			if ( heap.size() > std::max<size_t>( 65536, liveTris * 10 ) )
				compactHeap( heap );
			if ( heap.empty() )
				break;
			const CollapseCand top = heap.top();
			heap.pop();
			const int u = top.u, v = top.v;
			if ( !verts[size_t( u )].alive || !verts[size_t( v )].alive )
				continue;
			if ( verts[size_t( u )].stamp != top.sU || verts[size_t( v )].stamp != top.sV )
				continue;
			// Re-verify link condition & flip guard at pop time (lazy heap update if 2-ring changed cost)
			CollapseCand fresh;
			if ( !evalCollapse( u, v, minFlipDot, fresh ) )
				continue;
			if ( fresh.cost > top.cost * 1.25 + 1e-6 ) {
				heap.push( fresh );
				continue;
			}

			// Perform collapse (u, v) -> u
			if ( statsOut ) statsOut->accepted++;
			verts[size_t( u )].x = fresh.px;
			verts[size_t( u )].y = fresh.py;
			verts[size_t( u )].z = fresh.pz;
			verts[size_t( u )].Q = verts[size_t( u )].Q + verts[size_t( v )].Q;
			if ( vGroundZone[size_t( u )] == 0 )
				vGroundZone[size_t( u )] = vGroundZone[size_t( v )];
			vBorderMask[size_t( u )] |= vBorderMask[size_t( v )];
			vIsBoundary[size_t( u )] |= vIsBoundary[size_t( v )];
			verts[size_t( u )].stamp++;
			verts[size_t( v )].alive = false;

			for ( int ti : verts[size_t( v )].tris ) {
				if ( !tris[size_t( ti )].alive ) continue;
				QTri & tr = tris[size_t( ti )];
				if ( tr.v[0] == u || tr.v[1] == u || tr.v[2] == u ) {
					tr.alive = false;
					liveTris--;
				} else {
					for ( int k = 0; k < 3; k++ ) {
						if ( tr.v[k] == v ) tr.v[k] = u;
					}
					verts[size_t( u )].tris.push_back( ti );
				}
			}
			verts[size_t( v )].tris.clear();

			// Compact dead tris in verts[u].tris & collect unique 1-ring neighbors to re-score
			auto & ut = verts[size_t( u )].tris;
			size_t wOut = 0;
			auto & ringNb = scratchRingNb;
			ringNb.clear();
			for ( size_t k = 0; k < ut.size(); k++ ) {
				const int ti = ut[k];
				if ( !tris[size_t( ti )].alive ) continue;
				ut[wOut++] = ti;
				for ( int j = 0; j < 3; j++ ) {
					const int w = tris[size_t( ti )].v[j];
					if ( w != u && verts[size_t( w )].alive
						&& std::find( ringNb.begin(), ringNb.end(), w ) == ringNb.end() )
					{
						ringNb.push_back( w );
					}
				}
			}
			ut.resize( wOut );

			for ( int w : ringNb ) {
				CollapseCand nc;
				if ( evalCollapse( u, w, minFlipDot, nc ) )
					heap.push( nc );
			}
		}
		if ( pIdx == 1 && ( trisBeforePass - liveTris ) * 20 < trisBeforePass )
			pIdx++; // Skip second 0.05 sweep if first 0.05 sweep removed < 5% of tris
	}

	// Emit compacted surviving mesh back into world coordinates
	std::vector<unsigned int> dst;
	dst.reserve( liveTris * 3 );
	for ( size_t t = 0; t < nt; t++ ) {
		if ( !tris[t].alive ) continue;
		const int i0 = tris[t].v[0], i1 = tris[t].v[1], i2 = tris[t].v[2];
		if ( i0 == i1 || i1 == i2 || i2 == i0 ) continue;
		dst.push_back( unsigned( i0 ) );
		dst.push_back( unsigned( i1 ) );
		dst.push_back( unsigned( i2 ) );
	}
	if ( dst.size() < 3 ) {
		computeNormalsAndBtn( m );
		return;
	}
	meshopt_optimizeVertexCache( dst.data(), dst.data(), dst.size(), nv );
	std::vector<unsigned int> remap( nv );
	const size_t uniqV = meshopt_optimizeVertexFetchRemap( remap.data(), dst.data(), dst.size(), nv );
	std::vector<Vector3> newPos( uniqV );
	for ( size_t v = 0; v < nv; v++ ) {
		if ( remap[v] != ~0u && remap[v] < uniqV ) {
			newPos[remap[v]] = Vector3(
				float( verts[v].x + cx ),
				float( verts[v].y + cy ),
				float( verts[v].z + cz ) );
		}
	}
	for ( unsigned int & idx : dst )
		idx = remap[idx];

	// Strictly low-error ABSOLUTE meshopt_simplify (0.55 * voxelSize, LockBorder) ONLY when
	// error-driven stopping is disabled (maxErrorWorld <= 0) and manifold QEM stalled > 2x over target.
	// When maxErrorWorld > 0 (Simplygon MaxDeviation mode), skip fallback so qem_nm == 0 is guaranteed!
	const size_t targetIdx = targetCount * 3;
	if ( maxErrorWorld <= 0.0f && dst.size() > targetIdx * 2 && !newPos.empty() ) {
		const size_t curNv = newPos.size();
		std::vector<float> posF( curNv * 3 );
		for ( size_t v = 0; v < curNv; v++ ) {
			posF[v * 3] = float( double( newPos[v][0] ) - cx );
			posF[v * 3 + 1] = float( double( newPos[v][1] ) - cy );
			posF[v * 3 + 2] = float( double( newPos[v][2] ) - cz );
		}
		const float absErr = std::max( 1.0f, voxelSize * 0.55f );
		std::vector<unsigned int> fb( dst.size() );
		float fbErr = 0.0f;
		const size_t fbCnt = meshopt_simplify( fb.data(), dst.data(), dst.size(),
			posF.data(), curNv, 12, targetIdx, absErr,
			meshopt_SimplifyLockBorder | meshopt_SimplifyErrorAbsolute, &fbErr );
		if ( fbCnt >= 3 && ( fbCnt % 3 ) == 0 && fbCnt < dst.size() ) {
			fb.resize( fbCnt );
			meshopt_optimizeVertexCache( fb.data(), fb.data(), fb.size(), curNv );
			std::vector<unsigned int> fbRemap( curNv );
			const size_t fbUniq = meshopt_optimizeVertexFetchRemap( fbRemap.data(), fb.data(), fb.size(), curNv );
			std::vector<Vector3> fbPos( fbUniq );
			for ( size_t v = 0; v < curNv; v++ ) {
				if ( fbRemap[v] != ~0u && fbRemap[v] < fbUniq )
					fbPos[fbRemap[v]] = newPos[v];
			}
			for ( unsigned int & idx : fb )
				idx = fbRemap[idx];
			newPos.swap( fbPos );
			dst.swap( fb );
		}
	}

	m.pos.swap( newPos );
	m.idx.swap( dst );
	computeNormalsAndBtn( m );
}

// Wave 121F: Manifold Coplanar Edge-Flip Retriangulation.
// Flips interior manifold edges (edgeDeg == 2) shared by two nearly-coplanar triangles (dot > 0.990, < 8 deg)
// forming a strictly convex quad whenever flipping (a,b) -> (c,d) strictly improves worst triangle quality
// (>= 15%) AND edge (c,d) does not already exist (strictly preserving qem_nm == 0 and consistent winding).
static quint64 coplanarEdgeFlip( ShellMesh & m, int maxIters = 2 )
{
	const size_t nt = m.idx.size() / 3;
	if ( nt < 2 || m.pos.empty() )
		return 0;
	auto edgeKey = []( unsigned int a, unsigned int b ) -> quint64 {
		return ( quint64( std::min( a, b ) ) << 32 ) | quint64( std::max( a, b ) );
	};
	auto triQual = [&]( unsigned int i0, unsigned int i1, unsigned int i2 ) -> float {
		const Vector3 & p0 = m.pos[i0], & p1 = m.pos[i1], & p2 = m.pos[i2];
		const Vector3 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
		const float l2 = Vector3::dotproduct( e0, e0 ) + Vector3::dotproduct( e1, e1 ) + Vector3::dotproduct( e2, e2 );
		if ( l2 <= 1e-12f ) return 0.0f;
		const float area2 = Vector3::crossproduct( e0, p2 - p0 ).length();
		return area2 / l2;
	};
	quint64 totalFlips = 0;
	for ( int iter = 0; iter < maxIters; iter++ ) {
		struct EEntry { quint64 key; unsigned int a, b; int tri; };
		std::vector<EEntry> edges;
		edges.reserve( nt * 3 );
		QSet<quint64> edgeSet;
		edgeSet.reserve( int( nt * 2 ) );
		for ( size_t t = 0; t < nt; t++ ) {
			const unsigned int v[3] = { m.idx[t * 3], m.idx[t * 3 + 1], m.idx[t * 3 + 2] };
			for ( int k = 0; k < 3; k++ ) {
				const unsigned int a = v[k], b = v[( k + 1 ) % 3];
				const quint64 ek = edgeKey( a, b );
				edges.push_back( { ek, a, b, int( t ) } );
				edgeSet.insert( ek );
			}
		}
		std::sort( edges.begin(), edges.end(), []( const EEntry & x, const EEntry & y ) { return x.key < y.key; } );
		std::vector<quint8> triTouched( nt, 0 );
		quint64 iterFlips = 0;
		for ( size_t i = 0; i < edges.size(); ) {
			size_t j = i + 1;
			while ( j < edges.size() && edges[j].key == edges[i].key ) j++;
			if ( j - i == 2 ) {
				const int tA = edges[i].tri, tB = edges[i + 1].tri;
				if ( tA != tB && !triTouched[size_t( tA )] && !triTouched[size_t( tB )] ) {
					const unsigned int a = edges[i].a, b = edges[i].b;
					// Require opposite directed edge (b, a) in tB for consistent manifold winding
					if ( edges[i + 1].a == b && edges[i + 1].b == a ) {
						unsigned int c = a, d = a;
						for ( int k = 0; k < 3; k++ ) {
							const unsigned int vA = m.idx[size_t( tA ) * 3 + size_t( k )];
							if ( vA != a && vA != b ) c = vA;
							const unsigned int vB = m.idx[size_t( tB ) * 3 + size_t( k )];
							if ( vB != a && vB != b ) d = vB;
						}
						if ( c != a && c != b && d != a && d != b && c != d ) {
							const quint64 cdKey = edgeKey( c, d );
							if ( !edgeSet.contains( cdKey ) ) {
								const Vector3 & pa = m.pos[a], & pb = m.pos[b], & pc = m.pos[c], & pd = m.pos[d];
								Vector3 nA = Vector3::crossproduct( pb - pa, pc - pa );
								Vector3 nB = Vector3::crossproduct( pa - pb, pd - pb );
								const float lA = nA.length(), lB = nB.length();
								if ( lA > 1e-6f && lB > 1e-6f ) {
									nA *= ( 1.0f / lA ); nB *= ( 1.0f / lB );
									if ( Vector3::dotproduct( nA, nB ) > 0.990f ) {
										Vector3 nAvg = nA + nB;
										nAvg.normalize();
										Vector3 n1 = Vector3::crossproduct( pd - pa, pc - pa );
										Vector3 n2 = Vector3::crossproduct( pc - pb, pd - pb );
										const float l1 = n1.length(), l2 = n2.length();
										if ( l1 > 1e-6f && l2 > 1e-6f ) {
											n1 *= ( 1.0f / l1 ); n2 *= ( 1.0f / l2 );
											if ( Vector3::dotproduct( n1, nAvg ) > 0.985f && Vector3::dotproduct( n2, nAvg ) > 0.985f ) {
												const float oldMinQ = std::min( triQual( a, b, c ), triQual( b, a, d ) );
												const float newMinQ = std::min( triQual( a, d, c ), triQual( b, c, d ) );
												if ( newMinQ > oldMinQ * 1.15f + 1e-4f ) {
													m.idx[size_t( tA ) * 3 + 0] = a;
													m.idx[size_t( tA ) * 3 + 1] = d;
													m.idx[size_t( tA ) * 3 + 2] = c;
													m.idx[size_t( tB ) * 3 + 0] = b;
													m.idx[size_t( tB ) * 3 + 1] = c;
													m.idx[size_t( tB ) * 3 + 2] = d;
													edgeSet.remove( edges[i].key );
													edgeSet.insert( cdKey );
													triTouched[size_t( tA )] = 1;
													triTouched[size_t( tB )] = 1;
													iterFlips++;
												}
											}
										}
									}
								}
							}
						}
					}
				}
			}
			i = j;
		}
		totalFlips += iterFlips;
		if ( iterFlips == 0 )
			break;
	}
	if ( totalFlips > 0 )
		computeNormalsAndBtn( m );
	return totalFlips;
}

// Wave 90/95 + 151D: split vertices across sharp creases (>40-deg for Arch/Prop, >70-deg for organic Rock mounds)
// so area-weighted normals stay crisp on architectural corners and smooth on dirt/rock mounds.
static void splitCreaseVertices( ShellMesh & m, const std::vector<quint8> * triCat = nullptr,
	std::vector<quint8> * outSmoothRockVert = nullptr )
{
	const size_t curNv = m.pos.size();
	const size_t curNt = m.idx.size() / 3;
	const bool hasAo = ( m.ao.size() == curNv );
	const bool hasCageNrm = ( m.cageNrm.size() == curNv );
	const bool haveCat = ( triCat && triCat->size() == curNt );
	std::vector<Vector3> fN( curNt );
	std::vector<std::vector<int>> vTris( curNv );
	for ( size_t t = 0; t < curNt; t++ ) {
		const unsigned int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
		Vector3 fn = Vector3::crossproduct( m.pos[i1] - m.pos[i0], m.pos[i2] - m.pos[i0] );
		const float fl = fn.length();
		if ( fl > 1e-8f ) fn *= ( 1.0f / fl ); else fn = Vector3( 0, 0, 1 );
		fN[t] = fn;
		vTris[i0].push_back( int( t ) );
		vTris[i1].push_back( int( t ) );
		vTris[i2].push_back( int( t ) );
	}
	if ( outSmoothRockVert )
		outSmoothRockVert->assign( curNv, 0 );
	constexpr float kCosCreaseArch = 0.766f; // ~40 deg
	constexpr float kCosCreaseRock = 0.342f; // ~70 deg for organic dirt/rock mounds
	for ( size_t v = 0; v < curNv; v++ ) {
		const auto & vt = vTris[v];
		const size_t deg = vt.size();
		if ( deg == 0 ) continue;
		bool allRock = haveCat;
		if ( allRock ) {
			for ( int ti : vt ) {
				if ( (*triCat)[size_t( ti )] != 1 ) {
					allRock = false;
					break;
				}
			}
		}
		if ( deg <= 1 ) {
			if ( outSmoothRockVert && allRock )
				(*outSmoothRockVert)[v] = 1;
			continue;
		}
		const float cosCrease = allRock ? kCosCreaseRock : kCosCreaseArch;
		std::vector<int> grp( deg, -1 );
		int nGrp = 0;
		for ( size_t i = 0; i < deg; i++ ) {
			if ( grp[i] >= 0 ) continue;
			const int g = nGrp++;
			grp[i] = g;
			std::vector<size_t> qg = { i };
			for ( size_t h = 0; h < qg.size(); h++ ) {
				const Vector3 & na = fN[size_t( vt[qg[h]] )];
				for ( size_t j = 0; j < deg; j++ ) {
					if ( grp[j] < 0 && Vector3::dotproduct( na, fN[size_t( vt[j] )] ) >= cosCrease ) {
						grp[j] = g;
						qg.push_back( j );
					}
				}
			}
		}
		if ( nGrp <= 1 ) {
			if ( outSmoothRockVert && allRock )
				(*outSmoothRockVert)[v] = 1;
			continue;
		}
		std::vector<unsigned int> newIdxForGrp( static_cast<size_t>( nGrp ), static_cast<unsigned int>( v ) );
		for ( int g = 1; g < nGrp; g++ ) {
			newIdxForGrp[size_t( g )] = unsigned( m.pos.size() );
			m.pos.push_back( m.pos[v] );
			m.uv.push_back( m.uv[v] );
			if ( hasAo ) m.ao.push_back( m.ao[v] );
			if ( hasCageNrm ) m.cageNrm.push_back( m.cageNrm[v] );
			if ( outSmoothRockVert ) outSmoothRockVert->push_back( 0 );
		}
		for ( size_t i = 0; i < deg; i++ ) {
			if ( grp[i] == 0 ) continue;
			const size_t t = size_t( vt[i] );
			for ( int k = 0; k < 3; k++ ) {
				if ( m.idx[t * 3 + size_t( k )] == unsigned( v ) )
					m.idx[t * 3 + size_t( k )] = newIdxForGrp[size_t( grp[i] )];
			}
		}
	}
}

// ============================================================================
// 7a. Wave 95: jpcy/xatlas conformal chart generation + block-aligned atlas packing
// ============================================================================
static bool unwrapAndPackXatlas( ShellMesh & m, int atlasW, int atlasH,
	int & outCharts, float & outFillPct, float & outTexelWorldSize, QString * error )
{
	const size_t nt = m.idx.size() / 3;
	if ( nt == 0 || m.pos.empty() ) {
		if ( error ) *error = QStringLiteral( "xatlas: empty mesh" );
		return false;
	}
	if ( atlasW != atlasH ) {
		if ( error ) *error = QStringLiteral( "xatlas: non-square atlas unsupported" );
		return false;
	}
	std::vector<float> posF( m.pos.size() * 3 );
	for ( size_t v = 0; v < m.pos.size(); v++ ) {
		posF[v * 3] = m.pos[v][0];
		posF[v * 3 + 1] = m.pos[v][1];
		posF[v * 3 + 2] = m.pos[v][2];
	}
	std::vector<float> nrmF;
	if ( m.nrm.size() == m.pos.size() ) {
		nrmF.resize( m.nrm.size() * 3 );
		for ( size_t v = 0; v < m.nrm.size(); v++ ) {
			nrmF[v * 3] = m.nrm[v][0];
			nrmF[v * 3 + 1] = m.nrm[v][1];
			nrmF[v * 3 + 2] = m.nrm[v][2];
		}
	}

	xatlas::Atlas * atlas = xatlas::Create();
	if ( !atlas ) {
		if ( error ) *error = QStringLiteral( "xatlas: Create failed" );
		return false;
	}
	struct AtlasGuard { xatlas::Atlas * a; ~AtlasGuard() { xatlas::Destroy( a ); } } guard{ atlas };

	xatlas::MeshDecl decl;
	decl.vertexPositionData = posF.data();
	decl.vertexPositionStride = sizeof( float ) * 3;
	decl.vertexCount = uint32_t( m.pos.size() );
	if ( !nrmF.empty() ) {
		decl.vertexNormalData = nrmF.data();
		decl.vertexNormalStride = sizeof( float ) * 3;
	}
	decl.indexData = m.idx.data();
	decl.indexCount = uint32_t( m.idx.size() );
	decl.indexFormat = xatlas::IndexFormat::UInt32;
	if ( xatlas::AddMesh( atlas, decl ) != xatlas::AddMeshError::Success ) {
		if ( error ) *error = QStringLiteral( "xatlas: AddMesh failed" );
		return false;
	}
	xatlas::AddMeshJoin( atlas );

	xatlas::ChartOptions co;
	co.normalDeviationWeight = 1.0f;
	co.normalSeamWeight = 1.0f;
	xatlas::ComputeCharts( atlas, co );

	xatlas::PackOptions po;
	po.resolution = uint32_t( atlasW );
	po.padding = 2;
	po.bilinear = true;
	po.blockAlign = true;
	po.createImage = false;
	xatlas::PackCharts( atlas, po );

	if ( atlas->atlasCount != 1 || atlas->meshCount != 1 || atlas->width == 0 || atlas->height == 0 ) {
		if ( error ) *error = QString( "xatlas: needs %1 sub-atlases at %2px" ).arg( atlas->atlasCount ).arg( atlasW );
		return false;
	}
	const xatlas::Mesh & xm = atlas->meshes[0];
	if ( xm.indexCount < 3 || xm.vertexCount == 0 ) {
		if ( error ) *error = QStringLiteral( "xatlas: empty output mesh" );
		return false;
	}
	const float invW = 1.0f / float( atlas->width );
	const float invH = 1.0f / float( atlas->height );
	const bool hasAo = ( m.ao.size() == m.pos.size() );
	const bool hasCageNrm = ( m.cageNrm.size() == m.pos.size() );
	std::vector<Vector3> outPos( xm.vertexCount );
	std::vector<Vector2> outUv( xm.vertexCount );
	std::vector<float> outAo;
	std::vector<Vector3> outCageNrm;
	if ( hasAo ) outAo.resize( xm.vertexCount, 1.0f );
	if ( hasCageNrm ) outCageNrm.resize( xm.vertexCount, Vector3( 0, 0, 1 ) );
	for ( uint32_t v = 0; v < xm.vertexCount; v++ ) {
		const xatlas::Vertex & xv = xm.vertexArray[v];
		if ( xv.xref >= m.pos.size() ) {
			if ( error ) *error = QStringLiteral( "xatlas: xref out of range" );
			return false;
		}
		outPos[v] = m.pos[xv.xref];
		outUv[v] = Vector2( qBound( 0.0f, xv.uv[0] * invW, 1.0f ), qBound( 0.0f, xv.uv[1] * invH, 1.0f ) );
		if ( hasAo ) outAo[v] = m.ao[xv.xref];
		if ( hasCageNrm ) outCageNrm[v] = m.cageNrm[xv.xref];
	}
	std::vector<unsigned int> outIdx( xm.indexArray, xm.indexArray + xm.indexCount );
	for ( unsigned int ix : outIdx ) {
		if ( ix >= xm.vertexCount ) {
			if ( error ) *error = QStringLiteral( "xatlas: index out of range" );
			return false;
		}
	}
	outCharts = int( atlas->chartCount );
	outFillPct = ( atlas->utilization ) ? ( atlas->utilization[0] * 100.0f ) : 0.0f;
	outTexelWorldSize = ( atlas->texelsPerUnit > 1e-6f ) ? ( 1.0f / atlas->texelsPerUnit ) : 16.0f;
	m.pos.swap( outPos );
	m.uv.swap( outUv );
	if ( hasAo ) m.ao.swap( outAo );
	if ( hasCageNrm ) m.cageNrm.swap( outCageNrm );
	m.idx.swap( outIdx );
	m.nrm.clear();
	splitCreaseVertices( m );
	computeNormalsAndBtn( m );
	return true;
}

// ============================================================================
// 7. Stage 4: 6-Cardinal Planar UV Charts + Small-Chart Merging + Shelf Packer
// ============================================================================
struct VisStats
{
	int occludedCharts = 0;
	float avgVis = 1.0f;
	qint64 elapsedMs = 0;
	int rawCharts = 0;
	int mergedCharts = 0;
	int superMerges = 0;
	int qtreeTiles = 0;
	int qtreeRectTiles = 0;
	float qtreeFillPct = 0.0f;
	int qtreeUpgrades = 0;
	float obbSavedPct = 0.0f;
	int xatlasTiles = 0;
	int xatlasRectTiles = 0;
	int xatlasCharts = 0;
	int xatlasSliced = 0;
	int xatlasUpright = 0;
	int tileCapClamped = 0;
	qint64 xatlasMs = 0;
	bool skylineUsed = false;
	float skylineFillPct = 0.0f;
	float skylineScale = 0.0f;
	int skylineRotTiles = 0;
	int skylineTiles = 0;
};

// Wave 149A: Build Vulkan 1.2 scene ONCE per chunk (GPU BLAS+TLAS on RT cores, else BVH-SSBO fallback).
static HlodVkScene * buildHlodVkScene( const TriBvh & bvh )
{
	if ( !hlodVkAvailable() || bvh.tris.empty() )
		return nullptr;
	const size_t nTris = bvh.tris.size();
	if ( hlodVkHasRt() ) {
		std::vector<float> verts( nTris * 9 );
		std::vector<int32_t> clIds( nTris );
		for ( size_t i = 0; i < nTris; i++ ) {
			const SrcTri & tr = bvh.tris[i];
			float * dst = &verts[i * 9];
			dst[0] = tr.p[0][0]; dst[1] = tr.p[0][1]; dst[2] = tr.p[0][2];
			dst[3] = tr.p[1][0]; dst[4] = tr.p[1][1]; dst[5] = tr.p[1][2];
			dst[6] = tr.p[2][0]; dst[7] = tr.p[2][1]; dst[8] = tr.p[2][2];
			clIds[i] = int32_t( tr.clusterId );
		}
		if ( HlodVkScene * sc = hlodVkCreateScene( verts.data(), clIds.data(), int( nTris ), nullptr, 0, nullptr, 0 ) )
			return sc;
	}
	// Pure Vulkan 1.2 BVH-SSBO fallback
	if ( bvh.nodes.empty() || bvh.order.size() != nTris )
		return nullptr;
	std::vector<HlodVkBvhNode> vkNodes( bvh.nodes.size() );
	for ( size_t i = 0; i < bvh.nodes.size(); i++ ) {
		const BvhNode & n = bvh.nodes[i];
		HlodVkBvhNode & gn = vkNodes[i];
		gn.bmin[0] = n.bmin[0]; gn.bmin[1] = n.bmin[1]; gn.bmin[2] = n.bmin[2];
		gn.bmax[0] = n.bmax[0]; gn.bmax[1] = n.bmax[1]; gn.bmax[2] = n.bmax[2];
		if ( n.count > 0 ) {
			gn.leftOrFirst = int32_t( n.first );
			gn.countOrNegR = int32_t( n.count );
		} else {
			gn.leftOrFirst = int32_t( n.left );
			gn.countOrNegR = -int32_t( n.right );
		}
	}
	std::vector<HlodVkBvhTri> vkTris( nTris );
	for ( size_t i = 0; i < nTris; i++ ) {
		const SrcTri & tr = bvh.tris[size_t( bvh.order[i] )];
		HlodVkBvhTri & gt = vkTris[i];
		gt.p0[0] = tr.p[0][0]; gt.p0[1] = tr.p[0][1]; gt.p0[2] = tr.p[0][2];
		gt.clusterId = int32_t( tr.clusterId );
		const Vector3 e1 = tr.p[1] - tr.p[0];
		const Vector3 e2 = tr.p[2] - tr.p[0];
		gt.e1[0] = e1[0]; gt.e1[1] = e1[1]; gt.e1[2] = e1[2];
		gt.category = int32_t( tr.category );
		gt.e2[0] = e2[0]; gt.e2[1] = e2[1]; gt.e2[2] = e2[2];
		gt.pad = 0;
	}
	return hlodVkCreateScene( nullptr, nullptr, int( nTris ),
		vkNodes.data(), int( vkNodes.size() ), vkTris.data(), int( vkTris.size() ) );
}

static void computeVertexExteriorAo( ShellMesh & m, const TriBvh & srcBvh, float & outAvgAo, qint64 & outMs,
	const std::vector<int> * vertSelfCluster = nullptr,
	HlodVkScene * vkScene = nullptr, bool * outUsedVk = nullptr )
{
	QElapsedTimer tAo;
	tAo.start();
	const size_t nv = m.pos.size();
	m.ao.assign( nv, 1.0f );
	if ( nv == 0 || srcBvh.nodes.empty() || m.nrm.size() != nv ) {
		outAvgAo = 1.0f;
		outMs = tAo.elapsed();
		return;
	}
	if ( vkScene ) {
		std::vector<HlodVkVertIn> vIn( nv );
		for ( size_t v = 0; v < nv; v++ ) {
			HlodVkVertIn & vi = vIn[v];
			vi.p[0] = m.pos[v][0]; vi.p[1] = m.pos[v][1]; vi.p[2] = m.pos[v][2];
			vi.pad0 = 0.0f;
			vi.n[0] = m.nrm[v][0]; vi.n[1] = m.nrm[v][1]; vi.n[2] = m.nrm[v][2];
			vi.onlyClusterId = ( vertSelfCluster && v < vertSelfCluster->size() ) ? int32_t( (*vertSelfCluster)[v] ) : -1;
		}
		if ( hlodVkVertexAo( vkScene, vIn.data(), int( nv ), m.ao.data() ) ) {
			double sum = 0.0;
			for ( size_t v = 0; v < nv; v++ ) sum += double( m.ao[v] );
			outAvgAo = float( sum / double( nv ) );
			outMs = tAo.elapsed();
			if ( outUsedVk ) *outUsedVk = true;
			return;
		}
	}
	// 16 deterministic cosine-weighted Fibonacci hemisphere rays in tangent space
	constexpr int kRays = 16;
	Vector3 hemiDirs[kRays];
	constexpr float kGolden = 2.39996323f; // pi * (3 - sqrt(5))
	for ( int i = 0; i < kRays; i++ ) {
		const float u = ( float( i ) + 0.5f ) / float( kRays );
		const float r = std::sqrt( u );
		const float theta = float( i ) * kGolden;
		const float z = std::sqrt( std::max( 0.0f, 1.0f - u ) );
		hemiDirs[i] = Vector3( r * std::cos( theta ), r * std::sin( theta ), z );
	}
	const unsigned int nThreads = std::max( 1u, std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( nv ) ) );
	std::vector<double> partialSum( nThreads, 0.0 );
	auto worker = [&]( unsigned int tid, size_t v0, size_t v1 ) {
		double sum = 0.0;
		for ( size_t v = v0; v < v1; v++ ) {
			const Vector3 & P = m.pos[v];
			Vector3 N = m.nrm[v];
			if ( N.length() > 1e-6f ) N.normalize();
			else N = Vector3( 0, 0, 1 );
			const Vector3 up = ( std::fabs( N[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
			Vector3 T = Vector3::crossproduct( up, N );
			if ( T.length() > 1e-6f ) T.normalize(); else T = Vector3( 1, 0, 0 );
			Vector3 B = Vector3::crossproduct( N, T );
			const Vector3 origin = P + N * 6.0f;
			const int onlyCl = ( vertSelfCluster && v < vertSelfCluster->size() ) ? (*vertSelfCluster)[v] : -1;
			int hits = 0;
			for ( int r = 0; r < kRays; r++ ) {
				const Vector3 & hd = hemiDirs[r];
				const Vector3 dir = T * hd[0] + B * hd[1] + N * hd[2];
				if ( srcBvh.intersectAnyHit( origin, dir, 2.0f, 160.0f, onlyCl ) )
					hits++;
			}
			const float ao = 0.68f + 0.32f * ( 1.0f - float( hits ) / float( kRays ) );
			m.ao[v] = ao;
			sum += double( ao );
		}
		partialSum[tid] = sum;
	};
	if ( nThreads <= 1 ) {
		worker( 0, 0, nv );
	} else {
		std::vector<std::thread> threads;
		threads.reserve( nThreads );
		const size_t chunk = ( nv + nThreads - 1 ) / nThreads;
		for ( unsigned int t = 0; t < nThreads; t++ ) {
			const size_t v0 = size_t( t ) * chunk;
			const size_t v1 = std::min( nv, v0 + chunk );
			if ( v0 < v1 )
				threads.emplace_back( worker, t, v0, v1 );
		}
		for ( auto & th : threads )
			th.join();
	}
	double totalAo = 0.0;
	for ( double s : partialSum ) totalAo += s;
	outAvgAo = float( totalAo / double( nv ) );
	outMs = tAo.elapsed();
}

static bool unwrapAndPackPlanarCharts( ShellMesh & m, int atlasW, int atlasH,
	int & outCharts, float & outFillPct, float & outTexelWorldSize, QString * error,
	const std::vector<int> * triClusterId = nullptr,
	const std::function<bool( float, float, float & )> * terrainZFn = nullptr,
	VisStats * visStatsOut = nullptr,
	const std::vector<quint8> * activeClusterCats = nullptr,
	float baseVox = 24.0f,
	std::vector<quint64> * ioTriXesp = nullptr,
	std::vector<int> * ioTriSrcCluster = nullptr,
	const std::vector<float> * activeClusterUvBoost = nullptr,
	const std::vector<quint8> * activeClusterHeroProp = nullptr,
	const std::vector<quint8> * activeClusterDirect = nullptr )
{
	const size_t nt = m.idx.size() / 3;
	if ( nt == 0 ) { outCharts = 0; outFillPct = 0.0f; outTexelWorldSize = 16.0f; return true; }
	const bool useClusterFacades = ( triClusterId != nullptr && triClusterId->size() == nt );

	// 6 cardinal projection axes (+/-X, +/-Y, +/-Z) for clean architectural walls & roofs
	static const Vector3 kDirs[6] = {
		{ 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
	};
	std::vector<int> triDir( nt, 0 );
	std::vector<Vector3> triNrm( nt );
	std::vector<float> triArea( nt, 0.0f );
	double totalMeshArea = 0.0;
	for ( size_t t = 0; t < nt; t++ ) {
		const Vector3 & p0 = m.pos[m.idx[t * 3]];
		const Vector3 & p1 = m.pos[m.idx[t * 3 + 1]];
		const Vector3 & p2 = m.pos[m.idx[t * 3 + 2]];
		Vector3 fn = Vector3::crossproduct( p1 - p0, p2 - p0 );
		const float fl = fn.length();
		triArea[t] = 0.5f * fl;
		totalMeshArea += double( triArea[t] );
		if ( fl > 1e-8f ) fn *= ( 1.0f / fl );
		else fn = Vector3( 0, 0, 1 );
		triNrm[t] = fn;
		int best = 0; float bestD = -2.0f;
		for ( int d = 0; d < 6; d++ ) {
			const float dd = Vector3::dotproduct( fn, kDirs[d] );
			if ( dd > bestD ) { bestD = dd; best = d; }
		}
		// Wave 124B: route ONLY true -Z underside bottom-caps (dir == 5) to sharedUnderside.
		// Vertical wall/skirt triangles (dir 0..3) stay in their owning facade chart with Z clamped
		// to terrainZ so exposed foundation skirts seamlessly continue the wall's bottom brick/stone row!
		// Wave 122 Lever A + 151D: non-Arch (Rock/Prop) clusters project all non-underside faces onto
		// 1 seamless +Z top-down chart; for Rock (cat == 1), tighten underside cut to fn[2] < -0.75f
		// so steep boulder/mound flanks stay smoothly welded in the dome chart! Standalone Hero Props
		// (SatelliteDish02, Vertibirds, water towers) keep 5-cardinal faces (remapping -Z -> +Z) so
		// elevated undersides stay in their own conformal xatlas BuildingTile instead of sharedUnderside!
		if ( useClusterFacades && activeClusterCats ) {
			const int cid = (*triClusterId)[t];
			if ( cid >= 0 && size_t( cid ) < activeClusterCats->size() ) {
				const quint8 cat = (*activeClusterCats)[size_t( cid )];
				const bool isHeroProp = ( activeClusterHeroProp && size_t( cid ) < activeClusterHeroProp->size()
					&& (*activeClusterHeroProp)[size_t( cid )] != 0 );
				if ( cat == 1 ) {
					best = ( fn[2] < -0.75f ) ? 5 : 4;
				} else if ( isHeroProp ) {
					if ( best == 5 ) best = 4;
				} else if ( cat != 0 && best != 5 ) {
					best = 4;
				}
			}
		}
		triDir[t] = best;
	}

	struct EdgeRef { quint64 key; int tri; bool operator<( const EdgeRef & o ) const { return key < o.key; } };
	std::vector<EdgeRef> edges;
	edges.reserve( nt * 3 );
	for ( size_t t = 0; t < nt; t++ ) {
		const unsigned int v[3] = { m.idx[t * 3], m.idx[t * 3 + 1], m.idx[t * 3 + 2] };
		for ( int e = 0; e < 3; e++ ) {
			const unsigned int a = std::min( v[e], v[( e + 1 ) % 3] );
			const unsigned int b = std::max( v[e], v[( e + 1 ) % 3] );
			edges.push_back( { ( quint64( a ) << 32 ) | quint64( b ), int( t ) } );
		}
	}
	std::sort( edges.begin(), edges.end() );
	std::vector<int> parent( nt );
	std::iota( parent.begin(), parent.end(), 0 );
	auto findR = [&]( int x ) {
		while ( parent[size_t( x )] != x ) { parent[size_t( x )] = parent[size_t( parent[size_t( x )] )]; x = parent[size_t( x )]; }
		return x;
	};
	std::vector<std::pair<int, int>> triAdj;
	triAdj.reserve( nt * 3 );
	for ( size_t i = 0; i < edges.size(); ) {
		size_t j = i + 1;
		while ( j < edges.size() && edges[j].key == edges[i].key ) j++;
		for ( size_t a = i; a < j; a++ ) {
			for ( size_t b = a + 1; b < j; b++ ) {
				const int t0 = edges[a].tri, t1 = edges[b].tri;
				triAdj.push_back( { t0, t1 } );
				if ( triDir[size_t( t0 )] == triDir[size_t( t1 )] ) {
					const int r0 = findR( t0 ), r1 = findR( t1 );
					if ( r0 != r1 ) parent[size_t( r1 )] = r0;
				}
			}
		}
		i = j;
	}

	// Build initial charts & iteratively merge small charts into best normal-aligned neighbor
	struct Chart {
		std::vector<int> tris;
		Vector3 sumN = Vector3( 0, 0, 0 );
		double area = 0.0;
		bool alive = true;
		int dir = 0;
		int clusterId = 0;
		Vector3 axisU, axisV;
		float uMin = 3.4e38f, vMin = 3.4e38f, uMax = -3.4e38f, vMax = -3.4e38f;
		float wWorld = 1.0f, hWorld = 1.0f;
		float packWeight = 1.0f;
		bool fixedTiny = false;
		bool rot90 = false;
		float cosR = 1.0f, sinR = 0.0f;
		int px = 0, py = 0, pw = 2, ph = 2;
	};
	QHash<int, int> rootToChart;
	std::vector<Chart> rawCharts;
	std::vector<int> triChart( nt, 0 );
	for ( size_t t = 0; t < nt; t++ ) {
		const int r = findR( int( t ) );
		auto it = rootToChart.constFind( r );
		int cid = -1;
		if ( it == rootToChart.constEnd() ) {
			cid = int( rawCharts.size() );
			rootToChart.insert( r, cid );
			Chart nc;
			nc.dir = triDir[t];
			nc.clusterId = useClusterFacades ? (*triClusterId)[t] : 0;
			rawCharts.push_back( std::move( nc ) );
		} else {
			cid = it.value();
		}
		triChart[t] = cid;
		Chart & ch = rawCharts[size_t( cid )];
		ch.tris.push_back( int( t ) );
		ch.sumN += triNrm[t] * triArea[t];
		ch.area += double( triArea[t] );
	}

	// Wave 124B: clamp below-terrain Z of vertical facade verts (dir 0..3) to terrainZ during UV projection
	// so foundation skirts neither stretch facade charts downward nor turn flat grey!
	auto projPos = [&]( const Vector3 & p, int dir ) -> Vector3 {
		if ( dir >= 0 && dir <= 3 && terrainZFn && *terrainZFn ) {
			float tz = 0.0f;
			if ( (*terrainZFn)( p[0], p[1], tz ) && p[2] < tz )
				return Vector3( p[0], p[1], tz );
		}
		return p;
	};

	std::vector<Chart> charts;
	if ( useClusterFacades ) {
		// Wave 89: Per-Cluster 6-Cardinal Orthographic Facade Charts!
		// Group sub-components by (clusterId, dir6) and merge non-overlapping 2D projected bboxes
		// into 1..4 clean orthographic facade layers -> ~50x fewer charts & 6x-10x sharper facades!
		QHash<quint64, std::vector<int>> buckets;
		for ( size_t c = 0; c < rawCharts.size(); c++ ) {
			const quint64 bk = ( quint64( unsigned( rawCharts[c].clusterId ) ) << 3 ) | quint64( rawCharts[c].dir & 7 );
			buckets[bk].push_back( int( c ) );
		}
		charts.reserve( size_t( buckets.size() ) + 1 );
		Chart sharedUnderside;
		sharedUnderside.axisU = Vector3( 1, 0, 0 );
		sharedUnderside.axisV = Vector3( 0, 1, 0 );
		sharedUnderside.dir = 5;
		sharedUnderside.packWeight = 0.0f;
		sharedUnderside.fixedTiny = true;
		for ( auto bit = buckets.constBegin(); bit != buckets.constEnd(); ++bit ) {
			const auto & subIds = bit.value();
			if ( subIds.empty() )
				continue;
			const int dir = rawCharts[size_t( subIds[0] )].dir;
			if ( dir == 5 ) {
				// Wave 119: collapse ALL -Z undersides & buried foundation skirts into ONE shared 8x8px chart!
				for ( int cid : subIds ) {
					const Chart & src = rawCharts[size_t( cid )];
					for ( int t : src.tris ) {
						sharedUnderside.tris.push_back( t );
						for ( int k = 0; k < 3; k++ ) {
							const Vector3 & p = m.pos[m.idx[size_t( t ) * 3 + size_t( k )]];
							sharedUnderside.uMin = std::min( sharedUnderside.uMin, p[0] );
							sharedUnderside.uMax = std::max( sharedUnderside.uMax, p[0] );
							sharedUnderside.vMin = std::min( sharedUnderside.vMin, p[1] );
							sharedUnderside.vMax = std::max( sharedUnderside.vMax, p[1] );
						}
					}
				}
				continue;
			}
			const Vector3 & dirN = kDirs[dir];
			const Vector3 up = ( std::fabs( dirN[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 0, 1, 0 );
			Vector3 axU = Vector3::crossproduct( up, dirN );
			if ( axU.length() > 1e-6f ) axU.normalize(); else axU = Vector3( 1, 0, 0 );
			Vector3 axV = Vector3::crossproduct( dirN, axU );
			axV.normalize();

			struct SubBox { int cid; float u0, u1, v0, v1, area2d; };
			std::vector<SubBox> sboxes;
			sboxes.reserve( subIds.size() );
			for ( int cid : subIds ) {
				float u0 = 3.4e38f, u1 = -3.4e38f, v0 = 3.4e38f, v1 = -3.4e38f;
				for ( int t : rawCharts[size_t( cid )].tris ) {
					for ( int k = 0; k < 3; k++ ) {
						const Vector3 p = projPos( m.pos[m.idx[size_t( t ) * 3 + size_t( k )]], dir );
						const float u = Vector3::dotproduct( p, axU );
						const float v = Vector3::dotproduct( p, axV );
						u0 = std::min( u0, u ); u1 = std::max( u1, u );
						v0 = std::min( v0, v ); v1 = std::max( v1, v );
					}
				}
				sboxes.push_back( { cid, u0, u1, v0, v1, std::max( 0.0f, u1 - u0 ) * std::max( 0.0f, v1 - v0 ) } );
			}
			std::sort( sboxes.begin(), sboxes.end(), []( const SubBox & a, const SubBox & b ) {
				return a.area2d > b.area2d;
			} );

			struct FacadeLayer {
				std::vector<SubBox> placed;
				Chart ch;
			};
			// Wave 122 Lever A: default maxLayers = 1 per (clusterId, dir); allow a 2nd layer only on
			// huge landmarks (area > 8000 * baseVox^2) with >= 35% overlapping sub-box!
			double bucketArea = 0.0;
			for ( const SubBox & sb : sboxes )
				bucketArea += double( sb.area2d );
			const bool isHugeLandmark = ( bucketArea > 8000.0 * double( baseVox ) * double( baseVox ) );
			const size_t maxLayers = isHugeLandmark ? 2 : 1;
			std::vector<FacadeLayer> layers;
			for ( const SubBox & sb : sboxes ) {
				int dstLayer = -1;
				for ( int li = 0; li < int( layers.size() ); li++ ) {
					bool overlap = false;
					for ( const SubBox & ex : layers[size_t( li )].placed ) {
						if ( sb.u0 < ex.u1 - 1e-3f && sb.u1 > ex.u0 + 1e-3f
							&& sb.v0 < ex.v1 - 1e-3f && sb.v1 > ex.v0 + 1e-3f )
						{
							overlap = true;
							break;
						}
					}
					if ( !overlap ) { dstLayer = li; break; }
				}
				if ( dstLayer < 0 ) {
					if ( layers.size() == 1 && !layers[0].placed.empty()
						&& sb.area2d < 0.35f * layers[0].placed[0].area2d )
					{
						dstLayer = 0; // Wave 122: fold <35% overlapping trim/dormers into main facade layer
					} else if ( layers.size() < maxLayers ) {
						dstLayer = int( layers.size() );
						FacadeLayer fl;
						fl.ch.axisU = axU; fl.ch.axisV = axV; fl.ch.dir = dir;
						fl.ch.packWeight = 1.0f;
						layers.push_back( std::move( fl ) );
					} else {
						dstLayer = int( layers.size() ) - 1;
					}
				}
				FacadeLayer & fl = layers[size_t( dstLayer )];
				fl.placed.push_back( sb );
				const Chart & src = rawCharts[size_t( sb.cid )];
				fl.ch.tris.insert( fl.ch.tris.end(), src.tris.begin(), src.tris.end() );
				fl.ch.uMin = std::min( fl.ch.uMin, sb.u0 ); fl.ch.uMax = std::max( fl.ch.uMax, sb.u1 );
				fl.ch.vMin = std::min( fl.ch.vMin, sb.v0 ); fl.ch.vMax = std::max( fl.ch.vMax, sb.v1 );
			}
			for ( FacadeLayer & fl : layers ) {
				if ( fl.ch.tris.empty() ) continue;
				fl.ch.wWorld = std::max( 1.0f, fl.ch.uMax - fl.ch.uMin );
				fl.ch.hWorld = std::max( 1.0f, fl.ch.vMax - fl.ch.vMin );
				charts.push_back( std::move( fl.ch ) );
			}
		}
		if ( !sharedUnderside.tris.empty() ) {
			sharedUnderside.wWorld = std::max( 1.0f, sharedUnderside.uMax - sharedUnderside.uMin );
			sharedUnderside.hWorld = std::max( 1.0f, sharedUnderside.vMax - sharedUnderside.vMin );
			charts.push_back( std::move( sharedUnderside ) );
		}
	} else {
		const double smallAreaThresh = totalMeshArea * 0.004;
		std::vector<int> cParent( rawCharts.size() );
		std::iota( cParent.begin(), cParent.end(), 0 );
		auto findC = [&]( int c ) {
			while ( cParent[size_t( c )] != c ) { cParent[size_t( c )] = cParent[size_t( cParent[size_t( c )] )]; c = cParent[size_t( c )]; }
			return c;
		};
		for ( int iter = 0; iter < 6; iter++ ) {
			std::vector<std::vector<int>> neighbors( rawCharts.size() );
			for ( const auto & e : triAdj ) {
				const int ca = findC( triChart[size_t( e.first )] );
				const int cb = findC( triChart[size_t( e.second )] );
				if ( ca != cb ) {
					neighbors[size_t( ca )].push_back( cb );
					neighbors[size_t( cb )].push_back( ca );
				}
			}
			bool mergedAny = false;
			for ( size_t c = 0; c < rawCharts.size(); c++ ) {
				if ( findC( int( c ) ) != int( c ) || !rawCharts[c].alive )
					continue;
				const size_t nTris = rawCharts[c].tris.size();
				if ( nTris >= 24 && rawCharts[c].area >= smallAreaThresh )
					continue;
				Vector3 nA = rawCharts[c].sumN;
				if ( nA.length() > 1e-8f ) nA.normalize(); else nA = Vector3( 0, 0, 1 );
				// Strict planar merge: dot > 0.65 (<= 49 deg) for normal merges, and NEVER merge across
				// >= 60 deg edges (dot <= 0.50) even for tiny slivers so walls never fold onto roofs!
				const float minDot = ( nTris <= 4 ) ? 0.50f : 0.65f;
				int bestNb = -1;
				float bestDot = minDot;
				for ( int rawNb : neighbors[c] ) {
					const int nb = findC( rawNb );
					if ( nb == int( c ) || !rawCharts[size_t( nb )].alive )
						continue;
					Vector3 nB = rawCharts[size_t( nb )].sumN;
					if ( nB.length() > 1e-8f ) nB.normalize(); else nB = Vector3( 0, 0, 1 );
					const float dd = Vector3::dotproduct( nA, nB );
					if ( dd > bestDot ) {
						bestDot = dd;
						bestNb = nb;
					}
				}
				if ( bestNb >= 0 ) {
					Chart & dst = rawCharts[size_t( bestNb )];
					Chart & src = rawCharts[c];
					dst.tris.insert( dst.tris.end(), src.tris.begin(), src.tris.end() );
					dst.sumN += src.sumN;
					dst.area += src.area;
					src.tris.clear();
					src.alive = false;
					cParent[c] = bestNb;
					mergedAny = true;
				}
			}
			if ( !mergedAny )
				break;
		}

		charts.reserve( rawCharts.size() );
		for ( Chart & ch : rawCharts ) {
			if ( !ch.alive || ch.tris.empty() )
				continue;
			Vector3 avgN = ch.sumN;
			if ( avgN.length() > 1e-8f ) avgN.normalize();
			else avgN = Vector3( 0, 0, 1 );
			const Vector3 up = ( std::fabs( avgN[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 0, 1, 0 );
			ch.axisU = Vector3::crossproduct( up, avgN );
			if ( ch.axisU.length() > 1e-6f ) ch.axisU.normalize(); else ch.axisU = Vector3( 1, 0, 0 );
			ch.axisV = Vector3::crossproduct( avgN, ch.axisU );
			ch.axisV.normalize();
			for ( int t : ch.tris ) {
				for ( int k = 0; k < 3; k++ ) {
					const Vector3 & p = m.pos[m.idx[size_t( t ) * 3 + size_t( k )]];
					const float u = Vector3::dotproduct( p, ch.axisU );
					const float v = Vector3::dotproduct( p, ch.axisV );
					ch.uMin = std::min( ch.uMin, u ); ch.uMax = std::max( ch.uMax, u );
					ch.vMin = std::min( ch.vMin, v ); ch.vMax = std::max( ch.vMax, v );
				}
			}
			ch.wWorld = std::max( 1.0f, ch.uMax - ch.uMin );
			ch.hWorld = std::max( 1.0f, ch.vMax - ch.vMin );
			charts.push_back( std::move( ch ) );
		}
	}

	// Wave 120: Hemisphere Ray-Visibility Scoring + Visibility-Weighted UV Texel Allocation!
	// Build a fast BVH over the post-QEM outer shell and fire 16 Fibonacci hemisphere rays from up to
	// 6 representative triangle centroids per chart: occluded non-roof charts collapse to 8x8px, and
	// visible landmarks get 1.5x-2.5x more brick/window texels than tight alleys!
	if ( useClusterFacades && !charts.empty() ) {
		QElapsedTimer tVis;
		tVis.start();
		TriBvh shellBvh;
		shellBvh.tris.reserve( nt );
		for ( size_t t = 0; t < nt; t++ ) {
			SrcTri st;
			st.p[0] = m.pos[m.idx[t * 3]];
			st.p[1] = m.pos[m.idx[t * 3 + 1]];
			st.p[2] = m.pos[m.idx[t * 3 + 2]];
			for ( int k = 0; k < 3; k++ ) {
				st.bmin[k] = std::min( st.p[0][k], std::min( st.p[1][k], st.p[2][k] ) );
				st.bmax[k] = std::max( st.p[0][k], std::max( st.p[1][k], st.p[2][k] ) );
				st.centroid[k] = ( st.p[0][k] + st.p[1][k] + st.p[2][k] ) * ( 1.0f / 3.0f );
			}
			shellBvh.tris.push_back( st );
		}
		shellBvh.build();

		constexpr int kVisRays = 16;
		Vector3 visHemi[kVisRays];
		constexpr float kGolden = 2.39996323f;
		for ( int i = 0; i < kVisRays; i++ ) {
			const float z = 0.15f + 0.85f * ( float( i ) + 0.5f ) / float( kVisRays );
			const float r = std::sqrt( std::max( 0.0f, 1.0f - z * z ) );
			const float theta = float( i ) * kGolden;
			visHemi[i] = Vector3( r * std::cos( theta ), r * std::sin( theta ), z );
		}

		const size_t nCharts = charts.size();
		const unsigned int nThreads = std::max( 1u, std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( nCharts ) ) );
		std::vector<double> sumVis( nThreads, 0.0 );
		std::vector<int> cntVis( nThreads, 0 ), occVis( nThreads, 0 );
		auto visWorker = [&]( unsigned int tid, size_t c0, size_t c1 ) {
			double sv = 0.0;
			int cv = 0, oc = 0;
			for ( size_t ci = c0; ci < c1; ci++ ) {
				Chart & ch = charts[ci];
				if ( ch.fixedTiny || ch.tris.empty() )
					continue;
				const size_t nct = ch.tris.size();
				const size_t maxProbes = std::min<size_t>( 6, nct );
				int openRays = 0, totalRays = 0;
				for ( size_t pIdx = 0; pIdx < maxProbes; pIdx++ ) {
					const int ti = ch.tris[( pIdx * nct ) / maxProbes];
					const SrcTri & st = shellBvh.tris[size_t( ti )];
					const Vector3 & fn = triNrm[size_t( ti )];
					// Wave 151D: cast visibility hemisphere around the probe's actual face normal fn from +2u
					// (not cardinal dirN from +8u) so concave dishes/alcoves aren't falsely marked 100% occluded!
					const Vector3 upRef = ( std::fabs( fn[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
					Vector3 fU = Vector3::crossproduct( upRef, fn );
					const float fUl = fU.length();
					if ( fUl > 1e-6f ) fU *= ( 1.0f / fUl );
					else fU = Vector3( 1, 0, 0 );
					const Vector3 fV = Vector3::crossproduct( fn, fU );
					const Vector3 o = st.centroid + fn * 2.0f;
					for ( int r = 0; r < kVisRays; r++ ) {
						const Vector3 & hd = visHemi[r];
						const Vector3 d = fU * hd[0] + fV * hd[1] + fn * hd[2];
						totalRays++;
						if ( !shellBvh.intersectAnyHit( o, d, 1.0f, 8192.0f ) )
							openRays++;
					}
				}
				const float visScore = ( totalRays > 0 ) ? ( float( openRays ) / float( totalRays ) ) : 1.0f;
				sv += double( visScore );
				cv++;
				// Wave 151D + 158: steeper visibility allocation + facade boost (1.25x) + skirt/underside down-weight (0.30x)
				const bool canCollapseTiny = ( ch.tris.size() < 8 && ( ch.wWorld * ch.hWorld ) <= 0.0f );
				if ( visScore <= 0.0f && ch.dir != 4 && canCollapseTiny ) {
					ch.fixedTiny = true;
					ch.packWeight = 0.0f;
					oc++;
				} else if ( visScore <= 0.0f && ch.dir != 4 ) {
					ch.packWeight = 0.15f;
					oc++;
				} else {
					float pw = 0.18f + 0.82f * std::pow( qBound( 0.0f, visScore, 1.0f ), 0.75f );
					if ( ch.dir >= 0 && ch.dir <= 3 && visScore > 0.15f )
						pw *= 1.25f;
					ch.packWeight = pw;
				}
				if ( !ch.fixedTiny ) {
					if ( ch.dir == 5 ) {
						ch.packWeight *= 0.30f;
					} else if ( terrainZFn && *terrainZFn && !ch.tris.empty() ) {
						const int nChk = std::min<int>( 8, int( ch.tris.size() ) );
						int skirtHits = 0;
						for ( int si = 0; si < nChk; si++ ) {
							const int sti = ch.tris[( si * int( ch.tris.size() ) ) / nChk];
							const Vector3 & sc = shellBvh.tris[size_t( sti )].centroid;
							float stz = 0.0f;
							if ( (*terrainZFn)( sc[0], sc[1], stz ) && sc[2] < stz + 16.0f )
								skirtHits++;
						}
						if ( skirtHits * 5 >= nChk * 3 )
							ch.packWeight *= 0.30f;
					}
				}
			}
			sumVis[tid] = sv;
			cntVis[tid] = cv;
			occVis[tid] = oc;
		};
		if ( nThreads <= 1 ) {
			visWorker( 0, 0, nCharts );
		} else {
			std::vector<std::thread> threads;
			threads.reserve( nThreads );
			const size_t chunk = ( nCharts + nThreads - 1 ) / nThreads;
			for ( unsigned int t = 0; t < nThreads; t++ ) {
				const size_t c0 = size_t( t ) * chunk;
				const size_t c1 = std::min( nCharts, c0 + chunk );
				if ( c0 < c1 )
					threads.emplace_back( visWorker, t, c0, c1 );
			}
			for ( auto & th : threads )
				th.join();
		}
		if ( visStatsOut ) {
			double sv = 0.0;
			int cv = 0, oc = 0;
			for ( unsigned int t = 0; t < nThreads; t++ ) { sv += sumVis[t]; cv += cntVis[t]; oc += occVis[t]; }
			visStatsOut->occludedCharts = oc;
			visStatsOut->avgVis = ( cv > 0 ) ? float( sv / double( cv ) ) : 1.0f;
			visStatsOut->elapsedMs = tVis.elapsed();
		}

		// Wave 124C + 148: Give Arch buildings 2.36x UV area priority over single Rock/Prop charts,
		// while rewarding Wave 148 shared-UV prototypes (serving N >= 2 instances!) with crisp boosted UV weight!
		if ( activeClusterCats && triClusterId ) {
			for ( Chart & ch : charts ) {
				if ( ch.fixedTiny || ch.tris.empty() )
					continue;
				const int cid = (*triClusterId)[size_t( ch.tris[0] )];
				if ( cid >= 0 && size_t( cid ) < activeClusterCats->size()
					&& (*activeClusterCats)[size_t( cid )] != 0 )
				{
					const bool isHeroProp = ( activeClusterHeroProp && size_t( cid ) < activeClusterHeroProp->size()
						&& (*activeClusterHeroProp)[size_t( cid )] != 0 );
					const float boost = ( activeClusterUvBoost && size_t( cid ) < activeClusterUvBoost->size() )
						? (*activeClusterUvBoost)[size_t( cid )] : 1.0f;
					if ( boost > 1.001f )
						ch.packWeight *= std::min( 1.50f, 0.72f * boost );
					else if ( !isHeroProp )
						ch.packWeight *= 0.65f;
				}
			}
		}

		// Wave 122 Lever B: Greedy Tight-BBox Same-Direction Super-Chart Merging (non-Po2 shelf-pack fallback only;
		// Wave 125 Po2 Quadtree packing keeps all 1..5 faces of each building together in its own Po2 tile!).
		const bool usePo2Qtree = ( atlasW >= 64 && atlasH >= 64 && atlasW >= atlasH
			&& ( atlasW & ( atlasW - 1 ) ) == 0 && ( atlasH & ( atlasH - 1 ) ) == 0 && triClusterId != nullptr );
		const int rawChartCount = int( charts.size() );
		int superMerges = 0;
		if ( !usePo2Qtree ) {
		std::vector<int> dirBuckets[5];
		for ( size_t ci = 0; ci < charts.size(); ci++ ) {
			const Chart & ch = charts[ci];
			if ( ch.alive && !ch.fixedTiny && ch.dir >= 0 && ch.dir < 5 && !ch.tris.empty() )
				dirBuckets[ch.dir].push_back( int( ci ) );
		}
		constexpr float kMaxSuperSpan = 12288.0f; // <= 3 cells so super-charts stay packable
		for ( int d = 0; d < 5; d++ ) {
			auto & ids = dirBuckets[d];
			std::sort( ids.begin(), ids.end(), [&]( int a, int b ) {
				return ( charts[size_t( a )].wWorld * charts[size_t( a )].hWorld )
					> ( charts[size_t( b )].wWorld * charts[size_t( b )].hWorld );
			} );
			for ( int pass = 0; pass < 3; pass++ ) {
				bool anyPass = false;
				for ( size_t i = 0; i < ids.size(); i++ ) {
					Chart & a = charts[size_t( ids[i] )];
					if ( !a.alive ) continue;
					for ( size_t j = i + 1; j < ids.size(); j++ ) {
						Chart & b = charts[size_t( ids[j] )];
						if ( !b.alive ) continue;
						const float pwLo = std::min( a.packWeight, b.packWeight );
						const float pwHi = std::max( a.packWeight, b.packWeight );
						if ( pwHi > pwLo * 1.25f + 1e-4f )
							continue;
						// Strict 2D disjointness -> zero UV overlap guaranteed!
						const bool disjoint = ( a.uMax <= b.uMin - 1e-3f ) || ( b.uMax <= a.uMin - 1e-3f )
							|| ( a.vMax <= b.vMin - 1e-3f ) || ( b.vMax <= a.vMin - 1e-3f );
						if ( !disjoint )
							continue;
						const float u0 = std::min( a.uMin, b.uMin ), u1 = std::max( a.uMax, b.uMax );
						const float v0 = std::min( a.vMin, b.vMin ), v1 = std::max( a.vMax, b.vMax );
						const float mw = u1 - u0, mh = v1 - v0;
						if ( mw > kMaxSuperSpan || mh > kMaxSuperSpan )
							continue;
						const float mergedArea = mw * mh;
						const float sumArea = a.wWorld * a.hWorld + b.wWorld * b.hWorld;
						if ( mergedArea <= 1.25f * sumArea ) {
							a.tris.insert( a.tris.end(), b.tris.begin(), b.tris.end() );
							a.uMin = u0; a.uMax = u1; a.vMin = v0; a.vMax = v1;
							a.wWorld = std::max( 1.0f, mw );
							a.hWorld = std::max( 1.0f, mh );
							a.packWeight = pwHi;
							b.tris.clear();
							b.alive = false;
							superMerges++;
							anyPass = true;
						}
					}
				}
				if ( !anyPass )
					break;
			}
		}
		if ( superMerges > 0 ) {
			std::vector<Chart> compacted;
			compacted.reserve( charts.size() - size_t( superMerges ) );
			for ( Chart & ch : charts ) {
				if ( ch.alive && !ch.tris.empty() )
					compacted.push_back( std::move( ch ) );
			}
			charts.swap( compacted );
		}
		}
		if ( visStatsOut ) {
			visStatsOut->rawCharts = rawChartCount;
			visStatsOut->mergedCharts = int( charts.size() );
			visStatsOut->superMerges = superMerges;
		}
	}

	// Wave 125C: Minimum-Area 2D OBB Chart Rotation (18 angles: 0..85 deg in 5-deg steps).
	// Collapses diagonal bridges, curved overpasses, and 45-deg rotated buildings/roofs from 80%-empty
	// axis-aligned boxes into razor-tight strips (vertical walls dir 0..3 only rotate if saving >= 20% area!).
	{
		float cosT[18], sinT[18];
		for ( int k = 0; k < 18; k++ ) {
			const float ang = float( k ) * ( 3.14159265359f / 36.0f );
			cosT[k] = std::cos( ang );
			sinT[k] = std::sin( ang );
		}
		std::vector<std::pair<float, float>> pts;
		double sumBefore = 0.0, sumAfter = 0.0;
		for ( Chart & ch : charts ) {
			if ( ch.fixedTiny || ch.tris.empty() )
				continue;
			pts.clear();
			pts.reserve( ch.tris.size() * 3 );
			for ( int t : ch.tris ) {
				for ( int c = 0; c < 3; c++ ) {
					const Vector3 pp = projPos( m.pos[m.idx[size_t( t ) * 3 + size_t( c )]], ch.dir );
					pts.emplace_back( Vector3::dotproduct( pp, ch.axisU ), Vector3::dotproduct( pp, ch.axisV ) );
				}
			}
			float u0Min = 3.4e38f, u0Max = -3.4e38f, v0Min = 3.4e38f, v0Max = -3.4e38f;
			for ( const auto & pt : pts ) {
				u0Min = std::min( u0Min, pt.first );  u0Max = std::max( u0Max, pt.first );
				v0Min = std::min( v0Min, pt.second ); v0Max = std::max( v0Max, pt.second );
			}
			const double area0 = double( std::max( 1.0f, u0Max - u0Min ) ) * double( std::max( 1.0f, v0Max - v0Min ) );
			double bestArea = area0;
			int bestK = 0;
			float bUMin = u0Min, bUMax = u0Max, bVMin = v0Min, bVMax = v0Max;
			for ( int k = 1; k < 18; k++ ) {
				const float c = cosT[k], s = sinT[k];
				float rUMin = 3.4e38f, rUMax = -3.4e38f, rVMin = 3.4e38f, rVMax = -3.4e38f;
				for ( const auto & pt : pts ) {
					const float ru = pt.first * c - pt.second * s;
					const float rv = pt.first * s + pt.second * c;
					rUMin = std::min( rUMin, ru ); rUMax = std::max( rUMax, ru );
					rVMin = std::min( rVMin, rv ); rVMax = std::max( rVMax, rv );
				}
				const double aK = double( std::max( 1.0f, rUMax - rUMin ) ) * double( std::max( 1.0f, rVMax - rVMin ) );
				if ( aK < bestArea ) {
					bestArea = aK;
					bestK = k;
					bUMin = rUMin; bUMax = rUMax; bVMin = rVMin; bVMax = rVMax;
				}
			}
			const double minKeepRatio = ( ch.dir >= 0 && ch.dir <= 3 ) ? 0.80 : 0.98;
			sumBefore += area0;
			if ( bestK > 0 && bestArea < area0 * minKeepRatio ) {
				ch.cosR = cosT[bestK];
				ch.sinR = sinT[bestK];
				ch.uMin = bUMin; ch.uMax = bUMax;
				ch.vMin = bVMin; ch.vMax = bVMax;
				ch.wWorld = std::max( 1.0f, bUMax - bUMin );
				ch.hWorld = std::max( 1.0f, bVMax - bVMin );
				sumAfter += bestArea;
			} else {
				ch.cosR = 1.0f; ch.sinR = 0.0f;
				ch.uMin = u0Min; ch.uMax = u0Max;
				ch.vMin = v0Min; ch.vMax = v0Max;
				ch.wWorld = std::max( 1.0f, u0Max - u0Min );
				ch.hWorld = std::max( 1.0f, v0Max - v0Min );
				sumAfter += area0;
			}
		}
		if ( visStatsOut && sumBefore > 1.0 )
			visStatsOut->obbSavedPct = float( std::max( 0.0, ( 1.0 - sumAfter / sumBefore ) * 100.0 ) );
	}

	std::vector<int> order( charts.size() );
	std::iota( order.begin(), order.end(), 0 );
	std::sort( order.begin(), order.end(), [&]( int a, int b ) {
		return charts[size_t( a )].hWorld * charts[size_t( a )].packWeight
			> charts[size_t( b )].hWorld * charts[size_t( b )].packWeight;
	} );

	double totalWorldArea = 0.0;
	for ( const Chart & ch : charts ) {
		if ( !ch.fixedTiny )
			totalWorldArea += double( ch.wWorld * ch.packWeight ) * double( ch.hWorld * ch.packWeight );
	}

	bool packed = false;
	float finalScale = 0.05f;

	// Wave 127 + 160A: Per-tile parallel xatlas conformal silhouette results (packed inside 4px-aligned Skyline tiles!)
	struct TileXatlasResult {
		bool ok = false;
		int chartCount = 0;
		quint64 xespKey = 0;
		int srcCluster = -1;
		quint8 cat = 0;
		double usedPix = 0.0;
		float xaW = 1.0f;
		float xaH = 1.0f;
		float xaUtil = 0.75f;
		std::vector<unsigned int> srcVert;
		std::vector<Vector2> uv;
		std::vector<unsigned int> idx;
	};
	std::vector<TileXatlasResult> tileXa;
	std::vector<quint8> chartHandledByXa( charts.size(), 0 );
	int xaTileCount = 0, xaChartCount = 0, xaSliced = 0;
	qint64 xaMs = 0;

	// Wave 160A: 4px-Aligned Skyline Bottom-Left + Waste-Map Atlas Packer with 90-deg Rotation,
	// Two-Pass xatlas Aspect-Matched Repack & Micro-Chart Aggregation!
	// Uses unorm16 .lodh UVs (0.03px precision on 4096) to drop Po2 tile rounding while keeping strict
	// 4x4 BC7/BC1 block alignment on every tile origin and size (zero cross-tile block bleed!).
	const bool atlasAligned4 = ( atlasW >= 64 && atlasH >= 64 && ( atlasW & 3 ) == 0 && ( atlasH & 3 ) == 0 );
	if ( useClusterFacades && triClusterId && atlasAligned4 && !charts.empty() ) {
		struct BuildingTile {
			std::vector<int> chartIds;
			double needArea = 1.0;
			double worldArea = 1.0;
			double surfArea = 0.0; // Wave 133: true 3D triangle surface area (prevents thin strips grabbing huge tiles!)
			double natAspect = 1.0; // Wave 160A: natural W/H aspect ratio (refined to exact xatlas aspect in Pass 2!)
			bool isArch = true;
			bool isHeroProp = false;
			bool isDirect = false;
			quint8 cat = 0;
			bool fixedTiny = false;
			int tileW = 16, tileH = 16;
			int tx = 0, ty = 0;
		};
		QHash<int, int> cidToTile;
		std::vector<BuildingTile> tiles;
		std::vector<int> clutterCharts;
		double totalChunkSurfArea = 0.0;
		tiles.reserve( charts.size() );
		for ( size_t ci = 0; ci < charts.size(); ci++ ) {
			const Chart & ch = charts[ci];
			if ( ch.tris.empty() )
				continue;
			if ( ch.fixedTiny ) {
				BuildingTile bt;
				bt.chartIds.push_back( int( ci ) );
				bt.fixedTiny = true;
				bt.isArch = false;
				bt.tileW = 16; bt.tileH = 16;
				tiles.push_back( std::move( bt ) );
				continue;
			}
			const int cid = (*triClusterId)[size_t( ch.tris[0] )];
			const bool isSharedProtoTile = ( activeClusterUvBoost && cid >= 0
				&& size_t( cid ) < activeClusterUvBoost->size()
				&& (*activeClusterUvBoost)[size_t( cid )] > 1.001f );
			const bool isHeroPropTile = ( activeClusterHeroProp && cid >= 0
				&& size_t( cid ) < activeClusterHeroProp->size()
				&& (*activeClusterHeroProp)[size_t( cid )] != 0 );
			const bool isDirectTile = ( activeClusterDirect && cid >= 0
				&& size_t( cid ) < activeClusterDirect->size()
				&& (*activeClusterDirect)[size_t( cid )] != 0 );
			const quint8 tileCat = ( activeClusterCats && cid >= 0 && size_t( cid ) < activeClusterCats->size() )
				? (*activeClusterCats)[size_t( cid )] : 0;
			const bool isArch = ( tileCat == 0 ) || isSharedProtoTile || isHeroPropTile;
			const double wa = double( ch.wWorld ) * double( ch.hWorld );
			double sa = 0.0;
			for ( int t : ch.tris )
				sa += double( triArea[size_t( t )] );
			totalChunkSurfArea += sa;
			// Wave 133: Size Arch xatlas tiles from true 3D surface area (capped by bbox) so a thin diagonal
			// strip with a huge 2D AABB never inflates its demand into a 512x512 mostly-empty tile!
			const double effArea = isArch ? std::max( 1.0, std::min( wa, sa * 1.25 ) ) : wa;
			const double na = effArea * double( ch.packWeight ) * double( ch.packWeight ) / 0.88;
			if ( !isArch ) {
				// Group all Rock/Prop charts into shared Po2 Clutter Buckets (packed tightly via MaxRects!)
				clutterCharts.push_back( int( ci ) );
				continue;
			}
			auto it = cidToTile.constFind( cid );
			int tid = -1;
			if ( it == cidToTile.constEnd() ) {
				tid = int( tiles.size() );
				cidToTile.insert( cid, tid );
				BuildingTile bt;
				bt.isArch = true;
				bt.isHeroProp = isHeroPropTile;
				bt.isDirect = isDirectTile;
				bt.cat = tileCat;
				bt.needArea = 0.0;
				bt.worldArea = 0.0;
				bt.surfArea = 0.0;
				tiles.push_back( std::move( bt ) );
			} else {
				tid = it.value();
			}
			BuildingTile & bt = tiles[size_t( tid )];
			bt.chartIds.push_back( int( ci ) );
			bt.worldArea += wa;
			bt.surfArea += sa;
			bt.needArea += na;
		}
		// Split non-Arch clutter charts into 1..4 balanced Po2 Clutter Buckets (sorted descending by area)
		if ( !clutterCharts.empty() ) {
			std::sort( clutterCharts.begin(), clutterCharts.end(), [&]( int a, int b ) {
				return ( charts[size_t( a )].wWorld * charts[size_t( a )].hWorld )
					> ( charts[size_t( b )].wWorld * charts[size_t( b )].hWorld );
			} );
			const int nBuckets = qBound( 1, int( ( clutterCharts.size() + 47 ) / 48 ), 4 );
			std::vector<BuildingTile> cBuckets( static_cast<size_t>( nBuckets ) );
			for ( auto & cb : cBuckets ) { cb.isArch = false; cb.needArea = 0.0; cb.worldArea = 0.0; cb.surfArea = 0.0; }
			for ( int ci : clutterCharts ) {
				int bestB = 0;
				for ( int b = 1; b < nBuckets; b++ )
					if ( cBuckets[size_t( b )].needArea < cBuckets[size_t( bestB )].needArea ) bestB = b;
				const Chart & ch = charts[size_t( ci )];
				const double wa = double( ch.wWorld ) * double( ch.hWorld );
				double sa = 0.0;
				for ( int t : ch.tris )
					sa += double( triArea[size_t( t )] );
				cBuckets[size_t( bestB )].chartIds.push_back( ci );
				cBuckets[size_t( bestB )].worldArea += wa;
				cBuckets[size_t( bestB )].surfArea += sa;
				cBuckets[size_t( bestB )].needArea += wa * double( ch.packWeight ) * double( ch.packWeight ) / 0.88;
			}
			for ( auto & cb : cBuckets )
				if ( !cb.chartIds.empty() )
					tiles.push_back( std::move( cb ) );
		}

		// Wave 160A: Precompute smooth natural aspect ratio per tile (clamped to [0.5, 2.0] for multi-chart tiles,
		// [0.35, 3.0] for single-chart strips); xatlas tiles are further refined to exact (xaW/xaH) in Pass 2!
		for ( BuildingTile & bt : tiles ) {
			if ( bt.fixedTiny ) {
				bt.natAspect = 1.0;
				continue;
			}
			if ( bt.chartIds.size() == 1 ) {
				const Chart & ch = charts[size_t( bt.chartIds[0] )];
				const double cw = std::max( 1.0, double( ch.wWorld ) );
				const double chh = std::max( 1.0, double( ch.hWorld ) );
				bt.natAspect = qBound( 0.35, cw / chh, 3.0 );
			} else {
				double sumW = 0.0, sumH = 0.0;
				for ( int cid : bt.chartIds ) {
					sumW += double( charts[size_t( cid )].wWorld );
					sumH += double( charts[size_t( cid )].hWorld );
				}
				bt.natAspect = ( sumW > 1e-3 && sumH > 1e-3 ) ? qBound( 0.5, sumW / sumH, 2.0 ) : 1.0;
			}
		}

		const quint64 atlasArea = quint64( atlasW ) * quint64( atlasH );
		const int minTile = ( tiles.size() > 384 || quint64( tiles.size() ) * 256ULL > atlasArea / 2 ) ? 8 : 16;
		const int maxTileCap = ( atlasW >= 4096 ) ? 1024 : 512;
		const int maxTile = std::max( minTile, std::min( maxTileCap, ( std::min( atlasW, atlasH ) / 2 ) & ~3 ) );
		if ( !tiles.empty() && quint64( tiles.size() ) * quint64( minTile ) * quint64( minTile ) <= atlasArea ) {
			auto align4 = []( int v, int lo, int hi ) -> int {
				return qBound( lo, ( ( v + 3 ) & ~3 ), hi );
			};
			auto maxAllowedTileArea = [&]( const BuildingTile & bt ) -> quint64 {
				if ( bt.fixedTiny || totalChunkSurfArea <= 1.0 )
					return quint64( maxTile ) * quint64( maxTile );
				const double surfFrac = bt.surfArea / totalChunkSurfArea;
				return std::max<quint64>( quint64( minTile ) * quint64( minTile ),
					quint64( std::ceil( surfFrac * double( atlasArea ) * 2.5 ) ) );
			};
			auto sizeTile4px = [&]( const BuildingTile & bt, double scale, int & outW, int & outH, bool * outClamped = nullptr ) {
				if ( bt.fixedTiny ) {
					outW = minTile; outH = minTile;
					if ( outClamped ) *outClamped = false;
					return;
				}
				const double rawArea = std::max( 1.0, bt.needArea ) * scale * scale;
				const double capA = double( maxAllowedTileArea( bt ) );
				const bool clamped = ( rawArea > capA );
				if ( outClamped ) *outClamped = clamped;
				const double useArea = clamped ? capA : rawArea;
				const double asp = qBound( 0.25, bt.natAspect, 4.0 );
				const double idealW = std::sqrt( useArea * asp );
				const double idealH = std::sqrt( useArea / asp );
				outW = align4( int( std::round( idealW ) ), minTile, maxTile );
				outH = align4( int( std::round( idealH ) ), minTile, maxTile );
			};

			// 4px-Aligned Skyline Bottom-Left + Waste-Map Packer with automatic 90-deg tile rotation.
			struct SkyNode { int x, y, w; };
			struct SkyRect { int x, y, w, h; };
			std::vector<int> candW( tiles.size(), minTile ), candH( tiles.size(), minTile );
			std::vector<int> placeX( tiles.size(), 0 ), placeY( tiles.size(), 0 );
			std::vector<int> placeW( tiles.size(), minTile ), placeH( tiles.size(), minTile );
			std::vector<int> tOrder( tiles.size() );
			std::vector<SkyNode> sky;
			std::vector<SkyRect> waste;
			sky.reserve( 128 );
			waste.reserve( 256 );

			auto tryPackSkyline = [&]( double scale, bool commit, quint64 & outUsedArea, int & outRotCount, int & outClampedCnt ) -> bool {
				quint64 sumCandArea = 0;
				int clampedCnt = 0;
				for ( size_t ti = 0; ti < tiles.size(); ti++ ) {
					bool cl = false;
					sizeTile4px( tiles[ti], scale, candW[ti], candH[ti], &cl );
					if ( cl ) clampedCnt++;
					sumCandArea += quint64( candW[ti] ) * quint64( candH[ti] );
				}
				if ( sumCandArea > atlasArea )
					return false;

				std::iota( tOrder.begin(), tOrder.end(), 0 );
				std::sort( tOrder.begin(), tOrder.end(), [&]( int a, int b ) {
					const int bigA = std::max( candW[size_t( a )], candH[size_t( a )] );
					const int bigB = std::max( candW[size_t( b )], candH[size_t( b )] );
					if ( bigA != bigB ) return bigA > bigB;
					const int areaA = candW[size_t( a )] * candH[size_t( a )];
					const int areaB = candW[size_t( b )] * candH[size_t( b )];
					if ( areaA != areaB ) return areaA > areaB;
					return tiles[size_t( a )].needArea > tiles[size_t( b )].needArea;
				} );

				sky.clear();
				sky.push_back( { 0, 0, atlasW } );
				waste.clear();
				int rotCount = 0;

				auto skyFitsAt = [&]( size_t idx, int pw, int ph, int & outY, int & outWaste ) -> bool {
					const int x = sky[idx].x;
					if ( x + pw > atlasW )
						return false;
					int wLeft = pw;
					int y = sky[idx].y;
					size_t i = idx;
					while ( wLeft > 0 ) {
						if ( i >= sky.size() )
							return false;
						if ( sky[i].y > y ) y = sky[i].y;
						if ( y + ph > atlasH )
							return false;
						wLeft -= sky[i].w;
						i++;
					}
					int wRem = pw;
					int wArea = 0;
					size_t k = idx;
					while ( wRem > 0 && k < sky.size() ) {
						const int segW = std::min( wRem, sky[k].w );
						wArea += segW * ( y - sky[k].y );
						wRem -= segW;
						k++;
					}
					outY = y;
					outWaste = wArea;
					return true;
				};

				for ( int ti : tOrder ) {
					const int rw = candW[size_t( ti )];
					const int rh = candH[size_t( ti )];

					// 1. Check Waste-Map free pockets (Best-Short-Side-Fit with 90-deg rotation)
					int bestWi = -1;
					int bestShort = 1 << 30, bestLong = 1 << 30;
					int wPw = rw, wPh = rh;
					bool wRot = false;
					for ( size_t wi = 0; wi < waste.size(); wi++ ) {
						const SkyRect & fr = waste[wi];
						if ( rw <= fr.w && rh <= fr.h ) {
							const int ls = std::min( fr.w - rw, fr.h - rh );
							const int ll = std::max( fr.w - rw, fr.h - rh );
							if ( ls < bestShort || ( ls == bestShort && ll < bestLong ) ) {
								bestShort = ls; bestLong = ll; bestWi = int( wi );
								wPw = rw; wPh = rh; wRot = false;
							}
						}
						if ( rw != rh && rh <= fr.w && rw <= fr.h ) {
							const int ls = std::min( fr.w - rh, fr.h - rw );
							const int ll = std::max( fr.w - rh, fr.h - rw );
							if ( ls < bestShort || ( ls == bestShort && ll < bestLong ) ) {
								bestShort = ls; bestLong = ll; bestWi = int( wi );
								wPw = rh; wPh = rw; wRot = true;
							}
						}
					}
					if ( bestWi >= 0 ) {
						const SkyRect fr = waste[size_t( bestWi )];
						waste[size_t( bestWi )] = waste.back();
						waste.pop_back();
						placeX[size_t( ti )] = fr.x;
						placeY[size_t( ti )] = fr.y;
						placeW[size_t( ti )] = wPw;
						placeH[size_t( ti )] = wPh;
						if ( wRot ) rotCount++;
						const int remW = fr.w - wPw;
						const int remH = fr.h - wPh;
						if ( remW >= minTile && remH >= minTile ) {
							if ( remW < remH ) {
								waste.push_back( { fr.x + wPw, fr.y, remW, wPh } );
								waste.push_back( { fr.x, fr.y + wPh, fr.w, remH } );
							} else {
								waste.push_back( { fr.x, fr.y + wPh, wPw, remH } );
								waste.push_back( { fr.x + wPw, fr.y, remW, fr.h } );
							}
						} else if ( remW >= minTile ) {
							waste.push_back( { fr.x + wPw, fr.y, remW, fr.h } );
						} else if ( remH >= minTile ) {
							waste.push_back( { fr.x, fr.y + wPh, fr.w, remH } );
						}
						continue;
					}

					// 2. Skyline Bottom-Left placement (min top-edge y+h, tie-break min waste, min y; 90-deg rotation)
					int bestIdx = -1;
					int bestTop = 1 << 30, bestWaste = 1 << 30, bestY = 1 << 30;
					int bestW = rw, bestH = rh;
					bool bestRot = false;
					for ( size_t i = 0; i < sky.size(); i++ ) {
						int y = 0, wA = 0;
						if ( skyFitsAt( i, rw, rh, y, wA ) ) {
							const int top = y + rh;
							if ( top < bestTop || ( top == bestTop && ( wA < bestWaste || ( wA == bestWaste && y < bestY ) ) ) ) {
								bestIdx = int( i ); bestTop = top; bestWaste = wA; bestY = y;
								bestW = rw; bestH = rh; bestRot = false;
							}
						}
						if ( rw != rh && skyFitsAt( i, rh, rw, y, wA ) ) {
							const int top = y + rw;
							if ( top < bestTop || ( top == bestTop && ( wA < bestWaste || ( wA == bestWaste && y < bestY ) ) ) ) {
								bestIdx = int( i ); bestTop = top; bestWaste = wA; bestY = y;
								bestW = rh; bestH = rw; bestRot = true;
							}
						}
					}
					if ( bestIdx < 0 )
						return false;

					const int px = sky[size_t( bestIdx )].x;
					placeX[size_t( ti )] = px;
					placeY[size_t( ti )] = bestY;
					placeW[size_t( ti )] = bestW;
					placeH[size_t( ti )] = bestH;
					if ( bestRot ) rotCount++;

					// Save covered under-cut pockets into waste map before raising skyline
					{
						int rem = bestW;
						size_t k = size_t( bestIdx );
						while ( rem > 0 && k < sky.size() ) {
							const int segW = std::min( rem, sky[k].w );
							const int pocketH = bestY - sky[k].y;
							if ( segW >= minTile && pocketH >= minTile )
								waste.push_back( { sky[k].x, sky[k].y, segW, pocketH } );
							rem -= segW;
							k++;
						}
					}

					sky.insert( sky.begin() + ptrdiff_t( bestIdx ), SkyNode{ px, bestY + bestH, bestW } );
					for ( size_t i = size_t( bestIdx ) + 1; i < sky.size(); ) {
						const int prevEnd = sky[i - 1].x + sky[i - 1].w;
						if ( sky[i].x < prevEnd ) {
							const int shrink = prevEnd - sky[i].x;
							sky[i].x += shrink;
							sky[i].w -= shrink;
							if ( sky[i].w <= 0 ) {
								sky.erase( sky.begin() + ptrdiff_t( i ) );
								continue;
							}
							break;
						} else {
							break;
						}
					}
					for ( size_t i = 0; i + 1 < sky.size(); ) {
						if ( sky[i].y == sky[i + 1].y ) {
							sky[i].w += sky[i + 1].w;
							sky.erase( sky.begin() + ptrdiff_t( i + 1 ) );
						} else {
							i++;
						}
					}
				}

				if ( commit ) {
					for ( size_t ti = 0; ti < tiles.size(); ti++ ) {
						tiles[ti].tx = placeX[ti];
						tiles[ti].ty = placeY[ti];
						tiles[ti].tileW = placeW[ti];
						tiles[ti].tileH = placeH[ti];
					}
					outUsedArea = sumCandArea;
					outRotCount = rotCount;
					outClampedCnt = clampedCnt;
				}
				return true;
			};

			double sumNeed = 0.0;
			for ( const BuildingTile & bt : tiles )
				if ( !bt.fixedTiny ) sumNeed += std::max( 1.0, bt.needArea );

			auto solveSkylineScale = [&]( double & outScale, quint64 & outUsedArea, int & outRotCount, int & outClampedCnt ) -> bool {
				double hiS = std::sqrt( double( atlasArea ) / std::max( 1.0, sumNeed ) ) * 3.0;
				double loS = 1e-6;
				quint64 dummyArea = 0;
				int dummyRot = 0, dummyClamp = 0;
				if ( !tryPackSkyline( loS, false, dummyArea, dummyRot, dummyClamp ) )
					return false;
				for ( int it = 0; it < 22; it++ ) {
					const double mid = 0.5 * ( loS + hiS );
					if ( tryPackSkyline( mid, false, dummyArea, dummyRot, dummyClamp ) ) loS = mid;
					else hiS = mid;
				}
				outScale = loS;
				return tryPackSkyline( loS, true, outUsedArea, outRotCount, outClampedCnt );
			};

			double loS = 1e-6;
			quint64 usedArea = 0;
			int skyRotCount = 0;
			int tileCapClamped = 0;
			const int upgrades = 0;
			bool qtOk = solveSkylineScale( loS, usedArea, skyRotCount, tileCapClamped );

			if ( qtOk ) {
				// Wave 127 + 160A: Per-Tile Parallel xatlas Conformal Silhouette Packing with Micro-Chart Aggregation!
				// Runs once per eligible Arch tile (no artificial 2:1 mid-building splits), saves local (xaW, xaH) UVs,
				// then Pass 2 repacks ALL tiles on the 4px-aligned Skyline using each tile's EXACT xatlas aspect ratio!
				QElapsedTimer tXa;
				tXa.start();
				tileXa.resize( tiles.size() );
				const float invAtlasW = 1.0f / float( atlasW );
				const float invAtlasH = 1.0f / float( atlasH );
				std::atomic<size_t> nextTile{ 0 };
				std::atomic<int> xaSlicedAtomic{ 0 };
				std::atomic<int> xaUprightAtomic{ 0 };
				std::atomic<int> xaRectTilesAtomic{ 0 };
				auto xaWorker = [&]() {
					auto runXaTile = [&]( const std::vector<int> & subTris, int subW, int subH,
						bool isRock, bool isDirect, bool noPcaSlice, TileXatlasResult & outRes ) -> bool
					{
						const int sMin = std::min( subW, subH );
						if ( subTris.size() < 4 || sMin < 24 )
							return false;
						const int subMargin = ( sMin <= 64 ) ? 1 : 2;
						const int innerW = std::max( 4, subW - 2 * subMargin );
						const int innerH = std::max( 4, subH - 2 * subMargin );
						const int targetRes = std::max( 8, int( std::round( std::sqrt( double( innerW ) * double( innerH ) ) ) ) );

						// Wave 130 + 151D: Mid-strip 3D PCA slicing for ultra-long >= 3.5:1 bridges/highways
						// (disabled on organic Rock cat == 1 mounds and standalone cat == 2 Hero Props so curved dishes/mounds stay clean conformal charts!).
						int nSlices = 1;
						Vector3 sliceAxis( 1, 0, 0 );
						float sliceMin = 0.0f, sliceSpan = 1.0f;
						if ( !noPcaSlice && subTris.size() >= 16 ) {
							double mx = 0.0, my = 0.0, mz = 0.0;
							size_t nV = 0;
							for ( int t : subTris ) {
								for ( int k = 0; k < 3; k++ ) {
									const Vector3 & p = m.pos[m.idx[size_t( t ) * 3 + size_t( k )]];
									mx += double( p[0] ); my += double( p[1] ); mz += double( p[2] );
									nV++;
								}
							}
							if ( nV > 0 ) {
								mx /= double( nV ); my /= double( nV ); mz /= double( nV );
								double c00 = 0, c01 = 0, c02 = 0, c11 = 0, c12 = 0, c22 = 0;
								for ( int t : subTris ) {
									for ( int k = 0; k < 3; k++ ) {
										const Vector3 & p = m.pos[m.idx[size_t( t ) * 3 + size_t( k )]];
										const double dx = double( p[0] ) - mx;
										const double dy = double( p[1] ) - my;
										const double dz = double( p[2] ) - mz;
										c00 += dx * dx; c01 += dx * dy; c02 += dx * dz;
										c11 += dy * dy; c12 += dy * dz; c22 += dz * dz;
									}
								}
								auto mulC = [&]( const Vector3 & v ) -> Vector3 {
									return Vector3(
										float( c00 * v[0] + c01 * v[1] + c02 * v[2] ),
										float( c01 * v[0] + c11 * v[1] + c12 * v[2] ),
										float( c02 * v[0] + c12 * v[1] + c22 * v[2] ) );
								};
								Vector3 e0( 1.0f, 0.37f, 0.13f );
								e0.normalize();
								for ( int it = 0; it < 12; it++ ) {
									Vector3 nxt = mulC( e0 );
									if ( nxt.length() > 1e-6f ) { nxt.normalize(); e0 = nxt; }
									else break;
								}
								Vector3 e1 = ( std::fabs( e0[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
								e1 = e1 - e0 * Vector3::dotproduct( e1, e0 );
								e1.normalize();
								for ( int it = 0; it < 12; it++ ) {
									Vector3 nxt = mulC( e1 );
									nxt = nxt - e0 * Vector3::dotproduct( nxt, e0 );
									if ( nxt.length() > 1e-6f ) { nxt.normalize(); e1 = nxt; }
									else break;
								}
								Vector3 e2 = Vector3::crossproduct( e0, e1 );
								if ( e2.length() > 1e-6f ) e2.normalize();
								float mn0 = 3.4e38f, mx0 = -3.4e38f;
								float mn1 = 3.4e38f, mx1 = -3.4e38f;
								float mn2 = 3.4e38f, mx2 = -3.4e38f;
								for ( int t : subTris ) {
									for ( int k = 0; k < 3; k++ ) {
										const Vector3 & p = m.pos[m.idx[size_t( t ) * 3 + size_t( k )]];
										const float d0 = Vector3::dotproduct( p, e0 );
										const float d1 = Vector3::dotproduct( p, e1 );
										const float d2 = Vector3::dotproduct( p, e2 );
										mn0 = std::min( mn0, d0 ); mx0 = std::max( mx0, d0 );
										mn1 = std::min( mn1, d1 ); mx1 = std::max( mx1, d1 );
										mn2 = std::min( mn2, d2 ); mx2 = std::max( mx2, d2 );
									}
								}
								const float sp0 = mx0 - mn0;
								const float spSec = std::max( mx1 - mn1, mx2 - mn2 );
								const float ratio = sp0 / std::max( spSec, 1.0f );
								if ( ratio >= 3.5f ) {
									nSlices = qBound( 2, int( std::round( ratio ) ), 6 );
									sliceAxis = e0;
									sliceMin = mn0;
									sliceSpan = std::max( 1.0f, sp0 );
									xaSlicedAtomic.fetch_add( 1, std::memory_order_relaxed );
								}
							}
						}

						QHash<quint64, uint32_t> g2l;
						std::vector<unsigned int> l2g;
						std::vector<float> lPos;
						std::vector<uint32_t> lIdx;
						lIdx.reserve( subTris.size() * 3 );
						for ( int t : subTris ) {
							int sId = 0;
							if ( nSlices > 1 ) {
								const Vector3 tc = ( m.pos[m.idx[size_t( t ) * 3]]
									+ m.pos[m.idx[size_t( t ) * 3 + 1]]
									+ m.pos[m.idx[size_t( t ) * 3 + 2]] ) * ( 1.0f / 3.0f );
								const float frac = ( Vector3::dotproduct( tc, sliceAxis ) - sliceMin ) / sliceSpan;
								sId = qBound( 0, int( frac * float( nSlices ) ), nSlices - 1 );
							}
							for ( int k = 0; k < 3; k++ ) {
								const unsigned int gv = m.idx[size_t( t ) * 3 + size_t( k )];
								const quint64 vKey = ( quint64( unsigned( sId ) ) << 32 ) | quint64( gv );
								auto it = g2l.constFind( vKey );
								uint32_t lv = 0;
								if ( it == g2l.constEnd() ) {
									lv = uint32_t( l2g.size() );
									g2l.insert( vKey, lv );
									l2g.push_back( gv );
									const Vector3 & p = m.pos[gv];
									lPos.push_back( p[0] ); lPos.push_back( p[1] ); lPos.push_back( p[2] );
								} else {
									lv = it.value();
								}
								lIdx.push_back( lv );
							}
						}
						if ( l2g.size() < 3 || lIdx.size() < 12 )
							return false;

						xatlas::Atlas * xa = xatlas::Create();
						if ( !xa )
							return false;
						struct XaGuard { xatlas::Atlas * a; ~XaGuard() { xatlas::Destroy( a ); } } guard{ xa };

						xatlas::MeshDecl decl;
						decl.vertexPositionData = lPos.data();
						decl.vertexPositionStride = sizeof( float ) * 3;
						decl.vertexCount = uint32_t( l2g.size() );
						decl.indexData = lIdx.data();
						decl.indexCount = uint32_t( lIdx.size() );
						decl.indexFormat = xatlas::IndexFormat::UInt32;
						if ( xatlas::AddMesh( xa, decl ) != xatlas::AddMeshError::Success )
							return false;
						xatlas::AddMeshJoin( xa );

						// Wave 160A: Micro-Chart Aggregation — merge micro-charts across bevels/trims/steps
						// (cuts chart count and padding overhead dramatically while keeping 100% zero-overlap conformal UVs!)
						xatlas::ChartOptions co;
						co.maxIterations = 4;
						co.maxChartArea = 0.0f;
						co.maxBoundaryLength = 0.0f;
						co.normalSeamWeight = 0.0f;
						co.roundnessWeight = 0.005f;
						co.maxCost = 768.0f;
						if ( isRock ) {
							co.normalDeviationWeight = 0.06f;
							co.straightnessWeight = 0.0f;
						} else if ( isDirect ) {
							co.normalDeviationWeight = 0.08f;
							co.straightnessWeight = 0.02f;
						} else {
							co.normalDeviationWeight = 0.08f;
							co.straightnessWeight = 0.02f;
						}
						xatlas::ComputeCharts( xa, co );

						// Wave 147 + 160A: padding=1 on micro-tiles (<=64px), padding=2 on larger facade tiles (>64px);
						// 4px-aligned Skyline tile origins already isolate 4x4 BC7 blocks across adjacent tiles!
						xatlas::PackOptions po;
						po.resolution = uint32_t( targetRes );
						po.padding = ( sMin <= 64 ) ? 1U : 2U;
						po.bilinear = true;
						po.blockAlign = false;
						po.bruteForce = ( sMin <= 128 );
						po.createImage = false;
						po.rotateChartsToAxis = true;
						po.rotateCharts = true;
						xatlas::PackCharts( xa, po );

						if ( xa->atlasCount != 1 || xa->meshCount != 1 || xa->width == 0 || xa->height == 0 )
							return false;
						const xatlas::Mesh & xm = xa->meshes[0];
						if ( xm.vertexCount == 0 || xm.indexCount < 3 )
							return false;

						const float uw = float( xa->width );
						const float uh = float( xa->height );

						std::vector<unsigned int> locSrcVert( xm.vertexCount );
						std::vector<Vector2> locUv( xm.vertexCount );
						for ( uint32_t v = 0; v < xm.vertexCount; v++ ) {
							const xatlas::Vertex & xv = xm.vertexArray[v];
							if ( xv.xref >= l2g.size() || !std::isfinite( xv.uv[0] ) || !std::isfinite( xv.uv[1] ) )
								return false;
							locSrcVert[v] = l2g[xv.xref];
							locUv[v] = Vector2( xv.uv[0], xv.uv[1] );
						}
						std::vector<unsigned int> locIdx( xm.indexArray, xm.indexArray + xm.indexCount );
						for ( unsigned int ix : locIdx ) {
							if ( ix >= xm.vertexCount )
								return false;
						}
						// Wave 145B: Gravity-Up World-Aligned Facade Charts inside each packed UV bbox
						for ( uint32_t ci = 0; ci < xm.chartCount; ci++ ) {
							const xatlas::Chart & xc = xm.chartArray[ci];
							if ( xc.faceCount == 0 ) continue;
							double sumArea = 0.0, sumAbsNz = 0.0, sumDzDu = 0.0, sumDzDv = 0.0;
							float uMn = 1e30f, uMx = -1e30f, vMn = 1e30f, vMx = -1e30f;
							for ( uint32_t fi = 0; fi < xc.faceCount; fi++ ) {
								const uint32_t f = xc.faceArray[fi];
								if ( size_t( f ) * 3 + 2 >= locIdx.size() ) continue;
								const uint32_t lv0 = locIdx[size_t( f ) * 3], lv1 = locIdx[size_t( f ) * 3 + 1], lv2 = locIdx[size_t( f ) * 3 + 2];
								const Vector3 & p0 = m.pos[locSrcVert[lv0]], & p1 = m.pos[locSrcVert[lv1]], & p2 = m.pos[locSrcVert[lv2]];
								const Vector2 & uv0 = locUv[lv0], & uv1 = locUv[lv1], & uv2 = locUv[lv2];
								uMn = std::min( uMn, std::min( uv0[0], std::min( uv1[0], uv2[0] ) ) );
								uMx = std::max( uMx, std::max( uv0[0], std::max( uv1[0], uv2[0] ) ) );
								vMn = std::min( vMn, std::min( uv0[1], std::min( uv1[1], uv2[1] ) ) );
								vMx = std::max( vMx, std::max( uv0[1], std::max( uv1[1], uv2[1] ) ) );
								const Vector3 fn = Vector3::crossproduct( p1 - p0, p2 - p0 );
								const double area = double( fn.length() );
								if ( area < 1e-6 ) continue;
								sumArea += area;
								sumAbsNz += area * double( std::fabs( fn[2] ) / float( area ) );
								const float du1 = uv1[0] - uv0[0], dv1 = uv1[1] - uv0[1];
								const float du2 = uv2[0] - uv0[0], dv2 = uv2[1] - uv0[1];
								const float det = du1 * dv2 - du2 * dv1;
								if ( std::fabs( det ) > 1e-8f ) {
									const float dz1 = p1[2] - p0[2], dz2 = p2[2] - p0[2];
									sumDzDu += area * double( ( dz1 * dv2 - dz2 * dv1 ) / det );
									sumDzDv += area * double( ( dz2 * du1 - dz1 * du2 ) / det );
								}
							}
							if ( sumArea < 1e-4 || ( sumAbsNz / sumArea ) >= 0.60 ) continue;
							const float cw = uMx - uMn, ch = vMx - vMn;
							if ( cw < 1e-4f || ch < 1e-4f ) continue;
							const float aspect = cw / ch;
							int rotMode = 0; // 0=keep, 1=180deg, 2=90deg CCW, 3=90deg CW
							if ( std::fabs( sumDzDu ) > std::fabs( sumDzDv ) * 1.15 && aspect >= 0.85f && aspect <= 1.18f ) {
								rotMode = ( sumDzDu > 0.0 ) ? 2 : 3;
							} else if ( sumDzDv < 0.0 ) {
								rotMode = 1;
							}
							if ( rotMode == 0 ) continue;
							const float uc = 0.5f * ( uMn + uMx ), vc = 0.5f * ( vMn + vMx );
							std::vector<quint8> moved( xm.vertexCount, 0 );
							for ( uint32_t fi = 0; fi < xc.faceCount; fi++ ) {
								const uint32_t f = xc.faceArray[fi];
								if ( size_t( f ) * 3 + 2 >= locIdx.size() ) continue;
								for ( int k = 0; k < 3; k++ ) {
									const uint32_t lv = locIdx[size_t( f ) * 3 + size_t( k )];
									if ( moved[lv] ) continue;
									moved[lv] = 1;
									const float dx = locUv[lv][0] - uc, dy = locUv[lv][1] - vc;
									if ( rotMode == 1 ) locUv[lv] = Vector2( uc - dx, vc - dy );
									else if ( rotMode == 2 ) locUv[lv] = Vector2( qBound( uMn, uc - dy, uMx ), qBound( vMn, vc + dx, vMx ) );
									else locUv[lv] = Vector2( qBound( uMn, uc + dy, uMx ), qBound( vMn, vc - dx, vMx ) );
								}
							}
							xaUprightAtomic.fetch_add( 1, std::memory_order_relaxed );
						}

						// Wave 160A: Store unscaled local xatlas UVs [0..uw]x[0..uh] so Pass 2 Skyline repack can
						// size each tile to its exact (xaW, xaH) aspect ratio before conformal mapping to [0..1]!
						const unsigned int vBase = unsigned( outRes.srcVert.size() );
						outRes.srcVert.reserve( outRes.srcVert.size() + xm.vertexCount );
						outRes.uv.reserve( outRes.uv.size() + xm.vertexCount );
						for ( uint32_t v = 0; v < xm.vertexCount; v++ ) {
							outRes.srcVert.push_back( locSrcVert[v] );
							outRes.uv.push_back( locUv[v] );
						}
						outRes.idx.reserve( outRes.idx.size() + locIdx.size() );
						for ( unsigned int ix : locIdx )
							outRes.idx.push_back( vBase + ix );
						outRes.xaW = std::max( 1.0f, uw );
						outRes.xaH = std::max( 1.0f, uh );
						outRes.xaUtil = ( xa->utilization && xa->utilization[0] > 0.0f )
							? xa->utilization[0] : 0.75f;
						outRes.chartCount += int( xa->chartCount );
						return true;
					};

					while ( true ) {
						const size_t ti = nextTile.fetch_add( 1 );
						if ( ti >= tiles.size() )
							break;
						const BuildingTile & bt = tiles[ti];
						const int sMin = std::min( bt.tileW, bt.tileH );
						if ( bt.fixedTiny || !bt.isArch || sMin < 24 )
							continue;
						size_t nTileTris = 0;
						for ( int cid : bt.chartIds )
							nTileTris += charts[size_t( cid )].tris.size();
						if ( nTileTris < 4U )
							continue;

						TileXatlasResult res;
						res.cat = bt.cat;
						const bool isRockTile = ( bt.cat == 1 );
						const bool noPcaSlice = isRockTile || bt.isHeroProp || bt.isDirect;
						std::vector<int> allTris;
						allTris.reserve( nTileTris );
						for ( int cid : bt.chartIds ) {
							const auto & ct = charts[size_t( cid )].tris;
							allTris.insert( allTris.end(), ct.begin(), ct.end() );
						}
						if ( !runXaTile( allTris, bt.tileW, bt.tileH, isRockTile, bt.isDirect, noPcaSlice, res ) )
							continue;
						if ( res.xaUtil < 0.25f )
							continue;
						if ( ioTriXesp && ioTriXesp->size() == nt && !bt.chartIds.empty()
							&& !charts[size_t( bt.chartIds[0] )].tris.empty() )
						{
							res.xespKey = (*ioTriXesp)[size_t( charts[size_t( bt.chartIds[0] )].tris[0] )];
						}
						if ( ioTriSrcCluster && ioTriSrcCluster->size() == nt && !bt.chartIds.empty()
							&& !charts[size_t( bt.chartIds[0] )].tris.empty() )
						{
							res.srcCluster = (*ioTriSrcCluster)[size_t( charts[size_t( bt.chartIds[0] )].tris[0] )];
						}
						res.ok = true;
						tileXa[ti] = std::move( res );
					}
				};
				const unsigned int nXaThreads = std::max( 1U, std::min( 16U, std::thread::hardware_concurrency() ) );
				if ( nXaThreads <= 1U || tiles.size() < 4 ) {
					xaWorker();
				} else {
					std::vector<std::thread> workers;
					workers.reserve( nXaThreads );
					for ( unsigned int t = 0; t < nXaThreads; t++ )
						workers.emplace_back( xaWorker );
					for ( auto & w : workers ) w.join();
				}
				xaMs = tXa.elapsed();
				xaSliced = xaSlicedAtomic.load( std::memory_order_relaxed );

				// Wave 160A Pass 2: Aspect-Matched 4px-Aligned Skyline Repack!
				// Update every xatlas tile's natAspect to its exact packed (xaW / xaH) rectangle so zero dead strip
				// is wasted inside the tile, then repack & scale ALL tiles uniformly to fill ~94-97% of the atlas!
				bool anyXa = false;
				for ( size_t ti = 0; ti < tiles.size(); ti++ ) {
					if ( tileXa[ti].ok ) {
						tiles[ti].natAspect = qBound( 0.25, double( tileXa[ti].xaW ) / double( tileXa[ti].xaH ), 4.0 );
						anyXa = true;
					}
				}
				if ( anyXa ) {
					double p2Scale = loS;
					quint64 p2UsedArea = usedArea;
					int p2RotCount = skyRotCount;
					int p2ClampedCnt = tileCapClamped;
					if ( solveSkylineScale( p2Scale, p2UsedArea, p2RotCount, p2ClampedCnt ) ) {
						loS = p2Scale;
						usedArea = p2UsedArea;
						skyRotCount = p2RotCount;
						tileCapClamped = p2ClampedCnt;
					}
				}

				// Finalize xatlas tile UVs conformally into each tile's final 4px-aligned (tx, ty, tileW, tileH),
				// automatically matching 90-deg Skyline tile rotation when sc1 > sc0!
				for ( size_t ti = 0; ti < tiles.size(); ti++ ) {
					if ( !tileXa[ti].ok )
						continue;
					const BuildingTile & bt = tiles[ti];
					TileXatlasResult & res = tileXa[ti];
					const int sMin = std::min( bt.tileW, bt.tileH );
					const int tileMargin = ( sMin <= 64 ) ? 1 : 2;
					const int innerW = std::max( 4, bt.tileW - 2 * tileMargin );
					const int innerH = std::max( 4, bt.tileH - 2 * tileMargin );
					const float sc0 = std::min( float( innerW ) / res.xaW, float( innerH ) / res.xaH );
					const float sc1 = std::min( float( innerW ) / res.xaH, float( innerH ) / res.xaW );
					const bool flipXa = ( sc1 > sc0 * 1.001f );
					const float sc = flipXa ? sc1 : sc0;
					const float mapW = flipXa ? res.xaH : res.xaW;
					const float mapH = flipXa ? res.xaW : res.xaH;
					const float ox = float( bt.tx + tileMargin ) + 0.5f * ( float( innerW ) - mapW * sc );
					const float oy = float( bt.ty + tileMargin ) + 0.5f * ( float( innerH ) - mapH * sc );
					res.usedPix = double( res.xaUtil ) * double( mapW ) * double( mapH ) * double( sc ) * double( sc );
					if ( res.usedPix < 0.25 * double( innerW ) * double( innerH ) ) {
						res.ok = false;
						continue;
					}
					for ( Vector2 & uv : res.uv ) {
						const float lx = flipXa ? uv[1] : uv[0];
						const float ly = flipXa ? ( res.xaW - uv[0] ) : uv[1];
						uv = Vector2(
							qBound( 0.0f, ( ox + lx * sc ) * invAtlasW, 1.0f ),
							qBound( 0.0f, ( oy + ly * sc ) * invAtlasH, 1.0f ) );
					}
					if ( bt.tileW != bt.tileH )
						xaRectTilesAtomic.fetch_add( 1, std::memory_order_relaxed );
					xaTileCount++;
					xaChartCount += res.chartCount;
					for ( int cid : bt.chartIds )
						chartHandledByXa[size_t( cid )] = 1;
				}

				// Intra-tile MaxRects Best-Short-Side-Fit (BSSF) fallback for tiny (< 24px), fixedTiny, or xatlas-fallback tiles!
				struct FreeRect { int x, y, w, h; };
				double sumPixArea = 0.0, sumWArea = 0.0;
				for ( size_t ti = 0; ti < tiles.size(); ti++ ) {
					BuildingTile & bt = tiles[ti];
					const int sMin = std::min( bt.tileW, bt.tileH );
					if ( tileXa[ti].ok ) {
						if ( bt.isArch ) {
							const int margin = ( sMin <= 64 ) ? 1 : 2;
							sumPixArea += double( std::max( 4, bt.tileW - 2 * margin ) ) * double( std::max( 4, bt.tileH - 2 * margin ) );
							sumWArea += bt.worldArea;
						}
						continue;
					}
					if ( bt.fixedTiny ) {
						for ( int cid : bt.chartIds ) {
							Chart & ch = charts[size_t( cid )];
							ch.px = bt.tx + 2; ch.py = bt.ty + 2;
							ch.pw = std::max( 2, bt.tileW - 4 ); ch.ph = std::max( 2, bt.tileH - 4 );
							ch.rot90 = false;
						}
						continue;
					}
					const int margin = ( sMin > 64 ) ? 2 : ( sMin >= 16 ) ? 1 : 0;
					const int innerW = std::max( 4, bt.tileW - 2 * margin );
					const int innerH = std::max( 4, bt.tileH - 2 * margin );
					const int inGut = ( sMin >= 64 ) ? 1 : 0;
					const int minChPx = ( sMin >= 16 ) ? 2 : 1;
					// Sort charts descending by max(w, h) for optimal MaxRects packing
					std::sort( bt.chartIds.begin(), bt.chartIds.end(), [&]( int a, int b ) {
						const float ma = std::max( charts[size_t( a )].wWorld, charts[size_t( a )].hWorld );
						const float mb = std::max( charts[size_t( b )].wWorld, charts[size_t( b )].hWorld );
						if ( ma != mb ) return ma > mb;
						return ( charts[size_t( a )].wWorld * charts[size_t( a )].hWorld )
							> ( charts[size_t( b )].wWorld * charts[size_t( b )].hWorld );
					} );
					auto tryLocalMaxRects = [&]( float lScale ) -> bool {
						std::vector<FreeRect> freeR;
						freeR.reserve( 32 );
						freeR.push_back( { 0, 0, innerW, innerH } );
						for ( int cid : bt.chartIds ) {
							Chart & ch = charts[size_t( cid )];
							const int w0 = std::max( minChPx, int( std::ceil( ch.wWorld * lScale ) ) );
							const int h0 = std::max( minChPx, int( std::ceil( ch.hWorld * lScale ) ) );
							int bestIdx = -1;
							int bestShort = 1 << 30, bestLong = 1 << 30;
							int bestW = w0, bestH = h0;
							bool bestRot = false;
							for ( size_t fi = 0; fi < freeR.size(); fi++ ) {
								const FreeRect & fr = freeR[fi];
								// Unrotated
								if ( w0 <= fr.w && h0 <= fr.h ) {
									const int ss = std::min( fr.w - w0, fr.h - h0 );
									const int ls = std::max( fr.w - w0, fr.h - h0 );
									if ( ss < bestShort || ( ss == bestShort && ls < bestLong ) ) {
										bestIdx = int( fi ); bestShort = ss; bestLong = ls;
										bestW = w0; bestH = h0; bestRot = false;
									}
								}
								// 90-deg rotated
								if ( h0 <= fr.w && w0 <= fr.h ) {
									const int ss = std::min( fr.w - h0, fr.h - w0 );
									const int ls = std::max( fr.w - h0, fr.h - w0 );
									if ( ss < bestShort || ( ss == bestShort && ls < bestLong ) ) {
										bestIdx = int( fi ); bestShort = ss; bestLong = ls;
										bestW = h0; bestH = w0; bestRot = true;
									}
								}
							}
							if ( bestIdx < 0 )
								return false;
							const int px = freeR[size_t( bestIdx )].x;
							const int py = freeR[size_t( bestIdx )].y;
							ch.px = bt.tx + margin + px;
							ch.py = bt.ty + margin + py;
							ch.pw = bestW;
							ch.ph = bestH;
							ch.rot90 = bestRot;

							const int ux0 = px, uy0 = py;
							const int ux1 = std::min( innerW, px + bestW + inGut );
							const int uy1 = std::min( innerH, py + bestH + inGut );
							std::vector<FreeRect> nextR;
							nextR.reserve( freeR.size() + 4 );
							for ( const FreeRect & fr : freeR ) {
								if ( ux1 <= fr.x || ux0 >= fr.x + fr.w || uy1 <= fr.y || uy0 >= fr.y + fr.h ) {
									nextR.push_back( fr );
									continue;
								}
								if ( ux0 > fr.x )
									nextR.push_back( { fr.x, fr.y, ux0 - fr.x, fr.h } );
								if ( ux1 < fr.x + fr.w )
									nextR.push_back( { ux1, fr.y, fr.x + fr.w - ux1, fr.h } );
								if ( uy0 > fr.y )
									nextR.push_back( { fr.x, fr.y, fr.w, uy0 - fr.y } );
								if ( uy1 < fr.y + fr.h )
									nextR.push_back( { fr.x, uy1, fr.w, fr.y + fr.h - uy1 } );
							}
							// Prune contained free rects
							freeR.clear();
							for ( size_t i = 0; i < nextR.size(); i++ ) {
								const FreeRect & a = nextR[i];
								if ( a.w < minChPx || a.h < minChPx )
									continue;
								bool sub = false;
								for ( size_t j = 0; j < nextR.size(); j++ ) {
									if ( i == j ) continue;
									const FreeRect & b = nextR[j];
									if ( a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h ) {
										if ( a.x != b.x || a.y != b.y || a.w != b.w || a.h != b.h || i > j ) {
											sub = true;
											break;
										}
									}
								}
								if ( !sub )
									freeR.push_back( a );
							}
						}
						return true;
					};
					float lHi = float( std::sqrt( double( innerW ) * double( innerH ) / std::max( 1.0, bt.worldArea ) ) ) * 2.0f;
					float lLo = lHi * 0.01f;
					while ( !tryLocalMaxRects( lLo ) && lLo > 1e-7f )
						lLo *= 0.5f;
					if ( tryLocalMaxRects( lLo ) ) {
						for ( int it = 0; it < 16; it++ ) {
							const float lMid = 0.5f * ( lLo + lHi );
							if ( tryLocalMaxRects( lMid ) ) lLo = lMid;
							else lHi = lMid;
						}
						tryLocalMaxRects( lLo );
						if ( bt.isArch ) {
							sumPixArea += double( innerW ) * double( innerH );
							sumWArea += bt.worldArea;
						}
					} else {
						qtOk = false;
						break;
					}
				}
				if ( qtOk ) {
					packed = true;
					finalScale = ( sumWArea > 1.0 ) ? float( std::sqrt( sumPixArea / sumWArea ) ) : float( loS );
					if ( visStatsOut ) {
						int rectCnt = 0;
						for ( const BuildingTile & bt : tiles )
							if ( bt.tileW != bt.tileH ) rectCnt++;
						visStatsOut->qtreeTiles = int( tiles.size() );
						visStatsOut->qtreeRectTiles = rectCnt;
						visStatsOut->qtreeFillPct = float( double( usedArea ) * 100.0 / double( atlasArea ) );
						visStatsOut->qtreeUpgrades = upgrades;
						visStatsOut->xatlasTiles = xaTileCount;
						visStatsOut->xatlasRectTiles = xaRectTilesAtomic.load( std::memory_order_relaxed );
						visStatsOut->xatlasCharts = xaChartCount;
						visStatsOut->xatlasSliced = xaSliced;
						visStatsOut->xatlasUpright = xaUprightAtomic.load( std::memory_order_relaxed );
						visStatsOut->tileCapClamped = tileCapClamped;
						visStatsOut->xatlasMs = xaMs;
						visStatsOut->skylineUsed = true;
						visStatsOut->skylineFillPct = float( double( usedArea ) * 100.0 / double( atlasArea ) );
						visStatsOut->skylineScale = float( loS );
						visStatsOut->skylineRotTiles = skyRotCount;
						visStatsOut->skylineTiles = int( tiles.size() );
					}
				} else {
					std::fill( chartHandledByXa.begin(), chartHandledByXa.end(), 0 );
					tileXa.clear();
					xaTileCount = 0;
					xaChartCount = 0;
				}
			}
		}
	}

	const int gutters[2] = { 2, 1 };
	for ( int gIdx = 0; gIdx < 2 && !packed; gIdx++ ) {
		const int gutter = gutters[gIdx];
		auto tryPack = [&]( float scale ) -> bool {
			int curX = gutter, curY = gutter, rowH = 0;
			for ( int cid : order ) {
				Chart & ch = charts[size_t( cid )];
				const int pw = ch.fixedTiny ? 8 : std::max( 2, int( std::ceil( ch.wWorld * ch.packWeight * scale ) ) );
				const int ph = ch.fixedTiny ? 8 : std::max( 2, int( std::ceil( ch.hWorld * ch.packWeight * scale ) ) );
				if ( pw + 2 * gutter > atlasW || ph + 2 * gutter > atlasH )
					return false;
				if ( curX + pw + gutter > atlasW ) {
					curX = gutter;
					curY += rowH + gutter;
					rowH = 0;
				}
				if ( curY + ph + gutter > atlasH )
					return false;
				ch.px = curX; ch.py = curY; ch.pw = pw; ch.ph = ph; ch.rot90 = false;
				curX += pw + gutter;
				rowH = std::max( rowH, ph );
			}
			return true;
		};
		float hiScale = float( std::sqrt( double( atlasW ) * double( atlasH ) / std::max( 1.0, totalWorldArea ) ) ) * 1.5f;
		float loScale = hiScale * 0.01f;
		while ( !tryPack( loScale ) && loScale > 1e-7f )
			loScale *= 0.5f;
		if ( !tryPack( loScale ) )
			continue;
		for ( int it = 0; it < 18; it++ ) {
			const float mid = 0.5f * ( loScale + hiScale );
			if ( tryPack( mid ) ) loScale = mid;
			else hiScale = mid;
		}
		packed = tryPack( loScale );
		if ( packed ) finalScale = loScale;
	}
	if ( !packed ) {
		if ( error ) *error = QString( "failed to pack %1 UV charts into %2x%3 atlas" )
			.arg( charts.size() ).arg( atlasW ).arg( atlasH );
		return false;
	}
	outTexelWorldSize = ( finalScale > 1e-5f ) ? ( 1.0f / finalScale ) : 16.0f;

	const bool hasAo = ( m.ao.size() == m.pos.size() );
	const bool hasCageNrm = ( m.cageNrm.size() == m.pos.size() );
	std::vector<Vector3> outPos, outNrm, outCageNrm;
	std::vector<Vector2> outUv;
	std::vector<float> outAo;
	std::vector<unsigned int> outIdx;
	const bool trackXesp = ( ioTriXesp && ioTriXesp->size() == nt );
	const bool trackSrcCluster = ( ioTriSrcCluster && ioTriSrcCluster->size() == nt );
	const bool trackCat = ( useClusterFacades && activeClusterCats && triClusterId && triClusterId->size() == nt );
	std::vector<quint64> outTriXesp;
	std::vector<int> outTriSrcCluster;
	std::vector<quint8> outTriCat;
	if ( trackXesp ) outTriXesp.reserve( nt );
	if ( trackSrcCluster ) outTriSrcCluster.reserve( nt );
	if ( trackCat ) outTriCat.reserve( nt );
	outIdx.reserve( m.idx.size() );
	double packedPix = 0.0;
	int emittedCharts = 0;
	for ( size_t ti = 0; ti < tileXa.size(); ti++ ) {
		const TileXatlasResult & res = tileXa[ti];
		if ( !res.ok )
			continue;
		const unsigned int baseV = unsigned( outPos.size() );
		const size_t nvLocal = res.srcVert.size();
		for ( size_t v = 0; v < nvLocal; v++ ) {
			const unsigned int gv = res.srcVert[v];
			outPos.push_back( m.pos[gv] );
			outNrm.push_back( m.nrm[gv] );
			if ( hasAo ) outAo.push_back( m.ao[gv] );
			if ( hasCageNrm ) outCageNrm.push_back( m.cageNrm[gv] );
			outUv.push_back( res.uv[v] );
		}
		for ( unsigned int ix : res.idx )
			outIdx.push_back( baseV + ix );
		const size_t nXaTris = res.idx.size() / 3;
		if ( trackXesp ) {
			for ( size_t t = 0; t < nXaTris; t++ )
				outTriXesp.push_back( res.xespKey );
		}
		if ( trackSrcCluster ) {
			for ( size_t t = 0; t < nXaTris; t++ )
				outTriSrcCluster.push_back( res.srcCluster );
		}
		if ( trackCat ) {
			for ( size_t t = 0; t < nXaTris; t++ )
				outTriCat.push_back( res.cat );
		}
		packedPix += res.usedPix;
		emittedCharts += res.chartCount;
	}
	for ( size_t ci = 0; ci < charts.size(); ci++ ) {
		if ( ci < chartHandledByXa.size() && chartHandledByXa[ci] )
			continue;
		const Chart & ch = charts[ci];
		emittedCharts++;
		packedPix += double( ch.pw ) * double( ch.ph );
		QHash<unsigned int, unsigned int> localMap;
		const float invW = 1.0f / float( atlasW );
		const float invH = 1.0f / float( atlasH );
		for ( int t : ch.tris ) {
			if ( trackXesp )
				outTriXesp.push_back( (*ioTriXesp)[size_t( t )] );
			if ( trackSrcCluster )
				outTriSrcCluster.push_back( (*ioTriSrcCluster)[size_t( t )] );
			if ( trackCat ) {
				const int cid = (*triClusterId)[size_t( t )];
				const quint8 cat = ( cid >= 0 && size_t( cid ) < activeClusterCats->size() )
					? (*activeClusterCats)[size_t( cid )] : 0;
				outTriCat.push_back( cat );
			}
			for ( int k = 0; k < 3; k++ ) {
				const unsigned int ov = m.idx[size_t( t ) * 3 + size_t( k )];
				auto it = localMap.constFind( ov );
				if ( it == localMap.constEnd() ) {
					const unsigned int nv = unsigned( outPos.size() );
					localMap.insert( ov, nv );
					const Vector3 & p = m.pos[ov];
					outPos.push_back( p );
					outNrm.push_back( m.nrm[ov] );
					if ( hasAo ) outAo.push_back( m.ao[ov] );
					if ( hasCageNrm ) outCageNrm.push_back( m.cageNrm[ov] );
					const Vector3 pp = projPos( p, ch.dir );
					const float pu = Vector3::dotproduct( pp, ch.axisU );
					const float pv = Vector3::dotproduct( pp, ch.axisV );
					const float ru = pu * ch.cosR - pv * ch.sinR;
					const float rv = pu * ch.sinR + pv * ch.cosR;
					const float uLocal = qBound( 0.0f, ( ru - ch.uMin ) / ch.wWorld, 1.0f );
					const float vLocal = qBound( 0.0f, ( rv - ch.vMin ) / ch.hWorld, 1.0f );
					const float su = ch.rot90 ? vLocal : uLocal;
					const float sv = ch.rot90 ? uLocal : vLocal;
					const float u = qBound( 0.0f, ( float( ch.px ) + su * float( ch.pw ) ) * invW, 1.0f );
					const float v = qBound( 0.0f, ( float( ch.py ) + sv * float( ch.ph ) ) * invH, 1.0f );
					outUv.push_back( Vector2( u, v ) );
					outIdx.push_back( nv );
				} else {
					outIdx.push_back( it.value() );
				}
			}
		}
	}
	m.pos.swap( outPos );
	m.nrm.swap( outNrm );
	m.uv.swap( outUv );
	if ( hasAo ) m.ao.swap( outAo );
	if ( hasCageNrm ) m.cageNrm.swap( outCageNrm );
	if ( trackXesp ) ioTriXesp->swap( outTriXesp );
	if ( trackSrcCluster ) ioTriSrcCluster->swap( outTriSrcCluster );
	m.idx.swap( outIdx );

	std::vector<quint8> smoothRockVert;
	splitCreaseVertices( m, trackCat ? &outTriCat : nullptr, trackCat ? &smoothRockVert : nullptr );

	computeNormalsAndBtn( m );
	// Wave 151D: Preserve continuous pre-unwrap smooth normals across UV chart seams on organic Rock mounds
	if ( trackCat && hasCageNrm && m.cageNrm.size() == m.pos.size() && smoothRockVert.size() == m.pos.size() ) {
		for ( size_t v = 0; v < m.pos.size(); v++ ) {
			if ( !smoothRockVert[v] )
				continue;
			Vector3 n = m.cageNrm[v];
			const float nl = n.length();
			if ( nl <= 1e-6f )
				continue;
			n *= ( 1.0f / nl );
			m.nrm[v] = n;
			Vector3 bu = m.bitan[v] - n * Vector3::dotproduct( m.bitan[v], n );
			if ( bu.length() > 1e-6f ) {
				bu.normalize();
			} else {
				const Vector3 up = ( std::fabs( n[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
				bu = Vector3::crossproduct( up, n );
				bu.normalize();
			}
			Vector3 tv = m.tang[v] - n * Vector3::dotproduct( m.tang[v], n ) - bu * Vector3::dotproduct( m.tang[v], bu );
			if ( tv.length() > 1e-6f ) {
				tv.normalize();
			} else {
				tv = Vector3::crossproduct( n, bu );
				tv.normalize();
			}
			m.bitan[v] = bu;
			m.tang[v] = tv;
		}
	}
	outCharts = emittedCharts;
	outFillPct = float( std::min( 100.0, packedPix * 100.0 / double( size_t( atlasW ) * size_t( atlasH ) ) ) );
	return true;
}

// Wave 95: auto UV mode. xatlas conformal charts when tris <= 120k (and square atlas), else (or on any
// xatlas failure) the fast per-cluster 6-cardinal facade packer.
static bool unwrapAndPackAuto( ShellMesh & m, int atlasW, int atlasH,
	int & outCharts, float & outFillPct, float & outTexelWorldSize, QString * error,
	const std::vector<int> * triClusterId, bool preferXatlas, size_t maxVerts = 65535 * 4,
	bool * usedXatlas = nullptr,
	const std::function<bool( float, float, float & )> * terrainZFn = nullptr,
	VisStats * visStatsOut = nullptr,
	const std::vector<quint8> * activeClusterCats = nullptr,
	float baseVox = 24.0f,
	std::vector<quint64> * ioTriXesp = nullptr,
	std::vector<int> * ioTriSrcCluster = nullptr,
	const std::vector<float> * activeClusterUvBoost = nullptr,
	const std::vector<quint8> * activeClusterHeroProp = nullptr,
	const std::vector<quint8> * activeClusterDirect = nullptr )
{
	if ( usedXatlas ) *usedXatlas = false;
	if ( preferXatlas && m.idx.size() / 3 <= 120000 ) {
		ShellMesh backup = m;
		QString xerr;
		if ( unwrapAndPackXatlas( m, atlasW, atlasH, outCharts, outFillPct, outTexelWorldSize, &xerr )
			&& m.pos.size() <= maxVerts )
		{
			if ( usedXatlas ) *usedXatlas = true;
			return true;
		}
		m = std::move( backup );
	}
	return unwrapAndPackPlanarCharts( m, atlasW, atlasH, outCharts, outFillPct, outTexelWorldSize, error, triClusterId, terrainZFn, visStatsOut, activeClusterCats, baseVox, ioTriXesp, ioTriSrcCluster, activeClusterUvBoost, activeClusterHeroProp, activeClusterDirect );
}

// Wave 145B + 158: Parallel DDSTexture16 hydration backed by <= 1 GB cross-chunk LRU cache!
static void hydrateMaterialTextures( std::vector<SrcMaterial> & materials, AssetStack & assets )
{
	struct TexReq {
		QString path;
		bool noSrgb = false;
		bool isPal = false;
		std::shared_ptr<DDSTexture16> tex;
	};
	std::vector<TexReq> reqs;
	reqs.reserve( materials.size() * 4 );
	QHash<QString, int> reqMap;
	reqMap.reserve( int( materials.size() * 4 ) );
	auto addReq = [&]( const QString & p, bool noSrgb, bool isPal ) -> int {
		if ( p.trimmed().isEmpty() )
			return -1;
		const QString k = p.trimmed().toLower() + ( noSrgb ? QStringLiteral( "|r" ) : QStringLiteral( "|l" ) )
			+ ( isPal ? QStringLiteral( "|p" ) : QString() );
		auto it = reqMap.constFind( k );
		if ( it != reqMap.constEnd() )
			return it.value();
		const int id = int( reqs.size() );
		reqMap.insert( k, id );
		reqs.push_back( { p, noSrgb, isPal, {} } );
		return id;
	};

	struct MatSlots { int diff = -1, nrm = -1, spec = -1, refl = -1, rmaos = -1, glow = -1, g2p = -1; };
	std::vector<MatSlots> matSlots( materials.size() );
	for ( size_t i = 0; i < materials.size(); i++ ) {
		const SrcMaterial & m = materials[i];
		if ( m.texLoaded )
			continue;
		matSlots[i].diff = addReq( m.tex0Path, true, false );
		matSlots[i].nrm = addReq( m.tex1Path, false, false );
		matSlots[i].spec = addReq( m.texSpecPath, false, false );
		if ( !m.texReflPath.isEmpty() ) matSlots[i].refl = addReq( m.texReflPath, true, false );
		if ( !m.texRmaosPath.isEmpty() ) matSlots[i].rmaos = addReq( m.texRmaosPath, false, false );
		if ( !m.texGlowPath.isEmpty() ) matSlots[i].glow = addReq( m.texGlowPath, true, false );
		if ( m.g2pFlag && !m.g2pTexPath.isEmpty() ) matSlots[i].g2p = addReq( m.g2pTexPath, true, true );
	}

	const size_t nReqs = reqs.size();
	if ( nReqs > 0 ) {
		const unsigned int hw = std::max( 1U, std::thread::hardware_concurrency() );
		const unsigned int nThreads = std::min<unsigned int>( std::min( hw, 12U ), unsigned( nReqs ) );
		if ( nThreads <= 1U || nReqs < 4 ) {
			for ( size_t i = 0; i < nReqs; i++ )
				reqs[i].tex = assets.loadTextureThreadSafe( reqs[i].path, reqs[i].noSrgb, reqs[i].isPal );
		} else {
			std::atomic<size_t> nextReq{ 0 };
			std::vector<std::thread> workers;
			workers.reserve( nThreads );
			for ( unsigned int t = 0; t < nThreads; t++ ) {
				workers.emplace_back( [&]() {
					for ( ;; ) {
						const size_t idx = nextReq.fetch_add( 1 );
						if ( idx >= nReqs )
							break;
						reqs[idx].tex = assets.loadTextureThreadSafe( reqs[idx].path, reqs[idx].noSrgb, reqs[idx].isPal );
					}
				} );
			}
			for ( auto & w : workers )
				w.join();
		}
	}

	for ( size_t i = 0; i < materials.size(); i++ ) {
		SrcMaterial & m = materials[i];
		if ( m.texLoaded )
			continue;
		const MatSlots & s = matSlots[i];
		if ( s.diff >= 0 ) m.diff = reqs[size_t( s.diff )].tex;
		if ( s.nrm >= 0 ) m.nrm = reqs[size_t( s.nrm )].tex;
		if ( s.spec >= 0 ) m.spec = reqs[size_t( s.spec )].tex;
		if ( s.refl >= 0 ) m.refl = reqs[size_t( s.refl )].tex;
		if ( s.rmaos >= 0 ) m.rmaos = reqs[size_t( s.rmaos )].tex;
		if ( s.glow >= 0 ) m.glow = reqs[size_t( s.glow )].tex;
		if ( s.g2p >= 0 ) m.g2p = reqs[size_t( s.g2p )].tex;
		m.texLoaded = true;
	}
}

static void releaseMaterialTextures( std::vector<SrcMaterial> & materials, AssetStack & assets )
{
	for ( SrcMaterial & m : materials ) {
		m.diff.reset(); m.nrm.reset(); m.spec.reset();
		m.refl.reset(); m.g2p.reset(); m.rmaos.reset(); m.glow.reset();
		m.texLoaded = false;
	}
	// Keep process-wide bounded <= 1 GB LRU (globalHlodTexLru) warm across chunks!
	assets.texCache.clear();
}

// ============================================================================
// 8. Stage 5: Row-Band Race-Free Multi-Threaded 3D BVH PBR Atlas Baker
// ============================================================================
static void bakePbrAtlas( const ShellMesh & shell, const TriBvh & bvh, const std::vector<SrcMaterial> & mats,
	int atlasW, int atlasH, float voxelSize, float texelWorldSize, bool isFo76,
	std::vector<quint32> & outDiff, std::vector<quint8> & outNrmX, std::vector<quint8> & outNrmY,
	std::vector<quint32> & outSpec, std::vector<quint32> & outFo76L, std::vector<quint32> & outFo76R,
	float & outHitPct,
	bool emitPbrm = false,
	std::vector<quint32> * outRmaos = nullptr,
	std::vector<quint32> * outEmis = nullptr,
	bool * outHasEmis = nullptr,
	std::vector<quint8> * outCovered = nullptr,
	quint64 * outDecalPrio = nullptr,
	quint64 * outBidir = nullptr,
	quint64 * outBakeOnlyHits = nullptr,
	const std::vector<HlodBakeLight> * chunkLights = nullptr,
	quint64 * outLitPx = nullptr,
	qint64 * outLightMs = nullptr,
	std::vector<quint8> * outBentX = nullptr,
	std::vector<quint8> * outBentY = nullptr,
	quint64 * outBentPx = nullptr,
	float * outAvgBentAo = nullptr,
	qint64 * outBentMs = nullptr,
	qint64 * outDenoiseMs = nullptr,
	quint64 * outMetalPx = nullptr,
	const std::vector<int> * triSrcCluster = nullptr,
	const std::vector<quint64> * triXesp = nullptr,
	quint64 * outIsoHits = nullptr,
	quint64 * outBlendPx = nullptr,
	quint64 * outSkewClamped = nullptr,
	const std::vector<quint8> * clusterIsSharedProto = nullptr,
	HlodVkScene * vkScene = nullptr,
	bool * outUsedVkBent = nullptr,
	qint64 * outSsaaMs = nullptr,
	const std::vector<quint8> * clusterIsDirect = nullptr,
	quint64 * outToksvigPx = nullptr,
	quint64 * outFrontRej = nullptr,
	quint64 * outMatSsaaPx = nullptr,
	std::vector<quint8> * outMacroClass = nullptr,
	quint64 * outVkRtRays = nullptr,
	quint64 * outVkRtHits = nullptr,
	qint64 * outVkRtMs = nullptr,
	quint64 * outMissFb = nullptr,
	std::vector<quint8> * outSkyVis = nullptr,
	float * outAvgSkyVis = nullptr )
{
	const float outerOffset = voxelSize * 2.25f;
	const float inwardMaxT = voxelSize * 4.25f;
	// Source textures are pre-capped at <= 256px (already mip 2-3 of 1K/2K and pre-filtered), so sample
	// their base level: an extra blur on top of the mip skip only washes out brick/window contrast.
	const float sampleMip = 0.0f;
	( void ) texelWorldSize;
	const size_t nPix = size_t( atlasW ) * size_t( atlasH );
	outDiff.assign( nPix, 0x00808080U );
	outNrmX.assign( nPix, 128 );
	outNrmY.assign( nPix, 128 );
	if ( outBentX ) outBentX->assign( nPix, 128 );
	if ( outBentY ) outBentY->assign( nPix, 128 );
	if ( outSkyVis ) outSkyVis->assign( nPix, 255 );
	outSpec.assign( nPix, 0xFF1F2E00U ); // Matte FO4 default (spec=0.12, smooth=0.18, B=0)
	outFo76L.assign( nPix, 0xFF00E070U );
	outFo76R.assign( nPix, 0xFF3C3C3CU );
	if ( outRmaos ) outRmaos->assign( nPix, 0xFFD100FFU ); // A=specW(1.0), R=rough(0.82), G=metal(0.0), B=ao(1.0)
	if ( outEmis ) outEmis->assign( nPix, 0x00000000U );
	if ( outMacroClass ) outMacroClass->assign( nPix, 0U );
	if ( outHasEmis ) *outHasEmis = false;
	std::atomic<bool> anyEmis{ false };
	std::vector<quint8> covered( nPix, 0 );

	// Precompute UV bounding boxes for every shell triangle + connected UV-chart IDs (Wave 142A/C)
	const size_t nt = shell.idx.size() / 3;
	const size_t nShellVerts = shell.pos.size();
	std::vector<int> vParent( nShellVerts );
	std::iota( vParent.begin(), vParent.end(), 0 );
	auto findV = [&]( int x ) {
		while ( vParent[size_t( x )] != x ) {
			vParent[size_t( x )] = vParent[size_t( vParent[size_t( x )] )];
			x = vParent[size_t( x )];
		}
		return x;
	};
	auto uniteV = [&]( int a, int b ) {
		a = findV( a ); b = findV( b );
		if ( a != b ) vParent[size_t( b )] = a;
	};
	for ( size_t t = 0; t < nt; t++ ) {
		const int i0 = int( shell.idx[t * 3] ), i1 = int( shell.idx[t * 3 + 1] ), i2 = int( shell.idx[t * 3 + 2] );
		uniteV( i0, i1 ); uniteV( i1, i2 );
	}
	std::vector<int> triChartId( nt, 0 );
	for ( size_t t = 0; t < nt; t++ )
		triChartId[t] = findV( int( shell.idx[t * 3] ) );
	std::vector<int> texChartId( nPix, -1 );
	std::vector<qint8> texGeomN;
	if ( emitPbrm && outBentX && outBentY && outRmaos )
		texGeomN.assign( nPix * 3, 0 );
	struct TriUvBox { int minX, maxX, minY, maxY; float x0, y0, x1, y1, x2, y2, invA; bool valid; };
	std::vector<TriUvBox> boxes( nt );
	for ( size_t t = 0; t < nt; t++ ) {
		const unsigned int i0 = shell.idx[t * 3], i1 = shell.idx[t * 3 + 1], i2 = shell.idx[t * 3 + 2];
		const Vector2 & uv0 = shell.uv[i0], & uv1 = shell.uv[i1], & uv2 = shell.uv[i2];
		TriUvBox & b = boxes[t];
		b.x0 = uv0[0] * float( atlasW ); b.y0 = uv0[1] * float( atlasH );
		b.x1 = uv1[0] * float( atlasW ); b.y1 = uv1[1] * float( atlasH );
		b.x2 = uv2[0] * float( atlasW ); b.y2 = uv2[1] * float( atlasH );
		const float area = ( b.x1 - b.x0 ) * ( b.y2 - b.y0 ) - ( b.y1 - b.y0 ) * ( b.x2 - b.x0 );
		b.valid = std::fabs( area ) >= 1e-6f;
		b.invA = b.valid ? ( 1.0f / area ) : 0.0f;
		b.minX = qBound( 0, int( std::floor( std::min( b.x0, std::min( b.x1, b.x2 ) ) ) ) - 1, atlasW - 1 );
		b.maxX = qBound( 0, int( std::ceil( std::max( b.x0, std::max( b.x1, b.x2 ) ) ) ) + 1, atlasW - 1 );
		b.minY = qBound( 0, int( std::floor( std::min( b.y0, std::min( b.y1, b.y2 ) ) ) ) - 1, atlasH - 1 );
		b.maxY = qBound( 0, int( std::ceil( std::max( b.y0, std::max( b.y1, b.y2 ) ) ) ) + 1, atlasH - 1 );
	}

	// Partition output image into disjoint horizontal row bands [yStart, yEnd) -> ZERO data races!
	const unsigned int nThreads = std::max( 1u, std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( atlasH ) ) );
	const bool hasCageNrm = ( shell.cageNrm.size() == shell.pos.size() );
	const bool hasTriSrcCluster = ( triSrcCluster && triSrcCluster->size() == nt );
	const bool hasTriXesp = ( triXesp && triXesp->size() == nt );
	std::atomic<quint64> hitCount{ 0 }, covCount{ 0 }, decalPrioCount{ 0 }, bidirCount{ 0 }, bakeOnlyHitCount{ 0 }, litPxCount{ 0 }, bentPxCount{ 0 }, metalPxCount{ 0 }, isoHitCount{ 0 }, blendPxCount{ 0 }, skewClampCount{ 0 }, toksvigPxCount{ 0 }, frontRejCount{ 0 }, matSsaaPxCount{ 0 }, missFbCount{ 0 };
	std::atomic<quint64> bentAoFixedSum{ 0 };
	std::atomic<qint64> lightNsTotal{ 0 }, bentNsTotal{ 0 };
	const bool evalLights = ( outEmis && chunkLights && !chunkLights->empty() );
	const bool evalBent = ( emitPbrm && outBentX && outBentY && outRmaos );
	const bool useVkBent = ( vkScene != nullptr && evalBent );
	std::vector<std::vector<HlodVkTexelIn>> bandVkIn;
	std::vector<std::vector<quint32>> bandVkPix;
	if ( useVkBent ) {
		bandVkIn.resize( nThreads );
		bandVkPix.resize( nThreads );
	}
	// Wave 158B (#11): HDR perceptual emissive helpers matching HLODCommon.hlsli LodhDecodeEmissive (enc*enc*4.0)
	auto encodeHdrEmis = []( float lin ) -> quint8 {
		const float enc = std::sqrt( qBound( 0.0f, lin * 0.25f, 1.0f ) );
		return quint8( qBound( 0, int( enc * 255.0f + 0.5f ), 255 ) );
	};
	auto decodeHdrEmis = []( quint8 b ) -> float {
		const float f = float( b ) * ( 1.0f / 255.0f );
		return f * f * 4.0f;
	};
	// Wave 142A: 24-ray Fibonacci golden-angle cosine-weighted hemisphere directions in local tangent space
	float hemiDirs[24][3];
	for ( int k = 0; k < 24; k++ ) {
		const float r2 = ( float( k ) + 0.5f ) * ( 1.0f / 24.0f );
		const float r = std::sqrt( r2 );
		const float phi = float( k ) * 2.39996323f;
		hemiDirs[k][0] = r * std::cos( phi );
		hemiDirs[k][1] = r * std::sin( phi );
		hemiDirs[k][2] = std::sqrt( std::max( 0.0f, 1.0f - r2 ) );
	}

	// Wave 158B (#8) + 158E: Per-vertex adaptive auto-cage distance (Marmoset-style anti-bleed in tight alleys/courtyards).
	// Cast 1 outward probe ray per shell vertex along +cageN; ignore probe hits closer than 0.5 * voxelSize
	// (same-wall trim/ledges/greebles), and if it hits a real opposing wall (dot(hitN, cageN) < -0.25),
	// clamp cageMaxOut[v] = clamp(0.45 * oppHitDist, 0.75 * voxelSize, outerOffset).
	const float minCageOut = voxelSize * 0.75f;
	const float minOppHitDist = voxelSize * 0.50f;
	std::vector<float> cageMaxOut( nShellVerts, outerOffset );
	const bool vkRtReady = ( vkScene != nullptr && hlodVkHasRt() );
	if ( nShellVerts > 0 ) {
		const float probeStartOff = minOppHitDist;
		const float probeMaxT = outerOffset * 2.5f;
		bool didVkProbe = false;
		if ( vkRtReady ) {
			std::vector<HlodVkPrimaryRay> pRays( nShellVerts );
			std::vector<HlodVkPrimaryHit> pHits( nShellVerts );
			for ( size_t v = 0; v < nShellVerts; v++ ) {
				Vector3 cn = hasCageNrm ? shell.cageNrm[v] : shell.nrm[v];
				const float cl = cn.length();
				if ( cl > 1e-6f ) cn *= ( 1.0f / cl ); else cn = Vector3( 0, 0, 1 );
				const Vector3 po = shell.pos[v] + cn * probeStartOff;
				pRays[v] = { po[0], po[1], po[2], 0.0f, cn[0], cn[1], cn[2], probeMaxT };
			}
			if ( hlodVkTracePrimaryBatch( vkScene, pRays.data(), int( nShellVerts ), pHits.data() ) ) {
				didVkProbe = true;
				for ( size_t v = 0; v < nShellVerts; v++ ) {
					const int ti = pHits[v].triIdx;
					if ( ti >= 0 && size_t( ti ) < bvh.tris.size() && pHits[v].t > 1e-4f ) {
						const float oppDist = pHits[v].t + probeStartOff;
						const Vector3 cn( pRays[v].dx, pRays[v].dy, pRays[v].dz );
						if ( oppDist >= minOppHitDist && Vector3::dotproduct( bvh.tris[size_t( ti )].faceN, cn ) < -0.25f ) {
							cageMaxOut[v] = qBound( minCageOut, 0.45f * oppDist, outerOffset );
						}
					}
				}
			}
		}
		if ( !didVkProbe ) {
			auto probeRange = [&]( size_t v0, size_t v1 ) {
				for ( size_t v = v0; v < v1; v++ ) {
					Vector3 cn = hasCageNrm ? shell.cageNrm[v] : shell.nrm[v];
					const float cl = cn.length();
					if ( cl > 1e-6f ) cn *= ( 1.0f / cl ); else cn = Vector3( 0, 0, 1 );
					const Vector3 po = shell.pos[v] + cn * probeStartOff;
					int ti = -1; float ht = 0.0f, hu = 0.0f, hv = 0.0f;
					if ( bvh.intersectRay( po, cn, probeMaxT, ti, ht, hu, hv ) && ti >= 0 && size_t( ti ) < bvh.tris.size() && ht > 1e-4f ) {
						const float oppDist = ht + probeStartOff;
						if ( oppDist >= minOppHitDist && Vector3::dotproduct( bvh.tris[size_t( ti )].faceN, cn ) < -0.25f ) {
							cageMaxOut[v] = qBound( minCageOut, 0.45f * oppDist, outerOffset );
						}
					}
				}
			};
			if ( nThreads <= 1U || nShellVerts < 512 ) {
				probeRange( 0, nShellVerts );
			} else {
				std::vector<std::thread> pw;
				pw.reserve( nThreads );
				for ( unsigned int ti = 0; ti < nThreads; ti++ ) {
					const size_t v0 = nShellVerts * ti / nThreads;
					const size_t v1 = nShellVerts * ( ti + 1 ) / nThreads;
					if ( v0 < v1 ) pw.emplace_back( probeRange, v0, v1 );
				}
				for ( auto & th : pw ) th.join();
			}
		}
	}

	QElapsedTimer tBake;
	tBake.start();

	// Wave 158B (#7) + 158E: Phase A — Parallel row-band conservative pixel-space triangle coverage rasterization!
	// Exact 0.55px edge dilation (via edgeLen * |invA|, clamped to tight vertex AABB + 0.55px) captures all thin
	// UV slivers (scaffolding/beams/trims) without large-triangle overhang, while pixStrict prevents fringe pixels
	// from ever overwriting strictly interior pixels of adjacent triangles/charts.
	std::vector<int> pixTri( nPix, -1 );
	{
		std::vector<quint8> pixStrict( nPix, 0 );
		auto rastBand = [&]( int yStart, int yEnd ) {
			for ( size_t t = 0; t < nt; t++ ) {
				const TriUvBox & b = boxes[t];
				if ( b.maxY < yStart || b.minY >= yEnd )
					continue;
				const int py0 = std::max( b.minY, yStart );
				const int py1 = std::min( b.maxY, yEnd - 1 );
				const int cPx = qBound( 0, int( std::floor( ( b.x0 + b.x1 + b.x2 ) * ( 1.0f / 3.0f ) ) ), atlasW - 1 );
				const int cPy = qBound( 0, int( std::floor( ( b.y0 + b.y1 + b.y2 ) * ( 1.0f / 3.0f ) ) ), atlasH - 1 );
				const float triMinX = std::min( b.x0, std::min( b.x1, b.x2 ) ) - 0.55f;
				const float triMaxX = std::max( b.x0, std::max( b.x1, b.x2 ) ) + 0.55f;
				const float triMinY = std::min( b.y0, std::min( b.y1, b.y2 ) ) - 0.55f;
				const float triMaxY = std::max( b.y0, std::max( b.y1, b.y2 ) ) + 0.55f;
				float eps0 = 0.0f, eps1 = 0.0f, eps2 = 0.0f;
				if ( b.valid ) {
					const float absInvA = std::fabs( b.invA );
					const float len12 = std::hypot( b.x2 - b.x1, b.y2 - b.y1 );
					const float len20 = std::hypot( b.x0 - b.x2, b.y0 - b.y2 );
					const float len01 = std::hypot( b.x1 - b.x0, b.y1 - b.y0 );
					eps0 = -0.55f * len12 * absInvA;
					eps1 = -0.55f * len20 * absInvA;
					eps2 = -0.55f * len01 * absInvA;
				}
				for ( int py = py0; py <= py1; py++ ) {
					const float fyC = float( py ) + 0.5f;
					const bool yInPad = ( fyC >= triMinY && fyC <= triMaxY );
					for ( int px = b.minX; px <= b.maxX; px++ ) {
						const float fxC = float( px ) + 0.5f;
						bool strictIn = false;
						bool consIn = false;
						if ( b.valid && yInPad && fxC >= triMinX && fxC <= triMaxX ) {
							const float wc0 = ( ( b.x1 - fxC ) * ( b.y2 - fyC ) - ( b.y1 - fyC ) * ( b.x2 - fxC ) ) * b.invA;
							const float wc1 = ( ( b.x2 - fxC ) * ( b.y0 - fyC ) - ( b.y2 - fyC ) * ( b.x0 - fxC ) ) * b.invA;
							const float wc2 = 1.0f - wc0 - wc1;
							strictIn = ( wc0 >= 0.0f && wc1 >= 0.0f && wc2 >= 0.0f );
							consIn = strictIn || ( wc0 >= eps0 && wc1 >= eps1 && wc2 >= eps2 );
						}
						const size_t idx = size_t( py ) * size_t( atlasW ) + size_t( px );
						if ( strictIn ) {
							pixTri[idx] = int( t );
							pixStrict[idx] = 1;
						} else if ( !pixStrict[idx] && ( consIn || ( px == cPx && py == cPy && pixTri[idx] < 0 ) ) ) {
							pixTri[idx] = int( t );
						}
					}
				}
			}
		};
		std::vector<std::thread> rWorkers;
		rWorkers.reserve( nThreads );
		for ( unsigned int i = 0; i < nThreads; i++ ) {
			const int y0 = int( ( size_t( atlasH ) * i ) / nThreads );
			const int y1 = int( ( size_t( atlasH ) * ( i + 1 ) ) / nThreads );
			if ( y0 < y1 ) rWorkers.emplace_back( rastBand, y0, y1 );
		}
		for ( auto & w : rWorkers ) w.join();
	}

	std::vector<quint32> covPixels;
	covPixels.reserve( nPix * 3 / 4 );
	for ( size_t idx = 0; idx < nPix; idx++ ) {
		if ( pixTri[idx] >= 0 )
			covPixels.push_back( quint32( idx ) );
	}
	covCount.store( quint64( covPixels.size() ), std::memory_order_relaxed );

	// Wave 131: Rotated-Grid 8x N-rooks stratified SSAA (sharp thin mullions, brick mortar & lettering)
	static const float kSub[8][2] = {
		{ 0.0625f, 0.4375f }, { 0.1875f, 0.8125f }, { 0.3125f, 0.1875f }, { 0.4375f, 0.5625f },
		{ 0.5625f, 0.9375f }, { 0.6875f, 0.3125f }, { 0.8125f, 0.6875f }, { 0.9375f, 0.0625f }
	};
	constexpr float kMaxSkewCos = 0.9510565f; // cos(18 deg)
	constexpr float kMaxSkewSin = 0.3090170f; // sin(18 deg)

	// Wave 158B (#7): Phase B — Process covered pixels in 128K-pixel slices (1M rays/slice = <=48 MB RAM)
	// using Vulkan 1.2 VK_KHR_ray_query (hlodVkTracePrimaryBatch) for primary closest-hit queries + lossless CPU fallback!
	quint64 vkRtRaysTotal = 0;
	std::atomic<quint64> vkRtHitsTotal{ 0 };
	qint64 vkRtMsTotal = 0;
	constexpr size_t kSlicePix = 131072ULL; // 128K pixels * 8 SSAA = 1,048,576 rays (1 exact GPU batch!)
	std::vector<HlodVkPrimaryRay> sliceRays;
	std::vector<HlodVkPrimaryHit> sliceHits;
	bool useVkPrimary = vkRtReady;
	if ( useVkPrimary && !covPixels.empty() ) {
		const size_t cap = std::min( kSlicePix, covPixels.size() ) * 8ULL;
		sliceRays.resize( cap );
		sliceHits.resize( cap );
	}

	for ( size_t sStart = 0; sStart < covPixels.size(); sStart += kSlicePix ) {
		const size_t sCnt = std::min( kSlicePix, covPixels.size() - sStart );
		bool sliceHasVk = false;
		if ( useVkPrimary ) {
			const size_t nSliceRays = sCnt * 8ULL;
			auto buildRaysRange = [&]( size_t k0, size_t k1 ) {
				for ( size_t k = k0; k < k1; k++ ) {
					const size_t idx = size_t( covPixels[sStart + k] );
					const int py = int( idx / size_t( atlasW ) );
					const int px = int( idx % size_t( atlasW ) );
					const size_t t = size_t( pixTri[idx] );
					const TriUvBox & b = boxes[t];
					const unsigned int i0 = shell.idx[t * 3], i1 = shell.idx[t * 3 + 1], i2 = shell.idx[t * 3 + 2];
					const int wantCl = hasTriSrcCluster ? (*triSrcCluster)[t] : -1;
					const bool isDirectTri = ( clusterIsDirect && wantCl >= 0
						&& size_t( wantCl ) < clusterIsDirect->size()
						&& (*clusterIsDirect)[size_t( wantCl )] != 0 );
					for ( int sIdx = 0; sIdx < 8; sIdx++ ) {
						float w0 = 1.0f / 3.0f, w1 = 1.0f / 3.0f, w2 = 1.0f / 3.0f;
						if ( b.valid ) {
							const float fx = float( px ) + kSub[sIdx][0];
							const float fy = float( py ) + kSub[sIdx][1];
							w0 = ( ( b.x1 - fx ) * ( b.y2 - fy ) - ( b.y1 - fy ) * ( b.x2 - fx ) ) * b.invA;
							w1 = ( ( b.x2 - fx ) * ( b.y0 - fy ) - ( b.y2 - fy ) * ( b.x0 - fx ) ) * b.invA;
							w0 = qBound( 0.0f, w0, 1.0f );
							w1 = qBound( 0.0f, w1, 1.0f - w0 );
							w2 = std::max( 0.0f, 1.0f - w0 - w1 );
						}
						const Vector3 P = shell.pos[i0] * w0 + shell.pos[i1] * w1 + shell.pos[i2] * w2;
						Vector3 N = shell.nrm[i0] * w0 + shell.nrm[i1] * w1 + shell.nrm[i2] * w2;
						if ( N.length() > 1e-6f ) N.normalize(); else N = Vector3( 0, 0, 1 );
						Vector3 cageN = hasCageNrm
							? ( shell.cageNrm[i0] * w0 + shell.cageNrm[i1] * w1 + shell.cageNrm[i2] * w2 )
							: N;
						if ( cageN.length() > 1e-6f ) cageN.normalize(); else cageN = N;
						Vector3 rayN = cageN;
						const float dotNC = Vector3::dotproduct( N, cageN );
						if ( dotNC < kMaxSkewCos ) {
							Vector3 tang = cageN - N * dotNC;
							const float tl = tang.length();
							if ( tl > 1e-6f ) {
								rayN = N * kMaxSkewCos + tang * ( kMaxSkewSin / tl );
								rayN.normalize();
							} else {
								rayN = N;
							}
						}
						const float adaptOut = cageMaxOut[i0] * w0 + cageMaxOut[i1] * w1 + cageMaxOut[i2] * w2;
						const float useOut = isDirectTri ? std::min( 4.0f, adaptOut ) : adaptOut;
						const float useMaxT = isDirectTri ? 12.0f : inwardMaxT;
						const Vector3 ro = P + rayN * useOut;
						sliceRays[k * 8ULL + size_t( sIdx )] = { ro[0], ro[1], ro[2], 0.0f, -rayN[0], -rayN[1], -rayN[2], useMaxT };
					}
				}
			};
			if ( nThreads <= 1U || sCnt < 512 ) {
				buildRaysRange( 0, sCnt );
			} else {
				std::vector<std::thread> bw;
				bw.reserve( nThreads );
				for ( unsigned int ti = 0; ti < nThreads; ti++ ) {
					const size_t k0 = sCnt * ti / nThreads;
					const size_t k1 = sCnt * ( ti + 1 ) / nThreads;
					if ( k0 < k1 ) bw.emplace_back( buildRaysRange, k0, k1 );
				}
				for ( auto & th : bw ) th.join();
			}
			QElapsedTimer tVkP;
			tVkP.start();
			if ( hlodVkTracePrimaryBatch( vkScene, sliceRays.data(), int( nSliceRays ), sliceHits.data() ) ) {
				sliceHasVk = true;
				vkRtRaysTotal += quint64( nSliceRays );
				vkRtMsTotal += tVkP.elapsed();
			} else {
				useVkPrimary = false;
			}
		}

		auto shadeRange = [&]( unsigned int bandId, size_t k0, size_t k1 ) {
			quint64 localHit = 0, localDecalPrio = 0, localBidir = 0, localBakeOnlyHits = 0, localLitPx = 0, localBentPx = 0, localMetalPx = 0, localIsoHits = 0, localBlendPx = 0, localSkewClamped = 0, localToksvigPx = 0, localFrontRej = 0, localMatSsaaPx = 0, localVkRtHits = 0, localMissFb = 0;
			double localBentAoSum = 0.0;
			qint64 localLightMs = 0, localBentNs = 0;
			struct SubSample {
				float r, g, bl, a, nx, ny, nz, tokNx, tokNy, tokNz, spec, rough, ao, metal, specW, er, eg, eb, rr, rg, rb, luma;
				float hpPx, hpPy, hpPz, hpNx, hpNy, hpNz;
				quint8 macroCls = 0;
				bool ok = false;
			};
			auto sampleHitTri = [&]( int hTri, float hU, float hV, const Vector3 & shN, const Vector3 & shB, const Vector3 & shT,
				unsigned int vi0, unsigned int vi1, unsigned int vi2, float bw0, float bw1, float bw2,
				bool directTri, int blTri, float blU, float blV, float blA, SubSample & outSub )
			{
				const SrcTri & st = bvh.tris[size_t( hTri )];
				const SrcMaterial & sm = mats[size_t( st.matId )];
				const float hw0 = std::max( 0.0f, 1.0f - hU - hV );
				const float su = st.uv[0][0] * hw0 + st.uv[1][0] * hU + st.uv[2][0] * hV;
				const float sv = st.uv[0][1] * hw0 + st.uv[1][1] * hU + st.uv[2][1] * hV;

				float r = 0.5f, g = 0.5f, bl = 0.5f, alpha = 1.0f;
				const Vector3 vc = st.useVCol ? ( st.col[0] * hw0 + st.col[1] * hU + st.col[2] * hV ) : Vector3( 1, 1, 1 );
				if ( sm.diff ) {
					const FloatVector4 c = sm.diff->getPixelT( su, sv, sampleMip );
					r = c[0]; g = c[1]; bl = c[2];
					// Wave 153 + 157: preserve cutout opacity on alpha-tested direct hits AND thin fence/railing hits
					// (never punch holes through solid walls hit via decal/BakeOnly overlays)
					if ( sm.isAlphaTest && ( directTri || ( !sm.isDecal && st.category != 3 ) ) )
						alpha = qBound( 0.0f, c[3], 1.0f );
					if ( sm.g2pFlag && sm.g2p ) {
						// res/shaders/fo4_default.frag:808 AND renderer.cpp:2745: sample GreyscaleMap with
						// CLAMP_S_CLAMP_T (getPixelBC, NOT wrapping getPixelT which wrapped palV=1.0 -> 0.0!).
						const float gs = qBound( 0.0f, g, 1.0f );
						const float palV = qBound( 0.0f, st.useVCol ? ( sm.g2pScale * vc[0] ) : sm.g2pScale, 1.0f );
						const FloatVector4 pc = sm.g2p->getPixelBC( gs, palV, 0 );
						r = pc[0]; g = pc[1]; bl = pc[2];
					} else if ( st.useVCol ) {
						r *= vc[0]; g *= vc[1]; bl *= vc[2];
					}
				} else if ( st.useVCol ) {
					r *= vc[0]; g *= vc[1]; bl *= vc[2];
				}
				float vertAo = 1.0f;
				if ( shell.ao.size() == shell.pos.size() ) {
					vertAo = shell.ao[vi0] * bw0 + shell.ao[vi1] * bw1 + shell.ao[vi2] * bw2;
					if ( !emitPbrm ) {
						// Legacy FO4 _d/_n/_s: bake subtle exterior AO into albedo; .pbrm keeps BaseColor clean
						// and writes dedicated AO into RMAOS.B so real-time RTXGI/GTAO never double-darkens!
						r *= vertAo; g *= vertAo; bl *= vertAo;
					}
				}

				Vector3 srcN = st.n[0] * hw0 + st.n[1] * hU + st.n[2] * hV;
				if ( srcN.length() > 1e-6f ) srcN.normalize(); else srcN = shN;
				if ( sm.nrm ) {
					const FloatVector4 nc = sm.nrm->getPixelT( su, sv, sampleMip );
					const unsigned char fmt = sm.nrm->getDXGIFormat();
					const bool isSnorm = ( fmt == 0x54 || fmt == 0x33 );
					const float nx = isSnorm ? qBound( -1.0f, nc[0], 1.0f ) : ( nc[0] * 2.0f - 1.0f );
					const float ny = isSnorm ? qBound( -1.0f, nc[1], 1.0f ) : ( nc[1] * 2.0f - 1.0f );
					const float nz = std::sqrt( std::max( 0.0f, 1.0f - nx * nx - ny * ny ) );
					Vector3 srcB = st.b[0] * hw0 + st.b[1] * hU + st.b[2] * hV;
					srcB = srcB - srcN * Vector3::dotproduct( srcB, srcN );
					if ( srcB.length() > 1e-6f ) {
						srcB.normalize();
						Vector3 srcT = st.t[0] * hw0 + st.t[1] * hU + st.t[2] * hV;
						srcT = srcT - srcN * Vector3::dotproduct( srcT, srcN ) - srcB * Vector3::dotproduct( srcT, srcB );
						if ( srcT.length() > 1e-6f ) srcT.normalize();
						else { srcT = Vector3::crossproduct( srcN, srcB ); srcT.normalize(); }
						srcN = srcB * nx + srcT * ny + srcN * nz;
						srcN.normalize();
					}
				}
				// Damp tangent-space normal perturbation smoothly toward flat (0,0,1) on steep grazing hits
				// (dot(shellN, worldSrcN) < 0.35) so PBR lighting never produces dark edge smudges.
				const float rawDotN = Vector3::dotproduct( srcN, shN );
				const float nrmFade = qBound( 0.0f, rawDotN / 0.35f, 1.0f );
				const float outBx = qBound( -1.0f, Vector3::dotproduct( srcN, shB ) * nrmFade, 1.0f );
				const float outTy = qBound( -1.0f, Vector3::dotproduct( srcN, shT ) * nrmFade, 1.0f );
				const float outNz = std::sqrt( std::max( 0.01f, 1.0f - outBx * outBx - outTy * outTy ) );

				float rough = isFo76 ? qBound( 0.05f, 1.0f - sm.smoothness * 0.8f, 0.98f ) : 0.82f;
				float ao = 1.0f, metal = 0.0f, specW = 1.0f;
				float spec = isFo76 ? qBound( 0.0f, 0.5f * sm.specMult, 1.0f ) : 0.12f;
				float rr = 0.24f, rg = 0.24f, rb = 0.24f;
				if ( sm.isPbrm ) {
					rough = sm.roughConst; metal = sm.metalConst; ao = sm.aoConst; specW = sm.specWConst;
					if ( sm.rmaos ) {
						const FloatVector4 rc = sm.rmaos->getPixelT( su, sv, sampleMip );
						if ( !sm.ovRough ) rough = qBound( 0.05f, rc[0], 0.98f );
						if ( !sm.ovMetal ) metal = qBound( 0.0f, rc[1], 1.0f );
						if ( !sm.ovAo )    ao    = qBound( 0.0f, rc[2], 1.0f );
						if ( !sm.ovSpecW ) specW = qBound( 0.0f, rc[3], 1.0f );
					}
					spec = qBound( 0.0f, specW * 0.5f, 1.0f );
				} else if ( sm.spec ) {
					const FloatVector4 sc = sm.spec->getPixelT( su, sv, sampleMip );
					if ( sm.isFo76Lighting ) {
						rough = sc[0]; ao = sc[1]; metal = sc[2];
					} else {
						spec = qBound( 0.0f, sc[0] * sm.specMult, 1.0f );
						rough = qBound( 0.05f, 1.0f - sc[1] * sm.smoothness, 0.98f );
						if ( emitPbrm && sm.isLegacyMetal && spec > 0.35f )
							metal = qBound( 0.0f, ( spec - 0.30f ) * 1.4f, 0.90f );
						else if ( spec > 0.65f && rough < 0.45f )
							metal = qBound( 0.0f, ( spec - 0.65f ) * 2.2f, 0.85f );
						specW = qBound( 0.15f, spec * 1.25f, 1.0f );
					}
				}
				ao = qBound( 0.0f, ao * vertAo, 1.0f );
				float er = 0.0f, eg = 0.0f, eb = 0.0f;
				if ( sm.ownEmit && sm.emitMult > 1e-4f ) {
					float gr = 1.0f, gg = 1.0f, gb = 1.0f;
					if ( sm.glow ) {
						const FloatVector4 gc = sm.glow->getPixelT( su, sv, sampleMip );
						gr = gc[0]; gg = gc[1]; gb = gc[2];
					}
					er = qBound( 0.0f, gr * sm.emitColor[0] * sm.emitMult, 4.0f );
					eg = qBound( 0.0f, gg * sm.emitColor[1] * sm.emitMult, 4.0f );
					eb = qBound( 0.0f, gb * sm.emitColor[2] * sm.emitMult, 4.0f );
				}
				if ( sm.refl ) {
					const FloatVector4 rc = sm.refl->getPixelT( su, sv, sampleMip );
					rr = rc[0]; rg = rc[1]; rb = rc[2];
				}
				// Wave 145B: Porter-Duff 'over' alpha compositing for semi-transparent decals/buntings
				if ( blTri >= 0 && blA > 0.05f && size_t( blTri ) < bvh.tris.size() ) {
					const SrcTri & btr = bvh.tris[size_t( blTri )];
					if ( btr.matId >= 0 && size_t( btr.matId ) < mats.size() && mats[size_t( btr.matId )].diff ) {
						const float bbw0 = std::max( 0.0f, 1.0f - blU - blV );
						const float bsu = btr.uv[0][0] * bbw0 + btr.uv[1][0] * blU + btr.uv[2][0] * blV;
						const float bsv = btr.uv[0][1] * bbw0 + btr.uv[1][1] * blU + btr.uv[2][1] * blV;
						const FloatVector4 bc = mats[size_t( btr.matId )].diff->getPixelT( bsu, bsv, sampleMip );
						const float oa = qBound( 0.0f, blA, 1.0f );
						r = r * ( 1.0f - oa ) + bc[0] * oa;
						g = g * ( 1.0f - oa ) + bc[1] * oa;
						bl = bl * ( 1.0f - oa ) + bc[2] * oa;
						localBlendPx++;
					}
				}
				const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * bl;
				const quint8 subMacroCls = ( st.category == 1 ) ? 3U : ( ( metal >= 0.40f ) ? 2U : sm.macroClass );
				const Vector3 hpP = st.p[0] * hw0 + st.p[1] * hU + st.p[2] * hV;
				Vector3 hpN = st.n[0] * hw0 + st.n[1] * hU + st.n[2] * hV;
				if ( hpN.length() > 1e-6f ) hpN.normalize(); else hpN = shN;
				if ( Vector3::dotproduct( hpN, shN ) < 0.0f ) hpN = -hpN;
				outSub = { r, g, bl, alpha, outBx, outTy, outNz, srcN[0], srcN[1], srcN[2], spec, rough, ao, metal, specW, er, eg, eb, rr, rg, rb, luma,
					hpP[0], hpP[1], hpP[2], hpN[0], hpN[1], hpN[2], subMacroCls, true };
			};
			for ( size_t k = k0; k < k1; k++ ) {
				const size_t idx = size_t( covPixels[sStart + k] );
				const int py = int( idx / size_t( atlasW ) );
				const int px = int( idx % size_t( atlasW ) );
				const float fxC = float( px ) + 0.5f;
				const float fyC = float( py ) + 0.5f;
				const size_t t = size_t( pixTri[idx] );
				const TriUvBox & b = boxes[t];
				const unsigned int i0 = shell.idx[t * 3], i1 = shell.idx[t * 3 + 1], i2 = shell.idx[t * 3 + 2];

				SubSample subs[8];
				float maxSubLuma = 0.0f;

				for ( int sIdx = 0; sIdx < 8; sIdx++ ) {
					float w0 = 1.0f / 3.0f, w1 = 1.0f / 3.0f, w2 = 1.0f / 3.0f;
					if ( b.valid ) {
						const float fx = float( px ) + kSub[sIdx][0];
						const float fy = float( py ) + kSub[sIdx][1];
						w0 = ( ( b.x1 - fx ) * ( b.y2 - fy ) - ( b.y1 - fy ) * ( b.x2 - fx ) ) * b.invA;
						w1 = ( ( b.x2 - fx ) * ( b.y0 - fy ) - ( b.y2 - fy ) * ( b.x0 - fx ) ) * b.invA;
						w0 = qBound( 0.0f, w0, 1.0f );
						w1 = qBound( 0.0f, w1, 1.0f - w0 );
						w2 = std::max( 0.0f, 1.0f - w0 - w1 );
					}

					const Vector3 P = shell.pos[i0] * w0 + shell.pos[i1] * w1 + shell.pos[i2] * w2;
					Vector3 N = shell.nrm[i0] * w0 + shell.nrm[i1] * w1 + shell.nrm[i2] * w2;
					if ( N.length() > 1e-6f ) N.normalize(); else N = Vector3( 0, 0, 1 );
					Vector3 B = shell.bitan[i0] * w0 + shell.bitan[i1] * w1 + shell.bitan[i2] * w2;
					B = B - N * Vector3::dotproduct( B, N );
					if ( B.length() > 1e-6f ) B.normalize();
					else {
						const Vector3 up = ( std::fabs( N[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
						B = Vector3::crossproduct( up, N ); B.normalize();
					}
					Vector3 T = shell.tang[i0] * w0 + shell.tang[i1] * w1 + shell.tang[i2] * w2;
					T = T - N * Vector3::dotproduct( T, N ) - B * Vector3::dotproduct( T, B );
					if ( T.length() > 1e-6f ) T.normalize();
					else { T = Vector3::crossproduct( N, B ); T.normalize(); }

					Vector3 cageN = hasCageNrm
						? ( shell.cageNrm[i0] * w0 + shell.cageNrm[i1] * w1 + shell.cageNrm[i2] * w2 )
						: N;
					if ( cageN.length() > 1e-6f ) cageN.normalize(); else cageN = N;

					// Wave 146: Marmoset Auto Anti-Skew — clamp welded cageN within 18 deg of flat face normal N
					Vector3 rayN = cageN;
					const float dotNC = Vector3::dotproduct( N, cageN );
					if ( dotNC < kMaxSkewCos ) {
						Vector3 tang = cageN - N * dotNC;
						const float tl = tang.length();
						if ( tl > 1e-6f ) {
							rayN = N * kMaxSkewCos + tang * ( kMaxSkewSin / tl );
							rayN.normalize();
						} else {
							rayN = N;
						}
						localSkewClamped++;
					}

					int hitTri = -1;
					float hu = 0.0f, hv = 0.0f;
					bool usedDecalPrio = false;
					bool usedBakeOnly = false;
					bool usedIso = false;
					bool usedDeepInward = false;
					int blendTri = -1;
					float blendU = 0.0f, blendV = 0.0f, blendA = 0.0f;
					const int wantCl = hasTriSrcCluster ? (*triSrcCluster)[t] : -1;
					const quint64 wantXk = hasTriXesp ? (*triXesp)[t] : 0ULL;
					const bool isDirectTri = ( clusterIsDirect && wantCl >= 0
						&& size_t( wantCl ) < clusterIsDirect->size()
						&& (*clusterIsDirect)[size_t( wantCl )] != 0 );
					const float adaptOut = cageMaxOut[i0] * w0 + cageMaxOut[i1] * w1 + cageMaxOut[i2] * w2;
					bool got = false;

					// Wave 158B (#7): Fast GPU RT primary-hit acceptance (zero CPU BVH walk when clean opaque front hit!)
					if ( sliceHasVk ) {
						const HlodVkPrimaryHit & gh = sliceHits[k * 8ULL + size_t( sIdx )];
						if ( gh.triIdx >= 0 && size_t( gh.triIdx ) < bvh.tris.size() ) {
							const SrcTri & gtr = bvh.tris[size_t( gh.triIdx )];
							const SrcMaterial & gsm = mats[size_t( gtr.matId )];
							const bool frontOk = ( Vector3::dotproduct( rayN, gtr.faceN ) > 0.20f );
							const bool isoOk = ( wantCl < 0 || gtr.clusterId == wantCl ) && ( wantXk == 0ULL || gtr.xespKey == wantXk );
							const bool opaqueDirectOk = !gsm.isAlphaTest && !gsm.isDecal && gtr.category != 3;
							if ( frontOk && isoOk && opaqueDirectOk ) {
								hitTri = gh.triIdx;
								hu = qBound( 0.0f, gh.u, 1.0f );
								hv = qBound( 0.0f, gh.v, 1.0f - hu );
								got = true;
								localVkRtHits++;
								if ( wantCl >= 0 )
									localIsoHits++;
							}
						}
					}
					if ( !got ) {
						if ( isDirectTri ) {
							const float localOuter = std::min( 4.0f, adaptOut );
							constexpr float localInward = 12.0f;
							got = bvh.intersectRayCastFromOutside( P, rayN, localOuter, localInward, hitTri, hu, hv, &mats, &usedDecalPrio, false, &usedBakeOnly, wantCl, wantXk, &usedIso, &blendTri, &blendU, &blendV, &blendA, true, &localFrontRej );
							if ( !got ) {
								got = bvh.intersectRayCastFromOutside( P, rayN, 2.5f, 10.0f, hitTri, hu, hv, &mats, &usedDecalPrio, true, &usedBakeOnly, wantCl, wantXk, &usedIso, &blendTri, &blendU, &blendV, &blendA, false, nullptr );
								if ( got )
									localBidir++;
							}
							if ( usedDecalPrio ) localDecalPrio++;
							if ( usedBakeOnly ) localBakeOnlyHits++;
							if ( usedIso ) localIsoHits++;
							if ( !got )
								got = bvh.nearestTriangleFrontBiased( P, rayN, 12.0f, hitTri, hu, hv );
						} else {
							got = bvh.intersectRayCastFromOutside( P, rayN, adaptOut, inwardMaxT, hitTri, hu, hv, &mats, &usedDecalPrio, false, &usedBakeOnly, wantCl, wantXk, &usedIso, &blendTri, &blendU, &blendV, &blendA );
							if ( !got ) {
								got = bvh.intersectRayCastFromOutside( P, rayN, 4.0f, inwardMaxT, hitTri, hu, hv, &mats, &usedDecalPrio, true, &usedBakeOnly, wantCl, wantXk, &usedIso, &blendTri, &blendU, &blendV, &blendA );
								if ( got )
									localBidir++;
							}
							// Wave 274B: Deep inward ray (up to 1024u = 4 modular bays) for sealed open doorways/archways/lobbies
							// (e.g. DecoMainA2x1ArchFull01 -> DecoMainA1x1DoorDouble01 384u behind) BEFORE sideways
							// nearestTriangleFrontBiased so open archways sample the real recessed interior wall instead
							// of a 45-deg Voronoi bowtie smeared from the 4 surrounding doorframe edges!
							if ( !got ) {
								const float deepInwardT = std::max( inwardMaxT * 8.0f, 1024.0f );
								got = bvh.intersectRayCastFromOutside( P, rayN, adaptOut, deepInwardT, hitTri, hu, hv, &mats, &usedDecalPrio, false, &usedBakeOnly, wantCl, wantXk, &usedIso, &blendTri, &blendU, &blendV, &blendA );
								if ( got )
									usedDeepInward = true;
							}
							if ( usedDecalPrio ) localDecalPrio++;
							if ( usedBakeOnly ) localBakeOnlyHits++;
							if ( usedIso ) localIsoHits++;
							if ( !got )
								got = bvh.nearestTriangleFrontBiased( P, rayN, std::min( inwardMaxT, voxelSize * 1.5f ), hitTri, hu, hv );
						}
					}
					if ( !got || hitTri < 0 ) {
						continue;
					}

						sampleHitTri( hitTri, hu, hv, N, B, T, i0, i1, i2, w0, w1, w2, isDirectTri, blendTri, blendU, blendV, blendA, subs[sIdx] );
						if ( usedDeepInward )
							subs[sIdx].ao *= 0.35f;
						maxSubLuma = std::max( maxSubLuma, subs[sIdx].luma );
					}

					float accR = 0, accG = 0, accBl = 0, accA = 0;
					float accNx = 0, accNy = 0, accNz = 0;
					float accTokNx = 0, accTokNy = 0, accTokNz = 0;
					float accSpec = 0, accRough = 0, accAo = 0, accMetal = 0, accSpecW = 0;
					float accEr = 0, accEg = 0, accEb = 0;
					float accRr = 0, accRg = 0, accRb = 0;
					float accHpPx = 0, accHpPy = 0, accHpPz = 0;
					float accHpNx = 0, accHpNy = 0, accHpNz = 0;
					// Wave 157: Material-Aware 8x SSAA (separate glossy < 0.35 vs matte >= 0.35 material accumulators)
					int gHits = 0, mHits = 0;
					int macroVotes[4] = { 0, 0, 0, 0 };
					float gRough = 0, gMetal = 0, gSpecW = 0, gSpec = 0, gNx = 0, gNy = 0, gNz = 0, gTokNx = 0, gTokNy = 0, gTokNz = 0;
					float mRough = 0, mMetal = 0, mSpecW = 0, mSpec = 0, mNx = 0, mNy = 0, mNz = 0, mTokNx = 0, mTokNy = 0, mTokNz = 0;
					int subHits = 0;
					for ( int sIdx = 0; sIdx < 8; sIdx++ ) {
						if ( !subs[sIdx].ok )
							continue;
						// Reject near-black grazing/seam outliers when neighbor sub-samples are bright
						if ( maxSubLuma > 0.12f && subs[sIdx].luma < 0.04f )
							continue;
						macroVotes[subs[sIdx].macroCls & 3U]++;
						accR += subs[sIdx].r; accG += subs[sIdx].g; accBl += subs[sIdx].bl; accA += subs[sIdx].a;
						accNx += subs[sIdx].nx; accNy += subs[sIdx].ny; accNz += subs[sIdx].nz;
						accTokNx += subs[sIdx].tokNx; accTokNy += subs[sIdx].tokNy; accTokNz += subs[sIdx].tokNz;
						accSpec += subs[sIdx].spec; accRough += subs[sIdx].rough;
						accAo += subs[sIdx].ao; accMetal += subs[sIdx].metal; accSpecW += subs[sIdx].specW;
						accEr += subs[sIdx].er; accEg += subs[sIdx].eg; accEb += subs[sIdx].eb;
						accRr += subs[sIdx].rr; accRg += subs[sIdx].rg; accRb += subs[sIdx].rb;
						accHpPx += subs[sIdx].hpPx; accHpPy += subs[sIdx].hpPy; accHpPz += subs[sIdx].hpPz;
						accHpNx += subs[sIdx].hpNx; accHpNy += subs[sIdx].hpNy; accHpNz += subs[sIdx].hpNz;
						if ( subs[sIdx].rough < 0.35f ) {
							gRough += subs[sIdx].rough; gMetal += subs[sIdx].metal; gSpecW += subs[sIdx].specW; gSpec += subs[sIdx].spec;
							gNx += subs[sIdx].nx; gNy += subs[sIdx].ny; gNz += subs[sIdx].nz;
							gTokNx += subs[sIdx].tokNx; gTokNy += subs[sIdx].tokNy; gTokNz += subs[sIdx].tokNz;
							gHits++;
						} else {
							mRough += subs[sIdx].rough; mMetal += subs[sIdx].metal; mSpecW += subs[sIdx].specW; mSpec += subs[sIdx].spec;
							mNx += subs[sIdx].nx; mNy += subs[sIdx].ny; mNz += subs[sIdx].nz;
							mTokNx += subs[sIdx].tokNx; mTokNy += subs[sIdx].tokNy; mTokNz += subs[sIdx].tokNz;
							mHits++;
						}
						subHits++;
					}

					// Wave 158E: Guaranteed 3D nearest-surface fallback for covered surface texels that missed all
					// 8 SSAA rays (GPU RT + CPU outward/inward + nearestTriangleFrontBiased). Prevents 2D UV dilation
					// smear blotches on simplified towers/scaffolding by sampling the real nearest 3D source triangle!
					if ( subHits == 0 ) {
						float fbW0 = 1.0f / 3.0f, fbW1 = 1.0f / 3.0f, fbW2 = 1.0f / 3.0f;
						if ( b.valid ) {
							fbW0 = ( ( b.x1 - fxC ) * ( b.y2 - fyC ) - ( b.y1 - fyC ) * ( b.x2 - fxC ) ) * b.invA;
							fbW1 = ( ( b.x2 - fxC ) * ( b.y0 - fyC ) - ( b.y2 - fyC ) * ( b.x0 - fxC ) ) * b.invA;
							fbW0 = qBound( 0.0f, fbW0, 1.0f );
							fbW1 = qBound( 0.0f, fbW1, 1.0f - fbW0 );
							fbW2 = std::max( 0.0f, 1.0f - fbW0 - fbW1 );
						}
						const Vector3 p3d = shell.pos[i0] * fbW0 + shell.pos[i1] * fbW1 + shell.pos[i2] * fbW2;
						Vector3 fbN = shell.nrm[i0] * fbW0 + shell.nrm[i1] * fbW1 + shell.nrm[i2] * fbW2;
						if ( fbN.length() > 1e-6f ) fbN.normalize(); else fbN = Vector3( 0, 0, 1 );
						Vector3 fbB = shell.bitan[i0] * fbW0 + shell.bitan[i1] * fbW1 + shell.bitan[i2] * fbW2;
						fbB = fbB - fbN * Vector3::dotproduct( fbB, fbN );
						if ( fbB.length() > 1e-6f ) fbB.normalize();
						else {
							const Vector3 up = ( std::fabs( fbN[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
							fbB = Vector3::crossproduct( up, fbN ); fbB.normalize();
						}
						Vector3 fbT = shell.tang[i0] * fbW0 + shell.tang[i1] * fbW1 + shell.tang[i2] * fbW2;
						fbT = fbT - fbN * Vector3::dotproduct( fbT, fbN ) - fbB * Vector3::dotproduct( fbT, fbB );
						if ( fbT.length() > 1e-6f ) fbT.normalize();
						else { fbT = Vector3::crossproduct( fbN, fbB ); fbT.normalize(); }
						const int fbWantCl = hasTriSrcCluster ? (*triSrcCluster)[t] : -1;
						const bool fbIsDirect = ( clusterIsDirect && fbWantCl >= 0
							&& size_t( fbWantCl ) < clusterIsDirect->size()
							&& (*clusterIsDirect)[size_t( fbWantCl )] != 0 );
						// Wave 158E: Progressive 3D nearest-surface radius ladder extending BEYOND inwardMaxT (4.25 * voxelSize):
						// Stage A (10*vox, same cluster, front-preferring): recessed skyscraper balconies/alcoves/scaffolding.
						// Stage B (24*vox, same cluster, tight closest-point): foundation skirts up to ~304u below building base.
						// Stage C (16*vox, unrestricted BVH, tight closest-point): final safety net for orphaned bridges/caps.
						int fbTri = -1;
						float fbU = 0.0f, fbV = 0.0f, fbD2 = 0.0f;
						Vector3 fbPt( 0, 0, 0 );
						bool fbGot = false;
						if ( fbWantCl >= 0 ) {
							fbGot = bvh.nearestTriangleFallback( p3d, fbN, 10.0f * voxelSize, fbWantCl, fbTri, fbU, fbV );
							if ( !fbGot )
								fbGot = bvh.nearestTriangle( p3d, 24.0f * voxelSize, fbTri, fbPt, fbU, fbV, fbD2, fbWantCl );
						}
						if ( !fbGot )
							fbGot = bvh.nearestTriangle( p3d, 16.0f * voxelSize, fbTri, fbPt, fbU, fbV, fbD2, -1 );
						if ( fbGot && fbTri >= 0 ) {
							SubSample fbSub{};
							sampleHitTri( fbTri, fbU, fbV, fbN, fbB, fbT, i0, i1, i2, fbW0, fbW1, fbW2, fbIsDirect, -1, 0.0f, 0.0f, 0.0f, fbSub );
							macroVotes[fbSub.macroCls & 3U]++;
							accR = fbSub.r; accG = fbSub.g; accBl = fbSub.bl; accA = fbSub.a;
							accNx = fbSub.nx; accNy = fbSub.ny; accNz = fbSub.nz;
							accTokNx = fbSub.tokNx; accTokNy = fbSub.tokNy; accTokNz = fbSub.tokNz;
							accSpec = fbSub.spec; accRough = fbSub.rough;
							accAo = fbSub.ao; accMetal = fbSub.metal; accSpecW = fbSub.specW;
							accEr = fbSub.er; accEg = fbSub.eg; accEb = fbSub.eb;
							accRr = fbSub.rr; accRg = fbSub.rg; accRb = fbSub.rb;
							accHpPx = fbSub.hpPx; accHpPy = fbSub.hpPy; accHpPz = fbSub.hpPz;
							accHpNx = fbSub.hpNx; accHpNy = fbSub.hpNy; accHpNz = fbSub.hpNz;
							subHits = 1;
							localMissFb++;
						}
					}
					if ( subHits == 0 )
						continue;
					localHit++;
					const float invH = 1.0f / float( subHits );
					outDiff[idx] = ( quint32( qBound( 0, int( accA * invH * 255.0f + 0.5f ), 255 ) ) << 24 )
						| ( quint32( qBound( 0, int( accR * invH * 255.0f + 0.5f ), 255 ) ) << 16 )
						| ( quint32( qBound( 0, int( accG * invH * 255.0f + 0.5f ), 255 ) ) << 8 )
						| quint32( qBound( 0, int( accBl * invH * 255.0f + 0.5f ), 255 ) );
					if ( outMacroClass ) {
						quint8 winCls = 0;
						int bestV = macroVotes[0];
						for ( int mc = 1; mc < 4; mc++ ) {
							if ( macroVotes[mc] > bestV ) { bestV = macroVotes[mc]; winCls = quint8( mc ); }
						}
						(*outMacroClass)[idx] = winCls;
					}

					float matNx = accNx, matNy = accNy, matNz = accNz;
					float matTokNx = accTokNx, matTokNy = accTokNy, matTokNz = accTokNz;
					float baseR = accRough * invH;
					float matMetal = accMetal * invH;
					float matSpecW = accSpecW * invH;
					float matSpec = accSpec * invH;
					int matTokHits = subHits;
					if ( gHits >= 2 && mHits >= 2 ) {
						// Straddling glossy/matte boundary: majority class wins (ties -> glossy so window panes stay crisp!)
						localMatSsaaPx++;
						const bool useGlossy = ( gHits >= mHits );
						matTokHits = useGlossy ? gHits : mHits;
						const float invCls = 1.0f / float( matTokHits );
						matNx = useGlossy ? gNx : mNx;
						matNy = useGlossy ? gNy : mNy;
						matNz = useGlossy ? gNz : mNz;
						matTokNx = useGlossy ? gTokNx : mTokNx;
						matTokNy = useGlossy ? gTokNy : mTokNy;
						matTokNz = useGlossy ? gTokNz : mTokNz;
						baseR = ( useGlossy ? gRough : mRough ) * invCls;
						matMetal = ( useGlossy ? gMetal : mMetal ) * invCls;
						matSpecW = ( useGlossy ? gSpecW : mSpecW ) * invCls;
						matSpec = ( useGlossy ? gSpec : mSpec ) * invCls;
					}

					const float nLen = std::sqrt( matNx * matNx + matNy * matNy + matNz * matNz );
					const float fNx = ( nLen > 1e-6f ) ? ( matNx / nLen ) : 0.0f;
					const float fNy = ( nLen > 1e-6f ) ? ( matNy / nLen ) : 0.0f;
					outNrmX[idx] = quint8( qBound( 0, int( ( fNx * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
					outNrmY[idx] = quint8( qBound( 0, int( ( fNy * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );

					// Wave 123 + 153 + 157: Toksvig / LEAN world-space normal-variance-to-roughness AA!
					// Prevents fake plastic sheen & shimmering specular aliasing on distant brick/concrete/metal.
					float effRough = baseR;
					if ( matTokHits >= 2 ) {
						const float invTok = 1.0f / float( matTokHits );
						const float lenN = qBound( 0.05f, std::sqrt( matTokNx * matTokNx + matTokNy * matTokNy + matTokNz * matTokNz ) * invTok, 1.0f );
						const float sig2 = std::min( 0.35f, ( 1.0f - lenN ) / lenN );
						if ( sig2 > 0.01f )
							localToksvigPx++;
						effRough = std::sqrt( qBound( 0.0f, baseR * baseR + sig2, 1.0f ) );
					}

					const quint8 sR = quint8( qBound( 0, int( matSpec * 255.0f + 0.5f ), 255 ) );
					const quint8 sG = quint8( qBound( 0, int( ( 1.0f - effRough ) * 255.0f + 0.5f ), 255 ) );
					outSpec[idx] = 0xFF000000U | ( quint32( sR ) << 16 ) | ( quint32( sG ) << 8 );
					outFo76L[idx] = 0xFF000000U
						| ( quint32( qBound( 0, int( effRough * 255.0f + 0.5f ), 255 ) ) << 16 )
						| ( quint32( qBound( 0, int( accAo * invH * 255.0f + 0.5f ), 255 ) ) << 8 )
						| quint32( qBound( 0, int( matMetal * 255.0f + 0.5f ), 255 ) );
					outFo76R[idx] = 0xFF000000U
						| ( quint32( qBound( 0, int( accRr * invH * 255.0f + 0.5f ), 255 ) ) << 16 )
						| ( quint32( qBound( 0, int( accRg * invH * 255.0f + 0.5f ), 255 ) ) << 8 )
						| quint32( qBound( 0, int( accRb * invH * 255.0f + 0.5f ), 255 ) );
					// Wave 138 + 141A + 145B: Texel-center position & tangent bases.
					// #983 fix: use welded cageNrm (Nc) ONLY for rayO/hemisphere sampling, and project bentWorld
					// onto (B_ren, T_ren) Gram-Schmidt orthogonalized against RENDERED shell.nrm (N_ren) so 90-deg
					// building corners have 0 deg bent-normal rotation relative to deferred_prepass.hlsl:2565!
					Vector3 Pc( 0, 0, 0 ), Nc( 0, 0, 1 ), Tc( 1, 0, 0 ), Bc( 0, 1, 0 );
					Vector3 Nren( 0, 0, 1 ), Bren( 1, 0, 0 ), Tren( 0, 1, 0 );
					if ( evalLights || evalBent ) {
						float cw0 = 1.0f / 3.0f, cw1 = 1.0f / 3.0f, cw2 = 1.0f / 3.0f;
						if ( b.valid ) {
							cw0 = ( ( b.x1 - fxC ) * ( b.y2 - fyC ) - ( b.y1 - fyC ) * ( b.x2 - fxC ) ) * b.invA;
							cw1 = ( ( b.x2 - fxC ) * ( b.y0 - fyC ) - ( b.y2 - fyC ) * ( b.x0 - fxC ) ) * b.invA;
							cw0 = qBound( 0.0f, cw0, 1.0f );
							cw1 = qBound( 0.0f, cw1, 1.0f - cw0 );
							cw2 = std::max( 0.0f, 1.0f - cw0 - cw1 );
						}
						// Wave 223: Marmoset-style AO ray origin on the ORIGINAL source geometry hit point (P_hp, N_hp)
						// instead of the coarse remeshed proxy shell.pos, so rays never start inside a building wall!
						Pc = Vector3( accHpPx * invH, accHpPy * invH, accHpPz * invH );
						Nren = shell.nrm[i0] * cw0 + shell.nrm[i1] * cw1 + shell.nrm[i2] * cw2;
						if ( Nren.length() > 1e-6f ) Nren.normalize(); else Nren = Vector3( 0, 0, 1 );
						Vector3 hpNAvg( accHpNx, accHpNy, accHpNz );
						if ( hpNAvg.length() > 1e-6f ) {
							hpNAvg.normalize();
							Nc = ( Vector3::dotproduct( hpNAvg, Nren ) >= 0.0f ) ? hpNAvg : Nren;
						} else {
							Nc = hasCageNrm
								? ( shell.cageNrm[i0] * cw0 + shell.cageNrm[i1] * cw1 + shell.cageNrm[i2] * cw2 )
								: Nren;
							if ( Nc.length() > 1e-6f ) Nc.normalize(); else Nc = Nren;
						}
						if ( evalBent ) {
							// Hemisphere sampling frame around cage normal Nc
							Bc = shell.bitan[i0] * cw0 + shell.bitan[i1] * cw1 + shell.bitan[i2] * cw2;
							Bc = Bc - Nc * Vector3::dotproduct( Bc, Nc );
							if ( Bc.length() > 1e-6f ) Bc.normalize();
							else {
								const Vector3 up = ( std::fabs( Nc[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
								Bc = Vector3::crossproduct( up, Nc ); Bc.normalize();
							}
							Tc = shell.tang[i0] * cw0 + shell.tang[i1] * cw1 + shell.tang[i2] * cw2;
							Tc = Tc - Nc * Vector3::dotproduct( Tc, Nc ) - Bc * Vector3::dotproduct( Tc, Bc );
							if ( Tc.length() > 1e-6f ) Tc.normalize();
							else { Tc = Vector3::crossproduct( Nc, Bc ); Tc.normalize(); }
							// Rendered tangent frame around shell.nrm Nren (exact shader decode frame!)
							Bren = shell.bitan[i0] * cw0 + shell.bitan[i1] * cw1 + shell.bitan[i2] * cw2;
							Bren = Bren - Nren * Vector3::dotproduct( Bren, Nren );
							if ( Bren.length() > 1e-6f ) Bren.normalize();
							else {
								const Vector3 up = ( std::fabs( Nren[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
								Bren = Vector3::crossproduct( up, Nren ); Bren.normalize();
							}
							Tren = shell.tang[i0] * cw0 + shell.tang[i1] * cw1 + shell.tang[i2] * cw2;
							Tren = Tren - Nren * Vector3::dotproduct( Tren, Nren ) - Bren * Vector3::dotproduct( Tren, Bren );
							if ( Tren.length() > 1e-6f ) Tren.normalize();
							else { Tren = Vector3::crossproduct( Nren, Bren ); Tren.normalize(); }
						}
					}

					const int triClForBake = hasTriSrcCluster ? (*triSrcCluster)[t] : -1;
					const bool isSharedP = ( clusterIsSharedProto && triClForBake >= 0
						&& size_t( triClForBake ) < clusterIsSharedProto->size()
						&& (*clusterIsSharedProto)[size_t( triClForBake )] != 0 );
					float finalAo = accAo * invH;
					if ( evalBent && useVkBent ) {
						// Wave 149A: Queue covered texel for batched Vulkan 1.2 + RT-core 24-ray bent normal / AO / lights!
						texGeomN[idx * 3 + 0] = qint8( qBound( -127, int( std::lround( Nren[0] * 127.0f ) ), 127 ) );
						texGeomN[idx * 3 + 1] = qint8( qBound( -127, int( std::lround( Nren[1] * 127.0f ) ), 127 ) );
						texGeomN[idx * 3 + 2] = qint8( qBound( -127, int( std::lround( Nren[2] * 127.0f ) ), 127 ) );
						HlodVkTexelIn tin{};
						tin.pc[0] = Pc[0]; tin.pc[1] = Pc[1]; tin.pc[2] = Pc[2];
						tin.wantCl = int32_t( triClForBake );
						tin.nc[0] = Nc[0]; tin.nc[1] = Nc[1]; tin.nc[2] = Nc[2];
						tin.pxPy = ( uint32_t( px ) & 0xFFFFu ) | ( uint32_t( py ) << 16u );
						tin.bren[0] = Bren[0]; tin.bren[1] = Bren[1]; tin.bren[2] = Bren[2];
						tin.isSharedP = isSharedP ? 1 : 0;
						tin.tren[0] = Tren[0]; tin.tren[1] = Tren[1]; tin.tren[2] = Tren[2];
						tin.srcAo = finalAo;
						tin.alb[0] = accR * invH; tin.alb[1] = accG * invH; tin.alb[2] = accBl * invH;
						tin.pad = 0.0f;
						auto & myIn = bandVkIn[bandId];
						auto & myPix = bandVkPix[bandId];
						myIn.push_back( tin );
						myPix.push_back( quint32( idx ) );
					} else if ( evalBent ) {
						// Wave 142A + 148: 24-ray R2-jittered Fibonacci cosine-weighted hemisphere with smooth
						// distance-falloff AO & bent normal (strictly self-cluster rays for shared-UV prototypes!).
						QElapsedTimer tRay;
						tRay.start();
						const Vector3 rayO = Pc + Nc * 4.0f;
						const float jitFrac = std::fmod( float( px ) * 0.754877666f + float( py ) * 0.569840291f, 1.0f );
						const float jitAng = jitFrac * 6.2831853f;
						const float cJ = std::cos( jitAng ), sJ = std::sin( jitAng );
						const Vector3 Tj = Tc * cJ + Bc * sJ;
						const Vector3 Bj = Bc * cJ - Tc * sJ;
						Vector3 bentSum( 0.0f, 0.0f, 0.0f );
						float visSum = 0.0f;
						const int bentOnlyCl = isSharedP ? triClForBake : -1;
						for ( int rk = 0; rk < 24; rk++ ) {
							const Vector3 rayDir = Tj * hemiDirs[rk][0] + Bj * hemiDirs[rk][1] + Nc * hemiDirs[rk][2];
							float hitD = 512.0f;
							float occ = 0.0f;
							if ( bvh.intersectClosestDist( rayO, rayDir, 0.0f, 512.0f, hitD, bentOnlyCl ) )
								occ = std::pow( std::max( 0.0f, 1.0f - hitD * ( 1.0f / 512.0f ) ), 1.5f );
							const float vis = 1.0f - occ;
							bentSum = bentSum + rayDir * vis;
							visSum += vis;
						}
						const float bLen = bentSum.length();
						const Vector3 bentWorld = ( bLen > 1e-6f ) ? ( bentSum * ( 1.0f / bLen ) ) : Nren;
						const float aoMacro = visSum * ( 1.0f / 24.0f );
						finalAo = qBound( 0.15f, finalAo * ( 0.15f + 0.85f * aoMacro ), 1.0f );
						const float bx = qBound( 0.0f, Vector3::dotproduct( bentWorld, Bren ) * 0.5f + 0.5f, 1.0f );
						const float by = qBound( 0.0f, Vector3::dotproduct( bentWorld, Tren ) * 0.5f + 0.5f, 1.0f );
						(*outBentX)[idx] = quint8( qBound( 0, int( bx * 255.0f + 0.5f ), 255 ) );
						(*outBentY)[idx] = quint8( qBound( 0, int( by * 255.0f + 0.5f ), 255 ) );
						texGeomN[idx * 3 + 0] = qint8( qBound( -127, int( std::lround( Nren[0] * 127.0f ) ), 127 ) );
						texGeomN[idx * 3 + 1] = qint8( qBound( -127, int( std::lround( Nren[1] * 127.0f ) ), 127 ) );
						texGeomN[idx * 3 + 2] = qint8( qBound( -127, int( std::lround( Nren[2] * 127.0f ) ), 127 ) );
						localBentPx++;
						localBentAoSum += double( finalAo );
						localBentNs += tRay.nsecsElapsed();
					}

					if ( outRmaos ) {
						const quint8 rR = quint8( qBound( 0, int( effRough * 255.0f + 0.5f ), 255 ) );
						const quint8 rG = quint8( qBound( 0, int( matMetal * 255.0f + 0.5f ), 255 ) );
						const quint8 rB = quint8( qBound( 0, int( finalAo * 255.0f + 0.5f ), 255 ) );
						const quint8 rA = quint8( qBound( 0, int( matSpecW * 255.0f + 0.5f ), 255 ) );
						if ( rG > 12 ) localMetalPx++;
						(*outRmaos)[idx] = ( quint32( rA ) << 24 ) | ( quint32( rR ) << 16 ) | ( quint32( rG ) << 8 ) | quint32( rB );
					}
					if ( outEmis ) {
						const float srcEr = accEr * invH;
						const float srcEg = accEg * invH;
						const float srcEb = accEb * invH;
						float lR = 0.0f, lG = 0.0f, lB = 0.0f;
						// Wave 138 + 148: Per-covered-texel exterior LIGH evaluation (skipped on shared-UV prototypes
						// so a streetlamp next to instance #0 never bakes onto instance #7 in an open lot!).
						if ( evalLights && !isSharedP && !useVkBent ) {
							const float albR = accR * invH, albG = accG * invH, albB = accBl * invH;
							for ( const HlodBakeLight & L : *chunkLights ) {
								const float dx = L.x - Pc[0], dy = L.y - Pc[1], dz = L.z - Pc[2];
								const float d2 = dx * dx + dy * dy + dz * dz;
								if ( d2 >= L.radius * L.radius || d2 < 1.0f )
									continue;
								const float d = std::sqrt( d2 );
								const float invD = 1.0f / d;
								const Vector3 toL( dx * invD, dy * invD, dz * invD );
								const float ndotl = Vector3::dotproduct( Nc, toL );
								if ( ndotl <= 0.05f )
									continue;
								float angular = 1.0f;
								if ( L.cone > -1.5f ) {
									const float spotCos = -( toL[0] * L.dx + toL[1] * L.dy + toL[2] * L.dz );
									if ( L.cone < -0.5f ) {
										if ( spotCos <= 0.0f ) continue;
										angular = spotCos;
									} else {
										if ( spotCos <= L.cone ) continue;
										const float t = qBound( 0.0f, ( spotCos - L.cone ) / std::max( 1.0f - L.cone, 1e-4f ), 1.0f );
										angular = std::pow( t, 1.5f );
									}
								}
								if ( d > 12.0f && bvh.intersectAnyHit( Pc + Nc * 4.0f, toL, 0.0f, d - 8.0f ) )
									continue;
								const float u = d / L.radius;
								const float f = 1.0f - u * u;
								const float att = f * f * ndotl * angular * std::min( L.intensity, 4.0f ) * 0.85f;
								lR += albR * L.r * att;
								lG += albG * L.g * att;
								lB += albB * L.b * att;
							}
							if ( lR > 1e-3f || lG > 1e-3f || lB > 1e-3f ) {
								localLitPx++;
							} else {
								lR = lG = lB = 0.0f;
							}
						}
						const float eRf = std::min( 4.0f, srcEr + lR );
						const float eGf = std::min( 4.0f, srcEg + lG );
						const float eBf = std::min( 4.0f, srcEb + lB );
						// Wave 235: Alpha encodes night-only light fraction (0 = always-on source emissive, 255 = night-only chunkLights)
						const float srcLum = 0.2126f * srcEr + 0.7152f * srcEg + 0.0722f * srcEb;
						const float lightLum = 0.2126f * lR + 0.7152f * lG + 0.0722f * lB;
						const float nightFrac = ( srcLum + lightLum > 1e-5f ) ? qBound( 0.0f, lightLum / ( srcLum + lightLum ), 1.0f ) : 0.0f;
						const quint8 eA = quint8( qBound( 0, int( nightFrac * 255.0f + 0.5f ), 255 ) );
						const quint8 eR = encodeHdrEmis( eRf );
						const quint8 eG = encodeHdrEmis( eGf );
						const quint8 eB = encodeHdrEmis( eBf );
						if ( eR > 2 || eG > 2 || eB > 2 )
							anyEmis.store( true, std::memory_order_relaxed );
						(*outEmis)[idx] = ( quint32( eA ) << 24 ) | ( quint32( eR ) << 16 ) | ( quint32( eG ) << 8 ) | quint32( eB );
					}
					covered[idx] = 1;
					texChartId[idx] = triChartId[t];
			}
			hitCount.fetch_add( localHit, std::memory_order_relaxed );
			decalPrioCount.fetch_add( localDecalPrio, std::memory_order_relaxed );
			bidirCount.fetch_add( localBidir, std::memory_order_relaxed );
			bakeOnlyHitCount.fetch_add( localBakeOnlyHits, std::memory_order_relaxed );
			litPxCount.fetch_add( localLitPx, std::memory_order_relaxed );
			bentPxCount.fetch_add( localBentPx, std::memory_order_relaxed );
			metalPxCount.fetch_add( localMetalPx, std::memory_order_relaxed );
			isoHitCount.fetch_add( localIsoHits, std::memory_order_relaxed );
			blendPxCount.fetch_add( localBlendPx, std::memory_order_relaxed );
			skewClampCount.fetch_add( localSkewClamped, std::memory_order_relaxed );
			toksvigPxCount.fetch_add( localToksvigPx, std::memory_order_relaxed );
			frontRejCount.fetch_add( localFrontRej, std::memory_order_relaxed );
			matSsaaPxCount.fetch_add( localMatSsaaPx, std::memory_order_relaxed );
			vkRtHitsTotal.fetch_add( localVkRtHits, std::memory_order_relaxed );
			missFbCount.fetch_add( localMissFb, std::memory_order_relaxed );
			bentAoFixedSum.fetch_add( quint64( localBentAoSum * 1000.0 + 0.5 ), std::memory_order_relaxed );
			bentNsTotal.fetch_add( localBentNs, std::memory_order_relaxed );
			( void ) localLightMs;
		};
		if ( nThreads <= 1U || sCnt < 512 ) {
			shadeRange( 0, 0, sCnt );
		} else {
			std::vector<std::thread> workers;
			workers.reserve( nThreads );
			for ( unsigned int i = 0; i < nThreads; i++ ) {
				const size_t k0 = sCnt * i / nThreads;
				const size_t k1 = sCnt * ( i + 1 ) / nThreads;
				if ( k0 < k1 ) workers.emplace_back( shadeRange, i, k0, k1 );
			}
			for ( auto & w : workers ) w.join();
		}
	}
	std::vector<int>().swap( pixTri );
	std::vector<quint32>().swap( covPixels );
	std::vector<HlodVkPrimaryRay>().swap( sliceRays );
	std::vector<HlodVkPrimaryHit>().swap( sliceHits );
	const qint64 bakeWallMs = tBake.elapsed();
	if ( outSsaaMs ) *outSsaaMs = bakeWallMs;
	if ( outVkRtRays ) *outVkRtRays = vkRtRaysTotal;
	if ( outVkRtHits ) *outVkRtHits = vkRtHitsTotal.load( std::memory_order_relaxed );
	if ( outVkRtMs ) *outVkRtMs = vkRtMsTotal;
	if ( outMissFb ) *outMissFb = missFbCount.load( std::memory_order_relaxed );
	( void ) lightNsTotal;

	// Wave 149A: Execute batched Vulkan 1.2 + Hardware RT 24-ray bent normal + AO + chunkLights shadow rays!
	qint64 vkBentMs = 0;
	bool usedVkBent = false;
	if ( useVkBent ) {
		size_t totalVk = 0;
		for ( const auto & v : bandVkIn ) totalVk += v.size();
		std::vector<HlodVkTexelIn> allIn;
		std::vector<quint32> allPix;
		allIn.reserve( totalVk );
		allPix.reserve( totalVk );
		for ( unsigned int i = 0; i < nThreads; i++ ) {
			allIn.insert( allIn.end(), bandVkIn[i].begin(), bandVkIn[i].end() );
			allPix.insert( allPix.end(), bandVkPix[i].begin(), bandVkPix[i].end() );
			std::vector<HlodVkTexelIn>().swap( bandVkIn[i] );
			std::vector<quint32>().swap( bandVkPix[i] );
		}
		if ( !allIn.empty() ) {
			std::vector<HlodVkLight> vkLights;
			if ( evalLights ) {
				vkLights.reserve( chunkLights->size() );
				for ( const HlodBakeLight & L : *chunkLights )
					vkLights.push_back( HlodVkLight{ L.x, L.y, L.z, L.radius, L.r, L.g, L.b, L.intensity, L.dx, L.dy, L.dz, L.cone } );
			}
			std::vector<HlodVkTexelOut> allOut( allIn.size() );
			QElapsedTimer tVk;
			tVk.start();
			if ( hlodVkBakeBentAoAndLights( vkScene, allIn.data(), int( allIn.size() ),
				vkLights.empty() ? nullptr : vkLights.data(), int( vkLights.size() ), allOut.data() ) )
			{
				usedVkBent = true;
				vkBentMs = tVk.elapsed();
				// Wave 222 + 229: 2-pass edge-stopping normal/position-aware A-Trous bilateral denoise
				// on baked (aoMacro, bentX, bentY, skyVis) over valid UV texels so 64-ray/32-ray R2 jitter never
				// leaves salt-and-pepper grain or BC7 block blotchiness, while preserving UV seams and 90-degree corners.
				{
					std::vector<int> pixToK( nPix, -1 );
					for ( size_t k = 0; k < allPix.size(); k++ )
						pixToK[size_t( allPix[k] )] = int( k );
					std::vector<float> aoA( allIn.size() ), aoB( allIn.size() );
					std::vector<float> bxA( allIn.size() ), bxB( allIn.size() );
					std::vector<float> byA( allIn.size() ), byB( allIn.size() );
					std::vector<float> svA( allIn.size() ), svB( allIn.size() );
					for ( size_t k = 0; k < allIn.size(); k++ ) {
						aoA[k] = allOut[k].aoMacro;
						bxA[k] = allOut[k].bentX;
						byA[k] = allOut[k].bentY;
						svA[k] = allOut[k].skyVis;
					}
					static constexpr float kGauss3[3] = { 0.25f, 0.5f, 0.25f };
					static constexpr float kInvTwoSigmaPos2 = 1.0f / ( 2.0f * 96.0f * 96.0f );
					for ( int pass = 0; pass < 2; pass++ ) {
						const int step = 1 << pass;
						const auto & srcAo = ( pass == 0 ) ? aoA : aoB;
						const auto & srcBx = ( pass == 0 ) ? bxA : bxB;
						const auto & srcBy = ( pass == 0 ) ? byA : byB;
						const auto & srcSv = ( pass == 0 ) ? svA : svB;
						auto & dstAo = ( pass == 0 ) ? aoB : aoA;
						auto & dstBx = ( pass == 0 ) ? bxB : bxA;
						auto & dstBy = ( pass == 0 ) ? byB : byA;
						auto & dstSv = ( pass == 0 ) ? svB : svA;
						for ( size_t k = 0; k < allIn.size(); k++ ) {
							const HlodVkTexelIn & c = allIn[k];
							const int cx = int( c.pxPy & 0xFFFFu );
							const int cy = int( c.pxPy >> 16u );
							float sumW = 0.0f, sumAo = 0.0f, sumBx = 0.0f, sumBy = 0.0f, sumSv = 0.0f;
							for ( int dy = -1; dy <= 1; dy++ ) {
								const int ny = cy + dy * step;
								if ( ny < 0 || ny >= atlasH ) continue;
								const float wy = kGauss3[dy + 1];
								const size_t rowOff = size_t( ny ) * size_t( atlasW );
								for ( int dx = -1; dx <= 1; dx++ ) {
									const int nx = cx + dx * step;
									if ( nx < 0 || nx >= atlasW ) continue;
									const int nk = pixToK[rowOff + size_t( nx )];
									if ( nk < 0 ) continue;
									const HlodVkTexelIn & n = allIn[size_t( nk )];
									if ( n.wantCl != c.wantCl ) continue;
									const float ndot = c.nc[0] * n.nc[0] + c.nc[1] * n.nc[1] + c.nc[2] * n.nc[2];
									if ( ndot <= 0.5f ) continue;
									const float dpx = n.pc[0] - c.pc[0];
									const float dpy = n.pc[1] - c.pc[1];
									const float dpz = n.pc[2] - c.pc[2];
									const float d2 = dpx * dpx + dpy * dpy + dpz * dpz;
									const float wN = std::pow( ndot, 16.0f );
									const float wP = std::exp( -d2 * kInvTwoSigmaPos2 );
									const float w = wy * kGauss3[dx + 1] * wN * wP;
									sumW += w;
									sumAo += w * srcAo[size_t( nk )];
									sumBx += w * srcBx[size_t( nk )];
									sumBy += w * srcBy[size_t( nk )];
									sumSv += w * srcSv[size_t( nk )];
								}
							}
							if ( sumW > 1e-6f ) {
								const float invW = 1.0f / sumW;
								dstAo[k] = sumAo * invW;
								dstBx[k] = sumBx * invW;
								dstBy[k] = sumBy * invW;
								dstSv[k] = sumSv * invW;
							} else {
								dstAo[k] = srcAo[k];
								dstBx[k] = srcBx[k];
								dstBy[k] = srcBy[k];
								dstSv[k] = srcSv[k];
							}
						}
					}
					for ( size_t k = 0; k < allIn.size(); k++ ) {
						allOut[k].aoMacro = aoA[k];
						allOut[k].bentX = bxA[k];
						allOut[k].bentY = byA[k];
						allOut[k].skyVis = svA[k];
					}
				}
				double aoSum = 0.0;
				double skySum = 0.0;
				quint64 litAdded = 0;
				for ( size_t k = 0; k < allIn.size(); k++ ) {
					const size_t idx = size_t( allPix[k] );
					const HlodVkTexelIn & tin = allIn[k];
					const HlodVkTexelOut & to = allOut[k];
					(*outBentX)[idx] = quint8( qBound( 0, int( to.bentX * 255.0f + 0.5f ), 255 ) );
					(*outBentY)[idx] = quint8( qBound( 0, int( to.bentY * 255.0f + 0.5f ), 255 ) );
					if ( outSkyVis )
						(*outSkyVis)[idx] = quint8( qBound( 0, int( to.skyVis * 255.0f + 0.5f ), 255 ) );
					skySum += double( qBound( 0.0f, to.skyVis, 1.0f ) );
					const float finalAo = qBound( 0.15f, tin.srcAo * ( 0.15f + 0.85f * to.aoMacro ), 1.0f );
					const quint8 rB = quint8( qBound( 0, int( finalAo * 255.0f + 0.5f ), 255 ) );
					(*outRmaos)[idx] = ( (*outRmaos)[idx] & 0xFFFFFF00U ) | quint32( rB );
					aoSum += double( finalAo );
					if ( outEmis && evalLights && tin.isSharedP == 0 && to.litFlag > 0.5f ) {
						const quint32 ep = (*outEmis)[idx];
						const float srcR = decodeHdrEmis( quint8( ( ep >> 16 ) & 0xFF ) );
						const float srcG = decodeHdrEmis( quint8( ( ep >> 8 ) & 0xFF ) );
						const float srcB = decodeHdrEmis( quint8( ep & 0xFF ) );
						const float eRf = std::min( 4.0f, srcR + to.lightR );
						const float eGf = std::min( 4.0f, srcG + to.lightG );
						const float eBf = std::min( 4.0f, srcB + to.lightB );
						const float srcLum = 0.2126f * srcR + 0.7152f * srcG + 0.0722f * srcB;
						const float lightLum = 0.2126f * to.lightR + 0.7152f * to.lightG + 0.0722f * to.lightB;
						const float nightFrac = ( srcLum + lightLum > 1e-5f ) ? qBound( 0.0f, lightLum / ( srcLum + lightLum ), 1.0f ) : 1.0f;
						const quint8 eA = quint8( qBound( 0, int( nightFrac * 255.0f + 0.5f ), 255 ) );
						const quint8 eR = encodeHdrEmis( eRf );
						const quint8 eG = encodeHdrEmis( eGf );
						const quint8 eB = encodeHdrEmis( eBf );
						if ( eR > 2 || eG > 2 || eB > 2 )
							anyEmis.store( true, std::memory_order_relaxed );
						(*outEmis)[idx] = ( quint32( eA ) << 24 ) | ( quint32( eR ) << 16 ) | ( quint32( eG ) << 8 ) | quint32( eB );
						litAdded++;
					}
				}
				bentPxCount.store( quint64( allIn.size() ), std::memory_order_relaxed );
				bentAoFixedSum.store( quint64( aoSum * 1000.0 + 0.5 ), std::memory_order_relaxed );
				litPxCount.fetch_add( litAdded, std::memory_order_relaxed );
				if ( outAvgSkyVis && !allIn.empty() )
					*outAvgSkyVis = float( skySum / double( allIn.size() ) );
			} else {
				// Graceful CPU fallback if Vulkan dispatch fails
				QElapsedTimer tFb;
				tFb.start();
				const unsigned int fbThreads = std::max( 1u, std::min<unsigned int>( nThreads, unsigned( allIn.size() ) ) );
				std::vector<std::thread> fbW;
				fbW.reserve( fbThreads );
				auto fbWorker = [&]( size_t k0, size_t k1 ) {
					double locAo = 0.0;
					quint64 locLit = 0;
					for ( size_t k = k0; k < k1; k++ ) {
						const size_t idx = size_t( allPix[k] );
						const HlodVkTexelIn & tin = allIn[k];
						const Vector3 Pc( tin.pc[0], tin.pc[1], tin.pc[2] );
						Vector3 Nc( tin.nc[0], tin.nc[1], tin.nc[2] );
						if ( Nc.length() > 1e-6f ) Nc.normalize(); else Nc = Vector3( 0, 0, 1 );
						const Vector3 Bren( tin.bren[0], tin.bren[1], tin.bren[2] );
						const Vector3 Tren( tin.tren[0], tin.tren[1], tin.tren[2] );
						Vector3 Bc = Bren - Nc * Vector3::dotproduct( Bren, Nc );
						if ( Bc.length() > 1e-6f ) Bc.normalize();
						else {
							const Vector3 up = ( std::fabs( Nc[2] ) < 0.9f ) ? Vector3( 0, 0, 1 ) : Vector3( 1, 0, 0 );
							Bc = Vector3::crossproduct( up, Nc ); Bc.normalize();
						}
						Vector3 Tc = Tren - Nc * Vector3::dotproduct( Tren, Nc ) - Bc * Vector3::dotproduct( Tren, Bc );
						if ( Tc.length() > 1e-6f ) Tc.normalize();
						else { Tc = Vector3::crossproduct( Nc, Bc ); Tc.normalize(); }
						const uint32_t px = tin.pxPy & 0xFFFFu, py = tin.pxPy >> 16u;
						const float jitAng = std::fmod( float( px ) * 0.754877666f + float( py ) * 0.569840291f, 1.0f ) * 6.2831853f;
						const float cJ = std::cos( jitAng ), sJ = std::sin( jitAng );
						const Vector3 Tj = Tc * cJ + Bc * sJ;
						const Vector3 Bj = Bc * cJ - Tc * sJ;
						const Vector3 rayO = Pc + Nc * 4.0f;
						const int onlyCl = ( tin.isSharedP != 0 ) ? int( tin.wantCl ) : -1;
						Vector3 bentSum( 0, 0, 0 );
						float visSum = 0.0f;
						for ( int rk = 0; rk < 24; rk++ ) {
							const Vector3 rayDir = Tj * hemiDirs[rk][0] + Bj * hemiDirs[rk][1] + Nc * hemiDirs[rk][2];
							float hitD = 512.0f, occ = 0.0f;
							if ( bvh.intersectClosestDist( rayO, rayDir, 0.0f, 512.0f, hitD, onlyCl ) )
								occ = std::pow( std::max( 0.0f, 1.0f - hitD * ( 1.0f / 512.0f ) ), 1.5f );
							const float vis = 1.0f - occ;
							bentSum = bentSum + rayDir * vis;
							visSum += vis;
						}
						Vector3 Nren = Vector3::crossproduct( Bren, Tren );
						if ( Nren.length() > 1e-6f ) Nren.normalize(); else Nren = Nc;
						const float bLen = bentSum.length();
						const Vector3 bentWorld = ( bLen > 1e-6f ) ? ( bentSum * ( 1.0f / bLen ) ) : Nren;
						const float aoMacro = visSum * ( 1.0f / 24.0f );
						const float finalAo = qBound( 0.15f, tin.srcAo * ( 0.15f + 0.85f * aoMacro ), 1.0f );
						const float bx = qBound( 0.0f, Vector3::dotproduct( bentWorld, Bren ) * 0.5f + 0.5f, 1.0f );
						const float by = qBound( 0.0f, Vector3::dotproduct( bentWorld, Tren ) * 0.5f + 0.5f, 1.0f );
						(*outBentX)[idx] = quint8( qBound( 0, int( bx * 255.0f + 0.5f ), 255 ) );
						(*outBentY)[idx] = quint8( qBound( 0, int( by * 255.0f + 0.5f ), 255 ) );
						const quint8 rB = quint8( qBound( 0, int( finalAo * 255.0f + 0.5f ), 255 ) );
						(*outRmaos)[idx] = ( (*outRmaos)[idx] & 0xFFFFFF00U ) | quint32( rB );
						locAo += double( finalAo );
						if ( outEmis && evalLights && tin.isSharedP == 0 ) {
							float lR = 0.0f, lG = 0.0f, lB = 0.0f;
							for ( const HlodBakeLight & L : *chunkLights ) {
								const float dx = L.x - Pc[0], dy = L.y - Pc[1], dz = L.z - Pc[2];
								const float d2 = dx * dx + dy * dy + dz * dz;
								if ( d2 >= L.radius * L.radius || d2 < 1.0f ) continue;
								const float d = std::sqrt( d2 );
								const Vector3 toL( dx / d, dy / d, dz / d );
								const float ndotl = Vector3::dotproduct( Nc, toL );
								if ( ndotl <= 0.05f ) continue;
								float angular = 1.0f;
								if ( L.cone > -1.5f ) {
									const float spotCos = -( toL[0] * L.dx + toL[1] * L.dy + toL[2] * L.dz );
									if ( L.cone < -0.5f ) {
										if ( spotCos <= 0.0f ) continue;
										angular = spotCos;
									} else {
										if ( spotCos <= L.cone ) continue;
										const float t = qBound( 0.0f, ( spotCos - L.cone ) / std::max( 1.0f - L.cone, 1e-4f ), 1.0f );
										angular = std::pow( t, 1.5f );
									}
								}
								if ( d > 12.0f && bvh.intersectAnyHit( rayO, toL, 0.0f, d - 8.0f ) ) continue;
								const float u = d / L.radius;
								const float f = 1.0f - u * u;
								const float att = f * f * ndotl * angular * std::min( L.intensity, 4.0f ) * 0.85f;
								lR += tin.alb[0] * L.r * att;
								lG += tin.alb[1] * L.g * att;
								lB += tin.alb[2] * L.b * att;
							}
							if ( lR > 1e-3f || lG > 1e-3f || lB > 1e-3f ) {
								const quint32 ep = (*outEmis)[idx];
								const float srcR = decodeHdrEmis( quint8( ( ep >> 16 ) & 0xFF ) );
								const float srcG = decodeHdrEmis( quint8( ( ep >> 8 ) & 0xFF ) );
								const float srcB = decodeHdrEmis( quint8( ep & 0xFF ) );
								const float eRf = std::min( 4.0f, srcR + lR );
								const float eGf = std::min( 4.0f, srcG + lG );
								const float eBf = std::min( 4.0f, srcB + lB );
								const float srcLum = 0.2126f * srcR + 0.7152f * srcG + 0.0722f * srcB;
								const float lightLum = 0.2126f * lR + 0.7152f * lG + 0.0722f * lB;
								const float nightFrac = ( srcLum + lightLum > 1e-5f ) ? qBound( 0.0f, lightLum / ( srcLum + lightLum ), 1.0f ) : 1.0f;
								const quint8 eA = quint8( qBound( 0, int( nightFrac * 255.0f + 0.5f ), 255 ) );
								const quint8 eR = encodeHdrEmis( eRf );
								const quint8 eG = encodeHdrEmis( eGf );
								const quint8 eB = encodeHdrEmis( eBf );
								if ( eR > 2 || eG > 2 || eB > 2 ) anyEmis.store( true, std::memory_order_relaxed );
								(*outEmis)[idx] = ( quint32( eA ) << 24 ) | ( quint32( eR ) << 16 ) | ( quint32( eG ) << 8 ) | quint32( eB );
								locLit++;
							}
						}
					}
					bentAoFixedSum.fetch_add( quint64( locAo * 1000.0 + 0.5 ), std::memory_order_relaxed );
					litPxCount.fetch_add( locLit, std::memory_order_relaxed );
				};
				const size_t step = ( allIn.size() + fbThreads - 1 ) / fbThreads;
				for ( unsigned int ti = 0; ti < fbThreads; ti++ ) {
					const size_t k0 = size_t( ti ) * step;
					const size_t k1 = std::min( allIn.size(), k0 + step );
					if ( k0 < k1 ) fbW.emplace_back( fbWorker, k0, k1 );
				}
				for ( auto & th : fbW ) th.join();
				bentPxCount.store( quint64( allIn.size() ), std::memory_order_relaxed );
				vkBentMs = tFb.elapsed();
			}
		}
	}
	if ( outUsedVkBent ) *outUsedVkBent = usedVkBent;

	const quint64 cc = covCount.load();
	outHitPct = cc > 0 ? float( double( hitCount.load() ) * 100.0 / double( cc ) ) : 0.0f;
	if ( outHasEmis ) *outHasEmis = anyEmis.load( std::memory_order_relaxed );
	if ( outCovered ) *outCovered = covered;
	if ( outDecalPrio ) *outDecalPrio = decalPrioCount.load( std::memory_order_relaxed );
	if ( outBidir ) *outBidir = bidirCount.load( std::memory_order_relaxed );
	if ( outBakeOnlyHits ) *outBakeOnlyHits = bakeOnlyHitCount.load( std::memory_order_relaxed );
	if ( outLitPx ) *outLitPx = litPxCount.load( std::memory_order_relaxed );
	if ( outLightMs ) *outLightMs = evalLights ? ( usedVkBent ? vkBentMs : bakeWallMs ) : 0;
	const quint64 bPx = bentPxCount.load( std::memory_order_relaxed );
	if ( outBentPx ) *outBentPx = bPx;
	if ( outAvgBentAo ) *outAvgBentAo = ( bPx > 0 ) ? float( double( bentAoFixedSum.load( std::memory_order_relaxed ) ) / ( 1000.0 * double( bPx ) ) ) : 1.0f;
	if ( outBentMs ) *outBentMs = evalBent
		? ( useVkBent ? vkBentMs : ( bentNsTotal.load( std::memory_order_relaxed ) / ( 1000000LL * std::max<qint64>( 1, qint64( nThreads ) ) ) ) )
		: 0;
	if ( outMetalPx ) *outMetalPx = metalPxCount.load( std::memory_order_relaxed );
	if ( outIsoHits ) *outIsoHits = isoHitCount.load( std::memory_order_relaxed );
	if ( outBlendPx ) *outBlendPx = blendPxCount.load( std::memory_order_relaxed );
	if ( outSkewClamped ) *outSkewClamped = skewClampCount.load( std::memory_order_relaxed );
	if ( outToksvigPx ) *outToksvigPx = toksvigPxCount.load( std::memory_order_relaxed );
	if ( outFrontRej ) *outFrontRej = frontRejCount.load( std::memory_order_relaxed );
	if ( outMatSsaaPx ) *outMatSsaaPx = matSsaaPxCount.load( std::memory_order_relaxed );

	// Wave 142A + 158: Parallel 3x3 chart-aware bilateral denoise on bent normal (BA) + AO (_RMAOS.b) BEFORE dilation!
	qint64 denoiseMs = 0;
	if ( evalBent ) {
		QElapsedTimer tDen;
		tDen.start();
		std::vector<quint8> dBx = *outBentX;
		std::vector<quint8> dBy = *outBentY;
		std::vector<quint8> dSv = outSkyVis ? *outSkyVis : std::vector<quint8>();
		std::vector<quint32> dRmaos = *outRmaos;
		static constexpr float kGauss[3][3] = { { 1.0f, 2.0f, 1.0f }, { 2.0f, 4.0f, 2.0f }, { 1.0f, 2.0f, 1.0f } };
		auto denoiseBand = [&]( int y0, int y1 ) {
			for ( int y = y0; y < y1; y++ ) {
				for ( int x = 0; x < atlasW; x++ ) {
					const size_t i = size_t( y ) * size_t( atlasW ) + size_t( x );
					if ( !covered[i] ) continue;
					const int cid = texChartId[i];
					const float nx0 = float( texGeomN[i * 3 + 0] ) * ( 1.0f / 127.0f );
					const float ny0 = float( texGeomN[i * 3 + 1] ) * ( 1.0f / 127.0f );
					const float nz0 = float( texGeomN[i * 3 + 2] ) * ( 1.0f / 127.0f );
					float wSum = 0.0f, bxSum = 0.0f, bySum = 0.0f, aoSum = 0.0f, svSum = 0.0f;
					for ( int dy = -1; dy <= 1; dy++ ) {
						const int sy = y + dy;
						if ( sy < 0 || sy >= atlasH ) continue;
						for ( int dx = -1; dx <= 1; dx++ ) {
							const int sx = x + dx;
							if ( sx < 0 || sx >= atlasW ) continue;
							const size_t j = size_t( sy ) * size_t( atlasW ) + size_t( sx );
							if ( !covered[j] || texChartId[j] != cid ) continue;
							const float nd = nx0 * float( texGeomN[j * 3 + 0] )
								+ ny0 * float( texGeomN[j * 3 + 1] )
								+ nz0 * float( texGeomN[j * 3 + 2] );
							if ( nd < 0.85f * 127.0f ) continue;
							const float w = kGauss[dy + 1][dx + 1];
							wSum += w;
							bxSum += w * float( (*outBentX)[j] );
							bySum += w * float( (*outBentY)[j] );
							aoSum += w * float( (*outRmaos)[j] & 0xFF );
							if ( outSkyVis ) svSum += w * float( (*outSkyVis)[j] );
						}
					}
					if ( wSum > 0.0f ) {
						const float invW = 1.0f / wSum;
						dBx[i] = quint8( qBound( 0, int( bxSum * invW + 0.5f ), 255 ) );
						dBy[i] = quint8( qBound( 0, int( bySum * invW + 0.5f ), 255 ) );
						if ( outSkyVis ) dSv[i] = quint8( qBound( 0, int( svSum * invW + 0.5f ), 255 ) );
						const quint32 aoB = quint32( qBound( 0, int( aoSum * invW + 0.5f ), 255 ) );
						dRmaos[i] = ( (*outRmaos)[i] & 0xFFFFFF00U ) | aoB;
					}
				}
			}
		};
		if ( nThreads <= 1U || atlasH < 64 ) {
			denoiseBand( 0, atlasH );
		} else {
			std::vector<std::thread> denW;
			denW.reserve( nThreads );
			for ( unsigned int t = 0; t < nThreads; t++ ) {
				const int y0 = int( ( qint64( atlasH ) * t ) / nThreads );
				const int y1 = int( ( qint64( atlasH ) * ( t + 1 ) ) / nThreads );
				if ( y0 < y1 )
					denW.emplace_back( denoiseBand, y0, y1 );
			}
			for ( auto & th : denW ) th.join();
		}
		outBentX->swap( dBx );
		outBentY->swap( dBy );
		if ( outSkyVis ) outSkyVis->swap( dSv );
		outRmaos->swap( dRmaos );
		denoiseMs = tDen.elapsed();
	}
	if ( outDenoiseMs ) *outDenoiseMs = denoiseMs;

	// 24-pass full-bleed multi-channel dilation (Wave 142C + 158: parallel row-band ping-pong, strict chartId-locked!)
	quint64 accR = 0, accG = 0, accB = 0, accN = 0;
	for ( size_t i = 0; i < nPix; i++ ) {
		if ( covered[i] ) {
			accR += ( outDiff[i] >> 16 ) & 0xFF;
			accG += ( outDiff[i] >> 8 ) & 0xFF;
			accB += outDiff[i] & 0xFF;
			accN++;
		}
	}
	const quint32 avgDiff = accN ? ( 0xFF000000U | ( quint32( accR / accN ) << 16 )
		| ( quint32( accG / accN ) << 8 ) | quint32( accB / accN ) ) : 0xFF808080U;

	std::vector<quint8> filled = covered;
	std::vector<int> dilChart = texChartId;
	std::vector<quint8> nextFilled( nPix, 0 );
	std::vector<int> nextChart( nPix, -1 );
	for ( int pass = 0; pass < 24; pass++ ) {
		std::atomic<bool> changed{ false };
		auto dilateBand = [&]( int y0, int y1 ) {
			bool localChanged = false;
			for ( int y = y0; y < y1; y++ ) {
				for ( int x = 0; x < atlasW; x++ ) {
					const size_t i = size_t( y ) * size_t( atlasW ) + size_t( x );
					if ( filled[i] ) {
						nextFilled[i] = 1;
						nextChart[i] = dilChart[i];
						continue;
					}
					nextFilled[i] = 0;
					nextChart[i] = -1;
					// Pick dominant chartId among filled 3x3 neighbors so normals NEVER mix across chart seams!
					int domCid = -1;
					int bestCidW = 0;
					int nbCids[9];
					int nbCnt = 0;
					for ( int dy = -1; dy <= 1; dy++ ) {
						const int sy = y + dy;
						if ( sy < 0 || sy >= atlasH ) continue;
						for ( int dx = -1; dx <= 1; dx++ ) {
							const int sx = x + dx;
							if ( sx < 0 || sx >= atlasW ) continue;
							const size_t j = size_t( sy ) * size_t( atlasW ) + size_t( sx );
							if ( !filled[j] ) continue;
							nbCids[nbCnt++] = dilChart[j];
						}
					}
					if ( nbCnt == 0 ) continue;
					for ( int a = 0; a < nbCnt; a++ ) {
						int cW = 0;
						for ( int b = 0; b < nbCnt; b++ )
							if ( nbCids[b] == nbCids[a] ) cW++;
						if ( cW > bestCidW ) { bestCidW = cW; domCid = nbCids[a]; }
					}
					quint32 da = 0, dr = 0, dg = 0, db = 0, nx = 0, ny = 0, bnx = 0, bny = 0, sv = 0, sr = 0, sg = 0;
					quint32 lr = 0, lg = 0, lb = 0, rr = 0, rg = 0, rb = 0;
					quint32 mr = 0, mg = 0, mb = 0, ma = 0, ea = 0, er = 0, eg = 0, eb = 0, n = 0;
					int mcVotes[4] = { 0, 0, 0, 0 };
					for ( int dy = -1; dy <= 1; dy++ ) {
						const int sy = y + dy;
						if ( sy < 0 || sy >= atlasH ) continue;
						for ( int dx = -1; dx <= 1; dx++ ) {
							const int sx = x + dx;
							if ( sx < 0 || sx >= atlasW ) continue;
							const size_t j = size_t( sy ) * size_t( atlasW ) + size_t( sx );
							// Wave 146: Strict chartId-locked multi-channel gutter dilation (Marmoset/Simplygon Padding)
							// prevents cross-chart albedo/metallic/roughness/emissive mipmap bleeding across seams!
							if ( !filled[j] || dilChart[j] != domCid ) continue;
							da += ( outDiff[j] >> 24 ) & 0xFF; dr += ( outDiff[j] >> 16 ) & 0xFF; dg += ( outDiff[j] >> 8 ) & 0xFF; db += outDiff[j] & 0xFF;
							nx += outNrmX[j]; ny += outNrmY[j];
							if ( outBentX && outBentY ) { bnx += (*outBentX)[j]; bny += (*outBentY)[j]; }
							if ( outSkyVis ) sv += (*outSkyVis)[j];
							sr += ( outSpec[j] >> 16 ) & 0xFF; sg += ( outSpec[j] >> 8 ) & 0xFF;
							lr += ( outFo76L[j] >> 16 ) & 0xFF; lg += ( outFo76L[j] >> 8 ) & 0xFF; lb += outFo76L[j] & 0xFF;
							rr += ( outFo76R[j] >> 16 ) & 0xFF; rg += ( outFo76R[j] >> 8 ) & 0xFF; rb += outFo76R[j] & 0xFF;
							if ( outRmaos ) {
								const quint32 mp = (*outRmaos)[j];
								ma += ( mp >> 24 ) & 0xFF; mr += ( mp >> 16 ) & 0xFF; mg += ( mp >> 8 ) & 0xFF; mb += mp & 0xFF;
							}
							if ( outEmis ) {
								const quint32 ep = (*outEmis)[j];
								ea += ( ep >> 24 ) & 0xFF; er += ( ep >> 16 ) & 0xFF; eg += ( ep >> 8 ) & 0xFF; eb += ep & 0xFF;
							}
							if ( outMacroClass )
								mcVotes[(*outMacroClass)[j] & 3U]++;
							n++;
						}
					}
					if ( n > 0 ) {
						outDiff[i] = ( ( da / n ) << 24 ) | ( ( dr / n ) << 16 ) | ( ( dg / n ) << 8 ) | ( db / n );
						outNrmX[i] = quint8( nx / n ); outNrmY[i] = quint8( ny / n );
						if ( outBentX && outBentY ) { (*outBentX)[i] = quint8( bnx / n ); (*outBentY)[i] = quint8( bny / n ); }
						if ( outSkyVis ) (*outSkyVis)[i] = quint8( sv / n );
						outSpec[i] = 0xFF000000U | ( ( sr / n ) << 16 ) | ( ( sg / n ) << 8 ) | 0x80U;
						outFo76L[i] = 0xFF000000U | ( ( lr / n ) << 16 ) | ( ( lg / n ) << 8 ) | ( lb / n );
						outFo76R[i] = 0xFF000000U | ( ( rr / n ) << 16 ) | ( ( rg / n ) << 8 ) | ( rb / n );
						if ( outRmaos )
							(*outRmaos)[i] = ( ( ma / n ) << 24 ) | ( ( mr / n ) << 16 ) | ( ( mg / n ) << 8 ) | ( mb / n );
						if ( outEmis )
							(*outEmis)[i] = ( ( ea / n ) << 24 ) | ( ( er / n ) << 16 ) | ( ( eg / n ) << 8 ) | ( eb / n );
						if ( outMacroClass ) {
							quint8 winMc = 0;
							int bestMc = mcVotes[0];
							for ( int mc = 1; mc < 4; mc++ ) {
								if ( mcVotes[mc] > bestMc ) { bestMc = mcVotes[mc]; winMc = quint8( mc ); }
							}
							(*outMacroClass)[i] = winMc;
						}
						nextFilled[i] = 1;
						nextChart[i] = domCid;
						localChanged = true;
					}
				}
			}
			if ( localChanged )
				changed.store( true, std::memory_order_relaxed );
		};
		if ( nThreads <= 1U || atlasH < 64 ) {
			dilateBand( 0, atlasH );
		} else {
			std::vector<std::thread> dilW;
			dilW.reserve( nThreads );
			for ( unsigned int t = 0; t < nThreads; t++ ) {
				const int y0 = int( ( qint64( atlasH ) * t ) / nThreads );
				const int y1 = int( ( qint64( atlasH ) * ( t + 1 ) ) / nThreads );
				if ( y0 < y1 )
					dilW.emplace_back( dilateBand, y0, y1 );
			}
			for ( auto & th : dilW ) th.join();
		}
		filled.swap( nextFilled );
		dilChart.swap( nextChart );
		if ( !changed.load( std::memory_order_relaxed ) ) break;
	}
	for ( size_t i = 0; i < nPix; i++ ) {
		if ( !filled[i] )
			outDiff[i] = avgDiff;
	}
}

// Wave 100: Mild luma-preserving minification chroma restore before BC1 export.
// Compensates for brick+mortar optical averaging without shifting Rec.709 luma or tinting greys/whites.
static void applyChromaPreserve( std::vector<quint32> & diffPx, float satBoost )
{
	if ( satBoost <= 1.001f )
		return;
	for ( quint32 & p : diffPx ) {
		const float r = float( ( p >> 16 ) & 0xFF ) * ( 1.0f / 255.0f );
		const float g = float( ( p >> 8 ) & 0xFF ) * ( 1.0f / 255.0f );
		const float b = float( p & 0xFF ) * ( 1.0f / 255.0f );
		const float mx = std::max( r, std::max( g, b ) );
		const float mn = std::min( r, std::min( g, b ) );
		const float sat = ( mx > 1e-4f ) ? ( ( mx - mn ) / mx ) : 0.0f;
		if ( sat <= 0.03f )
			continue; // Keep pure greys/whites (e.g. Concord Church) 100% neutral
		const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
		const float nr = qBound( 0.0f, y + ( r - y ) * satBoost, 1.0f );
		const float ng = qBound( 0.0f, y + ( g - y ) * satBoost, 1.0f );
		const float nb = qBound( 0.0f, y + ( b - y ) * satBoost, 1.0f );
		p = ( p & 0xFF000000U )
			| ( quint32( qBound( 0, int( nr * 255.0f + 0.5f ), 255 ) ) << 16 )
			| ( quint32( qBound( 0, int( ng * 255.0f + 0.5f ), 255 ) ) << 8 )
			| quint32( qBound( 0, int( nb * 255.0f + 0.5f ), 255 ) );
	}
}

// ============================================================================
// 9. Emit Single Clean BSTriShape NIF (FO4 bs_ver=130 or FO76 bs_ver=155)
// ============================================================================
// Wave 123: Write an exact .pbrm v6 binary-envelope + JSON material file and round-trip validate it
// via pbrmParse() (matching both NifSkope pbrmfile.cpp and Fusion Shaders PBRM.cpp!).
static bool writePbrmV6( const QString & outPath, const QString & texBase, const QString & texNorm,
	const QString & texRmaos, const QString & texEmis, bool hasEmis, bool & outValid,
	const QString & texSkyVis = QString() )
{
	outValid = false;
	auto makeSlot = []( bool enabled, const QString & path, const QJsonObject & vals ) {
		QJsonObject o;
		o.insert( QStringLiteral( "enabled" ), enabled );
		o.insert( QStringLiteral( "path" ), path );
		o.insert( QStringLiteral( "values" ), vals );
		return o;
	};
	QJsonObject vBase;
	vBase.insert( QStringLiteral( "base_color_override" ), false );
	vBase.insert( QStringLiteral( "geometry_opacity_override" ), true );
	vBase.insert( QStringLiteral( "geometry_opacity" ), 1.0 );

	const bool hasNorm = !texNorm.isEmpty();
	const bool hasRmaos = !texRmaos.isEmpty();

	QJsonObject vNorm;
	vNorm.insert( QStringLiteral( "geometry_normal_override" ), !hasNorm );
	vNorm.insert( QStringLiteral( "geometry_normal_strength" ), 1.0 );

	QJsonObject vRmaos;
	vRmaos.insert( QStringLiteral( "specular_roughness_override" ), !hasRmaos );
	if ( !hasRmaos )
		vRmaos.insert( QStringLiteral( "specular_roughness" ), 0.78 );
	vRmaos.insert( QStringLiteral( "base_metalness_override" ), !hasRmaos );
	if ( !hasRmaos )
		vRmaos.insert( QStringLiteral( "base_metalness" ), 0.0 );
	vRmaos.insert( QStringLiteral( "ambient_occlusion_override" ), !hasRmaos );
	if ( !hasRmaos )
		vRmaos.insert( QStringLiteral( "ambient_occlusion" ), 1.0 );
	vRmaos.insert( QStringLiteral( "rmaos_alpha_carries" ), QStringLiteral( "Specular Weight" ) );
	vRmaos.insert( QStringLiteral( "specular_weight_override" ), !hasRmaos );
	if ( !hasRmaos )
		vRmaos.insert( QStringLiteral( "specular_weight" ), 0.5 );

	QJsonObject vEmis;
	vEmis.insert( QStringLiteral( "emission_color_override" ), !hasEmis );
	vEmis.insert( QStringLiteral( "emission_luminance" ), hasEmis ? 100.0 : 0.0 );
	vEmis.insert( QStringLiteral( "emission_mask_override" ), true );
	vEmis.insert( QStringLiteral( "emission_mask" ), 1.0 );

	QJsonObject uv;
	uv.insert( QStringLiteral( "primaryBaseColor" ), makeSlot( true, texBase, vBase ) );
	uv.insert( QStringLiteral( "primaryNormal" ), makeSlot( hasNorm, hasNorm ? texNorm : QString(), vNorm ) );
	uv.insert( QStringLiteral( "primaryRmaos" ), makeSlot( hasRmaos, hasRmaos ? texRmaos : QString(), vRmaos ) );
	uv.insert( QStringLiteral( "primaryEmissive" ), makeSlot( hasEmis, hasEmis ? texEmis : QString(), vEmis ) );

	QJsonObject root;
	root.insert( QStringLiteral( "schema" ), QStringLiteral( "FO4.PBRM.Material" ) );
	root.insert( QStringLiteral( "schemaVersion" ), 6 );
	root.insert( QStringLiteral( "shader" ), QStringLiteral( "Standard" ) );
	root.insert( QStringLiteral( "hlodBentNormalInNormalBA" ), hasNorm && hasRmaos );
	if ( !texSkyVis.isEmpty() )
		root.insert( QStringLiteral( "hlodSkyVisPath" ), texSkyVis );
	root.insert( QStringLiteral( "primaryUv" ), uv );

	const QByteArray json = QJsonDocument( root ).toJson( QJsonDocument::Compact );
	QByteArray bytes;
	bytes.reserve( 12 + json.size() );
	bytes.append( "PBRM", 4 );
	const quint32 ver = 6U;
	const quint32 len = quint32( json.size() );
	char hdr[8];
	hdr[0] = char( ver & 0xFF ); hdr[1] = char( ( ver >> 8 ) & 0xFF );
	hdr[2] = char( ( ver >> 16 ) & 0xFF ); hdr[3] = char( ( ver >> 24 ) & 0xFF );
	hdr[4] = char( len & 0xFF ); hdr[5] = char( ( len >> 8 ) & 0xFF );
	hdr[6] = char( ( len >> 16 ) & 0xFF ); hdr[7] = char( ( len >> 24 ) & 0xFF );
	bytes.append( hdr, 8 );
	bytes.append( json );

	const PbrmMaterial check = pbrmParse( bytes );
	outValid = check.ok && !check.unsupported;
	QFileInfo fi( outPath );
	QDir().mkpath( fi.absolutePath() );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly ) )
		return false;
	return f.write( bytes ) == bytes.size();
}

static bool writeShellNif( const QString & outPath, const ShellMesh & m,
	quint32 headerVer, quint32 userVer, quint32 bsVer,
	const QString & texD, const QString & texN, const QString & texS,
	const QString & texL, const QString & texR, QString * error,
	const Vector3 & chunkOrigin = Vector3( 0, 0, 0 ), float shapeScale = 1.0f,
	const QString & pbrmMatRef = QString(),
	const std::vector<quint64> * triXespKeys = nullptr,
	int * outXespGroups = nullptr, quint64 * outXespTris = nullptr, int * outXespShapes = nullptr,
	const QString & texE = QString() )
{
	if ( m.idx.size() < 3 || m.pos.empty() ) {
		if ( error ) *error = QStringLiteral( "empty shell mesh" );
		return false;
	}
	const bool isBto = ( shapeScale > 1.001f );
	const float invScale = isBto ? ( 1.0f / shapeScale ) : 1.0f;
	NifModel nif;
	const quint32 useHdr = headerVer ? headerVer : 0x14020007U;
	const quint32 useUser = userVer ? userVer : 12U;
	const quint32 useBs = ( bsVer == 155U || bsVer == 130U ) ? bsVer : 130U;
	if ( !nif.createNew( useHdr, useUser, useBs ) ) {
		if ( error ) *error = QStringLiteral( "failed to create output NIF document" );
		return false;
	}
	nif.holdUpdates( true );
	QModelIndex iRoot = nif.insertNiBlock( QStringLiteral( "NiNode" ) );
	nif.set<QString>( iRoot, "Name", isBto ? QStringLiteral( "obj" ) : QStringLiteral( "HlodRoot" ) );
	nif.set<quint32>( iRoot, "Flags", 14 );
	nif.set<float>( iRoot, "Scale", 1.0f );

	BSVertexDesc desc;
	desc.SetFlag( VertexFlags::VF_VERTEX );
	desc.SetFlag( VertexFlags::VF_UV );
	desc.SetFlag( VertexFlags::VF_NORMAL );
	desc.SetFlag( VertexFlags::VF_TANGENT );
	desc.SetFlag( VertexFlags::VF_FULLPREC );
	desc.ResetAttributeOffsets( useBs );

	// Partition triangles into 1..N BSTriShape batches each with <= 60,000 unique vertices
	// sharing the SAME single baked chunk PBR atlas (matches Bethesda's multi-shape .BTO layout!).
	// Wave 135: Partition by xespKey first (0 = static first, then sorted XESP quest-state keys) so
	// Fusion Shaders / .lodo can toggle quest-state drawables independently while sharing 1 atlas!
	constexpr size_t kMaxVertsPerShape = 60000;
	struct ShapeBatch {
		std::vector<unsigned int> srcVerts;
		QVector<Triangle> tris;
		quint64 xespKey = 0;
		int subIndex = 0;
		int groupBatchCount = 1;
	};
	std::vector<ShapeBatch> batches;
	std::vector<int> vRemap( m.pos.size(), -1 );
	const size_t totalTris = m.idx.size() / 3;
	const bool hasXesp = ( triXespKeys && triXespKeys->size() == totalTris );
	std::map<quint64, std::vector<size_t>> xespGroups;
	for ( size_t t = 0; t < totalTris; t++ ) {
		const quint64 xk = hasXesp ? (*triXespKeys)[t] : 0ULL;
		xespGroups[xk].push_back( t );
	}
	int xespGroupCnt = 0, xespShapeCnt = 0;
	quint64 xespTriCnt = 0;
	for ( const auto & kv : xespGroups ) {
		const quint64 xk = kv.first;
		const auto & tList = kv.second;
		if ( xk != 0ULL ) {
			xespGroupCnt++;
			xespTriCnt += quint64( tList.size() );
		}
		const size_t grpStart = batches.size();
		auto flushBatch = [&]( ShapeBatch & cur ) {
			for ( unsigned int sv : cur.srcVerts )
				vRemap[sv] = -1;
			if ( !cur.tris.isEmpty() ) {
				cur.xespKey = xk;
				batches.push_back( std::move( cur ) );
			}
			cur = ShapeBatch{};
		};
		ShapeBatch curBatch;
		for ( size_t t : tList ) {
			const unsigned int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
			size_t addNew = ( vRemap[i0] < 0 ? 1 : 0 ) + ( vRemap[i1] < 0 ? 1 : 0 ) + ( vRemap[i2] < 0 ? 1 : 0 );
			if ( curBatch.srcVerts.size() + addNew > kMaxVertsPerShape && !curBatch.tris.isEmpty() )
				flushBatch( curBatch );
			auto mapV = [&]( unsigned int sv ) -> quint16 {
				if ( vRemap[sv] < 0 ) {
					vRemap[sv] = int( curBatch.srcVerts.size() );
					curBatch.srcVerts.push_back( sv );
				}
				return quint16( vRemap[sv] );
			};
			const quint16 a = mapV( i0 ), b = mapV( i1 ), c = mapV( i2 );
			curBatch.tris.append( Triangle( a, b, c ) );
		}
		flushBatch( curBatch );
		const int grpCount = int( batches.size() - grpStart );
		for ( size_t bi = grpStart; bi < batches.size(); bi++ ) {
			batches[bi].subIndex = int( bi - grpStart );
			batches[bi].groupBatchCount = grpCount;
		}
		if ( xk != 0ULL )
			xespShapeCnt += grpCount;
	}
	if ( outXespGroups ) *outXespGroups = xespGroupCnt;
	if ( outXespTris ) *outXespTris = xespTriCnt;
	if ( outXespShapes ) *outXespShapes = xespShapeCnt;

	Vector3 allMin( 3.4e38f, 3.4e38f, 3.4e38f ), allMax( -3.4e38f, -3.4e38f, -3.4e38f );
	std::vector<int> shapeBlocks;
	shapeBlocks.reserve( batches.size() );
	for ( size_t bi = 0; bi < batches.size(); bi++ ) {
		ShapeBatch & sb = batches[bi];
		// Wave 123: meshoptimizer GPU post-transform vertex-cache + sequential vertex-fetch optimization
		// (remaps sb.srcVerts & sb.tris in lockstep so pos/uv/nrm/tang/bitan stay 100% locked!).
		if ( !sb.tris.isEmpty() && !sb.srcVerts.empty() ) {
			const size_t nIdx = size_t( sb.tris.size() ) * 3;
			const size_t nV = sb.srcVerts.size();
			std::vector<unsigned int> optIdx( nIdx );
			for ( int t = 0; t < sb.tris.size(); t++ ) {
				optIdx[size_t( t ) * 3 + 0] = sb.tris[t].v1();
				optIdx[size_t( t ) * 3 + 1] = sb.tris[t].v2();
				optIdx[size_t( t ) * 3 + 2] = sb.tris[t].v3();
			}
			meshopt_optimizeVertexCache( optIdx.data(), optIdx.data(), nIdx, nV );
			std::vector<unsigned int> remap( nV );
			const size_t uniqV = meshopt_optimizeVertexFetchRemap( remap.data(), optIdx.data(), nIdx, nV );
			if ( uniqV > 0 && uniqV <= nV ) {
				std::vector<unsigned int> newSrcVerts( uniqV );
				for ( size_t v = 0; v < nV; v++ ) {
					if ( remap[v] != ~0u && remap[v] < uniqV )
						newSrcVerts[remap[v]] = sb.srcVerts[v];
				}
				sb.srcVerts.swap( newSrcVerts );
				for ( int t = 0; t < sb.tris.size(); t++ ) {
					sb.tris[t] = Triangle(
						quint16( remap[optIdx[size_t( t ) * 3 + 0]] ),
						quint16( remap[optIdx[size_t( t ) * 3 + 1]] ),
						quint16( remap[optIdx[size_t( t ) * 3 + 2]] ) );
				}
			}
		}
		QModelIndex iShape = nif.insertNiBlock( QStringLiteral( "BSTriShape" ) );
		QString sName;
		if ( sb.xespKey != 0ULL ) {
			const QString baseTag = QString( "xesp_%1_%2" )
				.arg( quint32( sb.xespKey >> 1 ), 8, 16, QChar( '0' ) )
				.arg( int( sb.xespKey & 1ULL ) );
			sName = ( sb.groupBatchCount == 1 ) ? baseTag : QString( "%1_%2" ).arg( baseTag ).arg( sb.subIndex );
		} else {
			sName = isBto
				? ( sb.groupBatchCount == 1 ? QStringLiteral( "obj" ) : QString( "obj_%1" ).arg( sb.subIndex ) )
				: ( sb.groupBatchCount == 1 ? QStringLiteral( "RemeshedShape_NotAlphaTested_Merged" )
					: QString( "RemeshedShape_%1" ).arg( sb.subIndex ) );
		}
		nif.set<QString>( iShape, "Name", sName );
		nif.set<quint32>( iShape, "Flags", 14 );
		if ( isBto )
			nif.set<Vector3>( iShape, "Translation", chunkOrigin );
		nif.set<float>( iShape, "Scale", shapeScale );

		const quint32 nv = quint32( sb.srcVerts.size() );
		const quint32 nt = quint32( sb.tris.size() );
		nif.set<BSVertexDesc>( iShape, "Vertex Desc", desc );
		nif.set<quint32>( iShape, "Num Vertices", nv );
		nif.set<quint32>( iShape, "Num Triangles", nt );
		nif.set<quint32>( iShape, "Data Size", nv * quint32( desc.GetVertexSize() ) + nt * 6U );

		nif.setState( BaseModel::Processing );
		QModelIndex iVD = nif.getIndex( iShape, "Vertex Data" );
		nif.updateArraySize( iVD );
		Vector3 bmin( 3.4e38f, 3.4e38f, 3.4e38f ), bmax( -3.4e38f, -3.4e38f, -3.4e38f );
		for ( quint32 v = 0; v < nv; v++ ) {
			const unsigned int sv = sb.srcVerts[v];
			const QModelIndex row = nif.index( int( v ), 0, iVD );
			const Vector3 p = isBto ? ( ( m.pos[sv] - chunkOrigin ) * invScale ) : m.pos[sv];
			for ( int k = 0; k < 3; k++ ) {
				bmin[k] = std::min( bmin[k], p[k] ); bmax[k] = std::max( bmax[k], p[k] );
				allMin[k] = std::min( allMin[k], p[k] ); allMax[k] = std::max( allMax[k], p[k] );
			}
			const Vector3 & n = m.nrm[sv];
			const Vector3 & bu = m.bitan[sv]; // dP/du -> Bitangent X/Y/Z (normalMap.r)
			const Vector3 & tv = m.tang[sv];  // dP/dv -> Tangent (normalMap.g)
			nif.set<Vector3>( row, "Vertex", p );
			nif.set<HalfVector2>( row, "UV", HalfVector2( m.uv[sv] ) );
			nif.set<ByteVector3>( row, "Normal", ByteVector3( n ) );
			nif.set<ByteVector3>( row, "Tangent", ByteVector3( tv ) );
			nif.set<float>( row, "Bitangent X", bu[0] );
			nif.set<float>( row, "Bitangent Y", bu[1] );
			nif.set<float>( row, "Bitangent Z", bu[2] );
		}
		QModelIndex iTris = nif.getIndex( iShape, "Triangles" );
		nif.updateArraySize( iTris );
		nif.setArray<Triangle>( iTris, sb.tris );
		const Vector3 bc = ( bmin + bmax ) * 0.5f;
		const float br = ( bmax - bc ).length();
		const QModelIndex iBound = nif.getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			nif.set<Vector3>( iBound, "Center", bc );
			nif.set<float>( iBound, "Radius", br );
		}
		if ( useBs >= 155U ) {
			const QModelIndex iBBox = nif.getIndex( iShape, "Bounding Box" );
			if ( iBBox.isValid() ) {
				nif.set<Vector3>( iBBox, "Center", bc );
				nif.set<Vector3>( iBBox, "Dimensions", ( bmax - bmin ) * 0.5f );
			}
		}
		nif.restoreState();

		QModelIndex iShader = nif.insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
		QModelIndex iTexSet = nif.insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
		if ( useBs >= 155U ) {
			const QModelIndex iSPData = nif.getIndex( iShader, "Shader Property Data" );
			if ( iSPData.isValid() ) {
				nif.set<quint32>( iSPData, "Shader Type", 0 );
				nif.set<quint32>( iSPData, "Num SF1", 1 );
				nif.set<quint32>( iSPData, "Num SF2", 2 );
				QModelIndex iSf1 = nif.getIndex( iSPData, "SF1" );
				QModelIndex iSf2 = nif.getIndex( iSPData, "SF2" );
				nif.updateArraySize( iSf1 );
				nif.updateArraySize( iSf2 );
				nif.set<quint32>( nif.index( 0, 0, iSf1 ), 1740048692U ); // ZBUFFER_TEST
				nif.set<quint32>( nif.index( 0, 0, iSf2 ), 3166356979U ); // ZBUFFER_WRITE
				nif.set<quint32>( nif.index( 1, 0, iSf2 ), 731263983U );  // PBR
				nif.setLink( iSPData, "Texture Set", nif.getBlockNumber( iTexSet ) );
				nif.set<float>( iSPData, "Smoothness", 1.0f );
				nif.set<float>( iSPData, "Specular Strength", 1.0f );
			}
			nif.set<uint>( iTexSet, "Num Textures", 11 );
			nif.updateArraySize( iTexSet, "Textures" );
			QModelIndex iArr = nif.getIndex( iTexSet, "Textures" );
			nif.set<QString>( nif.index( 0, 0, iArr ), texD );
			nif.set<QString>( nif.index( 1, 0, iArr ), texN );
			nif.set<QString>( nif.index( 9, 0, iArr ), texR );
			nif.set<QString>( nif.index( 10, 0, iArr ), texL );
		} else {
			if ( !pbrmMatRef.isEmpty() )
				nif.set<QString>( iShader, "Name", pbrmMatRef );
			nif.set<quint32>( iShader, "Shader Type", texE.isEmpty() ? 0U : 2U ); // 2 = ST_GlowShader (multiplies Own_Emit by Textures[2] _e.dds)
			quint32 sf1 = 0x80000201U; // Specular | Cast_Shadows | ZBuffer_Test
			quint32 sf2 = 1U;          // ZBuffer_Write
			if ( !texE.isEmpty() ) {
				sf1 |= ( 1U << 22 );   // SLSF1_Own_Emit
				sf2 |= ( 1U << 6 );    // SLSF2_Glow_Map (glproperty.cpp:2086)
			}
			nif.set<quint32>( iShader, "Shader Flags 1", sf1 );
			nif.set<quint32>( iShader, "Shader Flags 2", sf2 );
			nif.setLink( iShader, "Texture Set", nif.getBlockNumber( iTexSet ) );
			nif.set<float>( iShader, "Smoothness", 0.25f );             // Matte painted wood/brick/roofs (no chrome glare!)
			nif.set<float>( iShader, "Specular Strength", 0.25f );
			if ( !texE.isEmpty() ) {
				nif.set<Color3>( iShader, "Emissive Color", Color3( 1.0f, 1.0f, 1.0f ) );
				nif.set<float>( iShader, "Emissive Multiple", 1.0f );
			}
			nif.set<uint>( iTexSet, "Num Textures", 10 );
			nif.updateArraySize( iTexSet, "Textures" );
			QModelIndex iArr = nif.getIndex( iTexSet, "Textures" );
			nif.set<QString>( nif.index( 0, 0, iArr ), texD );
			nif.set<QString>( nif.index( 1, 0, iArr ), texN );
			if ( !texE.isEmpty() )
				nif.set<QString>( nif.index( 2, 0, iArr ), texE );
			nif.set<QString>( nif.index( 7, 0, iArr ), texS );
		}
		nif.setLink( iShape, "Shader Property", nif.getBlockNumber( iShader ) );
		shapeBlocks.push_back( nif.getBlockNumber( iShape ) );
	}

	if ( isBto ) {
		const Vector3 allBc = ( allMin + allMax ) * 0.5f;
		QModelIndex iBoundNode = nif.insertNiBlock( QStringLiteral( "BSMultiBoundNode" ) );
		nif.set<quint32>( iBoundNode, "Flags", 14 );
		nif.set<float>( iBoundNode, "Scale", 1.0f );
		nif.set<quint32>( iBoundNode, "Culling Mode", 1 );
		QModelIndex iMb = nif.insertNiBlock( QStringLiteral( "BSMultiBound" ) );
		QModelIndex iAabb = nif.insertNiBlock( QStringLiteral( "BSMultiBoundAABB" ) );
		nif.set<Vector3>( iAabb, "Position", allBc * shapeScale );
		nif.set<Vector3>( iAabb, "Extent", ( allMax - allMin ) * ( 0.5f * shapeScale ) );
		nif.setLink( iMb, "Data", nif.getBlockNumber( iAabb ) );
		nif.setLink( iBoundNode, "Multi Bound", nif.getBlockNumber( iMb ) );

		QModelIndex iBnCh = nif.getIndex( iBoundNode, "Children" );
		nif.set<quint32>( iBoundNode, "Num Children", quint32( shapeBlocks.size() ) );
		nif.updateArraySize( iBnCh );
		for ( size_t bi = 0; bi < shapeBlocks.size(); bi++ )
			nif.setLink( nif.index( int( bi ), 0, iBnCh ), shapeBlocks[bi] );

		QModelIndex iCh = nif.getIndex( iRoot, "Children" );
		nif.set<quint32>( iRoot, "Num Children", 1 );
		nif.updateArraySize( iCh );
		nif.setLink( nif.index( 0, 0, iCh ), nif.getBlockNumber( iBoundNode ) );
	} else {
		QModelIndex iCh = nif.getIndex( iRoot, "Children" );
		nif.set<quint32>( iRoot, "Num Children", quint32( shapeBlocks.size() ) );
		nif.updateArraySize( iCh );
		for ( size_t bi = 0; bi < shapeBlocks.size(); bi++ )
			nif.setLink( nif.index( int( bi ), 0, iCh ), shapeBlocks[bi] );
	}

	nif.holdUpdates( false );
	nif.updateModel();
	QFileInfo fi( outPath );
	QDir().mkpath( fi.absolutePath() );
	if ( !nif.saveToFile( outPath ) ) {
		if ( error ) *error = QString( "failed to write output NIF: %1" ).arg( outPath );
		return false;
	}
	return true;
}

} // namespace

bool hlodRemeshNif( const HlodRemeshOptions & opts, QString * report, QString * error )
{
	QElapsedTimer timer;
	timer.start();
	if ( opts.inputNif.isEmpty() || opts.outputNif.isEmpty() || opts.atlasBase.isEmpty() ) {
		if ( error ) *error = QStringLiteral( "inputNif, outputNif, and atlasBase are required" );
		return false;
	}
	const int tier = ( opts.tier == 4 || opts.tier == 16 || opts.tier == 32 ) ? opts.tier : 8;
	int targetTris = opts.targetTris > 0 ? opts.targetTris : ( tier == 4 ? 24000 : tier == 8 ? 10000 : tier == 16 ? 2200 : 800 );
	const int atlasW = opts.atlasW > 0 ? opts.atlasW : ( tier == 4 ? 2048 : tier == 8 ? 1024 : 512 );
	const int atlasH = opts.atlasH > 0 ? opts.atlasH : ( tier == 4 ? 2048 : tier == 8 ? 1024 : tier == 16 ? 512 : 256 );
	float voxelSize = opts.voxelSize > 0.0f ? opts.voxelSize : ( tier == 4 ? 12.0f : tier == 8 ? 24.0f : tier == 16 ? 48.0f : 96.0f );
	const bool preferXatlas = !opts.uvMode.startsWith( QLatin1String( "card" ), Qt::CaseInsensitive );

	AssetStack assets;
	assets.init( opts.dataRoot, opts.resources );

	std::vector<SrcMaterial> materials;
	TriBvh bvh;
	quint32 hdrVer = 0, usrVer = 0, bsVer = 0;
	if ( !loadSourceNif( opts.inputNif, assets, materials, bvh, hdrVer, usrVer, bsVer, error ) )
		return false;
	const size_t inTris = bvh.tris.size();

	// Stage 1 & 2: Voxelization + Exterior 6-Connected BFS + Surface Nets + Nearest-Source Snap
	int nx = 0, ny = 0, nz = 0;
	ShellMesh shell;
	if ( !extractWatertightSurfaceNets( bvh, voxelSize, nx, ny, nz, shell, error ) )
		return false;
	const size_t shellTris = shell.idx.size() / 3;
	if ( shellTris == 0 ) {
		if ( error ) *error = QStringLiteral( "Surface Nets produced 0 triangles" );
		return false;
	}

	// Stage 3 & 4: Bilateral Plane-Snap + Manifold Garland-Heckbert QEM + Checked UV Unwrap
	const int rawNonManif = countNonManifoldEdges( shell );
	bilateralPlaneSnapWalls( shell, 2, voxelSize );
	ShellMesh working = shell;
	simplifyShellManifoldQem( working, targetTris, voxelSize );
	int qemNonManif = countNonManifoldEdges( working );
	int chartCount = 0;
	float fillPct = 0.0f;
	float texelWorldSize = 16.0f;
	if ( !unwrapAndPackAuto( working, atlasW, atlasH, chartCount, fillPct, texelWorldSize, error, nullptr, preferXatlas, 65535 ) )
		return false;
	if ( working.pos.size() > 65535 ) {
		targetTris = std::max( 200, std::min( targetTris / 2, 18000 ) );
		working = shell;
		simplifyShellManifoldQem( working, targetTris, voxelSize );
		qemNonManif = countNonManifoldEdges( working );
		if ( !unwrapAndPackAuto( working, atlasW, atlasH, chartCount, fillPct, texelWorldSize, error, nullptr, false ) )
			return false;
		if ( working.pos.size() > 65535 ) {
			if ( error ) *error = QString( "UV-split shell has %1 vertices (> 65535 limit); pass smaller --target-tris" )
				.arg( working.pos.size() );
			return false;
		}
	}
	shell = std::move( working );
	const size_t qemTris = shell.idx.size() / 3;

	// Measure true post-QEM triangle surface deviation (centroids + edge midpoints -> source BVH, in meters)
	std::vector<float> devs;
	devs.reserve( qemTris * 4 );
	for ( size_t t = 0; t < qemTris; t++ ) {
		const Vector3 & p0 = shell.pos[shell.idx[t * 3]];
		const Vector3 & p1 = shell.pos[shell.idx[t * 3 + 1]];
		const Vector3 & p2 = shell.pos[shell.idx[t * 3 + 2]];
		const Vector3 pts[4] = {
			( p0 + p1 + p2 ) * ( 1.0f / 3.0f ),
			( p0 + p1 ) * 0.5f,
			( p1 + p2 ) * 0.5f,
			( p2 + p0 ) * 0.5f
		};
		for ( const Vector3 & p : pts ) {
			int ti = -1; Vector3 cp; float u = 0, v = 0, d2 = 0;
			if ( bvh.nearestTriangle( p, voxelSize * 16.0f, ti, cp, u, v, d2 ) )
				devs.push_back( std::sqrt( d2 ) / 70.0f );
		}
	}
	float medDevM = 0.0f, p95DevM = 0.0f;
	if ( !devs.empty() ) {
		std::sort( devs.begin(), devs.end() );
		medDevM = devs[devs.size() / 2];
		p95DevM = devs[std::min( devs.size() - 1, devs.size() * 95 / 100 )];
	}

	// Stage 5: Row-Band Race-Free 2x2 SSAA CastFromOutside Multi-Threaded 3D BVH PBR Atlas Baker + 24-Pass Dilation
	std::vector<quint32> diffPx, specPx, fo76LPx, fo76RPx;
	std::vector<quint8> nrmX, nrmY;
	float hitPct = 0.0f;
	hydrateMaterialTextures( materials, assets );
	bakePbrAtlas( shell, bvh, materials, atlasW, atlasH, voxelSize, texelWorldSize, bsVer >= 155U,
		diffPx, nrmX, nrmY, specPx, fo76LPx, fo76RPx, hitPct );
	releaseMaterialTextures( materials, assets );
	applyChromaPreserve( diffPx, ( tier <= 8 ) ? 1.15f : 1.22f );

	const QString dPath = opts.atlasBase + QStringLiteral( "_d.dds" );
	const QString nPath = opts.atlasBase + QStringLiteral( "_n.dds" );
	const QString sPath = opts.atlasBase + QStringLiteral( "_s.dds" );
	const QString lPath = opts.atlasBase + QStringLiteral( "_l.dds" );
	const QString rPath = opts.atlasBase + QStringLiteral( "_r.dds" );
	if ( !writeDdsBc1( dPath, atlasW, atlasH, diffPx, true ) ) {
		if ( error ) *error = QString( "failed to write %1" ).arg( dPath );
		return false;
	}
	if ( !writeDdsBc5( nPath, atlasW, atlasH, nrmX, nrmY, bsVer >= 155U ) ) {
		if ( error ) *error = QString( "failed to write %1" ).arg( nPath );
		return false;
	}
	if ( !writeDdsBc1( sPath, atlasW, atlasH, specPx, false ) ) {
		if ( error ) *error = QString( "failed to write %1" ).arg( sPath );
		return false;
	}
	if ( bsVer >= 155U ) {
		if ( !writeDdsBc1( lPath, atlasW, atlasH, fo76LPx, false ) ) {
			if ( error ) *error = QString( "failed to write %1" ).arg( lPath );
			return false;
		}
		if ( !writeDdsBc1( rPath, atlasW, atlasH, fo76RPx, true ) ) {
			if ( error ) *error = QString( "failed to write %1" ).arg( rPath );
			return false;
		}
	}

	auto nifTexRef = []( const QString & absPath ) -> QString {
		QString norm = QDir::cleanPath( absPath );
		const int idx = norm.indexOf( QLatin1String( "/textures/" ), 0, Qt::CaseInsensitive );
		if ( idx >= 0 ) {
			norm = norm.mid( idx + 1 );
		} else {
			fprintf( stderr, "hlod-remesh: warning: '%s' has no '/textures/' segment; emitting 'textures\\%s'\n",
				absPath.toLocal8Bit().constData(), QFileInfo( norm ).fileName().toLocal8Bit().constData() );
			norm = QStringLiteral( "textures/" ) + QFileInfo( norm ).fileName();
		}
		norm.replace( QChar( '/' ), QChar( '\\' ) );
		return norm;
	};
	if ( !writeShellNif( opts.outputNif, shell, hdrVer, usrVer, bsVer,
		nifTexRef( dPath ), nifTexRef( nPath ), nifTexRef( sPath ),
		nifTexRef( lPath ), nifTexRef( rPath ), error ) )
		return false;

	const double elapsedS = double( timer.elapsed() ) * 0.001;
	if ( report ) {
		*report = QString( "hlod-remesh: tier=%1 in_tris=%2 voxel_grid=%3x%4x%5 (vox=%6u) "
			"shell_tris=%7 qem_tris=%8 verts=%9 raw_nm=%10 qem_nm=%11 charts=%12 atlas=%13x%14 atlas_fill=%15% texels_hit=%16% "
			"median_dev=%17m p95_dev=%18m elapsed=%19s" )
			.arg( tier ).arg( inTris ).arg( nx ).arg( ny ).arg( nz ).arg( double( voxelSize ), 0, 'f', 1 )
			.arg( shellTris ).arg( qemTris ).arg( shell.pos.size() ).arg( rawNonManif ).arg( qemNonManif ).arg( chartCount ).arg( atlasW ).arg( atlasH )
			.arg( double( fillPct ), 0, 'f', 1 ).arg( double( hitPct ), 0, 'f', 1 )
			.arg( double( medDevM ), 0, 'f', 2 ).arg( double( p95DevM ), 0, 'f', 2 )
			.arg( elapsedS, 0, 'f', 2 );
	}
	return true;
}

// ============================================================================
// Wave 121 Stage A: planar-region retriangulation PROBE (telemetry only; WW_HLOD_W121_PROBE=1).
// Region-grows near-planar patches on the post-QEM cluster shell, classifies vertices
// (interior / collinear 2-region boundary = removable; corners, 3+ regions, open edges = kept)
// and estimates the triangle count of an ideal per-region retriangulation:
//   tris(region) = K_kept + 2 * (loops - 1) - 2.
// It never modifies the mesh.
// ============================================================================
struct PlanarProbeStats
{
	quint64 tris[3] = { 0, 0, 0 };
	quint64 est[6][3] = {}; // [cosIdx*3 + tolIdx][cat]
	quint64 regions[6] = {};
	quint64 openEdges = 0;
	qint64 ms = 0;
};

static void probePlanarRetri( const ShellMesh & m, float maxDev, int cat, PlanarProbeStats & st )
{
	QElapsedTimer tm;
	tm.start();
	const size_t nt = m.idx.size() / 3;
	if ( nt == 0 )
		return;
	const int c = std::min( std::max( cat, 0 ), 2 );
	st.tris[c] += nt;

	std::vector<Vector3> fn( nt ), fc( nt );
	std::vector<float> fa( nt );
	for ( size_t t = 0; t < nt; t++ ) {
		const Vector3 & p0 = m.pos[m.idx[t * 3]], & p1 = m.pos[m.idx[t * 3 + 1]], & p2 = m.pos[m.idx[t * 3 + 2]];
		Vector3 n = Vector3::crossproduct( p1 - p0, p2 - p0 );
		const float l = n.length();
		fa[t] = 0.5f * l;
		fn[t] = ( l > 1e-8f ) ? n * ( 1.0f / l ) : Vector3( 0, 0, 1 );
		fc[t] = ( p0 + p1 + p2 ) * ( 1.0f / 3.0f );
	}

	// Edge adjacency (manifold pairs only; open and non-manifold edges stay -1)
	struct EK { quint64 key; int slot; bool operator<( const EK & o ) const { return key < o.key; } };
	std::vector<EK> ek;
	ek.reserve( nt * 3 );
	for ( size_t t = 0; t < nt; t++ ) {
		for ( int k = 0; k < 3; k++ ) {
			const unsigned int a = m.idx[t * 3 + size_t( k )], b = m.idx[t * 3 + size_t( ( k + 1 ) % 3 )];
			ek.push_back( { ( quint64( std::min( a, b ) ) << 32 ) | quint64( std::max( a, b ) ), int( t * 3 ) + k } );
		}
	}
	std::sort( ek.begin(), ek.end() );
	std::vector<int> adj( nt * 3, -1 );
	std::vector<char> vOpen( m.pos.size(), 0 );
	for ( size_t i = 0; i < ek.size(); ) {
		size_t j = i + 1;
		while ( j < ek.size() && ek[j].key == ek[i].key ) j++;
		if ( j - i == 2 ) {
			adj[size_t( ek[i].slot )] = ek[i + 1].slot / 3;
			adj[size_t( ek[i + 1].slot )] = ek[i].slot / 3;
		} else {
			if ( j - i == 1 ) st.openEdges++;
			vOpen[size_t( ek[i].key >> 32 )] = 1;
			vOpen[size_t( ek[i].key & 0xFFFFFFFFULL )] = 1;
		}
		i = j;
	}

	std::vector<int> order( nt );
	std::iota( order.begin(), order.end(), 0 );
	std::sort( order.begin(), order.end(), [&]( int a, int b ) { return fa[size_t( a )] > fa[size_t( b )]; } );

	static const float kTolMul[3] = { 0.25f, 0.5f, 1.0f };
	static const float kCos[2] = { 0.906f, 0.0f }; // 25 deg facet test, or plane-deviation only
	for ( int vi = 0; vi < 6; vi++ ) {
		const int ti = vi % 3;
		const float cosMax = kCos[vi / 3];
		const float tol = std::max( 0.5f, maxDev * kTolMul[ti] );
		std::vector<int> reg( nt, -1 );
		int nReg = 0;
		std::vector<int> queue;
		for ( int seed : order ) {
			if ( reg[size_t( seed )] >= 0 )
				continue;
			const int rid = nReg++;
			reg[size_t( seed )] = rid;
			Vector3 sumN = fn[size_t( seed )] * std::max( fa[size_t( seed )], 1e-6f );
			Vector3 sumC = fc[size_t( seed )] * std::max( fa[size_t( seed )], 1e-6f );
			float sumA = std::max( fa[size_t( seed )], 1e-6f );
			Vector3 pn = fn[size_t( seed )], pc = fc[size_t( seed )];
			queue.clear();
			queue.push_back( seed );
			for ( size_t qi = 0; qi < queue.size(); qi++ ) {
				const int t = queue[qi];
				for ( int k = 0; k < 3; k++ ) {
					const int u = adj[size_t( t ) * 3 + size_t( k )];
					if ( u < 0 || reg[size_t( u )] >= 0 )
						continue;
					if ( Vector3::dotproduct( fn[size_t( u )], pn ) < cosMax )
						continue;
					bool ok = true;
					for ( int q = 0; q < 3 && ok; q++ ) {
						const Vector3 & p = m.pos[m.idx[size_t( u ) * 3 + size_t( q )]];
						if ( std::fabs( Vector3::dotproduct( p - pc, pn ) ) > tol ) ok = false;
					}
					if ( !ok )
						continue;
					reg[size_t( u )] = rid;
					queue.push_back( u );
					const float w = std::max( fa[size_t( u )], 1e-6f );
					sumN += fn[size_t( u )] * w;
					sumC += fc[size_t( u )] * w;
					sumA += w;
					const float nl = sumN.length();
					if ( nl > 1e-8f ) pn = sumN * ( 1.0f / nl );
					pc = sumC * ( 1.0f / sumA );
				}
			}
		}
		st.regions[vi] += quint64( nReg );

		// Distinct regions per vertex
		std::vector<quint64> vr;
		vr.reserve( nt * 3 );
		for ( size_t t = 0; t < nt; t++ )
			for ( int k = 0; k < 3; k++ )
				vr.push_back( ( quint64( m.idx[t * 3 + size_t( k )] ) << 32 ) | quint64( unsigned( reg[t] ) ) );
		std::sort( vr.begin(), vr.end() );
		vr.erase( std::unique( vr.begin(), vr.end() ), vr.end() );
		std::vector<quint8> vRegCnt( m.pos.size(), 0 );
		for ( quint64 x : vr ) {
			quint8 & cnt = vRegCnt[size_t( x >> 32 )];
			if ( cnt < 255 ) cnt++;
		}

		// Region-boundary edges: (region, a, b) and per-vertex boundary neighbours
		struct BE { int r; unsigned int a, b; };
		std::vector<BE> be;
		std::vector<quint64> vNb;
		for ( size_t t = 0; t < nt; t++ ) {
			for ( int k = 0; k < 3; k++ ) {
				const int u = adj[t * 3 + size_t( k )];
				if ( u >= 0 && reg[size_t( u )] == reg[t] )
					continue;
				const unsigned int a = m.idx[t * 3 + size_t( k )], b = m.idx[t * 3 + size_t( ( k + 1 ) % 3 )];
				be.push_back( { reg[t], a, b } );
				vNb.push_back( ( quint64( a ) << 32 ) | quint64( b ) );
				vNb.push_back( ( quint64( b ) << 32 ) | quint64( a ) );
			}
		}
		std::sort( vNb.begin(), vNb.end() );
		vNb.erase( std::unique( vNb.begin(), vNb.end() ), vNb.end() );

		// Kept / removable classification
		std::vector<char> kept( m.pos.size(), 1 );
		for ( size_t v = 0; v < m.pos.size(); v++ ) {
			if ( vOpen[v] || vRegCnt[v] == 0 ) continue;
			if ( vRegCnt[v] == 1 ) { kept[v] = 0; continue; }
			if ( vRegCnt[v] != 2 ) continue;
			auto lo = std::lower_bound( vNb.begin(), vNb.end(), quint64( v ) << 32 );
			auto hi = std::lower_bound( vNb.begin(), vNb.end(), ( quint64( v ) + 1 ) << 32 );
			if ( hi - lo != 2 ) continue;
			const Vector3 & pa = m.pos[size_t( *lo & 0xFFFFFFFFULL )];
			const Vector3 & pb = m.pos[size_t( *( lo + 1 ) & 0xFFFFFFFFULL )];
			const Vector3 ab = pb - pa;
			const float abl = ab.length();
			if ( abl < 1e-6f ) continue;
			const float dLine = Vector3::crossproduct( m.pos[v] - pa, ab ).length() / abl;
			const float along = Vector3::dotproduct( m.pos[v] - pa, ab ) / ( abl * abl );
			if ( dLine <= tol && along > 0.0f && along < 1.0f ) kept[v] = 0;
		}

		// Per-region estimate from kept boundary vertices and boundary loops
		std::vector<int> regTris( size_t( nReg ), 0 );
		for ( size_t t = 0; t < nt; t++ ) regTris[size_t( reg[t] )]++;
		std::vector<char> regHasBnd( size_t( nReg ), 0 );
		std::sort( be.begin(), be.end(), []( const BE & x, const BE & y ) { return x.r < y.r; } );
		quint64 estSum = 0;
		std::vector<unsigned int> lv;
		std::vector<int> par;
		for ( size_t i = 0; i < be.size(); ) {
			size_t j = i;
			while ( j < be.size() && be[j].r == be[i].r ) j++;
			regHasBnd[size_t( be[i].r )] = 1;
			lv.clear();
			for ( size_t e = i; e < j; e++ ) { lv.push_back( be[e].a ); lv.push_back( be[e].b ); }
			std::sort( lv.begin(), lv.end() );
			lv.erase( std::unique( lv.begin(), lv.end() ), lv.end() );
			par.resize( lv.size() );
			std::iota( par.begin(), par.end(), 0 );
			auto fr = [&]( int x ) { while ( par[size_t( x )] != x ) { par[size_t( x )] = par[size_t( par[size_t( x )] )]; x = par[size_t( x )]; } return x; };
			for ( size_t e = i; e < j; e++ ) {
				const int ia = int( std::lower_bound( lv.begin(), lv.end(), be[e].a ) - lv.begin() );
				const int ib = int( std::lower_bound( lv.begin(), lv.end(), be[e].b ) - lv.begin() );
				const int ra = fr( ia ), rb = fr( ib );
				if ( ra != rb ) par[size_t( rb )] = ra;
			}
			int loops = 0, K = 0;
			for ( size_t q = 0; q < lv.size(); q++ ) {
				if ( fr( int( q ) ) == int( q ) ) loops++;
				if ( kept[lv[q]] ) K++;
			}
			K = std::max( K, 3 * loops );
			const int est = std::max( 1, K + 2 * ( loops - 1 ) - 2 );
			estSum += quint64( std::min( est, regTris[size_t( be[i].r )] ) );
			i = j;
		}
		for ( int r = 0; r < nReg; r++ )
			if ( !regHasBnd[size_t( r )] ) estSum += quint64( regTris[size_t( r )] );
		st.est[vi][c] += estSum;
	}
	st.ms += tm.elapsed();
}

bool hlodRemeshChunkFromBto( const QString & btoPath, const QString & atlasBaseOut,
	const QString & dataRoot, const QStringList & resources, int dim,
	QString * reportOut, QString * errOut,
	const std::function<bool( float, float, float & )> & terrainZFn,
	bool emitPbrm,
	const std::vector<HlodBakeLight> & chunkLights,
	float waterZ,
	const HlodWorldDensityCtx * worldDensity,
	const std::vector<HlodProtoGroup> * protoGroups,
	HlodRawSource * rawSource )
{
	QElapsedTimer timer;
	timer.start();
	if ( btoPath.isEmpty() || atlasBaseOut.isEmpty() ) {
		if ( errOut ) *errOut = QStringLiteral( "btoPath and atlasBaseOut are required" );
		return false;
	}
	const int tier = ( dim >= 32 ) ? 32 : ( dim >= 16 ) ? 16 : ( dim >= 8 ) ? 8 : 4;
	const bool isLod16 = emitPbrm && ( dim == 16 );
	const bool isLod32 = emitPbrm && ( dim >= 32 );
	const bool wantFullPbrmTex = emitPbrm && !isLod16 && !isLod32;
	// Wave 132 + 157: LOD4/LOD8/LOD16/LOD32 voxel ladder (11/18/26/48u; maxGridAxis=228 caps per-cluster RAM!)
	const float baseVox = ( tier == 4 ) ? 11.0f : ( tier == 8 ) ? 18.0f : ( tier == 16 ) ? 26.0f : 48.0f;

	AssetStack assets;
	assets.init( dataRoot, resources );

	std::vector<SrcMaterial> materials;
	TriBvh bvh;
	quint32 hdrVer = 0, usrVer = 0, bsVer = 0;
	Vector3 chunkOrigin( 0, 0, 0 );
	int sidecarPbrmCount = 0;
	QElapsedTimer tLoad;
	tLoad.start();
	const bool usedRawHandoff = ( rawSource != nullptr );
	std::vector<HlodCanopyTree> canopyTrees;
	if ( rawSource && !rawSource->canopyTrees.empty() )
		canopyTrees = std::move( rawSource->canopyTrees );
	const bool loadedOk = usedRawHandoff
		? loadSourceFromRaw( *rawSource, assets, materials, bvh, hdrVer, usrVer, bsVer, errOut, &chunkOrigin, &sidecarPbrmCount )
		: loadSourceNif( btoPath, assets, materials, bvh, hdrVer, usrVer, bsVer, errOut, &chunkOrigin, &sidecarPbrmCount );
	const qint64 loadMs = tLoad.elapsed();
	if ( !loadedOk )
		return false;
	const size_t inTris = bvh.tris.size();
	if ( inTris == 0 ) {
		if ( errOut ) *errOut = QStringLiteral( "no source triangles in BTO" );
		return false;
	}

	// Wave 115: Atomic Whole-Object Cohesive Clustering (ZERO mid-building planar slices!)
	// Step 1: Weld triangles sharing a 2.0u-quantized vertex into indivisible atomic mesh components.
	auto packCell = []( int gx, int gy, int gz ) -> quint64 {
		const quint64 ux = quint64( qint64( gx ) + 1048576LL ) & 0x1FFFFFULL;
		const quint64 uy = quint64( qint64( gy ) + 1048576LL ) & 0x1FFFFFULL;
		const quint64 uz = quint64( qint64( gz ) + 1048576LL ) & 0x1FFFFFULL;
		return ( ux << 42 ) | ( uy << 21 ) | uz;
	};
	std::vector<int> triUf( inTris );
	std::iota( triUf.begin(), triUf.end(), 0 );
	// Wave 121: one sample per unique welded vertex (per category) for the triangle-distance linkage below
	struct LinkSample { int tri, corner; };
	std::vector<LinkSample> linkSamples;
	linkSamples.reserve( inTris );
	auto findTri = [&]( int x ) {
		while ( triUf[size_t( x )] != x ) { triUf[size_t( x )] = triUf[size_t( triUf[size_t( x )] )]; x = triUf[size_t( x )]; }
		return x;
	};
	auto uniteTri = [&]( int a, int b ) {
		const int r0 = findTri( a ), r1 = findTri( b );
		if ( r0 != r1 ) triUf[size_t( r1 )] = r0;
	};
	quint64 bakeOnlySrcTris = 0;
	QHash<int, std::vector<int>> protoSrcTris;
	{
		// Wave 135 + 137 + 148: Weld strictly within identical (category, xespKey); skip category==3 (obj-bakeonly)
		// and Wave 148 canonical shared-UV prototypes (tr.protoId >= 0, routed straight to 1-per-prototype clusters)!
		QHash<quint64, int> vertFirstTri[3];
		QHash<quint64, QHash<quint64, int>> xespVertFirstTri[3];
		constexpr float kInvWeld = 0.5f; // 2.0u vertex weld tolerance (per category: Arch/Rock/Prop never weld!)
		for ( size_t t = 0; t < inTris; t++ ) {
			const SrcTri & tr = bvh.tris[t];
			if ( tr.category == 3 ) {
				bakeOnlySrcTris++;
				continue;
			}
			if ( tr.protoId >= 0 ) {
				protoSrcTris[tr.protoId].push_back( int( t ) );
				continue;
			}
			const int catIdx = std::min<int>( tr.category, 2 );
			auto & vMap = ( tr.xespKey == 0ULL ) ? vertFirstTri[catIdx] : xespVertFirstTri[catIdx][tr.xespKey];
			for ( int k = 0; k < 3; k++ ) {
				const quint64 vk = packCell(
					int( std::floor( tr.p[k][0] * kInvWeld ) ),
					int( std::floor( tr.p[k][1] * kInvWeld ) ),
					int( std::floor( tr.p[k][2] * kInvWeld ) ) );
				auto it = vMap.constFind( vk );
				if ( it == vMap.constEnd() ) {
					vMap.insert( vk, int( t ) );
					linkSamples.push_back( { int( t ), k } );
				} else
					uniteTri( int( t ), it.value() );
			}
		}
	}

	struct AtomicComp {
		std::vector<int> tris;
		Vector3 bmin = Vector3( 3.4e38f, 3.4e38f, 3.4e38f );
		Vector3 bmax = Vector3( -3.4e38f, -3.4e38f, -3.4e38f );
		Vector3 centroid = Vector3( 0, 0, 0 );
		quint8 category = 0;
		quint64 xespKey = 0;
	};
	std::vector<AtomicComp> comps;
	{
		QHash<int, int> rootToComp;
		for ( size_t t = 0; t < inTris; t++ ) {
			if ( bvh.tris[t].category == 3 || bvh.tris[t].protoId >= 0 )
				continue; // Wave 137 + 148: obj-bakeonly stays in BVH only; protoId>=0 goes to proto clusters!
			const int r = findTri( int( t ) );
			auto it = rootToComp.constFind( r );
			int cid = -1;
			if ( it == rootToComp.constEnd() ) {
				cid = int( comps.size() );
				rootToComp.insert( r, cid );
				comps.emplace_back();
				comps.back().category = bvh.tris[t].category;
				comps.back().xespKey = bvh.tris[t].xespKey;
			} else {
				cid = it.value();
			}
			AtomicComp & ac = comps[size_t( cid )];
			ac.tris.push_back( int( t ) );
			const SrcTri & tr = bvh.tris[t];
			for ( int k = 0; k < 3; k++ ) {
				ac.bmin[k] = std::min( ac.bmin[k], tr.bmin[k] );
				ac.bmax[k] = std::max( ac.bmax[k], tr.bmax[k] );
			}
		}
		for ( AtomicComp & ac : comps )
			ac.centroid = ( ac.bmin + ac.bmax ) * 0.5f;
	}
	std::vector<int>().swap( triUf );

	// Wave 121: low flat Arch pieces (sidewalks, curbs, plazas, steps: <= 96u tall) never link two buildings.
	// Their AABB runs along a whole street and chained the Concord museum + church + block into one cluster.
	// They are re-filed as Props so Phase B absorbs one-owner pieces and keeps multi-owner ones as free
	// ground shells (never dropped). OFF by default: on Concord it re-filed 20k pieces and did NOT separate
	// the museum from the church (the cut comes from the span splitter, see clusterDiag). WW_HLOD_W121_GROUNDLINK=1 turns it on.
	const bool w121GroundSplit = qEnvironmentVariableIntValue( "WW_HLOD_W121_GROUNDLINK" ) != 0;
	std::vector<quint8> isGroundComp( comps.size(), 0 );
	int groundComps = 0;
	if ( w121GroundSplit ) {
		for ( size_t ci = 0; ci < comps.size(); ci++ ) {
			AtomicComp & ac = comps[ci];
			if ( ac.category == 0 && ( ac.bmax[2] - ac.bmin[2] ) <= 96.0f ) {
				ac.category = 2;
				isGroundComp[ci] = 1;
				groundComps++;
			}
		}
	}

	// Step 2: Group touching atomic components into cohesive building IDs using tight 12u (0.17m)
	// 3D AABB intersection tolerance (welds modular walls/roofs/spires of one building, never bridges streets!).
	// Wave 126: at LOD16/32, allow Arch-Arch city-block merging up to 1.0*baseVox (48u/96u) so adjacent
	// row-houses & rooftop penthouses merge into cohesive blocks instead of hitting cluster caps!
	const float expandU = 12.0f;
	const float archExpandU = ( tier == 4 ) ? 8.0f : ( tier == 8 ) ? 12.0f : ( tier == 16 ) ? 48.0f : 96.0f;
	const float cellH = ( tier == 4 ) ? 32.0f : ( tier == 8 ) ? 48.0f : ( tier == 16 ) ? 64.0f : 128.0f;
	const float invCell = 1.0f / cellH;
	const size_t nComps = comps.size();
	std::vector<int> compUf( nComps );
	std::iota( compUf.begin(), compUf.end(), 0 );
	auto findComp = [&]( int x ) {
		while ( compUf[size_t( x )] != x ) { compUf[size_t( x )] = compUf[size_t( compUf[size_t( x )] )]; x = compUf[size_t( x )]; }
		return x;
	};
	auto uniteComp = [&]( int a, int b ) {
		const int r0 = findComp( a ), r1 = findComp( b );
		if ( r0 != r1 ) compUf[size_t( r1 )] = r0;
	};
	auto aabbOverlap = [&]( int a, int b ) -> bool {
		const AtomicComp & ca = comps[size_t( a )];
		const AtomicComp & cb = comps[size_t( b )];
		const float exp = ( ca.category == 0 && cb.category == 0 ) ? archExpandU : expandU;
		return ( ca.bmin[0] - exp <= cb.bmax[0] + exp ) && ( cb.bmin[0] - exp <= ca.bmax[0] + exp )
			&& ( ca.bmin[1] - exp <= cb.bmax[1] + exp ) && ( cb.bmin[1] - exp <= ca.bmax[1] + exp )
			&& ( ca.bmin[2] - exp <= cb.bmax[2] + exp ) && ( cb.bmin[2] - exp <= ca.bmax[2] + exp );
	};
	// Wave 121: TRIANGLE-distance linkage. Two atomic components touch only when a welded vertex of one lies
	// within expandU of a TRIANGLE of the other (global BVH query). The 12u AABB test alone chained diagonal
	// fences/debris/walls across a whole town (Concord: one group cut 4x by the span splitter, museum split in
	// half, back half + church in one cluster). The grid below stays as the candidate list; linked() decides.
	// WW_HLOD_W121_TRILINK=0 restores the pure-AABB grouping.
	const bool w121TriLink = !qEnvironmentVariableIsSet( "WW_HLOD_W121_TRILINK" )
		|| qEnvironmentVariableIntValue( "WW_HLOD_W121_TRILINK" ) != 0;
	QSet<quint64> touchPairs;
	qint64 triLinkMs = 0;
	qsizetype touchPairCount = 0;
	if ( w121TriLink ) {
		QElapsedTimer tl;
		tl.start();
		std::vector<int> triComp( inTris, -1 );
		for ( size_t ci = 0; ci < nComps; ci++ )
			for ( int t : comps[ci].tris )
				triComp[size_t( t )] = int( ci );
		const unsigned int nThreads = std::max( 1u, std::thread::hardware_concurrency() );
		std::vector<std::vector<quint64>> perThread( nThreads );
		std::vector<std::thread> workers;
		const size_t nS = linkSamples.size();
		for ( unsigned int th = 0; th < nThreads; th++ ) {
			workers.emplace_back( [&, th]() {
				auto & out = perThread[th];
				int seen[16];
				const size_t a = nS * th / nThreads, b = nS * ( th + 1 ) / nThreads;
				for ( size_t s = a; s < b; s++ ) {
					const LinkSample & ls = linkSamples[s];
					const int ca = triComp[size_t( ls.tri )];
					const bool caArch = ( ca >= 0 && comps[size_t( ca )].category == 0 );
					const float qRad = caArch ? archExpandU : expandU;
					const float exp2 = expandU * expandU;
					const Vector3 & sp = bvh.tris[size_t( ls.tri )].p[ls.corner];
					int nSeen = 0;
					bvh.forEachTriWithin( sp, qRad, [&]( int u ) {
						const int cb = triComp[size_t( u )];
						if ( cb == ca || cb < 0 ) return;
						if ( !caArch || comps[size_t( cb )].category != 0 ) {
							if ( qRad > expandU ) {
								float cu = 0.0f, cv = 0.0f;
								const Vector3 df = TriBvh::closestPointOnTri( sp, bvh.tris[size_t( u )], cu, cv ) - sp;
								if ( Vector3::dotproduct( df, df ) > exp2 ) return;
							}
						}
						for ( int q = 0; q < nSeen; q++ ) if ( seen[q] == cb ) return;
						if ( nSeen < 16 ) seen[nSeen++] = cb;
						const quint64 lo = quint64( unsigned( std::min( ca, cb ) ) ), hi = quint64( unsigned( std::max( ca, cb ) ) );
						out.push_back( ( lo << 32 ) | hi );
					} );
				}
				std::sort( out.begin(), out.end() );
				out.erase( std::unique( out.begin(), out.end() ), out.end() );
			} );
		}
		for ( auto & w : workers ) w.join();
		size_t total = 0;
		for ( auto & v : perThread ) total += v.size();
		touchPairs.reserve( qsizetype( total ) );
		for ( auto & v : perThread )
			for ( quint64 k : v ) touchPairs.insert( k );
		triLinkMs = tl.elapsed();
		touchPairCount = touchPairs.size();
	}
	std::vector<LinkSample>().swap( linkSamples );
	auto linked = [&]( int a, int b ) -> bool {
		if ( !aabbOverlap( a, b ) ) return false;
		if ( !w121TriLink ) return true;
		const quint64 lo = quint64( unsigned( std::min( a, b ) ) ), hi = quint64( unsigned( std::max( a, b ) ) );
		return touchPairs.contains( ( lo << 32 ) | hi );
	};
	int propAbsorbed = 0, propBridgeSkipped = 0;
	// Wave 121: a Prop touching >= 2 Arch buildings (wreck, fence, banner wedged between them) is DROPPED
	// at chunk tiers instead of becoming its own shell: that shell fills the gap and visually welds the two
	// buildings (Concord: Museum of Freedom + church). WW_HLOD_W121_DROPBRIDGE=0 keeps the W120 behaviour.
	const bool w121DropBridge = !qEnvironmentVariableIsSet( "WW_HLOD_W121_DROPBRIDGE" )
		|| qEnvironmentVariableIntValue( "WW_HLOD_W121_DROPBRIDGE" ) != 0;
	std::vector<quint8> dropComp( nComps, 0 );
	int propBridgeDropped = 0;
	{
		QHash<quint64, std::vector<int>> compGrid;
		std::vector<int> largeComps;
		for ( size_t ci = 0; ci < nComps; ci++ ) {
			const AtomicComp & ac = comps[ci];
			const float cExp = ( ac.category == 0 ) ? archExpandU : expandU;
			const int gx0 = int( std::floor( ( ac.bmin[0] - cExp ) * invCell ) );
			const int gx1 = int( std::floor( ( ac.bmax[0] + cExp ) * invCell ) );
			const int gy0 = int( std::floor( ( ac.bmin[1] - cExp ) * invCell ) );
			const int gy1 = int( std::floor( ( ac.bmax[1] + cExp ) * invCell ) );
			const int gz0 = int( std::floor( ( ac.bmin[2] - cExp ) * invCell ) );
			const int gz1 = int( std::floor( ( ac.bmax[2] + cExp ) * invCell ) );
			const qint64 nCells = qint64( gx1 - gx0 + 1 ) * qint64( gy1 - gy0 + 1 ) * qint64( gz1 - gz0 + 1 );
			if ( nCells <= 4096 ) {
				for ( int gz = gz0; gz <= gz1; gz++ )
					for ( int gy = gy0; gy <= gy1; gy++ )
						for ( int gx = gx0; gx <= gx1; gx++ )
							compGrid[packCell( gx, gy, gz )].push_back( int( ci ) );
			} else {
				largeComps.push_back( int( ci ) );
			}
		}
		// Wave 116B Phase A: Build Arch (cat==0) and Rock (cat==1) clusters strictly within same category
		// so a Prop or Rock can NEVER bridge two separate Arch buildings!
		for ( auto it = compGrid.constBegin(); it != compGrid.constEnd(); ++it ) {
			const auto & bucket = it.value();
			const size_t nb = bucket.size();
			if ( nb < 2 ) continue;
			for ( size_t i = 0; i < nb; i++ ) {
				const int a = bucket[i];
				const quint8 ca = comps[size_t( a )].category;
				if ( ca == 2 ) continue;
				for ( size_t j = i + 1; j < nb; j++ ) {
					const int b = bucket[j];
					if ( ca == comps[size_t( b )].category
						&& comps[size_t( a )].xespKey == comps[size_t( b )].xespKey
						&& findComp( a ) != findComp( b ) && linked( a, b ) )
						uniteComp( a, b );
				}
			}
		}
		for ( int lc : largeComps ) {
			const quint8 cl = comps[size_t( lc )].category;
			if ( cl == 2 ) continue;
			for ( size_t ci = 0; ci < nComps; ci++ ) {
				if ( lc != int( ci ) && cl == comps[ci].category
					&& comps[size_t( lc )].xespKey == comps[ci].xespKey
					&& findComp( lc ) != findComp( int( ci ) ) && linked( lc, int( ci ) ) )
					uniteComp( lc, int( ci ) );
			}
		}

		// Wave 116B Phase B: Single-Owner Prop Absorption!
		// A Prop touching EXACTLY ONE finalized Arch cluster (shutters, drainpipes, awnings, rooftop AC)
		// is absorbed into that Arch building; a Prop touching >= 2 Arch clusters (bridging fence/banner/pole)
		// is NEVER allowed to bridge them and stays a free Prop!
		std::vector<int> propArchOwner( nComps, -1 );
		std::vector<quint8> propMultiArch( nComps, 0 );
		auto notePropArchTouch = [&]( int pIdx, int aIdx ) {
			if ( propMultiArch[size_t( pIdx )] ) return;
			const int rArch = findComp( aIdx );
			if ( propArchOwner[size_t( pIdx )] < 0 ) propArchOwner[size_t( pIdx )] = rArch;
			else if ( propArchOwner[size_t( pIdx )] != rArch ) propMultiArch[size_t( pIdx )] = 1;
		};
		for ( auto it = compGrid.constBegin(); it != compGrid.constEnd(); ++it ) {
			const auto & bucket = it.value();
			const size_t nb = bucket.size();
			if ( nb < 2 ) continue;
			for ( size_t i = 0; i < nb; i++ ) {
				const int a = bucket[i];
				const quint8 ca = comps[size_t( a )].category;
				if ( ca == 1 ) continue;
				for ( size_t j = i + 1; j < nb; j++ ) {
					const int b = bucket[j];
					const quint8 cb = comps[size_t( b )].category;
					if ( ca == 2 && cb == 0 && !propMultiArch[size_t( a )] && linked( a, b ) )
						notePropArchTouch( a, b );
					else if ( ca == 0 && cb == 2 && !propMultiArch[size_t( b )] && linked( a, b ) )
						notePropArchTouch( b, a );
				}
			}
		}
		for ( int lc : largeComps ) {
			const quint8 cl = comps[size_t( lc )].category;
			if ( cl == 0 ) {
				for ( size_t ci = 0; ci < nComps; ci++ ) {
					if ( comps[ci].category == 2 && !propMultiArch[ci] && linked( lc, int( ci ) ) )
						notePropArchTouch( int( ci ), lc );
				}
			} else if ( cl == 2 ) {
				for ( size_t ci = 0; ci < nComps; ci++ ) {
					if ( comps[ci].category == 0 && !propMultiArch[size_t( lc )] && linked( lc, int( ci ) ) )
						notePropArchTouch( lc, int( ci ) );
				}
			}
		}
		// Wave 130: Keep SetDressing (cat == 2) DECOUPLED from Architecture (cat == 0) voxel shells!
		// Arch buildings remain 100% pure Architecture (never warped/bloated by attached vents/ducts/cars),
		// large SetDressing landmarks (Vertibird, generators, water towers, billboards) form standalone Prop
		// clusters in Phase C, while bridging multi-Arch props still drop cleanly via w121DropBridge!
		std::vector<quint8> isAbsorbedProp( nComps, 0 );
		for ( size_t ci = 0; ci < nComps; ci++ ) {
			if ( comps[ci].category != 2 ) continue;
			if ( propMultiArch[ci] ) {
				propBridgeSkipped++;
				if ( w121DropBridge && !isGroundComp[ci] ) {
					dropComp[ci] = 1;
					propBridgeDropped++;
				}
			}
		}

		// Phase C: Group remaining free-standing (unabsorbed) Props with each other only.
		for ( auto it = compGrid.constBegin(); it != compGrid.constEnd(); ++it ) {
			const auto & bucket = it.value();
			const size_t nb = bucket.size();
			if ( nb < 2 ) continue;
			for ( size_t i = 0; i < nb; i++ ) {
				const int a = bucket[i];
				if ( comps[size_t( a )].category != 2 || isAbsorbedProp[size_t( a )] || dropComp[size_t( a )] ) continue;
				for ( size_t j = i + 1; j < nb; j++ ) {
					const int b = bucket[j];
					if ( comps[size_t( b )].category == 2 && !isAbsorbedProp[size_t( b )] && !dropComp[size_t( b )]
						&& comps[size_t( a )].xespKey == comps[size_t( b )].xespKey
						&& findComp( a ) != findComp( b ) && linked( a, b ) )
						uniteComp( a, b );
				}
			}
		}
		for ( int lc : largeComps ) {
			if ( comps[size_t( lc )].category != 2 || isAbsorbedProp[size_t( lc )] || dropComp[size_t( lc )] ) continue;
			for ( size_t ci = 0; ci < nComps; ci++ ) {
				if ( lc != int( ci ) && comps[ci].category == 2 && !isAbsorbedProp[ci] && !dropComp[ci]
					&& comps[size_t( lc )].xespKey == comps[ci].xespKey
					&& findComp( lc ) != findComp( int( ci ) ) && linked( lc, int( ci ) ) )
					uniteComp( lc, int( ci ) );
			}
		}
	}

	std::vector<std::vector<int>> rawGroups;
	{
		QHash<int, int> rootToGrp;
		for ( size_t ci = 0; ci < nComps; ci++ ) {
			if ( dropComp[ci] )
				continue;
			const int r = findComp( int( ci ) );
			auto it = rootToGrp.constFind( r );
			int gid = -1;
			if ( it == rootToGrp.constEnd() ) {
				gid = int( rawGroups.size() );
				rootToGrp.insert( r, gid );
				rawGroups.emplace_back();
			} else {
				gid = it.value();
			}
			rawGroups[size_t( gid )].push_back( int( ci ) );
		}
	}
	std::vector<int>().swap( compUf );
	QSet<quint64>().swap( touchPairs );

	// Step 3: Whole-component partitioning (NEVER slice an atomic component mid-triangle!).
	// If a dense downtown row-house block exceeds maxClusterSpan, partition WHOLE atomic components
	// by comp.centroid[axis] along the lowest-density street/alley valley!
	const float maxClusterSpan = baseVox * 220.0f;
	std::vector<std::vector<int>> clusters;
	std::vector<quint8> clusterCats;
	std::vector<quint64> clusterXesp;
	struct ClusterDiag { int nComps, bigTris, bigId, depth; };
	std::vector<ClusterDiag> clusterDiag; // WW_HLOD_CLUSTER_DUMP only
	std::function<void( std::vector<int> &&, int )> splitCompGroup = [&]( std::vector<int> && cids, int depth ) {
		if ( cids.empty() )
			return;
		size_t totalTris = 0;
		Vector3 mn( 3.4e38f, 3.4e38f, 3.4e38f ), mx( -3.4e38f, -3.4e38f, -3.4e38f );
		for ( int ci : cids ) {
			const AtomicComp & ac = comps[size_t( ci )];
			totalTris += ac.tris.size();
			for ( int k = 0; k < 3; k++ ) {
				mn[k] = std::min( mn[k], ac.bmin[k] );
				mx[k] = std::max( mx[k], ac.bmax[k] );
			}
		}
		if ( totalTris < 4 )
			return;
		const Vector3 sp = mx - mn;
		const float maxSp = std::max( sp[0], std::max( sp[1], sp[2] ) );
		quint8 grpCat = 2;
		for ( int ci : cids )
			grpCat = std::min( grpCat, comps[size_t( ci )].category );
		if ( maxSp < baseVox * ( grpCat == 0 ? 2.0f : 3.0f ) )
			return; // Wave 126: keep >=2-voxel Arch rooftops/penthouses; skip <3-voxel scatter clutter!
		if ( maxSp <= maxClusterSpan || depth >= 8 || cids.size() <= 1 ) {
			std::vector<int> tids;
			tids.reserve( totalTris );
			quint8 gCat = 2;
			for ( int ci : cids ) {
				const auto & ct = comps[size_t( ci )].tris;
				tids.insert( tids.end(), ct.begin(), ct.end() );
				gCat = std::min( gCat, comps[size_t( ci )].category );
			}
			clusters.push_back( std::move( tids ) );
			clusterCats.push_back( gCat );
			clusterXesp.push_back( comps[size_t( cids[0] )].xespKey );
			{
				size_t big = 0;
				int bigId = -1;
				for ( int ci : cids )
					if ( comps[size_t( ci )].tris.size() > big ) { big = comps[size_t( ci )].tris.size(); bigId = ci; }
				clusterDiag.push_back( { int( cids.size() ), int( big ), bigId, depth } );
			}
			return;
		}
		int axis = 0;
		if ( sp[1] > sp[axis] ) axis = 1;
		if ( sp[2] > sp[axis] ) axis = 2;
		constexpr int kBins = 32;
		size_t hist[kBins] = {};
		const float lo = mn[axis], spanA = std::max( 1e-3f, sp[axis] );
		for ( int ci : cids ) {
			const int bi = qBound( 0, int( ( comps[size_t( ci )].centroid[axis] - lo ) / spanA * float( kBins ) ), kBins - 1 );
			hist[bi] += comps[size_t( ci )].tris.size();
		}
		int bestBin = kBins / 2;
		size_t bestCnt = hist[bestBin];
		for ( int b = kBins / 5; b < kBins - kBins / 5; b++ ) {
			if ( hist[b] < bestCnt ) { bestCnt = hist[b]; bestBin = b; }
		}
		const float splitVal = lo + ( float( bestBin ) + 0.5f ) / float( kBins ) * spanA;
		std::vector<int> left, right;
		left.reserve( cids.size() / 2 );
		right.reserve( cids.size() / 2 );
		for ( int ci : cids ) {
			if ( comps[size_t( ci )].centroid[axis] < splitVal ) left.push_back( ci );
			else right.push_back( ci );
		}
		if ( left.empty() || right.empty() ) {
			const size_t mid = cids.size() / 2;
			std::nth_element( cids.begin(), cids.begin() + ptrdiff_t( mid ), cids.end(), [&]( int a, int b ) {
				return comps[size_t( a )].centroid[axis] < comps[size_t( b )].centroid[axis];
			} );
			left.assign( cids.begin(), cids.begin() + ptrdiff_t( mid ) );
			right.assign( cids.begin() + ptrdiff_t( mid ), cids.end() );
		}
		splitCompGroup( std::move( left ), depth + 1 );
		splitCompGroup( std::move( right ), depth + 1 );
	};
	for ( auto & rg : rawGroups )
		splitCompGroup( std::move( rg ), 0 );
	// Wave 121 diagnostic: WW_HLOD_CLUSTER_DUMP=<file> appends one line per cluster (pre-ranking):
	// "dim idx cat tris minx miny minz maxx maxy maxz" in world units.
	if ( qEnvironmentVariableIsSet( "WW_HLOD_CLUSTER_DUMP" ) ) {
		QFile df( qEnvironmentVariable( "WW_HLOD_CLUSTER_DUMP" ) );
		if ( df.open( QIODevice::Append | QIODevice::Text ) ) {
			QTextStream ds( &df );
			for ( size_t c = 0; c < clusters.size(); c++ ) {
				Vector3 mn( 3.4e38f, 3.4e38f, 3.4e38f ), mx( -3.4e38f, -3.4e38f, -3.4e38f );
				for ( int ti : clusters[c] ) {
					const SrcTri & tr = bvh.tris[size_t( ti )];
					for ( int k = 0; k < 3; k++ ) {
						mn[k] = std::min( mn[k], tr.bmin[k] );
						mx[k] = std::max( mx[k], tr.bmax[k] );
					}
				}
				ds << dim << ' ' << c << ' ' << int( clusterCats[c] ) << ' ' << clusters[c].size()
					<< ' ' << mn[0] << ' ' << mn[1] << ' ' << mn[2] << ' ' << mx[0] << ' ' << mx[1] << ' ' << mx[2];
				const ClusterDiag & cd = clusterDiag[c];
				const AtomicComp & bc = comps[size_t( cd.bigId )];
				ds << ' ' << cd.nComps << ' ' << cd.bigTris << ' ' << cd.depth
					<< ' ' << bc.bmin[0] << ' ' << bc.bmin[1] << ' ' << bc.bmin[2]
					<< ' ' << bc.bmax[0] << ' ' << bc.bmax[1] << ' ' << bc.bmax[2] << '\n';
			}
			// Dropped bridge props as cat 9 (idx = atomic component id)
			for ( size_t ci = 0; ci < nComps; ci++ ) {
				if ( !dropComp[ci] ) continue;
				const AtomicComp & ac = comps[ci];
				ds << dim << ' ' << ci << " 9 " << ac.tris.size()
					<< ' ' << ac.bmin[0] << ' ' << ac.bmin[1] << ' ' << ac.bmin[2]
					<< ' ' << ac.bmax[0] << ' ' << ac.bmax[1] << ' ' << ac.bmax[2] << '\n';
			}
		}
	}
	// Release component scaffolding immediately (peak-RAM cut on 6M-tri Boston chunks)
	std::vector<std::vector<int>>().swap( rawGroups );
	std::vector<AtomicComp>().swap( comps );

	// Wave 148: Append canonical shared-UV repeated Prop/Rock prototypes (1 cluster per unique prototype,
	// deterministically ordered by protoId so cluster IDs & topology stay 100% reproducible!).
	std::vector<int> clusterProtoIds( clusters.size(), -1 );
	if ( protoGroups && !protoGroups->empty() && !protoSrcTris.isEmpty() ) {
		for ( const HlodProtoGroup & grp : *protoGroups ) {
			auto pit = protoSrcTris.find( grp.protoId );
			if ( pit == protoSrcTris.end() || pit.value().size() < 3 || grp.instances.empty() )
				continue;
			clusters.push_back( std::move( pit.value() ) );
			clusterCats.push_back( grp.category );
			clusterXesp.push_back( grp.instances[0].xespKey );
			clusterProtoIds.push_back( grp.protoId );
		}
	}
	protoSrcTris.clear();

	// Filter tiny non-building scatter clutter (rocks/shrubs) so real buildings get large, crisp
	// facade tiles in the atlas. Wave 126 + 136 + 148: raise LOD8 cap to 512 (512/768/1024) and rank Hero Props
	// + repeated shared-UV prototypes in Tier 0 alongside Arch so instanced landmarks are never evicted!
	const double minClusterArea = 64.0 * double( baseVox ) * double( baseVox );
	const double minArchArea = ( tier <= 8 ) ? minClusterArea : ( 32.0 * double( baseVox ) * double( baseVox ) );
	const size_t maxClusters = ( tier == 4 ) ? 1024 : ( tier == 8 ) ? 1024 : ( tier == 16 ) ? 768 : 1024;
	struct RankedCluster { size_t idx; double area; quint8 cat; bool isHero; int protoId; };
	std::vector<RankedCluster> ranked;
	ranked.reserve( clusters.size() );
	for ( size_t c = 0; c < clusters.size(); c++ ) {
		double a = 0.0;
		Vector3 mn( 3.4e38f, 3.4e38f, 3.4e38f ), mx( -3.4e38f, -3.4e38f, -3.4e38f );
		for ( int ti : clusters[c] ) {
			const SrcTri & tr = bvh.tris[size_t( ti )];
			a += 0.5 * double( Vector3::crossproduct( tr.p[1] - tr.p[0], tr.p[2] - tr.p[0] ).length() );
			for ( int k = 0; k < 3; k++ ) {
				mn[k] = std::min( mn[k], tr.bmin[k] );
				mx[k] = std::max( mx[k], tr.bmax[k] );
			}
		}
		const float maxExt = std::max( mx[0] - mn[0], std::max( mx[1] - mn[1], mx[2] - mn[2] ) );
		const quint8 cat = clusterCats[c];
		const int pid = clusterProtoIds[c];
		double rankArea = a;
		bool isHero = ( cat == 0 ) || ( cat == 2 && maxExt >= 350.0f );
		if ( pid >= 0 && protoGroups && size_t( pid ) < protoGroups->size() ) {
			const HlodProtoGroup & grp = (*protoGroups)[size_t( pid )];
			const size_t nInst = grp.instances.size();
			const double s0 = ( !grp.instances.empty() && grp.instances[0].scale > 1e-4f )
				? double( grp.instances[0].scale ) : 1.0;
			const double sRatio = qBound( 1.0, double( grp.maxScale ) / s0, 3.0 );
			if ( nInst >= 2 ) {
				const double mult = std::min( 4.0, sRatio * sRatio * ( 1.0 + 0.35 * std::log2( double( nInst ) ) ) );
				rankArea = a * mult;
				if ( !isLod16 && !isLod32 && double( maxExt ) * sRatio >= 240.0 )
					isHero = true;
			}
		}
		// Wave 242B: LOD16 skips non-hero Props; LOD32 keeps only major skyline landmarks (Arch + large Rock).
		if ( isLod16 && cat == 2 && !isHero )
			continue;
		if ( isLod32 && ( cat == 2 || ( cat == 1 && maxExt < 512.0f ) ) )
			continue;
		const double minA = ( cat == 0 ) ? minArchArea : minClusterArea;
		if ( rankArea >= minA )
			ranked.push_back( { c, rankArea, cat, isHero, pid } );
	}
	if ( ranked.empty() && !( isLod32 && terrainZFn ) ) {
		if ( errOut ) *errOut = QStringLiteral( "no building clusters above minimum area in BTO" );
		return false;
	}
	std::sort( ranked.begin(), ranked.end(), []( const RankedCluster & a, const RankedCluster & b ) {
		if ( a.isHero != b.isHero ) return a.isHero; // Wave 136 + 148: Arch + Hero Props + Repeated Protos in Tier 0!
		return a.area > b.area;
	} );
	int droppedCap[3] = { 0, 0, 0 };
	if ( ranked.size() > maxClusters ) {
		for ( size_t i = maxClusters; i < ranked.size(); i++ )
			droppedCap[std::min<int>( ranked[i].cat, 2 )]++;
		ranked.resize( maxClusters );
	}
	int heroPropsKept = 0;
	for ( const RankedCluster & rc : ranked )
		if ( rc.cat == 2 && rc.isHero ) heroPropsKept++;

	// Stage 1-3 per cluster (<= 128^3 grid cap, freed per iteration) -> combine into 1 watertight chunk ShellMesh
	ShellMesh combined;
	std::vector<int> triClusterIds;
	std::vector<int> triSrcClusterIds;
	std::vector<quint64> triXespKeys;
	std::vector<quint8> activeClusterCats;
	std::vector<float> activeClusterUvBoost;
	std::vector<quint8> activeClusterHeroProp;
	std::vector<quint8> activeClusterDirect;
	QemGateStats qemStats;
	size_t totalShellTris = 0;
	quint64 totalPass1Tris = 0, totalEdgeFlips = 0;
	quint64 totalRayFilledVox = 0;
	quint64 totalSkirtCapped = 0, totalSkirtOverhangSkipped = 0, totalSkirtWaterSkipped = 0;
	quint64 totalSdfVerts = 0, totalSdfTrimmed = 0, totalBorderLocked = 0;
	const float chunkSpan = float( std::max( 1, dim ) ) * 4096.0f;
	const float chunkBoundsXY[4] = {
		chunkOrigin[0],
		chunkOrigin[0] + chunkSpan,
		chunkOrigin[1],
		chunkOrigin[1] + chunkSpan
	};
	int totalRawNm = 0, totalQemNm = 0;
	int activeClusters = 0;
	int catClusters[3] = { 0, 0, 0 }; // Wave 116: arch, rock, prop cluster counts
	const float skirtMargin = ( tier == 4 ) ? 32.0f : ( tier == 8 ) ? 48.0f : ( tier == 16 ) ? 80.0f : 160.0f;
	const auto * pTerrainZ = terrainZFn ? &terrainZFn : nullptr;
	const bool w121Probe = qEnvironmentVariableIntValue( "WW_HLOD_W121_PROBE" ) != 0;
	PlanarProbeStats w121Stats;
	SourceSnapStats w124SnapStats;
	const bool w121CatBudget = !qEnvironmentVariableIsSet( "WW_HLOD_W121_CATBUDGET" )
		|| qEnvironmentVariableIntValue( "WW_HLOD_W121_CATBUDGET" ) != 0;
	// Wave 121 probe: WW_HLOD_W121_DEVSCALE scales the QEM MaxDeviation budget (unset/invalid = 1.0, stock)
	float w121DevScale = 1.0f;
	{
		bool okScale = false;
		const float s = qEnvironmentVariable( "WW_HLOD_W121_DEVSCALE" ).toFloat( &okScale );
		if ( okScale && s > 0.1f && s < 10.0f )
			w121DevScale = s;
	}
	// Wave 134 + 148: Discard unranked clusters immediately & run per-cluster SurfaceNets / Direct meshopt_simplify
	// in parallel across worker threads!
	std::vector<std::vector<int>> rankedTris( ranked.size() );
	std::vector<quint8> rankedCats( ranked.size(), 0 );
	std::vector<quint64> rankedXesp( ranked.size(), 0ULL );
	std::vector<int> rankedProtoIds( ranked.size(), -1 );
	std::vector<quint8> clusterIsSharedProto( ranked.size(), 0 );
	for ( size_t i = 0; i < ranked.size(); i++ ) {
		rankedTris[i] = std::move( clusters[ranked[i].idx] );
		rankedCats[i] = clusterCats[ranked[i].idx];
		rankedXesp[i] = clusterXesp[ranked[i].idx];
		rankedProtoIds[i] = ranked[i].protoId;
		if ( rankedProtoIds[i] >= 0 && protoGroups && size_t( rankedProtoIds[i] ) < protoGroups->size()
			&& (*protoGroups)[size_t( rankedProtoIds[i] )].instances.size() >= 2 )
		{
			clusterIsSharedProto[i] = 1;
		}
		for ( int ti : rankedTris[i] )
			bvh.tris[size_t( ti )].clusterId = int( i );
	}
	std::vector<std::vector<int>>().swap( clusters );
	std::vector<quint8>().swap( clusterCats );
	std::vector<quint64>().swap( clusterXesp );
	std::vector<int>().swap( clusterProtoIds );

	struct ClusterOut {
		ShellMesh shell;
		QemGateStats qem;
		SourceSnapStats snap;
		quint64 shellTris = 0, pass1Tris = 0, edgeFlips = 0;
		quint64 rayFilledVox = 0, skirtCapped = 0, skirtOverhangSkipped = 0, skirtWaterSkipped = 0;
		quint64 sdfVerts = 0, sdfTrimmed = 0, borderLocked = 0;
		quint64 directInTris = 0, directOutTris = 0;
		int rawNm = 0, qemNm = 0;
		quint8 cat = 0;
		bool directHero = false;
		bool valid = false;
	};
	std::vector<ClusterOut> clusterOuts( ranked.size() );
	const int closeRadius = ( tier <= 8 ) ? 1 : 0;
	const float baseDevMult = ( tier == 4 ) ? 0.55f : ( tier == 8 ) ? 0.88f : ( tier == 16 ) ? 1.05f : 1.35f;
	const unsigned int maxWorkerCap = ( inTris > 4000000ULL ) ? 8U : 12U;
	const unsigned int nClusterWorkers = std::max( 1U, std::min<unsigned int>( maxWorkerCap,
		std::min<unsigned int>( std::thread::hardware_concurrency(), unsigned( std::max<size_t>( 1, ranked.size() ) ) ) ) );

	QElapsedTimer tPcQem;
	tPcQem.start();
	std::atomic<size_t> nextClusterIdx{ 0 };
	std::atomic<unsigned int> activeClusterWorkers{ nClusterWorkers };
	const unsigned int hwClusterThreads = std::max( 1U, std::thread::hardware_concurrency() );
	auto clusterWorker = [&]() {
		struct WorkerGuard {
			std::atomic<unsigned int> & cnt;
			~WorkerGuard() { cnt.fetch_sub( 1U ); }
		} guard{ activeClusterWorkers };
		while ( true ) {
			const size_t ri = nextClusterIdx.fetch_add( 1 );
			if ( ri >= ranked.size() )
				break;
			std::vector<int> cTris = std::move( rankedTris[ri] );
			ClusterOut & co = clusterOuts[ri];
			co.cat = rankedCats[ri];

			// Wave 139 + 148: Direct meshopt_simplify for standalone Hero Props (cat == 2, isHero) AND all
			// Wave 148 canonical repeated Prop/Rock prototypes (rankedProtoIds[ri] >= 0): preserves clean
			// silhouettes (cars, cliffs, generators, Vertibirds) & simplifies each prototype ONCE for N instances!
			if ( ( co.cat == 2 && ranked[ri].isHero ) || rankedProtoIds[ri] >= 0 ) {
				struct WeldKey {
					qint64 x, y, z;
					bool operator==( const WeldKey & o ) const { return x == o.x && y == o.y && z == o.z; }
				};
				struct WeldHash {
					size_t operator()( const WeldKey & k ) const {
						const quint64 h = quint64( k.x ) * 73856093ULL
							^ quint64( k.y ) * 19349663ULL
							^ quint64( k.z ) * 83492791ULL;
						return size_t( h ^ ( h >> 33 ) );
					}
				};
				std::unordered_map<WeldKey, unsigned int, WeldHash> weldMap;
				weldMap.reserve( cTris.size() * 2 );
				std::vector<double> sumX, sumY, sumZ;
				std::vector<float> sumNx, sumNy, sumNz;
				std::vector<unsigned int> cntV;
				sumX.reserve( cTris.size() );
				sumY.reserve( cTris.size() );
				sumZ.reserve( cTris.size() );
				sumNx.reserve( cTris.size() );
				sumNy.reserve( cTris.size() );
				sumNz.reserve( cTris.size() );
				cntV.reserve( cTris.size() );
				auto getWelded = [&]( const Vector3 & p, const Vector3 & wn, float wArea ) -> unsigned int {
					const WeldKey wk{
						qint64( std::llround( double( p[0] ) * 2.0 ) ),
						qint64( std::llround( double( p[1] ) * 2.0 ) ),
						qint64( std::llround( double( p[2] ) * 2.0 ) )
					};
					auto it = weldMap.find( wk );
					if ( it != weldMap.end() ) {
						const unsigned int vi = it->second;
						sumX[vi] += double( p[0] );
						sumY[vi] += double( p[1] );
						sumZ[vi] += double( p[2] );
						sumNx[vi] += wn[0] * wArea;
						sumNy[vi] += wn[1] * wArea;
						sumNz[vi] += wn[2] * wArea;
						cntV[vi]++;
						return vi;
					}
					const unsigned int vi = unsigned( cntV.size() );
					weldMap.emplace( wk, vi );
					sumX.push_back( double( p[0] ) );
					sumY.push_back( double( p[1] ) );
					sumZ.push_back( double( p[2] ) );
					sumNx.push_back( wn[0] * wArea );
					sumNy.push_back( wn[1] * wArea );
					sumNz.push_back( wn[2] * wArea );
					cntV.push_back( 1U );
					return vi;
				};
				std::vector<unsigned int> rawIdx;
				rawIdx.reserve( cTris.size() * 3 );
				for ( int ti : cTris ) {
					const SrcTri & tr = bvh.tris[size_t( ti )];
					const float tArea = std::max( 1e-4f, 0.5f * Vector3::crossproduct( tr.p[1] - tr.p[0], tr.p[2] - tr.p[0] ).length() );
					const unsigned int i0 = getWelded( tr.p[0], tr.n[0], tArea );
					const unsigned int i1 = getWelded( tr.p[1], tr.n[1], tArea );
					const unsigned int i2 = getWelded( tr.p[2], tr.n[2], tArea );
					if ( i0 == i1 || i1 == i2 || i2 == i0 )
						continue;
					rawIdx.push_back( i0 );
					rawIdx.push_back( i1 );
					rawIdx.push_back( i2 );
				}
				std::vector<int>().swap( cTris );
				if ( rawIdx.size() < 3 || cntV.empty() )
					continue;
				const size_t nv = cntV.size();
				std::vector<Vector3> weldPos( nv );
				double cx = 0.0, cy = 0.0, cz = 0.0;
				Vector3 pMin( 3.4e38f, 3.4e38f, 3.4e38f ), pMax( -3.4e38f, -3.4e38f, -3.4e38f );
				for ( size_t v = 0; v < nv; v++ ) {
					const double inv = 1.0 / double( cntV[v] );
					weldPos[v] = Vector3( float( sumX[v] * inv ), float( sumY[v] * inv ), float( sumZ[v] * inv ) );
					cx += double( weldPos[v][0] );
					cy += double( weldPos[v][1] );
					cz += double( weldPos[v][2] );
					for ( int k = 0; k < 3; k++ ) {
						pMin[k] = std::min( pMin[k], weldPos[v][k] );
						pMax[k] = std::max( pMax[k], weldPos[v][k] );
					}
				}
				cx /= double( nv ); cy /= double( nv ); cz /= double( nv );
				const Vector3 pSpan = pMax - pMin;
				const float diag = std::sqrt( pSpan[0] * pSpan[0] + pSpan[1] * pSpan[1] + pSpan[2] * pSpan[2] );
				std::vector<float> posF( nv * 3 );
				std::vector<float> nrmF( nv * 3 );
				for ( size_t v = 0; v < nv; v++ ) {
					posF[v * 3] = float( double( weldPos[v][0] ) - cx );
					posF[v * 3 + 1] = float( double( weldPos[v][1] ) - cy );
					posF[v * 3 + 2] = float( double( weldPos[v][2] ) - cz );
					const float nl = std::sqrt( sumNx[v] * sumNx[v] + sumNy[v] * sumNy[v] + sumNz[v] * sumNz[v] );
					if ( nl > 1e-6f ) {
						const float invN = 1.0f / nl;
						nrmF[v * 3] = sumNx[v] * invN;
						nrmF[v * 3 + 1] = sumNy[v] * invN;
						nrmF[v * 3 + 2] = sumNz[v] * invN;
					} else {
						nrmF[v * 3] = 0.0f; nrmF[v * 3 + 1] = 0.0f; nrmF[v * 3 + 2] = 1.0f;
					}
				}
				const size_t origIdx = rawIdx.size();
				const size_t inT = origIdx / 3;
				// Wave 158C: 1080p screen-space triangle density & error budget at actual tier switch distance!
				const float pxWorld = ( tier <= 4 ) ? 20.7f : ( tier <= 8 ) ? 41.5f : ( tier <= 16 ) ? 83.0f : 166.0f;
				const float targetErr = qBound( 0.005f, pxWorld * 0.40f / std::max( diag, 1.0f ), 0.12f );
				const bool isLargeLandmark = ( diag >= 500.0f );
				const double capTris = isLargeLandmark
					? ( ( tier <= 4 ) ? std::min( double( inT ) * 0.35, 1400.0 )
						: ( tier <= 8 ) ? std::min( double( inT ) * 0.20, 650.0 )
						: std::min( double( inT ) * 0.10, 260.0 ) )
					: ( ( tier <= 4 ) ? std::min( double( inT ) * 0.25, 420.0 )
						: ( tier <= 8 ) ? std::min( double( inT ) * 0.12, 160.0 )
						: std::min( double( inT ) * 0.06, 80.0 ) );
				const size_t targetIdx = std::min( origIdx, std::max<size_t>( 72, size_t( capTris ) * 3 ) );
				const float attrWeights[3] = { 0.5f, 0.5f, 0.5f };
				std::vector<unsigned int> simpIdx( origIdx );
				size_t outCnt = meshopt_simplifyWithAttributes( simpIdx.data(), rawIdx.data(), origIdx,
					posF.data(), nv, sizeof( float ) * 3,
					nrmF.data(), sizeof( float ) * 3, attrWeights, 3, nullptr,
					targetIdx, targetErr, meshopt_SimplifyLockBorder, nullptr );
				// If LockBorder froze open seams on multi-piece props well above the 1080p budget, relax border lock gently
				if ( outCnt > targetIdx * 2 && outCnt > 192 ) {
					std::vector<unsigned int> simp2( origIdx );
					const size_t outCnt2 = meshopt_simplifyWithAttributes( simp2.data(), rawIdx.data(), origIdx,
						posF.data(), nv, sizeof( float ) * 3,
						nrmF.data(), sizeof( float ) * 3, attrWeights, 3, nullptr,
						targetIdx, std::min( 0.05f, targetErr * 1.15f ), 0U, nullptr );
					if ( outCnt2 >= 36 && ( outCnt2 % 3 ) == 0 && outCnt2 < outCnt ) {
						simpIdx.swap( simp2 );
						outCnt = outCnt2;
					}
				}
				if ( outCnt >= 3 && ( outCnt % 3 ) == 0 ) {
					simpIdx.resize( outCnt );
				} else {
					simpIdx.swap( rawIdx );
				}
				meshopt_optimizeVertexCache( simpIdx.data(), simpIdx.data(), simpIdx.size(), nv );
				std::vector<unsigned int> remap( nv );
				const size_t uniqV = meshopt_optimizeVertexFetchRemap( remap.data(), simpIdx.data(), simpIdx.size(), nv );
				if ( uniqV < 3 || simpIdx.size() < 3 )
					continue;
				co.shell.pos.resize( uniqV );
				for ( size_t v = 0; v < nv; v++ ) {
					if ( remap[v] != ~0u && remap[v] < uniqV )
						co.shell.pos[remap[v]] = weldPos[v];
				}
				co.shell.idx.resize( simpIdx.size() );
				for ( size_t k = 0; k < simpIdx.size(); k++ )
					co.shell.idx[k] = remap[simpIdx[k]];
				co.directHero = true;
				co.directInTris = origIdx / 3;
				co.directOutTris = co.shell.idx.size() / 3;
				co.shellTris = co.directOutTris;
				co.pass1Tris = co.directOutTris;
				co.rawNm = 0;
				co.qemNm = 0;
				co.valid = true;
				continue;
			}

			TriBvh localBvh;
			localBvh.tris.reserve( cTris.size() );
			for ( int ti : cTris )
				localBvh.tris.push_back( bvh.tris[size_t( ti )] );
			const size_t nClusterTris = cTris.size();
			std::vector<int>().swap( cTris );
			localBvh.build();

			float cVox = baseVox;
			int nx = 0, ny = 0, nz = 0;
			QString cErr;
			// Wave 139: Terrain foundation skirts belong on Arch (cat == 0) only, never on rooftop Props/Rocks!
			const auto * cTerrainZ = ( co.cat == 0 ) ? pTerrainZ : nullptr;
			// Wave 237: Borrow idle cores for giant clusters or tail-straggler clusters without oversubscribing!
			const unsigned int curActive = std::max( 1U, activeClusterWorkers.load() );
			const bool isTailOrGiant = ( nextClusterIdx.load() >= ranked.size() ) || ( nClusterTris >= 25000 );
			const unsigned int innerThreads = isTailOrGiant
				? std::max( 1U, std::min( 6U, hwClusterThreads / curActive ) )
				: 1U;
			if ( !extractWatertightSurfaceNets( localBvh, cVox, nx, ny, nz, co.shell, &cErr, 228, closeRadius,
				true, cTerrainZ, skirtMargin, &co.rayFilledVox, &co.skirtCapped, &co.skirtOverhangSkipped, innerThreads, waterZ, &co.skirtWaterSkipped, &co.sdfVerts, &co.sdfTrimmed ) )
				continue;
			if ( co.shell.idx.size() < 3 )
				continue;
			co.shellTris = co.shell.idx.size() / 3;
			co.rawNm = countNonManifoldEdges( co.shell );

			bilateralPlaneSnapWalls( co.shell, 2, cVox );
			const float catDevMult = ( co.cat == 0 ) ? 1.0f
				: !w121CatBudget ? 1.35f
				: ( co.cat == 1 ) ? 4.0f : 2.7f;
			const float maxDevWorld = baseDevMult * catDevMult * cVox * w121DevScale;
			simplifyShellManifoldQem( co.shell, 12, cVox, maxDevWorld, &co.qem, cTerrainZ, chunkBoundsXY, &co.borderLocked );
			co.pass1Tris = co.shell.idx.size() / 3;
			co.edgeFlips += coplanarEdgeFlip( co.shell, 2 );
			simplifyShellManifoldQem( co.shell, 12, cVox, maxDevWorld, &co.qem, cTerrainZ, chunkBoundsXY, nullptr );
			co.edgeFlips += coplanarEdgeFlip( co.shell, 2 );
			// Wave 124 + 158: Source-plane vertex snap on Arch (full cVox) & lighter snap on voxelized Rock/Prop (0.65*cVox)
			projectShellToSourcePlanes( co.shell, localBvh, ( co.cat == 0 ) ? cVox : ( cVox * 0.65f ), &co.snap, 1U, chunkBoundsXY );
			co.qemNm = countNonManifoldEdges( co.shell );
			co.valid = true;
		}
	};
	if ( nClusterWorkers <= 1U ) {
		clusterWorker();
	} else {
		std::vector<std::thread> cWorkers;
		cWorkers.reserve( nClusterWorkers );
		for ( unsigned int w = 0; w < nClusterWorkers; w++ )
			cWorkers.emplace_back( clusterWorker );
		for ( auto & w : cWorkers ) w.join();
	}
	const qint64 pcQemMs = tPcQem.elapsed();

	// Wave 242B: Enforce QEM triangle budgets for LOD16 (~120k tris) and LOD32 (~30k tris) before cluster merge.
	if ( isLod16 || isLod32 ) {
		const size_t tierTriBudget = isLod32 ? 30000ULL : 120000ULL;
		size_t preMergeTris = 0;
		for ( const ClusterOut & co : clusterOuts )
			if ( co.valid && co.shell.idx.size() >= 3 )
				preMergeTris += co.shell.idx.size() / 3;
		if ( preMergeTris > tierTriBudget ) {
			const double scale = double( tierTriBudget ) / double( preMergeTris );
			for ( ClusterOut & co : clusterOuts ) {
				if ( !co.valid || co.shell.idx.size() < 72 )
					continue;
				const size_t curT = co.shell.idx.size() / 3;
				const int tgtT = std::max( 12, int( std::llround( double( curT ) * scale ) ) );
				if ( size_t( tgtT ) < curT ) {
					const auto * cTerrainZ = ( co.cat == 0 ) ? pTerrainZ : nullptr;
					simplifyShellManifoldQem( co.shell, tgtT, baseVox, 0.0f, &co.qem, cTerrainZ, chunkBoundsXY, nullptr );
				}
			}
		}
	}

	// Deterministic merge in exact ranked order -> bit-identical cluster IDs & topology!
	int directHeroClusters = 0;
	quint64 directHeroInTris = 0, directHeroOutTris = 0;
	std::vector<quint8> clusterIsDirect( ranked.size(), 0 );
	std::vector<int> vertSelfCluster;
	for ( size_t ri = 0; ri < clusterOuts.size(); ri++ ) {
		ClusterOut & co = clusterOuts[ri];
		if ( !co.valid || co.shell.idx.size() < 3 )
			continue;
		if ( co.directHero ) {
			clusterIsDirect[ri] = 1;
			directHeroClusters++;
			directHeroInTris += co.directInTris;
			directHeroOutTris += co.directOutTris;
		}
		totalShellTris += size_t( co.shellTris );
		totalPass1Tris += co.pass1Tris;
		totalEdgeFlips += co.edgeFlips;
		totalRayFilledVox += co.rayFilledVox;
		totalSkirtCapped += co.skirtCapped;
		totalSkirtOverhangSkipped += co.skirtOverhangSkipped;
		totalSkirtWaterSkipped += co.skirtWaterSkipped;
		totalSdfVerts += co.sdfVerts;
		totalSdfTrimmed += co.sdfTrimmed;
		totalBorderLocked += co.borderLocked;
		totalRawNm += co.rawNm;
		totalQemNm += co.qemNm;
		qemStats.accepted += co.qem.accepted;
		qemStats.rejLink += co.qem.rejLink;
		qemStats.rejBnd += co.qem.rejBnd;
		qemStats.rejMergedDeg += co.qem.rejMergedDeg;
		qemStats.rejMaxErr += co.qem.rejMaxErr;
		qemStats.rejFlip += co.qem.rejFlip;
		w124SnapStats.snapped += co.snap.snapped;
		w124SnapStats.p1 += co.snap.p1;
		w124SnapStats.p2 += co.snap.p2;
		w124SnapStats.p3 += co.snap.p3;
		w124SnapStats.rejFlip += co.snap.rejFlip;
		w124SnapStats.sumDisp += co.snap.sumDisp;
		w124SnapStats.elapsedMs += co.snap.elapsedMs;
		if ( w121Probe ) {
			const float catDevMult = ( co.cat == 0 ) ? 1.0f
				: !w121CatBudget ? 1.35f
				: ( co.cat == 1 ) ? 4.0f : 2.7f;
			probePlanarRetri( co.shell, baseDevMult * catDevMult * baseVox * w121DevScale, int( co.cat ), w121Stats );
		}

		const unsigned int baseV = unsigned( combined.pos.size() );
		const int selfCl = clusterIsSharedProto[ri] ? int( ri ) : -1;
		combined.pos.insert( combined.pos.end(), co.shell.pos.begin(), co.shell.pos.end() );
		vertSelfCluster.insert( vertSelfCluster.end(), co.shell.pos.size(), selfCl );
		for ( unsigned int idx : co.shell.idx )
			combined.idx.push_back( baseV + idx );
		const size_t cOutTris = co.shell.idx.size() / 3;
		const quint64 cXesp = rankedXesp[ri];
		for ( size_t t = 0; t < cOutTris; t++ ) {
			triClusterIds.push_back( activeClusters );
			triSrcClusterIds.push_back( int( ri ) );
			triXespKeys.push_back( cXesp );
		}
		float uvBoost = 1.0f;
		if ( clusterIsSharedProto[ri] && rankedProtoIds[ri] >= 0 && protoGroups
			&& size_t( rankedProtoIds[ri] ) < protoGroups->size() )
		{
			const HlodProtoGroup & grp = (*protoGroups)[size_t( rankedProtoIds[ri] )];
			const double s0 = ( !grp.instances.empty() && grp.instances[0].scale > 1e-4f )
				? double( grp.instances[0].scale ) : 1.0;
			const double sRatio = qBound( 1.0, double( grp.maxScale ) / s0, 2.5 );
			uvBoost = qBound( 1.05f,
				float( sRatio * std::sqrt( 1.0 + 0.30 * std::log2( double( grp.instances.size() ) ) ) ),
				2.1f );
		}
		catClusters[std::min<int>( co.cat, 2 )]++;
		activeClusterCats.push_back( co.cat );
		activeClusterUvBoost.push_back( uvBoost );
		activeClusterHeroProp.push_back( quint8( ( co.cat == 2 && ranked[ri].isHero ) ? 1 : 0 ) );
		activeClusterDirect.push_back( quint8( co.directHero ? 1 : 0 ) );
		activeClusters++;
		co.shell = ShellMesh{};
	}
	std::vector<ClusterOut>().swap( clusterOuts );

	// Wave 276: Splat LOD32 forest tree positions onto a 256x256 canopy density/height/RGB grid
	// (0 extra draw calls, 1x overdraw: raises organic woodland ridge mounds and tints terrain atlas!).
	constexpr int kCanopyN = 256;
	std::vector<float> canopyCov, canopyH, canopyR, canopyG, canopyB;
	bool hasCanopyGrid = false;
	if ( isLod32 && !canopyTrees.empty() && chunkSpan > 1.0f ) {
		const size_t cn2 = size_t( kCanopyN ) * size_t( kCanopyN );
		canopyCov.assign( cn2, 0.0f );
		canopyH.assign( cn2, 0.0f );
		canopyR.assign( cn2, 0.0f );
		canopyG.assign( cn2, 0.0f );
		canopyB.assign( cn2, 0.0f );
		const float cellWorld = chunkSpan / float( kCanopyN );
		const float invCell = 1.0f / cellWorld;
		for ( const HlodCanopyTree & ct : canopyTrees ) {
			const float gx = ( ct.x - chunkOrigin[0] ) * invCell;
			const float gy = ( ct.y - chunkOrigin[1] ) * invCell;
			const float radCells = std::max( 0.85f, ( ct.radius * 1.65f ) * invCell );
			const int x0 = std::max( 0, int( std::floor( gx - radCells ) ) );
			const int x1 = std::min( kCanopyN - 1, int( std::ceil( gx + radCells ) ) );
			const int y0 = std::max( 0, int( std::floor( gy - radCells ) ) );
			const int y1 = std::min( kCanopyN - 1, int( std::ceil( gy + radCells ) ) );
			const float invR2 = 1.0f / std::max( 0.25f, radCells * radCells );
			for ( int cy = y0; cy <= y1; cy++ ) {
				const float dy = ( float( cy ) + 0.5f ) - gy;
				for ( int cx = x0; cx <= x1; cx++ ) {
					const float dx = ( float( cx ) + 0.5f ) - gx;
					const float d2 = ( dx * dx + dy * dy ) * invR2;
					if ( d2 >= 1.0f ) continue;
					const float w = ( 1.0f - d2 ) * ( 1.0f - d2 );
					const size_t ci = size_t( cy ) * size_t( kCanopyN ) + size_t( cx );
					canopyCov[ci] += w;
					canopyH[ci] += w * ct.height;
					canopyR[ci] += w * ct.r;
					canopyG[ci] += w * ct.g;
					canopyB[ci] += w * ct.b;
				}
			}
		}
		for ( size_t i = 0; i < cn2; i++ ) {
			const float w = canopyCov[i];
			if ( w > 1e-4f ) {
				const float invW = 1.0f / w;
				canopyH[i] *= invW;
				canopyR[i] *= invW;
				canopyG[i] *= invW;
				canopyB[i] *= invW;
				// Smooth saturation curve: 1-2 trees -> soft canopy, 4+ trees -> full forest cover
				canopyCov[i] = 1.0f - std::exp( -w * 0.85f );
			}
		}
		hasCanopyGrid = true;
	}
	auto sampleCanopy = [&]( float wx, float wy, float & outCov, float & outH, float & outR, float & outG, float & outB ) {
		outCov = outH = outR = outG = outB = 0.0f;
		if ( !hasCanopyGrid ) return;
		const float fx = qBound( 0.0f, ( wx - chunkOrigin[0] ) / chunkSpan * float( kCanopyN ) - 0.5f, float( kCanopyN - 1 ) );
		const float fy = qBound( 0.0f, ( wy - chunkOrigin[1] ) / chunkSpan * float( kCanopyN ) - 0.5f, float( kCanopyN - 1 ) );
		const int x0 = int( std::floor( fx ) ), x1 = std::min( kCanopyN - 1, x0 + 1 );
		const int y0 = int( std::floor( fy ) ), y1 = std::min( kCanopyN - 1, y0 + 1 );
		const float tx = fx - float( x0 ), ty = fy - float( y0 );
		const size_t i00 = size_t( y0 ) * kCanopyN + x0, i10 = size_t( y0 ) * kCanopyN + x1;
		const size_t i01 = size_t( y1 ) * kCanopyN + x0, i11 = size_t( y1 ) * kCanopyN + x1;
		auto bilerp = [&]( const std::vector<float> & a ) -> float {
			const float a0 = a[i00] * ( 1.0f - tx ) + a[i10] * tx;
			const float a1 = a[i01] * ( 1.0f - tx ) + a[i11] * tx;
			return a0 * ( 1.0f - ty ) + a1 * ty;
		};
		outCov = bilerp( canopyCov );
		outH = bilerp( canopyH );
		outR = bilerp( canopyR );
		outG = bilerp( canopyG );
		outB = bilerp( canopyB );
	};

	// Wave 242B: LOD32 merged coarse 96x96 quad terrain grid (with optional forest canopy mounds)
	// packed directly into the same static LOD32 atlas & draw call (kLodhFlagMergedTerrain)!
	bool mergedTerrain = false;
	int mergedTerrTris = 0;
	size_t mergedTerrVertBase = 0;
	std::vector<Vector3> mergedTerrNormals;
	if ( isLod32 && terrainZFn ) {
		constexpr int kGridN = 96;
		constexpr int kGridV = kGridN + 1;
		const float stepX = chunkSpan / float( kGridN );
		const float stepY = chunkSpan / float( kGridN );
		std::vector<float> zGrid( size_t( kGridV ) * size_t( kGridV ), 0.0f );
		bool anyValidZ = false;
		for ( int gy = 0; gy < kGridV; gy++ ) {
			const float wy = chunkOrigin[1] + std::min( float( gy ) * stepY, chunkSpan - 1.0f );
			for ( int gx = 0; gx < kGridV; gx++ ) {
				const float wx = chunkOrigin[0] + std::min( float( gx ) * stepX, chunkSpan - 1.0f );
				float wz = ( waterZ > -1e20f ) ? waterZ : 0.0f;
				if ( terrainZFn( wx, wy, wz ) )
					anyValidZ = true;
				if ( hasCanopyGrid && ( waterZ <= -1e20f || wz > waterZ + 32.0f ) ) {
					float cCov, cH, cR, cG, cB;
					sampleCanopy( wx, wy, cCov, cH, cR, cG, cB );
					const float mound = qBound( 0.0f, ( cCov - 0.12f ) / 0.75f, 1.0f );
					wz += mound * cH * 0.55f;
				}
				zGrid[size_t( gy ) * size_t( kGridV ) + size_t( gx )] = wz;
			}
		}
		if ( anyValidZ ) {
			mergedTerrVertBase = combined.pos.size();
			combined.pos.reserve( mergedTerrVertBase + size_t( kGridV ) * size_t( kGridV ) );
			vertSelfCluster.reserve( mergedTerrVertBase + size_t( kGridV ) * size_t( kGridV ) );
			mergedTerrNormals.resize( size_t( kGridV ) * size_t( kGridV ) );
			for ( int gy = 0; gy < kGridV; gy++ ) {
				const float wy = chunkOrigin[1] + float( gy ) * stepY;
				const int ym = std::max( 0, gy - 1 );
				const int yp = std::min( kGridN, gy + 1 );
				const float dySpan = std::max( 1.0f, float( yp - ym ) * stepY );
				for ( int gx = 0; gx < kGridV; gx++ ) {
					const float wx = chunkOrigin[0] + float( gx ) * stepX;
					const size_t gi = size_t( gy ) * size_t( kGridV ) + size_t( gx );
					combined.pos.emplace_back( wx, wy, zGrid[gi] );
					vertSelfCluster.push_back( -1 );
					const int xm = std::max( 0, gx - 1 );
					const int xp = std::min( kGridN, gx + 1 );
					const float dxSpan = std::max( 1.0f, float( xp - xm ) * stepX );
					const float dzdx = ( zGrid[size_t( gy ) * size_t( kGridV ) + size_t( xp )] - zGrid[size_t( gy ) * size_t( kGridV ) + size_t( xm )] ) / dxSpan;
					const float dzdy = ( zGrid[size_t( yp ) * size_t( kGridV ) + size_t( gx )] - zGrid[size_t( ym ) * size_t( kGridV ) + size_t( gx )] ) / dySpan;
					Vector3 n( -dzdx, -dzdy, 1.0f );
					if ( n.length() > 1e-6f ) n.normalize();
					else n = Vector3( 0.0f, 0.0f, 1.0f );
					mergedTerrNormals[gi] = n;
				}
			}
			const int terrClusterId = activeClusters;
			combined.idx.reserve( combined.idx.size() + size_t( kGridN ) * size_t( kGridN ) * 6 );
			for ( int gy = 0; gy < kGridN; gy++ ) {
				for ( int gx = 0; gx < kGridN; gx++ ) {
					const unsigned int v00 = unsigned( mergedTerrVertBase + size_t( gy ) * size_t( kGridV ) + size_t( gx ) );
					const unsigned int v10 = v00 + 1U;
					const unsigned int v01 = v00 + unsigned( kGridV );
					const unsigned int v11 = v01 + 1U;
					combined.idx.push_back( v00 ); combined.idx.push_back( v10 ); combined.idx.push_back( v11 );
					combined.idx.push_back( v00 ); combined.idx.push_back( v11 ); combined.idx.push_back( v01 );
					for ( int t = 0; t < 2; t++ ) {
						triClusterIds.push_back( terrClusterId );
						triSrcClusterIds.push_back( -2 ); // Sentinel for merged LOD32 terrain
						triXespKeys.push_back( 0ULL );
					}
				}
			}
			activeClusterCats.push_back( 1 ); // Rock/Terrain
			activeClusterUvBoost.push_back( 1.0f );
			activeClusterHeroProp.push_back( 0 );
			activeClusterDirect.push_back( 1 );
			activeClusters++;
			mergedTerrain = true;
			mergedTerrTris = kGridN * kGridN * 2;
		}
	}

	if ( combined.idx.size() < 3 ) {
		if ( errOut ) *errOut = QStringLiteral( "chunk remesher produced 0 triangles across all clusters" );
		return false;
	}
	computeNormalsAndBtn( combined );
	if ( mergedTerrain && mergedTerrVertBase + mergedTerrNormals.size() <= combined.nrm.size() ) {
		for ( size_t i = 0; i < mergedTerrNormals.size(); i++ )
			combined.nrm[mergedTerrVertBase + i] = mergedTerrNormals[i];
	}
	std::vector<Vector3>().swap( mergedTerrNormals );
	// Wave 131: capture continuous smooth pre-crease cage normals before unwrap & crease splitting!
	combined.cageNrm = combined.nrm;

	// Wave 149A: Build headless Vulkan 1.2 + Hardware RT scene ONCE per chunk (reused by Vertex AO + 24-ray Bent Normals/Lights!)
	qint64 vkSceneMs = 0;
	std::unique_ptr<HlodVkScene, decltype( &hlodVkDestroyScene )> vkScene( nullptr, &hlodVkDestroyScene );
	if ( hlodVkAvailable() ) {
		QElapsedTimer tVkSc;
		tVkSc.start();
		vkScene.reset( buildHlodVkScene( bvh ) );
		vkSceneMs = tVkSc.elapsed();
	}

	// Wave 120 + 148 + 149A: Per-vertex short-range exterior AO on pre-unwrap welded vertices
	// (strictly self-cluster rays for Wave 148 shared-UV prototypes so instance #0's shadows never leak!).
	float aoAvg = 1.0f;
	qint64 aoMs = 0;
	bool usedVkAo = false;
	computeVertexExteriorAo( combined, bvh, aoAvg, aoMs, &vertSelfCluster, vkScene.get(), &usedVkAo );
	std::vector<int>().swap( vertSelfCluster );

	// Wave 147: Global-Context World-Normalized Adaptive Square & 2:1 Non-Square Po2 Atlas Sizing!
	// Complete smooth 2x-area (1.414x-linear) Po2 ladder anchored to [worldMin, worldMax] across the whole map:
	//   0: 256x256  | 1: 512x256  | 2: 512x512  | 3: 1024x512 | 4: 1024x1024
	//   5: 2048x1024| 6: 2048x2048| 7: 4096x2048| 8: 4096x4096 (opt-in via WW_HLOD_MAX_RES=4096)
	double totalWorldArea = 0.0;
	for ( size_t t = 0; t + 2 < combined.idx.size(); t += 3 ) {
		const Vector3 & p0 = combined.pos[combined.idx[t]];
		const Vector3 & p1 = combined.pos[combined.idx[t + 1]];
		const Vector3 & p2 = combined.pos[combined.idx[t + 2]];
		totalWorldArea += 0.5 * double( Vector3::crossproduct( p1 - p0, p2 - p0 ).length() );
	}
	struct AtlasRung { int w, h; };
	static constexpr AtlasRung kLadder[] = {
		{  256,  256 }, // 0:    65,536 px (1:1)
		{  512,  256 }, // 1:   131,072 px (2:1)
		{  512,  512 }, // 2:   262,144 px (1:1)
		{ 1024,  512 }, // 3:   524,288 px (2:1)
		{ 1024, 1024 }, // 4: 1,048,576 px (1:1)
		{ 2048, 1024 }, // 5: 2,097,152 px (2:1)
		{ 2048, 2048 }, // 6: 4,194,304 px (1:1)
		{ 4096, 2048 }, // 7: 8,388,608 px (2:1)
		{ 4096, 4096 }, // 8:16,777,216 px (1:1)
	};
	constexpr int kNumRungs = int( sizeof( kLadder ) / sizeof( kLadder[0] ) );
	const int envMaxRes = qEnvironmentVariableIntValue( "WW_HLOD_MAX_RES" );
	const int minRung = 0;
	int maxRung = isLod16 ? 7 : isLod32 ? 5 : ( tier == 4 ) ? 8 : ( tier == 8 ) ? 7 : ( tier == 16 ) ? 5 : 4;
	if ( tier <= 8 && envMaxRes >= 4096 ) maxRung = 8;
	else if ( tier <= 8 && envMaxRes > 0 && envMaxRes <= 2048 ) maxRung = 6;

	int chosenRung = minRung;
	double normRatio = 0.0;
	bool usedWorldCtx = false;
	if ( worldDensity && worldDensity->valid && worldDensity->worldMaxArea > 1.0 && worldDensity->chunkArea > 1.0 ) {
		usedWorldCtx = true;
		const double wMax = std::max( worldDensity->worldMaxArea, worldDensity->chunkArea );
		const double wMin = std::max( 1.0, std::min( worldDensity->worldMinArea, wMax ) );
		normRatio = qBound( 0.0, worldDensity->chunkArea / wMax, 1.0 );
		const double stopsBelowMax = -std::log2( std::max( 1e-6, normRatio ) );
		chosenRung = qBound( minRung, int( std::llround( double( maxRung ) - stopsBelowMax ) ), maxRung );
		if ( worldDensity->chunkArea <= wMin * 1.15 && wMax > wMin * 4.0 )
			chosenRung = std::min( chosenRung, minRung + 1 );
	} else {
		const double targetPxPerM = ( tier == 4 ) ? 5.0 : ( tier == 8 ) ? 2.5 : ( tier == 16 ) ? 1.2 : 0.55;
		const double surfM2 = std::max( 1.0, totalWorldArea / 4900.0 );
		const double idealPx = ( targetPxPerM * targetPxPerM * surfM2 ) / 0.55;
		const double minPx = double( kLadder[minRung].w ) * double( kLadder[minRung].h );
		chosenRung = qBound( minRung, int( std::llround( std::log2( std::max( 1.0, idealPx / minPx ) ) ) ) + minRung, maxRung );
		normRatio = ( totalWorldArea > 0.0 ) ? qBound( 0.0, totalWorldArea / 5.0e9, 1.0 ) : 0.0;
	}
	// Physical Nyquist super-density cap so tiny worldspaces don't waste 4096x2048 on 2 shacks (>4.5 px/m @ LOD8)
	{
		const double maxPxPerM = ( tier == 4 ) ? 9.0 : ( tier == 8 ) ? 4.5 : ( tier == 16 ) ? 2.2 : 1.1;
		const double surfM2 = std::max( 1.0, totalWorldArea / 4900.0 );
		const double capPx = ( maxPxPerM * maxPxPerM * surfM2 ) / 0.55;
		while ( chosenRung > minRung ) {
			const double prevPx = double( kLadder[chosenRung - 1].w ) * double( kLadder[chosenRung - 1].h );
			if ( prevPx >= capPx )
				chosenRung--;
			else
				break;
		}
	}
	// Wave 158: Unlock 4096x2048 (rung 7) on dense urban LOD8 chunks (e.g., Downtown Boston arch > 250)
	if ( tier == 8 && catClusters[0] > 250 && maxRung >= 7 && chosenRung < 7 )
		chosenRung = 7;
	// Minimum Po2 quadtree capacity floor: ensure every active cluster fits at least a 16x16/8x8 tile
	while ( chosenRung < maxRung
		&& quint64( kLadder[chosenRung].w ) * quint64( kLadder[chosenRung].h ) < quint64( activeClusters ) * 256ULL )
	{
		chosenRung++;
	}
	chosenRung = qBound( 0, chosenRung, kNumRungs - 1 );
	int atlasW = kLadder[chosenRung].w;
	int atlasH = kLadder[chosenRung].h;

	// Stage 4: Per-Cluster 6-Cardinal Orthographic Facade Charts into 1 FO4 chunk PBR atlas
	// (writeShellNif automatically splits >60,000 verts across 1..N BSTriShapes sharing this 1 atlas!)
	int chartCount = 0;
	float fillPct = 0.0f;
	float texelWorldSize = 16.0f;
	VisStats visStats;
	// Wave 121: always keep the per-cluster facade charts in the chunk path (below 120k tris unwrapAndPackAuto
	// would switch to xatlas: Concord LOD8 1.8k -> 12k charts, texels_hit -8 pts). CATBUDGET=0 restores W120.
	const bool w121Facades = w121CatBudget || qEnvironmentVariableIntValue( "WW_HLOD_W121_FACADES" ) != 0;
	if ( !unwrapAndPackAuto( combined, atlasW, atlasH, chartCount, fillPct, texelWorldSize, errOut, &triClusterIds, !w121Facades, 65535 * 4, nullptr, pTerrainZ, &visStats, &activeClusterCats, baseVox, &triXespKeys, &triSrcClusterIds, &activeClusterUvBoost, &activeClusterHeroProp, &activeClusterDirect ) )
		return false;
	const size_t qemTris = combined.idx.size() / 3;

	// Stage 5: Marmoset-grade CastFromOutside 8x rotated-grid SSAA PBR atlas bake + 24-pass dilation + masked mipmaps
	// Wave 145B: Hydrate source DDSTexture16s ONLY here (after NifModel & voxel grids are freed!) and release right after bake!
	hydrateMaterialTextures( materials, assets );
	int hydratedDiffCnt = 0, hydratedSpecCnt = 0;
	for ( const SrcMaterial & m : materials ) {
		if ( m.diff ) hydratedDiffCnt++;
		if ( m.spec || m.rmaos ) hydratedSpecCnt++;
	}
	std::vector<quint32> diffPx, specPx, fo76LPx, fo76RPx, rmaosPx, emisPx;
	std::vector<quint8> nrmX, nrmY, bentX, bentY, skyVisPx, covMask, macroClassPx;
	float hitPct = 0.0f, avgBentAo = 1.0f, avgSkyVis = 1.0f;
	bool hasEmis = false;
	quint64 bakeDecalPrio = 0, bakeBidir = 0, bakeOnlyHits = 0, bakeLitPx = 0, bakeBentPx = 0, bakeMetalPx = 0, bakeIsoHits = 0, bakeBlendPx = 0, bakeSkewClamped = 0, bakeToksvigPx = 0, bakeFrontRej = 0, bakeMatSsaaPx = 0, bakeVkRtRays = 0, bakeVkRtHits = 0, bakeMissFb = 0;
	qint64 bakeLightMs = 0, bakeBentMs = 0, bakeDenoiseMs = 0, bakeSsaaMs = 0, bakeVkRtMs = 0;
	bool usedVkBent = false;
	const bool wantEmis = emitPbrm || !chunkLights.empty();
	bakePbrAtlas( combined, bvh, materials, atlasW, atlasH, baseVox, texelWorldSize, bsVer >= 155U,
		diffPx, nrmX, nrmY, specPx, fo76LPx, fo76RPx, hitPct,
		emitPbrm, wantFullPbrmTex ? &rmaosPx : nullptr, wantEmis ? &emisPx : nullptr,
		wantEmis ? &hasEmis : nullptr, &covMask, &bakeDecalPrio, &bakeBidir, &bakeOnlyHits,
		chunkLights.empty() ? nullptr : &chunkLights, &bakeLitPx, &bakeLightMs,
		wantFullPbrmTex ? &bentX : nullptr, wantFullPbrmTex ? &bentY : nullptr,
		&bakeBentPx, &avgBentAo, &bakeBentMs, &bakeDenoiseMs, &bakeMetalPx,
		&triSrcClusterIds, &triXespKeys, &bakeIsoHits, &bakeBlendPx, &bakeSkewClamped,
		&clusterIsSharedProto, vkScene.get(), &usedVkBent, &bakeSsaaMs, &clusterIsDirect, &bakeToksvigPx, &bakeFrontRej, &bakeMatSsaaPx, &macroClassPx,
		&bakeVkRtRays, &bakeVkRtHits, &bakeVkRtMs, &bakeMissFb,
		wantFullPbrmTex ? &skyVisPx : nullptr, &avgSkyVis );
	releaseMaterialTextures( materials, assets );

	// Wave 242B: Shade uncovered LOD32 merged-terrain texels in _bc.dds (+ hero lights in _e.dds) so
	// terrain areas without source building hits get clean Wasteland terrain shading instead of gray/bleed.
	if ( mergedTerrain && diffPx.size() == size_t( atlasW ) * size_t( atlasH ) && covMask.size() == diffPx.size() ) {
		const size_t nCurTris = combined.idx.size() / 3;
		const bool canEmis = wantEmis && emisPx.size() == diffPx.size() && !chunkLights.empty();
		std::vector<quint8> terrFilled( diffPx.size(), 0 );
		std::vector<const HlodBakeLight *> heroLights;
		if ( canEmis ) {
			for ( const HlodBakeLight & L : chunkLights )
				if ( L.intensity > 0.05f && L.radius >= 512.0f )
					heroLights.push_back( &L );
		}
		for ( size_t t = 0; t < nCurTris && t < triSrcClusterIds.size(); t++ ) {
			if ( triSrcClusterIds[t] != -2 )
				continue;
			const unsigned int i0 = combined.idx[t * 3 + 0];
			const unsigned int i1 = combined.idx[t * 3 + 1];
			const unsigned int i2 = combined.idx[t * 3 + 2];
			if ( i0 >= combined.uv.size() || i1 >= combined.uv.size() || i2 >= combined.uv.size() )
				continue;
			const float x0 = combined.uv[i0][0] * float( atlasW ), y0 = combined.uv[i0][1] * float( atlasH );
			const float x1 = combined.uv[i1][0] * float( atlasW ), y1 = combined.uv[i1][1] * float( atlasH );
			const float x2 = combined.uv[i2][0] * float( atlasW ), y2 = combined.uv[i2][1] * float( atlasH );
			const float area = ( x1 - x0 ) * ( y2 - y0 ) - ( y1 - y0 ) * ( x2 - x0 );
			if ( std::fabs( area ) < 1e-6f )
				continue;
			const float invA = 1.0f / area;
			const int minX = qBound( 0, int( std::floor( std::min( x0, std::min( x1, x2 ) ) ) ), atlasW - 1 );
			const int maxX = qBound( 0, int( std::ceil( std::max( x0, std::max( x1, x2 ) ) ) ), atlasW - 1 );
			const int minY = qBound( 0, int( std::floor( std::min( y0, std::min( y1, y2 ) ) ) ), atlasH - 1 );
			const int maxY = qBound( 0, int( std::ceil( std::max( y0, std::max( y1, y2 ) ) ) ), atlasH - 1 );
			for ( int py = minY; py <= maxY; py++ ) {
				const float fy = float( py ) + 0.5f;
				for ( int px = minX; px <= maxX; px++ ) {
					const float fx = float( px ) + 0.5f;
					const float w0 = ( ( x1 - fx ) * ( y2 - fy ) - ( y1 - fy ) * ( x2 - fx ) ) * invA;
					const float w1 = ( ( x2 - fx ) * ( y0 - fy ) - ( y2 - fy ) * ( x0 - fx ) ) * invA;
					const float w2 = 1.0f - w0 - w1;
					if ( w0 < -0.02f || w1 < -0.02f || w2 < -0.02f )
						continue;
					const size_t idx = size_t( py ) * size_t( atlasW ) + size_t( px );
					if ( covMask[idx] )
						continue;
					const Vector3 P = combined.pos[i0] * w0 + combined.pos[i1] * w1 + combined.pos[i2] * w2;
					Vector3 N = combined.nrm[i0] * w0 + combined.nrm[i1] * w1 + combined.nrm[i2] * w2;
					if ( N.length() > 1e-6f ) N.normalize(); else N = Vector3( 0, 0, 1 );
					const float slope = qBound( 0.0f, ( 0.90f - N[2] ) * 4.0f, 1.0f );
					const float macroVar = 0.92f + 0.08f * std::sin( P[0] * 0.00037f ) * std::cos( P[1] * 0.00041f );
					float tr = ( 0.36f * ( 1.0f - slope ) + 0.34f * slope ) * macroVar;
					float tg = ( 0.34f * ( 1.0f - slope ) + 0.32f * slope ) * macroVar;
					float tb = ( 0.27f * ( 1.0f - slope ) + 0.30f * slope ) * macroVar;
					if ( waterZ > -1e20f && P[2] < waterZ + 128.0f ) {
						const float shore = qBound( 0.0f, ( waterZ + 128.0f - P[2] ) / 192.0f, 1.0f );
						tr = tr * ( 1.0f - 0.20f * shore );
						tg = tg * ( 1.0f - 0.16f * shore );
						tb = tb * ( 1.0f - 0.12f * shore );
					}
					if ( hasCanopyGrid && ( waterZ <= -1e20f || P[2] > waterZ + 32.0f ) ) {
						float cCov, cH, cR, cG, cB;
						sampleCanopy( P[0], P[1], cCov, cH, cR, cG, cB );
						if ( cCov > 0.04f ) {
							const float dapple = 0.84f + 0.16f * std::sin( P[0] * 0.0043f + P[1] * 0.0029f )
								* std::cos( P[1] * 0.0051f - P[0] * 0.0017f );
							const float blend = qBound( 0.0f, cCov * 0.88f, 0.88f );
							tr = tr * ( 1.0f - blend ) + ( cR * dapple ) * blend;
							tg = tg * ( 1.0f - blend ) + ( cG * dapple ) * blend;
							tb = tb * ( 1.0f - blend ) + ( cB * dapple ) * blend;
						}
					}
					const quint8 cr = quint8( qBound( 0, int( tr * 255.0f + 0.5f ), 255 ) );
					const quint8 cg = quint8( qBound( 0, int( tg * 255.0f + 0.5f ), 255 ) );
					const quint8 cb = quint8( qBound( 0, int( tb * 255.0f + 0.5f ), 255 ) );
					diffPx[idx] = 0xFF000000U | ( quint32( cr ) << 16 ) | ( quint32( cg ) << 8 ) | quint32( cb );
					covMask[idx] = 1;
					terrFilled[idx] = 1;
					if ( !heroLights.empty() ) {
						float lR = 0.0f, lG = 0.0f, lB = 0.0f;
						for ( const HlodBakeLight * lp : heroLights ) {
							const float dx = lp->x - P[0], dy = lp->y - P[1], dz = lp->z - P[2];
							const float d2 = dx * dx + dy * dy + dz * dz;
							if ( d2 >= lp->radius * lp->radius || d2 < 1.0f )
								continue;
							const float d = std::sqrt( d2 );
							const float ndotl = ( dx * N[0] + dy * N[1] + dz * N[2] ) / d;
							if ( ndotl <= 0.05f )
								continue;
							const float uL = d / lp->radius;
							const float fL = 1.0f - uL * uL;
							const float att = fL * fL * ndotl * std::min( lp->intensity, 4.0f ) * 0.85f;
							lR += tr * lp->r * att;
							lG += tg * lp->g * att;
							lB += tb * lp->b * att;
						}
						if ( lR > 1e-3f || lG > 1e-3f || lB > 1e-3f ) {
							const quint8 eR = quint8( qBound( 0, int( std::sqrt( qBound( 0.0f, lR * 0.25f, 1.0f ) ) * 255.0f + 0.5f ), 255 ) );
							const quint8 eG = quint8( qBound( 0, int( std::sqrt( qBound( 0.0f, lG * 0.25f, 1.0f ) ) * 255.0f + 0.5f ), 255 ) );
							const quint8 eB = quint8( qBound( 0, int( std::sqrt( qBound( 0.0f, lB * 0.25f, 1.0f ) ) * 255.0f + 0.5f ), 255 ) );
							if ( eR > 2 || eG > 2 || eB > 2 )
								hasEmis = true;
							emisPx[idx] = 0xFF000000U | ( quint32( eR ) << 16 ) | ( quint32( eG ) << 8 ) | quint32( eB );
						}
					}
				}
			}
		}
		// 2-pass gutter dilation around newly filled terrain chart border into uncovered pixels
		for ( int pass = 0; pass < 2; pass++ ) {
			std::vector<quint8> nextTf = terrFilled;
			for ( int y = 0; y < atlasH; y++ ) {
				for ( int x = 0; x < atlasW; x++ ) {
					const size_t i = size_t( y ) * size_t( atlasW ) + size_t( x );
					if ( covMask[i] || terrFilled[i] )
						continue;
					static constexpr int kOff[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
					for ( const auto & o : kOff ) {
						const int sx = x + o[0], sy = y + o[1];
						if ( sx < 0 || sx >= atlasW || sy < 0 || sy >= atlasH ) continue;
						const size_t j = size_t( sy ) * size_t( atlasW ) + size_t( sx );
						if ( terrFilled[j] ) {
							diffPx[i] = diffPx[j];
							nextTf[i] = 1;
							break;
						}
					}
				}
			}
			terrFilled.swap( nextTf );
		}
	}
	applyChromaPreserve( diffPx, ( tier <= 8 ) ? 1.15f : 1.22f );

	// Wave 148: Shared-UV Prototype Instance Stamping — stamp N-1 extra instances for every repeated Prop/Rock
	// prototype with exact world transform d = T_k * T_0^-1, world-rotated TBN (normal/tangent/bitangent),
	// per-instance XESP key, and IDENTICAL packed atlas UVs (0 extra draw calls, 0 extra UV space)!
	int protoActiveGroups = 0, protoTotalInsts = 0, protoStampedInsts = 0;
	quint64 protoStampedTris = 0;
	double protoCanonWorldArea = 0.0, protoTotalWorldArea = 0.0;
	std::vector<quint8> vertIsSharedProto( combined.pos.size(), 0 );
	if ( protoGroups && !protoGroups->empty() && triSrcClusterIds.size() == combined.idx.size() / 3 ) {
		const size_t baseNt = combined.idx.size() / 3;
		std::vector<std::vector<size_t>> clTris( rankedProtoIds.size() );
		for ( size_t t = 0; t < baseNt; t++ ) {
			const int cl = triSrcClusterIds[t];
			if ( cl >= 0 && size_t( cl ) < rankedProtoIds.size() && clusterIsSharedProto[size_t( cl )] )
				clTris[size_t( cl )].push_back( t );
		}
		std::vector<int> vMap( combined.pos.size(), -1 );
		for ( size_t ri = 0; ri < rankedProtoIds.size(); ri++ ) {
			if ( !clusterIsSharedProto[ri] || clTris[ri].empty() )
				continue;
			const int pid = rankedProtoIds[ri];
			if ( pid < 0 || size_t( pid ) >= protoGroups->size() )
				continue;
			const HlodProtoGroup & grp = (*protoGroups)[size_t( pid )];
			if ( grp.instances.size() < 2 )
				continue;
			protoActiveGroups++;
			protoTotalInsts += int( grp.instances.size() );

			// Gather unique canonical vertices & local triangles for this prototype
			std::vector<unsigned int> canonVerts;
			std::vector<unsigned int> canonLocalIdx;
			canonLocalIdx.reserve( clTris[ri].size() * 3 );
			double canonA = 0.0;
			const quint64 xesp0 = grp.instances[0].xespKey;
			for ( size_t t : clTris[ri] ) {
				if ( t < triXespKeys.size() )
					triXespKeys[t] = xesp0;
				const unsigned int g0 = combined.idx[t * 3 + 0];
				const unsigned int g1 = combined.idx[t * 3 + 1];
				const unsigned int g2 = combined.idx[t * 3 + 2];
				canonA += 0.5 * double( Vector3::crossproduct( combined.pos[g1] - combined.pos[g0], combined.pos[g2] - combined.pos[g0] ).length() );
				const unsigned int gs[3] = { g0, g1, g2 };
				for ( int k = 0; k < 3; k++ ) {
					const unsigned int gv = gs[k];
					if ( vMap[gv] < 0 ) {
						vMap[gv] = int( canonVerts.size() );
						canonVerts.push_back( gv );
					}
					canonLocalIdx.push_back( unsigned( vMap[gv] ) );
				}
			}
			for ( unsigned int gv : canonVerts ) {
				vMap[gv] = -1;
				if ( gv < vertIsSharedProto.size() )
					vertIsSharedProto[gv] = 1;
			}

			const HlodProtoInstance & inst0 = grp.instances[0];
			const Vector3 p0( inst0.pos[0], inst0.pos[1], inst0.pos[2] );
			const float invS0 = ( inst0.scale > 1e-6f ) ? ( 1.0f / inst0.scale ) : 1.0f;
			protoCanonWorldArea += canonA;
			protoTotalWorldArea += canonA;

			for ( size_t k = 1; k < grp.instances.size(); k++ ) {
				const HlodProtoInstance & instK = grp.instances[k];
				const Vector3 pk( instK.pos[0], instK.pos[1], instK.pos[2] );
				const float dS = instK.scale * invS0;
				// Exact relative rotation dR = R_k * R_0^T (row-major 3x3)
				float dR[9];
				for ( int r = 0; r < 3; r++ ) {
					for ( int c = 0; c < 3; c++ ) {
						dR[r * 3 + c] = instK.rot[r * 3 + 0] * inst0.rot[c * 3 + 0]
							+ instK.rot[r * 3 + 1] * inst0.rot[c * 3 + 1]
							+ instK.rot[r * 3 + 2] * inst0.rot[c * 3 + 2];
					}
				}
				auto mulDr = [&]( const Vector3 & v ) -> Vector3 {
					return Vector3(
						dR[0] * v[0] + dR[1] * v[1] + dR[2] * v[2],
						dR[3] * v[0] + dR[4] * v[1] + dR[5] * v[2],
						dR[6] * v[0] + dR[7] * v[1] + dR[8] * v[2] );
				};
				const unsigned int dstBaseV = unsigned( combined.pos.size() );
				combined.pos.reserve( combined.pos.size() + canonVerts.size() );
				combined.nrm.reserve( combined.nrm.size() + canonVerts.size() );
				combined.tang.reserve( combined.tang.size() + canonVerts.size() );
				combined.bitan.reserve( combined.bitan.size() + canonVerts.size() );
				combined.uv.reserve( combined.uv.size() + canonVerts.size() );
				for ( unsigned int gv : canonVerts ) {
					const Vector3 rel = combined.pos[gv] - p0;
					combined.pos.push_back( pk + mulDr( rel ) * dS );
					Vector3 nn = mulDr( combined.nrm[gv] );
					if ( nn.length() > 1e-6f ) nn.normalize();
					Vector3 ntV = mulDr( combined.tang[gv] );
					if ( ntV.length() > 1e-6f ) ntV.normalize();
					Vector3 nbV = mulDr( combined.bitan[gv] );
					if ( nbV.length() > 1e-6f ) nbV.normalize();
					combined.nrm.push_back( nn );
					combined.tang.push_back( ntV );
					combined.bitan.push_back( nbV );
					combined.uv.push_back( combined.uv[gv] ); // Exact shared atlas UV!
					vertIsSharedProto.push_back( 1 );
				}
				for ( unsigned int lIdx : canonLocalIdx )
					combined.idx.push_back( dstBaseV + lIdx );
				const size_t nAddT = canonLocalIdx.size() / 3;
				for ( size_t tt = 0; tt < nAddT; tt++ ) {
					triXespKeys.push_back( instK.xespKey );
					triSrcClusterIds.push_back( int( ri ) );
				}
				protoStampedInsts++;
				protoStampedTris += quint64( nAddT );
				protoTotalWorldArea += canonA * double( dS ) * double( dS );
			}
		}
	}
	const double protoSavedUvPct = ( protoTotalWorldArea > 1.0 )
		? ( 100.0 * ( 1.0 - protoCanonWorldArea / protoTotalWorldArea ) ) : 0.0;

	// Wave 234: Per-vertex RT-core AO, Sky Visibility, and Baked Spotlight/Light for all shared-UV repeated props
	// (both canonical instance #0 and stamped instances #1..N-1) at each instance's exact world position!
	// Zero extra UV atlas space, zero extra draw calls, 24-byte LodhVertex unchanged!
	std::vector<quint8> protoVertSkyVis( combined.pos.size(), 255 );
	std::vector<quint16> protoVertRgb565( combined.pos.size(), 0 );
	quint64 protoLitVerts = 0;
	qint64 protoVertBakeMs = 0;
	if ( vkScene && !vertIsSharedProto.empty() ) {
		if ( combined.ao.size() < combined.pos.size() )
			combined.ao.resize( combined.pos.size(), 1.0f );
		std::vector<HlodVkTexelIn> pIn;
		std::vector<size_t> pIdx;
		pIn.reserve( combined.pos.size() / 2 );
		pIdx.reserve( combined.pos.size() / 2 );
		for ( size_t v = 0; v < combined.pos.size(); v++ ) {
			if ( v >= vertIsSharedProto.size() || !vertIsSharedProto[v] )
				continue;
			HlodVkTexelIn tin{};
			const Vector3 n = ( v < combined.nrm.size() ) ? combined.nrm[v] : Vector3( 0, 0, 1 );
			const Vector3 b = ( v < combined.bitan.size() ) ? combined.bitan[v] : Vector3( 1, 0, 0 );
			const Vector3 t = ( v < combined.tang.size() ) ? combined.tang[v] : Vector3( 0, 1, 0 );
			// Wave 237: Bias ray origin slightly outward along normal + upward Z so vertices embedded in
			// shoreline terrain or adjacent rocks never self-occlude to pitch-black AO/SkyVis = 0!
			tin.pc[0] = combined.pos[v][0] + n[0] * 6.0f;
			tin.pc[1] = combined.pos[v][1] + n[1] * 6.0f;
			tin.pc[2] = combined.pos[v][2] + n[2] * 6.0f + 4.0f;
			tin.wantCl = -1;
			tin.nc[0] = n[0]; tin.nc[1] = n[1]; tin.nc[2] = n[2];
			tin.pxPy = quint32( v & 0xFFFFu ) | ( quint32( ( v >> 16 ) & 0xFFFFu ) << 16 );
			tin.bren[0] = b[0]; tin.bren[1] = b[1]; tin.bren[2] = b[2];
			tin.isSharedP = 0; // Evaluate full world AO, Sky Visibility, and all spotlights/lights!
			tin.tren[0] = t[0]; tin.tren[1] = t[1]; tin.tren[2] = t[2];
			tin.srcAo = 1.0f;
			tin.alb[0] = 1.0f; tin.alb[1] = 1.0f; tin.alb[2] = 1.0f; // Pixel shader multiplies by s.base
			pIn.push_back( tin );
			pIdx.push_back( v );
		}
		if ( !pIn.empty() ) {
			std::vector<HlodVkLight> vkLights;
			vkLights.reserve( chunkLights.size() );
			for ( const HlodBakeLight & L : chunkLights )
				vkLights.push_back( HlodVkLight{ L.x, L.y, L.z, L.radius, L.r, L.g, L.b, L.intensity, L.dx, L.dy, L.dz, L.cone } );
			std::vector<HlodVkTexelOut> pOut( pIn.size() );
			QElapsedTimer tPv;
			tPv.start();
			if ( hlodVkBakeBentAoAndLights( vkScene.get(), pIn.data(), int( pIn.size() ),
				vkLights.empty() ? nullptr : vkLights.data(), int( vkLights.size() ), pOut.data() ) )
			{
				protoVertBakeMs = tPv.elapsed();
				for ( size_t k = 0; k < pIn.size(); k++ ) {
					const size_t v = pIdx[k];
					const HlodVkTexelOut & to = pOut[k];
					combined.ao[v] = qBound( 0.20f, 0.20f + 0.80f * to.aoMacro, 1.0f );
					const float nz = ( v < combined.nrm.size() ) ? combined.nrm[v][2] : 1.0f;
					const float minSv = ( nz > 0.2f ) ? 0.25f : 0.0f;
					const float svClamped = qBound( minSv, to.skyVis, 1.0f );
					protoVertSkyVis[v] = quint8( qBound( 0, int( svClamped * 255.0f + 0.5f ), 255 ) );
					if ( to.litFlag > 0.5f ) {
						const auto enc5 = []( float c ) -> quint16 {
							return quint16( qBound( 0, int( std::sqrt( qBound( 0.0f, c, 4.0f ) * 0.25f ) * 31.0f + 0.5f ), 31 ) );
						};
						const auto enc6 = []( float c ) -> quint16 {
							return quint16( qBound( 0, int( std::sqrt( qBound( 0.0f, c, 4.0f ) * 0.25f ) * 63.0f + 0.5f ), 63 ) );
						};
						const quint16 r5 = enc5( to.lightR );
						const quint16 g6 = enc6( to.lightG );
						const quint16 b5 = enc5( to.lightB );
						const quint16 rgb565 = quint16( ( r5 << 11 ) | ( g6 << 5 ) | b5 );
						protoVertRgb565[v] = rgb565;
						if ( rgb565 != 0 ) protoLitVerts++;
					}
				}
			}
		}
	}
	// Wave 242B: Per-vertex RT-core AO & Sky Visibility for LOD16 and LOD32 (replaces _rmaos.dds + _v.dds!).
	// Runs on the exact final vertex array right before vkScene.reset() so 8-bit AO goes into lv.ao and
	// 5-bit SkyVis goes into lv.pad[0] bits 3..7 (with bit 2 = 0, distinct from repeated-prop isProto).
	std::vector<quint8> lodFarVertSkyVis;
	int lodFarVtxAoSkyCount = 0;
	if ( ( isLod16 || isLod32 ) && vkScene && !combined.pos.empty() ) {
		const size_t nvFar = combined.pos.size();
		if ( combined.ao.size() < nvFar )
			combined.ao.resize( nvFar, 1.0f );
		lodFarVertSkyVis.assign( nvFar, 255 );
		std::vector<HlodVkTexelIn> vIn;
		std::vector<size_t> vIdx;
		vIn.reserve( nvFar );
		vIdx.reserve( nvFar );
		for ( size_t v = 0; v < nvFar; v++ ) {
			if ( v < vertIsSharedProto.size() && vertIsSharedProto[v] ) {
				lodFarVertSkyVis[v] = ( v < protoVertSkyVis.size() ) ? protoVertSkyVis[v] : 255;
				lodFarVtxAoSkyCount++;
				continue;
			}
			HlodVkTexelIn tin{};
			const Vector3 n = ( v < combined.nrm.size() ) ? combined.nrm[v] : Vector3( 0, 0, 1 );
			const Vector3 b = ( v < combined.bitan.size() ) ? combined.bitan[v] : Vector3( 1, 0, 0 );
			const Vector3 t = ( v < combined.tang.size() ) ? combined.tang[v] : Vector3( 0, 1, 0 );
			tin.pc[0] = combined.pos[v][0] + n[0] * 6.0f;
			tin.pc[1] = combined.pos[v][1] + n[1] * 6.0f;
			tin.pc[2] = combined.pos[v][2] + n[2] * 6.0f + 4.0f;
			tin.wantCl = -1;
			tin.nc[0] = n[0]; tin.nc[1] = n[1]; tin.nc[2] = n[2];
			tin.pxPy = quint32( v & 0xFFFFu ) | ( quint32( ( v >> 16 ) & 0xFFFFu ) << 16 );
			tin.bren[0] = b[0]; tin.bren[1] = b[1]; tin.bren[2] = b[2];
			tin.isSharedP = 0;
			tin.tren[0] = t[0]; tin.tren[1] = t[1]; tin.tren[2] = t[2];
			tin.srcAo = 1.0f;
			tin.alb[0] = 1.0f; tin.alb[1] = 1.0f; tin.alb[2] = 1.0f;
			vIn.push_back( tin );
			vIdx.push_back( v );
		}
		if ( !vIn.empty() ) {
			std::vector<HlodVkTexelOut> vOut( vIn.size() );
			if ( hlodVkBakeBentAoAndLights( vkScene.get(), vIn.data(), int( vIn.size() ),
				nullptr, 0, vOut.data() ) )
			{
				for ( size_t k = 0; k < vIn.size(); k++ ) {
					const size_t v = vIdx[k];
					const HlodVkTexelOut & to = vOut[k];
					combined.ao[v] = qBound( 0.20f, 0.20f + 0.80f * to.aoMacro, 1.0f );
					const float nz = ( v < combined.nrm.size() ) ? combined.nrm[v][2] : 1.0f;
					const float minSv = ( nz > 0.2f ) ? 0.25f : 0.0f;
					const float svClamped = qBound( minSv, to.skyVis, 1.0f );
					lodFarVertSkyVis[v] = quint8( qBound( 0, int( svClamped * 255.0f + 0.5f ), 255 ) );
					lodFarVtxAoSkyCount++;
				}
			}
		}
	}

	// Wave 235: Shared 2D 512x512 Far Lightmap (_le.dds) for .BTR/.lodl terrain & .lodi tree impostors
	// Baked on RT-core GPU right before vkScene.reset(), using exact .BTR UV orientation (u=W->E, v=N->S, row 0 = North)!
	constexpr int kTerrLmapRes = 512;
	std::vector<quint32> terrLmapPx;
	quint64 terrLmapLitPx = 0;
	qint64 terrLmapMs = 0;
	if ( vkScene && terrainZFn && !chunkLights.empty() && wantFullPbrmTex ) {
		QElapsedTimer tTerrLm;
		tTerrLm.start();
		const float terrSpan = float( std::max( 1, dim ) ) * 4096.0f;
		std::vector<HlodVkTexelIn> terrIn;
		std::vector<quint32> terrPix;
		terrIn.reserve( size_t( kTerrLmapRes ) * size_t( kTerrLmapRes ) );
		terrPix.reserve( size_t( kTerrLmapRes ) * size_t( kTerrLmapRes ) );
		for ( int py = 0; py < kTerrLmapRes; py++ ) {
			// Image row 0 = V 0 = NORTH edge (matches lodgenBuildTerrainChunk UV: v = 1 - y/4096)
			const float wy = chunkOrigin[1] + ( 1.0f - ( float( py ) + 0.5f ) / float( kTerrLmapRes ) ) * terrSpan;
			for ( int px = 0; px < kTerrLmapRes; px++ ) {
				const float wx = chunkOrigin[0] + ( ( float( px ) + 0.5f ) / float( kTerrLmapRes ) ) * terrSpan;
				float wz = 0.0f;
				if ( !terrainZFn( wx, wy, wz ) )
					continue;
				HlodVkTexelIn tin{};
				tin.pc[0] = wx; tin.pc[1] = wy; tin.pc[2] = wz + 6.0f;
				tin.wantCl = -1;
				tin.nc[0] = 0.0f; tin.nc[1] = 0.0f; tin.nc[2] = 1.0f;
				tin.pxPy = quint32( px & 0xFFFFu ) | ( quint32( py & 0xFFFFu ) << 16 );
				tin.bren[0] = 1.0f; tin.bren[1] = 0.0f; tin.bren[2] = 0.0f;
				tin.isSharedP = 0;
				tin.tren[0] = 0.0f; tin.tren[1] = 1.0f; tin.tren[2] = 0.0f;
				tin.srcAo = 1.0f;
				tin.alb[0] = 1.0f; tin.alb[1] = 1.0f; tin.alb[2] = 1.0f;
				terrIn.push_back( tin );
				terrPix.push_back( quint32( py * kTerrLmapRes + px ) );
			}
		}
		if ( !terrIn.empty() ) {
			std::vector<HlodVkLight> terrVkLights;
			terrVkLights.reserve( chunkLights.size() );
			for ( const HlodBakeLight & L : chunkLights )
				terrVkLights.push_back( HlodVkLight{ L.x, L.y, L.z, L.radius, L.r, L.g, L.b, L.intensity, L.dx, L.dy, L.dz, L.cone } );
			std::vector<HlodVkTexelOut> terrOut( terrIn.size() );
			if ( hlodVkBakeBentAoAndLights( vkScene.get(), terrIn.data(), int( terrIn.size() ),
				terrVkLights.data(), int( terrVkLights.size() ), terrOut.data() ) )
			{
				std::vector<float> terrLin( size_t( kTerrLmapRes ) * size_t( kTerrLmapRes ) * 3, 0.0f );
				bool anyRawHit = false;
				for ( size_t k = 0; k < terrIn.size(); k++ ) {
					const HlodVkTexelOut & to = terrOut[k];
					if ( to.litFlag > 0.5f ) {
						const size_t base = size_t( terrPix[k] ) * 3;
						terrLin[base + 0] = std::max( 0.0f, to.lightR );
						terrLin[base + 1] = std::max( 0.0f, to.lightG );
						terrLin[base + 2] = std::max( 0.0f, to.lightB );
						anyRawHit = true;
					}
				}
				if ( anyRawHit ) {
					auto encodeHdrEmisTerr = []( float lin ) -> quint8 {
						const float enc = std::sqrt( qBound( 0.0f, lin * 0.25f, 1.0f ) );
						return quint8( qBound( 0, int( enc * 255.0f + 0.5f ), 255 ) );
					};
					static constexpr float kBlur3[3] = { 0.25f, 0.5f, 0.25f };
					terrLmapPx.assign( size_t( kTerrLmapRes ) * size_t( kTerrLmapRes ), 0xFF000000U );
					for ( int py = 0; py < kTerrLmapRes; py++ ) {
						for ( int px = 0; px < kTerrLmapRes; px++ ) {
							float sr = 0.0f, sg = 0.0f, sb = 0.0f;
							for ( int dy = -1; dy <= 1; dy++ ) {
								const int sy = qBound( 0, py + dy, kTerrLmapRes - 1 );
								const float wy = kBlur3[dy + 1];
								const size_t rowBase = size_t( sy ) * size_t( kTerrLmapRes );
								for ( int dx = -1; dx <= 1; dx++ ) {
									const int sx = qBound( 0, px + dx, kTerrLmapRes - 1 );
									const float w = wy * kBlur3[dx + 1];
									const size_t bi = ( rowBase + size_t( sx ) ) * 3;
									sr += w * terrLin[bi + 0];
									sg += w * terrLin[bi + 1];
									sb += w * terrLin[bi + 2];
								}
							}
							const quint8 eR = encodeHdrEmisTerr( sr );
							const quint8 eG = encodeHdrEmisTerr( sg );
							const quint8 eB = encodeHdrEmisTerr( sb );
							if ( eR > 2 || eG > 2 || eB > 2 )
								terrLmapLitPx++;
							terrLmapPx[size_t( py ) * size_t( kTerrLmapRes ) + size_t( px )] =
								0xFF000000U | ( quint32( eR ) << 16 ) | ( quint32( eG ) << 8 ) | quint32( eB );
						}
					}
				}
			}
		}
		terrLmapMs = tTerrLm.elapsed();
	}
	vkScene.reset(); // Release GPU BLAS/TLAS/SSBO VRAM immediately before BC7 compression

	// Wave 158: 4-view 1080p screen-space triangle density & overdraw census at actual tier switch distance
	// (rasterized at 1/4-res 480x270 with exact x16 1080p pixel-area scaling, <15 ms on 4 threads!)
	float w158TriPxMed = 0.0f, w158Sub2PxPct = 0.0f, w158OverdrawAvg = 0.0f, w158OverdrawP95 = 0.0f;
	{
		const size_t nFinalTris = combined.idx.size() / 3;
		const size_t nFinalVerts = combined.pos.size();
		if ( nFinalTris > 0 && nFinalVerts > 0 ) {
			Vector3 cMin( 3.4e38f, 3.4e38f, 3.4e38f ), cMax( -3.4e38f, -3.4e38f, -3.4e38f );
			for ( size_t v = 0; v < nFinalVerts; v++ ) {
				const Vector3 & vp = combined.pos[v];
				for ( int k = 0; k < 3; k++ ) {
					cMin[k] = std::min( cMin[k], vp[k] );
					cMax[k] = std::max( cMax[k], vp[k] );
				}
			}
			const Vector3 center = ( cMin + cMax ) * 0.5f;
			const float switchDist = ( tier == 4 ) ? 16384.0f : ( tier == 8 ) ? 32768.0f : ( tier == 16 ) ? 65536.0f : 131072.0f;
			constexpr int kRW = 480;
			constexpr int kRH = 270;
			constexpr float kAreaScale1080 = 16.0f; // (1920/480) * (1080/270) = 16
			const float tanHalfV = std::tan( 35.0f * 3.14159265f / 180.0f ); // 70 deg vFOV
			const float tanHalfH = tanHalfV * ( 1920.0f / 1080.0f );
			const float invTanH = 1.0f / tanHalfH;
			const float invTanV = 1.0f / tanHalfV;
			static const Vector3 kViewDirs[4] = {
				Vector3( 1.0f, 0.0f, 0.0f ), Vector3( -1.0f, 0.0f, 0.0f ),
				Vector3( 0.0f, 1.0f, 0.0f ), Vector3( 0.0f, -1.0f, 0.0f )
			};
			struct ViewCensus {
				std::vector<float> areas;
				quint64 sub2Count = 0;
				quint64 fragSum = 0;
				quint64 coveredPx = 0;
				quint64 hist[256] = {};
			};
			ViewCensus vc[4];
			auto evalView = [&]( int vi ) {
				const Vector3 eye = center + kViewDirs[vi] * switchDist;
				const Vector3 fwd = kViewDirs[vi] * -1.0f;
				const Vector3 upW( 0.0f, 0.0f, 1.0f );
				const Vector3 right = Vector3::crossproduct( fwd, upW );
				const Vector3 camUp = Vector3::crossproduct( right, fwd );
				std::vector<quint16> fragBuf( size_t( kRW ) * size_t( kRH ), 0U );
				auto & out = vc[vi];
				out.areas.reserve( nFinalTris / 2 );
				for ( size_t t = 0; t < nFinalTris; t++ ) {
					const Vector3 & p0 = combined.pos[combined.idx[t * 3 + 0]];
					const Vector3 & p1 = combined.pos[combined.idx[t * 3 + 1]];
					const Vector3 & p2 = combined.pos[combined.idx[t * 3 + 2]];
					const Vector3 fn = Vector3::crossproduct( p1 - p0, p2 - p0 );
					if ( Vector3::dotproduct( fn, eye - p0 ) <= 0.0f )
						continue; // backface culled
					const Vector3 d0 = p0 - eye, d1 = p1 - eye, d2 = p2 - eye;
					const float z0 = Vector3::dotproduct( d0, fwd );
					const float z1 = Vector3::dotproduct( d1, fwd );
					const float z2 = Vector3::dotproduct( d2, fwd );
					if ( z0 <= 64.0f || z1 <= 64.0f || z2 <= 64.0f )
						continue;
					const float sx0 = ( 0.5f + 0.5f * ( Vector3::dotproduct( d0, right ) * invTanH / z0 ) ) * float( kRW );
					const float sy0 = ( 0.5f - 0.5f * ( Vector3::dotproduct( d0, camUp ) * invTanV / z0 ) ) * float( kRH );
					const float sx1 = ( 0.5f + 0.5f * ( Vector3::dotproduct( d1, right ) * invTanH / z1 ) ) * float( kRW );
					const float sy1 = ( 0.5f - 0.5f * ( Vector3::dotproduct( d1, camUp ) * invTanV / z1 ) ) * float( kRH );
					const float sx2 = ( 0.5f + 0.5f * ( Vector3::dotproduct( d2, right ) * invTanH / z2 ) ) * float( kRW );
					const float sy2 = ( 0.5f - 0.5f * ( Vector3::dotproduct( d2, camUp ) * invTanV / z2 ) ) * float( kRH );
					const float minX = std::min( sx0, std::min( sx1, sx2 ) );
					const float maxX = std::max( sx0, std::max( sx1, sx2 ) );
					const float minY = std::min( sy0, std::min( sy1, sy2 ) );
					const float maxY = std::max( sy0, std::max( sy1, sy2 ) );
					if ( maxX < 0.0f || minX >= float( kRW ) || maxY < 0.0f || minY >= float( kRH ) )
						continue;
					const float area2 = ( sx1 - sx0 ) * ( sy2 - sy0 ) - ( sx2 - sx0 ) * ( sy1 - sy0 );
					const float absA2 = std::fabs( area2 );
					const float area1080 = 0.5f * absA2 * kAreaScale1080;
					out.areas.push_back( area1080 );
					if ( area1080 < 2.0f )
						out.sub2Count++;
					if ( absA2 <= 1e-6f )
						continue;
					const int ix0 = std::max( 0, int( std::floor( minX ) ) );
					const int ix1 = std::min( kRW - 1, int( std::floor( maxX ) ) );
					const int iy0 = std::max( 0, int( std::floor( minY ) ) );
					const int iy1 = std::min( kRH - 1, int( std::floor( maxY ) ) );
					const float sign = ( area2 > 0.0f ) ? 1.0f : -1.0f;
					for ( int py = iy0; py <= iy1; py++ ) {
						const float fy = float( py ) + 0.5f;
						const size_t rowOff = size_t( py ) * size_t( kRW );
						for ( int px = ix0; px <= ix1; px++ ) {
							const float fx = float( px ) + 0.5f;
							const float e0 = ( ( sx1 - sx0 ) * ( fy - sy0 ) - ( sy1 - sy0 ) * ( fx - sx0 ) ) * sign;
							if ( e0 < 0.0f ) continue;
							const float e1 = ( ( sx2 - sx1 ) * ( fy - sy1 ) - ( sy2 - sy1 ) * ( fx - sx1 ) ) * sign;
							if ( e1 < 0.0f ) continue;
							const float e2 = ( ( sx0 - sx2 ) * ( fy - sy2 ) - ( sy0 - sy2 ) * ( fx - sx2 ) ) * sign;
							if ( e2 < 0.0f ) continue;
							quint16 & fc = fragBuf[rowOff + size_t( px )];
							if ( fc < 65535U ) fc++;
						}
					}
				}
				for ( quint16 fc : fragBuf ) {
					if ( fc > 0 ) {
						out.coveredPx++;
						out.fragSum += quint64( fc );
						out.hist[std::min<quint16>( fc, 255U )]++;
					}
				}
			};
			std::thread vThreads[4];
			for ( int vi = 0; vi < 4; vi++ )
				vThreads[vi] = std::thread( evalView, vi );
			for ( int vi = 0; vi < 4; vi++ )
				vThreads[vi].join();
			size_t totalVis = 0;
			quint64 totalSub2 = 0, totalFrag = 0, totalCov = 0;
			quint64 totalHist[256] = {};
			for ( int vi = 0; vi < 4; vi++ ) {
				totalVis += vc[vi].areas.size();
				totalSub2 += vc[vi].sub2Count;
				totalFrag += vc[vi].fragSum;
				totalCov += vc[vi].coveredPx;
				for ( int b = 0; b < 256; b++ ) totalHist[b] += vc[vi].hist[b];
			}
			if ( totalVis > 0 ) {
				std::vector<float> allAreas;
				allAreas.reserve( totalVis );
				for ( int vi = 0; vi < 4; vi++ )
					allAreas.insert( allAreas.end(), vc[vi].areas.begin(), vc[vi].areas.end() );
				const size_t mid = allAreas.size() / 2;
				std::nth_element( allAreas.begin(), allAreas.begin() + ptrdiff_t( mid ), allAreas.end() );
				w158TriPxMed = allAreas[mid];
				w158Sub2PxPct = float( double( totalSub2 ) * 100.0 / double( totalVis ) );
			}
			if ( totalCov > 0 ) {
				w158OverdrawAvg = float( double( totalFrag ) / double( totalCov ) );
				const quint64 target95 = ( totalCov * 95ULL + 99ULL ) / 100ULL;
				quint64 runC = 0;
				for ( int b = 1; b < 256; b++ ) {
					runC += totalHist[b];
					if ( runC >= target95 ) {
						w158OverdrawP95 = float( b );
						break;
					}
				}
			}
		}
	}

	const QString dPath = atlasBaseOut + ( emitPbrm ? QStringLiteral( "_bc.dds" ) : QStringLiteral( "_d.dds" ) );
	const QString nPath = atlasBaseOut + QStringLiteral( "_n.dds" );
	const QString vPath = atlasBaseOut + QStringLiteral( "_v.dds" );
	const QString sPath = atlasBaseOut + QStringLiteral( "_s.dds" );
	const QString rmaosPath = atlasBaseOut + QStringLiteral( "_rmaos.dds" );
	const bool useBc7BaseColor = emitPbrm;
	qint64 bc7TotalMs = 0;
	bool usedVkBc7 = false;
	if ( useBc7BaseColor ) {
		if ( !writeDdsBc7( dPath, atlasW, atlasH, diffPx, &covMask, Bc7Kind::BaseColorSrgb, &bc7TotalMs, &usedVkBc7 ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( dPath );
			return false;
		}
	} else {
		if ( !writeDdsBc1( dPath, atlasW, atlasH, diffPx, true, &covMask ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( dPath );
			return false;
		}
	}
	std::vector<std::vector<float>> toksvigSig2Mips;
	int skyVisW = 0, skyVisH = 0;
	if ( wantFullPbrmTex ) {
		// Wave 141A + 158B (#9): Unified .pbrm v6 BC7 _n.dds (RG = Surface Normal, BA = Bent Normal) with paired 3D normal mip renormalization & Toksvig sig2 pyramid!
		const size_t nPix = size_t( atlasW ) * size_t( atlasH );
		std::vector<quint32> normRgba( nPix );
		for ( size_t i = 0; i < nPix; i++ ) {
			normRgba[i] = ( quint32( bentY[i] ) << 24 )
				| ( quint32( nrmX[i] ) << 16 )
				| ( quint32( nrmY[i] ) << 8 )
				| quint32( bentX[i] );
		}
		if ( !writeDdsBc7( nPath, atlasW, atlasH, normRgba, &covMask, Bc7Kind::NormalBent, &bc7TotalMs, &usedVkBc7, &toksvigSig2Mips ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( nPath );
			return false;
		}
		// Wave 229: Dedicated quarter-res BC4_UNORM _v.dds (R = Long-Range Sky Visibility, ~170 KB with mips)
		std::vector<quint8> svCur = ( skyVisPx.size() == nPix ) ? skyVisPx : std::vector<quint8>( nPix, 255 );
		std::vector<quint8> svCov = covMask;
		skyVisW = atlasW;
		skyVisH = atlasH;
		for ( int ds = 0; ds < 2 && std::min( skyVisW, skyVisH ) >= 256; ds++ ) {
			const int nw = std::max( 1, skyVisW / 2 );
			const int nh = std::max( 1, skyVisH / 2 );
			std::vector<quint8> svNext( size_t( nw ) * size_t( nh ), 255 );
			std::vector<quint8> svCovNext( size_t( nw ) * size_t( nh ), 0 );
			for ( int y = 0; y < nh; y++ ) {
				for ( int x = 0; x < nw; x++ ) {
					int svS = 0, svA = 0, n = 0;
					for ( int dy = 0; dy < 2; dy++ ) {
						const int sy = std::min( skyVisH - 1, y * 2 + dy );
						for ( int dx = 0; dx < 2; dx++ ) {
							const int sx = std::min( skyVisW - 1, x * 2 + dx );
							const size_t si = size_t( sy ) * size_t( skyVisW ) + size_t( sx );
							svA += svCur[si];
							if ( svCov[si] ) { svS += svCur[si]; n++; }
						}
					}
					const size_t di = size_t( y ) * size_t( nw ) + size_t( x );
					if ( n > 0 ) {
						svNext[di] = quint8( ( svS + n / 2 ) / n );
						svCovNext[di] = 1;
					} else {
						svNext[di] = quint8( ( svA + 2 ) / 4 );
					}
				}
			}
			svCur.swap( svNext );
			svCov.swap( svCovNext );
			skyVisW = nw;
			skyVisH = nh;
		}
		if ( !writeDdsBc4( vPath, skyVisW, skyVisH, svCur, &svCov ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( vPath );
			return false;
		}
	} else if ( isLod16 ) {
		// Wave 242B: LOD16 downsamples _n.dds 2x (e.g. 2048x1024) as plain tangent-space BC5_UNORM (no Bent Normals, no _v.dds).
		const int nW = std::max( 1, atlasW / 2 );
		const int nH = std::max( 1, atlasH / 2 );
		std::vector<quint8> nrmXHalf( size_t( nW ) * size_t( nH ), 128 );
		std::vector<quint8> nrmYHalf( size_t( nW ) * size_t( nH ), 128 );
		std::vector<quint8> nCovHalf( size_t( nW ) * size_t( nH ), 0 );
		for ( int y = 0; y < nH; y++ ) {
			for ( int x = 0; x < nW; x++ ) {
				float sxC = 0.0f, syC = 0.0f, szC = 0.0f;
				float sxA = 0.0f, syA = 0.0f, szA = 0.0f;
				int nCov = 0;
				for ( int dy = 0; dy < 2; dy++ ) {
					const int py = std::min( atlasH - 1, y * 2 + dy );
					for ( int dx = 0; dx < 2; dx++ ) {
						const int px = std::min( atlasW - 1, x * 2 + dx );
						const size_t si = size_t( py ) * size_t( atlasW ) + size_t( px );
						const float fx = float( nrmX[si] ) * ( 2.0f / 255.0f ) - 1.0f;
						const float fy = float( nrmY[si] ) * ( 2.0f / 255.0f ) - 1.0f;
						const float fz = std::sqrt( std::max( 0.0f, 1.0f - fx * fx - fy * fy ) );
						sxA += fx; syA += fy; szA += fz;
						if ( covMask[si] ) {
							sxC += fx; syC += fy; szC += fz;
							nCov++;
						}
					}
				}
				const float rx = ( nCov > 0 ) ? sxC : sxA;
				const float ry = ( nCov > 0 ) ? syC : syA;
				const float rz = ( nCov > 0 ) ? szC : szA;
				const float rLen = std::sqrt( rx * rx + ry * ry + rz * rz );
				const float unx = ( rLen > 1e-6f ) ? ( rx / rLen ) : 0.0f;
				const float uny = ( rLen > 1e-6f ) ? ( ry / rLen ) : 0.0f;
				const size_t di = size_t( y ) * size_t( nW ) + size_t( x );
				nrmXHalf[di] = quint8( qBound( 0, int( ( unx * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
				nrmYHalf[di] = quint8( qBound( 0, int( ( uny * 0.5f + 0.5f ) * 255.0f + 0.5f ), 255 ) );
				if ( nCov > 0 )
					nCovHalf[di] = 1;
			}
		}
		if ( !writeDdsBc5( nPath, nW, nH, nrmXHalf, nrmYHalf, false, &nCovHalf ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( nPath );
			return false;
		}
	} else if ( !isLod32 ) {
		if ( !writeDdsBc5( nPath, atlasW, atlasH, nrmX, nrmY, bsVer >= 155U, &covMask ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( nPath );
			return false;
		}
		if ( !writeDdsBc1( sPath, atlasW, atlasH, specPx, false, &covMask ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( sPath );
			return false;
		}
	}

	const bool isLodh = btoPath.endsWith( QLatin1String( ".lodh" ), Qt::CaseInsensitive );
	QString lodhWorldEdid;
	int lodhCx = int( std::lround( double( chunkOrigin[0] ) / 4096.0 ) );
	int lodhCy = int( std::lround( double( chunkOrigin[1] ) / 4096.0 ) );
	if ( isLodh ) {
		const QString stem = QFileInfo( btoPath ).completeBaseName();
		const QStringList parts = stem.split( QChar( '.' ) );
		if ( parts.size() >= 4 ) {
			bool okX = false, okY = false;
			const int px = parts[parts.size() - 2].toInt( &okX );
			const int py = parts[parts.size() - 1].toInt( &okY );
			if ( okX && okY ) {
				lodhCx = px;
				lodhCy = py;
			}
			lodhWorldEdid = parts.mid( 0, parts.size() - 3 ).join( QChar( '.' ) );
		}
		if ( lodhWorldEdid.isEmpty() ) {
			QDir d = QFileInfo( btoPath ).absoluteDir();
			if ( d.dirName().compare( QLatin1String( "HLOD" ), Qt::CaseInsensitive ) == 0 )
				d.cdUp();
			lodhWorldEdid = d.dirName();
		}
	}
	const QString lodhGameBase = isLodh ? ( lodgenFo4csGameHlodPath( lodhWorldEdid ) + QChar( '\\' ) ) : QString();

	auto nifTexRef = [&]( const QString & absPath ) -> QString {
		if ( isLodh )
			return lodhGameBase + QFileInfo( absPath ).fileName();
		QString norm = QDir::cleanPath( absPath );
		const int idx = norm.indexOf( QLatin1String( "/textures/" ), 0, Qt::CaseInsensitive );
		if ( idx >= 0 )
			norm = norm.mid( idx + 1 );
		else
			norm = QStringLiteral( "textures/lod/" ) + QFileInfo( norm ).fileName();
		norm.replace( QChar( '/' ), QChar( '\\' ) );
		return norm;
	};

	// Wave 138 + 158B (#11): Quarter-res BC1_UNORM _e.dds with HDR perceptual curve sqrt(lin/4.0) (0 bytes when hasEmis==false!)
	const QString emisPath = atlasBaseOut + QStringLiteral( "_e.dds" );
	int emisW = 0, emisH = 0;
	if ( hasEmis && !emisPx.empty() ) {
		emisW = atlasW;
		emisH = atlasH;
		std::vector<quint32> eCur = emisPx;
		std::vector<quint8> cCur = covMask;
		for ( int ds = 0; ds < 2 && std::min( emisW, emisH ) >= 256; ds++ ) {
			std::vector<quint32> eNext;
			std::vector<quint8> cNext;
			const int nw = std::max( 1, emisW / 2 );
			const int nh = std::max( 1, emisH / 2 );
			downsampleHdrEmisMasked( eCur, &cCur, emisW, emisH, eNext, cNext, nw, nh );
			eCur.swap( eNext );
			cCur.swap( cNext );
			emisW = nw;
			emisH = nh;
		}
		// Wave 229: Upgrade _e.dds from BC1 to quarter-res BC7_UNORM (eliminates BC1 green/magenta haloing on emissives & spotlight cones!)
		if ( !writeDdsBc7( emisPath, emisW, emisH, eCur, &cCur, Bc7Kind::LinearRgba, &bc7TotalMs, &usedVkBc7 ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( emisPath );
			return false;
		}
	}
	// Wave 235: Write shared 512x512 terrain lightmap (_le.dds) only when any pixel has R|G|B > 2
	if ( wantFullPbrmTex && terrLmapLitPx > 0 && !terrLmapPx.empty() ) {
		QElapsedTimer tLeBc7;
		tLeBc7.start();
		const QString lePath = atlasBaseOut + QStringLiteral( "_le.dds" );
		if ( !writeDdsBc7( lePath, kTerrLmapRes, kTerrLmapRes, terrLmapPx, nullptr, Bc7Kind::LinearRgba, &bc7TotalMs, &usedVkBc7 ) ) {
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( lePath );
			return false;
		}
		terrLmapMs += tLeBc7.elapsed();
	}

	QString pbrmMatRef;
	bool pbrmValid = false;
	if ( emitPbrm ) {
		if ( wantFullPbrmTex ) {
			// Wave 146 + 158B (#9): True BC7_UNORM (DXGI 98) _rmaos.dds with per-mip Toksvig/LEAN roughness folded from _n.dds!
			if ( !writeDdsBc7( rmaosPath, atlasW, atlasH, rmaosPx, &covMask, Bc7Kind::LinearRgba, &bc7TotalMs, &usedVkBc7, nullptr, &toksvigSig2Mips ) ) {
				if ( errOut ) *errOut = QString( "failed to write %1" ).arg( rmaosPath );
				return false;
			}
		}
		std::vector<std::vector<float>>().swap( toksvigSig2Mips );
		const QString normA = QDir::cleanPath( atlasBaseOut );
		const int tIdx = normA.indexOf( QLatin1String( "/textures/" ), 0, Qt::CaseInsensitive );
		const QString stemName = QFileInfo( normA ).fileName();
		const QString pbrmOutPath = isLodh
			? ( atlasBaseOut + QStringLiteral( ".pbrm" ) )
			: ( ( tIdx >= 0 )
				? ( normA.left( tIdx ) + QStringLiteral( "/materials/lod/" ) + stemName + QStringLiteral( ".pbrm" ) )
				: ( QFileInfo( normA ).absolutePath() + QStringLiteral( "/../materials/lod/" ) + stemName + QStringLiteral( ".pbrm" ) ) );
		const QString pbrmNormRef = isLod32 ? QString() : nifTexRef( nPath );
		const QString pbrmRmaosRef = wantFullPbrmTex ? nifTexRef( rmaosPath ) : QString();
		const QString pbrmSkyVisRef = wantFullPbrmTex ? nifTexRef( vPath ) : QString();
		if ( !writePbrmV6( pbrmOutPath, nifTexRef( dPath ), pbrmNormRef, pbrmRmaosRef,
			hasEmis ? nifTexRef( emisPath ) : QString(), hasEmis, pbrmValid, pbrmSkyVisRef ) )
		{
			if ( errOut ) *errOut = QString( "failed to write %1" ).arg( pbrmOutPath );
			return false;
		}
		pbrmMatRef = isLodh
			? nifTexRef( pbrmOutPath )
			: ( QStringLiteral( "Materials\\LOD\\" ) + stemName + QStringLiteral( ".pbrm" ) );
	}

	int xespGroupsOut = 0, xespShapesOut = 0;
	quint64 xespTrisOut = 0;
	int lodhLightDotCount = 0;
	int orbCount = 0, orbForce = 0, orbFix = 0, orbNoFix = 0, orbBigPanel = 0, orbFlagOff = 0;
	if ( isLodh ) {
		LodhChunkData lodhData;
		lodhData.dim = std::int32_t( std::max( 1, dim ) );
		lodhData.cx = std::int32_t( lodhCx );
		lodhData.cy = std::int32_t( lodhCy );
		lodhData.flags = ( hasEmis ? kLodhFlagHasEmissive : 0u )
			| ( emitPbrm ? kLodhFlagHasPbrm : 0u )
			| ( wantFullPbrmTex ? kLodhFlagHasSkyVis : 0u )
			| ( mergedTerrain ? kLodhFlagMergedTerrain : 0u );
		lodhData.chunkOrigin[0] = chunkOrigin[0];
		lodhData.chunkOrigin[1] = chunkOrigin[1];
		lodhData.chunkOrigin[2] = chunkOrigin[2];
		lodhData.worldEdid = lodhWorldEdid;
		lodhData.diffPath = nifTexRef( dPath );
		lodhData.nrmPath = isLod32 ? QString() : nifTexRef( nPath );
		lodhData.rmaosPath = ( isLod16 || isLod32 ) ? QString() : ( emitPbrm ? nifTexRef( rmaosPath ) : nifTexRef( sPath ) );
		lodhData.emisPath = hasEmis ? nifTexRef( emisPath ) : QString();
		lodhData.pbrmPath = emitPbrm ? pbrmMatRef : QString();
		lodhData.skyVisPath = wantFullPbrmTex ? nifTexRef( vPath ) : QString();

		const size_t nv = combined.pos.size();
		// Wave 158: Track per-vertex cluster category so rock/terrain clusters always get macro class 3
		std::vector<quint8> vertIsRock( nv, 0 );
		{
			const size_t nCurTris = combined.idx.size() / 3;
			if ( triSrcClusterIds.size() == nCurTris ) {
				for ( size_t t = 0; t < nCurTris; t++ ) {
					const int cl = triSrcClusterIds[t];
					if ( cl == -2 || ( cl >= 0 && size_t( cl ) < rankedCats.size() && rankedCats[size_t( cl )] == 1 ) ) {
						for ( int k = 0; k < 3; k++ ) {
							const unsigned int vi = combined.idx[t * 3 + size_t( k )];
							if ( vi < nv ) vertIsRock[vi] = 1;
						}
					}
				}
			}
		}
		lodhData.vertices.resize( nv );
		float aabbMin[3] = { 3.4e38f, 3.4e38f, 3.4e38f };
		float aabbMax[3] = { -3.4e38f, -3.4e38f, -3.4e38f };
		const bool hasMacroTex = ( macroClassPx.size() == size_t( atlasW ) * size_t( atlasH ) );
		const bool hasRmaosTex = ( rmaosPx.size() == size_t( atlasW ) * size_t( atlasH ) );
		for ( size_t v = 0; v < nv; v++ ) {
			LodhVertex & lv = lodhData.vertices[v];
			const Vector3 lp = combined.pos[v] - chunkOrigin;
			lv.pos[0] = lp[0];
			lv.pos[1] = lp[1];
			lv.pos[2] = lp[2];
			for ( int k = 0; k < 3; k++ ) {
				aabbMin[k] = std::min( aabbMin[k], lp[k] );
				aabbMax[k] = std::max( aabbMax[k], lp[k] );
			}
			const float u = ( v < combined.uv.size() ) ? qBound( 0.0f, combined.uv[v][0], 1.0f ) : 0.0f;
			const float vc = ( v < combined.uv.size() ) ? qBound( 0.0f, combined.uv[v][1], 1.0f ) : 0.0f;
			lv.uv[0] = std::uint16_t( qBound( 0, int( std::lround( double( u ) * 65535.0 ) ), 65535 ) );
			lv.uv[1] = std::uint16_t( qBound( 0, int( std::lround( double( vc ) * 65535.0 ) ), 65535 ) );
			const Vector3 n = ( v < combined.nrm.size() ) ? combined.nrm[v] : Vector3( 0.0f, 0.0f, 1.0f );
			const Vector3 t = ( v < combined.tang.size() ) ? combined.tang[v] : Vector3( 0.0f, 1.0f, 0.0f );
			const Vector3 b = ( v < combined.bitan.size() ) ? combined.bitan[v] : Vector3( 1.0f, 0.0f, 0.0f );
			lodhPackNormalOct12( n[0], n[1], n[2], lv.nrm );
			lv.tang = lodhPackTangentRoll( n[0], n[1], n[2], t[0], t[1], t[2], b[0], b[1], b[2] );
			const float aoV = ( v < combined.ao.size() ) ? qBound( 0.0f, combined.ao[v], 1.0f ) : 1.0f;
			lv.ao = std::uint8_t( qBound( 0, int( std::lround( double( aoV ) * 255.0 ) ), 255 ) );
			// Wave 158: Pack 2-bit macro surface class (0=masonry/arch, 1=wood, 2=metal, 3=rock) into pad[0]
			std::uint8_t macroCls = vertIsRock[v] ? 3U : 0U;
			if ( macroCls != 3U && ( hasMacroTex || hasRmaosTex ) ) {
				const int tx = qBound( 0, int( u * float( atlasW ) ), atlasW - 1 );
				const int ty = qBound( 0, int( vc * float( atlasH ) ), atlasH - 1 );
				const size_t tidx = size_t( ty ) * size_t( atlasW ) + size_t( tx );
				if ( hasMacroTex )
					macroCls = std::uint8_t( macroClassPx[tidx] & 3U );
				if ( macroCls != 3U && hasRmaosTex && ( ( rmaosPx[tidx] >> 8 ) & 0xFFU ) >= 96U )
					macroCls = 2U;
			}
			const bool isProtoV = ( v < vertIsSharedProto.size() && vertIsSharedProto[v] != 0 );
			if ( isProtoV ) {
				// Wave 235: Repeated props pack 5-bit SkyVis in pad[0] bits 3..7 and full 16-bit RGB565 baked light in pad[1..2]!
				const std::uint8_t sv5 = ( v < protoVertSkyVis.size() )
					? std::uint8_t( ( protoVertSkyVis[v] * 31U + 127U ) / 255U ) : 31U;
				lv.pad[0] = std::uint8_t( ( macroCls & 3U ) | 0x04U | ( ( sv5 & 31U ) << 3 ) );
				const quint16 rgb565 = ( v < protoVertRgb565.size() ) ? protoVertRgb565[v] : 0U;
				lv.pad[1] = std::uint8_t( rgb565 & 0xFFU );
				lv.pad[2] = std::uint8_t( ( rgb565 >> 8 ) & 0xFFU );
			} else if ( isLod16 || isLod32 ) {
				// Wave 242B: LOD16/LOD32 pack 5-bit RT-core SkyVis into pad[0] bits 3..7 with bit 2 = 0 (distinct from isProto)!
				const std::uint8_t sv8 = ( v < lodFarVertSkyVis.size() ) ? lodFarVertSkyVis[v] : 255U;
				const std::uint8_t sv5 = std::uint8_t( ( sv8 * 31U + 127U ) / 255U );
				lv.pad[0] = std::uint8_t( ( macroCls & 3U ) | ( ( sv5 & 31U ) << 3 ) );
				lv.pad[1] = sv8;
				lv.pad[2] = 0U;
			} else {
				lv.pad[0] = std::uint8_t( macroCls & 3U );
				if ( skyVisPx.size() == size_t( atlasW ) * size_t( atlasH ) ) {
					const int tx = qBound( 0, int( u * float( atlasW ) ), atlasW - 1 );
					const int ty = qBound( 0, int( vc * float( atlasH ) ), atlasH - 1 );
					lv.pad[1] = skyVisPx[size_t( ty ) * size_t( atlasW ) + size_t( tx )];
				} else {
					lv.pad[1] = 255;
				}
				lv.pad[2] = 0U;
			}
		}
		if ( nv > 0 ) {
			for ( int k = 0; k < 3; k++ ) {
				lodhData.aabbMin[k] = aabbMin[k];
				lodhData.aabbMax[k] = aabbMax[k];
			}
		}

		// Partition triangles by XESP key: xespKey == 0 static group first, then sorted quest-state groups
		const size_t totalTris = combined.idx.size() / 3;
		const bool hasXesp = ( triXespKeys.size() == totalTris );
		std::map<quint64, std::vector<size_t>> xespGroups;
		for ( size_t t = 0; t < totalTris; t++ ) {
			const quint64 xk = hasXesp ? triXespKeys[t] : 0ULL;
			xespGroups[xk].push_back( t );
		}
		lodhData.indices.reserve( combined.idx.size() );
		lodhData.groups.reserve( xespGroups.size() );
		for ( const auto & kv : xespGroups ) {
			const quint64 xk = kv.first;
			const auto & tList = kv.second;
			if ( tList.empty() )
				continue;
			LodhGroup grp{};
			grp.xespKey = std::uint64_t( xk );
			grp.firstIndex = std::uint32_t( lodhData.indices.size() );
			grp.indexCount = std::uint32_t( tList.size() * 3 );
			float gMin[3] = { 3.4e38f, 3.4e38f, 3.4e38f };
			float gMax[3] = { -3.4e38f, -3.4e38f, -3.4e38f };
			for ( size_t t : tList ) {
				for ( int k = 0; k < 3; k++ ) {
					const std::uint32_t vi = std::uint32_t( combined.idx[t * 3 + size_t( k )] );
					lodhData.indices.push_back( vi );
					if ( vi < lodhData.vertices.size() ) {
						const LodhVertex & lv = lodhData.vertices[vi];
						for ( int c = 0; c < 3; c++ ) {
							gMin[c] = std::min( gMin[c], lv.pos[c] );
							gMax[c] = std::max( gMax[c], lv.pos[c] );
						}
					}
				}
			}
			const float gcx = 0.5f * ( gMin[0] + gMax[0] );
			const float gcy = 0.5f * ( gMin[1] + gMax[1] );
			const float gcz = 0.5f * ( gMin[2] + gMax[2] );
			float maxR2 = 0.0f;
			for ( std::uint32_t ii = grp.firstIndex; ii < grp.firstIndex + grp.indexCount; ii++ ) {
				const std::uint32_t vi = lodhData.indices[ii];
				if ( vi < lodhData.vertices.size() ) {
					const LodhVertex & lv = lodhData.vertices[vi];
					const float dx = lv.pos[0] - gcx, dy = lv.pos[1] - gcy, dz = lv.pos[2] - gcz;
					maxR2 = std::max( maxR2, dx * dx + dy * dy + dz * dz );
				}
			}
			grp.boundSphere[0] = gcx;
			grp.boundSphere[1] = gcy;
			grp.boundSphere[2] = gcz;
			grp.boundSphere[3] = std::sqrt( maxR2 );
			lodhData.groups.push_back( grp );
			if ( xk != 0ULL ) {
				xespGroupsOut++;
				xespShapesOut++;
				xespTrisOut += quint64( tList.size() );
			}
		}
		// Wave 237 + Wave 270: Populate LodhLightDot entries with dynamic emissive-fixture orb classification
		if ( !chunkLights.empty() ) {
			// Gather world-space emissive triangle centroids & areas from bvh.tris + materials (+ stamped prototypes)
			struct EmisTri { float x, y, z, area; };
			std::vector<EmisTri> emisTris;
			const bool hasSceneEmis = !bvh.tris.empty() && !materials.empty();
			if ( hasSceneEmis ) {
				std::vector<bool> matIsEmis( materials.size(), false );
				for ( std::size_t mi = 0; mi < materials.size(); mi++ ) {
					const SrcMaterial & m = materials[mi];
					const float emitLum = ( 0.2126f * m.emitColor[0] + 0.7152f * m.emitColor[1] + 0.0722f * m.emitColor[2] ) * m.emitMult;
					matIsEmis[mi] = ( m.ownEmit && emitLum >= 0.25f )
						|| ( !m.texGlowPath.isEmpty() && m.emitMult >= 0.25f );
				}
				// Accumulate per-prototype emissive centroid & area for Wave 148 stamped instances
				struct ProtoEmisAcc { double sx = 0.0, sy = 0.0, sz = 0.0, area = 0.0; };
				std::unordered_map<int, ProtoEmisAcc> protoAcc;
				for ( const SrcTri & t : bvh.tris ) {
					if ( t.matId < 0 || std::size_t( t.matId ) >= matIsEmis.size() || !matIsEmis[std::size_t( t.matId )] )
						continue;
					const Vector3 e1 = t.p[1] - t.p[0];
					const Vector3 e2 = t.p[2] - t.p[0];
					const float cx = e1[1] * e2[2] - e1[2] * e2[1];
					const float cy = e1[2] * e2[0] - e1[0] * e2[2];
					const float cz = e1[0] * e2[1] - e1[1] * e2[0];
					const float area = 0.5f * std::sqrt( cx * cx + cy * cy + cz * cz );
					if ( area <= 1e-4f )
						continue;
					if ( t.protoId >= 0 ) {
						ProtoEmisAcc & pa = protoAcc[t.protoId];
						pa.sx += double( t.centroid[0] ) * double( area );
						pa.sy += double( t.centroid[1] ) * double( area );
						pa.sz += double( t.centroid[2] ) * double( area );
						pa.area += double( area );
					} else {
						emisTris.push_back( EmisTri{ t.centroid[0], t.centroid[1], t.centroid[2], area } );
					}
				}
				if ( protoGroups && !protoAcc.empty() ) {
					for ( const HlodProtoGroup & pg : *protoGroups ) {
						auto it = protoAcc.find( pg.protoId );
						if ( it == protoAcc.end() || it->second.area <= 1e-3 || pg.instances.empty() )
							continue;
						const ProtoEmisAcc & pa = it->second;
						const HlodProtoInstance & c0 = pg.instances[0];
						const float invSc0 = ( c0.scale > 1e-4f ) ? ( 1.0f / c0.scale ) : 1.0f;
						const float wx0 = float( pa.sx / pa.area ) - c0.pos[0];
						const float wy0 = float( pa.sy / pa.area ) - c0.pos[1];
						const float wz0 = float( pa.sz / pa.area ) - c0.pos[2];
						const float lx = ( c0.rot[0] * wx0 + c0.rot[3] * wy0 + c0.rot[6] * wz0 ) * invSc0;
						const float ly = ( c0.rot[1] * wx0 + c0.rot[4] * wy0 + c0.rot[7] * wz0 ) * invSc0;
						const float lz = ( c0.rot[2] * wx0 + c0.rot[5] * wy0 + c0.rot[8] * wz0 ) * invSc0;
						const float baseArea = float( pa.area ) * invSc0 * invSc0;
						for ( const HlodProtoInstance & inst : pg.instances ) {
							const float sc = ( inst.scale > 1e-4f ) ? inst.scale : 1.0f;
							const float wx = inst.pos[0] + ( inst.rot[0] * lx + inst.rot[1] * ly + inst.rot[2] * lz ) * sc;
							const float wy = inst.pos[1] + ( inst.rot[3] * lx + inst.rot[4] * ly + inst.rot[5] * lz ) * sc;
							const float wz = inst.pos[2] + ( inst.rot[6] * lx + inst.rot[7] * ly + inst.rot[8] * lz ) * sc;
							emisTris.push_back( EmisTri{ wx, wy, wz, baseArea * sc * sc } );
						}
					}
				}
			}

			const float minX = chunkOrigin[0];
			const float maxX = chunkOrigin[0] + float( std::max( 1, dim ) ) * 4096.0f;
			const float minY = chunkOrigin[1];
			const float maxY = chunkOrigin[1] + float( std::max( 1, dim ) ) * 4096.0f;
			const float minDotRadius = isLod32 ? 512.0f : isLod16 ? 192.0f : 64.0f;
			lodhData.lightDots.reserve( chunkLights.size() );
			for ( const HlodBakeLight & L : chunkLights ) {
				if ( !( L.intensity > 0.05f && L.radius >= minDotRadius ) )
					continue;
				if ( L.x < minX || L.x >= maxX || L.y < minY || L.y >= maxY )
					continue;
				LodhLightDot dot{};
				dot.pos[0] = L.x - chunkOrigin[0];
				dot.pos[1] = L.y - chunkOrigin[1];
				dot.pos[2] = L.z - chunkOrigin[2];
				dot.radius = std::max( 32.0f, L.radius );
				dot.rgb[0] = std::uint8_t( qBound( 0, int( std::lround( double( qBound( 0.0f, L.r, 1.0f ) ) * 255.0 ) ), 255 ) );
				dot.rgb[1] = std::uint8_t( qBound( 0, int( std::lround( double( qBound( 0.0f, L.g, 1.0f ) ) * 255.0 ) ), 255 ) );
				dot.rgb[2] = std::uint8_t( qBound( 0, int( std::lround( double( qBound( 0.0f, L.b, 1.0f ) ) * 255.0 ) ), 255 ) );
				std::uint8_t fl = 1u; // bit 0: nightOnly
				if ( L.cone >= -0.5f )
					fl |= 2u;         // bit 1: spotlight
				if ( L.radius >= 700.0f && L.intensity >= 1.5f )
					fl |= 4u;         // bit 2: heroFloodlight
				bool suppressOrb = L.noOrb || ( L.cone >= -0.5f && L.radius >= 1500.0f );
				if ( suppressOrb ) {
					orbFlagOff++;
				} else if ( L.forceOrb ) {
					orbForce++;
				} else if ( hasSceneEmis ) {
					// Dynamic scene-geometry emissive check within 112u (~1.6 m):
					// - No emissive fixture in LOD geometry (< 16 u^2) -> diffuse bounce/fill/caustic/plant glow -> noOrb
					// - Huge emissive panel already visible in HLOD atlas (>= 4500 u^2) -> redundant orb -> noOrb
					constexpr float kFixtureR2 = 112.0f * 112.0f;
					float nearEmisArea = 0.0f;
					for ( const EmisTri & et : emisTris ) {
						const float dx = et.x - L.x;
						const float dy = et.y - L.y;
						const float dz = et.z - L.z;
						if ( dx * dx + dy * dy + dz * dz <= kFixtureR2 )
							nearEmisArea += et.area;
					}
					if ( nearEmisArea < 16.0f ) {
						suppressOrb = true;
						orbNoFix++;
					} else if ( nearEmisArea >= 4500.0f ) {
						suppressOrb = true;
						orbBigPanel++;
					} else {
						orbFix++;
					}
				} else {
					orbFix++;
				}
				if ( suppressOrb )
					fl |= 8u;         // bit 3: noOrb (skip floating billboard orb)
				else
					orbCount++;
				dot.flags = fl;
				dot.intensity = L.intensity;
				lodhData.lightDots.push_back( dot );
			}
			if ( !lodhData.lightDots.empty() )
				lodhData.flags |= kLodhFlagHasLightDots;
			lodhLightDotCount = int( lodhData.lightDots.size() );
		}
		if ( !lodhWrite( btoPath, lodhData, errOut ) )
			return false;
	} else {
		if ( !writeShellNif( btoPath, combined, hdrVer, usrVer, bsVer ? bsVer : 130U,
			nifTexRef( dPath ), nifTexRef( nPath ), emitPbrm ? nifTexRef( rmaosPath ) : nifTexRef( sPath ),
			QString(), QString(), errOut,
			chunkOrigin, float( std::max( 1, dim ) ), pbrmMatRef, &triXespKeys,
			&xespGroupsOut, &xespTrisOut, &xespShapesOut, hasEmis ? nifTexRef( emisPath ) : QString() ) )
			return false;
	}

	const double elapsedS = double( timer.elapsed() ) * 0.001;
	if ( reportOut ) {
		*reportOut = QString( "hlod-chunk-remesh: dim=%1 clusters=%2 cat_clusters(arch=%3 rock=%4 prop=%5) "
			"prop_absorb(ok=%6 bridge=%7) ray_filled_vox=%8 skirt(cap=%9 skip=%10) "
			"vis(occ=%11 avg=%12 %13ms) ao(avg=%14 %15ms) in_tris=%16 shell_tris=%17 qem_tris=%18 verts=%19 "
			"raw_nm=%20 qem_nm=%21 charts=%22 atlas=%23x%24 atlas_fill=%25% texels_hit=%26% "
			"qem_gates(acc=%27 link=%28 bnd=%29 mdeg=%30 err=%31 flip=%32) elapsed=%33s" )
			.arg( dim ).arg( activeClusters ).arg( catClusters[0] ).arg( catClusters[1] ).arg( catClusters[2] )
			.arg( propAbsorbed ).arg( propBridgeSkipped ).arg( totalRayFilledVox )
			.arg( totalSkirtCapped ).arg( totalSkirtOverhangSkipped )
			.arg( visStats.occludedCharts ).arg( double( visStats.avgVis ), 0, 'f', 2 ).arg( visStats.elapsedMs )
			.arg( double( aoAvg ), 0, 'f', 2 ).arg( aoMs )
			.arg( inTris ).arg( totalShellTris ).arg( qemTris ).arg( combined.pos.size() )
			.arg( totalRawNm ).arg( totalQemNm ).arg( chartCount ).arg( atlasW ).arg( atlasH )
			.arg( double( fillPct ), 0, 'f', 1 ).arg( double( hitPct ), 0, 'f', 1 )
			.arg( qemStats.accepted ).arg( qemStats.rejLink ).arg( qemStats.rejBnd )
			.arg( qemStats.rejMergedDeg ).arg( qemStats.rejMaxErr ).arg( qemStats.rejFlip )
			.arg( elapsedS, 0, 'f', 2 );
		*reportOut += QString( " w121(catbudget=%1 facades=%2 bridge_dropped=%3 ground_comps=%4 trilink=%5 pairs=%6 %7ms) eflip(flips=%8 pass1=%9 pass2=%10) w122_charts(raw=%11 merged=%12 super_merges=%13)" )
			.arg( w121CatBudget ? 1 : 0 ).arg( w121Facades ? 1 : 0 ).arg( propBridgeDropped ).arg( groundComps )
			.arg( w121TriLink ? 1 : 0 ).arg( touchPairCount ).arg( triLinkMs )
			.arg( totalEdgeFlips ).arg( totalPass1Tris ).arg( qemTris )
			.arg( visStats.rawCharts ).arg( visStats.mergedCharts ).arg( visStats.superMerges );
		const double w124AvgU = ( w124SnapStats.snapped > 0 )
			? ( w124SnapStats.sumDisp / double( w124SnapStats.snapped ) ) : 0.0;
		*reportOut += QString( " w124_snap(snapped=%1 p1=%2 p2=%3 p3=%4 rej_flip=%5 avg_u=%6 %7ms)" )
			.arg( w124SnapStats.snapped ).arg( w124SnapStats.p1 ).arg( w124SnapStats.p2 ).arg( w124SnapStats.p3 )
			.arg( w124SnapStats.rejFlip ).arg( w124AvgU, 0, 'f', 2 ).arg( w124SnapStats.elapsedMs );
		if ( visStats.qtreeTiles > 0 )
			*reportOut += QString( " w125_qtree(tiles=%1 qfill=%2% upg=%3 obb_saved=%4%)" )
				.arg( visStats.qtreeTiles ).arg( double( visStats.qtreeFillPct ), 0, 'f', 1 )
				.arg( visStats.qtreeUpgrades ).arg( double( visStats.obbSavedPct ), 0, 'f', 1 );
		if ( visStats.xatlasTiles > 0 )
			*reportOut += QString( " w127_xatlas(tiles=%1 charts=%2 sliced=%3 %4ms)" )
				.arg( visStats.xatlasTiles ).arg( visStats.xatlasCharts ).arg( visStats.xatlasSliced ).arg( visStats.xatlasMs );
		*reportOut += QString( " w131_bake(cage=%1 ssaa=8 decal_prio=%2 bidir=%3)" )
			.arg( combined.cageNrm.size() == combined.pos.size() ? 1 : 0 )
			.arg( bakeDecalPrio ).arg( bakeBidir );
		*reportOut += QString( " w133_atlas(res=%1x%2 area=%3M arch=%4 dim=%5) w133_tilecap(clamped=%6) w134_pcqem(raw=%7 p1=%8 ms=%9 threads=%10) w135_xesp(groups=%11 tris=%12 shapes=%13) hero_props=%14 w137_bakeonly(src_tris=%15 hits=%16) w138_ligh(lights=%17 lit_px=%18 emis=%19x%20 %21ms)" )
			.arg( atlasW ).arg( atlasH ).arg( totalWorldArea * 1e-6, 0, 'f', 1 )
			.arg( catClusters[0] ).arg( dim ).arg( visStats.tileCapClamped )
			.arg( totalShellTris ).arg( totalPass1Tris ).arg( pcQemMs ).arg( nClusterWorkers )
			.arg( xespGroupsOut ).arg( xespTrisOut ).arg( xespShapesOut ).arg( heroPropsKept )
			.arg( bakeOnlySrcTris ).arg( bakeOnlyHits )
			.arg( chunkLights.size() ).arg( bakeLitPx ).arg( emisW ).arg( emisH ).arg( bakeLightMs );
		*reportOut += QString( " w139_heroprop_direct(clusters=%1 in_tris=%2 out_tris=%3) w141_pbrm(sidecar=%4 bent_px=%5 avg_ao=%6 %7ms) w142_polish(rays=24 denoise_ms=%8 metal_px=%9) w143_rect_tiles(rect2to1=%10) w145_b(iso_hits=%11 blend_px=%12 water_skip=%13 bc7_bc=%14 upright=%15) w146(skew_clamp=%16 bc7_rmaos=%17 chart_dil=1 bake_front=40)" )
			.arg( directHeroClusters ).arg( directHeroInTris ).arg( directHeroOutTris )
			.arg( sidecarPbrmCount ).arg( bakeBentPx ).arg( double( avgBentAo ), 0, 'f', 2 ).arg( bakeBentMs )
			.arg( bakeDenoiseMs ).arg( bakeMetalPx ).arg( visStats.qtreeRectTiles )
			.arg( bakeIsoHits ).arg( bakeBlendPx ).arg( totalSkirtWaterSkipped ).arg( useBc7BaseColor ? 1 : 0 ).arg( visStats.xatlasUpright )
			.arg( bakeSkewClamped ).arg( emitPbrm ? 1 : 0 );
		*reportOut += QString( " w147_adapt(ctx=%1 world_min=%2M world_med=%3M world_max=%4M chunk=%5M ratio=%6 rung=%7/%8 xa_rect=%9) w148_proto(groups=%10 insts=%11 stamped=%12 stamped_tris=%13 saved_uv_pct=%14%)" )
			.arg( usedWorldCtx ? 1 : 0 )
			.arg( ( worldDensity && worldDensity->valid ) ? worldDensity->worldMinArea * 1e-6 : 0.0, 0, 'f', 1 )
			.arg( ( worldDensity && worldDensity->valid ) ? worldDensity->worldMedArea * 1e-6 : 0.0, 0, 'f', 1 )
			.arg( ( worldDensity && worldDensity->valid ) ? worldDensity->worldMaxArea * 1e-6 : 0.0, 0, 'f', 1 )
			.arg( ( worldDensity && worldDensity->valid ) ? worldDensity->chunkArea * 1e-6 : 0.0, 0, 'f', 1 )
			.arg( normRatio, 0, 'f', 3 )
			.arg( chosenRung ).arg( maxRung )
			.arg( visStats.xatlasRectTiles )
			.arg( protoActiveGroups ).arg( protoTotalInsts ).arg( protoStampedInsts ).arg( protoStampedTris )
			.arg( protoSavedUvPct, 0, 'f', 1 );
		*reportOut += QString( " w149_perf(vk=%1 rt=%2 bc7_vk=%3 bc7_ms=%4 ao_vk=%5 bent_vk=%6 vk_scene_ms=%7 raw_handoff=%8 load_ms=%9 bake_ssaa_ms=%10)" )
			.arg( hlodVkAvailable() ? 1 : 0 )
			.arg( hlodVkHasRt() ? 1 : 0 )
			.arg( usedVkBc7 ? 1 : 0 )
			.arg( bc7TotalMs )
			.arg( usedVkAo ? 1 : 0 )
			.arg( usedVkBent ? 1 : 0 )
			.arg( vkSceneMs )
			.arg( usedRawHandoff ? 1 : 0 )
			.arg( loadMs )
			.arg( bakeSsaaMs );
		*reportOut += QString( " w153(toksvig_px=%1 front_rej=%2) w154(sdf_verts=%3 border_lock=%4) w157(mat_ssaa=%5 sdf_trim=%6) w158_1080p(tri_px_med=%7 sub2px_pct=%8 overdraw_avg=%9 overdraw_p95=%10) w158_vkrt(rays=%11 hits=%12 ms=%13 tex=%14/%15/%16 miss_fb=%17)" )
			.arg( bakeToksvigPx ).arg( bakeFrontRej ).arg( totalSdfVerts ).arg( totalBorderLocked ).arg( bakeMatSsaaPx ).arg( totalSdfTrimmed )
			.arg( double( w158TriPxMed ), 0, 'f', 1 ).arg( double( w158Sub2PxPct ), 0, 'f', 1 )
			.arg( double( w158OverdrawAvg ), 0, 'f', 2 ).arg( double( w158OverdrawP95 ), 0, 'f', 1 )
			.arg( bakeVkRtRays ).arg( bakeVkRtHits ).arg( bakeVkRtMs )
			.arg( hydratedDiffCnt ).arg( hydratedSpecCnt ).arg( materials.size() ).arg( bakeMissFb );
		*reportOut += QString( " w160_pack(skyline=%1 fill=%2% scale=%3 rot=%4 tiles=%5)" )
			.arg( visStats.skylineUsed ? 1 : 0 )
			.arg( double( visStats.skylineFillPct ), 0, 'f', 1 )
			.arg( double( visStats.skylineScale ), 0, 'f', 4 )
			.arg( visStats.skylineRotTiles )
			.arg( visStats.skylineTiles );
		*reportOut += QString( " dropped_cap(arch=%1 rock=%2 prop=%3)" )
			.arg( droppedCap[0] ).arg( droppedCap[1] ).arg( droppedCap[2] );
		if ( emitPbrm )
			*reportOut += QString( " pbrm(rmaos=1 emis=%1 valid=%2) w229_skyvis(avg_sky=%3 v=%4x%5) w234_proto_vlight(lit_verts=%6 ms=%7) w235_terr_lmap(lit_px=%8 ms=%9)" )
				.arg( hasEmis ? 1 : 0 ).arg( pbrmValid ? 1 : 0 )
				.arg( double( avgSkyVis ), 0, 'f', 3 ).arg( skyVisW ).arg( skyVisH )
				.arg( protoLitVerts ).arg( protoVertBakeMs )
				.arg( terrLmapLitPx ).arg( terrLmapMs );
		if ( isLodh )
			*reportOut += QString( " w237_lightdots(count=%1 orbs=%2 force=%3 fix=%4 no_fix=%5 big_panel=%6 flag_off=%7)" )
				.arg( lodhLightDotCount ).arg( orbCount ).arg( orbForce ).arg( orbFix ).arg( orbNoFix ).arg( orbBigPanel ).arg( orbFlagOff );
		if ( isLod16 )
			*reportOut += QString( " w242_lod16(bc5_n=1 vtx_ao_sky=%1 dots=%2)" )
				.arg( lodFarVtxAoSkyCount ).arg( lodhLightDotCount );
		if ( isLod32 )
			*reportOut += QString( " w242_lod32(merged_terr_tris=%1 vtx_ao_sky=%2 dots=%3)" )
				.arg( mergedTerrTris ).arg( lodFarVtxAoSkyCount ).arg( lodhLightDotCount );
		if ( w121Probe ) {
			auto trip = [&]( const quint64 * v ) { return QString( "%1/%2/%3" ).arg( v[0] ).arg( v[1] ).arg( v[2] ); };
			*reportOut += QString( " w121_probe(open=%1 tris(a/r/p)=%2 est25=%3 est50=%4 est100=%5 regions=%6/%7/%8 dev_only(est25=%9 est50=%10 est100=%11 regions=%12/%13/%14) %15ms)" )
				.arg( w121Stats.openEdges ).arg( trip( w121Stats.tris ) )
				.arg( trip( w121Stats.est[0] ) ).arg( trip( w121Stats.est[1] ) ).arg( trip( w121Stats.est[2] ) )
				.arg( w121Stats.regions[0] ).arg( w121Stats.regions[1] ).arg( w121Stats.regions[2] )
				.arg( trip( w121Stats.est[3] ) ).arg( trip( w121Stats.est[4] ) ).arg( trip( w121Stats.est[5] ) )
				.arg( w121Stats.regions[3] ).arg( w121Stats.regions[4] ).arg( w121Stats.regions[5] )
				.arg( w121Stats.ms );
		}
	}
	return true;
}

int hlodRemeshCli( const QStringList & args )
{
	QTextStream out( stdout );
	QTextStream err( stderr );
	HlodRemeshOptions opts;
	QStringList pos;
	auto needVal = [&]( int & idx, const QString & flag, QString & dst ) -> bool {
		if ( idx + 1 >= args.size() ) {
			err << "error: missing value after " << flag << Qt::endl;
			return false;
		}
		dst = args[++idx];
		return true;
	};
	for ( int i = 0; i < args.size(); i++ ) {
		const QString & t = args[i];
		QString sv;
		if ( t == QLatin1String( "--tier" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			bool ok = false;
			const int v = sv.toInt( &ok );
			if ( !ok || ( v != 4 && v != 8 && v != 16 && v != 32 ) ) {
				err << "error: --tier must be 4, 8, 16, or 32, not '" << sv << "'" << Qt::endl;
				return 2;
			}
			opts.tier = v;
		} else if ( t == QLatin1String( "--atlas-out" ) ) {
			if ( !needVal( i, t, opts.atlasBase ) ) return 2;
		} else if ( t == QLatin1String( "--data-root" ) ) {
			if ( !needVal( i, t, opts.dataRoot ) ) return 2;
		} else if ( t == QLatin1String( "--resource" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			opts.resources.append( sv );
		} else if ( t == QLatin1String( "--target-tris" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			bool ok = false;
			const int v = sv.toInt( &ok );
			if ( !ok || v <= 0 ) {
				err << "error: --target-tris must be > 0, not '" << sv << "'" << Qt::endl;
				return 2;
			}
			opts.targetTris = v;
		} else if ( t == QLatin1String( "--atlas-w" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			bool ok = false;
			const int v = sv.toInt( &ok );
			if ( !ok || v < 16 || v > 8192 || ( v % 4 ) != 0 ) {
				err << "error: --atlas-w must be a multiple of 4 in [16, 8192], not '" << sv << "'" << Qt::endl;
				return 2;
			}
			opts.atlasW = v;
		} else if ( t == QLatin1String( "--atlas-h" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			bool ok = false;
			const int v = sv.toInt( &ok );
			if ( !ok || v < 16 || v > 8192 || ( v % 4 ) != 0 ) {
				err << "error: --atlas-h must be a multiple of 4 in [16, 8192], not '" << sv << "'" << Qt::endl;
				return 2;
			}
			opts.atlasH = v;
		} else if ( t == QLatin1String( "--uv-mode" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			if ( sv != QLatin1String( "xatlas" ) && sv != QLatin1String( "cardinal" ) ) {
				err << "error: --uv-mode must be xatlas or cardinal, not '" << sv << "'" << Qt::endl;
				return 2;
			}
			opts.uvMode = sv;
		} else if ( t == QLatin1String( "--voxel-size" ) ) {
			if ( !needVal( i, t, sv ) ) return 2;
			bool ok = false;
			const float v = sv.toFloat( &ok );
			if ( !ok || !std::isfinite( v ) || v <= 0.0f ) {
				err << "error: --voxel-size must be finite > 0, not '" << sv << "'" << Qt::endl;
				return 2;
			}
			opts.voxelSize = v;
		} else if ( t == QLatin1String( "--hlod-pbrm" ) || t == QLatin1String( "--pbrm" ) ) {
			opts.emitPbrm = true;
		} else if ( t.startsWith( QLatin1String( "--" ) ) ) {
			err << "error: unknown flag '" << t << "'" << Qt::endl;
			return 2;
		} else {
			pos.append( t );
		}
	}
	if ( pos.size() < 2 || opts.atlasBase.isEmpty() ) {
		err << "usage: NifSkope -no-gui hlod-remesh <in.nif> <out.nif> --tier 4|8|16|32 --atlas-out <base> "
			<< "[--data-root <dir>] [--resource <ba2>] [--target-tris N] [--atlas-w W] [--atlas-h H] [--voxel-size U]" << Qt::endl;
		return 2;
	}
	opts.inputNif = pos[0];
	opts.outputNif = pos[1];
	QString rep, error;
	if ( !hlodRemeshNif( opts, &rep, &error ) ) {
		err << "error: " << error << Qt::endl;
		return 1;
	}
	out << rep << Qt::endl;
	return 0;
}
