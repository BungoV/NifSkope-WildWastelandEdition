#pragma once

#include <QByteArray>
#include <QString>
#include <QtGlobal>
#include <vector>

struct LodoLibrary;

/*! Phase B (§10.2 #2/#3): 36-byte quantized megabuffer + 6-byte axis-angle TBN
 *  + 64 KiB page-pool alignment for `.lodo` v10 (LODO_VERSION_MEGABUFFER).
 *
 *  Vertex layout (36 bytes total, 25% smaller than 48 B uncompressed):
 *   - Stream 0 (12 B, 40% less depth/shadow/Hi-Z bandwidth than 20 B):
 *       pos[3]      : 3 x unorm16 local XYZ inside mesh/page AABB (6 B)
 *       tbnAngle    : 1 x unorm16 TBN roll angle in [0, 2*pi)     (2 B)
 *       tbnAxis[2]  : 2 x unorm16 oct-encoded unit normal axis    (4 B)
 *   - Stream 1 (24 B, compressed shading attributes):
 *       uv0[2]      : 2 x unorm16 primary UV over [-32, +32]      (4 B)
 *       uv1[2]      : 2 x unorm16 secondary UV over [-32, +32]    (4 B)
 *       color[4]    : RGBA8 vertex color                          (4 B)
 *       sway        : u8 tree sway weight                         (1 B)
 *       selfAO      : u8 self-occlusion                           (1 B)
 *       matFlags    : u8 alpha/two-sided/tree/emissive flags      (1 B)
 *       tbnSign     : u8 tangent handedness (0 = RH, 1 = LH)      (1 B)
 *       meshOriginQ : 3 x unorm16 snapped tile-local origin       (6 B)
 *       reserved    : u16 (0)                                     (2 B)
 */

constexpr quint32 LODO_MEGA_MAGIC = 0x4147454DU; // 'M','E','G','A'
constexpr quint32 LODO_MEGA_VERSION = 1;
constexpr quint32 LODO_MEGA_VERTEX_STRIDE = 36;
constexpr quint32 LODO_MEGA_PAGE_BYTES = 65536;
constexpr float LODO_MEGA_UV_RANGE = 32.0f;      // [-32, +32]

enum LodoMegaPageFlags : quint32 {
	LODO_MEGA_PAGE_ROOT_PINNED = 1u
};

enum LodoMegaHeaderFlags : quint32 {
	LODO_MEGA_FLAG_MORTON = 1u,     //!< clusters sorted in 3D Morton (Z-order) space per level before 64 KiB paging
	LODO_MEGA_FLAG_ZSTD_PAGES = 2u  //!< per-page Zstd compressed vertex+index payload in offMegaVertices..EOF
};

#pragma pack( push, 1 )

struct LodoMegaVertex {
	quint16 pos[3];         // 6 B
	quint16 tbnAngle;       // 2 B  \__ 6-byte axis-angle TBN
	quint16 tbnAxis[2];     // 4 B  /
	quint16 uv0[2];         // 4 B  unorm16 over [-32, +32]
	quint16 uv1[2];         // 4 B  unorm16 over [-32, +32]
	quint8 color[4];        // 4 B  RGBA8
	quint8 sway;            // 1 B
	quint8 selfAO;          // 1 B
	quint8 matFlags;        // 1 B
	quint8 tbnSign;         // 1 B
	quint16 meshOriginQ[3]; // 6 B
	quint16 reserved;       // 2 B
};

struct LodoMegaPageDesc {
	quint32 pageId;
	quint32 clusterFirst;
	quint32 clusterCount;
	quint32 vertexFirst;
	quint32 vertexCount;
	quint32 indexFirst;
	quint32 indexCount;
	float pageOrigin[3];
	float pageExtent[3];
	quint32 byteOffset;
	quint32 byteSize;
	quint32 flags;
};

struct LodoMegaClusterPage {
	quint32 selfPageId;
	quint32 childPageId;
	quint32 pageVertexBase;
	quint32 pageIndexBase;
};

struct LodoMegaHeader {
	quint32 magic;
	quint32 version;
	quint32 vertexStride;
	quint32 pageSizeBytes;
	quint32 pageCount;
	quint32 clusterCount;
	quint32 vertexCount;
	quint32 indexCount;
	quint64 offPageDescs;
	quint64 offClusterPages;
	quint64 offMegaVertices;
	quint64 offMegaIndices;
	quint32 payloadCrc32;
	quint32 flags;                  //!< LodoMegaHeaderFlags (0 = raw v1, bit 0 = Morton, bit 1 = Zstd pages)
};

#pragma pack( pop )

static_assert( sizeof( LodoMegaVertex ) == 36, "LodoMegaVertex must be 36 bytes" );
static_assert( sizeof( LodoMegaPageDesc ) == 64, "LodoMegaPageDesc must be 64 bytes" );
static_assert( sizeof( LodoMegaClusterPage ) == 16, "LodoMegaClusterPage must be 16 bytes" );
static_assert( sizeof( LodoMegaHeader ) == 72, "LodoMegaHeader must be 72 bytes" );

struct LodoMegabufferStats {
	quint32 pageCount = 0;
	quint32 rootPinnedPages = 0;
	quint32 clusterCount = 0;
	quint32 vertexCount = 0;
	quint32 indexCount = 0;
	quint64 uncompressedBytes = 0;
	quint64 totalBytes = 0;
	bool mortonSorted = false;
	bool zstdCompressed = false;
};

//! 3D 10-bit Morton (Z-order) spatial key for page locality.
quint32 lodoMorton3D( quint32 x10, quint32 y10, quint32 z10 );

//! Quantize/dequantize UV over [-32, +32] into unorm16.
quint16 lodoMegaPackUv( float u );
float lodoMegaUnpackUv( quint16 q );

//! Pack/unpack 6-byte axis-angle TBN (oct16 normal + unorm16 tangent roll angle + handedness).
void lodoMegaPackTbn( const float n[3], const float t[3], bool flipHanded,
	quint16 outAxis[2], quint16 & outAngle, quint8 & outSign );
void lodoMegaUnpackTbn( const quint16 inAxis[2], quint16 inAngle, quint8 inSign,
	float outN[3], float outT[3], bool * outFlip );

//! Build the serialized Phase B 36-byte quantized megabuffer blob from an existing LodoLibrary.
//! By default enables 3D Morton spatial page packing + per-page Zstd compression.
bool lodoMegabufferBuild( const LodoLibrary & lib, QByteArray & blobOut,
	LodoMegabufferStats * statsOut = nullptr, QString * errorOut = nullptr,
	bool compressPages = true );

//! Decompress (or extract) a single 64 KiB streaming page's vertices and 16-bit indices on demand.
bool lodoMegabufferDecompressPage( const QByteArray & blob, quint32 pageId,
	std::vector<LodoMegaVertex> & outVerts, std::vector<quint16> & outIndices,
	QString * errorOut = nullptr );

//! Validate and inspect a serialized Phase B megabuffer blob (checks magic, version, stride, bounds, CRC32).
bool lodoMegabufferValidate( const QByteArray & blob, quint32 expectedClusters, quint32 expectedVertices,
	LodoMegabufferStats * statsOut = nullptr, QString * errorOut = nullptr );

//! Self-test gate (invoked via megabuffer-selftest and lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodMegabufferRunSelfTest( QString & logOut );
