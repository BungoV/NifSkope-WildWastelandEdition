#ifndef LODHFILE_H
#define LODHFILE_H

#include <cstdint>
#include <vector>

#include <QString>

constexpr std::uint32_t kLodhMagic = 0x48444F4Cu; // "LODH"
constexpr std::uint32_t kLodhVersion = 1u;
constexpr std::uint32_t kLodhFlagHasEmissive = 1u << 0;
constexpr std::uint32_t kLodhFlagHasPbrm     = 1u << 1;
constexpr std::uint32_t kLodhFlagHasSkyVis   = 1u << 2;
constexpr std::uint32_t kLodhFlagHasLightDots = 1u << 3;
constexpr std::uint32_t kLodhFlagMergedTerrain = 1u << 4;
constexpr std::uint32_t kLodhFlagsKnown      = kLodhFlagHasEmissive | kLodhFlagHasPbrm | kLodhFlagHasSkyVis | kLodhFlagHasLightDots | kLodhFlagMergedTerrain;
constexpr std::uint32_t kLodhPathAbsent      = 0xFFFFFFFFu;
constexpr std::uint64_t kLodhPayloadAlign    = 4096u;

#pragma pack(push, 1)
struct LodhVertex {
	float pos[3];         // chunk-local float32 position (worldPos = pos + chunkOrigin)
	std::uint16_t uv[2];  // unorm16 [0..65535] -> [0..1]
	std::uint8_t nrm[3];  // octahedral 12:12 signed normal
	std::uint8_t tang;    // 7-bit tangent roll + bit 7 handedness (1 = bitangent flipped)
	std::uint8_t ao;      // 0..255 vertex AO
	std::uint8_t pad[3];  // 0
};
static_assert( sizeof( LodhVertex ) == 24, "LodhVertex must be 24 bytes" );

struct LodhGroup {
	std::uint64_t xespKey;    // 0 = static geometry, non-zero = XESP quest enable-parent key
	std::uint32_t firstIndex;
	std::uint32_t indexCount;
	float boundSphere[4];     // chunk-local cx, cy, cz, radius
};
static_assert( sizeof( LodhGroup ) == 32, "LodhGroup must be 32 bytes" );

struct LodhLightDot {
	float pos[3];         // chunk-local position (worldPos = pos + chunkOrigin)
	float radius;         // world radius (clamped >= 32)
	std::uint8_t rgb[3];  // sRGB-ish normalized color [0..255]
	std::uint8_t flags;   // bit0 = nightOnly (1=streetlamp/spot), bit1 = spotlight, bit2 = heroFloodlight
	float intensity;      // linear fade/intensity
};
static_assert( sizeof( LodhLightDot ) == 24, "LodhLightDot must be 24 bytes" );

struct LodhHeader {
	std::uint32_t magic;
	std::uint32_t version;
	std::uint32_t flags;
	std::uint32_t headerCrc32;   // zlib CRC-32 over bytes [0x10..0xFF]
	std::int32_t  dim;           // 8, 16, 32
	std::int32_t  cx;            // chunk X cell
	std::int32_t  cy;            // chunk Y cell
	std::uint32_t payloadCrc32;  // zlib CRC-32 over [0x100..fileEnd)
	float chunkOrigin[3];        // world origin subtracted from vertex pos
	float aabbMin[3];            // chunk-local AABB min
	float aabbMax[3];            // chunk-local AABB max
	char worldEdid[32];          // NUL-terminated ASCII worldspace EDID
	std::uint32_t vertexCount;
	std::uint32_t indexCount;
	std::uint32_t groupCount;
	std::uint32_t stringBytes;
	std::uint64_t verticesOffset; // 4096-aligned
	std::uint64_t indicesOffset;  // 4096-aligned
	std::uint64_t groupsOffset;   // 4096-aligned
	std::uint64_t stringsOffset;  // 4096-aligned
	std::uint32_t diffPathOff;    // byte offset into strings blob (0xFFFFFFFF = absent)
	std::uint32_t nrmPathOff;
	std::uint32_t rmaosPathOff;
	std::uint32_t emisPathOff;
	std::uint32_t pbrmPathOff;
	std::uint32_t skyVisPathOff;  // Wave 229: quarter-res BC4 _v.dds (R=Long-Range Sky Visibility); 0 or 0xFFFFFFFF = absent
	std::uint32_t lightDotCount;  // Wave 237: number of LodhLightDot entries (0 when absent)
	std::uint64_t lightDotsOffset; // Wave 237: 4096-aligned offset to LodhLightDot array (0 when lightDotCount == 0)
	std::uint8_t  reserved[72];   // must be 0
};
static_assert( sizeof( LodhHeader ) == 256, "LodhHeader must be 256 bytes" );
#pragma pack(pop)

struct LodhChunkData {
	std::int32_t dim = 8;
	std::int32_t cx = 0;
	std::int32_t cy = 0;
	std::uint32_t flags = 0;
	float chunkOrigin[3] = { 0.0f, 0.0f, 0.0f };
	float aabbMin[3] = { 0.0f, 0.0f, 0.0f };
	float aabbMax[3] = { 0.0f, 0.0f, 0.0f };
	QString worldEdid;
	QString diffPath;   // game-relative FO4CSLOD\<ws>\HLOD\..._d.dds
	QString nrmPath;    // ..._n.dds
	QString rmaosPath;  // ..._rmaos.dds
	QString emisPath;   // ..._e.dds (optional)
	QString pbrmPath;   // ...pbrm (optional)
	QString skyVisPath; // ..._v.dds (optional: BC4 R=Long-Range Sky Visibility)
	std::vector<LodhVertex> vertices;
	std::vector<std::uint32_t> indices;
	std::vector<LodhGroup> groups;
	std::vector<LodhLightDot> lightDots;
};

class NifModel;
class QModelIndex;

void lodhPackNormalOct12( float nx, float ny, float nz, std::uint8_t out[3] );
void lodhUnpackNormalOct12( const std::uint8_t in[3], float & nx, float & ny, float & nz );
std::uint8_t lodhPackTangentRoll( float nx, float ny, float nz, float tx, float ty, float tz, float bx, float by, float bz );
void lodhUnpackTangentRoll( float nx, float ny, float nz, std::uint8_t packed, float & tx, float & ty, float & tz, float & bx, float & by, float & bz );

bool lodhWrite( const QString & filePath, const LodhChunkData & data, QString * errorOut = nullptr );
bool lodhRead( const QString & filePath, LodhChunkData & out, QString * errorOut = nullptr );
int lodhAttachLightDotSprites( NifModel * nif, const QModelIndex & iRoot, const LodhChunkData & chunk );

#endif // LODHFILE_H
