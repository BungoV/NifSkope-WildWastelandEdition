#include "lodmegabuffer.h"
#include "lodofile.h"
#include "lodpagepool.h"
#include "lodvfile.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

void megaRefTangent( const float n[3], float r[3] )
{
	// Deterministic orthonormal reference axis from normal alone (matches lodoPackTangent convention)
	const float ax = std::fabs( n[0] );
	const float ay = std::fabs( n[1] );
	const float az = std::fabs( n[2] );
	float u[3] = { 0.0f, 0.0f, 0.0f };
	if ( ax <= ay && ax <= az ) u[0] = 1.0f;
	else if ( ay <= az ) u[1] = 1.0f;
	else u[2] = 1.0f;
	// r = normalize(u - dot(u, n) * n)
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

} // namespace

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
	// bitangent reference = cross(nu, ref)
	const float bRef[3] = {
		nu[1] * ref[2] - nu[2] * ref[1],
		nu[2] * ref[0] - nu[0] * ref[2],
		nu[0] * ref[1] - nu[1] * ref[0]
	};
	// Project t onto tangent plane of nu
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
	LodoMegabufferStats * statsOut, QString * errorOut )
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

	// 1. Assign clusters deterministically to 64 KiB streaming pages via LodPagePool planner
	std::vector<LodClusterPageInput> pageInputs( nClusters );
	for ( quint32 ci = 0; ci < nClusters; ci++ ) {
		const LodoCluster & c = lib.clusters[ci];
		const LodoClusterLod & cl = lib.clusterLods[ci];
		const quint32 vBytes = quint32( c.vertexCount ) * LODO_MEGA_VERTEX_STRIDE;
		const quint32 iBytes = quint32( c.triangleCount ) * 3u * sizeof( quint16 );
		pageInputs[ci].clusterBytes = vBytes + iBytes;
		pageInputs[ci].parentCluster = cl.parentFirst;
	}
	const LodClusterPageAssignment pa = lodAssignClusterPages( pageInputs, int( LODO_MEGA_PAGE_BYTES ) );
	const quint32 pageCount = quint32( std::max( 1, pa.pageCount ) );

	// 2. Convert every library vertex into a 36-byte quantized LodoMegaVertex
	std::vector<LodoMegaVertex> megaVerts( nVerts );
	std::memset( megaVerts.data(), 0, size_t( nVerts ) * sizeof( LodoMegaVertex ) );
	const bool haveColours = ( lib.colours.size() == lib.vertices.size() );

	// Map each vertex to its owning cluster/mesh/material to decode UVs and material flags cleanly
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
		LodoMegaVertex & dv = megaVerts[vi];

		// Position stays unorm16 in mesh AABB (snapped page/mesh quantization)
		dv.pos[0] = sv.pos[0];
		dv.pos[1] = sv.pos[1];
		dv.pos[2] = sv.pos[2];

		// Upgrade 12:12 oct normal + 7-bit tangent roll -> 6-byte high-precision axis-angle TBN
		const quint32 packedN = quint32( sv.nrm[0] ) | ( quint32( sv.nrm[1] ) << 8 ) | ( quint32( sv.nrm[2] ) << 16 );
		float n[3], t[3];
		bool flip = false;
		lodoUnpackOct12( packedN, n );
		lodoUnpackTangent( n, sv.tangent, t, &flip );
		lodoMegaPackTbn( n, t, flip, dv.tbnAxis, dv.tbnAngle, dv.tbnSign );

		// Decode mesh-local UV into world-space UV and re-quantize into canonical [-32, +32] unorm16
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
		dv.meshOriginQ[0] = 0;
		dv.meshOriginQ[1] = 0;
		dv.meshOriginQ[2] = 0;
		dv.reserved = 0;
	}

	// 3. Build 16-bit local index stream + per-cluster page descriptors + per-page descriptors
	std::vector<LodoMegaPageDesc> pages( pageCount );
	std::memset( pages.data(), 0, size_t( pageCount ) * sizeof( LodoMegaPageDesc ) );
	for ( quint32 p = 0; p < pageCount; p++ ) {
		pages[p].pageId = p;
		pages[p].clusterFirst = 0xFFFFFFFFu;
		pages[p].vertexFirst = 0xFFFFFFFFu;
		pages[p].indexFirst = 0xFFFFFFFFu;
	}

	std::vector<LodoMegaClusterPage> clusterPages( nClusters );
	std::vector<quint16> megaIndices;
	megaIndices.reserve( size_t( nClusters ) * 36u );

	for ( quint32 ci = 0; ci < nClusters; ci++ ) {
		const LodoCluster & c = lib.clusters[ci];
		const LodoClusterLod & cl = lib.clusterLods[ci];
		const quint32 pid = std::min( pa.selfPageId[ci], pageCount - 1u );
		LodoMegaPageDesc & pd = pages[pid];

		const quint32 idxStart = quint32( megaIndices.size() );
		const size_t srcOff = size_t( ci ) * LODO_LOCAL_INDEX_BYTES;
		for ( int t = 0; t < int( c.triangleCount ); t++ ) {
			if ( srcOff + size_t( t ) * 3u + 2u < lib.localIndices.size() ) {
				megaIndices.push_back( quint16( lib.localIndices[srcOff + size_t( t ) * 3u + 0u] ) );
				megaIndices.push_back( quint16( lib.localIndices[srcOff + size_t( t ) * 3u + 1u] ) );
				megaIndices.push_back( quint16( lib.localIndices[srcOff + size_t( t ) * 3u + 2u] ) );
			}
		}
		// Pad index count to even (32-bit word pairs for hlod_cluster_cull_cs 16-bit atomic compaction)
		if ( ( megaIndices.size() & 1u ) != 0u )
			megaIndices.push_back( 0u );
		const quint32 idxCount = quint32( megaIndices.size() ) - idxStart;

		if ( pd.clusterFirst == 0xFFFFFFFFu )
			pd.clusterFirst = ci;
		pd.clusterCount++;
		if ( pd.vertexFirst == 0xFFFFFFFFu )
			pd.vertexFirst = c.vertexBase;
		pd.vertexCount += c.vertexCount;
		if ( pd.indexFirst == 0xFFFFFFFFu )
			pd.indexFirst = idxStart;
		pd.indexCount += idxCount;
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
		clusterPages[ci].childPageId = pa.childPageId[ci];
		clusterPages[ci].pageVertexBase = c.vertexBase;
		clusterPages[ci].pageIndexBase = idxStart;
	}

	quint32 rootPinned = 0;
	quint32 runningByteOff = 0;
	for ( quint32 p = 0; p < pageCount; p++ ) {
		LodoMegaPageDesc & pd = pages[p];
		if ( pd.clusterFirst == 0xFFFFFFFFu ) pd.clusterFirst = 0;
		if ( pd.vertexFirst == 0xFFFFFFFFu ) pd.vertexFirst = 0;
		if ( pd.indexFirst == 0xFFFFFFFFu ) pd.indexFirst = 0;
		pd.byteOffset = runningByteOff;
		pd.byteSize = pd.vertexCount * LODO_MEGA_VERTEX_STRIDE + pd.indexCount * sizeof( quint16 );
		runningByteOff += pd.byteSize;
		if ( pd.flags & LODO_MEGA_PAGE_ROOT_PINNED )
			rootPinned++;
	}

	// 4. Serialize sub-header + tables + payload with CRC32
	const quint64 szHeader = alignUp8( sizeof( LodoMegaHeader ) );
	const quint64 szPages = alignUp8( quint64( pages.size() ) * sizeof( LodoMegaPageDesc ) );
	const quint64 szCpages = alignUp8( quint64( clusterPages.size() ) * sizeof( LodoMegaClusterPage ) );
	const quint64 szVerts = alignUp8( quint64( megaVerts.size() ) * sizeof( LodoMegaVertex ) );
	const quint64 szIdx = alignUp8( quint64( megaIndices.size() ) * sizeof( quint16 ) );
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
	hdr.vertexCount = nVerts;
	hdr.indexCount = quint32( megaIndices.size() );
	hdr.offPageDescs = szHeader;
	hdr.offClusterPages = szHeader + szPages;
	hdr.offMegaVertices = szHeader + szPages + szCpages;
	hdr.offMegaIndices = szHeader + szPages + szCpages + szVerts;
	hdr.payloadCrc32 = 0;
	hdr.reserved = 0;

	std::memcpy( dst + hdr.offPageDescs, pages.data(), size_t( pages.size() ) * sizeof( LodoMegaPageDesc ) );
	std::memcpy( dst + hdr.offClusterPages, clusterPages.data(), size_t( clusterPages.size() ) * sizeof( LodoMegaClusterPage ) );
	std::memcpy( dst + hdr.offMegaVertices, megaVerts.data(), size_t( megaVerts.size() ) * sizeof( LodoMegaVertex ) );
	std::memcpy( dst + hdr.offMegaIndices, megaIndices.data(), size_t( megaIndices.size() ) * sizeof( quint16 ) );

	hdr.payloadCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( dst + szHeader ), size_t( totalBytes - szHeader ) );
	std::memcpy( dst, &hdr, sizeof( LodoMegaHeader ) );

	if ( statsOut ) {
		statsOut->pageCount = pageCount;
		statsOut->rootPinnedPages = rootPinned;
		statsOut->clusterCount = nClusters;
		statsOut->vertexCount = nVerts;
		statsOut->indexCount = quint32( megaIndices.size() );
		statsOut->totalBytes = totalBytes;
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
	if ( hdr.reserved != 0 )
		return fail( QStringLiteral( "megabuffer non-zero reserved header word" ) );
	if ( hdr.clusterCount != expectedClusters )
		return fail( QString( "megabuffer clusterCount %1 != library %2" ).arg( hdr.clusterCount ).arg( expectedClusters ) );
	if ( hdr.vertexCount != expectedVertices )
		return fail( QString( "megabuffer vertexCount %1 != library %2" ).arg( hdr.vertexCount ).arg( expectedVertices ) );

	const quint64 total = quint64( blob.size() );
	const quint64 szHeader = alignUp8( sizeof( LodoMegaHeader ) );
	auto checkRange = [&]( quint64 off, quint64 len, const char * name ) -> bool {
		if ( off < szHeader || off > total || len > total - off )
			return fail( QString( "megabuffer %1 out of bounds" ).arg( QLatin1String( name ) ) );
		return true;
	};
	if ( !checkRange( hdr.offPageDescs, quint64( hdr.pageCount ) * sizeof( LodoMegaPageDesc ), "pageDescs" ) ) return false;
	if ( !checkRange( hdr.offClusterPages, quint64( hdr.clusterCount ) * sizeof( LodoMegaClusterPage ), "clusterPages" ) ) return false;
	if ( !checkRange( hdr.offMegaVertices, quint64( hdr.vertexCount ) * sizeof( LodoMegaVertex ), "megaVertices" ) ) return false;
	if ( !checkRange( hdr.offMegaIndices, quint64( hdr.indexCount ) * sizeof( quint16 ), "megaIndices" ) ) return false;

	const quint32 gotCrc = lodvCrc32( reinterpret_cast<const quint8 *>( blob.constData() + szHeader ), size_t( total - szHeader ) );
	if ( gotCrc != hdr.payloadCrc32 )
		return fail( QString( "megabuffer payload CRC32 mismatch (stored 0x%1, computed 0x%2)" )
			.arg( hdr.payloadCrc32, 8, 16, QChar( '0' ) ).arg( gotCrc, 8, 16, QChar( '0' ) ) );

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

	// 1. 6-byte axis-angle TBN round-trip accuracy
	{
		const float n[3] = { 0.36f, 0.48f, 0.80f };
		const float t[3] = { -0.80f, 0.60f, 0.0f }; // orthogonal to n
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

	// 3. Synthetic LodoLibrary -> build -> validate -> CRC tamper refusal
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
		const bool okBuild = lodoMegabufferBuild( lib, blob, &st, &err );
		check( okBuild && st.pageCount >= 1 && st.rootPinnedPages >= 1 && st.vertexCount == 6,
			"lodoMegabufferBuild succeeds with root-pinned 64 KiB page" );

		LodoMegabufferStats vst{};
		const bool okVal = lodoMegabufferValidate( blob, 2, 6, &vst, &err );
		check( okVal && vst.totalBytes == st.totalBytes, "lodoMegabufferValidate round-trip PASS" );

		// Flip one byte in payload -> CRC32 must refuse
		QByteArray tampered = blob;
		tampered[tampered.size() - 1] = char( tampered[tampered.size() - 1] ^ 0x5Au );
		const bool okTamper = lodoMegabufferValidate( tampered, 2, 6, nullptr, &err );
		check( !okTamper, "lodoMegabufferValidate refuses CRC32-tampered payload" );
	}

	return fails;
}
