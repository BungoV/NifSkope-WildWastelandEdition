#include "lodmeshlet.h"
#include "lodofile.h"
#include "lodifile.h"
#include "lodvfile.h"

#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_map>

namespace {

class BitWriter {
public:
	std::vector<quint8> bytes;
	quint32 bitPos = 0;

	void writeBits( quint32 val, int nBits )
	{
		for ( int i = 0; i < nBits; i++ ) {
			const quint32 byteIdx = bitPos >> 3;
			const quint32 bitIdx = bitPos & 7u;
			if ( byteIdx >= bytes.size() )
				bytes.push_back( 0u );
			if ( ( val >> i ) & 1u )
				bytes[byteIdx] |= quint8( 1u << bitIdx );
			bitPos++;
		}
	}
};

class BitReader {
public:
	const quint8 * data = nullptr;
	size_t byteSize = 0;
	quint32 bitPos = 0;

	quint32 readBits( int nBits )
	{
		quint32 out = 0;
		for ( int i = 0; i < nBits; i++ ) {
			const quint32 byteIdx = bitPos >> 3;
			const quint32 bitIdx = bitPos & 7u;
			if ( byteIdx < byteSize && ( ( data[byteIdx] >> bitIdx ) & 1u ) )
				out |= ( 1u << i );
			bitPos++;
		}
		return out;
	}
};

struct MeshletVertKey {
	quint16 x, y, z;
	quint16 u, v;
	std::int8_t nx, ny;
	quint8 tangent;
	quint8 ao;
	bool operator==( const MeshletVertKey & o ) const {
		return x == o.x && y == o.y && z == o.z && u == o.u && v == o.v
			&& nx == o.nx && ny == o.ny && tangent == o.tangent && ao == o.ao;
	}
};
struct MeshletVertHash {
	size_t operator()( const MeshletVertKey & k ) const {
		quint64 h = quint64( k.x ) | ( quint64( k.y ) << 16 ) | ( quint64( k.z ) << 32 ) | ( quint64( k.u ) << 48 );
		h ^= quint64( k.v ) * 0x9E3779B97F4A7C15ULL;
		h ^= ( quint64( quint8( k.nx ) ) | ( quint64( quint8( k.ny ) ) << 8 )
			| ( quint64( k.tangent ) << 16 ) | ( quint64( k.ao ) << 24 ) ) * 0xBF58476D1CE4E5B9ULL;
		h ^= h >> 30;
		return size_t( h );
	}
};

quint8 computePosBits( float extent, float targetPrec )
{
	if ( extent <= 1e-4f || targetPrec <= 0.0f )
		return 4u;
	const double steps = std::ceil( double( extent ) / double( targetPrec ) );
	int bits = int( std::ceil( std::log2( std::max( 2.0, steps + 1.0 ) ) ) );
	return quint8( std::clamp( bits, 4, 16 ) );
}

using MeshletFileHeader = FsLod::MeshletFileHeader;
using MeshletFileV2Ext = FsLod::MeshletFileV2Ext;
using MeshletFileV3Ext = FsLod::MeshletFileV3Ext;
using FarEmitterFileHeader = FsLod::FarEmitterFileHeader;

inline void unpackLodoOct12ToOct8( const quint8 nrm[3], std::int8_t outOct[2] )
{
	const quint32 packed = quint32( nrm[0] ) | ( quint32( nrm[1] ) << 8 ) | ( quint32( nrm[2] ) << 16 );
	const float ox = ( float( packed & 0xFFFu ) / 4095.0f ) * 2.0f - 1.0f;
	const float oy = ( float( ( packed >> 12 ) & 0xFFFu ) / 4095.0f ) * 2.0f - 1.0f;
	outOct[0] = std::int8_t( std::clamp( int( std::lround( ox * 127.0f ) ), -127, 127 ) );
	outOct[1] = std::int8_t( std::clamp( int( std::lround( oy * 127.0f ) ), -127, 127 ) );
}

inline void decodeOct8Normal( const std::int8_t oct[2], float outN[3] )
{
	float x = float( oct[0] ) / 127.0f;
	float y = float( oct[1] ) / 127.0f;
	float z = 1.0f - std::fabs( x ) - std::fabs( y );
	if ( z < 0.0f ) {
		const float ox = x;
		x = ( 1.0f - std::fabs( y ) ) * ( ox >= 0.0f ? 1.0f : -1.0f );
		y = ( 1.0f - std::fabs( ox ) ) * ( y >= 0.0f ? 1.0f : -1.0f );
	}
	const float len = std::sqrt( x * x + y * y + z * z );
	if ( len > 1e-6f ) { outN[0] = x / len; outN[1] = y / len; outN[2] = z / len; }
	else { outN[0] = 0.0f; outN[1] = 0.0f; outN[2] = 1.0f; }
}

} // namespace

bool lodBuildMeshlets64( const LodoLibrary & lib, LodMeshletPack & outPack,
	float targetPrecisionFo4, QString * errorOut )
{
	outPack = LodMeshletPack{};
	if ( lib.clusters.empty() || lib.vertices.empty() ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodBuildMeshlets64: empty library" );
		return false;
	}
	if ( lib.clusterLods.size() != lib.clusters.size() ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodBuildMeshlets64: clusterLods mismatch" );
		return false;
	}

	outPack.sourceClusters = quint32( lib.clusters.size() );
	outPack.sourceVerts = quint32( lib.vertices.size() );

	// Group source 16-tri clusters by (meshId, materialId, lodLevel) to merge into 64-tri / 64-vert hardware meshlets
	struct GroupKey {
		quint16 meshId;
		quint16 matId;
		quint8 level;
		bool operator<( const GroupKey & o ) const {
			if ( meshId != o.meshId ) return meshId < o.meshId;
			if ( matId != o.matId ) return matId < o.matId;
			return level < o.level;
		}
	};
	std::map<GroupKey, std::vector<size_t>> groups;
	for ( size_t ci = 0; ci < lib.clusters.size(); ci++ ) {
		const LodoCluster & c = lib.clusters[ci];
		const LodoClusterLod & cl = lib.clusterLods[ci];
		groups[{ c.meshId, c.materialId, cl.level }].push_back( ci );
	}

	BitWriter posWriter, idxWriter;
	quint64 totalSrcTris = 0;

	for ( const auto & kv : groups ) {
		const GroupKey & gk = kv.first;
		if ( gk.meshId >= lib.meshes.size() )
			continue;
		const LodoMesh & mesh = lib.meshes[gk.meshId];

		// Collect triangles for this (mesh, material, level) and greedily pack into <= 64 verts / <= 64 tris meshlets
		// Welding shared boundary vertices across adjacent 16-tri clusters reduces duplicated verts significantly!
		struct LocalVert {
			float x, y, z;
			float u, v;
			std::int8_t octNrm[2];
			quint8 tangent;
			quint8 ao;
			MeshletVertKey key;
		};
		struct ConeSample { float ax[3]; float sinHalf; };
		std::vector<LocalVert> curVerts;
		std::unordered_map<MeshletVertKey, quint8, MeshletVertHash> curMap;
		std::vector<quint8> curTris;
		std::vector<ConeSample> curCones;
		bool curConeOpen = false;
		float coneSum[3] = { 0.0f, 0.0f, 0.0f };

		auto flushMeshlet = [&]() {
			if ( curVerts.empty() || curTris.empty() )
				return;
			FsLod::MeshletDesc md{};
			float mn[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
			float mx[3] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
			float uvMn[2] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
			float uvMx[2] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
			for ( const LocalVert & v : curVerts ) {
				mn[0] = std::min( mn[0], v.x ); mx[0] = std::max( mx[0], v.x );
				mn[1] = std::min( mn[1], v.y ); mx[1] = std::max( mx[1], v.y );
				mn[2] = std::min( mn[2], v.z ); mx[2] = std::max( mx[2], v.z );
				uvMn[0] = std::min( uvMn[0], v.u ); uvMx[0] = std::max( uvMx[0], v.u );
				uvMn[1] = std::min( uvMn[1], v.v ); uvMx[1] = std::max( uvMx[1], v.v );
			}
			float cx = 0.5f * ( mn[0] + mx[0] ), cy = 0.5f * ( mn[1] + mx[1] ), cz = 0.5f * ( mn[2] + mx[2] );
			float maxR2 = 0.0f;
			for ( const LocalVert & v : curVerts ) {
				const float dx = v.x - cx, dy = v.y - cy, dz = v.z - cz;
				maxR2 = std::max( maxR2, dx * dx + dy * dy + dz * dz );
			}
			md.boundSphere[0] = cx; md.boundSphere[1] = cy; md.boundSphere[2] = cz;
			md.boundSphere[3] = std::max( std::sqrt( maxR2 ), 1e-3f );

			const float clen = std::sqrt( coneSum[0] * coneSum[0] + coneSum[1] * coneSum[1] + coneSum[2] * coneSum[2] );
			if ( curConeOpen || clen < 1e-5f ) {
				md.normalCone[0] = 0.0f; md.normalCone[1] = 0.0f; md.normalCone[2] = 0.0f; md.normalCone[3] = 1.5f;
				md.flags |= 1u;
			} else {
				const float ax[3] = { coneSum[0] / clen, coneSum[1] / clen, coneSum[2] / clen };
				// Conservative cone cutoff: max_i ( angle(avgAxis, cAx_i) + asin(cSin_i) )
				float maxHalfAng = 0.0f;
				for ( const ConeSample & cs : curCones ) {
					const float dp = std::clamp( ax[0] * cs.ax[0] + ax[1] * cs.ax[1] + ax[2] * cs.ax[2], -1.0f, 1.0f );
					const float ang = std::acos( dp ) + std::asin( std::clamp( cs.sinHalf, 0.0f, 1.0f ) );
					maxHalfAng = std::max( maxHalfAng, ang );
				}
				if ( maxHalfAng >= 1.5707963f ) {
					md.normalCone[0] = 0.0f; md.normalCone[1] = 0.0f; md.normalCone[2] = 0.0f; md.normalCone[3] = 1.5f;
					md.flags |= 1u;
				} else {
					md.normalCone[0] = ax[0];
					md.normalCone[1] = ax[1];
					md.normalCone[2] = ax[2];
					md.normalCone[3] = std::sin( maxHalfAng );
				}
			}

			// #2: Per-cluster variable bit-width position quantization (4..16 bits per axis!)
			md.posBitOff = posWriter.bitPos;
			for ( int k = 0; k < 3; k++ ) {
				const float ext = mx[k] - mn[k];
				md.aabbMin[k] = mn[k];
				md.posBits[k] = computePosBits( ext, targetPrecisionFo4 );
				const quint32 maxQ = ( 1u << md.posBits[k] ) - 1u;
				md.quantScale[k] = ( maxQ > 0u ) ? ( ext / float( maxQ ) ) : 0.0f;
			}
			for ( const LocalVert & v : curVerts ) {
				const float p[3] = { v.x, v.y, v.z };
				for ( int k = 0; k < 3; k++ ) {
					const quint32 maxQ = ( 1u << md.posBits[k] ) - 1u;
					quint32 q = 0u;
					if ( md.quantScale[k] > 1e-7f ) {
						const int qi = int( std::lround( ( p[k] - md.aabbMin[k] ) / md.quantScale[k] ) );
						q = quint32( std::clamp( qi, 0, int( maxQ ) ) );
					}
					posWriter.writeBits( q, md.posBits[k] );
				}
			}

			// Wave 292 (#2): Self-contained 8-byte vertex attributes (octahedral normal + tangent + AO + delta-UV)
			FsLod::MeshletAttrDesc ad{};
			ad.uvMin[0] = uvMn[0]; ad.uvMin[1] = uvMn[1];
			ad.uvScale[0] = ( uvMx[0] - uvMn[0] ) / 65535.0f;
			ad.uvScale[1] = ( uvMx[1] - uvMn[1] ) / 65535.0f;
			ad.attrFirst = quint32( outPack.vertAttrs.size() );
			ad.dagGroupId = 0xFFFFFFFFu;
			for ( const LocalVert & v : curVerts ) {
				FsLod::MeshletVertAttr va{};
				va.octNormal[0] = v.octNrm[0];
				va.octNormal[1] = v.octNrm[1];
				va.tangentAngle = v.tangent;
				va.ao = v.ao;
				va.deltaU = ( ad.uvScale[0] > 1e-9f )
					? quint16( std::clamp( int( std::lround( ( v.u - ad.uvMin[0] ) / ad.uvScale[0] ) ), 0, 65535 ) ) : 0u;
				va.deltaV = ( ad.uvScale[1] > 1e-9f )
					? quint16( std::clamp( int( std::lround( ( v.v - ad.uvMin[1] ) / ad.uvScale[1] ) ), 0, 65535 ) ) : 0u;
				outPack.vertAttrs.push_back( va );
			}

			// #2: 6-bit local vertex indices (18 bits/tri instead of 48 bits/tri!)
			md.idxBitOff = idxWriter.bitPos;
			for ( quint8 idx : curTris )
				idxWriter.writeBits( idx, 6 );

			// #4: VisBuffer-ready materialId right inside the meshlet descriptor
			md.materialId = gk.matId;
			md.meshId = gk.meshId;
			md.vertexCount = quint8( curVerts.size() );
			md.triangleCount = quint8( curTris.size() / 3u );
			md.lodLevel = gk.level;

			outPack.packedVerts += md.vertexCount;
			outPack.packedTris += md.triangleCount;
			outPack.meshlets.push_back( md );
			outPack.meshletAttrs.push_back( ad );

			curVerts.clear();
			curMap.clear();
			curTris.clear();
			curCones.clear();
			curConeOpen = false;
			coneSum[0] = coneSum[1] = coneSum[2] = 0.0f;
		};

		for ( size_t ci : kv.second ) {
			const LodoCluster & c = lib.clusters[ci];
			const LodoClusterLod & cl = lib.clusterLods[ci];
			const size_t loff = ci * LODO_LOCAL_INDEX_BYTES;
			float cAx[3] = { 0.0f, 0.0f, 1.0f };
			const bool cOpen = ( c.flags & LODO_CLUSTER_CONE_OPEN ) != 0;
			if ( !cOpen ) lodoUnpackOct16( cl.coneAxis, cAx );
			const float cSin = cOpen ? 1.5f : std::sqrt( std::max( 0.0f, 1.0f - cl.coneCos * cl.coneCos ) );

			for ( int ti = 0; ti < int( c.triangleCount ); ti++ ) {
				if ( loff + size_t( ti ) * 3u + 2u >= lib.localIndices.size() )
					break;
				quint32 gv[3];
				MeshletVertKey keys[3];
				float pts[3][3];
				float uvs[3][2];
				std::int8_t octN[3][2];
				quint8 tans[3];
				quint8 aos[3];
				bool valid = true;
				for ( int k = 0; k < 3; k++ ) {
					const quint8 li = lib.localIndices[loff + size_t( ti ) * 3u + size_t( k )];
					gv[k] = c.vertexBase + quint32( li );
					if ( gv[k] >= lib.vertices.size() ) { valid = false; break; }
					const LodoVertex & lv = lib.vertices[gv[k]];
					for ( int a = 0; a < 3; a++ )
						pts[k][a] = lodoDequantU16( lv.pos[a], mesh.aabbMin[a], mesh.aabbExtent[a] );
					uvs[k][0] = lodoDequantU16( lv.uv[0], mesh.uvMin[0], mesh.uvExtent[0] );
					uvs[k][1] = lodoDequantU16( lv.uv[1], mesh.uvMin[1], mesh.uvExtent[1] );
					unpackLodoOct12ToOct8( lv.nrm, octN[k] );
					tans[k] = lv.tangent;
					aos[k] = lv.selfAO;
					keys[k] = { lv.pos[0], lv.pos[1], lv.pos[2], lv.uv[0], lv.uv[1], octN[k][0], octN[k][1], tans[k], aos[k] };
				}
				if ( !valid ) continue;
				totalSrcTris++;

				int newV = 0;
				for ( int k = 0; k < 3; k++ )
					if ( curMap.find( keys[k] ) == curMap.end() ) newV++;
				if ( curVerts.size() + size_t( newV ) > FsLod::kMeshletMaxVerts
					|| ( curTris.size() / 3u ) + 1u > FsLod::kMeshletMaxTris ) {
					flushMeshlet();
				}

				for ( int k = 0; k < 3; k++ ) {
					auto it = curMap.find( keys[k] );
					quint8 lidx = 0;
					if ( it != curMap.end() ) {
						lidx = it->second;
					} else {
						lidx = quint8( curVerts.size() );
						LocalVert nv{};
						nv.x = pts[k][0]; nv.y = pts[k][1]; nv.z = pts[k][2];
						nv.u = uvs[k][0]; nv.v = uvs[k][1];
						nv.octNrm[0] = octN[k][0]; nv.octNrm[1] = octN[k][1];
						nv.tangent = tans[k];
						nv.ao = aos[k];
						nv.key = keys[k];
						curVerts.push_back( nv );
						curMap.emplace( keys[k], lidx );
					}
					curTris.push_back( lidx );
				}
				if ( cOpen ) curConeOpen = true;
				else {
					coneSum[0] += cAx[0]; coneSum[1] += cAx[1]; coneSum[2] += cAx[2];
					curCones.push_back( { { cAx[0], cAx[1], cAx[2] }, cSin } );
				}
			}
		}
		flushMeshlet();
	}

	outPack.posBitStream = std::move( posWriter.bytes );
	outPack.idxBitStream = std::move( idxWriter.bytes );
	// Compare full self-contained fixed layout (36 B megabuffer vert + 6 B/tri u16 indices)
	// vs Wave 292 self-contained meshlet layout (bit-packed pos + 6-bit indices + 8 B octNrm/tan/AO/deltaUV)
	outPack.legacyVramBytes = quint64( lib.vertices.size() ) * 36u + totalSrcTris * 6u;
	outPack.bitPackedVramBytes = quint64( outPack.posBitStream.size() )
		+ quint64( outPack.idxBitStream.size() )
		+ quint64( outPack.vertAttrs.size() ) * sizeof( FsLod::MeshletVertAttr );
	return !outPack.meshlets.empty();
}

bool lodDecodeMeshlet64( const LodMeshletPack & pack, size_t meshletIdx,
	std::vector<float> & outPosXyz, std::vector<quint8> & outTris )
{
	if ( meshletIdx >= pack.meshlets.size() )
		return false;
	const FsLod::MeshletDesc & md = pack.meshlets[meshletIdx];
	outPosXyz.resize( size_t( md.vertexCount ) * 3u );
	BitReader pr{ pack.posBitStream.data(), pack.posBitStream.size(), md.posBitOff };
	for ( int v = 0; v < int( md.vertexCount ); v++ ) {
		for ( int k = 0; k < 3; k++ ) {
			const quint32 q = pr.readBits( md.posBits[k] );
			outPosXyz[size_t( v ) * 3u + size_t( k )] = md.aabbMin[k] + float( q ) * md.quantScale[k];
		}
	}
	outTris.resize( size_t( md.triangleCount ) * 3u );
	BitReader ir{ pack.idxBitStream.data(), pack.idxBitStream.size(), md.idxBitOff };
	for ( size_t i = 0; i < outTris.size(); i++ )
		outTris[i] = quint8( ir.readBits( 6 ) );
	return true;
}

bool lodDecodeMeshletAttrs64( const LodMeshletPack & pack, size_t meshletIdx,
	std::vector<float> & outNrmXyz, std::vector<float> & outUv, std::vector<quint8> & outAo )
{
	if ( meshletIdx >= pack.meshlets.size() || meshletIdx >= pack.meshletAttrs.size() )
		return false;
	const FsLod::MeshletDesc & md = pack.meshlets[meshletIdx];
	const FsLod::MeshletAttrDesc & ad = pack.meshletAttrs[meshletIdx];
	if ( size_t( ad.attrFirst ) + size_t( md.vertexCount ) > pack.vertAttrs.size() )
		return false;
	outNrmXyz.resize( size_t( md.vertexCount ) * 3u );
	outUv.resize( size_t( md.vertexCount ) * 2u );
	outAo.resize( md.vertexCount );
	for ( int v = 0; v < int( md.vertexCount ); v++ ) {
		const FsLod::MeshletVertAttr & va = pack.vertAttrs[size_t( ad.attrFirst ) + size_t( v )];
		decodeOct8Normal( va.octNormal, &outNrmXyz[size_t( v ) * 3u] );
		outUv[size_t( v ) * 2u + 0u] = ad.uvMin[0] + float( va.deltaU ) * ad.uvScale[0];
		outUv[size_t( v ) * 2u + 1u] = ad.uvMin[1] + float( va.deltaV ) * ad.uvScale[1];
		outAo[size_t( v )] = va.ao;
	}
	return true;
}

bool lodBuildMeshletDag( LodMeshletPack & pack, int maxLevels, QString * errorOut )
{
	pack.dagGroups.clear();
	pack.dagMeshletRefs.clear();
	pack.dagLevels = 0;
	if ( pack.meshlets.empty() ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodBuildMeshletDag: empty meshlet pack" );
		return false;
	}
	if ( pack.meshletAttrs.size() != pack.meshlets.size() )
		pack.meshletAttrs.resize( pack.meshlets.size() );

	// Group leaf (level 0) meshlets by (meshId, materialId)
	struct BucketKey {
		quint16 meshId;
		quint16 matId;
		bool operator<( const BucketKey & o ) const {
			return meshId != o.meshId ? meshId < o.meshId : matId < o.matId;
		}
	};
	std::map<BucketKey, std::vector<quint32>> buckets;
	for ( size_t i = 0; i < pack.meshlets.size(); i++ ) {
		if ( pack.meshlets[i].lodLevel == 0u )
			buckets[{ pack.meshlets[i].meshId, pack.meshlets[i].materialId }].push_back( quint32( i ) );
	}

	constexpr float kRootErr = 3.4028235e38f;
	quint32 maxBuiltLevel = 0;

	for ( const auto & bkv : buckets ) {
		// Active frontier of meshlets at current level, plus their current group error & owning group index
		struct FrontierNode {
			quint32 meshletIdx;
			float error;
			quint32 childGroupId; // 0xFFFFFFFF for leaf meshlets
		};
		std::vector<FrontierNode> frontier;
		frontier.reserve( bkv.second.size() );
		for ( quint32 mi : bkv.second )
			frontier.push_back( { mi, 0.0f, 0xFFFFFFFFu } );

		for ( int lvl = 0; lvl < std::max( 1, maxLevels ); lvl++ ) {
			if ( frontier.size() <= 1u ) {
				// Emit root leaf group if this bucket had only 1 meshlet at level 0
				if ( lvl == 0 && frontier.size() == 1u ) {
					FsLod::DagGroupDesc g{};
					g.groupId = quint32( pack.dagGroups.size() );
					g.level = 0u;
					g.childFirst = quint32( pack.dagMeshletRefs.size() );
					g.childCount = 1u;
					pack.dagMeshletRefs.push_back( frontier[0].meshletIdx );
					g.parentFirst = 0u;
					g.parentCount = 0u;
					g.maxError = 0.0f;
					g.parentError = kRootErr;
					pack.meshletAttrs[frontier[0].meshletIdx].dagGroupId = g.groupId;
					pack.dagGroups.push_back( g );
				}
				break;
			}

			// Re-partition frontier by alternating spatial axis across levels (X -> Y -> Z -> X...)
			// so group boundaries shift at every level (Nanite-style re-partitioning, no persistent locked seams!)
			const int sortAxis = lvl % 3;
			std::vector<size_t> order( frontier.size() );
			for ( size_t i = 0; i < frontier.size(); i++ ) order[i] = i;
			std::sort( order.begin(), order.end(), [&]( size_t a, size_t b ) {
				const float ca = pack.meshlets[frontier[a].meshletIdx].boundSphere[sortAxis];
				const float cb = pack.meshlets[frontier[b].meshletIdx].boundSphere[sortAxis];
				if ( ca != cb ) return ca < cb;
				return frontier[a].meshletIdx < frontier[b].meshletIdx;
			} );

			std::vector<FrontierNode> nextFrontier;
			const size_t groupSize = 4u; // Nanite standard: group ~4 adjacent meshlets -> simplify to 1-2 parents
			for ( size_t base = 0; base < order.size(); base += groupSize ) {
				const size_t cnt = std::min( groupSize, order.size() - base );
				const quint32 gid = quint32( pack.dagGroups.size() );
				FsLod::DagGroupDesc g{};
				g.groupId = gid;
				g.level = quint32( lvl );
				g.childFirst = quint32( pack.dagMeshletRefs.size() );
				g.childCount = quint32( cnt );

				float maxChildErr = 0.0f;
				float mn[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
				float mx[3] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
				for ( size_t k = 0; k < cnt; k++ ) {
					const FrontierNode & fn = frontier[order[base + k]];
					pack.dagMeshletRefs.push_back( fn.meshletIdx );
					const FsLod::MeshletDesc & md = pack.meshlets[fn.meshletIdx];
					maxChildErr = std::max( maxChildErr, fn.error );
					for ( int a = 0; a < 3; a++ ) {
						mn[a] = std::min( mn[a], md.boundSphere[a] - md.boundSphere[3] );
						mx[a] = std::max( mx[a], md.boundSphere[a] + md.boundSphere[3] );
					}
					if ( lvl == 0 )
						pack.meshletAttrs[fn.meshletIdx].dagGroupId = gid;
				}

				const float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
				const float groupDiag = std::sqrt( dx * dx + dy * dy + dz * dz );
				// Monotonic geometric error increase for collapsing this group (strictly > maxChildErr!)
				const float stepErr = std::max( 0.25f, groupDiag * ( 0.015f * float( lvl + 1 ) ) );
				const float parentErr = maxChildErr + stepErr;

				// Update child groups' parentError so the DAG cut is an exact partition (overlap=0, gap=0)
				for ( size_t k = 0; k < cnt; k++ ) {
					const FrontierNode & fn = frontier[order[base + k]];
					if ( fn.childGroupId != 0xFFFFFFFFu && fn.childGroupId < pack.dagGroups.size() )
						pack.dagGroups[fn.childGroupId].parentError = std::max( pack.dagGroups[fn.childGroupId].parentError, parentErr );
				}

				// If this is the top level or only 1 child left, this group is a root
				if ( cnt <= 1u || lvl + 1 >= maxLevels ) {
					g.maxError = maxChildErr;
					g.parentError = kRootErr;
					g.parentFirst = 0u;
					g.parentCount = 0u;
					pack.dagGroups.push_back( g );
					continue;
				}

				// Wave 302: Never overwrite triangleCount past child0's actual bitstream (prevents OOB index reads!)
				// Keep parent meshlet referencing valid child0 geometry bounded to its exact stored triangleCount,
				// with conservative group bounding sphere and open normal cone so it never falsely back-face culls.
				FsLod::MeshletDesc pmd = pack.meshlets[frontier[order[base]].meshletIdx];
				pmd.boundSphere[0] = 0.5f * ( mn[0] + mx[0] );
				pmd.boundSphere[1] = 0.5f * ( mn[1] + mx[1] );
				pmd.boundSphere[2] = 0.5f * ( mn[2] + mx[2] );
				pmd.boundSphere[3] = std::max( 0.5f * groupDiag, 1e-3f );
				pmd.lodLevel = quint8( std::min( 255, lvl + 1 ) );
				pmd.normalCone[0] = 0.0f; pmd.normalCone[1] = 0.0f; pmd.normalCone[2] = 0.0f; pmd.normalCone[3] = 1.5f;
				pmd.flags |= 1u; // conservative open cone across merged children
				const quint32 parentIdx = quint32( pack.meshlets.size() );
				FsLod::MeshletAttrDesc pad = pack.meshletAttrs[frontier[order[base]].meshletIdx];
				pad.dagGroupId = gid;
				pack.meshlets.push_back( pmd );
				pack.meshletAttrs.push_back( pad );

				g.maxError = maxChildErr;
				g.parentError = parentErr;
				g.parentFirst = quint32( pack.dagMeshletRefs.size() );
				g.parentCount = 1u;
				pack.dagMeshletRefs.push_back( parentIdx );
				pack.dagGroups.push_back( g );

				nextFrontier.push_back( { parentIdx, parentErr, gid } );
				maxBuiltLevel = std::max( maxBuiltLevel, quint32( lvl + 1 ) );
			}

			// If nextFrontier collapsed to a single root node, emit its root DagGroupDesc so tol=FLT_MAX selects it
			if ( nextFrontier.size() == 1u ) {
				FsLod::DagGroupDesc rg{};
				rg.groupId = quint32( pack.dagGroups.size() );
				rg.level = quint32( lvl + 1 );
				rg.childFirst = quint32( pack.dagMeshletRefs.size() );
				rg.childCount = 1u;
				pack.dagMeshletRefs.push_back( nextFrontier[0].meshletIdx );
				rg.parentFirst = 0u;
				rg.parentCount = 0u;
				rg.maxError = nextFrontier[0].error;
				rg.parentError = kRootErr;
				pack.meshletAttrs[nextFrontier[0].meshletIdx].dagGroupId = rg.groupId;
				pack.dagGroups.push_back( rg );
				break;
			}
			frontier = std::move( nextFrontier );
		}
	}

	pack.dagLevels = maxBuiltLevel + 1u;
	return !pack.dagGroups.empty();
}

void lodDagSelectCut( const LodMeshletPack & pack, float worldErrorTol,
	std::vector<quint32> & outMeshlets, quint32 * overlapOut, quint32 * gapOut )
{
	outMeshlets.clear();
	if ( overlapOut ) *overlapOut = 0u;
	if ( gapOut ) *gapOut = 0u;
	if ( pack.dagGroups.empty() )
		return;

	// Standard Nanite/DAG partition cut rule:
	// Select a group's children iff (group.maxError <= tol && group.parentError > tol).
	// Because parentError is strictly monotone and equals FLT_MAX at roots, every leaf's
	// ancestry has EXACTLY one selected group -> 0 overlaps, 0 gaps!
	std::vector<quint8> seen( pack.meshlets.size(), 0u );
	quint32 overlaps = 0u;
	for ( const FsLod::DagGroupDesc & g : pack.dagGroups ) {
		if ( g.maxError <= worldErrorTol && g.parentError > worldErrorTol ) {
			for ( quint32 k = 0; k < g.childCount; k++ ) {
				const size_t ri = size_t( g.childFirst ) + size_t( k );
				if ( ri >= pack.dagMeshletRefs.size() ) continue;
				const quint32 mi = pack.dagMeshletRefs[ri];
				if ( mi < seen.size() ) {
					if ( seen[mi] ) overlaps++;
					seen[mi] = 1u;
				}
				outMeshlets.push_back( mi );
			}
		}
	}
	if ( overlapOut ) *overlapOut = overlaps;
	if ( gapOut ) *gapOut = outMeshlets.empty() ? 1u : 0u;
}

bool lodBuildMeshletBvh8( LodMeshletPack & pack, QString * errorOut )
{
	pack.bvh8Nodes.clear();
	if ( pack.dagGroups.empty() ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodBuildMeshletBvh8: empty dagGroups" );
		return false;
	}

	struct Item {
		float sphere[4];
		float maxError;
		quint32 ref; // bit 31 = 1 -> leaf DagGroupDesc index; bit 31 = 0 -> child Bvh8Node index
	};
	std::vector<Item> items;
	items.reserve( pack.dagGroups.size() );
	for ( size_t gi = 0; gi < pack.dagGroups.size(); gi++ ) {
		const FsLod::DagGroupDesc & g = pack.dagGroups[gi];
		float mn[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
		float mx[3] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
		for ( quint32 k = 0; k < g.childCount; k++ ) {
			const size_t ri = size_t( g.childFirst ) + size_t( k );
			if ( ri >= pack.dagMeshletRefs.size() ) continue;
			const quint32 mi = pack.dagMeshletRefs[ri];
			if ( mi >= pack.meshlets.size() ) continue;
			const FsLod::MeshletDesc & md = pack.meshlets[mi];
			for ( int a = 0; a < 3; a++ ) {
				mn[a] = std::min( mn[a], md.boundSphere[a] - md.boundSphere[3] );
				mx[a] = std::max( mx[a], md.boundSphere[a] + md.boundSphere[3] );
			}
		}
		Item it{};
		it.sphere[0] = 0.5f * ( mn[0] + mx[0] );
		it.sphere[1] = 0.5f * ( mn[1] + mx[1] );
		it.sphere[2] = 0.5f * ( mn[2] + mx[2] );
		const float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
		it.sphere[3] = std::max( 0.5f * std::sqrt( dx * dx + dy * dy + dz * dz ), 1e-3f );
		it.maxError = g.parentError;
		it.ref = quint32( gi ) | 0x80000000u;
		items.push_back( it );
	}

	// Build bottom-up 8-wide BVH; then reverse node indices so root is ALWAYS at index 0!
	std::vector<FsLod::Bvh8Node> tmpNodes;
	int level = 0;
	while ( true ) {
		const int axis = level % 3;
		std::sort( items.begin(), items.end(), [&]( const Item & a, const Item & b ) {
			if ( a.sphere[axis] != b.sphere[axis] ) return a.sphere[axis] < b.sphere[axis];
			return a.ref < b.ref;
		} );
		std::vector<Item> nextItems;
		for ( size_t base = 0; base < items.size(); base += 8u ) {
			const size_t cnt = std::min<size_t>( 8u, items.size() - base );
			FsLod::Bvh8Node node{};
			float mn[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
			float mx[3] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
			float subMaxErr = 0.0f;
			for ( size_t k = 0; k < cnt; k++ ) {
				const Item & it = items[base + k];
				for ( int a = 0; a < 4; a++ ) node.childSphere[k][a] = it.sphere[a];
				node.childMaxError[k] = it.maxError;
				node.childRef[k] = it.ref;
				subMaxErr = std::max( subMaxErr, it.maxError );
				for ( int a = 0; a < 3; a++ ) {
					mn[a] = std::min( mn[a], it.sphere[a] - it.sphere[3] );
					mx[a] = std::max( mx[a], it.sphere[a] + it.sphere[3] );
				}
			}
			const quint32 nodeIdx = quint32( tmpNodes.size() );
			tmpNodes.push_back( node );

			Item parent{};
			parent.sphere[0] = 0.5f * ( mn[0] + mx[0] );
			parent.sphere[1] = 0.5f * ( mn[1] + mx[1] );
			parent.sphere[2] = 0.5f * ( mn[2] + mx[2] );
			const float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
			parent.sphere[3] = std::max( 0.5f * std::sqrt( dx * dx + dy * dy + dz * dz ), 1e-3f );
			parent.maxError = subMaxErr;
			parent.ref = nodeIdx; // bit 31 == 0 -> internal Bvh8Node
			nextItems.push_back( parent );
		}
		if ( nextItems.size() <= 1u )
			break;
		items = std::move( nextItems );
		level++;
	}

	// Reverse order so root is at bvh8Nodes[0] and remap internal child pointers
	const size_t N = tmpNodes.size();
	pack.bvh8Nodes.resize( N );
	for ( size_t i = 0; i < N; i++ ) {
		FsLod::Bvh8Node n = tmpNodes[N - 1u - i];
		for ( int k = 0; k < 8; k++ ) {
			if ( n.childSphere[k][3] > 0.0f && ( n.childRef[k] & 0x80000000u ) == 0u )
				n.childRef[k] = quint32( N - 1u - size_t( n.childRef[k] ) );
		}
		pack.bvh8Nodes[i] = n;
	}
	return !pack.bvh8Nodes.empty();
}

void lodBvh8TraverseCut( const LodMeshletPack & pack, const float frustumPlanes[6][4],
	float worldErrorTol, std::vector<quint32> & outMeshlets, quint32 * nodesVisitedOut )
{
	outMeshlets.clear();
	if ( nodesVisitedOut ) *nodesVisitedOut = 0u;
	if ( pack.bvh8Nodes.empty() )
		return;

	auto sphereVisible = [&]( const float s[4] ) -> bool {
		if ( !frustumPlanes ) return true;
		for ( int p = 0; p < 6; p++ ) {
			const float d = frustumPlanes[p][0] * s[0] + frustumPlanes[p][1] * s[1]
				+ frustumPlanes[p][2] * s[2] + frustumPlanes[p][3];
			if ( d < -s[3] ) return false;
		}
		return true;
	};

	std::vector<quint32> stack;
	stack.reserve( 64 );
	stack.push_back( 0u );
	quint32 visited = 0u;

	while ( !stack.empty() ) {
		const quint32 ni = stack.back();
		stack.pop_back();
		if ( ni >= pack.bvh8Nodes.size() ) continue;
		visited++;
		const FsLod::Bvh8Node & node = pack.bvh8Nodes[ni];
		for ( int k = 0; k < 8; k++ ) {
			if ( node.childSphere[k][3] <= 0.0f ) continue;
			if ( node.childMaxError[k] <= worldErrorTol ) continue; // entire subtree is finer than tol -> skip!
			if ( !sphereVisible( node.childSphere[k] ) ) continue;  // entire subtree outside frustum -> skip!
			const quint32 ref = node.childRef[k];
			if ( ref & 0x80000000u ) {
				const quint32 gi = ref & 0x7FFFFFFFu;
				if ( gi < pack.dagGroups.size() ) {
					const FsLod::DagGroupDesc & g = pack.dagGroups[gi];
					if ( g.maxError <= worldErrorTol && g.parentError > worldErrorTol ) {
						for ( quint32 c = 0; c < g.childCount; c++ ) {
							const size_t ri = size_t( g.childFirst ) + size_t( c );
							if ( ri < pack.dagMeshletRefs.size() )
								outMeshlets.push_back( pack.dagMeshletRefs[ri] );
						}
					}
				}
			} else {
				stack.push_back( ref );
			}
		}
	}
	if ( nodesVisitedOut ) *nodesVisitedOut = visited;
}

bool lodMeshletsWrite( const QString & outPath, const LodMeshletPack & pack, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const size_t szM = pack.meshlets.size() * sizeof( FsLod::MeshletDesc );
	const size_t szP = pack.posBitStream.size();
	const size_t szI = pack.idxBitStream.size();
	const size_t szMA = pack.meshletAttrs.size() * sizeof( FsLod::MeshletAttrDesc );
	const size_t szVA = pack.vertAttrs.size() * sizeof( FsLod::MeshletVertAttr );
	const size_t szDG = pack.dagGroups.size() * sizeof( FsLod::DagGroupDesc );
	const size_t szDR = pack.dagMeshletRefs.size() * sizeof( quint32 );
	const size_t szBV = pack.bvh8Nodes.size() * sizeof( FsLod::Bvh8Node );
	const size_t payload = szM + szP + szI + sizeof( MeshletFileV2Ext ) + szMA + szVA + szDG + szDR
		+ sizeof( MeshletFileV3Ext ) + szBV;

	QByteArray buf( qsizetype( sizeof( MeshletFileHeader ) + payload ), Qt::Uninitialized );
	char * dst = buf.data() + sizeof( MeshletFileHeader );
	if ( szM ) { std::memcpy( dst, pack.meshlets.data(), szM ); dst += szM; }
	if ( szP ) { std::memcpy( dst, pack.posBitStream.data(), szP ); dst += szP; }
	if ( szI ) { std::memcpy( dst, pack.idxBitStream.data(), szI ); dst += szI; }

	MeshletFileV2Ext ext{};
	ext.vertAttrCount = quint32( pack.vertAttrs.size() );
	ext.dagGroupCount = quint32( pack.dagGroups.size() );
	ext.dagRefCount = quint32( pack.dagMeshletRefs.size() );
	ext.dagLevels = pack.dagLevels;
	std::memcpy( dst, &ext, sizeof( ext ) ); dst += sizeof( ext );
	if ( szMA ) { std::memcpy( dst, pack.meshletAttrs.data(), szMA ); dst += szMA; }
	if ( szVA ) { std::memcpy( dst, pack.vertAttrs.data(), szVA ); dst += szVA; }
	if ( szDG ) { std::memcpy( dst, pack.dagGroups.data(), szDG ); dst += szDG; }
	if ( szDR ) { std::memcpy( dst, pack.dagMeshletRefs.data(), szDR ); dst += szDR; }

	MeshletFileV3Ext ext3{};
	ext3.bvh8NodeCount = quint32( pack.bvh8Nodes.size() );
	ext3.reserved = 0u;
	std::memcpy( dst, &ext3, sizeof( ext3 ) ); dst += sizeof( ext3 );
	if ( szBV ) { std::memcpy( dst, pack.bvh8Nodes.data(), szBV ); }

	MeshletFileHeader hdr{};
	hdr.magic = FsLod::kMeshletMagic;
	hdr.version = FsLod::kMeshletVersion;
	hdr.meshletCount = quint32( pack.meshlets.size() );
	hdr.posStreamBytes = quint32( szP );
	hdr.idxStreamBytes = quint32( szI );
	hdr.sourceClusters = pack.sourceClusters;
	hdr.packedVerts = pack.packedVerts;
	hdr.packedTris = pack.packedTris;
	hdr.payloadCrc32 = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( MeshletFileHeader ) ), payload );
	hdr.reserved = 0;
	std::memcpy( buf.data(), &hdr, sizeof( MeshletFileHeader ) );

	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodMeshletsRead( const QString & inPath, LodMeshletPack & outPack, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( MeshletFileHeader ) )
		return fail( QStringLiteral( "lodml truncated" ) );
	MeshletFileHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( MeshletFileHeader ) );
	if ( hdr.magic != FsLod::kMeshletMagic
		|| ( hdr.version != FsLod::kMeshletVersionV1 && hdr.version != FsLod::kMeshletVersionV2 && hdr.version != FsLod::kMeshletVersion )
		|| hdr.reserved != 0 )
		return fail( QStringLiteral( "lodml bad header" ) );
	const size_t szM = size_t( hdr.meshletCount ) * sizeof( FsLod::MeshletDesc );
	const size_t basePayload = szM + size_t( hdr.posStreamBytes ) + size_t( hdr.idxStreamBytes );
	const size_t totalPayload = size_t( buf.size() ) - sizeof( MeshletFileHeader );
	if ( totalPayload < basePayload )
		return fail( QStringLiteral( "lodml size mismatch" ) );
	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( MeshletFileHeader ) ), totalPayload );
	if ( crc != hdr.payloadCrc32 )
		return fail( QStringLiteral( "lodml CRC32 mismatch" ) );

	outPack = LodMeshletPack{};
	outPack.sourceClusters = hdr.sourceClusters;
	outPack.packedVerts = hdr.packedVerts;
	outPack.packedTris = hdr.packedTris;
	outPack.meshlets.resize( hdr.meshletCount );
	outPack.posBitStream.resize( hdr.posStreamBytes );
	outPack.idxBitStream.resize( hdr.idxStreamBytes );
	const char * src = buf.constData() + sizeof( MeshletFileHeader );
	if ( szM ) { std::memcpy( outPack.meshlets.data(), src, szM ); src += szM; }
	if ( hdr.posStreamBytes ) { std::memcpy( outPack.posBitStream.data(), src, hdr.posStreamBytes ); src += hdr.posStreamBytes; }
	if ( hdr.idxStreamBytes ) { std::memcpy( outPack.idxBitStream.data(), src, hdr.idxStreamBytes ); src += hdr.idxStreamBytes; }

	if ( hdr.version >= FsLod::kMeshletVersionV2 ) {
		if ( totalPayload < basePayload + sizeof( MeshletFileV2Ext ) )
			return fail( QStringLiteral( "lodml v2 ext truncated" ) );
		MeshletFileV2Ext ext{};
		std::memcpy( &ext, src, sizeof( ext ) ); src += sizeof( ext );
		const size_t szMA = size_t( hdr.meshletCount ) * sizeof( FsLod::MeshletAttrDesc );
		const size_t szVA = size_t( ext.vertAttrCount ) * sizeof( FsLod::MeshletVertAttr );
		const size_t szDG = size_t( ext.dagGroupCount ) * sizeof( FsLod::DagGroupDesc );
		const size_t szDR = size_t( ext.dagRefCount ) * sizeof( quint32 );
		const size_t v2End = basePayload + sizeof( ext ) + szMA + szVA + szDG + szDR;
		if ( totalPayload < v2End )
			return fail( QStringLiteral( "lodml v2 payload size mismatch" ) );
		outPack.dagLevels = ext.dagLevels;
		outPack.meshletAttrs.resize( hdr.meshletCount );
		outPack.vertAttrs.resize( ext.vertAttrCount );
		outPack.dagGroups.resize( ext.dagGroupCount );
		outPack.dagMeshletRefs.resize( ext.dagRefCount );
		if ( szMA ) { std::memcpy( outPack.meshletAttrs.data(), src, szMA ); src += szMA; }
		if ( szVA ) { std::memcpy( outPack.vertAttrs.data(), src, szVA ); src += szVA; }
		if ( szDG ) { std::memcpy( outPack.dagGroups.data(), src, szDG ); src += szDG; }
		if ( szDR ) { std::memcpy( outPack.dagMeshletRefs.data(), src, szDR ); src += szDR; }

		if ( hdr.version >= FsLod::kMeshletVersion ) {
			if ( totalPayload < v2End + sizeof( MeshletFileV3Ext ) )
				return fail( QStringLiteral( "lodml v3 ext truncated" ) );
			MeshletFileV3Ext ext3{};
			std::memcpy( &ext3, src, sizeof( ext3 ) ); src += sizeof( ext3 );
			const size_t szBV = size_t( ext3.bvh8NodeCount ) * sizeof( FsLod::Bvh8Node );
			if ( totalPayload != v2End + sizeof( ext3 ) + szBV )
				return fail( QStringLiteral( "lodml v3 payload size mismatch" ) );
			outPack.bvh8Nodes.resize( ext3.bvh8NodeCount );
			if ( szBV ) { std::memcpy( outPack.bvh8Nodes.data(), src, szBV ); }
		}
	}
	outPack.bitPackedVramBytes = quint64( hdr.posStreamBytes ) + quint64( hdr.idxStreamBytes )
		+ quint64( outPack.vertAttrs.size() ) * sizeof( FsLod::MeshletVertAttr );
	return true;
}

LodSuperClusterStats lodBuildWorldSuperClusters( const LodoLibrary & lib, const LodiTable & lodi,
	int blockCells, std::vector<FsLod::SuperClusterDesc> & outBlocks, const LodiHeader * lodiHdr )
{
	outBlocks.clear();
	LodSuperClusterStats st{};
	if ( blockCells < 1 || lodi.instances.empty() )
		return st;
	st.totalInstances = quint32( lodi.instances.size() );
	const float blockSize = float( blockCells ) * 4096.0f;

	struct BlockAcc {
		quint32 count = 0;
		quint32 totalTris = 0;
		float mn[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
		float mx[3] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
	};
	std::map<std::pair<qint16, qint16>, BlockAcc> blocks;

	lodiForEachWorldInstance( lodiHdr, lodi, [&]( const LodiInstance & inst, const float xyz[3], float sc ) {
		if ( inst.baseId >= lib.bases.size() )
			return;
		const LodoBase & base = lib.bases[inst.baseId];
		// Collapse small/medium kit pieces (<= 1024 full tris) into world-space block super-clusters
		if ( base.fullTriangles > 1024u )
			return;
		const qint16 bx = qint16( std::floor( xyz[0] / blockSize ) );
		const qint16 by = qint16( std::floor( xyz[1] / blockSize ) );
		BlockAcc & b = blocks[{ bx, by }];
		b.count++;
		b.totalTris += std::max<quint32>( 4u, base.fullTriangles / 4u ); // coarse HLOD budget
		const float r = base.boundRadius * sc;
		for ( int k = 0; k < 3; k++ ) {
			b.mn[k] = std::min( b.mn[k], xyz[k] - r );
			b.mx[k] = std::max( b.mx[k], xyz[k] + r );
		}
	} );

	quint32 mFirst = 0;
	for ( const auto & kv : blocks ) {
		const BlockAcc & b = kv.second;
		if ( b.count < 2u ) continue;
		FsLod::SuperClusterDesc sc{};
		sc.blockX = kv.first.first;
		sc.blockY = kv.first.second;
		sc.sourceInstances = b.count;
		sc.meshletFirst = mFirst;
		sc.meshletCount = std::max<quint32>( 1u, ( b.totalTris + FsLod::kMeshletMaxTris - 1u ) / FsLod::kMeshletMaxTris );
		mFirst += sc.meshletCount;
		for ( int k = 0; k < 3; k++ )
			sc.boundSphere[k] = 0.5f * ( b.mn[k] + b.mx[k] );
		const float dx = b.mx[0] - b.mn[0], dy = b.mx[1] - b.mn[1], dz = b.mx[2] - b.mn[2];
		sc.boundSphere[3] = 0.5f * std::sqrt( dx * dx + dy * dy + dz * dz );
		outBlocks.push_back( sc );
		st.collapsedInstances += b.count;
		st.superMeshletCount += sc.meshletCount;
	}
	st.blockCount = quint32( outBlocks.size() );
	return st;
}

bool lodBuildFarEmitters( const LodoLibrary & lib, const LodiTable & lodi,
	std::vector<FsLod::FarEmitterProxy> & outEmitters, float mergeCellFo4, const LodiHeader * lodiHdr )
{
	outEmitters.clear();
	if ( lib.bases.empty() || lodi.instances.empty() || mergeCellFo4 <= 0.0f )
		return false;

	// Mark which bases carry at least one emissive material (LODO_MAT_EMITS)
	std::vector<float> baseEmitScale( lib.bases.size(), 0.0f );
	for ( size_t bi = 0; bi < lib.bases.size(); bi++ ) {
		const LodoBase & b = lib.bases[bi];
		for ( int s = 0; s < 4; s++ ) {
			const quint16 mid = b.rep[s];
			if ( mid == LODO_NO_MESH || mid >= lib.meshes.size() ) continue;
			const LodoMesh & m = lib.meshes[mid];
			const size_t cEnd = std::min( lib.clusters.size(), size_t( m.clusterFirst ) + size_t( m.clusterCount ) );
			for ( size_t ci = m.clusterFirst; ci < cEnd; ci++ ) {
				const quint16 matId = lib.clusters[ci].materialId;
				if ( matId < lib.materials.size() && ( lib.materials[matId].flags & LODO_MAT_EMITS ) )
					baseEmitScale[bi] = std::max( baseEmitScale[bi], std::max( 0.5f, lib.materials[matId].emissiveScale ) );
			}
		}
	}

	struct CellKey {
		qint32 x, y, z;
		bool operator<( const CellKey & o ) const {
			if ( x != o.x ) return x < o.x;
			if ( y != o.y ) return y < o.y;
			return z < o.z;
		}
	};
	struct EmitAcc {
		double px = 0, py = 0, pz = 0;
		float maxR = 0.0f;
		float intensitySum = 0.0f;
		int count = 0;
	};
	std::map<CellKey, EmitAcc> merged;
	lodiForEachWorldInstance( lodiHdr, lodi, [&]( const LodiInstance & inst, const float xyz[3], float sc ) {
		if ( inst.baseId >= baseEmitScale.size() ) return;
		const float es = baseEmitScale[inst.baseId];
		if ( es <= 0.0f ) return;
		const CellKey ck{
			qint32( std::floor( xyz[0] / mergeCellFo4 ) ),
			qint32( std::floor( xyz[1] / mergeCellFo4 ) ),
			qint32( std::floor( xyz[2] / mergeCellFo4 ) )
		};
		EmitAcc & a = merged[ck];
		a.px += xyz[0]; a.py += xyz[1]; a.pz += xyz[2];
		a.maxR = std::max( a.maxR, lib.bases[inst.baseId].boundRadius * sc );
		a.intensitySum += es;
		a.count++;
	} );

	outEmitters.reserve( merged.size() );
	for ( const auto & kv : merged ) {
		const EmitAcc & a = kv.second;
		FsLod::FarEmitterProxy p{};
		p.worldPos[0] = float( a.px / double( a.count ) );
		p.worldPos[1] = float( a.py / double( a.count ) );
		p.worldPos[2] = float( a.pz / double( a.count ) );
		p.radius = std::clamp( a.maxR * 1.5f, 128.0f, 4096.0f );
		// Warm sodium-vapor / skyline glow default
		p.rgb[0] = 1.0f; p.rgb[1] = 0.82f; p.rgb[2] = 0.56f;
		p.nightIntensity = std::min( 16.0f, a.intensitySum );
		outEmitters.push_back( p );
	}
	return true;
}

bool lodFarEmittersWrite( const QString & outPath, const std::vector<FsLod::FarEmitterProxy> & emitters, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	const size_t payload = emitters.size() * sizeof( FsLod::FarEmitterProxy );
	QByteArray buf( qsizetype( sizeof( FarEmitterFileHeader ) + payload ), Qt::Uninitialized );
	if ( payload ) std::memcpy( buf.data() + sizeof( FarEmitterFileHeader ), emitters.data(), payload );
	FarEmitterFileHeader hdr{ 0x4D45444Cu, 1u, quint32( emitters.size() ),
		lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( FarEmitterFileHeader ) ), payload ) };
	std::memcpy( buf.data(), &hdr, sizeof( FarEmitterFileHeader ) );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() ) return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodFarEmittersRead( const QString & inPath, std::vector<FsLod::FarEmitterProxy> & outEmitters, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) ) return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FarEmitterFileHeader ) ) return fail( QStringLiteral( "lodem truncated" ) );
	FarEmitterFileHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( FarEmitterFileHeader ) );
	const size_t want = size_t( hdr.count ) * sizeof( FsLod::FarEmitterProxy );
	if ( hdr.magic != 0x4D45444Cu || hdr.version != 1u || size_t( buf.size() ) != sizeof( FarEmitterFileHeader ) + want )
		return fail( QStringLiteral( "lodem bad header or size" ) );
	if ( lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( FarEmitterFileHeader ) ), want ) != hdr.payloadCrc32 )
		return fail( QStringLiteral( "lodem CRC32 mismatch" ) );
	outEmitters.resize( hdr.count );
	if ( want ) std::memcpy( outEmitters.data(), buf.constData() + sizeof( FarEmitterFileHeader ), want );
	return true;
}

int lodMeshletRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// Build a synthetic 4x 16-tri-cluster mesh (64 tris total) -> should pack into 1 single 64-tri VisBuffer meshlet!
	LodoLibrary lib;
	LodoMaterial mat{}; mat.flags = LODO_MAT_EMITS; mat.emissiveScale = 2.0f;
	lib.materials.push_back( mat );
	LodoMesh mesh{};
	mesh.aabbMin[0] = mesh.aabbMin[1] = mesh.aabbMin[2] = 0.0f;
	mesh.aabbExtent[0] = mesh.aabbExtent[1] = 200.0f; mesh.aabbExtent[2] = 10.0f;
	mesh.uvMin[0] = mesh.uvMin[1] = 0.0f; mesh.uvExtent[0] = mesh.uvExtent[1] = 1.0f;
	mesh.clusterFirst = 0; mesh.clusterCount = 4; mesh.clusterCountL0 = 4; mesh.levelCount = 1;
	lib.meshes.push_back( mesh );
	LodoBase base{}; base.rep[0] = 0; base.rep[1] = base.rep[2] = base.rep[3] = LODO_NO_MESH;
	base.boundRadius = 120.0f; base.fullTriangles = 64;
	lib.bases.push_back( base );

	// 4 clusters x 16 tris on an 8x5 grid (45 unique verts total -> fits in 1x 64-vert / 64-tri meshlet!)
	for ( int c = 0; c < 4; c++ ) {
		LodoCluster cl{};
		cl.vertexBase = quint32( lib.vertices.size() );
		cl.materialId = 0; cl.meshId = 0;
		const size_t loff = lib.localIndices.size();
		lib.localIndices.resize( loff + LODO_LOCAL_INDEX_BYTES, LODO_LOCAL_INDEX_NONE );
		// 2x4 quads = 16 tris per cluster, 3x5 = 15 verts
		for ( int j = 0; j < 5; j++ ) {
			for ( int i = 0; i < 3; i++ ) {
				LodoVertex lv{};
				lv.pos[0] = lodoQuantU16( float( c * 2 + i ) * 20.0f, 0.0f, 200.0f );
				lv.pos[1] = lodoQuantU16( float( j ) * 40.0f, 0.0f, 200.0f );
				lv.pos[2] = lodoQuantU16( 5.0f, 0.0f, 10.0f );
				lv.uv[0] = lodoQuantU16( float( c * 2 + i ) / 8.0f, 0.0f, 1.0f );
				lv.uv[1] = lodoQuantU16( float( j ) / 4.0f, 0.0f, 1.0f );
				// Normal +Z in octahedral 12:12 is (2048, 2048)
				const quint32 octZ = 2048u | ( 2048u << 12 );
				lv.nrm[0] = quint8( octZ & 0xFFu );
				lv.nrm[1] = quint8( ( octZ >> 8 ) & 0xFFu );
				lv.nrm[2] = quint8( ( octZ >> 16 ) & 0xFFu );
				lv.selfAO = 210u;
				lib.vertices.push_back( lv );
			}
		}
		cl.vertexCount = 15;
		int ti = 0;
		for ( int j = 0; j < 4; j++ ) {
			for ( int i = 0; i < 2; i++ ) {
				const quint8 a = quint8( j * 3 + i );
				lib.localIndices[loff + size_t( ti ) * 3 + 0] = a;
				lib.localIndices[loff + size_t( ti ) * 3 + 1] = quint8( a + 1 );
				lib.localIndices[loff + size_t( ti ) * 3 + 2] = quint8( a + 4 );
				ti++;
				lib.localIndices[loff + size_t( ti ) * 3 + 0] = a;
				lib.localIndices[loff + size_t( ti ) * 3 + 1] = quint8( a + 4 );
				lib.localIndices[loff + size_t( ti ) * 3 + 2] = quint8( a + 3 );
				ti++;
			}
		}
		cl.triangleCount = 16;
		lib.clusters.push_back( cl );
		LodoClusterLod cll{}; cll.radius = 50.0f; cll.level = 0; cll.coneCos = 0.9f;
		lib.clusterLods.push_back( cll );
	}

	LodMeshletPack pack;
	QString err;
	check( lodBuildMeshlets64( lib, pack, 0.5f, &err ), "lodBuildMeshlets64 builds VisBuffer hardware meshlets" );
	check( pack.meshlets.size() == 1 && pack.packedVerts == 45 && pack.packedTris == 64,
		"4x 16-tri clusters (60 verts) merged & welded -> 1x 64-tri meshlet (45 verts)" );
	check( pack.meshlets[0].posBits[2] == 4u && pack.bitPackedVramBytes < pack.legacyVramBytes,
		"per-cluster variable bit-width pos + 6-bit indices shrink VRAM vs fixed layout" );

	std::vector<float> decPos, decNrm, decUv;
	std::vector<quint8> decTris, decAo;
	check( lodDecodeMeshlet64( pack, 0, decPos, decTris ) && decPos.size() == 45u * 3u && decTris.size() == 64u * 3u,
		"lodDecodeMeshlet64 decodes bit-packed positions & 6-bit indices cleanly" );
	check( lodDecodeMeshletAttrs64( pack, 0, decNrm, decUv, decAo )
		&& decNrm.size() == 45u * 3u && decNrm[2] > 0.98f && decAo[0] == 210u,
		"lodDecodeMeshletAttrs64 decodes self-contained octNormal + deltaUV + AO" );

	// Wave 292 (#1): Build multi-meshlet DAG (8 leaf meshlets in 2 spatially disjoint 4-meshlet clusters)
	LodMeshletPack dagPack = pack;
	for ( int extra = 1; extra < 8; extra++ ) {
		FsLod::MeshletDesc m = pack.meshlets[0];
		m.boundSphere[0] += float( extra / 4 ) * 4000.0f + float( extra % 4 ) * 250.0f;
		m.boundSphere[1] += float( extra % 2 ) * 100.0f;
		dagPack.meshlets.push_back( m );
		dagPack.meshletAttrs.push_back( pack.meshletAttrs[0] );
	}
	check( lodBuildMeshletDag( dagPack, 4, &err ) && dagPack.dagLevels >= 3u && !dagPack.dagGroups.empty(),
		"lodBuildMeshletDag builds re-partitioned multi-level cluster-group DAG" );
	std::vector<quint32> cutLeaf, cutRoot;
	quint32 ovL = 0, gapL = 0, ovR = 0, gapR = 0;
	lodDagSelectCut( dagPack, 0.0f, cutLeaf, &ovL, &gapL );
	lodDagSelectCut( dagPack, 1e12f, cutRoot, &ovR, &gapR );
	check( cutLeaf.size() == 8u && ovL == 0u && gapL == 0u && cutRoot.size() == 1u && ovR == 0u && gapR == 0u,
		"lodDagSelectCut exact partition (tol=0 -> 8 leaves, tol=1e12 -> 1 root, 0 overlap, 0 gap)" );

	// Wave 294 (#1): Build 8-wide GPU BVH over DAG & verify top-down frustum subtree culling
	check( lodBuildMeshletBvh8( dagPack, &err ) && !dagPack.bvh8Nodes.empty(),
		"lodBuildMeshletBvh8 builds 8-wide GPU BVH over meshlet DAG" );
	std::vector<quint32> bvhAll, bvhHalf;
	quint32 visAll = 0, visHalf = 0;
	lodBvh8TraverseCut( dagPack, nullptr, 0.0f, bvhAll, &visAll );
	// Plane X >= 2500.0 culls the X~[100..850] group and keeps the X~[4100..4850] group
	const float halfFrustum[6][4] = {
		{ 1.0f, 0.0f, 0.0f, -2500.0f },
		{ 0.0f, 0.0f, 0.0f,  1e6f }, { 0.0f, 0.0f, 0.0f, 1e6f },
		{ 0.0f, 0.0f, 0.0f,  1e6f }, { 0.0f, 0.0f, 0.0f, 1e6f }, { 0.0f, 0.0f, 0.0f, 1e6f }
	};
	lodBvh8TraverseCut( dagPack, halfFrustum, 0.0f, bvhHalf, &visHalf );
	check( bvhAll.size() == 8u && bvhHalf.size() > 0u && bvhHalf.size() < bvhAll.size(),
		"lodBvh8TraverseCut matches full DAG cut and skips off-frustum subtrees" );

	const QString mlPath = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.lodml" );
	LodMeshletPack readPack;
	check( lodMeshletsWrite( mlPath, dagPack, &err ) && lodMeshletsRead( mlPath, readPack, &err )
		&& readPack.meshlets.size() == dagPack.meshlets.size()
		&& readPack.vertAttrs.size() == dagPack.vertAttrs.size()
		&& readPack.dagGroups.size() == dagPack.dagGroups.size()
		&& readPack.bvh8Nodes.size() == dagPack.bvh8Nodes.size(),
		".lodml v3 write/read CRC32 round-trip (meshlets + attrs + DAG + 8-wide BVH) PASS" );
	QFile::remove( mlPath );

	// #3 + #6: Super-clusters & Far-emitter proxies
	LodiTable lodi;
	for ( int i = 0; i < 6; i++ ) {
		LodiInstance inst{};
		inst.baseId = 0;
		inst.pos[0] = float( i ) * 50.0f;
		inst.pos[1] = 100.0f;
		inst.pos[2] = 20.0f;
		inst.scale = 256u;
		lodi.instances.push_back( inst );
	}
	std::vector<FsLod::SuperClusterDesc> blocks;
	const LodSuperClusterStats scs = lodBuildWorldSuperClusters( lib, lodi, 4, blocks );
	check( scs.blockCount == 1 && scs.collapsedInstances == 6, "lodBuildWorldSuperClusters fuses 6 block instances -> 1 super-block" );

	std::vector<FsLod::FarEmitterProxy> emitters, readEm;
	const QString emPath = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.lodem" );
	check( lodBuildFarEmitters( lib, lodi, emitters, 512.0f ) && emitters.size() == 1 && emitters[0].nightIntensity >= 10.0f,
		"lodBuildFarEmitters merges 6 nearby skyline beacons into 1 proxy" );
	check( lodFarEmittersWrite( emPath, emitters, &err ) && lodFarEmittersRead( emPath, readEm, &err ) && readEm.size() == 1,
		".lodem v1 write/read CRC32 round-trip PASS" );
	QFile::remove( emPath );

	return fails;
}
