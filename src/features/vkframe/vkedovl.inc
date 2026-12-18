/* Wave 150B: Pure-Vulkan 3D editor overlay batch renderer (lines, points, translucent triangles).
 * Included at the bottom of vkpresent.cpp (pure C++ + Vulkan, no Qt headers or macros). */
#include "features/vkframe/vkedovl.h"
#include "features/vkframe/edovl_vs.spv.h"
#include "features/vkframe/edovl_ps.spv.h"

namespace
{

struct EdOvlPc
{
	float mvp[16] = {};
	float pointSize = 4.0f;
	float pad[3] = {};
};
static_assert( sizeof( EdOvlPc ) == 80, "EdOvlPc matches edovl_vs 80-byte push constant block" );

struct EdOvlSpan
{
	int kind = 0;
	std::uint32_t firstVert = 0;
	std::uint32_t vertCount = 0;
	float pointSize = 4.0f;
	bool depthBias = false;
	float outlinePx = 0.0f;
};

struct EdOvlState
{
	bool made = false;
	bool broken = false;
	std::string brokenWhy;

	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule vs = VK_NULL_HANDLE;
	VkShaderModule ps = VK_NULL_HANDLE;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipeline pipe[WwVkPresent::EdOvlKinds] = {};
	VkPipeline pipeTrisBias = VK_NULL_HANDLE;
	VkPipeline pipeOutlineMask = VK_NULL_HANDLE;
	VkPipeline pipeOutlineDraw = VK_NULL_HANDLE;
	VkPipeline pipeOutlineClear = VK_NULL_HANDLE;
	int pipeSamples = 0;

	VkImageView vColor[kViewSlots] = {};
	VkImageView vDs[kViewSlots] = {};
	VkFramebuffer fb[kViewSlots] = {};
	std::uint64_t fbGen = 0;

	static constexpr int kEdOvlRing = 2;

	VkBuffer vb[kEdOvlRing] = {};
	VkDeviceMemory vbMem[kEdOvlRing] = {};
	std::uint8_t * vbPtr[kEdOvlRing] = {};
	VkDeviceSize vbCap[kEdOvlRing] = {};

	VkCommandBuffer cmd[kEdOvlRing] = {};
	VkFence fence[kEdOvlRing] = {};
	bool pending[kEdOvlRing] = {};
	int ring = 0;
	int curSlot = 0;

	VkSemaphore glDone = VK_NULL_HANDLE;
	VkSemaphore vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0;
	GLuint vkDoneGl = 0;
	void * semCtx = nullptr;

	EdOvlPc pc;
	float curPointSize = 4.0f;
	bool curXray = false;
	bool curDepthBias = false;
	std::vector<WwVkPresent::EdOvlVert> verts;
	std::vector<EdOvlSpan> spans;

	// Per-flush job snapshot written by caller before onWorker(), read by edOvlWorker()
	int slotIdx = -1;
	int w = 0;
	int h = 0;
	std::vector<EdOvlSpan> jobSpans;
	bool waitGlSem = false;
};

EdOvlState & edOvl()
{
	static EdOvlState s;
	return s;
}

void edOvlFbsDrop()
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	for ( int k = 0; k < kViewSlots; k++ ) {
		if ( E.fb[k] ) {
			if ( v.dev )
				v.vkDestroyFramebuffer( v.dev, E.fb[k], nullptr );
			E.fb[k] = VK_NULL_HANDLE;
		}
		if ( E.vColor[k] ) {
			if ( v.dev )
				v.vkDestroyImageView( v.dev, E.vColor[k], nullptr );
			E.vColor[k] = VK_NULL_HANDLE;
		}
		if ( E.vDs[k] ) {
			if ( v.dev )
				v.vkDestroyImageView( v.dev, E.vDs[k], nullptr );
			E.vDs[k] = VK_NULL_HANDLE;
		}
	}
	E.fbGen = 0;
}

void edOvlPipesDrop()
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	edOvlFbsDrop();
	for ( int k = 0; k < WwVkPresent::EdOvlKinds; k++ ) {
		if ( E.pipe[k] ) {
			if ( v.dev )
				v.vkDestroyPipeline( v.dev, E.pipe[k], nullptr );
			E.pipe[k] = VK_NULL_HANDLE;
		}
	}
	for ( VkPipeline * p : { &E.pipeTrisBias, &E.pipeOutlineMask, &E.pipeOutlineDraw, &E.pipeOutlineClear } ) {
		if ( *p ) {
			if ( v.dev )
				v.vkDestroyPipeline( v.dev, *p, nullptr );
			*p = VK_NULL_HANDLE;
		}
	}
	if ( E.pass ) {
		if ( v.dev )
			v.vkDestroyRenderPass( v.dev, E.pass, nullptr );
		E.pass = VK_NULL_HANDLE;
	}
	E.pipeSamples = 0;
}

void edOvlSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	EdOvlState & E = edOvl();
	if ( glAlive && g.ok && g.deleteSemaphores ) {
		for ( GLuint * s : { &E.glDoneGl, &E.vkDoneGl } ) {
			if ( *s )
				g.deleteSemaphores( 1, s );
		}
	}
	for ( VkSemaphore * s : { &E.glDone, &E.vkDone } ) {
		if ( *s ) {
			if ( v.dev )
				v.vkDestroySemaphore( v.dev, *s, nullptr );
			*s = VK_NULL_HANDLE;
		}
	}
	E.glDoneGl = 0;
	E.vkDoneGl = 0;
	E.semCtx = nullptr;
}

bool edOvlSems( std::string & why )
{
	Gl & g = gl();
	EdOvlState & E = edOvl();
	if ( E.glDone && E.vkDone && E.semCtx == g.ctx )
		return true;
	edOvlSemsDrop( false );
	if ( !exportSem( E.glDone, E.glDoneGl, why ) || !exportSem( E.vkDone, E.vkDoneGl, why ) ) {
		edOvlSemsDrop( true );
		return false;
	}
	E.semCtx = g.ctx;
	return true;
}

bool edOvlStatic( std::string & why )
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	if ( E.made )
		return true;
	if ( !v.vkCmdBindVertexBuffers || !v.vkCmdPushConstants || !v.vkCreateGraphicsPipelines ) {
		why = "present device lacks required graphics commands for 3D overlays";
		return false;
	}

	VkPushConstantRange pcr {};
	pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	pcr.offset = 0;
	pcr.size = std::uint32_t( sizeof( EdOvlPc ) );

	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if ( v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &E.layout ) != VK_SUCCESS ) {
		why = "vkCreatePipelineLayout (edovl) failed";
		return false;
	}

	if ( !fxModule( vkframe_edovl_vs_spv, sizeof( vkframe_edovl_vs_spv ), E.vs )
		|| !fxModule( vkframe_edovl_ps_spv, sizeof( vkframe_edovl_ps_spv ), E.ps ) )
	{
		why = "edovl shader module creation failed";
		return false;
	}

	VkFenceCreateInfo fci { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = EdOvlState::kEdOvlRing;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, E.cmd ) != VK_SUCCESS ) {
		why = "edovl command buffer allocation failed";
		return false;
	}
	for ( int i = 0; i < EdOvlState::kEdOvlRing; i++ ) {
		E.pending[i] = false;
		if ( v.vkCreateFence( v.dev, &fci, nullptr, &E.fence[i] ) != VK_SUCCESS ) {
			why = "edovl fence allocation failed";
			return false;
		}
	}

	E.made = true;
	return true;
}

bool edOvlVertices( int rslot, VkDeviceSize need, std::string & why )
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	if ( E.vb[rslot] && E.vbCap[rslot] >= need )
		return true;
	if ( E.vb[rslot] ) {
		v.vkDestroyBuffer( v.dev, E.vb[rslot], nullptr );
		E.vb[rslot] = VK_NULL_HANDLE;
	}
	if ( E.vbMem[rslot] ) {
		v.vkFreeMemory( v.dev, E.vbMem[rslot], nullptr );
		E.vbMem[rslot] = VK_NULL_HANDLE;
	}
	E.vbPtr[rslot] = nullptr;
	E.vbCap[rslot] = 0;

	const VkDeviceSize cap = std::max<VkDeviceSize>( need + need / 2, 64u * 1024u );
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = cap;
	bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	bool ok = ( v.vkCreateBuffer( v.dev, &bci, nullptr, &E.vb[rslot] ) == VK_SUCCESS );
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, E.vb[rslot], &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		ok = ai.memoryTypeIndex != UINT32_MAX
			&& v.vkAllocateMemory( v.dev, &ai, nullptr, &E.vbMem[rslot] ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, E.vb[rslot], E.vbMem[rslot], 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, E.vbMem[rslot], 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS;
		E.vbPtr[rslot] = static_cast<std::uint8_t *>( p );
	}
	if ( !ok || !E.vbPtr[rslot] ) {
		if ( E.vb[rslot] ) {
			v.vkDestroyBuffer( v.dev, E.vb[rslot], nullptr );
			E.vb[rslot] = VK_NULL_HANDLE;
		}
		if ( E.vbMem[rslot] ) {
			v.vkFreeMemory( v.dev, E.vbMem[rslot], nullptr );
			E.vbMem[rslot] = VK_NULL_HANDLE;
		}
		E.vbPtr[rslot] = nullptr;
		why = "edovl vertex buffer (" + std::to_string( need ) + " bytes) allocation failed";
		return false;
	}
	E.vbCap[rslot] = cap;
	return true;
}

bool edOvlPipes( int samples, std::string & why )
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	if ( E.pass && E.pipeSamples == samples )
		return true;
	edOvlPipesDrop();

	const VkSampleCountFlagBits sc = VkSampleCountFlagBits( samples );
	VkAttachmentDescription at[2] = {};
	at[0].format = VK_FORMAT_R8G8B8A8_UNORM;
	at[1].format = activeDsFormat();
	for ( VkAttachmentDescription & a : at ) {
		a.samples = sc;
		a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
	}
	const VkAttachmentReference cr { 0, VK_IMAGE_LAYOUT_GENERAL };
	const VkAttachmentReference dr { 1, VK_IMAGE_LAYOUT_GENERAL };
	VkSubpassDescription sp {};
	sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sp.colorAttachmentCount = 1;
	sp.pColorAttachments = &cr;
	sp.pDepthStencilAttachment = &dr;

	VkSubpassDependency dep {};
	dep.srcSubpass = VK_SUBPASS_EXTERNAL;
	dep.dstSubpass = 0;
	dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
	dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
	dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
		| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

	VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
	rci.attachmentCount = 2;
	rci.pAttachments = at;
	rci.subpassCount = 1;
	rci.pSubpasses = &sp;
	rci.dependencyCount = 1;
	rci.pDependencies = &dep;
	if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &E.pass ) != VK_SUCCESS ) {
		why = "vkCreateRenderPass (edovl) failed";
		return false;
	}

	VkPipelineShaderStageCreateInfo stages[2] = {
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }
	};
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = E.vs;
	stages[0].pName = "main";
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = E.ps;
	stages[1].pName = "main";

	const VkVertexInputBindingDescription vbd { 0, std::uint32_t( sizeof( WwVkPresent::EdOvlVert ) ), VK_VERTEX_INPUT_RATE_VERTEX };
	const VkVertexInputAttributeDescription vad[2] = {
		{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
		{ 1, 0, VK_FORMAT_R32_UINT, 12 }
	};
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &vbd;
	vi.vertexAttributeDescriptionCount = 2;
	vi.pVertexAttributeDescriptions = vad;

	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.viewportCount = 1;
	vps.scissorCount = 1;

	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = sc;

	VkPipelineColorBlendAttachmentState cb {};
	cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
		| VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	cb.blendEnable = VK_TRUE;
	cb.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	cb.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	cb.colorBlendOp = VK_BLEND_OP_ADD;
	cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	cb.alphaBlendOp = VK_BLEND_OP_ADD;

	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cbs.attachmentCount = 1;
	cbs.pAttachments = &cb;

	const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = 2;
	dy.pDynamicStates = dyn;

	const VkPrimitiveTopology topo[WwVkPresent::EdOvlKinds] = {
		VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
		VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
		VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
		VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
		VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
	};
	const VkCompareOp depthOp[WwVkPresent::EdOvlKinds] = {
		VK_COMPARE_OP_GREATER_OR_EQUAL,
		VK_COMPARE_OP_ALWAYS,
		VK_COMPARE_OP_GREATER_OR_EQUAL,
		VK_COMPARE_OP_ALWAYS,
		VK_COMPARE_OP_GREATER_OR_EQUAL
	};

	VkPipelineInputAssemblyStateCreateInfo ia[WwVkPresent::EdOvlKinds] = {};
	VkPipelineDepthStencilStateCreateInfo ds[WwVkPresent::EdOvlKinds] = {};
	VkGraphicsPipelineCreateInfo gp[WwVkPresent::EdOvlKinds] = {};

	for ( int k = 0; k < WwVkPresent::EdOvlKinds; k++ ) {
		ia[k].sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		ia[k].topology = topo[k];

		ds[k].sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		ds[k].depthTestEnable = VK_TRUE;
		ds[k].depthWriteEnable = VK_FALSE;
		ds[k].depthCompareOp = depthOp[k];

		gp[k].sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		gp[k].stageCount = 2;
		gp[k].pStages = stages;
		gp[k].pVertexInputState = &vi;
		gp[k].pInputAssemblyState = &ia[k];
		gp[k].pViewportState = &vps;
		gp[k].pRasterizationState = &rs;
		gp[k].pMultisampleState = &ms;
		gp[k].pDepthStencilState = &ds[k];
		gp[k].pColorBlendState = &cbs;
		gp[k].pDynamicState = &dy;
		gp[k].layout = E.layout;
		gp[k].renderPass = E.pass;
	}

	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, WwVkPresent::EdOvlKinds, gp, nullptr, E.pipe ) != VK_SUCCESS ) {
		edOvlPipesDrop();
		why = "vkCreateGraphicsPipelines (edovl, " + std::to_string( samples ) + " samples) failed";
		return false;
	}
	VkPipelineRasterizationStateCreateInfo rsBias = rs;
	rsBias.depthBiasEnable = VK_TRUE;
	rsBias.depthBiasConstantFactor = 1.5f;
	rsBias.depthBiasSlopeFactor = 1.5f;
	VkGraphicsPipelineCreateInfo gpBias = gp[WwVkPresent::EdOvlTrisAlpha];
	gpBias.pRasterizationState = &rsBias;
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gpBias, nullptr, &E.pipeTrisBias ) != VK_SUCCESS ) {
		edOvlPipesDrop();
		why = "vkCreateGraphicsPipelines (edovl bias, " + std::to_string( samples ) + " samples) failed";
		return false;
	}

	// Wave 277u: GPU stencil silhouette outline pipelines (bit 0x80, zero wireframe, 8-tap screen-space dilation)
	VkPipelineColorBlendAttachmentState cbNoColor = cb;
	cbNoColor.colorWriteMask = 0;
	cbNoColor.blendEnable = VK_FALSE;
	VkPipelineColorBlendStateCreateInfo cbsNoColor = cbs;
	cbsNoColor.pAttachments = &cbNoColor;

	VkStencilOpState stMask {};
	stMask.failOp = VK_STENCIL_OP_REPLACE;
	stMask.passOp = VK_STENCIL_OP_REPLACE;
	stMask.depthFailOp = VK_STENCIL_OP_REPLACE;
	stMask.compareOp = VK_COMPARE_OP_ALWAYS;
	stMask.compareMask = 0x80u;
	stMask.writeMask = 0x80u;
	stMask.reference = 0x80u;

	VkPipelineDepthStencilStateCreateInfo dsMask { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	dsMask.depthTestEnable = VK_FALSE;
	dsMask.depthWriteEnable = VK_FALSE;
	dsMask.stencilTestEnable = VK_TRUE;
	dsMask.front = stMask;
	dsMask.back = stMask;

	VkStencilOpState stDraw {};
	stDraw.failOp = VK_STENCIL_OP_KEEP;
	stDraw.passOp = VK_STENCIL_OP_KEEP;
	stDraw.depthFailOp = VK_STENCIL_OP_KEEP;
	stDraw.compareOp = VK_COMPARE_OP_NOT_EQUAL;
	stDraw.compareMask = 0x80u;
	stDraw.writeMask = 0x00u;
	stDraw.reference = 0x80u;

	VkPipelineDepthStencilStateCreateInfo dsDraw = dsMask;
	dsDraw.front = stDraw;
	dsDraw.back = stDraw;

	VkStencilOpState stClear = stMask;
	stClear.failOp = VK_STENCIL_OP_ZERO;
	stClear.passOp = VK_STENCIL_OP_ZERO;
	stClear.depthFailOp = VK_STENCIL_OP_ZERO;
	stClear.reference = 0x00u;

	VkPipelineDepthStencilStateCreateInfo dsClear = dsMask;
	dsClear.front = stClear;
	dsClear.back = stClear;

	VkGraphicsPipelineCreateInfo gpOvl[3] = {
		gp[WwVkPresent::EdOvlTrisAlpha],
		gp[WwVkPresent::EdOvlTrisAlpha],
		gp[WwVkPresent::EdOvlTrisAlpha]
	};
	gpOvl[0].pDepthStencilState = &dsMask;
	gpOvl[0].pColorBlendState = &cbsNoColor;
	gpOvl[1].pDepthStencilState = &dsDraw;
	gpOvl[2].pDepthStencilState = &dsClear;
	gpOvl[2].pColorBlendState = &cbsNoColor;
	VkPipeline outPipes[3] = {};
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 3, gpOvl, nullptr, outPipes ) != VK_SUCCESS ) {
		edOvlPipesDrop();
		why = "vkCreateGraphicsPipelines (edovl outline, " + std::to_string( samples ) + " samples) failed";
		return false;
	}
	E.pipeOutlineMask = outPipes[0];
	E.pipeOutlineDraw = outPipes[1];
	E.pipeOutlineClear = outPipes[2];
	E.pipeSamples = samples;
	toneCacheSave();
	return true;
}

bool edOvlFbs( std::string & why )
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	View & V = view();
	if ( E.fb[0] && E.fbGen == V.gen )
		return true;
	edOvlFbsDrop();
	for ( int k = 0; k < kViewSlots; k++ ) {
		E.vColor[k] = imageView( V.slot[k].color, VK_IMAGE_VIEW_TYPE_2D,
			VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
		E.vDs[k] = imageView( V.slot[k].ds, VK_IMAGE_VIEW_TYPE_2D,
			V.native ? v.nativeDsFmt : VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT );
		const VkImageView att[2] = { E.vColor[k], E.vDs[k] };
		VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
		fci.renderPass = E.pass;
		fci.attachmentCount = 2;
		fci.pAttachments = att;
		fci.width = std::uint32_t( V.w );
		fci.height = std::uint32_t( V.h );
		fci.layers = 1;
		if ( !att[0] || !att[1] || v.vkCreateFramebuffer( v.dev, &fci, nullptr, &E.fb[k] ) != VK_SUCCESS ) {
			edOvlFbsDrop();
			why = "vkCreateFramebuffer (edovl) over view slot failed";
			return false;
		}
	}
	E.fbGen = V.gen;
	return true;
}

bool edOvlWorker( void *, std::string & why )
{
	Vk & v = vk();
	EdOvlState & E = edOvl();
	const int rslot = E.curSlot;
	VkCommandBuffer cmd = E.cmd[rslot];
	VkFence fence = E.fence[rslot];
	VkBuffer vb = E.vb[rslot];
	if ( E.slotIdx < 0 || E.slotIdx >= kViewSlots || !E.fb[E.slotIdx] || !cmd || !vb ) {
		why = "edovl worker state not ready";
		return false;
	}
	if ( v.vkResetFences( v.dev, 1, &fence ) != VK_SUCCESS ) {
		why = "vkResetFences (edovl) failed";
		return false;
	}
	v.vkResetCommandBuffer( cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( cmd, &bi ) != VK_SUCCESS ) {
		why = "vkBeginCommandBuffer (edovl) failed";
		return false;
	}

	VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
		| VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	mb.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
		| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
		0, 1, &mb, 0, nullptr, 0, nullptr );

	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = E.pass;
	rbi.framebuffer = E.fb[E.slotIdx];
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( E.w ), std::uint32_t( E.h ) } };
	v.vkCmdBeginRenderPass( cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );

	const VkViewport vpt { 0.0f, 0.0f, float( E.w ), float( E.h ), 0.0f, 1.0f };
	const VkRect2D sc { { 0, 0 }, { std::uint32_t( E.w ), std::uint32_t( E.h ) } };
	v.vkCmdSetViewport( cmd, 0, 1, &vpt );
	v.vkCmdSetScissor( cmd, 0, 1, &sc );
	EdOvlPc curPc = E.pc;
	v.vkCmdPushConstants( cmd, E.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, std::uint32_t( sizeof( EdOvlPc ) ), &curPc );
	const VkDeviceSize vbOff = 0;
	v.vkCmdBindVertexBuffers( cmd, 0, 1, &vb, &vbOff );

	int boundKind = -1;
	bool boundBias = false;
	for ( const EdOvlSpan & sp : E.jobSpans ) {
		if ( sp.vertCount == 0 )
			continue;
		if ( sp.outlinePx > 0.0f ) {
			// Pass 1: mark interior in stencil bit 0x80 (color mask = 0)
			v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, E.pipeOutlineMask );
			v.vkCmdPushConstants( cmd, E.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, std::uint32_t( sizeof( EdOvlPc ) ), &curPc );
			v.vkCmdDraw( cmd, sp.vertCount, 1, sp.firstVert, 0 );

			// Pass 2: 8-tap screen-space dilated silhouette clipped to stencil bit 0x80 == 0
			v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, E.pipeOutlineDraw );
			const float ndcX = ( E.w > 0 ) ? ( sp.outlinePx * 2.0f / float( E.w ) ) : 0.0f;
			const float ndcY = ( E.h > 0 ) ? ( sp.outlinePx * 2.0f / float( E.h ) ) : 0.0f;
			static constexpr float kDir[8][2] = {
				{  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
				{  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
				{  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
			};
			for ( int tap = 0; tap < 8; tap++ ) {
				EdOvlPc tapPc = curPc;
				const float dx = kDir[tap][0] * ndcX;
				const float dy = kDir[tap][1] * ndcY;
				for ( int col = 0; col < 4; col++ ) {
					const float wRow = curPc.mvp[col * 4 + 3];
					tapPc.mvp[col * 4 + 0] += dx * wRow;
					tapPc.mvp[col * 4 + 1] += dy * wRow;
				}
				v.vkCmdPushConstants( cmd, E.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
					0, std::uint32_t( sizeof( EdOvlPc ) ), &tapPc );
				v.vkCmdDraw( cmd, sp.vertCount, 1, sp.firstVert, 0 );
			}

			// Pass 3: restore unshifted MVP and clear stencil bit 0x80
			v.vkCmdPushConstants( cmd, E.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, std::uint32_t( sizeof( EdOvlPc ) ), &curPc );
			v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, E.pipeOutlineClear );
			v.vkCmdDraw( cmd, sp.vertCount, 1, sp.firstVert, 0 );
			boundKind = -1;
			boundBias = false;
			continue;
		}
		const bool wantBias = ( sp.kind == WwVkPresent::EdOvlTrisAlpha ) && sp.depthBias;
		if ( sp.kind != boundKind || wantBias != boundBias ) {
			VkPipeline pl = wantBias ? E.pipeTrisBias : E.pipe[sp.kind];
			v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl );
			boundKind = sp.kind;
			boundBias = wantBias;
		}
		if ( ( sp.kind == WwVkPresent::EdOvlPointsDepth || sp.kind == WwVkPresent::EdOvlPointsXray )
			&& sp.pointSize != curPc.pointSize )
		{
			curPc.pointSize = sp.pointSize;
			v.vkCmdPushConstants( cmd, E.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, std::uint32_t( sizeof( EdOvlPc ) ), &curPc );
		}
		v.vkCmdDraw( cmd, sp.vertCount, 1, sp.firstVert, 0 );
	}

	v.vkCmdEndRenderPass( cmd );
	if ( v.vkEndCommandBuffer( cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (edovl) failed";
		return false;
	}

	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	if ( E.waitGlSem ) {
		si.waitSemaphoreCount = 1;
		si.pWaitSemaphores = &E.glDone;
		si.pWaitDstStageMask = &waitStage;
		si.signalSemaphoreCount = 1;
		si.pSignalSemaphores = &E.vkDone;
	}
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (edovl) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

}  // namespace

namespace WwVkPresent
{

void edOvlBegin( const float mvp[16], float pointSize )
{
	EdOvlState & E = edOvl();
	if ( mvp )
		std::memcpy( E.pc.mvp, mvp, sizeof( E.pc.mvp ) );
	else
		std::memset( E.pc.mvp, 0, sizeof( E.pc.mvp ) );
	const float pt = pointSize > 0.0f ? pointSize : 1.0f;
	E.pc.pointSize = pt;
	E.pc.pad[0] = E.pc.pad[1] = E.pc.pad[2] = 0.0f;
	E.curPointSize = pt;
	E.curXray = false;
	E.curDepthBias = false;
	E.verts.clear();
	E.spans.clear();
}

void edOvlSetPointSize( float pointSize )
{
	edOvl().curPointSize = pointSize > 0.0f ? pointSize : 1.0f;
}

void edOvlSetXray( bool xray )
{
	edOvl().curXray = xray;
}

bool edOvlGetXray()
{
	return edOvl().curXray;
}

void edOvlSetDepthBias( bool bias )
{
	edOvl().curDepthBias = bias;
}

void edOvlPush( EdOvlKind kind, const EdOvlVert * verts, std::size_t count )
{
	const int k = int( kind );
	if ( k < 0 || k >= EdOvlKinds || !verts || count == 0 )
		return;
	EdOvlState & E = edOvl();
	const std::uint32_t first = std::uint32_t( E.verts.size() );
	const std::uint32_t cnt = std::uint32_t( count );
	E.verts.insert( E.verts.end(), verts, verts + count );
	const bool isPt = ( k == EdOvlPointsDepth || k == EdOvlPointsXray );
	const bool isBias = ( k == EdOvlTrisAlpha ) && E.curDepthBias;
	const float pt = isPt ? E.curPointSize : E.pc.pointSize;
	if ( !E.spans.empty() && E.spans.back().kind == k
		&& ( !isPt || E.spans.back().pointSize == pt )
		&& E.spans.back().depthBias == isBias
		&& E.spans.back().firstVert + E.spans.back().vertCount == first )
	{
		E.spans.back().vertCount += cnt;
	} else {
		E.spans.push_back( EdOvlSpan{ k, first, cnt, pt, isBias } );
	}
}

void edOvlPushOutline( const EdOvlVert * verts, std::size_t count, float widthPx )
{
	if ( !verts || count == 0 || widthPx <= 0.0f )
		return;
	EdOvlState & E = edOvl();
	const std::uint32_t first = std::uint32_t( E.verts.size() );
	const std::uint32_t cnt = std::uint32_t( count );
	E.verts.insert( E.verts.end(), verts, verts + count );
	E.spans.push_back( EdOvlSpan { EdOvlTrisAlpha, first, cnt, E.pc.pointSize, false, widthPx } );
}

bool edOvlFlush( std::string & why )
{
	EdOvlState & E = edOvl();
	const std::size_t totalVerts = E.verts.size();
	if ( totalVerts == 0 || E.spans.empty() ) {
		E.verts.clear();
		E.spans.clear();
		return true;
	}

	auto clearQueues = [&]() {
		E.verts.clear();
		E.spans.clear();
	};
	if ( E.broken ) {
		clearQueues();
		why = E.brokenWhy;
		return false;
	}

	Vk & v = vk();
	View & V = view();
	Gl & g = gl();
	if ( !v.ok || !v.dev ) {
		clearQueues();
		why = "present Vulkan device is not ready";
		return false;
	}
	if ( V.cur < 0 || V.cur >= kViewSlots || V.w < 1 || V.h < 1 || V.samples < 1 ) {
		clearQueues();
		why = "no active Vulkan view slot for 3D overlays";
		return false;
	}
	const ViewSlot & vs = V.slot[V.cur];
	if ( !vs.color || !vs.ds ) {
		clearQueues();
		why = "active Vulkan view slot has no color/depth images";
		return false;
	}

	const int rslot = E.ring;
	E.ring = ( E.ring + 1 ) % EdOvlState::kEdOvlRing;
	E.curSlot = rslot;

	if ( std::string fw; !fenceDone( E.fence[rslot], E.pending[rslot], "edovl", fw ) ) {
		clearQueues();
		why = fw;
		return false;
	}
	E.pending[rslot] = false;

	auto breakOff = [&]( const std::string & w ) {
		E.broken = true;
		E.brokenWhy = "3D editor overlays on Vulkan broke: " + w;
		clearQueues();
		why = E.brokenWhy;
		return false;
	};

	std::string w;
	if ( !E.made || E.pipeSamples != V.samples || E.fbGen != V.gen ) {
		for ( int i = 0; i < EdOvlState::kEdOvlRing; i++ ) {
			if ( E.pending[i] && E.fence[i] ) {
				v.vkWaitForFences( v.dev, 1, &E.fence[i], VK_TRUE, 2000000000ull );
				E.pending[i] = false;
			}
		}
		drain();
		if ( !edOvlStatic( w ) || !edOvlPipes( V.samples, w ) || !edOvlFbs( w ) )
			return breakOff( w );
	}

	const VkDeviceSize needBytes = VkDeviceSize( totalVerts ) * VkDeviceSize( sizeof( EdOvlVert ) );
	if ( !edOvlVertices( rslot, needBytes, w ) )
		return breakOff( w );

	std::memcpy( E.vbPtr[rslot], E.verts.data(), std::size_t( needBytes ) );
	E.jobSpans.swap( E.spans );
	E.verts.clear();
	E.spans.clear();

	E.slotIdx = V.cur;
	E.w = V.w;
	E.h = V.h;

	const bool glCurrent = g.ok && g.ctx != nullptr
		&& g.ctx == reinterpret_cast<void *>( wglGetCurrentContext() )
		&& vs.colorTex != 0 && vs.dsTex != 0;
	E.waitGlSem = false;
	GLuint tex[2] = { vs.colorTex, vs.dsTex };
	const GLenum lay[2] = { kLayoutGeneral, kLayoutGeneral };
	if ( glCurrent ) {
		if ( !edOvlSems( w ) )
			return breakOff( w );
		g.signalSemaphore( E.glDoneGl, 0, nullptr, 2, tex, lay );
		g.flush();
		E.waitGlSem = true;
	}

	if ( !onWorker( edOvlWorker, nullptr, w ) )
		return breakOff( w );

	if ( E.waitGlSem )
		g.waitSemaphore( E.vkDoneGl, 0, nullptr, 2, tex, lay );
	// Async 2-slot ring: same v.queue + render-pass external dependency guarantees ordering before presentNative / readViewFrame
	E.pending[rslot] = true;
	return true;
}

void edOvlFree()
{
	Vk & v = vk();
	Gl & g = gl();
	EdOvlState & E = edOvl();

	if ( v.ok && v.dev ) {
		for ( int i = 0; i < EdOvlState::kEdOvlRing; i++ ) {
			if ( E.fence[i] && E.pending[i] ) {
				v.vkWaitForFences( v.dev, 1, &E.fence[i], VK_TRUE, 1000000000ull );
				E.pending[i] = false;
			}
		}
	}
	edOvlPipesDrop();
	const bool glAlive = g.ok && g.ctx != nullptr
		&& g.ctx == reinterpret_cast<void *>( wglGetCurrentContext() );
	edOvlSemsDrop( glAlive );

	if ( v.dev ) {
		for ( int i = 0; i < EdOvlState::kEdOvlRing; i++ ) {
			if ( E.vb[i] )
				v.vkDestroyBuffer( v.dev, E.vb[i], nullptr );
			if ( E.vbMem[i] )
				v.vkFreeMemory( v.dev, E.vbMem[i], nullptr );
			if ( E.cmd[i] && v.pool )
				v.vkFreeCommandBuffers( v.dev, v.pool, 1, &E.cmd[i] );
			if ( E.fence[i] )
				v.vkDestroyFence( v.dev, E.fence[i], nullptr );
		}
		if ( E.vs )
			v.vkDestroyShaderModule( v.dev, E.vs, nullptr );
		if ( E.ps )
			v.vkDestroyShaderModule( v.dev, E.ps, nullptr );
		if ( E.layout )
			v.vkDestroyPipelineLayout( v.dev, E.layout, nullptr );
	}
	for ( int i = 0; i < EdOvlState::kEdOvlRing; i++ ) {
		E.vb[i] = VK_NULL_HANDLE;
		E.vbMem[i] = VK_NULL_HANDLE;
		E.vbPtr[i] = nullptr;
		E.vbCap[i] = 0;
		E.cmd[i] = VK_NULL_HANDLE;
		E.fence[i] = VK_NULL_HANDLE;
		E.pending[i] = false;
	}
	E.ring = 0;
	E.curSlot = 0;
	E.vs = VK_NULL_HANDLE;
	E.ps = VK_NULL_HANDLE;
	E.layout = VK_NULL_HANDLE;
	E.made = false;
	E.broken = false;
	E.brokenWhy.clear();
	E.verts.clear();
	E.spans.clear();
	E.jobSpans.clear();
}

}  // namespace WwVkPresent
