#pragma once

#include "include/fslod_format.h"

#include <QString>
#include <QtGlobal>
#include <vector>

struct LodoLibrary;
struct LodiHeader;
struct LodiTable;

/*! Wave 294 (#2): Global / Clipmap 3D Signed Distance Field (`.lodsdf` v1)
 *  UE5 Lumen Global SDF / Metro / Cyberpunk style:
 *   - 3 concentric 3D SNORM8 clipmaps (default 64x64x32 each = 384 KB total!)
 *   - Encodes signed distance to terrain + watertight LOD buildings/bridges/overpasses
 *   - Enables 1-ray soft shadows under overpasses & bridges, volumetric fog/godray occlusion,
 *     and cheap far-field GI/AO on ALL GPUs (including non-RT GTX 10/16 & Steam Deck). */

struct LodClipmapSdf {
	FsLod::ClipmapSdfHeader header{};
	std::vector<qint8> voxels; //!< [clip * dimX*dimY*dimZ + z*dimX*dimY + y*dimX + x]
	quint32 solidVoxels = 0;
	quint32 buildingVoxels = 0;
};

struct LodSdfConfig {
	bool autoCenter = true;          //!< Wave 299: auto-center on .lodl worldspace bounds & median Z
	float centerX = 0.0f;
	float centerY = 0.0f;
	float centerZ = 1024.0f;
	float baseVoxelSizeFo4 = 256.0f; //!< clip 0: 256 u (~3.6 m), clip 1: 1024 u, clip 2: 4096 u
	int dimX = 64;
	int dimY = 64;
	int dimZ = 32;
	int clipCount = 3;
	float maxDistMultiplier = 4.0f;
};

//! Bake a 3-clipmap 3D Signed Distance Field from `.lodl` terrain (+ optional `.lodo`/`.lodi` buildings/overpasses).
bool lodSdfBake( const QString & lodlPath, const LodoLibrary * optLodo, const LodiTable * optLodi,
	const LodSdfConfig & cfg, LodClipmapSdf & outSdf, QString * errorOut = nullptr,
	const LodiHeader * optLodiHdr = nullptr );

//! Sample world-space signed distance (FO4 units, negative = inside solid) from the finest covering clipmap.
float lodSdfSample( const LodClipmapSdf & sdf, float wx, float wy, float wz );

//! Sphere-trace soft shadow factor in [0..1] (0 = fully shadowed under overhang/building, 1 = sunlit).
float lodSdfTraceSoftShadow( const LodClipmapSdf & sdf, float ox, float oy, float oz,
	float dx, float dy, float dz, float maxDistFo4 = 16384.0f, float kSoftness = 8.0f );

//! Serialize / validate CRC32-verified `.lodsdf` v1 container.
bool lodSdfWrite( const QString & outPath, const LodClipmapSdf & sdf, QString * errorOut = nullptr );
bool lodSdfRead( const QString & inPath, LodClipmapSdf & outSdf, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodSdfRunSelfTest( QString & logOut );
