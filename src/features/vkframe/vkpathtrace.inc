/* Wave 163C: Standalone Progressive Vulkan 1.2 VK_KHR_ray_query Path Tracer implementation.
 * Self-contained module (zero Qt / zero OpenGL). Can be #included into vkpresent.cpp or compiled standalone. */

#include "features/vkframe/vkpathtrace.h"
#include "features/vkframe/pathtrace_cs.spv.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{

struct PtVertexGpu
{
	float posU[4];
	float nrmV[4];
	float color[4];
	float tanH[4]; // xyz = world bitangent (btnMatrix[0], +U), w = handedness of tangent (btnMatrix[1], +V) or 0 if absent
};
static_assert( sizeof( PtVertexGpu ) == 64, "PtVertexGpu must match pathtrace_cs.hlsl PtVertex" );

struct PtMaterialGpu
{
	float baseOpacity[4];
	float emisRough[4];
	float pbrParams[4];
	float specTintNorm[4]; // rgb = specTint, w = normalStrength
	float uvXform[4];      // xy = uvScale, zw = uvOffset
	float extraParams[4];  // x = aoConst, y = alphaThreshold, z = asfloat(v7Swizzle), w = specularIorMax
	std::uint32_t v7Routing0[4];
	std::uint32_t v7Routing1[4];
	float coatParams[4];   // x = coatWeight, y = coatRoughness, z = coatIor, w = coatDarkening
	float coatColorBaseW[4]; // rgb = coatColor, w = baseWeight
	float fuzzParams[4];   // rgb = fuzzColor, w = fuzzWeight
};
static_assert( sizeof( PtMaterialGpu ) == 176, "PtMaterialGpu must match pathtrace_cs.hlsl PtMaterial" );

struct PtParamsGpu
{
	float camPosExp[4];
	float camForwardFov[4];
	float camRight[4];
	float camUp[4];
	float sunDirInt[4];
	float sunColRad[4];
	float skyZenExp[4];
	float skyHorYaw[4];
	float groundFlags[4];
	std::uint32_t frameCfg[4];
};
static_assert( sizeof( PtParamsGpu ) == 160, "PtParamsGpu must match pathtrace_cs.hlsl PtParams" );

struct PtBuf
{
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkDeviceSize size = 0;
	VkDeviceAddress addr = 0;
	void * mapped = nullptr;
};

struct PtImg
{
	VkImage img = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkFormat fmt = VK_FORMAT_UNDEFINED;
	std::uint32_t w = 0, h = 0;
	VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

#define PT_VK_DEV_FNS( X ) \
	X( vkDeviceWaitIdle ) \
	X( vkCreateBuffer ) X( vkDestroyBuffer ) X( vkGetBufferMemoryRequirements ) \
	X( vkBindBufferMemory ) X( vkAllocateMemory ) X( vkFreeMemory ) \
	X( vkMapMemory ) X( vkUnmapMemory ) \
	X( vkCreateImage ) X( vkDestroyImage ) X( vkGetImageMemoryRequirements ) \
	X( vkBindImageMemory ) X( vkCreateImageView ) X( vkDestroyImageView ) \
	X( vkCreateSampler ) X( vkDestroySampler ) \
	X( vkCreateShaderModule ) X( vkDestroyShaderModule ) \
	X( vkCreateDescriptorSetLayout ) X( vkDestroyDescriptorSetLayout ) \
	X( vkCreateDescriptorPool ) X( vkDestroyDescriptorPool ) \
	X( vkAllocateDescriptorSets ) X( vkUpdateDescriptorSets ) \
	X( vkCreatePipelineLayout ) X( vkDestroyPipelineLayout ) \
	X( vkCreateComputePipelines ) X( vkDestroyPipeline ) \
	X( vkAllocateCommandBuffers ) X( vkFreeCommandBuffers ) \
	X( vkBeginCommandBuffer ) X( vkEndCommandBuffer ) \
	X( vkCreateFence ) X( vkDestroyFence ) X( vkWaitForFences ) \
	X( vkQueueSubmit ) \
	X( vkCmdPipelineBarrier ) X( vkCmdCopyBuffer ) X( vkCmdCopyBufferToImage ) \
	X( vkCmdBindPipeline ) X( vkCmdBindDescriptorSets ) X( vkCmdDispatch ) \
	X( vkGetBufferDeviceAddress ) \
	X( vkCreateAccelerationStructureKHR ) X( vkDestroyAccelerationStructureKHR ) \
	X( vkGetAccelerationStructureBuildSizesKHR ) \
	X( vkCmdBuildAccelerationStructuresKHR ) \
	X( vkGetAccelerationStructureDeviceAddressKHR )

struct PtVkFns
{
#define PT_DECL( f ) PFN_##f f = nullptr;
	PT_VK_DEV_FNS( PT_DECL )
#undef PT_DECL
	bool load( VkDevice dev, PFN_vkGetDeviceProcAddr gpa )
	{
		if ( !dev || !gpa )
			return false;
		bool allOk = true;
#define PT_LOAD( f ) f = reinterpret_cast<PFN_##f>( gpa( dev, #f ) ); if ( !f ) allOk = false;
		PT_VK_DEV_FNS( PT_LOAD )
#undef PT_LOAD
		return allOk;
	}
};

constexpr std::uint32_t kPtRingSlots = 3u;

struct PtAccumKey
{
	float camPos[3] = {};
	float camFwd[3] = {};
	float camRight[3] = {};
	float camUp[3] = {};
	float sunDir[3] = {};
	float sunInt = 0.0f;
	float sunCol[3] = {};
	float skyZen[3] = {};
	float skyHor[3] = {};
	float envExp = 0.0f;
	float envYaw = 0.0f;
	std::uint32_t envFlags = 0;
	std::uintptr_t envView = 0;
	int bounces = 0;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
};

struct PtState
{
	std::mutex mtx;
	WwVkPathTrace::DeviceHandles dh {};
	PtVkFns fn {};
	bool initialized = false;
	bool rtReady = false;

	// Compute pipeline & descriptors
	VkShaderModule csMod = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	VkPipeline pipe = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet dsets[kPtRingSlots] = {};
	PtBuf ubo[kPtRingSlots] = {};
	std::uint32_t ringCur = 0;

	// Default 1x1 black environment texture + sampler + per-material texture slots (Wave 278F)
	static constexpr std::uint32_t kMaxMatTex = 64u;
	PtImg dummyEnv {};
	VkSampler envSampler = VK_NULL_HANDLE;
	VkSampler matSampler = VK_NULL_HANDLE;
	VkImageView matBaseViews[kMaxMatTex] = {};
	VkImageView matRmaosViews[kMaxMatTex] = {};
	VkImageView matNormalViews[kMaxMatTex] = {};
	VkImageView matEmissiveViews[kMaxMatTex] = {};
	VkImageView matTex4Views[kMaxMatTex] = {};
	VkImageView matTex5Views[kMaxMatTex] = {};

	// Progressive RGBA32F accumulation image
	PtImg accum {};
	std::uint32_t accumFrames = 0;
	bool hasAccumKey = false;
	PtAccumKey lastKey {};

	// Scene geometry buffers + hardware BLAS / TLAS
	PtBuf vertBuf {};
	PtBuf idxBuf {};
	PtBuf triMatBuf {};
	PtBuf matBuf {};
	PtBuf blasBuf {};
	PtBuf tlasBuf {};
	VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
	VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
	std::uint32_t vertCount = 0;
	std::uint32_t triCount = 0;
	std::uint32_t matCount = 0;

	// Cached VkImageView per external VkImage for traceFrame() overload
	struct CachedView
	{
		VkImageView view = VK_NULL_HANDLE;
		VkFormat fmt = VK_FORMAT_UNDEFINED;
	};
	std::unordered_map<VkImage, CachedView> outViewCache;
};

PtState & ptState()
{
	static PtState * s = new PtState;
	return *s;
}

std::uint32_t ptFindMemType( const VkPhysicalDeviceMemoryProperties & mp, std::uint32_t bits, VkMemoryPropertyFlags want )
{
	for ( std::uint32_t i = 0; i < mp.memoryTypeCount; i++ ) {
		if ( ( bits & ( 1u << i ) ) && ( mp.memoryTypes[i].propertyFlags & want ) == want )
			return i;
	}
	return UINT32_MAX;
}

void ptDestroyBuf( PtState & S, PtBuf & b )
{
	if ( b.mapped && b.mem ) {
		S.fn.vkUnmapMemory( S.dh.dev, b.mem );
		b.mapped = nullptr;
	}
	if ( b.buf ) {
		S.fn.vkDestroyBuffer( S.dh.dev, b.buf, nullptr );
		b.buf = VK_NULL_HANDLE;
	}
	if ( b.mem ) {
		S.fn.vkFreeMemory( S.dh.dev, b.mem, nullptr );
		b.mem = VK_NULL_HANDLE;
	}
	b.size = 0;
	b.addr = 0;
}

bool ptMakeBuf( PtState & S, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memFlags,
	bool needAddr, bool keepMapped, PtBuf & out, std::string & why )
{
	ptDestroyBuf( S, out );
	const VkDeviceSize allocSize = std::max<VkDeviceSize>( size, 16 );

	VkBufferCreateInfo bi { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bi.size = allocSize;
	bi.usage = usage | ( needAddr ? VkBufferUsageFlags( VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT ) : VkBufferUsageFlags( 0 ) );
	bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if ( S.fn.vkCreateBuffer( S.dh.dev, &bi, nullptr, &out.buf ) != VK_SUCCESS ) {
		why = "vkCreateBuffer failed";
		return false;
	}

	VkMemoryRequirements mr {};
	S.fn.vkGetBufferMemoryRequirements( S.dh.dev, out.buf, &mr );
	const std::uint32_t mt = ptFindMemType( S.dh.memProps, mr.memoryTypeBits, memFlags );
	if ( mt == UINT32_MAX ) {
		ptDestroyBuf( S, out );
		why = "no matching Vulkan memory type for path tracer buffer";
		return false;
	}

	VkMemoryAllocateFlagsInfo afi { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO };
	afi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = mr.size;
	ai.memoryTypeIndex = mt;
	if ( needAddr )
		ai.pNext = &afi;

	if ( S.fn.vkAllocateMemory( S.dh.dev, &ai, nullptr, &out.mem ) != VK_SUCCESS ) {
		ptDestroyBuf( S, out );
		why = "vkAllocateMemory failed for path tracer buffer";
		return false;
	}
	if ( S.fn.vkBindBufferMemory( S.dh.dev, out.buf, out.mem, 0 ) != VK_SUCCESS ) {
		ptDestroyBuf( S, out );
		why = "vkBindBufferMemory failed";
		return false;
	}
	out.size = allocSize;

	if ( needAddr ) {
		VkBufferDeviceAddressInfo bda { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
		bda.buffer = out.buf;
		out.addr = S.fn.vkGetBufferDeviceAddress( S.dh.dev, &bda );
	}
	if ( keepMapped ) {
		if ( S.fn.vkMapMemory( S.dh.dev, out.mem, 0, allocSize, 0, &out.mapped ) != VK_SUCCESS ) {
			ptDestroyBuf( S, out );
			why = "vkMapMemory failed";
			return false;
		}
	}
	return true;
}

void ptDestroyImg( PtState & S, PtImg & im )
{
	if ( im.view ) {
		S.fn.vkDestroyImageView( S.dh.dev, im.view, nullptr );
		im.view = VK_NULL_HANDLE;
	}
	if ( im.img ) {
		S.fn.vkDestroyImage( S.dh.dev, im.img, nullptr );
		im.img = VK_NULL_HANDLE;
	}
	if ( im.mem ) {
		S.fn.vkFreeMemory( S.dh.dev, im.mem, nullptr );
		im.mem = VK_NULL_HANDLE;
	}
	im.fmt = VK_FORMAT_UNDEFINED;
	im.w = im.h = 0;
	im.layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

bool ptMakeImg2D( PtState & S, std::uint32_t w, std::uint32_t h, VkFormat fmt, VkImageUsageFlags usage, PtImg & out, std::string & why )
{
	ptDestroyImg( S, out );
	VkImageCreateInfo ii { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ii.imageType = VK_IMAGE_TYPE_2D;
	ii.format = fmt;
	ii.extent = { std::max( 1u, w ), std::max( 1u, h ), 1u };
	ii.mipLevels = 1;
	ii.arrayLayers = 1;
	ii.samples = VK_SAMPLE_COUNT_1_BIT;
	ii.tiling = VK_IMAGE_TILING_OPTIMAL;
	ii.usage = usage;
	ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	if ( S.fn.vkCreateImage( S.dh.dev, &ii, nullptr, &out.img ) != VK_SUCCESS ) {
		why = "vkCreateImage failed";
		return false;
	}
	VkMemoryRequirements mr {};
	S.fn.vkGetImageMemoryRequirements( S.dh.dev, out.img, &mr );
	const std::uint32_t mt = ptFindMemType( S.dh.memProps, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( mt == UINT32_MAX ) {
		ptDestroyImg( S, out );
		why = "no DEVICE_LOCAL memory type for path tracer image";
		return false;
	}
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = mr.size;
	ai.memoryTypeIndex = mt;
	if ( S.fn.vkAllocateMemory( S.dh.dev, &ai, nullptr, &out.mem ) != VK_SUCCESS ) {
		ptDestroyImg( S, out );
		why = "vkAllocateMemory failed for path tracer image";
		return false;
	}
	if ( S.fn.vkBindImageMemory( S.dh.dev, out.img, out.mem, 0 ) != VK_SUCCESS ) {
		ptDestroyImg( S, out );
		why = "vkBindImageMemory failed";
		return false;
	}
	VkImageViewCreateInfo vi { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vi.image = out.img;
	vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vi.format = fmt;
	vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	if ( S.fn.vkCreateImageView( S.dh.dev, &vi, nullptr, &out.view ) != VK_SUCCESS ) {
		ptDestroyImg( S, out );
		why = "vkCreateImageView failed";
		return false;
	}
	out.fmt = fmt;
	out.w = ii.extent.width;
	out.h = ii.extent.height;
	out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	return true;
}

template <typename Fn>
bool ptRunOneShot( PtState & S, Fn && recordFn, std::string & why )
{
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = S.dh.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	if ( S.fn.vkAllocateCommandBuffers( S.dh.dev, &cai, &cmd ) != VK_SUCCESS ) {
		why = "vkAllocateCommandBuffers failed";
		return false;
	}
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( S.fn.vkBeginCommandBuffer( cmd, &bi ) != VK_SUCCESS ) {
		S.fn.vkFreeCommandBuffers( S.dh.dev, S.dh.pool, 1, &cmd );
		why = "vkBeginCommandBuffer failed";
		return false;
	}

	recordFn( cmd );

	if ( S.fn.vkEndCommandBuffer( cmd ) != VK_SUCCESS ) {
		S.fn.vkFreeCommandBuffers( S.dh.dev, S.dh.pool, 1, &cmd );
		why = "vkEndCommandBuffer failed";
		return false;
	}

	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence = VK_NULL_HANDLE;
	if ( S.fn.vkCreateFence( S.dh.dev, &fi, nullptr, &fence ) != VK_SUCCESS ) {
		S.fn.vkFreeCommandBuffers( S.dh.dev, S.dh.pool, 1, &cmd );
		why = "vkCreateFence failed";
		return false;
	}
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	const VkResult sr = S.fn.vkQueueSubmit( S.dh.queue, 1, &si, fence );
	if ( sr == VK_SUCCESS )
		S.fn.vkWaitForFences( S.dh.dev, 1, &fence, VK_TRUE, UINT64_MAX );
	S.fn.vkDestroyFence( S.dh.dev, fence, nullptr );
	S.fn.vkFreeCommandBuffers( S.dh.dev, S.dh.pool, 1, &cmd );
	if ( sr != VK_SUCCESS ) {
		why = "vkQueueSubmit failed for path tracer build";
		return false;
	}
	return true;
}

void ptDestroyScene( PtState & S )
{
	if ( S.tlas ) {
		S.fn.vkDestroyAccelerationStructureKHR( S.dh.dev, S.tlas, nullptr );
		S.tlas = VK_NULL_HANDLE;
	}
	if ( S.blas ) {
		S.fn.vkDestroyAccelerationStructureKHR( S.dh.dev, S.blas, nullptr );
		S.blas = VK_NULL_HANDLE;
	}
	ptDestroyBuf( S, S.tlasBuf );
	ptDestroyBuf( S, S.blasBuf );
	ptDestroyBuf( S, S.vertBuf );
	ptDestroyBuf( S, S.idxBuf );
	ptDestroyBuf( S, S.triMatBuf );
	ptDestroyBuf( S, S.matBuf );
	S.vertCount = S.triCount = S.matCount = 0;
}

void ptDestroyOutViewCache( PtState & S )
{
	for ( auto & kv : S.outViewCache ) {
		if ( kv.second.view )
			S.fn.vkDestroyImageView( S.dh.dev, kv.second.view, nullptr );
	}
	S.outViewCache.clear();
}

void ptDestroyPipeline( PtState & S )
{
	for ( std::uint32_t i = 0; i < kPtRingSlots; i++ )
		ptDestroyBuf( S, S.ubo[i] );
	if ( S.dpool ) {
		S.fn.vkDestroyDescriptorPool( S.dh.dev, S.dpool, nullptr );
		S.dpool = VK_NULL_HANDLE;
	}
	for ( std::uint32_t i = 0; i < kPtRingSlots; i++ )
		S.dsets[i] = VK_NULL_HANDLE;
	if ( S.pipe ) {
		S.fn.vkDestroyPipeline( S.dh.dev, S.pipe, nullptr );
		S.pipe = VK_NULL_HANDLE;
	}
	if ( S.pipeLayout ) {
		S.fn.vkDestroyPipelineLayout( S.dh.dev, S.pipeLayout, nullptr );
		S.pipeLayout = VK_NULL_HANDLE;
	}
	if ( S.dsl ) {
		S.fn.vkDestroyDescriptorSetLayout( S.dh.dev, S.dsl, nullptr );
		S.dsl = VK_NULL_HANDLE;
	}
	if ( S.csMod ) {
		S.fn.vkDestroyShaderModule( S.dh.dev, S.csMod, nullptr );
		S.csMod = VK_NULL_HANDLE;
	}
	if ( S.envSampler ) {
		S.fn.vkDestroySampler( S.dh.dev, S.envSampler, nullptr );
		S.envSampler = VK_NULL_HANDLE;
	}
	if ( S.matSampler ) {
		S.fn.vkDestroySampler( S.dh.dev, S.matSampler, nullptr );
		S.matSampler = VK_NULL_HANDLE;
	}
	ptDestroyImg( S, S.dummyEnv );
	ptDestroyImg( S, S.accum );
}

bool ptCreatePipelineAndDefaults( PtState & S, std::string & why )
{
	// 1. Descriptor set layout matching pathtrace_cs.hlsl bindings 0..16
	VkDescriptorSetLayoutBinding bindings[17] {};
	bindings[0]  = { 0,  VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[1]  = { 1,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[2]  = { 2,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[3]  = { 3,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[4]  = { 4,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[5]  = { 5,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[6]  = { 6,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[7]  = { 7,  VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[8]  = { 8,  VK_DESCRIPTOR_TYPE_SAMPLER,                    1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[9]  = { 9,  VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,             1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[10] = { 10, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              PtState::kMaxMatTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[11] = { 11, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              PtState::kMaxMatTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[12] = { 12, VK_DESCRIPTOR_TYPE_SAMPLER,                    1,                  VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[13] = { 13, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              PtState::kMaxMatTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[14] = { 14, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              PtState::kMaxMatTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[15] = { 15, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              PtState::kMaxMatTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[16] = { 16, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              PtState::kMaxMatTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };

	VkDescriptorSetLayoutCreateInfo dli { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	dli.bindingCount = 17;
	dli.pBindings = bindings;
	if ( S.fn.vkCreateDescriptorSetLayout( S.dh.dev, &dli, nullptr, &S.dsl ) != VK_SUCCESS ) {
		why = "vkCreateDescriptorSetLayout failed";
		return false;
	}

	VkPipelineLayoutCreateInfo pli { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pli.setLayoutCount = 1;
	pli.pSetLayouts = &S.dsl;
	if ( S.fn.vkCreatePipelineLayout( S.dh.dev, &pli, nullptr, &S.pipeLayout ) != VK_SUCCESS ) {
		why = "vkCreatePipelineLayout failed";
		return false;
	}

	VkShaderModuleCreateInfo smi { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	smi.codeSize = sizeof( pathtrace_cs_spv );
	smi.pCode = pathtrace_cs_spv;
	if ( S.fn.vkCreateShaderModule( S.dh.dev, &smi, nullptr, &S.csMod ) != VK_SUCCESS ) {
		why = "vkCreateShaderModule failed for pathtrace_cs_spv";
		return false;
	}

	VkComputePipelineCreateInfo cpi { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
	cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	cpi.stage.module = S.csMod;
	cpi.stage.pName = "main";
	cpi.layout = S.pipeLayout;
	if ( S.fn.vkCreateComputePipelines( S.dh.dev, VK_NULL_HANDLE, 1, &cpi, nullptr, &S.pipe ) != VK_SUCCESS ) {
		why = "vkCreateComputePipelines failed for pathtrace_cs";
		return false;
	}

	// 2. Descriptor pool & ring of kPtRingSlots sets + UBOs
	VkDescriptorPoolSize poolSizes[6] {};
	poolSizes[0] = { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kPtRingSlots };
	poolSizes[1] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             kPtRingSlots * 4u };
	poolSizes[2] = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              kPtRingSlots * 2u };
	poolSizes[3] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,              kPtRingSlots * ( 1u + 6u * PtState::kMaxMatTex ) };
	poolSizes[4] = { VK_DESCRIPTOR_TYPE_SAMPLER,                    kPtRingSlots * 2u };
	poolSizes[5] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,             kPtRingSlots };

	VkDescriptorPoolCreateInfo dpi { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	dpi.maxSets = kPtRingSlots;
	dpi.poolSizeCount = 6;
	dpi.pPoolSizes = poolSizes;
	if ( S.fn.vkCreateDescriptorPool( S.dh.dev, &dpi, nullptr, &S.dpool ) != VK_SUCCESS ) {
		why = "vkCreateDescriptorPool failed";
		return false;
	}

	VkDescriptorSetLayout setLayouts[kPtRingSlots];
	for ( std::uint32_t i = 0; i < kPtRingSlots; i++ )
		setLayouts[i] = S.dsl;
	VkDescriptorSetAllocateInfo dsai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dsai.descriptorPool = S.dpool;
	dsai.descriptorSetCount = kPtRingSlots;
	dsai.pSetLayouts = setLayouts;
	if ( S.fn.vkAllocateDescriptorSets( S.dh.dev, &dsai, S.dsets ) != VK_SUCCESS ) {
		why = "vkAllocateDescriptorSets failed";
		return false;
	}

	for ( std::uint32_t i = 0; i < kPtRingSlots; i++ ) {
		if ( !ptMakeBuf( S, sizeof( PtParamsGpu ), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				false, true, S.ubo[i], why ) )
			return false;
	}

	// 3. Linear wrap-U / clamp-V sampler + 1x1 dummy HDRI image
	VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = VK_FILTER_LINEAR;
	sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.maxLod = VK_LOD_CLAMP_NONE;
	if ( S.fn.vkCreateSampler( S.dh.dev, &sci, nullptr, &S.envSampler ) != VK_SUCCESS ) {
		why = "vkCreateSampler failed";
		return false;
	}
	VkSamplerCreateInfo msci = sci;
	msci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	msci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	msci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	if ( S.fn.vkCreateSampler( S.dh.dev, &msci, nullptr, &S.matSampler ) != VK_SUCCESS ) {
		why = "vkCreateSampler (matSampler) failed";
		return false;
	}

	if ( !ptMakeImg2D( S, 1u, 1u, VK_FORMAT_R8G8B8A8_UNORM,
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, S.dummyEnv, why ) )
		return false;

	PtBuf stg {};
	if ( !ptMakeBuf( S, 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			false, true, stg, why ) )
		return false;
	std::memset( stg.mapped, 0, 4 );

	const bool ok = ptRunOneShot( S, [&]( VkCommandBuffer cmd ) {
		VkImageMemoryBarrier b0 { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b0.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b0.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b0.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b0.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b0.image = S.dummyEnv.img;
		b0.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b0.srcAccessMask = 0;
		b0.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		S.fn.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &b0 );

		VkBufferImageCopy bic {};
		bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		bic.imageExtent = { 1, 1, 1 };
		S.fn.vkCmdCopyBufferToImage( cmd, stg.buf, S.dummyEnv.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic );

		VkImageMemoryBarrier b1 { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b1.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b1.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		b1.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b1.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b1.image = S.dummyEnv.img;
		b1.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b1.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b1.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		S.fn.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &b1 );
	}, why );
	ptDestroyBuf( S, stg );
	if ( !ok )
		return false;
	S.dummyEnv.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	return true;
}

inline void ptTransformPoint( const float m[16], const float p[3], float out[3] )
{
	// Column-major 4x4: col0 = m[0..3], col1 = m[4..7], col2 = m[8..11], col3 = m[12..15]
	out[0] = m[0] * p[0] + m[4] * p[1] + m[8]  * p[2] + m[12];
	out[1] = m[1] * p[0] + m[5] * p[1] + m[9]  * p[2] + m[13];
	out[2] = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
}

inline void ptTransformNormal( const float m[16], const float n[3], float out[3] )
{
	const float nx = m[0] * n[0] + m[4] * n[1] + m[8]  * n[2];
	const float ny = m[1] * n[0] + m[5] * n[1] + m[9]  * n[2];
	const float nz = m[2] * n[0] + m[6] * n[1] + m[10] * n[2];
	const float len = std::sqrt( nx * nx + ny * ny + nz * nz );
	if ( len > 1e-6f ) {
		const float inv = 1.0f / len;
		out[0] = nx * inv;
		out[1] = ny * inv;
		out[2] = nz * inv;
	} else {
		out[0] = 0.0f; out[1] = 0.0f; out[2] = 1.0f;
	}
}

bool ptSameAccumKey( const PtAccumKey & a, const PtAccumKey & b )
{
	auto eq3 = []( const float x[3], const float y[3] ) {
		return std::fabs( x[0] - y[0] ) < 1e-5f
			&& std::fabs( x[1] - y[1] ) < 1e-5f
			&& std::fabs( x[2] - y[2] ) < 1e-5f;
	};
	return a.width == b.width && a.height == b.height && a.bounces == b.bounces
		&& a.envFlags == b.envFlags && a.envView == b.envView
		&& std::fabs( a.sunInt - b.sunInt ) < 1e-5f
		&& std::fabs( a.envExp - b.envExp ) < 1e-5f
		&& std::fabs( a.envYaw - b.envYaw ) < 1e-5f
		&& eq3( a.camPos, b.camPos ) && eq3( a.camFwd, b.camFwd )
		&& eq3( a.camRight, b.camRight ) && eq3( a.camUp, b.camUp )
		&& eq3( a.sunDir, b.sunDir ) && eq3( a.sunCol, b.sunCol )
		&& eq3( a.skyZen, b.skyZen ) && eq3( a.skyHor, b.skyHor );
}

} // namespace

namespace WwVkPathTrace
{

bool init( const DeviceHandles & dev, std::string & why )
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );

	if ( S.initialized ) {
		if ( S.dh.dev == dev.dev && S.rtReady )
			return true;
		S.fn.vkDeviceWaitIdle( S.dh.dev );
		ptDestroyOutViewCache( S );
		ptDestroyScene( S );
		ptDestroyPipeline( S );
		S.initialized = false;
		S.rtReady = false;
	}

	if ( !dev.rtSupported ) {
		why = "Vulkan 1.2 VK_KHR_ray_query / VK_KHR_acceleration_structure not supported on device";
		return false;
	}
	if ( !dev.dev || !dev.queue || !dev.pool || !dev.getDeviceProcAddr ) {
		why = "invalid Vulkan DeviceHandles for WwVkPathTrace::init";
		return false;
	}

	S.dh = dev;
	if ( S.dh.scratchAlign == 0 )
		S.dh.scratchAlign = 256;
	if ( !S.fn.load( dev.dev, dev.getDeviceProcAddr ) ) {
		why = "missing required Vulkan 1.2 / VK_KHR_acceleration_structure device function pointers";
		return false;
	}

	if ( !ptCreatePipelineAndDefaults( S, why ) ) {
		ptDestroyPipeline( S );
		return false;
	}

	S.initialized = true;
	S.rtReady = true;
	S.accumFrames = 0;
	S.hasAccumKey = false;
	return true;
}

bool isAvailable()
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );
	return S.initialized && S.rtReady;
}

void shutdown()
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );
	if ( !S.initialized )
		return;
	if ( S.fn.vkDeviceWaitIdle && S.dh.dev )
		S.fn.vkDeviceWaitIdle( S.dh.dev );
	ptDestroyOutViewCache( S );
	ptDestroyScene( S );
	ptDestroyPipeline( S );
	S.initialized = false;
	S.rtReady = false;
	S.accumFrames = 0;
	S.hasAccumKey = false;
}

void resetAccum()
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );
	S.accumFrames = 0;
	S.hasAccumKey = false;
}

std::uint32_t accumFrames()
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );
	return S.accumFrames;
}

Stats stats()
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );
	Stats st {};
	st.initialized = S.initialized;
	st.rtReady = S.rtReady;
	st.hasScene = ( S.tlas != VK_NULL_HANDLE && S.triCount > 0 );
	st.vertexCount = S.vertCount;
	st.triCount = S.triCount;
	st.materialCount = S.matCount;
	st.accumFrames = S.accumFrames;
	st.accumWidth = S.accum.w;
	st.accumHeight = S.accum.h;
	return st;
}

bool setScene( const SceneMesh * meshes, std::size_t meshCount, std::string & why )
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );
	if ( !S.initialized || !S.rtReady ) {
		why = "WwVkPathTrace is not initialized";
		return false;
	}

	// Ensure no in-flight frame references the previous BLAS/TLAS/buffers before replacing them
	S.fn.vkDeviceWaitIdle( S.dh.dev );
	ptDestroyScene( S );
	S.accumFrames = 0;
	S.hasAccumKey = false;

	if ( !meshes || meshCount == 0 )
		return true;

	// 1. Flatten all meshes into a single tightly packed vertex / uint32 index / triMat / material set
	std::vector<PtVertexGpu> verts;
	std::vector<std::uint32_t> indices;
	std::vector<std::uint32_t> triMats;
	std::vector<PtMaterialGpu> mats;
	mats.reserve( meshCount );
	for ( std::uint32_t ti = 0; ti < PtState::kMaxMatTex; ti++ ) {
		S.matBaseViews[ti] = S.dummyEnv.view;
		S.matRmaosViews[ti] = S.dummyEnv.view;
		S.matNormalViews[ti] = S.dummyEnv.view;
		S.matEmissiveViews[ti] = S.dummyEnv.view;
		S.matTex4Views[ti] = S.dummyEnv.view;
		S.matTex5Views[ti] = S.dummyEnv.view;
	}

	bool anyAlphaTest = false;
	for ( std::size_t mi = 0; mi < meshCount; mi++ ) {
		const SceneMesh & sm = meshes[mi];
		const WwVkPresent::DirectMeshDesc & d = sm.mesh;
		if ( !d.verts || d.vertCount == 0 || d.indexCount < 3 )
			continue;
		if ( !d.indices32 && !d.indices )
			continue;

		const std::uint32_t matIdx = static_cast<std::uint32_t>( mats.size() );
		PtMaterialGpu mg {};
		mg.baseOpacity[0] = sm.mat.baseColor[0];
		mg.baseOpacity[1] = sm.mat.baseColor[1];
		mg.baseOpacity[2] = sm.mat.baseColor[2];
		mg.baseOpacity[3] = sm.mat.opacity;
		mg.emisRough[0] = sm.mat.emissive[0];
		mg.emisRough[1] = sm.mat.emissive[1];
		mg.emisRough[2] = sm.mat.emissive[2];
		mg.emisRough[3] = sm.mat.roughness;
		mg.pbrParams[0] = sm.mat.metallic;
		mg.pbrParams[1] = sm.mat.specWeight;
		mg.pbrParams[2] = sm.mat.ior;
		mg.pbrParams[3] = static_cast<float>( sm.mat.flags );
		mg.specTintNorm[0] = sm.mat.specTint[0];
		mg.specTintNorm[1] = sm.mat.specTint[1];
		mg.specTintNorm[2] = sm.mat.specTint[2];
		mg.specTintNorm[3] = sm.mat.normalStrength;
		mg.uvXform[0] = sm.mat.uvScale[0];
		mg.uvXform[1] = sm.mat.uvScale[1];
		mg.uvXform[2] = sm.mat.uvOffset[0];
		mg.uvXform[3] = sm.mat.uvOffset[1];
		mg.extraParams[0] = sm.mat.ao;
		mg.extraParams[1] = sm.mat.alphaThreshold;
		std::memcpy( &mg.extraParams[2], &sm.mat.v7Swizzle, sizeof( std::uint32_t ) );
		mg.extraParams[3] = sm.mat.specularIorMax;
		std::memcpy( mg.v7Routing0, sm.mat.v7Routing0, sizeof( mg.v7Routing0 ) );
		std::memcpy( mg.v7Routing1, sm.mat.v7Routing1, sizeof( mg.v7Routing1 ) );
		std::memcpy( mg.coatParams, sm.mat.coatParams, sizeof( mg.coatParams ) );
		mg.coatColorBaseW[0] = sm.mat.coatColor[0];
		mg.coatColorBaseW[1] = sm.mat.coatColor[1];
		mg.coatColorBaseW[2] = sm.mat.coatColor[2];
		mg.coatColorBaseW[3] = sm.mat.baseWeight;
		mg.fuzzParams[0] = sm.mat.fuzzColor[0];
		mg.fuzzParams[1] = sm.mat.fuzzColor[1];
		mg.fuzzParams[2] = sm.mat.fuzzColor[2];
		mg.fuzzParams[3] = sm.mat.fuzzWeight;
		if ( ( sm.mat.flags & 4096u ) != 0u )
			anyAlphaTest = true;
		if ( matIdx < PtState::kMaxMatTex ) {
			if ( sm.mat.baseTexView != VK_NULL_HANDLE )
				S.matBaseViews[matIdx] = sm.mat.baseTexView;
			if ( sm.mat.rmaosTexView != VK_NULL_HANDLE )
				S.matRmaosViews[matIdx] = sm.mat.rmaosTexView;
			if ( sm.mat.normalTexView != VK_NULL_HANDLE )
				S.matNormalViews[matIdx] = sm.mat.normalTexView;
			if ( sm.mat.emissiveTexView != VK_NULL_HANDLE )
				S.matEmissiveViews[matIdx] = sm.mat.emissiveTexView;
			if ( sm.mat.extraTex4View != VK_NULL_HANDLE )
				S.matTex4Views[matIdx] = sm.mat.extraTex4View;
			if ( sm.mat.extraTex5View != VK_NULL_HANDLE )
				S.matTex5Views[matIdx] = sm.mat.extraTex5View;
		}
		mats.push_back( mg );

		const std::uint32_t baseV = static_cast<std::uint32_t>( verts.size() );
		verts.resize( verts.size() + d.vertCount );
		for ( std::size_t vi = 0; vi < d.vertCount; vi++ ) {
			PtVertexGpu & dst = verts[baseV + vi];
			const float * sp = d.verts + vi * 3;
			if ( sm.hasTransform ) {
				ptTransformPoint( sm.transform, sp, dst.posU );
			} else {
				dst.posU[0] = sp[0]; dst.posU[1] = sp[1]; dst.posU[2] = sp[2];
			}
			dst.posU[3] = d.uv0 ? d.uv0[vi * 2 + 0] : 0.0f;

			if ( d.norms ) {
				const float * sn = d.norms + vi * 3;
				if ( sm.hasTransform ) {
					ptTransformNormal( sm.transform, sn, dst.nrmV );
				} else {
					dst.nrmV[0] = sn[0]; dst.nrmV[1] = sn[1]; dst.nrmV[2] = sn[2];
				}
			} else {
				dst.nrmV[0] = 0.0f; dst.nrmV[1] = 0.0f; dst.nrmV[2] = 1.0f;
			}
			dst.nrmV[3] = d.uv0 ? d.uv0[vi * 2 + 1] : 0.0f;

			if ( d.colors ) {
				const float * sc = d.colors + vi * 4;
				dst.color[0] = sc[0]; dst.color[1] = sc[1]; dst.color[2] = sc[2]; dst.color[3] = sc[3];
			} else {
				dst.color[0] = 1.0f; dst.color[1] = 1.0f; dst.color[2] = 1.0f; dst.color[3] = 1.0f;
			}
			if ( d.bitangents && d.tangents ) {
				float bw[3], tw[3];
				if ( sm.hasTransform ) {
					ptTransformNormal( sm.transform, d.bitangents + vi * 3, bw );
					ptTransformNormal( sm.transform, d.tangents + vi * 3, tw );
				} else {
					bw[0] = d.bitangents[vi * 3 + 0]; bw[1] = d.bitangents[vi * 3 + 1]; bw[2] = d.bitangents[vi * 3 + 2];
					tw[0] = d.tangents[vi * 3 + 0];   tw[1] = d.tangents[vi * 3 + 1];   tw[2] = d.tangents[vi * 3 + 2];
				}
				const float cx = dst.nrmV[1] * bw[2] - dst.nrmV[2] * bw[1];
				const float cy = dst.nrmV[2] * bw[0] - dst.nrmV[0] * bw[2];
				const float cz = dst.nrmV[0] * bw[1] - dst.nrmV[1] * bw[0];
				const float h = ( cx * tw[0] + cy * tw[1] + cz * tw[2] ) < 0.0f ? -1.0f : 1.0f;
				dst.tanH[0] = bw[0]; dst.tanH[1] = bw[1]; dst.tanH[2] = bw[2]; dst.tanH[3] = h;
			} else {
				dst.tanH[0] = 0.0f; dst.tanH[1] = 0.0f; dst.tanH[2] = 0.0f; dst.tanH[3] = 0.0f;
			}
		}

		const std::size_t nTris = d.indexCount / 3;
		indices.reserve( indices.size() + nTris * 3 );
		triMats.reserve( triMats.size() + nTris );
		for ( std::size_t ti = 0; ti < nTris; ti++ ) {
			const std::uint32_t i0 = d.indices32 ? d.indices32[ti * 3 + 0] : std::uint32_t( d.indices[ti * 3 + 0] );
			const std::uint32_t i1 = d.indices32 ? d.indices32[ti * 3 + 1] : std::uint32_t( d.indices[ti * 3 + 1] );
			const std::uint32_t i2 = d.indices32 ? d.indices32[ti * 3 + 2] : std::uint32_t( d.indices[ti * 3 + 2] );
			if ( i0 >= d.vertCount || i1 >= d.vertCount || i2 >= d.vertCount )
				continue;
			indices.push_back( baseV + i0 );
			indices.push_back( baseV + i1 );
			indices.push_back( baseV + i2 );
			triMats.push_back( matIdx );
		}
	}

	if ( verts.empty() || triMats.empty() )
		return true;

	const std::uint32_t vertCount = static_cast<std::uint32_t>( verts.size() );
	const std::uint32_t triCount  = static_cast<std::uint32_t>( triMats.size() );
	const VkDeviceSize vertBytes   = VkDeviceSize( verts.size() ) * sizeof( PtVertexGpu );
	const VkDeviceSize idxBytes    = VkDeviceSize( indices.size() ) * sizeof( std::uint32_t );
	const VkDeviceSize triMatBytes = VkDeviceSize( triMats.size() ) * sizeof( std::uint32_t );
	const VkDeviceSize matBytes    = VkDeviceSize( mats.size() ) * sizeof( PtMaterialGpu );

	// 2. Allocate DEVICE_LOCAL buffers (vertBuf & idxBuf dual-purpose: SSBO + AS build input!)
	const VkBufferUsageFlags asInputUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
		| VK_BUFFER_USAGE_TRANSFER_DST_BIT
		| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
	if ( !ptMakeBuf( S, vertBytes, asInputUsage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false, S.vertBuf, why )
		|| !ptMakeBuf( S, idxBytes, asInputUsage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false, S.idxBuf, why )
		|| !ptMakeBuf( S, triMatBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, false, S.triMatBuf, why )
		|| !ptMakeBuf( S, matBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, false, S.matBuf, why ) )
	{
		ptDestroyScene( S );
		return false;
	}

	// Single combined staging buffer for all 4 scene arrays
	const VkDeviceSize stgOffVert   = 0;
	const VkDeviceSize stgOffIdx    = ( stgOffVert + vertBytes + 15 ) & ~VkDeviceSize( 15 );
	const VkDeviceSize stgOffTriMat = ( stgOffIdx + idxBytes + 15 ) & ~VkDeviceSize( 15 );
	const VkDeviceSize stgOffMat    = ( stgOffTriMat + triMatBytes + 15 ) & ~VkDeviceSize( 15 );
	const VkDeviceSize stgTotal     = stgOffMat + matBytes;

	PtBuf stg {};
	if ( !ptMakeBuf( S, stgTotal, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			false, true, stg, why ) )
	{
		ptDestroyScene( S );
		return false;
	}
	std::uint8_t * stgPtr = static_cast<std::uint8_t *>( stg.mapped );
	std::memcpy( stgPtr + stgOffVert,   verts.data(),   static_cast<std::size_t>( vertBytes ) );
	std::memcpy( stgPtr + stgOffIdx,    indices.data(), static_cast<std::size_t>( idxBytes ) );
	std::memcpy( stgPtr + stgOffTriMat, triMats.data(), static_cast<std::size_t>( triMatBytes ) );
	std::memcpy( stgPtr + stgOffMat,    mats.data(),    static_cast<std::size_t>( matBytes ) );

	// 3. Query BLAS build sizes & create BLAS
	VkAccelerationStructureGeometryKHR blasGeom { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
	blasGeom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
	blasGeom.flags = anyAlphaTest ? 0u : VK_GEOMETRY_OPAQUE_BIT_KHR;
	blasGeom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
	blasGeom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
	blasGeom.geometry.triangles.vertexData.deviceAddress = S.vertBuf.addr;
	blasGeom.geometry.triangles.vertexStride = sizeof( PtVertexGpu );
	blasGeom.geometry.triangles.maxVertex = vertCount - 1u;
	blasGeom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
	blasGeom.geometry.triangles.indexData.deviceAddress = S.idxBuf.addr;

	VkAccelerationStructureBuildGeometryInfoKHR blasInfo { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
	blasInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	blasInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
	blasInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	blasInfo.geometryCount = 1;
	blasInfo.pGeometries = &blasGeom;

	VkAccelerationStructureBuildSizesInfoKHR blasSizes { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
	S.fn.vkGetAccelerationStructureBuildSizesKHR( S.dh.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
		&blasInfo, &triCount, &blasSizes );

	if ( !ptMakeBuf( S, blasSizes.accelerationStructureSize,
			VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false, S.blasBuf, why ) )
	{
		ptDestroyBuf( S, stg );
		ptDestroyScene( S );
		return false;
	}
	VkAccelerationStructureCreateInfoKHR blasCi { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
	blasCi.buffer = S.blasBuf.buf;
	blasCi.size = blasSizes.accelerationStructureSize;
	blasCi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	if ( S.fn.vkCreateAccelerationStructureKHR( S.dh.dev, &blasCi, nullptr, &S.blas ) != VK_SUCCESS ) {
		ptDestroyBuf( S, stg );
		ptDestroyScene( S );
		why = "vkCreateAccelerationStructureKHR (BLAS) failed";
		return false;
	}

	VkAccelerationStructureDeviceAddressInfoKHR blasAddrInfo { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
	blasAddrInfo.accelerationStructure = S.blas;
	const VkDeviceAddress blasAddr = S.fn.vkGetAccelerationStructureDeviceAddressKHR( S.dh.dev, &blasAddrInfo );

	// 4. Create single-instance TLAS referencing the BLAS
	VkAccelerationStructureInstanceKHR inst {};
	inst.transform.matrix[0][0] = 1.0f;
	inst.transform.matrix[1][1] = 1.0f;
	inst.transform.matrix[2][2] = 1.0f;
	inst.instanceCustomIndex = 0;
	inst.mask = 0xFF;
	inst.instanceShaderBindingTableRecordOffset = 0;
	inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
	inst.accelerationStructureReference = blasAddr;

	PtBuf instBuf {};
	if ( !ptMakeBuf( S, sizeof( VkAccelerationStructureInstanceKHR ),
			VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true, true, instBuf, why ) )
	{
		ptDestroyBuf( S, stg );
		ptDestroyScene( S );
		return false;
	}
	std::memcpy( instBuf.mapped, &inst, sizeof( inst ) );

	VkAccelerationStructureGeometryKHR tlasGeom { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
	tlasGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	tlasGeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
	tlasGeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	tlasGeom.geometry.instances.arrayOfPointers = VK_FALSE;
	tlasGeom.geometry.instances.data.deviceAddress = instBuf.addr;

	VkAccelerationStructureBuildGeometryInfoKHR tlasInfo { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
	tlasInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	tlasInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
	tlasInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	tlasInfo.geometryCount = 1;
	tlasInfo.pGeometries = &tlasGeom;

	const std::uint32_t instCount = 1u;
	VkAccelerationStructureBuildSizesInfoKHR tlasSizes { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
	S.fn.vkGetAccelerationStructureBuildSizesKHR( S.dh.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
		&tlasInfo, &instCount, &tlasSizes );

	if ( !ptMakeBuf( S, tlasSizes.accelerationStructureSize,
			VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false, S.tlasBuf, why ) )
	{
		ptDestroyBuf( S, instBuf );
		ptDestroyBuf( S, stg );
		ptDestroyScene( S );
		return false;
	}
	VkAccelerationStructureCreateInfoKHR tlasCi { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
	tlasCi.buffer = S.tlasBuf.buf;
	tlasCi.size = tlasSizes.accelerationStructureSize;
	tlasCi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	if ( S.fn.vkCreateAccelerationStructureKHR( S.dh.dev, &tlasCi, nullptr, &S.tlas ) != VK_SUCCESS ) {
		ptDestroyBuf( S, instBuf );
		ptDestroyBuf( S, stg );
		ptDestroyScene( S );
		why = "vkCreateAccelerationStructureKHR (TLAS) failed";
		return false;
	}

	// 5. Allocate aligned shared scratch buffer for sequential BLAS -> TLAS build
	const VkDeviceSize align = std::max<VkDeviceSize>( S.dh.scratchAlign, 16 );
	const VkDeviceSize scratchNeed = std::max( blasSizes.buildScratchSize, tlasSizes.buildScratchSize ) + align;
	PtBuf scratch {};
	if ( !ptMakeBuf( S, scratchNeed, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false, scratch, why ) )
	{
		ptDestroyBuf( S, instBuf );
		ptDestroyBuf( S, stg );
		ptDestroyScene( S );
		return false;
	}
	const VkDeviceAddress alignedScratch = ( scratch.addr + ( align - 1 ) ) & ~( align - 1 );

	blasInfo.dstAccelerationStructure = S.blas;
	blasInfo.scratchData.deviceAddress = alignedScratch;
	tlasInfo.dstAccelerationStructure = S.tlas;
	tlasInfo.scratchData.deviceAddress = alignedScratch;

	VkAccelerationStructureBuildRangeInfoKHR blasRange {};
	blasRange.primitiveCount = triCount;
	const VkAccelerationStructureBuildRangeInfoKHR * pBlasRange = &blasRange;

	VkAccelerationStructureBuildRangeInfoKHR tlasRange {};
	tlasRange.primitiveCount = 1u;
	const VkAccelerationStructureBuildRangeInfoKHR * pTlasRange = &tlasRange;

	// 6. Execute upload + BLAS build + TLAS build in one command buffer
	const bool built = ptRunOneShot( S, [&]( VkCommandBuffer cmd ) {
		VkBufferCopy c0 { stgOffVert,   0, vertBytes };
		VkBufferCopy c1 { stgOffIdx,    0, idxBytes };
		VkBufferCopy c2 { stgOffTriMat, 0, triMatBytes };
		VkBufferCopy c3 { stgOffMat,    0, matBytes };
		S.fn.vkCmdCopyBuffer( cmd, stg.buf, S.vertBuf.buf,   1, &c0 );
		S.fn.vkCmdCopyBuffer( cmd, stg.buf, S.idxBuf.buf,    1, &c1 );
		S.fn.vkCmdCopyBuffer( cmd, stg.buf, S.triMatBuf.buf, 1, &c2 );
		S.fn.vkCmdCopyBuffer( cmd, stg.buf, S.matBuf.buf,    1, &c3 );

		VkMemoryBarrier mbCopy { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mbCopy.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		mbCopy.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
		S.fn.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 1, &mbCopy, 0, nullptr, 0, nullptr );

		S.fn.vkCmdBuildAccelerationStructuresKHR( cmd, 1, &blasInfo, &pBlasRange );

		VkMemoryBarrier mbBlas { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mbBlas.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		mbBlas.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
		S.fn.vkCmdPipelineBarrier( cmd,
			VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
			VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
			0, 1, &mbBlas, 0, nullptr, 0, nullptr );

		S.fn.vkCmdBuildAccelerationStructuresKHR( cmd, 1, &tlasInfo, &pTlasRange );

		VkMemoryBarrier mbTlas { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mbTlas.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		mbTlas.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
		S.fn.vkCmdPipelineBarrier( cmd,
			VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 1, &mbTlas, 0, nullptr, 0, nullptr );
	}, why );

	ptDestroyBuf( S, scratch );
	ptDestroyBuf( S, instBuf );
	ptDestroyBuf( S, stg );
	if ( !built ) {
		ptDestroyScene( S );
		return false;
	}

	S.vertCount = vertCount;
	S.triCount  = triCount;
	S.matCount  = static_cast<std::uint32_t>( mats.size() );
	return true;
}

bool traceFrameWithView( VkCommandBuffer cmd, VkImage outImage, VkImageView outView,
	std::uint32_t width, std::uint32_t height,
	VkImageLayout outOldLayout, VkImageLayout outFinalLayout,
	const CamParams & cam, int bounces, int spp, const SkyParams & sky,
	std::string & why )
{
	PtState & S = ptState();
	std::lock_guard<std::mutex> lock( S.mtx );

	if ( !S.initialized || !S.rtReady ) {
		why = "WwVkPathTrace is not initialized";
		return false;
	}
	if ( !S.tlas || S.triCount == 0 ) {
		why = "WwVkPathTrace has no scene uploaded";
		return false;
	}
	if ( !cmd || !outImage || !outView || width == 0 || height == 0 ) {
		why = "invalid traceFrameWithView arguments";
		return false;
	}

	// 1. Lazily create / resize RGBA32F progressive accumulation buffer
	if ( !S.accum.img || S.accum.w != width || S.accum.h != height ) {
		if ( S.accum.img )
			S.fn.vkDeviceWaitIdle( S.dh.dev );
		if ( !ptMakeImg2D( S, width, height, VK_FORMAT_R32G32B32A32_SFLOAT,
				VK_IMAGE_USAGE_STORAGE_BIT, S.accum, why ) )
			return false;
		S.accumFrames = 0;
		S.hasAccumKey = false;
	}

	const int clampedBounces = std::max( 1, std::min( bounces, 8 ) );
	const int clampedSpp     = std::max( 1, std::min( spp, 4 ) );
	const bool useHdri = ( ( sky.envFlags & 1u ) != 0u && sky.envImageView != VK_NULL_HANDLE );
	const VkImageView activeEnvView = useHdri ? sky.envImageView : S.dummyEnv.view;

	// 2. Auto-reset accumulation when camera, lighting, bounces, or resolution changes
	PtAccumKey curKey {};
	std::memcpy( curKey.camPos,   cam.pos,        sizeof( curKey.camPos ) );
	std::memcpy( curKey.camFwd,   cam.forward,    sizeof( curKey.camFwd ) );
	std::memcpy( curKey.camRight, cam.right,      sizeof( curKey.camRight ) );
	std::memcpy( curKey.camUp,    cam.up,         sizeof( curKey.camUp ) );
	std::memcpy( curKey.sunDir,   sky.sunDir,     sizeof( curKey.sunDir ) );
	curKey.sunInt = sky.sunIntensity;
	std::memcpy( curKey.sunCol,   sky.sunColor,   sizeof( curKey.sunCol ) );
	std::memcpy( curKey.skyZen,   sky.skyZenith,  sizeof( curKey.skyZen ) );
	std::memcpy( curKey.skyHor,   sky.skyHorizon, sizeof( curKey.skyHor ) );
	curKey.envExp = sky.envExposure;
	curKey.envYaw = sky.envYaw;
	curKey.envFlags = useHdri ? ( sky.envFlags | 1u ) : ( sky.envFlags & ~1u );
	curKey.envView = reinterpret_cast<std::uintptr_t>( activeEnvView );
	curKey.bounces = clampedBounces;
	curKey.width = width;
	curKey.height = height;

	if ( !S.hasAccumKey || !ptSameAccumKey( curKey, S.lastKey ) ) {
		S.accumFrames = 0;
		S.lastKey = curKey;
		S.hasAccumKey = true;
	}

	// 3. Populate per-frame UBO in ring slot
	const std::uint32_t slot = S.ringCur;
	S.ringCur = ( S.ringCur + 1u ) % kPtRingSlots;

	PtParamsGpu p {};
	p.camPosExp[0] = cam.pos[0];     p.camPosExp[1] = cam.pos[1];     p.camPosExp[2] = cam.pos[2];     p.camPosExp[3] = cam.exposure;
	p.camForwardFov[0] = cam.forward[0]; p.camForwardFov[1] = cam.forward[1]; p.camForwardFov[2] = cam.forward[2]; p.camForwardFov[3] = 0.0f;
	p.camRight[0] = cam.right[0];    p.camRight[1] = cam.right[1];    p.camRight[2] = cam.right[2];    p.camRight[3] = 0.0f;
	p.camUp[0] = cam.up[0];          p.camUp[1] = cam.up[1];          p.camUp[2] = cam.up[2];          p.camUp[3] = 0.0f;
	p.sunDirInt[0] = sky.sunDir[0];  p.sunDirInt[1] = sky.sunDir[1];  p.sunDirInt[2] = sky.sunDir[2];  p.sunDirInt[3] = sky.sunIntensity;
	p.sunColRad[0] = sky.sunColor[0]; p.sunColRad[1] = sky.sunColor[1]; p.sunColRad[2] = sky.sunColor[2]; p.sunColRad[3] = sky.sunCosRadius;
	p.skyZenExp[0] = sky.skyZenith[0]; p.skyZenExp[1] = sky.skyZenith[1]; p.skyZenExp[2] = sky.skyZenith[2]; p.skyZenExp[3] = sky.envExposure;
	p.skyHorYaw[0] = sky.skyHorizon[0]; p.skyHorYaw[1] = sky.skyHorizon[1]; p.skyHorYaw[2] = sky.skyHorizon[2]; p.skyHorYaw[3] = sky.envYaw;
	p.groundFlags[0] = sky.groundColor[0]; p.groundFlags[1] = sky.groundColor[1]; p.groundFlags[2] = sky.groundColor[2];
	std::memcpy( &p.groundFlags[3], &curKey.envFlags, sizeof( float ) );
	p.frameCfg[0] = width;
	p.frameCfg[1] = height;
	p.frameCfg[2] = S.accumFrames;
	p.frameCfg[3] = static_cast<std::uint32_t>( clampedBounces )
		| ( static_cast<std::uint32_t>( clampedSpp ) << 8u )
		| ( ( cam.tonemapMode & 0xFFu ) << 16u );
	std::memcpy( S.ubo[slot].mapped, &p, sizeof( p ) );

	// 4. Update ring slot descriptor set
	VkWriteDescriptorSetAccelerationStructureKHR asWrite { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
	asWrite.accelerationStructureCount = 1;
	asWrite.pAccelerationStructures = &S.tlas;

	VkDescriptorBufferInfo bVert   { S.vertBuf.buf,   0, VK_WHOLE_SIZE };
	VkDescriptorBufferInfo bIdx    { S.idxBuf.buf,    0, VK_WHOLE_SIZE };
	VkDescriptorBufferInfo bTriMat { S.triMatBuf.buf, 0, VK_WHOLE_SIZE };
	VkDescriptorBufferInfo bMat    { S.matBuf.buf,    0, VK_WHOLE_SIZE };
	VkDescriptorBufferInfo bUbo    { S.ubo[slot].buf, 0, sizeof( PtParamsGpu ) };
	VkDescriptorImageInfo  iAccum  { VK_NULL_HANDLE, S.accum.view,   VK_IMAGE_LAYOUT_GENERAL };
	VkDescriptorImageInfo  iOut    { VK_NULL_HANDLE, outView,        VK_IMAGE_LAYOUT_GENERAL };
	VkDescriptorImageInfo  iEnv    { VK_NULL_HANDLE, activeEnvView,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkDescriptorImageInfo  iSamp   { S.envSampler,   VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };

	VkDescriptorImageInfo iBaseArr[PtState::kMaxMatTex] {};
	VkDescriptorImageInfo iRmaosArr[PtState::kMaxMatTex] {};
	VkDescriptorImageInfo iNormArr[PtState::kMaxMatTex] {};
	VkDescriptorImageInfo iEmisArr[PtState::kMaxMatTex] {};
	VkDescriptorImageInfo iTex4Arr[PtState::kMaxMatTex] {};
	VkDescriptorImageInfo iTex5Arr[PtState::kMaxMatTex] {};
	for ( std::uint32_t ti = 0; ti < PtState::kMaxMatTex; ti++ ) {
		const bool bLive = ( S.matBaseViews[ti] && S.matBaseViews[ti] != S.dummyEnv.view );
		const bool rLive = ( S.matRmaosViews[ti] && S.matRmaosViews[ti] != S.dummyEnv.view );
		const bool nLive = ( S.matNormalViews[ti] && S.matNormalViews[ti] != S.dummyEnv.view );
		const bool eLive = ( S.matEmissiveViews[ti] && S.matEmissiveViews[ti] != S.dummyEnv.view );
		const bool t4Live = ( S.matTex4Views[ti] && S.matTex4Views[ti] != S.dummyEnv.view );
		const bool t5Live = ( S.matTex5Views[ti] && S.matTex5Views[ti] != S.dummyEnv.view );
		iBaseArr[ti]  = { VK_NULL_HANDLE, bLive ? S.matBaseViews[ti]     : S.dummyEnv.view, bLive ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		iRmaosArr[ti] = { VK_NULL_HANDLE, rLive ? S.matRmaosViews[ti]    : S.dummyEnv.view, rLive ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		iNormArr[ti]  = { VK_NULL_HANDLE, nLive ? S.matNormalViews[ti]   : S.dummyEnv.view, nLive ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		iEmisArr[ti]  = { VK_NULL_HANDLE, eLive ? S.matEmissiveViews[ti] : S.dummyEnv.view, eLive ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		iTex4Arr[ti]  = { VK_NULL_HANDLE, t4Live ? S.matTex4Views[ti]    : S.dummyEnv.view, t4Live ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		iTex5Arr[ti]  = { VK_NULL_HANDLE, t5Live ? S.matTex5Views[ti]    : S.dummyEnv.view, t5Live ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	}
	VkDescriptorImageInfo iMatSamp { S.matSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };

	VkWriteDescriptorSet w[17] {};
	for ( int i = 0; i < 17; i++ ) {
		w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		w[i].dstSet = S.dsets[slot];
		w[i].dstBinding = static_cast<std::uint32_t>( i );
		w[i].descriptorCount = 1;
	}
	w[0].descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR; w[0].pNext = &asWrite;
	w[1].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;             w[1].pBufferInfo = &bVert;
	w[2].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;             w[2].pBufferInfo = &bIdx;
	w[3].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;             w[3].pBufferInfo = &bTriMat;
	w[4].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;             w[4].pBufferInfo = &bMat;
	w[5].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;              w[5].pImageInfo = &iAccum;
	w[6].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;              w[6].pImageInfo = &iOut;
	w[7].descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[7].pImageInfo = &iEnv;
	w[8].descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLER;                    w[8].pImageInfo = &iSamp;
	w[9].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;             w[9].pBufferInfo = &bUbo;
	w[10].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[10].descriptorCount = PtState::kMaxMatTex; w[10].pImageInfo = iBaseArr;
	w[11].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[11].descriptorCount = PtState::kMaxMatTex; w[11].pImageInfo = iRmaosArr;
	w[12].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;                    w[12].pImageInfo = &iMatSamp;
	w[13].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[13].descriptorCount = PtState::kMaxMatTex; w[13].pImageInfo = iNormArr;
	w[14].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[14].descriptorCount = PtState::kMaxMatTex; w[14].pImageInfo = iEmisArr;
	w[15].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[15].descriptorCount = PtState::kMaxMatTex; w[15].pImageInfo = iTex4Arr;
	w[16].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;              w[16].descriptorCount = PtState::kMaxMatTex; w[16].pImageInfo = iTex5Arr;
	S.fn.vkUpdateDescriptorSets( S.dh.dev, 17, w, 0, nullptr );

	// 5. Image layout barriers before compute dispatch
	VkImageMemoryBarrier preBarriers[2] {};
	std::uint32_t preCount = 0;

	if ( S.accum.layout != VK_IMAGE_LAYOUT_GENERAL ) {
		VkImageMemoryBarrier & b = preBarriers[preCount++];
		b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		b.oldLayout = S.accum.layout;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = S.accum.img;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b.srcAccessMask = 0;
		b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		S.accum.layout = VK_IMAGE_LAYOUT_GENERAL;
	} else {
		VkImageMemoryBarrier & b = preBarriers[preCount++];
		b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = S.accum.img;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	}

	{
		VkImageMemoryBarrier & b = preBarriers[preCount++];
		b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		b.oldLayout = outOldLayout;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = outImage;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b.srcAccessMask = ( outOldLayout == VK_IMAGE_LAYOUT_UNDEFINED ) ? 0u : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	}

	S.fn.vkCmdPipelineBarrier( cmd,
		VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		0, 0, nullptr, 0, nullptr, preCount, preBarriers );

	// 6. Dispatch 8x8 compute path tracer
	S.fn.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipe );
	S.fn.vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipeLayout, 0, 1, &S.dsets[slot], 0, nullptr );
	S.fn.vkCmdDispatch( cmd, ( width + 7u ) / 8u, ( height + 7u ) / 8u, 1u );

	// 7. Transition output image to caller's requested final layout
	if ( outFinalLayout != VK_IMAGE_LAYOUT_GENERAL ) {
		VkImageMemoryBarrier post { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		post.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		post.newLayout = outFinalLayout;
		post.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		post.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		post.image = outImage;
		post.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		post.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
		S.fn.vkCmdPipelineBarrier( cmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			0, 0, nullptr, 0, nullptr, 1, &post );
	}

	S.accumFrames++;
	return true;
}

bool traceFrame( VkCommandBuffer cmd, VkImage outImage,
	const CamParams & cam, int bounces, int spp, const SkyParams & sky,
	std::uint32_t width, std::uint32_t height, VkFormat outFormat,
	VkImageLayout outOldLayout, VkImageLayout outFinalLayout,
	std::string & why )
{
	VkImageView view = VK_NULL_HANDLE;
	{
		PtState & S = ptState();
		std::lock_guard<std::mutex> lock( S.mtx );
		if ( !S.initialized || !S.rtReady ) {
			why = "WwVkPathTrace is not initialized";
			return false;
		}
		if ( !outImage ) {
			why = "null outImage in WwVkPathTrace::traceFrame";
			return false;
		}
		auto it = S.outViewCache.find( outImage );
		if ( it != S.outViewCache.end() && it->second.fmt == outFormat && it->second.view != VK_NULL_HANDLE ) {
			view = it->second.view;
		} else {
			if ( it != S.outViewCache.end() && it->second.view != VK_NULL_HANDLE )
				S.fn.vkDestroyImageView( S.dh.dev, it->second.view, nullptr );
			VkImageViewCreateInfo vi { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
			vi.image = outImage;
			vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
			vi.format = outFormat;
			vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			if ( S.fn.vkCreateImageView( S.dh.dev, &vi, nullptr, &view ) != VK_SUCCESS ) {
				why = "vkCreateImageView failed for outImage";
				return false;
			}
			S.outViewCache[outImage] = { view, outFormat };
		}
	}
	return traceFrameWithView( cmd, outImage, view, width, height, outOldLayout, outFinalLayout,
		cam, bounces, spp, sky, why );
}

} // namespace WwVkPathTrace
