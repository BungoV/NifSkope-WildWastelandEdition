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
// 2. `.lodocc` v1 Conservative Exterior Occluder Container
// ============================================================================

inline constexpr std::uint32_t kLodOccMagic = 0x43434F4Cu; // 'L','O','C','C'
inline constexpr std::uint32_t kLodOccVersion = 1u;

struct LodOccHeader
{
	std::uint32_t magic;
	std::uint32_t version;
	std::uint32_t cellCount;
	std::uint32_t headerCrc32;
	std::uint32_t payloadCrc32;
	std::uint32_t reserved;
};

struct LodOccCellRecord
{
	std::int16_t cellX;
	std::int16_t cellY;
	std::uint32_t vertexCount;
	std::uint32_t indexCount;
	float aabbMin[3];
	float aabbMax[3];
	std::uint64_t offVertices; //!< float3 world XYZ
	std::uint64_t offIndices;  //!< uint16 triangle indices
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
static_assert( sizeof( LodOccHeader ) == 24, "FsLod::LodOccHeader must be 24 bytes" );
static_assert( sizeof( LodOccCellRecord ) == 52, "FsLod::LodOccCellRecord must be 52 bytes" );
static_assert( sizeof( LodGeoHeader ) == 16, "FsLod::LodGeoHeader must be 16 bytes" );
static_assert( sizeof( LodGeoDelta ) == 16, "FsLod::LodGeoDelta must be 16 bytes" );

} // namespace FsLod
