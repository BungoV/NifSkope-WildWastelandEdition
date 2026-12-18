#pragma once

/* Wave 163C: Standalone Progressive Vulkan 1.2 VK_KHR_ray_query Path Tracer Module.
 * Self-contained Vulkan 1.2 compute path tracer (zero Qt / zero OpenGL dependencies).
 * Consumes WwVkPresent::DirectMeshDesc geometry, builds hardware BLAS/TLAS on the unified
 * Vulkan 1.2 device, and progressively accumulates physically based multi-bounce lighting
 * into an RGBA32F buffer with AgX / ACES display output to an RGBA8 or RGBA16F target. */

#include "features/vkframe/vkobjmesh.h"

#ifndef VULKAN_H_
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#endif

#include <cstddef>
#include <cstdint>
#include <string>

namespace WwVkPathTrace
{

struct DeviceHandles
{
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice dev = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
	VkPhysicalDeviceMemoryProperties memProps {};
	std::uint64_t scratchAlign = 256;
	bool rtSupported = false;
};

struct Material
{
	float baseColor[3] = { 0.8f, 0.8f, 0.8f };
	float opacity = 1.0f;
	float emissive[3] = { 0.0f, 0.0f, 0.0f };
	float roughness = 0.5f;
	float metallic = 0.0f;
	float specWeight = 1.0f;
	float ior = 1.5f;
	float specTint[3] = { 1.0f, 1.0f, 1.0f };
	float normalStrength = 1.0f;
	float uvScale[2] = { 1.0f, 1.0f };
	float uvOffset[2] = { 0.0f, 0.0f };
	float ao = 1.0f;
	float alphaThreshold = 0.5f;
	std::uint32_t v7Swizzle = 0u;
	float specularIorMax = 4.25f;
	std::uint32_t v7Routing0[4] = { 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
	std::uint32_t v7Routing1[4] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u };
	float coatParams[4] = { 0.0f, 0.0f, 1.6f, 1.0f };
	float coatColor[3] = { 1.0f, 1.0f, 1.0f };
	float baseWeight = 1.0f;
	float fuzzColor[3] = { 1.0f, 1.0f, 1.0f };
	float fuzzWeight = 0.0f;
	std::uint32_t flags = 0; // bit0=twoSided, 1=baseTex, 2=rmaosTex, 3=v7Swizzle, 4=legacySpec, 5=normTex, 6=emisTex, 7=rmaosSpecW, 8=rmaosRough, 9=rmaosMetal, 10=rmaosAo, 11=emisMaskA, 12=alphaTest
	VkImageView baseTexView = VK_NULL_HANDLE;
	VkImageView rmaosTexView = VK_NULL_HANDLE;
	VkImageView normalTexView = VK_NULL_HANDLE;
	VkImageView emissiveTexView = VK_NULL_HANDLE;
	VkImageView extraTex4View = VK_NULL_HANDLE;
	VkImageView extraTex5View = VK_NULL_HANDLE;
};

struct SceneMesh
{
	WwVkPresent::DirectMeshDesc mesh {};
	Material mat {};
	// Optional column-major 4x4 model-to-world matrix (matching OpenGL / Matrix4 convention);
	// if hasTransform == false, identity is used.
	bool hasTransform = false;
	float transform[16] = {
		1.0f, 0.0f, 0.0f, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f
	};
};

struct CamParams
{
	float pos[3] = { 0.0f, -200.0f, 80.0f };
	float forward[3] = { 0.0f, 1.0f, 0.0f };
	float right[3] = { 1.0f, 0.0f, 0.0f }; // scaled by tan(fovY / 2) * aspect
	float up[3] = { 0.0f, 0.0f, 1.0f };    // scaled by tan(fovY / 2)
	float exposure = 1.0f;
	std::uint32_t tonemapMode = 1u;        // 0 = linear HDR, 1 = AgX sRGB, 2 = ACES sRGB
};

struct SkyParams
{
	float sunDir[3] = { 0.45f, 0.55f, 0.70f }; // normalized direction toward sun (Z-up)
	float sunIntensity = 4.5f;
	float sunColor[3] = { 1.0f, 0.96f, 0.88f };
	float sunCosRadius = 0.999957f;            // cos(0.53 deg) solar disk half-angle
	float skyZenith[3] = { 0.14f, 0.34f, 0.72f };
	float envExposure = 1.0f;
	float skyHorizon[3] = { 0.62f, 0.76f, 0.92f };
	float envYaw = 0.0f;                       // radians
	float groundColor[3] = { 0.16f, 0.15f, 0.14f };
	std::uint32_t envFlags = 0u;               // bit 0 = sample equirectangular HDRI envImageView
	VkImageView envImageView = VK_NULL_HANDLE; // optional equirectangular HDRI view
};

struct Stats
{
	bool initialized = false;
	bool rtReady = false;
	bool hasScene = false;
	std::uint32_t vertexCount = 0;
	std::uint32_t triCount = 0;
	std::uint32_t materialCount = 0;
	std::uint32_t accumFrames = 0;
	std::uint32_t accumWidth = 0;
	std::uint32_t accumHeight = 0;
};

//! Bind the Vulkan 1.2 device (must have VK_KHR_ray_query + VK_KHR_acceleration_structure + bufferDeviceAddress).
bool init( const DeviceHandles & dev, std::string & why );
//! True when Vulkan 1.2 hardware ray query is initialized and ready.
bool isAvailable();
//! Release all BLAS/TLAS, buffers, accumulation images, descriptors, and compute pipeline.
void shutdown();

//! Upload scene triangles from DirectMeshDesc array and build Vulkan 1.2 BLAS + TLAS. Automatically calls resetAccum().
bool setScene( const SceneMesh * meshes, std::size_t meshCount, std::string & why );
//! Reset progressive accumulation counter back to frame 0 (e.g. on camera move or user Reset button).
void resetAccum();
//! Current number of accumulated progressive frames.
std::uint32_t accumFrames();
//! Snapshot of current path tracer state & scene counts.
Stats stats();

//! Record one progressive path-tracing dispatch into `cmd`, writing into `outView` (backed by `outImage`).
bool traceFrameWithView( VkCommandBuffer cmd, VkImage outImage, VkImageView outView,
	std::uint32_t width, std::uint32_t height,
	VkImageLayout outOldLayout, VkImageLayout outFinalLayout,
	const CamParams & cam, int bounces, int spp, const SkyParams & sky,
	std::string & why );

//! Convenience overload when caller has only `outImage` + `outFormat` (caches an internal VkImageView keyed by outImage).
bool traceFrame( VkCommandBuffer cmd, VkImage outImage,
	const CamParams & cam, int bounces, int spp, const SkyParams & sky,
	std::uint32_t width, std::uint32_t height, VkFormat outFormat,
	VkImageLayout outOldLayout, VkImageLayout outFinalLayout,
	std::string & why );

} // namespace WwVkPathTrace
