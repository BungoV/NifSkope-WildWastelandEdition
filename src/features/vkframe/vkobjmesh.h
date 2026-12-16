#pragma once

/* Wave 150C: Pure-Vulkan 1.2 Direct Asset & Scene Renderer (zero OpenGL, zero Win32 interop).
 * Uploads CPU meshes -> DEVICE_LOCAL VkBuffer, CPU DDS/RGBA/cubemap textures -> DEVICE_LOCAL VkImage,
 * and renders Single-NIF / .BTO scenes in ONE single command buffer targeting view().slot[view().cur]. */

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace WwVkPresent
{

struct DirectMeshDesc
{
	const float * verts = nullptr;       // float3 (required)
	const float * norms = nullptr;       // float3 (optional -> 0,0,1)
	const float * colors = nullptr;      // float4 (optional -> 1,1,1,1)
	const float * tangents = nullptr;    // float3 (optional -> 1,0,0)
	const float * bitangents = nullptr;  // float3 (optional -> 0,1,0)
	const float * uv0 = nullptr;         // float2 (optional -> 0,0)
	const float * uv1 = nullptr;         // float2 (optional -> 0,0)
	const float * boneWeights = nullptr; // float4 (optional -> 0,0,0,0)
	const float * boneIdx = nullptr;     // float4 (optional -> 0,0,0,0)
	std::size_t vertCount = 0;
	const std::uint16_t * indices = nullptr;
	const std::uint32_t * indices32 = nullptr; // optional 32-bit index buffer (VK_INDEX_TYPE_UINT32); takes precedence over indices
	std::size_t indexCount = 0;
};

struct DirectTexMip
{
	const void * data = nullptr;
	std::size_t bytes = 0;
	int w = 0;
	int h = 0;
};

struct DirectUniformMember
{
	std::string name;
	std::uint32_t offset = 0;
	std::uint32_t size = 0;
	std::uint32_t stride = 0;
	std::uint32_t matStride = 0;
	std::uint32_t rows = 1;
	std::uint32_t cols = 1;
	bool isFloat = true;
};

struct DirectTexBind
{
	std::string name;
	std::uint64_t handle = 0;
	std::uint8_t clampMode = 3; // 0=CLAMP_S_CLAMP_T, 1=CLAMP_S_WRAP_T, 2=WRAP_S_CLAMP_T, 3=WRAP_S_WRAP_T, 4=MIRRORED, 5=BORDER
};

struct DirectTexSlotBind
{
	std::uint16_t slotId = 0;
	std::uint64_t handle = 0;
	std::uint8_t clampMode = 3;
};

struct DirectSharedTexBind
{
	std::string name;
	std::uintptr_t sharedKey = 0;    // lookup via sharedFind(sharedKey)
	std::uintptr_t farTwinKey = 0;   // lookup via farTwinFind(farTwinKey)
	std::uint8_t clampMode = 0;      // default CLAMP_TO_EDGE for scene maps
	bool nearest = false;            // VK_FILTER_NEAREST (integer atlases, G-buffer, GiHalf)
};

struct DirectTexelBufBind
{
	std::string name;
	std::uintptr_t farBufKey = 0;    // lookup via farTexelBufFind(farBufKey)
	int rtBufSlot = -1;              // optional: 0=cellDdgiAtlas, 1=cellRestir via rtBufOf()
};

// Wave 150D.2: Per-frame Cell View scene-global bindings (resolved ONCE per directEnd batch instead of per draw)
struct DirectFrameGlobals
{
	const void * shadowUbo = nullptr;      // b1 wwShadowFrame (256B std140 CsmFrameBlock)
	std::size_t shadowBytes = 0;
	std::vector<DirectSharedTexBind> sharedImages;
	std::vector<DirectTexelBufBind> texelBufs;
};

struct DirectDraw
{
	int twin = 11;                       // 2..10 Cell View, 4 pbrm_default, 11 fo4_default, 12 f76, 13 sk, 14 ob, 15 default, 16 fo4_effect, 17 skybox, 18 particles_direct, 19 boltstrip
	bool rtVariant = false;              // true = select _rt PS variant for Cell View twins (2,3,5,6,7,8,10)
	std::uint64_t meshHandle = 0;
	std::uint32_t firstIndex = 0;
	std::uint32_t indexCount = 0;        // 0 = full mesh indexCount

	const void * globalUbo = nullptr;    // b0 GlobalUniforms (bound to both VS b0 and PS b0)
	std::size_t globalBytes = 0;
	const void * shadowUbo = nullptr;    // b1 wwShadowFrame (optional per-draw override; nullptr uses DirectFrameGlobals)
	std::size_t shadowBytes = 0;
	const void * boneUbo = nullptr;      // skinningUniforms (optional)
	std::size_t boneBytes = 0;
	const void * vsLooseUbo = nullptr;   // VS b31 LooseUniforms (optional, packed via directLooseLayout)
	std::size_t vsLooseBytes = 0;
	const void * looseUbo = nullptr;     // PS b31 LooseUniforms (optional, packed via directLooseLayout)
	std::size_t looseBytes = 0;

	std::vector<DirectTexBind> textures; // shader sampler name -> directTexUpload handle + clamp mode
	const DirectTexSlotBind * texSlots = nullptr; // optional fast interned path (when texSlotCount > 0, skips textures vector)
	std::uint32_t texSlotCount = 0;

	// Raster, depth, stencil & blend state
	bool twoSided = false;
	bool depthTest = true;
	bool depthWrite = true;
	std::uint32_t depthFunc = 6;         // VkCompareOp (6 = VK_COMPARE_OP_GREATER_OR_EQUAL, Reverse-Z)
	bool depthBias = false;              // depthBiasConstantFactor = +1.0f, depthBiasSlopeFactor = +1.0f (Reverse-Z)
	bool stencilTest = false;
	std::uint32_t stencilRef = 0;        // Cell View: 0x01 opaque, 0x02 translucent/water, 0x04 fog-bloom
	std::uint32_t stencilWriteMask = 0;
	std::uint32_t stencilCompareMask = 0xFFu;
	std::uint32_t stencilCompareOp = 7u; // VK_COMPARE_OP_ALWAYS
	std::uint32_t stencilPassOp = 2u;    // VK_STENCIL_OP_REPLACE
	bool blendOn = false;
	std::uint32_t srcColor = 6;          // VK_BLEND_FACTOR_SRC_ALPHA
	std::uint32_t dstColor = 7;          // VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
	std::uint32_t srcAlpha = 1;          // VK_BLEND_FACTOR_ONE
	std::uint32_t dstAlpha = 7;          // VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
	bool useBlendConst = false;
	float blendConst[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	bool wireframe = false;
	bool needsRefractionCopy = false;    // resolve/copy current color target into RefractionSrc before drawing
};

// Direct CPU -> DEVICE_LOCAL VkBuffer mesh cache (keyed by hash; 0 on failure)
std::uint64_t directMeshUpload( std::uint64_t hash, const DirectMeshDesc & m, std::string & why );
// Per-frame transient host-visible ring VB+IB (valid during current directBegin..directEnd; 0 on failure)
std::uint64_t directMeshTransient( const DirectMeshDesc & m, std::string & why );
void directMeshFreeAll();

// Direct CPU -> DEVICE_LOCAL VkImage texture/cubemap cache (keyed by hash; 0 on failure)
// swz[4]: 0=identity, 1=zero, 2=one, 3=R, 4=G, 5=B, 6=A (matches VkComponentSwizzle); nullptr = identity
std::uint64_t directTexUpload( std::uint64_t hash, std::uint32_t vkFmt, int w, int h, int levels, bool isCube,
	const DirectTexMip * mips, std::size_t mipCount, const std::uint8_t swz[4], bool skipSrgb, std::string & why );
void directTexFreeAll();

// Reflect PS (and optionally VS) b31 LooseUniforms layout for a Single-NIF or Cell View twin (2..19; rt=true for _rt Cell View PS)
bool directLooseLayout( int twin, std::vector<DirectUniformMember> & psMembers, std::uint32_t & psBytes,
	std::vector<DirectUniformMember> * vsMembers = nullptr, std::uint32_t * vsBytes = nullptr, bool rt = false );

// Wave 150D.2: Set/clear per-frame Cell View scene-global UBO, shared image, and texel buffer bindings
void directSetFrameGlobals( const DirectFrameGlobals & g );
void directClearFrameGlobals();

// Wave 151B: Fast interned texture slot IDs (1-based; 0 = invalid) & per-pass GlobalUniforms (b0)
std::uint16_t directInternTexSlot( const char * name );
void directSetPassGlobalUbo( const void * data, std::size_t bytes );

// Single-command-buffer pure-Vulkan scene pass targeting:
//   - directBegin:     view().slot[view().cur] (RGBA8 + D24S8, Single-NIF/.BTO)
//   - directBeginHdr:  tone().colorView (RGBA16F MSAA) + tone().dsView (D24S8 MSAA), Cell View HDR
//   - directBeginGbuf: sharedFind(gbufKey) (RGBA32F 1x) + sharedFind(gbufDepthKey) (D24S8/D32FS8 1x), Cell View G-buffer
bool directBegin( const float clearRgba[4], std::string & why, bool clearOnBegin = true );
bool directBeginHdr( bool clear, const float clearRgba[4], std::string & why );
bool directBeginGbuf( std::uintptr_t gbufKey, std::uintptr_t gbufDepthKey, int w, int h, bool writeSsrStencil, std::string & why, bool clearDepth = true );
void directDraw( const DirectDraw & d );
bool directEnd( std::string & why );
void directFbsDrop();
void directFree();
//! Monotonic generation bumped whenever direct GPU mesh/texture caches are freed (directMeshFreeAll/directTexFreeAll/directFree)
std::uint64_t directCacheGen();

}  // namespace WwVkPresent
