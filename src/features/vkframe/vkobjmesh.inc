/* Wave 150C: Pure-Vulkan 1.2 Direct Asset & Scene Renderer (zero OpenGL, zero Win32 interop).
 * Included at the bottom of vkpresent.cpp (pure C++ + Vulkan, no Qt headers or macros). */
#include "features/vkframe/vkobjmesh.h"

#include <array>
#include <mutex>
#include <unordered_map>

namespace
{

struct DirectVert
{
	float pos[3];
	float col[4];
	float norm[3];
	float tan[3];
	float bitan[3];
	float bw[4];
	float bi[4];
	float uv0[2];
	float uv1[2];
};
static_assert( sizeof( DirectVert ) == 112, "DirectVert packed layout" );

struct DirectMeshGpu
{
	VkBuffer vb = VK_NULL_HANDLE;
	VkDeviceMemory vbMem = VK_NULL_HANDLE;
	VkBuffer ib = VK_NULL_HANDLE;
	VkDeviceMemory ibMem = VK_NULL_HANDLE;
	std::uint32_t vertCount = 0;
	std::uint32_t indexCount = 0;
	bool idx32 = false;
};

struct DirectTexGpu
{
	VkImage img = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkFormat fmt = VK_FORMAT_UNDEFINED;
	int w = 0, h = 0, levels = 1;
	bool isCube = false;
};

struct DirectPipeKey
{
	int twin = 0;
	bool rt = false;
	int targetMode = 0;  // 0=ViewSlot(RGBA8), 1=ToneHdr(RGBA16F), 2=Gbuf(RGBA32F)
	int samples = 1;
	bool twoSided = false;
	bool depthTest = true;
	bool depthWrite = true;
	std::uint32_t depthFunc = 3;
	bool depthBias = false;
	bool stencilTest = false;
	std::uint32_t stencilRef = 0;
	std::uint32_t stencilWriteMask = 0;
	std::uint32_t stencilCompareMask = 0xFFu;
	std::uint32_t stencilCompareOp = 7u;
	std::uint32_t stencilPassOp = 2u;
	bool blendOn = false;
	std::uint32_t srcColor = 0, dstColor = 0, srcAlpha = 0, dstAlpha = 0;
	bool wireframe = false;
	bool operator==( const DirectPipeKey & o ) const
	{
		return twin == o.twin && rt == o.rt && targetMode == o.targetMode && samples == o.samples
			&& twoSided == o.twoSided && depthTest == o.depthTest && depthWrite == o.depthWrite
			&& depthFunc == o.depthFunc && depthBias == o.depthBias
			&& stencilTest == o.stencilTest && stencilRef == o.stencilRef
			&& stencilWriteMask == o.stencilWriteMask && stencilCompareMask == o.stencilCompareMask
			&& stencilCompareOp == o.stencilCompareOp && stencilPassOp == o.stencilPassOp
			&& blendOn == o.blendOn && srcColor == o.srcColor && dstColor == o.dstColor
			&& srcAlpha == o.srcAlpha && dstAlpha == o.dstAlpha && wireframe == o.wireframe;
	}
};

struct DirectTransMesh
{
	std::uint32_t firstVert = 0;
	std::uint32_t vertCount = 0;
	std::uint32_t firstIdx = 0;
	std::uint32_t indexCount = 0;
};

struct DirectSlotInterner
{
	std::mutex mtx;
	std::unordered_map<std::string, std::uint16_t> toId;
	std::uint16_t nextId = 1u;
};

DirectSlotInterner & dmSlotInterner()
{
	static DirectSlotInterner s;
	return s;
}

std::uint16_t dmInternSlot( const char * name )
{
	if ( !name || !name[0] )
		return 0u;
	DirectSlotInterner & I = dmSlotInterner();
	std::lock_guard<std::mutex> lk( I.mtx );
	auto it = I.toId.find( name );
	if ( it != I.toId.end() )
		return it->second;
	if ( I.nextId == 0xFFFFu )
		return 0u;
	const std::uint16_t id = I.nextId++;
	I.toId.emplace( name, id );
	return id;
}

struct DirectMatDsKey
{
	int layoutKey = 0;
	std::uint8_t needsRefr = 0;
	std::uint8_t texCnt = 0;
	std::uint64_t sceneSigLo = 0;
	std::uint64_t sceneSigHi = 0;
	std::uint64_t texHash = 0;
	std::array<WwVkPresent::DirectTexSlotBind, 12> tex {};
	std::vector<WwVkPresent::DirectTexSlotBind> extraTex;

	bool operator==( const DirectMatDsKey & o ) const
	{
		if ( layoutKey != o.layoutKey || needsRefr != o.needsRefr || texCnt != o.texCnt
			|| sceneSigLo != o.sceneSigLo || sceneSigHi != o.sceneSigHi || texHash != o.texHash )
			return false;
		const std::size_t inl = std::min<std::size_t>( texCnt, 12u );
		for ( std::size_t i = 0; i < inl; i++ ) {
			if ( tex[i].slotId != o.tex[i].slotId || tex[i].handle != o.tex[i].handle || tex[i].clampMode != o.tex[i].clampMode )
				return false;
		}
		if ( extraTex.size() != o.extraTex.size() )
			return false;
		for ( std::size_t i = 0; i < extraTex.size(); i++ ) {
			if ( extraTex[i].slotId != o.extraTex[i].slotId || extraTex[i].handle != o.extraTex[i].handle
				|| extraTex[i].clampMode != o.extraTex[i].clampMode )
				return false;
		}
		return true;
	}
};

struct DirectMatDsKeyHash
{
	std::size_t operator()( const DirectMatDsKey & k ) const noexcept
	{
		std::uint64_t h = k.texHash ^ ( k.sceneSigLo * 1099511628211ULL ) ^ ( k.sceneSigHi >> 13 );
		h ^= std::uint64_t( std::uint32_t( k.layoutKey ) ) * 0x9E3779B97F4A7C15ULL;
		h ^= std::uint64_t( k.needsRefr ) << 40;
		h ^= std::uint64_t( k.texCnt ) << 48;
		return std::size_t( h ^ ( h >> 33 ) );
	}
};

struct DirectGbufFbEntry
{
	VkFramebuffer fb = VK_NULL_HANDLE;
	VkImageView colV = VK_NULL_HANDLE;
	VkImageView depV = VK_NULL_HANDLE;
	VkFormat depFmt = VK_FORMAT_UNDEFINED;
	int w = 0, h = 0;
	std::uint64_t gen = 0;
};

struct DirectMergedBind
{
	WwVkPresent::SpvBind b;
	std::string baseName;
	std::vector<std::string> indexedNames;
	std::uint16_t baseSlotId = 0;
	std::vector<std::uint16_t> indexedSlotIds;
	std::uint16_t baseMapSlotId = 0;
	bool isGlobalUbo = false;
	bool isShadowUbo = false;
	bool isSkinningUbo = false;
	bool isVsOnly = false;
	bool isRefrSrc = false;
	bool isTexUnits = false;
	bool isNormalLike = false;
	bool isBaseLike = false;
	bool isShadowCmp = false;
	bool isDepthCmp = false;
	std::uint8_t defClamp = 3u;
};

struct DirectTwinLayout
{
	int twin = 0;
	bool rt = false;
	bool valid = false;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkPipelineLayout pl = VK_NULL_HANDLE;
	VkShaderModule vsMod = VK_NULL_HANDLE;
	VkShaderModule psMod = VK_NULL_HANDLE;
	WwVkPresent::SpvModule vm, pm;
	std::vector<WwVkPresent::SpvBind> merged;
	std::vector<DirectMergedBind> fastBinds;
	std::vector<std::uint8_t> dynUboRoles;  // 0=global, 1=shadow, 2=skinning, 3=vsLoose, 4=psLoose (ascending binding order)
	std::vector<VkDeviceSize> dynUboRanges;
};

struct DirectQueuedDraw
{
	int twin = 11;
	bool rtVariant = false;
	std::uint64_t meshHandle = 0;
	std::uint32_t firstIndex = 0;
	std::uint32_t indexCount = 0;

	std::uint32_t globalOff = 0, globalLen = 0;
	std::uint32_t shadowOff = 0, shadowLen = 0;
	std::uint32_t boneOff = 0, boneLen = 0;
	std::uint32_t vsLooseOff = 0, vsLooseLen = 0;
	std::uint32_t psLooseOff = 0, psLooseLen = 0;
	std::uint32_t texSlotOff = 0, texSlotCnt = 0;

	bool twoSided = false;
	bool depthTest = true;
	bool depthWrite = true;
	std::uint32_t depthFunc = 3;
	bool depthBias = false;
	bool stencilTest = false;
	std::uint32_t stencilRef = 0;
	std::uint32_t stencilWriteMask = 0;
	std::uint32_t stencilCompareMask = 0xFFu;
	std::uint32_t stencilCompareOp = 7u;
	std::uint32_t stencilPassOp = 2u;
	bool blendOn = false;
	std::uint32_t srcColor = 6;
	std::uint32_t dstColor = 7;
	std::uint32_t srcAlpha = 1;
	std::uint32_t dstAlpha = 7;
	bool useBlendConst = false;
	float blendConst[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	bool wireframe = false;
	bool needsRefractionCopy = false;
};

struct DirectState
{
	static constexpr int kDirectRing = 8;
	static constexpr std::uint32_t kDpoolChunk = 4096u;
	static constexpr VkDeviceSize kUboTailPad = 65536u;

	bool baseReady = false;
	bool active = false;
	int targetMode = 0;       // 0=ViewSlot, 1=ToneHdr, 2=Gbuf
	bool clearOnBegin = true; // true = CLEAR, false = LOAD (ToneHdr preserves sky/far)
	float clearRgba[4] = { 0.1f, 0.1f, 0.12f, 1.0f };
	std::uintptr_t gbufKey = 0;
	std::uintptr_t gbufDepthKey = 0;
	int gbufW = 0, gbufH = 0;
	bool gbufWriteSsrStencil = false;
	bool gbufClearDepth = true;

	PFN_vkCreateBufferView pfnCreateBv = nullptr;
	PFN_vkDestroyBufferView pfnDestroyBv = nullptr;
	PFN_vkCmdCopyBuffer pfnCmdCopyBuf = nullptr;
	PFN_vkResetDescriptorPool pfnResetDpool = nullptr;
	PFN_vkCmdSetBlendConstants pfnCmdSetBlendConstants = nullptr;

	// Upload command buffer/fence + 8-slot async scene ring
	VkCommandBuffer xferCmd = VK_NULL_HANDLE;
	VkFence xferFence = VK_NULL_HANDLE;
	VkCommandBuffer drawCmd[kDirectRing] = {};
	VkFence drawFence[kDirectRing] = {};
	bool drawPending[kDirectRing] = {};
	int drawSlot = 0;

	// Shared zero constant VB (for TEXCOORD9..15) + zero texel views
	VkBuffer zeroBuf = VK_NULL_HANDLE;
	VkDeviceMemory zeroMem = VK_NULL_HANDLE;
	VkBufferView zeroTexelView[3] = {};  // float, int, uint

	// Dynamic per-frame host-visible UBO ring arena:
	//   [0 .. 12288)               = 256 identity 3x4 row-major bone matrices
	//   [zeroUboOff .. identZone)  = 16 KB zero UBO fallback
	//   [identZone .. uboCap-64KB) = bump-allocated per-pass / per-draw dynamic UBO slices
	VkBuffer uboBuf = VK_NULL_HANDLE;
	VkDeviceMemory uboMem = VK_NULL_HANDLE;
	std::uint8_t * uboPtr = nullptr;
	VkDeviceSize uboCap = 0;
	VkDeviceSize uboAlign = 256u;
	VkDeviceSize zeroUboOff = 12288u;
	VkDeviceSize identZoneBytes = 28672u;
	VkDeviceSize uboRingCursor = 28672u;
	std::uint64_t uboBufGen = 0;

	// Reusable host-visible staging buffer for uploads
	VkBuffer stageBuf = VK_NULL_HANDLE;
	VkDeviceMemory stageMem = VK_NULL_HANDLE;
	std::uint8_t * stagePtr = nullptr;
	VkDeviceSize stageCap = 0;

	// Built-in samplers (6 TexClampModes + depth compare + nearest) & 1x1 fallback textures (2D, 2D_ARRAY, 3D, CUBE, CUBE_ARRAY)
	VkSampler smpWrap[6] = {};
	VkSampler smpCompare = VK_NULL_HANDLE;
	VkSampler smpNearest = VK_NULL_HANDLE;
	DirectTexGpu fbWhite, fbBlack, fbFlatNrm, fbGreyCube, fbBlack3D, fbBlack2DArr, fbGreyCubeArr;
	DirectTexGpu fbZeroUint, fbDepth2DArr, fbDepthCubeArr;
	DirectTexGpu refrCopy;  // 1-sample screen-space copy of active color target for SLSF1_Refraction draws

	// Ring-suballocated transient host-visible VB/IB (zero per-frame vkAllocateMemory, disjoint across in-flight slots)
	VkBuffer transVb = VK_NULL_HANDLE;
	VkDeviceMemory transVbMem = VK_NULL_HANDLE;
	std::uint8_t * transVbPtr = nullptr;
	VkDeviceSize transVbCap = 0;
	VkDeviceSize transVbCursor = 0;
	VkBuffer transIb = VK_NULL_HANDLE;
	VkDeviceMemory transIbMem = VK_NULL_HANDLE;
	std::uint8_t * transIbPtr = nullptr;
	VkDeviceSize transIbCap = 0;
	VkDeviceSize transIbCursor = 0;
	std::vector<DirectVert> transVerts;
	std::vector<std::uint16_t> transIndices;
	std::vector<DirectTransMesh> transMeshes;

	// Persistent growable descriptor pools + per-material DS cache (invalidated only on gen/view change)
	std::vector<VkDescriptorPool> dpools;
	std::size_t dpoolCurIdx = 0;
	std::uint32_t dpoolCurUsed = 0;
	std::uint64_t dsCacheDirectGen = 0;
	std::uint64_t dsCacheSharedGen = 0;
	std::uint64_t dsCacheUboGen = 0;
	VkImageView dsCacheRefrView = VK_NULL_HANDLE;
	std::unordered_map<DirectMatDsKey, VkDescriptorSet, DirectMatDsKeyHash> matDsCache;

	// Render pass + framebuffers matching view() (mode 0), tone() HDR (mode 1), and G-buffer (mode 2)
	VkRenderPass rp = VK_NULL_HANDLE;
	VkRenderPass rpLoad = VK_NULL_HANDLE;
	int rpSamples = 0;
	VkFramebuffer fb[kViewSlots] = {};
	std::uint64_t fbGen = 0;

	VkRenderPass rpHdr = VK_NULL_HANDLE;
	VkRenderPass rpHdrLoad = VK_NULL_HANDLE;
	int rpHdrSamples = 0;
	VkFramebuffer fbHdr = VK_NULL_HANDLE;
	VkImageView fbHdrColor = VK_NULL_HANDLE;
	VkImageView fbHdrDs = VK_NULL_HANDLE;
	int fbHdrW = 0, fbHdrH = 0;

	VkRenderPass rpGbuf = VK_NULL_HANDLE;
	VkRenderPass rpGbufLoadDepth = VK_NULL_HANDLE;
	VkFormat rpGbufDepthFmt = VK_FORMAT_UNDEFINED;
	std::vector<DirectGbufFbEntry> fbGbufCache;
	VkFramebuffer fbGbufCur = VK_NULL_HANDLE;

	// Per-frame Cell View scene globals (set via directSetFrameGlobals; resolved on calling thread in directEnd before wk())
	struct ResolvedSceneImg
	{
		VkImageView view = VK_NULL_HANDLE;
		std::uint8_t clampMode = 0;
		bool nearest = false;
	};
	std::vector<std::uint8_t> passGlobalData;
	std::vector<std::uint8_t> frameShadowData;
	std::vector<WwVkPresent::DirectSharedTexBind> frameSharedImages;
	std::vector<WwVkPresent::DirectTexelBufBind> frameTexelBufs;
	std::vector<ResolvedSceneImg> resolvedSceneImgsBySlot;
	std::vector<VkBufferView> resolvedSceneTbufsBySlot;
	std::uint64_t sceneSigLo = 0;
	std::uint64_t sceneSigHi = 0;

	// Caches
	std::unordered_map<std::uint64_t, DirectMeshGpu> meshes;
	std::unordered_map<std::uint64_t, DirectTexGpu> textures;
	std::unordered_map<int, DirectTwinLayout> layouts;
	std::vector<std::pair<DirectPipeKey, VkPipeline>> pipes;

	// Flat bump-arena queued draws for current pass
	std::vector<DirectQueuedDraw> queue;
	std::vector<std::uint8_t> queueUboArena;
	std::vector<WwVkPresent::DirectTexSlotBind> queueTexArena;

	// WW_VK_CELL_PROF=1 telemetry accumulators
	std::uint64_t profCalls = 0;
	std::uint64_t profDraws = 0;
	std::uint64_t profDsHits = 0;
	std::uint64_t profDsMisses = 0;
	std::uint64_t profUboBytes = 0;
	double profPrepMs = 0.0;
	double profSubmitMs = 0.0;
};

DirectState & directSt()
{
	static DirectState s;
	return s;
}

std::uint64_t & directCacheGenCounter()
{
	static std::uint64_t gen = 1u;
	return gen;
}

// Wave 150D.1: anonymous-namespace lookup of directTexUpload handles for fxSlot / csmRun / vkflare / vkcloudmap / vkcell_scene
VkImageView directTexViewOf( std::uint64_t handle )
{
	if ( !handle )
		return VK_NULL_HANDLE;
	auto & texs = directSt().textures;
	auto it = texs.find( handle );
	return it != texs.end() ? it->second.view : VK_NULL_HANDLE;
}

bool dmEnsureBase( std::string & why );
VkSampler directTexSamplerOf( int clampMode )
{
	DirectState & D = directSt();
	std::string w;
	if ( !D.smpWrap[0] ) {
		drain();
		if ( !dmEnsureBase( w ) )
			return VK_NULL_HANDLE;
	}
	const int m = std::clamp( clampMode, 0, 5 );
	return D.smpWrap[m];
}

bool dmAllocBuf( VkDeviceSize bytes, VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
	VkBuffer & buf, VkDeviceMemory & mem, void ** mapOut, std::string & why )
{
	Vk & v = vk();
	const VkDeviceSize sz = std::max<VkDeviceSize>( bytes, 256 );
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = sz;
	bci.usage = usage;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if ( v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) != VK_SUCCESS ) {
		why = "vkCreateBuffer (direct) failed";
		return false;
	}
	VkMemoryRequirements mr {};
	v.vkGetBufferMemoryRequirements( v.dev, buf, &mr );
	std::uint32_t mt = memType( mr.memoryTypeBits, props );
	if ( mt == UINT32_MAX && ( props & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ) )
		mt = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
	if ( mt == UINT32_MAX ) {
		v.vkDestroyBuffer( v.dev, buf, nullptr );
		buf = VK_NULL_HANDLE;
		why = "no Vulkan memory type for direct buffer";
		return false;
	}
	VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &mem ) != VK_SUCCESS
		|| v.vkBindBufferMemory( v.dev, buf, mem, 0 ) != VK_SUCCESS ) {
		if ( mem ) { v.vkFreeMemory( v.dev, mem, nullptr ); mem = VK_NULL_HANDLE; }
		v.vkDestroyBuffer( v.dev, buf, nullptr );
		buf = VK_NULL_HANDLE;
		why = "vkAllocateMemory/Bind (direct buffer) failed";
		return false;
	}
	if ( mapOut ) {
		if ( v.vkMapMemory( v.dev, mem, 0, VK_WHOLE_SIZE, 0, mapOut ) != VK_SUCCESS ) {
			v.vkFreeMemory( v.dev, mem, nullptr );
			v.vkDestroyBuffer( v.dev, buf, nullptr );
			buf = VK_NULL_HANDLE;
			mem = VK_NULL_HANDLE;
			why = "vkMapMemory (direct buffer) failed";
			return false;
		}
	}
	return true;
}

bool dmEnsureStage( VkDeviceSize need, std::string & why )
{
	DirectState & D = directSt();
	if ( D.stageBuf && D.stageCap >= need )
		return true;
	Vk & v = vk();
	if ( D.stageBuf ) { v.vkDestroyBuffer( v.dev, D.stageBuf, nullptr ); D.stageBuf = VK_NULL_HANDLE; }
	if ( D.stageMem ) { v.vkFreeMemory( v.dev, D.stageMem, nullptr ); D.stageMem = VK_NULL_HANDLE; }
	D.stagePtr = nullptr;
	D.stageCap = 0;
	const VkDeviceSize alloc = std::max<VkDeviceSize>( need, 4u * 1024u * 1024u );
	void * p = nullptr;
	if ( !dmAllocBuf( alloc, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			D.stageBuf, D.stageMem, &p, why ) )
		return false;
	D.stagePtr = static_cast<std::uint8_t *>( p );
	D.stageCap = alloc;
	return true;
}

void dmWaitDirectSlot( int slot )
{
	DirectState & D = directSt();
	Vk & v = vk();
	if ( v.dev && slot >= 0 && slot < DirectState::kDirectRing && D.drawPending[slot] && D.drawFence[slot] ) {
		v.vkWaitForFences( v.dev, 1, &D.drawFence[slot], VK_TRUE, 2000000000ull );
		D.drawPending[slot] = false;
	}
}

void dmWaitAllDirectFences()
{
	DirectState & D = directSt();
	Vk & v = vk();
	if ( !v.dev )
		return;
	VkFence fs[DirectState::kDirectRing];
	std::uint32_t n = 0;
	for ( int i = 0; i < DirectState::kDirectRing; i++ ) {
		if ( D.drawPending[i] && D.drawFence[i] )
			fs[n++] = D.drawFence[i];
	}
	if ( n > 0 ) {
		v.vkWaitForFences( v.dev, n, fs, VK_TRUE, 2000000000ull );
		for ( int i = 0; i < DirectState::kDirectRing; i++ )
			D.drawPending[i] = false;
	}
}

bool dmEnsureUboArena( VkDeviceSize need, std::string & why )
{
	DirectState & D = directSt();
	const VkDeviceSize reqEnd = D.uboRingCursor + need + DirectState::kUboTailPad;
	if ( D.uboBuf && reqEnd <= D.uboCap )
		return true;
	// Wait for all in-flight direct command buffers before wrapping or growing D.uboBuf
	dmWaitAllDirectFences();
	D.uboRingCursor = D.identZoneBytes;
	if ( D.uboBuf && D.identZoneBytes + need + DirectState::kUboTailPad <= D.uboCap )
		return true;
	Vk & v = vk();
	if ( D.uboBuf ) { v.vkDestroyBuffer( v.dev, D.uboBuf, nullptr ); D.uboBuf = VK_NULL_HANDLE; }
	if ( D.uboMem ) { v.vkFreeMemory( v.dev, D.uboMem, nullptr ); D.uboMem = VK_NULL_HANDLE; }
	D.uboPtr = nullptr;
	D.uboCap = 0;
	const VkDeviceSize alloc = std::max<VkDeviceSize>( D.identZoneBytes + need + DirectState::kUboTailPad, 8u * 1024u * 1024u );
	void * p = nullptr;
	if ( !dmAllocBuf( alloc, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			D.uboBuf, D.uboMem, &p, why ) )
		return false;
	D.uboPtr = static_cast<std::uint8_t *>( p );
	D.uboCap = alloc;
	// Stamp [0..12288) = 256 identity 3x4 bone matrices, [12288..identZoneBytes) = zero UBO fallback
	std::memset( D.uboPtr, 0, std::size_t( D.identZoneBytes ) );
	auto * bf = reinterpret_cast<float *>( D.uboPtr );
	for ( int bi = 0; bi < 256; bi++ ) {
		bf[bi * 12 + 0] = 1.0f;
		bf[bi * 12 + 5] = 1.0f;
		bf[bi * 12 + 10] = 1.0f;
	}
	D.uboRingCursor = D.identZoneBytes;
	D.uboBufGen++;
	return true;
}

bool dmAllocTransRing( VkBuffer & buf, VkDeviceMemory & mem, std::uint8_t *& ptr, VkDeviceSize & cap, VkDeviceSize & cursor,
	VkDeviceSize need, VkBufferUsageFlags usage, VkDeviceSize & outOff, std::string & why )
{
	const VkDeviceSize aligned = ( need + 15u ) & ~VkDeviceSize( 15u );
	if ( buf && cursor + aligned <= cap ) {
		outOff = cursor;
		cursor += aligned;
		return true;
	}
	dmWaitAllDirectFences();
	cursor = 0;
	if ( buf && aligned <= cap ) {
		outOff = 0;
		cursor = aligned;
		return true;
	}
	Vk & v = vk();
	if ( buf ) { v.vkDestroyBuffer( v.dev, buf, nullptr ); buf = VK_NULL_HANDLE; }
	if ( mem ) { v.vkFreeMemory( v.dev, mem, nullptr ); mem = VK_NULL_HANDLE; }
	ptr = nullptr;
	cap = 0;
	const VkDeviceSize alloc = std::max<VkDeviceSize>( aligned * 2u, 2u * 1024u * 1024u );
	void * p = nullptr;
	if ( !dmAllocBuf( alloc, usage,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			buf, mem, &p, why ) )
		return false;
	ptr = static_cast<std::uint8_t *>( p );
	cap = alloc;
	outOff = 0;
	cursor = aligned;
	return true;
}

void dmPackVerts( const WwVkPresent::DirectMeshDesc & m, DirectVert * dst )
{
	for ( std::size_t i = 0; i < m.vertCount; i++ ) {
		DirectVert & dv = dst[i];
		dv.pos[0] = m.verts[i * 3 + 0]; dv.pos[1] = m.verts[i * 3 + 1]; dv.pos[2] = m.verts[i * 3 + 2];
		if ( m.colors ) {
			dv.col[0] = m.colors[i * 4 + 0]; dv.col[1] = m.colors[i * 4 + 1];
			dv.col[2] = m.colors[i * 4 + 2]; dv.col[3] = m.colors[i * 4 + 3];
		} else {
			dv.col[0] = dv.col[1] = dv.col[2] = dv.col[3] = 1.0f;
		}
		if ( m.norms ) {
			dv.norm[0] = m.norms[i * 3 + 0]; dv.norm[1] = m.norms[i * 3 + 1]; dv.norm[2] = m.norms[i * 3 + 2];
		} else {
			dv.norm[0] = 0.0f; dv.norm[1] = 0.0f; dv.norm[2] = 1.0f;
		}
		if ( m.tangents ) {
			dv.tan[0] = m.tangents[i * 3 + 0]; dv.tan[1] = m.tangents[i * 3 + 1]; dv.tan[2] = m.tangents[i * 3 + 2];
		} else {
			dv.tan[0] = 1.0f; dv.tan[1] = 0.0f; dv.tan[2] = 0.0f;
		}
		if ( m.bitangents ) {
			dv.bitan[0] = m.bitangents[i * 3 + 0]; dv.bitan[1] = m.bitangents[i * 3 + 1]; dv.bitan[2] = m.bitangents[i * 3 + 2];
		} else {
			dv.bitan[0] = 0.0f; dv.bitan[1] = 1.0f; dv.bitan[2] = 0.0f;
		}
		if ( m.boneWeights ) {
			std::memcpy( dv.bw, m.boneWeights + i * 4, 16 );
		} else {
			dv.bw[0] = dv.bw[1] = dv.bw[2] = dv.bw[3] = 0.0f;
		}
		if ( m.boneIdx ) {
			std::memcpy( dv.bi, m.boneIdx + i * 4, 16 );
		} else {
			dv.bi[0] = dv.bi[1] = dv.bi[2] = dv.bi[3] = 0.0f;
		}
		if ( m.uv0 ) {
			dv.uv0[0] = m.uv0[i * 2 + 0]; dv.uv0[1] = m.uv0[i * 2 + 1];
		} else {
			dv.uv0[0] = dv.uv0[1] = 0.0f;
		}
		if ( m.uv1 ) {
			dv.uv1[0] = m.uv1[i * 2 + 0]; dv.uv1[1] = m.uv1[i * 2 + 1];
		} else {
			dv.uv1[0] = dv.uv0[0]; dv.uv1[1] = dv.uv0[1];
		}
	}
}

bool dmSubmitXfer( std::string & why )
{
	Vk & v = vk();
	DirectState & D = directSt();
	if ( v.vkEndCommandBuffer( D.xferCmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (direct xfer) failed";
		return false;
	}
	v.vkResetFences( v.dev, 1, &D.xferFence );
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &D.xferCmd;
	if ( v.vkQueueSubmit( v.queue, 1, &si, D.xferFence ) != VK_SUCCESS
		|| v.vkWaitForFences( v.dev, 1, &D.xferFence, VK_TRUE, 2000000000ull ) != VK_SUCCESS ) {
		why = "vkQueueSubmit/Wait (direct xfer) failed";
		return false;
	}
	return true;
}

void dmDestroyTex( DirectTexGpu & t )
{
	Vk & v = vk();
	if ( v.dev ) {
		if ( t.view ) v.vkDestroyImageView( v.dev, t.view, nullptr );
		if ( t.img ) v.vkDestroyImage( v.dev, t.img, nullptr );
		if ( t.mem ) v.vkFreeMemory( v.dev, t.mem, nullptr );
	}
	t = DirectTexGpu {};
}

bool dmMakeTexInternal( DirectTexGpu & out, VkFormat fmt, int w, int h, int levels, bool isCube,
	const WwVkPresent::DirectTexMip * mips, std::size_t mipCount, const std::uint8_t swz[4], bool skipSrgb, std::string & why )
{
	Vk & v = vk();
	DirectState & D = directSt();
	const int layers = isCube ? 6 : 1;
	const bool isSrgb = blIsSrgb( fmt );
	VkFormat viewFmt = fmt;
	if ( skipSrgb && isSrgb ) {
		VkFormat u = blUnormOf( fmt );
		if ( u != VK_FORMAT_UNDEFINED )
			viewFmt = u;
	}

	VkImageCreateInfo ici { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ici.flags = ( isCube ? VkImageCreateFlags( VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT ) : VkImageCreateFlags( 0 ) )
		| ( isSrgb ? VkImageCreateFlags( VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT ) : VkImageCreateFlags( 0 ) );
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = fmt;
	ici.extent = { std::uint32_t( std::max( w, 1 ) ), std::uint32_t( std::max( h, 1 ) ), 1 };
	ici.mipLevels = std::uint32_t( std::max( levels, 1 ) );
	ici.arrayLayers = std::uint32_t( layers );
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if ( v.vkCreateImage( v.dev, &ici, nullptr, &out.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (direct tex) failed";
		return false;
	}
	VkMemoryRequirements mr {};
	v.vkGetImageMemoryRequirements( v.dev, out.img, &mr );
	const std::uint32_t mt = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( mt == UINT32_MAX ) {
		dmDestroyTex( out );
		why = "no device-local memory for direct tex";
		return false;
	}
	VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &out.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, out.img, out.mem, 0 ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkAllocateMemory/Bind (direct tex) failed";
		return false;
	}

	VkDeviceSize totalBytes = 0;
	std::vector<VkDeviceSize> offs( mipCount, 0 );
	for ( std::size_t i = 0; i < mipCount; i++ ) {
		totalBytes = ( totalBytes + 15u ) & ~VkDeviceSize( 15u );
		offs[i] = totalBytes;
		totalBytes += VkDeviceSize( mips[i].bytes );
	}
	if ( totalBytes > 0 ) {
		if ( !dmEnsureStage( totalBytes, why ) ) {
			dmDestroyTex( out );
			return false;
		}
		for ( std::size_t i = 0; i < mipCount; i++ )
			if ( mips[i].data && mips[i].bytes > 0 )
				std::memcpy( D.stagePtr + offs[i], mips[i].data, mips[i].bytes );
	}

	v.vkResetCommandBuffer( D.xferCmd, 0 );
	VkCommandBufferBeginInfo cbi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( D.xferCmd, &cbi ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkBeginCommandBuffer (direct tex) failed";
		return false;
	}
	VkImageMemoryBarrier toDst { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	toDst.srcAccessMask = 0;
	toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toDst.image = out.img;
	toDst.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, ici.mipLevels, 0, ici.arrayLayers };
	v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &toDst );

	std::vector<VkBufferImageCopy> regions;
	regions.reserve( mipCount );
	for ( std::size_t i = 0; i < mipCount; i++ ) {
		if ( !mips[i].data || mips[i].bytes == 0 )
			continue;
		const std::uint32_t layer = isCube ? std::uint32_t( i / std::size_t( std::max( levels, 1 ) ) ) : 0u;
		const std::uint32_t mip = isCube ? std::uint32_t( i % std::size_t( std::max( levels, 1 ) ) ) : std::uint32_t( i );
		if ( layer >= ici.arrayLayers || mip >= ici.mipLevels )
			continue;
		VkBufferImageCopy r {};
		r.bufferOffset = offs[i];
		r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1 };
		r.imageExtent = { std::uint32_t( std::max( mips[i].w, 1 ) ), std::uint32_t( std::max( mips[i].h, 1 ) ), 1 };
		regions.push_back( r );
	}
	if ( !regions.empty() )
		v.vkCmdCopyBufferToImage( D.xferCmd, D.stageBuf, out.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			std::uint32_t( regions.size() ), regions.data() );

	VkImageMemoryBarrier toRead { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toRead.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toRead.image = out.img;
	toRead.subresourceRange = toDst.subresourceRange;
	v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		0, 0, nullptr, 0, nullptr, 1, &toRead );

	if ( !dmSubmitXfer( why ) ) {
		dmDestroyTex( out );
		return false;
	}

	VkImageViewCreateInfo vci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = out.img;
	vci.viewType = isCube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
	vci.format = viewFmt;
	if ( swz ) {
		auto mapSwz = []( std::uint8_t s ) -> VkComponentSwizzle {
			return s <= 6 ? VkComponentSwizzle( s ) : VK_COMPONENT_SWIZZLE_IDENTITY;
		};
		vci.components = { mapSwz( swz[0] ), mapSwz( swz[1] ), mapSwz( swz[2] ), mapSwz( swz[3] ) };
	}
	vci.subresourceRange = toDst.subresourceRange;
	if ( v.vkCreateImageView( v.dev, &vci, nullptr, &out.view ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkCreateImageView (direct tex) failed";
		return false;
	}
	out.fmt = viewFmt;
	out.w = w;
	out.h = h;
	out.levels = levels;
	out.isCube = isCube;
	return true;
}

bool dmMakeTypedFallback( DirectTexGpu & out, VkImageType imgType, VkImageViewType viewType, std::uint32_t layers,
	bool cubeCompat, const std::uint8_t rgba[4], std::string & why, VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM )
{
	Vk & v = vk();
	DirectState & D = directSt();
	VkImageCreateInfo ici { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ici.flags = cubeCompat ? VkImageCreateFlags( VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT ) : VkImageCreateFlags( 0 );
	ici.imageType = imgType;
	ici.format = fmt;
	ici.extent = { 1, 1, 1 };
	ici.mipLevels = 1;
	ici.arrayLayers = layers;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if ( v.vkCreateImage( v.dev, &ici, nullptr, &out.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (direct typed fallback) failed";
		return false;
	}
	VkMemoryRequirements mr {};
	v.vkGetImageMemoryRequirements( v.dev, out.img, &mr );
	const std::uint32_t mt = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( mt == UINT32_MAX ) {
		dmDestroyTex( out );
		why = "no device-local memory for direct typed fallback";
		return false;
	}
	VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &out.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, out.img, out.mem, 0 ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkAllocateMemory/Bind (direct typed fallback) failed";
		return false;
	}
	const VkDeviceSize bytes = VkDeviceSize( layers ) * 4u;
	if ( !dmEnsureStage( bytes, why ) ) {
		dmDestroyTex( out );
		return false;
	}
	for ( std::uint32_t l = 0; l < layers; l++ )
		std::memcpy( D.stagePtr + l * 4u, rgba, 4u );

	v.vkResetCommandBuffer( D.xferCmd, 0 );
	VkCommandBufferBeginInfo cbi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( D.xferCmd, &cbi ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkBeginCommandBuffer (direct typed fallback) failed";
		return false;
	}
	VkImageMemoryBarrier toDst { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	toDst.srcAccessMask = 0;
	toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toDst.image = out.img;
	toDst.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
	v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &toDst );

	VkBufferImageCopy reg {};
	reg.bufferOffset = 0;
	reg.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers };
	reg.imageExtent = { 1, 1, 1 };
	v.vkCmdCopyBufferToImage( D.xferCmd, D.stageBuf, out.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg );

	VkImageMemoryBarrier toRead { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toRead.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toRead.image = out.img;
	toRead.subresourceRange = toDst.subresourceRange;
	v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		0, 0, nullptr, 0, nullptr, 1, &toRead );
	if ( !dmSubmitXfer( why ) ) {
		dmDestroyTex( out );
		return false;
	}

	VkImageViewCreateInfo vci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = out.img;
	vci.viewType = viewType;
	vci.format = fmt;
	vci.subresourceRange = toDst.subresourceRange;
	if ( v.vkCreateImageView( v.dev, &vci, nullptr, &out.view ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkCreateImageView (direct typed fallback) failed";
		return false;
	}
	out.fmt = fmt;
	out.w = out.h = out.levels = 1;
	out.isCube = cubeCompat;
	return true;
}

bool dmMakeDepthFallback( DirectTexGpu & out, VkImageViewType viewType, std::uint32_t layers, bool cubeCompat, std::string & why )
{
	Vk & v = vk();
	DirectState & D = directSt();
	const auto pfnClearDs = reinterpret_cast<PFN_vkCmdClearDepthStencilImage>(
		v.vkGetDeviceProcAddr( v.dev, "vkCmdClearDepthStencilImage" ) );
	if ( !pfnClearDs ) {
		why = "no vkCmdClearDepthStencilImage (direct depth fallback)";
		return false;
	}
	VkImageCreateInfo ici { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ici.flags = cubeCompat ? VkImageCreateFlags( VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT ) : VkImageCreateFlags( 0 );
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = VK_FORMAT_D16_UNORM;
	ici.extent = { 1, 1, 1 };
	ici.mipLevels = 1;
	ici.arrayLayers = layers;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if ( v.vkCreateImage( v.dev, &ici, nullptr, &out.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (direct depth fallback) failed";
		return false;
	}
	VkMemoryRequirements mr {};
	v.vkGetImageMemoryRequirements( v.dev, out.img, &mr );
	const std::uint32_t mt = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( mt == UINT32_MAX ) {
		dmDestroyTex( out );
		why = "no device-local memory for direct depth fallback";
		return false;
	}
	VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &out.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, out.img, out.mem, 0 ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkAllocateMemory/Bind (direct depth fallback) failed";
		return false;
	}
	v.vkResetCommandBuffer( D.xferCmd, 0 );
	VkCommandBufferBeginInfo cbi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( D.xferCmd, &cbi ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkBeginCommandBuffer (direct depth fallback) failed";
		return false;
	}
	const VkImageSubresourceRange rr { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layers };
	VkImageMemoryBarrier bar { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	bar.srcAccessMask = 0;
	bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	bar.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	bar.srcQueueFamilyIndex = bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	bar.image = out.img;
	bar.subresourceRange = rr;
	v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
		0, 0, nullptr, 0, nullptr, 1, &bar );
	const VkClearDepthStencilValue one { 1.0f, 0 };
	pfnClearDs( D.xferCmd, out.img, VK_IMAGE_LAYOUT_GENERAL, &one, 1, &rr );
	bar.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	bar.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		0, 0, nullptr, 0, nullptr, 1, &bar );
	if ( !dmSubmitXfer( why ) ) {
		dmDestroyTex( out );
		return false;
	}
	VkImageViewCreateInfo vci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = out.img;
	vci.viewType = viewType;
	vci.format = VK_FORMAT_D16_UNORM;
	vci.subresourceRange = rr;
	if ( v.vkCreateImageView( v.dev, &vci, nullptr, &out.view ) != VK_SUCCESS ) {
		dmDestroyTex( out );
		why = "vkCreateImageView (direct depth fallback) failed";
		return false;
	}
	out.fmt = VK_FORMAT_D16_UNORM;
	out.w = out.h = out.levels = 1;
	out.isCube = cubeCompat;
	return true;
}

bool dmEnsureBase( std::string & why )
{
	DirectState & D = directSt();
	if ( D.baseReady )
		return true;
	Vk & v = vk();
	if ( !v.dev ) {
		why = "no Vulkan device";
		return false;
	}
	D.pfnCreateBv = reinterpret_cast<PFN_vkCreateBufferView>( v.vkGetDeviceProcAddr( v.dev, "vkCreateBufferView" ) );
	D.pfnDestroyBv = reinterpret_cast<PFN_vkDestroyBufferView>( v.vkGetDeviceProcAddr( v.dev, "vkDestroyBufferView" ) );
	D.pfnCmdCopyBuf = reinterpret_cast<PFN_vkCmdCopyBuffer>( v.vkGetDeviceProcAddr( v.dev, "vkCmdCopyBuffer" ) );
	D.pfnResetDpool = reinterpret_cast<PFN_vkResetDescriptorPool>( v.vkGetDeviceProcAddr( v.dev, "vkResetDescriptorPool" ) );
	D.pfnCmdSetBlendConstants = reinterpret_cast<PFN_vkCmdSetBlendConstants>( v.vkGetDeviceProcAddr( v.dev, "vkCmdSetBlendConstants" ) );
	if ( !D.pfnCreateBv || !D.pfnDestroyBv || !D.pfnCmdCopyBuf || !D.pfnResetDpool || !D.pfnCmdSetBlendConstants ) {
		why = "missing Vulkan 1.2 device proc for direct renderer";
		return false;
	}
	VkPhysicalDeviceProperties2 pp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
	if ( v.vkGetPhysicalDeviceProperties2 && v.phys )
		v.vkGetPhysicalDeviceProperties2( v.phys, &pp );
	D.uboAlign = std::max<VkDeviceSize>( 256u, pp.properties.limits.minUniformBufferOffsetAlignment );
	auto alignUp = []( VkDeviceSize n, VkDeviceSize a ) { return ( n + a - 1 ) & ~( a - 1 ); };
	D.zeroUboOff = alignUp( 12288u, D.uboAlign );
	D.identZoneBytes = alignUp( D.zeroUboOff + 16384u, D.uboAlign );
	D.uboRingCursor = D.identZoneBytes;

	VkCommandBufferAllocateInfo cbai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cbai.commandPool = v.pool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = 1;
	VkFenceCreateInfo fci { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	if ( v.vkAllocateCommandBuffers( v.dev, &cbai, &D.xferCmd ) != VK_SUCCESS
		|| v.vkCreateFence( v.dev, &fci, nullptr, &D.xferFence ) != VK_SUCCESS ) {
		why = "vkAllocateCommandBuffers/vkCreateFence (direct xfer) failed";
		return false;
	}
	cbai.commandBufferCount = DirectState::kDirectRing;
	if ( v.vkAllocateCommandBuffers( v.dev, &cbai, D.drawCmd ) != VK_SUCCESS ) {
		why = "vkAllocateCommandBuffers (direct ring) failed";
		return false;
	}
	for ( int i = 0; i < DirectState::kDirectRing; i++ ) {
		D.drawPending[i] = false;
		if ( v.vkCreateFence( v.dev, &fci, nullptr, &D.drawFence[i] ) != VK_SUCCESS ) {
			why = "vkCreateFence (direct ring) failed";
			return false;
		}
	}

	// Zero constant buffer (64 KB: serves zero VB and zero texel buffers)
	void * zp = nullptr;
	if ( !dmAllocBuf( 65536,
			VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			D.zeroBuf, D.zeroMem, &zp, why ) )
		return false;
	std::memset( zp, 0, 65536 );
	const VkFormat tfmts[3] = { VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SINT, VK_FORMAT_R32G32B32A32_UINT };
	for ( int i = 0; i < 3; i++ ) {
		VkBufferViewCreateInfo bvci { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
		bvci.buffer = D.zeroBuf;
		bvci.format = tfmts[i];
		bvci.offset = 0;
		bvci.range = 64;
		if ( D.pfnCreateBv( v.dev, &bvci, nullptr, &D.zeroTexelView[i] ) != VK_SUCCESS ) {
			why = "vkCreateBufferView (direct zero texel) failed";
			return false;
		}
	}

	// Samplers: 6 TexClampMode variants (0..5) + depth compare sampler
	const VkSamplerAddressMode wrapModes[6][2] = {
		{ VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE },   // 0 CLAMP_S_CLAMP_T
		{ VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_REPEAT },          // 1 CLAMP_S_WRAP_T
		{ VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE },          // 2 WRAP_S_CLAMP_T
		{ VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT },                 // 3 WRAP_S_WRAP_T
		{ VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT }, // 4 MIRRORED
		{ VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER }  // 5 BORDER
	};
	for ( int m = 0; m < 6; m++ ) {
		VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		sci.magFilter = VK_FILTER_LINEAR;
		sci.minFilter = VK_FILTER_LINEAR;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		sci.addressModeU = wrapModes[m][0];
		sci.addressModeV = wrapModes[m][1];
		sci.addressModeW = wrapModes[m][0];
		sci.anisotropyEnable = v.anisotropy ? VK_TRUE : VK_FALSE;
		sci.maxAnisotropy = v.anisotropy ? std::min( v.maxAniso, 16.0f ) : 1.0f;
		sci.maxLod = 16.0f;
		sci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
		if ( v.vkCreateSampler( v.dev, &sci, nullptr, &D.smpWrap[m] ) != VK_SUCCESS ) {
			why = "vkCreateSampler (direct wrap) failed";
			return false;
		}
	}
	{
		VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		sci.magFilter = VK_FILTER_LINEAR;
		sci.minFilter = VK_FILTER_LINEAR;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.anisotropyEnable = VK_FALSE;
		sci.maxAnisotropy = 1.0f;
		sci.maxLod = 16.0f;
		sci.compareEnable = VK_TRUE;
		sci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		if ( v.vkCreateSampler( v.dev, &sci, nullptr, &D.smpCompare ) != VK_SUCCESS ) {
			why = "vkCreateSampler (direct compare) failed";
			return false;
		}
	}
	{
		VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		sci.magFilter = VK_FILTER_NEAREST;
		sci.minFilter = VK_FILTER_NEAREST;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.anisotropyEnable = VK_FALSE;
		sci.maxAnisotropy = 1.0f;
		sci.maxLod = 16.0f;
		if ( v.vkCreateSampler( v.dev, &sci, nullptr, &D.smpNearest ) != VK_SUCCESS ) {
			why = "vkCreateSampler (direct nearest) failed";
			return false;
		}
	}

	// Built-in 1x1 fallback textures
	const std::uint8_t pxWhite[4] = { 255, 255, 255, 255 };
	const std::uint8_t pxBlack[4] = { 0, 0, 0, 255 };
	const std::uint8_t pxFlatN[4] = { 128, 128, 255, 255 };
	const std::uint8_t pxGrey[4] = { 128, 128, 128, 255 };
	WwVkPresent::DirectTexMip mW { pxWhite, 4, 1, 1 };
	WwVkPresent::DirectTexMip mB { pxBlack, 4, 1, 1 };
	WwVkPresent::DirectTexMip mN { pxFlatN, 4, 1, 1 };
	WwVkPresent::DirectTexMip mC[6] = {
		{ pxGrey, 4, 1, 1 }, { pxGrey, 4, 1, 1 }, { pxGrey, 4, 1, 1 },
		{ pxGrey, 4, 1, 1 }, { pxGrey, 4, 1, 1 }, { pxGrey, 4, 1, 1 }
	};
	const std::uint8_t pxZero4[4] = { 0, 0, 0, 0 };
	if ( !dmMakeTexInternal( D.fbWhite, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, false, &mW, 1, nullptr, false, why )
		|| !dmMakeTexInternal( D.fbBlack, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, false, &mB, 1, nullptr, false, why )
		|| !dmMakeTexInternal( D.fbFlatNrm, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, false, &mN, 1, nullptr, false, why )
		|| !dmMakeTexInternal( D.fbGreyCube, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, true, mC, 6, nullptr, false, why )
		|| !dmMakeTypedFallback( D.fbBlack3D, VK_IMAGE_TYPE_3D, VK_IMAGE_VIEW_TYPE_3D, 1, false, pxBlack, why )
		|| !dmMakeTypedFallback( D.fbBlack2DArr, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, false, pxBlack, why )
		|| !dmMakeTypedFallback( D.fbGreyCubeArr, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 6, true, pxGrey, why )
		|| !dmMakeTypedFallback( D.fbZeroUint, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 1, false, pxZero4, why, VK_FORMAT_R32_UINT )
		|| !dmMakeDepthFallback( D.fbDepth2DArr, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, false, why )
		|| !dmMakeDepthFallback( D.fbDepthCubeArr, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 6, true, why ) )
		return false;

	D.baseReady = true;
	return true;
}

DirectTwinLayout * dmEnsureTwinLayout( int twin, bool rt, std::string & why )
{
	DirectState & D = directSt();
	const int layoutKey = ( twin << 1 ) | ( rt ? 1 : 0 );
	auto it = D.layouts.find( layoutKey );
	if ( it != D.layouts.end() && it->second.valid )
		return &it->second;

	const std::uint32_t * vsW = nullptr, * psW = nullptr;
	std::size_t vsN = 0, psN = 0;
	WwVkPresent::objCellVs( twin, vsW, vsN );
	WwVkPresent::objCellPs( twin, rt, psW, psN );
	if ( !vsW || !vsN || !psW || !psN ) {
		why = "no SPIR-V for twin " + std::to_string( twin ) + ( rt ? " (rt)" : "" );
		return nullptr;
	}

	DirectTwinLayout L {};
	L.twin = twin;
	L.rt = rt;
	if ( !WwVkPresent::spvReflect( vsW, vsN, L.vm, why ) || !WwVkPresent::spvReflect( psW, psN, L.pm, why ) )
		return nullptr;

	// Merge set-0 bindings from VS + PS
	std::map<std::uint32_t, WwVkPresent::SpvBind> byBind;
	for ( const auto & b : L.vm.binds ) {
		if ( b.set != 0 ) continue;
		auto & dst = byBind[b.binding];
		dst = b;
		dst.stages = VK_SHADER_STAGE_VERTEX_BIT;
	}
	for ( const auto & b : L.pm.binds ) {
		if ( b.set != 0 ) continue;
		auto itB = byBind.find( b.binding );
		if ( itB == byBind.end() ) {
			auto & dst = byBind[b.binding];
			dst = b;
			dst.stages = VK_SHADER_STAGE_FRAGMENT_BIT;
		} else {
			itB->second.stages |= VK_SHADER_STAGE_FRAGMENT_BIT;
		}
	}
	const std::uint16_t kBaseMapSlot = dmInternSlot( "BaseMap" );
	std::vector<VkDescriptorSetLayoutBinding> vkBinds;
	for ( const auto & kv : byBind ) {
		L.merged.push_back( kv.second );
		DirectMergedBind fb {};
		fb.b = kv.second;
		const std::uint32_t cnt = std::max<std::uint32_t>( fb.b.count, 1u );
		VkDescriptorType descType = VkDescriptorType( kv.second.type );
		if ( fb.b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ) {
			descType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			fb.isGlobalUbo = fb.b.name.find( "GlobalUniforms" ) != std::string::npos
				|| fb.b.name.find( "globalUniforms" ) != std::string::npos;
			fb.isShadowUbo = ( fb.b.binding == 1u )
				|| fb.b.name.find( "wwShadowFrame" ) != std::string::npos;
			fb.isSkinningUbo = fb.b.name.find( "skinning" ) != std::string::npos
				|| fb.b.name.find( "Skinning" ) != std::string::npos
				|| fb.b.name.find( "bone" ) != std::string::npos;
			fb.isVsOnly = ( fb.b.stages & VK_SHADER_STAGE_VERTEX_BIT ) != 0
				&& ( fb.b.stages & VK_SHADER_STAGE_FRAGMENT_BIT ) == 0;
			const std::uint8_t role = fb.isGlobalUbo ? 0u : fb.isShadowUbo ? 1u : fb.isSkinningUbo ? 2u : fb.isVsOnly ? 3u : 4u;
			L.dynUboRoles.push_back( role );
			L.dynUboRanges.push_back( std::max<VkDeviceSize>( fb.b.bytes, 16u ) );
		} else if ( fb.b.type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER ) {
			fb.baseName = fb.b.name;
			fb.baseSlotId = dmInternSlot( fb.baseName.c_str() );
		} else if ( fb.b.type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ) {
			fb.baseName = fb.b.name;
			fb.baseSlotId = dmInternSlot( fb.baseName.c_str() );
			fb.indexedNames.resize( cnt );
			fb.indexedSlotIds.resize( cnt );
			for ( std::uint32_t ei = 0; ei < cnt; ei++ ) {
				fb.indexedNames[ei] = fb.baseName + "[" + std::to_string( ei ) + "]";
				fb.indexedSlotIds[ei] = dmInternSlot( fb.indexedNames[ei].c_str() );
			}
			fb.isRefrSrc = ( fb.baseName == "RefractionSrc" );
			fb.isTexUnits = ( fb.baseName == "textureUnits" );
			fb.baseMapSlotId = kBaseMapSlot;
			fb.isDepthCmp = ( fb.baseName == "csmMap" || fb.baseName == "cellShadow" );
			fb.isNormalLike = fb.baseName.find( "Normal" ) != std::string::npos
				|| fb.baseName.find( "BacklightMap" ) != std::string::npos
				|| fb.baseName.find( "InnerMap" ) != std::string::npos
				|| fb.baseName.find( "LightMask" ) != std::string::npos;
			fb.isBaseLike = fb.baseName.find( "Base" ) != std::string::npos
				|| fb.baseName.find( "Diffuse" ) != std::string::npos
				|| fb.baseName.find( "Rmaos" ) != std::string::npos
				|| fb.baseName.find( "Spec" ) != std::string::npos
				|| fb.baseName.find( "EnvironmentMap" ) != std::string::npos
				|| fb.baseName.find( "bolt" ) != std::string::npos
				|| fb.isTexUnits;
		} else if ( fb.b.type == VK_DESCRIPTOR_TYPE_SAMPLER ) {
			fb.isShadowCmp = fb.b.name.find( "Shadow" ) != std::string::npos
				|| fb.b.name.find( "shadow" ) != std::string::npos
				|| fb.b.name.find( "Csm" ) != std::string::npos
				|| fb.b.name.find( "csm" ) != std::string::npos;
			std::string base = fb.b.name;
			if ( !base.empty() && base[0] == '_' )
				base.erase( 0, 1 );
			const std::string suf = "_sampler";
			if ( base.size() > suf.size() && base.compare( base.size() - suf.size(), suf.size(), suf ) == 0 )
				base.erase( base.size() - suf.size() );
			fb.baseName = std::move( base );
			fb.baseSlotId = dmInternSlot( fb.baseName.c_str() );
			fb.indexedNames.resize( cnt );
			fb.indexedSlotIds.resize( cnt );
			for ( std::uint32_t ei = 0; ei < cnt; ei++ ) {
				fb.indexedNames[ei] = fb.baseName + "[" + std::to_string( ei ) + "]";
				fb.indexedSlotIds[ei] = dmInternSlot( fb.indexedNames[ei].c_str() );
			}
			fb.isTexUnits = ( fb.baseName == "textureUnits" );
			fb.baseMapSlotId = kBaseMapSlot;
			fb.defClamp = ( fb.baseName == "GreyscaleMap" || fb.baseName == "RefractionSrc" ) ? 0u : 3u;
		}
		L.fastBinds.push_back( std::move( fb ) );
		VkDescriptorSetLayoutBinding kb {};
		kb.binding = kv.second.binding;
		kb.descriptorType = descType;
		kb.descriptorCount = cnt;
		kb.stageFlags = kv.second.stages;
		vkBinds.push_back( kb );
	}

	Vk & v = vk();
	VkDescriptorSetLayoutCreateInfo dli { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	dli.bindingCount = std::uint32_t( vkBinds.size() );
	dli.pBindings = vkBinds.data();
	if ( v.vkCreateDescriptorSetLayout( v.dev, &dli, nullptr, &L.dsl ) != VK_SUCCESS ) {
		why = "vkCreateDescriptorSetLayout (direct) failed";
		return nullptr;
	}
	VkPipelineLayoutCreateInfo pli { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	pli.setLayoutCount = 1;
	pli.pSetLayouts = &L.dsl;
	if ( v.vkCreatePipelineLayout( v.dev, &pli, nullptr, &L.pl ) != VK_SUCCESS
		|| !fxModule( vsW, vsN * 4, L.vsMod )
		|| !fxModule( psW, psN * 4, L.psMod ) ) {
		if ( L.vsMod ) v.vkDestroyShaderModule( v.dev, L.vsMod, nullptr );
		if ( L.psMod ) v.vkDestroyShaderModule( v.dev, L.psMod, nullptr );
		if ( L.pl ) v.vkDestroyPipelineLayout( v.dev, L.pl, nullptr );
		v.vkDestroyDescriptorSetLayout( v.dev, L.dsl, nullptr );
		why = "vkCreatePipelineLayout/ShaderModule (direct) failed";
		return nullptr;
	}
	L.valid = true;
	auto res = D.layouts.emplace( layoutKey, std::move( L ) );
	return &res.first->second;
}

bool dmEnsureRefrCopy( int w, int h, VkFormat fmt, std::string & why )
{
	DirectState & D = directSt();
	if ( D.refrCopy.img && D.refrCopy.w == w && D.refrCopy.h == h && D.refrCopy.fmt == fmt )
		return true;
	dmWaitAllDirectFences();
	dmDestroyTex( D.refrCopy );
	Vk & v = vk();
	VkImageCreateInfo ici { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = fmt;
	ici.extent = { std::uint32_t( std::max( w, 1 ) ), std::uint32_t( std::max( h, 1 ) ), 1 };
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if ( v.vkCreateImage( v.dev, &ici, nullptr, &D.refrCopy.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (direct refrCopy) failed";
		return false;
	}
	VkMemoryRequirements mr {};
	v.vkGetImageMemoryRequirements( v.dev, D.refrCopy.img, &mr );
	const std::uint32_t mt = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( mt == UINT32_MAX ) {
		dmDestroyTex( D.refrCopy );
		why = "no device-local memory for direct refrCopy";
		return false;
	}
	VkMemoryAllocateInfo mai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if ( v.vkAllocateMemory( v.dev, &mai, nullptr, &D.refrCopy.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, D.refrCopy.img, D.refrCopy.mem, 0 ) != VK_SUCCESS ) {
		dmDestroyTex( D.refrCopy );
		why = "vkAllocateMemory/Bind (direct refrCopy) failed";
		return false;
	}
	VkImageViewCreateInfo vci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vci.image = D.refrCopy.img;
	vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vci.format = fmt;
	vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	if ( v.vkCreateImageView( v.dev, &vci, nullptr, &D.refrCopy.view ) != VK_SUCCESS ) {
		dmDestroyTex( D.refrCopy );
		why = "vkCreateImageView (direct refrCopy) failed";
		return false;
	}
	D.refrCopy.fmt = fmt;
	D.refrCopy.w = w;
	D.refrCopy.h = h;
	D.refrCopy.levels = 1;
	D.refrCopy.isCube = false;
	return true;
}

bool dmEnsureRenderPassAndFbs( std::string & why )
{
	Vk & v = vk();
	View & V = view();
	DirectState & D = directSt();
	const int samples = std::max( V.samples, 1 );
	if ( D.rp && D.rpSamples == samples && D.fbGen == V.gen && D.fb[0] )
		return true;

	dmWaitAllDirectFences();
	for ( int k = 0; k < kViewSlots; k++ ) {
		if ( D.fb[k] ) { v.vkDestroyFramebuffer( v.dev, D.fb[k], nullptr ); D.fb[k] = VK_NULL_HANDLE; }
	}
	if ( D.rp && D.rpSamples != samples ) {
		for ( auto & kv : D.pipes )
			if ( kv.second ) v.vkDestroyPipeline( v.dev, kv.second, nullptr );
		D.pipes.clear();
		v.vkDestroyRenderPass( v.dev, D.rp, nullptr );
		D.rp = VK_NULL_HANDLE;
		if ( D.rpLoad ) { v.vkDestroyRenderPass( v.dev, D.rpLoad, nullptr ); D.rpLoad = VK_NULL_HANDLE; }
		D.rpSamples = 0;
	}
	if ( !D.rp ) {
		VkAttachmentDescription atts[2] {};
		atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
		atts[0].samples = VkSampleCountFlagBits( samples );
		atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;

		atts[1].format = VK_FORMAT_D24_UNORM_S8_UINT;
		atts[1].samples = VkSampleCountFlagBits( samples );
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts[1].finalLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkAttachmentReference colRef { 0, VK_IMAGE_LAYOUT_GENERAL };
		VkAttachmentReference depRef { 1, VK_IMAGE_LAYOUT_GENERAL };
		VkSubpassDescription sub {};
		sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sub.colorAttachmentCount = 1;
		sub.pColorAttachments = &colRef;
		sub.pDepthStencilAttachment = &depRef;

		VkSubpassDependency deps[2] {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
			| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
			| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
			| VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
			| VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;

		VkRenderPassCreateInfo rpci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &sub;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &D.rp ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (direct) failed";
			return false;
		}
		// Compatible continuation render pass (LOAD_OP_LOAD) for post-refraction-copy draws
		atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[0].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &D.rpLoad ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (direct load) failed";
			return false;
		}
		D.rpSamples = samples;
	}
	for ( int k = 0; k < kViewSlots; k++ ) {
		const ViewSlot & s = V.slot[k];
		if ( !s.colorView || !s.dsView ) {
			why = "view slot has no colorView/dsView";
			return false;
		}
		const VkImageView ivs[2] = { s.colorView, s.dsView };
		VkFramebufferCreateInfo fbci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
		fbci.renderPass = D.rp;
		fbci.attachmentCount = 2;
		fbci.pAttachments = ivs;
		fbci.width = std::uint32_t( V.w );
		fbci.height = std::uint32_t( V.h );
		fbci.layers = 1;
		if ( v.vkCreateFramebuffer( v.dev, &fbci, nullptr, &D.fb[k] ) != VK_SUCCESS ) {
			why = "vkCreateFramebuffer (direct) failed";
			return false;
		}
	}
	D.fbGen = V.gen;
	return true;
}

bool dmEnsureHdrRpAndFb( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	DirectState & D = directSt();
	if ( !T.colorView || !T.dsView || T.w < 1 || T.h < 1 ) {
		why = "toneFrame not ready for directBeginHdr";
		return false;
	}
	const int samples = std::max( T.samples, 1 );
	if ( D.rpHdr && D.rpHdrSamples == samples && D.fbHdr && D.fbHdrColor == T.colorView && D.fbHdrDs == T.dsView
		&& D.fbHdrW == T.w && D.fbHdrH == T.h )
		return true;

	dmWaitAllDirectFences();
	if ( D.fbHdr ) { v.vkDestroyFramebuffer( v.dev, D.fbHdr, nullptr ); D.fbHdr = VK_NULL_HANDLE; }
	D.fbHdrColor = D.fbHdrDs = VK_NULL_HANDLE;
	D.fbHdrW = D.fbHdrH = 0;
	if ( D.rpHdr && D.rpHdrSamples != samples ) {
		for ( auto & kv : D.pipes )
			if ( kv.first.targetMode == 1 && kv.second ) { v.vkDestroyPipeline( v.dev, kv.second, nullptr ); kv.second = VK_NULL_HANDLE; }
		D.pipes.erase( std::remove_if( D.pipes.begin(), D.pipes.end(), []( const auto & p ) { return p.second == VK_NULL_HANDLE; } ), D.pipes.end() );
		v.vkDestroyRenderPass( v.dev, D.rpHdr, nullptr );
		D.rpHdr = VK_NULL_HANDLE;
		if ( D.rpHdrLoad ) { v.vkDestroyRenderPass( v.dev, D.rpHdrLoad, nullptr ); D.rpHdrLoad = VK_NULL_HANDLE; }
		D.rpHdrSamples = 0;
	}
	if ( !D.rpHdr ) {
		VkAttachmentDescription atts[2] {};
		atts[0].format = VK_FORMAT_R16G16B16A16_SFLOAT;
		atts[0].samples = VkSampleCountFlagBits( samples );
		atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;

		atts[1].format = VK_FORMAT_D24_UNORM_S8_UINT;
		atts[1].samples = VkSampleCountFlagBits( samples );
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts[1].finalLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkAttachmentReference colRef { 0, VK_IMAGE_LAYOUT_GENERAL };
		VkAttachmentReference depRef { 1, VK_IMAGE_LAYOUT_GENERAL };
		VkSubpassDescription sub {};
		sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sub.colorAttachmentCount = 1;
		sub.pColorAttachments = &colRef;
		sub.pDepthStencilAttachment = &depRef;

		VkSubpassDependency deps[2] {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
			| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;

		VkRenderPassCreateInfo rpci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &sub;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &D.rpHdr ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (direct HDR) failed";
			return false;
		}
		atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[0].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &D.rpHdrLoad ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (direct HDR load) failed";
			return false;
		}
		D.rpHdrSamples = samples;
	}
	const VkImageView ivs[2] = { T.colorView, T.dsView };
	VkFramebufferCreateInfo fbci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
	fbci.renderPass = D.rpHdr;
	fbci.attachmentCount = 2;
	fbci.pAttachments = ivs;
	fbci.width = std::uint32_t( T.w );
	fbci.height = std::uint32_t( T.h );
	fbci.layers = 1;
	if ( v.vkCreateFramebuffer( v.dev, &fbci, nullptr, &D.fbHdr ) != VK_SUCCESS ) {
		why = "vkCreateFramebuffer (direct HDR) failed";
		return false;
	}
	D.fbHdrColor = T.colorView;
	D.fbHdrDs = T.dsView;
	D.fbHdrW = T.w;
	D.fbHdrH = T.h;
	return true;
}

bool dmEnsureGbufRpAndFb( std::string & why )
{
	Vk & v = vk();
	DirectState & D = directSt();
	const Shared * col = sharedFind( D.gbufKey );
	const Shared * dep = sharedFind( D.gbufDepthKey );
	if ( !col || !col->view || !dep || !( dep->attView || dep->view ) ) {
		why = "directBeginGbuf: missing native gbuf/depth sharedTarget";
		return false;
	}
	const VkImageView colV = col->view;
	const VkImageView depV = dep->attView ? dep->attView : dep->view;
	const VkFormat depFmt = dep->fmt != VK_FORMAT_UNDEFINED ? dep->fmt : VK_FORMAT_D24_UNORM_S8_UINT;
	const int fbW = std::max( D.gbufW > 0 ? D.gbufW : col->w, 1 );
	const int fbH = std::max( D.gbufH > 0 ? D.gbufH : col->h, 1 );
	const std::uint64_t sGen = sharedGen();
	if ( D.rpGbuf && D.rpGbufDepthFmt == depFmt ) {
		for ( const DirectGbufFbEntry & e : D.fbGbufCache ) {
			if ( e.colV == colV && e.depV == depV && e.depFmt == depFmt && e.w == fbW && e.h == fbH && e.gen == sGen ) {
				D.fbGbufCur = e.fb;
				return true;
			}
		}
	}

	if ( !D.fbGbufCache.empty() && ( D.rpGbufDepthFmt != depFmt || D.fbGbufCache[0].gen != sGen || D.fbGbufCache.size() >= 8u ) ) {
		dmWaitAllDirectFences();
		for ( const DirectGbufFbEntry & e : D.fbGbufCache )
			if ( e.fb ) v.vkDestroyFramebuffer( v.dev, e.fb, nullptr );
		D.fbGbufCache.clear();
		D.fbGbufCur = VK_NULL_HANDLE;
	}
	if ( D.rpGbuf && D.rpGbufDepthFmt != depFmt ) {
		dmWaitAllDirectFences();
		for ( auto & kv : D.pipes )
			if ( kv.first.targetMode == 2 && kv.second ) { v.vkDestroyPipeline( v.dev, kv.second, nullptr ); kv.second = VK_NULL_HANDLE; }
		D.pipes.erase( std::remove_if( D.pipes.begin(), D.pipes.end(), []( const auto & p ) { return p.second == VK_NULL_HANDLE; } ), D.pipes.end() );
		v.vkDestroyRenderPass( v.dev, D.rpGbuf, nullptr );
		D.rpGbuf = VK_NULL_HANDLE;
		if ( D.rpGbufLoadDepth ) { v.vkDestroyRenderPass( v.dev, D.rpGbufLoadDepth, nullptr ); D.rpGbufLoadDepth = VK_NULL_HANDLE; }
		D.rpGbufDepthFmt = VK_FORMAT_UNDEFINED;
	}
	if ( !D.rpGbuf ) {
		VkAttachmentDescription atts[2] {};
		atts[0].format = VK_FORMAT_R32G32B32A32_SFLOAT;
		atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
		atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;

		atts[1].format = depFmt;
		atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts[1].finalLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkAttachmentReference colRef { 0, VK_IMAGE_LAYOUT_GENERAL };
		VkAttachmentReference depRef { 1, VK_IMAGE_LAYOUT_GENERAL };
		VkSubpassDescription sub {};
		sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sub.colorAttachmentCount = 1;
		sub.pColorAttachments = &colRef;
		sub.pDepthStencilAttachment = &depRef;

		VkSubpassDependency deps[2] {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
			| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;

		VkRenderPassCreateInfo rpci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &sub;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &D.rpGbuf ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (direct Gbuf) failed";
			return false;
		}
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		if ( v.vkCreateRenderPass( v.dev, &rpci, nullptr, &D.rpGbufLoadDepth ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (direct Gbuf loadDepth) failed";
			return false;
		}
		D.rpGbufDepthFmt = depFmt;
	}
	const VkImageView ivs[2] = { colV, depV };
	VkFramebufferCreateInfo fbci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
	fbci.renderPass = D.rpGbuf;
	fbci.attachmentCount = 2;
	fbci.pAttachments = ivs;
	fbci.width = std::uint32_t( fbW );
	fbci.height = std::uint32_t( fbH );
	fbci.layers = 1;
	VkFramebuffer newFb = VK_NULL_HANDLE;
	if ( v.vkCreateFramebuffer( v.dev, &fbci, nullptr, &newFb ) != VK_SUCCESS ) {
		why = "vkCreateFramebuffer (direct Gbuf) failed";
		return false;
	}
	D.fbGbufCache.push_back( DirectGbufFbEntry { newFb, colV, depV, depFmt, fbW, fbH, sGen } );
	D.fbGbufCur = newFb;
	return true;
}

VkPipeline dmEnsurePipe( const DirectPipeKey & key, DirectTwinLayout & L, std::string & why )
{
	DirectState & D = directSt();
	for ( const auto & kv : D.pipes )
		if ( kv.first == key )
			return kv.second;

	Vk & v = vk();
	VkPipelineShaderStageCreateInfo stages[2] {};
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = L.vsMod;
	stages[0].pName = "main";
	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = L.psMod;
	stages[1].pName = "main";

	const VkVertexInputBindingDescription vbinds[2] = {
		{ 0, sizeof( DirectVert ), VK_VERTEX_INPUT_RATE_VERTEX },
		{ 1, 0, VK_VERTEX_INPUT_RATE_INSTANCE }  // zero constant buffer for unused TEXCOORD9..15 (instance rate avoids vertex-rate stride=0 quirks)
	};
	std::vector<VkVertexInputAttributeDescription> vattrs;
	for ( const WwVkPresent::SpvIo & in : L.vm.inputs ) {
		const std::size_t at = in.name.find( "TEXCOORD" );
		const int glLoc = ( at != std::string::npos ) ? std::atoi( in.name.c_str() + at + 8 ) : int( in.location );
		for ( std::uint32_t j = 0; j < in.locs; j++ ) {
			const int loc = glLoc + int( j );
			VkVertexInputAttributeDescription a {};
			a.location = in.location + j;
			switch ( loc ) {
			case 0: a.binding = 0; a.format = VK_FORMAT_R32G32B32_SFLOAT;    a.offset = offsetof( DirectVert, pos ); break;
			case 1: a.binding = 0; a.format = VK_FORMAT_R32G32B32A32_SFLOAT; a.offset = offsetof( DirectVert, col ); break;
			case 2:
				if ( key.twin == 19 ) {  // boltstrip_vs: TEXCOORD2 is vertexUV (float2)
					a.binding = 0; a.format = VK_FORMAT_R32G32_SFLOAT; a.offset = offsetof( DirectVert, uv0 );
				} else {
					a.binding = 0; a.format = VK_FORMAT_R32G32B32_SFLOAT; a.offset = offsetof( DirectVert, norm );
				}
				break;
			case 3: a.binding = 0; a.format = VK_FORMAT_R32G32B32_SFLOAT;    a.offset = offsetof( DirectVert, tan ); break;
			case 4: a.binding = 0; a.format = VK_FORMAT_R32G32B32_SFLOAT;    a.offset = offsetof( DirectVert, bitan ); break;
			case 5: a.binding = 0; a.format = VK_FORMAT_R32G32B32A32_SFLOAT; a.offset = offsetof( DirectVert, bw ); break;
			case 6: a.binding = 0; a.format = VK_FORMAT_R32G32B32A32_SFLOAT; a.offset = offsetof( DirectVert, bi ); break;
			case 7: a.binding = 0; a.format = VK_FORMAT_R32G32_SFLOAT;       a.offset = offsetof( DirectVert, uv0 ); break;
			case 8: a.binding = 0; a.format = VK_FORMAT_R32G32_SFLOAT;       a.offset = offsetof( DirectVert, uv1 ); break;
			default: a.binding = 1; a.format = VK_FORMAT_R32G32B32A32_SFLOAT; a.offset = 0; break;
			}
			vattrs.push_back( a );
		}
	}

	VkPipelineVertexInputStateCreateInfo vis { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vis.vertexBindingDescriptionCount = 2;
	vis.pVertexBindingDescriptions = vbinds;
	vis.vertexAttributeDescriptionCount = std::uint32_t( vattrs.size() );
	vis.pVertexAttributeDescriptions = vattrs.data();

	VkPipelineInputAssemblyStateCreateInfo ias { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportDepthClipControlCreateInfoEXT cc { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT };
	cc.negativeOneToOne = VK_TRUE;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.pNext = v.clipControl ? &cc : nullptr;
	vps.viewportCount = 1;
	vps.scissorCount = 1;

	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = key.wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
	rs.cullMode = key.twoSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
	rs.frontFace = VK_FRONT_FACE_CLOCKWISE;  // matches vkobjpipe.inc:807 (view().slot uses GL-convention Y-flipped blit)
	rs.depthBiasEnable = key.depthBias ? VK_TRUE : VK_FALSE;
	rs.depthBiasConstantFactor = -1.0f;
	rs.depthBiasSlopeFactor = -1.0f;
	rs.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = VkSampleCountFlagBits( key.samples );

	VkPipelineDepthStencilStateCreateInfo ds { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	ds.depthTestEnable = key.depthTest ? VK_TRUE : VK_FALSE;
	ds.depthWriteEnable = key.depthWrite ? VK_TRUE : VK_FALSE;
	ds.depthCompareOp = key.depthFunc <= 7u ? VkCompareOp( key.depthFunc ) : VK_COMPARE_OP_LESS_OR_EQUAL;
	if ( key.stencilTest ) {
		ds.stencilTestEnable = VK_TRUE;
		VkStencilOpState stOp {};
		stOp.failOp = VK_STENCIL_OP_KEEP;
		stOp.depthFailOp = VK_STENCIL_OP_KEEP;
		stOp.passOp = key.stencilPassOp <= 7u ? VkStencilOp( key.stencilPassOp ) : VK_STENCIL_OP_REPLACE;
		stOp.compareOp = key.stencilCompareOp <= 7u ? VkCompareOp( key.stencilCompareOp ) : VK_COMPARE_OP_ALWAYS;
		stOp.compareMask = key.stencilCompareMask;
		stOp.writeMask = key.stencilWriteMask;
		stOp.reference = key.stencilRef;
		ds.front = stOp;
		ds.back = stOp;
	}

	VkPipelineColorBlendAttachmentState cba {};
	cba.blendEnable = ( key.targetMode != 2 && key.blendOn ) ? VK_TRUE : VK_FALSE;
	cba.srcColorBlendFactor = VkBlendFactor( key.srcColor );
	cba.dstColorBlendFactor = VkBlendFactor( key.dstColor );
	cba.colorBlendOp = VK_BLEND_OP_ADD;
	cba.srcAlphaBlendFactor = VkBlendFactor( key.srcAlpha );
	cba.dstAlphaBlendFactor = VkBlendFactor( key.dstAlpha );
	cba.alphaBlendOp = VK_BLEND_OP_ADD;
	cba.colorWriteMask = 0xFu;

	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cbs.attachmentCount = 1;
	cbs.pAttachments = &cba;

	const VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS };
	VkPipelineDynamicStateCreateInfo dys { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dys.dynamicStateCount = 3;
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
	gp.layout = L.pl;
	gp.renderPass = ( key.targetMode == 1 ) ? D.rpHdr : ( key.targetMode == 2 ) ? D.rpGbuf : D.rp;

	VkPipeline pipe = VK_NULL_HANDLE;
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &pipe ) != VK_SUCCESS ) {
		why = "vkCreateGraphicsPipelines (direct) failed";
		return VK_NULL_HANDLE;
	}
	D.pipes.emplace_back( key, pipe );
	return pipe;
}

void dmResetDsCacheIfNeeded()
{
	DirectState & D = directSt();
	Vk & v = vk();
	const std::uint64_t dg = WwVkPresent::directCacheGen();
	const std::uint64_t sg = sharedGen();
	const std::uint64_t ug = D.uboBufGen;
	const VkImageView rv = D.refrCopy.view;
	if ( D.dsCacheDirectGen == dg && D.dsCacheSharedGen == sg && D.dsCacheUboGen == ug && D.dsCacheRefrView == rv )
		return;
	dmWaitAllDirectFences();
	for ( VkDescriptorPool pool : D.dpools )
		if ( pool ) D.pfnResetDpool( v.dev, pool, 0 );
	D.dpoolCurIdx = 0;
	D.dpoolCurUsed = 0;
	D.matDsCache.clear();
	D.dsCacheDirectGen = dg;
	D.dsCacheSharedGen = sg;
	D.dsCacheUboGen = ug;
	D.dsCacheRefrView = rv;
}

bool dmAllocPersistentDs( VkDescriptorSetLayout dsl, VkDescriptorSet & outDs, std::string & why )
{
	DirectState & D = directSt();
	Vk & v = vk();
	outDs = VK_NULL_HANDLE;
	if ( D.dpoolCurIdx < D.dpools.size() && D.dpoolCurUsed >= DirectState::kDpoolChunk ) {
		D.dpoolCurIdx++;
		D.dpoolCurUsed = 0;
	}
	if ( D.dpoolCurIdx >= D.dpools.size() ) {
		const std::uint32_t cap = DirectState::kDpoolChunk;
		const VkDescriptorPoolSize sizes[4] = {
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, cap * 8u },
			{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, cap * 64u },
			{ VK_DESCRIPTOR_TYPE_SAMPLER, cap * 64u },
			{ VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, cap * 10u }
		};
		VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
		pci.maxSets = cap;
		pci.poolSizeCount = 4;
		pci.pPoolSizes = sizes;
		VkDescriptorPool pool = VK_NULL_HANDLE;
		if ( v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &pool ) != VK_SUCCESS ) {
			why = "vkCreateDescriptorPool (direct persistent) failed";
			return false;
		}
		D.dpools.push_back( pool );
		D.dpoolCurIdx = D.dpools.size() - 1;
		D.dpoolCurUsed = 0;
	}
	VkDescriptorSetAllocateInfo dsai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dsai.descriptorPool = D.dpools[D.dpoolCurIdx];
	dsai.descriptorSetCount = 1;
	dsai.pSetLayouts = &dsl;
	if ( v.vkAllocateDescriptorSets( v.dev, &dsai, &outDs ) != VK_SUCCESS ) {
		why = "vkAllocateDescriptorSets (direct persistent) failed";
		return false;
	}
	D.dpoolCurUsed++;
	return true;
}

struct DmMeshJob
{
	std::uint64_t hash;
	const WwVkPresent::DirectMeshDesc * m;
	std::uint64_t outHandle;
};

bool dmMeshUploadWorker( void * arg, std::string & why )
{
	auto * J = static_cast<DmMeshJob *>( arg );
	DirectState & D = directSt();
	if ( !dmEnsureBase( why ) )
		return false;
	auto it = D.meshes.find( J->hash );
	if ( it != D.meshes.end() ) {
		J->outHandle = J->hash;
		return true;
	}
	const WwVkPresent::DirectMeshDesc & m = *J->m;
	std::vector<DirectVert> vtx( m.vertCount );
	dmPackVerts( m, vtx.data() );

	const VkDeviceSize vbBytes = VkDeviceSize( vtx.size() ) * sizeof( DirectVert );
	const bool useIdx32 = ( m.indices32 != nullptr && m.indexCount > 0 );
	const void * idxSrc = useIdx32 ? static_cast<const void *>( m.indices32 ) : static_cast<const void *>( m.indices );
	const VkDeviceSize ibBytes = ( idxSrc && m.indexCount > 0 )
		? VkDeviceSize( m.indexCount ) * ( useIdx32 ? sizeof( std::uint32_t ) : sizeof( std::uint16_t ) ) : 0;
	const VkDeviceSize ibOff = ( vbBytes + 15u ) & ~VkDeviceSize( 15u );
	static const bool hostMesh = ( std::getenv( "WW_VK_DIRECT_HOST_MESH" ) != nullptr && std::getenv( "WW_VK_DIRECT_HOST_MESH" )[0] == '1' );
	DirectMeshGpu gpu {};
	if ( hostMesh ) {
		void * vp = nullptr;
		void * ip = nullptr;
		if ( !dmAllocBuf( vbBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				gpu.vb, gpu.vbMem, &vp, why ) )
			return false;
		std::memcpy( vp, vtx.data(), std::size_t( vbBytes ) );
		if ( ibBytes > 0 ) {
			if ( !dmAllocBuf( ibBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					gpu.ib, gpu.ibMem, &ip, why ) ) {
				Vk & v = vk();
				v.vkDestroyBuffer( v.dev, gpu.vb, nullptr );
				v.vkFreeMemory( v.dev, gpu.vbMem, nullptr );
				return false;
			}
			std::memcpy( ip, idxSrc, std::size_t( ibBytes ) );
		}
	} else {
		if ( !dmEnsureStage( ibOff + ibBytes, why ) )
			return false;
		std::memcpy( D.stagePtr, vtx.data(), std::size_t( vbBytes ) );
		if ( ibBytes > 0 )
			std::memcpy( D.stagePtr + ibOff, idxSrc, std::size_t( ibBytes ) );

		if ( !dmAllocBuf( vbBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, gpu.vb, gpu.vbMem, nullptr, why ) )
			return false;
		auto freeGpu = [&]() {
			Vk & vv = vk();
			if ( gpu.ib ) { vv.vkDestroyBuffer( vv.dev, gpu.ib, nullptr ); gpu.ib = VK_NULL_HANDLE; }
			if ( gpu.ibMem ) { vv.vkFreeMemory( vv.dev, gpu.ibMem, nullptr ); gpu.ibMem = VK_NULL_HANDLE; }
			if ( gpu.vb ) { vv.vkDestroyBuffer( vv.dev, gpu.vb, nullptr ); gpu.vb = VK_NULL_HANDLE; }
			if ( gpu.vbMem ) { vv.vkFreeMemory( vv.dev, gpu.vbMem, nullptr ); gpu.vbMem = VK_NULL_HANDLE; }
		};
		if ( ibBytes > 0 && !dmAllocBuf( ibBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, gpu.ib, gpu.ibMem, nullptr, why ) ) {
			freeGpu();
			return false;
		}

		Vk & v = vk();
		v.vkResetCommandBuffer( D.xferCmd, 0 );
		VkCommandBufferBeginInfo cbi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		if ( v.vkBeginCommandBuffer( D.xferCmd, &cbi ) != VK_SUCCESS ) {
			freeGpu();
			why = "vkBeginCommandBuffer (direct mesh) failed";
			return false;
		}
		VkBufferCopy vc { 0, 0, vbBytes };
		D.pfnCmdCopyBuf( D.xferCmd, D.stageBuf, gpu.vb, 1, &vc );
		if ( ibBytes > 0 ) {
			VkBufferCopy ic { ibOff, 0, ibBytes };
			D.pfnCmdCopyBuf( D.xferCmd, D.stageBuf, gpu.ib, 1, &ic );
		}
		VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
		v.vkCmdPipelineBarrier( D.xferCmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
			0, 1, &mb, 0, nullptr, 0, nullptr );
		if ( !dmSubmitXfer( why ) ) {
			freeGpu();
			return false;
		}
	}

	gpu.vertCount = std::uint32_t( m.vertCount );
	gpu.indexCount = std::uint32_t( m.indexCount );
	gpu.idx32 = useIdx32;
	D.meshes.emplace( J->hash, gpu );
	static const bool dumpMesh = ( std::getenv( "WW_VK_PURE_DUMP" ) != nullptr && std::getenv( "WW_VK_PURE_DUMP" )[0] == '1' );
	if ( dumpMesh ) {
		std::fprintf( stderr, "  [vkmesh] hash=0x%llx host=%d nv=%u ni=%u vbBytes=%llu ibBytes=%llu\n",
			static_cast<unsigned long long>( J->hash ), int( hostMesh ), gpu.vertCount, gpu.indexCount,
			static_cast<unsigned long long>( vbBytes ), static_cast<unsigned long long>( ibBytes ) );
	}
	J->outHandle = J->hash;
	return true;
}

struct DmTexJob
{
	std::uint64_t hash;
	VkFormat fmt;
	int w, h, levels;
	bool isCube;
	const WwVkPresent::DirectTexMip * mips;
	std::size_t mipCount;
	const std::uint8_t * swz;
	bool skipSrgb;
	std::uint64_t outHandle;
};

bool dmTexUploadWorker( void * arg, std::string & why )
{
	auto * J = static_cast<DmTexJob *>( arg );
	DirectState & D = directSt();
	if ( !dmEnsureBase( why ) )
		return false;
	auto it = D.textures.find( J->hash );
	if ( it != D.textures.end() ) {
		J->outHandle = J->hash;
		return true;
	}
	DirectTexGpu tex {};
	if ( !dmMakeTexInternal( tex, J->fmt, J->w, J->h, J->levels, J->isCube, J->mips, J->mipCount, J->swz, J->skipSrgb, why ) )
		return false;
	D.textures.emplace( J->hash, tex );
	J->outHandle = J->hash;
	return true;
}

bool dmRenderWorker( void *, std::string & why )
{
	DirectState & D = directSt();
	Vk & v = vk();
	View & V = view();
	if ( !dmEnsureBase( why ) )
		return false;

	int targetW = 0, targetH = 0, targetSamples = 1;
	VkFormat targetFmt = VK_FORMAT_R8G8B8A8_UNORM;
	VkImage targetColorImg = VK_NULL_HANDLE;
	VkRenderPass activeRp = VK_NULL_HANDLE;
	VkRenderPass activeRpLoad = VK_NULL_HANDLE;
	VkFramebuffer activeFb = VK_NULL_HANDLE;

	if ( D.targetMode == 1 ) {
		if ( !dmEnsureHdrRpAndFb( why ) )
			return false;
		Tone & T = tone();
		targetW = T.w;
		targetH = T.h;
		targetSamples = std::max( T.samples, 1 );
		targetFmt = VK_FORMAT_R16G16B16A16_SFLOAT;
		targetColorImg = T.color;
		activeRp = D.clearOnBegin ? D.rpHdr : D.rpHdrLoad;
		activeRpLoad = D.rpHdrLoad;
		activeFb = D.fbHdr;
	} else if ( D.targetMode == 2 ) {
		if ( !dmEnsureGbufRpAndFb( why ) )
			return false;
		const Shared * col = sharedFind( D.gbufKey );
		targetW = std::max( D.gbufW > 0 ? D.gbufW : ( col ? col->w : 0 ), 1 );
		targetH = std::max( D.gbufH > 0 ? D.gbufH : ( col ? col->h : 0 ), 1 );
		targetSamples = 1;
		targetFmt = VK_FORMAT_R32G32B32A32_SFLOAT;
		targetColorImg = col ? col->img : VK_NULL_HANDLE;
		activeRp = D.gbufClearDepth ? D.rpGbuf : D.rpGbufLoadDepth;
		activeRpLoad = VK_NULL_HANDLE;
		activeFb = D.fbGbufCur;
	} else {
		if ( V.cur < 0 || V.cur >= kViewSlots ) {
			why = "no active Vulkan view slot";
			return false;
		}
		if ( !dmEnsureRenderPassAndFbs( why ) )
			return false;
		targetW = V.w;
		targetH = V.h;
		targetSamples = std::max( V.samples, 1 );
		targetFmt = VK_FORMAT_R8G8B8A8_UNORM;
		targetColorImg = V.slot[V.cur].color;
		activeRp = D.clearOnBegin ? D.rp : D.rpLoad;
		activeRpLoad = D.rpLoad;
		activeFb = D.fb[V.cur];
	}

	const double tPrep0 = nowMs();

	bool anyRefr = false;
	bool allOpaque = true;
	for ( const DirectQueuedDraw & q : D.queue ) {
		if ( q.needsRefractionCopy )
			anyRefr = true;
		if ( q.blendOn || q.needsRefractionCopy )
			allOpaque = false;
	}
	if ( D.targetMode == 2 )
		anyRefr = false;
	if ( anyRefr && !dmEnsureRefrCopy( targetW, targetH, targetFmt, why ) )
		return false;

	// Compute total dynamic UBO bytes needed for this pass (uboAlign-aligned slices)
	const VkDeviceSize uboAlign = D.uboAlign;
	auto alignUp = []( VkDeviceSize n, VkDeviceSize a ) { return ( n + a - 1 ) & ~( a - 1 ); };
	VkDeviceSize passUboNeed = 0;
	if ( !D.passGlobalData.empty() )
		passUboNeed += alignUp( D.passGlobalData.size(), uboAlign );
	if ( !D.frameShadowData.empty() )
		passUboNeed += alignUp( D.frameShadowData.size(), uboAlign );
	for ( const DirectQueuedDraw & q : D.queue ) {
		if ( q.globalLen > 0 ) passUboNeed += alignUp( q.globalLen, uboAlign );
		if ( q.shadowLen > 0 ) passUboNeed += alignUp( q.shadowLen, uboAlign );
		if ( q.boneLen > 0 ) passUboNeed += alignUp( q.boneLen, uboAlign );
		if ( q.vsLooseLen > 0 ) passUboNeed += alignUp( q.vsLooseLen, uboAlign );
		if ( q.psLooseLen > 0 ) passUboNeed += alignUp( q.psLooseLen, uboAlign );
	}
	if ( !dmEnsureUboArena( passUboNeed, why ) )
		return false;

	// Invalidate persistent DS cache ONLY when directCacheGen / sharedGen / uboBufGen / refrCopy.view changes
	dmResetDsCacheIfNeeded();

	// Pick next ring slot & wait only if 8 passes ago is still in flight
	const int slot = D.drawSlot;
	D.drawSlot = ( D.drawSlot + 1 ) % DirectState::kDirectRing;
	dmWaitDirectSlot( slot );

	// Upload any transient meshes queued this pass into disjoint host-visible ring VB+IB slice
	VkDeviceSize transVbBase = 0, transIbBase = 0;
	if ( !D.transVerts.empty() ) {
		const VkDeviceSize vbNeed = VkDeviceSize( D.transVerts.size() ) * sizeof( DirectVert );
		if ( !dmAllocTransRing( D.transVb, D.transVbMem, D.transVbPtr, D.transVbCap, D.transVbCursor, vbNeed,
				VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, transVbBase, why ) )
			return false;
		std::memcpy( D.transVbPtr + transVbBase, D.transVerts.data(), std::size_t( vbNeed ) );
	}
	if ( !D.transIndices.empty() ) {
		const VkDeviceSize ibNeed = VkDeviceSize( D.transIndices.size() ) * sizeof( std::uint16_t );
		if ( !dmAllocTransRing( D.transIb, D.transIbMem, D.transIbPtr, D.transIbCap, D.transIbCursor, ibNeed,
				VK_BUFFER_USAGE_INDEX_BUFFER_BIT, transIbBase, why ) )
			return false;
		std::memcpy( D.transIbPtr + transIbBase, D.transIndices.data(), std::size_t( ibNeed ) );
	}

	struct Prepared
	{
		VkPipeline pipe = VK_NULL_HANDLE;
		VkPipelineLayout pl = VK_NULL_HANDLE;
		VkDescriptorSet ds = VK_NULL_HANDLE;
		VkBuffer vb = VK_NULL_HANDLE;
		VkDeviceSize vbOff = 0;
		VkBuffer ib = VK_NULL_HANDLE;
		VkDeviceSize ibOff = 0;
		std::uint32_t vertCount = 0;
		std::uint32_t firstIdx = 0;
		std::uint32_t idxCount = 0;
		bool idx32 = false;
		std::uint32_t dynOffCount = 0;
		std::uint32_t dynOffs[8] = {};
		float blendConst[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		bool useBlendConst = false;
		bool needsRefr = false;
	};
	std::vector<Prepared> preps;
	preps.reserve( D.queue.size() );
	const VkDeviceSize uboStart = D.uboRingCursor;
	VkDeviceSize uboCursor = D.uboRingCursor;

	auto allocUboBytes = [&]( const void * src, std::size_t len ) -> std::uint32_t {
		if ( !src || len == 0 )
			return std::uint32_t( D.zeroUboOff );
		const VkDeviceSize off = uboCursor;
		std::memcpy( D.uboPtr + off, src, len );
		uboCursor += alignUp( len, uboAlign );
		return std::uint32_t( off );
	};

	const std::uint32_t passGlobalOff = !D.passGlobalData.empty()
		? allocUboBytes( D.passGlobalData.data(), D.passGlobalData.size() )
		: std::uint32_t( D.zeroUboOff );
	const std::uint32_t frameShOff = !D.frameShadowData.empty()
		? allocUboBytes( D.frameShadowData.data(), D.frameShadowData.size() )
		: std::uint32_t( D.zeroUboOff );

	std::vector<VkDescriptorBufferInfo> bInfos;
	std::vector<VkDescriptorImageInfo> iPool;
	std::vector<std::pair<std::size_t, std::size_t>> iWriteIdx;
	std::vector<VkWriteDescriptorSet> writes;
	bInfos.reserve( 16 );
	iPool.reserve( 64 );
	iWriteIdx.reserve( 32 );
	writes.reserve( 32 );

	std::uint64_t dsHits = 0, dsMisses = 0;
	constexpr std::uint64_t kTransBit = 1ULL << 63;

	for ( const DirectQueuedDraw & q : D.queue ) {
		VkBuffer meshVb = VK_NULL_HANDLE, meshIb = VK_NULL_HANDLE;
		VkDeviceSize meshVbOff = 0, meshIbOff = 0;
		std::uint32_t meshVertCount = 0, meshIdxCount = 0;
		bool meshIdx32 = false;
		if ( ( q.meshHandle & kTransBit ) != 0 ) {
			const std::size_t tidx = std::size_t( q.meshHandle & ~kTransBit );
			if ( tidx >= D.transMeshes.size() ) {
				std::fprintf( stderr, "vk direct: dropped transient mesh handle=0x%llx (tidx=%zu >= %zu)\n",
					static_cast<unsigned long long>( q.meshHandle ), tidx, D.transMeshes.size() );
				continue;
			}
			const DirectTransMesh & tm = D.transMeshes[tidx];
			meshVb = D.transVb;
			meshVbOff = transVbBase + VkDeviceSize( tm.firstVert ) * sizeof( DirectVert );
			meshIb = tm.indexCount > 0 ? D.transIb : VK_NULL_HANDLE;
			meshIbOff = transIbBase + VkDeviceSize( tm.firstIdx ) * sizeof( std::uint16_t );
			meshVertCount = tm.vertCount;
			meshIdxCount = tm.indexCount;
		} else {
			auto mit = D.meshes.find( q.meshHandle );
			if ( mit == D.meshes.end() ) {
				std::fprintf( stderr, "vk direct: dropped static mesh handle=0x%llx (not in cache)\n",
					static_cast<unsigned long long>( q.meshHandle ) );
				continue;
			}
			meshVb = mit->second.vb;
			meshIb = mit->second.ib;
			meshVertCount = mit->second.vertCount;
			meshIdxCount = mit->second.indexCount;
			meshIdx32 = mit->second.idx32;
		}
		DirectTwinLayout * L = dmEnsureTwinLayout( q.twin, q.rtVariant, why );
		if ( !L )
			return false;
		static const bool dumpLayout = ( std::getenv( "WW_VK_PURE_DUMP" ) != nullptr && std::getenv( "WW_VK_PURE_DUMP" )[0] == '1' );
		static std::uint64_t dumpedTwins = 0;
		if ( dumpLayout && q.twin >= 0 && q.twin < 64 && !( dumpedTwins & ( 1ULL << q.twin ) ) ) {
			dumpedTwins |= ( 1ULL << q.twin );
			std::fprintf( stderr, "  [vklayout] twin=%d rt=%d inputs=%zu binds=%zu dynUbos=%zu\n",
				q.twin, int( q.rtVariant ), L->vm.inputs.size(), L->merged.size(), L->dynUboRoles.size() );
			for ( const auto & in : L->vm.inputs )
				std::fprintf( stderr, "    in loc=%u locs=%u name='%s'\n", in.location, in.locs, in.name.c_str() );
			for ( const auto & b : L->merged )
				std::fprintf( stderr, "    bind=%u type=%u stages=0x%x bytes=%u cnt=%u dim=%u name='%s'\n",
					b.binding, b.type, b.stages, b.bytes, b.count, b.dim, b.name.c_str() );
		}
		DirectPipeKey pk {};
		pk.twin = q.twin;
		pk.rt = q.rtVariant;
		pk.targetMode = D.targetMode;
		pk.samples = targetSamples;
		pk.twoSided = q.twoSided;
		pk.depthTest = q.depthTest;
		pk.depthWrite = q.depthWrite;
		pk.depthFunc = q.depthFunc;
		pk.depthBias = q.depthBias;
		pk.stencilTest = q.stencilTest || ( D.targetMode == 2 && D.gbufWriteSsrStencil );
		pk.stencilRef = q.stencilTest ? q.stencilRef : 1u;
		pk.stencilWriteMask = q.stencilTest ? q.stencilWriteMask : ( ( D.targetMode == 2 && D.gbufWriteSsrStencil ) ? 0x01u : 0u );
		pk.stencilCompareMask = q.stencilCompareMask;
		pk.stencilCompareOp = q.stencilCompareOp;
		pk.stencilPassOp = q.stencilPassOp;
		pk.blendOn = ( D.targetMode != 2 ) && q.blendOn;
		pk.srcColor = q.srcColor;
		pk.dstColor = q.dstColor;
		pk.srcAlpha = q.srcAlpha;
		pk.dstAlpha = q.dstAlpha;
		pk.wireframe = q.wireframe;
		VkPipeline pipe = dmEnsurePipe( pk, *L, why );
		if ( !pipe )
			return false;

		// Write per-draw dynamic UBO slices into D.uboBuf
		const std::uint32_t gOff = q.globalLen > 0
			? allocUboBytes( D.queueUboArena.data() + q.globalOff, q.globalLen )
			: passGlobalOff;
		const std::uint32_t sOff = q.shadowLen > 0
			? allocUboBytes( D.queueUboArena.data() + q.shadowOff, q.shadowLen )
			: frameShOff;
		const std::uint32_t bOff = q.boneLen > 0
			? allocUboBytes( D.queueUboArena.data() + q.boneOff, q.boneLen )
			: 0u;  // offset 0 = 256 identity 3x4 bone matrices
		const std::uint32_t vOff = q.vsLooseLen > 0
			? allocUboBytes( D.queueUboArena.data() + q.vsLooseOff, q.vsLooseLen )
			: std::uint32_t( D.zeroUboOff );
		const std::uint32_t pOff = q.psLooseLen > 0
			? allocUboBytes( D.queueUboArena.data() + q.psLooseOff, q.psLooseLen )
			: std::uint32_t( D.zeroUboOff );

		// Look up or build persistent per-material VkDescriptorSet
		const int layoutKey = ( q.twin << 1 ) | ( q.rtVariant ? 1 : 0 );
		const WwVkPresent::DirectTexSlotBind * qTex = q.texSlotCnt > 0 ? ( D.queueTexArena.data() + q.texSlotOff ) : nullptr;
		DirectMatDsKey dsKey {};
		dsKey.layoutKey = layoutKey;
		dsKey.needsRefr = q.needsRefractionCopy ? 1u : 0u;
		dsKey.texCnt = std::uint8_t( std::min<std::uint32_t>( q.texSlotCnt, 255u ) );
		dsKey.sceneSigLo = D.sceneSigLo;
		dsKey.sceneSigHi = D.sceneSigHi;
		std::uint64_t th = 14695981039346656037ULL;
		for ( std::uint32_t ti = 0; ti < q.texSlotCnt; ti++ ) {
			const WwVkPresent::DirectTexSlotBind & tb = qTex[ti];
			th ^= std::uint64_t( tb.slotId ) | ( std::uint64_t( tb.clampMode ) << 16 );
			th *= 1099511628211ULL;
			th ^= tb.handle;
			th *= 1099511628211ULL;
			if ( ti < 12u )
				dsKey.tex[ti] = tb;
			else
				dsKey.extraTex.push_back( tb );
		}
		dsKey.texHash = th;

		VkDescriptorSet ds = VK_NULL_HANDLE;
		auto dsIt = D.matDsCache.find( dsKey );
		if ( dsIt != D.matDsCache.end() ) {
			ds = dsIt->second;
			dsHits++;
		} else {
			if ( !dmAllocPersistentDs( L->dsl, ds, why ) )
				return false;
			dsMisses++;

			bInfos.clear();
			iPool.clear();
			iWriteIdx.clear();
			writes.clear();

			auto findTexSlot = [&]( const DirectMergedBind & fb, std::uint32_t elem ) -> const WwVkPresent::DirectTexSlotBind * {
				const std::uint16_t idxSlot = fb.indexedSlotIds[elem];
				for ( std::uint32_t ti = 0; ti < q.texSlotCnt; ti++ )
					if ( qTex[ti].slotId == idxSlot )
						return &qTex[ti];
				if ( elem == 0 ) {
					for ( std::uint32_t ti = 0; ti < q.texSlotCnt; ti++ )
						if ( qTex[ti].slotId == fb.baseSlotId )
							return &qTex[ti];
					if ( fb.isTexUnits ) {
						for ( std::uint32_t ti = 0; ti < q.texSlotCnt; ti++ )
							if ( qTex[ti].slotId == fb.baseMapSlotId )
								return &qTex[ti];
					}
				}
				return nullptr;
			};

			for ( const DirectMergedBind & fb : L->fastBinds ) {
				const WwVkPresent::SpvBind & b = fb.b;
				const std::uint32_t cnt = std::max<std::uint32_t>( b.count, 1u );
				VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
				w.dstSet = ds;
				w.dstBinding = b.binding;
				w.descriptorCount = cnt;
				w.descriptorType = ( b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER )
					? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC
					: VkDescriptorType( b.type );

				if ( b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ) {
					w.descriptorCount = 1;
					const VkDeviceSize rng = std::min<VkDeviceSize>( std::max<VkDeviceSize>( b.bytes, 16u ), D.uboCap );
					VkDescriptorBufferInfo bi { D.uboBuf, 0, rng };
					const std::size_t biOff = bInfos.size();
					bInfos.push_back( bi );
					w.pBufferInfo = reinterpret_cast<const VkDescriptorBufferInfo *>( biOff + 1u );
					writes.push_back( w );
				} else if ( b.type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ) {
					const std::size_t poolOff = iPool.size();
					iPool.resize( poolOff + cnt );
					for ( std::uint32_t ei = 0; ei < cnt; ei++ ) {
						VkImageView iv = VK_NULL_HANDLE;
						if ( q.needsRefractionCopy && fb.isRefrSrc && D.refrCopy.view ) {
							iv = D.refrCopy.view;
						} else if ( const auto * tb = findTexSlot( fb, ei ) ) {
							auto tit = D.textures.find( tb->handle );
							if ( tit != D.textures.end() && !b.arrayed && ( b.dim == 1 || b.dim == 3 )
								&& tit->second.isCube == ( b.dim == 3 ) )
								iv = tit->second.view;
						} else if ( ei == 0 && fb.baseSlotId < D.resolvedSceneImgsBySlot.size()
							&& D.resolvedSceneImgsBySlot[fb.baseSlotId].view ) {
							iv = D.resolvedSceneImgsBySlot[fb.baseSlotId].view;
						}
						if ( !iv ) {
							if ( b.dim == 3 ) iv = b.arrayed ? ( fb.isDepthCmp ? D.fbDepthCubeArr.view : D.fbGreyCubeArr.view ) : D.fbGreyCube.view;
							else if ( b.dim == 2 ) iv = D.fbBlack3D.view;
							else if ( b.arrayed ) iv = fb.isDepthCmp ? D.fbDepth2DArr.view : D.fbBlack2DArr.view;
							else if ( b.sampled == 2u ) iv = D.fbZeroUint.view;
							else if ( fb.isNormalLike ) iv = D.fbFlatNrm.view;
							else if ( fb.isBaseLike ) iv = D.fbWhite.view;
							else iv = D.fbBlack.view;
						}
						iPool[poolOff + ei] = { VK_NULL_HANDLE, iv, VK_IMAGE_LAYOUT_GENERAL };
					}
					iWriteIdx.push_back( { writes.size(), poolOff } );
					writes.push_back( w );
				} else if ( b.type == VK_DESCRIPTOR_TYPE_SAMPLER ) {
					const std::size_t poolOff = iPool.size();
					iPool.resize( poolOff + cnt );
					for ( std::uint32_t ei = 0; ei < cnt; ei++ ) {
						VkSampler smp = D.smpCompare;
						if ( !fb.isShadowCmp ) {
							std::uint8_t mode = fb.defClamp;
							bool useNearest = false;
							if ( const auto * tb = findTexSlot( fb, ei ) ) {
								mode = tb->clampMode < 6u ? tb->clampMode : 3u;
							} else if ( ei == 0 && fb.baseSlotId < D.resolvedSceneImgsBySlot.size()
								&& D.resolvedSceneImgsBySlot[fb.baseSlotId].view ) {
								const auto & si = D.resolvedSceneImgsBySlot[fb.baseSlotId];
								mode = si.clampMode < 6u ? si.clampMode : 0u;
								useNearest = si.nearest;
							}
							smp = useNearest ? D.smpNearest : D.smpWrap[mode];
						}
						iPool[poolOff + ei] = { smp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
					}
					iWriteIdx.push_back( { writes.size(), poolOff } );
					writes.push_back( w );
				} else if ( b.type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER ) {
					w.descriptorCount = 1;
					const std::uint32_t cls = b.sampled < 3 ? b.sampled : 0u;
					const VkBufferView bv = ( fb.baseSlotId < D.resolvedSceneTbufsBySlot.size() )
						? D.resolvedSceneTbufsBySlot[fb.baseSlotId]
						: VK_NULL_HANDLE;
					w.pTexelBufferView = bv ? &D.resolvedSceneTbufsBySlot[fb.baseSlotId] : &D.zeroTexelView[cls];
					writes.push_back( w );
				}
			}
			for ( auto & w : writes ) {
				if ( w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC && w.pBufferInfo )
					w.pBufferInfo = &bInfos[reinterpret_cast<std::uintptr_t>( w.pBufferInfo ) - 1u];
			}
			for ( const auto & iw : iWriteIdx )
				writes[iw.first].pImageInfo = &iPool[iw.second];
			if ( !writes.empty() )
				v.vkUpdateDescriptorSets( v.dev, std::uint32_t( writes.size() ), writes.data(), 0, nullptr );

			D.matDsCache.emplace( std::move( dsKey ), ds );
		}

		Prepared pr {};
		pr.pipe = pipe;
		pr.pl = L->pl;
		pr.ds = ds;
		pr.vb = meshVb;
		pr.vbOff = meshVbOff;
		pr.ib = meshIb;
		pr.ibOff = meshIbOff;
		pr.vertCount = meshVertCount;
		pr.firstIdx = q.firstIndex;
		pr.idxCount = q.indexCount ? q.indexCount : meshIdxCount;
		pr.idx32 = meshIdx32;
		pr.dynOffCount = std::uint32_t( std::min<std::size_t>( L->dynUboRoles.size(), 8u ) );
		for ( std::uint32_t di = 0; di < pr.dynOffCount; di++ ) {
			switch ( L->dynUboRoles[di] ) {
			case 0u: pr.dynOffs[di] = gOff; break;
			case 1u: pr.dynOffs[di] = sOff; break;
			case 2u: pr.dynOffs[di] = bOff; break;
			case 3u: pr.dynOffs[di] = vOff; break;
			default: pr.dynOffs[di] = pOff; break;
			}
		}
		pr.useBlendConst = q.useBlendConst;
		if ( q.useBlendConst )
			std::memcpy( pr.blendConst, q.blendConst, 16 );
		pr.needsRefr = q.needsRefractionCopy;
		preps.push_back( pr );
	}
	D.uboRingCursor = uboCursor;

	// Sort G-buffer / pure-opaque passes by (pipe, ds, vb) to minimize state changes
	if ( ( D.targetMode == 2 || allOpaque ) && preps.size() > 1 ) {
		std::stable_sort( preps.begin(), preps.end(), []( const Prepared & a, const Prepared & b ) {
			if ( a.pipe != b.pipe ) return a.pipe < b.pipe;
			if ( a.ds != b.ds ) return a.ds < b.ds;
			return a.vb < b.vb;
		} );
	}

	const double tSub0 = nowMs();

	// Record ONE single render pass & ONE single async vkQueueSubmit on ring slot
	VkCommandBuffer cmd = D.drawCmd[slot];
	v.vkResetCommandBuffer( cmd, 0 );
	VkCommandBufferBeginInfo cbi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( cmd, &cbi ) != VK_SUCCESS ) {
		why = "vkBeginCommandBuffer (direct) failed";
		return false;
	}
	VkClearValue clears[2] {};
	if ( D.targetMode == 2 ) {
		clears[0].color.float32[0] = 0.0f;
		clears[0].color.float32[1] = 0.0f;
		clears[0].color.float32[2] = 0.0f;
		clears[0].color.float32[3] = D.gbufClearDepth ? 1.0e6f : 0.0f;
	} else {
		std::memcpy( clears[0].color.float32, D.clearRgba, 16 );
	}
	clears[1].depthStencil = { 1.0f, 0 };
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = activeRp;
	rbi.framebuffer = activeFb;
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( targetW ), std::uint32_t( targetH ) } };
	rbi.clearValueCount = D.clearOnBegin ? 2u : 0u;
	rbi.pClearValues = D.clearOnBegin ? clears : nullptr;
	v.vkCmdBeginRenderPass( cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );

	const VkViewport vp { 0.0f, 0.0f, float( targetW ), float( targetH ), 0.0f, 1.0f };
	const VkRect2D sc { { 0, 0 }, { std::uint32_t( targetW ), std::uint32_t( targetH ) } };
	v.vkCmdSetViewport( cmd, 0, 1, &vp );
	v.vkCmdSetScissor( cmd, 0, 1, &sc );

	VkPipeline boundPipe = VK_NULL_HANDLE;
	VkPipelineLayout boundPl = VK_NULL_HANDLE;
	VkDescriptorSet boundDs = VK_NULL_HANDLE;
	std::uint32_t boundDynCnt = 0;
	std::uint32_t boundDynOffs[8] = {};
	VkBuffer boundVb = VK_NULL_HANDLE;
	VkDeviceSize boundVbOff = 0;
	VkBuffer boundIb = VK_NULL_HANDLE;
	VkDeviceSize boundIbOff = 0;
	bool boundIdx32 = false;
	bool hasBlendConst = false;
	float boundBlendConst[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	bool didRefrCopy = false;

	for ( const Prepared & pr : preps ) {
		if ( pr.needsRefr && !didRefrCopy && D.refrCopy.img && activeRpLoad && targetColorImg ) {
			didRefrCopy = true;
			v.vkCmdEndRenderPass( cmd );
			VkImageMemoryBarrier toXfer[2] = {
				{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER },
				{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }
			};
			toXfer[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			toXfer[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			toXfer[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
			toXfer[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
			toXfer[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toXfer[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toXfer[0].image = targetColorImg;
			toXfer[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

			toXfer[1].srcAccessMask = 0;
			toXfer[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			toXfer[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			toXfer[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toXfer[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toXfer[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toXfer[1].image = D.refrCopy.img;
			toXfer[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 2, toXfer );

			if ( targetSamples > 1 ) {
				VkImageResolve ir {};
				ir.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				ir.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				ir.extent = { std::uint32_t( targetW ), std::uint32_t( targetH ), 1 };
				v.vkCmdResolveImage( cmd, targetColorImg, VK_IMAGE_LAYOUT_GENERAL,
					D.refrCopy.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ir );
			} else {
				VkImageCopy ic {};
				ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				ic.extent = { std::uint32_t( targetW ), std::uint32_t( targetH ), 1 };
				v.vkCmdCopyImage( cmd, targetColorImg, VK_IMAGE_LAYOUT_GENERAL,
					D.refrCopy.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic );
			}

			VkImageMemoryBarrier toDraw[2] = {
				{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER },
				{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }
			};
			toDraw[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			toDraw[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			toDraw[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
			toDraw[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
			toDraw[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDraw[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDraw[0].image = targetColorImg;
			toDraw[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

			toDraw[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			toDraw[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			toDraw[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toDraw[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
			toDraw[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDraw[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDraw[1].image = D.refrCopy.img;
			toDraw[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 2, toDraw );

			VkRenderPassBeginInfo rbiLoad { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
			rbiLoad.renderPass = activeRpLoad;
			rbiLoad.framebuffer = activeFb;
			rbiLoad.renderArea = { { 0, 0 }, { std::uint32_t( targetW ), std::uint32_t( targetH ) } };
			v.vkCmdBeginRenderPass( cmd, &rbiLoad, VK_SUBPASS_CONTENTS_INLINE );
			v.vkCmdSetViewport( cmd, 0, 1, &vp );
			v.vkCmdSetScissor( cmd, 0, 1, &sc );
			boundPipe = VK_NULL_HANDLE;
			boundPl = VK_NULL_HANDLE;
			boundDs = VK_NULL_HANDLE;
			boundDynCnt = 0;
			boundVb = VK_NULL_HANDLE;
			boundIb = VK_NULL_HANDLE;
			hasBlendConst = false;
		}
		if ( pr.pipe != boundPipe ) {
			v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pr.pipe );
			boundPipe = pr.pipe;
		}
		if ( pr.useBlendConst && ( !hasBlendConst || std::memcmp( boundBlendConst, pr.blendConst, 16 ) != 0 ) ) {
			D.pfnCmdSetBlendConstants( cmd, pr.blendConst );
			std::memcpy( boundBlendConst, pr.blendConst, 16 );
			hasBlendConst = true;
		}
		const bool dsChanged = ( pr.ds != boundDs || pr.pl != boundPl || pr.dynOffCount != boundDynCnt
			|| ( pr.dynOffCount > 0 && std::memcmp( pr.dynOffs, boundDynOffs, pr.dynOffCount * sizeof( std::uint32_t ) ) != 0 ) );
		if ( dsChanged ) {
			v.vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pr.pl, 0, 1, &pr.ds, pr.dynOffCount, pr.dynOffs );
			boundDs = pr.ds;
			boundPl = pr.pl;
			boundDynCnt = pr.dynOffCount;
			if ( pr.dynOffCount > 0 )
				std::memcpy( boundDynOffs, pr.dynOffs, pr.dynOffCount * sizeof( std::uint32_t ) );
		}
		if ( pr.vb != boundVb || pr.vbOff != boundVbOff ) {
			const VkBuffer vbs[2] = { pr.vb, D.zeroBuf };
			const VkDeviceSize offs[2] = { pr.vbOff, 0 };
			v.vkCmdBindVertexBuffers( cmd, 0, 2, vbs, offs );
			boundVb = pr.vb;
			boundVbOff = pr.vbOff;
		}
		if ( pr.ib && pr.idxCount > 0 ) {
			if ( pr.ib != boundIb || pr.ibOff != boundIbOff || pr.idx32 != boundIdx32 ) {
				v.vkCmdBindIndexBuffer( cmd, pr.ib, pr.ibOff, pr.idx32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
				boundIb = pr.ib;
				boundIbOff = pr.ibOff;
				boundIdx32 = pr.idx32;
			}
			v.vkCmdDrawIndexed( cmd, pr.idxCount, 1, pr.firstIdx, 0, 0 );
		} else if ( pr.vertCount > 0 ) {
			v.vkCmdDraw( cmd, pr.vertCount, 1, 0, 0 );
		}
	}

	v.vkCmdEndRenderPass( cmd );
	if ( v.vkEndCommandBuffer( cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (direct) failed";
		return false;
	}
	v.vkResetFences( v.dev, 1, &D.drawFence[slot] );
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	if ( v.vkQueueSubmit( v.queue, 1, &si, D.drawFence[slot] ) != VK_SUCCESS ) {
		why = "vkQueueSubmit (direct) failed";
		return false;
	}
	D.drawPending[slot] = true;

	static const bool profOn = ( std::getenv( "WW_VK_CELL_PROF" ) != nullptr && std::getenv( "WW_VK_CELL_PROF" )[0] == '1' );
	if ( profOn ) {
		const double tEnd = nowMs();
		D.profCalls++;
		D.profDraws += preps.size();
		D.profDsHits += dsHits;
		D.profDsMisses += dsMisses;
		D.profUboBytes += std::uint64_t( uboCursor - uboStart );
		D.profPrepMs += ( tSub0 - tPrep0 );
		D.profSubmitMs += ( tEnd - tSub0 );
		if ( D.profCalls == 1 || D.profCalls == 5 || ( D.profCalls % 30 ) == 0 ) {
			std::fprintf( stderr, "vk direct prof: calls=%llu draws=%llu dsHits=%llu dsMisses=%llu uboKB=%.1f prepMs=%.2f submitMs=%.2f\n",
				static_cast<unsigned long long>( D.profCalls ), static_cast<unsigned long long>( D.profDraws ),
				static_cast<unsigned long long>( D.profDsHits ), static_cast<unsigned long long>( D.profDsMisses ),
				double( D.profUboBytes ) / 1024.0, D.profPrepMs, D.profSubmitMs );
			if ( ( D.profCalls % 30 ) == 0 ) {
				D.profDraws = D.profDsHits = D.profDsMisses = D.profUboBytes = 0;
				D.profPrepMs = D.profSubmitMs = 0.0;
			}
		}
	}
	return true;
}

}  // namespace

namespace WwVkPresent
{

std::uint64_t directMeshUpload( std::uint64_t hash, const DirectMeshDesc & m, std::string & why )
{
	if ( !hash || !m.verts || m.vertCount == 0 ) {
		why = "empty mesh";
		return 0;
	}
	if ( !vk().dev && !makeDevice( why, true ) )
		return 0;
	// Clear bit 63 (reserved for kTransBit transient mesh handles) so static hashes never collide with transient meshes!
	std::uint64_t key = hash & ~( 1ULL << 63 );
	if ( !key )
		key = 1ULL;
	DmMeshJob job { key, &m, 0 };
	if ( !onWorker( dmMeshUploadWorker, &job, why ) )
		return 0;
	return job.outHandle;
}

std::uint64_t directMeshTransient( const DirectMeshDesc & m, std::string & why )
{
	DirectState & D = directSt();
	if ( !m.verts || m.vertCount == 0 ) {
		why = "empty transient mesh";
		return 0;
	}
	DirectTransMesh tm {};
	tm.firstVert = std::uint32_t( D.transVerts.size() );
	tm.vertCount = std::uint32_t( m.vertCount );
	D.transVerts.resize( D.transVerts.size() + m.vertCount );
	dmPackVerts( m, D.transVerts.data() + tm.firstVert );
	if ( m.indices && m.indexCount > 0 ) {
		tm.firstIdx = std::uint32_t( D.transIndices.size() );
		tm.indexCount = std::uint32_t( m.indexCount );
		D.transIndices.insert( D.transIndices.end(), m.indices, m.indices + m.indexCount );
	}
	const std::uint64_t idx = std::uint64_t( D.transMeshes.size() );
	D.transMeshes.push_back( tm );
	return ( 1ULL << 63 ) | idx;
}

void directMeshFreeAll()
{
	directCacheGenCounter()++;
	DirectState & D = directSt();
	Vk & v = vk();
	if ( !v.dev ) {
		D.meshes.clear();
		return;
	}
	drain();
	dmWaitAllDirectFences();
	v.vkDeviceWaitIdle( v.dev );
	for ( auto & kv : D.meshes ) {
		if ( kv.second.vb ) v.vkDestroyBuffer( v.dev, kv.second.vb, nullptr );
		if ( kv.second.vbMem ) v.vkFreeMemory( v.dev, kv.second.vbMem, nullptr );
		if ( kv.second.ib ) v.vkDestroyBuffer( v.dev, kv.second.ib, nullptr );
		if ( kv.second.ibMem ) v.vkFreeMemory( v.dev, kv.second.ibMem, nullptr );
	}
	D.meshes.clear();
}

std::uint64_t directTexUpload( std::uint64_t hash, std::uint32_t vkFmt, int w, int h, int levels, bool isCube,
	const DirectTexMip * mips, std::size_t mipCount, const std::uint8_t swz[4], bool skipSrgb, std::string & why )
{
	if ( !hash || vkFmt == 0 || w < 1 || h < 1 || !mips || mipCount == 0 ) {
		why = "invalid direct texture arguments";
		return 0;
	}
	if ( !vk().dev && !makeDevice( why, true ) )
		return 0;
	DmTexJob job { hash, VkFormat( vkFmt ), w, h, std::max( levels, 1 ), isCube, mips, mipCount, swz, skipSrgb, 0 };
	if ( !onWorker( dmTexUploadWorker, &job, why ) )
		return 0;
	return job.outHandle;
}

void directTexFreeAll()
{
	directCacheGenCounter()++;
	DirectState & D = directSt();
	Vk & v = vk();
	if ( !v.dev ) {
		D.textures.clear();
		return;
	}
	drain();
	dmWaitAllDirectFences();
	v.vkDeviceWaitIdle( v.dev );
	for ( auto & kv : D.textures )
		dmDestroyTex( kv.second );
	D.textures.clear();
}

bool directLooseLayout( int twin, std::vector<DirectUniformMember> & psMembers, std::uint32_t & psBytes,
	std::vector<DirectUniformMember> * vsMembers, std::uint32_t * vsBytes, bool rt )
{
	psMembers.clear();
	psBytes = 0;
	if ( vsMembers ) vsMembers->clear();
	if ( vsBytes ) *vsBytes = 0;

	const std::uint32_t * vsW = nullptr, * psW = nullptr;
	std::size_t vsN = 0, psN = 0;
	WwVkPresent::objCellVs( twin, vsW, vsN );
	WwVkPresent::objCellPs( twin, rt, psW, psN );
	if ( !psW || !psN )
		return false;

	auto fill = []( const SpvModule & mod, std::uint32_t wantBind, std::vector<DirectUniformMember> & out, std::uint32_t & outBytes ) {
		for ( const SpvBind & b : mod.binds ) {
			if ( b.set == 0 && b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
				&& ( b.binding == wantBind || b.name.find( "LooseUniforms" ) != std::string::npos ) ) {
				outBytes = b.bytes;
				out.reserve( b.members.size() );
				for ( const SpvMember & m : b.members ) {
					DirectUniformMember dm {};
					dm.name = m.name;
					dm.offset = m.offset;
					dm.stride = m.arrayStride;
					dm.matStride = m.colStride;
					dm.rows = m.comps;
					dm.cols = m.cols;
					dm.isFloat = ( m.base == 0 );
					const std::uint32_t elemBytes = ( m.cols > 1 )
						? ( m.colStride ? m.colStride * m.cols : m.comps * m.cols * 4u )
						: ( m.comps * 4u );
					dm.size = ( m.count > 1 && m.arrayStride ) ? ( m.arrayStride * m.count ) : elemBytes;
					out.push_back( std::move( dm ) );
				}
				return;
			}
		}
	};

	std::string why;
	SpvModule pm;
	if ( !spvReflect( psW, psN, pm, why ) )
		return false;
	fill( pm, 31u, psMembers, psBytes );

	if ( vsMembers && vsBytes && vsW && vsN ) {
		SpvModule vm;
		if ( spvReflect( vsW, vsN, vm, why ) )
			fill( vm, 256u + 31u, *vsMembers, *vsBytes );
	}
	return true;
}

void directSetFrameGlobals( const DirectFrameGlobals & g )
{
	DirectState & D = directSt();
	if ( g.shadowUbo && g.shadowBytes > 0 ) {
		const auto * p = static_cast<const std::uint8_t *>( g.shadowUbo );
		D.frameShadowData.assign( p, p + g.shadowBytes );
	} else {
		D.frameShadowData.clear();
	}
	D.frameSharedImages = g.sharedImages;
	D.frameTexelBufs = g.texelBufs;
}

void directClearFrameGlobals()
{
	DirectState & D = directSt();
	D.frameShadowData.clear();
	D.frameSharedImages.clear();
	D.frameTexelBufs.clear();
}

std::uint16_t directInternTexSlot( const char * name )
{
	return dmInternSlot( name );
}

void directSetPassGlobalUbo( const void * data, std::size_t bytes )
{
	DirectState & D = directSt();
	if ( data && bytes > 0 ) {
		const auto * p = static_cast<const std::uint8_t *>( data );
		D.passGlobalData.assign( p, p + bytes );
	} else {
		D.passGlobalData.clear();
	}
}

bool directBegin( const float clearRgba[4], std::string & why, bool clearOnBegin )
{
	DirectState & D = directSt();
	D.active = false;
	D.queue.clear();
	D.queueUboArena.clear();
	D.queueTexArena.clear();
	D.targetMode = 0;
	D.clearOnBegin = clearOnBegin;
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	if ( view().cur < 0 || view().cur >= kViewSlots ) {
		why = "directBegin: no active Vulkan view slot";
		return false;
	}
	if ( clearRgba )
		std::memcpy( D.clearRgba, clearRgba, 16 );
	D.active = true;
	return true;
}

bool directBeginHdr( bool clear, const float clearRgba[4], std::string & why )
{
	DirectState & D = directSt();
	D.active = false;
	D.queue.clear();
	D.queueUboArena.clear();
	D.queueTexArena.clear();
	D.targetMode = 1;
	D.clearOnBegin = clear;
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	if ( !tone().colorView || !tone().dsView ) {
		why = "directBeginHdr: no active native toneFrame";
		return false;
	}
	if ( clearRgba )
		std::memcpy( D.clearRgba, clearRgba, 16 );
	D.active = true;
	return true;
}

bool directBeginGbuf( std::uintptr_t gbufKey, std::uintptr_t gbufDepthKey, int w, int h, bool writeSsrStencil, std::string & why, bool clearDepth )
{
	DirectState & D = directSt();
	D.active = false;
	D.queue.clear();
	D.queueUboArena.clear();
	D.queueTexArena.clear();
	D.targetMode = 2;
	D.clearOnBegin = true;
	D.gbufKey = gbufKey;
	D.gbufDepthKey = gbufDepthKey;
	D.gbufW = w;
	D.gbufH = h;
	D.gbufWriteSsrStencil = writeSsrStencil;
	D.gbufClearDepth = clearDepth;
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	if ( !gbufKey || !gbufDepthKey ) {
		why = "directBeginGbuf: missing gbuf/depth keys";
		return false;
	}
	D.active = true;
	return true;
}

void directDraw( const DirectDraw & d )
{
	DirectState & D = directSt();
	if ( !D.active || !d.meshHandle )
		return;
	DirectQueuedDraw q {};
	q.twin = d.twin;
	q.rtVariant = d.rtVariant;
	q.meshHandle = d.meshHandle;
	q.firstIndex = d.firstIndex;
	q.indexCount = d.indexCount;

	auto pushUbo = [&]( const void * ptr, std::size_t bytes, std::uint32_t & outOff, std::uint32_t & outLen ) {
		if ( !ptr || bytes == 0 )
			return;
		outOff = std::uint32_t( D.queueUboArena.size() );
		outLen = std::uint32_t( bytes );
		const auto * p = static_cast<const std::uint8_t *>( ptr );
		D.queueUboArena.insert( D.queueUboArena.end(), p, p + bytes );
	};
	pushUbo( d.globalUbo, d.globalBytes, q.globalOff, q.globalLen );
	pushUbo( d.shadowUbo, d.shadowBytes, q.shadowOff, q.shadowLen );
	pushUbo( d.boneUbo, d.boneBytes, q.boneOff, q.boneLen );
	pushUbo( d.vsLooseUbo, d.vsLooseBytes, q.vsLooseOff, q.vsLooseLen );
	pushUbo( d.looseUbo, d.looseBytes, q.psLooseOff, q.psLooseLen );

	q.texSlotOff = std::uint32_t( D.queueTexArena.size() );
	if ( d.texSlots && d.texSlotCount > 0 ) {
		D.queueTexArena.insert( D.queueTexArena.end(), d.texSlots, d.texSlots + d.texSlotCount );
		q.texSlotCnt = d.texSlotCount;
	} else if ( !d.textures.empty() ) {
		for ( const DirectTexBind & tb : d.textures ) {
			const std::uint16_t sid = dmInternSlot( tb.name.c_str() );
			if ( sid != 0u ) {
				D.queueTexArena.push_back( DirectTexSlotBind { sid, tb.handle, tb.clampMode } );
				q.texSlotCnt++;
			}
		}
	}

	q.twoSided = d.twoSided;
	q.depthTest = d.depthTest;
	q.depthWrite = d.depthWrite;
	q.depthFunc = d.depthFunc;
	q.depthBias = d.depthBias;
	q.stencilTest = d.stencilTest;
	q.stencilRef = d.stencilRef;
	q.stencilWriteMask = d.stencilWriteMask;
	q.stencilCompareMask = d.stencilCompareMask;
	q.stencilCompareOp = d.stencilCompareOp;
	q.stencilPassOp = d.stencilPassOp;
	q.blendOn = d.blendOn;
	q.srcColor = d.srcColor;
	q.dstColor = d.dstColor;
	q.srcAlpha = d.srcAlpha;
	q.dstAlpha = d.dstAlpha;
	q.useBlendConst = d.useBlendConst;
	if ( d.useBlendConst )
		std::memcpy( q.blendConst, d.blendConst, 16 );
	q.wireframe = d.wireframe;
	q.needsRefractionCopy = d.needsRefractionCopy;

	D.queue.push_back( q );
}

bool directEnd( std::string & why )
{
	DirectState & D = directSt();
	if ( !D.active ) {
		why = "directEnd without directBegin";
		return false;
	}
	D.active = false;
	// Resolve scene-global shared images & texel buffers on the calling thread BEFORE onWorker() so rtBufOf/rtImgOf fresh callbacks never deadlock on wk()!
	D.resolvedSceneImgsBySlot.clear();
	D.resolvedSceneTbufsBySlot.clear();
	auto putSceneImg = [&]( std::uint16_t sid, VkImageView iv, std::uint8_t clamp, bool nearest ) {
		if ( !sid || !iv )
			return;
		if ( sid >= D.resolvedSceneImgsBySlot.size() )
			D.resolvedSceneImgsBySlot.resize( std::size_t( sid ) + 1u );
		D.resolvedSceneImgsBySlot[sid] = DirectState::ResolvedSceneImg { iv, clamp, nearest };
	};
	auto putSceneTbuf = [&]( std::uint16_t sid, VkBufferView bv ) {
		if ( !sid || !bv )
			return;
		if ( sid >= D.resolvedSceneTbufsBySlot.size() )
			D.resolvedSceneTbufsBySlot.resize( std::size_t( sid ) + 1u, VK_NULL_HANDLE );
		D.resolvedSceneTbufsBySlot[sid] = bv;
	};
	if ( D.targetMode != 0 || !D.frameSharedImages.empty() || !D.frameTexelBufs.empty() ) {
		for ( const auto & si : D.frameSharedImages ) {
			VkImageView iv = VK_NULL_HANDLE;
			if ( si.sharedKey ) {
				if ( const Shared * s = sharedFind( si.sharedKey ); s && s->view )
					iv = s->view;
			}
			if ( !iv && si.farTwinKey ) {
				if ( const Shared * s = farTwinFind( si.farTwinKey ); s && s->view )
					iv = s->view;
			}
			if ( iv )
				putSceneImg( dmInternSlot( si.name.c_str() ), iv, si.clampMode, si.nearest );
		}
		for ( int rti = 0; rti < WwVkPresent::kRtImgSlots; rti++ ) {
			const char * nm = WwVkPresent::rtImgName( rti );
			const std::uint16_t sid = nm ? dmInternSlot( nm ) : 0u;
			if ( sid && ( sid >= D.resolvedSceneImgsBySlot.size() || !D.resolvedSceneImgsBySlot[sid].view ) ) {
				WwVkPresent::RtImg ri {};
				std::string rtw;
				if ( WwVkPresent::rtImgOf( nm, ri, rtw ) && ri.view )
					putSceneImg( sid, reinterpret_cast<VkImageView>( ri.view ), 0u, true );
			}
		}
		for ( const auto & tb : D.frameTexelBufs ) {
			VkBufferView bv = VK_NULL_HANDLE;
			if ( tb.farBufKey ) {
				if ( const FcBuf * fb = farTexelBufFind( tb.farBufKey ); fb && fb->view )
					bv = fb->view;
			}
			if ( !bv && tb.rtBufSlot >= 0 ) {
				if ( const char * nm = WwVkPresent::rtBufName( tb.rtBufSlot ) ) {
					WwVkPresent::RtBuf rb {};
					std::string rtw;
					if ( WwVkPresent::rtBufOf( nm, rb, rtw ) && rb.view )
						bv = reinterpret_cast<VkBufferView>( rb.view );
				}
			}
			if ( bv )
				putSceneTbuf( dmInternSlot( tb.name.c_str() ), bv );
		}
		for ( int rtb = 0; rtb < WwVkPresent::kRtBufSlots; rtb++ ) {
			const char * nm = WwVkPresent::rtBufName( rtb );
			const std::uint16_t sid = nm ? dmInternSlot( nm ) : 0u;
			if ( sid && ( sid >= D.resolvedSceneTbufsBySlot.size() || !D.resolvedSceneTbufsBySlot[sid] ) ) {
				WwVkPresent::RtBuf rb {};
				std::string rtw;
				if ( WwVkPresent::rtBufOf( nm, rb, rtw ) && rb.view )
					putSceneTbuf( sid, reinterpret_cast<VkBufferView>( rb.view ) );
			}
		}
	}
	// Compute deterministic 128-bit signature of all active scene-global bindings
	std::uint64_t hLo = 14695981039346656037ULL;
	std::uint64_t hHi = 0x9E3779B97F4A7C15ULL;
	auto mixSig = [&]( std::uint64_t v ) {
		hLo ^= v;
		hLo *= 1099511628211ULL;
		hHi ^= ( v * 0xBF58476D1CE4E5B9ULL ) ^ ( hLo >> 29 );
		hHi *= 0x94D049BB133111EBULL;
	};
	for ( std::size_t sid = 1; sid < D.resolvedSceneImgsBySlot.size(); sid++ ) {
		const auto & si = D.resolvedSceneImgsBySlot[sid];
		if ( !si.view )
			continue;
		mixSig( std::uint64_t( sid ) | ( std::uint64_t( si.clampMode ) << 16 ) | ( std::uint64_t( si.nearest ? 1u : 0u ) << 24 ) );
		mixSig( reinterpret_cast<std::uint64_t>( si.view ) );
	}
	mixSig( 0x54425546534550ULL );
	for ( std::size_t sid = 1; sid < D.resolvedSceneTbufsBySlot.size(); sid++ ) {
		const VkBufferView bv = D.resolvedSceneTbufsBySlot[sid];
		if ( !bv )
			continue;
		mixSig( std::uint64_t( sid ) );
		mixSig( reinterpret_cast<std::uint64_t>( bv ) );
	}
	D.sceneSigLo = hLo;
	D.sceneSigHi = hHi;

	const bool ok = onWorker( dmRenderWorker, nullptr, why );
	D.queue.clear();
	D.queueUboArena.clear();
	D.queueTexArena.clear();
	D.passGlobalData.clear();
	D.transVerts.clear();
	D.transIndices.clear();
	D.transMeshes.clear();
	D.resolvedSceneImgsBySlot.clear();
	D.resolvedSceneTbufsBySlot.clear();
	return ok;
}

void directFbsDrop()
{
	DirectState & D = directSt();
	Vk & v = vk();
	if ( v.dev ) {
		dmWaitAllDirectFences();
		for ( int k = 0; k < kViewSlots; k++ ) {
			if ( D.fb[k] ) {
				v.vkDestroyFramebuffer( v.dev, D.fb[k], nullptr );
				D.fb[k] = VK_NULL_HANDLE;
			}
		}
		if ( D.fbHdr ) { v.vkDestroyFramebuffer( v.dev, D.fbHdr, nullptr ); D.fbHdr = VK_NULL_HANDLE; }
		for ( const DirectGbufFbEntry & e : D.fbGbufCache )
			if ( e.fb ) v.vkDestroyFramebuffer( v.dev, e.fb, nullptr );
		D.fbGbufCache.clear();
	}
	D.fbHdrColor = D.fbHdrDs = VK_NULL_HANDLE;
	D.fbHdrW = D.fbHdrH = 0;
	D.fbGbufCur = VK_NULL_HANDLE;
	D.fbGen = 0;
}

void directFree()
{
	directMeshFreeAll();
	directTexFreeAll();
	DirectState & D = directSt();
	Vk & v = vk();
	if ( v.dev ) {
		drain();
		dmWaitAllDirectFences();
		v.vkDeviceWaitIdle( v.dev );
		for ( auto & kv : D.pipes )
			if ( kv.second ) v.vkDestroyPipeline( v.dev, kv.second, nullptr );
		for ( auto & kv : D.layouts ) {
			if ( kv.second.vsMod ) v.vkDestroyShaderModule( v.dev, kv.second.vsMod, nullptr );
			if ( kv.second.psMod ) v.vkDestroyShaderModule( v.dev, kv.second.psMod, nullptr );
			if ( kv.second.pl ) v.vkDestroyPipelineLayout( v.dev, kv.second.pl, nullptr );
			if ( kv.second.dsl ) v.vkDestroyDescriptorSetLayout( v.dev, kv.second.dsl, nullptr );
		}
		for ( int k = 0; k < kViewSlots; k++ )
			if ( D.fb[k] ) v.vkDestroyFramebuffer( v.dev, D.fb[k], nullptr );
		if ( D.fbHdr ) v.vkDestroyFramebuffer( v.dev, D.fbHdr, nullptr );
		for ( const DirectGbufFbEntry & e : D.fbGbufCache )
			if ( e.fb ) v.vkDestroyFramebuffer( v.dev, e.fb, nullptr );
		if ( D.rp ) v.vkDestroyRenderPass( v.dev, D.rp, nullptr );
		if ( D.rpLoad ) v.vkDestroyRenderPass( v.dev, D.rpLoad, nullptr );
		if ( D.rpHdr ) v.vkDestroyRenderPass( v.dev, D.rpHdr, nullptr );
		if ( D.rpHdrLoad ) v.vkDestroyRenderPass( v.dev, D.rpHdrLoad, nullptr );
		if ( D.rpGbuf ) v.vkDestroyRenderPass( v.dev, D.rpGbuf, nullptr );
		if ( D.rpGbufLoadDepth ) v.vkDestroyRenderPass( v.dev, D.rpGbufLoadDepth, nullptr );
		for ( VkDescriptorPool pool : D.dpools )
			if ( pool ) v.vkDestroyDescriptorPool( v.dev, pool, nullptr );
		dmDestroyTex( D.fbWhite );
		dmDestroyTex( D.fbBlack );
		dmDestroyTex( D.fbFlatNrm );
		dmDestroyTex( D.fbGreyCube );
		dmDestroyTex( D.fbBlack3D );
		dmDestroyTex( D.fbBlack2DArr );
		dmDestroyTex( D.fbGreyCubeArr );
		dmDestroyTex( D.fbZeroUint );
		dmDestroyTex( D.fbDepth2DArr );
		dmDestroyTex( D.fbDepthCubeArr );
		dmDestroyTex( D.refrCopy );
		for ( int m = 0; m < 6; m++ )
			if ( D.smpWrap[m] ) v.vkDestroySampler( v.dev, D.smpWrap[m], nullptr );
		if ( D.smpCompare ) v.vkDestroySampler( v.dev, D.smpCompare, nullptr );
		if ( D.smpNearest ) v.vkDestroySampler( v.dev, D.smpNearest, nullptr );
		if ( D.transVb ) v.vkDestroyBuffer( v.dev, D.transVb, nullptr );
		if ( D.transVbMem ) v.vkFreeMemory( v.dev, D.transVbMem, nullptr );
		if ( D.transIb ) v.vkDestroyBuffer( v.dev, D.transIb, nullptr );
		if ( D.transIbMem ) v.vkFreeMemory( v.dev, D.transIbMem, nullptr );
		for ( int i = 0; i < 3; i++ )
			if ( D.zeroTexelView[i] && D.pfnDestroyBv ) D.pfnDestroyBv( v.dev, D.zeroTexelView[i], nullptr );
		if ( D.zeroBuf ) v.vkDestroyBuffer( v.dev, D.zeroBuf, nullptr );
		if ( D.zeroMem ) v.vkFreeMemory( v.dev, D.zeroMem, nullptr );
		if ( D.uboBuf ) v.vkDestroyBuffer( v.dev, D.uboBuf, nullptr );
		if ( D.uboMem ) v.vkFreeMemory( v.dev, D.uboMem, nullptr );
		if ( D.stageBuf ) v.vkDestroyBuffer( v.dev, D.stageBuf, nullptr );
		if ( D.stageMem ) v.vkFreeMemory( v.dev, D.stageMem, nullptr );
		if ( D.xferFence ) v.vkDestroyFence( v.dev, D.xferFence, nullptr );
		for ( int i = 0; i < DirectState::kDirectRing; i++ )
			if ( D.drawFence[i] ) v.vkDestroyFence( v.dev, D.drawFence[i], nullptr );
		if ( D.xferCmd && v.pool ) v.vkFreeCommandBuffers( v.dev, v.pool, 1, &D.xferCmd );
		if ( v.pool ) {
			for ( int i = 0; i < DirectState::kDirectRing; i++ )
				if ( D.drawCmd[i] ) v.vkFreeCommandBuffers( v.dev, v.pool, 1, &D.drawCmd[i] );
		}
	}
	D = DirectState {};
	directCacheGenCounter()++;
}

std::uint64_t directCacheGen()
{
	return directCacheGenCounter();
}

}  // namespace WwVkPresent
