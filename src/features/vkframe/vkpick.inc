/* Wave 150B.2: Pure-Vulkan 1.2 offscreen R32_UINT object/triangle/vertex/node picking.
 * Included at the bottom of vkpresent.cpp (pure C++ + Vulkan, no Qt headers or macros). */
#include "features/vkframe/vkpick.h"
#include "features/vkframe/objpick_vs.spv.h"
#include "features/vkframe/objpick_ps.spv.h"
#include "features/vkframe/objpick_pt_vs.spv.h"
#include "features/vkframe/objpick_pt_ps.spv.h"

namespace
{

struct ObjPickPc
{
	float mvp[16] = {};
	std::uint32_t baseId = 0;
	std::uint32_t triMode = 0;
	float pointSize = 6.0f;
	std::uint32_t pad1 = 0;
};
static_assert( sizeof( ObjPickPc ) == 80, "ObjPickPc matches objpick 80-byte push constant block" );

struct PickDrawItem
{
	ObjPickPc pc;
	std::uint32_t firstVert = 0;
	std::uint32_t vertCount = 0;
	std::uint32_t firstIdx = 0;
	std::uint32_t indexCount = 0;
	bool indexed = false;
	bool points = false;
};

struct PickState
{
	bool made = false;
	bool active = false;

	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule vsTri = VK_NULL_HANDLE;
	VkShaderModule psTri = VK_NULL_HANDLE;
	VkShaderModule vsPt = VK_NULL_HANDLE;
	VkShaderModule psPt = VK_NULL_HANDLE;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipeline pipeTri = VK_NULL_HANDLE;
	VkPipeline pipePt = VK_NULL_HANDLE;

	int w = 0, h = 0;
	int reqW = 0, reqH = 0;
	int px = 0, pyVk = 0;
	VkImage idImg = VK_NULL_HANDLE;
	VkDeviceMemory idMem = VK_NULL_HANDLE;
	VkImageView idView = VK_NULL_HANDLE;
	VkImage depthImg = VK_NULL_HANDLE;
	VkDeviceMemory depthMem = VK_NULL_HANDLE;
	VkImageView depthView = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;

	VkBuffer vb = VK_NULL_HANDLE;
	VkDeviceMemory vbMem = VK_NULL_HANDLE;
	std::uint8_t * vbPtr = nullptr;
	VkDeviceSize vbCap = 0;

	VkBuffer ib = VK_NULL_HANDLE;
	VkDeviceMemory ibMem = VK_NULL_HANDLE;
	std::uint8_t * ibPtr = nullptr;
	VkDeviceSize ibCap = 0;

	VkBuffer stage = VK_NULL_HANDLE;
	VkDeviceMemory stageMem = VK_NULL_HANDLE;
	std::uint32_t * stagePtr = nullptr;

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;

	std::vector<float> verts;
	std::vector<std::uint16_t> indices;
	std::vector<PickDrawItem> items;
};

PickState & vkPick()
{
	static PickState s;
	return s;
}

void pickTargetsDrop()
{
	Vk & v = vk();
	PickState & P = vkPick();
	if ( P.fb ) {
		if ( v.dev )
			v.vkDestroyFramebuffer( v.dev, P.fb, nullptr );
		P.fb = VK_NULL_HANDLE;
	}
	if ( P.idView ) {
		if ( v.dev )
			v.vkDestroyImageView( v.dev, P.idView, nullptr );
		P.idView = VK_NULL_HANDLE;
	}
	if ( P.idImg ) {
		if ( v.dev )
			v.vkDestroyImage( v.dev, P.idImg, nullptr );
		P.idImg = VK_NULL_HANDLE;
	}
	if ( P.idMem ) {
		if ( v.dev )
			v.vkFreeMemory( v.dev, P.idMem, nullptr );
		P.idMem = VK_NULL_HANDLE;
	}
	if ( P.depthView ) {
		if ( v.dev )
			v.vkDestroyImageView( v.dev, P.depthView, nullptr );
		P.depthView = VK_NULL_HANDLE;
	}
	if ( P.depthImg ) {
		if ( v.dev )
			v.vkDestroyImage( v.dev, P.depthImg, nullptr );
		P.depthImg = VK_NULL_HANDLE;
	}
	if ( P.depthMem ) {
		if ( v.dev )
			v.vkFreeMemory( v.dev, P.depthMem, nullptr );
		P.depthMem = VK_NULL_HANDLE;
	}
	P.w = P.h = 0;
}

bool pickEnsureHostBuf( VkBuffer & buf, VkDeviceMemory & mem, std::uint8_t *& ptr, VkDeviceSize & cap,
	VkDeviceSize need, VkBufferUsageFlags usage, std::string & why )
{
	if ( buf && cap >= need )
		return true;
	Vk & v = vk();
	if ( buf ) {
		v.vkDestroyBuffer( v.dev, buf, nullptr );
		buf = VK_NULL_HANDLE;
	}
	if ( mem ) {
		v.vkFreeMemory( v.dev, mem, nullptr );
		mem = VK_NULL_HANDLE;
	}
	ptr = nullptr;
	cap = 0;
	const VkDeviceSize alloc = std::max<VkDeviceSize>( need, 65536 );
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = alloc;
	bci.usage = usage;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if ( v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) != VK_SUCCESS ) {
		why = "vkCreateBuffer (pick) failed";
		return false;
	}
	VkMemoryRequirements mr {};
	v.vkGetBufferMemoryRequirements( v.dev, buf, &mr );
	const std::uint32_t mt = memType( mr.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
	if ( mt == UINT32_MAX ) {
		v.vkDestroyBuffer( v.dev, buf, nullptr );
		buf = VK_NULL_HANDLE;
		why = "no host-coherent memory for pick buffer";
		return false;
	}
	VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &mem ) != VK_SUCCESS
		|| v.vkBindBufferMemory( v.dev, buf, mem, 0 ) != VK_SUCCESS ) {
		if ( mem ) {
			v.vkFreeMemory( v.dev, mem, nullptr );
			mem = VK_NULL_HANDLE;
		}
		v.vkDestroyBuffer( v.dev, buf, nullptr );
		buf = VK_NULL_HANDLE;
		why = "vkAllocateMemory/Bind (pick buffer) failed";
		return false;
	}
	void * mapped = nullptr;
	if ( v.vkMapMemory( v.dev, mem, 0, VK_WHOLE_SIZE, 0, &mapped ) != VK_SUCCESS ) {
		v.vkFreeMemory( v.dev, mem, nullptr );
		mem = VK_NULL_HANDLE;
		v.vkDestroyBuffer( v.dev, buf, nullptr );
		buf = VK_NULL_HANDLE;
		why = "vkMapMemory (pick buffer) failed";
		return false;
	}
	ptr = static_cast<std::uint8_t *>( mapped );
	cap = alloc;
	return true;
}

bool pickEnsurePipes( std::string & why )
{
	PickState & P = vkPick();
	if ( P.made )
		return true;
	Vk & v = vk();
	if ( !v.dev ) {
		why = "no Vulkan device";
		return false;
	}
	VkPushConstantRange pcr {};
	pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	pcr.offset = 0;
	pcr.size = sizeof( ObjPickPc );
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if ( v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &P.layout ) != VK_SUCCESS ) {
		why = "vkCreatePipelineLayout (pick) failed";
		return false;
	}
	if ( !fxModule( vkframe_objpick_vs_spv, sizeof( vkframe_objpick_vs_spv ), P.vsTri )
		|| !fxModule( vkframe_objpick_ps_spv, sizeof( vkframe_objpick_ps_spv ), P.psTri )
		|| !fxModule( vkframe_objpick_pt_vs_spv, sizeof( vkframe_objpick_pt_vs_spv ), P.vsPt )
		|| !fxModule( vkframe_objpick_pt_ps_spv, sizeof( vkframe_objpick_pt_ps_spv ), P.psPt ) ) {
		why = "vkCreateShaderModule (pick) failed";
		return false;
	}

	VkAttachmentDescription atts[2] {};
	atts[0].format = VK_FORMAT_R32_UINT;
	atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
	atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	atts[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

	atts[1].format = VK_FORMAT_D32_SFLOAT;
	atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
	atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	VkAttachmentReference colRef { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkAttachmentReference depRef { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sub {};
	sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sub.colorAttachmentCount = 1;
	sub.pColorAttachments = &colRef;
	sub.pDepthStencilAttachment = &depRef;

	VkSubpassDependency dep {};
	dep.srcSubpass = 0;
	dep.dstSubpass = VK_SUBPASS_EXTERNAL;
	dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dep.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
	dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dep.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

	VkRenderPassCreateInfo rpci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
	rpci.attachmentCount = 2;
	rpci.pAttachments = atts;
	rpci.subpassCount = 1;
	rpci.pSubpasses = &sub;
	rpci.dependencyCount = 1;
	rpci.pDependencies = &dep;
	if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &P.pass ) != VK_SUCCESS ) {
		why = "vkCreateRenderPass (pick) failed";
		return false;
	}

	auto makePipe = [&]( VkShaderModule vsMod, VkShaderModule psMod, VkPrimitiveTopology topo, VkPipeline & out ) -> bool {
		VkPipelineShaderStageCreateInfo stages[2] {};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vsMod;
		stages[0].pName = "main";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = psMod;
		stages[1].pName = "main";

		VkVertexInputBindingDescription bind { 0, 12, VK_VERTEX_INPUT_RATE_VERTEX };
		VkVertexInputAttributeDescription attr { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
		VkPipelineVertexInputStateCreateInfo vis { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		vis.vertexBindingDescriptionCount = 1;
		vis.pVertexBindingDescriptions = &bind;
		vis.vertexAttributeDescriptionCount = 1;
		vis.pVertexAttributeDescriptions = &attr;

		VkPipelineInputAssemblyStateCreateInfo ias { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
		ias.topology = topo;

		VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
		vps.viewportCount = 1;
		vps.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
		rs.polygonMode = VK_POLYGON_MODE_FILL;
		rs.cullMode = VK_CULL_MODE_NONE;
		rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rs.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo ds { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
		ds.depthTestEnable = VK_TRUE;
		ds.depthWriteEnable = VK_TRUE;
		ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

		VkPipelineColorBlendAttachmentState cba {};
		cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
		VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
		cbs.attachmentCount = 1;
		cbs.pAttachments = &cba;

		const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dys { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
		dys.dynamicStateCount = 2;
		dys.pDynamicStates = dyn;

		VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
		gp.stageCount = 2;
		gp.pStages = stages;
		gp.pVertexInputState = &vis;
		gp.pInputAssemblyState = &ias;
		gp.pViewportState = &vps;
		gp.pRasterizationState = &rs;
		gp.pMultisampleState = &ms;
		gp.pDepthStencilState = &ds;
		gp.pColorBlendState = &cbs;
		gp.pDynamicState = &dys;
		gp.layout = P.layout;
		gp.renderPass = P.pass;
		return v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &out ) == VK_SUCCESS;
	};

	if ( !makePipe( P.vsTri, P.psTri, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, P.pipeTri )
		|| !makePipe( P.vsPt, P.psPt, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, P.pipePt ) ) {
		why = "vkCreateGraphicsPipelines (pick) failed";
		return false;
	}

	std::uint8_t * stPtr = nullptr;
	VkDeviceSize stCap = 0;
	if ( !pickEnsureHostBuf( P.stage, P.stageMem, stPtr, stCap, 256, VK_BUFFER_USAGE_TRANSFER_DST_BIT, why ) )
		return false;
	P.stagePtr = reinterpret_cast<std::uint32_t *>( stPtr );

	VkCommandBufferAllocateInfo cbai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cbai.commandPool = v.pool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = 1;
	VkFenceCreateInfo fci { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	if ( v.vkAllocateCommandBuffers( v.dev, &cbai, &P.cmd ) != VK_SUCCESS
		|| v.vkCreateFence( v.dev, &fci, nullptr, &P.fence ) != VK_SUCCESS ) {
		why = "vkAllocateCommandBuffers/vkCreateFence (pick) failed";
		return false;
	}
	P.made = true;
	return true;
}

bool pickEnsureTargets( int w, int h, std::string & why )
{
	PickState & P = vkPick();
	if ( P.fb && P.w == w && P.h == h )
		return true;
	Vk & v = vk();
	pickTargetsDrop();

	auto makeImg = [&]( VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags asp,
		VkImage & img, VkDeviceMemory & mem, VkImageView & iv ) -> bool {
		VkImageCreateInfo ici { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = fmt;
		ici.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = usage;
		ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		if ( v.vkCreateImage( v.dev, &ici, nullptr, &img ) != VK_SUCCESS )
			return false;
		VkMemoryRequirements mr {};
		v.vkGetImageMemoryRequirements( v.dev, img, &mr );
		const std::uint32_t mt = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
		if ( mt == UINT32_MAX )
			return false;
		VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &mem ) != VK_SUCCESS
			|| v.vkBindImageMemory( v.dev, img, mem, 0 ) != VK_SUCCESS )
			return false;
		VkImageViewCreateInfo vci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
		vci.image = img;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = fmt;
		vci.subresourceRange = { asp, 0, 1, 0, 1 };
		return v.vkCreateImageView( v.dev, &vci, nullptr, &iv ) == VK_SUCCESS;
	};

	if ( !makeImg( VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, P.idImg, P.idMem, P.idView )
		|| !makeImg( VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
			VK_IMAGE_ASPECT_DEPTH_BIT, P.depthImg, P.depthMem, P.depthView ) ) {
		pickTargetsDrop();
		why = "failed to create pick R32_UINT / D32_SFLOAT targets";
		return false;
	}
	const VkImageView atts[2] = { P.idView, P.depthView };
	VkFramebufferCreateInfo fbci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
	fbci.renderPass = P.pass;
	fbci.attachmentCount = 2;
	fbci.pAttachments = atts;
	fbci.width = std::uint32_t( w );
	fbci.height = std::uint32_t( h );
	fbci.layers = 1;
	if ( v.vkCreateFramebuffer( v.dev, &fbci, nullptr, &P.fb ) != VK_SUCCESS ) {
		pickTargetsDrop();
		why = "vkCreateFramebuffer (pick) failed";
		return false;
	}
	P.w = w;
	P.h = h;
	return true;
}

bool pickWorker( void * arg, std::string & wErr )
{
	auto * rawIdOut = static_cast<std::uint32_t *>( arg );
	PickState & P = vkPick();
	const int w = P.reqW, h = P.reqH;
	if ( !pickEnsurePipes( wErr ) || !pickEnsureTargets( w, h, wErr ) )
		return false;
	const VkDeviceSize vbNeed = VkDeviceSize( P.verts.size() ) * sizeof( float );
	if ( !pickEnsureHostBuf( P.vb, P.vbMem, P.vbPtr, P.vbCap, vbNeed, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, wErr ) )
		return false;
	std::memcpy( P.vbPtr, P.verts.data(), std::size_t( vbNeed ) );
	if ( !P.indices.empty() ) {
		const VkDeviceSize ibNeed = VkDeviceSize( P.indices.size() ) * sizeof( std::uint16_t );
		if ( !pickEnsureHostBuf( P.ib, P.ibMem, P.ibPtr, P.ibCap, ibNeed, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, wErr ) )
			return false;
		std::memcpy( P.ibPtr, P.indices.data(), std::size_t( ibNeed ) );
	}

	Vk & v = vk();
	v.vkResetCommandBuffer( P.cmd, 0 );
	VkCommandBufferBeginInfo cbi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( P.cmd, &cbi ) != VK_SUCCESS ) {
		wErr = "vkBeginCommandBuffer (pick) failed";
		return false;
	}
	VkClearValue clears[2] {};
	clears[0].color.uint32[0] = 0xFFFFFFFFu;
	clears[1].depthStencil = { 0.0f, 0 };
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = P.pass;
	rbi.framebuffer = P.fb;
	rbi.renderArea = { { P.px, P.pyVk }, { 1, 1 } };
	rbi.clearValueCount = 2;
	rbi.pClearValues = clears;
	v.vkCmdBeginRenderPass( P.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );

	const VkViewport vp { 0.0f, 0.0f, float( w ), float( h ), 0.0f, 1.0f };
	const VkRect2D sc { { P.px, P.pyVk }, { 1, 1 } };
	v.vkCmdSetViewport( P.cmd, 0, 1, &vp );
	v.vkCmdSetScissor( P.cmd, 0, 1, &sc );

	if ( P.ib )
		v.vkCmdBindIndexBuffer( P.cmd, P.ib, 0, VK_INDEX_TYPE_UINT16 );
	VkPipeline bound = VK_NULL_HANDLE;
	VkDeviceSize curVbOff = UINT64_MAX;
	for ( const PickDrawItem & it : P.items ) {
		VkPipeline want = it.points ? P.pipePt : P.pipeTri;
		if ( want != bound ) {
			v.vkCmdBindPipeline( P.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want );
			bound = want;
		}
		v.vkCmdPushConstants( P.cmd, P.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( ObjPickPc ), &it.pc );
		if ( it.indexed ) {
			if ( curVbOff != 0 ) {
				const VkDeviceSize z = 0;
				v.vkCmdBindVertexBuffers( P.cmd, 0, 1, &P.vb, &z );
				curVbOff = 0;
			}
			v.vkCmdDrawIndexed( P.cmd, it.indexCount, 1, it.firstIdx, std::int32_t( it.firstVert ), 0 );
		} else {
			const VkDeviceSize off = VkDeviceSize( it.firstVert ) * 12;
			if ( curVbOff != off ) {
				v.vkCmdBindVertexBuffers( P.cmd, 0, 1, &P.vb, &off );
				curVbOff = off;
			}
			v.vkCmdDraw( P.cmd, it.vertCount, 1, 0, 0 );
		}
	}

	v.vkCmdEndRenderPass( P.cmd );

	VkBufferImageCopy bic {};
	bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	bic.imageOffset = { P.px, P.pyVk, 0 };
	bic.imageExtent = { 1, 1, 1 };
	v.vkCmdCopyImageToBuffer( P.cmd, P.idImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, P.stage, 1, &bic );

	VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	v.vkCmdPipelineBarrier( P.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
		0, 1, &mb, 0, nullptr, 0, nullptr );

	if ( v.vkEndCommandBuffer( P.cmd ) != VK_SUCCESS ) {
		wErr = "vkEndCommandBuffer (pick) failed";
		return false;
	}
	v.vkResetFences( v.dev, 1, &P.fence );
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &P.cmd;
	if ( v.vkQueueSubmit( v.queue, 1, &si, P.fence ) != VK_SUCCESS ) {
		wErr = "vkQueueSubmit (pick) failed";
		return false;
	}
	if ( v.vkWaitForFences( v.dev, 1, &P.fence, VK_TRUE, 1000000000ull ) != VK_SUCCESS ) {
		wErr = "vkWaitForFences (pick) timed out";
		return false;
	}
	*rawIdOut = *P.stagePtr;
	// Wave 151B: never leave huge >32 MB transient host-coherent pick buffers pinned after a large pick
	constexpr VkDeviceSize kMaxRetainedPickBuf = 32ULL * 1024ULL * 1024ULL;
	if ( P.vb && P.vbCap > kMaxRetainedPickBuf ) {
		v.vkDestroyBuffer( v.dev, P.vb, nullptr );
		v.vkFreeMemory( v.dev, P.vbMem, nullptr );
		P.vb = VK_NULL_HANDLE;
		P.vbMem = VK_NULL_HANDLE;
		P.vbPtr = nullptr;
		P.vbCap = 0;
	}
	if ( P.ib && P.ibCap > kMaxRetainedPickBuf ) {
		v.vkDestroyBuffer( v.dev, P.ib, nullptr );
		v.vkFreeMemory( v.dev, P.ibMem, nullptr );
		P.ib = VK_NULL_HANDLE;
		P.ibMem = VK_NULL_HANDLE;
		P.ibPtr = nullptr;
		P.ibCap = 0;
	}
	return true;
}

}  // namespace

namespace WwVkPresent
{

bool pickBegin( int w, int h, int px, int py, std::string & why )
{
	PickState & P = vkPick();
	P.active = false;
	P.verts.clear();
	P.indices.clear();
	P.items.clear();
	if ( w < 1 || h < 1 ) {
		why = "pick viewport is empty";
		return false;
	}
	if ( px < 0 || px >= w || py < 0 || py >= h ) {
		why = "pick cursor outside viewport";
		return false;
	}
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	P.px = px;
	P.pyVk = h - 1 - py;
	P.reqW = w;
	P.reqH = h;
	P.active = true;
	return true;
}

void pickDraw( const PickMesh & m )
{
	PickState & P = vkPick();
	if ( !P.active || !m.verts || m.vertCount == 0 )
		return;
	if ( !m.points && m.idx && m.indexCount == 0 )
		return;
	PickDrawItem it {};
	std::memcpy( it.pc.mvp, m.mvp, sizeof( it.pc.mvp ) );
	it.pc.baseId = m.baseId;
	it.pc.triMode = m.triMode ? 1u : 0u;
	it.pc.pointSize = m.pointSize > 0.0f ? m.pointSize : 6.0f;
	it.firstVert = std::uint32_t( P.verts.size() / 3 );
	it.vertCount = std::uint32_t( m.vertCount );
	P.verts.insert( P.verts.end(), m.verts, m.verts + m.vertCount * 3 );
	it.points = m.points;
	if ( !m.points && m.idx && m.indexCount > 0 ) {
		it.indexed = true;
		it.firstIdx = std::uint32_t( P.indices.size() );
		it.indexCount = std::uint32_t( m.indexCount );
		P.indices.insert( P.indices.end(), m.idx, m.idx + m.indexCount );
	}
	P.items.push_back( it );
}

bool pickFinish( std::int32_t & outId, std::string & why )
{
	outId = -1;
	PickState & P = vkPick();
	if ( !P.active ) {
		why = "pickFinish without pickBegin";
		return false;
	}
	P.active = false;
	if ( P.items.empty() )
		return true;

	std::uint32_t rawId = 0xFFFFFFFFu;
	const bool ok = onWorker( pickWorker, &rawId, why );
	P.verts.clear();
	P.indices.clear();
	P.items.clear();
	if ( P.verts.capacity() > ( 1u << 20 ) )
		std::vector<float>().swap( P.verts );
	if ( P.indices.capacity() > ( 1u << 20 ) )
		std::vector<std::uint16_t>().swap( P.indices );
	if ( !ok )
		return false;
	outId = ( rawId == 0xFFFFFFFFu ) ? -1 : std::int32_t( rawId );
	return true;
}

void pickFree()
{
	Vk & v = vk();
	PickState & P = vkPick();
	pickTargetsDrop();
	if ( v.dev ) {
		if ( P.fence ) v.vkDestroyFence( v.dev, P.fence, nullptr );
		if ( P.cmd && v.pool ) v.vkFreeCommandBuffers( v.dev, v.pool, 1, &P.cmd );
		if ( P.pipeTri ) v.vkDestroyPipeline( v.dev, P.pipeTri, nullptr );
		if ( P.pipePt ) v.vkDestroyPipeline( v.dev, P.pipePt, nullptr );
		if ( P.pass ) v.vkDestroyRenderPass( v.dev, P.pass, nullptr );
		if ( P.vsTri ) v.vkDestroyShaderModule( v.dev, P.vsTri, nullptr );
		if ( P.psTri ) v.vkDestroyShaderModule( v.dev, P.psTri, nullptr );
		if ( P.vsPt ) v.vkDestroyShaderModule( v.dev, P.vsPt, nullptr );
		if ( P.psPt ) v.vkDestroyShaderModule( v.dev, P.psPt, nullptr );
		if ( P.layout ) v.vkDestroyPipelineLayout( v.dev, P.layout, nullptr );
		if ( P.vb ) v.vkDestroyBuffer( v.dev, P.vb, nullptr );
		if ( P.vbMem ) v.vkFreeMemory( v.dev, P.vbMem, nullptr );
		if ( P.ib ) v.vkDestroyBuffer( v.dev, P.ib, nullptr );
		if ( P.ibMem ) v.vkFreeMemory( v.dev, P.ibMem, nullptr );
		if ( P.stage ) v.vkDestroyBuffer( v.dev, P.stage, nullptr );
		if ( P.stageMem ) v.vkFreeMemory( v.dev, P.stageMem, nullptr );
	}
	P = PickState {};
}

}  // namespace WwVkPresent
