#pragma once

#include "include/fslod_format.h"

#include <QByteArray>
#include <QString>
#include <QtGlobal>
#include <vector>

struct LodoLibrary;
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
	std::vector<quint8> posBitStream;    //!< variable bit-width local XYZ positions (4..16 bits/axis)
	std::vector<quint8> idxBitStream;    //!< 6-bit local vertex indices (18 bits/tri vs 48 bits/tri)
	quint32 sourceClusters = 0;
	quint32 sourceVerts = 0;
	quint32 packedVerts = 0;
	quint32 packedTris = 0;
	quint64 legacyVramBytes = 0;         //!< fixed 36 B verts + 16-bit indices
	quint64 bitPackedVramBytes = 0;      //!< meshlet headers + bit-packed pos + 6-bit indices
};

//! Repack a LodoLibrary's 16-tri clusters into 64-tri / 64-vert VisBuffer hardware meshlets
//! with per-cluster variable bit-width position quantization (`targetPrecisionFo4` default 0.5 u ~ 7 mm).
bool lodBuildMeshlets64( const LodoLibrary & lib, LodMeshletPack & outPack,
	float targetPrecisionFo4 = 0.5f, QString * errorOut = nullptr );

//! Decode one meshlet's local vertex positions & triangle indices from the bitstreams (for verification/CPU preview).
bool lodDecodeMeshlet64( const LodMeshletPack & pack, size_t meshletIdx,
	std::vector<float> & outPosXyz, std::vector<quint8> & outTris );

//! Serialize / validate CRC32-verified `.lodml` v1 hardware meshlet container.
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
	int blockCells, std::vector<FsLod::SuperClusterDesc> & outBlocks );

//! #6: Extract merged distant night skyline far-emitter proxies from emissive `.lodo` materials x `.lodi` instances.
bool lodBuildFarEmitters( const LodoLibrary & lib, const LodiTable & lodi,
	std::vector<FsLod::FarEmitterProxy> & outEmitters, float mergeCellFo4 = 512.0f );
bool lodFarEmittersWrite( const QString & outPath, const std::vector<FsLod::FarEmitterProxy> & emitters, QString * errorOut = nullptr );
bool lodFarEmittersRead( const QString & inPath, std::vector<FsLod::FarEmitterProxy> & outEmitters, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodMeshletRunSelfTest( QString & logOut );
