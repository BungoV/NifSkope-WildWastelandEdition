#include "lodmegabuffer.h"
#include "lodofile.h"
#include "lodpagepool.h"
#include "lodvfile.h"

#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <thread>

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

void megaRefTangent( const float n[3], float r[3] )
{
	const float ax = std::fabs( n[0] );
	const float ay = std::fabs( n[1] );
	const float az = std::fabs( n[2] );
	float u[3] = { 0.0f, 0.0f, 0.0f };
	if ( ax <= ay && ax <= az ) u[0] = 1.0f;
	else if ( ay <= az ) u[1] = 1.0f;
	else u[2] = 1.0f;
	const float d = u[0] * n[0] + u[1] * n[1] + u[2] * n[2];
	r[0] = u[0] - d * n[0];
	r[1] = u[1] - d * n[1];
	r[2] = u[2] - d * n[2];
	const float len = std::sqrt( r[0] * r[0] + r[1] * r[1] + r[2] * r[2] );
	if ( len > 1e-6f ) {
		r[0] /= len; r[1] /= len; r[2] /= len;
	} else {
		r[0] = 1.0f; r[1] = 0.0f; r[2] = 0.0f;
	}
}

inline quint64 alignUp8( quint64 v ) { return ( v + 7u ) & ~quint64( 7u ); }

inline quint32 expandBits10( quint32 v )
{
	v &= 0x3FFu;
	v = ( v | ( v << 16 ) ) & 0x030000FFu;
	v = ( v | ( v << 8 ) ) & 0x0300F00Fu;
	v = ( v | ( v << 4 ) ) & 0x030C30C3u;
	v = ( v | ( v << 2 ) ) & 0x09249249u;
	return v;
}

} // namespace

quint32 lodoMorton3D( quint32 x10, quint32 y10, quint32 z10 )
{
	return expandBits10( x10 ) | ( expandBits10( y10 ) << 1 ) | ( expandBits10( z10 ) << 2 );
}

quint16 lodoMegaPackUv( float u )
{
	const float clamped = std::clamp( u, -LODO_MEGA_UV_RANGE, LODO_MEGA_UV_RANGE );
	const float norm = ( clamped + LODO_MEGA_UV_RANGE ) / ( 2.0f * LODO_MEGA_UV_RANGE );
	const int q = int( std::lround( norm * 65535.0f ) );
	return quint16( std::clamp( q, 0, 65535 ) );
}

float lodoMegaUnpackUv( quint16 q )
{
	const float norm = float( q ) / 65535.0f;
	return norm * ( 2.0f * LODO_MEGA_UV_RANGE ) - LODO_MEGA_UV_RANGE;
}

void lodoMegaPackTbn( const float n[3], const float t[3], bool flipHanded,
	quint16 outAxis[2], quint16 & outAngle, quint8 & outSign )
{
	lodoPackOct16( n, outAxis );
	float nu[3];
	lodoUnpackOct16( outAxis, nu );

	float ref[3];
	megaRefTangent( nu, ref );
	const float bRef[3] = {
		nu[1] * ref[2] - nu[2] * ref[1],
		nu[2] * ref[0] - nu[0] * ref[2],
		nu[0] * ref[1] - nu[1] * ref[0]
	};
	const float td = t[0] * nu[0] + t[1] * nu[1] + t[2] * nu[2];
	float tp[3] = { t[0] - td * nu[0], t[1] - td * nu[1], t[2] - td * nu[2] };
	const float tlen = std::sqrt( tp[0] * tp[0] + tp[1] * tp[1] + tp[2] * tp[2] );
	if ( tlen > 1e-6f ) {
		tp[0] /= tlen; tp[1] /= tlen; tp[2] /= tlen;
	} else {
		tp[0] = ref[0]; tp[1] = ref[1]; tp[2] = ref[2];
	}
	const float c = tp[0] * ref[0] + tp[1] * ref[1] + tp[2] * ref[2];
	const float s = tp[0] * bRef[0] + tp[1] * bRef[1] + tp[2] * bRef[2];
	float ang = std::atan2( s, c );
	if ( ang < 0.0f )
		ang += kTwoPi;
	const int q = int( std::lround( ( ang / kTwoPi ) * 65535.0f ) ) & 0xFFFF;
	outAngle = quint16( q );
	outSign = flipHanded ? 1u : 0u;
}

void lodoMegaUnpackTbn( const quint16 inAxis[2], quint16 inAngle, quint8 inSign,
	float outN[3], float outT[3], bool * outFlip )
{
	lodoUnpackOct16( inAxis, outN );
	float ref[3];
	megaRefTangent( outN, ref );
	const float bRef[3] = {
		outN[1] * ref[2] - outN[2] * ref[1],
		outN[2] * ref[0] - outN[0] * ref[2],
		outN[0] * ref[1] - outN[1] * ref[0]
	};
	const float ang = ( float( inAngle ) / 65535.0f ) * kTwoPi;
	const float c = std::cos( ang );
	const float s = std::sin( ang );
	outT[0] = ref[0] * c + bRef[0] * s;
	outT[1] = ref[1] * c + bRef[1] * s;
	outT[2] = ref[2] * c + bRef[2] * s;
	if ( outFlip )
		*outFlip = ( inSign != 0 );
}

bool lodoMegabufferBuild( const LodoLibrary & lib, QByteArray & blobOut,
	LodoMegabufferStats * statsOut, QString * errorOut, bool compressPages )
{
	blobOut.clear();
	const quint32 nClusters = quint32( lib.clusters.size() );
	const quint32 nVerts = quint32( lib.vertices.size() );
	if ( nClusters == 0 || nVerts == 0 ) {
		if ( errorOut )
			*errorOut = QStringLiteral( "lodoMegabufferBuild: empty cluster or vertex table" );
		return false;
	}
	if ( lib.clusterLods.size() != lib.clusters.size() ) {
		if ( errorOut )
			*errorOut = QStringLiteral( "lodoMegabufferBuild: clusterLods size mismatch" );
		return false;
	}

	// 1. Compute 3D Morton (Z-order) spatial ordering per LOD level for 64 KiB page locality
	float bMin[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
	float bMax[3] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
	for ( quint32 ci = 0; ci < nClusters; ci++ ) {
		const LodoClusterLod & cl = lib.clusterLods[ci];
		for ( int k = 0; k < 3; k++ ) {
			bMin[k] = std::min( bMin[k], cl.centre[k] );
			bMax[k] = std::max( bMax[k], cl.centre[k] );
		}
	}
	float invSpan[3];
	for ( int k = 0; k < 3; k++ )
		invSpan[k] = ( bMax[k] - bMin[k] > 1e-4f ) ? ( 1023.0f / ( bMax[k] - bMin[k] ) ) : 0.0f;

	std::vector<quint32> order( nClusters );
	std::iota( order.begin(), order.end(), 0u );
	std::vector<quint64> mortonKey( nClusters );
	for ( quint32 ci = 0; ci < nClusters; ci++ ) {
		const LodoClusterLod & cl = lib.clusterLods[ci];
		const quint32 mx = quint32( std::clamp( int( ( cl.centre[0] - bMin[0] ) * invSpan[0] ), 0, 1023 ) );
		const quint32 my = quint32( std::clamp( int( ( cl.centre[1] - bMin[1] ) * invSpan[1] ), 0, 1023 ) );
		const quint32 mz = quint32( std::clamp( int( ( cl.centre[2] - bMin[2] ) * invSpan[2] ), 0, 1023 ) );
		mortonKey[ci] = ( quint64( cl.level ) << 32 ) | quint64( lodoMorton3D( mx, my, mz ) );
	}
	std::stable_sort( order.begin(), order.end(), [&]( quint32 a, quint32 b ) {
		return mortonKey[a] < mortonKey[b];
	} );

	// 2. Assign Morton-ordered clusters deterministically to 64 KiB streaming pages
	std::vector<LodClusterPageInput> pageInputs( nClusters );
	for ( quint32 oi = 0; oi < nClusters; oi++ ) {
		const quint32 ci = order[oi];
		const LodoCluster & c = lib.clusters[ci];
		const LodoClusterLod & cl = lib.clusterLods[ci];
		const quint32 vBytes = quint32( c.vertexCount ) * LODO_MEGA_VERTEX_STRIDE;
		const quint32 iBytes = quint32( c.triangleCount ) * 3u * sizeof( quint16 );
		pageInputs[oi].clusterBytes = vBytes + iBytes;
		pageInputs[oi].parentCluster = cl.parentFirst;
	}
	const LodClusterPageAssignment paOrd = lodAssignClusterPages( pageInputs, int( LODO_MEGA_PAGE_BYTES ) );
	const quint32 pageCount = quint32( std::max( 1, paOrd.pageCount ) );

	// Map page assignment back to original cluster indices
	std::vector<quint32> clusterSelfPage( nClusters, 0u );
	std::vector<quint32> clusterChildPage( nClusters, 0xFFFFFFFFu );
	for ( quint32 oi = 0; oi < nClusters; oi++ ) {
		const quint32 ci = order[oi];
		clusterSelfPage[ci] = std::min( paOrd.selfPageId[oi], pageCount - 1u );
		clusterChildPage[ci] = paOrd.childPageId[oi];
	}

	// 3. Convert every library vertex into a 36-byte quantized LodoMegaVertex
	std::vector<LodoMegaVertex> rawMegaVerts( nVerts );
	std::memset( rawMegaVerts.data(), 0, size_t( nVerts ) * sizeof( LodoMegaVertex ) );
	const bool haveColours = ( lib.colours.size() == lib.vertices.size() );

	std::vector<quint16> vertMesh( nVerts, 0 );
	std::vector<quint8> vertMatFlags( nVerts, 0 );
	for ( quint32 ci = 0; ci < nClusters; ci++ ) {
		const LodoCluster & c = lib.clusters[ci];
		quint8 mf = 0;
		if ( c.materialId < lib.materials.size() ) {
			const LodoMaterial & mat = lib.materials[c.materialId];
			mf = mat.flags;
			if ( mat.alphaThreshold != 0 )
				mf |= 0x08u;
		}
		const quint32 vEnd = std::min( nVerts, c.vertexBase + quint32( c.vertexCount ) );
		for ( quint32 vi = c.vertexBase; vi < vEnd; vi++ ) {
			vertMesh[vi] = c.meshId;
			vertMatFlags[vi] = mf;
		}
	}

	for ( quint32 vi = 0; vi < nVerts; vi++ ) {
		const LodoVertex & sv = lib.vertices[vi];
		LodoMegaVertex & dv = rawMegaVerts[vi];
		dv.pos[0] = sv.pos[0];
		dv.pos[1] = sv.pos[1];
		dv.pos[2] = sv.pos[2];

		const quint32 packedN = quint32( sv.nrm[0] ) | ( quint32( sv.nrm[1] ) << 8 ) | ( quint32( sv.nrm[2] ) << 16 );
		float n[3], t[3];
		bool flip = false;
		lodoUnpackOct12( packedN, n );
		lodoUnpackTangent( n, sv.tangent, t, &flip );
		lodoMegaPackTbn( n, t, flip, dv.tbnAxis, dv.tbnAngle, dv.tbnSign );

		float u0 = 0.0f, v0 = 0.0f;
		const quint16 mid = vertMesh[vi];
		if ( mid < lib.meshes.size() ) {
			const LodoMesh & m = lib.meshes[mid];
			u0 = lodoDequantU16( sv.uv[0], m.uvMin[0], m.uvExtent[0] );
			v0 = lodoDequantU16( sv.uv[1], m.uvMin[1], m.uvExtent[1] );
		}
		dv.uv0[0] = lodoMegaPackUv( u0 );
		dv.uv0[1] = lodoMegaPackUv( v0 );
		dv.uv1[0] = dv.uv0[0];
		dv.uv1[1] = dv.uv0[1];

		const quint32 rgba = haveColours ? lib.colours[vi] : LODO_COLOUR_NONE;
		dv.color[0] = quint8( rgba & 0xFFu );
		dv.color[1] = quint8( ( rgba >> 8 ) & 0xFFu );
		dv.color[2] = quint8( ( rgba >> 16 ) & 0xFFu );
		dv.color[3] = quint8( ( rgba >> 24 ) & 0xFFu );

		dv.sway = sv.sway;
		dv.selfAO = sv.selfAO;
		dv.matFlags = vertMatFlags[vi];
		dv.reserved = 0;
	}

	// 4. Pack per-page contiguous vertex + index streams (Morton page order)
	std::vector<std::vector<LodoMegaVertex>> pageVerts( pageCount );
	std::vector<std::vector<quint16>> pageIndices( pageCount );
	std::vector<LodoMegaPageDesc> pages( pageCount );
	std::memset( pages.data(), 0, size_t( pageCount ) * sizeof( LodoMegaPageDesc ) );
	for ( quint32 p = 0; p < pageCount; p++ ) {
		pages[p].pageId = p;
		pages[p].clusterFirst = 0xFFFFFFFFu;
	}
	std::vector<LodoMegaClusterPage> clusterPages( nClusters );

	for ( quint32 oi = 0; oi < nClusters; oi++ ) {
		const quint32 ci = order[oi];
		const LodoCluster & c = lib.clusters[ci];
		const LodoClusterLod & cl = lib.clusterLods[ci];
		const quint32 pid = clusterSelfPage[ci];
		LodoMegaPageDesc & pd = pages[pid];

		const quint32 pvBase = quint32( pageVerts[pid].size() );
		const quint32 piBase = quint32( pageIndices[pid].size() );

		const quint32 vEnd = std::min( nVerts, c.vertexBase + quint32( c.vertexCount ) );
		for ( quint32 vi = c.vertexBase; vi < vEnd; vi++ )
			pageVerts[pid].push_back( rawMegaVerts[vi] );

		const size_t srcOff = size_t( ci ) * LODO_LOCAL_INDEX_BYTES;
		for ( int t = 0; t < int( c.triangleCount ); t++ ) {
			if ( srcOff + size_t( t ) * 3u + 2u < lib.localIndices.size() ) {
				pageIndices[pid].push_back( quint16( lib.localIndices[srcOff + size_t( t ) * 3u + 0u] ) );
				pageIndices[pid].push_back( quint16( lib.localIndices[srcOff + size_t( t ) * 3u + 1u] ) );
				pageIndices[pid].push_back( quint16( lib.localIndices[srcOff + size_t( t ) * 3u + 2u] ) );
			}
		}
		if ( ( pageIndices[pid].size() & 1u ) != 0u )
			pageIndices[pid].push_back( 0u );

		if ( pd.clusterFirst == 0xFFFFFFFFu )
			pd.clusterFirst = ci;
		pd.clusterCount++;
		if ( cl.parentFirst == LODO_NO_PARENT )
			pd.flags |= LODO_MEGA_PAGE_ROOT_PINNED;
		if ( c.meshId < lib.meshes.size() && pd.clusterCount == 1 ) {
			const LodoMesh & m = lib.meshes[c.meshId];
			for ( int k = 0; k < 3; k++ ) {
				pd.pageOrigin[k] = m.aabbMin[k];
				pd.pageExtent[k] = std::max( m.aabbExtent[k], 1e-4f );
			}
		}

		clusterPages[ci].selfPageId = pid;
		clusterPages[ci].childPageId = clusterChildPage[ci];
		clusterPages[ci].pageVertexBase = pvBase;
		clusterPages[ci].pageIndexBase = piBase;
	}

	// Flatten or Zstd-compress each 64 KiB page independently
	quint32 rootPinned = 0;
	quint32 totalVerts = 0;
	quint32 totalIndices = 0;
	quint64 uncompressedPayloadBytes = 0;

	QByteArray compressedStream;
	std::vector<LodoMegaVertex> flatVerts;
	std::vector<quint16> flatIndices;

	if ( compressPages ) {
		// Precompute deterministic page vertex/index slices
		std::vector<QByteArray> compPages( pageCount );
		std::atomic<quint32> nextPage{ 0u };
		std::atomic<bool> hadErr{ false };
		QString firstErr;
		for ( quint32 p = 0; p < pageCount; p++ ) {
			LodoMegaPageDesc & pd = pages[p];
			if ( pd.clusterFirst == 0xFFFFFFFFu ) pd.clusterFirst = 0;
			pd.vertexFirst = totalVerts;
			pd.vertexCount = quint32( pageVerts[p].size() );
			pd.indexFirst = totalIndices;
			pd.indexCount = quint32( pageIndices[p].size() );
			totalVerts += pd.vertexCount;
			totalIndices += pd.indexCount;
			if ( pd.flags & LODO_MEGA_PAGE_ROOT_PINNED ) rootPinned++;
			uncompressedPayloadBytes += size_t( pd.vertexCount ) * sizeof( LodoMegaVertex )
				+ size_t( pd.indexCount ) * sizeof( quint16 );
		}

		const unsigned hw = std::max( 1u, std::thread::hardware_concurrency() );
		const unsigned nThreads = std::min<unsigned>( hw, std::max<unsigned>( 1u, pageCount ) );
		auto worker = [&]() {
			ZSTD_CCtx * cctx = ZSTD_createCCtx();
			std::vector<char> rawPage;
			for ( ;; ) {
				const quint32 p = nextPage.fetch_add( 1u, std::memory_order_relaxed );
				if ( p >= pageCount || hadErr.load( std::memory_order_relaxed ) )
					break;
				const size_t vBytes = size_t( pageVerts[p].size() ) * sizeof( LodoMegaVertex );
				const size_t iBytes = size_t( pageIndices[p].size() ) * sizeof( quint16 );
				const size_t rawBytes = vBytes + iBytes;
				rawPage.resize( rawBytes );
				if ( vBytes > 0 ) std::memcpy( rawPage.data(), pageVerts[p].data(), vBytes );
				if ( iBytes > 0 ) std::memcpy( rawPage.data() + vBytes, pageIndices[p].data(), iBytes );

				const size_t maxDst = ZSTD_compressBound( rawBytes );
				QByteArray compBuf( qsizetype( maxDst ), Qt::Uninitialized );
				const size_t csz = cctx
					? ZSTD_compressCCtx( cctx, compBuf.data(), maxDst, rawPage.data(), rawBytes, 3 )
					: ZSTD_compress( compBuf.data(), maxDst, rawPage.data(), rawBytes, 3 );
				if ( ZSTD_isError( csz ) ) {
					hadErr.store( true, std::memory_order_relaxed );
					break;
				}
				compBuf.resize( qsizetype( csz ) );
				compPages[p] = std::move( compBuf );
			}
			if ( cctx ) ZSTD_freeCCtx( cctx );
		};

		if ( nThreads <= 1u ) {
			worker();
		} else {
			std::vector<std::thread> threads;
			threads.reserve( nThreads );
			for ( unsigned t = 0; t < nThreads; t++ )
				threads.emplace_back( worker );
			for ( std::thread & th : threads )
				th.join();
		}
		if ( hadErr.load() ) {
			if ( errorOut ) *errorOut = QStringLiteral( "ZSTD_compressCCtx failed during parallel page compression" );
			return false;
		}
		qsizetype totalComp = 0;
		for ( quint32 p = 0; p < pageCount; p++ )
			totalComp += compPages[p].size();
		compressedStream.reserve( totalComp );
		for ( quint32 p = 0; p < pageCount; p++ ) {
			pages[p].byteOffset = quint32( compressedStream.size() );
			pages[p].byteSize = quint32( compPages[p].size() );
			compressedStream.append( compPages[p] );
		}
	} else {
		flatVerts.reserve( nVerts );
		flatIndices.reserve( size_t( nClusters ) * 36u );
		quint32 runningByteOff = 0;
		for ( quint32 p = 0; p < pageCount; p++ ) {
			LodoMegaPageDesc & pd = pages[p];
			if ( pd.clusterFirst == 0xFFFFFFFFu ) pd.clusterFirst = 0;
			pd.vertexFirst = totalVerts;
			pd.vertexCount = quint32( pageVerts[p].size() );
			pd.indexFirst = totalIndices;
			pd.indexCount = quint32( pageIndices[p].size() );
			flatVerts.insert( flatVerts.end(), pageVerts[p].begin(), pageVerts[p].end() );
			flatIndices.insert( flatIndices.end(), pageIndices[p].begin(), pageIndices[p].end() );
			totalVerts += pd.vertexCount;
			totalIndices += pd.indexCount;
			pd.byteOffset = runningByteOff;
			pd.byteSize = pd.vertexCount * LODO_MEGA_VERTEX_STRIDE + pd.indexCount * sizeof( quint16 );
			runningByteOff += pd.byteSize;
			uncompressedPayloadBytes += pd.byteSize;
			if ( pd.flags & LODO_MEGA_PAGE_ROOT_PINNED ) rootPinned++;
		}
	}

	const quint64 szHeader = alignUp8( sizeof( LodoMegaHeader ) );
	const quint64 szPages = alignUp8( quint64( pages.size() ) * sizeof( LodoMegaPageDesc ) );
	const quint64 szCpages = alignUp8( quint64( clusterPages.size() ) * sizeof( LodoMegaClusterPage ) );
	const quint64 szVerts = compressPages ? alignUp8( quint64( compressedStream.size() ) )
		: alignUp8( quint64( flatVerts.size() ) * sizeof( LodoMegaVertex ) );
	const quint64 szIdx = compressPages ? 0u : alignUp8( quint64( flatIndices.size() ) * sizeof( quint16 ) );
	const quint64 totalBytes = szHeader + szPages + szCpages + szVerts + szIdx;

	blobOut.fill( '\0', qsizetype( totalBytes ) );
	char * dst = blobOut.data();

	LodoMegaHeader hdr{};
	hdr.magic = LODO_MEGA_MAGIC;
	hdr.version = LODO_MEGA_VERSION;
	hdr.vertexStride = LODO_MEGA_VERTEX_STRIDE;
	hdr.pageSizeBytes = LODO_MEGA_PAGE_BYTES;
	hdr.pageCount = pageCount;
	hdr.clusterCount = nClusters;
	hdr.vertexCount = totalVerts;
	hdr.indexCount = totalIndices;
	hdr.offPageDescs = szHeader;
	hdr.offClusterPages = szHeader + szPages;
	hdr.offMegaVertices = szHeader + szPages + szCpages;
	hdr.offMegaIndices = compressPages ? totalBytes : ( szHeader + szPages + szCpages + szVerts );
	hdr.payloadCrc32 = 0;
	hdr.flags = LODO_MEGA_FLAG_MORTON | ( compressPages ? LODO_MEGA_FLAG_ZSTD_PAGES : 0u );

	std::memcpy( dst + hdr.offPageDescs, pages.data(), size_t( pages.size() ) * sizeof( LodoMegaPageDesc ) );
	std::memcpy( dst + hdr.offClusterPages, clusterPages.data(), size_t( clusterPages.size() ) * sizeof( LodoMegaClusterPage ) );
	if ( compressPages ) {
		if ( !compressedStream.isEmpty() )
			std::memcpy( dst + hdr.offMegaVertices, compressedStream.constData(), size_t( compressedStream.size() ) );
	} else {
		if ( !flatVerts.empty() )
			std::memcpy( dst + hdr.offMegaVertices, flatVerts.data(), size_t( flatVerts.size() ) * sizeof( LodoMegaVertex ) );
		if ( !flatIndices.empty() )
			std::memcpy( dst + hdr.offMegaIndices, flatIndices.data(), size_t( flatIndices.size() ) * sizeof( quint16 ) );
	}

	hdr.payloadCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( dst + szHeader ), size_t( totalBytes - szHeader ) );
	std::memcpy( dst, &hdr, sizeof( LodoMegaHeader ) );

	if ( statsOut ) {
		statsOut->pageCount = pageCount;
		statsOut->rootPinnedPages = rootPinned;
		statsOut->clusterCount = nClusters;
		statsOut->vertexCount = totalVerts;
		statsOut->indexCount = totalIndices;
		statsOut->uncompressedBytes = szHeader + szPages + szCpages + uncompressedPayloadBytes;
		statsOut->totalBytes = totalBytes;
		statsOut->mortonSorted = true;
		statsOut->zstdCompressed = compressPages;
	}
	return true;
}

bool lodoMegabufferDecompressPage( const QByteArray & blob, quint32 pageId,
	std::vector<LodoMegaVertex> & outVerts, std::vector<quint16> & outIndices,
	QString * errorOut )
{
	auto fail = [&]( const QString & msg ) {
		if ( errorOut ) *errorOut = msg;
		return false;
	};
	if ( quint64( blob.size() ) < sizeof( LodoMegaHeader ) )
		return fail( QStringLiteral( "megabuffer truncated" ) );
	LodoMegaHeader hdr{};
	std::memcpy( &hdr, blob.constData(), sizeof( LodoMegaHeader ) );
	if ( hdr.magic != LODO_MEGA_MAGIC || pageId >= hdr.pageCount )
		return fail( QStringLiteral( "invalid megabuffer or pageId out of range" ) );

	if ( hdr.offPageDescs + quint64( hdr.pageCount ) * sizeof( LodoMegaPageDesc ) > quint64( blob.size() ) )
		return fail( QStringLiteral( "megabuffer page descriptor table out of bounds" ) );
	const auto * pages = reinterpret_cast<const LodoMegaPageDesc *>( blob.constData() + hdr.offPageDescs );
	const LodoMegaPageDesc & pd = pages[pageId];
	outVerts.resize( pd.vertexCount );
	outIndices.resize( pd.indexCount );

	if ( hdr.flags & LODO_MEGA_FLAG_ZSTD_PAGES ) {
		const quint64 srcOff = hdr.offMegaVertices + quint64( pd.byteOffset );
		if ( srcOff + quint64( pd.byteSize ) > quint64( blob.size() ) )
			return fail( QStringLiteral( "compressed page out of bounds" ) );
		const size_t vBytes = size_t( pd.vertexCount ) * sizeof( LodoMegaVertex );
		const size_t iBytes = size_t( pd.indexCount ) * sizeof( quint16 );
		const size_t wantBytes = vBytes + iBytes;
		QByteArray raw( qsizetype( wantBytes ), Qt::Uninitialized );
		const size_t dsz = ZSTD_decompress( raw.data(), wantBytes, blob.constData() + srcOff, size_t( pd.byteSize ) );
		if ( ZSTD_isError( dsz ) || dsz != wantBytes )
			return fail( QString( "ZSTD_decompress failed on page %1" ).arg( pageId ) );
		if ( vBytes > 0 ) std::memcpy( outVerts.data(), raw.constData(), vBytes );
		if ( iBytes > 0 ) std::memcpy( outIndices.data(), raw.constData() + vBytes, iBytes );
	} else {
		const quint64 vOff = hdr.offMegaVertices + quint64( pd.vertexFirst ) * sizeof( LodoMegaVertex );
		const quint64 vBytes = quint64( pd.vertexCount ) * sizeof( LodoMegaVertex );
		const quint64 iOff = hdr.offMegaIndices + quint64( pd.indexFirst ) * sizeof( quint16 );
		const quint64 iBytes = quint64( pd.indexCount ) * sizeof( quint16 );
		if ( vOff + vBytes > quint64( blob.size() ) || iOff + iBytes > quint64( blob.size() ) )
			return fail( QStringLiteral( "uncompressed megabuffer page out of bounds" ) );
		if ( pd.vertexCount > 0 )
			std::memcpy( outVerts.data(), blob.constData() + vOff, size_t( vBytes ) );
		if ( pd.indexCount > 0 )
			std::memcpy( outIndices.data(), blob.constData() + iOff, size_t( iBytes ) );
	}
	return true;
}

bool lodoMegabufferValidate( const QByteArray & blob, quint32 expectedClusters, quint32 expectedVertices,
	LodoMegabufferStats * statsOut, QString * errorOut )
{
	auto fail = [&]( const QString & msg ) {
		if ( errorOut ) *errorOut = msg;
		return false;
	};
	if ( quint64( blob.size() ) < sizeof( LodoMegaHeader ) )
		return fail( QStringLiteral( "megabuffer truncated before header" ) );

	LodoMegaHeader hdr{};
	std::memcpy( &hdr, blob.constData(), sizeof( LodoMegaHeader ) );
	if ( hdr.magic != LODO_MEGA_MAGIC )
		return fail( QStringLiteral( "megabuffer bad magic" ) );
	if ( hdr.version != LODO_MEGA_VERSION )
		return fail( QString( "megabuffer unsupported version %1" ).arg( hdr.version ) );
	if ( hdr.vertexStride != LODO_MEGA_VERTEX_STRIDE )
		return fail( QString( "megabuffer bad vertexStride %1 (expected 36)" ).arg( hdr.vertexStride ) );
	if ( hdr.pageSizeBytes != LODO_MEGA_PAGE_BYTES )
		return fail( QString( "megabuffer bad pageSizeBytes %1 (expected 65536)" ).arg( hdr.pageSizeBytes ) );
	if ( hdr.flags & ~( LODO_MEGA_FLAG_MORTON | LODO_MEGA_FLAG_ZSTD_PAGES ) )
		return fail( QStringLiteral( "megabuffer unknown header flags" ) );
	if ( hdr.clusterCount != expectedClusters )
		return fail( QString( "megabuffer clusterCount %1 != library %2" ).arg( hdr.clusterCount ).arg( expectedClusters ) );
	if ( hdr.vertexCount < expectedVertices )
		return fail( QString( "megabuffer vertexCount %1 < library %2" ).arg( hdr.vertexCount ).arg( expectedVertices ) );

	const quint64 total = quint64( blob.size() );
	const quint64 szHeader = alignUp8( sizeof( LodoMegaHeader ) );
	auto checkRange = [&]( quint64 off, quint64 len, const char * name ) -> bool {
		if ( off < szHeader || off > total || len > total - off )
			return fail( QString( "megabuffer %1 out of bounds" ).arg( QLatin1String( name ) ) );
		return true;
	};
	if ( !checkRange( hdr.offPageDescs, quint64( hdr.pageCount ) * sizeof( LodoMegaPageDesc ), "pageDescs" ) ) return false;
	if ( !checkRange( hdr.offClusterPages, quint64( hdr.clusterCount ) * sizeof( LodoMegaClusterPage ), "clusterPages" ) ) return false;
	if ( !( hdr.flags & LODO_MEGA_FLAG_ZSTD_PAGES ) ) {
		if ( !checkRange( hdr.offMegaVertices, quint64( hdr.vertexCount ) * sizeof( LodoMegaVertex ), "megaVertices" ) ) return false;
		if ( !checkRange( hdr.offMegaIndices, quint64( hdr.indexCount ) * sizeof( quint16 ), "megaIndices" ) ) return false;
	} else {
		if ( hdr.offMegaVertices < szHeader || hdr.offMegaVertices > total )
			return fail( QStringLiteral( "megabuffer compressed stream offset out of bounds" ) );
	}

	const quint32 gotCrc = lodvCrc32( reinterpret_cast<const quint8 *>( blob.constData() + szHeader ), size_t( total - szHeader ) );
	if ( gotCrc != hdr.payloadCrc32 )
		return fail( QString( "megabuffer payload CRC32 mismatch (stored 0x%1, computed 0x%2)" )
			.arg( hdr.payloadCrc32, 8, 16, QChar( '0' ) ).arg( gotCrc, 8, 16, QChar( '0' ) ) );

	// Verify page 0 decompresses cleanly when Zstd is active
	if ( ( hdr.flags & LODO_MEGA_FLAG_ZSTD_PAGES ) && hdr.pageCount > 0 ) {
		std::vector<LodoMegaVertex> pv;
		std::vector<quint16> pi;
		QString derr;
		if ( !lodoMegabufferDecompressPage( blob, 0u, pv, pi, &derr ) )
			return fail( QString( "megabuffer page 0 Zstd verify failed: %1" ).arg( derr ) );
	}

	if ( statsOut ) {
		quint32 rootPinned = 0;
		const auto * pages = reinterpret_cast<const LodoMegaPageDesc *>( blob.constData() + hdr.offPageDescs );
		for ( quint32 p = 0; p < hdr.pageCount; p++ )
			if ( pages[p].flags & LODO_MEGA_PAGE_ROOT_PINNED )
				rootPinned++;
		statsOut->pageCount = hdr.pageCount;
		statsOut->rootPinnedPages = rootPinned;
		statsOut->clusterCount = hdr.clusterCount;
		statsOut->vertexCount = hdr.vertexCount;
		statsOut->indexCount = hdr.indexCount;
		statsOut->totalBytes = total;
		statsOut->mortonSorted = ( hdr.flags & LODO_MEGA_FLAG_MORTON ) != 0;
		statsOut->zstdCompressed = ( hdr.flags & LODO_MEGA_FLAG_ZSTD_PAGES ) != 0;
	}
	return true;
}

int lodMegabufferRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	check( sizeof( LodoMegaVertex ) == 36, "LodoMegaVertex == 36 bytes" );
	check( lodoMorton3D( 0, 0, 0 ) == 0u && lodoMorton3D( 1, 0, 0 ) == 1u && lodoMorton3D( 0, 1, 0 ) == 2u && lodoMorton3D( 0, 0, 1 ) == 4u,
		"lodoMorton3D 3D bit interleaving exact" );

	// 1. 6-byte axis-angle TBN round-trip accuracy
	{
		const float n[3] = { 0.36f, 0.48f, 0.80f };
		const float t[3] = { -0.80f, 0.60f, 0.0f };
		quint16 ax[2] = { 0, 0 }, ang = 0;
		quint8 sgn = 0;
		lodoMegaPackTbn( n, t, true, ax, ang, sgn );
		float rn[3], rt[3];
		bool rflip = false;
		lodoMegaUnpackTbn( ax, ang, sgn, rn, rt, &rflip );
		const float ndot = n[0] * rn[0] + n[1] * rn[1] + n[2] * rn[2];
		const float tdot = t[0] * rt[0] + t[1] * rt[1] + t[2] * rt[2];
		check( ndot > 0.9999f && tdot > 0.9999f && rflip, "6-byte axis-angle TBN round-trip (>0.9999 dot, handedness preserved)" );
	}

	// 2. +-32 UV quantization round-trip
	{
		const float testUvs[] = { -32.0f, -12.345f, 0.0f, 0.5f, 17.25f, 32.0f };
		float maxErr = 0.0f;
		for ( float u : testUvs )
			maxErr = std::max( maxErr, std::fabs( lodoMegaUnpackUv( lodoMegaPackUv( u ) ) - u ) );
		check( maxErr < 0.001f, "+/-32 unorm16 UV round-trip error < 0.001" );
	}

	// 3. Synthetic LodoLibrary -> Morton + Zstd build -> validate -> page decompress -> CRC tamper refusal
	{
		LodoLibrary lib;
		lib.worldspaceEdid = QStringLiteral( "TestWorld" );
		lib.flags = LODO_FLAG_VERTEX_V1 | LODO_FLAG_LADDER;
		lib.addString( QString() );

		LodoMaterial mat{};
		mat.layer = 0;
		mat.family = LODO_FAMILY_PBR;
		mat.flags = LODO_MAT_TWO_SIDED;
		mat.lodmStringOffset = lib.addString( QStringLiteral( "test.lodm" ) );
		lib.materials.push_back( mat );

		LodoMesh mesh{};
		mesh.aabbExtent[0] = mesh.aabbExtent[1] = mesh.aabbExtent[2] = 512.0f;
		mesh.uvExtent[0] = mesh.uvExtent[1] = 4.0f;
		mesh.clusterFirst = 0;
		mesh.clusterCount = 2;
		mesh.clusterCountL0 = 1;
		mesh.levelCount = 2;
		mesh.modelStringOffset = lib.addString( QStringLiteral( "meshes/test_lod.nif" ) );
		lib.meshes.push_back( mesh );

		for ( int ci = 0; ci < 2; ci++ ) {
			LodoCluster c{};
			c.vertexBase = quint32( ci * 3 );
			c.vertexCount = 3;
			c.triangleCount = 1;
			c.materialId = 0;
			c.meshId = 0;
			lib.clusters.push_back( c );

			LodoClusterLod cl{};
			cl.centre[0] = float( ci ) * 100.0f;
			cl.radius = 64.0f;
			cl.geometricError = ( ci == 0 ) ? 0.0f : 4.0f;
			cl.parentError = ( ci == 0 ) ? 4.0f : LODO_ERROR_ROOT;
			cl.parentFirst = ( ci == 0 ) ? 1u : LODO_NO_PARENT;
			cl.parentCount = ( ci == 0 ) ? 1 : 0;
			cl.level = quint8( ci );
			cl.coneCos = 0.9f;
			cl.sourceTriangles = 1;
			lib.clusterLods.push_back( cl );

			const size_t baseIdx = lib.localIndices.size();
			lib.localIndices.resize( baseIdx + LODO_LOCAL_INDEX_BYTES, LODO_LOCAL_INDEX_NONE );
			lib.localIndices[baseIdx + 0] = 0;
			lib.localIndices[baseIdx + 1] = 1;
			lib.localIndices[baseIdx + 2] = 2;
		}
		lib.vertices.resize( 6 );
		for ( int vi = 0; vi < 6; vi++ ) {
			lib.vertices[size_t( vi )].pos[0] = quint16( vi * 10000 );
			lib.vertices[size_t( vi )].uv[0] = quint16( vi * 8000 );
			lib.vertices[size_t( vi )].selfAO = 255;
		}

		QByteArray blob;
		LodoMegabufferStats st{};
		QString err;
		const bool okBuild = lodoMegabufferBuild( lib, blob, &st, &err, true );
		check( okBuild && st.mortonSorted && st.zstdCompressed && st.pageCount >= 1 && st.rootPinnedPages >= 1,
			"lodoMegabufferBuild (Morton + Zstd) succeeds with root-pinned 64 KiB page" );

		LodoMegabufferStats vst{};
		const bool okVal = lodoMegabufferValidate( blob, 2, 6, &vst, &err );
		check( okVal && vst.zstdCompressed && vst.totalBytes == st.totalBytes, "lodoMegabufferValidate Zstd round-trip PASS" );

		std::vector<LodoMegaVertex> pv;
		std::vector<quint16> pi;
		const bool okDecomp = lodoMegabufferDecompressPage( blob, 0u, pv, pi, &err );
		check( okDecomp && pv.size() == 6 && pi.size() == 8 && pv[5].pos[0] == 50000u,
			"lodoMegabufferDecompressPage bit-exact Zstd page decompression" );

		QByteArray tampered = blob;
		tampered[tampered.size() - 1] = char( tampered[tampered.size() - 1] ^ 0x5Au );
		const bool okTamper = lodoMegabufferValidate( tampered, 2, 6, nullptr, &err );
		check( !okTamper, "lodoMegabufferValidate refuses CRC32-tampered Zstd payload" );
	}

	return fails;
}
