#include "features/vkframe/vkhlodcull.h"
#include "features/vkframe/hlod_hiz_downsample_cs.spv.h"
#include "features/vkframe/hlod_cluster_cull_cs.spv.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <cmath>
#include <chrono>
#include <cstring>
#include <sstream>
#include <vector>

namespace WwVkHlodCull
{

namespace
{

inline float u32AsFloat( std::uint32_t u )
{
	float f = 0.0f;
	std::memcpy( &f, &u, 4 );
	return f;
}

std::uint32_t findMemType( const VkPhysicalDeviceMemoryProperties & mp, std::uint32_t bits, VkMemoryPropertyFlags req )
{
	for ( std::uint32_t i = 0; i < mp.memoryTypeCount; i++ ) {
		if ( ( bits & ( 1u << i ) ) && ( mp.memoryTypes[i].propertyFlags & req ) == req )
			return i;
	}
	return 0xFFFFFFFFu;
}

} // namespace

int runGpuSelfTest( std::string & logOut )
{
	std::ostringstream ss;
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		ss << ( cond ? "OK: " : "FAIL: " ) << name << "\n";
		if ( !cond ) fails++;
	};

#ifndef _WIN32
	ss << "SKIP: non-Windows headless Vulkan loader\n";
	logOut = ss.str();
	return 0;
#else
	HMODULE vkLib = LoadLibraryA( "vulkan-1.dll" );
	if ( !vkLib ) {
		ss << "FAIL: cannot load vulkan-1.dll\n";
		logOut = ss.str();
		return 1;
	}
	auto vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>( GetProcAddress( vkLib, "vkGetInstanceProcAddr" ) );
	auto vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>( vkGetInstanceProcAddr( VK_NULL_HANDLE, "vkCreateInstance" ) );
	if ( !vkCreateInstance ) {
		FreeLibrary( vkLib );
		ss << "FAIL: vkCreateInstance unavailable\n";
		logOut = ss.str();
		return 1;
	}

	VkApplicationInfo appInfo {};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "FusionSkopeHlodCullTest";
	appInfo.apiVersion = VK_API_VERSION_1_2;

	VkInstanceCreateInfo instCi {};
	instCi.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	instCi.pApplicationInfo = &appInfo;

	VkInstance inst = VK_NULL_HANDLE;
	if ( vkCreateInstance( &instCi, nullptr, &inst ) != VK_SUCCESS ) {
		FreeLibrary( vkLib );
		ss << "FAIL: vkCreateInstance failed\n";
		logOut = ss.str();
		return 1;
	}

#define LOAD_INST( f ) auto f = reinterpret_cast<PFN_##f>( vkGetInstanceProcAddr( inst, #f ) )
	LOAD_INST( vkDestroyInstance );
	LOAD_INST( vkEnumeratePhysicalDevices );
	LOAD_INST( vkGetPhysicalDeviceProperties );
	LOAD_INST( vkGetPhysicalDeviceQueueFamilyProperties );
	LOAD_INST( vkGetPhysicalDeviceMemoryProperties );
	LOAD_INST( vkCreateDevice );
	LOAD_INST( vkGetDeviceProcAddr );
#undef LOAD_INST

	std::uint32_t gpuCount = 0;
	vkEnumeratePhysicalDevices( inst, &gpuCount, nullptr );
	if ( gpuCount == 0 ) {
		vkDestroyInstance( inst, nullptr );
		FreeLibrary( vkLib );
		ss << "FAIL: no Vulkan physical device\n";
		logOut = ss.str();
		return 1;
	}
	std::vector<VkPhysicalDevice> gpus( gpuCount );
	vkEnumeratePhysicalDevices( inst, &gpuCount, gpus.data() );
	VkPhysicalDevice phys = gpus[0];
	VkPhysicalDeviceProperties props {};
	vkGetPhysicalDeviceProperties( phys, &props );
	ss << "GPU: " << props.deviceName << " (Vulkan "
	   << VK_VERSION_MAJOR( props.apiVersion ) << "." << VK_VERSION_MINOR( props.apiVersion ) << ")\n";

	std::uint32_t qfCount = 0;
	vkGetPhysicalDeviceQueueFamilyProperties( phys, &qfCount, nullptr );
	std::vector<VkQueueFamilyProperties> qfs( qfCount );
	vkGetPhysicalDeviceQueueFamilyProperties( phys, &qfCount, qfs.data() );
	std::uint32_t compQf = 0xFFFFFFFFu;
	for ( std::uint32_t i = 0; i < qfCount; i++ ) {
		if ( qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT ) {
			compQf = i;
			break;
		}
	}
	check( compQf != 0xFFFFFFFFu, "found Vulkan compute queue family" );

	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci {};
	qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	qci.queueFamilyIndex = compQf;
	qci.queueCount = 1;
	qci.pQueuePriorities = &prio;

	VkDeviceCreateInfo dci {};
	dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;

	VkDevice dev = VK_NULL_HANDLE;
	check( vkCreateDevice( phys, &dci, nullptr, &dev ) == VK_SUCCESS, "created Vulkan 1.2 compute device" );
	if ( !dev ) {
		vkDestroyInstance( inst, nullptr );
		FreeLibrary( vkLib );
		logOut = ss.str();
		return 1;
	}

#define LOAD_DEV( f ) auto f = reinterpret_cast<PFN_##f>( vkGetDeviceProcAddr( dev, #f ) )
	LOAD_DEV( vkDestroyDevice );
	LOAD_DEV( vkGetDeviceQueue );
	LOAD_DEV( vkCreateCommandPool );
	LOAD_DEV( vkDestroyCommandPool );
	LOAD_DEV( vkAllocateCommandBuffers );
	LOAD_DEV( vkBeginCommandBuffer );
	LOAD_DEV( vkEndCommandBuffer );
	LOAD_DEV( vkQueueSubmit );
	LOAD_DEV( vkQueueWaitIdle );
	LOAD_DEV( vkCreateBuffer );
	LOAD_DEV( vkDestroyBuffer );
	LOAD_DEV( vkGetBufferMemoryRequirements );
	LOAD_DEV( vkAllocateMemory );
	LOAD_DEV( vkFreeMemory );
	LOAD_DEV( vkBindBufferMemory );
	LOAD_DEV( vkMapMemory );
	LOAD_DEV( vkUnmapMemory );
	LOAD_DEV( vkCreateImage );
	LOAD_DEV( vkDestroyImage );
	LOAD_DEV( vkGetImageMemoryRequirements );
	LOAD_DEV( vkBindImageMemory );
	LOAD_DEV( vkCreateImageView );
	LOAD_DEV( vkDestroyImageView );
	LOAD_DEV( vkCreateSampler );
	LOAD_DEV( vkDestroySampler );
	LOAD_DEV( vkCreateShaderModule );
	LOAD_DEV( vkDestroyShaderModule );
	LOAD_DEV( vkCreateDescriptorSetLayout );
	LOAD_DEV( vkDestroyDescriptorSetLayout );
	LOAD_DEV( vkCreateDescriptorPool );
	LOAD_DEV( vkDestroyDescriptorPool );
	LOAD_DEV( vkAllocateDescriptorSets );
	LOAD_DEV( vkUpdateDescriptorSets );
	LOAD_DEV( vkCreatePipelineLayout );
	LOAD_DEV( vkDestroyPipelineLayout );
	LOAD_DEV( vkCreateComputePipelines );
	LOAD_DEV( vkDestroyPipeline );
	LOAD_DEV( vkCmdBindPipeline );
	LOAD_DEV( vkCmdBindDescriptorSets );
	LOAD_DEV( vkCmdPushConstants );
	LOAD_DEV( vkCmdDispatch );
	LOAD_DEV( vkCmdPipelineBarrier );
#undef LOAD_DEV

	VkQueue queue = VK_NULL_HANDLE;
	vkGetDeviceQueue( dev, compQf, 0, &queue );

	VkCommandPoolCreateInfo cpci {};
	cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cpci.queueFamilyIndex = compQf;
	VkCommandPool pool = VK_NULL_HANDLE;
	vkCreateCommandPool( dev, &cpci, nullptr, &pool );

	VkPhysicalDeviceMemoryProperties mp {};
	vkGetPhysicalDeviceMemoryProperties( phys, &mp );

	struct GpuBuf {
		VkBuffer buf = VK_NULL_HANDLE;
		VkDeviceMemory mem = VK_NULL_HANDLE;
		VkDeviceSize size = 0;
	};
	auto makeBuf = [&]( VkDeviceSize sz, VkBufferUsageFlags usage, const void * initData ) -> GpuBuf {
		GpuBuf b;
		b.size = sz;
		VkBufferCreateInfo bci {};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = sz;
		bci.usage = usage;
		bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		vkCreateBuffer( dev, &bci, nullptr, &b.buf );
		VkMemoryRequirements mr {};
		vkGetBufferMemoryRequirements( dev, b.buf, &mr );
		VkMemoryAllocateInfo mai {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = findMemType( mp, mr.memoryTypeBits,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		vkAllocateMemory( dev, &mai, nullptr, &b.mem );
		vkBindBufferMemory( dev, b.buf, b.mem, 0 );
		if ( initData ) {
			void * ptr = nullptr;
			vkMapMemory( dev, b.mem, 0, sz, 0, &ptr );
			std::memcpy( ptr, initData, size_t( sz ) );
			vkUnmapMemory( dev, b.mem );
		}
		return b;
	};
	auto destroyBuf = [&]( GpuBuf & b ) {
		if ( b.buf ) vkDestroyBuffer( dev, b.buf, nullptr );
		if ( b.mem ) vkFreeMemory( dev, b.mem, nullptr );
		b = {};
	};

	// 1. Create both SPIR-V compute modules & pipelines on the live RTX GPU
	VkShaderModuleCreateInfo smHiz {};
	smHiz.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smHiz.codeSize = sizeof( hlod_hiz_downsample_cs_spv );
	smHiz.pCode = hlod_hiz_downsample_cs_spv;
	VkShaderModule modHiz = VK_NULL_HANDLE;
	check( vkCreateShaderModule( dev, &smHiz, nullptr, &modHiz ) == VK_SUCCESS, "vkCreateShaderModule(hlod_hiz_downsample_cs)" );

	VkShaderModuleCreateInfo smCull {};
	smCull.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smCull.codeSize = sizeof( hlod_cluster_cull_cs_spv );
	smCull.pCode = hlod_cluster_cull_cs_spv;
	VkShaderModule modCull = VK_NULL_HANDLE;
	check( vkCreateShaderModule( dev, &smCull, nullptr, &modCull ) == VK_SUCCESS, "vkCreateShaderModule(hlod_cluster_cull_cs)" );

	// Dummy 4x4 R32F Hi-Z image + sampler for binding 5/6
	VkImageCreateInfo ici {};
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = VK_FORMAT_R32_SFLOAT;
	ici.extent = { 4, 4, 1 };
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VkImage hizImg = VK_NULL_HANDLE;
	vkCreateImage( dev, &ici, nullptr, &hizImg );
	VkMemoryRequirements imr {};
	vkGetImageMemoryRequirements( dev, hizImg, &imr );
	VkMemoryAllocateInfo imai {};
	imai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	imai.allocationSize = imr.size;
	imai.memoryTypeIndex = findMemType( mp, imr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	VkDeviceMemory hizMem = VK_NULL_HANDLE;
	vkAllocateMemory( dev, &imai, nullptr, &hizMem );
	vkBindImageMemory( dev, hizImg, hizMem, 0 );

	VkImageViewCreateInfo ivci {};
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = hizImg;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = VK_FORMAT_R32_SFLOAT;
	ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImageView hizView = VK_NULL_HANDLE;
	vkCreateImageView( dev, &ivci, nullptr, &hizView );

	VkSamplerCreateInfo sci {};
	sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	sci.magFilter = VK_FILTER_NEAREST;
	sci.minFilter = VK_FILTER_NEAREST;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VkSampler hizSampler = VK_NULL_HANDLE;
	vkCreateSampler( dev, &sci, nullptr, &hizSampler );

	// Descriptor set layout for hlod_cluster_cull_cs (bindings 0..8)
	VkDescriptorSetLayoutBinding bindings[9] = {};
	bindings[0] = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[1] = { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[2] = { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[3] = { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[4] = { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[5] = { 5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[6] = { 6, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[7] = { 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[8] = { 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };

	VkDescriptorSetLayoutCreateInfo dslci {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 9;
	dslci.pBindings = bindings;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	vkCreateDescriptorSetLayout( dev, &dslci, nullptr, &dsl );

	VkPushConstantRange pcr { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( TilePushGpu ) };
	VkPipelineLayoutCreateInfo plci {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &dsl;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	vkCreatePipelineLayout( dev, &plci, nullptr, &pipeLayout );

	VkComputePipelineCreateInfo cpci2 {};
	cpci2.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
	cpci2.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	cpci2.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	cpci2.stage.module = modCull;
	cpci2.stage.pName = "main";
	cpci2.layout = pipeLayout;
	VkPipeline pipeCull = VK_NULL_HANDLE;
	check( vkCreateComputePipelines( dev, VK_NULL_HANDLE, 1, &cpci2, nullptr, &pipeCull ) == VK_SUCCESS,
		"vkCreateComputePipelines(hlod_cluster_cull_cs) on live GPU" );

	// 2. Build 4 test clusters:
	//    [0] Visible, resident page 1, passes DAG cut, in frustum, front-facing -> MUST SURVIVE (6 indices: 10..15)
	//    [1] Outside frustum (x = +5000) -> MUST BE CULLED
	//    [2] Back-facing normal cone (cone points +Z away from camera at origin) -> MUST BE CULLED
	//    [3] Unresident page 2 (pageStateTable[2] = 0) -> MUST BE CULLED
	ClusterNodeGpu nodes[4] = {};
	// Cluster 0: visible
	nodes[0].sphere[0] = 0.0f; nodes[0].sphere[1] = 0.0f; nodes[0].sphere[2] = 100.0f; nodes[0].sphere[3] = 5.0f;
	nodes[0].parentSphere[0] = 0.0f; nodes[0].parentSphere[1] = 0.0f; nodes[0].parentSphere[2] = 100.0f; nodes[0].parentSphere[3] = 10.0f;
	nodes[0].cone[0] = 0.0f; nodes[0].cone[1] = 0.0f; nodes[0].cone[2] = -1.0f; nodes[0].cone[3] = 0.5f;
	nodes[0].errorAndDraw[0] = 0.01f; nodes[0].errorAndDraw[1] = 100.0f;
	nodes[0].errorAndDraw[2] = u32AsFloat( 0u ); nodes[0].errorAndDraw[3] = u32AsFloat( 6u );
	nodes[0].pageAndFlags[0] = 1u; nodes[0].pageAndFlags[1] = 0xFFFFFFFFu;
	// Cluster 1: outside frustum
	nodes[1] = nodes[0];
	nodes[1].sphere[0] = 5000.0f;
	nodes[1].errorAndDraw[2] = u32AsFloat( 6u );
	// Cluster 2: back-facing normal cone (+Z while toCluster is +Z)
	nodes[2] = nodes[0];
	nodes[2].cone[2] = 1.0f; nodes[2].cone[3] = 0.2f;
	nodes[2].errorAndDraw[2] = u32AsFloat( 12u );
	// Cluster 3: unresident page 2
	nodes[3] = nodes[0];
	nodes[3].pageAndFlags[0] = 2u;
	nodes[3].errorAndDraw[2] = u32AsFloat( 18u );

	// 24 uint16 indices packed into 12 uint32 words
	std::uint16_t srcIndices16[24];
	for ( std::uint16_t i = 0; i < 24; i++ ) srcIndices16[i] = std::uint16_t( 10u + i );
	std::uint32_t dstIndicesZero[12] = {};
	std::uint32_t cmdZero[5] = { 0u, 1u, 0u, 0u, 0u };
	std::uint32_t pageStates[4] = { 0u, 1u, 0u, 2u }; // page 1 = Resident, page 2 = Unresident

	FrameCullParamsGpu fcp {};
	fcp.camPosAndProj[3] = 1000.0f; // focalPx
	fcp.thresholdAndFlags[0] = 1.0f; // thresholdPx
	fcp.thresholdAndFlags[2] = 1.0f; // backfaceCull ON
	fcp.thresholdAndFlags[3] = 1.0f; // frustumCull ON
	// Frustum box: |x| <= 500, |y| <= 500, z in [1, 1000]
	fcp.planes[0][0] =  1.0f; fcp.planes[0][3] =  500.0f;
	fcp.planes[1][0] = -1.0f; fcp.planes[1][3] =  500.0f;
	fcp.planes[2][1] =  1.0f; fcp.planes[2][3] =  500.0f;
	fcp.planes[3][1] = -1.0f; fcp.planes[3][3] =  500.0f;
	fcp.planes[4][2] =  1.0f; fcp.planes[4][3] =   -1.0f;
	fcp.planes[5][2] = -1.0f; fcp.planes[5][3] = 1000.0f;
	fcp.hizParams[3] = 0.0f; // Hi-Z off for deterministic 4-cluster gate

	std::uint32_t disoccZero[8] = {};
	GpuBuf bUbo = makeBuf( sizeof( fcp ), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &fcp );
	GpuBuf bNodes = makeBuf( sizeof( nodes ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, nodes );
	GpuBuf bSrcIdx = makeBuf( sizeof( srcIndices16 ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, srcIndices16 );
	GpuBuf bDstIdx = makeBuf( sizeof( dstIndicesZero ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, dstIndicesZero );
	GpuBuf bCmd = makeBuf( sizeof( cmdZero ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, cmdZero );
	GpuBuf bPages = makeBuf( sizeof( pageStates ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, pageStates );
	GpuBuf bDisocc = makeBuf( sizeof( disoccZero ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, disoccZero );

	VkDescriptorPoolSize poolSizes[4] = {
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6 },
		{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 },
		{ VK_DESCRIPTOR_TYPE_SAMPLER, 1 }
	};
	VkDescriptorPoolCreateInfo dpci {};
	dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	dpci.maxSets = 1;
	dpci.poolSizeCount = 4;
	dpci.pPoolSizes = poolSizes;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	vkCreateDescriptorPool( dev, &dpci, nullptr, &dpool );

	VkDescriptorSetAllocateInfo dsai {};
	dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	dsai.descriptorPool = dpool;
	dsai.descriptorSetCount = 1;
	dsai.pSetLayouts = &dsl;
	VkDescriptorSet dset = VK_NULL_HANDLE;
	vkAllocateDescriptorSets( dev, &dsai, &dset );

	VkDescriptorBufferInfo bi0 { bUbo.buf, 0, bUbo.size };
	VkDescriptorBufferInfo bi1 { bNodes.buf, 0, bNodes.size };
	VkDescriptorBufferInfo bi2 { bSrcIdx.buf, 0, bSrcIdx.size };
	VkDescriptorBufferInfo bi3 { bDstIdx.buf, 0, bDstIdx.size };
	VkDescriptorBufferInfo bi4 { bCmd.buf, 0, bCmd.size };
	VkDescriptorImageInfo ii5 { VK_NULL_HANDLE, hizView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkDescriptorImageInfo ii6 { hizSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
	VkDescriptorBufferInfo bi7 { bPages.buf, 0, bPages.size };
	VkDescriptorBufferInfo bi8 { bDisocc.buf, 0, bDisocc.size };

	VkWriteDescriptorSet writes[9] = {};
	for ( int i = 0; i < 9; i++ ) {
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = dset;
		writes[i].dstBinding = std::uint32_t( i );
		writes[i].descriptorCount = 1;
	}
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[0].pBufferInfo = &bi0;
	writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[1].pBufferInfo = &bi1;
	writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[2].pBufferInfo = &bi2;
	writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[3].pBufferInfo = &bi3;
	writes[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[4].pBufferInfo = &bi4;
	writes[5].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;  writes[5].pImageInfo = &ii5;
	writes[6].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;        writes[6].pImageInfo = &ii6;
	writes[7].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[7].pBufferInfo = &bi7;
	writes[8].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[8].pBufferInfo = &bi8;
	vkUpdateDescriptorSets( dev, 9, writes, 0, nullptr );

	VkCommandBufferAllocateInfo cbai {};
	cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cbai.commandPool = pool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	vkAllocateCommandBuffers( dev, &cbai, &cmd );

	VkCommandBufferBeginInfo cbbi {};
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer( cmd, &cbbi );

	VkImageMemoryBarrier imb {};
	imb.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	imb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	imb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	imb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	imb.image = hizImg;
	imb.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	imb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &imb );

	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeCull );
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &dset, 0, nullptr );
	TilePushGpu push {};
	push.tileOriginAndCount[3] = u32AsFloat( 4u );
	push.surfaceInfo[0] = 0u; // cmdBuf[0] = indexCount
	push.surfaceInfo[1] = 1u; // 16-bit index pair compaction
	push.surfaceInfo[2] = 1u; // page-pool residency check ON
	vkCmdPushConstants( cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( push ), &push );
	vkCmdDispatch( cmd, 1, 1, 1 );
	vkEndCommandBuffer( cmd );

	VkSubmitInfo si {};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	check( vkQueueSubmit( queue, 1, &si, VK_NULL_HANDLE ) == VK_SUCCESS, "vkQueueSubmit(hlod_cluster_cull_cs)" );
	check( vkQueueWaitIdle( queue ) == VK_SUCCESS, "vkQueueWaitIdle completed" );

	// 3. Read back GPU results!
	std::uint32_t outCmd[5] = {};
	std::uint16_t outIdx[24] = {};
	{
		void * p = nullptr;
		vkMapMemory( dev, bCmd.mem, 0, sizeof( outCmd ), 0, &p );
		std::memcpy( outCmd, p, sizeof( outCmd ) );
		vkUnmapMemory( dev, bCmd.mem );

		vkMapMemory( dev, bDstIdx.mem, 0, sizeof( outIdx ), 0, &p );
		std::memcpy( outIdx, p, sizeof( outIdx ) );
		vkUnmapMemory( dev, bDstIdx.mem );
	}
	check( outCmd[0] == 6u, "GPU culled 3/4 clusters (frustum, backface cone, unresident page) -> indexCount == 6" );
	bool idxExact = true;
	for ( int i = 0; i < 6; i++ )
		if ( outIdx[i] != std::uint16_t( 10 + i ) ) idxExact = false;
	check( idxExact, "GPU atomic 16-bit index compaction bit-exact (10..15)" );

	// Cleanup
	destroyBuf( bUbo ); destroyBuf( bNodes ); destroyBuf( bSrcIdx );
	destroyBuf( bDstIdx ); destroyBuf( bCmd ); destroyBuf( bPages ); destroyBuf( bDisocc );
	vkDestroyDescriptorPool( dev, dpool, nullptr );
	vkDestroyPipeline( dev, pipeCull, nullptr );
	vkDestroyPipelineLayout( dev, pipeLayout, nullptr );
	vkDestroyDescriptorSetLayout( dev, dsl, nullptr );
	vkDestroySampler( dev, hizSampler, nullptr );
	vkDestroyImageView( dev, hizView, nullptr );
	vkDestroyImage( dev, hizImg, nullptr );
	vkFreeMemory( dev, hizMem, nullptr );
	vkDestroyShaderModule( dev, modCull, nullptr );
	vkDestroyShaderModule( dev, modHiz, nullptr );
	vkDestroyCommandPool( dev, pool, nullptr );
	vkDestroyDevice( dev, nullptr );
	vkDestroyInstance( inst, nullptr );
	FreeLibrary( vkLib );

	// 4. Wave 293 (Milestone 3): Live GPU Reverse-Z Hi-Z 8-mip downsample + occlusion-cull test!
	{
		std::vector<float> revZ( 256u * 128u, 0.9f ); // solid near occluder wall at Reverse-Z = 0.9
		double hizMs = 0.0;
		std::string herr;
		const bool hizOk = uploadAndBuildHiZGpu( revZ.data(), 256u, 128u, &hizMs, &herr );
		check( hizOk, "uploadAndBuildHiZGpu dispatched 8-mip Reverse-Z Hi-Z pyramid on live GPU" );
		if ( hizOk ) {
			// Place 2 identical visible clusters: one behind the Reverse-Z wall (z=0.5 < 0.9 -> culled),
			// one in front of it (z=0.95 > 0.9 -> survives) using identity clip matrix!
			FrameCullParamsGpu fp{};
			fp.camPosAndProj[0] = 0.0f; fp.camPosAndProj[1] = 0.0f; fp.camPosAndProj[2] = -100.0f; fp.camPosAndProj[3] = 1000.0f;
			fp.thresholdAndFlags[0] = 1.0f; fp.thresholdAndFlags[2] = 0.0f; fp.thresholdAndFlags[3] = 0.0f;
			fp.prevViewProj[0] = 1.0f; fp.prevViewProj[5] = 1.0f; fp.prevViewProj[10] = 1.0f; fp.prevViewProj[15] = 1.0f;
			fp.hizParams[0] = 256.0f; fp.hizParams[1] = 128.0f; fp.hizParams[2] = 7.0f; fp.hizParams[3] = 1.0f;

			std::vector<ClusterNodeGpu> hnodes( 2 );
			hnodes[0].sphere[0] = 0.0f; hnodes[0].sphere[1] = 0.0f; hnodes[0].sphere[2] = 0.5f; hnodes[0].sphere[3] = 0.05f;
			hnodes[0].cone[3] = 1.5f;
			hnodes[0].errorAndDraw[0] = 0.0f; hnodes[0].errorAndDraw[1] = 1e9f;
			hnodes[0].errorAndDraw[2] = u32AsFloat( 0u ); hnodes[0].errorAndDraw[3] = u32AsFloat( 6u );

			hnodes[1] = hnodes[0];
			hnodes[1].sphere[2] = 0.95f;
			hnodes[1].errorAndDraw[2] = u32AsFloat( 6u );

			std::vector<std::uint16_t> hidx( 12 );
			for ( int i = 0; i < 12; i++ ) hidx[size_t( i )] = std::uint16_t( i );
			std::vector<std::uint32_t> hpages = { 1u };
			BatchCullResult hres;
			const bool cullOk = cullClusterBatchGpu( hnodes, hidx, hpages, fp, false, hres );
			check( cullOk && hres.survivingIndices == 6u,
				"GPU Reverse-Z Hi-Z occlusion-culled hidden cluster (z=0.5 < 0.9) and kept front cluster (z=0.95)" );

			// 5. Wave 303: Half-screen top-half occluder Y-flip test + odd u16 indexCount compaction test
			{
				// Top half of Hi-Z image (rows 0..63 -> NDC y in [0, +1]) has wall at z=0.9; bottom half (rows 64..127 -> NDC y in [-1, 0]) is open sky (z=0.0)
				std::vector<float> halfZ( 256u * 128u, 0.0f );
				for ( std::uint32_t y = 0; y < 64u; y++ )
					for ( std::uint32_t x = 0; x < 256u; x++ )
						halfZ[size_t( y ) * 256u + x] = 0.9f;
				const bool halfOk = uploadAndBuildHiZGpu( halfZ.data(), 256u, 128u, nullptr, nullptr );
				std::vector<ClusterNodeGpu> ynodes( 2 );
				// Node 0: top half (NDC y = +0.5), behind top wall (z = 0.5 < 0.9), 6 indices -> MUST be culled!
				ynodes[0].sphere[0] = 0.0f; ynodes[0].sphere[1] = 0.5f; ynodes[0].sphere[2] = 0.5f; ynodes[0].sphere[3] = 0.05f;
				ynodes[0].cone[3] = 1.5f;
				ynodes[0].errorAndDraw[0] = 0.0f; ynodes[0].errorAndDraw[1] = 1e9f;
				ynodes[0].errorAndDraw[2] = u32AsFloat( 0u ); ynodes[0].errorAndDraw[3] = u32AsFloat( 6u );
				// Node 1: bottom half (NDC y = -0.5), open sky (z = 0.5 > 0.0), odd 3 indices -> MUST survive!
				ynodes[1] = ynodes[0];
				ynodes[1].sphere[1] = -0.5f;
				ynodes[1].errorAndDraw[2] = u32AsFloat( 6u ); ynodes[1].errorAndDraw[3] = u32AsFloat( 3u );
				std::vector<std::uint16_t> yidx = { 100u, 101u, 102u, 103u, 104u, 105u, 200u, 201u, 202u };
				BatchCullResult yres;
				const bool yCullOk = halfOk && cullClusterBatchGpu( ynodes, yidx, hpages, fp, false, yres );
				const bool yExact = yCullOk && yres.survivingIndices == 3u;
				check( yExact, "GPU Hi-Z top-half Y-orientation (top=6 culled, bottom=3 odd kept)" );
			}

			// 6. Wave 312: Two-Pass Hi-Z disocclusion culling test (Pass 1 prev-HiZ records occluded -> Pass 2 curr-HiZ recovers!)
			{
				// Re-upload solid wall at z=0.9 as prev-frame Hi-Z
				const bool p1Hiz = uploadAndBuildHiZGpu( revZ.data(), 256u, 128u, nullptr, nullptr );
				BatchCullResult p1Res;
				const bool p1Ok = p1Hiz && cullClusterBatchGpu( hnodes, hidx, hpages, fp, false, p1Res, 1u );
				// Camera moves past wall -> current-frame Hi-Z is open sky (z=0.0)
				std::vector<float> openZ( 256u * 128u, 0.0f );
				const bool p2Hiz = uploadAndBuildHiZGpu( openZ.data(), 256u, 128u, nullptr, nullptr );
				BatchCullResult p2Res;
				const bool p2Ok = p1Ok && p2Hiz && cullClusterBatchGpu( hnodes, hidx, hpages, fp, false, p2Res, 2u );
				check( p2Ok && p1Res.survivingIndices == 6u && p1Res.disoccQueued == 1u && p2Res.survivingIndices == 6u,
					"GPU Two-Pass Hi-Z disocclusion (Pass 1 queued 1 occluded cluster, Pass 2 recovered 6 indices with zero 1-frame pop-in)" );
			}

			// 7. Wave 294 (#6): Zero-readback GPU vkCmdDrawIndexedIndirectCount path in DEVICE_LOCAL VRAM
			ZeroReadbackIndirectHandles zrh{};
			const bool zrOk = cullClusterBatchGpuZeroReadback( hnodes, hidx, hpages, fp, false, zrh );
			check( zrOk && zrh.hasDrawIndirectCountFn && zrh.compactedIndexBuf != VK_NULL_HANDLE
				&& zrh.indirectCmdBuf != VK_NULL_HANDLE && zrh.drawCountBuf != VK_NULL_HANDLE,
				"Zero-readback DEVICE_LOCAL vkCmdDrawIndexedIndirectCount buffers & Vulkan 1.2 entrypoint ready on GPU" );
		}
	}

	ss << ( fails == 0 ? "PASS vkHlodCullGpuSelfTest\n" : "FAIL vkHlodCullGpuSelfTest\n" );
	logOut = ss.str();
	return fails == 0 ? 0 : 1;
#endif
}

#ifdef _WIN32
struct PersistentVkCullSession {
	bool ready = false;
	HMODULE vkLib = nullptr;
	VkInstance inst = VK_NULL_HANDLE;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice dev = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkPhysicalDeviceMemoryProperties mp{};
	static constexpr std::uint32_t kHizW = 256u;
	static constexpr std::uint32_t kHizH = 128u;
	static constexpr std::uint32_t kHizMips = 8u;
	VkShaderModule modCull = VK_NULL_HANDLE;
	VkShaderModule modHiz = VK_NULL_HANDLE;
	VkImage hizImg = VK_NULL_HANDLE;
	VkDeviceMemory hizMem = VK_NULL_HANDLE;
	VkImageView hizView = VK_NULL_HANDLE;
	VkImageView hizMipViews[kHizMips] = {};
	VkSampler hizSampler = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorSetLayout dslHiz = VK_NULL_HANDLE;
	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	VkPipelineLayout pipeLayoutHiz = VK_NULL_HANDLE;
	VkPipeline pipeCull = VK_NULL_HANDLE;
	VkPipeline pipeHiz = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet dset = VK_NULL_HANDLE;
	VkDescriptorSet dsetsHiz[kHizMips - 1] = {};
	VkCommandBuffer cmd = VK_NULL_HANDLE;

	struct RingBuf {
		VkBuffer buf = VK_NULL_HANDLE;
		VkDeviceMemory mem = VK_NULL_HANDLE;
		VkDeviceSize cap = 0;
		void * mapped = nullptr;
	};
	RingBuf bUbo, bNodesStage, bSrcIdxStage, bDstIdxStage, bCmd, bPages, bDisocc, bHizStage;
	RingBuf bNodesDev, bSrcIdxDev, bDstIdxDev, bIndirectDev, bCountDev;
	std::uint64_t uploadedBatchHash = 0;
	bool descriptorsDirty = true;

	PFN_vkDestroyInstance vkDestroyInstance = nullptr;
	PFN_vkDestroyDevice vkDestroyDevice = nullptr;
	PFN_vkCreateCommandPool vkCreateCommandPool = nullptr;
	PFN_vkDestroyCommandPool vkDestroyCommandPool = nullptr;
	PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers = nullptr;
	PFN_vkFreeCommandBuffers vkFreeCommandBuffers = nullptr;
	PFN_vkBeginCommandBuffer vkBeginCommandBuffer = nullptr;
	PFN_vkEndCommandBuffer vkEndCommandBuffer = nullptr;
	PFN_vkQueueSubmit vkQueueSubmit = nullptr;
	PFN_vkQueueWaitIdle vkQueueWaitIdle = nullptr;
	PFN_vkCreateShaderModule vkCreateShaderModule = nullptr;
	PFN_vkDestroyShaderModule vkDestroyShaderModule = nullptr;
	PFN_vkCreateDescriptorSetLayout vkCreateDescriptorSetLayout = nullptr;
	PFN_vkDestroyDescriptorSetLayout vkDestroyDescriptorSetLayout = nullptr;
	PFN_vkCreatePipelineLayout vkCreatePipelineLayout = nullptr;
	PFN_vkDestroyPipelineLayout vkDestroyPipelineLayout = nullptr;
	PFN_vkCreateComputePipelines vkCreateComputePipelines = nullptr;
	PFN_vkDestroyPipeline vkDestroyPipeline = nullptr;
	PFN_vkCreateDescriptorPool vkCreateDescriptorPool = nullptr;
	PFN_vkDestroyDescriptorPool vkDestroyDescriptorPool = nullptr;
	PFN_vkAllocateDescriptorSets vkAllocateDescriptorSets = nullptr;
	PFN_vkUpdateDescriptorSets vkUpdateDescriptorSets = nullptr;
	PFN_vkCreateBuffer vkCreateBuffer = nullptr;
	PFN_vkDestroyBuffer vkDestroyBuffer = nullptr;
	PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements = nullptr;
	PFN_vkAllocateMemory vkAllocateMemory = nullptr;
	PFN_vkFreeMemory vkFreeMemory = nullptr;
	PFN_vkBindBufferMemory vkBindBufferMemory = nullptr;
	PFN_vkMapMemory vkMapMemory = nullptr;
	PFN_vkUnmapMemory vkUnmapMemory = nullptr;
	PFN_vkCreateImage vkCreateImage = nullptr;
	PFN_vkDestroyImage vkDestroyImage = nullptr;
	PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements = nullptr;
	PFN_vkBindImageMemory vkBindImageMemory = nullptr;
	PFN_vkCreateImageView vkCreateImageView = nullptr;
	PFN_vkDestroyImageView vkDestroyImageView = nullptr;
	PFN_vkCreateSampler vkCreateSampler = nullptr;
	PFN_vkDestroySampler vkDestroySampler = nullptr;
	PFN_vkCmdBindPipeline vkCmdBindPipeline = nullptr;
	PFN_vkCmdBindDescriptorSets vkCmdBindDescriptorSets = nullptr;
	PFN_vkCmdPushConstants vkCmdPushConstants = nullptr;
	PFN_vkCmdDispatch vkCmdDispatch = nullptr;
	PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier = nullptr;
	PFN_vkCmdCopyBuffer vkCmdCopyBuffer = nullptr;
	PFN_vkCmdCopyBufferToImage vkCmdCopyBufferToImage = nullptr;
	PFN_vkCmdFillBuffer vkCmdFillBuffer = nullptr;
	PFN_vkCmdDrawIndexedIndirectCount vkCmdDrawIndexedIndirectCount = nullptr;

	bool init( std::string & err )
	{
		if ( ready ) return true;
		vkLib = LoadLibraryA( "vulkan-1.dll" );
		if ( !vkLib ) { err = "vulkan-1.dll not found"; return false; }
		auto vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
			GetProcAddress( vkLib, "vkGetInstanceProcAddr" ) );
		auto vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(
			vkGetInstanceProcAddr( VK_NULL_HANDLE, "vkCreateInstance" ) );
		if ( !vkCreateInstance ) { err = "vkCreateInstance missing"; shutdown(); return false; }

		VkApplicationInfo ai{};
		ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		ai.pApplicationName = "FusionSkope-HlodCull";
		ai.apiVersion = VK_API_VERSION_1_2;
		VkInstanceCreateInfo ici{};
		ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		ici.pApplicationInfo = &ai;
		if ( vkCreateInstance( &ici, nullptr, &inst ) != VK_SUCCESS ) {
			err = "vkCreateInstance failed"; shutdown(); return false;
		}
		vkDestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>( vkGetInstanceProcAddr( inst, "vkDestroyInstance" ) );
		auto vkEnumeratePhysicalDevices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>( vkGetInstanceProcAddr( inst, "vkEnumeratePhysicalDevices" ) );
		auto vkGetPhysicalDeviceQueueFamilyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>( vkGetInstanceProcAddr( inst, "vkGetPhysicalDeviceQueueFamilyProperties" ) );
		auto vkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>( vkGetInstanceProcAddr( inst, "vkGetPhysicalDeviceMemoryProperties" ) );
		auto vkCreateDevice = reinterpret_cast<PFN_vkCreateDevice>( vkGetInstanceProcAddr( inst, "vkCreateDevice" ) );
		auto vkGetDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>( vkGetInstanceProcAddr( inst, "vkGetDeviceProcAddr" ) );

		std::uint32_t devCount = 0;
		vkEnumeratePhysicalDevices( inst, &devCount, nullptr );
		if ( devCount == 0 ) { err = "no Vulkan GPU"; shutdown(); return false; }
		std::vector<VkPhysicalDevice> gpus( devCount );
		vkEnumeratePhysicalDevices( inst, &devCount, gpus.data() );
		phys = gpus[0];

		std::uint32_t qfCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties( phys, &qfCount, nullptr );
		std::vector<VkQueueFamilyProperties> qfs( qfCount );
		vkGetPhysicalDeviceQueueFamilyProperties( phys, &qfCount, qfs.data() );
		std::uint32_t computeQf = UINT32_MAX;
		for ( std::uint32_t i = 0; i < qfCount; i++ )
			if ( qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT ) { computeQf = i; break; }
		if ( computeQf == UINT32_MAX ) { err = "no compute queue"; shutdown(); return false; }

		float qPrio = 1.0f;
		VkDeviceQueueCreateInfo qci{};
		qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		qci.queueFamilyIndex = computeQf; qci.queueCount = 1; qci.pQueuePriorities = &qPrio;
		VkDeviceCreateInfo dci{};
		dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
		if ( vkCreateDevice( phys, &dci, nullptr, &dev ) != VK_SUCCESS ) {
			err = "vkCreateDevice failed"; shutdown(); return false;
		}
		auto vkGetDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>( vkGetDeviceProcAddr( dev, "vkGetDeviceQueue" ) );
#define BIND_DEV( fn ) fn = reinterpret_cast<PFN_##fn>( vkGetDeviceProcAddr( dev, #fn ) )
		BIND_DEV( vkDestroyDevice ); BIND_DEV( vkCreateCommandPool ); BIND_DEV( vkDestroyCommandPool );
		BIND_DEV( vkAllocateCommandBuffers ); BIND_DEV( vkFreeCommandBuffers );
		BIND_DEV( vkBeginCommandBuffer ); BIND_DEV( vkEndCommandBuffer );
		BIND_DEV( vkQueueSubmit ); BIND_DEV( vkQueueWaitIdle );
		BIND_DEV( vkCreateShaderModule ); BIND_DEV( vkDestroyShaderModule );
		BIND_DEV( vkCreateDescriptorSetLayout ); BIND_DEV( vkDestroyDescriptorSetLayout );
		BIND_DEV( vkCreatePipelineLayout ); BIND_DEV( vkDestroyPipelineLayout );
		BIND_DEV( vkCreateComputePipelines ); BIND_DEV( vkDestroyPipeline );
		BIND_DEV( vkCreateDescriptorPool ); BIND_DEV( vkDestroyDescriptorPool );
		BIND_DEV( vkAllocateDescriptorSets ); BIND_DEV( vkUpdateDescriptorSets );
		BIND_DEV( vkCreateBuffer ); BIND_DEV( vkDestroyBuffer );
		BIND_DEV( vkGetBufferMemoryRequirements ); BIND_DEV( vkAllocateMemory ); BIND_DEV( vkFreeMemory );
		BIND_DEV( vkBindBufferMemory ); BIND_DEV( vkMapMemory ); BIND_DEV( vkUnmapMemory );
		BIND_DEV( vkCreateImage ); BIND_DEV( vkDestroyImage );
		BIND_DEV( vkGetImageMemoryRequirements ); BIND_DEV( vkBindImageMemory );
		BIND_DEV( vkCreateImageView ); BIND_DEV( vkDestroyImageView );
		BIND_DEV( vkCreateSampler ); BIND_DEV( vkDestroySampler );
		BIND_DEV( vkCmdBindPipeline ); BIND_DEV( vkCmdBindDescriptorSets );
		BIND_DEV( vkCmdPushConstants ); BIND_DEV( vkCmdDispatch ); BIND_DEV( vkCmdPipelineBarrier );
		BIND_DEV( vkCmdCopyBuffer );
		BIND_DEV( vkCmdCopyBufferToImage );
		BIND_DEV( vkCmdFillBuffer );
		BIND_DEV( vkCmdDrawIndexedIndirectCount );
#undef BIND_DEV

		vkGetDeviceQueue( dev, computeQf, 0, &queue );
		vkGetPhysicalDeviceMemoryProperties( phys, &mp );

		VkCommandPoolCreateInfo cpci{};
		cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		cpci.queueFamilyIndex = computeQf;
		vkCreateCommandPool( dev, &cpci, nullptr, &pool );

		VkShaderModuleCreateInfo smCull{};
		smCull.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		smCull.codeSize = sizeof( hlod_cluster_cull_cs_spv );
		smCull.pCode = hlod_cluster_cull_cs_spv;
		vkCreateShaderModule( dev, &smCull, nullptr, &modCull );

		VkShaderModuleCreateInfo smHiz{};
		smHiz.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		smHiz.codeSize = sizeof( hlod_hiz_downsample_cs_spv );
		smHiz.pCode = hlod_hiz_downsample_cs_spv;
		vkCreateShaderModule( dev, &smHiz, nullptr, &modHiz );

		VkImageCreateInfo hici{};
		hici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		hici.imageType = VK_IMAGE_TYPE_2D; hici.format = VK_FORMAT_R32_SFLOAT;
		hici.extent = { kHizW, kHizH, 1 }; hici.mipLevels = kHizMips; hici.arrayLayers = 1;
		hici.samples = VK_SAMPLE_COUNT_1_BIT; hici.tiling = VK_IMAGE_TILING_OPTIMAL;
		hici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		vkCreateImage( dev, &hici, nullptr, &hizImg );
		VkMemoryRequirements imr{};
		vkGetImageMemoryRequirements( dev, hizImg, &imr );
		VkMemoryAllocateInfo imai{};
		imai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		imai.allocationSize = imr.size;
		imai.memoryTypeIndex = findMemType( mp, imr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
		vkAllocateMemory( dev, &imai, nullptr, &hizMem );
		vkBindImageMemory( dev, hizImg, hizMem, 0 );
		VkImageViewCreateInfo ivci{};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = hizImg; ivci.viewType = VK_IMAGE_VIEW_TYPE_2D; ivci.format = VK_FORMAT_R32_SFLOAT;
		ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, kHizMips, 0, 1 };
		vkCreateImageView( dev, &ivci, nullptr, &hizView );
		for ( std::uint32_t m = 0; m < kHizMips; m++ ) {
			VkImageViewCreateInfo mvci = ivci;
			mvci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
			vkCreateImageView( dev, &mvci, nullptr, &hizMipViews[m] );
		}
		VkSamplerCreateInfo sci{};
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.minFilter = VK_FILTER_NEAREST; sci.magFilter = VK_FILTER_NEAREST;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.minLod = 0.0f; sci.maxLod = float( kHizMips - 1u );
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		vkCreateSampler( dev, &sci, nullptr, &hizSampler );

		VkDescriptorSetLayoutBinding bindings[9] = {
			{ 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 6, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
		};
		VkDescriptorSetLayoutCreateInfo dslci{};
		dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		dslci.bindingCount = 9; dslci.pBindings = bindings;
		vkCreateDescriptorSetLayout( dev, &dslci, nullptr, &dsl );
		VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( TilePushGpu ) };
		VkPipelineLayoutCreateInfo plci{};
		plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		plci.setLayoutCount = 1; plci.pSetLayouts = &dsl;
		plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
		vkCreatePipelineLayout( dev, &plci, nullptr, &pipeLayout );
		VkComputePipelineCreateInfo cpci2{};
		cpci2.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		cpci2.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		cpci2.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cpci2.stage.module = modCull; cpci2.stage.pName = "main";
		cpci2.layout = pipeLayout;
		vkCreateComputePipelines( dev, VK_NULL_HANDLE, 1, &cpci2, nullptr, &pipeCull );

		// Hi-Z downsample pipeline (hlod_hiz_downsample_cs)
		VkDescriptorSetLayoutBinding hizBindings[2] = {
			{ 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
		};
		VkDescriptorSetLayoutCreateInfo hizDslCi{};
		hizDslCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		hizDslCi.bindingCount = 2; hizDslCi.pBindings = hizBindings;
		vkCreateDescriptorSetLayout( dev, &hizDslCi, nullptr, &dslHiz );
		VkPushConstantRange hizPcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( HiZPushGpu ) };
		VkPipelineLayoutCreateInfo hizPlCi{};
		hizPlCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		hizPlCi.setLayoutCount = 1; hizPlCi.pSetLayouts = &dslHiz;
		hizPlCi.pushConstantRangeCount = 1; hizPlCi.pPushConstantRanges = &hizPcr;
		vkCreatePipelineLayout( dev, &hizPlCi, nullptr, &pipeLayoutHiz );
		VkComputePipelineCreateInfo cpciHiz{};
		cpciHiz.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		cpciHiz.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		cpciHiz.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cpciHiz.stage.module = modHiz; cpciHiz.stage.pName = "main";
		cpciHiz.layout = pipeLayoutHiz;
		vkCreateComputePipelines( dev, VK_NULL_HANDLE, 1, &cpciHiz, nullptr, &pipeHiz );

		// Transition all Hi-Z mips once to SHADER_READ_ONLY_OPTIMAL
		VkCommandBuffer initCmd = VK_NULL_HANDLE;
		VkCommandBufferAllocateInfo cbai{};
		cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		cbai.commandPool = pool; cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbai.commandBufferCount = 1;
		vkAllocateCommandBuffers( dev, &cbai, &initCmd );
		VkCommandBufferBeginInfo cbbi{};
		cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer( initCmd, &cbbi );
		VkImageMemoryBarrier imb{};
		imb.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		imb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; imb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		imb.image = hizImg; imb.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, kHizMips, 0, 1 };
		imb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier( initCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &imb );
		vkEndCommandBuffer( initCmd );
		VkSubmitInfo si{};
		si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = 1; si.pCommandBuffers = &initCmd;
		vkQueueSubmit( queue, 1, &si, VK_NULL_HANDLE );
		vkQueueWaitIdle( queue );
		vkFreeCommandBuffers( dev, pool, 1, &initCmd );

		// Allocate persistent descriptor pool, descriptor sets (1 cull + 7 Hi-Z mips), and reusable command buffer
		VkDescriptorPoolSize dps[5] = {
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6 },
			{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 + ( kHizMips - 1 ) },
			{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ( kHizMips - 1 ) },
			{ VK_DESCRIPTOR_TYPE_SAMPLER, 1 }
		};
		VkDescriptorPoolCreateInfo dpci{};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.maxSets = 1 + ( kHizMips - 1 ); dpci.poolSizeCount = 5; dpci.pPoolSizes = dps;
		vkCreateDescriptorPool( dev, &dpci, nullptr, &dpool );
		VkDescriptorSetAllocateInfo dsai{};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = dpool; dsai.descriptorSetCount = 1; dsai.pSetLayouts = &dsl;
		vkAllocateDescriptorSets( dev, &dsai, &dset );
		for ( std::uint32_t m = 0; m + 1 < kHizMips; m++ ) {
			VkDescriptorSetAllocateInfo hdsai{};
			hdsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			hdsai.descriptorPool = dpool; hdsai.descriptorSetCount = 1; hdsai.pSetLayouts = &dslHiz;
			vkAllocateDescriptorSets( dev, &hdsai, &dsetsHiz[m] );
			VkDescriptorImageInfo srcIi{ VK_NULL_HANDLE, hizMipViews[m], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
			VkDescriptorImageInfo dstIi{ VK_NULL_HANDLE, hizMipViews[m + 1], VK_IMAGE_LAYOUT_GENERAL };
			VkWriteDescriptorSet hw[2] = {};
			hw[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			hw[0].dstSet = dsetsHiz[m]; hw[0].dstBinding = 0; hw[0].descriptorCount = 1;
			hw[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; hw[0].pImageInfo = &srcIi;
			hw[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			hw[1].dstSet = dsetsHiz[m]; hw[1].dstBinding = 1; hw[1].descriptorCount = 1;
			hw[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; hw[1].pImageInfo = &dstIi;
			vkUpdateDescriptorSets( dev, 2, hw, 0, nullptr );
		}
		vkAllocateCommandBuffers( dev, &cbai, &this->cmd );
		descriptorsDirty = true;

		ready = true;
		return true;
	}

	void destroyRingBuf( RingBuf & b )
	{
		if ( b.mapped && b.mem ) vkUnmapMemory( dev, b.mem );
		if ( b.buf ) vkDestroyBuffer( dev, b.buf, nullptr );
		if ( b.mem ) vkFreeMemory( dev, b.mem, nullptr );
		b = RingBuf{};
	}

	bool ensureRingBuf( RingBuf & b, VkDeviceSize need, VkBufferUsageFlags usage, bool deviceLocal = false )
	{
		const VkDeviceSize want = ( need < 64 ) ? 64 : need;
		if ( b.buf && b.cap >= want )
			return false;
		destroyRingBuf( b );
		b.cap = want + ( want / 4 );
		VkBufferCreateInfo bci{};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = b.cap; bci.usage = usage; bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		vkCreateBuffer( dev, &bci, nullptr, &b.buf );
		VkMemoryRequirements mr{};
		vkGetBufferMemoryRequirements( dev, b.buf, &mr );
		VkMemoryAllocateInfo mai{};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		std::uint32_t memIdx = 0xFFFFFFFFu;
		if ( deviceLocal ) {
			memIdx = findMemType( mp, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
		} else {
			// Prefer HOST_CACHED for fast host readback when available
			if ( usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT )
				memIdx = findMemType( mp, mr.memoryTypeBits,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT );
			if ( memIdx == 0xFFFFFFFFu )
				memIdx = findMemType( mp, mr.memoryTypeBits,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		}
		mai.memoryTypeIndex = memIdx;
		vkAllocateMemory( dev, &mai, nullptr, &b.mem );
		vkBindBufferMemory( dev, b.buf, b.mem, 0 );
		if ( !deviceLocal )
			vkMapMemory( dev, b.mem, 0, b.cap, 0, &b.mapped );
		descriptorsDirty = true;
		return true;
	}

	void shutdown()
	{
		if ( dev ) {
			if ( vkQueueWaitIdle ) vkQueueWaitIdle( queue );
			destroyRingBuf( bUbo ); destroyRingBuf( bNodesStage ); destroyRingBuf( bSrcIdxStage );
			destroyRingBuf( bDstIdxStage ); destroyRingBuf( bCmd ); destroyRingBuf( bPages );
			destroyRingBuf( bDisocc ); destroyRingBuf( bHizStage );
			destroyRingBuf( bNodesDev ); destroyRingBuf( bSrcIdxDev ); destroyRingBuf( bDstIdxDev );
			destroyRingBuf( bIndirectDev ); destroyRingBuf( bCountDev );
			if ( dpool ) vkDestroyDescriptorPool( dev, dpool, nullptr );
			if ( pipeHiz ) vkDestroyPipeline( dev, pipeHiz, nullptr );
			if ( pipeLayoutHiz ) vkDestroyPipelineLayout( dev, pipeLayoutHiz, nullptr );
			if ( dslHiz ) vkDestroyDescriptorSetLayout( dev, dslHiz, nullptr );
			if ( pipeCull ) vkDestroyPipeline( dev, pipeCull, nullptr );
			if ( pipeLayout ) vkDestroyPipelineLayout( dev, pipeLayout, nullptr );
			if ( dsl ) vkDestroyDescriptorSetLayout( dev, dsl, nullptr );
			if ( hizSampler ) vkDestroySampler( dev, hizSampler, nullptr );
			for ( std::uint32_t m = 0; m < kHizMips; m++ ) {
				if ( hizMipViews[m] ) vkDestroyImageView( dev, hizMipViews[m], nullptr );
				hizMipViews[m] = VK_NULL_HANDLE;
			}
			if ( hizView ) vkDestroyImageView( dev, hizView, nullptr );
			if ( hizImg ) vkDestroyImage( dev, hizImg, nullptr );
			if ( hizMem ) vkFreeMemory( dev, hizMem, nullptr );
			if ( modHiz ) vkDestroyShaderModule( dev, modHiz, nullptr );
			if ( modCull ) vkDestroyShaderModule( dev, modCull, nullptr );
			if ( pool ) vkDestroyCommandPool( dev, pool, nullptr );
			if ( vkDestroyDevice ) vkDestroyDevice( dev, nullptr );
		}
		if ( inst && vkDestroyInstance ) vkDestroyInstance( inst, nullptr );
		if ( vkLib ) FreeLibrary( vkLib );
		ready = false;
		vkLib = nullptr;
		inst = VK_NULL_HANDLE;
		phys = VK_NULL_HANDLE;
		dev = VK_NULL_HANDLE;
		queue = VK_NULL_HANDLE;
		pool = VK_NULL_HANDLE;
		modCull = VK_NULL_HANDLE;
		modHiz = VK_NULL_HANDLE;
		hizImg = VK_NULL_HANDLE;
		hizMem = VK_NULL_HANDLE;
		hizView = VK_NULL_HANDLE;
		hizSampler = VK_NULL_HANDLE;
		dsl = VK_NULL_HANDLE;
		dslHiz = VK_NULL_HANDLE;
		pipeLayout = VK_NULL_HANDLE;
		pipeLayoutHiz = VK_NULL_HANDLE;
		pipeCull = VK_NULL_HANDLE;
		pipeHiz = VK_NULL_HANDLE;
		dpool = VK_NULL_HANDLE;
		dset = VK_NULL_HANDLE;
		for ( std::uint32_t m = 0; m + 1 < kHizMips; m++ ) dsetsHiz[m] = VK_NULL_HANDLE;
		cmd = VK_NULL_HANDLE;
		uploadedBatchHash = 0;
		descriptorsDirty = true;
	}

	~PersistentVkCullSession() { shutdown(); }
};

static PersistentVkCullSession & persistentSession()
{
	static PersistentVkCullSession s;
	return s;
}
#endif

void shutdownPersistentSession()
{
#ifdef _WIN32
	persistentSession().shutdown();
#endif
}

bool cullClusterBatchGpu( const std::vector<ClusterNodeGpu> & nodes,
	const std::vector<std::uint16_t> & srcIndices,
	const std::vector<std::uint32_t> & pageStates,
	const FrameCullParamsGpu & frameParams,
	bool usePagePool,
	BatchCullResult & out,
	std::uint32_t passMode )
{
	out = {};
	out.inputClusters = std::uint32_t( nodes.size() );
	out.inputIndices = std::uint32_t( srcIndices.size() );
#ifndef _WIN32
	out.error = "cullClusterBatchGpu: Windows Vulkan loader only";
	return false;
#else
	if ( nodes.empty() || srcIndices.empty() ) {
		out.error = "cullClusterBatchGpu: empty cluster or index batch";
		return false;
	}
	PersistentVkCullSession & s = persistentSession();
	if ( !s.init( out.error ) )
		return false;

	std::vector<std::uint16_t> paddedSrc = srcIndices;
	if ( ( paddedSrc.size() & 1u ) != 0u ) paddedSrc.push_back( 0u );
	std::vector<std::uint32_t> pages = pageStates;
	if ( pages.empty() ) pages.push_back( 1u );
	std::uint32_t cmdInit[5] = { 0u, 1u, 0u, 0u, 0u };

	const VkDeviceSize szUbo = sizeof( FrameCullParamsGpu );
	const VkDeviceSize szNodes = VkDeviceSize( nodes.size() ) * sizeof( ClusterNodeGpu );
	const VkDeviceSize szIdx = VkDeviceSize( paddedSrc.size() ) * sizeof( std::uint16_t );
	const VkDeviceSize szCmd = sizeof( cmdInit );
	const VkDeviceSize szPages = VkDeviceSize( pages.size() ) * sizeof( std::uint32_t );
	const VkDeviceSize szDisocc = VkDeviceSize( nodes.size() + 1u ) * sizeof( std::uint32_t );

	s.ensureRingBuf( s.bUbo, szUbo, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, false );
	s.ensureRingBuf( s.bCmd, szCmd, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
	s.ensureRingBuf( s.bPages, szPages, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
	s.ensureRingBuf( s.bDisocc, szDisocc, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
	const bool devReallocN = s.ensureRingBuf( s.bNodesDev, szNodes,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true );
	const bool devReallocS = s.ensureRingBuf( s.bSrcIdxDev, szIdx,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true );
	s.ensureRingBuf( s.bDstIdxDev, szIdx,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true );

	std::uint64_t bh = 0xCBF29CE484222325ULL;
	auto mix64 = [&]( std::uint64_t v ) { bh ^= v; bh *= 0x100000001B3ULL; };
	mix64( nodes.size() ); mix64( paddedSrc.size() );
	if ( !nodes.empty() ) {
		const std::size_t n = nodes.size();
		const std::size_t picks[5] = { 0u, n / 4u, n / 2u, ( n * 3u ) / 4u, n - 1u };
		for ( std::size_t pi : picks ) {
			const auto * words = reinterpret_cast<const std::uint64_t *>( &nodes[pi] );
			for ( std::size_t w = 0; w < sizeof( ClusterNodeGpu ) / 8u; w++ )
				mix64( words[w] );
		}
	}
	if ( !paddedSrc.empty() ) {
		mix64( paddedSrc.front() );
		mix64( paddedSrc[paddedSrc.size() / 2u] );
		mix64( paddedSrc.back() );
	}
	const bool needUpload = devReallocN || devReallocS || ( bh != s.uploadedBatchHash );
	if ( needUpload ) {
		s.ensureRingBuf( s.bNodesStage, szNodes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false );
		s.ensureRingBuf( s.bSrcIdxStage, szIdx, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false );
		std::memcpy( s.bNodesStage.mapped, nodes.data(), size_t( szNodes ) );
		std::memcpy( s.bSrcIdxStage.mapped, paddedSrc.data(), size_t( szIdx ) );
	}

	std::memcpy( s.bUbo.mapped, &frameParams, size_t( szUbo ) );
	std::memcpy( s.bCmd.mapped, cmdInit, size_t( szCmd ) );
	std::memcpy( s.bPages.mapped, pages.data(), size_t( szPages ) );
	if ( passMode != 2u ) {
		std::uint32_t zeroCount = 0u;
		std::memcpy( s.bDisocc.mapped, &zeroCount, sizeof( zeroCount ) );
	}

	if ( s.descriptorsDirty ) {
		VkDescriptorBufferInfo bi0{ s.bUbo.buf, 0, s.bUbo.cap };
		VkDescriptorBufferInfo bi1{ s.bNodesDev.buf, 0, s.bNodesDev.cap };
		VkDescriptorBufferInfo bi2{ s.bSrcIdxDev.buf, 0, s.bSrcIdxDev.cap };
		VkDescriptorBufferInfo bi3{ s.bDstIdxDev.buf, 0, s.bDstIdxDev.cap };
		VkDescriptorBufferInfo bi4{ s.bCmd.buf, 0, s.bCmd.cap };
		VkDescriptorImageInfo ii5{ VK_NULL_HANDLE, s.hizView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		VkDescriptorImageInfo ii6{ s.hizSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
		VkDescriptorBufferInfo bi7{ s.bPages.buf, 0, s.bPages.cap };
		VkDescriptorBufferInfo bi8{ s.bDisocc.buf, 0, s.bDisocc.cap };
		VkWriteDescriptorSet wds[9] = {};
		for ( int i = 0; i < 9; i++ ) {
			wds[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			wds[i].dstSet = s.dset; wds[i].dstBinding = std::uint32_t( i ); wds[i].descriptorCount = 1;
		}
		wds[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; wds[0].pBufferInfo = &bi0;
		wds[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[1].pBufferInfo = &bi1;
		wds[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[2].pBufferInfo = &bi2;
		wds[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[3].pBufferInfo = &bi3;
		wds[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[4].pBufferInfo = &bi4;
		wds[5].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; wds[5].pImageInfo = &ii5;
		wds[6].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; wds[6].pImageInfo = &ii6;
		wds[7].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[7].pBufferInfo = &bi7;
		wds[8].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[8].pBufferInfo = &bi8;
		s.vkUpdateDescriptorSets( s.dev, 9, wds, 0, nullptr );
		s.descriptorsDirty = false;
	}

	VkCommandBufferBeginInfo cbbi{};
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	s.vkBeginCommandBuffer( s.cmd, &cbbi );

	if ( needUpload ) {
		VkBufferCopy cn{ 0, 0, szNodes };
		VkBufferCopy ci{ 0, 0, szIdx };
		s.vkCmdCopyBuffer( s.cmd, s.bNodesStage.buf, s.bNodesDev.buf, 1, &cn );
		s.vkCmdCopyBuffer( s.cmd, s.bSrcIdxStage.buf, s.bSrcIdxDev.buf, 1, &ci );
		VkMemoryBarrier mb{};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		s.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 1, &mb, 0, nullptr, 0, nullptr );
		s.uploadedBatchHash = bh;
	}

	TilePushGpu push{};
	push.tileOriginAndCount[3] = u32AsFloat( std::uint32_t( nodes.size() ) );
	push.surfaceInfo[0] = 0u;
	push.surfaceInfo[1] = 1u;
	push.surfaceInfo[2] = usePagePool ? 1u : 0u;
	push.surfaceInfo[3] = passMode;
	s.vkCmdBindPipeline( s.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeCull );
	s.vkCmdBindDescriptorSets( s.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeLayout, 0, 1, &s.dset, 0, nullptr );
	s.vkCmdPushConstants( s.cmd, s.pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( push ), &push );
	const std::uint32_t groups = ( std::uint32_t( nodes.size() ) + 63u ) / 64u;
	s.vkCmdDispatch( s.cmd, groups, 1, 1 );
	s.vkEndCommandBuffer( s.cmd );

	const auto t0 = std::chrono::steady_clock::now();
	VkSubmitInfo si{};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.commandBufferCount = 1; si.pCommandBuffers = &s.cmd;
	s.vkQueueSubmit( s.queue, 1, &si, VK_NULL_HANDLE );
	s.vkQueueWaitIdle( s.queue );
	const auto t1 = std::chrono::steady_clock::now();
	out.gpuSubmitMs = std::chrono::duration<double, std::milli>( t1 - t0 ).count();

	std::uint32_t outCmd[5] = {};
	std::memcpy( outCmd, s.bCmd.mapped, sizeof( outCmd ) );
	out.survivingIndices = std::min<std::uint32_t>( outCmd[0], std::uint32_t( paddedSrc.size() ) );
	std::uint32_t dqCount = 0u;
	std::memcpy( &dqCount, s.bDisocc.mapped, sizeof( dqCount ) );
	out.disoccQueued = std::min<std::uint32_t>( dqCount, std::uint32_t( nodes.size() ) );
	return true;
#endif
}

bool uploadAndBuildHiZGpu( const float * revZDepthMip0, std::uint32_t w, std::uint32_t h,
	double * gpuMsOut, std::string * errOut )
{
	if ( gpuMsOut ) *gpuMsOut = 0.0;
#ifndef _WIN32
	if ( errOut ) *errOut = "uploadAndBuildHiZGpu: Windows Vulkan loader only";
	return false;
#else
	if ( !revZDepthMip0 || w == 0u || h == 0u ) {
		if ( errOut ) *errOut = "uploadAndBuildHiZGpu: null or empty depth buffer";
		return false;
	}
	PersistentVkCullSession & s = persistentSession();
	std::string initErr;
	if ( !s.init( initErr ) ) {
		if ( errOut ) *errOut = initErr;
		return false;
	}

	const std::uint32_t dstW = PersistentVkCullSession::kHizW;
	const std::uint32_t dstH = PersistentVkCullSession::kHizH;
	const VkDeviceSize stageBytes = VkDeviceSize( dstW ) * VkDeviceSize( dstH ) * sizeof( float );
	s.ensureRingBuf( s.bHizStage, stageBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false );
	auto * dstPx = static_cast<float *>( s.bHizStage.mapped );
	if ( w == dstW && h == dstH ) {
		std::memcpy( dstPx, revZDepthMip0, size_t( stageBytes ) );
	} else {
		// Wave 303: True conservative min-reduction over [sx0..sx1] x [sy0..sy1] in Reverse-Z so we never falsely occlude
		for ( std::uint32_t y = 0; y < dstH; y++ ) {
			const std::uint32_t sy0 = ( y * h ) / dstH;
			const std::uint32_t sy1 = std::min( h, std::max( sy0 + 1u, ( ( y + 1u ) * h + dstH - 1u ) / dstH ) );
			for ( std::uint32_t x = 0; x < dstW; x++ ) {
				const std::uint32_t sx0 = ( x * w ) / dstW;
				const std::uint32_t sx1 = std::min( w, std::max( sx0 + 1u, ( ( x + 1u ) * w + dstW - 1u ) / dstW ) );
				float minZ = 1.0f;
				for ( std::uint32_t sy = sy0; sy < sy1; sy++ ) {
					const float * row = revZDepthMip0 + size_t( sy ) * w;
					for ( std::uint32_t sx = sx0; sx < sx1; sx++ )
						if ( row[sx] < minZ ) minZ = row[sx];
				}
				dstPx[size_t( y ) * dstW + x] = minZ;
			}
		}
	}

	VkCommandBufferBeginInfo cbbi{};
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	s.vkBeginCommandBuffer( s.cmd, &cbbi );

	// 1. Transition mip 0 to TRANSFER_DST and copy staged Reverse-Z depth
	VkImageMemoryBarrier b0{};
	b0.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	b0.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b0.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b0.image = s.hizImg;
	b0.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	b0.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	s.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &b0 );

	VkBufferImageCopy bic{};
	bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	bic.imageExtent = { dstW, dstH, 1 };
	s.vkCmdCopyBufferToImage( s.cmd, s.bHizStage.buf, s.hizImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic );

	// Transition mip 0 -> SHADER_READ_ONLY_OPTIMAL, mips 1..7 -> GENERAL for compute downsample
	VkImageMemoryBarrier b1[2] = {};
	b1[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	b1[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b1[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	b1[0].image = s.hizImg;
	b1[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	b1[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b1[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

	b1[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	b1[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b1[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b1[1].image = s.hizImg;
	b1[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 1, PersistentVkCullSession::kHizMips - 1u, 0, 1 };
	b1[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	s.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		0, 0, nullptr, 0, nullptr, 2, b1 );

	// 2. Dispatch hlod_hiz_downsample_cs across mips 1..7 (min conservative farthest-depth reduction)
	s.vkCmdBindPipeline( s.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeHiz );
	std::uint32_t curW = dstW, curH = dstH;
	for ( std::uint32_t m = 0; m + 1 < PersistentVkCullSession::kHizMips; m++ ) {
		const std::uint32_t nxtW = ( curW > 1u ) ? ( curW >> 1 ) : 1u;
		const std::uint32_t nxtH = ( curH > 1u ) ? ( curH >> 1 ) : 1u;
		HiZPushGpu hpc{ nxtW, nxtH, curW, curH };
		s.vkCmdBindDescriptorSets( s.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeLayoutHiz, 0, 1, &s.dsetsHiz[m], 0, nullptr );
		s.vkCmdPushConstants( s.cmd, s.pipeLayoutHiz, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( hpc ), &hpc );
		s.vkCmdDispatch( s.cmd, ( nxtW + 7u ) / 8u, ( nxtH + 7u ) / 8u, 1u );

		// Transition mip (m+1) GENERAL -> SHADER_READ_ONLY_OPTIMAL before next mip reads it
		VkImageMemoryBarrier bm{};
		bm.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		bm.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		bm.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		bm.image = s.hizImg;
		bm.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m + 1u, 1, 0, 1 };
		bm.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		bm.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		s.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &bm );
		curW = nxtW; curH = nxtH;
	}
	s.vkEndCommandBuffer( s.cmd );

	const auto t0 = std::chrono::steady_clock::now();
	VkSubmitInfo si{};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = 1; si.pCommandBuffers = &s.cmd;
	s.vkQueueSubmit( s.queue, 1, &si, VK_NULL_HANDLE );
	s.vkQueueWaitIdle( s.queue );
	const auto t1 = std::chrono::steady_clock::now();
	if ( gpuMsOut ) *gpuMsOut = std::chrono::duration<double, std::milli>( t1 - t0 ).count();
	return true;
#endif
}

void rasterizeOccluderDepthRevZ( const float * triVertsXyz, std::size_t triCount,
	const float viewProj[16], float * outRevZDepth, std::uint32_t w, std::uint32_t h )
{
	if ( !triVertsXyz || !viewProj || !outRevZDepth || w == 0u || h == 0u )
		return;
	auto project = [&]( const float p[3], float & sx, float & sy, float & sz ) -> bool {
		// Row-vector multiply matching HLSL mul(float4(p,1), prevViewProj)
		const float cx = p[0] * viewProj[0] + p[1] * viewProj[4] + p[2] * viewProj[8]  + viewProj[12];
		const float cy = p[0] * viewProj[1] + p[1] * viewProj[5] + p[2] * viewProj[9]  + viewProj[13];
		const float cz = p[0] * viewProj[2] + p[1] * viewProj[6] + p[2] * viewProj[10] + viewProj[14];
		const float cw = p[0] * viewProj[3] + p[1] * viewProj[7] + p[2] * viewProj[11] + viewProj[15];
		if ( cw <= 1e-4f ) return false;
		const float invW = 1.0f / cw;
		sx = ( cx * invW * 0.5f + 0.5f ) * float( w );
		sy = ( 0.5f - cy * invW * 0.5f ) * float( h );
		sz = cz * invW;
		return ( sz >= 0.0f && sz <= 1.0f );
	};

	for ( std::size_t t = 0; t < triCount; t++ ) {
		const float * v0 = triVertsXyz + t * 9u;
		const float * v1 = v0 + 3u;
		const float * v2 = v0 + 6u;
		float x0, y0, z0, x1, y1, z1, x2, y2, z2;
		if ( !project( v0, x0, y0, z0 ) || !project( v1, x1, y1, z1 ) || !project( v2, x2, y2, z2 ) )
			continue;
		const float area = ( x1 - x0 ) * ( y2 - y0 ) - ( y1 - y0 ) * ( x2 - x0 );
		if ( std::fabs( area ) < 1e-4f ) continue;
		const float invA = 1.0f / area;

		// Conservative integer pixel bounds (shrink slightly inside so we NEVER falsely occlude!)
		const int minX = std::max( 0, int( std::ceil( std::min( { x0, x1, x2 } ) ) ) );
		const int maxX = std::min( int( w ) - 1, int( std::floor( std::max( { x0, x1, x2 } ) ) ) );
		const int minY = std::max( 0, int( std::ceil( std::min( { y0, y1, y2 } ) ) ) );
		const int maxY = std::min( int( h ) - 1, int( std::floor( std::max( { y0, y1, y2 } ) ) ) );
		const float zConservative = std::min( { z0, z1, z2 } ); // farthest vertex in Reverse-Z -> conservative!

		for ( int py = minY; py <= maxY; py++ ) {
			const float fy = float( py ) + 0.5f;
			for ( int px = minX; px <= maxX; px++ ) {
				const float fx = float( px ) + 0.5f;
				const float w0 = ( ( x1 - fx ) * ( y2 - fy ) - ( y1 - fy ) * ( x2 - fx ) ) * invA;
				const float w1 = ( ( x2 - fx ) * ( y0 - fy ) - ( y2 - fy ) * ( x0 - fx ) ) * invA;
				const float w2 = 1.0f - w0 - w1;
				if ( w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f ) {
					float & slot = outRevZDepth[size_t( py ) * w + size_t( px )];
					if ( zConservative > slot ) slot = zConservative;
				}
			}
		}
	}
}

bool cullClusterBatchGpuZeroReadback( const std::vector<ClusterNodeGpu> & nodes,
	const std::vector<std::uint16_t> & srcIndices,
	const std::vector<std::uint32_t> & pageStates,
	const FrameCullParamsGpu & frameParams,
	bool usePagePool,
	ZeroReadbackIndirectHandles & out )
{
	out = {};
#ifndef _WIN32
	out.error = "cullClusterBatchGpuZeroReadback: Windows Vulkan loader only";
	return false;
#else
	if ( nodes.empty() || srcIndices.empty() ) {
		out.error = "cullClusterBatchGpuZeroReadback: empty cluster or index batch";
		return false;
	}
	PersistentVkCullSession & s = persistentSession();
	if ( !s.init( out.error ) )
		return false;

	std::vector<std::uint16_t> paddedSrc = srcIndices;
	if ( ( paddedSrc.size() & 1u ) != 0u ) paddedSrc.push_back( 0u );
	std::vector<std::uint32_t> pages = pageStates;
	if ( pages.empty() ) pages.push_back( 1u );

	const VkDeviceSize szUbo = sizeof( FrameCullParamsGpu );
	const VkDeviceSize szNodes = VkDeviceSize( nodes.size() ) * sizeof( ClusterNodeGpu );
	const VkDeviceSize szIdx = VkDeviceSize( paddedSrc.size() ) * sizeof( std::uint16_t );
	const VkDeviceSize szPages = VkDeviceSize( pages.size() ) * sizeof( std::uint32_t );

	s.ensureRingBuf( s.bUbo, szUbo, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, false );
	s.ensureRingBuf( s.bPages, szPages, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
	const bool devReallocN = s.ensureRingBuf( s.bNodesDev, szNodes,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true );
	const bool devReallocS = s.ensureRingBuf( s.bSrcIdxDev, szIdx,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true );
	s.ensureRingBuf( s.bDstIdxDev, szIdx,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true );
	s.ensureRingBuf( s.bIndirectDev, 64,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true );
	s.ensureRingBuf( s.bCountDev, 64,
		VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true );

	std::uint64_t bh = 0xCBF29CE484222325ULL;
	auto mix64 = [&]( std::uint64_t v ) { bh ^= v; bh *= 0x100000001B3ULL; };
	mix64( nodes.size() ); mix64( paddedSrc.size() );
	if ( !nodes.empty() ) {
		const std::size_t n = nodes.size();
		const std::size_t picks[5] = { 0u, n / 4u, n / 2u, ( n * 3u ) / 4u, n - 1u };
		for ( std::size_t pi : picks ) {
			const auto * words = reinterpret_cast<const std::uint64_t *>( &nodes[pi] );
			for ( std::size_t w = 0; w < sizeof( ClusterNodeGpu ) / 8u; w++ )
				mix64( words[w] );
		}
	}
	if ( !paddedSrc.empty() ) {
		mix64( paddedSrc.front() );
		mix64( paddedSrc[paddedSrc.size() / 2u] );
		mix64( paddedSrc.back() );
	}
	const bool needUpload = devReallocN || devReallocS || ( bh != s.uploadedBatchHash );
	if ( needUpload ) {
		s.ensureRingBuf( s.bNodesStage, szNodes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false );
		s.ensureRingBuf( s.bSrcIdxStage, szIdx, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false );
		std::memcpy( s.bNodesStage.mapped, nodes.data(), size_t( szNodes ) );
		std::memcpy( s.bSrcIdxStage.mapped, paddedSrc.data(), size_t( szIdx ) );
	}

	std::memcpy( s.bUbo.mapped, &frameParams, size_t( szUbo ) );
	std::memcpy( s.bPages.mapped, pages.data(), size_t( szPages ) );

	const VkDeviceSize szDisocc = VkDeviceSize( nodes.size() + 1u ) * sizeof( std::uint32_t );
	s.ensureRingBuf( s.bDisocc, szDisocc, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
	// Bind bIndirectDev directly as binding 4 (DEVICE_LOCAL indirect command buffer — zero host readback!)
	VkDescriptorBufferInfo bi0{ s.bUbo.buf, 0, s.bUbo.cap };
	VkDescriptorBufferInfo bi1{ s.bNodesDev.buf, 0, s.bNodesDev.cap };
	VkDescriptorBufferInfo bi2{ s.bSrcIdxDev.buf, 0, s.bSrcIdxDev.cap };
	VkDescriptorBufferInfo bi3{ s.bDstIdxDev.buf, 0, s.bDstIdxDev.cap };
	VkDescriptorBufferInfo bi4{ s.bIndirectDev.buf, 0, s.bIndirectDev.cap };
	VkDescriptorImageInfo ii5{ VK_NULL_HANDLE, s.hizView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkDescriptorImageInfo ii6{ s.hizSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
	VkDescriptorBufferInfo bi7{ s.bPages.buf, 0, s.bPages.cap };
	VkDescriptorBufferInfo bi8{ s.bDisocc.buf, 0, s.bDisocc.cap };
	VkWriteDescriptorSet wds[9] = {};
	for ( int i = 0; i < 9; i++ ) {
		wds[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		wds[i].dstSet = s.dset; wds[i].dstBinding = std::uint32_t( i ); wds[i].descriptorCount = 1;
	}
	wds[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; wds[0].pBufferInfo = &bi0;
	wds[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[1].pBufferInfo = &bi1;
	wds[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[2].pBufferInfo = &bi2;
	wds[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[3].pBufferInfo = &bi3;
	wds[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[4].pBufferInfo = &bi4;
	wds[5].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; wds[5].pImageInfo = &ii5;
	wds[6].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; wds[6].pImageInfo = &ii6;
	wds[7].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[7].pBufferInfo = &bi7;
	wds[8].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wds[8].pBufferInfo = &bi8;
	s.vkUpdateDescriptorSets( s.dev, 9, wds, 0, nullptr );
	s.descriptorsDirty = true; // restore bCmd if host-readback path is called later

	VkCommandBufferBeginInfo cbbi{};
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	s.vkBeginCommandBuffer( s.cmd, &cbbi );

	if ( needUpload ) {
		VkBufferCopy cn{ 0, 0, szNodes };
		VkBufferCopy ci{ 0, 0, szIdx };
		s.vkCmdCopyBuffer( s.cmd, s.bNodesStage.buf, s.bNodesDev.buf, 1, &cn );
		s.vkCmdCopyBuffer( s.cmd, s.bSrcIdxStage.buf, s.bSrcIdxDev.buf, 1, &ci );
		s.uploadedBatchHash = bh;
	}

	// Reset indirect command (indexCount=0, instanceCount=1, firstIndex=0, vertexOffset=0, firstInstance=0)
	// and drawCount=1 entirely on the GPU via vkCmdFillBuffer!
	s.vkCmdFillBuffer( s.cmd, s.bIndirectDev.buf, 0, 20, 0u );
	s.vkCmdFillBuffer( s.cmd, s.bIndirectDev.buf, 4, 4, 1u );
	s.vkCmdFillBuffer( s.cmd, s.bCountDev.buf, 0, 4, 1u );

	VkMemoryBarrier preBarrier{};
	preBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	preBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	preBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	s.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		0, 1, &preBarrier, 0, nullptr, 0, nullptr );

	TilePushGpu push{};
	push.tileOriginAndCount[3] = u32AsFloat( std::uint32_t( nodes.size() ) );
	push.surfaceInfo[0] = 0u;
	push.surfaceInfo[1] = 1u;
	push.surfaceInfo[2] = usePagePool ? 1u : 0u;
	s.vkCmdBindPipeline( s.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeCull );
	s.vkCmdBindDescriptorSets( s.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeLayout, 0, 1, &s.dset, 0, nullptr );
	s.vkCmdPushConstants( s.cmd, s.pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( push ), &push );
	s.vkCmdDispatch( s.cmd, ( std::uint32_t( nodes.size() ) + 63u ) / 64u, 1u, 1u );

	// GPU-only barrier ready for vkCmdDrawIndexedIndirectCount (zero CPU readback!)
	VkMemoryBarrier postBarrier{};
	postBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	postBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	postBarrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
	s.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
		0, 1, &postBarrier, 0, nullptr, 0, nullptr );
	s.vkEndCommandBuffer( s.cmd );

	const auto t0 = std::chrono::steady_clock::now();
	VkSubmitInfo si{};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.commandBufferCount = 1; si.pCommandBuffers = &s.cmd;
	s.vkQueueSubmit( s.queue, 1, &si, VK_NULL_HANDLE );
	s.vkQueueWaitIdle( s.queue );
	const auto t1 = std::chrono::steady_clock::now();

	out.compactedIndexBuf = s.bDstIdxDev.buf;
	out.indirectCmdBuf = s.bIndirectDev.buf;
	out.drawCountBuf = s.bCountDev.buf;
	out.maxDrawCount = 1u;
	out.gpuSubmitMs = std::chrono::duration<double, std::milli>( t1 - t0 ).count();
	out.hasDrawIndirectCountFn = ( s.vkCmdDrawIndexedIndirectCount != nullptr );
	return true;
#endif
}

} // namespace WwVkHlodCull
