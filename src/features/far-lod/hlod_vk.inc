/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

/* Wave 149A: Headless Vulkan 1.2 + Hardware RT (VK_KHR_ray_query) compute backend for HLOD baking.
 * Included at the bottom of src/features/gi/bakert.cpp (reusing bakert::dev(), vk.*, makeBuf, upload,
 * begin, submitWait, pipeline, freeBuf, and D.m mutex — zero duplicate Vulkan device or loader code).
 * Not a standalone translation unit: do NOT add to NifSkope.pro SOURCES. */

#include "features/far-lod/hlod_vk.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <vector>

namespace hlodvk_spv {
#include "features/far-lod/hlod_bc7.spv.h"
#include "features/far-lod/hlod_ray_rt.spv.h"
#include "features/far-lod/hlod_ray_bvh.spv.h"
#include "features/far-lod/hlod_primary_rt.spv.h"
}

struct HlodVkScene
{
	bool useRt = false;
	int triCount = 0;
	// RT path (VK_KHR_acceleration_structure + VK_KHR_ray_query)
	VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
	VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
	bakert::Buf blasBuf;
	bakert::Buf tlasBuf;
	bakert::Buf triVertBuf;
	bakert::Buf triClBuf;
	// Pure Vulkan 1.2 BVH-SSBO fallback
	bakert::Buf bvhNodeBuf;
	bakert::Buf bvhTriBuf;
};

namespace bakert {
namespace {

struct HlodBc7Push
{
	int32_t uPass, uW, uH, uBw;
	int32_t uFirst, uCount, pad0, pad1;
	int32_t uWt[4];
};
static_assert( sizeof( HlodBc7Push ) == 48, "HlodBc7Push must be 48 bytes (std430)" );

struct HlodRayPush
{
	uint32_t mode, first, count, lightCount;
};
static_assert( sizeof( HlodRayPush ) == 16, "HlodRayPush must be 16 bytes" );

struct HlodPrimaryPush
{
	uint32_t first, count, pad0, pad1;
};
static_assert( sizeof( HlodPrimaryPush ) == 16, "HlodPrimaryPush must be 16 bytes" );

struct HlodVkState
{
	bool bc7Tried = false, bc7Ok = false;
	VkDescriptorSetLayout dslBc7 = VK_NULL_HANDLE;
	VkPipelineLayout plBc7 = VK_NULL_HANDLE;
	VkPipeline pipeBc7 = VK_NULL_HANDLE;
	VkDescriptorPool dpoolBc7 = VK_NULL_HANDLE;
	VkDescriptorSet dsBc7 = VK_NULL_HANDLE;
	Buf bc7In, bc7Out, bc7Err, bc7List;
	double bc7BlocksPerMs[3] = { 0.0, 0.0, 0.0 };

	bool rayTried = false, rayRtOk = false, rayBvhOk = false;
	VkDescriptorSetLayout dslRt = VK_NULL_HANDLE;
	VkPipelineLayout plRt = VK_NULL_HANDLE;
	VkPipeline pipeRt = VK_NULL_HANDLE;
	VkDescriptorSetLayout dslBvh = VK_NULL_HANDLE;
	VkPipelineLayout plBvh = VK_NULL_HANDLE;
	VkPipeline pipeBvh = VK_NULL_HANDLE;
	VkDescriptorPool dpoolRay = VK_NULL_HANDLE;
	VkDescriptorSet dsRt = VK_NULL_HANDLE;
	VkDescriptorSet dsBvh = VK_NULL_HANDLE;
	Buf dummyBuf;
	Buf vertInBuf, vertOutBuf;
	Buf texInBuf, texOutBuf, lightBuf;

	bool primaryTried = false, primaryRtOk = false;
	VkDescriptorSetLayout dslPrimaryRt = VK_NULL_HANDLE;
	VkPipelineLayout plPrimaryRt = VK_NULL_HANDLE;
	VkPipeline pipePrimaryRt = VK_NULL_HANDLE;
	VkDescriptorPool dpoolPrimaryRt = VK_NULL_HANDLE;
	VkDescriptorSet dsPrimaryRt = VK_NULL_HANDLE;
	Buf primaryInBuf, primaryOutBuf;
};

HlodVkState & hlodVkState()
{
	static HlodVkState s;
	return s;
}

bool hlodEnsureHostBuf( Dev & D, Buf & b, VkDeviceSize bytes, VkBufferUsageFlags usage, bool cached = false )
{
	if ( b.b && b.size >= bytes )
		return true;
	freeBuf( D, b );
	const VkDeviceSize alloc = std::max<VkDeviceSize>( bytes, 256 );
	if ( cached )
		return makeBuf( D, alloc, usage, { kHost | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, kHost }, b );
	return makeBuf( D, alloc, usage, { kHost | kDevLocal, kHost }, b );
}

bool hlodEnsureBc7Pipe( Dev & D )
{
	HlodVkState & S = hlodVkState();
	if ( S.bc7Tried )
		return S.bc7Ok;
	S.bc7Tried = true;
	if ( !D.ok )
		return false;

	std::array<VkDescriptorSetLayoutBinding, 4> binds{};
	for ( uint32_t i = 0; i < 4; i++ ) {
		binds[i].binding = i;
		binds[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		binds[i].descriptorCount = 1;
		binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}
	VkDescriptorSetLayoutCreateInfo dli{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	dli.bindingCount = uint32_t( binds.size() );
	dli.pBindings = binds.data();
	if ( vk.vkCreateDescriptorSetLayout( D.dev, &dli, nullptr, &S.dslBc7 ) != VK_SUCCESS )
		return false;

	VkPushConstantRange pcr{};
	pcr.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	pcr.offset = 0;
	pcr.size = sizeof( HlodBc7Push );
	VkPipelineLayoutCreateInfo pli{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pli.setLayoutCount = 1;
	pli.pSetLayouts = &S.dslBc7;
	pli.pushConstantRangeCount = 1;
	pli.pPushConstantRanges = &pcr;
	if ( vk.vkCreatePipelineLayout( D.dev, &pli, nullptr, &S.plBc7 ) != VK_SUCCESS )
		return false;

	S.pipeBc7 = pipeline( D, hlodvk_spv::hlod_vk_bc7_spv, sizeof( hlodvk_spv::hlod_vk_bc7_spv ), S.plBc7 );
	if ( !S.pipeBc7 )
		return false;

	VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 };
	VkDescriptorPoolCreateInfo dpi{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	dpi.maxSets = 1;
	dpi.poolSizeCount = 1;
	dpi.pPoolSizes = &ps;
	if ( vk.vkCreateDescriptorPool( D.dev, &dpi, nullptr, &S.dpoolBc7 ) != VK_SUCCESS )
		return false;

	VkDescriptorSetAllocateInfo dai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorPool = S.dpoolBc7;
	dai.descriptorSetCount = 1;
	dai.pSetLayouts = &S.dslBc7;
	if ( vk.vkAllocateDescriptorSets( D.dev, &dai, &S.dsBc7 ) != VK_SUCCESS )
		return false;

	S.bc7Ok = true;
	return true;
}

bool hlodEnsureRayPipes( Dev & D )
{
	HlodVkState & S = hlodVkState();
	if ( S.rayTried )
		return S.rayRtOk || S.rayBvhOk;
	S.rayTried = true;
	if ( !D.ok )
		return false;

	if ( !makeBuf( D, 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, { kHost }, S.dummyBuf ) )
		return false;
	std::memset( S.dummyBuf.map, 0, 256 );

	VkPushConstantRange pcr{};
	pcr.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	pcr.offset = 0;
	pcr.size = sizeof( HlodRayPush );

	std::vector<VkDescriptorPoolSize> poolSizes;
	poolSizes.push_back( { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16 } );
	if ( D.rt )
		poolSizes.push_back( { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2 } );
	VkDescriptorPoolCreateInfo dpi{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	dpi.maxSets = 2;
	dpi.poolSizeCount = uint32_t( poolSizes.size() );
	dpi.pPoolSizes = poolSizes.data();
	if ( vk.vkCreateDescriptorPool( D.dev, &dpi, nullptr, &S.dpoolRay ) != VK_SUCCESS )
		return false;

	// Pure Vulkan 1.2 BVH-SSBO fallback pipeline (always built)
	{
		std::array<VkDescriptorSetLayoutBinding, 7> binds{};
		for ( uint32_t i = 0; i < 7; i++ ) {
			binds[i].binding = i;
			binds[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			binds[i].descriptorCount = 1;
			binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		}
		VkDescriptorSetLayoutCreateInfo dli{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
		dli.bindingCount = uint32_t( binds.size() );
		dli.pBindings = binds.data();
		if ( vk.vkCreateDescriptorSetLayout( D.dev, &dli, nullptr, &S.dslBvh ) == VK_SUCCESS ) {
			VkPipelineLayoutCreateInfo pli{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
			pli.setLayoutCount = 1;
			pli.pSetLayouts = &S.dslBvh;
			pli.pushConstantRangeCount = 1;
			pli.pPushConstantRanges = &pcr;
			if ( vk.vkCreatePipelineLayout( D.dev, &pli, nullptr, &S.plBvh ) == VK_SUCCESS ) {
				S.pipeBvh = pipeline( D, hlodvk_spv::hlod_vk_hlod_ray_bvh_spv, sizeof( hlodvk_spv::hlod_vk_hlod_ray_bvh_spv ), S.plBvh );
				VkDescriptorSetAllocateInfo dai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
				dai.descriptorPool = S.dpoolRay;
				dai.descriptorSetCount = 1;
				dai.pSetLayouts = &S.dslBvh;
				if ( S.pipeBvh && vk.vkAllocateDescriptorSets( D.dev, &dai, &S.dsBvh ) == VK_SUCCESS )
					S.rayBvhOk = true;
			}
		}
	}

	// Hardware RT (VK_KHR_ray_query) pipeline when D.rt is active
	if ( D.rt ) {
		std::array<VkDescriptorSetLayoutBinding, 7> binds{};
		binds[0].binding = 0;
		binds[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		binds[0].descriptorCount = 1;
		binds[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		for ( uint32_t i = 1; i < 7; i++ ) {
			binds[i].binding = i;
			binds[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			binds[i].descriptorCount = 1;
			binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		}
		VkDescriptorSetLayoutCreateInfo dli{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
		dli.bindingCount = uint32_t( binds.size() );
		dli.pBindings = binds.data();
		if ( vk.vkCreateDescriptorSetLayout( D.dev, &dli, nullptr, &S.dslRt ) == VK_SUCCESS ) {
			VkPipelineLayoutCreateInfo pli{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
			pli.setLayoutCount = 1;
			pli.pSetLayouts = &S.dslRt;
			pli.pushConstantRangeCount = 1;
			pli.pPushConstantRanges = &pcr;
			if ( vk.vkCreatePipelineLayout( D.dev, &pli, nullptr, &S.plRt ) == VK_SUCCESS ) {
				S.pipeRt = pipeline( D, hlodvk_spv::hlod_vk_hlod_ray_rt_spv, sizeof( hlodvk_spv::hlod_vk_hlod_ray_rt_spv ), S.plRt );
				VkDescriptorSetAllocateInfo dai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
				dai.descriptorPool = S.dpoolRay;
				dai.descriptorSetCount = 1;
				dai.pSetLayouts = &S.dslRt;
				if ( S.pipeRt && vk.vkAllocateDescriptorSets( D.dev, &dai, &S.dsRt ) == VK_SUCCESS )
					S.rayRtOk = true;
			}
		}
	}

	return S.rayRtOk || S.rayBvhOk;
}

bool hlodEnsurePrimaryRtPipe( Dev & D )
{
	HlodVkState & S = hlodVkState();
	if ( S.primaryTried )
		return S.primaryRtOk;
	S.primaryTried = true;
	if ( !D.ok || !D.rt )
		return false;

	std::array<VkDescriptorSetLayoutBinding, 3> binds{};
	binds[0].binding = 0;
	binds[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
	binds[0].descriptorCount = 1;
	binds[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	for ( uint32_t i = 1; i < 3; i++ ) {
		binds[i].binding = i;
		binds[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		binds[i].descriptorCount = 1;
		binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}
	VkDescriptorSetLayoutCreateInfo dli{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	dli.bindingCount = uint32_t( binds.size() );
	dli.pBindings = binds.data();
	if ( vk.vkCreateDescriptorSetLayout( D.dev, &dli, nullptr, &S.dslPrimaryRt ) != VK_SUCCESS )
		return false;

	VkPushConstantRange pcr{};
	pcr.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	pcr.offset = 0;
	pcr.size = sizeof( HlodPrimaryPush );
	VkPipelineLayoutCreateInfo pli{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pli.setLayoutCount = 1;
	pli.pSetLayouts = &S.dslPrimaryRt;
	pli.pushConstantRangeCount = 1;
	pli.pPushConstantRanges = &pcr;
	if ( vk.vkCreatePipelineLayout( D.dev, &pli, nullptr, &S.plPrimaryRt ) != VK_SUCCESS )
		return false;

	S.pipePrimaryRt = pipeline( D, hlodvk_spv::hlod_vk_hlod_primary_rt_spv, sizeof( hlodvk_spv::hlod_vk_hlod_primary_rt_spv ), S.plPrimaryRt );
	if ( !S.pipePrimaryRt )
		return false;

	std::array<VkDescriptorPoolSize, 2> poolSizes{ {
		{ VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 },
	} };
	VkDescriptorPoolCreateInfo dpi{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	dpi.maxSets = 1;
	dpi.poolSizeCount = uint32_t( poolSizes.size() );
	dpi.pPoolSizes = poolSizes.data();
	if ( vk.vkCreateDescriptorPool( D.dev, &dpi, nullptr, &S.dpoolPrimaryRt ) != VK_SUCCESS )
		return false;

	VkDescriptorSetAllocateInfo dai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorPool = S.dpoolPrimaryRt;
	dai.descriptorSetCount = 1;
	dai.pSetLayouts = &S.dslPrimaryRt;
	if ( vk.vkAllocateDescriptorSets( D.dev, &dai, &S.dsPrimaryRt ) != VK_SUCCESS )
		return false;

	S.primaryRtOk = true;
	return true;
}

void hlodWriteRayDescriptors( Dev & D, const HlodVkScene & sc,
	VkBuffer bVertIn, VkBuffer bVertOut, VkBuffer bTexIn, VkBuffer bLights, VkBuffer bTexOut )
{
	HlodVkState & S = hlodVkState();
	VkDescriptorBufferInfo bi[7]{};
	VkWriteDescriptorSet ws[7]{};
	VkWriteDescriptorSetAccelerationStructureKHR asInfo{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
	VkDescriptorSet dstSet = sc.useRt ? S.dsRt : S.dsBvh;

	if ( sc.useRt ) {
		asInfo.accelerationStructureCount = 1;
		asInfo.pAccelerationStructures = &sc.tlas;
		ws[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[0].pNext = &asInfo;
		ws[0].dstSet = dstSet;
		ws[0].dstBinding = 0;
		ws[0].descriptorCount = 1;
		ws[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		bi[1] = { sc.triClBuf.b, 0, VK_WHOLE_SIZE };
	} else {
		bi[0] = { sc.bvhNodeBuf.b, 0, VK_WHOLE_SIZE };
		ws[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[0].dstSet = dstSet;
		ws[0].dstBinding = 0;
		ws[0].descriptorCount = 1;
		ws[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		ws[0].pBufferInfo = &bi[0];
		bi[1] = { sc.bvhTriBuf.b, 0, VK_WHOLE_SIZE };
	}
	bi[2] = { bVertIn ? bVertIn : S.dummyBuf.b, 0, VK_WHOLE_SIZE };
	bi[3] = { bVertOut ? bVertOut : S.dummyBuf.b, 0, VK_WHOLE_SIZE };
	bi[4] = { bTexIn ? bTexIn : S.dummyBuf.b, 0, VK_WHOLE_SIZE };
	bi[5] = { bLights ? bLights : S.dummyBuf.b, 0, VK_WHOLE_SIZE };
	bi[6] = { bTexOut ? bTexOut : S.dummyBuf.b, 0, VK_WHOLE_SIZE };

	for ( uint32_t i = 1; i < 7; i++ ) {
		ws[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[i].dstSet = dstSet;
		ws[i].dstBinding = i;
		ws[i].descriptorCount = 1;
		ws[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		ws[i].pBufferInfo = &bi[i];
	}
	vk.vkUpdateDescriptorSets( D.dev, 7, ws, 0, nullptr );
}

void hlodHostReadBarrier( Dev & D )
{
	VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	vk.vkCmdPipelineBarrier( D.cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
}

std::atomic<bool> gHlodVkForceCpu{ false };

} // namespace
} // namespace bakert

void hlodVkSetForceCpu( bool force )
{
	bakert::gHlodVkForceCpu.store( force, std::memory_order_relaxed );
}

bool hlodVkForceCpu()
{
	return bakert::gHlodVkForceCpu.load( std::memory_order_relaxed );
}

bool hlodVkAvailable()
{
	if ( hlodVkForceCpu() )
		return false;
	return bakert::dev().ok;
}

bool hlodVkHasRt()
{
	if ( hlodVkForceCpu() )
		return false;
	const auto & D = bakert::dev();
	return D.ok && D.rt;
}

const char * hlodVkDeviceName()
{
	if ( hlodVkForceCpu() )
		return "";
	const auto & D = bakert::dev();
	return D.ok ? D.name.c_str() : "";
}

bool hlodVkEncodeBc7( const quint32 * argbPx, int w, int h, const int wt[4], quint8 * outBlocks )
{
	if ( hlodVkForceCpu() || !argbPx || !outBlocks || w <= 0 || h <= 0 )
		return false;
	for ( int c = 0; c < 4; c++ )
		if ( wt[c] > 500 )
			return false;
	const int bw = ( w + 3 ) / 4, bh = ( h + 3 ) / 4;
	const int nb = bw * bh;
	if ( nb < 256 )
		return false;

	auto & D = bakert::dev();
	if ( !D.ok )
		return false;
	std::lock_guard<std::mutex> lock( D.m );
	if ( !bakert::hlodEnsureBc7Pipe( D ) )
		return false;

	auto & S = bakert::hlodVkState();
	const VkDeviceSize inBytes = VkDeviceSize( w ) * VkDeviceSize( h ) * 4;
	const VkDeviceSize outBytes = VkDeviceSize( nb ) * 16;
	const VkDeviceSize errBytes = VkDeviceSize( nb ) * 4;
	const VkDeviceSize listBytes = VkDeviceSize( nb ) * 4;
	if ( !bakert::hlodEnsureHostBuf( D, S.bc7In, inBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT )
		|| !bakert::hlodEnsureHostBuf( D, S.bc7Out, outBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true )
		|| !bakert::hlodEnsureHostBuf( D, S.bc7Err, errBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true )
		|| !bakert::hlodEnsureHostBuf( D, S.bc7List, listBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT ) )
	{
		return false;
	}

	std::memcpy( S.bc7In.map, argbPx, size_t( inBytes ) );

	VkDescriptorBufferInfo bi[4] = {
		{ S.bc7In.b, 0, VK_WHOLE_SIZE },
		{ S.bc7Out.b, 0, VK_WHOLE_SIZE },
		{ S.bc7Err.b, 0, VK_WHOLE_SIZE },
		{ S.bc7List.b, 0, VK_WHOLE_SIZE }
	};
	VkWriteDescriptorSet ws[4]{};
	for ( uint32_t i = 0; i < 4; i++ ) {
		ws[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[i].dstSet = S.dsBc7;
		ws[i].dstBinding = i;
		ws[i].descriptorCount = 1;
		ws[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		ws[i].pBufferInfo = &bi[i];
	}
	bakert::vk.vkUpdateDescriptorSets( D.dev, 4, ws, 0, nullptr );

	constexpr double kTargetMs = 150.0;
	constexpr int kFirstBatch = 4096;
	std::vector<int32_t> activeList;
	for ( int pass = 0; pass < 3; pass++ ) {
		int todo = nb;
		if ( pass > 0 ) {
			const auto * errs = static_cast<const int32_t *>( S.bc7Err.map );
			activeList.clear();
			activeList.reserve( size_t( nb ) );
			for ( int b = 0; b < nb; b++ )
				if ( errs[b] > 0 )
					activeList.push_back( b );
			todo = int( activeList.size() );
			if ( todo == 0 )
				break;
			std::memcpy( S.bc7List.map, activeList.data(), size_t( todo ) * 4 );
		}
		double & perMs = S.bc7BlocksPerMs[pass];
		for ( int first = 0; first < todo; ) {
			int count = ( perMs > 0.0 ) ? int( perMs * kTargetMs ) : kFirstBatch;
			count = std::max( 256, std::min( ( ( count + 63 ) / 64 ) * 64, 1 << 20 ) );
			count = std::min( count, todo - first );

			bakert::HlodBc7Push pc{};
			pc.uPass = pass;
			pc.uW = w;
			pc.uH = h;
			pc.uBw = bw;
			pc.uFirst = first;
			pc.uCount = count;
			for ( int c = 0; c < 4; c++ ) pc.uWt[c] = wt[c];

			const auto t0 = std::chrono::steady_clock::now();
			if ( !bakert::begin( D ) )
				return false;
			bakert::vk.vkCmdBindPipeline( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipeBc7 );
			bakert::vk.vkCmdBindDescriptorSets( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.plBc7, 0, 1, &S.dsBc7, 0, nullptr );
			bakert::vk.vkCmdPushConstants( D.cb, S.plBc7, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( pc ), &pc );
			bakert::vk.vkCmdDispatch( D.cb, uint32_t( ( count + 63 ) / 64 ), 1, 1 );
			bakert::hlodHostReadBarrier( D );
			if ( !bakert::submitWait( D ) )
				return false;
			const double ms = std::max( 1.0, std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count() );
			const double rate = double( count ) / ms;
			perMs = ( perMs > 0.0 ) ? ( std::min( perMs, rate ) * 0.5 + rate * 0.5 ) : rate;
			first += count;
		}
	}

	std::memcpy( outBlocks, S.bc7Out.map, size_t( outBytes ) );
	return true;
}

HlodVkScene * hlodVkCreateScene( const float * triVerts3x3, const int32_t * triClusterIds, int triCount,
	const HlodVkBvhNode * bvhNodes, int nodeCount, const HlodVkBvhTri * bvhTris, int bvhTriCount )
{
	if ( hlodVkForceCpu() )
		return nullptr;
	auto & D = bakert::dev();
	if ( !D.ok || triCount <= 0 )
		return nullptr;
	std::lock_guard<std::mutex> lock( D.m );
	if ( !bakert::hlodEnsureRayPipes( D ) )
		return nullptr;

	auto & S = bakert::hlodVkState();
	auto * sc = new HlodVkScene();
	sc->triCount = triCount;

	// Prefer hardware RT (VK_KHR_acceleration_structure + VK_KHR_ray_query) when available
	if ( S.rayRtOk && triVerts3x3 && triClusterIds ) {
		const VkBufferUsageFlags asIn = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
			| VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		const VkBufferUsageFlags asu = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR
			| VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		bool ok = bakert::upload( D, triVerts3x3, size_t( triCount ) * 36, asIn, sc->triVertBuf )
			&& bakert::upload( D, triClusterIds, size_t( triCount ) * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, sc->triClBuf );

		if ( ok ) {
			VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
			g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
			// Leave non-opaque so RAY_FLAG_NONE (isSharedP != 0) enters candidate cluster filter while
			// RAY_FLAG_FORCE_OPAQUE (isSharedP == 0) runs pure fixed-function RT core opaque traversal!
			g.flags = 0;
			auto & tr = g.geometry.triangles;
			tr.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
			tr.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
			tr.vertexData.deviceAddress = sc->triVertBuf.addr;
			tr.vertexStride = 12;
			tr.maxVertex = uint32_t( triCount ) * 3u - 1u;
			tr.indexType = VK_INDEX_TYPE_NONE_KHR;

			const uint32_t primCount = uint32_t( triCount );
			VkAccelerationStructureBuildGeometryInfoKHR bi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
			bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
			bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
			bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
			bi.geometryCount = 1;
			bi.pGeometries = &g;
			VkAccelerationStructureBuildSizesInfoKHR bs{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
			bakert::vk.vkGetAccelerationStructureBuildSizesKHR( D.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &primCount, &bs );

			ok = bakert::makeBuf( D, bs.accelerationStructureSize, asu, { bakert::kDevLocal, bakert::kHost }, sc->blasBuf );
			if ( ok ) {
				VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
				ci.buffer = sc->blasBuf.b;
				ci.size = bs.accelerationStructureSize;
				ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
				ok = bakert::vk.vkCreateAccelerationStructureKHR( D.dev, &ci, nullptr, &sc->blas ) == VK_SUCCESS;
			}

			bakert::Buf instBuf, scratchBuf;
			if ( ok ) {
				VkAccelerationStructureDeviceAddressInfoKHR ai{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
				ai.accelerationStructure = sc->blas;
				const VkDeviceAddress blasAddr = bakert::vk.vkGetAccelerationStructureDeviceAddressKHR( D.dev, &ai );

				VkAccelerationStructureInstanceKHR inst{};
				inst.transform.matrix[0][0] = inst.transform.matrix[1][1] = inst.transform.matrix[2][2] = 1.0f;
				inst.mask = 0xFF;
				inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
				inst.accelerationStructureReference = blasAddr;
				ok = bakert::makeBuf( D, sizeof( inst ), asIn, { bakert::kHost }, instBuf );
				if ( ok )
					std::memcpy( instBuf.map, &inst, sizeof( inst ) );

				VkAccelerationStructureGeometryKHR tg{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
				tg.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
				tg.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
				tg.geometry.instances.data.deviceAddress = instBuf.addr;

				VkAccelerationStructureBuildGeometryInfoKHR ti{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
				ti.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
				ti.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
				ti.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
				ti.geometryCount = 1;
				ti.pGeometries = &tg;
				const uint32_t one = 1;
				VkAccelerationStructureBuildSizesInfoKHR ts{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
				bakert::vk.vkGetAccelerationStructureBuildSizesKHR( D.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &ti, &one, &ts );

				ok = ok && bakert::makeBuf( D, ts.accelerationStructureSize, asu, { bakert::kDevLocal, bakert::kHost }, sc->tlasBuf );
				if ( ok ) {
					VkAccelerationStructureCreateInfoKHR tci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
					tci.buffer = sc->tlasBuf.b;
					tci.size = ts.accelerationStructureSize;
					tci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
					ok = bakert::vk.vkCreateAccelerationStructureKHR( D.dev, &tci, nullptr, &sc->tlas ) == VK_SUCCESS;
				}

				const VkDeviceSize scSz = std::max( bs.buildScratchSize, ts.buildScratchSize ) + D.scratchAlign;
				ok = ok && bakert::makeBuf( D, scSz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
					{ bakert::kDevLocal, bakert::kHost }, scratchBuf );
				if ( ok ) {
					const VkDeviceAddress sa = ( scratchBuf.addr + D.scratchAlign - 1 ) / D.scratchAlign * D.scratchAlign;
					bi.dstAccelerationStructure = sc->blas;
					bi.scratchData.deviceAddress = sa;
					ti.dstAccelerationStructure = sc->tlas;
					ti.scratchData.deviceAddress = sa;
					VkAccelerationStructureBuildRangeInfoKHR br{};
					br.primitiveCount = primCount;
					VkAccelerationStructureBuildRangeInfoKHR trng{};
					trng.primitiveCount = 1;
					const VkAccelerationStructureBuildRangeInfoKHR * pbr = &br;
					const VkAccelerationStructureBuildRangeInfoKHR * ptr = &trng;
					ok = bakert::begin( D );
					if ( ok ) {
						bakert::vk.vkCmdBuildAccelerationStructuresKHR( D.cb, 1, &bi, &pbr );
						VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
						mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
						mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
						bakert::vk.vkCmdPipelineBarrier( D.cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
							VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, nullptr, 0, nullptr );
						bakert::vk.vkCmdBuildAccelerationStructuresKHR( D.cb, 1, &ti, &ptr );
						ok = bakert::submitWait( D );
					}
				}
			}
			bakert::freeBuf( D, scratchBuf );
			bakert::freeBuf( D, instBuf );
			// Release vertex upload buffer once BLAS is built (BLAS stores its own triangle data)
			bakert::freeBuf( D, sc->triVertBuf );
		}
		if ( ok ) {
			sc->useRt = true;
			return sc;
		}
		// Clean up partial RT state before trying BVH-SSBO fallback
		if ( sc->tlas ) { bakert::vk.vkDestroyAccelerationStructureKHR( D.dev, sc->tlas, nullptr ); sc->tlas = VK_NULL_HANDLE; }
		if ( sc->blas ) { bakert::vk.vkDestroyAccelerationStructureKHR( D.dev, sc->blas, nullptr ); sc->blas = VK_NULL_HANDLE; }
		bakert::freeBuf( D, sc->tlasBuf );
		bakert::freeBuf( D, sc->blasBuf );
		bakert::freeBuf( D, sc->triVertBuf );
		bakert::freeBuf( D, sc->triClBuf );
	}

	// Pure Vulkan 1.2 BVH-SSBO fallback
	if ( S.rayBvhOk && bvhNodes && nodeCount > 0 && bvhTris && bvhTriCount > 0 ) {
		const bool ok = bakert::upload( D, bvhNodes, size_t( nodeCount ) * sizeof( HlodVkBvhNode ),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, sc->bvhNodeBuf )
			&& bakert::upload( D, bvhTris, size_t( bvhTriCount ) * sizeof( HlodVkBvhTri ),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, sc->bvhTriBuf );
		if ( ok ) {
			sc->useRt = false;
			return sc;
		}
		bakert::freeBuf( D, sc->bvhNodeBuf );
		bakert::freeBuf( D, sc->bvhTriBuf );
	}

	delete sc;
	return nullptr;
}

void hlodVkDestroyScene( HlodVkScene * sc )
{
	if ( !sc )
		return;
	auto & D = bakert::dev();
	if ( D.ok ) {
		std::lock_guard<std::mutex> lock( D.m );
		if ( sc->tlas ) bakert::vk.vkDestroyAccelerationStructureKHR( D.dev, sc->tlas, nullptr );
		if ( sc->blas ) bakert::vk.vkDestroyAccelerationStructureKHR( D.dev, sc->blas, nullptr );
		bakert::freeBuf( D, sc->tlasBuf );
		bakert::freeBuf( D, sc->blasBuf );
		bakert::freeBuf( D, sc->triVertBuf );
		bakert::freeBuf( D, sc->triClBuf );
		bakert::freeBuf( D, sc->bvhNodeBuf );
		bakert::freeBuf( D, sc->bvhTriBuf );
	}
	delete sc;
}

bool hlodVkVertexAo( HlodVkScene * sc, const HlodVkVertIn * verts, int vertCount, float * outAo )
{
	if ( !sc || !verts || !outAo || vertCount <= 0 )
		return false;
	auto & D = bakert::dev();
	if ( !D.ok )
		return false;
	std::lock_guard<std::mutex> lock( D.m );
	auto & S = bakert::hlodVkState();
	const VkPipeline pipe = sc->useRt ? S.pipeRt : S.pipeBvh;
	const VkPipelineLayout pl = sc->useRt ? S.plRt : S.plBvh;
	const VkDescriptorSet ds = sc->useRt ? S.dsRt : S.dsBvh;
	if ( !pipe )
		return false;

	constexpr int kBatch = 262144;
	const int batchCap = std::min( vertCount, kBatch );
	if ( !bakert::hlodEnsureHostBuf( D, S.vertInBuf, VkDeviceSize( batchCap ) * sizeof( HlodVkVertIn ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT )
		|| !bakert::hlodEnsureHostBuf( D, S.vertOutBuf, VkDeviceSize( batchCap ) * sizeof( float ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true ) )
	{
		return false;
	}
	bakert::hlodWriteRayDescriptors( D, *sc, S.vertInBuf.b, S.vertOutBuf.b, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE );

	for ( int off = 0; off < vertCount; off += kBatch ) {
		const int cnt = std::min( kBatch, vertCount - off );
		std::memcpy( S.vertInBuf.map, verts + off, size_t( cnt ) * sizeof( HlodVkVertIn ) );

		bakert::HlodRayPush pc{ 0u, 0u, uint32_t( cnt ), 0u };
		if ( !bakert::begin( D ) )
			return false;
		bakert::vk.vkCmdBindPipeline( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe );
		bakert::vk.vkCmdBindDescriptorSets( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr );
		bakert::vk.vkCmdPushConstants( D.cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( pc ), &pc );
		bakert::vk.vkCmdDispatch( D.cb, uint32_t( ( cnt + 63 ) / 64 ), 1, 1 );
		bakert::hlodHostReadBarrier( D );
		if ( !bakert::submitWait( D ) )
			return false;

		std::memcpy( outAo + off, S.vertOutBuf.map, size_t( cnt ) * sizeof( float ) );
	}
	return true;
}

bool hlodVkBakeBentAoAndLights( HlodVkScene * sc, const HlodVkTexelIn * texels, int texelCount,
	const HlodVkLight * lights, int lightCount, HlodVkTexelOut * outTexels )
{
	if ( !sc || !texels || !outTexels || texelCount <= 0 )
		return false;
	auto & D = bakert::dev();
	if ( !D.ok )
		return false;
	std::lock_guard<std::mutex> lock( D.m );
	auto & S = bakert::hlodVkState();
	const VkPipeline pipe = sc->useRt ? S.pipeRt : S.pipeBvh;
	const VkPipelineLayout pl = sc->useRt ? S.plRt : S.plBvh;
	const VkDescriptorSet ds = sc->useRt ? S.dsRt : S.dsBvh;
	if ( !pipe )
		return false;

	constexpr int kBatch = 524288;
	const int batchCap = std::min( texelCount, kBatch );
	if ( !bakert::hlodEnsureHostBuf( D, S.texInBuf, VkDeviceSize( batchCap ) * sizeof( HlodVkTexelIn ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT )
		|| !bakert::hlodEnsureHostBuf( D, S.texOutBuf, VkDeviceSize( batchCap ) * sizeof( HlodVkTexelOut ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true ) )
	{
		return false;
	}
	VkBuffer bLights = VK_NULL_HANDLE;
	if ( lights && lightCount > 0 ) {
		const VkDeviceSize lBytes = VkDeviceSize( lightCount ) * sizeof( HlodVkLight );
		if ( !bakert::hlodEnsureHostBuf( D, S.lightBuf, lBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT ) )
			return false;
		std::memcpy( S.lightBuf.map, lights, size_t( lBytes ) );
		bLights = S.lightBuf.b;
	}
	bakert::hlodWriteRayDescriptors( D, *sc, VK_NULL_HANDLE, VK_NULL_HANDLE, S.texInBuf.b, bLights, S.texOutBuf.b );

	for ( int off = 0; off < texelCount; off += kBatch ) {
		const int cnt = std::min( kBatch, texelCount - off );
		std::memcpy( S.texInBuf.map, texels + off, size_t( cnt ) * sizeof( HlodVkTexelIn ) );

		bakert::HlodRayPush pc{ 1u, 0u, uint32_t( cnt ), uint32_t( ( lights && lightCount > 0 ) ? lightCount : 0 ) };
		if ( !bakert::begin( D ) )
			return false;
		bakert::vk.vkCmdBindPipeline( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe );
		bakert::vk.vkCmdBindDescriptorSets( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr );
		bakert::vk.vkCmdPushConstants( D.cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( pc ), &pc );
		bakert::vk.vkCmdDispatch( D.cb, uint32_t( ( cnt + 63 ) / 64 ), 1, 1 );
		bakert::hlodHostReadBarrier( D );
		if ( !bakert::submitWait( D ) )
			return false;

		std::memcpy( outTexels + off, S.texOutBuf.map, size_t( cnt ) * sizeof( HlodVkTexelOut ) );
	}
	return true;
}

bool hlodVkTracePrimaryBatch( HlodVkScene * sc, const HlodVkPrimaryRay * rays, int rayCount, HlodVkPrimaryHit * outHits )
{
	if ( !sc || !sc->useRt || !sc->tlas || !rays || !outHits || rayCount <= 0 )
		return false;
	auto & D = bakert::dev();
	if ( !D.ok || !D.rt )
		return false;
	std::lock_guard<std::mutex> lock( D.m );
	if ( !bakert::hlodEnsurePrimaryRtPipe( D ) )
		return false;
	auto & S = bakert::hlodVkState();

	constexpr int kBatch = 1048576;
	const int batchCap = std::min( rayCount, kBatch );
	if ( !bakert::hlodEnsureHostBuf( D, S.primaryInBuf, VkDeviceSize( batchCap ) * sizeof( HlodVkPrimaryRay ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT )
		|| !bakert::hlodEnsureHostBuf( D, S.primaryOutBuf, VkDeviceSize( batchCap ) * sizeof( HlodVkPrimaryHit ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true ) )
	{
		return false;
	}

	VkWriteDescriptorSetAccelerationStructureKHR asInfo{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
	asInfo.accelerationStructureCount = 1;
	asInfo.pAccelerationStructures = &sc->tlas;
	const VkDescriptorBufferInfo biIn{ S.primaryInBuf.b, 0, VK_WHOLE_SIZE };
	const VkDescriptorBufferInfo biOut{ S.primaryOutBuf.b, 0, VK_WHOLE_SIZE };
	VkWriteDescriptorSet ws[3]{};
	ws[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	ws[0].pNext = &asInfo;
	ws[0].dstSet = S.dsPrimaryRt;
	ws[0].dstBinding = 0;
	ws[0].descriptorCount = 1;
	ws[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
	ws[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	ws[1].dstSet = S.dsPrimaryRt;
	ws[1].dstBinding = 1;
	ws[1].descriptorCount = 1;
	ws[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	ws[1].pBufferInfo = &biIn;
	ws[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	ws[2].dstSet = S.dsPrimaryRt;
	ws[2].dstBinding = 2;
	ws[2].descriptorCount = 1;
	ws[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	ws[2].pBufferInfo = &biOut;
	bakert::vk.vkUpdateDescriptorSets( D.dev, 3, ws, 0, nullptr );

	for ( int off = 0; off < rayCount; off += kBatch ) {
		const int cnt = std::min( kBatch, rayCount - off );
		std::memcpy( S.primaryInBuf.map, rays + off, size_t( cnt ) * sizeof( HlodVkPrimaryRay ) );

		bakert::HlodPrimaryPush pc{ 0u, uint32_t( cnt ), 0u, 0u };
		if ( !bakert::begin( D ) )
			return false;
		bakert::vk.vkCmdBindPipeline( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipePrimaryRt );
		bakert::vk.vkCmdBindDescriptorSets( D.cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.plPrimaryRt, 0, 1, &S.dsPrimaryRt, 0, nullptr );
		bakert::vk.vkCmdPushConstants( D.cb, S.plPrimaryRt, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( pc ), &pc );
		bakert::vk.vkCmdDispatch( D.cb, uint32_t( ( cnt + 63 ) / 64 ), 1, 1 );
		bakert::hlodHostReadBarrier( D );
		if ( !bakert::submitWait( D ) )
			return false;

		std::memcpy( outHits + off, S.primaryOutBuf.map, size_t( cnt ) * sizeof( HlodVkPrimaryHit ) );
	}
	return true;
}
