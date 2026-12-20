#pragma once

/* Wave 284C (Milestone 3): Native Vulkan 1.2 GPU-Driven HLOD Compute Subsystem
 * (FO4CS LOD Plan §10.2 #1, #3, #4).
 * Self-contained Vulkan 1.2 compute module (zero Qt / zero OpenGL):
 *   - Compiles and dispatches `hlod_hiz_downsample_cs` (Reverse-Z Hi-Z mip pyramid)
 *   - Compiles and dispatches `hlod_cluster_cull_cs` (4-stage DAG/frustum/cone/Hi-Z cull +
 *     64 KiB page-pool residency fallback + atomic index compaction for vkCmdDrawIndexedIndirectCount)
 *   - Supports both attachment to WwVkPresent's live device and headless GPU self-test execution. */

#ifndef VULKAN_H_
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#endif

#include <cstdint>
#include <string>
#include <vector>

namespace WwVkHlodCull
{

struct ClusterNodeGpu
{
	float sphere[4];         // xyz = local center, w = radius
	float parentSphere[4];   // xyz = parent local center, w = parent radius
	float cone[4];           // xyz = normal cone axis, w = sin(cutoff) (>= 1.0 disables backface cull)
	float errorAndDraw[4];   // x = selfErr, y = parentErr, z = asfloat(firstIndex), w = asfloat(indexCount)
	std::uint32_t pageAndFlags[4]; // x = selfPageId, y = childPageId (0xFFFFFFFF = leaf), z = flags, w = reserved
};
static_assert( sizeof( ClusterNodeGpu ) == 80, "ClusterNodeGpu must match hlod_cluster_cull_cs.hlsl ClusterNode" );

struct TilePushGpu
{
	float tileOriginAndCount[4]; // xyz = world tile origin, w = asfloat(clusterCount)
	std::uint32_t surfaceInfo[4]; // x = cmdBaseWord, y = isIndex16, z = usePagePool, w = passMode (0=single, 1=pass1, 2=pass2)
};
static_assert( sizeof( TilePushGpu ) == 32, "TilePushGpu must match hlod_cluster_cull_cs.hlsl TilePush" );

struct FrameCullParamsGpu
{
	float camPosAndProj[4];     // xyz = camera world pos, w = focalPx
	float thresholdAndFlags[4]; // x = thresholdPx, y = reserved, z = backfaceCull, w = frustumCull
	float planes[6][4];         // 6 inward frustum planes
	float prevViewProj[16];     // previous-frame or frame-0 occluder view-projection
	float hizParams[4];         // xy = hiz base resolution, z = maxMip, w = enabled (>0.5)
};
static_assert( sizeof( FrameCullParamsGpu ) == 208, "FrameCullParamsGpu must match hlod_cluster_cull_cs.hlsl FrameCullParams" );

struct HiZPushGpu
{
	std::uint32_t dstW, dstH, srcW, srcH;
};
static_assert( sizeof( HiZPushGpu ) == 16, "HiZPushGpu must match hlod_hiz_downsample_cs.hlsl HiZPush" );

struct DeviceHandles
{
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice dev = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	PFN_vkGetDeviceProcAddr gpa = nullptr;
	PFN_vkGetPhysicalDeviceMemoryProperties getMemProps = nullptr;
};

struct BatchCullResult
{
	std::uint32_t inputClusters = 0;
	std::uint32_t inputIndices = 0;
	std::uint32_t survivingIndices = 0;
	std::uint32_t disoccQueued = 0; //!< Pass 1 count of Hi-Z-occluded clusters recorded for Pass 2 retry
	double gpuSubmitMs = 0.0;
	std::vector<std::uint16_t> compactedIndices;
	std::string error;
};

//! Dispatch `hlod_cluster_cull_cs` on a live Vulkan 1.2 GPU over an arbitrary batch of `.lodo` clusters.
//! `passMode`: 0 = single-pass (default), 1 = Two-Pass Hi-Z Pass 1 (prev-frame Hi-Z + record occluded clusters),
//! 2 = Two-Pass Hi-Z Pass 2 (re-test only Pass-1-occluded clusters against updated current-frame Hi-Z).
bool cullClusterBatchGpu( const std::vector<ClusterNodeGpu> & nodes,
	const std::vector<std::uint16_t> & srcIndices,
	const std::vector<std::uint32_t> & pageStates,
	const FrameCullParamsGpu & frameParams,
	bool usePagePool,
	BatchCullResult & out,
	std::uint32_t passMode = 0u );

//! Wave 293 (Milestone 3): Upload a frame-0 `.lodocc` Reverse-Z depth buffer (default 256x128)
//! into the persistent GPU Hi-Z image and dispatch `hlod_hiz_downsample_cs` across all mip levels
//! so `cullClusterBatchGpu` performs live GPU Reverse-Z Hi-Z occlusion culling.
bool uploadAndBuildHiZGpu( const float * revZDepthMip0, std::uint32_t w, std::uint32_t h,
	double * gpuMsOut = nullptr, std::string * errOut = nullptr );

//! Conservative Reverse-Z (near=1, far=0) software pre-rasterizer for `.lodocc` occluder triangles
//! used on frame-0 / camera cuts to seed `uploadAndBuildHiZGpu` with zero false-occlusion flicker.
void rasterizeOccluderDepthRevZ( const float * triVertsXyz, std::size_t triCount,
	const float viewProj[16], float * outRevZDepth, std::uint32_t w, std::uint32_t h );

//! Wave 294 (#6): Zero-readback GPU indirect draw handles (`DEVICE_LOCAL` VRAM buffers ready for
//! Vulkan 1.2 core `vkCmdDrawIndexedIndirectCount` with zero CPU stall/readback).
struct ZeroReadbackIndirectHandles
{
	VkBuffer compactedIndexBuf = VK_NULL_HANDLE; //!< DEVICE_LOCAL 16-bit compacted index buffer
	VkBuffer indirectCmdBuf = VK_NULL_HANDLE;    //!< DEVICE_LOCAL VkDrawIndexedIndirectCommand buffer
	VkBuffer drawCountBuf = VK_NULL_HANDLE;      //!< DEVICE_LOCAL uint32 draw count buffer
	std::uint32_t maxDrawCount = 1u;
	double gpuSubmitMs = 0.0;
	bool hasDrawIndirectCountFn = false;         //!< true when Vulkan 1.2 vkCmdDrawIndexedIndirectCount loaded
	std::string error;
};

//! Dispatch `hlod_cluster_cull_cs` with ZERO CPU readback: initializes indirect args on GPU,
//! compacts surviving indices into `DEVICE_LOCAL` VRAM, inserts `DRAW_INDIRECT` barrier, and
//! returns the live `VkBuffer` handles for `vkCmdDrawIndexedIndirectCount`.
bool cullClusterBatchGpuZeroReadback( const std::vector<ClusterNodeGpu> & nodes,
	const std::vector<std::uint16_t> & srcIndices,
	const std::vector<std::uint32_t> & pageStates,
	const FrameCullParamsGpu & frameParams,
	bool usePagePool,
	ZeroReadbackIndirectHandles & out );

//! Release the cached persistent Vulkan 1.2 compute session (optional; auto-cleaned at process exit).
void shutdownPersistentSession();

//! Execute a live Vulkan 1.2 GPU self-test on the real GPU (compiles both SPIR-V compute pipelines,
//! runs Hi-Z downsample + 4-stage cluster culling + page-pool fallback + atomic index compaction,
//! and verifies bit-exact GPU readback). Returns 0 on PASS, 1 on FAIL.
int runGpuSelfTest( std::string & logOut );

} // namespace WwVkHlodCull
