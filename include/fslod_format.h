#pragma once

/*! Shared zero-Qt binary format contract for Fusion Shaders LOD outputs.
 *  Drop-in C++17/20 header shared across:
 *   - FusionSkope (baker & Vulkan 1.2 viewer)
 *   - Fusion Shaders (F4FS.dll D3D12 sidecar runtime)
 *   - Garden Engine (OpenCW Vulkan runtime)
 *
 *  All multi-byte integers are little-endian. All structs are tightly packed
 *  and static_assert-verified for exact wire layout. */

#include <cstdint>

namespace FsLod
{

// ============================================================================
// 1. `.lodo` v10 Phase B Quantized 36-Byte Megabuffer (header 0xF0 / 0xF8)
// ============================================================================

inline constexpr std::uint32_t kLodoVersionMegabuffer = 10u;
inline constexpr std::uint32_t kLodoHeaderOffMegabuffer = 0xF0u;
inline constexpr std::uint32_t kLodoHeaderOffMegabufferBytes = 0xF8u;

inline constexpr std::uint32_t kMegaMagic = 0x4147454Du; // 'M','E','G','A'
inline constexpr std::uint32_t kMegaVersion = 1u;
inline constexpr std::uint32_t kMegaVertexStride = 36u;
inline constexpr std::uint32_t kMegaPageBytes = 65536u;
inline constexpr float kMegaUvRange = 32.0f; // [-32, +32] unorm16

enum MegaPageFlags : std::uint32_t
{
	kMegaPageRootPinned = 1u << 0
};

enum MegaHeaderFlags : std::uint32_t
{
	kMegaFlagMorton = 1u << 0,    //!< clusters sorted in 3D Morton (Z-order) space per level
	kMegaFlagZstdPages = 1u << 1  //!< per-page Zstd compressed vertex+index payload
};

#pragma pack( push, 1 )

//! 36-byte quantized vertex:
//!  - Stream 0 (12 B): unorm16 pos[3] + 6-byte axis-angle TBN (unorm16 angle + oct16 axis)
//!  - Stream 1 (24 B): unorm16 uv0/uv1 (+/-32) + RGBA8 color + sway/selfAO/matFlags/tbnSign + originQ
struct MegaVertex
{
	std::uint16_t pos[3];
	std::uint16_t tbnAngle;
	std::uint16_t tbnAxis[2];
	std::uint16_t uv0[2];
	std::uint16_t uv1[2];
	std::uint8_t color[4];
	std::uint8_t sway;
	std::uint8_t selfAO;
	std::uint8_t matFlags;
	std::uint8_t tbnSign;
	std::uint16_t meshOriginQ[3];
	std::uint16_t reserved;
};

struct MegaPageDesc
{
	std::uint32_t pageId;
	std::uint32_t clusterFirst;
	std::uint32_t clusterCount;
	std::uint32_t vertexFirst;
	std::uint32_t vertexCount;
	std::uint32_t indexFirst;
	std::uint32_t indexCount;
	float pageOrigin[3];
	float pageExtent[3];
	std::uint32_t byteOffset; //!< offset into raw or Zstd compressed page stream
	std::uint32_t byteSize;   //!< compressed byte length when kMegaFlagZstdPages is set
	std::uint32_t flags;      //!< MegaPageFlags
};

struct MegaClusterPage
{
	std::uint32_t selfPageId;
	std::uint32_t childPageId; //!< 0xFFFFFFFF = leaf / same page
	std::uint32_t pageVertexBase;
	std::uint32_t pageIndexBase;
};

struct MegaHeader
{
	std::uint32_t magic;
	std::uint32_t version;
	std::uint32_t vertexStride;
	std::uint32_t pageSizeBytes;
	std::uint32_t pageCount;
	std::uint32_t clusterCount;
	std::uint32_t vertexCount;
	std::uint32_t indexCount;
	std::uint64_t offPageDescs;
	std::uint64_t offClusterPages;
	std::uint64_t offMegaVertices;
	std::uint64_t offMegaIndices;
	std::uint32_t payloadCrc32;
	std::uint32_t flags; //!< MegaHeaderFlags
};

// ============================================================================
// 2. `.lodocc` v3 Conservative Exterior Occluder Container
//    v1: float3 world XYZ (12 B/vert) + uint16 indices
//    v2: uint16 cell-local AABB verts (6 B/vert) + uint16 indices
//    v3: first-use vert reorder + mod-65536 delta uint16 verts + HWM LEB128 varint indices
// ============================================================================

inline constexpr std::uint32_t kLodOccMagic = 0x434F3446u; // 'F','4','O','C'
inline constexpr std::uint32_t kLodOccVersionV1 = 1u;
inline constexpr std::uint32_t kLodOccVersionV2 = 2u;
inline constexpr std::uint32_t kLodOccVersion = 3u;

struct LodOccHeader
{
	std::uint32_t magic;         //!< kLodOccMagic ('F4OC')
	std::uint32_t version;       //!< 1, 2, or 3 (current)
	std::uint32_t cellCount;     //!< number of LodOccCellRecord entries
	std::uint32_t totalVerts;    //!< total vertex count across all cells
	std::uint32_t totalIndices;  //!< total triangle index count across all cells
	std::uint32_t payloadCrc32;  //!< CRC32 over records + vertices + indices
	std::uint32_t totalIdxBytes; //!< v3: exact byte length of varint index stream (0 in v1/v2)
	std::uint32_t reserved;      //!< 0
};

struct LodOccCellRecord
{
	std::int16_t cellX;
	std::int16_t cellY;
	float aabbMin[3];
	float aabbMax[3];
	std::uint32_t firstVert;     //!< vertex index offset into vertex stream
	std::uint32_t vertexCount;   //!< vertex count for this cell
	std::uint32_t firstIdx;      //!< v1/v2: index offset; v3: byte offset into varint index stream
	std::uint32_t indexCount;    //!< triangle index count (3 * triCount)
};

// ============================================================================
// 3. `.lodgeo` v1 Collapse-Map Geomorph Sidecar
// ============================================================================

inline constexpr std::uint32_t kLodGeoMagic = 0x4F45474Cu; // 'L','G','E','O'
inline constexpr std::uint32_t kLodGeoVersion = 1u;

struct LodGeoHeader
{
	std::uint32_t magic;
	std::uint32_t version;
	std::uint32_t vertexCount;
	std::uint32_t payloadCrc32;
};

struct LodGeoDelta
{
	float dx;
	float dy;
	float dz;
	float morphWeight; //!< 0 = root / locked, 1 = full morph toward parent cluster
};

#pragma pack( pop )

static_assert( sizeof( MegaVertex ) == 36, "FsLod::MegaVertex must be 36 bytes" );
static_assert( sizeof( MegaPageDesc ) == 64, "FsLod::MegaPageDesc must be 64 bytes" );
static_assert( sizeof( MegaClusterPage ) == 16, "FsLod::MegaClusterPage must be 16 bytes" );
static_assert( sizeof( MegaHeader ) == 72, "FsLod::MegaHeader must be 72 bytes" );
static_assert( sizeof( LodOccHeader ) == 32, "FsLod::LodOccHeader must be 32 bytes" );
static_assert( sizeof( LodOccCellRecord ) == 44, "FsLod::LodOccCellRecord must be 44 bytes" );
static_assert( sizeof( LodGeoHeader ) == 16, "FsLod::LodGeoHeader must be 16 bytes" );
static_assert( sizeof( LodGeoDelta ) == 16, "FsLod::LodGeoDelta must be 16 bytes" );

// ============================================================================
// 4. Wave 291: Hardware 64-Tri/64-Vert VisBuffer Meshlets + Variable Bit-Pack
// ============================================================================

inline constexpr std::uint32_t kMeshletMagic = 0x544C534Du; // 'M','S','L','T'
inline constexpr std::uint32_t kMeshletVersion = 3u;      // v3: adds Bvh8Node 8-wide GPU traversal tree
inline constexpr std::uint32_t kMeshletVersionV2 = 2u;
inline constexpr std::uint32_t kMeshletVersionV1 = 1u;
inline constexpr std::uint32_t kMeshletMaxVerts = 64u;
inline constexpr std::uint32_t kMeshletMaxTris = 64u;

#pragma pack( push, 1 )

//! 80-byte hardware meshlet descriptor (VisBuffer-ready with materialId + per-cluster bit-pack metadata).
struct MeshletDesc
{
	float boundSphere[4];      //!< xyz = local center, w = radius
	float normalCone[4];       //!< xyz = axis, w = sin(cutoff) (>= 1.0 disables backface cull)
	float aabbMin[3];          //!< per-cluster tight local AABB min
	float quantScale[3];       //!< per-axis dequant step: aabbExtent[k] / ((1 << posBits[k]) - 1)
	std::uint32_t posBitOff;   //!< bit offset into bit-packed local position stream
	std::uint32_t idxBitOff;   //!< bit offset into 6-bit local triangle index stream (18 bits/tri)
	std::uint16_t materialId;  //!< VisBuffer material ID (single indirect/mesh draw across all materials)
	std::uint16_t meshId;      //!< owning .lodo mesh index
	std::uint8_t vertexCount;  //!< <= 64
	std::uint8_t triangleCount;//!< <= 64
	std::uint8_t posBits[3];   //!< per-axis variable bit width (4..16 bits, Nanite-style)
	std::uint8_t lodLevel;     //!< ladder level (0 = finest)
	std::uint16_t flags;       //!< bit 0 = coneOpen, bit 1 = superCluster
	std::uint32_t reserved;    //!< 0 (pads MeshletDesc to 80 bytes / 16-byte GPU stride)
};

//! 32-byte cross-instance world-space HLOD super-cluster block summary (4x4 / 8x8 cells).
struct SuperClusterDesc
{
	std::int16_t blockX;
	std::int16_t blockY;
	std::uint32_t sourceInstances;
	std::uint32_t meshletFirst;
	std::uint32_t meshletCount;
	float boundSphere[4];
};

//! 32-byte distant night skyline emitter proxy (`.lodem` v1).
struct FarEmitterProxy
{
	float worldPos[3];
	float radius;
	float rgb[3];
	float nightIntensity; //!< 0 = always on, > 0 = night-modulated skyline glow
};

//! 32-byte GPU CDLOD / Geometry Clipmap terrain ring descriptor.
struct CdlodRingDesc
{
	std::uint32_t ringIndex;
	std::uint32_t gridDim;     //!< vertices per side (e.g. 65)
	float worldSpacing;        //!< FO4 units per vertex step in this ring
	float halfExtent;          //!< ring half-extent in FO4 units
	float morphStart;          //!< distance where analytical morph begins (0.0)
	float morphEnd;            //!< distance where analytical morph reaches 1.0 (exact coarser grid)
	std::uint32_t flags;
	std::uint32_t reserved;
};

#pragma pack( pop )

static_assert( sizeof( MeshletDesc ) == 80, "FsLod::MeshletDesc must be 80 bytes" );
static_assert( sizeof( SuperClusterDesc ) == 32, "FsLod::SuperClusterDesc must be 32 bytes" );
static_assert( sizeof( FarEmitterProxy ) == 32, "FsLod::FarEmitterProxy must be 32 bytes" );
static_assert( sizeof( CdlodRingDesc ) == 32, "FsLod::CdlodRingDesc must be 32 bytes" );

// ============================================================================
// 5. Wave 292: Re-Partitioned Cluster DAG, Self-Contained Meshlet Attrs,
//    Terrain Error Quadtree (.loderr), Resident Mip-Tail Pack (.lodmt),
//    and 32x32 Octahedral Distant Reflection Probe Grid (.lodprb)
// ============================================================================

inline constexpr std::uint32_t kTerrainErrorMagic = 0x5252454Cu; // 'L','E','R','R'
inline constexpr std::uint32_t kTerrainErrorVersion = 1u;

inline constexpr std::uint32_t kMipTailMagic = 0x50494D4Cu;      // 'L','M','I','P'
inline constexpr std::uint32_t kMipTailVersion = 1u;

inline constexpr std::uint32_t kEnvProbeMagic = 0x4252504Cu;     // 'L','P','R','B'
inline constexpr std::uint32_t kEnvProbeVersion = 2u;            // v2: RGBA8_UNORM (4 B/texel, 2x smaller); v1 = RGBA16F
inline constexpr std::uint32_t kEnvProbeVersionV1 = 1u;

#pragma pack( push, 1 )

//! 8-byte self-contained meshlet vertex attribute (octahedral normal + tangent angle + AO + delta-quantized UV).
struct MeshletVertAttr
{
	std::int8_t octNormal[2];   //!< octahedral-encoded unit normal in [-127..127]
	std::uint8_t tangentAngle;  //!< 0..255 tangent frame rotation around normal (bit 0 = bitangent sign)
	std::uint8_t ao;            //!< 0..255 baked vertex ambient occlusion
	std::uint16_t deltaU;       //!< unorm16 relative to MeshletAttrDesc::uvMin[0] + uvScale[0]
	std::uint16_t deltaV;       //!< unorm16 relative to MeshletAttrDesc::uvMin[1] + uvScale[1]
};

//! 24-byte per-meshlet attribute & DAG linkage descriptor (1:1 with MeshletDesc in `.lodml` v2).
struct MeshletAttrDesc
{
	float uvMin[2];             //!< per-meshlet tight UV min
	float uvScale[2];           //!< per-meshlet UV extent / 65535.0
	std::uint32_t attrFirst;    //!< starting index in MeshletVertAttr[]
	std::uint32_t dagGroupId;   //!< owning DagGroupDesc index (0xFFFFFFFF if leaf/unassigned)
};

//! 32-byte Nanite-style re-partitioned cluster-group DAG node (`.lodml` v2).
//! Groups ~4 child meshlets, locks outer border, simplifies to ~2 parent meshlets,
//! then re-partitions across different seams on the next level for crack-free continuous cuts.
struct DagGroupDesc
{
	std::uint32_t groupId;
	std::uint32_t level;        //!< 0 = finest group, increases toward coarsest root
	std::uint32_t childFirst;   //!< first meshlet index in group's child list (into dagMeshletRefs[])
	std::uint32_t childCount;   //!< number of child meshlets (typically 1..4)
	std::uint32_t parentFirst;  //!< first meshlet index in group's simplified parent list
	std::uint32_t parentCount;  //!< number of parent meshlets (typically 1..2; 0 at root)
	float maxError;             //!< monotonic world-space geometric error (FO4 units)
	float parentError;          //!< parent group error (FLT_MAX at root; guarantees partition cut)
};

//! 32-byte header for `.loderr` v1 adaptive CDLOD terrain geometric error quadtree.
struct TerrainErrorHeader
{
	std::uint32_t magic;        //!< kTerrainErrorMagic ('LERR')
	std::uint32_t version;      //!< kTerrainErrorVersion (1)
	std::int32_t minCellX;      //!< worldspace min cell X
	std::int32_t minCellY;      //!< worldspace min cell Y
	std::uint32_t gridDim;      //!< leaf patch grid dimension (power of 2, e.g. 64 or 128)
	std::uint32_t levelCount;   //!< quadtree mip levels (0 = finest leaf, levelCount-1 = 1x1 root)
	std::uint32_t nodeCount;    //!< total TerrainErrorNode count across all levels
	std::uint32_t crc32;        //!< CRC32 over all TerrainErrorNode bytes
};

//! 16-byte adaptive CDLOD terrain quadtree node (flat patches have maxError ~ 0 and skip subdivision).
struct TerrainErrorNode
{
	float minZ;                 //!< minimum terrain Z inside patch (FO4 units)
	float maxZ;                 //!< maximum terrain Z inside patch (FO4 units)
	float maxError;             //!< exact max vertical deviation if patch skips 1 subdivision level
	std::uint32_t flags;        //!< bit 0 = flat/water-only, bit 1 = has-water
};

//! 24-byte header for `.lodmt` v1 always-resident LOD texture mip-tail pack (all mips <= maxTailDim).
struct MipTailHeader
{
	std::uint32_t magic;        //!< kMipTailMagic ('LMIP')
	std::uint32_t version;      //!< kMipTailVersion (1)
	std::uint32_t entryCount;   //!< number of MipTailEntry records
	std::uint32_t maxTailDim;   //!< maximum mip dimension included (default 64)
	std::uint32_t payloadBytes; //!< total packed DDS mip-tail payload bytes
	std::uint32_t crc32;        //!< CRC32 over entries + payload
};

//! 32-byte entry in `.lodmt` v1 for O(1) path-hash lookup of a texture's resident mip tail.
struct MipTailEntry
{
	std::uint64_t pathHash;     //!< FNV-1a 64-bit hash of lowercased relative texture path
	std::uint32_t dataOffset;   //!< byte offset into payload blob
	std::uint32_t dataSize;     //!< byte size of packed low-mip chain
	std::uint16_t width;        //!< width of largest mip in this tail (<= maxTailDim)
	std::uint16_t height;       //!< height of largest mip in this tail (<= maxTailDim)
	std::uint16_t mipCount;     //!< number of mips stored in this tail
	std::uint16_t arrayLayers;  //!< 1 for 2D texture, N for texture2DArray
	std::uint32_t dxgiFormat;   //!< DXGI_FORMAT (e.g. 71=BC1, 77=BC3, 80=BC4, 98=BC7)
	std::uint32_t flags;        //!< bit 0 = sRGB, bit 1 = hasAlpha
};

//! 48-byte header for `.lodprb` v2 coarse worldspace 32x32 octahedral distant reflection probe grid.
//! v2 stores RGBA8_UNORM octahedral probes (4 B/texel: RGB = [0..2.0] HDR radiance encoded as u8/255 * 2.0,
//! A = sky hit mask 1=sky, 0=blocked); legacy v1 stored RGBA16F (8 B/texel).
//! Full mip chain (32->16->8->4->2->1) for far water, rain puddles, SSR/DXR miss fallback,
//! regional colored bounce GI, and rough specular IBL.
struct EnvProbeGridHeader
{
	std::uint32_t magic;        //!< kEnvProbeMagic ('LPRB')
	std::uint32_t version;      //!< kEnvProbeVersion (2 = RGBA8_UNORM, 1 = RGBA16F)
	float originWorldX;         //!< world X of probe (0,0) center (FO4 units)
	float originWorldY;         //!< world Y of probe (0,0) center (FO4 units)
	float spacingWorld;         //!< world units between adjacent probes (e.g. 8 cells = 32768.0)
	float probeHeightOffset;    //!< height above local terrain Z where probe was sampled (FO4 units)
	std::uint16_t gridW;        //!< probe count along X
	std::uint16_t gridH;        //!< probe count along Y
	std::uint16_t probeDim;     //!< base octahedral width/height (default 32)
	std::uint16_t mipCount;     //!< mip levels per probe (default 6: 32,16,8,4,2,1)
	std::uint32_t texelsPerProbe; //!< sum of dim*dim across all mips (for 32x32 = 1365)
	std::uint32_t flags;        //!< bit 0 = alphaIsSkyMask, bit 1 = hasSkylineSilhouettes
	std::uint32_t payloadBytes; //!< gridW * gridH * texelsPerProbe * (v2 ? 4 : 8)
	std::uint32_t crc32;        //!< CRC32 over payload
};

#pragma pack( pop )

static_assert( sizeof( MeshletVertAttr ) == 8, "FsLod::MeshletVertAttr must be 8 bytes" );
static_assert( sizeof( MeshletAttrDesc ) == 24, "FsLod::MeshletAttrDesc must be 24 bytes" );
static_assert( sizeof( DagGroupDesc ) == 32, "FsLod::DagGroupDesc must be 32 bytes" );
static_assert( sizeof( TerrainErrorHeader ) == 32, "FsLod::TerrainErrorHeader must be 32 bytes" );
static_assert( sizeof( TerrainErrorNode ) == 16, "FsLod::TerrainErrorNode must be 16 bytes" );
static_assert( sizeof( MipTailHeader ) == 24, "FsLod::MipTailHeader must be 24 bytes" );
static_assert( sizeof( MipTailEntry ) == 32, "FsLod::MipTailEntry must be 32 bytes" );
static_assert( sizeof( EnvProbeGridHeader ) == 48, "FsLod::EnvProbeGridHeader must be 48 bytes" );

// ============================================================================
// 6. Wave 294: 8-Wide GPU BVH over Meshlet DAG, 3D Clipmap SDF (.lodsdf),
//    Incremental Dirty-Cell Dependency Manifest (.loddep), and
//    DirectStorage / GDeflate-Compatible 64 KiB Streaming Chunks (.lodds)
// ============================================================================

inline constexpr std::uint32_t kClipmapSdfMagic = 0x4644534Cu;   // 'L','S','D','F'
inline constexpr std::uint32_t kClipmapSdfVersion = 1u;

inline constexpr std::uint32_t kCellDepMagic = 0x5045444Cu;      // 'L','D','E','P'
inline constexpr std::uint32_t kCellDepVersion = 1u;

inline constexpr std::uint32_t kGDeflateStreamMagic = 0x5344444Cu; // 'L','D','D','S'
inline constexpr std::uint32_t kGDeflateStreamVersion = 1u;
inline constexpr std::uint32_t kGDeflateChunkBytes = 65536u;       // 64 KiB DirectStorage tile

#pragma pack( push, 1 )

//! 192-byte 8-wide GPU BVH node over the meshlet DAG (UE5 Nanite-style top-down subtree culling).
//! A single GPU thread tests up to 8 child bounding spheres + max geometric errors in one load.
struct Bvh8Node
{
	float childSphere[8][4];      //!< xyz = center, w = radius (w <= 0 means unused slot)
	float childMaxError[8];       //!< max geometric error inside each child subtree (FLT_MAX for leaves)
	std::uint32_t childRef[8];    //!< bit 31 = 1 -> leaf DagGroupDesc index; bit 31 = 0 -> child Bvh8Node index
};

//! 48-byte header for `.lodsdf` v1 3-clipmap 3D Signed Distance Field (soft overhang shadows + volumetric fog).
//! Stores `clipCount` (default 3) concentric 3D SNORM8 grids (`dimX x dimY x dimZ` int8_t voxels each).
//! Voxel value `s` in [-127..127] decodes to `distFo4 = (s / 127.0f) * maxDistFo4` (negative = inside solid).
struct ClipmapSdfHeader
{
	std::uint32_t magic;          //!< kClipmapSdfMagic ('LSDF')
	std::uint32_t version;        //!< kClipmapSdfVersion (1)
	float centerWorld[3];         //!< worldspace anchor center (FO4 units)
	float baseVoxelSizeFo4;       //!< clipmap 0 voxel step (e.g. 160 u ~ 2.3 m; clip k = base * 4^k)
	std::uint16_t dimX;           //!< voxels along X (default 64)
	std::uint16_t dimY;           //!< voxels along Y (default 64)
	std::uint16_t dimZ;           //!< voxels along Z (default 32)
	std::uint16_t clipCount;      //!< concentric clipmaps (default 3)
	float maxDistMultiplier;      //!< signed distance clamp in voxel widths (default 4.0)
	std::uint32_t payloadBytes;   //!< clipCount * dimX * dimY * dimZ bytes (SNORM8)
	std::uint32_t crc32;          //!< CRC32 over SNORM8 voxel payload
	std::uint32_t reserved;       //!< 0
};

//! 24-byte header for `.loddep` v1 incremental mod-aware dirty-cell dependency manifest.
struct CellDepHeader
{
	std::uint32_t magic;          //!< kCellDepMagic ('LDEP')
	std::uint32_t version;        //!< kCellDepVersion (1)
	std::uint32_t cellCount;      //!< number of CellDepRecord entries (sorted by cellY, cellX)
	std::uint32_t flags;          //!< bit 0 = hasLandHash, bit 1 = hasRefrHash, bit 2 = hasMeshHash
	std::uint64_t worldHash;      //!< aggregate FNV-1a 64-bit hash over all cells
};

//! 32-byte per-cell dependency record (enables 3-second dirty-cell delta rebakes when 1 mod changes).
struct CellDepRecord
{
	std::int16_t cellX;
	std::int16_t cellY;
	std::uint32_t instanceCount;  //!< placed LOD instances in this cell
	std::uint64_t landHash;       //!< FNV-1a hash of cell terrain heights
	std::uint64_t refrHash;       //!< FNV-1a hash of cell placed references (pos/rot/scale/base)
	std::uint64_t meshHash;       //!< FNV-1a hash of referenced LOD mesh geometry/materials
};

//! 32-byte header for `.lodds` v1 DirectStorage / GDeflate-compatible 64 KiB GPU streaming container.
struct GDeflateStreamHeader
{
	std::uint32_t magic;          //!< kGDeflateStreamMagic ('LDDS')
	std::uint32_t version;        //!< kGDeflateStreamVersion (1)
	std::uint32_t chunkSize;      //!< uncompressed tile size (default 65536 B = 64 KiB)
	std::uint32_t chunkCount;     //!< number of independent 64 KiB streaming chunks
	std::uint64_t rawTotalBytes;  //!< exact uncompressed source byte length
	std::uint32_t compTotalBytes; //!< total compressed payload bytes
	std::uint32_t crc32;          //!< CRC32 over GDeflateChunkDesc[] + compressed payload
};

//! 24-byte per-chunk descriptor for independent GPU / DirectStorage 64 KiB decompression.
struct GDeflateChunkDesc
{
	std::uint32_t compOffset;     //!< byte offset into compressed payload blob
	std::uint32_t compSize;       //!< compressed byte size (== rawSize when uncompressed fallback)
	std::uint32_t rawSize;        //!< uncompressed byte size (<= 65536)
	std::uint32_t rawCrc32;       //!< CRC32 of uncompressed 64 KiB chunk (for lock-free verification)
	std::uint16_t codec;          //!< 0 = raw, 1 = Zstd-64K, 2 = GDeflate-32stream
	std::uint16_t flags;          //!< bit 0 = gpuDecompressible
	std::uint32_t reserved;       //!< 0
};

#pragma pack( pop )

static_assert( sizeof( Bvh8Node ) == 192, "FsLod::Bvh8Node must be 192 bytes" );
static_assert( sizeof( ClipmapSdfHeader ) == 48, "FsLod::ClipmapSdfHeader must be 48 bytes" );
static_assert( sizeof( CellDepHeader ) == 24, "FsLod::CellDepHeader must be 24 bytes" );
static_assert( sizeof( CellDepRecord ) == 32, "FsLod::CellDepRecord must be 32 bytes" );
static_assert( sizeof( GDeflateStreamHeader ) == 32, "FsLod::GDeflateStreamHeader must be 32 bytes" );
static_assert( sizeof( GDeflateChunkDesc ) == 24, "FsLod::GDeflateChunkDesc must be 24 bytes" );

// ============================================================================
// 7. Wave 295: Single-File 4096-Aligned LOD Archive (.lodpak v1)
//    Base + Delta Overlay + Loose-File Override (MO2 USVFS & DirectStorage ready)
// ============================================================================

inline constexpr std::uint32_t kLodPakMagic = 0x4B41504Cu;   // 'L','P','A','K'
inline constexpr std::uint32_t kLodPakVersion = 1u;
inline constexpr std::uint32_t kLodPakPageAlign = 4096u;

#pragma pack( push, 1 )

//! 32-byte header for `.lodpak` v1 (4096-byte page-aligned entries for zero-copy mmap / DirectStorage).
struct LodPakHeader
{
	std::uint32_t magic;          //!< kLodPakMagic ('LPAK')
	std::uint32_t version;        //!< kLodPakVersion (1)
	std::uint32_t entryCount;     //!< number of LodPakEntry records (sorted by pathHash)
	std::uint32_t flags;          //!< bit 0 = geometry/sidecars, bit 1 = textures, bit 2 = deltaOverlay
	std::uint64_t namesOffset;    //!< byte offset to UTF-8 relative path name table
	std::uint32_t namesBytes;     //!< byte length of UTF-8 name table
	std::uint32_t tocCrc32;       //!< CRC32 over LodPakEntry[] + name table
};

//! 40-byte entry in `.lodpak` v1 (4096-byte aligned dataOffset for OS page-cache / DirectStorage).
struct LodPakEntry
{
	std::uint64_t pathHash;       //!< FNV-1a 64-bit hash of lowercased forward-slash relative path
	std::uint64_t dataOffset;     //!< 4096-byte aligned offset into file
	std::uint64_t dataSize;       //!< exact byte length of entry payload
	std::uint32_t dataCrc32;      //!< CRC32 of entry payload
	std::uint32_t nameOffset;     //!< offset into UTF-8 name table
	std::uint32_t nameLength;     //!< byte length of UTF-8 relative path
	std::uint32_t flags;          //!< bit 0 = compressed, bit 1 = tombstone (deleted in delta overlay)
};

#pragma pack( pop )

static_assert( sizeof( LodPakHeader ) == 32, "FsLod::LodPakHeader must be 32 bytes" );
static_assert( sizeof( LodPakEntry ) == 40, "FsLod::LodPakEntry must be 40 bytes" );

// ============================================================================
// 8. Wave 297: Unified 3-File Tagged-Section Container (.fslod v1)
//    Consolidates 12+ sidecars into 3 logical 4096-aligned files with ONE reader:
//      1) <ws>.world.fslod  (LODL + LERR + LSDF + LPRB)
//      2) <ws>.geom.fslod   (LOMD metadata + MSLT 64-tri meshlets/DAG/BVH8 + LGEO, 0 dup 16-tri verts)
//      3) <ws>.place.fslod  (LODI + LOCC + LOEM + LDEP)
// ============================================================================

inline constexpr std::uint32_t kBundleMagic = 0x444C5346u;   // 'F','S','L','D'
inline constexpr std::uint32_t kBundleVersion = 1u;

inline constexpr std::uint32_t kBundleKindWorld = 0u;
inline constexpr std::uint32_t kBundleKindGeom  = 1u;
inline constexpr std::uint32_t kBundleKindPlace = 2u;

inline constexpr std::uint32_t kTagLodl = 0x4C444F4Cu; // 'LODL'
inline constexpr std::uint32_t kTagLerr = 0x5252454Cu; // 'LERR'
inline constexpr std::uint32_t kTagLsdf = 0x4644534Cu; // 'LSDF'
inline constexpr std::uint32_t kTagLprb = 0x4252504Cu; // 'LPRB'
inline constexpr std::uint32_t kTagLomd = 0x444D4F4Cu; // 'LOMD' (compact .lodo materials+bases metadata, no dup 16-tri verts)
inline constexpr std::uint32_t kTagMslt = 0x544C534Du; // 'MSLT' (.lodml v3 meshlets + 8B attrs + DAG + BVH8)
inline constexpr std::uint32_t kTagLgeo = 0x4F45474Cu; // 'LGEO' (.lodgeo geomorph deltas)
inline constexpr std::uint32_t kTagLodi = 0x49444F4Cu; // 'LODI'
inline constexpr std::uint32_t kTagLocc = 0x43434F4Cu; // 'LOCC' (.lodocc exterior occluders)
inline constexpr std::uint32_t kTagLoem = 0x4D454F4Cu; // 'LOEM' (.lodem distant skyline emitters)
inline constexpr std::uint32_t kTagLdep = 0x5045444Cu; // 'LDEP' (.loddep dirty-cell dependency manifest)

inline constexpr std::uint32_t kSectionFlagZstd = 1u << 0;        //!< section payload is Zstd-compressed
inline constexpr std::uint32_t kSectionFlagTranspose16 = 1u << 1; //!< 16-bit even/odd byte-plane transpose applied before Zstd

inline constexpr std::uint32_t kFarEmitterMagic = 0x4D45444Cu;    // 'L','D','E','M' (inner .lodem file magic)

#pragma pack( push, 1 )

//! 12-byte header of the compact `LOMD` section inside `<ws>.geom.fslod`.
//! Followed immediately by `matCount * LodoMaterial`, `baseCount * LodoBase`, and `strBytes` UTF-8 strings.
struct LomdHeader
{
	std::uint32_t matCount;
	std::uint32_t baseCount;
	std::uint32_t strBytes;
};

//! 40-byte file header for `.lodml` v1/v2/v3 meshlet packs (followed by V2Ext on v2+, V3Ext on v3+).
struct MeshletFileHeader
{
	std::uint32_t magic;          //!< kMeshletMagic ('MSLT')
	std::uint32_t version;        //!< 1, 2, or 3
	std::uint32_t meshletCount;
	std::uint32_t posStreamBytes;
	std::uint32_t idxStreamBytes;
	std::uint32_t sourceClusters;
	std::uint32_t packedVerts;
	std::uint32_t packedTris;
	std::uint32_t payloadCrc32;
	std::uint32_t reserved;
};

struct MeshletFileV2Ext
{
	std::uint32_t vertAttrCount;
	std::uint32_t dagGroupCount;
	std::uint32_t dagRefCount;
	std::uint32_t dagLevels;
};

struct MeshletFileV3Ext
{
	std::uint32_t bvh8NodeCount;
	std::uint32_t reserved;
};

//! 16-byte file header for `.lodem` v1 distant skyline emitters (packed under `LOEM` in `.place.fslod`).
struct FarEmitterFileHeader
{
	std::uint32_t magic;          //!< kFarEmitterMagic ('LDEM')
	std::uint32_t version;        //!< 1
	std::uint32_t count;          //!< number of FarEmitterProxy records
	std::uint32_t payloadCrc32;   //!< CRC32 over FarEmitterProxy[]
};

//! 24-byte unified header for all 3 `.fslod` worldspace files (ONE reader for F4FS.dll).
struct TaggedBundleHeader
{
	std::uint32_t magic;          //!< kBundleMagic ('FSLD')
	std::uint32_t version;        //!< kBundleVersion (1)
	std::uint32_t bundleKind;     //!< 0 = WorldField, 1 = Geometry, 2 = Placements
	std::uint32_t sectionCount;   //!< number of TaggedSectionEntry records
	std::uint32_t flags;          //!< bit 0 = 4096-byte aligned sections
	std::uint32_t tocCrc32;       //!< CRC32 over TaggedSectionEntry[]
};

//! 32-byte tagged section entry inside a `.fslod` container.
struct TaggedSectionEntry
{
	std::uint32_t tag;            //!< 4CC section identifier (e.g. 'LODL', 'MSLT', 'LOCC')
	std::uint32_t flags;          //!< bit 0 = kSectionFlagZstd, bit 1 = kSectionFlagTranspose16
	std::uint64_t dataOffset;     //!< 4096-byte aligned offset into file
	std::uint64_t dataSize;       //!< stored byte length on disk (compressed if bit 0 set)
	std::uint32_t dataCrc32;      //!< CRC32 of uncompressed raw section payload
	std::uint32_t rawSize;        //!< uncompressed byte length (== dataSize when uncompressed)
};

#pragma pack( pop )

static_assert( sizeof( LomdHeader ) == 12, "FsLod::LomdHeader must be 12 bytes" );
static_assert( sizeof( MeshletFileHeader ) == 40, "FsLod::MeshletFileHeader must be 40 bytes" );
static_assert( sizeof( MeshletFileV2Ext ) == 16, "FsLod::MeshletFileV2Ext must be 16 bytes" );
static_assert( sizeof( MeshletFileV3Ext ) == 8, "FsLod::MeshletFileV3Ext must be 8 bytes" );
static_assert( sizeof( FarEmitterFileHeader ) == 16, "FsLod::FarEmitterFileHeader must be 16 bytes" );
static_assert( sizeof( TaggedBundleHeader ) == 24, "FsLod::TaggedBundleHeader must be 24 bytes" );
static_assert( sizeof( TaggedSectionEntry ) == 32, "FsLod::TaggedSectionEntry must be 32 bytes" );

} // namespace FsLod
