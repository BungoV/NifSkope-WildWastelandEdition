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

	// Descriptor set layout for hlod_cluster_cull_cs (bindings 0..7)
	VkDescriptorSetLayoutBinding bindings[8] = {};
	bindings[0] = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[1] = { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[2] = { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[3] = { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[4] = { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[5] = { 5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[6] = { 6, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	bindings[7] = { 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };

	VkDescriptorSetLayoutCreateInfo dslci {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 8;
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

	GpuBuf bUbo = makeBuf( sizeof( fcp ), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &fcp );
	GpuBuf bNodes = makeBuf( sizeof( nodes ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, nodes );
	GpuBuf bSrcIdx = makeBuf( sizeof( srcIndices16 ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, srcIndices16 );
	GpuBuf bDstIdx = makeBuf( sizeof( dstIndicesZero ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, dstIndicesZero );
	GpuBuf bCmd = makeBuf( sizeof( cmdZero ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, cmdZero );
	GpuBuf bPages = makeBuf( sizeof( pageStates ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, pageStates );

	VkDescriptorPoolSize poolSizes[4] = {
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 },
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

	VkWriteDescriptorSet writes[8] = {};
	for ( int i = 0; i < 8; i++ ) {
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
	vkUpdateDescriptorSets( dev, 8, writes, 0, nullptr );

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
	destroyBuf( bDstIdx ); destroyBuf( bCmd ); destroyBuf( bPages );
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
	VkShaderModule modCull = VK_NULL_HANDLE;
	VkImage hizImg = VK_NULL_HANDLE;
	VkDeviceMemory hizMem = VK_NULL_HANDLE;
	VkImageView hizView = VK_NULL_HANDLE;
	VkSampler hizSampler = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	VkPipeline pipeCull = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet dset = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;

	struct RingBuf {
		VkBuffer buf = VK_NULL_HANDLE;
		VkDeviceMemory mem = VK_NULL_HANDLE;
		VkDeviceSize cap = 0;
		void * mapped = nullptr;
	};
	RingBuf bUbo, bNodesStage, bSrcIdxStage, bDstIdxStage, bCmd, bPages;
	RingBuf bNodesDev, bSrcIdxDev, bDstIdxDev;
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

		VkImageCreateInfo hici{};
		hici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		hici.imageType = VK_IMAGE_TYPE_2D; hici.format = VK_FORMAT_R32_SFLOAT;
		hici.extent = { 4, 4, 1 }; hici.mipLevels = 1; hici.arrayLayers = 1;
		hici.samples = VK_SAMPLE_COUNT_1_BIT; hici.tiling = VK_IMAGE_TILING_OPTIMAL;
		hici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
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
		ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCreateImageView( dev, &ivci, nullptr, &hizView );
		VkSamplerCreateInfo sci{};
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		vkCreateSampler( dev, &sci, nullptr, &hizSampler );

		VkDescriptorSetLayoutBinding bindings[8] = {
			{ 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 6, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
			{ 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
		};
		VkDescriptorSetLayoutCreateInfo dslci{};
		dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		dslci.bindingCount = 8; dslci.pBindings = bindings;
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

		// Transition Hi-Z image once to SHADER_READ_ONLY_OPTIMAL
		VkCommandBuffer cmd = VK_NULL_HANDLE;
		VkCommandBufferAllocateInfo cbai{};
		cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		cbai.commandPool = pool; cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbai.commandBufferCount = 1;
		vkAllocateCommandBuffers( dev, &cbai, &cmd );
		VkCommandBufferBeginInfo cbbi{};
		cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer( cmd, &cbbi );
		VkImageMemoryBarrier imb{};
		imb.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		imb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; imb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		imb.image = hizImg; imb.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		imb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &imb );
		vkEndCommandBuffer( cmd );
		VkSubmitInfo si{};
		si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
		vkQueueSubmit( queue, 1, &si, VK_NULL_HANDLE );
		vkQueueWaitIdle( queue );
		vkFreeCommandBuffers( dev, pool, 1, &cmd );

		// Allocate persistent descriptor pool, descriptor set, and reusable command buffer once
		VkDescriptorPoolSize dps[4] = {
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 },
			{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 },
			{ VK_DESCRIPTOR_TYPE_SAMPLER, 1 }
		};
		VkDescriptorPoolCreateInfo dpci{};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.maxSets = 1; dpci.poolSizeCount = 4; dpci.pPoolSizes = dps;
		vkCreateDescriptorPool( dev, &dpci, nullptr, &dpool );
		VkDescriptorSetAllocateInfo dsai{};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = dpool; dsai.descriptorSetCount = 1; dsai.pSetLayouts = &dsl;
		vkAllocateDescriptorSets( dev, &dsai, &dset );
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
		const VkMemoryPropertyFlags memFlags = deviceLocal
			? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
			: ( VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		mai.memoryTypeIndex = findMemType( mp, mr.memoryTypeBits, memFlags );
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
			destroyRingBuf( bNodesDev ); destroyRingBuf( bSrcIdxDev ); destroyRingBuf( bDstIdxDev );
			if ( dpool ) vkDestroyDescriptorPool( dev, dpool, nullptr );
			if ( pipeCull ) vkDestroyPipeline( dev, pipeCull, nullptr );
			if ( pipeLayout ) vkDestroyPipelineLayout( dev, pipeLayout, nullptr );
			if ( dsl ) vkDestroyDescriptorSetLayout( dev, dsl, nullptr );
			if ( hizSampler ) vkDestroySampler( dev, hizSampler, nullptr );
			if ( hizView ) vkDestroyImageView( dev, hizView, nullptr );
			if ( hizImg ) vkDestroyImage( dev, hizImg, nullptr );
			if ( hizMem ) vkFreeMemory( dev, hizMem, nullptr );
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
		hizImg = VK_NULL_HANDLE;
		hizMem = VK_NULL_HANDLE;
		hizView = VK_NULL_HANDLE;
		hizSampler = VK_NULL_HANDLE;
		dsl = VK_NULL_HANDLE;
		pipeLayout = VK_NULL_HANDLE;
		pipeCull = VK_NULL_HANDLE;
		dpool = VK_NULL_HANDLE;
		dset = VK_NULL_HANDLE;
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
	BatchCullResult & out )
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

	s.ensureRingBuf( s.bUbo, szUbo, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, false );
	s.ensureRingBuf( s.bCmd, szCmd, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
	s.ensureRingBuf( s.bPages, szPages, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false );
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
		std::uint64_t a = 0, b = 0;
		std::memcpy( &a, &nodes.front(), 8 );
		std::memcpy( &b, &nodes.back(), 8 );
		mix64( a ); mix64( b );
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

	if ( s.descriptorsDirty ) {
		VkDescriptorBufferInfo bi0{ s.bUbo.buf, 0, s.bUbo.cap };
		VkDescriptorBufferInfo bi1{ s.bNodesDev.buf, 0, s.bNodesDev.cap };
		VkDescriptorBufferInfo bi2{ s.bSrcIdxDev.buf, 0, s.bSrcIdxDev.cap };
		VkDescriptorBufferInfo bi3{ s.bDstIdxDev.buf, 0, s.bDstIdxDev.cap };
		VkDescriptorBufferInfo bi4{ s.bCmd.buf, 0, s.bCmd.cap };
		VkDescriptorImageInfo ii5{ VK_NULL_HANDLE, s.hizView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		VkDescriptorImageInfo ii6{ s.hizSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
		VkDescriptorBufferInfo bi7{ s.bPages.buf, 0, s.bPages.cap };
		VkWriteDescriptorSet wds[8] = {};
		for ( int i = 0; i < 8; i++ ) {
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
		s.vkUpdateDescriptorSets( s.dev, 8, wds, 0, nullptr );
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
	return true;
#endif
}

} // namespace WwVkHlodCull
