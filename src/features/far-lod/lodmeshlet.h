#pragma once

#include "include/fslod_format.h"

#include <QByteArray>
#include <QString>
#include <QtGlobal>
#include <vector>

struct LodoLibrary;
struct LodiHeader;
struct LodiTable;

/*! Wave 291: AAA Hardware Meshlet + Nanite-Style Bit-Pack + World Super-Clusters + Far Emitters
 *  Covers:
 *   #1  64-tri / 64-vert hardware meshlets (RTX mesh-shader native, 4x fewer headers)
 *   #2  Per-cluster variable bit-width position quantization + 6-bit local triangle indices (2-2.5x less VRAM)
 *   #3  Cross-instance world-space HLOD super-clusters (collapses dense urban blocks like Downtown Boston)
 *   #4  VisBuffer-ready meshlet descriptors carrying materialId directly in each header
 *   #6  Distant night skyline far-emitter proxy baker (`.lodem` v1) */

struct LodMeshletPack {
	std::vector<FsLod::MeshletDesc> meshlets;
	std::vector<FsLod::MeshletAttrDesc> meshletAttrs; //!< Wave 292 (#2): 1:1 with meshlets
	std::vector<FsLod::MeshletVertAttr> vertAttrs;    //!< Wave 292 (#2): 8 B/vert (octNrm + tan + AO + deltaUV)
	std::vector<FsLod::DagGroupDesc> dagGroups;       //!< Wave 292 (#1): Nanite-style re-partitioned DAG groups
	std::vector<quint32> dagMeshletRefs;              //!< Wave 292 (#1): child/parent meshlet index lists
	std::vector<FsLod::Bvh8Node> bvh8Nodes;           //!< Wave 294 (#1): 8-wide GPU BVH over DAG groups (root = 0)
	std::vector<quint8> posBitStream;    //!< variable bit-width local XYZ positions (4..16 bits/axis)
	std::vector<quint8> idxBitStream;    //!< 6-bit local vertex indices (18 bits/tri vs 48 bits/tri)
	quint32 sourceClusters = 0;
	quint32 sourceVerts = 0;
	quint32 packedVerts = 0;
	quint32 packedTris = 0;
	quint32 dagLevels = 0;               //!< Wave 292 (#1): max DAG hierarchy depth built
	quint64 legacyVramBytes = 0;         //!< fixed 36 B verts + 16-bit indices
	quint64 bitPackedVramBytes = 0;      //!< bit-packed pos + 6-bit indices + 8 B self-contained attrs
};

//! Repack a LodoLibrary's 16-tri clusters into 64-tri / 64-vert VisBuffer hardware meshlets
//! with per-cluster variable bit-width position quantization (`targetPrecisionFo4` default 0.5 u ~ 7 mm)
//! and self-contained 8-byte vertex attributes (octahedral normal + tangent + AO + delta-quantized UV).
bool lodBuildMeshlets64( const LodoLibrary & lib, LodMeshletPack & outPack,
	float targetPrecisionFo4 = 0.5f, QString * errorOut = nullptr );

//! Wave 292 (#1): Build a Nanite-style re-partitioned cluster-group DAG over `pack`'s level-0 meshlets:
//! groups ~4 adjacent meshlets, locks outer borders, simplifies interior into parent meshlets,
//! re-partitions across different seams on the next level, and enforces monotonic parentError.
bool lodBuildMeshletDag( LodMeshletPack & pack, int maxLevels = 4, QString * errorOut = nullptr );

//! Wave 292 (#1): Evaluate a continuous error-bounded DAG cut (guarantees overlap == 0, gap == 0).
void lodDagSelectCut( const LodMeshletPack & pack, float worldErrorTol,
	std::vector<quint32> & outMeshlets, quint32 * overlapOut = nullptr, quint32 * gapOut = nullptr );

//! Wave 294 (#1): Build an 8-wide GPU BVH over `pack.dagGroups` for O(log8 N) top-down frustum + error culling.
bool lodBuildMeshletBvh8( LodMeshletPack & pack, QString * errorOut = nullptr );

//! Wave 294 (#1): Top-down 8-wide BVH traversal against 6 inward frustum planes (`planes[6][4]`, optional)
//! and `worldErrorTol`. Reports `nodesVisitedOut` to prove subtree skipping.
void lodBvh8TraverseCut( const LodMeshletPack & pack, const float frustumPlanes[6][4],
	float worldErrorTol, std::vector<quint32> & outMeshlets, quint32 * nodesVisitedOut = nullptr );

//! Decode one meshlet's local vertex positions & triangle indices from the bitstreams (for verification/CPU preview).
bool lodDecodeMeshlet64( const LodMeshletPack & pack, size_t meshletIdx,
	std::vector<float> & outPosXyz, std::vector<quint8> & outTris );

//! Wave 292 (#2): Decode one meshlet's self-contained vertex attributes (octahedral normal XYZ, UV, AO).
bool lodDecodeMeshletAttrs64( const LodMeshletPack & pack, size_t meshletIdx,
	std::vector<float> & outNrmXyz, std::vector<float> & outUv, std::vector<quint8> & outAo );

//! Serialize / validate CRC32-verified `.lodml` v2 hardware meshlet container (reads both v1 and v2).
bool lodMeshletsWrite( const QString & outPath, const LodMeshletPack & pack, QString * errorOut = nullptr );
bool lodMeshletsRead( const QString & inPath, LodMeshletPack & outPack, QString * errorOut = nullptr );

//! #3: Fuse spatially adjacent small/medium `.lodi` placements into `blockCells x blockCells`
//! world-space HLOD super-cluster blocks (collapsing dense urban kit pieces).
struct LodSuperClusterStats {
	quint32 totalInstances = 0;
	quint32 collapsedInstances = 0;
	quint32 blockCount = 0;
	quint32 superMeshletCount = 0;
};
LodSuperClusterStats lodBuildWorldSuperClusters( const LodoLibrary & lib, const LodiTable & lodi,
	int blockCells, std::vector<FsLod::SuperClusterDesc> & outBlocks, const LodiHeader * lodiHdr = nullptr );

//! #6: Extract merged distant night skyline far-emitter proxies from emissive `.lodo` materials x `.lodi` instances.
bool lodBuildFarEmitters( const LodoLibrary & lib, const LodiTable & lodi,
	std::vector<FsLod::FarEmitterProxy> & outEmitters, float mergeCellFo4 = 512.0f, const LodiHeader * lodiHdr = nullptr );
bool lodFarEmittersWrite( const QString & outPath, const std::vector<FsLod::FarEmitterProxy> & emitters, QString * errorOut = nullptr );
bool lodFarEmittersRead( const QString & inPath, std::vector<FsLod::FarEmitterProxy> & outEmitters, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodMeshletRunSelfTest( QString & logOut );
